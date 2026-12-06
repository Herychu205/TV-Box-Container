# Results — 2026-12-06

Binary under test: **minicontainer 2.2.0, aarch64 musl static, 321.384 B, sha256 `afe23800ab6b994e…`**
(built on the laptop, deployed to `/usr/local/bin/minicontainer` on the box).
Box: Amlogic S905W, aarch64, Ubuntu 26.04, kernel `6.18.38-meson64`, 1.8 GB RAM, cgroup v2,
Docker + containerd also running (`portainer`, `samba`).
Laptop: x86_64, no root, no Docker daemon — the laptop half of each task is native.

| # | Task | Direction | Checks | Result |
|---|------|-----------|--------|--------|
| 01 | static site over `-p 18081:8080` | laptop → box | 3 | PASS |
| 02 | JSON API `/health`, `/add` | laptop → box | 2 | PASS |
| 03 | SQLite on a bind-mounted volume | laptop → box | 3 | PASS |
| 04 | periodic worker, `stop`/`start` | laptop → box | 2 | PASS |
| 05 | two containers on a bridge, by name | laptop → box | 2 | PASS |
| 06 | two services on one bridge: web + worker, `run -d` / `ps` / `stop`+`rm` | laptop → box | 3 | PASS |
| 07 | one C source, x86_64 **and** aarch64, same hash | laptop → box | 3 | PASS |
| 08 | same HAL code, `amlogic` vs `pc_x86` | laptop + box | 3 | PASS |
| 09 | tight cgroup budget | laptop → box | 6 | PASS |
| 10 | built on the box, exported for x86_64, run on the laptop | box → laptop | 6 | PASS |
| | | | **33** | **33 PASS / 0 FAIL** |

Per-task transcripts (commands, cgroup values read back, HTTP bodies, sha256 sums, bundle layout)
are the `*.log` files next to this one. The shipped bundle from task 10 is kept as
`rev-x86_64.tgz` (35.655.473 B).

## Bugs found by this suite and fixed in the binary above

| Found by | Bug | Fix |
|---|---|---|
| task 03 | `build` cache keyed only on the instruction text replayed one image's `RUN` layer over another's `COPY` files (`t03db:1` contained task 02's `app.py`) | cache key now includes a content fingerprint of the build context |
| task 09 | the builder copied the host's `/etc/resolv.conf` **into** the image for every `RUN` | the file is bind-mounted only for the `RUN`; the image keeps what the Dockerfile wrote |
| tasks 01/02 | `-p HOST:CTR` with `--net=host` published nothing and said nothing | hard error: `-p/--publish needs --net=bridge` |
| task 10 prep | `pull --platform=linux/aarch64` rejected while `linux/arm64` worked | OCI arch names normalized (`aarch64`/`arm64`, `x86_64`/`amd64`, …) |
| task 09 | a bridge container had no `/etc/hosts` entry for itself, so Python's `HTTPServer` waited 13-20 s in `getfqdn()` before listening | generated hosts file starts with the container's own IP, name and hostname |

## One open observation

With `--cpu=20` (`cpu.max = 20000 100000`) on this kernel, a container sitting in a blocking
`accept()` keeps the quota pinned at ~20 % CPU and the service stays unreachable for 20 s+, while a
`select()` loop under the same quota sleeps normally. Task 09 therefore asserts that the quota is
applied and really throttles (`nr_throttled > 0`) and that the service answers under the
memory/pids budget, rather than claiming the CPU-limited case works. Follow-up: repeat with a
hand-made cgroup outside the runtime to decide whether this is the kernel or the runtime.

## Full suite on the same binary

| Suite | Result |
|---|---|
| `test.sh` | 203 PASS / 0 FAIL / 1 SKIP / 204 (SKIP is `P3.8 --emulate`) |
| `test-compat.sh` (with `IR_ROOTFS`) | 14 PASS / 0 FAIL / 0 SKIP |
| `smoke-docker.sh` | 23 PASS / 0 FAIL |
| `smoke-ui.sh` | 10 PASS / 0 FAIL |
| `smoke-sdk.sh` | 11 PASS / 0 FAIL |
