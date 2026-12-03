# Demo ML — decision tree train trên laptop, chạy native trên TV Box

Demo này là bằng chứng end-to-end cho câu hỏi: **một mô hình ML được huấn luyện
trong minicontainer trên laptop có mang sang TV Box chạy được không?**

Kết quả: **có**. Cùng một file model JSON, cùng một image suy luận, cùng kết quả
dự đoán; laptop chạy ELF x86_64 (`e_machine=62`), box chạy ELF aarch64
(`e_machine=183`). Không có `Exec format error`, không chạy qemu trên box.

## 1. Kiến trúc demo

```
LAPTOP x86_64
  mltrain: python:3.12-slim + scikit-learn 1.5.2
  train.py -> model.json + test.json (JSON tree, no pickle)
  mlapp-lap-1: python:3.12-alpine + app.py + model/test
  export --arch=aarch64
        |
        v
  bundle: x86_64.tar + aarch64.tar + multiarch.json
        |
        v
TV BOX aarch64
  import -> chon bien the aarch64
  run -> e_machine=183, accuracy 0.977778 (giong laptop)
```

Điểm mấu chốt: **model được serialize thành JSON, không dùng pickle**. Image suy
luận chỉ cần Python stdlib, nên không mang numpy/scipy/sklearn native của x86
sang ARM. Khi export `--arch=aarch64`, minicontainer thay base image bằng bản
aarch64 và giữ nguyên phần app/model/test (delta). Vì vậy box chạy đúng cùng
model mà không cần build lại app.

## 2. Kết quả đo (2026-12-03)

| Bước | Máy | Kết quả |
|---|---|---|
| Train | Laptop, trong minicontainer | 105 train / 45 test, cây 9 node, depth 3; train accuracy **0.980952**, test accuracy **0.977778** |
| Model | — | 608 B JSON, sha256 `9a6c622e845dc1f6…b004e2` |
| Suy luận | Laptop x86_64 | accuracy **0.977778**, `elf_e_machine=62`, predictions sha `595f382600e51977…84f1` |
| Export | Laptop | bundle 52 MB, sha256 `2fd3e572fecc6e1…d74cc`, gồm `x86_64.tar`, `aarch64.tar`, `multiarch.json` |
| Import | TV Box | `chon bien the aarch64 (may nay aarch64)` |
| Suy luận | TV Box aarch64 | accuracy **0.977778**, `elf_e_machine=183`, cùng model sha và predictions sha |

Output thật trên box:

```json
{"accuracy":0.977778,"arch":"aarch64","elf_e_machine":183,
 "expected_accuracy":0.977778,"first_predictions":[2,1,2,1,2,2,1,1],
 "model_sha256":"9a6c622e845dc1f63a032069911c72c0b7dfa85ee0b214ca9afe17f3e6b004e2",
 "n_test":45,"predictions_sha256":"595f382600e519777e9e676c4495176bf9ab1f56901fd652a15d7a77a18384f1",
 "status":"OK"}
```

Demo cũng chạy các lệnh cơ bản trên laptop: `run -d`, `ps` (RUNNING →
STOPPED), `logs`, `stop`, `rm`, `images`, `export`, `import`. Toàn bộ log nằm
trong `results-ml/` (đã gitignore).

## 3. Cách chạy

Cần binary `minicontainer-linux-x86_64` và `minicontainer-linux-aarch64` trong
`demo-cross-ship/` (xem `build-local.sh`), Docker privileged harness
`mc-demo-laptop`, và quyền SSH vào box.

```bash
cd demo-cross-ship
BOX=<IP_BOX> SSHPASS_FILE=<file> bash demo-ml/demo-ml.sh
```

Không hard-code IP/mật khẩu. Script tự:
1. Train model trong container trên laptop (kéo `python:3.12-slim` + sklearn).
2. Tách `MODEL_JSON`/`TEST_JSON` ra file, build image suy luận Alpine.
3. Chạy inference x86_64 + kiểm lệnh cơ bản.
4. `export --arch=aarch64` thành bundle đa kiến trúc.
5. Gửi sang box, `import` (tự chọn aarch64), chạy và so sánh hash/kết quả.

## 4. File

| File | Vai trò |
|---|---|
| `train/Dockerfile` | Image huấn luyện x86_64: python:3.12-slim + scikit-learn 1.5.2 |
| `train/train.py` | Train cây quyết định Iris, xuất cây ra JSON (không pickle) |
| `app/Dockerfile` | Image suy luận: python:3.12-alpine + app/model/test |
| `app/app.py` | Duyệt cây bằng Python thuần, kiểm accuracy, in ELF `e_machine` |
| `demo-ml.sh` | Orchestrate train → export → ship → run trên box |

`work/` và `results-ml/` là artifact sinh ra khi chạy, không commit.

## 5. Giới hạn cần nói rõ

- Iris là dataset nhỏ, mục tiêu là **chứng minh đường ống train → đóng gói →
  ship → chạy native**, không phải benchmark chất lượng mô hình.
- `infer_us_per_sample` chỉ để tham khảo; laptop 0.35 µs và box 5.89 µs không
  phải so sánh công bằng (CPU khác nhau, box chậm hơn).
- Image train chỉ dùng trên laptop. Thứ được ship là image suy luận + model JSON;
  nhờ vậy không có native wheel x86 nào bị mang sang ARM.
