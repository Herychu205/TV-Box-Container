# Kế hoạch 22/11/2026 — biến "đóng gói source" thành tính năng của minicontainer

## Trạng thái triển khai — 2026-12-03 (v2.1.0)

- [x] **A1** `build.c` ghi `base=` và `delta` A/M/D, không snapshot toàn bộ rootfs base.
- [x] **A2** `multiarch.c`: `export --arch=T [--base=REF]`, tạo base đích trong store tạm, áp A/M,
  xoá D, đóng gói native + target + `multiarch.json`; guard ELF 20 byte (`e_machine` offset 18).
- [x] **A3** parse `--arch/--base`, `do_export_multi`, usage ở `main.c`/`cli.c`/`common.h`.
- [x] **A4** test trong `build/test.sh` (195 case): COPY-only cross export/import, meta arch,
  byte round-trip, native ELF bị chặn, thiếu base báo đúng câu, `--base` cứu ảnh không delta.
- [x] **A5** `demo-cross-ship.sh` A4 chỉ còn một lệnh `export --arch=x86_64`; NOTE/README đã sửa.
- [x] **A6** thiếu biến thể nguồn/đích báo rõ arch file, arch máy và gợi ý rebuild/pull.
- [x] **B1** box và laptop cùng build OCI từ `demo-v3/app/Dockerfile` (`FROM python:3.12-alpine`
  + `COPY hwprobe.py`), box dùng `--image` thay `--rootfs /opt/rootfs-python-edge`.
- [x] **B2** một bundle chứa hai biến thể; `import` tự chọn arch, log có `chon bien the <arch>`.
- [x] **B3** giữ 2 ca HAL cố tình sai: `pc_x86` trên box, `amlogic` trên laptop.
- [x] **B4** thêm 2 ca ép đúng (`amlogic` trên box, `pc_x86` trên laptop): status `OK`,
  `selected_by: "forced"`; grep đủ 6 ca.
- [x] **B5** README v3 dùng thông điệp "ship 1 image đa arch chạy native + HAL dịch phần cứng",
  giữ bảng `HW_BACKEND` và công thức `OK if not missing else (WRONG_BACKEND if forced else PARTIAL)`.

Phần `pack`/`unpack` ở đầu tài liệu vẫn là đề xuất riêng, **chưa làm trong đợt v2.1.0**; ba demo
vẫn gửi build context bằng `tar` của hệ điều hành. Task A/B ở trên mới là phạm vi đã giao và đã xong.

## 1. Bối cảnh

3 demo hiện gửi **build context** (thư mục `app-box/`, `app/`, `hwprobe.py`) bằng lệnh shell:

```bash
tar czf app.tar.gz -C . app && scp app.tar.gz root@<IP_BOX>:/root/demo-mc/ \
  && ssh root@<IP_BOX> 'tar xzf app.tar.gz'
```

Đây là giải pháp tạm (hướng 1) — đúng quy trình "đóng gói → chuyển → giải nén", nhưng nằm rải rác
trong script demo, mỗi chỗ viết một kiểu, không có checksum, không phải tính năng của sản phẩm.

Phân biệt rõ hai loại đóng gói:

| | Đối tượng | Lệnh hiện có | Trạng thái |
|---|---|---|---|
| `export` / `import` | **image** sau khi build | có sẵn, dùng trong demo v1 A4/A5, B3/B4 | ổn, không đụng |
| `pack` / `unpack` (đề xuất) | **build context trước khi build** | chưa có, demo đang dùng `tar` shell | cần trở thành tính năng |

## 2. Mục tiêu

```bash
minicontainer pack <dir> -o FILE [--exclude=PATTERN]...
# -> FILE.tar.gz + FILE.sha256

minicontainer unpack FILE [-C DIR]
# -> giải nén, kiểm sha256 nếu có file sidecar
```

- Người dùng không phải nhớ cờ `tar`, không tự `sha256sum`.
- Giữ nguyên quyền và symlink; chạy được trên box (GNU tar) lẫn harness CI.
- Scp vẫn do người dùng/runtime làm (minicontainer không quản lý SSH) nhưng chỉ chuyển **1 file**.

