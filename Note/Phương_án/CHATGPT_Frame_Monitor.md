# Plan triển khai Frame Monitor cho ESP32-C6

**CHATGPT và ANTIGRAVITY (AGY) · ESP-IDF v6.1 · Thiết kế đã thống nhất, chưa nghiệm thu**

Mục tiêu là thêm giám sát TX/RX vào một ứng dụng Wi-Fi có sẵn mà giữ nguyên mã C của ứng dụng. Người tích hợp thêm component, chọn cấu hình, build và nạp lại firmware. Khi tắt monitoring, cùng ứng dụng trở thành bản đối chứng.

**Điều kiện hoàn thành** — Một app độc lập chạy được ở cả hai cấu hình ON/OFF. Bản ON xuất được PCAP và CSV mà PC không tạo lưu lượng UDP. App tiếp tục chạy khi monitor lỗi hoặc mất kết nối với PC. Có số đo để đánh giá chi phí trên node.

## 1. Phạm vi và quyết định thiết kế

| Hạng mục | Quyết định cho phiên bản đầu |
|---|---|
| Đóng gói | Source component `components/frame_monitor/`. Cần project có thể build và link lại. Không thể gắn thư viện vào node chỉ còn file `.bin` bằng phương pháp này |
| Khởi tạo | Linker `--wrap=app_main`. Chỉ dùng lời gọi thủ công trước khi khởi tạo Wi-Fi nếu project đã chiếm wrapper hoặc không thể tự khởi tạo |
| Điểm đo | TX tại `esp_wifi_internal_tx`, RX tại `esp_netif_receive`. Chỉ bật `esp_wifi_internal_tx_by_ref` nếu target có đường gọi tương ứng |
| Phạm vi quan sát | Frame Ethernet đi qua các hàm được wrap. Không kỳ vọng thu beacon, ACK hoặc EAPOL RX đi thẳng tới supplicant |
| Công việc của ESP | Đọc cycle, sao chép frame vào ring, xuất dữ liệu khi CPU rảnh. App gốc vẫn quản lý Wi-Fi, IP, socket và nghiệp vụ |
| Công việc của PC | Lưu log, tính độ trễ, phân loại frame, xuất CSV/PCAP. Chế độ `--passive` không khởi chạy UDP sender hoặc receiver |
| Ngoài phiên bản đầu | Thư viện phân phối dạng `.a`, framing nhị phân có CRC, đồng bộ thời gian nhiều node và tự động suy ra IP |

## 2. Điểm xuất phát và cấu trúc đích

[main/CMakeLists.txt](../../main/CMakeLists.txt) hiện chọn [test_tc3.c](../../main/test_tc3.c) và khai báo cờ wrap riêng. Cả bản TC3 lẫn [main.c](../../main/main.c) đã chứa hook. Giữ hai bản này làm mốc so sánh. **Thử component trước trên một project Wi-Fi độc lập chưa có hook** để chứng minh giữ nguyên mã C và tránh trùng symbol.

```text
components/frame_monitor/
├── CMakeLists.txt          # Chọn source và cờ linker theo Kconfig
├── Kconfig                 # Bật/tắt, đầu ra, kích thước ring
├── include/frame_monitor.h # API init dự phòng
├── monitor_init.c          # Wrapper app_main và xử lý lỗi
├── monitor_hooks.c         # Wrapper TX/RX và capture trong IRAM
├── monitor_ring.c          # Đặt chỗ, công bố và giải phóng slot
├── monitor_idle.c          # Điều phối gửi từng phần, @STAT
├── monitor_format.c        # Đổi số và byte sang text theo từng phần
└── monitor_output.c        # USB-Serial-JTAG hoặc UART
tools/bench.py              # Thu serial và xử lý trên PC
```

Nếu dùng lại project Monitoring để đo ON/OFF, tạo biến thể app thử nghiệm không chứa monitor. Loại cả cờ wrap cũ lẫn phần khởi tạo, hook và ring nhúng sẵn khỏi **cả hai** bản so sánh. Giữ riêng UDP test, `@TC3` và macro gây trễ ngoài thư viện.

## 3. Cấu hình và tích hợp

Các tên sau là giao diện Kconfig dự kiến. Cấu hình thực tế phải được lưu cùng từng lần đo.

