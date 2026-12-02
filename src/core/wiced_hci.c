/*
 * SPDX-License-Identifier: MIT
 */

#include <string.h>

#include "wiced_hci.h"

enum {
	PARSE_SYNC = 0,
	PARSE_HDR,
	PARSE_PAYLOAD,
};

size_t wiced_hci_encode(uint16_t opcode, const uint8_t *payload, uint16_t len,
			uint8_t *out, size_t out_cap)
{
	size_t total = (size_t)WICED_HCI_HDR_LEN + (size_t)len;

	if (out == NULL || total > out_cap) {
		return 0;
	}
	if (len > 0 && payload == NULL) {
		return 0;
	}

	out[0] = WICED_HCI_PKT_TYPE;
	out[1] = (uint8_t)(opcode & 0xFFu);
	out[2] = (uint8_t)((opcode >> 8) & 0xFFu);
	out[3] = (uint8_t)(len & 0xFFu);
	out[4] = (uint8_t)((len >> 8) & 0xFFu);
	if (len > 0) {
		memcpy(out + WICED_HCI_HDR_LEN, payload, len);
	}
	return total;
}

void wiced_hci_parser_init(struct wiced_hci_parser *p)
{
	memset(p, 0, sizeof(*p));
	p->state = PARSE_SYNC;
}

static void emit_frame(struct wiced_hci_parser *p, wiced_hci_frame_cb cb, void *ctx)
{
	p->frames++;
	if (cb != NULL) {
		cb(ctx, &p->frame);
	}
	p->state = PARSE_SYNC;
	p->hdr_pos = 0;
	p->rx_pos = 0;
}

void wiced_hci_parser_feed(struct wiced_hci_parser *p, const uint8_t *data,
			   size_t len, wiced_hci_frame_cb cb, void *ctx)
{
	for (size_t i = 0; i < len; i++) {
		uint8_t b = data[i];

		switch (p->state) {
		case PARSE_SYNC:
			if (b == WICED_HCI_PKT_TYPE) {
				p->hdr[0] = b;
				p->hdr_pos = 1;
				p->state = PARSE_HDR;
			} else {
				p->junk_bytes++;
			}
			break;

		case PARSE_HDR:
			p->hdr[p->hdr_pos++] = b;
			if (p->hdr_pos == WICED_HCI_HDR_LEN) {
				p->frame.opcode = (uint16_t)p->hdr[1] |
						  ((uint16_t)p->hdr[2] << 8);
				p->frame.len = (uint16_t)p->hdr[3] |
					       ((uint16_t)p->hdr[4] << 8);
				p->frame.stored = 0;
				p->frame.truncated = false;
				p->rx_pos = 0;
				if (p->frame.len == 0) {
					emit_frame(p, cb, ctx);
				} else {
					p->state = PARSE_PAYLOAD;
				}
			}
			break;

		case PARSE_PAYLOAD:
			if (p->rx_pos < WICED_HCI_MAX_PAYLOAD) {
				p->frame.payload[p->rx_pos] = b;
				p->frame.stored++;
			} else {
				p->frame.truncated = true;
			}
			p->rx_pos++;
			if (p->rx_pos == p->frame.len) {
				emit_frame(p, cb, ctx);
			}
			break;

		default:
			p->state = PARSE_SYNC;
			break;
		}
	}
}

bool wiced_hci_raw_is_blocked(const uint8_t *buf, size_t len)
{
	if (buf == NULL || len == 0) {
		return true;
	}

	/*
	 * Standard HCI Command packet (0x01, op_lo, op_hi, ...):
	 * Block all Broadcom/Cypress Vendor-Specific HCI commands (OGF 0x3F,
	 * opcodes 0xFC00..0xFFFF). This covers DOWNLOAD_MINIDRIVER (0xFC2E),
	 * WRITE_RAM (0xFC4C), LAUNCH_RAM (0xFC4E), CHIP_ERASE (0xFFCE),
	 * and any other flash/RAM download commands.
	 */
	if (buf[0] == 0x01u) {
		if (len < 3) {
			return true;
		}
		uint16_t hci_op = (uint16_t)buf[1] | ((uint16_t)buf[2] << 8);

		if ((hci_op & 0xFC00u) == 0xFC00u) {
			return true;
		}
		return false;
	}

	/*
	 * WICED HCI-Control packet (0x19, op_lo, op_hi, len_lo, len_hi, ...):
	 * Block commands that alter persistent NVRAM or local BD_ADDR.
	 */
	if (buf[0] == WICED_HCI_PKT_TYPE && len >= 3) {
		uint16_t op = (uint16_t)buf[1] | ((uint16_t)buf[2] << 8);

		switch (op) {
		case WICED_CMD_SET_LOCAL_BDA:
		case WICED_CMD_PUSH_NVRAM_DATA:
		case WICED_CMD_DELETE_NVRAM_DATA:
			return true;
		default:
			return false;
		}
	}

	return false;
}

