# Changelog

All measured numbers refer to the environment recorded in
[progress/VERIFICATION_LOG.md](progress/VERIFICATION_LOG.md). Hardware-only claims are marked.

## Unreleased — tối giản (branch `toi-gian`, 2026-12-12)

Giữ phần lõi (cô lập, giới hạn tài nguyên, image, build, ship sang chip khác), bỏ phần phụ.

### Removed

- Lệnh `docker` (facade), `sdk`, `init`, `oci-run`, `service`, `metrics`, `watchdog`, `export`,
  `import`, `load`, `save`; kiểm chữ ký minisign (`pull --sig`, `--require-signature`,
  `import --verify`); `--seccomp=strict` (allow-list sinh tự động, 3 190 dòng) — seccomp mặc định
  (deny-list 21 syscall), `off` và profile JSON vẫn còn; sự kiện journald; catalog trong menu và
  "Save it to a file" ở Images. Gõ lệnh đã bỏ: in `not part of this build` + lệnh thay thế.
- Thư mục `catalog/`, `recipes/`, `demo-cross-ship/`, `TEST_10_SUBAGENT/`, `profiles/`,
  `build/tests/fixtures/`; script `smoke-sdk.sh`, `smoke-docker.sh`, `test-claims.sh`,
  `ci-enter-repro.sh`, `generate_seccomp.py`.
- C: 20 099 → khoảng 14 200 dòng (−5 961 dòng trong `build/src`).

### Fixed

- Menu: 6 trang chữ khai sai số dòng. Trang "Keys and layout", "Images in the store" và "Docs on
  disk" khai nhiều hơn số dòng thật → đọc quá cuối mảng (rác hoặc crash); trang "What each menu
  entry does" khai thiếu → không bao giờ hiện Update/Help/Quit. Mục Ship trong Help còn ghi "same
  CPU only", nay ghi đúng là mang được bản cho từng CPU.

### Changed

- `local-test.sh` tự tách khỏi terminal (`setsid`, stdin `/dev/null`) khi được gọi từ một terminal:
  chạy tay trong máy ảo Lima trên Mac, bộ test đứng im sau case "P4.8 shell: MC_CONTAINER names the
  container inside" (các case P4.8 pipe lệnh vào `shell`, mà `shell` mở `/bin/sh -i`). CI không có
  terminal nên không gặp. Nguyên nhân sâu (shell tương tác giành terminal) chưa xác minh.
- `test.sh`: bỏ case của lệnh đã xoá; image test nạp bằng `pull --offline=DIR` thay cho `load`;
  thêm case "lệnh đã bỏ thì nói rõ". `smoke-ui.sh` **28/0/0** (bỏ case catalog, thêm case lệnh đã bỏ).
  Chưa chạy `test.sh` trên box sau thay đổi này.

## Unreleased — ship phần mềm nặng sang chip khác (2026-12-11)

### Added

- **`ship --arch` mang được thư viện Python native sang chip khác, không giả lập** (`src/shipwheel.c`).
  Gói pip có mã máy (numpy, scikit-learn, torch, tensorflow, onnxruntime…) không còn làm hỏng biến thể
  chip kia: `ship` đọc `*.dist-info/RECORD` để biết gói nào chứa ELF, không chép các file đó, mà dùng chính
  `pip` của container (`--platform --only-binary --target`) tải **wheel chính chủ cùng phiên bản** cho chip
  đích rồi đặt vào `site-packages` của biến thể ấy. Tag nền tảng lấy theo libc của base đích
  (`manylinux_2_17…2_N` theo `GLIBC_2.N` thật trong `libc.so.6`, hoặc `musllinux_1_1/1_2`); nhãn local như
  `+cpu` bị bỏ (PyPI không có). Gói không có wheel cho chip đích → biến thể đó bị bỏ, kèm lý do rõ ràng.
  Đã thử: numpy + PyYAML x86_64 → wheel AArch64, 22/22 file `.so` là AArch64, gói thuần (`six`) không đụng.
- **Thư mục app nhiều chip**: một ELF của chip khác được bỏ qua (không làm hỏng biến thể) nếu cùng thư mục
  có sẵn ELF cho chip đích (vd `primes-x86_64` + `primes-aarch64` build bằng `GOARCH=`). Mỗi biến thể chỉ
  giữ binary của chip mình. Một binary chỉ có cho một chip vẫn bị từ chối như trước.
- **`TEST_HEAVY/`**: 8 bài nặng chạy hai chiều (scikit-learn, PyTorch, TensorFlow, ONNX Runtime, Node.js,
  Go 2 chip, Go 1 chip (phủ định), Java). Mỗi bài kiểm kết quả trên máy B bằng chính model/binary đã ship,
  `uname -m` trong container và **đếm mọi ELF trong rootfs phải 100 % là chip của B**. Kèm số đo RAM đỉnh,
  thời gian, kích thước bundle, RSS của runtime và probe cô lập.

- **Bản macOS: `mac/minicontainer-mac`.** macOS không có namespace/cgroup/seccomp nên không chạy container
  Linux trực tiếp được. Wrapper tạo một máy ảo Ubuntu nhỏ bằng Lima (Virtualization.framework: aarch64 trên
  Apple Silicon, cùng chip với TV Box), build minicontainer từ chính repo trong máy ảo và chuyển mọi lệnh vào
  đó (`setup`, `update`, `heavy`, `vm-*`). File `-o` (ship/save/export) đi qua `/tmp/lima` rồi được đặt về đúng
  đường dẫn trên Mac; archive nằm ngoài home được chép vào trước khi `--unpack`/`load`. Chạy được với bash 3.2
  của macOS. Đã kiểm luồng tham số bằng `limactl` giả trên Linux; **chưa chạy trên Mac thật**.
- `TEST_HEAVY/heavy.sh`: biến `RESULTS` để ghi kết quả ra ngoài repo (bản Mac dùng, vì home chỉ đọc trong máy ảo).

### Fixed

