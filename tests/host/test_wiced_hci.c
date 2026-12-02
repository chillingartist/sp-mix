/*
 * SPDX-License-Identifier: MIT
 */

#include <string.h>

#include "test.h"
#include "wiced_hci.h"

struct capture {
	int count;
	struct wiced_hci_frame last;
};

static void on_frame(void *ctx, const struct wiced_hci_frame *f)
{
	struct capture *c = ctx;

	c->count++;
	c->last = *f;
}

TEST(test_wiced_hci_encode_and_parse)
{
	uint8_t wire[32];
	const uint8_t payload[] = { 0x11, 0x22, 0x33 };
	size_t n = wiced_hci_encode(WICED_CMD_AUDIO_CONNECT, payload, 3, wire, sizeof(wire));

	CHECK(n == 8);
	CHECK(wire[0] == 0x19);
	CHECK(wire[1] == 0x01 && wire[2] == 0x05);
	CHECK(wire[3] == 0x03 && wire[4] == 0x00);
	CHECK(wire[5] == 0x11 && wire[6] == 0x22 && wire[7] == 0x33);

	/* Buffer too small */
	CHECK(wiced_hci_encode(WICED_CMD_MISC_GET_VERSION, NULL, 0, wire, 4) == 0);

	/* Feed byte-by-byte with leading junk */
	struct wiced_hci_parser p;
	struct capture cap = { 0 };
	const uint8_t junk[] = { 0x00, 0xAA, 0xFF };

	wiced_hci_parser_init(&p);
	wiced_hci_parser_feed(&p, junk, sizeof(junk), on_frame, &cap);
	CHECK(cap.count == 0 && p.junk_bytes == 3);

	for (size_t i = 0; i < n; i++) {
		wiced_hci_parser_feed(&p, &wire[i], 1, on_frame, &cap);
	}
	CHECK(cap.count == 1);
	CHECK(cap.last.opcode == WICED_CMD_AUDIO_CONNECT);
	CHECK(cap.last.len == 3 && cap.last.stored == 3 && !cap.last.truncated);
	CHECK(memcmp(cap.last.payload, payload, 3) == 0);

	/* Zero-length frame followed immediately by another frame */
	uint8_t two[12];
	size_t n1 = wiced_hci_encode(WICED_EVT_DEVICE_STARTED, NULL, 0, two, sizeof(two));
	uint8_t st = 0x00;
	size_t n2 = wiced_hci_encode(WICED_EVT_COMMAND_STATUS, &st, 1, two + n1, sizeof(two) - n1);

	wiced_hci_parser_feed(&p, two, n1 + n2, on_frame, &cap);
	CHECK(cap.count == 3);
	CHECK(cap.last.opcode == WICED_EVT_COMMAND_STATUS);
	CHECK(cap.last.len == 1 && cap.last.payload[0] == 0x00);
}

TEST(test_wiced_hci_truncation)
{
	struct wiced_hci_parser p;
	struct capture cap = { 0 };
	uint8_t hdr[5] = { 0x19, 0x02, 0x00, 0x10, 0x01 }; /* len = 272 > 256 */
	uint8_t body[272];

	memset(body, 0x5A, sizeof(body));
	wiced_hci_parser_init(&p);
	wiced_hci_parser_feed(&p, hdr, sizeof(hdr), on_frame, &cap);
	wiced_hci_parser_feed(&p, body, sizeof(body), on_frame, &cap);

	CHECK(cap.count == 1);
	CHECK(cap.last.len == 272);
	CHECK(cap.last.stored == WICED_HCI_MAX_PAYLOAD);
	CHECK(cap.last.truncated);

	/* Parser recovers cleanly for the next frame */
	uint8_t next[5];
	size_t n = wiced_hci_encode(WICED_EVT_INQUIRY_COMPLETE, NULL, 0, next, sizeof(next));

	wiced_hci_parser_feed(&p, next, n, on_frame, &cap);
	CHECK(cap.count == 2 && cap.last.opcode == WICED_EVT_INQUIRY_COMPLETE);
}

