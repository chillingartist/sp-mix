/*
 * SPDX-License-Identifier: MIT
 *
 * Scene and settings storage in the internal flash (NVS, storage_partition).
 * Writes run on a low priority work queue; callers decide when writing is
 * allowed (never while audio streams: erasing stalls the CPU).
 */

#ifndef SP1M_STORE_H_
#define SP1M_STORE_H_

#include <stdbool.h>
#include <stdint.h>

#include "scene.h"

int store_init(void);

/* Returns false when nothing valid is stored. */
bool store_load(struct persist *out);

/* Queue a write of @p; @gen comes back through store_take_done(). */
void store_request(const struct persist *p, uint32_t gen);

/* A write finished since the last call: its gen, true on success. */
bool store_take_done(uint32_t *gen, bool *ok);

bool store_busy(void);

/* Synchronous write, for the power-off path. */
int store_save_now(const struct persist *p);

#if defined(CONFIG_SP1M_BT)
#define BT_PERSIST_MAGIC	0xB7u
#define BT_NVRAM_MAX		256u

struct bt_persist {
	uint8_t magic;
	uint8_t enabled;		/* 1 = auto-enable and reconnect at boot */
	uint8_t has_peer;		/* 1 = peer_bda_le is valid */
	uint8_t reserved;
	uint8_t peer_bda_le[6];		/* wire order (LSB first) */
	uint16_t nvram_len;		/* bytes valid in nvram[] */
	uint8_t nvram[BT_NVRAM_MAX];	/* module NVRAM_DATA chunk (id + keys) */
};

bool store_bt_load(struct bt_persist *out);
void store_bt_request(const struct bt_persist *p);
int store_bt_save_now(const struct bt_persist *p);
#endif

#endif /* SP1M_STORE_H_ */
