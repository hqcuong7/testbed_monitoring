# In-node Frame Monitoring cho mạng cảm biến không dây (ESP32-C6)

Testbed giám sát lưu lượng ngay trên node, thay cho sniffer ngoài, với mức can thiệp vào hoạt động bình thường của node là tối thiểu.

## 1. Định hướng đề tài

### Mục tiêu

Quan sát lượng thông tin đi qua các điểm đo trên node mà không cần sniffer riêng. Firmware chặn frame tại một điểm, copy lại rồi thả frame đi tiếp để truyền tin diễn ra bình thường. Bản copy được gửi về PC qua đường hữu tuyến (UART hoặc USB native) để theo dõi.

### Yêu cầu từ biên bản họp

| # | Yêu cầu | Tình trạng | Ghi chú cập nhật (28/12/2026) |
|---|---|---|---|
| 1 | Hiểu những gì đã trình bày (EAPOL, ARP...), tìm hiểu "tại sao" | **Đạt** | Đã giải thích ARP từ nội dung frame và chứng minh `EAPOL RX = 0` từ mã nguồn `wpa_supplicant` (`wpa_sta_rx_eapol = wpa_sm_rx_eapol`, xem [ARCHITECTURE.md](ARCHITECTURE.md)) |
| 2 | ESP chỉ đẩy frame và log. Pcap, tính toán thời gian do PC làm | **Đạt** | ESP gửi cycle thô `(c0, c1)`; PC (`tools/bench.py`) tự trừ wrap-around 32-bit, tính `hook_ns`, xuất `.pcap`/`.csv` và kiểm tra đứt quãng `n` |
| 3 | Chỉ gửi data về PC khi hệ thống rảnh (tìm hiểu chia task FreeRTOS) | **Đạt (CPU rảnh)** | Đã chuyển sang `esp_register_freertos_idle_hook()` chạy trong `IDLE0` (priority 0), đẩy không chặn từng lát trực tiếp vào TX FIFO phần cứng (stack tối đa 112 B) |
| 4 | Đóng gói thư viện/component không cần sửa code ứng dụng node | **Đạt** | Đã tách thành `components/frame_monitor/` tự khởi tạo qua `--wrap=app_main`, bật/tắt 0-overhead bằng Kconfig, chạy thực tế trên `main/app_udp_clean.c` |

### Nguyên tắc thiết kế

| Nguyên tắc | Cách thực hiện |
|---|---|
| Can thiệp càng thấp trong mô hình OSI càng tốt | Hook sát driver Wi-Fi, không dùng promiscuous mode |
| Hook làm ít việc nhất có thể | Chỉ `memcpy` toàn bộ frame vào ring buffer tĩnh, không printf/UART trong hook |
| Đường truyền tin chính không bị chờ log | Việc đẩy log về PC để task monitor làm khi CPU rảnh |
| ESP không xử lý dữ liệu | Pcap, phân loại giao thức, đổi đơn vị thời gian đều ở PC |
| Chỉ số quan trọng nhất là **độ trễ** | Đo thời gian hook chen vào mỗi frame bằng cycle counter |

### Điểm đo

| Chiều | Hàm được wrap | Ý nghĩa |
|---|---|---|
| TX | `esp_wifi_internal_tx` (và `esp_wifi_internal_tx_by_ref`) | Frame đi từ netif xuống driver Wi-Fi |
| RX | `esp_netif_receive` | Frame đi từ driver Wi-Fi lên netif |

Wrap dùng cơ chế `--wrap` của linker, nên có hiệu lực ngay từ lúc khởi động, kể cả giai đoạn DHCP và ARP lúc mới kết nối.

## 2. Giai đoạn hiện tại

**Giai đoạn: đã đóng gói thành ESP-IDF Component độc lập (`components/frame_monitor/`) tích hợp không cần sửa mã nguồn `.c` của ứng dụng, đã kiểm chứng thực tế trên ESP32-C6 (ESP-IDF v6.1).**