TEST(test_wiced_hci_safety_filter)
{
	/* Blocked: Broadcom/Cypress vendor HCI commands (download / erase) */
	const uint8_t chip_erase[] = { 0x01, 0xCE, 0xFF, 0x00 };
	const uint8_t write_ram[] = { 0x01, 0x4C, 0xFC, 0x04, 0, 0, 0, 0 };
	const uint8_t launch_ram[] = { 0x01, 0x4E, 0xFC, 0x04, 0, 0, 0, 0 };
	const uint8_t dl_mini[] = { 0x01, 0x2E, 0xFC, 0x00 };
	const uint8_t hci_short[] = { 0x01, 0x03 };

	CHECK(wiced_hci_raw_is_blocked(chip_erase, sizeof(chip_erase)));
	CHECK(wiced_hci_raw_is_blocked(write_ram, sizeof(write_ram)));
	CHECK(wiced_hci_raw_is_blocked(launch_ram, sizeof(launch_ram)));
	CHECK(wiced_hci_raw_is_blocked(dl_mini, sizeof(dl_mini)));
	CHECK(wiced_hci_raw_is_blocked(hci_short, sizeof(hci_short)));
	CHECK(wiced_hci_raw_is_blocked(NULL, 0));

	/* Blocked: WICED commands that alter NVRAM / BD_ADDR */
	uint8_t buf[16];
	size_t n;

	n = wiced_hci_encode(WICED_CMD_SET_LOCAL_BDA, (const uint8_t *)"123456", 6, buf, sizeof(buf));
	CHECK(wiced_hci_raw_is_blocked(buf, n));
	n = wiced_hci_encode(WICED_CMD_PUSH_NVRAM_DATA, NULL, 0, buf, sizeof(buf));
	CHECK(wiced_hci_raw_is_blocked(buf, n));
	n = wiced_hci_encode(WICED_CMD_DELETE_NVRAM_DATA, NULL, 0, buf, sizeof(buf));
	CHECK(wiced_hci_raw_is_blocked(buf, n));

	/* Allowed: standard HCI Reset (0x0C03) and WICED read/control commands */
	const uint8_t hci_reset[] = { 0x01, 0x03, 0x0C, 0x00 };

	CHECK(!wiced_hci_raw_is_blocked(hci_reset, sizeof(hci_reset)));
	n = wiced_hci_encode(WICED_CMD_MISC_GET_VERSION, NULL, 0, buf, sizeof(buf));
	CHECK(!wiced_hci_raw_is_blocked(buf, n));
	n = wiced_hci_encode(WICED_CMD_READ_LOCAL_BDA, NULL, 0, buf, sizeof(buf));
	CHECK(!wiced_hci_raw_is_blocked(buf, n));
}

TEST(test_wiced_hci_helpers)
{
	uint8_t bda[6];

	CHECK(wiced_hci_parse_bda("AA:BB:CC:11:22:33", bda));
	CHECK(bda[0] == 0x33 && bda[1] == 0x22 && bda[2] == 0x11 &&
	      bda[3] == 0xCC && bda[4] == 0xBB && bda[5] == 0xAA);
	CHECK(wiced_hci_parse_bda("01-23-45-67-89-ab", bda));
	CHECK(bda[0] == 0xAB && bda[5] == 0x01);
	CHECK(!wiced_hci_parse_bda("AA:BB:CC:11:22", bda));
	CHECK(!wiced_hci_parse_bda("AA:BB:CC:11:22:GG", bda));
	CHECK(!wiced_hci_parse_bda("AA:BB:CC:11:22:33:44", bda));

	uint8_t hex[8];
	int hlen = wiced_hci_parse_hex("1902ff0000", hex, sizeof(hex));

	CHECK(hlen == 5 && hex[0] == 0x19 && hex[1] == 0x02 && hex[2] == 0xFF);
	CHECK(wiced_hci_parse_hex("190", hex, sizeof(hex)) == -1);
	CHECK(wiced_hci_parse_hex("19zz", hex, sizeof(hex)) == -1);
	CHECK(wiced_hci_parse_hex("", hex, sizeof(hex)) == -1);

	const uint8_t eir[] = {
		0x02, 0x01, 0x06,
		0x08, 0x09, 'A', 'i', 'r', 'P', 'o', 'd', 's',
		0x00,
	};
	char name[32];

	CHECK(wiced_hci_eir_name(eir, sizeof(eir), name, sizeof(name)));
	CHECK(strcmp(name, "AirPods") == 0);
	CHECK(!wiced_hci_eir_name(eir, 3, name, sizeof(name)));

	/* Galaxy Buds Live (audio) vs Redmi monitor (computer) */
	CHECK(wiced_hci_cod_is_audio(0x240404u));
	CHECK(wiced_hci_cod_is_audio(0x200418u));
	CHECK(!wiced_hci_cod_is_audio(0x0a0110u));
	CHECK(!wiced_hci_cod_is_audio(0x000000u));
}
