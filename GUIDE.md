# GUIDE.md — Hướng dẫn sử dụng minicontainer

Hướng dẫn đầy đủ: build, deploy, mọi lệnh CLI kèm ví dụ, profile rootfs, test/soak/bench, kết nối box
và xử lý sự cố. Kiến trúc bên trong xem `docs/FINAL.md`; lịch sử kế hoạch xem `docs/PLAN.md`.

Mọi lệnh chạy **trên box** đều cần `root` (namespaces + cgroup + mount). Mọi lệnh build chạy **trên laptop**.

---

## 0. Bắt đầu trong 3 lệnh (menu kiểu menuconfig)

```bash
sudo minicontainer check   # máy đủ điều kiện chưa? thiếu gì có dòng "fix:" chỉ cách sửa
sudo minicontainer setup   # ghi cấu hình mặc định, hỏi pull image đầu tiên
sudo minicontainer         # menu toàn màn hình
```

- `setup` chạy `check` trước; nếu máy thiếu điều kiện bắt buộc thì exit != 0 và in rõ thiếu gì.
  Nó ghi mặc định vào `/etc/minicontainer/ui.conf` (`MC_UI_CONF` để đổi) và, nếu kho image rỗng,
  hỏi pull một image nền (mặc định `alpine-3.19`). `setup --yes` dùng cho script/CI (không hỏi).
- `minicontainer` không tham số trên TTY mở **menu** (nhãn tiếng Anh): `1 Containers`,
  `2 Create a container`, `3 Quick Run`, `4 Images`, `5 Settings`, `6 Doctor`, `7 Ship`, `8 Update`, `9 Help`, `0 Quit`.
- Phím: `↑↓` hoặc `j/k`, `Enter` chọn, `1-9`/`0` phím tắt, `q`/`Esc` quay lại. Dòng gợi ý ở đáy màn
  hình giải thích mục đang chọn.
- Luồng thường dùng: **2 Create** → chọn image (danh sách, không phải gõ) → `Create` → vào thẳng shell
  trong container (prompt có tên container). `exit` ra ngoài, container **vẫn chạy**, quay về menu.
  Vào lại: **1 Containers** → `s`.
- Menu chỉ hiện kết quả; lệnh nào lỗi thì hiện một trang lý do. Cấu hình mặc định lưu
  `image/name/ram/cpu/net/ports/volume/detach`, nên lần sau chỉ cần `minicontainer` rồi Enter.
- Không có TTY (CI, `ssh` không `-t`, pipe): menu **không** mở — in usage theo nhóm và exit 1, nên
  script không bị treo.
- Gõ sai lệnh (`minicontainer sotp app`) sẽ được gợi ý lệnh đúng; thiếu tham số (`minicontainer
  inspect`) sẽ in đúng cú pháp của lệnh đó; `minicontainer help <lệnh>` xem nhanh một lệnh.

Nếu không muốn menu, mọi thứ vẫn là CLI thường:

```bash
minicontainer run --image=alpine-3.19 --ram=64M --cpu=50 /bin/sh -c 'echo hi'
minicontainer ps; minicontainer logs -f <id>; minicontainer stop <id>
```

---

## 1. Yêu cầu môi trường

| Thành phần | Yêu cầu |
|---|---|
| TV Box | aarch64 (S905W), kernel có namespaces + cgroup v2; Ubuntu 22.04+ (thực tế 26.04, kernel 6.18.38-meson64) |
| Box: gói cần có | `ip` (iproute2, cho `--net=bridge`), `systemd` (cho `service create`), `curl` hoặc `wget` (cho `pull`) |
| Box: KHÔNG cần | gcc/make, Docker, runc, nsenter, libc bổ sung — binary là musl static |
| Laptop build | bash, make, gcc; hoặc Docker (cho CI-style build); tuỳ chọn `sshpass` để deploy |
| Rootfs | một thư mục rootfs aarch64 (profile Buildroot ~1.3–22 MB, hoặc OCI bundle) |

Kiểm tra nhanh box trước khi dùng:

```bash
# trên box
uname -m                                  # aarch64
mount | grep cgroup                       # phải thấy "cgroup2 on /sys/fs/cgroup"
cat /sys/fs/cgroup/cgroup.controllers     # phải có cpu memory pids io
ls /proc/self/ns                          # đủ 10 namespace
minicontainer --version
```

`minicontainer --version` in ra `minicontainer 1.5.2 (aarch64, musl, static)` — nếu ghi `glibc` thì binary
đó không phải bản chuẩn (bản chuẩn ~286 KB, glibc static thường 440–930 KB).

---

## 2. Build

### 2.1. Build thường

```bash
cd build/
make                 # -> build/minicontainer (tự chọn toolchain, xem dưới)
make check           # smoke-sdk + smoke-docker + smoke-ui — không cần root, box hay image
sudo make install    # cài vào /usr/local/bin (PREFIX=... DESTDIR=... để đổi)
make clean && make   # build sạch
make tools           # build bomb + breakout (công cụ test)
make help            # liệt kê mọi target
```

`make` tự chọn toolchain theo thứ tự: musl của Buildroot
(`buildroot/output/host/bin/aarch64-buildroot-linux-musl-gcc`, biến `TOOLCHAIN`) → `musl-gcc` của
máy (nếu có kernel header cho musl) → `cc` của máy (glibc static, file lớn hơn nhưng chạy được).
Vì vậy clone về máy nào có `gcc` + `make` cũng build được ngay. Muốn chỉ định toolchain khác:

```bash
make CC=aarch64-linux-gnu-gcc STRIP=aarch64-linux-gnu-strip
```

Kiểm tra kết quả:

```bash
file build/minicontainer   # ELF 64-bit ... ARM aarch64, statically linked, stripped
ls -l build/minicontainer  # ~290 KiB (296.736 B với LTO)
```

### 2.2. Build giống CI (4 kiến trúc, không cần cài cross-toolchain)

