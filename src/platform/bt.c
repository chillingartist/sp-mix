/*
 * SPDX-License-Identifier: MIT
 */

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/device.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>
#include <zephyr/spinlock.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/ring_buffer.h>
#include <hal/nrf_gpio.h>

#include "board_io.h"
#include "bt.h"
#include "wiced_hci.h"

#define BT_DEFAULT_BAUD		115200u
#define BT_RAW_HIST_SIZE	128u
#define BT_PAIR_TIMEOUT_MS	20000u
#define BT_RECONN_RETRY_MS	2500u
#define BT_RECONN_MAX_TRIES	3u
#define BT_CUE_MS		1200u

/*
 * SP-1 Bluetooth UART flow-control pins (from timknapen/SP-1-dev & feldd):
 *   P1.01 = nRF RTS -> module CTS (HIGH across RST_N release to boot flash
 *           app, then LOW so module 4-wire flow control permits TX).
 *   P1.03 = nRF CTS <- module RTS (0 when module is ready to receive).
 */
#define BT_PIN_NRF_RTS		NRF_GPIO_PIN_MAP(1, 1)
#define BT_PIN_NRF_CTS		NRF_GPIO_PIN_MAP(1, 3)

enum bt_req {
	BT_REQ_NONE = 0,
	BT_REQ_AUTO_BOOT,
	BT_REQ_TOGGLE,
	BT_REQ_PAIR,
	BT_REQ_FORGET,
};

static const struct device *const bt_uart = DEVICE_DT_GET(DT_NODELABEL(uart0));

RING_BUF_DECLARE(bt_rx_rb, 1024);
RING_BUF_DECLARE(bt_log_rb, 1024);
static struct k_spinlock bt_rx_lock;
static struct k_spinlock bt_log_lock;
static K_MUTEX_DEFINE(bt_lock);
static K_SEM_DEFINE(bt_wake, 0, 1);

K_THREAD_STACK_DEFINE(bt_stack, 2048);
static struct k_thread bt_thread_data;

static uint8_t raw_hist[BT_RAW_HIST_SIZE];
static uint32_t raw_hist_head;
static uint32_t raw_hist_count;

static struct wiced_hci_parser parser;
static bool bt_powered;
static enum bt_state state = BT_STATE_OFF;
static uint32_t bt_baud = BT_DEFAULT_BAUD;
static uint32_t tx_bytes;
static uint32_t rx_bytes;
static uint32_t rx_drops;
static bool audio_connected;
static uint16_t audio_handle;

static struct bt_persist saved;
static bool persist_dirty;
static atomic_t pending_req;
static uint32_t cue_until_ms;
static uint32_t deadline_ms;
static uint8_t reconn_tries;
static bool waiting_start_evt;
static bool need_auto_start;

static void log_put(const char *s)
{
	size_t len = strlen(s);
	k_spinlock_key_t key = k_spin_lock(&bt_log_lock);

	(void)ring_buf_put(&bt_log_rb, (const uint8_t *)s, (uint32_t)len);
	k_spin_unlock(&bt_log_lock, key);
}

static void bt_logf(const char *fmt, ...)
{
	char buf[192];
	va_list ap;

	va_start(ap, fmt);
	(void)vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	log_put(buf);
}

static void log_hex(const uint8_t *data, size_t len, size_t max_show)
{
	size_t n = len < max_show ? len : max_show;

	for (size_t i = 0; i < n; i++) {
		bt_logf("%02x%s", data[i], (i + 1 < n) ? " " : "");
	}
	if (len > max_show) {
		bt_logf(" ...(+%u)", (unsigned)(len - max_show));
	}
}

