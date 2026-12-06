# Nghiên cứu: container runtime cho thiết bị nhúng — bối cảnh, ai đã làm gì, ta khác gì

> Ghi ngày 2026-12-06. Số liệu **đo trên chính box S905W của dự án** được đánh dấu *(đo)*; số còn lại
> là công bố của nhà cung cấp/dự án hoặc bài so sánh độc lập, có link nguồn ở cuối mỗi mục.
> Mục đích: trả lời "vì sao thiết bị nhúng cần phần mềm kiểu này", "ai làm rồi", "ta khác gì",
> và **ta không nên nhận mình giỏi hơn họ ở chỗ nào**.

---

## 1. Vì sao thiết bị nhúng cần container runtime

Không phải vì "container là mốt", mà vì 5 bài toán vận hành mà Yocto/Buildroot không giải quyết gọn:

1. **Nhịp release khác nhau giữa app và OS.** BSP/vendor kernel + userland đóng băng vài năm; app
   của team sản phẩm ra hàng tuần. Nếu mỗi lần đổi app phải build lại cả image Yocto (hàng giờ) thì
   không ai làm CI/CD được. Container tách app khỏi OS: build image app, đẩy xuống thiết bị.
2. **Cô lập dependency khi BSP cũ.** Một service Python cần 3.12 trong khi userland vendor là 3.8;
   hai app cần hai version lib xung đột. Container cho mỗi app bộ lib riêng, không đụng rootfs hệ thống.
3. **OTA nguyên tử + rollback.** Cập nhật trên thiết bị ngoài hiện trường phải sống qua mất điện giữa
   lúc ghi (`atomic pull`, A/B slot, health gate). Đây là lý do balenaEngine nhấn "atomic and durable
   image pulls" và "true container deltas 10–70× ít băng thông hơn" — thiết bị 3G/4G, flash dễ hỏng.
4. **Giới hạn tài nguyên & đa khách.** Một gateway thường chạy MQTT broker + protocol adapter +
   dashboard + agent của khách. Cần `memory.max`/`cpu.max`/`pids.max` để một app lỗi không kéo cả
   thiết bị, và cần chạy workload của bên thứ ba mà không đưa họ quyền vào rootfs hệ thống.
5. **"Artifact CI = artifact trên thiết bị".** Image đã test trên runner là đúng image chạy trên box;
   không có bước "build lại trên thiết bị" với toolchain khác.

Nguồn: Rugix, *Docker Containers on Embedded Linux: A Practical Guide* (2026-12), mục "When Containers
Make Sense on Embedded Devices"; balena, *Announcing balenaEngine* (2017) & trang balenaEngine;
embeddedbits.org, *Using containers on embedded Linux* (2022).

Cái giá phải trả (và là lý do các dự án dưới đây tồn tại): container **tốn flash, RAM và thời gian
boot** — đúng ba thứ khan hiếm nhất trên thiết bị nhúng.

---

## 2. Ai đã làm gì (bản đồ các nhóm giải pháp)

| Nhóm | Dự án tiêu biểu | Cách làm | Điểm mạnh | Điểm yếu cho thiết bị nhúng |
|---|---|---|---|---|
| Engine Docker-compatible cỡ nhỏ | **balenaEngine** (fork Moby, Apache-2.0), **balenaOS** | Cắt bớt Docker CE: Swarm, plugin, overlay network drivers bị bỏ; thêm container delta + pull atomic | Tương thích image Docker, binary nhỏ hơn Docker CE ~3.5×, delta 10–70×, kinh nghiệm fleet | Vẫn là Moby/Go + containerd, vẫn là **daemon**; cần balenaOS/cloud để phát huy |
| OS công nghiệp có container sẵn | **Torizon OS** (Toradex), **Foundries.io microPlatform** | Yocto + runtime container + OTA + device monitoring, thương mại hoá | Hỗ trợ công nghiệp, OTA, ký số, fleets | Gắn với SoM/BSP của hãng; nặng hơn "một binary"; giấy phép/dịch vụ |
| OS + app manager, không tự viết runtime | **Rugix**, **Mender**, **RAUC**, **OSTree**/libostree | Dùng Docker/engine có sẵn, lo phần **cập nhật nguyên tử/rollback** | Giải đúng bài OTA, độc lập runtime | Vẫn phải mang theo engine + daemon |
| Orchestration nhỏ | **k3s**, **MicroK8s**, **KubeEdge** | K8s thu gọn, containerd/runc bên dưới | Hệ sinh thái, GitOps | Cần ~hàng trăm MB RAM/disk, không hợp box 1.8 GB |
| OCI runtime low-level viết lại | **crun** (C), **youki** (Rust) | Cùng spec OCI, thay `runc`: nhỏ/nhanh hơn, cgroup v2 tốt | Nhanh (crun ~2× runc), nhỏ hơn runc | Vẫn cần engine ở trên (podman/containerd) để pull/manage image; không có CLI quản lý |
| Sandbox/biệt lập tiến trình | **bubblewrap**, **systemd-nspawn**, **NsJail** | Namespace + mount, không có image store | Cực nhẹ, ~8 ms/lần | Không pull/không quản lý image, không cgroup limit đầy đủ |
| Chạy image không cần root/không cần Docker | **udocker** (Python, proot/fakechroot), **oci2bin**, **runimage/dockerc** | Chroot-like trong userspace, hoặc đóng image thành 1 file thực thi | Chạy được ở nơi không có Docker/không root | udocker chậm + cần Python; oci2bin/runimage nhắm desktop/HPC hơn là thiết bị 1.8 GB |
| Tự viết toàn bộ (dự án này) | **minicontainer** | 1 binary C tĩnh ~300 KiB: ns + cgroup v2 + seccomp + chroot, có cả image store, OTA, compose-lite | 0 daemon, 0 dependency, ~60 ms/lần chạy | Không phải Docker engine; userns 1 uid; không có fleet/cloud |