CI dùng image Docker Hub `muslcc/x86_64:<target>` (musl.cc chặn IP của GitHub Actions nên không tải trực tiếp):

```bash
cd build
docker run --rm -v "$PWD/..":/io -w /io/build muslcc/x86_64:aarch64-linux-musl \
  sh -c 'rm -f minicontainer && gcc -static -Os -Wall -ffunction-sections -fdata-sections \
    -fno-unwind-tables -fno-asynchronous-unwind-tables -fno-ident \
    -Wl,--gc-sections -Wl,--build-id=none -o minicontainer \
    $(ls src/*.c | grep -v seccomp_strict_) && strip -s minicontainer'
stat -c '%n %s bytes' minicontainer
```

Thay tag bằng `x86_64-linux-musl`, `armv7l-linux-musleabihf`, `riscv64-linux-musl` khi cần.
Gate CI: binary > **336 KiB (344.064 B)** bị coi là hồi quy (thường là lẫn glibc) và build fail.
Mốc này nâng từ 300 KiB lên 320 KiB ở v2.2.0 (menu), rồi 336 KiB khi menu thành TUI toàn màn hình;
binary hiện tại 329.584 B, vẫn thấp hơn ~2× so với bất kỳ bản glibc static nào.

### 2.3. Build + kiểm thử bằng QEMU (cho kiến trúc không có board thật)

```bash
# chạy được --version/ps/validate (không tạo được container vì cần root + kernel của chính arch)
qemu-aarch64-static -L /usr/aarch64-linux-gnu build/minicontainer --version
qemu-riscv64-static -L /usr/riscv64-linux-gnu build/minicontainer --version
```

---

## 3. Deploy lên box

```bash
cd build
make deploy BOX=<IP_BOX> SSHPASS_FILE=/path/to/passfile
# hoặc một lần:
make deploy BOX=<IP_BOX> SSHPASS=<password>
```

Quy ước bảo mật của dự án: **không** hard-code IP/mật khẩu trong code, script hay commit — luôn truyền
qua biến môi trường hoặc file (đặt `SSHPASS_FILE` ngoài repo, `chmod 600`).

Deploy thủ công nếu không dùng `make`:

```bash
scp build/minicontainer root@<IP_BOX>:/usr/local/bin/minicontainer
scp build/test.sh build/soak.sh build/bench.sh root@<IP_BOX>:/root/
ssh root@<IP_BOX> 'chmod +x /usr/local/bin/minicontainer'
```

Từ release GitHub (asset mất bit `+x` sau khi tải — phải `chmod`):

```bash
gh release download v1.5.0 --pattern 'minicontainer-linux-aarch64'
chmod +x minicontainer-linux-aarch64
scp minicontainer-linux-aarch64 root@<IP_BOX>:/usr/local/bin/minicontainer
```

---

## 4. Chuẩn bị rootfs

### 4.1. Dùng profile có sẵn

| Profile | Dung lượng giải nén | Có gì |
|---|---|---|
| `base-mini` | 1.3 MB | BusyBox static (sh, ls, ps, …) — đủ để chạy toàn bộ test |
| `web-proxy` | 2.6 MB (tar.gz 1.4 MB) | lighttpd 1.4.85 |
| `iot-gateway` | 14.1 MB (tar.gz 6.9 MB) | mosquitto MQTT broker |
| `python-edge` | 22.2 MB (tar.gz 9.7 MB) | Python 3.14 + `pyserial`, `spidev` |

Tải bằng `pull` (xem §5.8) hoặc build tại máy:

```bash
./profiles/build.sh base-mini     # -> build/rootfs-base-mini/images/rootfs.tar.gz
```

Build lần đầu có thể mất hàng giờ trên laptop (Buildroot), các lần sau dùng cache `build/buildroot/dl`.

### 4.2. Đặt rootfs trên box

```bash
tar xzf rootfs-base-mini.tar.gz -C /opt/rootfs-base-mini     # rootfs lâu dài: ext4 (/opt)
```

**Đừng** đặt rootfs dưới `/tmp` nếu định dùng `--read-only`: `/tmp` trên box là tmpfs, kernel từ chối
remount read-only cho bind của tmpfs (`EPERM`) và tool sẽ báo lỗi (cố ý fail loudly).

### 4.3. Rootfs tối thiểu cần gì?

- `/bin/sh` và lệnh bạn muốn chạy (static hoặc có đủ lib trong rootfs).
- `/etc/passwd` (một số chương trình cần), `/dev` **không cần** — runtime tự tạo `/dev/null`, `zero`,
  `urandom`, `random`, `tty`, `console` + `fd/stdin/stdout/stderr` bằng bind từ host.
- `/proc` không cần có sẵn — tool mount vào.

---

## 5. Các lệnh

Cú pháp chung: `minicontainer [run] [flags] <cmd> [args...]` — chữ `run` có thể bỏ.

### 5.0. `wizard` — menu cấu hình (người mới nên dùng)

Không cần nhớ `--ram`, `--cpu`, `--net`, `-p`, `-v`. Chạy:

```bash
sudo minicontainer wizard
# hoặc chỉ gõ `minicontainer` khi terminal là TTY
```

Wizard hỏi 7 bước, mỗi bước đều có giá trị mặc định (Enter để nhận):

1. **Image** — chọn image đã có, hoặc nhập ref (`alpine:3.19`) để pull ngay.
2. **Tên** — mặc định lấy theo image; báo lỗi nếu tên đã tồn tại.
3. **RAM** — 32M / 64M (mặc định) / 128M / 256M / tự nhập.
4. **CPU** — 20% / 50% (mặc định) / 100% / tự nhập.
5. **Mạng** — host (mặc định) / isolated / bridge; bridge hỏi thêm port.
6. **Volume** — tùy chọn, hỏi thư mục host và thư mục trong container.
7. **Lệnh + chế độ nền** — Enter để dùng CMD của image.

