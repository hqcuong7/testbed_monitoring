# Báo cáo tiến độ — Tích hợp giám sát frame vào ứng dụng ESP32-C6

**Ngày 28/12/2026 · ESP-IDF v6.1 · Wi-Fi · FreeRTOS**

## 1. Mục tiêu và kết quả chính

Mục tiêu là quan sát các frame đi qua node mà vẫn để ứng dụng tự quản lý Wi-Fi, cảm biến và quá trình gửi nhận dữ liệu. Để làm được điều này, em đã tách phần giám sát trước đây nằm trong chương trình thử UDP thành component `frame_monitor`. Ứng dụng chỉ cần khai báo dependency trong CMake. Khi build, linker chuyển hướng các lời gọi cần giám sát qua component.

Em đã thử trên ứng dụng UDP hai chiều và ứng dụng đọc cảm biến SHT3x. Trong phiên cảm biến chính, em giải mã được **33 bản tin JSON liên tiếp** từ PCAP. Thử nghiệm UDP cũng phát hiện một lỗi trên đường xuất dữ liệu. **Dù ring buffer báo 0 drops, một cảnh báo Wi-Fi chen vào giữa dòng dữ liệu trên UART0 khiến PC bỏ qua một frame.**

## 2. Tách monitoring thành component

Trước đây, logic kết nối Wi-Fi, tạo tải UDP, chặn frame và xuất log cùng nằm trong một file C. Khi đổi ứng dụng thử nghiệm, phần giám sát cũng phải được mang theo. Với cách tổ chức mới, mã ứng dụng và mã giám sát được biên dịch thành các component riêng.