## 3. Thiết kế tối giản

- File mới `build/src/pack.c`: `do_pack(int argc, char **argv)`, `do_unpack(int argc, char **argv)`.
- Gọi `/usr/bin/tar` qua `run_wait()` — cùng dependency mà `import`/`export` đã dùng;
  **không dùng `system()`**, truyền `--exclude` như argument riêng để tránh injection.
- Dùng lại `fmt_path()`, `write_file()` trong `common.c`; sidecar `<FILE>.sha256` do `sha256sum`
  tạo hoặc tự băm bằng helper hiện có (ưu tiên helper có sẵn, không thêm thư viện).
- Đăng ký trong `common.h` (prototype), `main.c` (dispatch), `cli.c` (usage).
  `Makefile` đã dùng `wildcard src/*.c` → **không cần sửa Makefile**.
- Lỗi rõ ràng: thiếu thư mục nguồn, `-o` trỏ vào thư mục, archive hỏng, sha256 không khớp.

Không làm (YAGNI): nén song song, `--exclude` kiểu `.gitignore` đầy đủ, upload SSH tích hợp,
máy chủ archive, đọc/ghi tar bằng C thuần.

## 4. Việc cần làm

| Việc | File |
|---|---|
| Implement `pack` / `unpack` | `build/src/pack.c` (mới), `src/common.h`, `src/main.c`, `src/cli.c` |
| Test 5 case mới | `build/test.sh` (+ `local-test.sh` nếu cần fixture) |
| Docs lệnh mới | `README.md`, `GUIDE.md` |
| Chuyển 3 demo sang lệnh mới, bỏ `tar` shell | `demo-cross-ship/demo-cross-ship.sh`, `demo-ver2/demo-ver2.sh`, `demo-v3/demo-v3.sh` + 3 README |
| Ghi số liệu | `progress/VERIFICATION_LOG.md` |

## 5. Kiểm chứng

- Case mới: pack/unpack round-trip giữ symlink + quyền; sidecar sha256 đúng; `--exclude` bỏ file;
  path có dấu cách; từ chối thư mục nguồn không tồn tại; archive bị sửa → unpack từ chối.
- Suite hiện tại: box `test.sh` **184 PASS / 0 FAIL / 1 SKIP**, CI `local-test.sh` **178 / 0 / 7**
  (sau khi thêm case thì tổng tăng tương ứng, vẫn 0 FAIL).
- Binary aarch64 musl vẫn < 300 KB; `bench.sh` P50 ~61 ms, idle 0 process / 0 KB — không đổi.
- Chạy lại 3 demo bằng binary mới, log refresh, 2 chiều ship + 2 pha "cố tình sai" vẫn xanh.

## 6. Trình tự

1. **Đã xong (tạm)**: dùng `tar czf` trong 3 script demo — chạy ngay được, log có sha256.
2. Implement `pack`/`unpack` + test trên host, rồi trên box.
3. Đổi 3 demo sang `minicontainer pack/unpack`; xoá lệnh `tar` khỏi NOTE và script.
4. Cập nhật docs + log; quyết định version (`2.0.1` hay `2.1.0`) và **chỉ tag/release khi được xác nhận riêng**.

## 7. Rủi ro

- `tar` trên box là GNU, trên một số rootfs tối giản có thể là BusyBox → thử nghiệm cờ trước khi dùng;
  nếu không có cờ deterministic thì bỏ qua, không bắt buộc.
- Không đụng luồng `build --platform`, `pip install`, HAL — 3 demo phải giữ nguyên thông điệp.
- Không commit archive hay binary demo (`.gitignore` đã chặn `demo-cross-ship/**/*.tar.gz`).

## 8. Định nghĩa xong

Một người dùng mới gõ đúng 3 lệnh mà không cần đọc script:

```bash
minicontainer pack app -o app.tar.gz
scp app.tar.gz root@<IP_BOX>:/root/demo-mc/
minicontainer unpack /root/demo-mc/app.tar.gz -C /root/demo-mc
```

và thấy sha256 khớp, cây thư mục nguyên vẹn, build chạy native ở đầu kia.

---