Sau đó wizard in bản tóm tắt và lệnh `run` tương đương, rồi hỏi chạy ngay. Container tạo bởi
wizard vẫn `stop` / `start` / `rm` / `logs` như bình thường vì `run` lưu `orig_argv`.

```text
[3/7] RAM
  1) 32M  - rat nhe
  2) 64M  - nhe (khuyen nghi)  (mac dinh)
...
Lenh tuong duong:
  minicontainer run -d --name web --image=alpine-3.19 --ram=67108864 --cpu=50 --net=host -p 8080:80
```

Các flag nâng cao (`--pids`, `--io`, `--memory-high`, `--cpu-weight`, `--ulimit`, `--seccomp`)
không có trong wizard; dùng `run` trực tiếp khi cần. `minicontainer help run` in ví dụ ngắn,
`minicontainer wizard --help` in hướng dẫn wizard.

### 5.1. `run` (foreground)

```bash
# shell tương tác
minicontainer run --ram=30M --cpu=20 --rootfs=/opt/rootfs-base-mini /bin/sh

# một lệnh rồi thoát
minicontainer run --rootfs=/opt/rootfs-base-mini /bin/true

# đầy đủ giới hạn
minicontainer run --ram=64M --cpu=20 --pids=64 --io=1M --disk=100M \
  --hostname=edge-01 --rootfs=/opt/rootfs-base-mini /bin/sh -c 'echo $$; hostname; ps'
```

| Flag | Ý nghĩa | Mặc định |
|---|---|---|
| `--ram=SIZE` | trần RAM cứng (`memory.max`) | không đặt |
| `--cpu=N` | % của **1 nhân** (1–100) → `cpu.max "$N*1000 100000"` | không đặt |
| `--pids=N` | số tiến trình tối đa (`pids.max`) | 64 |
| `--io=SIZE` | throughput đĩa (`io.max` rbps/wbps) | không đặt |
| `--disk=SIZE` | trần dung lượng rootfs, watchdog userspace (xem §5.5) | không đặt |
| `--rootfs=DIR` | thư mục làm `/` của container | `/opt/rootfs` |
| `--hostname=NAME` | hostname trong UTS ns | `minicontainer-os` |
| `--net=host\|isolated\|bridge` | chế độ mạng (xem §5.6) | `host` |
| `--read-only` | rootfs chỉ đọc + tmpfs cho `/tmp`, `/run`, `/dev/shm` | tắt |
| `-d`, `--detach` | chạy nền, có state để `ps/stop/rm/exec` | tắt |
| `--name=ID` | tên container (chữ, số, `-`, `_`) | sinh từ PID |
| `--health-cmd CMD` | lệnh kiểm tra sức khoẻ, chạy **trên host** mỗi 5 s | không |

SIZE nhận hậu tố `K`/`M`/`G` (nhị phân). Giá trị sai (`--ram=abc`, `--cpu=200`) bị từ chối ngay với exit ≠ 0.
Flag nhận cả hai dạng `--ram 30M` và `--ram=30M`.

#### 5.1.1. `--device` và bind file

`-v HOST:CTR` nhận cả thư mục và file thường. Với file, runtime tạo **file** làm mount target
(không còn lỗi `Not a directory`); file nguồn phải nằm trong thư mục mà mapped root (host uid
65534) đi qua được — thư mục 0700 sẽ báo lỗi `EACCES` rõ ràng.

`--device=SRC[:DST[:rwm]]` dành cho char/block device:

```bash
# DST mặc định = SRC; rwm mặc định
minicontainer run --rootfs=/opt/rootfs \
  --device=/dev/input/event0:/dev/input/event0 \
  /bin/sh -c 'test -c /dev/input/event0 && test -r /dev/input/event0'

# driver IR thật trong container
minicontainer run --rootfs=/tmp/ir-rootfs \
  --device=/dev/input/event0:/dev/input/event0 \
  /bin/ird --probe --device /dev/input/event0
```

- Runtime kiểm tra `SRC` là char/block device, tạo target dạng file, rồi bind mount.
- Userns chỉ có một gid: container gid 0 được map sang **host gid của device**, nên node
  `0660 root:input` dùng được mà không `chmod` host. Nhiều `--device` khác gid sẽ fail loudly.
- Hệ quả của map gid đó (đã kiểm bằng test): **cả container** chạy với gid 0 = host gid của device,
  nên file container tạo trong thư mục bind mang gid đó, và container có quyền DAC của host group
  ấy trên path nó nhìn thấy. `test.sh`/`test-compat.sh` kiểm bằng `stat -c %g`.
- Node **`0600 root:root`** (vd `/dev/watchdog`) **không dùng được** qua `--device`: uid container
  là host 65534 nên cả owner bit và group bit đều không khớp → `EACCES`. Dùng node `0660`, hoặc
  `chgrp`/`chmod` trên host, hoặc để `minicontainer watchdog` (chạy trên host) lo phần đó.
- `r` mà không có `w` → bind mount read-only; `m` được chấp nhận nhưng **không** cấp quyền `mknod`.
  Lưu ý: đây là read-only ở lớp mount, **không** phải device-cgroup; một số char device vẫn nhận
  write ở mức driver. Không dùng `:r` như biện pháp chặn ghi thiết bị.
- Không có device-cgroup allowlist; quyền DAC của host vẫn là lớp bảo vệ cuối.

#### 5.1.2. `docker` facade (UX, không phải Docker)

Lớp chuyển đổi nhỏ, dịch flag quen thuộc rồi `exec` chính binary này với `run`:

```bash
# chạy thật
minicontainer docker run --rm --device=/dev/null --entrypoint=/bin/sh \
  alpine-3.19 -c 'test -c /dev/null && echo ok'

# xem lệnh đã dịch, không chạy
minicontainer docker run --dry-run --rm --name=ir \
  --device=/dev/input/event0 --entrypoint=/bin/ird \
  alpine-3.19 --probe --device /dev/input/event0
```