- **Mọi lệnh phụ bị giết sau 30 giây** (`run_wait`/`run_capture` đặt `alarm(30)` cho tất cả). Đây là
  nguyên nhân thật của 3 lỗi trên Mac: `ship` PyTorch/TensorFlow có `tar -czf` vài GB bị giết giữa
  chừng → bundle cụt (751/535 MiB), `ship --inspect` không đọc được (`runs on` rỗng); `pull`
  `eclipse-temurin:21-jdk` có curl tải layer JDK qua Wi-Fi quá 30 s → `HTTP 0`, kể cả khi đã tải tiếp.
  Trên TV Box (eMMC chậm) bundle lớn cũng sẽ dính. Nay lệnh xử lý dữ liệu (`tar cp rm mv gzip zstd xz
  sha256sum curl du find cmp unsquashfs mksquashfs`) chạy tới khi xong; lệnh ngắn khác (ip, iptables…)
  vẫn giữ mốc 30 s. curl có thêm `--speed-limit 1024 --speed-time 60` (đứng im 1 phút thì tải tiếp).
- **`ship` ghi bundle ra `<file>.part` rồi mới đổi tên**: hỏng giữa chừng không còn để lại file cụt
  trông như xong.
- **`ship` lấy nhầm torch bản CUDA**: nhãn `+cpu` bị bỏ nên pip lấy `torch==2.15.0` của PyPI (bản
  x86_64 là CUDA, ~900 MB, không import được khi thiếu gói nvidia-*). Nay giữ nguyên `2.15.0+cpu` và
  hỏi thêm `https://download.pytorch.org/whl/<nhãn>` cho nhãn kiểu PyTorch (`cpu`, `cuNNN`, `rocm…`,
  `xpu`); nhãn khác để cho `pip.conf` của container.
- **`pull` bỏ cuộc sau một lần đứt mạng** (TEST_HEAVY trên Mac: layer JDK của `eclipse-temurin:21-jdk`,
  `download failed (HTTP 0)`). Trước đây đứt một lần là xoá phần đã tải, thử lại từ đầu một lần rồi thôi.
  Nay tải tiếp từ chỗ đứt (`curl -C -`), tối đa 4 lần, nghỉ 2/4/6 s; lỗi HTTP thật (4xx trừ 429) dừng ngay.
- **`build`: `RUN` không thấy `ENV` của image FROM** (lần chạy thật đầu tiên trên Mac: `golang:1.23-alpine`
  → `go: not found`). Docker cho `RUN` thừa hưởng env của base (`PATH=/usr/local/go/bin:…`, `JAVA_HOME`…);
  nay `build` nạp `images/<FROM>/env` khi gặp `FROM`, và image build ra giữ luôn các biến đó.
- **`exec` chạy với env của host**, không phải của container: `exec … java` trong image temurin không thấy
  `java`. Nay `exec` lấy env từ tiến trình đầu của container (như `docker exec`), giữ biến prompt của `shell`.
- **`ship` không mang env**: container unpack ở máy không có image gốc mất `PATH`/`JAVA_HOME`. Nay env đi
  trong bundle (`v-<arch>/env`), `unpack` đặt vào state, `start` áp dụng; `rm` xoá file đó.
- `build`: `ENV` khai lại cùng khoá với giá trị dài hơn ghi tràn vùng nhớ cấp bằng `strdup` (heap overflow).
- **Container của image tự build không ship được sang chip khác.** `ship` hỏi registry tên image cục bộ
  (`heavy-01-1`). Image do `build` tạo có `base=<FROM>` trong meta; nay `ship` đóng gói so với image FROM đó
  (tối đa 4 tầng), nên file mà Dockerfile thêm vào (`pip install`, `COPY app/`) đi theo trong delta và
  FROM của chip kia được tải như thường.
- **Thư mục mới trong delta bị chép 2 lần**, và ELF của nó lọt qua kiểm tra CPU: `portable_copy` chép cả
  nội dung thư mục, trong khi từng file con vốn đã có trong danh sách. Nay chỉ tạo thư mục (giữ quyền,
  chủ sở hữu), các file con đi qua kiểm tra như mọi file khác.
- Thông báo "has no … variant" in sai thứ tự tham số (`'aarch64' has no alpine-3.19 variant`).

## Unreleased — dễ dùng hơn (2026-12-09)

Không đổi flag hay hành vi cũ của `run`; chỉ thêm thông báo và đường tắt.

### Changed

- **Gõ sai lệnh được gợi ý lệnh đúng.** `minicontainer sotp app` → `unknown command 'sotp'` +
  `did you mean: minicontainer stop [--timeout N] <id>...` (trước đây rơi xuống `run` và báo
  `--rootfs must contain /bin/sh`). Lệnh đúng nhưng thiếu tham số (`inspect`, `start`, `exec`,
  `service`, `oci-run`, …) in đúng cú pháp của lệnh đó. Dạng cũ `minicontainer --ram=… CMD`
  (bắt đầu bằng option) vẫn chạy như `run`.
- `minicontainer help <lệnh>` in cú pháp của mọi lệnh (trước chỉ có run/menu/wizard/docker).
- `run` không có `--image`/`--rootfs` khi `/opt/rootfs` rỗng: nói rõ thiếu image và cách lấy,
  thay vì `--rootfs must contain /bin/sh`.
- `check`: mỗi mục `MISSING` có dòng `fix:` (lệnh cụ thể để sửa), mục tuỳ chọn thiếu có `note:`,
  máy đủ điều kiện thì in bước tiếp theo. `check --json` không đổi.
- `minicontainer metrics` không tham số ghi vào thư mục mặc định (trước rơi xuống `run`).
  `watchdog` không tham số vẫn là lỗi usage (cố ý, tránh bật `/dev/watchdog` khi không có PID).
- **Menu → volume picker liệt kê đủ thư mục.** Danh sách bị cắt ở 21 mục *trước khi* sắp xếp,
  nên tuỳ thứ tự `readdir()` mà `/bin`, `/srv`, … biến mất (chính là 2 case `smoke-ui.sh` đỏ trên
  máy có nhiều thư mục ở `/`). Nay đọc tối đa 150 thư mục, sắp xếp rồi cuộn; quá 150 thì có dòng báo.
