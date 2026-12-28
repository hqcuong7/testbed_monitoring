#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include "esp_cpu.h"
#include "esp_freertos_hooks.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "frame_monitor.h"
#include "monitor_priv.h"

static const char *TAG = "frame_monitor";

atomic_bool g_fm_capture_enabled = false;
static atomic_bool s_initialized = false;

esp_err_t frame_monitor_init(void)
{
    bool expected = false;
    if (!atomic_compare_exchange_strong(&s_initialized, &expected, true)) {
        return ESP_OK; /* Already initialized */
    }

    /* Quick cycle-counter self-test (same semantics as @CYCTEST) */
    uint32_t a = esp_cpu_get_cycle_count();
    esp_rom_delay_us(100);
    uint32_t d = esp_cpu_get_cycle_count() - a;

    fm_ring_reset();

    esp_err_t err = fm_out_init(CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ, d);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Output init failed (%s); app will continue without monitoring",
                 esp_err_to_name(err));
        atomic_store(&s_initialized, false);
        return err;
    }

    err = esp_register_freertos_idle_hook(fm_idle_hook);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Register IDLE0 hook failed (%s); app will continue without monitoring",
                 esp_err_to_name(err));
        fm_out_deinit();
        atomic_store(&s_initialized, false);
        return err;
    }

    atomic_store_explicit(&g_fm_capture_enabled, true, memory_order_release);
    return ESP_OK;
}

void frame_monitor_deinit(void)
{
    if (!atomic_exchange(&s_initialized, false)) {
        return;
    }
    atomic_store_explicit(&g_fm_capture_enabled, false, memory_order_release);
    esp_deregister_freertos_idle_hook(fm_idle_hook);
    fm_out_deinit();
}

bool frame_monitor_is_active(void)
{
    return atomic_load_explicit(&g_fm_capture_enabled, memory_order_acquire);
}

uint32_t frame_monitor_get_drops(void)
{
    return fm_ring_get_drops();
}

#if CONFIG_FRAME_MONITOR_AUTO_INIT
extern void __real_app_main(void);

void __wrap_app_main(void)
{
    (void)frame_monitor_init();
    __real_app_main();
}
#endif /* CONFIG_FRAME_MONITOR_AUTO_INIT */