Hỗ trợ: `--name`, `--device`, `-e/--env`, `-v/--volume`, `--mount` (bind),
`-w/--workdir`, `-u/--user`, `-p/--publish`, `--network=host|none|bridge`, `--rm`,
`--init`, `--read-only`, `--restart`, `--entrypoint`, `--memory`/`-m` (→ `--ram`),
`--cpus` ((0,1] → `--cpu` phần trăm nguyên; dưới 1% bị từ chối thay vì làm tròn thành 0),
`--hostname`, `-d/--detach`, `--dry-run`. Flag lạ **fail loudly**, không bị bỏ im lặng.
`-i`/`-t`/`-it`/`-dit` được chấp nhận như **no-op** (stdio được kế thừa, runtime không cấp TTY)
để lệnh quen tay không bị chặn. Đây không phải Docker engine, không chạy Docker daemon và không
chạy minicontainer lồng trong Docker.

Giới hạn semantic: image loader gộp `Entrypoint` + `Cmd` thành một argv, nên khi truyền
command trực tiếp, command đó thay thế argv của image (Docker thì nối vào Entrypoint).
Dùng `--entrypoint` + command nếu cần hình dạng override rõ ràng; `--entrypoint=` (rỗng) chỉ in
cảnh báo vì facade không xoá được entrypoint của image. Không truyền `--network`
thì giữ default native (`host`), không phải default `bridge` của Docker; muốn bridge phải ghi rõ.

### 5.2. `run -d` (detached)

```bash
minicontainer run -d --name broker --ram=32M --cpu=20 --net=bridge \
  --rootfs=/opt/rootfs-iot /usr/sbin/mosquitto -c /etc/mosquitto/mc.conf
```

State nằm trong `/run/minicontainer/<id>/` (PID, cgroup, IP nếu bridge). Không có daemon:
tiến trình supervisor chính là tiến trình cha của container và tự thoát khi container dừng.
Detached có thể chạy trong ngữ cảnh không có terminal; `/dev` được tạo trong container nên
lệnh như `sleep 120` không chết vì thiếu `/dev/null`.

### 5.3. `ps`

```bash
minicontainer ps
minicontainer ps --json
```

Liệt kê container đang chạy từ state trên `/run`. Container foreground không xuất hiện (không ghi state).

### 5.4. `stats`

```bash
minicontainer stats broker
minicontainer stats broker --json
```

Đọc trực tiếp cgroup v2: RAM hiện tại/trần, CPU dùng, số PID, IO. JSON để script hoá.

### 5.5. `stop`, `rm`

```bash
minicontainer stop broker              # SIGTERM tới cgroup, chờ tối đa 3 s, rồi cgroup.kill
minicontainer stop broker --timeout 1
minicontainer rm broker                # chỉ khi đã dừng
minicontainer rm -f broker             # dừng (nếu cần) + xoá
```

Sau `stop`/`rm` mong đợi: không còn `/sys/fs/cgroup/minicontainer-*`, không còn `/run/minicontainer/<id>`,
không còn veth `mcv*`/`mcc*`, không còn mount dưới rootfs. Nếu còn → dấu hiệu leak, chạy `soak.sh` (§7).

### 5.5b Catalog (menu → Images → Browse the catalog)

`catalog/apps.json` trong repo là danh sách image sẵn dùng (name/image/arch/size/desc). Menu tải một
lần, cache ở `/var/lib/minicontainer/catalog.json` (hoặc `~/.cache/minicontainer/catalog.json` nếu
không ghi được), lần sau đọc cache nên dùng được offline. Chọn một app → xem chi tiết → `Pull` →
có thể cấu hình container ngay với image đó.

- `MC_CATALOG_URL=<url>`: lấy file JSON từ chỗ khác.
- `MC_CATALOG_FILE=<path>`: dùng file local, không gọi mạng (dùng cho test).

## 5.4b Vào trong container rồi ra ngoài (shell / enter)

```bash
sudo minicontainer shell web1            # prompt: mc(web1) / #  ; exit hoặc Ctrl-D để ra
sudo minicontainer exec web1             # tương đương
sudo minicontainer shell web1 /bin/sh -c 'ls /'   # một lệnh, không mở shell
```

- Vào bằng đúng namespace của container (pid/mnt/net/user…), nên `ps`, mạng, filesystem đều là của nó.
- Prompt đổi thành `mc(<id>) …`; `PS1`, `MC_CONTAINER`, `MC_PROMPT` được export.
- Ra bằng `exit`/Ctrl-D: container **vẫn chạy**, in `left <id> - it is still running`.
- Ctrl-C trong shell chỉ ngắt lệnh bên trong (cha bỏ qua SIGINT/SIGQUIT).
- Container đã dừng → báo `is not running - start it first`; image không có `/bin/sh` → báo rõ.
- Menu → **2 Create**: để trống `command` thì container được giữ mở và bạn **vào luôn bên trong**;
  nếu tên đã tồn tại, runtime đặt `app-1`/`app-2` và menu vào đúng tên đó (in ra trước khi vào).
- Form Create không bắt gõ tay các giá trị có thể chọn: `image`, `ports`, `volume`, `command` mở
  picker (`up/down` + `Enter`). `ports` chỉ liệt kê host port **đang trống** (bind thử) và chọn xong
  tự đổi `network` sang `bridge` (publish cần bridge; đổi network ra khỏi bridge thì ports bị xoá).
  Container port < 1024 không được đưa ra vì app trong container không bind được. `volume` là browser
  thư mục thật (chỉ thư mục tồn tại), lưu `HOST:CONTAINER` và menu chạy `-v`. `command` có preset,
  dòng cuối mới mở nhập tay. `Esc` trong ô nhập là **huỷ** (không lưu `^[`).
- Menu: Containers → container RUNNING → **Enter it (interactive shell)**. Menu trao terminal cho
  container; `exit`/Ctrl-D là về prompt của bạn, container vẫn chạy, gõ `minicontainer` để mở lại menu.
  Create xong cũng hỏi "Enter it now" (cùng cơ chế).

