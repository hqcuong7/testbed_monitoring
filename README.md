# In-node Frame Monitoring cho mạng cảm biến không dây (ESP32-C6)

Testbed giám sát lưu lượng ngay trên node, thay cho sniffer ngoài, với mức can thiệp vào hoạt động bình thường của node là tối thiểu.

## 1. Định hướng đề tài

### Mục tiêu

Quan sát lượng thông tin đi qua các điểm đo trên node mà không cần sniffer riêng. Firmware chặn frame tại một điểm, copy lại rồi thả frame đi tiếp để truyền tin diễn ra bình thường. Bản copy được gửi về PC qua đường hữu tuyến (UART hoặc USB native) để theo dõi.

### Yêu cầu từ biên bản họp

| # | Yêu cầu | Tình trạng | Việc còn lại |
|---|---|---|---|
| 1 | Hiểu những gì đã trình bày (EAPOL, ARP...), tìm hiểu "tại sao" | Một phần | ARP đã giải thích được từ nội dung frame. EAPOL RX = 0 mới có giả thuyết (mục 3.3) |
| 2 | ESP chỉ đẩy frame và log. Pcap, tính toán thời gian do PC làm | Gần đạt | ESP vẫn tự trừ `c1 - c0` và đổi frame sang hex. Cần gửi cycle thô và (về sau) byte thô |
| 3 | Chỉ gửi data về PC khi hệ thống rảnh (tìm hiểu chia task FreeRTOS) | Chưa đạt | Monitor đang ở priority 1 và thức dậy mỗi tick. Cần chuyển sang priority 0 hoặc idle hook, và xác định "rảnh" nghĩa là CPU rảnh hay mạng rảnh |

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

**Giai đoạn: prototype bắt frame trên một node, kịch bản UDP hai chiều, đã chạy thật trên phần cứng (ESP-IDF 6.1).**

Kịch bản thử:
- ESP32-C6 gửi UDP 128 byte mỗi 100 ms tới laptop, cổng 5000.
- Laptop gửi UDP 128 byte mỗi 100 ms tới ESP32-C6, cổng 5001.
- Mục tiêu: xem TX và RX bắt được những loại frame nào, và hook tốn bao nhiêu thời gian. Chưa quan tâm RTT.

| Hạng mục | Trạng thái |
|---|---|
| Wrap TX/RX, ring buffer, task monitor | Chạy được trên ESP-IDF 6.1 (lần chạy `test_1`) |
| Tool Python (thu UART, xuất pcap/csv, thống kê) | Chạy được |
| Cycle counter | Hoạt động (`@CYCTEST` = 16181 trong 100 µs, khớp 160 MHz) |
| Hook TX | Bắt được qua `esp_wifi_internal_tx`. Không thấy frame nào qua `_by_ref` trong `test_1` |
| In số 64-bit với PicolibC | Hoạt động (`t_us` hợp lệ) |
| Task monitor | Priority 1, chưa đạt yêu cầu "chỉ chạy khi rảnh" |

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

## 4. Cấu trúc thư mục

