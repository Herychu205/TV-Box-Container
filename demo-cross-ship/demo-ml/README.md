# Demo ML — decision tree hai chiều laptop ↔ TV Box

Demo này trả lời câu hỏi: **một mô hình ML train trong minicontainer có mang sang
máy khác kiến trúc chạy native được không?**

Kết quả: **được, cả hai chiều**.

- **Laptop → TV Box**: train trên laptop x86_64, export bundle aarch64, box
  import và chạy native aarch64 (`e_machine=183`).
- **TV Box → Laptop**: train trên box aarch64, export bundle x86_64, laptop
  import và chạy native x86_64 (`e_machine=62`).

Cả hai chiều dùng cùng một cách đóng gói: cây quyết định được serialize thành
**JSON thuần**, image suy luận chỉ cần Python stdlib. Không có pickle, không có
numpy/scipy/sklearn native đi kèm image suy luận.

## 1. Cách hoạt động

Mỗi chiều chạy 4 bước:

```text
train image (scikit-learn)
        |
        v
model.json + test.json  (JSON tree, không pickle)
        |
        v
app image (python:3.12-alpine + app.py + model/test)
        |
        v
export --arch=<máy đích>
        |
        v
bundle: multiarch.json + aarch64.tar + x86_64.tar
        |
        v
import trên máy đích -> tự chọn biến thể -> chạy native
        |
        v
so sánh model sha / predictions sha / accuracy
```

Chiều xuôi:

```text
LAPTOP x86_64
 mltrain: sklearn -> model.json
 mlapp-lap-1: alpine + model
 export --arch=aarch64 -> bundle

TV BOX aarch64
 import chọn aarch64 -> run e_machine=183
```

Chiều ngược:

```text
TV BOX aarch64
 mlrev-train: sklearn ARM -> model.json
 mlrev-app: alpine + model
 export --arch=x86_64 -> bundle

LAPTOP x86_64
 import chọn x86_64 -> run e_machine=62
```

Điểm mấu chốt: base image được thay theo kiến trúc đích, còn phần delta
`app.py + model.json + test.json` giữ nguyên. Vì vậy không cần build lại app
trên máy nhận.

## 2. Kết quả đo (2026-12-03)

### 2.1. Laptop → TV Box

| Bước | Máy | Kết quả |
|---|---|---|
| Train | Laptop, trong minicontainer | 105 train / 45 test, cây 9 node, depth 3; train accuracy **0.980952**, test accuracy **0.977778** |
| Model | — | 608 B JSON, sha256 `9a6c622e845dc1f6…b004e2` |
| Suy luận | Laptop x86_64 | accuracy **0.977778**, `elf_e_machine=62`, predictions sha `595f382600e51977…84f1` |
| Export | Laptop | bundle 53,564,318 B, sha256 `a377f78174c4b88f…ed2e4f7` |
| Import | TV Box | `chon bien the aarch64 (may nay aarch64)` |
| Suy luận | TV Box aarch64 | accuracy **0.977778**, `elf_e_machine=183`, cùng model sha và predictions sha |

Output thật trên box:

```json
{"accuracy":0.977778,"arch":"aarch64","elf_e_machine":183,"expected_accuracy":0.977778,"first_predictions":[2,1,2,1,2,2,1,1],"infer_us_per_sample":5.83,"kernel":"6.18.38-meson64","model_sha256":"9a6c622e845dc1f63a032069911c72c0b7dfa85ee0b214ca9afe17f3e6b004e2","n_test":45,"pid":1,"predictions_sha256":"595f382600e519777e9e676c4495176bf9ab1f56901fd652a15d7a77a18384f1","status":"OK"}
```

### 2.2. TV Box → Laptop (chiều ngược)

| Bước | Máy | Kết quả |
|---|---|---|
| Train | TV Box, trong minicontainer | 105 train / 45 test, cây 13 node, depth 4, seed 2026; train accuracy **0.990476**, test accuracy **0.977778** |
| Model | — | 737 B JSON, sha256 `f9b146e3866438ca…f7fe05` |
| Suy luận | TV Box aarch64 | accuracy **0.977778**, `elf_e_machine=183`, predictions sha `595f382600e51977…84f1` |
| Export | TV Box | bundle 53,219,749 B, sha256 `c9d499d38a52910f…cf6f1b8` |
| Import | Laptop | `chon bien the x86_64 (may nay x86_64)` |
| Suy luận | Laptop x86_64 | accuracy **0.977778**, `elf_e_machine=62`, cùng model sha và predictions sha |