## 5.5c Ship (menu → Ship)

Ship đóng gói **chính container** (project đang phát triển): toàn bộ rootfs đã sửa + cấu hình run
đã lưu, thành một file `.tar.gz` để bạn tự chuyển sang máy khác. Không upload, không registry, không
cần Docker ở máy đích.

```
 1  Pack this container into one file
 2  Pack it for any machine  (base image + only my files)
 3  Unpack a file onto this machine
 4  Look inside a file
```

**Chuyển sang máy khác kiến trúc mà không cần qemu:** dùng mục **2**. Bundle chỉ mang *tên image gốc*
+ `delta.list` và đúng những file bạn đã thêm/sửa. Máy đích tự lấy image đó cho CPU của nó (đã có
trong store, hoặc `pull` một lần) rồi áp delta — chạy native. Đo thật: container có 20 KB file riêng →
bundle **42 KB** thay vì 3,85 MB; container không có file riêng → **~1 KB**.
Lệnh: `minicontainer ship --container ID --arch=aarch64,x86_64 -o FILE.tar.gz`.

- Pack → chọn container trong danh sách (kèm trạng thái), rồi **chỉ đặt tên**; đuôi `.tar.gz` và thư
  mục (`~/ship/`) là của công cụ. Xong hiện `saved as /root/ship/<ten>.tar.gz`, dung lượng, sha256. Bên trong: `manifest.json` (kind/name/arch/size/sha256/created) +
  `container.tar` (config, argv, rootfs/). Container đang chạy vẫn pack được nhưng có cảnh báo file
  có thể đổi giữa lúc pack.
- Unpack → container được cài thành **STOPPED** với tên mới nếu trùng (`app` → `app-1`), rootfs riêng
  ở `/var/lib/minicontainer/containers/<name>/rootfs`; in ra lệnh `minicontainer start <name>`.
  Bind mount (`-v`) không nằm trong bundle — đường dẫn host đó phải tồn tại ở máy đích (menu in cảnh báo).
- **Khác kiến trúc: một file, nhiều CPU.** `minicontainer ship --container ID --arch=aarch64,x86_64
  -o FILE.tar.gz` (mặc định: CPU của máy đang pack; menu hỏi "Which machines should run it?"). Mỗi
  variant = base image của CPU đó + đúng những file container đã thêm/sửa, nên máy đích **không cần
  mạng**, chỉ chọn đúng variant của nó. `ship --inspect` in `runs on: aarch64, x86_64`.
  Đo thật: bundle 8,4 MB (2 variant) từ box aarch64 → mở trên laptop x86_64: chọn variant x86_64,
  file project còn nguyên, chạy native (không qemu).
- sha256 của `container.tar` được kiểm khi unpack; file bị cắt/sửa bị từ chối.
- `rm` container đã unpack sẽ xoá luôn bản rootfs riêng của nó (không để rác); rootfs của image dùng
  chung thì không bị xoá.

Lệnh tương ứng: `minicontainer ship --container ID -o FILE.tar.gz`, `ship --inspect FILE`,
`ship --unpack FILE`.

## 5.6. `--net` chi tiết

| Mode | Hành vi | Dùng khi |
|---|---|---|
| `host` | không tạo netns; container thấy mạng của box | MQTT cần mạng LAN, script cảm biến, độ trễ 0 |
| `isolated` | netns rỗng, `lo` được UP, không ra ngoài | sandbox, test loopback, dịch vụ nội bộ |
| `bridge` | netns + `eth0` nối bridge `mcbr0` (10.88.0.1/16) | nhiều container nói chuyện với nhau |

`bridge`: tạo `veth` cặp `mcv<pid>`/`mcc<pid>`; phía host dùng `ip` (iproute2) để gắn vào `mcbr0`,
phía container cấu hình bằng ioctl (rootfs không cần `ip`). IP dẫn xuất từ PID host
(`10.88.<pid/256>.<pid%256>`) và ghi tại `/run/minicontainer/<id>/ip`. Host tự bật `ip_forward` và thêm
NAT masquerade để container ra Internet.

`/etc/resolv.conf` của container **giữ nguyên file image đã có** (v2.2.0 không ghi đè nữa); nếu image
không có nameserver thì runtime cảnh báo `bridge DNS not configured`. `/etc/hosts` do bridge sinh ra
mở đầu bằng **IP + tên + hostname của chính container**, nên `getfqdn()`/`hostname -f` trả lời ngay
(không có entry này, service Python mất 13–20 s mới listen vì musl hỏi DNS 2 lần × 5 s). Port mapping
bằng `--publish`/`-p HOST:CONTAINER` (TCP, DNAT) và **bắt buộc `--net=bridge`** — `-p` với `--net=host`
bị từ chối vì không có địa chỉ container để chuyển tiếp.

```bash
# container ra Internet + host publish port 8080 -> container 80
minicontainer run -d --name web --net=bridge -p 8080:80 --read-only \
  --rootfs=/opt/rootfs-web /usr/sbin/lighttpd -f /etc/lighttpd.conf -D
cat /run/minicontainer/web/ip          # 10.88.x.y
curl http://127.0.0.1:8080/            # từ host (qua DNAT)
curl http://10.88.x.y:80/              # từ host (trực tiếp subnet)
```

Hạn chế đã biết: **port < 1024** không bind được trong container (mapped root thiếu `CAP_NET_BIND_SERVICE`)
→ dùng 8080+; UDP port mapping chưa hỗ trợ; NAT yêu cầu `iptables` trên box.

### 5.7. `exec <id> <cmd...>`

```bash
minicontainer exec broker /bin/sh -c 'id -u'          # 0
minicontainer exec web /bin/cat /proc/net/route
minicontainer exec broker /usr/bin/mosquitto_pub -h 127.0.0.1 -t t -m hello
```

