#include "esp_attr.h"
#include "esp_cpu.h"
#include "esp_err.h"
#include "esp_netif.h"
#include "esp_wifi_types.h"
#include "monitor_priv.h"

#if CONFIG_FRAME_MONITOR_CAPTURE_TX
extern esp_err_t __real_esp_wifi_internal_tx(wifi_interface_t ifx, void *buf, uint16_t len);

esp_err_t IRAM_ATTR __wrap_esp_wifi_internal_tx(wifi_interface_t ifx, void *buf, uint16_t len)
{
    if (atomic_load_explicit(&g_fm_capture_enabled, memory_order_relaxed)) {
        uint32_t c0 = esp_cpu_get_cycle_count();
        fm_ring_push(FM_SRC_TX, buf, len, c0);
    }
    return __real_esp_wifi_internal_tx(ifx, buf, len);
}

#if CONFIG_FRAME_MONITOR_CAPTURE_TX_BY_REF
extern esp_err_t __real_esp_wifi_internal_tx_by_ref(wifi_interface_t ifx, void *buf, size_t len, void *netstack_buf);

esp_err_t IRAM_ATTR __wrap_esp_wifi_internal_tx_by_ref(wifi_interface_t ifx, void *buf, size_t len, void *netstack_buf)
{
    if (atomic_load_explicit(&g_fm_capture_enabled, memory_order_relaxed)) {
        uint32_t c0 = esp_cpu_get_cycle_count();
        fm_ring_push(FM_SRC_TX_REF, buf, len, c0);
    }
    return __real_esp_wifi_internal_tx_by_ref(ifx, buf, len, netstack_buf);
}
#endif /* CONFIG_FRAME_MONITOR_CAPTURE_TX_BY_REF */
#endif /* CONFIG_FRAME_MONITOR_CAPTURE_TX */

#if CONFIG_FRAME_MONITOR_CAPTURE_RX
/* RX: must copy BEFORE calling __real_esp_netif_receive because buffer may be freed immediately */
extern esp_err_t __real_esp_netif_receive(esp_netif_t *netif, void *buf, size_t len, void *eb);

esp_err_t IRAM_ATTR __wrap_esp_netif_receive(esp_netif_t *netif, void *buf, size_t len, void *eb)
{
    if (atomic_load_explicit(&g_fm_capture_enabled, memory_order_relaxed)) {
        uint32_t c0 = esp_cpu_get_cycle_count();
        fm_ring_push(FM_SRC_RX, buf, len, c0);
    }
    return __real_esp_netif_receive(netif, buf, len, eb);
}
#endif /* CONFIG_FRAME_MONITOR_CAPTURE_RX */
