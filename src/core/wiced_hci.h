/*
 * SPDX-License-Identifier: MIT
 *
 * Infineon/Cypress WICED HCI-Control wire protocol encoder, streaming parser,
 * and safety filter for probing the SP-1's CYBT-353027-02 Bluetooth module.
 *
 * Frame format (Infineon btsdk-include/hci_control_api.h):
 *   byte 0:    0x19 (WICED HCI packet indicator)
 *   byte 1..2: opcode, little-endian ((group << 8) | cmd_or_evt)
 *   byte 3..4: payload length, little-endian
 *   byte 5..:  payload
 */

#ifndef SP1M_WICED_HCI_H_
#define SP1M_WICED_HCI_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WICED_HCI_PKT_TYPE	0x19u
#define WICED_HCI_HDR_LEN	5u
#define WICED_HCI_MAX_PAYLOAD	256u

/* Command / event groups (hci_control_api.h) */
#define WICED_GRP_DEVICE		0x00u
#define WICED_GRP_LE			0x01u
#define WICED_GRP_GATT			0x02u
#define WICED_GRP_HF			0x03u
#define WICED_GRP_SPP			0x04u
#define WICED_GRP_AUDIO			0x05u
#define WICED_GRP_HIDD			0x06u
#define WICED_GRP_AVRC_TARGET		0x07u
#define WICED_GRP_AVRC_CONTROLLER	0x11u
#define WICED_GRP_AUDIO_SINK		0x14u
#define WICED_GRP_MISC			0xFFu

/* Device group commands */
#define WICED_CMD_RESET			0x0001u
#define WICED_CMD_TRACE_ENABLE		0x0002u
#define WICED_CMD_SET_LOCAL_BDA		0x0003u
#define WICED_CMD_PUSH_NVRAM_DATA	0x0005u
#define WICED_CMD_DELETE_NVRAM_DATA	0x0006u
#define WICED_CMD_INQUIRY		0x0007u
#define WICED_CMD_SET_VISIBILITY	0x0008u
#define WICED_CMD_SET_PAIRING_MODE	0x0009u
#define WICED_CMD_UNBOND		0x000Au
#define WICED_CMD_USER_CONFIRMATION	0x000Bu
#define WICED_CMD_READ_LOCAL_BDA	0x000Fu
#define WICED_CMD_SET_LOCAL_NAME	0x0012u

/* Audio (A2DP source) group commands */
#define WICED_CMD_AUDIO_CONNECT		0x0501u
#define WICED_CMD_AUDIO_DISCONNECT	0x0502u
#define WICED_CMD_AUDIO_START		0x0503u
#define WICED_CMD_AUDIO_STOP		0x0504u

/* Audio source route values (mtb-examples-CYW920706WCDEVAL-btsdk-audio) */
#define WICED_AUDIO_ROUTE_I2S		0x00u
#define WICED_AUDIO_ROUTE_UART		0x01u
#define WICED_AUDIO_ROUTE_SINE		0x02u

/* Audio source sampling frequencies */
#define WICED_AUDIO_SF_16K		0x00u
#define WICED_AUDIO_SF_32K		0x01u
#define WICED_AUDIO_SF_44_1K		0x02u
#define WICED_AUDIO_SF_48K		0x03u

/* Audio source channel configurations */
#define WICED_AUDIO_CH_MONO		0x00u
#define WICED_AUDIO_CH_STEREO		0x01u

/* Misc group commands */
#define WICED_CMD_MISC_PING		0xFF01u
#define WICED_CMD_MISC_GET_VERSION	0xFF02u

/* Device group events */
#define WICED_EVT_COMMAND_STATUS	0x0001u
#define WICED_EVT_WICED_TRACE		0x0002u
#define WICED_EVT_HCI_TRACE		0x0003u
#define WICED_EVT_NVRAM_DATA		0x0004u
#define WICED_EVT_DEVICE_STARTED	0x0005u
#define WICED_EVT_INQUIRY_RESULT	0x0006u
#define WICED_EVT_INQUIRY_COMPLETE	0x0007u
#define WICED_EVT_PAIRING_COMPLETE	0x0008u
#define WICED_EVT_ENCRYPTION_CHANGED	0x0009u
#define WICED_EVT_CONNECTED_DEVICE_NAME	0x000Au
#define WICED_EVT_USER_CONFIRMATION	0x000Bu
#define WICED_EVT_DEVICE_ERROR		0x000Cu
#define WICED_EVT_READ_LOCAL_BDA	0x000Du
#define WICED_EVT_CONNECTION_STATUS	0x0011u