| Hạng mục | Trạng thái |
|---|---|
| Component độc lập `components/frame_monitor/` (`--wrap=app_main` + Kconfig ON/OFF) | **Hoàn thành**, đã build kiểm chứng ON vs OFF (OFF = 0 byte, 0 cờ `--wrap`) và chạy thực tế trên `app_udp_clean.c` |
| Hook TX/RX đặt trong IRAM (`IRAM_ATTR`) | **Hoàn thành** — chiếm **366 B** IRAM (component) / **338 B** (bản cũ); loại bỏ hoàn toàn cụm trễ ~2 µs do flash I-cache miss, jitter giảm từ >11 µs xuống **50–69 ns** |
| Đẩy log khi CPU rảnh (`IDLE0` Idle Hook, priority 0) | **Hoàn thành** — xuất không chặn trực tiếp vào TX FIFO (hỗ trợ `UART0`, `UART1` riêng, `USB-Serial-JTAG`), không dùng `stdio`, stack tối đa **112 B** (`-fstack-usage`) |
| Băng thông UART `921600` baud & `@STAT`/`drops` định kỳ 1s | **Hoàn thành** — **0 drops, 0 lỗi dòng, 0 `n_gaps`** ở cả chế độ thường lẫn tải cao ~80 frame/s (`test_tc3`) |
| Gửi cycle thô `(c0, c1)` & Tool PC (`tools/bench.py`) | **Hoàn thành** — PC tự trừ `(c1 - c0) & 0xFFFFFFFF`, hỗ trợ `--passive` (chỉ thu serial) và `--gap` |

## 3. Kết quả `test_1`

Lần chạy: 939 frame trong 37,6 s, UART 115200 baud, kích thước UDP duy nhất là 128 byte (frame 170 byte). Có 4 dòng log bị bỏ qua vì hỏng.

### 3.1 Bắt được những gì

| Chiều | Số frame | Thành phần |
|---|---|---|
| TX | 316 | UDP 5000 (303), ARP (9), EAPOL (2), DHCP (2) |
| RX | 623 | UDP 5001 từ laptop (266), ARP (129), IPv6 (60), UDP khác như SSDP, mDNS (84), EtherType lạ (82), IGMP (2) |

Khoảng 57% frame RX không liên quan tới thí nghiệm. Đó là broadcast và multicast mà AP chuyển tới mọi client. Khi phân tích độ trễ cần lọc theo `proto` hoặc cổng.

### 3.2 Độ trễ hook

Đo bằng cycle counter ở 160 MHz (1 cycle = 6,25 ns), chỉ gồm phần hook chen vào trước khi frame được thả đi.

| Chiều | n | min | median | p99 | max |
|---|---|---|---|---|---|
| TX | 316 | 3,1 µs | 10,7 µs | 15,6 µs | 129,5 µs |
| RX | 623 | 2,0 µs | 3,75 µs | 10,9 µs | 11,5 µs |

Nhận xét:
- Lớn hơn nhiều so với kỳ vọng. Một lần `memcpy` 170 byte chỉ cỡ vài trăm ns.
- Giá trị rời rạc thành từng cụm cách nhau khoảng 2 µs, và gần như không phụ thuộc kích thước frame (hệ số tương quan TX khoảng 0,08). Nhưng cả run chỉ có một kích thước, nên chưa kết luận được.
- **Giả thuyết, chưa kiểm chứng:** hook chạy từ flash qua I-cache, mỗi lần trượt cache tốn cỡ 2 µs. Cách kiểm tra: thêm `IRAM_ATTR` cho các hàm wrap và `capture`, hoặc đo riêng từng pha.
- `hook_ns` là thời gian thực kể cả khi bị task hoặc ISR khác chen vào. Outlier 129 µs chỉ xuất hiện một lần.
- Chưa có baseline không hook để so sánh.

### 3.3 Vì sao thấy (hoặc không thấy) từng loại frame

