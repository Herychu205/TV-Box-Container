# minicontainer

[![Build and Release](https://github.com/NAMKHANH145/TV-Box-Container/actions/workflows/build.yml/badge.svg)](https://github.com/NAMKHANH145/TV-Box-Container/actions/workflows/build.yml)

A zero-daemon container runtime in C for small Linux devices — one static binary, no background
service, no containerd, no runc. It runs OCI/Docker images and rootfs tarballs on a 1.8 GB TV Box
(Amlogic S905W, aarch64, cgroup v2 only) and on ordinary x86_64 Linux.

**v2.1.0** · aarch64 musl binary **~290 KiB** · `0 MB` RAM when idle · MIT

## Why

| | minicontainer | Docker on the same box |
|---|---|---|
| Idle processes | **0** (nothing runs until you run a container) | dockerd + containerd |
| Engine size | **~290 KB** (one static binary) | hundreds of MB |
| Install | copy one file | package manager + daemon + service |
| Root filesystem switch | `chroot` (works under this kernel's userns) | overlayfs + pivot_root |
| Scope | run images, pull, build, logs, A/B update | full Docker platform |

It is deliberately small: namespaces + cgroup v2 + seccomp in ~6k lines of C. No HTTP API, no
management socket, no persistent supervisor.

## Quickstart (60 seconds)

```bash
# 1. install the release binary (supported: x86_64, aarch64, armv7l, riscv64)
curl -fsSL https://github.com/NAMKHANH145/TV-Box-Container/releases/latest/download/install.sh | sudo sh

# 2. check the kernel and permissions
sudo minicontainer check

# 3. khong nho flag? wizard hoi tung buoc, co gia tri mac dinh
sudo minicontainer wizard

# 4. run a container from an image
sudo minicontainer pull alpine:3.19
sudo minicontainer run --image=alpine-3.19 --ram=64M /bin/sh -c 'cat /etc/alpine-release'

# 5. detached + logs
sudo minicontainer run -d --name web --image=alpine-3.19 --ram=64M /bin/sleep 300
sudo minicontainer ps
sudo minicontainer logs web
sudo minicontainer stop web && sudo minicontainer rm web

# 6. serve something over the bridge (busybox httpd; ports < 1024 are not bindable)
sudo minicontainer pull busybox:latest
sudo minicontainer run -d --name web --image=busybox-latest --ram=32M --net=bridge -p 8080:8080 \
  /bin/sh -c 'mkdir -p /tmp/www && echo hello > /tmp/www/index.html && exec httpd -f -p 8080 -h /tmp/www'
curl http://127.0.0.1:8080/
sudo minicontainer stop web && sudo minicontainer rm web
```

Need nginx? It drops privileges (`user nginx;`) and fails with `initgroups: EPERM` under the
mapped-root userns. Use the shipped recipe instead:

```bash
sudo minicontainer pull nginx:alpine
sudo minicontainer build -t recipe-nginx:1 recipes/nginx
sudo minicontainer run -d --name web --image=recipe-nginx:1 --ram=64M --net=bridge -p 8080:8080 \
  nginx -g 'daemon off;'
curl -s http://127.0.0.1:8080/ | grep -o 'nginx recipe is running'
```

No network? Use a rootfs tarball or an OCI layout on disk:

```bash
sudo minicontainer pull base-mini --url=/srv/rootfs --dest=/opt/rootfs --sha256=<sum>
sudo minicontainer run --rootfs=/opt/rootfs /bin/sh
```

## Where it runs

One static Linux binary (musl, ~350 KB), no daemon and no libc dependency:

| Host | Status |
|---|---|
| Linux aarch64 / x86_64 / armv7l / riscv64 | runs containers directly (root needed: user namespaces + cgroup v2) |
| Windows | inside **WSL2** (Ubuntu/Debian): copy the binary, `chmod +x`, same commands |
| macOS | inside a Linux VM (or the Docker Desktop VM); the kernel features it needs do not exist on Darwin |
| Any OS, no Linux | can still carry the file: a bundle is an ordinary `.tar.gz` |

Containers move between CPUs with `ship`, and the file carries everything it needs:

```bash
# on the box (aarch64), for the laptop as well
sudo minicontainer ship --container app --arch=aarch64,x86_64 -o app.tar.gz

# on the laptop (x86_64) - it picks the x86_64 variant by itself
sudo minicontainer ship --unpack app.tar.gz
sudo minicontainer start app
```

The bundle holds one ready rootfs per CPU (base image + the files you changed), so the other
machine needs no network and no second build. `--arch` defaults to this machine; the menu asks
which machines should run it. The base image for another CPU is downloaded once, on the packing
machine.

## Ship one image to another architecture

Build only the native image on the small box. `export --arch` reads the image's `base=` and
`delta` provenance, pulls the target base once, copies the app files, and packages both variants
into one bundle. No qemu, no second build, no temporary image in the store.

```bash
# on the box (aarch64)
sudo minicontainer export --arch=x86_64 weather-arm-1 -o weather-multi.tar.gz
# -> aarch64.tar + x86_64.tar + multiarch.json

# on the x86_64 laptop
sudo minicontainer import weather-multi.tar.gz
# import: bundle da kien truc - chon bien the x86_64 (may nay x86_64)
sudo minicontainer run --image=weather-arm-1 python /app/weather.py
```

If the app delta contains a native ELF for the wrong architecture, export stops with
`cannot normalize: /app/x chua ELF aarch64 (can x86_64)`. Images without provenance need an
explicit `--base=REF`.

## What works

| Area | Commands |
|---|---|
| Containers | `run` (foreground/detached), `ps`, `stats`, `logs`, `exec`, `cp`, `stop`, `rm`, `start`, `restart`, `inspect` |
| Isolation | PID/MNT/UTS/IPC/USER/NET namespaces, seccomp, `--read-only`, `--init`, `--rm` |
| Resources | cgroup v2 `memory.max`/`memory.high`, `cpu.max`/`cpu.weight`, `pids.max`, `io.max`, disk watchdog, `--ulimit` |
| Networking | `host`, `isolated`, `bridge` (veth + NAT), TCP/UDP publish, container names in `/etc/hosts` |
| Images | `pull` from a registry or an OCI layout, `build` from a Dockerfile subset, `load`/`save`/`rmi`, `export`/`import` signed bundles, cross-arch `export --arch` |
| Filesystems | `-v host:container[:ro]` (files and directories), `--device SRC[:DST[:rwm]]`, `--mount bind|tmpfs|proc|devpts`, multiple OCI `mounts[]` |
| Operations | A/B rootfs update with health gate and rollback, signed packages, zstd delta, Prometheus textfile metrics, journald events, hardware watchdog feeder |
| Several services | one `run -d` per service on a shared bridge (name resolution via `/etc/hosts`), `service create` systemd unit |
| Diagnostics | `check`, `check --json`, `version --json` |

## Start in two commands

```bash
minicontainer setup     # checks kernel/userns/cgroup/iptables, writes defaults, offers the first image
minicontainer           # full-screen menu: containers / create / run / images / settings / doctor / ship / update
```

`minicontainer` with no arguments opens a **full-screen menu** (arrow keys, `hjkl`, `1-9`, `q`)
when stdin is a terminal; without a TTY it prints the grouped usage and exits, so scripts and CI
never hang. Every action prints the equivalent CLI command before running it, and the settings
screen persists image/name/ram/cpu/net/ports/volume/detach to `/etc/minicontainer/ui.conf`
(`MC_UI_CONF` overrides it). No ncurses, no Python — the menu lives in the same 317 KiB binary.

```text
minicontainer wizard | menu | setup [--yes] | help [command]
minicontainer run [--name=ID] [-d] [--rm] [--restart=no|on-failure|always] [--init]
                 [--rootfs=DIR | --image=NAME] [--ram=64M] [--cpu=20] [--pids=64]
                 [--memory-high=32M] [--cpu-weight=100] [--io=1M] [--disk=100M]
                 [--net=host|isolated|bridge] [-p 8080:80[/udp]] [-v SRC:DST[:ro]]
                 [--device=SRC[:DST[:rwm]]] [--env=K=V] [-w DIR] [--read-only]
                 [--seccomp=default|strict|FILE.json] [--ulimit nofile=1024]
                 [--health-cmd=CMD] CMD [ARGS...]
minicontainer docker run [Docker-like flags] IMAGE [CMD...]   # facade over run
minicontainer ps|stats|logs|inspect|stop|rm|start|restart|shell|exec|cp ...
minicontainer pull REF | pull --offline=DIR | images | load | save | rmi | gc
minicontainer build -t NAME:tag [-f Dockerfile] [--no-cache] [--platform=linux/arm64] CONTEXT
minicontainer export IMAGE -o BUNDLE | export --arch=ARCH [--base=REF] IMAGE -o MULTI | import BUNDLE [--verify=KEY]
minicontainer metrics [--stdout] [--dir=DIR]
minicontainer watchdog [--pid=PID] [--timeout=30] [--device=/dev/watchdog]
minicontainer check [--json] | version [--json] | sdk init|pack | service create
```

## Device access and the Docker-like CLI

`--device=SRC[:DST[:rwm]]` is stronger than a plain `-v` bind: the runtime checks that `SRC`
is a char/block device, creates a **file** mount target, and maps container gid 0 to the
node's host gid. A normal `crw-rw---- root:input` evdev node therefore works without
`chmod 666` on the host. This was verified on the S905W with the real `meson-ir` driver:

```bash
minicontainer run --rootfs=/tmp/ir-rootfs \
  --device=/dev/input/event0:/dev/input/event0 \
  /bin/ird --probe --device /dev/input/event0
# {"ok":true,...,"name":"meson-ir",...}
```

The optional facade translates familiar Docker flags and then execs the same binary as `run`:

```bash
minicontainer docker run --rm --device=/dev/null --entrypoint=/bin/sh \
  alpine-3.19 -c 'test -c /dev/null && echo ok'

# inspect the translation without running anything
minicontainer docker run --dry-run --rm --device=/dev/null --name=ir \
  --entrypoint=/bin/ird alpine-3.19 --probe --device /dev/input/event0
```

It supports `--name`, `--device`, `-e/--env`, `-v/--volume`, `--mount`, `-w`, `-u`,
`-p/--publish`, `--network=host|none|bridge`, `--rm`, `--init`, `--read-only`,
`--restart`, `--entrypoint`, `--memory`/`-m`, `--cpus` (only `(0,1]` and at least `0.01`; native `--cpu`
is an integer percentage of one core, so finer values are rejected instead of rounded to zero),
`--hostname`, `-d`, and `--dry-run`. `-i`/`-t`/`-it`/`-dit` are accepted as no-ops (stdio is
inherited; no TTY is allocated). Unsupported flags fail loudly. It is **not** Docker and never
starts a Docker daemon; `--entrypoint` plus a command is passed as an explicit argv to `run`.
Without `--network`, it keeps the native default (`host`), not Docker's `bridge`; pass
`--network=bridge` to opt in explicitly.

## Going inside a container (and coming back out)

`shell` puts you in the container with a prompt that says so, and leaving it does **not** stop the
container - the `conda activate` idea:

```bash
sudo minicontainer shell web1          # prompt becomes:  mc(web1) / #  ... exit / Ctrl-D to leave
sudo minicontainer exec web1           # same thing
sudo minicontainer shell web1 /bin/ls  # one command instead of a shell
# exit -> "left web1 - it is still running (stop: minicontainer stop web1)"
```

Inside, `PS1` and `MC_CONTAINER` are exported, so scripts can tell where they are. In the menu:
Containers -> a running container -> **Enter it (interactive shell)**; after leaving, the container is
still listed as RUNNING and you can enter again, stop it or remove it. Create offers to enter a
container right after it starts.

## Ship: one file in, one file out

`Ship` packs an image into **one** `.tar.gz` you hand over yourself — no registry, no network, no
scp step inside the tool. The file holds `manifest.json` (name/arch/size/sha256) and `image.tar`
(config, env, argv, rootfs). On the other machine: Ship → Unpack, then run the name it prints.

```bash
minicontainer export myapp:1 -o myapp.tar.gz            # one file
minicontainer export --arch=aarch64 myapp:1 -o myapp-arm.tar.gz
minicontainer import myapp.tar.gz                        # other machine
```

## The image catalog (menu → Images)

`catalog/apps.json` is a short list of ready images with one line about each. The menu downloads it
once, caches it, and lets you pull with `Enter` and no typing; `MC_CATALOG_URL` points it at another
JSON file and `MC_CATALOG_FILE` uses a local one (so the screen also works with no network).
Format and rules: [catalog/README.md](catalog/README.md).

## Several services on one box

There is no compose engine any more (removed in 2.2.0). Two services are two containers on the same
bridge, and the bridge writes every container into `/etc/hosts` under its name, so `web` reaches
`http://api:8000` with no DNS server:

```bash
sudo minicontainer run -d --name api --image python-3.12-alpine --net=bridge \
     -m 64M python -m http.server 8000
sudo minicontainer run -d --name web --image nginx-1.25-alpine --net=bridge -p 8080:80
sudo minicontainer ps
sudo minicontainer stop web api && sudo minicontainer rm web api
```

> **Removed in 2.2.0:** `minicontainer compose` and the `minicontainer update ...` A/B rootfs
> updater. A device runs one image, and the thing worth updating is the ~330 KB binary itself
> (menu → **Update**, or `install.sh`). `docker compose` is still available for anyone who already
> has it, and the `docker` facade still translates `docker run`.

## Monitoring and watchdog

```bash
# Prometheus node_exporter textfile collector
sudo minicontainer metrics --dir=/var/lib/minicontainer/metrics
# -> minicontainer_up{id="web"} 1
#    minicontainer_memory_bytes{id="web"} ...
#    minicontainer_cpu_seconds_total{id="web"} ...

# Feed /dev/watchdog while a container is alive (box only; magic close on stop)
sudo minicontainer watchdog --pid="$(cat /run/minicontainer/web/pid)" --timeout=30
```

Events (`container start/stop/exit`, `update applied/rolled back`) are sent best-effort to
journald; there is no libsystemd dependency and no event is required for operation.

## Limits (read this before deploying)

- **Linux only**, **root required**, **cgroup v2 only** (no cgroup v1 fallback).
- **No emulation**: a rootfs runs only on its own CPU. A foreign whole-rootfs bundle is refused; use
  `ship --arch=<cpu>` (one ready rootfs per CPU inside the file) or, for images, `export --arch`.
- Root switch uses **`chroot`**, not `pivot_root` (pivot_root returns `EPERM` under this kernel's
  user namespace).
- `--net=bridge` has **no DNS resolver**; containers reach each other by name through
  `/etc/hosts`, while outbound NAT and published ports work. Ports below 1024 cannot be bound
  inside the container.
- Images are OCI/Docker **subset**: no volumes-from, no full compose, no Kubernetes, no rootless.
- `--device` maps **one host gid** (container gid 0) because the user namespace has one gid.
  Multiple device sources with different groups fail loudly; there is no device-cgroup allowlist,
  so DAC permissions and explicit root still matter. The `:r` permission sets a read-only bind
  mount, but that is not a device-cgroup write denial; some char drivers still accept writes.
- Because that gid mapping is container-wide, files the container creates in a bind mount carry
  the device's host gid, and it holds that host group's DAC rights on paths it can see.
- A device node owned `0600 root:root` (for example `/dev/watchdog`) is **not usable** through
  `--device`: the container uid is host 65534 and the group bits are 0, so it returns `EACCES`.
  Use a `0660` node, `chgrp`/`chmod` on the host, or the host-side `minicontainer watchdog`.
- Compose-lite skips unknown service keys, so `devices:` is ignored — pass `--device` to `run`.
- A bind-mount source must be traversable by the mapped container root (host uid 65534). A file
  under a host directory with mode 0700 cannot be opened by the container even though the path
  exists; the runtime reports the `stat`/EACCES error instead of pretending it is "not found".
- The `docker` facade is a small translation layer over `run`, not a Docker-compatible engine.
  Images' `Entrypoint` and `Cmd` are flattened by the image loader, so an explicit command
  replaces the image argv; use `--entrypoint` + command when you need Docker's override shape.
- Docker seccomp JSON is supported through a **name table subset**, not every syscall.
- A rootfs is tied to its CPU: a rootfs of another architecture is refused. Move a container
  between architectures with `ship --arch=<cpu1>,<cpu2>` - each variant carries its own base.
- Hardware numbers for the S905W (p50 latency, OOM behavior, watchdog reset) are recorded in
  [progress/VERIFICATION_LOG.md](progress/VERIFICATION_LOG.md); the CI numbers below are x86_64.

See [COMPAT.md](COMPAT.md) for a requirement-by-requirement table with verification commands.

## Support model

| Version | Status |
|---|---|
| latest (v2.2.x) | supported |
| previous minor (v2.1.x) | security fixes only |
| older | unsupported |

`supported` means the x86_64 test matrix and the release build pass, and the aarch64 box
matrix is green. `experimental` means build-verified only: **armv7l and riscv64**. Deprecations
are announced in [CHANGELOG.md](CHANGELOG.md) one minor release before removal.

## Build and test

```bash
cd build
make                         # default: buildroot aarch64 musl toolchain
make CC=gcc STRIP=strip      # native glibc for the local test matrix
make tools                   # bomb/breakout helpers for test.sh

bash test.sh                 # full matrix on the box (root), 204 cases
bash local-test.sh           # same matrix on any root Linux host
bash smoke-sdk.sh            # 11 checks, no root, no box (CI)
bash smoke-docker.sh         # 23 facade flag-translation checks, no root/image (CI)
bash smoke-ui.sh             # 10 help/menu/setup checks (menu driven through a pty), no root (CI)

# focused --device/file-bind/docker-facade checks (box root, not Docker-in-Docker)
MC=/usr/local/bin/minicontainer ROOTFS=/opt/rootfs IMAGE=alpine-3.19 \
  IR_ROOTFS=/tmp/ir-rootfs bash test-compat.sh    # 14 cases
```

Focused layer evidence (S905W, 2026-12-05, artifact `08a9441a…`): **11 PASS / 0 FAIL / 0 SKIP**,
including a real `ird --probe` through `--device=/dev/input/event0`, a real `alpine-3.19` run
through the `docker` facade, a detached `--device` container replayed by `start`, and enforced
read-only file binds via the `mount_setattr` fallback. v2.2.0 re-ran the grown suite on the same
board: **14 PASS / 0 FAIL / 0 SKIP** (adds directory `:ro`, two devices on one gid, and a check
that files created in a bind mount carry the device gid).

Current box evidence (S905W, 2026-12-06, artifact `afe23800…`, v2.2.0, 321,384 B, 0 warnings):
full matrix **205 PASS / 0 FAIL / 1 SKIP / 206** (SKIP is `P3.8` foreign rootfs) and the
`--device`/file-bind/facade layer **14 PASS / 0 FAIL / 0 SKIP / 14**. The matrix ran *while this
same box was also running Docker* (`portainer` + `samba` containers), and left **0 cgroups,
0 bind mounts, 0 state dirs** behind. `run /bin/true` measured **61–68 ms** (T7 in the suite:
58 ms) against **1770 ms** for `docker run --rm alpine:3.19 /bin/true` on the same board.
A ten-workload integration suite (`TEST_10_SUBAGENT/`, both directions: laptop → box and
box → laptop) passes **33/33 checks**, and it is what found five real bugs that are fixed in this
build (build-cache layer mix-up, image `resolv.conf` overwritten, silent `-p` on `--net=host`,
`--platform=linux/aarch64` rejected, no self entry in a bridge container's `/etc/hosts`).
A 24 h soak (`ITER=117000`) is running; live rows are appended to
[progress/SOAK_LIVE.md](progress/SOAK_LIVE.md). Details and every number are in
[progress/VERIFICATION_LOG.md](progress/VERIFICATION_LOG.md).

## Documentation

| File | Content |
|---|---|
| [COMPAT.md](COMPAT.md) | kernel/arch/feature matrix, each row with a verification command |
| [GUIDE.md](GUIDE.md) | detailed build, deploy, command and troubleshooting guide (Vietnamese) |
| [FINAL.md](FINAL.md) | end-to-end architecture, syscall flow, kernel traps, evidence |
| [PLAN_FINAL.md](PLAN_FINAL.md) | v2.0 plan (P0–P6), gates and measured results |
| [TASK.md](TASK.md) | work split, definition of done, handoff |
| [progress/](progress/) | phase logs, changelog, verification evidence |
| [progress/RESEARCH-EMBEDDED-RUNTIMES.md](progress/RESEARCH-EMBEDDED-RUNTIMES.md) | landscape: balenaEngine/Torizon/crun/bubblewrap/udocker/oci2bin, why embedded needs containers, what minicontainer does differently (with measured numbers) |
| [progress/SOAK_LIVE.md](progress/SOAK_LIVE.md) | live rows of the 24 h soak (generated every 2 min, not hand-edited) |
| [progress/RESEARCH-UX-CLI.md](progress/RESEARCH-UX-CLI.md) | CLI/TUI UX: 2026 trends, comparison with Buildroot menuconfig and ESP-IDF, Docker CLI gaps, what v2.2.0 changed |
| [recipes/](recipes/) | nginx, Node, Python, Mosquitto and a two-service gateway |
| [demo-cross-ship/](demo-cross-ship/) | 4 runnable demos (v1 two-way ship, v2 pip wheels per arch, v3 hardware HAL, ML decision tree in both directions: laptop→box and box→laptop, native on each) with logs; one entry point: `bash demo-cross-ship/demo.sh` (menu, prerequisites check) |
| [PLAN_NOV22.md](PLAN_NOV22.md) | plan: promote source packaging into a real `minicontainer pack/unpack` feature |

## Performance (measured 22 Nov 2026)

Same workload on both machines: start a container running `/bin/true`, N=20 runs per runtime,
invoked back-to-back. Docker used `alpine:3.19`; minicontainer used the same Alpine rootfs
(`/opt/rootfs` on the box, an extracted copy inside the privileged harness on the laptop).

| Metric | TV Box S905W (aarch64) | Laptop (x86_64) |
|---|---|---|
| minicontainer start, p50 / p95 / max | **64 / 77 / 95 ms** | **2 / 5 / 19 ms** |
| Docker start, p50 / p95 / max | 1641 / 1743 / 2541 ms | 568 / 593 / 600 ms |
| Speedup | **~26×** | **~284×** |
| minicontainer idle processes / RSS | **0 / 0 KB** | **0 / 0 KB** |
| Docker daemon idle RSS (dockerd + containerd + shims) | 250 MB (256.320 KB) | 120 MB (123.444 KB) |
| minicontainer RSS while container runs | 512 KB | 924 KB |
| Docker daemon RSS increase while container runs | +14.6 MB (14.988 KB) | +10.7 MB (10.912 KB) |
| CPU for one minicontainer run (real / sys) | 0.038 / 0.017 s | 0.002 / 0.002 s |
| CPU for one Docker run (real / user+sys) | 1.679 / 0.136 s | 0.560 / 0.000 s |
| minicontainer binary / state on disk | 292.400 B / 227 MB | 1.205.696 B / 8 KB |
| Docker images + containers on disk | 320.3 MB + 6.3 MB | 211.7 MB + 0 B |

Zero-daemon is measured, not assumed: no `minicontainer` process exists between runs, while
Docker keeps 120–250 MB resident. The 292 KB binary is the shipped musl artifact; the 1.2 MB
x86_64 build exists only for the laptop test harness.

Caveats: on the box both runtimes run directly as root; on the laptop minicontainer runs inside a
privileged `ubuntu:24.04` harness (no passwordless sudo) while Docker runs on the host. The box
Docker daemon was already serving the user's Portainer/Samba containers, so its baseline includes
those shims. These are cold-start latencies of a trivial container, not throughput benchmarks.
Re-measured on the box with v2.1.0 (2026-12-03): 1000 sequential `run /bin/true` calls averaged
**14.9 ms** each (single timer around the loop); the per-run timer variant used above gave
**p50 62 ms / p95 73 ms**, because it spawns two `date` processes per sample. Idle RSS stayed 0 KB.
Churn: 100 start/stop/remove cycles, **0 failed spawns**, 0 cgroups left after cleanup.
Raw numbers and commands: [progress/VERIFICATION_LOG.md](progress/VERIFICATION_LOG.md).

## Security

The attack surface is one setuid-root binary: namespaces + chroot + cgroup + seccomp, no network
listener, no daemon, no management socket. Report vulnerabilities privately as described in
[SECURITY.md](SECURITY.md). Do not open a public issue for an unpatched escape.

## License

MIT — see [LICENSE](LICENSE).