---

## 3. Số liệu để so (đo trên chính box S905W, 2026-12-06)

*(đo)* Cùng một board Amlogic S905W, 1.8 GB RAM, Ubuntu 26.04, kernel `6.18.38-meson64`, Docker +
containerd **đang chạy** (2 container `portainer`, `samba`):

| Hạng mục | minicontainer 2.2.0 | Docker stack trên cùng box |
|---|---|---|
| Kích thước binary | **304.928 B** (1 file, tĩnh, musl) | `dockerd` 102.1 MB + `containerd` 40.5 MB + `docker` CLI 43.1 MB + `runc` 10.7 MB + shim 8.0 MB ≈ **204 MB** |
| Daemon | **không có** (idle = 0 tiến trình, 0 B RSS) | `dockerd` + `containerd` + 2 shim, RSS ≈ **218 MB** |
| `run /bin/true` (nóng) | **58–68 ms** | **1770 ms** (`docker run --rm alpine:3.19 /bin/true`) |
| Vòng đời container | process con của chính tiến trình `run` | daemon + shim + runc |
| Chạy trên kernel BSP dị dạng | có (chroot, không cần `pivot_root`) | cần khá nhiều thứ từ kernel/iptables/overlayfs |

So sánh tham khảo từ bên ngoài (khác máy, khác phép đo — chỉ để biết độ lớn):
crun ~47 ms và runc ~225 ms cho create+start+delete (youki docs); crun cold start ~35 ms vs runc ~80 ms
(safeguard.sh, 2026); bubblewrap ~8 ms cho `ls` (techreport.ngo, 2022); balenaEngine nhỏ hơn Docker CE
~3.5× (balena).

**Điểm quan trọng:** ta nhanh hơn Docker trên *cùng box* ~26–30×, nhưng **không** so được với
bubblewrap (8 ms) vì bubblewrap không làm image store/cgroup/network. Và **crun vẫn nhanh hơn ta**
nếu chỉ tính thời gian tạo container — ta bù lại bằng việc gộp cả engine vào một binary.

---

## 4. Ta khác gì họ (khác biệt có thể bảo vệ được)

1. **Một file 300 KiB thay cho một stack.** Không daemon, không containerd, không Go runtime, không
   Python, không libseccomp (filter seccomp được sinh sẵn trong C), không systemd, không glibc.
   Chỉ cần kernel + quyền root. Trên box 1.8 GB RAM, Docker stack chiếm ~218 MB RSS **thường trú**
   chỉ để "đứng đó"; minicontainer chiếm 0 B khi không chạy container.
2. **Toàn bộ vòng đời nằm trong cùng binary**: `pull/load/save/build/export/import` + `run/ps/exec/
   stop/rm/logs/stats/inspect/cp` + `update` A/B (health gate + rollback) + `watchdog` + `metrics`
   (Prometheus textfile) + `journald` + `compose-lite` + `sdk init/pack` + `ship` 2 chiều. Các dự án
   khác tách thành 4–6 thành phần (engine + CLI + updater + agent + monitoring).
3. **Chịu kernel BSP bị "cắt"**: userns 1 uid, không `pivot_root` (dùng `chroot`), cgroup v2 thuần,
   không device cgroup. Đây chính là loại kernel trên box Android TV cũ — nơi Docker/Podman thường
   từ chối hoặc cần tuỳ biến. Ta coi đó là **ràng buộc thiết kế**, và tài liệu hoá từng bẫy
   (`AGENTS.md` §5, `FINAL.md` §6–7).