static int hex_nibble(char c)
{
	if (c >= '0' && c <= '9') {
		return c - '0';
	}
	if (c >= 'a' && c <= 'f') {
		return c - 'a' + 10;
	}
	if (c >= 'A' && c <= 'F') {
		return c - 'A' + 10;
	}
	return -1;
}

bool wiced_hci_parse_bda(const char *str, uint8_t bda_le[6])
{
	if (str == NULL || bda_le == NULL) {
		return false;
	}

	uint8_t msb[6];
	size_t i = 0;

	for (int octet = 0; octet < 6; octet++) {
		int hi = hex_nibble(str[i]);
		int lo = (hi >= 0) ? hex_nibble(str[i + 1]) : -1;

		if (hi < 0 || lo < 0) {
			return false;
		}
		msb[octet] = (uint8_t)((hi << 4) | lo);
		i += 2;
		if (octet < 5) {
			if (str[i] != ':' && str[i] != '-') {
				return false;
			}
			i++;
		}
	}
	if (str[i] != '\0') {
		return false;
	}

	for (int octet = 0; octet < 6; octet++) {
		bda_le[octet] = msb[5 - octet];
	}
	return true;
}

int wiced_hci_parse_hex(const char *str, uint8_t *out, size_t max_len)
{
	if (str == NULL || out == NULL) {
		return -1;
	}

	size_t slen = strlen(str);

	if (slen == 0 || (slen & 1u) != 0) {
		return -1;
	}

	size_t nbytes = slen / 2;

	if (nbytes > max_len) {
		return -1;
	}

	for (size_t i = 0; i < nbytes; i++) {
		int hi = hex_nibble(str[i * 2]);
		int lo = hex_nibble(str[i * 2 + 1]);

		if (hi < 0 || lo < 0) {
			return -1;
		}
		out[i] = (uint8_t)((hi << 4) | lo);
	}
	return (int)nbytes;
}

bool wiced_hci_eir_name(const uint8_t *eir, size_t eir_len,
			char *out, size_t out_cap)
{
	if (eir == NULL || out == NULL || out_cap == 0) {
		return false;
	}

	size_t pos = 0;

	while (pos < eir_len) {
		uint8_t flen = eir[pos];

		if (flen == 0 || pos + 1 + flen > eir_len) {
			break;
		}
		uint8_t type = eir[pos + 1];

		if (type == 0x09u || type == 0x08u) {
			size_t n = (size_t)(flen - 1);

			if (n >= out_cap) {
				n = out_cap - 1;
			}
			for (size_t j = 0; j < n; j++) {
				uint8_t c = eir[pos + 2 + j];

				out[j] = (c >= 0x20u && c <= 0x7Eu) ? (char)c : '?';
			}
			out[n] = '\0';
			return true;
		}
		pos += 1u + flen;
	}

	out[0] = '\0';
	return false;
}

bool wiced_hci_cod_is_audio(uint32_t cod)
{
	uint32_t major_dev = (cod >> 8) & 0x1Fu;
	bool audio_svc = (cod & (1u << 21)) != 0;

	return major_dev == 0x04u || audio_svc;
}

