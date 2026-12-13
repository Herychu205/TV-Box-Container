# AGENTS.md — Bàn giao dự án minicontainer

> Đọc file này trước khi làm bất cứ gì. Đây là dự án container runtime zero-daemon bằng C cho
> TV Box Amlogic S905W (aarch64, 1.8 GB RAM, Ubuntu 26.04, kernel `6.18.38-meson64`).
> Trạng thái: **v2.1.0 đã tag + release** (2026-12-05). Working tree đang có **v2.2.0 chưa commit, chưa tag**:
> `--device`, bind file, `:ro` qua `mount_setattr`, `docker run` facade.
> **Đã đo trên box S905W với v2.2.0 (2026-12-06):** `test.sh` **203 PASS / 0 FAIL / 1 SKIP / 204**
> (SKIP `P3.8` foreign rootfs), `test-compat.sh` **14/0/0**, `run /bin/true` **58–68 ms**
> (`docker run` cùng board: 1770 ms), chạy được khi Docker + 2 container của nó đang bật, không để rác.
> Soak 24 h `ITER=117000` đang chạy, log `/root/soak-220.log`, dòng live ở `progress/SOAK_LIVE.md`.
> `smoke-docker.sh` 23 check + `smoke-sdk.sh` 11 check không cần root, chạy trên CI.
> Binary musl aarch64 **329.584 B**, sha256 `d843dc53…` (TUI toàn màn hình, đã bỏ compose/update), gate CI **344.064 B (336 KiB)**; x86_64 glibc harness
> 1.217.984 B · `/dev/watchdog` reset thật đã kiểm · journald thật · 4 arch build dưới gate
> · ship container 2 chiều laptop↔box · demo ML hai chiều · CI GitHub xanh, hardware-test chạy trên box khi tag release (hoặc `workflow_dispatch`);
> việc còn lại: soak xong + Ctrl-C 20 lần + tag/release v2.2.0.

## 0. Bản tối giản (branch `toi-gian`, 2026-12-12) — đọc trước mục 5

Theo yêu cầu "giữ lại càng ít càng key càng tốt", các lệnh sau **đã bị xoá khỏi binary**: `docker`
(facade), `sdk`, `init`, `oci-run`, `service`, `metrics` (+ journald event), `watchdog` (lệnh
`/dev/watchdog`; watchdog `--disk`/`--health-cmd` của `run` vẫn giữ), `export`/`import`, `load`/`save`,
kiểm chữ ký (`pull --sig`, `import --verify`), `--seccomp=strict` (5 file `seccomp_strict_*.c` +
`generate_seccomp.py`), catalog trong menu. Gõ các lệnh đó sẽ in `not part of this build`.
Thư mục/script đã xoá: `catalog/`, `recipes/`, `demo-cross-ship/`, `TEST_10_SUBAGENT/`, `profiles/`,
`build/tests/fixtures/`, `smoke-sdk.sh`, `smoke-docker.sh`, `test-claims.sh`, `ci-enter-repro.sh`.
**Giữ nguyên:** menu + wizard (P0 `help`/`wizard --help`), run/ps/stats/logs/stop/rm/start/shell/exec/cp/
inspect/gc, pull (registry, `--offline=DIR`, profile), images/rmi, build, ship (+ shipwheel), check.
Test: `test.sh` còn 146 case `t` (load → `pull --offline=DIR`), `test-compat.sh` bỏ khối facade,
`smoke-ui.sh` **28/0/0**. **Chưa chạy lại trên box** sau khi tối giản. Các mục bên dưới là lịch sử
trước khi tối giản: chỗ nào nhắc lệnh đã xoá thì bỏ qua.

## 1. Thứ tự đọc (khoảng 25 phút)

1. `README.md` — một trang tổng quan.
2. `docs/PLAN.md` — vì sao làm, khảo sát phần cứng, 4 giai đoạn (POC → hardening → đánh giá → release),
   lịch sử phiên bản, §9 việc còn lại.
