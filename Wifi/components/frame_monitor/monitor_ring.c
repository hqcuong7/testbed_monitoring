#include <string.h>
#include "esp_cpu.h"
#include "esp_timer.h"
#include "monitor_priv.h"

_Static_assert((FM_SLOTS & (FM_SLOTS - 1U)) == 0U, "FM_SLOTS must be power of 2");

static fm_slot_t s_ring[FM_SLOTS];
static atomic_uint s_head;
static atomic_uint s_tail;
static atomic_uint s_drops;

void fm_ring_reset(void)
{
    for (unsigned i = 0; i < FM_SLOTS; i++) {
        atomic_store_explicit(&s_ring[i].ready, 0U, memory_order_relaxed);
    }
    atomic_store_explicit(&s_head, 0U, memory_order_relaxed);
    atomic_store_explicit(&s_tail, 0U, memory_order_relaxed);
    atomic_store_explicit(&s_drops, 0U, memory_order_release);
}

void IRAM_ATTR fm_ring_push(uint8_t src, const void *buf, size_t len, uint32_t c0)
{
    if (buf == NULL) {
        return;
    }

    unsigned h = atomic_load_explicit(&s_head, memory_order_relaxed);
    do {
        if ((h - atomic_load_explicit(&s_tail, memory_order_acquire)) >= FM_SLOTS) {
            atomic_fetch_add_explicit(&s_drops, 1U, memory_order_relaxed);
            return;
        }
    } while (!atomic_compare_exchange_weak_explicit(
        &s_head, &h, h + 1U, memory_order_acq_rel, memory_order_relaxed));

    fm_slot_t *s = &s_ring[h & FM_SLOT_MASK];
    s->src = src;
    s->orig_len = (uint32_t)len;
    s->cap_len = len < FM_SNAP_LEN ? (uint32_t)len : (uint32_t)FM_SNAP_LEN;
    s->t_us = esp_timer_get_time();
    memcpy(s->frame, buf, s->cap_len);
    uint32_t c1 = esp_cpu_get_cycle_count();
    s->c0 = c0;
    s->c1 = c1;
    atomic_store_explicit(&s->ready, 1U, memory_order_release);
}

fm_slot_t *fm_ring_peek(unsigned *out_tail)
{
    unsigned t = atomic_load_explicit(&s_tail, memory_order_relaxed);
    if (t == atomic_load_explicit(&s_head, memory_order_acquire)) {
        return NULL;
    }
    fm_slot_t *s = &s_ring[t & FM_SLOT_MASK];
    if (!atomic_load_explicit(&s->ready, memory_order_acquire)) {
        return NULL;
    }
    *out_tail = t;
    return s;
}

void fm_ring_consume(fm_slot_t *slot, unsigned tail_idx)
{
    atomic_store_explicit(&slot->ready, 0U, memory_order_release);
    atomic_store_explicit(&s_tail, tail_idx + 1U, memory_order_release);
}

uint32_t fm_ring_get_drops(void)
{
    return (uint32_t)atomic_load_explicit(&s_drops, memory_order_relaxed);
}
