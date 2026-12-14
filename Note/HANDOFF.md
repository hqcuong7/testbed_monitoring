# Handoff — Dự án In-node Frame Monitoring (ESP32-C6 / Wi-Fi)

> Tài liệu bàn giao ngữ cảnh để tiếp tục chia task cho session mới trong `D:\Studyspace\Project_II\Monitoring`.

---

## 1. Bối cảnh & Kiến trúc cốt lõi

- **Mục tiêu:** Giám sát lưu lượng đi qua node ESP32-C6 (ESP-IDF v6.1, single-core RISC-V 160 MHz) ngay tại ranh giới netif ↔ Wi-Fi driver với mức can thiệp tối thiểu: hook chỉ đọc cycle counter → lấy slot ring buffer → `memcpy` → đọc cycle counter → trả quyền cho hàm gốc; toàn bộ việc đẩy log ra PC chỉ chạy khi CPU rảnh; việc parse, trừ cycle, xuất `.pcap`/`.csv` do PC làm.
- **Thư mục tự chứa:** `Monitoring/` gom sẵn code ứng dụng (`main/`), tool PC (`tools/bench.py`), cấu hình (`sdkconfig*`), kết quả (`results/`) và 16 component ESP-IDF v6.1 trích sẵn trong `components/` (ESP-IDF ưu tiên dùng `components/` tại chỗ khi build).
- **Cơ chế chặn frame (Linker `--wrap` trong `main/CMakeLists.txt`):**
  - TX: `__wrap_esp_wifi_internal_tx` (`SRC_TX = 0`), `__wrap_esp_wifi_internal_tx_by_ref` (`SRC_TX_REF = 1`, không được gọi trên ESP32-C6 vì không có SPIRAM và bị `--gc-sections` loại bỏ).
  - RX: `__wrap_esp_netif_receive` (`SRC_RX = 2`). Bắt buộc `memcpy` trước khi gọi `__real_esp_netif_receive` vì `CONFIG_LWIP_L2_TO_L3_COPY` đang tắt. *(Lưu ý: EAPOL RX 4-way handshake đi thẳng vào `wpa_sm_rx_eapol`, không qua `esp_netif_receive` nên chỉ thấy EAPOL TX.)*

---

## 2. Trạng thái hiện tại (Đã hoàn thành)

### Firmware (`main/main.c`, `main/CMakeLists.txt`, `sdkconfig.defaults`, `sdkconfig`)
1. **UART 921600 baud:** `sdkconfig.defaults` và `sdkconfig` đã đồng bộ `CONFIG_ESP_CONSOLE_UART_CUSTOM=y`, `CONFIG_ESP_CONSOLE_UART_BAUDRATE=921600`.
2. **Idle Hook (Priority 0):** thay `monitor_task` (prio 1) bằng `monitor_idle_hook()` đăng ký qua `esp_register_freertos_idle_hook(monitor_idle_hook)` (chỉ chạy trong `IDLE0` khi CPU rảnh). Đã tăng `CONFIG_FREERTOS_IDLE_TASK_STACKSIZE=4096`.
   - Khi ring còn frame: in 1 dòng `@F` và trả `false` để `IDLE0` rút tiếp ngay không chờ tick.
   - Khi ring rỗng: trả `true` để CPU vào `WFI`.
3. **Báo cáo `@STAT` / `drops` đáng tin cậy:** tách khỏi nhánh `else`; luôn kiểm tra ở mỗi lượt gọi và in `@STAT,<uptime_us>,<drops>,<esp_ip>` định kỳ mỗi `1s`, ngay khi có IP (`ip_ready`), hoặc ngay khi `drops` thay đổi.
4. **Gửi raw cycle `(c0, c1)`:** định dạng dòng `@F`:
   `@F,<n>,<src>,<t_us>,<c0>,<c1>,<orig_len>,<cap_len>,<hex>`
5. **Thử nghiệm `IRAM_ATTR`:** đã gắn `IRAM_ATTR` cho `capture()`, `__wrap_esp_wifi_internal_tx()`, `__wrap_esp_wifi_internal_tx_by_ref()`, `__wrap_esp_netif_receive()` (bản chữ ký cũ không IRAM được giữ lại trong comment `[NO_IRAM]` ở `main/main.c`).
   - Đo từ `build/esp32c6_udp_hook_bench.elf` & `.map` bản có IRAM: 3 hàm hook thực dùng chiếm tổng **338 byte** trong `.iram0.text` (`capture` 234B, `__wrap_esp_wifi_internal_tx` 46B, `__wrap_esp_netif_receive` 58B); `esp_timer_get_time` (36B) và `memcpy` (210B) đã ở sẵn IRAM; `esp_cpu_get_cycle_count()` được inline thành 1 lệnh `csrr a3, 0x7e2`.