3. `docs/FINAL.md` — kiến trúc đầu-cuối: 14 module, luồng syscall của `run`, bẫy kernel (§7), bằng chứng (§8).
4. `GUIDE.md` — build/deploy/dùng từng lệnh CLI, profile, test, troubleshooting.
5. `docs/TASK.md` — phân chia 4 track, Definition of Done, handoff.
6. `progress/` — chỉ mở khi cần truy nguyên: `PHASE1..16.md`, `VERIFICATION_LOG.md`, `CHANGELOG.md`,
   `PLAN-2/3/4.md` (kế hoạch cũ đã đóng).

Đừng đọc hết `progress/` trước; nó là kho lịch sử, không phải trạng thái hiện tại.

## 2. Cây làm việc

```
build/src/*.c        34 module (main, cli, common, ns, namespace_setup, run, exec,
                     bridge, cgroup_v2, disk, seccomp, oci, state, systemd, pull, sdk,
                     log, preflight, update, img, layer, json, build, ship, delta, multiarch, wizard,
                     docker, menu) — ~12.200 dòng
                     (+ 5 file seccomp_strict_*.c sinh tự động, 638 dòng mỗi file)
build/Makefile       make / make tools / make deploy BOX=… SSHPASS_FILE=… / make clean
build/test.sh        204 case, phải xanh trước mọi PR (cần box + root)
build/local-test.sh  chạy test.sh trên host Linux thường (cần root + /bin/busybox)
build/test-compat.sh 14 case --device/bind file/:ro/gid/facade (cần root + /dev thật)
build/smoke-ui.sh    10 check help/menu/setup (menu test qua pty `script`), không cần root
build/soak.sh        ITER=… (24 h ≈ ITER=117000), kiểm rò cgroup/mount/state
build/bench.sh       độ trễ + so sánh Docker
build/release.sh     tarball + SHA256SUMS, version đọc từ src/main.c
.github/workflows/   CI 4 arch musl + smoke-ui (push/PR) + local-test + release theo tag
progress/            lịch sử + bằng chứng
```

Entry point code: `build/src/main.c` (dispatch) → `run.c` (supervisor) → `ns.c` (thân container).
Phụ thuộc hai chiều duy nhất là qua `common.h`.

## 3. Quy ước bắt buộc (không vi phạm)

- **Không hard-code IP hay mật khẩu** trong code, script, tài liệu hay commit. Dùng biến môi trường
  `BOX=`, `SSHPASS_FILE=`, `MC_PULL_URL=`. Trong tài liệu dùng placeholder `<IP_BOX>`.
- **Không force-push**, không sửa git config, không `git add -A` (stage theo tên file).
- Không commit binary, rootfs đã build, `build/buildroot/`, log (`.gitignore` đã có).
- Không xoá `build/buildroot/output/host/bin` — đó là toolchain musl mà `build/Makefile` dùng mặc định.
- Thao tác cần xác nhận trước: tag/release (shared state). Self-hosted runner và LICENSE đã xong.

## 4. Vòng kiểm chứng (làm y như cũ, đừng đoán)

```bash
cd build && make clean && make && make tools          # phải 0 warning
bash smoke-ui.sh                                  # không cần root/box/image

# deploy (cần BOX và SSHPASS_FILE trong env, không ghi ra repo)
make deploy BOX=<IP_BOX> SSHPASS_FILE=<file>
scp bomb breakout root@<IP_BOX>:/opt/rootfs/          # test.sh cần $BR/bomb, $BR/breakout
scp test.sh soak.sh test-compat.sh root@<IP_BOX>:/root/

ssh root@<IP_BOX> 'cd /root && MC=/usr/local/bin/minicontainer bash test.sh'   # 204 case, kỳ vọng 203/0/1
ssh root@<IP_BOX> 'cd /root && MC=/usr/local/bin/minicontainer ROOTFS=/opt/rootfs \
  IMAGE=alpine-3.19 sh test-compat.sh'                                        # 14 case, kỳ vọng 14/0/0
```

- Không có quyền truy cập box? Vẫn build được và chạy `test.sh` một phần bằng QEMU cho các lệnh
  `--version`/`ps`/validate, nhưng **không** được tuyên bố container chạy được: namespace + cgroup
  cần root thật.
