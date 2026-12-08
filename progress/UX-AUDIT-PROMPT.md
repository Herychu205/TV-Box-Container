# Prompt nhờ AI khác audit UI/UX của minicontainer

> Copy nguyên khối dưới đây cho AI đó. Chỗ `<...>` là bạn tự điền, đừng đưa mật khẩu vào prompt.

---

Bạn là chuyên gia UX cho CLI/TUI (kiểu menuconfig, lazygit, `gh`, `conda`). Hãy **audit UI/UX** của
`minicontainer` — một container runtime C, một binary tĩnh, có menu toàn màn hình viết bằng ANSI +
termios (không ncurses, không Python) — rồi chỉ ra chỗ nào dở và sửa/sửa đề xuất.

## 1. Bối cảnh

- Repo: `~/TV-Box` (GitHub `NAMKHANH145/TV-Box-Container`), phiên bản **2.3.2**.
- Sản phẩm: chạy container trên TV Box Amlogic S905W (aarch64, Ubuntu 26.04, kernel 6.18, 1.8 GB RAM,
  cgroup v2, userns 1-uid). Không daemon. Binary aarch64 musl ~330 KB; bản laptop x86_64 glibc.
- Code UI: `build/src/menu.c` (~1700 dòng, toàn bộ TUI), `build/src/cli.c` (help/usage).
- Build: `cd build && make` (aarch64 musl) hoặc `make CC=cc STRIP=strip` (x86_64, dùng trên laptop).
- Test có sẵn, phải giữ xanh:
  - `bash build/smoke-ui.sh` — 13 case, có case lái menu qua pty (không cần root).
  - `bash build/smoke-docker.sh` (23), `bash build/smoke-sdk.sh` (11) — không cần root.
  - `MC=/usr/local/bin/minicontainer bash build/test.sh` — 201 case, **cần root + box**.
- Đọc trước: `AGENTS.md` (quy ước dự án), `GUIDE.md` §5.x (menu), `COMPAT.md` (giới hạn).

## 2. Người dùng phàn nàn gì (đây là lý do phải audit)

1. **Tạo container xong không vào được dòng lệnh.** Mong đợi: giống `conda create` → `conda activate`
   — tạo xong là đứng trong shell của container, có dấu hiệu rõ ràng.
2. **Không biết mình đang ở trong container hay ngoài.** Cần chỉ báo rõ (prompt, banner, tiêu đề menu).
3. **Có bước "press Enter to continue"** giữa `[ Create ]` và lúc vào shell → tưởng là đã xong.
4. **Muốn vào container phải đi 3 tầng menu**: Containers → container → Actions → mục 7 "Enter it".
5. **Thoát container mà vẫn giữ nó chạy** phải rõ ràng (`exit` vs `stop`).
6. Tên trùng được runtime tự đổi (`app` → `app-1`) nhưng menu không nói; người dùng tưởng vẫn là `app`.
7. Menu chính 10 mục, chữ mô tả dài; màn hẹp 80×24 thì chen chúc; không có dấu hiệu "đang có shell mở".

## 3. Môi trường chạy để bạn tự kiểm

**Laptop (không cần root, đủ để xem UI):**
```bash
cd ~/TV-Box/build && make CC=cc STRIP=strip
./minicontainer                 # cần TTY thật
MC_STATE_BASE=/tmp/fakestate ./minicontainer menu   # dựng container giả để xem màn Actions
```
Lái TUI bằng pty và ghi lại frame:
```bash
( sleep 1; printf '2'; sleep 1; printf '\r'; sleep 2 ) \
  | timeout 30 script -qec "./minicontainer menu" /dev/null > /tmp/frames.log 2>&1
sed 's/\x1b\[[0-9;?]*[a-zA-Z]//g' /tmp/frames.log | less
```
Kiểm ở cả **80×24** và **120×30** (`stty rows 24 cols 80`).

**Box (root, hành vi thật, chỉ khi cần):**
```bash
export BOX=<IP_BOX>; export SSHPASS_FILE=<file chứa mật khẩu, chmod 600>
sshpass -f "$SSHPASS_FILE" ssh root@$BOX 'minicontainer --version; minicontainer ps'
# image dùng chung: alpine-3.19 (đã pull sẵn)
```
Không hard-code IP/mật khẩu vào bất kỳ file nào trong repo.

## 4. Kịch bản bắt buộc phải đi qua (acceptance)

