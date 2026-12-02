/*
 * SPDX-License-Identifier: MIT
 *
 * Bluetooth audio source manager for the SP-1's onboard CYBT-353027-02
 * module (CONFIG_SP1M_BT): WICED HCI-Control over UART0, automatic pairing
 * persistence in NVS, boot reconnect, auto-start 48 kHz I2S A2DP streaming,
 * and console diagnostic commands. Never writes module flash.
 */

#ifndef SP1M_BT_H_
#define SP1M_BT_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "store.h"

typedef void (*bt_print_fn)(void *ctx, const char *s);

enum bt_state {
	BT_STATE_OFF = 0,
	BT_STATE_IDLE,
	BT_STATE_RECONNECTING,
	BT_STATE_PAIRING,
	BT_STATE_CONNECTING,
	BT_STATE_CONNECTED,
};

struct bt_stats {
	bool powered;
	enum bt_state state;
	uint32_t baud;
	uint32_t tx_bytes;
	uint32_t rx_bytes;
	uint32_t rx_drops;
	uint32_t frames;
	uint32_t junk_bytes;
	bool audio_connected;
	uint16_t audio_handle;
	uint8_t mod_rts;	/* P1.03 level (0 = module ready to receive) */
	bool has_peer;
	uint8_t peer_bda_le[6];
	uint16_t nvram_len;
};

/* Initializes BT state, loads saved pairing from NVS, starts bt thread. */
int bt_init(void);

/* Releases (on=true) or asserts (on=false) BT_RST with CTS-safe sequencing. */
int bt_power(bool on);

/* Changes UART0 baud rate at runtime (9600..1000000). */
int bt_set_baud(uint32_t baud);

/* Encodes and sends a WICED HCI-Control command. */
int bt_send_cmd(uint16_t opcode, const uint8_t *payload, uint16_t len);

/* Sends raw bytes after passing wiced_hci_raw_is_blocked(). */
int bt_send_raw(const uint8_t *data, size_t len);

/* Non-blocking requests callable from control loop or console. */
void bt_request_toggle(void);
void bt_request_pair(void);
void bt_request_forget(void);

/* Status queries for speaker auto-mute and LED feedback. */
bool bt_audio_connected(void);
enum bt_state bt_get_state(void);
uint32_t bt_cue_until_ms(void);

/*
 * Returns true if saved pairing/enable state changed since the last call,
 * copying the snapshot into @out for NVS persistence when flash writes are safe.
 */
bool bt_take_persist_dirty(struct bt_persist *out);

/* Drains formatted BT event log lines to the console output callback. */
void bt_poll(bt_print_fn print, void *ctx);

/* Prints a hex dump of the most recently received raw UART bytes. */
void bt_dump_raw(bt_print_fn print, void *ctx);

void bt_get_stats(struct bt_stats *out);

#endif /* SP1M_BT_H_ */
