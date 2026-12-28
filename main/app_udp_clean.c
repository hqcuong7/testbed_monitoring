/* Ung dung Wi-Fi + UDP thuan (KHONG chua bat ky ma monitoring/hook nao).
 * Dung de kiem chung component components/frame_monitor tich hop khong sua code app
 * (tu dong khoi tao qua --wrap=app_main khi CONFIG_FRAME_MONITOR_ENABLE=y,
 *  va build doi chung baseline 0-overhead khi CONFIG_FRAME_MONITOR_ENABLE=n).
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"

#define WIFI_SSID    "hqc's phone"
#define WIFI_PASS    "hqcuong307"
#define PC_IP        "192.168.186.5"
#define PC_PORT      5000
#define ESP_PORT     5001
#define SEND_GAP_MS  100
#define PAYLOAD      128

static const char *TAG = "app_udp_clean";
static EventGroupHandle_t s_got_ip;

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)data;
    if (base == WIFI_EVENT && (id == WIFI_EVENT_STA_START || id == WIFI_EVENT_STA_DISCONNECTED)) {
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        xEventGroupSetBits(s_got_ip, BIT0);
    }
}

static void connect_wifi(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    s_got_ip = xEventGroupCreate();
    configASSERT(s_got_ip != NULL);
    esp_netif_t *sta = esp_netif_create_default_wifi_sta();
    configASSERT(sta != NULL);

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL));

    wifi_config_t wc = {0};
    strncpy((char *)wc.sta.ssid, WIFI_SSID, sizeof(wc.sta.ssid) - 1);
    strncpy((char *)wc.sta.password, WIFI_PASS, sizeof(wc.sta.password) - 1);
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));

    EventBits_t bits = xEventGroupWaitBits(s_got_ip, BIT0, pdFALSE, pdTRUE, pdMS_TO_TICKS(60000));
    if (!(bits & BIT0)) {
        ESP_LOGE(TAG, "Timed out waiting for IP");
        abort();
    }
}

static void udp_rx_task(void *arg)
{
    (void)arg;
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    configASSERT(fd >= 0);
    struct sockaddr_in local = {
        .sin_family = AF_INET,
        .sin_port = htons(ESP_PORT),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    int rc = bind(fd, (struct sockaddr *)&local, sizeof(local));
    configASSERT(rc == 0);

    char buf[256];
    for (;;) {
        recvfrom(fd, buf, sizeof(buf), 0, NULL, NULL);
    }
}

void app_main(void)
{
    connect_wifi();
    xTaskCreate(udp_rx_task, "udp_rx", 4096, NULL, 5, NULL);

    struct sockaddr_in peer = {
        .sin_family = AF_INET,
        .sin_port = htons(PC_PORT),
    };
    configASSERT(inet_pton(AF_INET, PC_IP, &peer.sin_addr) == 1);
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    configASSERT(fd >= 0);

    for (uint32_t seq = 0;; seq++) {
        uint8_t data[PAYLOAD];
        memset(data, 0xA5, sizeof(data));
        memcpy(data, &seq, sizeof(seq));
        sendto(fd, data, sizeof(data), 0, (struct sockaddr *)&peer, sizeof(peer));
        vTaskDelay(pdMS_TO_TICKS(SEND_GAP_MS));
    }
}