| # | Thao tác | Kỳ vọng |
|---|---|---|
| S1 | Mở menu khi chưa có container | Chỉ hiện lối đi hợp lý (Create / Run / Images / Doctor), không mời Actions rỗng |
| S2 | `2` Create, **để trống command**, Enter ở `[ Create ]` | Vào **ngay** shell của container, prompt nói rõ đang ở đâu (ví dụ `mc(app) / #`), có câu hướng dẫn thoát |
| S3 | Trong shell gõ `exit` | Về đúng nơi người dùng mong đợi; container **vẫn RUNNING**; nói rõ điều đó |
| S4 | Tạo lần 2 với cùng tên | Nói rõ runtime đặt tên mới (`app-1`) và **vào đúng cái vừa tạo** |
| S5 | Container STOPPED → chọn hành động vào shell | Thông báo rõ + gợi ý `start`, không lỗi namespace |
| S6 | Container RUNNING → vào shell từ menu (số lần bấm càng ít càng tốt) | Vào được, và người dùng hiểu mình vừa vào |
| S7 | Ấn Esc / Ctrl-C / phím lạ ở mọi màn, terminal 80×24 | Không treo, terminal luôn được trả lại đúng, không mất chữ |
| S8 | `4` Images → catalog, `6` Doctor, `7` Ship | Vẫn hoạt động sau khi bạn sửa UI |

## 5. Tiêu chí đánh giá (chấm theo từng mục)

- **Số bước** cho mỗi ý định (tạo, vào, thoát, xoá, xem log) — nêu con số thực tế vs lý tưởng.
- **Chỉ báo vị trí**: luôn trả lời được "tôi đang ở đâu, trong container nào".
- **Phản hồi**: mỗi hành động có kết quả nhìn thấy ngay; lỗi phải nói cách sửa.
- **Nhất quán phím**: footer có đủ phím đang dùng, không có phím ẩn; Enter/Esc/←→ giống nhau ở mọi màn.
- **Trạng thái rỗng/lỗi**: kho image rỗng, container chết, image không có `/bin/sh`, tên trùng.
- **Mật độ thông tin**: màn 80×24 không bị cắt chữ, không có khoảng trắng vô nghĩa.
- **Khả năng hồi phục**: Ctrl-C giữa chừng, ssh rớt, terminal nhỏ.

## 6. Ràng buộc kỹ thuật (không được vi phạm)

- Một binary C tĩnh, **không** ncurses/Python/daemon; ANSI + termios; mọi chữ hiển thị **tiếng Anh**.
- Kích thước CI: binary musl aarch64 ≤ **344064 B (336 KiB)**.
- Không đổi CLI hiện có (help/ps/run/shell/… vẫn phải chạy); menu chỉ là lớp gọi CLI và **in ra lệnh
  tương đương** trước khi chạy.
- Không sửa/xoá test để test xanh; không commit, không tag, không push — chỉ để thay đổi trong working
  tree và báo cáo.
- Tôn trọng giới hạn runtime: userns 1-uid, không `sudo` trong container, `--user` chỉ uid 0.

## 7. Đầu ra bạn phải nộp

1. **Bảng lỗi P0/P1/P2**: triệu chứng → cách tái hiện (phím cụ thể) → kỳ vọng → đề xuất.
2. **Wireframe ASCII** cho: màn chính, form Create, và trạng thái "đang ở trong container" (nếu bạn
   đề xuất đổi).
3. **Thiết kế luồng mới** cho create → enter → exit (ai làm gì, màn nào hiện ra, phím nào).
4. Nếu bạn implement: patch trong `build/src/menu.c` (+ chỗ khác nếu cần), kèm giải thích từng thay đổi
   và số dòng. Chạy lại: `bash build/smoke-ui.sh` (13/13), `bash build/smoke-docker.sh` (23/23),
   `bash build/smoke-sdk.sh` (11/11); nếu có box thì `test.sh` (201 case) — dán kết quả thật.
5. **Không tuyên bố đã kiểm cái bạn chưa chạy.** Nếu không có box, nói rõ phần nào chỉ kiểm trên laptop.

## 8. Gợi ý nên xem trước (đừng tin lời mô tả, hãy tự chạy)

- `build/src/menu.c`: `ui_menu`, `ui_form_keys`, `ui_act_containers`, `ui_act_create`,
  `ui_enter_container`, `ui_run_capture`.
- Hành vi đã biết: `run` tự đổi tên khi trùng; menu hiện vào đúng tên runtime in ra.
- Điểm yếu tôi thấy: hành động chính (vào shell) nằm sâu trong Actions; không có chỉ báo "đang trong
  container" ở cấp menu; bước `ui_pause` sau mỗi lệnh gây cảm giác "phải bấm thêm".
