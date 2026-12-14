idf_component_register(SRCS "main.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES esp_wifi esp_netif esp_event esp_timer esp_system nvs_flash lwip)

# Linker wrap: moi cho goi esp_wifi_internal_tx / esp_netif_receive (nam trong
# component esp_wifi) se bi chuyen sang __wrap_* trong main.c.
# __real_* la ham goc.
target_link_libraries(${COMPONENT_LIB} INTERFACE
    "-Wl,--wrap=esp_wifi_internal_tx"
    "-Wl,--wrap=esp_wifi_internal_tx_by_ref"
    "-Wl,--wrap=esp_netif_receive")