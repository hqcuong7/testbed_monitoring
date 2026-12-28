if(BOOTLOADER_BUILD)
    idf_component_register()
    return()
endif()

set(srcs)
set(extra_args)
if(CONFIG_FRAME_MONITOR_ENABLE)
    list(APPEND srcs
        "monitor.c"
        "monitor_hooks.c"
        "monitor_ring.c"
        "monitor_uart.c"
    )
    list(APPEND extra_args WHOLE_ARCHIVE)
endif()

idf_component_register(
    SRCS ${srcs}
    INCLUDE_DIRS "include"
    PRIV_REQUIRES esp_wifi esp_netif esp_timer esp_system freertos
                  esp_driver_uart esp_driver_usb_serial_jtag esp_hal_uart esp_hal_usb
    ${extra_args}
)

if(CONFIG_FRAME_MONITOR_ENABLE)
    target_compile_options(${COMPONENT_LIB} PRIVATE -fstack-usage)
    if(CONFIG_FRAME_MONITOR_AUTO_INIT)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=app_main")
    endif()

    if(CONFIG_FRAME_MONITOR_CAPTURE_TX)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_wifi_internal_tx")
        if(CONFIG_FRAME_MONITOR_CAPTURE_TX_BY_REF)
            target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_wifi_internal_tx_by_ref")
        endif()
    endif()

    if(CONFIG_FRAME_MONITOR_CAPTURE_RX)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_netif_receive")
    endif()
endif()
