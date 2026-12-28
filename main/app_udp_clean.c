/* Ung dung Wi-Fi + SHT3x (I2C GPIO 6/7) + UDP thuan (KHONG chua ma monitoring/hook).
 * Doc nhiet do & do am tu SHT3x va gui chuoi JSON qua UDP len laptop (PC_IP:PC_PORT)
 * de kiem chung component components/frame_monitor tu dong bat frame va doc lai
 * du lieu cam bien tu frames.pcap (Wireshark).
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "driver/i2c_master.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"

#define WIFI_SSID        "hqc's phone"
#define WIFI_PASS        "hqcuong307"
#define PC_IP            "192.168.186.5"
#define PC_PORT          5000
#define ESP_PORT         5001
#define SEND_GAP_MS      1000

/* I2C SHT3x tren GPIO 6 va 7 (tu dong thu (SDA=6,SCL=7) truoc, neu khong thay thi dao (7,6)) */
#define SHT3X_PIN_A      GPIO_NUM_6
#define SHT3X_PIN_B      GPIO_NUM_7
#define SHT3X_I2C_HZ     100000

static const char *TAG = "app_sht3x_udp";
static EventGroupHandle_t s_got_ip;

static i2c_master_bus_handle_t s_i2c_bus;
static i2c_master_dev_handle_t s_sht_dev;
static uint8_t s_sht_addr;
static int s_sda_pin = SHT3X_PIN_A;
static int s_scl_pin = SHT3X_PIN_B;

static uint8_t sht3x_crc8(const uint8_t *data, size_t len)
{
    uint8_t crc = 0xFF;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x80U) ? (uint8_t)((crc << 1) ^ 0x31U) : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

static bool sht3x_try_pins(gpio_num_t sda, gpio_num_t scl)
{
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = sda,
        .scl_io_num = scl,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    if (i2c_new_master_bus(&bus_cfg, &s_i2c_bus) != ESP_OK) {
        return false;
    }

    const uint8_t addrs[2] = {0x44, 0x45};
    for (int i = 0; i < 2; i++) {
        if (i2c_master_probe(s_i2c_bus, addrs[i], 50) == ESP_OK) {
            i2c_device_config_t dev_cfg = {
                .dev_addr_length = I2C_ADDR_BIT_LEN_7,
                .device_address = addrs[i],
                .scl_speed_hz = SHT3X_I2C_HZ,
            };
            if (i2c_master_bus_add_device(s_i2c_bus, &dev_cfg, &s_sht_dev) == ESP_OK) {
                s_sht_addr = addrs[i];
                s_sda_pin = (int)sda;
                s_scl_pin = (int)scl;
                return true;
            }
        }
    }

    i2c_del_master_bus(s_i2c_bus);
    s_i2c_bus = NULL;
    return false;
}

static bool sht3x_init(void)
{
    if (sht3x_try_pins(SHT3X_PIN_A, SHT3X_PIN_B)) {
        return true;
    }
    return sht3x_try_pins(SHT3X_PIN_B, SHT3X_PIN_A);
}

static esp_err_t sht3x_read(float *temp_c, float *rh_pct)
{
    if (s_sht_dev == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    /* Single-shot, high repeatability, clock stretching disabled */
    const uint8_t cmd[2] = {0x24, 0x00};
    esp_err_t err = i2c_master_transmit(s_sht_dev, cmd, sizeof(cmd), 100);
    if (err != ESP_OK) {
        return err;
    }

    vTaskDelay(pdMS_TO_TICKS(20));

    uint8_t raw[6] = {0};
    err = i2c_master_receive(s_sht_dev, raw, sizeof(raw), 100);
    if (err != ESP_OK) {
        return err;
    }

    if (sht3x_crc8(&raw[0], 2) != raw[2] || sht3x_crc8(&raw[3], 2) != raw[5]) {
        return ESP_ERR_INVALID_CRC;
    }

    uint16_t raw_t  = ((uint16_t)raw[0] << 8) | raw[1];
    uint16_t raw_rh = ((uint16_t)raw[3] << 8) | raw[4];
    *temp_c = -45.0f + 175.0f * ((float)raw_t / 65535.0f);
    *rh_pct = 100.0f * ((float)raw_rh / 65535.0f);
    return ESP_OK;
}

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
    bool sht_ok = sht3x_init();
    if (!sht_ok) {
        ESP_LOGW(TAG, "Khong tim thay SHT3x tren GPIO 6/7 (0x44/0x45)");
    }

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
        if (!sht_ok) {
            sht_ok = sht3x_init();
        }

        char msg[128];
        int len = 0;
        float temp_c = 0.0f;
        float rh_pct = 0.0f;
        esp_err_t err = sht_ok ? sht3x_read(&temp_c, &rh_pct) : ESP_ERR_NOT_FOUND;

        if (err == ESP_OK) {
            len = snprintf(msg, sizeof(msg),
                           "{\"seq\":%lu,\"addr\":\"0x%02x\",\"sda\":%d,\"scl\":%d,"
                           "\"temp_c\":%.2f,\"rh_pct\":%.2f,\"ok\":1}",
                           (unsigned long)seq, s_sht_addr, s_sda_pin, s_scl_pin,
                           temp_c, rh_pct);
        } else {
            len = snprintf(msg, sizeof(msg),
                           "{\"seq\":%lu,\"addr\":\"0x%02x\",\"sda\":%d,\"scl\":%d,"
                           "\"ok\":0,\"err\":%d}",
                           (unsigned long)seq, s_sht_addr, s_sda_pin, s_scl_pin,
                           (int)err);
        }

        if (len > 0) {
            if (len >= (int)sizeof(msg)) {
                len = (int)sizeof(msg) - 1;
            }
            sendto(fd, msg, (size_t)len, 0, (struct sockaddr *)&peer, sizeof(peer));
        }

        vTaskDelay(pdMS_TO_TICKS(SEND_GAP_MS));
    }
}