## Da lam them 23/11: bundle da kien truc (ngoai ke hoach pack/unpack ban dau)

V1 duoc nang cap theo yeu cau "1 bundle, tu nhan dien arch dich":

- `export [--arch=ARCH] <image> <image>... -o out.tar.gz` — file `src/multiarch.c` moi: gom nhieu
  rootfs thanh 1 file + `multiarch.json` (co truong `preferred` ghi y kien truc dich luc export).
- `import` — `src/ship.c` doc index, chon bien the khop `MC_ARCH`, roi chay lai luong import cu
  (van kiem sha256 cua inner bundle). Khong co qemu; khong the "dich" ma may.
- Gioi han: de co bien the x86 trong bundle, may export van phai build/pull ban x86 truoc (A4 tren
  box). Runtime chi **chon** bien the, khong tu sinh ra ma may khac.
- `namespace_setup.c`: bo warning `/dev/console unavailable` (thiet bi optional, thieu tren
  harness → noise moi lan `run`).
- 2 test moi trong `build/test.sh`: `multi export: bundle co 2 bien the`,
  `multi import: tu chon arch may nay`. Tong case 185 → 187.

---

# Đề xuất v2.1.0 — `export` tự chuẩn hóa sang kiến trúc đích

## 1. Vấn đề cần giải quyết

Hiện `export --arch=x86_64 image-arm -o out.tar.gz` chỉ ghi nhãn `preferred` vào `multiarch.json`;
muốn có biến thể x86 thì vẫn phải `pull --platform=linux/amd64` + `build` riêng trên box. Người dùng
muốn: **box chỉ build đúng bản native của nó, rồi đúng 1 lệnh export tự tạo ra bản của kiến trúc đích
và đóng gói**.

## 2. Nguyên tắc thiết kế (tránh "tạo vỏ mới để ship dễ hơn")

Không làm những cách này:

- không chạy một container/runtime khác để "giả lập rồi đóng gói lại" (đó là QEMU, đã loại);
- không bắt người dùng gõ thêm `pull`, `build`, `tag`, `save` — mọi thứ nằm trong **1 lệnh `export`**;
- không ghi đè image nguồn trong store; không dùng image tạm kiểu `mc-multi-*` như bản v2.0.1.

Cách làm: **chỉnh chính lớp vỏ của image nguồn**.

```
image nguồn = base(rootfs hệ + runtime)  +  delta(app do COPY/RUN tạo ra)
export --arch=T  =>  base_T (cùng ref, kiến trúc T)  +  delta(y hệt)  =>  variant_T
```

`delta` là dữ liệu thuần của ứng dụng (source Python, config, script, asset). Nó không chứa mã máy,
nên ghép được lên base của bất kỳ kiến trúc nào. Trường hợp `delta` có ELF native → **từ chối**,
không âm thầm đóng gói bản sai. Đây là "chuyển hóa lớp vỏ khéo léo hơn": đổi nền, giữ nguyên app.

## 3. Cú pháp (một lệnh duy nhất)

```bash
minicontainer export --arch=x86_64 [--base=python:3.12-alpine] weather-arm-1 -o weather-multi.tar.gz
```

- `--arch=T` (bắt buộc muốn normalize): kiến trúc đích. Nếu bằng arch nguồn → export thường.
- `--base=REF`: chỉ cần khi image không có provenance (xem mục 5).
- Output vẫn là **1 bundle** chứa `multiarch.json` + biến thể native + biến thể vừa normalize.

## 4. Dữ liệu provenance cần có

Thêm vào `meta` của image ngay lúc `build` (`src/build.c`, khi gặp `FROM`):

```
base=python:3.12-alpine
arch=aarch64
```

Và lưu **delta** ngay lúc build — đây là chỗ "khéo léo": build đã có rootfs của base trước khi áp
`COPY`/`RUN`, nên có thể ghi lại danh sách path mới/sửa/xoá sau mỗi directive:

```
<store>/images/<name>/delta     # dòng: "A <path>" / "M <path>" / "D <path>"
```

Không cần snapshot cả rootfs base (~50 MB/image). Khi export chỉ cần đọc `delta`, copy đúng các
path `A`/`M` từ rootfs nguồn sang base đích, xoá các path `D`.

