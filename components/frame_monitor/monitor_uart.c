#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "esp_timer.h"
#include "monitor_priv.h"

#if CONFIG_FRAME_MONITOR_OUT_UART0
#include "hal/uart_ll.h"
#include "soc/uart_struct.h"
#elif CONFIG_FRAME_MONITOR_OUT_UART1
#include "driver/uart.h"
#include "hal/uart_ll.h"
#include "soc/uart_struct.h"
#elif CONFIG_FRAME_MONITOR_OUT_USB_SERIAL_JTAG
#include "hal/usb_serial_jtag_ll.h"
#endif

/* ---- Tiny zero-stdio formatters (low stack usage for IDLE0) ---- */
static char *fmt_str(char *p, const char *s)
{
    while (*s) {
        *p++ = *s++;
    }
    return p;
}

static char *fmt_u64(char *p, uint64_t v)
{
    char tmp[20];
    int n = 0;
    do {
        tmp[n++] = (char)('0' + (v % 10U));
        v /= 10U;
    } while (v != 0U);
    while (n > 0) {
        *p++ = tmp[--n];
    }
    return p;
}

static char *fmt_i64(char *p, int64_t v)
{
    if (v < 0) {
        *p++ = '-';
        return fmt_u64(p, (uint64_t)(-(v + 1)) + 1U);
    }
    return fmt_u64(p, (uint64_t)v);
}

/* ---- Hardware non-blocking TX backend ---- */
static size_t hw_tx_avail(void)
{
#if CONFIG_FRAME_MONITOR_OUT_UART0
    return (size_t)uart_ll_get_txfifo_len(&UART0);
#elif CONFIG_FRAME_MONITOR_OUT_UART1
    return (size_t)uart_ll_get_txfifo_len(&UART1);
#elif CONFIG_FRAME_MONITOR_OUT_USB_SERIAL_JTAG
    /* Write <= 63 bytes per packet so wr_done always commits a short USB packet */
    return usb_serial_jtag_ll_txfifo_writable() ? 63U : 0U;
#else
    return 0U;
#endif
}

static size_t hw_tx_write(const uint8_t *buf, size_t len)
{
    if (len == 0U) {
        return 0U;
    }
#if CONFIG_FRAME_MONITOR_OUT_UART0
    size_t avail = (size_t)uart_ll_get_txfifo_len(&UART0);
    if (avail == 0U) {
        return 0U;
    }
    size_t n = len < avail ? len : avail;
    uart_ll_write_txfifo(&UART0, buf, (uint32_t)n);
    return n;
#elif CONFIG_FRAME_MONITOR_OUT_UART1
    size_t avail = (size_t)uart_ll_get_txfifo_len(&UART1);
    if (avail == 0U) {
        return 0U;
    }
    size_t n = len < avail ? len : avail;
    uart_ll_write_txfifo(&UART1, buf, (uint32_t)n);
    return n;
#elif CONFIG_FRAME_MONITOR_OUT_USB_SERIAL_JTAG
    if (!usb_serial_jtag_ll_txfifo_writable()) {
        return 0U;
    }
    size_t n = len < 63U ? len : 63U;
    int wrote = usb_serial_jtag_ll_write_txfifo(buf, (uint32_t)n);
    if (wrote > 0) {
        usb_serial_jtag_ll_txfifo_flush();
        return (size_t)wrote;
    }
    return 0U;
#else
    (void)buf;
    return 0U;
#endif
}

/* ---- Streaming chunked drain state machine (single consumer: IDLE0) ---- */
typedef enum {
    TX_IDLE = 0,
    TX_BUF_ONLY,     /* Sending banner or @STAT from s_buf */
    TX_FRAME_HDR,    /* Sending @F header from s_buf */
    TX_FRAME_HEX,    /* Streaming hex payload + '\n' from s_cur_slot */
} tx_state_t;

static tx_state_t s_state;
static char s_buf[128];
static size_t s_buf_pos;
static size_t s_buf_len;

static fm_slot_t *s_cur_slot;
static unsigned s_cur_tail;
static uint32_t s_frame_pos;

static int64_t s_next_stat_us;
static uint32_t s_last_drops;
static bool s_banner_pending;
static uint32_t s_banner_mhz;
static uint32_t s_banner_cyc;

#if CONFIG_FRAME_MONITOR_OUT_USB_SERIAL_JTAG
static int64_t s_usj_stall_us;
static bool s_need_clean_nl;
#endif

static const char s_hex[] = "0123456789abcdef";

