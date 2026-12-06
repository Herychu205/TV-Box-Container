# UX CLI: xu hướng, chỗ ta thiếu, và những gì đã làm ở v2.2.0

> Ghi 2026-12-06, cùng ngày với vòng đo trên box (`progress/VERIFICATION_LOG.md` mục 0k).
> Tài liệu này là cơ sở cho `build/src/menu.c` (`minicontainer menu`, `minicontainer setup`) và
> `build/smoke-ui.sh`. Mục tiêu: **một người mới mở box lần đầu phải chạy được container trong
> ≤ 2 lệnh và ≤ 1 phút, không phải đọc 200 dòng usage**.

---

## 1. Xu hướng (2026) — cái gì đang được coi là "UX tốt" cho CLI

Đọc từ các nguồn dưới, rút ra 6 điều áp dụng trực tiếp:

1. **Modeless, phím mũi tên là mặc định** cho TUI điều hướng; vim-keys là *thêm*, không phải bắt buộc
   ("Decision rule: default to hybrid for a new navigational, full-screen TUI").
   → Ta hỗ trợ `↑↓←→`, `j/k/h/l`, `1-9` và `q`.
2. **Dải phím luôn hiện** ở đáy màn hình (htop/`menuconfig`), để không phải nhớ.
   → Footer của mọi màn hình: `Up/Down select | Enter open | q back`.
3. **Setup wizard là mặt tiền của sản phẩm** (@clack/prompts được nêu làm chuẩn cho onboarding).
   → `minicontainer setup`: kiểm máy, tạo cấu hình, pull image đầu, in **3 lệnh tiếp theo**.
4. **Empty state phải nói hành động kế tiếp** (Posting), không chỉ "không có gì".
   → Kho image rỗng → setup nói rõ `minicontainer pull alpine-3.19`; không TTY → chỉ sang
   `help`/`setup`/`run --help` thay vì treo.
5. **Startup nhanh là ngân sách** (starship/fzf). → Menu là mã C trong chính binary: mở < 10 ms,
   không `ncurses`, không Python, không gọi mạng.
6. **Minh bạch thao tác** (lazygit/k9s in ra lệnh tương đương). → Trước khi chạy, menu in đúng chuỗi
   `run ...` sẽ thực thi; sau khi chạy in `[exit N]`.