static void bt_uart_isr(const struct device *dev, void *user_data)
{
	ARG_UNUSED(user_data);

	while (uart_irq_update(dev) && uart_irq_is_pending(dev)) {
		if (uart_irq_rx_ready(dev)) {
			uint8_t buf[32];
			int n = uart_fifo_read(dev, buf, sizeof(buf));

			if (n > 0) {
				k_spinlock_key_t key = k_spin_lock(&bt_rx_lock);
				uint32_t put = ring_buf_put(&bt_rx_rb, buf, (uint32_t)n);

				rx_bytes += (uint32_t)n;
				if (put < (uint32_t)n) {
					rx_drops += (uint32_t)n - put;
				}
				for (int i = 0; i < n; i++) {
					raw_hist[raw_hist_head] = buf[i];
					raw_hist_head = (raw_hist_head + 1u) % BT_RAW_HIST_SIZE;
					if (raw_hist_count < BT_RAW_HIST_SIZE) {
						raw_hist_count++;
					}
				}
				k_spin_unlock(&bt_rx_lock, key);
				k_sem_give(&bt_wake);
			}
		}
	}
}

static int apply_uart_config(uint32_t baud)
{
	struct uart_config cfg = {
		.baudrate = baud,
		.parity = UART_CFG_PARITY_NONE,
		.stop_bits = UART_CFG_STOP_BITS_1,
		.data_bits = UART_CFG_DATA_BITS_8,
		.flow_ctrl = UART_CFG_FLOW_CTRL_NONE,
	};

	return uart_configure(bt_uart, &cfg);
}

/* Internal send without safety filter; used ONLY for trusted WICED commands
 * (including restoring saved Link Key NVRAM_DATA into module RAM on boot).
 */
static int send_wiced_internal(uint16_t opcode, const uint8_t *payload, uint16_t len)
{
	uint8_t wire[WICED_HCI_HDR_LEN + BT_NVRAM_MAX];
	size_t n;

	if (!device_is_ready(bt_uart) || !bt_powered) {
		return -EIO;
	}
	n = wiced_hci_encode(opcode, payload, len, wire, sizeof(wire));
	if (n == 0) {
		return -EINVAL;
	}
	for (size_t i = 0; i < n; i++) {
		uart_poll_out(bt_uart, wire[i]);
	}
	tx_bytes += (uint32_t)n;
	return 0;
}

static int power_locked(bool on)
{
	if (!device_is_ready(bt_uart)) {
		return -ENODEV;
	}

	if (!on) {
		uart_irq_rx_disable(bt_uart);
		board_bt_reset(true);
		nrf_gpio_cfg_default(BT_PIN_NRF_RTS);
		nrf_gpio_cfg_default(BT_PIN_NRF_CTS);
		bt_powered = false;
		audio_connected = false;
		audio_handle = 0;
		state = BT_STATE_OFF;
		waiting_start_evt = false;
		need_auto_start = false;
		deadline_ms = 0;
		return 0;
	}

	uart_irq_rx_disable(bt_uart);
	board_bt_reset(true);

	/*
	 * Keep P1.01 (nRF RTS -> module CTS) HIGH across RST_N release so the
	 * CYW20706 boot ROM enters normal flash-app boot instead of download
	 * mode. After the 50 ms strap window, pull P1.01 LOW (Clear To Send)
	 * so the module's 4-wire UART flow control is allowed to transmit.
	 */
	nrf_gpio_pin_set(BT_PIN_NRF_RTS);
	nrf_gpio_cfg_output(BT_PIN_NRF_RTS);
	nrf_gpio_cfg_input(BT_PIN_NRF_CTS, NRF_GPIO_PIN_PULLUP);

	int err = apply_uart_config(bt_baud);

	if (err < 0) {
		return err;
	}

	k_spinlock_key_t key = k_spin_lock(&bt_rx_lock);

	ring_buf_reset(&bt_rx_rb);
	raw_hist_head = 0;
	raw_hist_count = 0;
	tx_bytes = 0;
	rx_bytes = 0;
	rx_drops = 0;
	k_spin_unlock(&bt_rx_lock, key);

	wiced_hci_parser_init(&parser);
	audio_connected = false;
	audio_handle = 0;
	need_auto_start = false;

	uart_irq_rx_enable(bt_uart);
	k_msleep(10);
	board_bt_reset(false);
	k_msleep(50);
	nrf_gpio_pin_clear(BT_PIN_NRF_RTS);
	bt_powered = true;
	if (state == BT_STATE_OFF) {
		state = BT_STATE_IDLE;
	}
	return 0;
}