| File | Trách nhiệm |
|---|---|
| [main/app_udp_clean.c](main/app_udp_clean.c) | Ứng dụng hiện tại đọc SHT3x qua I²C và gửi JSON qua UDP |
| [main/CMakeLists.txt](main/CMakeLists.txt#L8) | Chọn ứng dụng và khai báo dependency `frame_monitor` |
| [Kconfig](components/frame_monitor/Kconfig) và [CMakeLists.txt](components/frame_monitor/CMakeLists.txt) | Chọn chế độ bật/tắt, điểm đo, kích thước bộ đệm, đầu ra và cờ linker |
| [monitor.c](components/frame_monitor/monitor.c) | Khởi tạo monitor, đăng ký Idle Hook và gọi ứng dụng gốc |
| [monitor_hooks.c](components/frame_monitor/monitor_hooks.c) | Chặn đường TX/RX, đo cycle và chuyển tiếp lời gọi |
| [monitor_ring.c](components/frame_monitor/monitor_ring.c) | Quản lý các slot chứa bản sao frame |
| [monitor_uart.c](components/frame_monitor/monitor_uart.c) | Định dạng dữ liệu và ghi từng phần vào FIFO khi CPU rảnh |

Trong project này, `main/CMakeLists.txt` thêm component vào danh sách dependency khi chọn ứng dụng sạch. Đoạn dưới đây lược bớt các dependency khác.

```cmake
if(APP_SRC STREQUAL "app_udp_clean.c")
    list(APPEND priv_reqs frame_monitor)
endif()

idf_component_register(SRCS "${APP_SRC}"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES ${priv_reqs})
```

**Vì sao app không cần `#include "frame_monitor.h"`?** Chỉ thị `#include` đưa nội dung header vào file đang biên dịch. File trực tiếp gọi `frame_monitor_init()` là `monitor.c`, và chính file này đã include header. App chỉ định nghĩa `app_main()`. CMake đưa hai component vào cùng bản build, còn linker nối các lời gọi giữa chúng.

## 3. Linker và cơ chế `--wrap`

### 3.1. Từ mã C đến firmware

```text
sdkconfig + CMakeLists.txt
          │
          ▼
 CMake sinh quy tắc build → Ninja chạy các lệnh
          │
          ├─ app_udp_clean.c → object → libmain.a
          ├─ monitor*.c      → object → libframe_monitor.a
          └─ app_startup.c   → object → libfreertos.a
                                      │
                   Các thư viện khác ─┤
                   Linker script ─────┤
                   Cờ --wrap ─────────┤
                                      ▼
                              Linker → ELF và map
                                      │
                                      ▼
                              Ảnh ứng dụng .bin
```

Compiler dịch từng file C thành object chứa mã máy. Một object có thể gọi hàm được định nghĩa ở object khác. Ví dụ, FreeRTOS biết tên và kiểu của `app_main()` khi biên dịch, nhưng địa chỉ thực thi của hàm được xác định ở bước liên kết.

Linker tìm định nghĩa tương ứng với mỗi tên hàm hoặc biến được tham chiếu, gọi là **symbol**. Nó bố trí mã và dữ liệu theo linker script, rồi điều chỉnh các vị trí cần địa chỉ cụ thể. Có thể kiểm tra symbol và lệnh gọi trong ELF, đồng thời dùng file map để xem dung lượng từng vùng nhớ. Cơ chế này yêu cầu liên kết lại firmware và nạp ảnh mới lên node.

### 3.2. Tự khởi tạo trước ứng dụng

Trong [startup của FreeRTOS](components/freertos/app_startup.c#L205), task chính gọi hàm do ứng dụng cung cấp.

```c
extern void app_main(void);
app_main();
```

Khi bật `CONFIG_FRAME_MONITOR_ENABLE` và `CONFIG_FRAME_MONITOR_AUTO_INIT`, component thêm dòng sau vào cấu hình liên kết.

```cmake
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=app_main")
```

`-Wl,` chuyển tùy chọn cho linker. Với `--wrap=app_main`, linker nối tham chiếu chưa được định nghĩa tới `app_main` với `__wrap_app_main`. Trong wrapper, tham chiếu tới `__real_app_main` được nối trở lại `app_main` gốc. Đây là đoạn mã thực tế trong [monitor.c](components/frame_monitor/monitor.c#L72).

```c
extern void __real_app_main(void);

void __wrap_app_main(void)
{
    (void)frame_monitor_init();
    __real_app_main();
}
```

| Bản build | Thứ tự thực thi khi khởi động |
|---|---|
| OFF | FreeRTOS → `app_main()` |
| ON, tự khởi tạo | FreeRTOS → `__wrap_app_main()` → `frame_monitor_init()` → trở về wrapper → `app_main()` |

Việc chuyển hướng diễn ra **khi link**. Việc khởi tạo diễn ra **khi ESP chạy**. Lời gọi đã được compiler giải quyết nội bộ hoặc inline có thể nằm ngoài phạm vi của `--wrap`. Ở đây, startup và ứng dụng thuộc hai object khác nhau nên linker có thể xử lý tham chiếu ngoài.

### 3.3. Chặn frame tại ranh giới netif và driver

| Chiều | Hàm được wrap | Thời điểm quan sát |
|---|---|---|
| TX | `esp_wifi_internal_tx` | Khi netif giao frame cho driver Wi-Fi |
| RX | `esp_netif_receive` | Khi driver giao frame lên netif |
| TX theo tham chiếu | `esp_wifi_internal_tx_by_ref` | Có cờ wrap, chưa ghi nhận lưu lượng qua đường này trong các lần đo trên C6 |

Hook đọc cycle đầu `c0`, lấy slot, ghi timestamp, sao chép frame và đọc `c1`. Sau đó hook công bố slot đã sẵn sàng và gọi hàm gốc. Ở RX cần sao chép trước khi gọi hàm gốc vì tầng nhận có thể giải phóng buffer. Khi hết slot, monitor tăng `drops` và tiếp tục chuyển frame gốc.

![Luồng khởi tạo, chặn frame TX/RX và gửi bản sao về PC](report/Figures/frame_monitor_dataflow.svg)

*Hình 1. Luồng dữ liệu của Frame Monitor trên ESP32-C6 với cấu hình UART0.*

Khi khởi động, `frame_monitor_init()` gọi `fm_ring_reset()` và `fm_out_init()`, đăng ký `fm_idle_hook()` với FreeRTOS rồi bật cờ `g_fm_capture_enabled`. Sau đó wrapper gọi ứng dụng gốc.

Khi có lưu lượng, mũi tên xanh dương chỉ đường đi của frame gốc. Mũi tên xanh lá chỉ đường đi của bản sao và thời điểm FreeRTOS gọi Idle Hook. Hook TX/RX ghi vào ring ngay trong tác vụ truyền hoặc nhận. Khi CPU rảnh, Idle Hook đọc slot và gửi từng phần qua UART0. Sau khi gửi xong dòng dữ liệu, `fm_ring_consume()` giải phóng slot để ghi frame tiếp theo.

Điểm đo này quan sát frame Ethernet đi qua các hàm trên. Beacon và ACK ở tầng vô tuyến nằm ngoài phạm vi đo. Một frame TX xuất hiện trong PCAP cho biết node đã chuyển frame tới điểm đo. Để xác nhận PC nhận được gói, cần đối chiếu thêm dữ liệu ở phía nhận.

## 4. Thử nghiệm và chi phí giám sát

**ON/OFF** là cấu hình firmware khi build. **Active/Passive** là chế độ của [bench.py](tools/bench.py#L56) khi chạy trên PC. Cả hai lần đo dưới đây đều bật monitor. Passive chỉ thu serial. Active chạy thêm hai luồng gửi và nhận UDP để tạo lưu lượng hai chiều. Ngoài ra, [bench.py](tools/bench.py) đã được cập nhật cơ chế tự động tách phiên theo `@BEGIN` (và dự phòng theo chỉ số `n` quay lui) trước khi sắp xếp theo `t_us`, giúp tách riêng phiên chính ra khỏi các frame cũ trước khi nhấn reset.

### 4.1. UDP hai chiều

ESP32-C6 chạy ở 160 MHz, UART0 ở 921600 baud. Ứng dụng thử nghiệm dùng payload UDP 128 B, tương ứng frame Ethernet 170 B. Bảng chỉ tính phiên chính sau khi reset, loại 25 dòng frame cũ ở Passive và 31 ở Active.

| Chỉ số | [Passive](results/test_component_passive/) | [Active](results/test_component_active/) |
|---|---:|---:|
| Uptime ở frame cuối | 65,33 s | 73,34 s |
| Frame trong log thô | 619 | 1.411 |
| Frame xuất được sang CSV/PCAP | 619 | 1.410 |
| UDP ứng dụng TX / RX trong log thô | 601 / 0 | 709 / 665 |
| Ring drops được báo cáo | 0 | 0 |

PC tính số cycle bằng `(c1 - c0) & 0xFFFFFFFF` để xử lý trường hợp bộ đếm 32 bit quay vòng. Ở 160 MHz, một cycle tương ứng 6,25 ns.

| Active, UDP 170 B | Số mẫu hợp lệ | Trung vị | P99 | Lớn nhất |
|---|---:|---:|---:|---:|
| TX | 709 | 2,775 µs | 2,806 µs | 2,806 µs |
| RX | 664 | 2,519 µs | 2,550 µs | 2,556 µs |

Khoảng `c0 → c1` đo phần lấy slot và sao chép trong hook. Chi phí xuất UART, thời gian truyền qua mạng và ảnh hưởng đến chu kỳ chạy của app cần được đo riêng.

Theo [kết quả so sánh hai bản build](Note/HANDOFF.md#L45-L47), bật monitor tăng 368 B IRAM, 50.368 B DRAM ở `.bss` và 2.376 B ở `.flash.text`. Riêng 32 slot × 1536 B đã chiếm 49.152 B. Khi chuyển sang node ít RAM, có thể giảm số slot hoặc giới hạn số byte sao chép mỗi frame.

### 4.2. Ứng dụng cảm biến SHT3x

Ứng dụng hiện tại đọc nhiệt độ, độ ẩm qua I²C trên GPIO 6/7 và gửi JSON qua UDP tới cổng 5000 khoảng mỗi giây. Trong [PCAP cảm biến](results/test_sht3x/frames.pcap), 35 bản tin JSON đều có `ok=1`. Hai bản tin thuộc phiên cũ. Phiên chính có **101 frame, trong đó 33 bản tin cảm biến mang sequence liên tục từ 0 đến 32**. Dữ liệu đọc lại được trực tiếp từ payload mà ứng dụng gửi qua mạng.

## 5. Lỗi log Wi-Fi chen vào dữ liệu monitoring trên UART0

### 5.1. Dấu hiệu và bằng chứng

Trong CSV Active, sequence UDP RX nhảy từ 45 lên 47. Khi đối chiếu [dòng 89 của log thô](results/test_component_active/serial_raw.log#L89), em tìm thấy frame `n=27` tại `t_us=2732125`. Dòng dưới đây rút gọn phần hex để chỉ rõ vị trí bị ngắt.

```text
@F,27,2,2732125,88171470,88171873,170,170,<hex đầu>W (2967) wifi:<ba-add>...
<hex còn lại>
```

Sau khi bỏ phần cảnh báo và ghép hai đoạn hex, em khôi phục đủ **170 byte**. Bốn byte đầu payload UDP cho giá trị **46** theo little-endian. Như vậy, hook đã bắt được gói này. PC loại dòng khi phân tích do bản ghi bị chia đôi.

### 5.2. Vì sao 0 drops vẫn thiếu frame?

Monitor và console Wi-Fi cùng ghi lên UART0. [Idle Hook](components/frame_monitor/monitor_uart.c#L287) gửi từng phần theo dung lượng FIFO còn trống. Giữa hai lần ghi, hệ thống có thể xuất cảnh báo Wi-Fi lên cùng cổng. Khi đó PC nhận một dòng `@F` chứa cả ký tự log và một dòng tiếp theo chỉ có phần đuôi hex.

| Chỉ số | Phạm vi theo dõi | Quan sát ở phiên Active |
|---|---|---|
| `drops` | Bản sao bị bỏ vì ring đầy | 0 |
| `n` | Thứ tự bản ghi của monitor | Log thô liên tục 0–1410, CSV thiếu 27 |
| `seq` | Thứ tự UDP do ứng dụng tạo | CSV thiếu 46, tìm lại được trong log thô |

Ba bộ đếm giúp xác định sự cố xảy ra trên đường xuất log. Chỉ dựa vào CSV có thể dẫn đến kết luận sai về mất gói Wi-Fi.

## 6. Công việc tiếp theo

1. **Tách kênh xuất.** Giữ console trên UART0 và thử monitor qua USB-Serial-JTAG hoặc UART1. Lặp lại tải Active, đối chiếu số dòng lỗi, `n` và sequence. Thử thêm tình huống rút cáp giữa bản ghi.
2. **Đo tác động lên ứng dụng.** Chạy cùng một app, tải và thời lượng với monitor ON/OFF. Đo CPU idle, stack còn dư của IDLE0, chu kỳ gửi cảm biến và tỷ lệ gói đến PC. Kết quả này sẽ bổ sung cho số đo cycle của hook và dung lượng bộ nhớ đã có.

## Tài liệu tham khảo

- [GNU ld — Tùy chọn --wrap](https://sourceware.org/binutils/docs/ld/Options.html)
- [ESP-IDF — Hệ thống build và component](https://docs.espressif.com/projects/esp-idf/en/stable/esp32c6/api-guides/build-system.html)
- [Nhật ký kỹ thuật và số liệu từng lần chạy](Note/HANDOFF.md)
