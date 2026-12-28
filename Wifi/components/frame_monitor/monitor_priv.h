#pragma once

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_attr.h"
#include "esp_err.h"
#include "sdkconfig.h"

#define FM_SLOTS        (1U << CONFIG_FRAME_MONITOR_RING_SLOTS_LOG2)
#define FM_SLOT_MASK    (FM_SLOTS - 1U)
#define FM_SNAP_LEN     CONFIG_FRAME_MONITOR_SNAP_LEN
#define FM_STAT_US      ((int64_t)CONFIG_FRAME_MONITOR_STAT_INTERVAL_MS * 1000LL)

enum {
    FM_SRC_TX     = 0,
    FM_SRC_TX_REF = 1,
    FM_SRC_RX     = 2,
};

typedef struct {
    atomic_uint ready;
    uint8_t src;
    uint32_t orig_len;
    uint32_t cap_len;
    uint32_t c0;
    uint32_t c1;
    int64_t t_us;
    uint8_t frame[FM_SNAP_LEN];
} fm_slot_t;

extern atomic_bool g_fm_capture_enabled;

/* Ring buffer API (monitor_ring.c) */
void fm_ring_reset(void);
void fm_ring_push(uint8_t src, const void *buf, size_t len, uint32_t c0);
fm_slot_t *fm_ring_peek(unsigned *out_tail);
void fm_ring_consume(fm_slot_t *slot, unsigned tail_idx);
uint32_t fm_ring_get_drops(void);

/* Output & IDLE0 hook API (monitor_uart.c) */
esp_err_t fm_out_init(uint32_t cpu_mhz, uint32_t cyctest_cycles);
void fm_out_deinit(void);
bool fm_idle_hook(void);
