# minicontainer trên macOS

macOS không có namespace, cgroup hay seccomp, nên **không** runtime container Linux nào (kể cả Docker)
chạy thẳng trên Darwin. Docker Desktop, OrbStack, Colima… đều chạy một máy ảo Linux ẩn. `minicontainer-mac`
làm đúng như vậy nhưng tối giản:

- **Một máy ảo Ubuntu nhỏ** (Lima, dùng Virtualization.framework của Apple), tạo một lần.
- **minicontainer build từ chính repo này** bên trong máy ảo. Bản bạn đang sửa cũng là bản chạy.
- Mọi lệnh `minicontainer-mac …` được chuyển thành `sudo minicontainer …` trong máy ảo. Menu, `ps`, `ship`… y hệt Linux.
- Đã chạy trên Mac Apple Silicon thật (Lima 2.3.1, máy ảo Ubuntu 26.04 aarch64): `check` đủ 11 mục, Node/Go
  PASS trong TEST_HEAVY.

| Mac | Máy ảo | Ý nghĩa |
|---|---|---|
| Apple Silicon (M1–M4) | **aarch64** | cùng loại chip với TV Box: bundle từ box mở được ngay, không cần `--arch` |
| Intel | x86_64 | cùng loại với laptop/WSL |

Không giả lập: Virtualization.framework chạy kernel đúng chip của Mac. Rosetta **không** được bật.

## Cài (một lần)

```bash
brew install lima                       # https://brew.sh nếu chưa có Homebrew
git clone https://github.com/NAMKHANH145/TV-Box-Container.git ~/TV-Box-Container
cd ~/TV-Box-Container && git checkout herychu
./mac/minicontainer-mac setup           # tạo VM (vài phút lần đầu), build, cài, chạy `check`
sudo ln -sf "$PWD/mac/minicontainer-mac" /usr/local/bin/minicontainer-mac   # tuỳ chọn
```

Để repo **trong thư mục home**: máy ảo đọc home của Mac ở cùng đường dẫn (chỉ đọc).

## Dùng

```bash
minicontainer-mac                                   # menu
minicontainer-mac pull alpine:3.19
minicontainer-mac run --rm --image=alpine-3.19 uname -m   # aarch64 trên Mac M-series
minicontainer-mac run -d --name web --image=busybox-latest --net=host \
  /bin/sh -c 'mkdir -p /tmp/w && echo hi > /tmp/w/index.html && exec httpd -f -p 8080 -h /tmp/w'
curl http://127.0.0.1:8080/                         # Lima chuyển cổng của máy ảo ra Mac
minicontainer-mac vm-stop                           # trả RAM cho macOS khi xong
```

Trên Mac nên dùng `--net=host` cho web. Lima chỉ chuyển ra Mac những cổng có tiến trình đang nghe trong máy ảo.
Cổng `-p` của `--net=bridge` là luật NAT nên không được chuyển; dùng nó khi truy cập từ trong máy ảo.

## Ship qua lại Mac ⇄ TV Box ⇄ laptop/WSL

```bash
# Mac -> box / WSL: đóng gói cho cả hai loại chip, file ra thẳng thư mục bạn chỉ
minicontainer-mac ship --container app --arch=aarch64,x86_64 -o ~/Desktop/app.tar.gz
#   chép app.tar.gz sang máy kia rồi:  sudo minicontainer ship --unpack app.tar.gz

# box / WSL -> Mac: file nằm đâu cũng được (USB, Downloads…)
minicontainer-mac ship --unpack ~/Downloads/app.tar.gz
minicontainer-mac start app
```

Bộ test nặng chạy trong máy ảo; xong mỗi lần, kết quả và bundle được chép về `~/minicontainer-heavy/` trên Mac:

```bash
minicontainer-mac heavy pack                 # 8 bài, ship cho aarch64 + x86_64
minicontainer-mac heavy verify               # tự kiểm trên Mac
minicontainer-mac heavy verify ~/Downloads/bundles   # kiểm bundle làm trên WSL/box
```

## Tài nguyên: khác Linux ở đâu

Trên Linux, minicontainer không để lại tiến trình nào khi không có container chạy. Trên Mac, **máy ảo là
một tiến trình nền**: mặc định 2 CPU, 4 GiB RAM, chỉnh bằng `MC_VM_CPUS` / `MC_VM_MEMORY` trước khi `setup`.
Muốn trả lại RAM thì `minicontainer-mac vm-stop`. Lệnh kế tiếp tự khởi động lại máy ảo, mất vài giây.
Bên trong máy ảo, minicontainer vẫn không có daemon.

## Lệnh riêng của bản Mac

| Lệnh | Việc |
|---|---|
| `setup` | tạo máy ảo (nếu chưa có), cài gcc/make/iptables/curl/python3, build + cài, chạy `check` |
| `update` | build lại từ repo sau khi `git pull` |
| `heavy pack\|verify\|clean` | TEST_HEAVY trong máy ảo |
| `vm-status` / `vm-start` / `vm-stop` / `vm-shell` / `vm-delete` | quản lý máy ảo |

Biến môi trường: `MC_VM` (tên máy ảo), `MC_VM_CPUS`, `MC_VM_MEMORY`, `LIMACTL`, `MC_HEAVY_DIR`.

File đi qua lại bằng `limactl copy`: máy ảo chỉ đọc được thư mục home của Mac. Lima 2.x không còn chia sẻ
`/tmp/lima`, nên script không dựa vào thư mục chia sẻ nào để ghi.