| Frame | Thấy? | Giải thích |
|---|---|---|
| ARP TX/RX | Có | Do lwIP tự sinh và nhận, đi qua ranh giới netif/driver. Chi tiết bên dưới |
| IP/UDP/DHCP/IPv6 | Có | Như trên |
| EAPOL TX | Có (2 frame) | Key Info `0x010a` và `0x030a` là bản tin 2 và 4 của bắt tay 4 bước, gửi qua `esp_wifi_internal_tx` |
| EAPOL RX | **Không** (0 frame) | Bản tin 1 và 3 từ AP không thấy. **Giả thuyết:** thư viện Wi-Fi đưa EAPOL thẳng cho supplicant (`wpa_sm_rx_eapol`) mà không qua `esp_netif_receive`. Chưa chứng minh |
| Beacon, management, ACK | Không | Không đi qua hai hàm này. Hook chỉ thấy frame Ethernet đã được driver chuyển đổi |
| EtherType lạ (82 frame) | Có | Là broadcast định kỳ khoảng 1 s từ vài thiết bị mạng. `0x893a` là IEEE 1905.1 (đích `01:80:c2:00:00:13`), `0x88b7` là OUI Extended EtherType. Các giá trị `0x8ffd`, `0x2589`, `0x8d8d`, `0x3689` chưa xác định |

Chi tiết ARP trong `test_1` (đọc từ nội dung frame):
- 3 ARP probe (sender `0.0.0.0`, target là IP vừa được cấp) lúc 0,06, 0,45 và 0,55 s, kiểm tra trùng IP.
- ARP hỏi MAC laptop lúc 1,056 s, laptop trả lời lúc 1,077 s, ngay sau đó là gói UDP đầu tiên.
- Lúc 2,2 s laptop hỏi ESP (RX) và ESP trả lời (TX) trong cùng một mili giây.
- 4 gói gratuitous ARP (sender = target = IP của ESP) cách nhau 1 s rồi dừng. Nguyên nhân chưa xác định.
- Chiều RX: 127 trong 129 ARP là broadcast hỏi IP của máy khác, chỉ 2 gói nhắm vào ESP.

Frame `Neighbor Solicitation` (ICMPv6) trong Wireshark là RX: MAC nguồn không phải ESP, đích là multicast, target không phải địa chỉ link-local của ESP. ESP không gửi gói IPv6 nào.

### 3.4 Vấn đề chưa giải quyết

**Khoảng trống 6,3 s trong capture.** Số thứ tự trong payload UDP cho thấy: ESP gửi seq 0 → 365 nhưng chỉ có 303 gói, thiếu một khối liên tục seq 277–339 (khoảng 28,8 → 35,1 s). seq của ESP vẫn tiếp tục nên ESP không reboot, và không thấy EAPOL hay DHCP mới nên không phải rớt mạng rồi nối lại. Ở chiều RX, seq phía laptop chạy 23 → 287 rồi **bắt đầu lại từ 0** lúc 37,4 s. Cùng khoảng thời gian đó, bộ đếm `n` trong CSV bị lùi 108 giá trị. Nhiều khả năng đây là một sự cố, nhưng chưa chứng minh được.

Cách xác định: (1) so với capture Wireshark trên laptop xem seq 277–339 có tới laptop không, nếu có thì mất ở đường giám sát, nếu không thì mất ở đường Wi-Fi; (2) tìm trong `serial_raw.log` quanh đoạn đó; (3) kiểm tra có tiến trình gửi UDP nào trên laptop bị chạy lại lúc khoảng 37 s không.

**UART gần bão hòa.** Mỗi dòng `@F` cho frame 170 byte dài khoảng 370 ký tự. Với khoảng 25 frame/s, tải khoảng 9,3 KB/s, chiếm khoảng 80% dung lượng 115200 baud. Đây có thể là nguồn của 4 dòng bị hỏng.

**Giá trị `drops` không đáng tin.** `@STAT` chỉ được in khi monitor rảnh, mà ở mức tải này gần như không bao giờ rảnh. Con số "Ring drops: 0" có thể là số cũ.

### 3.5 Kết quả các đợt nâng cấp sau `test_1` (`921600` baud, Idle Hook, `IRAM_ATTR`, `frame_monitor`)

