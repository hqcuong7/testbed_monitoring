---
trigger: always_on
---

# Auto-update HANDOFF

Mỗi khi có cập nhật đáng kể trong dự án (thay đổi code, cấu hình, build thành công/thất bại mới, kết quả đo thực nghiệm mới, hoặc phát hiện/sửa lỗi mới), tự động cập nhật file `Wifi/Note/HANDOFF.md` trước khi kết thúc lượt trả lời.

- Giữ nguyên cấu trúc và các ghi chú của người dùng trong `Wifi/Note/HANDOFF.md` (chỉ bổ sung hoặc cập nhật đúng mục liên quan).
- Tóm tắt ngắn gọn: đã làm gì, file nào đổi, kết quả kiểm chứng, và việc tiếp theo / lỗi còn tồn đọng.
- Đọc handoff trước khi tiếp tục công việc. Ghi cả thay đổi cấu trúc repo và quy trình làm việc để agy nắm được.
- HANDOFF.md chỉ lưu cục bộ. Nếu thiếu, tạo lại từ thông tin đã kiểm chứng. Không ép Git thêm file này.