static void start_connect_i2s(const uint8_t bda_le[6])
{
	uint8_t p[7];

	memcpy(p, bda_le, 6);
	p[6] = WICED_AUDIO_ROUTE_I2S;
	(void)send_wiced_internal(WICED_CMD_AUDIO_CONNECT, p, sizeof(p));
}

static void start_audio_48k_stereo(uint16_t handle)
{
	uint8_t p[4] = {
		(uint8_t)(handle & 0xFFu),
		(uint8_t)((handle >> 8) & 0xFFu),
		WICED_AUDIO_SF_48K,
		WICED_AUDIO_CH_STEREO,
	};

	(void)send_wiced_internal(WICED_CMD_AUDIO_START, p, sizeof(p));
}

static void on_wiced_frame(void *ctx, const struct wiced_hci_frame *f)
{
	const uint8_t *p = f->payload;
	uint16_t n = f->stored;

	ARG_UNUSED(ctx);

	switch (f->opcode) {
	case WICED_EVT_DEVICE_STARTED:
		bt_logf("[bt] DEVICE_STARTED\r\n");
		if (saved.nvram_len > 0 && saved.nvram_len <= BT_NVRAM_MAX) {
			(void)send_wiced_internal(WICED_CMD_PUSH_NVRAM_DATA,
						  saved.nvram, saved.nvram_len);
			bt_logf("[bt] pushed saved NVRAM (%u bytes)\r\n",
			     (unsigned)saved.nvram_len);
		}
		if (waiting_start_evt) {
			waiting_start_evt = false;
			if (state == BT_STATE_RECONNECTING && saved.has_peer) {
				deadline_ms = k_uptime_get_32() + 150u;
			} else if (state == BT_STATE_PAIRING) {
				uint8_t on = 1;

				(void)send_wiced_internal(WICED_CMD_INQUIRY, &on, 1);
				deadline_ms = k_uptime_get_32() + BT_PAIR_TIMEOUT_MS;
				bt_logf("[bt] auto-pairing scan started\r\n");
			}
		}
		return;

	case WICED_EVT_NVRAM_DATA:
		if (n > 0 && n <= BT_NVRAM_MAX && !f->truncated) {
			memcpy(saved.nvram, p, n);
			saved.nvram_len = n;
			saved.magic = BT_PERSIST_MAGIC;
			persist_dirty = true;
			bt_logf("[bt] NVRAM_DATA saved (%u bytes)\r\n", (unsigned)n);
		} else {
			bt_logf("[bt] NVRAM_DATA len=%u (ignored)\r\n", (unsigned)f->len);
		}
		return;

	case WICED_EVT_COMMAND_STATUS:
	case WICED_EVT_AUDIO_COMMAND_STATUS:
	case WICED_EVT_AUDIO_SINK_COMMAND_STATUS:
		if (n >= 1) {
			bt_logf("[bt] %s: %s (0x%02x)\r\n",
			     wiced_hci_evt_name(f->opcode),
			     wiced_hci_status_name(p[0]), p[0]);
		} else {
			bt_logf("[bt] %s (empty)\r\n", wiced_hci_evt_name(f->opcode));
		}
		return;

	case WICED_EVT_MISC_VERSION:
		if (n >= 9) {
			uint16_t build = (uint16_t)p[3] | ((uint16_t)p[4] << 8);
			uint32_t chip = (uint32_t)p[5] | ((uint32_t)p[6] << 8) |
					((uint32_t)p[7] << 24);

			bt_logf("[bt] VERSION sdk=%u.%u.%u.%u chip=0x%08x groups:",
			     p[0], p[1], p[2], build, (unsigned)chip);
			for (uint16_t i = 9; i < n; i++) {
				const char *gn = wiced_hci_group_name(p[i]);

				if (gn != NULL) {
					bt_logf(" %s(0x%02x)", gn, p[i]);
				} else {
					bt_logf(" 0x%02x", p[i]);
				}
			}
			bt_logf("\r\n");
			return;
		}
		break;

	case WICED_EVT_READ_LOCAL_BDA:
		if (n >= 6) {
			bt_logf("[bt] LOCAL_BDA raw=%02x:%02x:%02x:%02x:%02x:%02x "
			     "rev=%02x:%02x:%02x:%02x:%02x:%02x\r\n",
			     p[0], p[1], p[2], p[3], p[4], p[5],
			     p[5], p[4], p[3], p[2], p[1], p[0]);
			return;
		}
		break;

	case WICED_EVT_INQUIRY_RESULT:
		if (n >= 10) {
			char name[48];
			int8_t rssi = (int8_t)p[9];
			uint32_t cod = (uint32_t)p[6] | ((uint32_t)p[7] << 8) |
				       ((uint32_t)p[8] << 16);
			bool has_name = wiced_hci_eir_name(p + 10, n - 10, name, sizeof(name));

			bt_logf("[bt] FOUND %02x:%02x:%02x:%02x:%02x:%02x "
			     "rssi=%d cod=0x%06x%s%s\r\n",
			     p[5], p[4], p[3], p[2], p[1], p[0],
			     (int)rssi, (unsigned)cod,
			     has_name ? " name=" : "",
			     has_name ? name : "");

			if (state == BT_STATE_PAIRING && wiced_hci_cod_is_audio(cod)) {
				uint8_t off = 0;

				state = BT_STATE_CONNECTING;
				deadline_ms = 0;
				(void)send_wiced_internal(WICED_CMD_INQUIRY, &off, 1);
				start_connect_i2s(p);
				bt_logf("[bt] pairing audio device %02x:%02x:%02x:%02x:%02x:%02x\r\n",
				     p[5], p[4], p[3], p[2], p[1], p[0]);
			}
			return;
		}
		break;

	case WICED_EVT_INQUIRY_COMPLETE:
		bt_logf("[bt] INQUIRY_COMPLETE\r\n");
		if (state == BT_STATE_PAIRING) {
			if (deadline_ms != 0 &&
			    (int32_t)(k_uptime_get_32() - deadline_ms) < 0) {
				uint8_t on = 1;

				(void)send_wiced_internal(WICED_CMD_INQUIRY, &on, 1);
			} else {
				state = BT_STATE_IDLE;
				deadline_ms = 0;
			}
		}
		return;

	case WICED_EVT_AUDIO_CONNECTED:
		/*
		 * Captured on SP-1 hardware (SDK 6.4.0.61):
		 *   [0..5] BDA (LE), [6..7] handle (LE16, e.g. 0x0001), [8] status
		 */
		if (n >= 8) {
			audio_handle = (uint16_t)p[6] | ((uint16_t)p[7] << 8);
		} else if (n >= 2) {
			audio_handle = (uint16_t)p[0] | ((uint16_t)p[1] << 8);
		}
		audio_connected = true;
		state = BT_STATE_CONNECTED;
		reconn_tries = 0;
		deadline_ms = 0;
		cue_until_ms = k_uptime_get_32() + BT_CUE_MS;

		if (n >= 6) {
			if (!saved.has_peer || memcmp(saved.peer_bda_le, p, 6) != 0 ||
			    saved.enabled == 0) {
				memcpy(saved.peer_bda_le, p, 6);
				saved.has_peer = 1;
				saved.enabled = 1;
				saved.magic = BT_PERSIST_MAGIC;
				persist_dirty = true;
			}
		}

		bt_logf("[bt] AUDIO_CONNECTED handle=0x%04x raw=", audio_handle);
		log_hex(p, n, 16);
		bt_logf("\r\n");

		/* Automatically start 48 kHz stereo A2DP stream from shared I2S. */
		need_auto_start = true;
		return;

	case WICED_EVT_AUDIO_DISCONNECTED:
		audio_connected = false;
		need_auto_start = false;
		if (state == BT_STATE_CONNECTED) {
			state = BT_STATE_IDLE;
		}
		bt_logf("[bt] AUDIO_DISCONNECTED raw=");
		log_hex(p, n, 16);
		bt_logf("\r\n");
		return;

	case WICED_EVT_AUDIO_CONNECTION_FAILED:
	case WICED_EVT_AUDIO_SERVICE_NOT_FOUND:
		audio_connected = false;
		need_auto_start = false;
		bt_logf("[bt] %s raw=", wiced_hci_evt_name(f->opcode));
		log_hex(p, n, 16);
		bt_logf("\r\n");
		if (state == BT_STATE_RECONNECTING && saved.has_peer &&
		    reconn_tries < BT_RECONN_MAX_TRIES) {
			deadline_ms = k_uptime_get_32() + BT_RECONN_RETRY_MS;
		} else if (state == BT_STATE_RECONNECTING || state == BT_STATE_CONNECTING) {
			state = BT_STATE_IDLE;
			deadline_ms = 0;
		}
		return;

	case WICED_EVT_AUDIO_STARTED:
	case WICED_EVT_AUDIO_STOPPED:
		bt_logf("[bt] %s raw=", wiced_hci_evt_name(f->opcode));
		log_hex(p, n, 16);
		bt_logf("\r\n");
		return;

	default:
		break;
	}

	bt_logf("[bt] %s(0x%04x) len=%u%s: ",
	     wiced_hci_evt_name(f->opcode), f->opcode, f->len,
	     f->truncated ? "(trunc)" : "");
	log_hex(p, n, 24);
	bt_logf("\r\n");
}

