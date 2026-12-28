#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

#if CONFIG_FRAME_MONITOR_ENABLE

/**
 * @brief Initialize the frame monitor (output channel, ring buffer, IDLE0 hook).
 *
 * Safe to call multiple times (idempotent). When CONFIG_FRAME_MONITOR_AUTO_INIT
 * is enabled, this is called automatically by __wrap_app_main() before the
 * application's app_main() runs. On failure, capture remains disabled so the
 * host application can continue running normally.
 */
esp_err_t frame_monitor_init(void);

/**
 * @brief Stop capturing and deregister the IDLE0 hook.
 */
void frame_monitor_deinit(void);

/**
 * @brief Returns true if capture and IDLE0 draining are currently active.
 */
bool frame_monitor_is_active(void);

/**
 * @brief Returns total number of frames dropped due to ring buffer overflow.
 */
uint32_t frame_monitor_get_drops(void);

#else /* !CONFIG_FRAME_MONITOR_ENABLE */

static inline esp_err_t frame_monitor_init(void) { return ESP_OK; }
static inline void frame_monitor_deinit(void) {}
static inline bool frame_monitor_is_active(void) { return false; }
static inline uint32_t frame_monitor_get_drops(void) { return 0; }

#endif /* CONFIG_FRAME_MONITOR_ENABLE */

#ifdef __cplusplus
}
#endif
