    # Kiến trúc & Call-Flow Hệ thống In-node Frame Monitoring (ESP32-C6)

Tài liệu này mô tả đầy đủ kiến trúc phần mềm, sơ đồ luồng gọi hàm (*call-flow*) từ tầng ứng dụng xuống tới driver Wi-Fi/FreeRTOS, và bản đồ các thư viện liên quan đã được gom vào thư mục tự chứa `Monitoring/Wifi/`.

---

## 1. Cấu trúc thư mục dự án tự chứa (`Monitoring/Wifi/`)

Dự án gom toàn bộ mã nguồn ứng dụng, tool phía PC, cấu hình `sdkconfig`, dữ liệu mẫu và **16 component liên quan trích từ ESP-IDF v6.1** (`C:/esp/v6.1/esp-idf/components`) vào cùng một nơi:

```text
Monitoring/Wifi/
├── ARCHITECTURE.md            # Tài liệu này: sơ đồ kiến trúc, call-flow, giải thích chi tiết bằng chứng từ code
├── README.md                  # Báo cáo hiện trạng, kết quả test_1, yêu cầu biên bản họp
├── CMakeLists.txt             # CMake gốc ESP-IDF (project esp32c6_udp_hook_bench)
├── sdkconfig                  # Cấu hình build thực tế (ESP32-C6, 160 MHz, UART0 115200, HZ=100)
├── sdkconfig.defaults         # Cấu hình mặc định
├── .gitignore                 # Bỏ qua build/, file tạm
├── main/
│   ├── CMakeLists.txt         # Khai báo linker --wrap cho 3 hàm TX/RX
│   └── main.c                 # Firmware: hook TX/RX, ring buffer lock-free, monitor_task, UDP bench
├── tools/
│   ├── bench.py               # Tool PC: thu UART, phát/nhận UDP 5000/5001, xuất pcap/csv/thống kê
│   ├── requirements.txt
│   └── timestamps_template.xlsx
├── results/                   # Dữ liệu chạy thực tế (test_1, test_3)
└── components/                # Các component ESP-IDF v6.1 liên quan trực tiếp (ESP-IDF tự ưu tiên dùng thư mục này)
    ├── esp_wifi/              # Glue netif-wifi, khởi tạo Wi-Fi, adapter ESP32-C6 + binary blobs lib/esp32c6/*.a
    ├── esp_netif/             # Lớp trừu tượng giao diện mạng (esp_netif_receive, esp_netif_transmit_wrap, wlanif.c)
    ├── esp_netif_stack/       # Header cấu hình stack netif
    ├── lwip/                  # TCP/IP stack (socket UDP, IPv4, ETHARP, tcpip_thread)
    ├── wpa_supplicant/        # Supplicant WPA2/WPA3 (EAPOL TX/RX, 4-way handshake)
    ├── freertos/              # Nhân FreeRTOS (scheduler, task priority, idle task, tick)
    ├── esp_event/             # Event loop (WIFI_EVENT, IP_EVENT)
    ├── esp_timer/             # High-resolution uptime timer (esp_timer_get_time)
    ├── esp_phy/               # PHY init/calibration + blobs lib/esp32c6
    ├── esp_coex/              # Wi-Fi/BLE coexistence + blobs lib/esp32c6
    ├── nvs_flash/             # Non-volatile storage cho PHY/Wi-Fi
    ├── esp_ringbuf/           # Ring buffer chuẩn của ESP-IDF
    ├── esp_system/            # System startup, panic, heap, reset
    ├── esp_hw_support/        # Cycle counter, CPU clock, sleep, MAC, RNG
    ├── esp_driver_uart/       # Driver UART console
    └── esp_driver_usb_serial_jtag/ # Driver USB-Serial-JTAG console
```

> **Lưu ý về mã nguồn đóng (binary blobs):** Các file nguồn C của `esp_netif`, `lwip`, `wpa_supplicant`, `freertos` và lớp glue `esp_wifi/src/*` đều có đầy đủ trong `components/`. Riêng phần lõi MAC/PHY cấp thấp của Wi-Fi nằm trong các thư viện tiền biên dịch `components/esp_wifi/lib/esp32c6/*.a` (`libnet80211.a`, `libpp.a`, `libcore.a`, v.v.) nên chỉ có header khai báo API nội bộ (`esp_wifi/include/esp_private/wifi.h`), không có file `.c`.