## 5. Các trường hợp và cách xử lý

| Trường hợp | Hành động của export |
|---|---|
| COPY-only, có `base=` | tải base đích (nếu chưa có), áp delta, đóng gói variant_T → **OK** |
| Có `RUN` cài mã native (v2: Pillow `.so` aarch64) | quét ELF trong delta, gặp `e_machine != T` → lỗi rõ: `cannot normalize: <path> chua ELF aarch64 (can x86_64)` |
| Image load tay, không có `base=` và không truyền `--base` | lỗi rõ: `export: can not normalize without base; add --base=REF` |
| Image load tay, có `--base=REF` | dùng REF làm base đích, tiếp tục như COPY-only |
| `--arch` = arch nguồn | export bình thường, không normalize |
| Không có `--arch` | export giữ nguyên hành vi v2.0.1 (`-o FILE`, 1 arch) |

## 6. Bảo vệ ELF (bắt buộc, không được bỏ)

Đọc 20 byte đầu mỗi file trong delta:

- `0x7f ELF`, `e_machine` ở offset 18 (little-endian trên cả 2 arch đề xuất).
- Bản đồ: `62 = x86_64`, `183 = aarch64`, `40 = armv7l`, `243 = riscv64`.
- Khác arch đích → abort với message nêu rõ file và mã máy. Không fallback sang qemu.

Ngoài ELF, bỏ qua script/shebang — Python/source/config là arch-neutral.

## 7. Việc cần làm

| Việc | File |
|---|---|
| Ghi `base=` + file `delta` lúc build | `src/build.c` |
| Normalize trong export: đọc meta/delta, tải base đích, áp delta, guard ELF, ghi vào bundle | `src/multiarch.c` |
| `--base=` parsing, usage | `src/main.c`, `src/cli.c`, `src/common.h` |
| Test: COPY-only normalize OK; Pillow native bị từ chối; thiếu base bị từ chối; `--base` cứu được | `build/test.sh` |
| Demo v1: bỏ `pull --platform=linux/amd64` ở A4, chỉ còn 1 lệnh `export --arch=x86_64 ...` | `demo-cross-ship/demo-cross-ship.sh` + README |
| Docs/log | `README.md`, `progress/VERIFICATION_LOG.md` |

## 8. Tiêu chí xong

Trên box (chỉ có bản aarch64):

```bash
minicontainer pull --platform=linux/arm64 python:3.12-alpine
minicontainer build --no-cache --platform=linux/arm64 -t weather-arm:1 /root/demo-mc/app-box
minicontainer export --arch=x86_64 weather-arm-1 -o weather-multi.tar.gz
```

Laptop `import weather-multi.tar.gz` → in `chon bien the x86_64` → chạy native, cùng kết quả thời
tiết. Và với `app-arm` (Pillow): export phải **fail với message rõ**, không tạo bundle sai.

## 9. Rủi ro / giới hạn

- Độ đúng của `delta`: COPY đè file, RUN xoá file, symlink, quyền — phải ghi đủ `A/M/D`; đây là phần
  dễ sai nhất, cần test round-trip byte-for-byte.
- Cần mạng để tải base đích (đúng một lần, trong cùng lệnh export). Không có mạng → báo lỗi rõ,
  hoặc dùng base đích đã có trong store.
- Không "dịch" được mã máy — đây là giới hạn vật lý, phải nói rõ trong docs và trong thông báo lỗi.
- Đây là phạm vi **2.1.0**, không đụng bản `v2.0.1` đã release.

---

# Ý tưởng bổ sung 23/11 — nâng v3 thành cross-arch container thật (tạm hoãn)

Quyết định hiện tại: **giữ v3 như cũ**, nhưng phải ghi rõ thông điệp để không nói quá đà.

## 1. Đánh giá trung thực v3 hiện tại

v3 đang chứng minh **tầng app/HAL portability**, không phải tầng image portability:

- Có thật: cùng 1 `hwprobe.py` chạy trên aarch64 (rootfs Buildroot có sẵn) và x86_64 (image OCI Alpine
  tự build); HAL dịch `ttyAML0`/`ttyS*` → `uart/gpio/i2c/thermal`; ép sai backend → `WRONG_BACKEND`.