Nguồn: tui-design `interaction-patterns.md` & `exemplar-apps.md`
(<https://github.com/gfargo/skills>, <https://github.com/gfargo/tui-design-skill>);
Pantheon, *Terminal User Interfaces Are Back* (2026-08);
charmbracelet/gum (<https://github.com/charmbracelet/gum>);
Hyperbliss, *The Terminal Renaissance* (2026-04).

---

## 2. So với hai "thước đo" mà người dùng nhắc tới

| | Buildroot `menuconfig` | ESP-IDF (`idf.py`) | minicontainer v2.2.0 |
|---|---|---|---|
| Vào giao diện | `make menuconfig` | `idf.py menuconfig` | `minicontainer` (không tham số) / `minicontainer menu` |
| Điều hướng | mũi tên + Enter, phân cấp | mũi tên + Enter | mũi tên/hjkl/1-9 + Enter (1 cấp + 1 màn hình con) |
| Lưu cấu hình | `.config` | `sdkconfig` | `/etc/minicontainer/ui.conf` (`MC_UI_CONF` để đổi) |
| Số lệnh cần nhớ để "chạy được" | ~3 (`menuconfig`, `make`, `flash`) | ~4 (`set-target`, `build`, `flash`, `monitor`) | **2**: `setup` → `menu` (hoặc `run --image=…`) |
| Kết quả sau khi chọn | build image | flash + monitor | **chạy container thật** (không cần build) |
| Dùng được trong script/CI | kconfig có `--olddefconfig` | `idf.py -D…` | mọi lệnh `run/ps/logs/...` là CLI thường; `menu` tự từ chối khi không TTY |

Điểm cố ý **không** sao chép: không làm cây cấu hình nhiều tầng (Kconfig) — với 8 mục cấu hình
(image/name/ram/cpu/net/ports/volume/detach) thì menu một cấp đọc nhanh hơn và ít code hơn 10×.

---

## 3. Chỗ ta còn thiếu so với Docker CLI (gaps)

Đây là danh sách **tính năng**, không phải lỗi. Xếp theo mức độ ảnh hưởng tới người dùng nhúng.

### P0 — nên có sớm (đã có trong roadmap v2.3)

| Docker | minicontainer hiện tại | Ghi chú |
|---|---|---|
| `docker rename OLD NEW` | **thiếu** | chỉ cần sửa tên trong state dir + file cấu hình; rẻ |
| `docker kill` | **thiếu** (`stop` có `--timeout`) | `stop --timeout=0` gần tương đương nhưng không rõ nghĩa |
| `docker port` | **thiếu** | cần cho `-p` đã publish; dữ liệu đã có trong state (`ip`, iptables) |
| `docker top` | **thiếu** (`stats` có CPU/RAM) | đọc `/proc/<pid>/...` trong container |
| `docker system df` | **thiếu** (`gc --dry-run` một phần) | kích thước image store + overlay + log |
| `docker events` | **thiếu** (`journald` + `logs`) | stream JSON từ journald tag |

### P1 — thiếu nhưng chấp nhận được ở hạng thiết bị này

`docker push` (ta chỉ pull), `docker login` (không có registry credential store), `docker commit`,
`docker diff`, `docker history`, `docker update` (đổi limit khi đang chạy), `docker pause/unpause`,
`docker attach`, `docker wait`, `docker cp` (ta có), `docker save/load` (ta có), `docker buildx`,
`docker context`, `docker plugin`, `docker network/volume/secret/config` (ta có `--net`, `-v`,
`--mount`, nhưng không có object quản lý riêng), `docker compose` đầy đủ (ta là subset),
`docker healthcheck` (ta có `--health-cmd`, không có `HEALTHCHECK` trong Dockerfile).

### P2 — cố ý không làm

Kubernetes/CRI, Swarm, rootless (kernel box map 1 uid), checkpoint/restore, device-cgroup allowlist,
`--privileged`. Đây là ranh giới thiết kế đã ghi trong `COMPAT.md`.

### Gaps về UX (không phải tính năng)

| Thiếu | Ảnh hưởng | Trạng thái |
|---|---|---|
| Menu tương tác | phải nhớ flag | **đã có** (`menu`, và không-tham số trên TTY) |
| Thiết lập lần đầu | người mới không biết bắt đầu từ đâu | **đã có** (`setup`) |
| Cấu hình lưu lại | gõ lại `--ram/--net` mỗi lần | **đã có** (`ui.conf`) |
| Help theo nhóm | usage 40 dòng khó đọc | **đã có** (nhóm Bắt đầu/Container/Image/Vận hành) |
| Shell completion (bash/zsh) | phải nhớ tên lệnh | **chưa** — P1 |
| `--dry-run` cho toàn bộ CLI | chỉ facade `docker run` có | **chưa** — P1 |
| Màu/emoji | — | **cố ý không**: terminal box/TV, SSH 8 màu, log sạch |

---

## 4. Đã làm trong v2.2.0 (đo bằng `build/smoke-ui.sh`: **10 PASS / 0 FAIL**)

- `minicontainer` không tham số trên TTY → menu 10 mục; không TTY → usage + exit 1 (CI không treo).
- Menu: Containers (ps/logs/stop/restart/rm/exec), Images (list/pull/rmi/set default),
  Settings, System check, OTA (`update status`), Compose (up/ps/down), Help, Quit.
- `minicontainer setup [--yes]`: `check` trước, ghi `ui.conf`, pull image đầu nếu kho rỗng,
  in 3 lệnh tiếp theo; exit != 0 nếu máy thiếu điều kiện bắt buộc.
- `minicontainer help` nhóm lại; `help menu`, `help docker`; giữ `help run` (`Vi du:`) và
  `wizard --help` (`preset`) để không phá test cũ.
- Mọi hành động trong menu in ra lệnh CLI tương đương; cấu hình đọc/ghi `ui.conf`
  (`MC_UI_CONF` để test trong thư mục tạm).
- Giá: binary **304.928 → 317.216 B**. Gate CI vì thế nâng **300 KiB → 320 KiB (327.680 B)**,
  vẫn thấp hơn ~2× so với bất kỳ bản glibc static nào (≈620 KB+).

---

## 5. Việc nên làm tiếp (theo thứ tự)

1. `rename`, `kill`, `port`, `top` (nhóm P0 ở trên) — mỗi lệnh ~60–120 dòng, thêm vào menu Container.
2. `system df` + `gc` có `--dry-run` rõ ràng (đang có `gc --dry-run`).
3. Completion bash/zsh sinh từ bảng lệnh (`minicontainer completion bash`).
4. `--dry-run` cho `run` (in lệnh + config đã chuẩn hoá, không tạo namespace) — hữu ích cho test.
5. Dọn `demo-cross-ship/`: một entry point duy nhất có menu chọn demo + kiểm tra điều kiện
   (hiện mỗi demo là một script riêng, phải đọc README mới biết chạy cái nào).