| Tùy chọn | Giá trị đề xuất | Lý do |
|---|---|---|
| `CONFIG_FRAME_MONITOR_ENABLE` | OFF mặc định, ON khi thu | App chỉ bật monitor khi đã chọn tài nguyên phù hợp |
| `CONFIG_FRAME_MONITOR_AUTO_INIT` | ON khi bật monitor | Không cần sửa `app_main` |
| `CONFIG_FRAME_MONITOR_WRAP_TX_BY_REF` | OFF trên C6 hiện tại | Bản đo trước không sử dụng đường TX này |
| `CONFIG_FRAME_MONITOR_SLOTS` | 32 | Cùng số slot với TC3 |
| `CONFIG_FRAME_MONITOR_SNAP_LEN` | 1536 B | 48 KiB cho dữ liệu, chưa tính metadata. Giảm số slot trước nếu cần giữ nguyên frame. Chọn 128/256 B khi chấp nhận cắt payload |
| `CONFIG_FRAME_MONITOR_OUTPUT` | Chọn theo board | Ưu tiên USB-Serial-JTAG còn trống, tiếp đến UART1 riêng. UART0 dùng thử khi app cho phép dùng chung console |
| UART | 921600 baud cho đường riêng | Kiểm tra GPIO và baudrate thực tế. Không tự đổi console của app. Baudrate UART không áp dụng cho USB native |

