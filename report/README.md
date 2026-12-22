# Báo cáo Đồ án II (LaTeX)

Mã nguồn LaTeX báo cáo Đồ án II: **Thiết kế nền tảng phần cứng, kiến trúc tổng thể & hạ tầng cấp nguồn/kết nối cho Test-bed đa giao thức Matter** (tích hợp kết quả thực nghiệm *in-node frame monitoring* trên ESP32-C6 / ESP-IDF v6.1 ở thư mục cha `../`).

> Dựa trên mẫu đồ án Khoa Tự động hóa, Trường Điện -- Điện tử (SEEE), Đại học Bách khoa Hà Nội (HUST) / Smart Sensor Lab.

## Cấu trúc thư mục

```text
report/
├── main.tex                  # Tệp biên dịch chính
├── thesis.cls                # Lớp định dạng báo cáo HUST
├── citation.bib              # Danh mục tài liệu tham khảo (15 mục, chuẩn IEEEtran)
├── logoBK.png                # Logo ĐHBK Hà Nội
├── .gitignore                # Bỏ qua file build tạm và /main.pdf
├── General/                  # Phần đầu báo cáo
│   ├── Cover_page.tex        # Trang bìa
│   ├── Thesis_task.tex       # Phiếu giao nhiệm vụ (chờ điền)
│   ├── Acknowledgement.tex   # Lời cảm ơn
│   ├── Abstract.tex          # Tóm tắt đồ án
│   ├── Table_of_contents.tex # Mục lục, danh mục viết tắt, hình vẽ, bảng biểu
│   └── Implementation_plan.tex
├── Contents/                 # Nội dung chính
│   ├── 1_Introduction.tex    # Chương 1: Giới thiệu chung
│   ├── 2_Theoritical_Basis.tex # Chương 2: Cơ sở lý thuyết
│   ├── 3_Methodology.tex     # Chương 3: Thiết kế kiến trúc Test-bed & hệ thống giám sát
│   ├── 4_Simulation_results.tex # Chương 4: Kết quả thực hiện và đánh giá
│   ├── 5_Conclusion.tex      # Chương 5: Kết luận và hướng phát triển
│   └── Appendix.tex          # Phụ lục (sdkconfig.defaults, hướng dẫn chạy, cấu trúc mã)
├── Figures/                  # Hình vẽ vector TikZ / pgfplots
│   ├── fig_testbed_tree.tex  # Sơ đồ cây kết nối Test-bed
│   ├── fig_espidf_layers.tex # Mô hình 3 lớp ESP-IDF v6.1
│   ├── fig_monitoring_arch.tex # Kiến trúc In-node Frame Monitoring & Linker --wrap
│   └── fig_iram_hist.tex     # Biểu đồ histogram đối chứng A/B IRAM_ATTR
└── Graphs/                   # Tài nguyên mẫu còn lại từ template gốc (không dùng trong main.tex)
```

## Cách biên dịch ra PDF

Cần cài đặt **TeX Live** (có `pdflatex`, `bibtex`, gói tiếng Việt `T5`, `tikz`, `pgfplots`, `booktabs`, `multirow`, `listings`) hoặc tải trực tiếp thư mục `report/` lên **Overleaf** (chọn compiler `pdfLaTeX`).

### Biên dịch thủ công (PowerShell / Terminal)

```powershell
cd report
pdflatex -interaction=nonstopmode main.tex
bibtex main
pdflatex -interaction=nonstopmode main.tex
pdflatex -interaction=nonstopmode main.tex
```

Kết quả xuất ra tại `report/main.pdf`.

### Biên dịch nhanh bằng `latexmk` (nếu có)

```powershell
cd report
latexmk -pdf main.tex
```

## Quy ước Git

- Tệp [`.gitignore`](.gitignore) trong thư mục này bỏ qua toàn bộ file tạm LaTeX (`*.aux`, `*.log`, `*.bbl`, `*.toc`, `*.synctex.gz`, ...) và tệp kết quả **`/main.pdf`**.
- Các tệp `.pdf` tĩnh đặt trong `Figures/` hoặc `Graphs/` vẫn được Git theo dõi bình thường.

## Mục còn cần cập nhật tiếp

- Điền nội dung `General/Thesis_task.tex` theo phiếu giao nhiệm vụ của GVHD/Khoa.
- Bổ sung ảnh chụp màn hình phân tích gói tin Wireshark (từ `../results/`) vào Chương 4 nếu cần.
- Cập nhật số liệu bổ sung (quét kích thước payload, baseline không hook, FreeRTOS run-time stats, hoặc thực nghiệm Thread/Zigbee) khi có kết quả mới.