| Đợt chạy (`results/`) | Cấu hình chính | Tổng frame / Thời lượng | Drops / Lỗi dòng / `n_gaps` | Độ trễ UDP 170B TX (`min / med / p99 / max`) | Độ trễ UDP 170B RX (`min / med / p99 / max`) |
|---|---|---:|---:|---:|---:|
| `test_no_iram` | 921600, Idle Hook, không `IRAM_ATTR` | 1243 / 63,3 s | 0 / 0 / 0 | 2869 / 8806 / 13269 / 15431 ns | 2600 / 3375 / 9762 / 13888 ns |
| `test_with_iram` | 921600, Idle Hook, có `IRAM_ATTR` | 814 / 56,0 s | 0 / 0 / 0 | **2844 / 2856 / 2900 / 2912 ns** | **2581 / 2606 / 2650 / 2650 ns** |
| `test_tc3` | Tải cao đan xen (~80 frame/s, TX 20 ms) | 3212 / 40,1 s | 0 / 0 / 0 | 2044 / 2856 / 2900 / 47381 ns *(all TX)* | 1988 / 2600 / 2650 / 8769 ns *(all RX)* |
| [Passive](results/test_component_passive/) | Component ON, PC chỉ thu serial | 619 / 65,33 s uptime | 0 / 0 / 0 | 2762 / 2775 / 2806 / 2812 ns | Không có UDP ứng dụng RX |
| [Active](results/test_component_active/) | Component ON, UDP hai chiều, UART0 | 1411 / 73,34 s uptime | 0 / 1 / 1 | 2762 / 2775 / 2806 / 2806 ns | 2494 / 2519 / 2550 / 2556 ns |

### 3.6 Kết quả component ngày 28/12/2026

Cả hai lần chạy dùng [app_udp_clean.c](main/app_udp_clean.c) và tự khởi tạo monitor qua `--wrap=app_main`. Active và Passive là chế độ của PC. Phép đo hiệu năng ứng dụng khi tắt monitor vẫn cần thực hiện.

Bảng đếm bản ghi `@F` trong phiên sau lần khởi động cuối, loại 25 bản ghi cũ ở Passive và 31 ở Active. Uptime là thời điểm frame cuối tính từ lúc khởi động. Độ trễ chỉ tính trên frame UDP ứng dụng 170 B xuất thành công. Cột `n_gaps` tính trên dữ liệu đã parse của phiên đó.

**Active thu được UDP hai chiều.** ESP `192.168.186.166` gửi 709 frame tới PC `192.168.186.5:5000`. Chiều về có 665 frame tới cổng 5001 của ESP. Hook TX xác nhận frame đi qua điểm đo trên ESP. Muốn xác nhận số gói tới PC cần thêm bộ đếm tại nơi nhận.

