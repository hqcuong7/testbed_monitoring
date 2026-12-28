# Monitoring

Repo chứa các dự án giám sát lưu lượng trên node ESP32-C6.

- [Wi-Fi](Wifi/README.md) gồm firmware ESP-IDF, công cụ Python, kết quả đo và báo cáo.
- [IEEE 802.15.4](IEEE802.15.4/README.md) là thư mục dành cho dự án tiếp theo.

## Chạy dự án Wi-Fi

Mở thư mục `Wifi` trong VS Code hoặc chạy các lệnh sau từ gốc repo trong terminal ESP-IDF v6.1.

```powershell
cd Wifi
idf.py build
```

Chạy các lệnh trong [hướng dẫn Wi-Fi](Wifi/README.md) từ thư mục này. Thư mục build mới là `Wifi/build/`.