- Sau reboot, SSH có thể im ~5 phút (Tailscale double-NAT). Chờ, đừng rút điện.
- Mọi số liệu mới phải ghi vào `progress/VERIFICATION_LOG.md` (hoặc bổ sung file mới trong `progress/`),
  không bịa số.

## 5. Sự thật kỹ thuật dễ sai (đọc kỹ)

- Kernel box chỉ có **cgroup v2**: `memory.max`, `cpu.max` (`"$QUOTA $PERIOD"`), `pids.max`,
  `io.max`, `cgroup.procs`, `cgroup.kill`. Không có API v1.
- Root switch dùng **`chroot`**, không phải `pivot_root`. `pivot_root` đã thử và bị `EPERM` dưới
  userns trên kernel này (FINAL.md §6.2). Đừng "sửa" sang pivot_root mà không test lại.
- Thứ tự setup trong `ns.c` là bắt buộc: `setgid/setuid(0)` → `MS_REC|MS_PRIVATE /` → bind ro (nếu
  `--read-only`) → `chroot/chdir` → `mount /proc` → `/dev` → cấu hình netns → remount ro → seccomp → exec.
  Seccomp **phải** đặt ngay trước `execvp`, nếu không nó chặn chính `mount` của setup.
- `--net=isolated|bridge`: `lo` phải được UP (`netns_lo_up()`), nếu không mọi bind 127.0.0.1 fail.
- `--read-only`: bỏ qua path là symlink (`/var/log -> ../tmp`); rootfs trên tmpfs → remount ro `EPERM`
  → phải fail loudly.
- Port < 1024 không bind được trong container (mapped root không có `CAP_NET_BIND_SERVICE`).
- CI dùng image Docker Hub `muslcc/x86_64:<target>` (musl.cc chặn IP runner GitHub); image không có
  `make` → gọi `gcc -static -O2 -Wall` trực tiếp; gate fail nếu binary > **344.064 B (336 KiB)**
  (mốc này chỉ để bắt nhầm glibc static 620 KB+; musl hiện 329.584 B sau khi thêm TUI toàn màn hình). Đừng
  đổi về 300.000 B (decimal) rồi để CI đỏ, và đừng cắt code chỉ để dưới gate khi chưa bàn.
- UX CLI nằm trong CÙNG binary, không `ncurses`, không Python: `menu.c` dùng ANSI escape +
  termios. Quy ước: không TTY thì **không** mở menu (in usage + exit 1) để CI/pipe không treo;
  mọi thao tác trong menu phải in ra lệnh CLI tương đương; cấu hình lưu ở `/etc/minicontainer/ui.conf`
  (`MC_UI_CONF` để test). `test.sh` P0 dựa vào `help` bắt đầu bằng `Usage:` và `wizard --help`
  chứa `preset` — đừng đổi hai chuỗi đó.
- Bind `-v HOST:CTR` tạo **target theo loại nguồn** (`bind_target_make`: directory → directory,
  file/device → regular file). Trước đây luôn `mkdir_p` nên `-v file:/path` fail `Not a directory`.
- `:ro` không dùng được bằng `MS_REMOUNT|MS_BIND|MS_RDONLY` khi bind target thuộc host root trên
  ext4 (userns trả `EPERM`). Runtime thử legacy trước rồi fallback
  `mount_setattr(MOUNT_ATTR_RDONLY)` (syscall 442 = asm-generic; header musl hiện đã có
  `SYS_mount_setattr`). Cả hai fail → fail loudly, không được để writable.
- `--device` map **container gid 0 → host gid của device** (gid_map một dòng). Hệ quả là toàn bộ
  container mang host group đó: file tạo trong bind mount có gid ấy, và container có quyền DAC của
  group ấy. Đây là trade-off đã chấp nhận để node `0660 root:input` dùng được; nhiều device khác
  gid phải fail loudly.
- Device `0600 root:root` (vd `/dev/watchdog`) **vẫn `EACCES`** qua `--device` vì uid container là
  host 65534 và group bit = 0. Đừng "sửa" bằng cách mở uid_map; dùng node 0660 hoặc chgrp host.