static void handle_pending_request(void)
{
	int req = (int)atomic_set(&pending_req, BT_REQ_NONE);

	if (req == BT_REQ_NONE) {
		return;
	}

	k_mutex_lock(&bt_lock, K_FOREVER);

	switch (req) {
	case BT_REQ_AUTO_BOOT:
		if (saved.enabled && saved.has_peer) {
			state = BT_STATE_RECONNECTING;
			reconn_tries = 0;
			waiting_start_evt = true;
			deadline_ms = 0;
			(void)power_locked(true);
			bt_logf("[bt] auto-reconnecting saved peer\r\n");
		}
		break;

	case BT_REQ_TOGGLE:
		if (bt_powered) {
			(void)power_locked(false);
			if (saved.enabled != 0) {
				saved.enabled = 0;
				saved.magic = BT_PERSIST_MAGIC;
				persist_dirty = true;
			}
			bt_logf("[bt] off (button)\r\n");
		} else if (saved.has_peer) {
			state = BT_STATE_RECONNECTING;
			reconn_tries = 0;
			waiting_start_evt = true;
			deadline_ms = 0;
			if (saved.enabled == 0) {
				saved.enabled = 1;
				saved.magic = BT_PERSIST_MAGIC;
				persist_dirty = true;
			}
			(void)power_locked(true);
			bt_logf("[bt] on: reconnecting saved peer\r\n");
		} else {
			state = BT_STATE_PAIRING;
			waiting_start_evt = true;
			deadline_ms = 0;
			(void)power_locked(true);
			bt_logf("[bt] on: no saved peer, entering pairing\r\n");
		}
		break;

	case BT_REQ_PAIR:
		state = BT_STATE_PAIRING;
		reconn_tries = 0;
		waiting_start_evt = true;
		deadline_ms = 0;
		(void)power_locked(true);
		bt_logf("[bt] entering pairing scan\r\n");
		break;

	case BT_REQ_FORGET:
		memset(&saved, 0, sizeof(saved));
		saved.magic = BT_PERSIST_MAGIC;
		persist_dirty = true;
		if (bt_powered) {
			(void)power_locked(false);
		}
		bt_logf("[bt] saved pairing cleared\r\n");
		break;

	default:
		break;
	}

	k_mutex_unlock(&bt_lock);
}