`exec` **không** tạo container mới: `setns()` vào user → net/uts/ipc → mount → pid namespace của container,
lấy lại root qua `O_PATH` trên `/proc/<pid>/root`, `fork()` rồi `execvp()`. Kết quả: cùng PID namespace
(thấy init là PID 1, chính nó PID ≠ 1), cùng cgroup (giới hạn tài nguyên áp dụng), cùng seccomp filter,
uid 0 trong container. Không cần `nsenter`/iproute2.

Lưu ý: container phải còn sống; `exec` không copy env/cwd của người gọi.

### 5.8. `pull <profile>`

```bash
# từ HTTP(S)
minicontainer pull web-proxy --url=https://images.example.com/rootfs
# từ thư mục local trên box (dùng khi đã scp sẵn)
minicontainer pull iot-gateway --url=/root/mcpull --dest=/opt/rootfs-iot
# kiểm tra toàn vẹn + ghi đè
minicontainer pull base-mini --url=https://images.example.com/rootfs --sha256=<sum> --force
```

File nguồn phải tên `<profile>-rootfs.tar.gz`. Mặc định đích `/opt/rootfs-<profile>`; `--dest` để đổi.
Biến `MC_PULL_URL` đặt base URL mặc định (không cần `--url`).

Cơ chế an toàn: tải bằng `curl`/`wget`/đọc local qua `execvp` với argv literal (URL không thể inject shell);
kiểm tra dung lượng trống ≥ 4× file; `--sha256` so khớp trước khi giải nén; tar member tuyệt đối hoặc chứa
`..` bị **từ chối**; giải nén vào thư mục staging `.mc-pull-*` rồi rename atomic; `--dest` đã tồn tại thì
chỉ thay khi có `--force`.

Đóng gói rootfs của bạn thành đúng định dạng này: xem §5.14 (`sdk pack`).

### 5.9. `oci-run <bundle>`

```bash
minicontainer oci-run /opt/bundle     # bundle có config.json (OCI image spec)
```

Hỗ trợ **tập con** của OCI: process args/env/cwd, root.path, hostname, annotations cho net/limits.
Không hỗ trợ mounts, hooks, seccomp-profile từ OCI.

### 5.10. `service create <name> <cmd...>`

```bash
minicontainer service create broker /usr/sbin/mosquitto -c /etc/mosquitto/mc.conf
systemctl daemon-reload && systemctl enable --now minicontainer-broker.service
```

Sinh `/etc/systemd/system/minicontainer-<name>.service` với `Restart=always`, `RestartSec=5`,
mặc định `--ram=32M --cpu=20 --pids=64 --io=1M --rootfs=/opt/rootfs`. Vẫn **zero-daemon**:
systemd chỉ là cơ chế restart, không có process quản lý container thường trú.

### 5.11. `--read-only`

```bash
minicontainer run --read-only --rootfs=/opt/rootfs-web /usr/sbin/lighttpd -f /etc/lighttpd.conf
```

Trong container: `/` chỉ đọc, `/tmp` tmpfs 32M, `/run` tmpfs 8M, `/dev/shm` tmpfs 64M.
Ghi vào `/etc`, `/usr`, `/opt` → `Read-only file system`. Bản rootfs trên **host** không bị đổi.
Đường dẫn mà distro trỏ bằng symlink (`/var/log -> ../tmp`) được bỏ qua có chủ đích (mount đè lên
symlink sẽ che mất `/tmp`).

### 5.12. `--disk` (giới hạn dung lượng)

Kernel box **không có** ext4 project quota, nên `--disk` là watchdog userspace: supervisor lấy mẫu dung
lượng dưới rootfs mỗi giây (baseline + delta) và `cgroup.kill` khi vượt (exit 137). Đồng thời đặt
`RLIMIT_FSIZE = SIZE` nên **một file đơn lẻ** bị chặn ngay lập tức. Foreground không tốn thêm process;
`-d` fork thêm một watchdog nhỏ, tự thoát cùng container.

### 5.13. `--health-cmd`

Chạy **trên host** mỗi 5 s bằng `fork` + `exec` argv literal, **không qua shell**. Không dùng
`;`, `&&`, `|`, `$()` hoặc redirection trong giá trị này; muốn chạy nhiều bước hãy tạo một
script executable rồi truyền `sh /path/to/script`. Lệnh bị giới hạn thời gian; exit ≠ 0 hoặc
timeout → kill cgroup; detached ghi marker `health_failed`.
Muốn kiểm tra bên trong container thì dùng `exec` trong một script wrapper.

### 5.14. `sdk init` / `sdk pack` (đóng gói rootfs)

Tên cũ trong tài liệu là `mc-sdk`; nay là subcommand của chính binary, không thêm file thứ hai.

```bash
# 1. Sinh skeleton dự án
minicontainer sdk init my-app --profile=iot-gateway --ram=64M --cpu=30 --disk=100M
#    -> my-app/{rootfs/, mc.conf, README.md}

# 2. Chép rootfs vào (hoặc pull sẵn)
tar -xzf iot-gateway-rootfs.tar.gz -C my-app/rootfs
#    hoặc: minicontainer pull iot-gateway --dest=./my-app/rootfs

# 3. Đóng gói: -> proj-rootfs.tar.gz + .sha256
minicontainer sdk pack my-app
#   proj-rootfs.tar.gz.sha256 chứa "<sha256>  proj-rootfs.tar.gz"

# 4. Phân phối: đặt file lên web server rồi
minicontainer pull my-app --url=https://images.example.com/rootfs --sha256=<sum>
```

Quy tắc `pack`:

- Member trong tar **luôn tương đối** (`./bin/...`), giữ nguyên bit `+x`, owner 0 — đúng định dạng `pull` nhận.
- **Từ chối** symlink vượt khỏi gốc rootfs (`../../etc/passwd`), kiểm tra lexically; symlink tuyệt đối
  (`/bin/busybox`) và symlink tương đối vẫn nằm trong rootfs (`usr/bin/x -> ../../bin/y`) được giữ.
