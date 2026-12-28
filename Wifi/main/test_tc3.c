/* TC3: Kiem thu TX va RX dan xen lien tuc (Simultaneous TX + RX + Monitoring)
 * Khong sua main/main.c — chuyen doi file build trong main/CMakeLists.txt.
 *
 * Muc tieu TC3:
 *  - ESP32-C6 vua TX UDP lien tuc (TC3_TX_GAP_MS), vua RX UDP tu PC (bench.py).
 *  - Theo doi dong thoi:
 *      @F    : frame TX/RX bat duoc tai ranh gioi netif <-> Wi-Fi driver
 *      @STAT : drops cua ring buffer + IP
 *      @TC3  : bo dem tang ung dung (tx_app, rx_app, rx_seq_gaps, ring_drops)
 *  - Co tuy chon TC3_HOOK_RX_DELAY_US & TC3_HOOK_CRITICAL de mo phong
 *    truong hop hook RX bi keo dai hoac nam trong vung tat ngat.
 */
#include <inttypes.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "esp_attr.h"
#include "esp_cpu.h"
#include "esp_event.h"
#include "esp_freertos_hooks.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"

/* ---- Cau hinh ---- */
#define WIFI_SSID             "hqc's phone"
#define WIFI_PASS             "hqcuong307"
#define PC_IP                 "10.162.162.5"
#define PC_PORT               5000
#define ESP_PORT              5001
#define PAYLOAD               128

/* Tham so TC3 */
#define TC3_TX_GAP_MS         20    /* 50 pkt/s TX tu ESP de dan xen day dac voi RX */
#define TC3_HOOK_RX_DELAY_US  0     /* >0 de keo dai thoi gian monitoring RX (us) */
#define TC3_HOOK_CRITICAL     0     /* 1 = boc delay trong critical section (gia lap ISR) */

#define FRAME_MAX             1536
#define SLOTS                 32    /* phai la luy thua cua 2 */
#define WRAP_TX_BY_REF        1

#define REQUIRE(cond) do { if (!(cond)) { \
    printf("@ERR,%s:%d,%s\n", __FILE__, __LINE__, #cond); \
    vTaskDelay(pdMS_TO_TICKS(100)); abort(); } } while (0)

_Static_assert((SLOTS & (SLOTS - 1)) == 0, "SLOTS must be power of 2");

enum { SRC_TX = 0, SRC_TX_REF = 1, SRC_RX = 2 };

typedef struct {
    atomic_uint ready;
    uint8_t src;
    uint32_t orig_len, cap_len;
    uint32_t c0, c1;
    int64_t t_us;
    uint8_t frame[FRAME_MAX];
} slot_t;

static slot_t ring[SLOTS];
static atomic_uint head;
static atomic_uint tail;
static atomic_uint drops;
static char ip_str[16];
static atomic_bool ip_ready;

/* Bo dem tang ung dung cho TC3 */
static atomic_uint tc3_tx_app;
static atomic_uint tc3_rx_app;
static atomic_uint tc3_rx_gaps;

#if TC3_HOOK_CRITICAL
static portMUX_TYPE tc3_mux = portMUX_INITIALIZER_UNLOCKED;
#endif

static IRAM_ATTR void capture(uint8_t src, const void *buf, size_t len, uint32_t c0) {
#if TC3_HOOK_RX_DELAY_US > 0
    if (src == SRC_RX) {
#if TC3_HOOK_CRITICAL
        portENTER_CRITICAL(&tc3_mux);
#endif
        esp_rom_delay_us(TC3_HOOK_RX_DELAY_US);
#if TC3_HOOK_CRITICAL
        portEXIT_CRITICAL(&tc3_mux);
#endif
    }
#endif

    unsigned h = atomic_load(&head);
    do {
        if (h - atomic_load(&tail) >= SLOTS) {
            atomic_fetch_add(&drops, 1);
            return;
        }
    } while (!atomic_compare_exchange_weak(&head, &h, h + 1));

    slot_t *s = &ring[h % SLOTS];
    s->src = src;
    s->orig_len = (uint32_t)len;
    s->cap_len = len < FRAME_MAX ? (uint32_t)len : FRAME_MAX;
    s->t_us = esp_timer_get_time();
    memcpy(s->frame, buf, s->cap_len);
    uint32_t c1 = esp_cpu_get_cycle_count();
    s->c0 = c0;
    s->c1 = c1;
    atomic_store(&s->ready, 1);
}

