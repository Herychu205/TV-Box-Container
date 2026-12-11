# TEST_HEAVY: phần mềm nặng, ship qua lại giữa 2 loại chip

Bộ test này trả lời câu hỏi: **một container thật** (ML, nhiều ngôn ngữ, có mã biên dịch) đóng gói trên
máy A có **chạy native** được trên máy B khác loại chip hay không, **không giả lập**, và tốn bao nhiêu
tài nguyên. Mỗi bài:

1. **Máy A:** `build` từ Dockerfile, chạy container với `--ram`, tạo **kết quả mẫu** (train model, tính hash…),
   rồi `ship --arch=x86_64,aarch64`.
2. **Máy B:** `ship --unpack`, `start`, chạy lại phần kiểm tra trên **chính model/binary đã ship**, so với kết quả mẫu.
   Đồng thời kiểm tra `uname -m` trong container, và **đếm mọi file ELF trong rootfs: phải 100 % là CPU của B**.
   Đó là bằng chứng không có gì chạy qua giả lập.

| # | Bài | Cái gì đi qua chip khác | Điều kiện PASS |
|---|---|---|---|
| 01 | scikit-learn (random forest, digits) | model pickle + numpy/scipy/sklearn native | dự đoán trên B giống hệt A (sha256) |
| 02 | PyTorch (MLP) | `state_dict` + test set; torch CPU (~500 MB wheel) | argmax khớp ≥ 99,5 % |
| 03 | TensorFlow / Keras | file `.keras` + test set; tensorflow (~300–600 MB) | argmax khớp ≥ 99,5 % |
| 04 | ONNX Runtime (suy luận edge) | đồ thị `.onnx` | argmax khớp ≥ 99,9 %, sai số < 1e-3 |
| 05 | Node.js | JavaScript thuần; `node` của từng chip | sha256 giống hệt |
| 06 | Go, binary 2 chip | `primes-x86_64` + `primes-aarch64` build trên A (cross-compile) | B chạy đúng binary của B, kết quả giống hệt |
| 07 | Go, binary 1 chip (**bài phủ định**) | binary chỉ build cho A | `ship` **từ chối** biến thể chip kia; B từ chối unpack |
| 08 | Java | bytecode `.class`; JVM của từng chip | sha256 giống hệt |

Thư viện Python native (numpy, torch, tensorflow, onnxruntime…) **không** được chép dạng `.so` của A.
`ship` đọc `*.dist-info/RECORD` để biết gói nào có mã máy, rồi dùng chính `pip` trong container tải
**wheel chính chủ cho chip đích**, cùng phiên bản. pip chỉ tải và giải nén, không chạy mã của chip kia.
Xem `build/src/shipwheel.c`.

## Chạy

Cần: minicontainer bản có `shipwheel` (branch `herychu` trở đi), root, cgroup v2, Internet (pull image,
pip). Đĩa trống khoảng 10 GB trên máy pack; máy verify khoảng 3 GB vì mỗi bài được dọn ngay sau khi kiểm.

```bash
# Máy A (vd laptop/WSL x86_64): build + tạo kết quả mẫu + ship cho cả 2 chip
cd TEST_HEAVY
sudo bash heavy.sh pack                 # hoặc chỉ vài bài: sudo bash heavy.sh pack 01 05 06
# -> bundles/*.tar.gz, results/x86_64/summary-pack.md

# Tự kiểm ngay trên A (biến thể cùng chip)
sudo bash heavy.sh verify bundles

# Máy B (vd TV Box aarch64): chép thư mục bundles/ sang rồi
sudo bash heavy.sh verify /đường/dẫn/bundles
# -> results/aarch64/summary-verify.md, isolation.txt

# Chiều ngược lại: pack trên box, verify trên laptop (box 1,8 GB RAM nên chạy từng bài)
sudo bash heavy.sh pack 01 04 05 06 07 08
```

Trên Mac: `mac/minicontainer-mac heavy pack` / `heavy verify [dir]`, chạy trong máy ảo Linux
(xem `mac/README.md`); Mac M-series là aarch64 như TV Box.

Biến môi trường: `MC=/đường/dẫn/minicontainer`, `ARCHS=x86_64,aarch64`, `OUT=thư_mục_bundle`,
`RESULTS=thư_mục_kết_quả`, `KEEP=1` (giữ image sau khi pack). Dọn dẹp: `sudo bash heavy.sh clean`.

## Đọc kết quả

`results/<chip>/` chứa:
- `pack.tsv` / `verify.tsv`: mỗi bài một dòng, gồm thời gian build/workload/ship, RAM đỉnh (`memory.peak` của
  cgroup), kích thước bundle, số file ELF native/khác chip, RSS của chính minicontainer khi container chạy.
- `summary-*.md`: cùng bảng đó dạng Markdown, dán thẳng vào báo cáo được.
- `isolation.txt`: những gì một tiến trình bên trong container thấy (uid map, số PID nhìn thấy, quyền mount,
  ghi `/etc`, seccomp, `memory.max`/`pids.max`).
- `idle before/after` trong `run.log`: số tiến trình minicontainer và cgroup còn sót khi không có
  container nào chạy. Kỳ vọng là `0 0`, tức không có daemon và không để rác.
