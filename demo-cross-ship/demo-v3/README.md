# Demo v3 — ship 1 image đa arch chạy native + HAL dịch phần cứng

Chạy: `../build-local.sh` (1 lần) rồi `BOX=<IP_BOX> SSHPASS_FILE=<file> bash demo-v3.sh`
Log thật: `results-v3/*.log`.

v3 có **hai tầng** được chứng minh cùng lúc:

1. **Image đa kiến trúc thật**: box và laptop cùng build từ một `app/Dockerfile`
   (`FROM python:3.12-alpine` + `COPY hwprobe.py`), dùng `run --image=...` như nhau.
   Box chỉ build bản aarch64; `export --arch=x86_64` tự tạo biến thể x86_64 từ delta app.
   Một file `.tar.gz` đi qua mạng, đầu nhận `import` tự chọn đúng biến thể.
2. **Lớp HAL**: cùng `hwprobe.py` dịch tên thiết bị thật (`ttyAML*` / `ttyS*`) thành
   `uart/gpio/i2c/thermal`, tự chọn backend `amlogic` / `pc_x86`.

---

## 1. Cùng một Dockerfile, hai lần build native

```dockerfile
FROM python:3.12-alpine
COPY hwprobe.py /hwprobe.py
CMD ["python", "/hwprobe.py"]
```

| Máy | Build | Chạy |
|---|---|---|
| Box (Amlogic S905W, aarch64) | `build --platform=linux/arm64 -t hwprobe-box:1 app` | `run --rm --image=hwprobe-box-1 ... python /hwprobe.py` |
| Laptop (x86_64) | `build --platform=linux/amd64 -t hwprobe-lap:1 app` | `run --rm --image=hwprobe-lap-1 ... python /hwprobe.py` |

Không còn `--rootfs /opt/rootfs-python-edge`; cả hai đầu đều là image OCI. Box chỉ build
bản native của nó, không pull/build bản x86 trước khi export.

Bundle duy nhất:

```bash
minicontainer export --arch=x86_64 hwprobe-box-1 -o hwprobe-multi.tar.gz
# -> multiarch.json + aarch64.tar + x86_64.tar
scp root@<IP_BOX>:/root/demo-mc/hwprobe-multi.tar.gz results-v3/
minicontainer import results-v3/hwprobe-multi.tar.gz
# import: bundle da kien truc — chon bien the x86_64 (may nay x86_64)
```

---

## 2. HAL: tên thiết bị khác nhau, khái niệm chung

| Khả năng logic | Box (Amlogic S905W) | Laptop (x86_64 PC) |
|---|---|---|
| UART | `ttyAML0` (meson_uart) | `ttyS0…ttyS31` (8250/16550) |
| GPIO chip | 2 | 1 |
| I2C bus | 1 (`i2c-0`) | 17 |
| Nhiệt độ | ~57 °C | ~81 °C |
| Kernel | `6.18.38-meson64` | `6.8.0-124-generic` |

Code không hard-code tên thiết bị. `detect()` chọn:

```python
forced = os.environ.get("HW_BACKEND")
if forced in BACKENDS: return forced, "forced"
if glob.glob("/hostdev/ttyAML*"): return "amlogic", "auto:ttyAML"
if glob.glob("/hostdev/ttyS*"): return "pc_x86", "auto:ttyS"
```

`status = OK if spec and not missing else (WRONG_BACKEND if how == "forced" else PARTIAL)`.
Vì vậy **ép đúng vẫn OK**, chỉ khác `selected_by: forced`; ép sai mới `WRONG_BACKEND`.

---

## 3. Sáu ca được grep khẳng định

| Case | Máy | `HW_BACKEND` | Kỳ vọng |
|---|---|---|---|
| A1 | Box | (không) | `amlogic`, `auto:ttyAML`, UART=1, **OK** |
| A2 | Box | `pc_x86` | UART=0, `missing=[uart]`, **WRONG_BACKEND** |
| A3 | Box | `amlogic` | `selected_by: forced`, **OK** |
| B1 | Laptop | (không) | `pc_x86`, `auto:ttyS`, UART=32, **OK** |
| B2 | Laptop | `amlogic` | UART=0, `missing=[uart]`, **WRONG_BACKEND** |
| B3 | Laptop | `pc_x86` | `selected_by: forced`, **OK** |

B4 gửi đúng 1 bundle; B5 `import` in `chon bien the x86_64` rồi chạy native trên laptop.
Script không chỉ in JSON: mỗi ca có `grep -q` cho `status`, `backend`, `selected_by` và
`uart.count` tương ứng, sai là script dừng.

### Cách đọc output

```text
=> backend=amlogic (auto:ttyAML) | uart=1 | gpio=2 | i2c=1 | 57.0C | missing=[] | OK
```

| Trường | Nghĩa |
|---|---|
| `backend` | board HAL đã chọn: `amlogic` hoặc `pc_x86` |
| `selected_by` | `auto:ttyAML`, `auto:ttyS`, `forced` |
| `uart / gpio / i2c` | số thiết bị tìm thấy theo backend đang dùng |
| `missing` | khả năng bị mất do chọn sai backend |
| `status` | `OK` / `WRONG_BACKEND` / `PARTIAL` |

---

## 4. File

```text
demo-v3/
├── app/Dockerfile          # FROM python:3.12-alpine + COPY hwprobe.py
├── app/hwprobe.py          # HAL + bảng dịch backend
├── demo-v3.sh              # P1 P2 A1-A4 B1-B5 Z
├── README.md
└── results-v3/*.log        # log thật của lần chạy gần nhất
```

Chạy lại:

```bash
cd demo-cross-ship && ./build-local.sh
BOX=<IP_BOX> SSHPASS_FILE=<file> bash demo-v3/demo-v3.sh
```

Script cài binary aarch64 vào `/usr/local/bin/minicontainer`, gửi build context `app/` sang box,
build image OCI ở cả hai đầu, export một bundle, rồi chạy 6 ca HAL.

---

## 5. Câu nói khi demo

> "Em ship đúng một image đa kiến trúc: box build bản arm64, `export` tự ghép delta app lên
> base x86_64, đóng gói native + x86 trong một file. Laptop import tự chọn biến thể x86_64 và
> chạy native. Trên cùng image đó, lớp HAL tự thấy `ttyAML0` trên box và `ttyS*` trên laptop;
> em ép sai backend thì UART biến mất và báo `WRONG_BACKEND`, ép đúng thì vẫn `OK` với
> `selected_by: forced`."

So với v2: v2 dạy **pip chọn wheel theo CPU**; v3 dạy **image đa arch + app chọn driver/device
theo board**.