static void bt_thread(void *a, void *b, void *c)
{
	uint8_t buf[64];

	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);

	for (;;) {
		(void)k_sem_take(&bt_wake, K_MSEC(50));

		handle_pending_request();

		for (;;) {
			k_spinlock_key_t key = k_spin_lock(&bt_rx_lock);
			uint32_t n = ring_buf_get(&bt_rx_rb, buf, sizeof(buf));

			k_spin_unlock(&bt_rx_lock, key);
			if (n == 0) {
				break;
			}
			k_mutex_lock(&bt_lock, K_FOREVER);
			wiced_hci_parser_feed(&parser, buf, n, on_wiced_frame, NULL);
			k_mutex_unlock(&bt_lock);
		}

		k_mutex_lock(&bt_lock, K_FOREVER);
		uint32_t now = k_uptime_get_32();

		if (need_auto_start && audio_connected) {
			need_auto_start = false;
			start_audio_48k_stereo(audio_handle);
			bt_logf("[bt] auto-start 48kHz stereo (handle=0x%04x)\r\n",
			     audio_handle);
		}

		if (deadline_ms != 0 && (int32_t)(now - deadline_ms) >= 0) {
			deadline_ms = 0;
			if (state == BT_STATE_RECONNECTING && saved.has_peer) {
				reconn_tries++;
				bt_logf("[bt] reconnect attempt %u/%u\r\n",
				     (unsigned)reconn_tries, (unsigned)BT_RECONN_MAX_TRIES);
				start_connect_i2s(saved.peer_bda_le);
			} else if (state == BT_STATE_PAIRING) {
				uint8_t off = 0;

				(void)send_wiced_internal(WICED_CMD_INQUIRY, &off, 1);
				state = BT_STATE_IDLE;
				bt_logf("[bt] pairing scan timed out\r\n");
			}
		}
		k_mutex_unlock(&bt_lock);
	}
}