- Không ghi đè file đã có nếu thiếu `--force`; cảnh báo nếu rootfs thiếu `/bin/sh`.
- `-o/--output` phải có tên `<profile>-rootfs.tar.gz` để `pull` tìm đúng; nếu không, `pack` cảnh báo và
  gợi ý profile theo tên thư mục.

### 5.15. `export --arch` — chuẩn hoá ảnh sang kiến trúc khác

Box nhỏ chỉ cần build bản native. Lệnh export đọc `base=` + `delta` trong image, tải base đích
một lần vào store tạm, chép đúng file app, rồi đóng gói native + variant:

```bash
# trên box aarch64, image weather-arm-1 được build từ python:3.12-alpine
minicontainer export --arch=x86_64 weather-arm-1 -o weather-multi.tar.gz
# -> aarch64.tar + x86_64.tar + multiarch.json

# trên laptop x86_64
minicontainer import weather-multi.tar.gz
# import: bundle da kien truc - chon bien the x86_64 (may nay x86_64)
minicontainer run --image=weather-arm-1 python /app/weather.py
```

- `--base=REF` dùng khi image không có provenance (load/save, hand-loaded). Không có base local
  và không có `--base` → `export: can not normalize without base; add --base=REF`.
- Delta chỉ được chứa file app. Gặp ELF native của kiến trúc nguồn trong delta, export dừng:
  `cannot normalize: <path> chua ELF <arch> (can <arch>)`. Không có qemu, không build lại.
- Cùng kiến trúc nguồn → export thường, không tạo `multiarch.json`.

---

## 6. Kết nối box

### 6.1. SSH có mật khẩu (không lưu mật khẩu trong repo)

```bash
# cách 1: file mật khẩu ngoài repo, dùng sshpass
printf '%s\n' "$BOX_PASS" > ~/.ssh/box.pass && chmod 600 ~/.ssh/box.pass
SSHPASS_FILE=~/.ssh/box.pass sshpass -e ssh root@<IP_BOX>

# cách 2: biến môi trường trực tiếp (không ghi ra đĩa)
SSHPASS='<password>' sshpass -e ssh root@<IP_BOX>
```

Trong `make deploy`, `BOX=` và `SSHPASS_FILE=` là hai biến chuẩn của dự án.

### 6.2. SSH bằng key (khuyến nghị)

```bash
ssh-copy-id -i ~/.ssh/id_ed25519.pub root@<IP_BOX>
```

### 6.3. LAN và Tailscale

Box nối dây LAN với laptop (laptop chia mạng `10.42.0.1/24`), và có Tailscale. Khi LAN không thông,
dùng IP Tailscale (`tailscale status` trên box hoặc máy nào cùng tailnet).

**Sau reboot, SSH có thể im ~5 phút** (quan sát 2/2 lần): eth0 lên sau ~16 s, sshd sau ~18 s, nhưng
đường Tailscale direct cần ~4.5 phút để hoàn tất double-NAT. Quy tắc: đừng rút điện, poll tối đa 5 phút
trước khi kết luận box hỏng.

---

## 7. Test, soak, benchmark

```bash
# trên box, trong thư mục chứa test.sh
bash test.sh                      # full matrix (204 case), exit != 0 nếu có FAIL

# test riêng cho --device, bind file và docker facade (không chạy Docker lồng)
MC=/usr/local/bin/minicontainer ROOTFS=/opt/rootfs IMAGE=alpine-3.19 \
  IR_ROOTFS=/tmp/ir-rootfs bash test-compat.sh   # 14 case

# không cần root/image: chỉ kiểm phần dịch flag của facade (23 check)
MC=build/minicontainer bash smoke-docker.sh

bash soak.sh                      # 100 vòng mặc định
ITER=1000 bash soak.sh            # dài hơn
ITER=117000 bash soak.sh          # ~24 h (đo trên box ~1.36 vòng/s)
HOUR=24 bash soak.sh              # ~15 h (3000 vòng/giờ) — muốn đúng 24 h thì dùng ITER

bash bench.sh                     # độ trễ p50/p95/p99 vs Docker, RAM, CPU

# không cần root, không cần box: 11 check cho sdk init/pack (chạy trên laptop)
bash smoke-sdk.sh                 # hoặc: bash build/smoke-sdk.sh [đường-dẫn-binary]
bash smoke-docker.sh              # 23 check dịch flag facade (không cần root/image)
bash smoke-ui.sh                  # 10 check help/menu/setup (menu test qua pty)
```

`soak.sh` luân phiên 6 kiểu vòng (foreground, `--ram/--cpu`, `--net=isolated`, `--pids/--disk`,
`--read-only`, bridge + `exec` + `stop` + `rm`), kiểm tra rác (cgroup/mount/state) mỗi 20 vòng và so
`MemAvailable` đầu/cuối. Kết quả mong đợi cuối: `loi=0 lan-leak=0`, `SOAK OK`.

Điều kiện tiên quyết của `test.sh`: `/usr/local/bin/minicontainer`, `$BR/bin/busybox`, `$ALP/bin/busybox`,
`$BR/bomb`, `$BR/breakout` (`BR=/opt/rootfs`, `ALP=/opt/alpine` — hằng số ở đầu `test.sh`, muốn đổi thì sửa ở đó).
Build hai công cụ test trên laptop bằng `make tools`, rồi copy vào rootfs:

```bash
make tools
scp bomb breakout root@<IP_BOX>:/opt/rootfs/
```

---

## 7b. Giữ chỗ trên box nhỏ (bộ nhớ + ổ đĩa)

Box 12 GB, RAM 1.8 GB — hai thứ dễ đầy nhất là **build-cache** và **journal**:

```bash
minicontainer gc --all --dry-run      # xem trước: state dir/cgroup chết + build-cache + dung lượng
minicontainer gc --all                # xoá thật, in ra "N entry, X MB freed"
minicontainer rmi <image>             # ảnh không dùng (mỗi ảnh alpine ~8 MB, python ~57 MB)
journalctl --vacuum-size=30M          # journald
sync; echo 3 > /proc/sys/vm/drop_caches   # trả page cache (chỉ số MemAvailable, không mất dữ liệu)
```

