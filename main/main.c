/* ESP-IDF 6.1 (viet theo 5.5/6.0, chua build thu), ESP32-C6.
 *
 * Tap frame bang linker --wrap (xem CMakeLists.txt):
 *   esp_wifi_internal_tx  (+ _by_ref) : frame di xuong Wi-Fi driver  (TX)
 *   esp_netif_receive                 : frame di len tu Wi-Fi driver (RX)
 *
 * Trong hook chi lam: doc cycle counter -> lay slot -> memcpy -> doc cycle counter
 * -> danh dau san sang -> goi ham goc. KHONG printf/UART trong hook.
 * Idle hook (esp_register_freertos_idle_hook) rut slot ra va in UART luc CPU ranh.
 *
 * Dong UART (moi dong bat dau bang '@'):
 *   @BEGIN,<cpu_mhz>
 *   @CYCTEST,<cycles trong 100us, ky vong ~ cpu_mhz*100>
 *   @F,<n>,<src>,<t_us>,<c0>,<c1>,<orig_len>,<cap_len>,<hex>
 *        src: 0 = esp_wifi_internal_tx, 1 = ..._by_ref (TX), 2 = esp_netif_receive (RX)
 *        t_us: esp_timer luc VAO hook (uptime, khong phai gio that)
 *        c0, c1: cycle counter tho luc vao hook va luc ket thuc phan hook chen vao (PC tu tru)
 *   @STAT,<uptime_us>,<drops>,<esp_ip>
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
#define WIFI_SSID    "hqc's phone"
#define WIFI_PASS    "hqcuong307"
#define PC_IP        "10.162.162.5"  /* IP laptop cung mang voi ESP */
#define PC_PORT      5000             /* ESP gui toi laptop */
#define ESP_PORT     5001             /* laptop gui toi ESP */
#define SEND_GAP_MS  100
#define PAYLOAD      128

#define FRAME_MAX    1536             /* qua dai thi cat, orig_len van ghi do dai that */
#define SLOTS        32               /* phai la luy thua cua 2 */
#define WRAP_TX_BY_REF 1              /* dat 0 neu IDF cua ban khong co ham _by_ref */

#define REQUIRE(cond) do { if (!(cond)) { \
    printf("@ERR,%s:%d,%s\n", __FILE__, __LINE__, #cond); \
    vTaskDelay(pdMS_TO_TICKS(100)); abort(); } } while (0)

_Static_assert((SLOTS & (SLOTS - 1)) == 0, "SLOTS must be power of 2");

/* ---- Ring buffer slot co dinh, nhieu producer (hook), mot consumer (monitor) ---- */
enum { SRC_TX = 0, SRC_TX_REF = 1, SRC_RX = 2 };

typedef struct {
    atomic_uint ready;      /* 1 = producer da ghi xong, consumer duoc doc */
    uint8_t src;
    uint32_t orig_len, cap_len;
    uint32_t c0, c1;
    int64_t t_us;
    uint8_t frame[FRAME_MAX];
} slot_t;

static slot_t ring[SLOTS];
static atomic_uint head;    /* slot ke tiep de producer lay */
static atomic_uint tail;    /* slot ke tiep consumer doc */
static atomic_uint drops;   /* so frame bi bo vi ring day */
static char ip_str[16];
static atomic_bool ip_ready;

/* [NO_IRAM] static inline void capture(uint8_t src, const void *buf, size_t len, uint32_t c0) { */
static IRAM_ATTR void capture(uint8_t src, const void *buf, size_t len, uint32_t c0) {
    unsigned h = atomic_load(&head);
    do {
        if (h - atomic_load(&tail) >= SLOTS) {
            atomic_fetch_add(&drops, 1);
            return;
        }
    } while (!atomic_compare_exchange_weak(&head, &h, h + 1)); // Tránh tăng head trực tiếp khi có nhiều producer.
    /* CAS so sánh head với h: nếu bằng nhau, đặt head = h + 1 và trả true.
     * Nếu khác, cập nhật h bằng giá trị head hiện tại rồi trả false để thử lại.
     * Bản weak cũng có thể thất bại giả, nên vòng lặp tiếp tục thử.
     */
    slot_t *s = &ring[h % SLOTS];
    s->src = src;
    s->orig_len = (uint32_t)len;
    s->cap_len = len < FRAME_MAX ? (uint32_t)len : FRAME_MAX;
    s->t_us = esp_timer_get_time();
    memcpy(s->frame, buf, s->cap_len);
    uint32_t c1 = esp_cpu_get_cycle_count();   /* ket thuc phan hook chen vao */
    s->c0 = c0;
    s->c1 = c1;
    atomic_store(&s->ready, 1);
}