/* Audio (A2DP source) group events */
#define WICED_EVT_AUDIO_COMMAND_STATUS		0x0501u
#define WICED_EVT_AUDIO_CONNECTED		0x0502u
#define WICED_EVT_AUDIO_SERVICE_NOT_FOUND	0x0503u
#define WICED_EVT_AUDIO_CONNECTION_FAILED	0x0504u
#define WICED_EVT_AUDIO_DISCONNECTED		0x0505u
#define WICED_EVT_AUDIO_REQUEST_DATA		0x0506u
#define WICED_EVT_AUDIO_STARTED			0x0507u
#define WICED_EVT_AUDIO_STOPPED			0x0508u

/* Audio sink group events */
#define WICED_EVT_AUDIO_SINK_COMMAND_STATUS	0x1401u
#define WICED_EVT_AUDIO_SINK_CONNECTED		0x1402u
#define WICED_EVT_AUDIO_SINK_DISCONNECTED	0x1405u
#define WICED_EVT_AUDIO_SINK_STARTED		0x1406u
#define WICED_EVT_AUDIO_SINK_STOPPED		0x1407u

/* Misc group events */
#define WICED_EVT_MISC_PING_REPLY	0xFF01u
#define WICED_EVT_MISC_VERSION		0xFF02u

struct wiced_hci_frame {
	uint16_t opcode;
	uint16_t len;		/* declared payload length on the wire */
	uint16_t stored;	/* bytes stored in payload[] (<= WICED_HCI_MAX_PAYLOAD) */
	bool truncated;
	uint8_t payload[WICED_HCI_MAX_PAYLOAD];
};

typedef void (*wiced_hci_frame_cb)(void *ctx, const struct wiced_hci_frame *frame);

struct wiced_hci_parser {
	uint8_t state;
	uint8_t hdr[WICED_HCI_HDR_LEN];
	uint8_t hdr_pos;
	uint16_t rx_pos;
	uint32_t frames;
	uint32_t junk_bytes;
	struct wiced_hci_frame frame;
};

/*
 * Encodes a WICED HCI command frame into out[0..out_cap-1].
 * Returns total bytes written, or 0 if out_cap is too small.
 */
size_t wiced_hci_encode(uint16_t opcode, const uint8_t *payload, uint16_t len,
			uint8_t *out, size_t out_cap);

void wiced_hci_parser_init(struct wiced_hci_parser *p);

/*
 * Feeds raw UART bytes into the parser. Invokes cb for each complete frame.
 */
void wiced_hci_parser_feed(struct wiced_hci_parser *p, const uint8_t *data,
			   size_t len, wiced_hci_frame_cb cb, void *ctx);

/*
 * Safety filter for raw UART transmission. Returns true if the packet could
 * write, erase, or enter RAM/flash download mode on the CYW20706 (whose
 * Static Section holds irrecoverable BD_ADDR and RF calibration), or alter
 * module NVRAM / BD_ADDR.
 */
bool wiced_hci_raw_is_blocked(const uint8_t *buf, size_t len);

/*
 * Parses "AA:BB:CC:DD:EE:FF" (or '-' separated) into WICED wire order
 * (LSB first: bda_le[0] = 0xFF, bda_le[5] = 0xAA).
 */
bool wiced_hci_parse_bda(const char *str, uint8_t bda_le[6]);

/*
 * Parses an even-length hex string (no spaces, e.g. "1902ff0000") into out.
 * Returns number of bytes parsed, or -1 on invalid syntax / overflow.
 */
int wiced_hci_parse_hex(const char *str, uint8_t *out, size_t max_len);

/*
 * Extracts the Complete or Shortened Local Name from EIR LTV data (as sent at
 * offset 10 of WICED_EVT_INQUIRY_RESULT). Writes a NUL-terminated ASCII string
 * into out and returns true if a name was found.
 */
bool wiced_hci_eir_name(const uint8_t *eir, size_t eir_len,
			char *out, size_t out_cap);

/*
 * Returns true if a 24-bit BR/EDR Class of Device indicates an audio device
 * (Audio service bit 21 or Audio/Video major device class 0x04).
 */
bool wiced_hci_cod_is_audio(uint32_t cod);

const char *wiced_hci_evt_name(uint16_t opcode);
const char *wiced_hci_group_name(uint8_t group);
const char *wiced_hci_status_name(uint8_t status);

#endif /* SP1M_WICED_HCI_H_ */
