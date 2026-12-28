# Handoff — Dự án In-node Frame Monitoring (ESP32-C6 / Wi-Fi)

> Tài liệu bàn giao ngữ cảnh để tiếp tục chia task cho session mới trong `D:\Studyspace\Project_II\Monitoring`.  
> Cập nhật đến: **28/12/2026**.

### Tiếp tục từ đây

- [BÁO_CÁO.md](../BÁO_CÁO.md) trình bày cách tách component, vai trò của linker và `--wrap`, số đo UDP, ứng dụng SHT3x và lỗi UART0. Phần tách phiên trong mục 6 của báo cáo đã được triển khai sau khi viết báo cáo, xem mục 2 bên dưới.
- [App hiện tại](../main/app_udp_clean.c#L24) gửi JSON SHT3x mỗi giây. Kết quả UDP 170 B ở mục 3.3 thuộc phiên bản app thử nghiệm trước đó. Muốn tái hiện đúng tải cũ cần dùng lại phiên bản UDP 128 B mỗi 100 ms.
- Ưu tiên tiếp theo là thử đầu ra riêng và so sánh với UART0. Tách phiên xử lý dữ liệu từ nhiều lần khởi động. Lỗi log Wi-Fi chen giữa một dòng `@F` vẫn cần kiểm chứng trên kênh riêng.

---

## 1. Bối cảnh & Kiến trúc cốt lõi

- **Mục tiêu:** Giám sát lưu lượng đi qua node ESP32-C6 (ESP-IDF v6.1, single-core RISC-V 160 MHz) ngay tại ranh giới netif ↔ Wi-Fi driver với mức can thiệp tối thiểu: hook chỉ đọc cycle counter → lấy slot ring buffer → `memcpy` → đọc cycle counter → trả quyền cho hàm gốc; toàn bộ việc đẩy log ra PC chỉ chạy khi CPU rảnh; việc parse, trừ cycle, xuất `.pcap`/`.csv` do PC làm.
- **Thư mục tự chứa:** `Monitoring/` gom sẵn code ứng dụng (`main/`), tool PC (`tools/bench.py`), cấu hình (`sdkconfig*`), kết quả (`results/`) và 16 component ESP-IDF v6.1 trích sẵn trong `components/` (ESP-IDF ưu tiên dùng `components/` tại chỗ khi build).
- **Cơ chế chặn frame (Linker `--wrap` trong `main/CMakeLists.txt`):**
  - TX: `__wrap_esp_wifi_internal_tx` (`SRC_TX = 0`), `__wrap_esp_wifi_internal_tx_by_ref` (`SRC_TX_REF = 1`, không được gọi trên ESP32-C6 vì không có SPIRAM và bị `--gc-sections` loại bỏ).
  - RX: `__wrap_esp_netif_receive` (`SRC_RX = 2`). Bắt buộc `memcpy` trước khi gọi `__real_esp_netif_receive` vì `CONFIG_LWIP_L2_TO_L3_COPY` đang tắt. *(Lưu ý: EAPOL RX 4-way handshake đi thẳng vào `wpa_sm_rx_eapol`, không qua `esp_netif_receive` nên chỉ thấy EAPOL TX.)*
- **Chuyển đổi biến thể build:** `main/CMakeLists.txt` dùng `set(APP_SRC ...)` (mặc định `"app_udp_clean.c"`, có thể ghi đè bằng `-DAPP_SRC=main.c` hoặc `test_tc3.c`). Với `app_udp_clean.c`, toàn bộ hook và cờ `--wrap` do component độc lập `components/frame_monitor/` quản lý theo Kconfig.

---

## 2. Trạng thái hiện tại (Đã hoàn thành)

### Firmware (`main/main.c`, `main/test_tc3.c`, `main/CMakeLists.txt`, `sdkconfig.defaults`, `sdkconfig`)
1. **UART 921600 baud:** `sdkconfig.defaults` và `sdkconfig` đã đồng bộ `CONFIG_ESP_CONSOLE_UART_CUSTOM=y`, `CONFIG_ESP_CONSOLE_UART_BAUDRATE=921600`.
2. **Idle Hook (Priority 0):** thay `monitor_task` (prio 1) bằng `monitor_idle_hook()` đăng ký qua `esp_register_freertos_idle_hook(monitor_idle_hook)` (chỉ chạy trong `IDLE0` khi CPU rảnh). Đã tăng `CONFIG_FREERTOS_IDLE_TASK_STACKSIZE=4096`.
   - Khi ring còn frame: in 1 dòng `@F` và trả `false` để `IDLE0` rút tiếp ngay không chờ tick.
   - Khi ring rỗng: trả `true` để CPU vào `WFI`.
3. **Báo cáo `@STAT` / `drops` đáng tin cậy:** tách khỏi nhánh `else`; luôn kiểm tra ở mỗi lượt gọi và in `@STAT,<uptime_us>,<drops>,<esp_ip>` định kỳ mỗi `1s`, ngay khi có IP (`ip_ready`), hoặc ngay khi `drops` thay đổi.
4. **Gửi raw cycle `(c0, c1)`:** định dạng dòng `@F`:
   `@F,<n>,<src>,<t_us>,<c0>,<c1>,<orig_len>,<cap_len>,<hex>`
5. **Tối ưu `IRAM_ATTR`:** đã gắn `IRAM_ATTR` cho `capture()`, `__wrap_esp_wifi_internal_tx()`, `__wrap_esp_wifi_internal_tx_by_ref()`, `__wrap_esp_netif_receive()` (bản chữ ký cũ không IRAM giữ lại trong comment `[NO_IRAM]` ở `main/main.c`).
   - Đo từ `build/esp32c6_udp_hook_bench.elf` & `.map` bản `IRAM_ATTR`: 3 hàm hook thực dùng chiếm tổng **338 byte** trong `.iram0.text` (`capture` 234B, `__wrap_esp_wifi_internal_tx` 46B, `__wrap_esp_netif_receive` 58B); `esp_timer_get_time` (36B) và `memcpy` (210B) đã ở sẵn IRAM; `esp_cpu_get_cycle_count()` được inline thành 1 lệnh `csrr a3, 0x7e2`; `app_main` nằm ở Flash (`0x4200f870`, 452B).
6. **Biến thể kiểm thử TC3 (`main/test_tc3.c`):**
   - Kiểm thử TX + RX đan xen tải cao: ESP gửi UDP mỗi `20 ms` (`TC3_TX_GAP_MS=20`, ~50 pkt/s), đồng thời nhận UDP từ PC.
   - Bổ sung dòng log `@TC3,<uptime_us>,<tx_app>,<rx_app>,<rx_seq_gaps>,<ring_drops>` để đối chiếu bộ đếm tầng ứng dụng.
   - Có sẵn macro `TC3_HOOK_RX_DELAY_US` (mặc định `0`) và `TC3_HOOK_CRITICAL` (mặc định `0`) để mô phỏng hook RX bị kéo dài hoặc nằm trong critical section.
7. **Component độc lập `components/frame_monitor/` (Zero-code-change cho ứng dụng gốc):**
   - Cấu trúc: `Kconfig`, `CMakeLists.txt`, `include/frame_monitor.h`, `monitor_priv.h`, `monitor.c`, `monitor_hooks.c`, `monitor_ring.c`, `monitor_uart.c`.
   - Khởi tạo tự động qua `-Wl,--wrap=app_main` (`CONFIG_FRAME_MONITOR_AUTO_INIT=y`, dự phòng gọi tay `frame_monitor_init()` khi tắt) kèm cổng `g_fm_capture_enabled` mặc định `false` cho đến khi init xong; lỗi init không làm chết app gốc.
   - Kênh xuất không chặn (non-blocking direct HW FIFO, không gọi `stdio`/`printf`, không tra IP trong `IDLE0`): hỗ trợ chọn qua Kconfig giữa `UART0` (mặc định), `UART1` riêng, hoặc `USB-Serial-JTAG` (có backoff WFI sau 2 ms và bỏ dòng dở sau 200 ms khi rút cáp).
   - **Đã kiểm chứng build ON vs OFF trên app sạch `main/app_udp_clean.c` (không sửa `.c` nào của app):**
     - Bản **ON** (`build/`): `main_task` → `__wrap_app_main` → `frame_monitor_init` → `app_main`; hook IRAM = **366 B** (`__wrap_esp_wifi_internal_tx` 66B, `__wrap_esp_netif_receive` 78B, `fm_ring_push` 222B); worst-case stack `fm_idle_hook` (`-fstack-usage`) = **112 B** (an toàn ngay trên stack `IDLE0=1536 B` mặc định); `s_buf` chỉ **128 B** (tiết kiệm 3 KB DRAM so với bản cũ).
     - Bản **OFF** (`CONFIG_FRAME_MONITOR_ENABLE=n`): **0** symbol `__wrap_*`/`fm_*`, `main_task` gọi thẳng `app_main`, chênh lệch chính xác ON − OFF là `+368 B` IRAM, `0 B` `.dram0.data`, `+50.368 B` `.dram0.bss`, `+2.376 B` `.flash.text`.

### Tool PC (`tools/bench.py`)
- Mặc định `--baud 921600`, thêm `--gap` (mặc định `0.1s`) và `--passive` (chỉ thu serial, không mở socket UDP thử nghiệm).
- Hỗ trợ parse `@F` 9 trường mới (`c0, c1`) và tự trừ wrap-around 32-bit `(c1 - c0) & 0xFFFFFFFF` để xuất `hook_cycles`, `hook_ns` vào `frames.csv` (vẫn tương thích ngược log 8 trường cũ).
- Guard `@STAT` khi `ip` rỗng (`""` hoặc `"-"`) để không làm lỗi `udp_sender`.
- Kiểm tra tính liên tục của chỉ số `n` (`n_gaps`, `n_resets`) để tách lỗi mất dòng UART khỏi `drops` tại ring buffer.
- **Tách phiên tự động khi reset board:** phát hiện `@BEGIN` (và dự phòng theo `n <= prev_n` nếu `@BEGIN` bị nhiễu), in thông báo `[Phien moi]` trực tiếp lúc thu, tách từng phiên vào `session_XX/frames.{pcap,csv}` trước khi sort theo `t_us`, và xuất phiên chính (`--session latest` mặc định = phiên `@BEGIN` gần nhất, hoặc chỉ định `--session <số>`) tại root `frames.{pcap,csv}`. Đã kiểm chứng offline trên `test_component_active` (Phiên 02: **1410 frame**, **1 lỗi**, `n=0..1410` thiếu đúng `26->28`), `test_sht3x` (Phiên 02: **101 frame**, `n=0..100` sạch), và `test_with_iram`.

### Phân tầng Priority FreeRTOS hiện tại
- Wi-Fi / hệ thống (IDF): 20–23
- `lwIP tcpip_thread`: **18** (`CONFIG_LWIP_TCPIP_TASK_PRIO=18`)
- `udp_rx_task`: **5**
- `app_main` (gửi UDP): **1**
- `IDLE0` (`monitor_idle_hook`): **0**
- *(Lưu ý: `capture()` chạy trực tiếp trong context & priority của task đang TX/RX frame.)*

---

## 3. Kết quả đã thu (`results/`)

Thư mục dữ liệu hiện có: `test_1/`, `test_3/`, `test_no_iram/`, `test_with_iram/` (kèm `frames_iram.csv`), `test_tc3/`, `test_component_passive/`, `test_component_active/`, `test_sht3x/`.

### 3.1. So sánh A/B `IRAM_ATTR` (UDP 128B payload / 170B Ethernet frame, `SEND_GAP_MS=100`, 160 MHz, 921600 baud)

| Chỉ số (lọc UDP 170B) | `test_no_iram` | `test_with_iram` | Ghi chú |
|---|---:|---:|---|
| Tổng frame thu / `@STAT` | 1243 / 71 | 814 / 51 | Đều **0 drops, 0 lỗi dòng, 0 `n_gaps`** |
| **TX** min / median / p99 / max | 2869 / 8806 / 13269 / 15431 ns | **2844 / 2856 / 2900 / 2912 ns** | Jitter giảm từ 12562 ns → **68 ns** |
| **RX** min / median / p99 / max | 2600 / 3375 / 9762 / 13888 ns | **2581 / 2606 / 2650 / 2650 ns** | Jitter giảm từ 11288 ns → **69 ns** |

→ **Kết luận:** Hiện tượng phân cụm ~2 µs ở bản cũ hoàn toàn do flash I-cache miss (cache ESP32-C6 tối đa 16 KB dùng chung với Wi-Fi/lwIP). Đưa hook vào IRAM giúp độ trễ gần như tất định (jitter ~11 cycles).

### 3.2. Kết quả chạy tải cao đan xen `test_tc3` (`TC3_TX_GAP_MS=20`, `TC3_HOOK_RX_DELAY_US=0`)
- Thu **3212 frame** trong **40,09s** (~80 frame/s: TX UDP 1954, RX UDP 1235, còn lại ARP/EAPOL/IPv6).
- **0 ring drops**, **0 `n_gaps`**, **0 `n_resets`**, **0 `rx_seq_gaps`** (`@TC3` cuối ở 39,4s: `tx_app=1903, rx_app=1200`).
- Độ trễ hook: TX `min=2044 / med=2856 / p99=2900 / max=47381 ns`; RX `min=1988 / med=2600 / p99=2650 / max=8769 ns`.

### 3.3. Kiểm chứng thực tế component `components/frame_monitor/` trên app sạch `app_udp_clean.c`
**Cập nhật 28/12/2026.** Hai lần chạy đều bật component, tự init qua `--wrap=app_main`, UART0 921600 baud. Mục 2 đã ghi nhận so sánh binary ON/OFF. Hiện chưa có đối chứng hiệu năng ứng dụng ON/OFF cùng tải.

| Dữ liệu | [Passive](../results/test_component_passive/) | [Active](../results/test_component_active/) |
|---|---:|---:|
| Toàn file, số dòng @F / số frame CSV và PCAP | 644 / 644 | 1442 / 1440 |
| Số dòng @F trước phiên chính | 25 | 31 |
| Phiên chính, số dòng @F / số frame xuất được | 619 / 619 | 1411 / 1410 |
| Uptime tại frame cuối | 65,33 s | 73,34 s |
| Ring drops theo @STAT | 0 | 0 |
| UDP TX ứng dụng, sequence | 601 (0–600) | 709 (0–708) |
| UDP RX ứng dụng, sequence trong log thô | 0 | 665 (35–699) |

**Cách tính lại** — Đọc log theo thứ tự ghi, lấy đoạn từ `@BEGIN` cuối trong hai file này. Xác nhận uptime và `n` quay về đầu phiên. Các CSV/PCAP xuất bằng bản cũ có thể trộn phiên do sắp xếp chung theo `t_us`. [bench.py hiện tại](../tools/bench.py#L319) tách phiên trước khi xuất. Đối chiếu bằng cặp `(n, t_us)`. Lọc UDP Ethernet 170 B tới cổng 5000 (TX) hoặc 5001 (RX), đọc 4 byte đầu payload theo little-endian.

| Độ trễ hook (ns) | Số mẫu xuất được | Min | Median | P99 | Max |
|---|---:|---:|---:|---:|---:|
| Passive TX | 601 | 2762 | 2775 | 2806 | 2812 |
| Active TX | 709 | 2762 | 2775 | 2806 | 2806 |
| Active RX | 664 | 2494 | 2519 | 2550 | 2556 |

Median Active TX/RX là 2775/2519 ns so với 2856/2606 ns ở `test_with_iram`. Các lần chạy khác điều kiện nên chưa thể quy chênh lệch cho việc tách component.

**Sự cố UART0** — Trong [log Active](../results/test_component_active/serial_raw.log#L89), cảnh báo `wifi:<ba-add>` chen vào giữa hai phần hex của frame RX `n=27` tại `t_us=2732125`. Ghép lại được 170 B, sequence 46. CSV nhảy 45 → 47. Một dòng khác ở [phiên cũ](../results/test_component_active/serial_raw.log#L25) cũng bị chèn log, `n=97`, sequence 11. Hai lỗi này giải thích chênh lệch toàn file. Trong phiên chính, `n=0–1410` liên tục ở log thô, thiếu một giá trị sau parse. Không thấy khoảng trống sequence UDP trong dải đã quan sát sau khi đối chiếu log thô.

**Đối chiếu offline** — Chạy từ thư mục gốc với thư mục đầu ra mới. Phiên 02 của Active có 1.410 frame hợp lệ, thiếu `n=27` do lỗi UART0. Phiên 02 của SHT3x có 101 frame hợp lệ.

```powershell
python tools/bench.py --from-log results/test_component_active/serial_raw.log --session latest --out results/active_replay
python tools/bench.py --from-log results/test_sht3x/serial_raw.log --session latest --out results/sht3x_replay
```

**Khi chạy Active trên board** — Kiểm tra IP sau khi kết nối hotspot. Lần đo trước, PC dùng `192.168.186.5`, ESP dùng `192.168.186.166`. Truyền IP hiện tại của ESP qua `--esp-ip` vì component để trống IP trong `@STAT`. Thu thêm số gói nhận ở PC để xác nhận giao nhận đầu cuối.

### 3.4. Kiểm chứng đọc cảm biến SHT3x qua PCAP (`test_sht3x`)
- Đã thu [frames.pcap](../results/test_sht3x/frames.pcap), [frames.csv](../results/test_sht3x/frames.csv) và [serial_raw.log](../results/test_sht3x/serial_raw.log) từ firmware `main/app_udp_clean.c` (I2C GPIO 6/7, địa chỉ `0x44`, **0 dòng code monitoring trong app**).
- Tổng **117 frame** trong PCAP/CSV, **40 `@STAT`**, **0 `@ERR`/`@WARN`**, **0 ring drops** (`@STAT` cuối: `38032437,0,`).
- Giải mã trực tiếp **35 gói UDP JSON** cổng đích `5000` từ `frames.pcap` đều sạch, có `"ok":1`:
  - **Phiên chính** có 101 frame (`n=0..100`), gồm 33 JSON liên tục (`seq=0..32`, cổng nguồn `51753`). Trong 10 mẫu đầu, `temp_c` tăng từ `25.73` → `26.56 °C`, `rh_pct` tăng từ `48.23` → `70.19 %`.
  - **Phiên cũ** có 16 frame (`n=286..301`), gồm 2 JSON (`seq=239..240`, cổng nguồn `54715`) với `temp_c=25.83–25.84 °C`, `rh_pct=48.31–48.56 %`.
- Kết luận: xác nhận `components/frame_monitor/` bắt nguyên vẹn payload ứng dụng thực (SHT3x JSON) ở chế độ passive và đọc lại được trực tiếp từ PCAP.

---

## 4. Việc cần làm tiếp (Gợi ý chia task cho session sau)

1. **Hoàn tất nghiệm thu component theo [Plan mục 6–7](Phương_án/CHATGPT_Frame_Monitor.md)**.
   - Thử kênh xuất độc lập `USB-Serial-JTAG` và `UART1` (test rút/cắm cáp, PC chưa mở cổng, kiểm tra không ảnh hưởng TWDT và app gốc).
   - Đo high-water mark stack của `IDLE0` lúc runtime trên cấu hình mặc định `1536 B`.
2. **Quét kích thước payload & đo đối chứng ON/OFF:**
   - Quét `PAYLOAD` (`32, 64, 128, 256, 512, 1024, 1400` byte) với bản `IRAM_ATTR` (và thử `SNAP_LEN=128/256`) để vẽ đường độ trễ theo `cap_len`.
   - Chạy so sánh ON (`CONFIG_FRAME_MONITOR_ENABLE=y`) vs OFF (`=n`) cùng tải để đo ảnh hưởng thực lên thông lượng/RTT/CPU idle (FreeRTOS run-time stats).
3. **Thử nghiệm quá tải TC3 (nếu cần):**
   - Chạy `test_tc3.c` (`-DAPP_SRC=test_tc3.c`, tắt `CONFIG_FRAME_MONITOR_ENABLE`) với `TC3_HOOK_RX_DELAY_US > 0` / `TC3_HOOK_CRITICAL = 1` để tìm ngưỡng gây `ring_drops` hoặc `rx_seq_gaps`.
4. **Mở rộng đa node / phân phối:**
   - Gắn `components/frame_monitor/` vào một project node độc lập khác (không sửa `.c`).
   - Đồng bộ mốc thời gian `t_us` giữa các node qua đường hữu tuyến; cân nhắc khung nhị phân + CRC16 nếu tải vượt UART 921600.
5. **Lưu ý môi trường build & đường dẫn:**
   - Đảm bảo chạy đúng trong `D:\Studyspace\Project_II\Monitoring`.
   - Nếu chạy từ PowerShell thường (không qua terminal ESP-IDF), dùng script kích hoạt môi trường hoặc terminal ESP-IDF v6.1 sẵn có (`idf.py build flash`).