int bt_init(void)
{
	if (!device_is_ready(bt_uart)) {
		return -ENODEV;
	}

	wiced_hci_parser_init(&parser);
	bt_powered = false;
	state = BT_STATE_OFF;
	bt_baud = BT_DEFAULT_BAUD;
	audio_connected = false;
	audio_handle = 0;
	persist_dirty = false;

	(void)store_bt_load(&saved);

	board_bt_reset(true);
	uart_irq_callback_set(bt_uart, bt_uart_isr);
	uart_irq_rx_disable(bt_uart);

	k_thread_create(&bt_thread_data, bt_stack,
			K_THREAD_STACK_SIZEOF(bt_stack), bt_thread,
			NULL, NULL, NULL, K_PRIO_PREEMPT(11), 0, K_NO_WAIT);
	k_thread_name_set(&bt_thread_data, "bt");

	if (saved.enabled && saved.has_peer) {
		atomic_set(&pending_req, BT_REQ_AUTO_BOOT);
		k_sem_give(&bt_wake);
	}

	return 0;
}

int bt_power(bool on)
{
	k_mutex_lock(&bt_lock, K_FOREVER);
	state = on ? BT_STATE_IDLE : BT_STATE_OFF;
	waiting_start_evt = false;
	deadline_ms = 0;
	int err = power_locked(on);

	k_mutex_unlock(&bt_lock);
	return err;
}

int bt_set_baud(uint32_t baud)
{
	if (!device_is_ready(bt_uart)) {
		return -ENODEV;
	}
	if (baud < 9600u || baud > 1000000u) {
		return -EINVAL;
	}

	k_mutex_lock(&bt_lock, K_FOREVER);
	int err = apply_uart_config(baud);

	if (err == 0) {
		bt_baud = baud;
	}
	k_mutex_unlock(&bt_lock);
	return err;
}

int bt_send_raw(const uint8_t *data, size_t len)
{
	if (!device_is_ready(bt_uart)) {
		return -ENODEV;
	}
	if (wiced_hci_raw_is_blocked(data, len)) {
		return -EPERM;
	}

	k_mutex_lock(&bt_lock, K_FOREVER);
	if (!bt_powered) {
		k_mutex_unlock(&bt_lock);
		return -EIO;
	}
	for (size_t i = 0; i < len; i++) {
		uart_poll_out(bt_uart, data[i]);
	}
	tx_bytes += (uint32_t)len;
	k_mutex_unlock(&bt_lock);
	return 0;
}

int bt_send_cmd(uint16_t opcode, const uint8_t *payload, uint16_t len)
{
	uint8_t wire[WICED_HCI_HDR_LEN + 64];
	size_t n = wiced_hci_encode(opcode, payload, len, wire, sizeof(wire));

	if (n == 0) {
		return -EINVAL;
	}
	return bt_send_raw(wire, n);
}