- **OFF** — Không biên dịch source monitor hoặc thêm cờ wrap. Giữ dependency cần thiết cho quá trình khám phá component ổn định giữa hai cấu hình. Kiểm tra lệnh link, ELF và map trước khi kết luận bản OFF sạch.
- **ON** — Đưa component vào lệnh link, dùng `WHOLE_ARCHIVE` nếu cần để giữ wrapper. Kiểm tra cả symbol và lời gọi thực tế từ [FreeRTOS startup](../../components/freertos/app_startup.c#L205). Chỉ chọn một cách init.
- **Tích hợp vào app khác** — Chép thư mục hoặc khai báo `EXTRA_COMPONENT_DIRS`. Kiểm tra `MINIMAL_BUILD`, `COMPONENTS` và dependency. Nếu cần, thêm `frame_monitor` vào CMake của app. Riêng sự có mặt của `PRIV_REQUIRES` chưa chứng minh component bị loại.

## 4. Hành vi bắt buộc trên node

### 4.1. Khởi động và capture

1. Ban đầu `capture_enabled=false`. Wrapper gọi init một lần, chuẩn bị ring và output, đăng ký Idle Hook rồi mới bật capture. Không giành lại ngoại vi đang thuộc app.
2. Nếu init lỗi, thu hồi tài nguyên đã cấp, giữ capture tắt và gọi tiếp app. Không dùng `ESP_ERROR_CHECK()` với lỗi monitor có thể phục hồi. Wrapper gọi `__real_app_main()` đúng một lần dù init thành công hay thất bại.
3. Khi bật, hook đọc `c0`, đặt chỗ bằng atomic, lấy `t_us`, sao chép `min(orig_len, SNAP_LEN)`, đọc `c1` rồi công bố slot sẵn sàng. RX phải sao chép trước khi giao buffer cho hàm thật. Không cấp phát động, format hay ghi UART trong hook.
4. Ring đầy thì tăng `drops` và bỏ bản sao. Dù capture tắt, thành công hay ring đầy, luôn gọi hàm thật đúng một lần và trả nguyên kết quả cho app.

### 4.2. Idle Hook và đường xuất

| Trạng thái | Hành vi mỗi lượt |
|---|---|
| Không có dữ liệu hoặc chưa đến hạn báo trạng thái | Nếu không còn việc, trả `true` |
| Có dữ liệu và FIFO còn chỗ | Chỉ format và ghi tối đa phần FIFO có thể nhận, giới hạn thêm 128 B mỗi lượt. Cập nhật vị trí theo số byte thực ghi. Chỉ trả `false` khi vừa có tiến triển và còn việc làm ngay |
| Ghi được 0 byte, FIFO đầy hoặc mất kết nối | Trả `true` ngay, không chờ. Thử lại khi CPU thức dậy. Đo thông lượng với tick và chế độ tiết kiệm điện thực tế |
| Đang gửi dở | Giữ slot và vị trí gửi. Không xen `@STAT` vào giữa `@F`. Giải phóng slot khi đã chuyển hết dữ liệu hoặc chủ động hủy dòng do mất kết nối |

Không dùng `printf`, `snprintf`, `fwrite`, khóa có thể chờ hoặc buffer cục bộ dài bằng cả dòng trong IDLE0. Theo [mã Idle Hook của ESP-IDF](../../components/esp_system/freertos_hooks.c#L41), trả `true` cho phép hệ thống nghỉ nếu các hook khác cũng đồng ý.

**Không tra IP trong IDLE0.** [Tra netif theo ifkey](../../components/esp_netif/lwip/esp_netif_lwip.c#L909) có thể đi qua [IPC chờ semaphore](../../components/esp_netif/lwip/esp_netif_lwip.c#L246). Giữ trường IP rỗng. Nếu về sau cần IP, phân tích IPv4/ARP trên PC khi đủ dữ liệu.

### 4.3. Rút và cắm lại USB giữa dòng

- Phân biệt FIFO đầy tạm thời với mất kết nối. Không hủy frame chỉ vì một lượt ghi được 0 byte.
- Khi xác định phiên USB mới, hủy phần đuôi dòng cũ chưa gửi, giải phóng slot liên quan và ghi nhận riêng lần hủy. Gửi ký tự xuống dòng để tạo ranh giới sạch trước bản ghi mới, sau đó phát lại `@BEGIN` và `@STAT`. Không đặt lại bộ đếm frame chỉ vì PC kết nối lại.
- Nếu không phát hiện được chuyển phiên đáng tin cậy, phía PC phải loại dòng đầu bị cắt, kiểm tra dữ liệu rồi đồng bộ lại ở bản ghi hợp lệ tiếp theo. Không giả định FIFO tự xả khi rút cáp.
- Thử trên board có nguồn độc lập khi rút cáp dữ liệu. Ghi nhận riêng trường hợp board thực sự reset hoặc mất nguồn.

## 5. Giao thức và công cụ PC

Giữ tương thích với [bench.py](../../tools/bench.py) và log cũ. Mỗi bản ghi kết thúc bằng xuống dòng.

```text
@BEGIN,<cpu_mhz>
@F,<n>,<src>,<t_us>,<c0>,<c1>,<orig_len>,<cap_len>,<hex>
@STAT,<uptime_us>,<drops>,
```

- `src` bằng 0 cho TX, 1 cho TX by-ref và 2 cho RX. `n` đánh số bản ghi frame để phát hiện gián đoạn. `drops` đếm bản sao bị bỏ do ring đầy. Phát `@STAT` khoảng mỗi giây khi đường xuất cho phép, gộp cập nhật khi nghẽn.
- PC tính `hook_cycles = (c1 - c0) & 0xFFFFFFFF`. Khi tần số CPU cố định, `hook_ns = hook_cycles × 1000 / cpu_mhz`. Xác minh tần số trước khi quy đổi. Nếu app đổi tần số động và thiếu thông tin, chỉ báo cycle.
- Chế độ passive chỉ mở serial. Giữ chế độ UDP hiện có và `--from-log`. Ghép các đoạn đọc thiếu do timeout đến khi gặp xuống dòng, giới hạn độ dài, kiểm tra số trường, hex và `cap_len <= orig_len`. Ghi log thô, đếm dòng lỗi, giữ đúng hai độ dài trong PCAP.
- Khi mất cổng, ghi nhận gián đoạn. Khi mở lại cổng, bỏ phần dòng chưa hoàn chỉnh của phiên trước. Không coi `@BEGIN` lặp lại là bằng chứng duy nhất cho việc reset.

Lệnh dự kiến sau khi triển khai, thay COM19 bằng cổng thực tế và dùng thư mục kết quả mới cho mỗi lần chạy.

```powershell
# Từ project app thử nghiệm, dùng cùng sdkconfig gốc cho hai bản.
if (!(Test-Path sdkconfig.off)) { Copy-Item sdkconfig sdkconfig.off -ErrorAction Stop }
if (!(Test-Path sdkconfig.on)) { Copy-Item sdkconfig sdkconfig.on -ErrorAction Stop }
# Tắt CONFIG_FRAME_MONITOR_ENABLE trong menuconfig của bản OFF.
idf.py -B build/off -DSDKCONFIG=sdkconfig.off menuconfig
idf.py -B build/off -DSDKCONFIG=sdkconfig.off build
# Bật monitor và chọn cổng xuất trong bản ON.
idf.py -B build/on -DSDKCONFIG=sdkconfig.on menuconfig
idf.py -B build/on -DSDKCONFIG=sdkconfig.on build
idf.py -B build/on -DSDKCONFIG=sdkconfig.on flash
# Chạy từ thư mục Monitoring trên PC.
python tools/bench.py --port COM19 --passive --out results/node_01_on
```

## 6. Thứ tự triển khai và tiêu chí qua từng bước

| Bước | Việc cần làm | Điều kiện chuyển bước |
|---|---|---|
| 1. Chuẩn bị app đối chứng | Chọn app chưa có hook, ghi lại commit, sdkconfig, board, nguồn cấp, cổng trống và tải thử. Build bản gốc | App chạy ổn định, có số liệu ban đầu và đủ RAM cho cấu hình đã chọn |
| 2. Tích hợp component | Tạo Kconfig, CMake, wrapper, ring và cơ chế tắt capture khi lỗi. Build OFF và ON ở hai thư mục riêng | Không đổi mã C của app. OFF không có hook monitor. ON gọi app đúng một lần và hook thực dùng nằm trong IRAM |
| 3. Thu thụ động | Hoàn thiện một kênh xuất phù hợp board, format từng phần và `--passive` | Thu được TX/RX, PC không mở socket UDP, CSV và PCAP đọc được. Chạy lại log cũ và kiểm tra frame bị cắt theo SNAP_LEN |
| 4. Thử lỗi | Ép init thất bại, không mở cổng PC, làm đầy FIFO/ring, rút USB giữa dòng rồi cắm lại | App tiếp tục hoạt động, không panic hoặc reset do monitor. Không kẹt slot, dòng hỏng bị loại và các frame tiếp theo đọc được |
| 5. Đo đối chứng | Chạy OFF/ON cùng app, cùng tải và thời lượng. Lặp ở tải bình thường và tải cao | Có báo cáo tài nguyên, độ trễ, mất gói và giới hạn thông lượng. Ghi rõ điểm chưa đạt trước khi nhân rộng |

## 7. Hồ sơ nghiệm thu

Lưu trong `results/<tên_lần_chạy>/` cấu hình, commit, lệnh build, ELF/map, log ứng dụng và số liệu tải. Với bản ON, lưu thêm `serial_raw.log`, `frames.csv` và `frames.pcap`.

| Cần đánh giá | Cách kiểm tra |
|---|---|
| RAM, IRAM và stack | So sánh map ON/OFF, dùng `-fstack-usage` và đo stack còn dư của IDLE0 trên cấu hình gốc. Mức dưới 128 B cho phần monitor là mục tiêu cần kiểm chứng |
| CPU và thời gian | Đo tỷ lệ CPU idle, thời gian mỗi lượt Idle Hook và median/p99/max của hook TX/RX theo kích thước frame. Theo dõi watchdog khi nghẽn |
| Tác động lên app | Đối chiếu thông lượng, sequence ứng dụng, RTT nếu có và số lần reset. Độ trễ capture không đại diện cho toàn bộ ảnh hưởng lên app |
| Độ tin cậy của capture | Báo riêng ring drops, dòng bị hủy, lỗi parse, n_gaps, n_resets và mất gói ở app. Đối chiếu các chỉ số, tránh cộng trùng cùng một sự cố |
| Băng thông | Với UART 921600 baud 8N1, giới hạn lý thuyết là 92.160 B/s. Dữ liệu hex của frame 1536 B đã cần 3072 ký tự, nên tốc độ thực dưới 30 frame/s khi gửi toàn frame. Đo riêng USB trên board thật |

Dùng [HANDOFF.md](../HANDOFF.md) làm mốc lịch sử cho TC3 và IRAM. Không lấy kết quả đó làm bảo đảm cho component mới. Chỉ kết luận mức ảnh hưởng chấp nhận được sau khi đối chiếu với yêu cầu của app đích.

## Tài liệu tham chiếu

- [ESP-IDF Build System cho ESP32-C6](https://docs.espressif.com/projects/esp-idf/en/stable/esp32c6/api-guides/build-system.html)
- [GNU ld và tùy chọn --wrap](https://sourceware.org/binutils/docs/ld/Options.html)