Output thật trên laptop:

```json
{"accuracy":0.977778,"arch":"x86_64","elf_e_machine":62,"expected_accuracy":0.977778,"first_predictions":[2,1,2,1,2,2,1,1],"infer_us_per_sample":0.39,"kernel":"6.8.0-124-generic","model_sha256":"f9b146e3866438cabc2317eef5e5dd3da0581cd8591dfaef728532be12f7fe05","n_test":45,"pid":1,"predictions_sha256":"595f382600e519777e9e676c4495176bf9ab1f56901fd652a15d7a77a18384f1","status":"OK"}
```

Box train với **1.8 GB RAM, 1.5 GB available, 5.6 GB disk trống**; wheel
scikit-learn/numpy/scipy đều là bản `aarch64`, không qemu. Sau khi train, model
được đóng vào image suy luận Alpine và export sang x86_64.

Cả hai chiều cũng kiểm lệnh cơ bản: `run -d` → `ps` RUNNING → `logs` OK →
`stop` → STOPPED → `rm`; `images`, `export`, `import` đều chạy. Toàn bộ log nằm
trong `results-ml/` (đã gitignore), tiền tố `P*` cho chiều xuôi và `R*` cho
chiều ngược.

## 3. Cách chạy

Cần binary `minicontainer-linux-x86_64` và `minicontainer-linux-aarch64` trong
`demo-cross-ship/` (xem `build-local.sh`), Docker privileged harness
`mc-demo-laptop`, và quyền SSH vào box.

Chiều xuôi — train trên laptop:

```bash
cd demo-cross-ship
BOX=<IP_BOX> SSHPASS_FILE=<file> bash demo-ml/demo-ml.sh
```

Chiều ngược — train trên TV Box:

```bash
cd demo-cross-ship
BOX=<IP_BOX> SSHPASS_FILE=<file> bash demo-ml/demo-ml-reverse.sh
```

Chiều ngược mặc định seed 2026, depth 4 (model khác chiều xuôi để thấy rõ
artifact được train trên box). Có thể đổi:

```bash
MC_ML_REVERSE_SEED=7 MC_ML_REVERSE_DEPTH=3 \
  BOX=<IP_BOX> SSHPASS_FILE=<file> bash demo-ml/demo-ml-reverse.sh
```

Không hard-code IP/mật khẩu. Script tự tải base, build image train, chạy train,
tách model JSON, build image suy luận, export bundle, chuyển bundle và so sánh
hash/kết quả giữa hai máy.

## 4. File

| File | Vai trò |
|---|---|
| `train/Dockerfile` | Image huấn luyện: python:3.12-slim + scikit-learn 1.5.2 |
| `train/train.py` | Train cây Iris, xuất cây ra JSON; hỗ trợ `MC_ML_SEED`, `MC_ML_MAX_DEPTH` |
| `app/Dockerfile` | Image suy luận: python:3.12-alpine + app/model/test |
| `app/app.py` | Duyệt cây bằng Python thuần, kiểm accuracy, in ELF `e_machine` |
| `demo-ml.sh` | Chiều xuôi: train trên laptop → export aarch64 → chạy trên box |
| `demo-ml-reverse.sh` | Chiều ngược: train trên box → export x86_64 → chạy trên laptop |

`work/`, `work-reverse/` và `results-ml/` là artifact sinh ra khi chạy, không
commit.

## 5. Giới hạn cần nói rõ

- Iris là dataset nhỏ, mục tiêu là **chứng minh đường ống train → đóng gói →
  ship → chạy native**, không phải benchmark chất lượng mô hình.
- `infer_us_per_sample` chỉ để tham khảo; laptop 0.46 µs và box 5.83 µs (chiều
  xuôi), 0.39 µs và 6.59 µs (chiều ngược) không phải so sánh công bằng.
- scikit-learn chỉ có trong image train. Image suy luận không có numpy/scipy/
  sklearn, nên không mang native wheel của kiến trúc này sang kiến trúc kia.
- Chiều ngược cần tải và cài wheel ARM trong lúc build train; đã chạy được trên
  box 1.8 GB RAM. Nếu box hết disk, xoá image train sau khi demo:
  `minicontainer rmi mlrev-train-1`.