- `docker run` chỉ là lớp dịch flag rồi `exec` chính binary với `run`: `-i/-t/-it/-dit` là no-op
  (stdio kế thừa, không cấp TTY), `--cpus` chỉ nhận `[0.01,1]` → `--cpu` phần trăm nguyên,
  flag lạ fail loudly. Không có Docker daemon, không chạy Docker lồng.
- **Không còn `compose` và `update`** (bỏ ở 2.2.0): đừng viết tài liệu/test mới dùng hai lệnh này;
  nhiều service = nhiều `run -d` trên cùng bridge (tên tự có trong `/etc/hosts`). `src/verify.c`
  giữ `verify_signature` cho `pull --sig` / `import --verify`.
- `SYS_mount_setattr` hardcode 442 chỉ đúng với asm-generic (aarch64/arm/x86_64/i386/riscv64); code
  có `#error` cho mips/ppc/s390/alpha/sparc.
- Asset release tải về **mất bit `+x`** → phải `chmod +x`.
- Signal handler của `run.c` chỉ được làm 2 việc async-signal-safe: ghi `sig_atomic_t` và `kill(child)`.
  Không `fopen`/`rmdir`/`usleep`/`cgroup_cleanup` trong handler (deadlock nếu signal đến giữa
  `malloc`/stdio); dọn dẹp làm sau `waitpid` trong luồng bình thường.
- `sdk pack` kiểm tra symlink **lexically** (không `realpath`): target tuyệt đối luôn hợp lệ, target
  tương đối chỉ bị từ chối khi đi lên quá gốc rootfs. Đừng đổi sang "chặn mọi `..`" — sẽ chặn cả
  `usr/bin/x -> ../../bin/y` của Buildroot/Alpine.
- Guard arch phải resolve `/bin/sh` **trong rootfs** (`rootfs_elf_arch()` trong `run.c`): image
  Alpine có `/bin/sh -> /bin/busybox` tuyệt đối; đọc thẳng `<rootfs>/bin/sh` từ host sẽ đọc nhầm
  binary host và bỏ qua guard. Test P0 đã có nhánh symlink tuyệt đối.
- `-p HOST:CONTAINER` cần **3 thứ**, thiếu một là host tự `curl 127.0.0.1:HOST` timeout:
  DNAT ở `PREROUTING` (client ngoài), DNAT ở `OUTPUT` (client là chính host), và
  `net.ipv4.conf.mcbr0.route_localnet=1` (chỉ trên `mcbr0`, không đụng `all`) + MASQUERADE cho
  source `127/8` sang bridge. Đo được: `route_localnet=0` → `curl=000`, bật trên mcbr0 → `200`.
- User namespace 1-uid: `setgroups` bị `deny` nên mọi `initgroups()`/`setgid()` để "drop privileges"
  đều `EPERM`. Image đa tiến trình phải chạy trên mapped root (nginx: `user root;` +
  `master_process off;`; mosquitto: `user root`). Chown sang uid khác cũng `EINVAL`. Vì chỉ map
  đúng 1 uid (`0 -> 65534`), `--user <uid khác 0>` **không dùng được** (trả lỗi rõ ràng); đừng
  "sửa" bằng cách nới `uid_map` khi chưa có subuid delegation.
- Vài image không có thư mục `/proc` (vd `busybox:latest`) → mountpoint `/proc` **phải** được tạo ở
  phía host (`namespace_prepare_filesystem`) trước khi vào userns; trong userns thì `mkdir` trên
  rootfs thuộc host-root trả `EACCES`.
- Image thiếu `/etc/resolv.conf` làm `socket.getfqdn()` của Python chặn ~5 s trước khi `listen`
  (`HTTPServer.server_bind`), dễ bị đọc nhầm là "container không chạy".

## 5a-bis. v2.3.1 / v2.3.0 (2026-12-07)
- **v2.3.1** sửa "Enter it không vào": probe `/bin/sh` sai và thông báo "no longer running" sai
  (`setns` làm mất đường dẫn host) — tìm bằng `build/ci-enter-repro.sh` chạy pty trên box, chỉ bật khi
  `workflow_dispatch`. `Enter it` giờ `exec` thẳng `shell <id>`: ra bằng `exit` là về prompt của bạn,
  container vẫn chạy, gõ `minicontainer` mở lại menu.