Đo thật 2026-12-06 trên S905W sau khi soak dừng:

| | trước | sau |
|---|---|---|
| ổ `/` | 4.6 GB / 12 GB (44 %) | **3.6 GB / 12 GB (35 %)** |
| `/var/lib/minicontainer` | 839 MB (build-cache 604 MB) | **66 MB** |
| MemAvailable | 1.118 GB | **1.201 GB** |
| journal | 97 MB | 29 MB |

`build-cache` là bản sao mỗi build context — cứ `build` là lớn thêm; `gc --all` xoá sạch, lần build
sau tự tạo lại. Đừng `rm -rf /var/lib/minicontainer` (mất image + state), chỉ dùng `gc`/`rmi`.

## 8. Sự cố thường gặp

| Triệu chứng | Nguyên nhân | Cách xử lý |
|---|---|---|
| `clone: Operation not permitted` | không chạy root, hoặc kernel thiếu namespace | chạy bằng root; kiểm tra `/proc/self/ns` |
| `write .../cgroup.subtree_control: ...` | cgroup v1 hoặc controller chưa bật | phải là cgroup2 (`mount \| grep cgroup`) |
| `open /dev/null: No such file` | rootfs không có `/dev` | v1.3.0+ tự tạo; nếu vẫn lỗi kiểm tra quyền mount |
| Container detached chết ngay | cùng nguyên nhân trên, hoặc thiếu `--rootfs` đúng | chạy foreground để xem lỗi; kiểm tra tồn tại rootfs |
| `--net=bridge` báo thiếu `ip`/`veth` | box thiếu iproute2 hoặc module | `apt install iproute2`, `modprobe veth bridge` |
| Bind/connect `127.0.0.1` fail trong `--net=isolated`/`bridge` | `lo` DOWN | v1.3.0+ đã UP tự động; nếu tự làm thì `ip link set lo up` |
| `pull` báo không đủ dung lượng | < 4× kích thước file | dọn `/opt` hoặc dùng `--dest` khác |
| `pull`: `tu choi giai nen` | tar chứa path tuyệt đối/`..` | tạo archive đúng: `tar czf x.tar.gz -C dir .` |
| `--read-only` báo `remount ... Operation not permitted` | rootfs nằm trên tmpfs (`/tmp`) | chuyển rootfs ra ext4 (`/opt/...`) |
| Port 80 từ chối trong container | thiếu `CAP_NET_BIND_SERVICE` | dùng ≥ 1024 (ví dụ 8080) |
| `mosquitto` fail `setgroups` | config `user mosquitto` trong userns | đặt `user root` trong config |
| `exec`: no such process | container đã dừng | `ps` kiểm tra; `exec` chỉ dùng với container đang chạy |
| SSH sau reboot im lặng | Tailscale double-NAT ~5 phút | chờ tối đa 5 phút, đừng rút điện |
| Binary tải từ release không chạy (`Permission denied`) | asset mất bit `+x` | `chmod +x` |
| `-p` báo `needs --net=bridge` | publish chỉ có nghĩa khi container có địa chỉ riêng | thêm `--net=bridge`, hoặc bỏ `-p` và gọi thẳng cổng container |
| Service Python trong `--net=bridge` chậm ~13–20 s mới listen | `socket.getfqdn()` không có entry trong `/etc/hosts` | v2.2.0 đã tự thêm IP + tên + hostname của container; image cũ chỉ cần chạy lại, hoặc tự thêm `--hostname` + entry hosts |
| Image build ra chứa `app.py` của Dockerfile khác | cache `RUN` cũ (trước 2.2.0) replay đè lên file vừa `COPY` | `rm -rf /var/lib/minicontainer/build-cache` rồi build lại |
| `/etc/resolv.conf` trong image bị đổi thành file của host | builder cũ `cp` file DNS của host vào rootfs | v2.2.0 chỉ bind trong lúc `RUN`; build lại image |
| `pull --platform=linux/aarch64` báo không có biến thể | tên OCI là `arm64` | v2.2.0 chấp nhận cả hai; bản cũ dùng `--platform=linux/arm64` |

Xem log kernel khi container bị OOM: `dmesg | tail -20` → dòng `Memory cgroup out of memory: Killed process …`;
hoặc `memory.events` (`max` tăng) trong thư mục cgroup của container.

---

## 9. Bảo mật khi vận hành

- **Không** ghi IP/mật khẩu vào script, `Makefile`, hay commit — dùng `BOX=`, `SSHPASS_FILE=`, `MC_PULL_URL`.
- `pull` chỉ xác thực khi có `--sha256`; nội dung tải từ mạng ngoài nên có checksum bạn tự publish.
- `--health-cmd` chạy trên **host** với quyền của người gọi bằng argv literal, không phải shell; chỉ đưa executable/script mà bạn tin cậy.
- Container có 3 lớp: chroot (không thấy host fs) → userns (uid ngoài là `nobody`) → seccomp deny 21 syscall.
  Vẫn khuyến nghị chạy container không tin cậy với `--read-only` + `--ram` + `--pids` + `--disk`.
- `--net=host` cho container quyền vào mạng thật của box: chỉ dùng cho workload do bạn kiểm soát.

---

## 10. Gỡ cài đặt / dọn dẹp

```bash
minicontainer ps                      # dừng hết
minicontainer stop <id> && minicontainer rm <id>
rm -f /usr/local/bin/minicontainer
rm -rf /run/minicontainer             # state còn sót (nếu có)
ls /sys/fs/cgroup | grep minicontainer   # phải rỗng
mount | grep rootfs                      # phải rỗng
```

Rootfs và profile nằm ở `/opt/rootfs*`, xoá bằng `rm -rf` khi không dùng.