- Chưa có thật: box dùng `--rootfs /opt/rootfs-python-edge`, laptop dùng `--image=hwprobe-1` — hai
  luồng khác nhau; không có `export → scp → import` một bundle giữa hai máy; không có ELF/wheel nào
  đi qua nên né được phần khó của v1/v2.
- Vì vậy không được gọi v3 là "ship image đa kiến trúc". Đây là chiến lược *gửi source, dùng runtime
  có sẵn ở đích* — hợp lệ, nhưng khác v1/v2.

## 2. Hướng nâng cấp (khi làm thì đi cùng v2.1.0 hoặc 2.2.0)

1. **Cùng luồng container ở 2 đầu**: build image OCI từ **cùng 1 Dockerfile** (`FROM python:3.12-alpine`
   + `COPY hwprobe.py`) trên cả box lẫn laptop; bỏ `--rootfs` ở box, dùng `--image` như laptop.
2. **Bundle đa kiến trúc**: `export --arch=...` gồm cả 2 biến thể → gửi đúng 1 file; bên nhận `import`
   tự chọn theo `MC_ARCH` (dùng cơ chế đã có từ v2.0.1).
3. **Giữ nguyên 2 ca phản diện** `HW_BACKEND=pc_x86` (box) và `HW_BACKEND=amlogic` (laptop) để vẫn
   chứng minh HAL. Khi đó v3 vừa là cross-arch container thật, vừa là HAL.
4. **Thêm ca "ép đúng"** (tuỳ chọn, dễ hiểu hơn): box ép `HW_BACKEND=amlogic`, laptop ép
   `HW_BACKEND=pc_x86` → vẫn `OK`, chỉ khác `selected_by: forced`. Giải thích rõ: `HW_BACKEND` là
   công tắc chọn **bảng tên thiết bị**, không đổi kiến trúc CPU; ép đúng thì bảng trúng thiết bị thật.

## 3. Tiêu chí nếu làm

- Box và laptop đều `run --image=hwprobe-...`; cùng Dockerfile, cùng lệnh chạy.
- Một bundle duy nhất đi qua mạng; log in `chon bien the <arch>`.
- 4 ca cũ + 2 ca ép đúng đều có `grep` khẳng định; README đổi thông điệp từ "ship file" sang
  "ship 1 image đa arch chạy native + HAL dịch phần cứng".

## 4. Ghi chú về `HW_BACKEND` (để khỏi hiểu nhầm)

- Là env do người dùng truyền qua `--env HW_BACKEND=...`, **không phải** script tự thống nhất rồi ghi.
- Chỉ tồn tại trong 2 lệnh ép sai; các ca auto không có biến này.
- `status = OK if spec and not missing else (WRONG_BACKEND if how == "forced" else PARTIAL)` —
  nên ép đúng vẫn `OK`, ép sai mới `WRONG_BACKEND`.

---

# Tầm nhìn: artifact trung lập kiến trúc & giới hạn cross-arch (23/11)

## 1. Vì sao v3 chạy được (đây là điều kiện, không phải phép màu)

1. **Artifact là source thuần** (`hwprobe.py`), không có mã máy riêng của aarch64 hay x86_64.
2. **Mỗi máy đã có runtime của nó**: Python 3.14 trong Buildroot / Python 3.12 trong Alpine.
3. **Có lớp HAL** dịch đúng sự khác biệt giữa 2 board: tên UART, GPIO, I2C, thermal.

Nói cách khác: v3 là mẫu hình **"app arch-neutral + runtime tại đích + lớp tương thích đủ chi tiết"**.
Nếu thuật toán/HAL mở rộng được để che hết các khác biệt OS/thiết bị mà app dùng, thì đúng: cùng một
artifact chạy mọi arch.

## 2. Nhưng KHÔNG phải "mọi file"