---

## 2. Kiến trúc tổng thể

```mermaid
flowchart TB
    subgraph APP["Tầng Ứng dụng & Monitoring (main/main.c)"]
        APP_MAIN["app_main()<br/>Gửi UDP 128B / 100ms → PC:5000"]
        UDP_RX["udp_rx_task (prio 5)<br/>Nhận UDP từ PC → ESP:5001"]
        MON["monitor_task (prio 1)<br/>Đọc ring buffer → format @F → fwrite(stdout)"]
        RING[("Ring Buffer tĩnh<br/>32 slot × 1536B ≈ 50 KB<br/>Atomic CAS (lock-free)")]
    end

    subgraph HOOK["Điểm chặn Linker (--wrap trong main/CMakeLists.txt)"]
        WTX["__wrap_esp_wifi_internal_tx<br/>__wrap_esp_wifi_internal_tx_by_ref"]
        WRX["__wrap_esp_netif_receive"]
        CAP["capture()<br/>đọc cycle c0 → lấy slot → esp_timer → memcpy → tính hook_cycles"]
    end

    subgraph NET["Tầng TCP/IP & Netif (components/lwip, components/esp_netif)"]
        LWIP["lwIP tcpip_thread (prio 18)<br/>Sockets, UDP, IPv4, ETHARP, DHCP"]
        WLANIF_TX["wlanif.c: low_level_output()<br/>→ esp_netif_transmit_wrap()"]
        WLANIF_RX["wlanif.c: wlanif_input()<br/>→ esp_pbuf_allocate() (zero-copy) → tcpip_input()"]
        NETIF_RX["esp_netif_lwip.c: esp_netif_receive()"]
    end

    subgraph WIFI["Tầng Wi-Fi Driver & Supplicant (components/esp_wifi, wpa_supplicant)"]
        WNETIF_TX["wifi_netif.c: wifi_transmit_wrap()<br/>(gọi esp_wifi_internal_tx vì không có SPIRAM)"]
        WNETIF_RX["wifi_netif.c: wifi_sta_receive()"]
        WPAS["wpa_supplicant<br/>esp_wpas_glue.c: wpa_ether_send()<br/>esp_wpa_main.c: wpa_sm_rx_eapol()"]
        BLOB["Wi-Fi Binary Blobs (lib/esp32c6)<br/>libnet80211.a, libpp.a, libcore.a<br/>+ esp_phy + esp_coex"]
    end

    subgraph PC["Đầu ra hữu tuyến & Host PC (tools/bench.py)"]
        UART["UART0 (115200 baud)<br/>@BEGIN, @CYCTEST, @F, @STAT"]
        BENCH["tools/bench.py<br/>Ghi serial_raw.log + UDP 5000/5001"]
        OUT["frames.pcap (Wireshark)<br/>frames.csv + thống kê hook_ns"]
    end

    APP_MAIN -->|sendto| LWIP
    LWIP -->|recvfrom| UDP_RX
    LWIP -->|TX| WLANIF_TX --> WNETIF_TX --> WTX
    WPAS -->|EAPOL TX: wpa_ether_send| WTX
    WTX -->|copy frame| CAP --> RING
    WTX -->|__real_esp_wifi_internal_tx| BLOB

    BLOB -->|Data/ARP/IPv6 RX| WNETIF_RX --> WRX
    BLOB -.->|"EAPOL RX (rẽ nhánh thẳng, KHÔNG qua esp_netif_receive)"| WPAS
    WRX -->|copy frame TRƯỚC khi thả| CAP
    WRX -->|__real_esp_netif_receive| NETIF_RX --> WLANIF_RX -->|tcpip_input| LWIP

    RING -->|consumer duy nhất| MON --> UART --> BENCH --> OUT
```

---

## 3. Phân tích Call-Flow chi tiết theo từng luồng

### 3.1. Luồng khởi tạo & gắn kết (`app_main` → `esp_wifi` → `esp_netif` → `wpa_supplicant`)