```
.
├── CMakeLists.txt          # CMake gốc chuẩn của ESP-IDF
├── main/
│   ├── CMakeLists.txt      # khai báo --wrap cho linker
│   └── main.c              # firmware hiện tại
└── tools/
    └── bench.py            # tool phía PC (bản gốc là monitor.py)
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

Định dạng dòng UART:

```
@BEGIN,<cpu_mhz>
@CYCTEST,<cycles trong 100 us, kỳ vọng ~ cpu_mhz*100>
@F,<n>,<src>,<t_us>,<hook_cycles>,<orig_len>,<cap_len>,<hex>
@STAT,<uptime_us>,<drops>,<esp_ip>
```

| Trường | Ý nghĩa |
|---|---|
| `src` | 0 = `esp_wifi_internal_tx`, 1 = `..._by_ref` (TX), 2 = `esp_netif_receive` (RX) |
| `t_us` | `esp_timer` lúc vào hook (uptime, không phải giờ thật) |
| `hook_cycles` | Số cycle từ lúc vào hook đến lúc sẵn sàng thả frame. 1 cycle = 6,25 ns ở 160 MHz |
| `orig_len` / `cap_len` | Độ dài thật / độ dài đã copy (cắt ở `FRAME_MAX`) |

Cấu hình (đầu file): `WIFI_SSID`, `WIFI_PASS`, `PC_IP`, `PC_PORT`, `ESP_PORT`, `SEND_GAP_MS`, `PAYLOAD`, `FRAME_MAX`, `SLOTS`, `WRAP_TX_BY_REF`. Không commit SSID/mật khẩu thật vào repo, nên chuyển sang Kconfig hoặc một header trong `.gitignore`.

Payload UDP của ESP có số thứ tự (4 byte đầu), dùng để đếm frame bị mất ở phía PC.

### 5.2 Tool PC (`tools/bench.py`)

Yêu cầu: Python 3.10+, `pip install pyserial`.

Nhiệm vụ:
- Mở cổng serial, ghi log thô vào `serial_raw.log`.
- Nhận UDP cổng 5000 và gửi UDP tới ESP cổng 5001 mỗi 0,1 s. IP của ESP lấy tự động từ dòng `@STAT`.
- Khi bấm Ctrl+C, xuất kết quả:

| File | Nội dung |
|---|---|
| `frames.pcap` | Mọi frame bắt được (mở bằng Wireshark). Timestamp là uptime của MCU, nên Wireshark hiển thị năm 1970. Dùng View → Time Display Format → Seconds Since Beginning of Capture |
| `frames.csv` | `n, source, dir, t_us, hook_cycles, hook_ns, orig_len, cap_len, proto, src, dst, dst_mac, src_mac` |
| Màn hình | Số frame theo (hướng, giao thức), `drops`, min/median/p99/max của `hook_ns` theo TX/RX |

Lệnh:

```bash
python tools/bench.py --port COM19 --baud 115200 --out results/test_1
python tools/bench.py --from-log results/test_1/serial_raw.log --out results/test_1_again
```

`--out` phải là thư mục chưa tồn tại. Mô tả trên theo bản gốc tôi viết, bản `bench.py` bạn đang dùng có thể đã khác.

## 6. Build và chạy

```bash
idf.py set-target esp32c6
idf.py build flash
pip install pyserial
python tools/bench.py --port <COM> --baud 115200 --out results/<tên_run>
```

Mở cổng serial có thể reset board. Nếu không, hãy reset sau khi tool đã chạy để không mất các frame lúc kết nối.

Nếu build báo lỗi liên quan `esp_wifi_internal_tx_by_ref` thì đặt `WRAP_TX_BY_REF 0` và xóa cờ wrap tương ứng trong `main/CMakeLists.txt`.

## 7. Hướng phát triển tiếp theo

Theo thứ tự ưu tiên:

1. **Làm rõ khoảng trống 6,3 s** và đảm bảo dữ liệu đáng tin: kiểm tra theo mục 3.4, thêm bước kiểm tra liên tục theo seq payload trong tool.
2. **Tăng băng thông và sửa `drops`**: baud 921600 (`CONFIG_ESP_CONSOLEUART_BAUDRATE=921600`, `--baud 921600`), hoặc console USB-Serial-JTAG. In `drops` định kỳ hoặc kèm mỗi dòng `@F`.
3. **Đáp ứng biên bản họp:**
   - Hạ priority của monitor về 0 hoặc dùng idle hook (`esp_register_freertos_idle_hook`), và đo mức CPU rảnh bằng run-time stats.
   - Gửi cycle thô (`c0`, `c1`) để PC tự trừ. Về sau dùng khung nhị phân (đồng bộ, số thứ tự, CRC) thay cho hex.
   - Xác nhận bằng `grep -rn "rx_eapol" $IDF_PATH/components/esp_wifi $IDF_PATH/components/wpa_supplicant` việc EAPOL RX không qua `esp_netif_receive`.
4. **Đo độ trễ nghiêm túc:** thêm `IRAM_ATTR`, quét nhiều kích thước payload (32 → 1400 byte) ở cả hai chiều, và chạy baseline không hook.
5. **Mở rộng nhiều node:** đồng bộ thời gian giữa các node qua đường hữu tuyến.

Câu hỏi cần nhóm chốt: "hệ thống rảnh" trong biên bản nghĩa là CPU rảnh (không còn task nào sẵn sàng) hay mạng rảnh (không có lưu lượng)?