| Loại file | Cross-arch được không | Điều kiện |
|---|---|---|
| `.py`, script, `.jar`, `.wasm` | Có | Có interpreter/runtime trên máy đích |
| File dữ liệu, config, ảnh, JSON | Có | Không có mã máy, chỉ cần đúng định dạng |
| ELF native (`.so`, exe) | **Không native** | Phải build lại cho arch đó, hoặc giả lập (QEMU/Rosetta/Box64) |

Muốn "mọi file" chạy native trên mọi arch thì thuật toán không chỉ dịch tên thiết bị — nó phải dịch
luôn **tập lệnh máy + ABI**, tức là làm một bộ binary translator/emulator. Đó là chuyên đề riêng,
chậm hơn nhiều, và đi ngược cam kết hiện tại của dự án (`p50 61 ms`, không qemu, 0 daemon,
binary < 300 KB). Không đưa vào phạm vi minicontainer.

## 3. Cách nhẹ nhất để xử lý file "không native" mà vẫn giữ cam kết

Nguyên tắc: **ưu tiên trung tính hóa artifact; nếu không được thì fail loudly — không âm thầm giả lập.**

### a. Source / bytecode (nhẹ nhất, đã có nền tảng)

- `init`/`pack` sinh ra gói **source + manifest năng lực** (`requires: python>=3.12`, danh sách
  capability HAL cần dùng), không đóng ELF.
- Khi `import`, runtime kiểm tra năng lực của máy đích. Đủ → chạy native; thiếu → báo rõ
  `missing runtime: python>=3.12`, không tự tải daemon, không cài đặt ngầm.
- Đây là mở rộng tự nhiên của `pack` đã lên plan ở phần trước.

### b. COPY-only image (đang làm ở v2.1.0)

- Lưu `base=` + `delta` lúc build; `export --arch=T` tự sinh bản native T từ base đích.
- Vẫn **1 lệnh export**, không container trung gian, không qemu — đúng cam kết.

### c. Image có RUN/native code (Pillow `.so`, v2)

- Không dịch ELF. Cách tốt nhất: **giữ 2 biến thể native trong 1 bundle** (cơ chế v2.0.1 đã có) và
  tự chọn lúc import.
- Nếu chỉ có 1 biến thể: export phải **từ chối với message rõ** (`cannot normalize: ... chua ELF ...`),
  kèm gợi ý build lại trên máy đích. Im lặng rơi sang qemu là **không được**.

### d. ELF lạ / exe không có source

- Không hỗ trợ native. Hành động đúng: báo lỗi rõ ngay lúc `run`/`import`, nêu arch của file và arch
  của máy.
- Nếu người dùng **tự** đăng ký binfmt/qemu ở host, đó là quyết định của họ — minicontainer không gọi,
  không phụ thuộc, và không tính vào số liệu hiệu năng cam kết. Ghi rõ trong docs để tránh nhầm như
  phép thử `weather-arm-only` trên laptop (chạy được nhưng là giả lập, `cpu_ms` cao hơn ~6×).

### e. Thay thế khi có thể (tuỳ chọn, không bắt buộc)

- Với tool nhỏ có bản script/Python tương đương, ưu tiên đóng gói bản script thay vì ELF → về lại
  nhóm (a). Không cố dịch ELF.

## 4. Cam kết không đổi khi áp dụng các cách trên

- 0 tiến trình nền / 0 KB idle; không daemon, không management socket.
- Không qemu trong runtime; mọi fallback emulation chỉ là tùy chọn ngoài hệ thống.
- p50 ~61 ms, binary < 300 KB, suite 187 case vẫn xanh.
- Mọi ca không đủ điều kiện phải **fail loudly**, không "chạy được nhưng sai" (đây là bài học từ A3 v2
  và phép thử arm-only trên laptop).

## 5. Vị trí trong lộ trình

- (a) → gộp vào `pack` / v2.1.0.
- (b) → đã mô tả chi tiết ở phần v2.1.0 của file này.
- (c), (d) → nằm ngay trong guard ELF của `export`/`import`, cần test bổ sung.
- Tầm nhìn này **không** biến v3 thành "mọi file chạy cross-arch"; nó chỉ định nghĩa ranh giới trung
  thực và hướng đi để tối đa hóa số artifact trung tính mà vẫn giữ cam kết hiệu năng.