void bt_request_toggle(void)
{
	atomic_set(&pending_req, BT_REQ_TOGGLE);
	k_sem_give(&bt_wake);
}

void bt_request_pair(void)
{
	atomic_set(&pending_req, BT_REQ_PAIR);
	k_sem_give(&bt_wake);
}

void bt_request_forget(void)
{
	atomic_set(&pending_req, BT_REQ_FORGET);
	k_sem_give(&bt_wake);
}

bool bt_audio_connected(void)
{
	return audio_connected;
}

enum bt_state bt_get_state(void)
{
	return state;
}

uint32_t bt_cue_until_ms(void)
{
	return cue_until_ms;
}

bool bt_take_persist_dirty(struct bt_persist *out)
{
	bool dirty;

	k_mutex_lock(&bt_lock, K_FOREVER);
	dirty = persist_dirty;
	if (dirty) {
		*out = saved;
		persist_dirty = false;
	}
	k_mutex_unlock(&bt_lock);
	return dirty;
}

void bt_poll(bt_print_fn print, void *ctx)
{
	uint8_t buf[96];

	if (print == NULL) {
		return;
	}
	for (;;) {
		k_spinlock_key_t key = k_spin_lock(&bt_log_lock);
		uint32_t n = ring_buf_get(&bt_log_rb, buf, sizeof(buf) - 1u);

		k_spin_unlock(&bt_log_lock, key);
		if (n == 0) {
			break;
		}
		buf[n] = '\0';
		print(ctx, (const char *)buf);
	}
}

void bt_dump_raw(bt_print_fn print, void *ctx)
{
	char line[96];
	uint8_t snap[BT_RAW_HIST_SIZE];
	uint32_t count;

	if (print == NULL) {
		return;
	}

	k_spinlock_key_t key = k_spin_lock(&bt_rx_lock);

	count = raw_hist_count;
	if (count > 0) {
		uint32_t start = (raw_hist_head + BT_RAW_HIST_SIZE - count) % BT_RAW_HIST_SIZE;

		for (uint32_t i = 0; i < count; i++) {
			snap[i] = raw_hist[(start + i) % BT_RAW_HIST_SIZE];
		}
	}
	k_spin_unlock(&bt_rx_lock, key);

	if (count == 0) {
		print(ctx, "bt raw: (empty)\r\n");
		return;
	}

	(void)snprintf(line, sizeof(line), "bt raw (%u bytes):\r\n", (unsigned)count);
	print(ctx, line);
	for (uint32_t off = 0; off < count; off += 16u) {
		int pos = snprintf(line, sizeof(line), "  %02x:", (unsigned)off);

		for (uint32_t i = 0; i < 16u && off + i < count; i++) {
			pos += snprintf(line + pos, sizeof(line) - (size_t)pos,
					" %02x", snap[off + i]);
		}
		(void)snprintf(line + pos, sizeof(line) - (size_t)pos, "\r\n");
		print(ctx, line);
	}
}

void bt_get_stats(struct bt_stats *out)
{
	k_mutex_lock(&bt_lock, K_FOREVER);

	k_spinlock_key_t key = k_spin_lock(&bt_rx_lock);

	out->rx_bytes = rx_bytes;
	out->rx_drops = rx_drops;
	k_spin_unlock(&bt_rx_lock, key);

	out->powered = bt_powered;
	out->state = state;
	out->baud = bt_baud;
	out->tx_bytes = tx_bytes;
	out->frames = parser.frames;
	out->junk_bytes = parser.junk_bytes;
	out->audio_connected = audio_connected;
	out->audio_handle = audio_handle;
	out->mod_rts = (uint8_t)nrf_gpio_pin_read(BT_PIN_NRF_CTS);
	out->has_peer = saved.has_peer != 0;
	memcpy(out->peer_bda_le, saved.peer_bda_le, 6);
	out->nvram_len = saved.nvram_len;

	k_mutex_unlock(&bt_lock);
}
