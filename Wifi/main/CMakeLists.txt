# Chon file nguon de build (co the ghi de bang: idf.py -DAPP_SRC=main.c build)
# - app_udp_clean.c : app Wi-Fi + UDP thuan, dung component components/frame_monitor
# - main.c          : ban cu nhung san hook (tat CONFIG_FRAME_MONITOR_ENABLE khi build)
# - test_tc3.c      : ban TC3 nhung san hook (tat CONFIG_FRAME_MONITOR_ENABLE khi build)
set(APP_SRC "app_udp_clean.c" CACHE STRING "Application source file in main/")

set(priv_reqs esp_wifi esp_netif esp_event esp_timer esp_system nvs_flash lwip esp_driver_i2c)
if(APP_SRC STREQUAL "app_udp_clean.c")
    list(APPEND priv_reqs frame_monitor)
endif()

idf_component_register(SRCS "${APP_SRC}"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES ${priv_reqs})

# Chi gan co --wrap cu o main/ khi build ban legacy (main.c / test_tc3.c).
# Voi app_udp_clean.c, co --wrap do components/frame_monitor/CMakeLists.txt quan ly theo Kconfig.
if(NOT APP_SRC STREQUAL "app_udp_clean.c")
    if(CONFIG_FRAME_MONITOR_ENABLE)
        message(FATAL_ERROR "Disable CONFIG_FRAME_MONITOR_ENABLE when building legacy ${APP_SRC} to avoid duplicate --wrap symbols.")
    endif()
    target_link_libraries(${COMPONENT_LIB} INTERFACE
        "-Wl,--wrap=esp_wifi_internal_tx"
        "-Wl,--wrap=esp_wifi_internal_tx_by_ref"
        "-Wl,--wrap=esp_netif_receive")
endif()