/* ---- Cac ham wrap ---- */
esp_err_t __real_esp_wifi_internal_tx(wifi_interface_t ifx, void *buf, uint16_t len);
esp_err_t IRAM_ATTR __wrap_esp_wifi_internal_tx(wifi_interface_t ifx, void *buf, uint16_t len) {
    uint32_t c0 = esp_cpu_get_cycle_count();
    capture(SRC_TX, buf, len, c0);
    return __real_esp_wifi_internal_tx(ifx, buf, len);
}

#if WRAP_TX_BY_REF
esp_err_t __real_esp_wifi_internal_tx_by_ref(wifi_interface_t ifx, void *buf, size_t len, void *netstack_buf);
esp_err_t IRAM_ATTR __wrap_esp_wifi_internal_tx_by_ref(wifi_interface_t ifx, void *buf, size_t len, void *netstack_buf) {
    uint32_t c0 = esp_cpu_get_cycle_count();
    capture(SRC_TX_REF, buf, len, c0);
    return __real_esp_wifi_internal_tx_by_ref(ifx, buf, len, netstack_buf);
}
#endif

esp_err_t __real_esp_netif_receive(esp_netif_t *netif, void *buf, size_t len, void *eb);
esp_err_t IRAM_ATTR __wrap_esp_netif_receive(esp_netif_t *netif, void *buf, size_t len, void *eb) {
    uint32_t c0 = esp_cpu_get_cycle_count();
    capture(SRC_RX, buf, len, c0);
    return __real_esp_netif_receive(netif, buf, len, eb);
}

/* ---- Idle hook: in @F, @STAT va @TC3 khi CPU ranh ---- */
static bool monitor_idle_hook(void) {
    static char line[128 + 2 * FRAME_MAX];
    static const char hexd[] = "0123456789abcdef";
    static int64_t next_stat = 0;
    static unsigned last_drops = 0;
    static bool ip_announced = false;

    bool did_work = false;
    unsigned t = atomic_load(&tail);
    slot_t *s = &ring[t % SLOTS];
    if (t != atomic_load(&head) && atomic_load(&s->ready)) {
        int n = snprintf(line, 128, "@F,%u,%u,%" PRId64 ",%" PRIu32 ",%" PRIu32 ",%" PRIu32 ",%" PRIu32 ",",
                         t, (unsigned)s->src, s->t_us, s->c0, s->c1, s->orig_len, s->cap_len);
        if (n > 0 && n < 128) {
            char *p = line + n;
            for (uint32_t i = 0; i < s->cap_len; i++) {
                *p++ = hexd[s->frame[i] >> 4];
                *p++ = hexd[s->frame[i] & 15];
            }
            *p++ = '\n';
            fwrite(line, 1, (size_t)(p - line), stdout);
            fflush(stdout);
        }
        atomic_store(&s->ready, 0);
        atomic_store(&tail, t + 1);
        did_work = true;
    }

    int64_t now = esp_timer_get_time();
    unsigned cur_drops = atomic_load(&drops);
    bool has_ip = atomic_load_explicit(&ip_ready, memory_order_acquire);
    if (cur_drops != last_drops || now >= next_stat || (has_ip && !ip_announced)) {
        printf("@STAT,%" PRId64 ",%u,%s\n", now, cur_drops, has_ip ? ip_str : "");
        printf("@TC3,%" PRId64 ",%u,%u,%u,%u\n",
               now,
               atomic_load(&tc3_tx_app),
               atomic_load(&tc3_rx_app),
               atomic_load(&tc3_rx_gaps),
               cur_drops);
        fflush(stdout);
        last_drops = cur_drops;
        next_stat = now + 1000000;
        if (has_ip) {
            ip_announced = true;
        }
    }

    return !did_work;
}