1. **`app_main()`** ([main/main.c:214-230](main/main.c#L214-L230)):
   - Đặt log level mặc định `ESP_LOG_WARN` để log IDF không chen ngang dữ liệu `@F`.
   - Kiểm tra cycle counter qua `esp_cpu_get_cycle_count()` + `esp_rom_delay_us(100)` → in `@BEGIN` và `@CYCTEST`.
   - Tạo `monitor_task` (**priority 1**) **trước** khi bật Wi-Fi để bắt được cả các gói EAPOL/DHCP/ARP ngay lúc kết nối.
2. **`connect_wifi()`** ([main/main.c:166-200](main/main.c#L166-L200)):
   - `esp_netif_create_default_wifi_sta()` gắn stack config `_g_esp_netif_netstack_default_wifi_sta` ([esp_netif_lwip_defaults.c:45-50](components/esp_netif/lwip/esp_netif_lwip_defaults.c#L45-L50)): `init_fn = wlanif_init_sta`, `input_fn = wlanif_input`.
   - `netif_add(..., tcpip_input)` ([esp_netif_lwip.c:1009-1015](components/esp_netif/lwip/esp_netif_lwip.c#L1009-L1015)) gắn hàm nhận của lwIP là `tcpip_input`.
   - `esp_wifi_create_if_driver(WIFI_IF_STA)` & `wifi_driver_start()` ([wifi_netif.c:80-114](components/esp_wifi/src/wifi_netif.c#L80-L114)) đăng ký các callback xuống `esp_netif`:
     - `.transmit = wifi_transmit`
     - `.transmit_wrap = wifi_transmit_wrap`
     - `.driver_free_rx_buffer = wifi_free`
   - `esp_wifi_init(&cfg)` ([wifi_init.c:372-516](components/esp_wifi/src/wifi_init.c#L372-L516)) khởi tạo driver Wi-Fi và gọi `esp_supplicant_init()` ([esp_wpa_main.c:509-555](components/wpa_supplicant/esp_supplicant/src/esp_wpa_main.c#L509-L555)), đăng ký:
     - `wpa_cb->wpa_sta_rx_eapol = wpa_sm_rx_eapol` (dòng 524).
3. **Khi STA kết nối thành công (`WIFI_EVENT_STA_CONNECTED`)**:
   - Event handler mặc định `wifi_default_action_sta_connected()` ([wifi_default.c:98-132](components/esp_wifi/src/wifi_default.c#L98-L132)) gọi `esp_wifi_register_if_rxcb(driver, esp_netif_receive, esp_netif)`.
   - Hàm này ([wifi_netif.c:136-184](components/esp_wifi/src/wifi_netif.c#L136-L184)) lưu `s_wifi_rxcbs[WIFI_IF_STA] = esp_netif_receive` và đăng ký `esp_wifi_internal_reg_rxcb(WIFI_IF_STA, wifi_sta_receive)`.

---

### 3.2. Luồng TX (Gửi frame đi — cả UDP/ARP/DHCP lẫn EAPOL)

```mermaid
sequenceDiagram
    participant App as app_main / lwIP
    participant WPAS as wpa_supplicant
    participant Netif as wlanif / esp_netif
    participant WNetif as wifi_netif.c
    participant Hook as __wrap_esp_wifi_internal_tx
    participant Driver as Wi-Fi Driver (libnet80211)

    alt Gói dữ liệu IP / UDP / ARP / DHCP
        App->>Netif: sendto() → tcpip_thread → etharp_output → low_level_output()
        Netif->>WNetif: esp_netif_transmit_wrap() → wifi_transmit_wrap()
        Note over WNetif: Không bật SPIRAM → gọi nhánh #else
        WNetif->>Hook: esp_wifi_internal_tx(ifx, buf, len)
    else Bản tin 2 & 4 của 4-way handshake (EAPOL TX)
        WPAS->>Hook: wpa_ether_send() / wpa_sendto_wrapper()<br/>gọi thẳng esp_wifi_internal_tx()
    end

    Hook->>Hook: c0 = esp_cpu_get_cycle_count()<br/>capture(SRC_TX, buf, len, c0) → ghi ring buffer<br/>tính hook_cycles = cycle - c0
    Hook->>Driver: __real_esp_wifi_internal_tx(ifx, buf, len)
```

**Các phát hiện quan trọng từ code thực tế:**
1. **Tại sao `esp_wifi_internal_tx_by_ref` không bao giờ được gọi (`SRC_TX_REF = 0`)?**
   - Trong [wifi_netif.c:70-78](components/esp_wifi/src/wifi_netif.c#L70-L78), `wifi_transmit_wrap()` chỉ gọi `esp_wifi_internal_tx_by_ref` khi `#if CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP && !CONFIG_SPIRAM_IGNORE_NOTFOUND`.
   - Trong [sdkconfig](sdkconfig), ESP32-C6 không bật SPIRAM nên nhánh `#else` luôn chạy và gọi `esp_wifi_internal_tx()`.
2. **Tại sao EAPOL TX (bản tin 2 và 4) lại bắt được ở hook TX?**
   - Trong [esp_wpas_glue.c:61-72](components/wpa_supplicant/esp_supplicant/src/esp_wpas_glue.c#L61-L72) (`wpa_ether_send`) và [esp_wpa_main.c:83-86](components/wpa_supplicant/esp_supplicant/src/esp_wpa_main.c#L83-L86) (`wpa_sendto_wrapper`), supplicant gọi trực tiếp `esp_wifi_internal_tx(...)`, do đó bị linker `--wrap` chặn lại bình thường.

---

### 3.3. Luồng RX (Nhận frame về — Data vs EAPOL RX)

```mermaid
sequenceDiagram
    participant Driver as Wi-Fi Driver (libnet80211)
    participant WPAS as wpa_supplicant
    participant WNetif as wifi_sta_receive()
    participant Hook as __wrap_esp_netif_receive
    participant Netif as esp_netif_receive() → wlanif_input()
    participant LwIP as lwIP tcpip_thread → udp_rx_task

    alt Frame Ethernet thường (UDP, ARP, DHCP, IPv6, mDNS/SSDP...)
        Driver->>WNetif: gọi rxcb đã đăng ký sau STA_CONNECTED
        WNetif->>Hook: s_wifi_rxcbs[STA](netif, buf, len, eb)
        Hook->>Hook: c0 = esp_cpu_get_cycle_count()<br/>capture(SRC_RX, buf, len, c0)<br/>(BẮT BUỘC memcpy TRƯỚC khi gọi hàm gốc!)
        Hook->>Netif: __real_esp_netif_receive(netif, buf, len, eb)
        Netif->>Netif: wlanif_input(): esp_pbuf_allocate() (zero-copy)
        Netif->>LwIP: netif->input(p, netif) = tcpip_input()
        Note over Netif,LwIP: Nếu input lỗi hoặc sau khi lwIP xử lý xong,<br/>esp_netif_free_rx_buffer() → wifi_free() giải phóng eb ngay
    else Frame EAPOL RX (bản tin 1 & 3 của 4-way handshake)
        Driver->>WPAS: gọi trực tiếp wpa_cb->wpa_sta_rx_eapol<br/>(= wpa_sm_rx_eapol)
        Note over Driver,WPAS: KHÔNG đi qua wifi_sta_receive() hay esp_netif_receive()<br/>⇒ Hook RX không thấy EAPOL RX (= 0 frame)
    end
```

**Các phát hiện quan trọng từ code thực tế:**
1. **Chứng minh lý do `EAPOL RX = 0` (đã xác nhận từ mã nguồn):**
   - Trong [esp_wpa_main.c:524](components/wpa_supplicant/esp_supplicant/src/esp_wpa_main.c#L524), `esp_supplicant_init()` đăng ký `wpa_cb->wpa_sta_rx_eapol = wpa_sm_rx_eapol;` trực tiếp với Wi-Fi driver qua `esp_supplicant_common_init(wpa_cb)`. Khi nhận frame có EtherType `0x888e`, driver gọi thẳng callback này mà không đẩy lên `esp_netif_receive`.
   - Đồng thời, theo [wifi_netif.c:129](components/esp_wifi/src/wifi_netif.c#L129) và [wifi_default.c:115-120](components/esp_wifi/src/wifi_default.c#L115-L120), với chế độ STA, callback `esp_netif_receive` chỉ được gắn khi sự kiện `WIFI_EVENT_STA_CONNECTED` xảy ra (tức sau bước bắt tay 4 bước).
2. **Tại sao RX bắt buộc phải `memcpy` TRƯỚC khi gọi `__real_esp_netif_receive`?**
   - Trong [sdkconfig](sdkconfig#L2821), `CONFIG_LWIP_L2_TO_L3_COPY` đang tắt (`# CONFIG_LWIP_L2_TO_L3_COPY is not set`).
   - Do đó trong [wlanif.c:168-181](components/esp_netif/lwip/netif/wlanif.c#L168-L181), `wlanif_input()` bọc trực tiếp `buffer` và `l2_buff` (`eb`) vào custom `pbuf` (`esp_pbuf_allocate`) rồi đưa vào `tcpip_input()`. Nếu `tcpip_input` trả lỗi hoặc task `tcpip_thread` (priority 18, cao hơn task thấp) tiêu thụ xong ngay, `pbuf_free(p)` → `esp_netif_free_rx_buffer` → `wifi_free` ([wifi_netif.c:57-62](components/esp_wifi/src/wifi_netif.c#L57-L62)) sẽ giải phóng `eb` ngay lập tức.

---

### 3.4. Luồng FreeRTOS Scheduling, Ring Buffer & Độ trễ Hook

| Thành phần / Task | Priority | Context chạy | Ghi chú từ `sdkconfig` & code |
|---|---|---|---|
| `lwIP tcpip_thread` | **18** | Task mạng chính | `CONFIG_LWIP_TCPIP_TASK_PRIO=18`, chạy `etharp_output`, `low_level_output`, `tcpip_input` |
| `wifi` task (driver) | Cao (tạo bởi blob qua `esp_adapter.c`) | Task Wi-Fi MAC/RX | Gọi `wifi_sta_receive` → `__wrap_esp_netif_receive` |
| `udp_rx` | **5** | App RX | Tạo trong [main/main.c:230](main/main.c#L230) |
| `main` (`app_main`) | **1** | App TX | Vòng lặp gửi UDP mỗi `100 ms` (`SEND_GAP_MS=100`) |
| `monitor` | **1** | Đẩy log UART | Tạo trong [main/main.c:225](main/main.c#L225). Khi ring trống gọi `vTaskDelay(1)` với `CONFIG_FREERTOS_HZ=100` (1 tick = 10 ms). **Chưa hạ về priority 0 / Idle Hook** |
| `IDLE` task | **0** | CPU rảnh | Hiện `monitor` chưa chạy ở mức này |

**Giải thích hiện tượng độ trễ hook (~10,7 µs TX / ~3,75 µs RX, phân cụm ~2 µs):**
- Mặc định trong [esp_wifi/linker.lf:74-106](components/esp_wifi/linker.lf#L74-L106), các section không bật IRAM sẽ nằm ở `flash_text`.
- Trong [main/main.c:75-121](main/main.c#L75-L121), cả `capture()`, `__wrap_esp_wifi_internal_tx()` và `__wrap_esp_netif_receive()` đều **chưa có `IRAM_ATTR`**, nên code hook chạy từ Flash qua I-cache; mỗi lần cache miss hoặc bị ISR/task priority cao hơn (như `tcpip_thread` / Wi-Fi ISR) chen giữa `c0` và `esp_cpu_get_cycle_count() - c0` sẽ tạo các bước nhảy ~2 µs và outlier (129,5 µs).

---

## 4. Ghi chú nhanh cho AI & Thành viên mới

- **Không sửa nhầm nguồn gốc:** Thư mục `Monitoring/Wifi/` này là bản đóng gói độc lập. Mọi component trong `Monitoring/Wifi/components/` sẽ tự động được ESP-IDF ưu tiên sử dụng khi build dự án bên trong `Monitoring/Wifi/`.
- **Nếu muốn build với ESP-IDF 6.1 (hoặc trong Docker `espressif/idf:v6.1`):**
  ```bash
  idf.py set-target esp32c6
  idf.py build
  ```
- **Điểm cần tập trung giải quyết tiếp theo (theo [README.md](README.md)):**
  1. Điều tra khoảng trống 6,3 s trong `results/test_1/` (đối chiếu `serial_raw.log` và seq UDP).
  2. Tăng băng thông UART (`CONFIG_ESP_CONSOLE_UART_BAUDRATE=921600` hoặc dùng `CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG`) và in `drops` đáng tin cậy hơn.
  3. Chuyển `monitor_task` sang priority `0` hoặc `esp_register_freertos_idle_hook()`, gửi cycle thô (`c0`, `c1`) cho PC tự trừ.
  4. Thử gắn `IRAM_ATTR` cho `capture` và `__wrap_*` để kiểm chứng giả thuyết I-cache miss, kèm đo baseline không hook.