const char *wiced_hci_evt_name(uint16_t opcode)
{
	switch (opcode) {
	case WICED_EVT_COMMAND_STATUS:		return "CMD_STATUS";
	case WICED_EVT_WICED_TRACE:		return "WICED_TRACE";
	case WICED_EVT_HCI_TRACE:		return "HCI_TRACE";
	case WICED_EVT_NVRAM_DATA:		return "NVRAM_DATA";
	case WICED_EVT_DEVICE_STARTED:		return "DEVICE_STARTED";
	case WICED_EVT_INQUIRY_RESULT:		return "INQUIRY_RESULT";
	case WICED_EVT_INQUIRY_COMPLETE:	return "INQUIRY_COMPLETE";
	case WICED_EVT_PAIRING_COMPLETE:	return "PAIRING_COMPLETE";
	case WICED_EVT_ENCRYPTION_CHANGED:	return "ENCRYPTION_CHANGED";
	case WICED_EVT_CONNECTED_DEVICE_NAME:	return "DEVICE_NAME";
	case WICED_EVT_USER_CONFIRMATION:	return "USER_CONFIRMATION";
	case WICED_EVT_DEVICE_ERROR:		return "DEVICE_ERROR";
	case WICED_EVT_READ_LOCAL_BDA:		return "READ_LOCAL_BDA";
	case WICED_EVT_CONNECTION_STATUS:	return "CONNECTION_STATUS";
	case WICED_EVT_AUDIO_COMMAND_STATUS:	return "AUDIO_CMD_STATUS";
	case WICED_EVT_AUDIO_CONNECTED:		return "AUDIO_CONNECTED";
	case WICED_EVT_AUDIO_SERVICE_NOT_FOUND:	return "AUDIO_NO_SERVICE";
	case WICED_EVT_AUDIO_CONNECTION_FAILED:	return "AUDIO_CONN_FAILED";
	case WICED_EVT_AUDIO_DISCONNECTED:	return "AUDIO_DISCONNECTED";
	case WICED_EVT_AUDIO_REQUEST_DATA:	return "AUDIO_REQ_DATA";
	case WICED_EVT_AUDIO_STARTED:		return "AUDIO_STARTED";
	case WICED_EVT_AUDIO_STOPPED:		return "AUDIO_STOPPED";
	case WICED_EVT_AUDIO_SINK_COMMAND_STATUS: return "SINK_CMD_STATUS";
	case WICED_EVT_AUDIO_SINK_CONNECTED:	return "SINK_CONNECTED";
	case WICED_EVT_AUDIO_SINK_DISCONNECTED:	return "SINK_DISCONNECTED";
	case WICED_EVT_AUDIO_SINK_STARTED:	return "SINK_STARTED";
	case WICED_EVT_AUDIO_SINK_STOPPED:	return "SINK_STOPPED";
	case WICED_EVT_MISC_PING_REPLY:		return "PING_REPLY";
	case WICED_EVT_MISC_VERSION:		return "VERSION";
	default:				return "EVT";
	}
}

const char *wiced_hci_group_name(uint8_t group)
{
	switch (group) {
	case WICED_GRP_DEVICE:		return "DEVICE";
	case WICED_GRP_LE:		return "LE";
	case WICED_GRP_GATT:		return "GATT";
	case WICED_GRP_HF:		return "HF";
	case WICED_GRP_SPP:		return "SPP";
	case WICED_GRP_AUDIO:		return "AUDIO_SRC";
	case WICED_GRP_HIDD:		return "HIDD";
	case WICED_GRP_AVRC_TARGET:	return "AVRC_TG";
	case WICED_GRP_AVRC_CONTROLLER:	return "AVRC_CT";
	case WICED_GRP_AUDIO_SINK:	return "AUDIO_SINK";
	case WICED_GRP_MISC:		return "MISC";
	default:			return NULL;
	}
}

const char *wiced_hci_status_name(uint8_t status)
{
	switch (status) {
	case 0:  return "SUCCESS";
	case 1:  return "IN_PROGRESS";
	case 2:  return "ALREADY_CONNECTED";
	case 3:  return "NOT_CONNECTED";
	case 4:  return "BAD_HANDLE";
	case 5:  return "WRONG_STATE";
	case 6:  return "INVALID_ARGS";
	case 7:  return "FAILED";
	case 8:  return "UNKNOWN_GROUP";
	case 9:  return "UNKNOWN_COMMAND";
	case 10: return "NOT_REGISTERED";
	case 11: return "OUT_OF_MEMORY";
	case 12: return "DISALLOWED";
	default: return "STATUS";
	}
}