- `shell <id>` / `exec <id>` vào trong container, prompt `mc(<id>)`, ra ngoài vẫn chạy; menu có
  **Enter it**; Create xong hỏi vào luôn. `test.sh` nhóm P4.8.
- Box chạy 2.3.0 do job `hardware-test` cài từ artifact của chính commit đó (job giờ `needs: build`);
  laptop cài từ asset release. `test.sh` trên box: **198/0/1**.

## 5a-ter. v2.3.2 (2026-12-09)

- **Ship giờ mang container, không mang image**: `ship --container ID -o FILE.tar.gz` đóng gói
  `manifest.json` (kind/name/arch/sha256) + `container.tar` (config, argv, rootfs/). `ship --unpack`
  cài thành container STOPPED (tên mới nếu trùng), rootfs riêng ở
  `<img_base>/containers/<name>/rootfs`; `ship --inspect` đọc manifest. Cùng kiến trúc CPU; khác arch
  bị từ chối. `rm`/`gc` xoá luôn bản rootfs riêng đó (`drop_shipped_rootfs` trong `state.c`), không
  đụng rootfs image dùng chung. Menu Ship chỉ còn 3 dòng: pack container / unpack / what is inside.
- **Update kiểm được offline**: `MC_RELEASES_URL` (mặc định API GitHub; nhận `file://`) và màn hình
  in `asked  curl -fsSL <url>` cạnh kết quả so phiên bản.
- **Help hết đơ**: `ui_text_page` có phân trang thật (`lines X-Y of N`, space/enter xuống, `b` lên,
  Esc về); trang ngắn không còn nhảy xuống dòng cuối khi bấm Enter. Doctor in đúng `$ <lệnh>` và
  output trước khi `ui_pause` (mọi đường pause đã đảo thứ tự trước `ui_begin`).
- `smoke-ui.sh` **26/0/0** (thêm: Ship pack thật qua pty + tar kiểm rootfs, Update với feed file://,
  Help phân trang). Trên box: ship → unpack → start → `exec cat /tmp/marker` trả `marker-42`;
  arch lạ và sha sửa đều bị từ chối (rc=1); `rm` container unpacked không để lại thư mục.
- Binary aarch64 dựng đúng image CI (`muslcc/x86_64:aarch64-linux-musl`, flags trong `build.yml`)
  **337.864 B**, sha256 `160a4146…` — dưới gate 344.064 B **6.200 B**. Bản buildroot local cùng flags
  là 366.472 B (toolchain khác), đừng lấy số đó để kết luận gate.

## 5a. v2.2.0 đã release (2026-12-07)

- `main` có 6 commit mới, tag **v2.2.0**, release 8 asset (4 binary musl + 5 script + SHA256SUMS);
  CI 4 arch xanh (riscv64 cần `-no-pie` — muslcc riscv64 mặc định PIE, xem `build.yml`).
- Máy đang chạy: laptop x86_64 `288.680 B` sha `f832b682…`; box aarch64 `313.264 B` sha `592bc18e…`
  (cả hai bản release, `test.sh` trên box với binary release: 191/0/1).
- Soak 24 h vẫn **chưa** đạt (Run 3 dừng ở 1 000 round theo yêu cầu).

## 5a-quater. v2.3.3 (2026-12-08) — ba lỗi menu sửa sau khi tự lái TUI trên box

- `ui_ask(prompt, def, out, n)` bị gọi với `def` **và** `out` cùng một buffer → default bị xoá →
  `ship --container X -o ` rỗng → `[exit 1]`. Đã copy default sang buffer riêng; `smoke-ui.sh` có case.
- Quick Run (mục 3) chạy Settings **không có command** → container chết ngay, không vào được. Giờ giữ
  mở `/bin/sh -c 'while :; do sleep 3600; done'`, lấy tên thật từ stdout của `run` rồi `shell` vào.