**UART0 làm hỏng một dòng dù ring báo 0 drops.** [Log Wi-Fi chen giữa frame 27](results/test_component_active/serial_raw.log#L89) khiến CSV và PCAP của phiên chính chỉ có 1410 frame, gồm 664 UDP RX ứng dụng. Ghép hai phần hex trong log cho đủ 170 B và xác nhận sequence 46. Xem [HANDOFF mục 3.3](Note/HANDOFF.md) để đối chiếu toàn bộ file.

## 4. Cấu trúc thư mục

```
.
├── CMakeLists.txt                   # CMake gốc chuẩn của ESP-IDF
├── sdkconfig.defaults               # Cấu hình mặc định (UART0 921600, IDLE stack, log WARN)
├── ARCHITECTURE.md                  # Sơ đồ kiến trúc & call-flow chi tiết
├── Note/
│   ├── HANDOFF.md                   # Bàn giao ngữ cảnh & trạng thái dự án
│   └── Phương_án/                   # Tài liệu phân tích thiết kế component frame_monitor
├── components/
│   ├── frame_monitor/               # Component giám sát độc lập (Kconfig, --wrap, IRAM, IDLE0 FIFO)
│   └── ...                          # 16 component ESP-IDF v6.1 đóng gói tự chứa
├── main/
│   ├── CMakeLists.txt               # Chọn APP_SRC (mặc định app_udp_clean.c)
│   ├── app_udp_clean.c              # App Wi-Fi + UDP thuần (không chứa code monitor)
│   ├── main.c                       # Firmware prototype cũ (nhúng sẵn hook)
│   └── test_tc3.c                   # Biến thể kiểm thử tải cao đan xen TC3
├── results/                         # Dữ liệu chạy thực tế (test_1, test_3, test_no_iram, test_with_iram, test_tc3, test_component_*)
└── tools/
    └── bench.py                     # Tool PC (921600 baud, c0/c1, --passive, --gap, xuất pcap/csv)
```

Nếu muốn nhiều biến thể firmware mà không phải copy đè lên file cũ: tạo `main/fw_<tên>.c` cho mỗi biến thể (mỗi file có `app_main` riêng), và trong `main/CMakeLists.txt` chọn file bằng biến `FW`:

```cmake
set(FW "baseline" CACHE STRING "Bien the firmware: main/fw_<FW>.c")
idf_component_register(SRCS "fw_${FW}.c" INCLUDE_DIRS "."
                       PRIV_REQUIRES esp_wifi esp_netif esp_event esp_timer nvs_flash lwip)
target_compile_definitions(${COMPONENT_LIB} PRIVATE FW_NAME="${FW}")
```

```
idf.py -B build/ringfix -DFW=ringfix build flash
```

Mỗi `-B build/<tên>` cho một thư mục build riêng. Mọi biến thể phải định nghĩa đủ ba hàm `__wrap_*`, vì cờ `--wrap` áp dụng chung. Chưa chạy thử cách này trên ESP-IDF 6.1.

## 5. Hai file code đang dùng

### 5.1 Firmware (`main/main.c`)

Luồng hoạt động:

1. `app_main` đọc thử cycle counter (`@CYCTEST`), rồi tạo task monitor.
2. Kết nối Wi-Fi (STA, tắt power save), sau đó chạy lưu lượng UDP hai chiều.
3. Mỗi frame qua hook thực hiện:
   `đọc cycle (c0)` → `lấy slot` → `đọc esp_timer` → `memcpy` → `đọc cycle` → `đánh dấu ready` → `gọi hàm gốc`.
4. Task monitor rút slot theo thứ tự và in ra console khi rảnh.

**Ring buffer** là mảng 32 slot cố định (mỗi slot `FRAME_MAX = 1536` byte, khoảng 50 KB RAM), nhiều producer (các hook), một consumer (monitor), dùng atomic CAS nên không cần khóa. Ring đầy thì bỏ frame và tăng `drops`. Ở RX phải copy **trước** khi gọi hàm gốc vì buffer có thể bị giải phóng ngay sau đó.

Định dạng dòng UART hiện tại:

```
@BEGIN,<cpu_mhz>
@CYCTEST,<cycles trong 100 us, kỳ vọng ~ cpu_mhz*100>
@F,<n>,<src>,<t_us>,<c0>,<c1>,<orig_len>,<cap_len>,<hex>
@STAT,<uptime_us>,<drops>,<esp_ip>
```

| Trường | Ý nghĩa |
|---|---|
| `src` | 0 = `esp_wifi_internal_tx`, 1 = `..._by_ref` (TX), 2 = `esp_netif_receive` (RX) |
| `t_us` | `esp_timer` lúc vào hook (uptime, không phải giờ thật) |
| `c0`, `c1` | Giá trị cycle counter thô lúc vào và lúc kết thúc phần hook; PC tự trừ `(c1 - c0) & 0xFFFFFFFF` (1 cycle = 6,25 ns ở 160 MHz) |
| `orig_len` / `cap_len` | Độ dài thật / độ dài đã copy (cắt ở `SNAP_LEN` / `FRAME_MAX`) |
| `esp_ip` | Có thể để trống ở chế độ passive (`frame_monitor` không tra IP trong `IDLE0` để tránh block lwIP IPC) |

Cấu hình (đầu file): `WIFI_SSID`, `WIFI_PASS`, `PC_IP`, `PC_PORT`, `ESP_PORT`, `SEND_GAP_MS`, `PAYLOAD`, `FRAME_MAX`, `SLOTS`, `WRAP_TX_BY_REF`. Không commit SSID/mật khẩu thật vào repo, nên chuyển sang Kconfig hoặc một header trong `.gitignore`.

Payload UDP của ESP có số thứ tự (4 byte đầu), dùng để đếm frame bị mất ở phía PC.

### 5.2 Tool PC (`tools/bench.py`)

Yêu cầu: Python 3.10+, `pip install pyserial`.

Nhiệm vụ:
- Mở cổng serial, ghi log thô vào `serial_raw.log`.
- Ở Active, PC nhận UDP cổng 5000 và gửi tới cổng 5001 của ESP mỗi 0,1 s theo cấu hình mặc định. Component để trống IP trong `@STAT`, nên cần truyền `--esp-ip`. Kiểm tra lại `PC_IP` trong firmware khi đổi mạng.
- Khi bấm Ctrl+C, xuất kết quả:

| File | Nội dung |
|---|---|
| `frames.pcap` | Mọi frame bắt được (mở bằng Wireshark). Timestamp là uptime của MCU, nên Wireshark hiển thị năm 1970. Dùng View → Time Display Format → Seconds Since Beginning of Capture |
| `frames.csv` | `n, source, dir, t_us, hook_cycles, hook_ns, orig_len, cap_len, proto, src, dst, dst_mac, src_mac` |
| Màn hình | Số frame theo (hướng, giao thức), `drops`, min/median/p99/max của `hook_ns` theo TX/RX |

Lệnh:

```bash
# Chế độ passive (chỉ thu serial, mặc định 921600 baud):
python tools/bench.py --port COM19 --passive --out results/passive_next

# Chế độ active (thu serial + gửi/nhận UDP 2 chiều):
python tools/bench.py --port COM19 --esp-ip 192.168.186.166 --out results/active_next

# Xuất lại offline từ log đã lưu (tương thích cả log cũ 8 trường lẫn log mới 9 trường):
python tools/bench.py --from-log results/test_component_passive/serial_raw.log --out results/test_again
```

`--out` phải là thư mục chưa tồn tại.

## 6. Build và chạy

```bash
idf.py set-target esp32c6
idf.py menuconfig          # Tuỳ chỉnh trong mục "In-Node Frame Monitor" (bật/tắt, kênh UART0/UART1/USJ, SNAP_LEN, SLOTS)
idf.py build flash
pip install pyserial
python tools/bench.py --port <COM> --passive --out results/<tên_run>
```

Để chuyển giữa app sạch (`app_udp_clean.c`) và các bản legacy (`main.c`, `test_tc3.c`):
```bash
idf.py -DAPP_SRC=app_udp_clean.c build   # mặc định, dùng components/frame_monitor
```
*(Khi build bản legacy `main.c`/`test_tc3.c`, cần tắt `CONFIG_FRAME_MONITOR_ENABLE` để tránh trùng ký hiệu `--wrap`.)*

## 7. Hướng phát triển tiếp theo

Theo thứ tự ưu tiên:

1. **Nghiệm thu toàn diện `components/frame_monitor/`:** tách phiên log trước khi sắp xếp theo uptime, kiểm thử kênh xuất độc lập (`USB-Serial-JTAG`, `UART1`), test rút/cắm cáp, và đo high-water mark stack `IDLE0` lúc runtime trên stack gốc `1536 B`.
2. **Quét kích thước payload & đo đối chứng ON/OFF:** quét nhiều kích thước payload (`32 → 1400` byte, kèm chế độ `SNAP_LEN=128/256`) và so sánh trực tiếp ON (`CONFIG_FRAME_MONITOR_ENABLE=y`) vs OFF (`=n`) về thông lượng, RTT và % CPU rảnh (FreeRTOS run-time stats).
3. **Tối ưu đường truyền khi tải cực cao:** cân nhắc khung nhị phân (đồng bộ, seq, CRC16) thay cho hex khi cần vượt ngưỡng băng thông UART `921600`.
4. **Mở rộng nhiều node:** gắn `components/frame_monitor/` sang các project node khác (không sửa `.c`) và đồng bộ mốc thời gian `t_us` giữa các node qua đường hữu tuyến.