- `build/Makefile`: `make` tự chọn toolchain (Buildroot musl → `musl-gcc` có kernel header → `cc`),
  nên clone về máy chỉ có `gcc` + `make` là build được. Thêm `make check` (3 smoke test không cần
  root), `make install`/`uninstall` (`PREFIX`, `DESTDIR`), `make help`. `STRIP` mặc định khớp
  toolchain được chọn. `make clean` không còn xoá `src/seccomp_strict_<arch>.c` (file có trong git,
  trước đây clean xong là cây git bị bẩn).
- `install.sh` in 3 bước tiếp theo sau khi cài.
- **`ship` (3 lỗi tìm ra khi chạy thật trên WSL2):**
  - Bundle chứa mọi file **hai lần**: tar của từng biến thể được ghi *bên trong* thư mục đang được
    tar (`archive cannot contain itself`), và thư mục `rootfs/` vẫn nằm cạnh tar khi đóng gói file
    cuối. Nay tar ghi ra ngoài rồi chỉ giữ tar trong `v-<arch>/`.
  - `ship --arch=<cpu khác>` tải base bằng **tên trong store** (`alpine-3.19` →
    `library/alpine-3.19:latest`, HTTP 401). Nay dùng ref gốc lưu ở `tag=` trong meta (`alpine:3.19`).
  - Biến `acmd` chưa được gán nên `cp` báo `cannot create regular file ''` và file `cmd` không theo
    container. Bỏ gợi ý `pull --platform=… <image>` (nó sẽ ghi đè image native cùng tên trong store).
- Tài liệu: README viết lại (cài → 3 lệnh đầu tiên → bảng lệnh thường dùng → bảng lỗi thường gặp),
  sửa thông tin cũ (compose/A-B update đã bỏ, phiên bản, kích thước). Tài liệu nội bộ chuyển vào
  `docs/` (`PLAN*.md`, `TASK.md`, `FINAL.md`, `REF_MANUAL.md`, `REPRODUCIBLE.md`), mọi link đã sửa;
  `GUIDE.md` §0 và §2.1 cập nhật theo menu 2.3.4 và Makefile mới.

## 2.3.4 — 2026-12-08

Menu nói chuyện như một sản phẩm, không như một terminal: bỏ hết phần "ống nước" (`$ run -d …`,
`[exit N]`, `-- press Enter to go back --`) và để người dùng chỉ đặt **tên** cho file ship.

### Changed

- **Không còn in lệnh CLI / mã thoát trong menu.** Create, Quick Run, Ship, và các hành động của
  container (`stop`, `rm`, `logs`, `stats`, `inspect`, `cp`) chạy qua `ui_run_quiet()`: chỉ hiện kết
  quả. Việc hỏng thì hiện một trang lý do (output của lệnh), không phải log thô.
- **Ship: chỉ hỏi tên.** Ô nhập là `name for the file (folder and .tar.gz are added for you) [app]`;
  công cụ tự đặt thư mục (`$HOME/ship/`) và đuôi (`.tar.gz`), tên có sẵn đuôi cũng được chấp nhận.
  Sau khi pack, trang kết quả ghi rõ `saved as /root/ship/<ten>.tar.gz` + size + sha256.
- **Ship: unpack/inspect chọn từ danh sách.** Liệt kê các bundle trong `$HOME/ship/`, thêm dòng
  "Somewhere else - type a path" cho file chép tay từ máy khác; kết quả là một trang ngắn
  (`unpacked: app-2 (stopped)`, `start: minicontainer start app-2`).

### One bundle, any machine, no emulation: `ship`

- Bundle mới `kind: portable` = **tên image gốc + đúng những file container đã thêm/sửa/xoá**
  (`delta.list`), không mang cả rootfs. Máy đích tự lấy image gốc **cho CPU của nó** (store có sẵn,
  hoặc `pull` một lần) rồi áp delta: chạy **native**, không qemu, không chọn arch.
- Đo trên box với container có 20 KB file riêng: **42 418 B** so với **3 850 238 B** của bundle đầy đủ
  (nhỏ hơn ~90 lần). Container tạo thẳng từ image (không có file riêng): **1 068 B** — chỉ còn tên
  image + cấu hình.
- Để so sánh được "cái gì đã đổi", mỗi image ghi một `manifest` (đường dẫn + hash + mode/uid/gid +
  mtime) **ngay lúc pull/build**, trước khi container kịp ghi vào rootfs. `delta.c` thêm
  `mc_manifest_save/load`; đường dẫn do runtime tự tạo (`.oldroot`, `proc`, `dev`, `sys`, `run`, `tmp`,
  `etc/hosts`, `etc/resolv.conf`) bị loại khỏi delta; file hệ thống mount bên trong rootfs bị bỏ qua
  khi quét (không đi vào `/proc` của container đang chạy).
- `ship --inspect` nói rõ `portable container (base image + your files)` + tên base.
- Menu Ship có thêm mục **"Pack it for any machine (base image + only my files)"**.

### One bundle, any machine, without emulation

- **Một cách duy nhất, tên là `ship`.** Bundle chứa **một rootfs sẵn sàng cho từng CPU** (base image
  của CPU đó + đúng những file container đã thêm/sửa), nên máy đích không cần mạng, không cần build
  lại, không chọn arch: `ship --unpack` tự chọn variant khớp CPU.
  `minicontainer ship --container ID --arch=aarch64,x86_64 -o FILE.tar.gz`.
- Mặc định `--arch` = CPU của máy pack; menu Ship hỏi "Which machines should run it?" (This CPU /
  + x86_64 / + x86_64 + aarch64). Base của CPU khác được tải **một lần, ở máy pack**.
- `ship --inspect` in `runs on: aarch64, x86_64`; nếu bundle không có variant cho CPU này, lệnh
  `unpack` nói rõ và chỉ cách pack lại (`--arch=<cpu>`).
- **QEMU/emulation bị xoá hẳn** khỏi binary (`--emulate`, bind `qemu-*-static`, dòng `emulated`).
- Đo thật: bundle 2 variant 8 405 077 B tạo trên box aarch64 → `unpack` trên laptop x86_64 chọn đúng
  variant x86_64, giữ nguyên `opt/app/m.txt` + 20 000 B blob, chạy native.

### Verified