- Update: feed trả lời mà thiếu `tag_name` không còn bị báo là "no answer from GitHub".
- Đo trên box: `test.sh` **201/0/1/202**; laptop `smoke-ui.sh` **27/0/0**. Binary box build local
  aarch64 362 376 B (số của buildroot, **không** dùng để kết luận gate 344 064 B của CI).

## 5b. Trạng thái chạy lại toàn bộ (2026-12-06 19:0x)

- Box giờ chạy binary cuối `8e17eafb…` (337.776 B) ở `/usr/local/bin/minicontainer`; soak **Run 3**
  chạy lại từ round 0 trên box sạch (`progress/SOAK_LIVE.md`, mục "Run 3").
- `test.sh` trên box: **191 PASS / 0 FAIL / 1 SKIP / 192**; `test-compat.sh` 13/0/1; `test-claims.sh`
  20/0 (C5 chỉ còn watchdog + metrics).
- `TEST_10_SUBAGENT` (MC=/opt/mc-demo/minicontainer): **33/33 PASS**, gồm task 06 viết lại
  (2 service trên 1 bridge, không compose).
- `demo-cross-ship` (`MC_DIR=/opt/mc-demo`): exit 0, hai chiều CONFIRMED (x86_64 trên laptop,
  aarch64 trên box; bundle chỉ-x86 bị từ chối đúng).
- Hai lỗi thật do chạy lại: `-m/--memory` chưa được `run` nhận; `stop/rm/start/restart` bỏ qua id
  thứ hai trở đi. Cả hai đã sửa + build lại.
- **Soak Run 3 đã DỪNG theo yêu cầu ở 1 000/117 000 round** (670 s, `err=0 leak=0`, 0 dòng LEAK) —
  chưa đủ 24 h; nếu cần bằng chứng 24 h thì chạy lại `ITER=117000` trên box sạch.
- Dọn box: `minicontainer gc --all` (mới, xoá cả `build-cache`) + `rmi` ảnh demo + journal vacuum +
  `drop_caches` → ổ 4.6 GB → **3.6 GB/12 GB**, store 839 MB → **66 MB**, MemAvailable 1.118 → **1.201 GB**.
- **Đừng chạy suite nào khác song song với soak**: container của suite khác bị soak đếm là leak
  (Run 2 dừng ở 86 200 với `leak=20` vì đúng lý do này). Muốn test thì `kill -STOP` soak trước.

## 6. Việc tiếp theo (theo thứ tự)

1. **Đã xong trên box 2026-12-06 với binary cuối `afe23800…` (321.384 B)**: `test.sh`
   **203/0/1 của 204**, `test-compat.sh` **14/0/0**, `smoke-docker.sh` **23/0**, `smoke-ui.sh`
   **10/0**, `smoke-sdk.sh` **11/0**, và bộ **`TEST_10_SUBAGENT`** (10 kịch bản thật, hai chiều)
   **33/33 check**. Số chi tiết ở `progress/VERIFICATION_LOG.md` mục cuối.
1b. **Bộ kiểm công dụng** `build/test-claims.sh` (26 check: C1 kích thước image, C2 10 container có 2
   cái quá tải, C3 publish port, C5 watchdog + metrics) chạy trên box: **26/0** với binary
   `33797d7b…` — số đo ở `progress/CLAIMS-2026-12-06.md`. Bản này **chưa deploy** (soak đang chạy trên
   `afe23800…`); sau khi soak xong deploy `33797d7b…` rồi chạy lại `test.sh` + `test-claims.sh`.
   Lỗi tìm ra và đã sửa: `save` hỏng với image do `build` tạo (thiếu `config.json`), `check` còn in `THIEU`.
