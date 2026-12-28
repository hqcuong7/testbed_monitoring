# Chon file nguon de build (doi giua "main.c" va "test_tc3.c" ma khong can sua main.c)
set(APP_SRC "test_tc3.c")
# set(APP_SRC "main.c")

idf_component_register(SRCS "${APP_SRC}"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES esp_wifi esp_netif esp_event esp_timer esp_system nvs_flash lwip)

# Linker wrap: moi cho goi esp_wifi_internal_tx / esp_netif_receive (nam trong
# component esp_wifi) se bi chuyen sang __wrap_* trong main.c.
# __real_* la ham goc.
target_link_libraries(${COMPONENT_LIB} INTERFACE
    "-Wl,--wrap=esp_wifi_internal_tx"
    "-Wl,--wrap=esp_wifi_internal_tx_by_ref"
    "-Wl,--wrap=esp_netif_receive")