/* ---- Cac ham wrap. Doc c0 ngay dong dau tien ---- */
esp_err_t __real_esp_wifi_internal_tx(wifi_interface_t ifx, void *buf, uint16_t len);
/* [NO_IRAM] esp_err_t __wrap_esp_wifi_internal_tx(wifi_interface_t ifx, void *buf, uint16_t len) { */
esp_err_t IRAM_ATTR __wrap_esp_wifi_internal_tx(wifi_interface_t ifx, void *buf, uint16_t len) {
    uint32_t c0 = esp_cpu_get_cycle_count();
    capture(SRC_TX, buf, len, c0);
    return __real_esp_wifi_internal_tx(ifx, buf, len);
}

#if WRAP_TX_BY_REF
/* Kiem tra chu ky that: grep esp_wifi_internal_tx_by_ref $IDF_PATH/components/esp_wifi/include/esp_private/wifi.h */
esp_err_t __real_esp_wifi_internal_tx_by_ref(wifi_interface_t ifx, void *buf, size_t len, void *netstack_buf);
/* [NO_IRAM] esp_err_t __wrap_esp_wifi_internal_tx_by_ref(wifi_interface_t ifx, void *buf, size_t len, void *netstack_buf) { */
esp_err_t IRAM_ATTR __wrap_esp_wifi_internal_tx_by_ref(wifi_interface_t ifx, void *buf, size_t len, void *netstack_buf) {
    uint32_t c0 = esp_cpu_get_cycle_count();
    capture(SRC_TX_REF, buf, len, c0);
    return __real_esp_wifi_internal_tx_by_ref(ifx, buf, len, netstack_buf);
}
#endif

/* RX: phai copy TRUOC khi goi ham goc vi buffer co the bi giai phong sau do. */
esp_err_t __real_esp_netif_receive(esp_netif_t *netif, void *buf, size_t len, void *eb);
/* [NO_IRAM] esp_err_t __wrap_esp_netif_receive(esp_netif_t *netif, void *buf, size_t len, void *eb) { */
esp_err_t IRAM_ATTR __wrap_esp_netif_receive(esp_netif_t *netif, void *buf, size_t len, void *eb) {
    uint32_t c0 = esp_cpu_get_cycle_count();
    capture(SRC_RX, buf, len, c0);
    return __real_esp_netif_receive(netif, buf, len, eb);
}

/* ---- Idle hook: chi chay khi CPU ranh (khong co task nao khac san sang) ---- */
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
            fwrite(line, 1, (size_t)(p - line), stdout);   /* 1 lan ghi = 1 dong nguyen ven */
            fflush(stdout);
        }
        atomic_store(&s->ready, 0);
        atomic_store(&tail, t + 1);
        did_work = true;
    }

    /* Luon kiem tra @STAT ke ca khi ring ban: in dinh ky moi 1s, ngay khi co IP, hoac khi drops tang */
    int64_t now = esp_timer_get_time();
    unsigned cur_drops = atomic_load(&drops);
    bool has_ip = atomic_load_explicit(&ip_ready, memory_order_acquire);
    if (cur_drops != last_drops || now >= next_stat || (has_ip && !ip_announced)) {
        printf("@STAT,%" PRId64 ",%u,%s\n", now, cur_drops, has_ip ? ip_str : "");
        fflush(stdout);
        last_drops = cur_drops;
        next_stat = now + 1000000;
        if (has_ip) {
            ip_announced = true;
        }
    }

    return !did_work; /* false: con viec, loop tiep khong WFI; true: ring rong, cho CPU WFI */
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

/* ---- Luu luong UDP: laptop -> ESP (task nay), ESP -> laptop (app_main) ---- */
static void udp_rx_task(void *arg) {
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    REQUIRE(fd >= 0);
    struct sockaddr_in local = {.sin_family = AF_INET, .sin_port = htons(ESP_PORT),
                                .sin_addr.s_addr = htonl(INADDR_ANY)};
    int rc = bind(fd, (struct sockaddr *)&local, sizeof(local));
    REQUIRE(rc == 0);
    char buf[256];
    for (;;) recvfrom(fd, buf, sizeof(buf), 0, NULL, NULL);
}

void app_main(void) {
    esp_log_level_set("*", ESP_LOG_WARN);   /* tranh log IDF xen vao dong @F */

    /* Kiem tra cycle counter co chay khong */
    uint32_t a = esp_cpu_get_cycle_count();
    esp_rom_delay_us(100);
    uint32_t d = esp_cpu_get_cycle_count() - a;
    printf("@BEGIN,%d\n@CYCTEST,%" PRIu32 "\n", CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ, d);
    if (d == 0) printf("@WARN,cycle counter khong chay\n");

    /* Hook da co hieu luc tu luc link, nen idle hook phai dang ky truoc khi bat Wi-Fi. */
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
        sendto(fd, data, sizeof(data), 0, (struct sockaddr *)&peer, sizeof(peer));
        vTaskDelay(pdMS_TO_TICKS(SEND_GAP_MS));
    }
}