esp_err_t fm_out_init(uint32_t cpu_mhz, uint32_t cyctest_cycles)
{
    s_state = TX_IDLE;
    s_buf_pos = 0U;
    s_buf_len = 0U;
    s_cur_slot = NULL;
    s_cur_tail = 0U;
    s_frame_pos = 0U;
    s_next_stat_us = 0;
    s_last_drops = 0U;
    s_banner_mhz = cpu_mhz;
    s_banner_cyc = cyctest_cycles;
    s_banner_pending = true;
#if CONFIG_FRAME_MONITOR_OUT_USB_SERIAL_JTAG
    s_usj_stall_us = 0;
    s_need_clean_nl = false;
#endif

#if CONFIG_FRAME_MONITOR_OUT_UART1
    const uart_config_t cfg = {
        .baud_rate = CONFIG_FRAME_MONITOR_UART1_BAUDRATE,
        .data_bits = UART_DATA_8_BITS,
        .parity    = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    esp_err_t err = uart_param_config(UART_NUM_1, &cfg);
    if (err != ESP_OK) {
        return err;
    }
    err = uart_set_pin(UART_NUM_1, CONFIG_FRAME_MONITOR_UART1_TX_GPIO,
                       UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    if (err != ESP_OK) {
        return err;
    }
    uart_ll_txfifo_rst(&UART1);
#endif
    return ESP_OK;
}

void fm_out_deinit(void)
{
    s_state = TX_IDLE;
    s_cur_slot = NULL;
    s_banner_pending = false;
}

static void start_banner(void)
{
    char *p = s_buf;
    p = fmt_str(p, "\n@BEGIN,");
    p = fmt_u64(p, s_banner_mhz);
    p = fmt_str(p, "\n@CYCTEST,");
    p = fmt_u64(p, s_banner_cyc);
    if (s_banner_cyc == 0U) {
        p = fmt_str(p, "\n@WARN,cycle counter khong chay");
    }
    *p++ = '\n';
    s_buf_pos = 0U;
    s_buf_len = (size_t)(p - s_buf);
    s_state = TX_BUF_ONLY;
    s_banner_pending = false;
}

static void start_stat(int64_t now, uint32_t cur_drops)
{
    char *p = s_buf;
#if CONFIG_FRAME_MONITOR_OUT_USB_SERIAL_JTAG
    if (s_need_clean_nl) {
        *p++ = '\n';
        s_need_clean_nl = false;
    }
#endif
    p = fmt_str(p, "@STAT,");
    p = fmt_i64(p, now);
    *p++ = ',';
    p = fmt_u64(p, cur_drops);
    *p++ = ',';
    *p++ = '\n';
    s_buf_pos = 0U;
    s_buf_len = (size_t)(p - s_buf);
    s_state = TX_BUF_ONLY;
    s_last_drops = cur_drops;
    s_next_stat_us = now + FM_STAT_US;
}

static void start_frame(fm_slot_t *s, unsigned tail_idx)
{
    char *p = s_buf;
#if CONFIG_FRAME_MONITOR_OUT_USB_SERIAL_JTAG
    if (s_need_clean_nl) {
        *p++ = '\n';
        s_need_clean_nl = false;
    }
#endif
    p = fmt_str(p, "@F,");
    p = fmt_u64(p, tail_idx);
    *p++ = ',';
    p = fmt_u64(p, s->src);
    *p++ = ',';
    p = fmt_i64(p, s->t_us);
    *p++ = ',';
    p = fmt_u64(p, s->c0);
    *p++ = ',';
    p = fmt_u64(p, s->c1);
    *p++ = ',';
    p = fmt_u64(p, s->orig_len);
    *p++ = ',';
    p = fmt_u64(p, s->cap_len);
    *p++ = ',';
    s_buf_pos = 0U;
    s_buf_len = (size_t)(p - s_buf);
    s_cur_slot = s;
    s_cur_tail = tail_idx;
    s_frame_pos = 0U;
    s_state = TX_FRAME_HDR;
}

static bool handle_tx_busy(void)
{
#if CONFIG_FRAME_MONITOR_OUT_USB_SERIAL_JTAG
    int64_t now = esp_timer_get_time();
    if (s_usj_stall_us == 0) {
        s_usj_stall_us = now;
    }
    int64_t stalled = now - s_usj_stall_us;
    if (stalled >= 200000) {
        /* Host disconnected / port closed: drop stale half-line so ring never deadlocks */
        if (s_cur_slot != NULL) {
            fm_ring_consume(s_cur_slot, s_cur_tail);
            s_cur_slot = NULL;
        }
        s_state = TX_IDLE;
        s_need_clean_nl = true;
        s_usj_stall_us = now;
        return true;
    }
    /* Back off to WFI after 2 ms so unplugged USB does not spin CPU */
    return (stalled >= 2000);
#else
    /* UART HW TX shift register drains continuously (no HW flow control);
     * returning false lets IDLE0 keep feeding TWDT and push the next chunk as
     * soon as FIFO frees up, while remaining 100% preemptible by any task/ISR. */
    return false;
#endif
}

/*
 * FreeRTOS IDLE0 hook:
 *   return true  -> allow CPU to enter WFI (idle sleep until next interrupt)
 *   return false -> keep looping IDLE0 (still draining active TX without waiting a tick)
 */
bool fm_idle_hook(void)
{
    /* 1. Pick next unit of work if idle */
    if (s_state == TX_IDLE) {
        if (s_banner_pending) {
            start_banner();
        } else {
            int64_t now = esp_timer_get_time();
            uint32_t cur_drops = fm_ring_get_drops();
            if (cur_drops != s_last_drops || now >= s_next_stat_us) {
                start_stat(now, cur_drops);
            } else {
                unsigned tail_idx = 0U;
                fm_slot_t *s = fm_ring_peek(&tail_idx);
                if (s != NULL) {
                    start_frame(s, tail_idx);
                } else {
                    return true; /* Nothing pending -> allow WFI */
                }
            }
        }
    }

    /* 2. Check hardware FIFO space; never block */
    size_t avail = hw_tx_avail();
    if (avail == 0U) {
        return handle_tx_busy();
    }

#if CONFIG_FRAME_MONITOR_OUT_USB_SERIAL_JTAG
    s_usj_stall_us = 0;
#endif

    /* 3. Push one bounded chunk (<= FIFO free space, <= 64 bytes) */
    if (s_state == TX_BUF_ONLY || s_state == TX_FRAME_HDR) {
        size_t rem = s_buf_len - s_buf_pos;
        size_t chunk = rem < avail ? rem : avail;
        size_t wrote = hw_tx_write((const uint8_t *)(s_buf + s_buf_pos), chunk);
        if (wrote == 0U) {
            return handle_tx_busy();
        }
        s_buf_pos += wrote;
        if (s_buf_pos >= s_buf_len) {
            s_state = (s_state == TX_FRAME_HDR) ? TX_FRAME_HEX : TX_IDLE;
        }
        return false;
    }

    if (s_state == TX_FRAME_HEX) {
        /* Format at most 31 frame bytes (= 62 hex chars) + optional '\n' into s_buf */
        uint32_t rem_bytes = s_cur_slot->cap_len - s_frame_pos;
        size_t max_chars = avail < 63U ? avail : 63U;
        size_t nbytes = max_chars / 2U;
        if (nbytes > rem_bytes) {
            nbytes = rem_bytes;
        }

        char *p = s_buf;
        const uint8_t *src = s_cur_slot->frame + s_frame_pos;
        for (size_t i = 0; i < nbytes; i++) {
            uint8_t b = src[i];
            *p++ = s_hex[b >> 4];
            *p++ = s_hex[b & 0x0FU];
        }
        bool done_payload = (s_frame_pos + (uint32_t)nbytes) >= s_cur_slot->cap_len;
        bool wrote_nl = false;
        if (done_payload && (size_t)(p - s_buf) < max_chars) {
            *p++ = '\n';
            wrote_nl = true;
        }

        size_t to_send = (size_t)(p - s_buf);
        if (to_send == 0U) {
            /* Only 1 byte free in FIFO while needing 2 hex chars: retry on next idle pass */
            return handle_tx_busy();
        }

        size_t wrote = hw_tx_write((const uint8_t *)s_buf, to_send);
        if (wrote == 0U) {
            return handle_tx_busy();
        }

        if (wrote == to_send) {
            s_frame_pos += (uint32_t)nbytes;
            if (wrote_nl) {
                fm_ring_consume(s_cur_slot, s_cur_tail);
                s_cur_slot = NULL;
                s_state = TX_IDLE;
            }
        } else {
            /* Partial write (rare on UART/USJ since to_send <= avail): save remainder in s_buf */
            s_frame_pos += (uint32_t)nbytes;
            s_buf_pos = wrote;
            s_buf_len = to_send;
            if (wrote_nl) {
                fm_ring_consume(s_cur_slot, s_cur_tail);
                s_cur_slot = NULL;
                s_state = TX_BUF_ONLY;
            } else {
                s_state = TX_FRAME_HDR; /* Reuse TX_FRAME_HDR to finish s_buf then resume HEX */
            }
        }
        return false;
    }

    return true;
}