4. **Docker là thước đo, không phải đối thủ cần "sống chung".** Tiêu chuẩn thắng của dự án là:
   **làm được việc Docker làm được trên thiết bị nhúng, với ít tài nguyên hơn** (300 KiB/0 daemon/0 RSS
   thường trú so với ~204 MB binary + ~218 MB RSS của Docker stack trên cùng box). Việc matrix chạy
   *trong lúc* Docker đang bật 2 container chỉ là **bằng chứng kỹ thuật** rằng ta không giẫm lên
   cgroup/iptables/mount của Docker (nhờ đó có thể chuyển dịch từng bước), **không** phải định vị sản phẩm.
   Định vị đúng: thay thế Docker **ở tầng thiết bị**, không phải chạy cạnh nó.
5. **Bề mặt tấn công nhỏ và rõ**: 1 tiến trình supervisor, seccomp trước `execvp`, không socket
   daemon nào để lộ (Docker expose `/var/run/docker.sock` = root trên host). Không có API từ xa.
6. **Tự chứa và tái lập được**: build 4 arch trên CI, binary < 300 KiB, `SHA256SUMS`, minisign cho
   image/package, `REPRODUCIBLE.md`. Đây là thứ các dự án nhúng thương mại tính tiền, ta có sẵn.
7. **Lớp `docker run` facade** giữ muscle memory (`--device`, `-v`, `--mount`, `-e`, `-d`, `--cpus`,
   `-it` no-op) mà **không** kéo theo Moby. Không dự án nào trong bảng trên làm đúng combo này:
   hoặc là Docker thật (nặng), hoặc là CLI riêng (phải học lại).

---

## 5. Chỗ ta **thua** họ (phải nói thật)

- **Không có fleet management/cloud**: balenaCloud, Torizon Cloud, Foundries.io có provisioning, VPN,
  cập nhật theo nhóm thiết bị. Ta có `metrics` + `service create` + OTA thủ công — đủ cho một thiết bị,
  không đủ cho 10.000 thiết bị.
- **Không phải Docker engine**: image `Entrypoint`/`Cmd` bị flatten, không `--privileged`, không
  device-cgroup allowlist, `--user` chỉ uid 0, không checkpoint/restore, compose là subset, không K8s.
  Không được mô tả ta là "thay thế Docker" nói chung — chỉ là "thay thế Docker **trên hạng thiết bị này**".
- **Không có delta/pull atomic như balenaEngine** ở mức tương đương (ta có zstd delta trong `update`
  và signed bundle, nhưng không có container delta trên registry).
- **Không có lớp vá bảo mật dài hạn cho từng arch/BSP** như nhà cung cấp công nghiệp.
- **crun/youki nhanh hơn ở tầng runtime**; ta thắng ở tổng thể (không daemon, không engine), không
  thắng ở từng mili-giây tạo tiến trình.

---

## 6. Kết luận định vị (một câu)

> minicontainer không cạnh tranh với Docker/K8s/balena ở tầng fleet; nó nhắm vào **thiết bị nhúng
> yếu, kernel BSP bị cắt, không đủ RAM/disk cho một daemon**, nơi yêu cầu là "chạy được image OCI
> với ~60 ms và 300 KiB, có OTA/rollback, không thêm tiến trình thường trú" — và nó chứng minh điều
> đó bằng số đo trên chính box 1.8 GB RAM đang chạy Docker song song.

---

## Nguồn

- balena, *balenaEngine — a container engine purpose-built for IoT*: <https://www.balena.io/engine>
- balena blog, *Announcing balenaEngine*: <https://blog.balena.io/announcing-balena-a-moby-based-container-engine-for-iot/>
- Rugix, *Docker Containers on Embedded Linux: A Practical Guide* (2026-12): <https://rugix.org/blog/docker-containers-embedded-linux/>
- embeddedbits.org, *Using containers on embedded Linux*: <https://embeddedbits.org/using-containers-on-embedded-linux-embeddedbits/>
- Toradex, *Torizon OS Technical Overview*: <https://developer.toradex.com/torizon/torizoncore/torizoncore-technical-overview/>
- Red Hat, *An introduction to crun*: <https://www.redhat.com/en/blog/introduction-crun>
- youki docs (benchmark create+start+delete): <https://youki-dev.github.io/youki/>
- safeguard.sh, *Container Runtime Showdown: runc vs crun vs gVisor in 2026*: <https://safeguard.sh/resources/blog/container-runtime-runc-vs-crun-vs-gvisor-2026>
- techreport.ngo, *Notes on running containers with bubblewrap*: <https://techreport.ngo/engineering/notes-on-running-containers-with-bubblewrap/>
- udocker (indigo-dc): <https://github.com/indigo-dc/udocker>
- oci2bin (image thành 1 file thực thi): <https://github.com/latedeployment/oci2bin>
- iximiuz, *awesome-container-tinkering / RUNTIMES.md* (bản đồ runtime): <https://github.com/iximiuz/awesome-container-tinkering/blob/main/RUNTIMES.md>
- Số liệu Docker/minicontainer trên box: `progress/VERIFICATION_LOG.md` mục 0k.