1d. **UI mới (2026-12-06):** `menu` là TUI toàn màn hình (không ncurses) — header có status, body lấp
   đầy, footer 2 dòng; thứ tự: Containers, Create a container, Run, Images, Settings, Doctor, Ship,
   Update, Help, Quit. Compose và OTA A/B **đã xoá khỏi binary** (menu lẫn CLI). Entry 1 khi chưa có
   container chỉ hiện 4 lối đi an toàn (không mở menu hành động rỗng); chọn container → màn cấu hình
   read-only rồi `Actions` **lọc theo trạng thái** (RUNNING có **Enter it** = `shell`, ra ngoài vẫn
   chạy) (STOPPED chỉ Start, RUNNING mới có stats/stop/restart/exec/cp).
   `MC_STATE_BASE` cho phép test UI mà không cần root. Entry 4 có **catalog** (`catalog/apps.json`,
   cache ở `/var/lib/minicontainer/catalog.json`, `MC_CATALOG_URL`/`MC_CATALOG_FILE` để test offline).
   Entry 7 **Ship** chỉ đóng gói thành một file `.tar.gz` (pack / pack cho arch khác / unpack / trong
   file có gì) — không có scp, không upload; người dùng tự chuyển file. Form dùng
   `left/right` để chỉnh, text dùng `Enter`. `smoke-ui.sh` **10/0** trên bản x86; gate CI nâng lên
   **344.064 B (336 KiB)** vì TUI toàn màn hình (aarch64 329.584 B sau khi xoá compose/update).
1c. Laptop (x86_64, không root): `cd build && make CC=cc && install -m755 minicontainer ~/.local/bin/`;
   `check` sẽ báo `root MISSING` (cần sudo để chạy container). Không cần root: `smoke-docker` 23/0,
   `smoke-ui` 10/0, `smoke-sdk` 11/0.

2. Soak 24 h **đã khởi động lại** bằng binary cuối: `ITER=117000` trên box, log `/root/soak-220.log`,
   dòng live do poller 2 phút ghi vào `progress/SOAK_LIVE.md`. Đọc kết quả cuối (`loi=0`, `leak=0`,
   `SOAK OK`) rồi điền vào mục 0k. **Không chạy test.sh đồng thời với soak.sh** (assertion cleanup là
   toàn cục, sẽ FAIL oan).
3. Ctrl-C 20 lần liền để kiểm đường dọn dẹp cgroup/mount (sau khi soak xong).
4. Chạy `bash local-test.sh` trên x86_64 đầy đủ (hiện chỉ có build + `smoke-docker.sh` + `smoke-sdk.sh`).
5. Commit/tag `v2.2.0` **chỉ sau khi user xác nhận**; stage theo tên file, không `git add -A`.

Việc còn mở: với `--cpu=20` trên kernel này, container ở trong `accept()` blocking giữ quota 20 % CPU và
service không reachable (vòng `select()` thì bình thường) — cần đo lại bằng cgroup tay ngoài runtime
trước khi kết luận là lỗi của minicontainer.

Hạ tầng box: `/usr/local/bin/minicontainer` = 2.2.0 (`afe23800…`, 321.384 B), bản cũ giữ ở
`/usr/local/bin/minicontainer-2.1.0`; trên box còn Docker/containerd + runner `tvbox-s905w` đang chạy
(2 container `portainer`, `samba`) — matrix v2.2.0 vẫn xanh khi chúng bật.

Đã xong 2026-11-17: stranger install test (container sạch, 22 s + curl 200 qua bridge), docs sync
(README quickstart bước 5 + nginx recipe, COMPAT limits, CHANGELOG, VERIFICATION_LOG), tag `v2.0.0`
+ release 8 asset, CI xanh (run `43946343461`).
Đã xong 2026-10-30 (không cần box): tag `v1.4.0`, `sdk init/pack` + 10 test, `smoke-sdk.sh` + job CI,
`profiles/build.sh --clean` + kiểm dung lượng, LICENSE MIT, signal handler `run.c` async-signal-safe.

## 7. Bàn giao nhanh

```bash
git status               # phải sạch trước khi bắt đầu
git log --oneline -5
cd build && make         # xác nhận toolchain còn dùng được
```

Nếu `make` lỗi vì thiếu toolchain: `make CC=aarch64-linux-gnu-gcc STRIP=aarch64-linux-gnu-strip`
hoặc dùng Docker `muslcc/x86_64:aarch64-linux-musl` như trong `GUIDE.md` §2.2.