- `smoke-ui.sh` **28 PASS / 0 FAIL** (laptop), `test.sh` trên box **201 PASS / 0 FAIL / 1 SKIP / 202**.
- Ship qua menu trên box: giữ đúng tên `demo` → `/root/ship/demo.tar.gz`, 3.6 MB, sha256 in trên màn hình.
- File bundle aarch64 chép sang laptop x86_64: `ship --inspect` đọc được (kind/name/arch), còn
  `ship --unpack` **từ chối** với rc=1 và lý do rõ ràng (rootfs là binary aarch64).

## 2.3.3 — 2026-12-08

Ba lỗi của menu, tìm bằng cách tự lái TUI trên box qua pty (không phải suy đoán từ code).

### Fixed

- **Ship (menu) pack ra lệnh `ship ... -o ` rỗng** → không có file, `[exit 1]`. Nguyên nhân:
  `ui_ask(prompt, def, out, n)` được gọi với `def` và `out` là **cùng một buffer**
  (`ui_ask(p, buf, buf, n)`), nên dòng ghi default cuối hàm xoá chính nó. Giờ default được copy
  sang buffer riêng trước khi dùng. `smoke-ui.sh` có case pty cho đúng đường này (27 check).
- **Quick Run tạo container chết ngay** → Settings không có command nên `run -d` chạy CMD của image
  (`/bin/sh` đọc `/dev/null`), thoát tức thì, không có gì để vào. Giờ Quick Run giữ container mở
  `/bin/sh -c 'while :; do sleep 3600; done'`, lấy tên thật runtime in ra rồi **vào luôn** — giống
  Create với command trống.
- **Update báo sai nguyên nhân**: feed trả lời nhưng thiếu `tag_name` bị báo là
  "no answer from GitHub (network, or curl missing)". Giờ tách hai trường hợp: feed im lặng vs feed
  trả lời mà không có version.

### Measured (box S905W, aarch64, binary build local)

- `smoke-ui.sh` (laptop x86_64): **27 PASS / 0 FAIL / 0 SKIP**.
- `test.sh` (box): **201 PASS / 0 FAIL / 1 SKIP / 202** (SKIP `P3.8 --emulate`).
- Ship thật qua menu: `ship --container app -o /root/app.tar.gz` → `[exit 0]`, file 3 850 467 B,
  sha256 `7a3abc9a…` in trên màn hình khớp với file trên đĩa.
- Quick Run qua menu: `$ run -d --name app … /bin/sh -c while :; do sleep 3600; done` →
  `entering app` → `(app) tvbox:/ # echo QUICK-OK` → `QUICK-OK` → `exit` → vẫn RUNNING.

## 2.3.2 — 2026-12-07

Tạo container xong là **vào luôn bên trong nó**, và không còn thông báo sai kiểu
"cannot open namespace" / "has no /bin/sh".

### Fixed

- **Create → vào ngay**: khi ô `command` để trống, container sẽ chết ngay lập tức (image CMD như
  `/bin/sh` đọc /dev/null) nên bước "Enter it" hỏng. Menu giờ giữ container mở bằng
  `/bin/sh -c 'while :; do sleep 3600; done'` và **exec thẳng vào shell** — xong bước Create là bạn
  đang ở trong container, `exit` ra thì nó vẫn chạy.
- **Zombie bị coi là "đang chạy"**: `kill(pid,0)` vẫn trả 0 với tiến trình đã chết (zombie), nên
  `ps`/menu/shell nói nhầm. Thêm `pid_running()` đọc `/proc/<pid>/stat` và loại `Z`/`X`; dùng chung
  cho `ps`, `gc`, menu và `shell`. `state.c` bỏ bản sao riêng.
- **Thông báo đúng khi container đã thoát**: thay `cannot open namespace of 'x': No such file or
  directory` bằng `container 'x' exited before the shell could start: …`, và `shell` kiểm tra
  `pid_running` trước khi thử mở namespace.

- **Enter đúng container vừa tạo**: `run` tự đặt tên khi trùng (`app` → `app-1`) và in tên thật ra;
  menu cũ vào nhầm tên trong form (`app`) nên gặp container cũ đã dừng → `cannot open namespace`. Giờ
  menu **bắt lấy tên runtime in ra** rồi vào đúng container đó.
- **Bỏ bước "press Enter to continue"** giữa `Create` và lúc vào shell: `ui_run_capture()` chạy và
  đọc stdout luôn, không dừng chờ phím nữa.

- **Ship (menu) pack hỏng vì `ui_ask` ghi đè default**: truyền cùng một buffer cho `def` và `out`
  (`ui_ask(p, buf, buf, n)`) làm ô "file to write" trả về rỗng → `ship ... -o ` không tên file →
  `[exit 1]`. Giờ copy default trước khi dùng; thêm case pty trong `smoke-ui.sh` (27 check).
- **Quick Run tạo container chết**: Settings không có command nên `run -d` chạy CMD của image
  (`/bin/sh` đọc `/dev/null`) rồi thoát ngay, không có gì để vào. Giờ giữ container mở
  `/bin/sh -c 'while :; do sleep 3600; done'` và **vào luôn**, giống Create với command trống.
- **Update báo sai khi feed trả lời nhưng thiếu `tag_name`**: trước in "no answer from GitHub
  (network, or curl missing)"; giờ phân biệt được "feed không trả lời" và "feed không có version".

### Tests

- `test.sh` **P4.9**: container one-shot (`/bin/true`) → `shell` báo `is not running`, `ps` báo
  `STOPPED` (không còn lỗi namespace).
- `build/ci-enter-repro.sh` (CI, `workflow_dispatch`) thêm phần **create flow**: mở menu → Create →
  phải tự vào và in `CREATE-MARKER`, sau đó container vẫn RUNNING.

## 2.3.1 — 2026-12-07

Sửa lỗi "bấm Enter it không vào" do chính bản 2.3.0 gây ra, tìm bằng pty repro chạy trên box.

### Fixed