/* ---- Wi-Fi ---- */
static EventGroupHandle_t got_ip;

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data) {
    if (base == WIFI_EVENT && (id == WIFI_EVENT_STA_START || id == WIFI_EVENT_STA_DISCONNECTED)) {
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        xEventGroupSetBits(got_ip, BIT0);
    }
}

static esp_netif_ip_info_t connect_wifi(void) {
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    got_ip = xEventGroupCreate();
    REQUIRE(got_ip != NULL);
    esp_netif_t *sta = esp_netif_create_default_wifi_sta();
    REQUIRE(sta != NULL);

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL));

    wifi_config_t wc = {0};
    strncpy((char *)wc.sta.ssid, WIFI_SSID, sizeof(wc.sta.ssid));
    strncpy((char *)wc.sta.password, WIFI_PASS, sizeof(wc.sta.password));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));

    EventBits_t bits = xEventGroupWaitBits(got_ip, BIT0, pdFALSE, pdTRUE, pdMS_TO_TICKS(60000));
    REQUIRE(bits & BIT0);

    esp_netif_ip_info_t ip;
    ESP_ERROR_CHECK(esp_netif_get_ip_info(sta, &ip));
    return ip;
}

/* ---- RX UDP: dem so goi va kiem tra thu tu seq tu PC ---- */
static void udp_rx_task(void *arg) {
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    REQUIRE(fd >= 0);
    struct sockaddr_in local = {.sin_family = AF_INET, .sin_port = htons(ESP_PORT),
                                .sin_addr.s_addr = htonl(INADDR_ANY)};
    int rc = bind(fd, (struct sockaddr *)&local, sizeof(local));
    REQUIRE(rc == 0);

    uint8_t buf[256];
    bool have_seq = false;
    uint32_t expected_seq = 0;

    for (;;) {
        ssize_t r = recvfrom(fd, buf, sizeof(buf), 0, NULL, NULL);
        if (r >= (ssize_t)sizeof(uint32_t)) {
            uint32_t seq = 0;
            memcpy(&seq, buf, sizeof(seq));
            if (have_seq && seq != expected_seq) {
                uint32_t gap = (seq > expected_seq) ? (seq - expected_seq) : 1;
                atomic_fetch_add(&tc3_rx_gaps, gap);
            }
            expected_seq = seq + 1;
            have_seq = true;
            atomic_fetch_add(&tc3_rx_app, 1);
        }
    }
}

void app_main(void) {
    esp_log_level_set("*", ESP_LOG_WARN);

    uint32_t a = esp_cpu_get_cycle_count();
    esp_rom_delay_us(100);
    uint32_t d = esp_cpu_get_cycle_count() - a;
    printf("@BEGIN,%d\n@CYCTEST,%" PRIu32 "\n", CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ, d);
    if (d == 0) printf("@WARN,cycle counter khong chay\n");

    ESP_ERROR_CHECK(esp_register_freertos_idle_hook(monitor_idle_hook));

    esp_netif_ip_info_t ip = connect_wifi();
    snprintf(ip_str, sizeof(ip_str), IPSTR, IP2STR(&ip.ip));
    atomic_store_explicit(&ip_ready, true, memory_order_release);

    xTaskCreate(udp_rx_task, "udp_rx", 4096, NULL, 5, NULL);

    struct sockaddr_in peer = {.sin_family = AF_INET, .sin_port = htons(PC_PORT)};
    REQUIRE(inet_pton(AF_INET, PC_IP, &peer.sin_addr) == 1);
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    REQUIRE(fd >= 0);

    for (uint32_t seq = 0;; seq++) {
        uint8_t data[PAYLOAD];
        memset(data, 0xA5, sizeof(data));
        memcpy(data, &seq, sizeof(seq));
        if (sendto(fd, data, sizeof(data), 0, (struct sockaddr *)&peer, sizeof(peer)) >= 0) {
            atomic_fetch_add(&tc3_tx_app, 1);
        }
        vTaskDelay(pdMS_TO_TICKS(TC3_TX_GAP_MS));
    }
}