### Tool PC (`tools/bench.py`)
- Mặc định `--baud 921600`.
- Hỗ trợ parse `@F` 9 trường mới (`c0, c1`) và tự trừ wrap-around 32-bit `(c1 - c0) & 0xFFFFFFFF` để xuất `hook_cycles`, `hook_ns` vào `frames.csv` (vẫn tương thích ngược log 8 trường cũ).
- Guard `@STAT` khi `ip` rỗng (`""` hoặc `"-"`) để không làm lỗi `udp_sender`.
- Kiểm tra tính liên tục của chỉ số `n` (`n_gaps`, `n_resets`) để tách lỗi mất dòng UART khỏi `drops` tại ring buffer.

### Phân tầng Priority FreeRTOS hiện tại
- Wi-Fi / hệ thống (IDF): 20–23
- `lwIP tcpip_thread`: **18** (`CONFIG_LWIP_TCPIP_TASK_PRIO=18`)
- `udp_rx_task`: **5**
- `app_main` (gửi UDP mỗi 100 ms): **1**
- `IDLE0` (`monitor_idle_hook`): **0**
- *(Lưu ý: `capture()` chạy trực tiếp trong context & priority của task đang TX/RX frame.)*

---

## 3. Kết quả A/B đã thu (`results/`)

Thư mục dữ liệu hiện có: `test_1/`, `test_3/`, `test_no_iram/`, `test_with_iram/`.

So sánh trực tiếp `test_no_iram` vs `test_with_iram` (cùng kịch bản UDP 128B payload / 170B Ethernet frame, `SEND_GAP_MS=100`, 160 MHz, 921600 baud):

| Chỉ số (lọc UDP 170B) | `test_no_iram` | `test_with_iram` | Ghi chú |
|---|---:|---:|---|
| Tổng frame thu / `@STAT` | 1243 / 71 | 814 / 51 | Đều **0 drops, 0 lỗi dòng, 0 `n_gaps`** |
| **TX** min / median / p99 / max | 2869 / 8806 / 13269 / 15431 ns | **2844 / 2856 / 2900 / 2912 ns** | Jitter giảm từ 12562 ns → **68 ns** |
| **RX** min / median / p99 / max | 2600 / 3375 / 9762 / 13888 ns | **2581 / 2606 / 2650 / 2650 ns** | Jitter giảm từ 11288 ns → **69 ns** |

→ **Kết luận:** Hiện tượng phân cụm ~2 µs ở bản cũ hoàn toàn do flash I-cache miss (cache ESP32-C6 tối đa 16 KB dùng chung với Wi-Fi/lwIP). Đưa hook vào IRAM giúp độ trễ gần như tất định (jitter ~11 cycles).

---

## 4. Việc cần làm tiếp (Gợi ý chia task cho session sau)

1. **Quét kích thước payload & đo baseline (Ưu tiên cao):**
   - Thử nhiều mức `PAYLOAD` (`32, 64, 128, 256, 512, 1024, 1400` byte) với bản `IRAM_ATTR` để vẽ đường tuyến tính `hook_ns` theo `cap_len` (tách chi phí cố định vs chi phí `memcpy`).
   - Đo thêm **baseline không hook** (tắt `--wrap` hoặc bypass) để biết ảnh hưởng thực lên thông lượng/RTT đầu-cuối của ứng dụng.
2. **Đo định lượng mức "rảnh" của CPU:**
   - Bật FreeRTOS run-time stats để đo % thời gian CPU rảnh (`IDLE0`) ở các mức tải khác nhau, làm rõ định nghĩa "hệ thống rảnh" (CPU rảnh vs mạng rảnh).
3. **Tối ưu đường đẩy log (nếu tăng tốc độ gửi hoặc mở rộng nhiều node):**
   - Chuyển `@F` từ hex sang framing nhị phân (đồng bộ header + seq + CRC) để giảm ~50% băng thông UART, hoặc thử `CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG`.
   - Lưu ý khi build nhiều biến thể: giữ bản sao `.elf`/`.map` vào từng thư mục `results/<tên_test>/` nếu cần đối chiếu symbol/IRAM sau khi build lại.
4. **Mở rộng đa node / đồng bộ thời gian:**
   - Đồng bộ mốc thời gian `t_us` giữa các node qua đường hữu tuyến khi mở rộng sang testbed nhiều node.
5. **Lưu ý môi trường build & đường dẫn:**
   - Đảm bảo chạy đúng trong `D:\Studyspace\Project_II\Monitoring` (tránh nhầm thư mục cũ như `D:\Studyspace\Project_II\Prj_Code\1_node_wifi`).
   - Sử dụng terminal ESP-IDF v6.1 đã kích hoạt sẵn môi trường (`idf.py build flash`), vì chạy `export.bat` từ shell thường có thể thiếu `espidf.constraints.v6.1.txt`.