- **"has no /bin/sh" sai**: kiểm tra `access("/proc/<pid>/root/bin/sh")` trả "không" trên box dù
  image chạy `/bin/sh`; menu từ chối vào rồi vẽ lại màn "still RUNNING" (đúng triệu chứng "Enter it
  again không vào"). Giờ **luôn thử** mở shell, chỉ in gợi ý khi exec thật sự hỏng.
- **"left … no longer running" sai**: sau `setns`, tiến trình shell nằm trong mount namespace của
  container nên không đọc được `/run/minicontainer/<id>/pid`; giờ lấy pid init trước khi vào và kiểm
  bằng `kill(pid, 0)`.
- **Bỏ màn trung gian "still RUNNING"**: `Enter it` giờ `exec` thẳng `minicontainer shell <id>` — menu
  trao terminal cho container; `exit`/Ctrl-D về prompt của bạn, container vẫn chạy, gõ `minicontainer`
  là mở lại menu.

### Verified on the box (pty repro, dispatch-only CI step)

```
=== first entry ===
  entering repro51624 - type exit or Ctrl-D to come back here
mc(repro51624) / # echo FIRST-MARKER        → FIRST-MARKER
left repro51624 - it is still running
=== second entry (fresh menu) ===
  entering repro51624 - type exit or Ctrl-D to come back here
mc(repro51624) / # echo SECOND-MARKER       → SECOND-MARKER
left repro51624 - it is still running
```

## 2.3.0 — 2026-12-07

Đi vào trong container như `conda activate`, và bước ra mà container vẫn chạy.

### Added

- **`minicontainer shell <id> [cmd...]`** (alias `enter`, và `exec <id>` không có lệnh): mở shell
  tương tác **bên trong** container qua đúng namespace của nó. Prompt đổi thành `mc(<id>) … #`
  (`PS1`, `MC_CONTAINER`, `MC_PROMPT` được export), banner nói rõ "exit / Ctrl-D để quay ra, container
  vẫn chạy"; khi ra, in `left <id> - it is still running (stop: minicontainer stop <id>)`.
  Ctrl-C trong shell chỉ ngắt lệnh trong container (SIGINT/SIGQUIT được bỏ qua ở tiến trình cha).
- **Menu → Containers → Enter it (interactive shell)**: menu **trao hẳn terminal** cho container
  (`exec` chính binary với `shell <id>`), nên khi bạn `exit`/Ctrl-D là về thẳng prompt của máy, container
  vẫn chạy; gõ `minicontainer` lại để mở menu. Không còn màn trung gian "Enter it again" hay tiến trình
  con nửa sống.
- **Create chạy xong thì hỏi ngay**: container detach vừa tạo mà đang chạy → menu `Enter it now` /
  `Leave it running`. Đây là flow kiểu `conda create` → `conda activate`.
- Container không có `/bin/sh` được báo rõ ("has no /bin/sh, run a command instead"). Container đã
  dừng được báo kèm lệnh `start`.

### Tests

- `test.sh` thêm nhóm **P4.8** (6 case): lệnh chạy trong container, ra khỏi shell mà container vẫn
  chạy, `PS1` có tên container, `exec <id>` = vào shell, `shell <id> <cmd>` chạy một lệnh, container
  dừng bị từ chối kèm gợi ý.
- `smoke-ui.sh` thêm case pty: với state giả (container đang chạy) màn Actions phải có
  "Enter it (interactive shell)".

## 2.2.0 — 2026-12-07

Device passthrough và một lớp `docker run` quen thuộc, vẫn là một binary tĩnh duy nhất và
không có daemon (không phải Docker-in-Docker).

### Added

- **UX CLI mới**: `minicontainer` (không tham số, trên TTY) mở **menu toàn màn hình** kiểu
  menuconfig — mũi tên/hjkl/`1-9`/Enter/`q`, dải phím ở đáy, gồm Container (ps/logs/stop/restart/rm/exec),
  Image (list/pull/rmi/đặt mặc định), Cấu hình mặc định, Kiểm tra hệ thống, OTA, Compose, Trợ giúp.
  Không `ncurses`, không Python — ANSI + termios trong cùng binary; không TTY thì không mở menu.
- `minicontainer setup [--yes]`: một lệnh cho lần đầu — `check` trước, ghi `/etc/minicontainer/ui.conf`,
  pull image nền nếu kho rỗng, in 3 lệnh tiếp theo. Cấu hình (image/name/ram/cpu/net/ports/volume/detach)
  được lưu lại và đọc ở menu; `MC_UI_CONF` để đổi đường dẫn.
- `minicontainer help` nhóm theo Bắt đầu/Container/Image/Vận hành; thêm `help menu`.
- `build/smoke-ui.sh` (10 check, test menu qua pty `script`) chạy trong CI cùng `smoke-sdk.sh`/`smoke-docker.sh`.
- **Toàn bộ output của binary, `test.sh` (186 case), `smoke-*.sh`, `soak.sh` và `demo.sh` chuyển sang
  tiếng Anh** (trước đây là tiếng Việt không dấu) — log, help, menu, thông báo lỗi, tên case test.
  `help run` giờ mở đầu bằng `Examples:` (test P0 đã cập nhật theo).
- `demo-cross-ship/demo.sh`: một cửa vào cho 4 demo + kiểm tra điều kiện, chọn bằng mũi tên.
- `minicontainer wizard`: menu 7 bước (image, tên, RAM, CPU, mạng, volume, lệnh) với giá trị
  mặc định; tự pull image còn thiếu, in lệnh `run` tương đương và chạy ngay nếu xác nhận.
  Gõ `minicontainer` trên TTY cũng mở wizard.
- `minicontainer help [command]`, `help run`, `help wizard`, `help docker`; `run --help` in ví dụ
  ngắn thay vì toàn bộ usage.
- `--device=SRC[:DST[:rwm]]` cho char/block device: kiểm tra SRC đúng loại, tạo target là file,
  và map container gid 0 sang host gid của device để node `0660 root:input` dùng được mà không
  `chmod` host. Nhiều device khác host gid bị từ chối thay vì map sai.
- `minicontainer docker run` — facade dịch flag Docker rồi `exec` chính binary với `run`:
  `--name --device -e/--env -v/--volume --mount -w/--workdir -u/--user -p/--publish
  --network=host|none|bridge --rm --init --read-only --restart --entrypoint --memory/-m --cpus
  --hostname -d/--detach --dry-run`. Flag lạ fail loudly; không khởi động Docker daemon.
  `-i`/`-t`/`-it`/`-dit` là no-op (stdio kế thừa, không cấp TTY).
- `build/test-compat.sh` (root + `/dev` thật: `--device`, bind file, `:ro`, gid, facade) và
  `build/smoke-docker.sh` (23 check dịch flag, không cần root/image) — cả hai có trong asset
  release; `smoke-docker.sh` chạy trên mọi push/PR.

### Changed (menu → TUI toàn màn hình, 2026-12-06)

- **Menu thành TUI toàn màn hình** (không ncurses): header có version + số container/image, khung
  kẻ full chiều rộng, body lấp đầy màn hình, dòng gợi ý + dòng phím ở 2 dòng cuối. Footer ngắn:
  `up/down - select    enter - choose    esc - quit`; form có
  `up/down - field   left/right - change   enter - edit   esc - back`. Esc = lùi/thoát, Ctrl-C thoát,
  `q` vẫn dùng được (không quảng cáo), `1-9` nhảy trực tiếp, `j/k/h/l` như phím mũi tên.
- **Cấu trúc lại menu theo việc người dùng làm**: 1 Containers (quản lý kho: list, logs, stats,
  inspect, start, stop, restart, rm, exec, cp, xoá container đã dừng, gc), 2 Create a container
  (form: image/name/ram/cpu/network/ports/volume/command/detach, `left/right` chỉnh, `Create` chạy),
  3 Run (settings đã lưu), 4 Images (pull/rmi/đặt mặc định/save/load/build), 5 Settings (cùng form,
  chỉ lưu default), 6 Doctor (7 bài kiểm tra có tên + "Run all"), 7 Ship (export theo kiến trúc,
  import bundle, save/load tar, sha256, hướng dẫn scp), 8 Update minicontainer (hỏi GitHub release
  mới nhất, **không đụng container/image**), 9 Help (Keys/layout, từng entry, CLI commands, docs).
- Bỏ khỏi menu: **Compose** và **Update/OTA A/B**. Mô tả từng mục chuyển vào Help, không chiếm chỗ
  trên màn hình chính. Mục 1 (Containers) khi chưa có container **không mở menu hành động** nữa mà
  hiện màn hình rỗng với 4 lối đi an toàn; chọn một container giờ mở **màn cấu hình read-only**
  (name/state/pid/image/network/ip/ram/cpu/pids/restart/hostname) rồi mới tới `Actions`, và danh sách
  hành động **co theo trạng thái** (chỉ Start khi STOPPED; Stats/Stop/Restart/exec/cp khi RUNNING).
- Gate CI **327.680 B (320 KiB) → 344.064 B (336 KiB)** cho TUI; aarch64 musl hiện **329.584 B**,
  0 warning, vẫn thấp hơn ~2× glibc static.

- **Image catalog (menu → Images → Browse the catalog)**: `catalog/apps.json` (12 app sẵn dùng),
  màn duyệt có tên/image/dung lượng/mô tả, đánh dấu `(installed)`, `Pull` rồi cấu hình container
  ngay; cache `/var/lib/minicontainer/catalog.json` nên lần sau chạy offline; `MC_CATALOG_URL` /
  `MC_CATALOG_FILE` để đổi nguồn (dùng cho test, không cần mạng). Màn Images giờ có 4 lối:
  catalog, pull theo ref, quản lý kho (default/save/remove), build từ Dockerfile; kho rỗng thì
  hiện trang hướng dẫn thay vì danh sách trống.

- **Ship viết lại theo đúng nghĩa "một file"**: 4 lối — Pack một image thành **một** file
  `.tar.gz`, Pack cho kiến trúc CPU khác, Unpack file về máy này, và trang "trong file có gì".
  Bỏ hẳn các mục save/load tar, `sha256sum`, hướng dẫn scp — người dùng tự chuyển file. Sau khi pack
  hiện ngay file/thời lượng/sha256 + câu "đưa file này cho máy kia rồi Ship -> Unpack". File tự chứa
  `manifest.json` + `image.tar`, không upload, không dùng mạng.

### Removed

- **`minicontainer update ...` (A/B rootfs slots, health gate, rollback, `diff`/`patch`)**: bỏ hẳn
  (không chỉ ẩn trong menu). Thiết bị chạy một image; thứ đáng cập nhật là binary ~330 KB, việc đó do
  `install.sh` và mục **Update** trong menu làm. Xoá `src/update.c` (596 dòng) + 11 case `P4.*` trong
  `test.sh`; `verify_signature` (minisign Ed25519) chuyển sang `src/verify.c` để `pull --sig` /
  `import --verify` vẫn kiểm chữ ký.
- **`minicontainer compose`** (YAML subset, tối đa 16 service): bỏ hẳn cùng `src/compose.c` + 3 case
  `P4.5`. Nhiều service = nhiều `run -d` trên cùng bridge (mỗi container có tên trong `/etc/hosts`);
  `docker compose` vẫn dùng được nếu máy đã có Docker. `recipes/gateway` và task 06 của
  `TEST_10_SUBAGENT` viết lại theo cách này.
- Gọi hai lệnh đã bỏ giờ trả lỗi rõ ràng kèm 3 lối thay thế, không rơi vào `run` rồi báo `--rootfs`.

### Added

- **`minicontainer gc --all`**: dọn cả `build-cache` (bản sao build context, trên box thật đã lên tới
  **604 MB**) chứ không chỉ state dir/cgroup chết; in số entry và số MB giải phóng.
  `gc --all --dry-run` xem trước. Đo trên box: 839 MB → 66 MB store, ổ 4.6 GB → 3.6 GB.

### Fixed

- **`run -m 32M` / `--memory=32M`** (Docker spelling) bị từ chối `unrecognized option: m`, dù
  `-m` đã có trong bản facade. `run` giờ nhận `-m`, `--memory` như alias của `--ram` (tìm ra khi
  chạy lại TEST_10 với binary mới).
- **`stop a b c` / `rm -f a b c` / `start a b c` / `restart a b c`** chỉ xử lý id đầu tiên, các id
  sau bị bỏ qua im lặng → container thứ hai còn chạy (`test.sh` không bắt được vì chỉ dùng 1 id).
  Giờ nhận nhiều id như Docker, trả mã lỗi nếu bất kỳ id nào hỏng.
- `test.sh`: default `MC` là đường dẫn tuyệt đối `/usr/local/bin/minicontainer` (trước đó
  `minicontainer` trần nên chạy từ `/root` báo `THIEU: minicontainer`), thông báo `THIEU` → `MISSING`,
  dòng tổng kết `KET QUA` → `RESULT`. `test-compat.sh` và `soak.sh` cũng dùng default tuyệt đối.

- `-v HOST_FILE:CTR_FILE` tạo target là **file** thay vì thư mục (trước đây `Not a directory`).
- Bind `:ro` được enforce thật: thử legacy remount trước, fallback
  `mount_setattr(MOUNT_ATTR_RDONLY)` khi userns từ chối; cả hai fail thì runtime fail loudly
  thay vì để writable.
- `docker run --cpus=0.001` không còn dịch thành `--cpu 0` (giá trị `run` từ chối); dưới 1%
  giờ báo lỗi rõ ràng, `--cpus=0.5` → `--cpu 50`.
- `docker run -it` / `-dit` được chấp nhận như no-op (stdio được kế thừa, không cấp TTY) thay vì
  bị coi là flag lạ.
- `--device` in cùng một thông báo `--device source '<path>' is not a char/block device` ở cả
  lúc parse CLI và lúc chuẩn bị rootfs (đường `start` replay).
- **Build cache không còn tráo file giữa hai image** (phát hiện bởi `TEST_10_SUBAGENT` task 03):
  cache `RUN` trước đây chỉ khoá theo chuỗi lệnh, nên hai Dockerfile `COPY` file khác nhau mà `RUN`
  giống nhau thì lớp cache của image trước được replay đè lên file vừa copy (image `t03db:1` chứa
  `app.py` của task 02). Nay khoá cache gộp **dấu vân tay nội dung context** (`ctx_fingerprint()`);
  cache cũ phải xoá một lần: `rm -rf /var/lib/minicontainer/build-cache`.
- **Builder không ghi đè `/etc/resolv.conf` của image nữa** (task 09): trước đây file DNS của host
  được `cp` vào rootfs cho bước `RUN` và ở lại trong image; nay chỉ **bind-mount trong thời gian
  `RUN`**, image giữ đúng file Dockerfile đã `COPY`.
- **`-p/--publish` không còn im lặng vô tác dụng với `--net=host`** (task 01/02): DNAT trỏ tới địa
  chỉ chỉ tồn tại trong netns bridge. Nay là lỗi rõ ràng, nói thiếu `--net=bridge`.
- **`pull --platform=linux/aarch64`** được chấp nhận như `linux/arm64` (chuẩn hoá
  `aarch64|arm64|arm64/v8`, `x86_64|amd64`, `armv7l|arm`, `i386|386`) — trước đây chỉ nhận tên OCI.
- **`/etc/hosts` của container bridge có entry cho chính nó** (task 09): `socket.getfqdn()` của
  Python (gọi trong `HTTPServer.server_bind`) trước đây phải hỏi DNS 2 lần × 5 s vì không có entry,
  service Python mất ~13–20 s mới listen; nay hosts mở đầu bằng IP + tên + hostname của container.
- **`minicontainer save` không còn hỏng với image do `build` tạo** (phát hiện bởi
  `build/test-claims.sh` C1): `build` chưa từng ghi `config.json` mà `save` lại băm file đó nên mọi
  image build tại chỗ đều `save` lỗi. Nay `build` ghi config OCI-style
  (`architecture/os/config.Env/config.Cmd`) — nhờ vậy `save → load → run` giữ được CMD — và `img_save`
  tự tạo bản tối thiểu cho image cũ.
- `check` in `MISSING` thay cho `THIEU` khi thiếu điều kiện bắt buộc (nốt chuỗi tiếng Việt cuối cùng
  trong output).
- Còn 9 chuỗi tiếng Việt sót trong `menu.c`, `multiarch.c`, `preflight.c`, `registry.c`,
  `systemd.c`, `wizard.c` và toàn bộ narration của `demo-cross-ship/demo-cross-ship.sh`,
  `build/release.sh`, `smoke-sdk.sh`, `soak.sh`, `bench.sh`, `test.sh` — đã chuyển hết sang tiếng Anh.

### Changed

- `minicontainer run` không tham số in hướng dẫn `run` thay vì rơi vào lỗi rootfs.
- Makefile dùng `-flto=auto`; binary aarch64 musl **317.216 B**. Gate CI: 300.000 B (decimal) →
  **307.200 B (300 KiB)** → **327.680 B (320 KiB)** ở v2.2.0, rồi **344.064 B (336 KiB)** khi menu
  thành TUI toàn màn hình;
  vẫn thấp hơn ~2× so với bản glibc static (~620 KB+).
- `test.sh` **204 case**, `test-compat.sh` **14 case**; đo thật trên S905W (2026-12-06): **203/0/1** và
  **14/0/0**, `run /bin/true` **58–68 ms** so với **1770 ms** của `docker run` trên cùng board, không để
  rác, và matrix chạy được khi Docker + 2 container của nó đang bật.
- `bind_target_in_root`/`bind_target_in_child` gộp thành một helper; `mount_setattr` dùng
  `struct mount_attr` của kernel header khi có, với guard arch cho syscall number.

### Known limits

- `--device` chỉ map một host gid và không có device-cgroup allowlist; device `0600 root:root`
  vẫn `EACCES` vì uid container là host 65534.
- `compose` bỏ qua key lạ (`devices:` chưa hỗ trợ); facade không phải Docker engine.

## 2.1.0 — 2026-12-05

One image can be normalized to another CPU architecture at `export` time, without qemu and
without building the other architecture on the small box.

### Added

- `minicontainer export [--arch=ARCH] [--base=REF]` normalizes an app image onto the target
  architecture's base: it copies the target base rootfs, applies only the app delta, deletes
  removed paths, and writes a bundle with native + target variants and `multiarch.json`.
- Build provenance: `FROM` records `base=<ref>` in `images/<name>/meta`, and the build saves a
  compact `images/<name>/delta` (`A`/`M`/`D` paths) instead of snapshotting the whole base rootfs.
- A mandatory ELF guard reads the 20-byte ELF header (`e_machine` at offset 18) before export and
  refuses to ship a native binary to a different architecture with a precise file/arch error.
- Hand-loaded images with no `delta` use an exact local diff when the source base is present, or a
  best-effort target-base diff; `--base=REF` is the explicit fallback for images with no provenance.
- `demo-cross-ship/demo-v3` builds the same OCI image natively on the box and on the laptop, ships
  one multi-arch bundle, and verifies six HAL cases (four forced backend cases plus two auto).

### Fixed

- Detached watchdog and persisted state no longer report a zombie PID as `RUNNING`; `ps` checks
  `pid_running()` before the cgroup, and `rm` accepts torn-down zombie state.

### Changed

- Test matrix is **195 cases**; final measurements are in `progress/VERIFICATION_LOG.md`.
- The aarch64 musl binary is **292,400 bytes** after the new code and size flags; still under the
  300 KB CI gate.

## 2.0.0 — 2026-11-16

The v2.0 scope from `docs/PLAN_FINAL.md`: run Docker/OCI images unchanged on the box, still one static
binary under the 300 KB CI ceiling.

### Added

- **P0** OCI runtime-spec subset: `--env`, `-w`, `--user`, multiple `mounts[]`, `oci-run`, arch
  guard, json-file log driver with rotation, `gc`, minisign package verification.
- **P1** Image store: Docker-save `load`, `images`, `rmi`, `save`, whiteouts, `build` from a
  Dockerfile subset with cache, `export`/`import` one-file signed bundles.
- **P2** Registry client (distribution-spec): anonymous token flow, manifest lists, `--platform`,
  resumable blob download, `pull --offline` from an OCI layout.
- **P3** CLI parity: `inspect`, `start`, `restart`, `cp`, `--rm`, `--init`, `--restart`,
  `-v` bind mounts, `--ulimit`, `memory.high`/`cpu.weight`, low ports in a private netns, UDP
  publish, bridge `/etc/hosts` peer names, OCI seccomp JSON → BPF, `--emulate` (qemu, slow).
- **P4** Operations: health-gated A/B rootfs updates with atomic symlink flip and rollback,
  signed packages, zstd `--patch-from` delta, `/dev/watchdog` feeder, Prometheus textfile
  metrics, best-effort journald events, YAML-subset compose for up to 16 services.
- **P6** Adoption: `install.sh` for four architectures with SHA256 verification, English README,
  `COMPAT.md`, five recipes, issue/PR templates, security policy, CI matrix and local-test job.
- `version --json` for machine-readable bug reports.

### Changed

- Build defaults to `-Os -ffunction-sections -fdata-sections -Wl,--gc-sections`; the aarch64 musl
  binary is **277,400 bytes** with the CI toolchain (284,208 with the local Buildroot one);
  armv7l 260,092, riscv64 248,696, x86_64 253,136 — all under the 300 KB red line.
- Test matrix is **185 cases**: **184 PASS / 0 FAIL / 1 SKIP** on the S905W box (aarch64) and
  178 PASS / 0 FAIL / 7 SKIP in the Ubuntu 24.04 CI container; see the verification log.
- `install.sh` verified on all four architectures (right asset, SHA256 checked, binary runs).
- `minicontainer images` reports allocated size deduplicated by inode, so hardlink farms such as
  `busybox:latest` show 4.4 MB instead of 412 MB.
- `update apply` health checks now work from an A/B slot: the staging directory is world-traversable
  (mkdtemp's 0700 blocked the mapped container uid) and `/dev` is created host-side like `/proc`.
- New `build/sign-package.py` signs packages/bundles in the minisign armor the runtime verifies
  (pure Ed25519, `Ed`; the prehashed `ED` mode is documented as unsupported).
- `install.sh` refuses to replace the binary while containers are running unless `--force`.

### Fixed — found by running the five recipes (gate P6.4, 10/10 on two machines)

- `compose up` **segfaulted** on any service with `ports`/`environment`/`volumes`: the 2-D char
  arrays were cast to `char **`, so `pub_parse()` walked garbage pointers. Real pointer vectors now.
- Dockerfile `COPY dir/ /dst/` nested the directory (`dst/dir/`) instead of copying its contents;
  `build.c` now uses `cp -a <src>/.` for directory sources.
- `-p HOST:CONTAINER` was unreachable from the host itself: it now also DNATs in `OUTPUT`, masquerades
  the `127/8` source onto the bridge, and sets `route_localnet` on `mcbr0` only.
- Recipes: nginx needs `user root;` + `master_process off;` and mosquitto `user root` (single-uid
  user namespace refuses `initgroups`); the Python recipe no longer blocks on `getfqdn()` for ~5 s
  before `listen` when the image has no `/etc/resolv.conf`.

### Known limitations

- Hardware-only gates verified on S905W (2026-11-17): real `/dev/watchdog` reset (magic close +
  kill -9 feeder → board reset ~2 s), five clean reboots with no leftover cgroup/mcbr0/veth/rule/state,
  journald events visible. Still unverified: p50 latency, 6-image corpus, `nginx` + `redis` name
  resolution, 24 h soak.
- Stranger install test (2026-11-17): one-command install in a clean Ubuntu 24.04 container in 22 s,
  alpine `cat /etc/alpine-release` → 3.19.9, busybox httpd over the bridge → curl 200, total 174 s.
  Stock `nginx:alpine` does not run out-of-the-box (initgroups EPERM + non-writable rootfs); use
  `recipes/nginx`.
- Compose over `network: bridge` with a published port is covered by the gateway recipe on both
  machines; compose with `volumes`/`environment` lists still has no dedicated test case.
- A signed update package's success path is not covered by a fixture (unsigned/invalid packages
  are rejected; the shared minisign verifier is tested through `pull`/`import`).
- aarch64, armv7l and riscv64 binaries are cross-built; only x86_64 executes in CI.

## 1.5.4 — 2026-10-30

- 84-case hardware matrix green; signal handler made async-signal-safe; `sdk init/pack`, CI smoke
  job, four Buildroot profiles and release tarballs. Final v1 release.

## 1.0.0 — 2026-10-29

- First working runtime: namespaces, cgroup v2 limits, bridge, seccomp strict filter, logs,
  `ps`/`stats`/`stop`/`rm`, Buildroot rootfs profiles.
