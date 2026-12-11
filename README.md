# minicontainer

[![Build and Release](https://github.com/NAMKHANH145/TV-Box-Container/actions/workflows/build.yml/badge.svg)](https://github.com/NAMKHANH145/TV-Box-Container/actions/workflows/build.yml)

A container runtime for small Linux boxes, written in C: **one static file (~340 KB), no daemon,
0 MB RAM when nothing is running.** It runs Docker/OCI images and rootfs tarballs on a 1.8 GB
TV Box (Amlogic S905W, aarch64) and on ordinary x86_64 Linux, and starts a container in
**~60 ms** on the box where `docker run` takes ~1.7 s.

You do not need to learn flags to use it: type `minicontainer` and a full-screen menu walks you
through creating, entering, stopping and shipping containers.

> **Tiếng Việt — bắt đầu nhanh:** cài bằng lệnh `curl … | sudo sh` ở mục [Install](#install),
> chạy `sudo minicontainer check` để kiểm tra máy (thiếu gì nó in luôn cách sửa), rồi gõ
> `sudo minicontainer` để mở menu: phím mũi tên + Enter, `q`/Esc để quay lại.
> Hướng dẫn đầy đủ bằng tiếng Việt: [GUIDE.md](GUIDE.md).

## Install

Pick one.

```bash
# A. release binary (x86_64, aarch64, armv7l, riscv64) - checks SHA256 before installing
curl -fsSL https://github.com/NAMKHANH145/TV-Box-Container/releases/latest/download/install.sh | sudo sh

# B. from source - needs only gcc and make (no cross toolchain)
git clone https://github.com/NAMKHANH145/TV-Box-Container.git
cd TV-Box-Container/build && make && sudo make install
```

`make` picks the best compiler it finds by itself (the Buildroot musl toolchain if present,
otherwise this machine's `cc`). `make help` lists every target.

## First container (3 commands)

```bash
sudo minicontainer check     # is this machine ready? anything missing comes with a "fix:" line
sudo minicontainer setup     # writes defaults and offers to pull a first image
sudo minicontainer           # the menu
```

In the menu: **2 Create a container** → pick an image → `Create`. You land in a shell inside the container
(the prompt shows its name). `exit` leaves the container **running** and brings you back to the
menu; **1 Containers** → `s` goes back in. Every screen has a one-line hint at the bottom.

The same thing from the command line:

```bash
sudo minicontainer pull alpine:3.19                      # stored as alpine-3.19
sudo minicontainer run -d --name app --image=alpine-3.19 sleep 3600
sudo minicontainer shell app                             # go inside; exit keeps it running
sudo minicontainer stop app && sudo minicontainer rm app
```

Mistype a command and it tells you what you probably meant:

```text
$ minicontainer sotp app
minicontainer: unknown command 'sotp'
  did you mean:  minicontainer stop [--timeout N] <id>...
```

## Cheat sheet

| I want to… | Command |
|---|---|
| see what runs | `minicontainer ps` · `stats <id>` · `logs -f <id>` · `inspect <id>` |
| get an image | `pull alpine:3.19` · `images` · `rmi <name>` · `build -t app:1 DIR` |
| start a container | `run [-d] [--name N] --image=IMG [--ram=64M] [--cpu=50] CMD...` |
| go inside / run one command | `shell <id>` · `exec <id> CMD...` |
| copy a file in or out | `cp app:/etc/hosts ./hosts` · `cp ./a.txt app:/tmp/` |
| stop, start, remove | `stop <id>...` · `start <id>` · `restart <id>` · `rm [-f] <id>...` |
| publish a port | `run --net=bridge -p 8080:8080 …` (container ports must be ≥ 1024) |
| mount a folder / a device | `-v /data:/data[:ro]` · `--device=/dev/input/event0` |
| move a container to another machine | `ship --container app -o app.tar.gz` → `ship --unpack app.tar.gz` |
| free disk space | `gc` (`--dry-run` to preview, `--all` includes the build cache) |
| help for one command | `minicontainer help <command>` · everything: `minicontainer --help` |

Familiar with Docker? `minicontainer docker run [docker flags] IMAGE …` translates the common
`docker run` flags to `run` (add `--dry-run` to only print the translation). It is a translator,
not Docker: unsupported flags fail loudly, and the default network stays `host`.

## Common tasks

**A web page on port 8080** (busybox httpd, no recipe needed; write under `/tmp`, because the
container's root is an unprivileged host user and cannot create directories in `/`):

```bash
sudo minicontainer pull busybox:latest
sudo minicontainer run -d --name web --image=busybox-latest --ram=32M --net=bridge -p 8080:8080 \
  /bin/sh -c 'mkdir -p /tmp/www && echo hello > /tmp/www/index.html && exec httpd -f -p 8080 -h /tmp/www'
curl http://127.0.0.1:8080/
```

**nginx** drops privileges, which the single-uid user namespace forbids (`initgroups: EPERM`).
Use the shipped recipe — it is the official image plus a two-line config change:

```bash
sudo minicontainer pull nginx:alpine
sudo minicontainer build -t recipe-nginx:1 recipes/nginx
sudo minicontainer run -d --name web --image=recipe-nginx:1 --ram=64M --net=bridge -p 8080:8080 \
  nginx -g 'daemon off;'
```

More recipes (Node, Python, Mosquitto, a two-service gateway): [recipes/](recipes/).

**Two services that talk to each other.** There is no compose; start one container per service on
the bridge. Each container's name is written into the others' `/etc/hosts`:

```bash
sudo minicontainer pull python:3.12-alpine
sudo minicontainer run -d --name api --image=python-3.12-alpine --net=bridge python -m http.server 8000
sudo minicontainer run --rm --image=busybox-latest --net=bridge wget -qO- http://api:8000/
```

**A device from the host** — `--device` works with ordinary `0660 root:input` nodes, no `chmod 666`:

```bash
sudo minicontainer run --image=alpine-3.19 --device=/dev/input/event0 /bin/sh
```

**Move a container to another machine, even another CPU.** The bundle holds one ready rootfs per
CPU you name, so the other side needs no network and no rebuild, and nothing is emulated:

```bash
sudo minicontainer ship --container app --arch=aarch64,x86_64 -o app.tar.gz   # on the box
sudo minicontainer ship --unpack app.tar.gz && sudo minicontainer start app    # on the laptop
```

`ship --inspect FILE` shows what is inside. To move an *image* instead of a container use
`export [--arch=ARCH] IMAGE -o FILE` / `import FILE`.

What crosses CPUs and how, without emulation:

| In the container | In the other CPU's variant |
|---|---|
| scripts, data, models, Python/JS sources, JVM bytecode | copied as they are |
| pip packages with compiled code (numpy, torch, tensorflow, onnxruntime…) | the **official wheel for that CPU**, same version, fetched by the container's own pip at pack time |
| your own binaries built for both CPUs side by side (`app-x86_64` + `app-aarch64`, e.g. `GOARCH=`) | only that CPU's binary is kept |
| a binary built for one CPU only | refused for the other CPU, loudly, instead of shipping a binary that cannot start |

Python ML stacks need a glibc base (`python:3.12-slim`): torch and tensorflow publish no musl wheels.
Proof with heavy workloads, both directions: [TEST_HEAVY/](TEST_HEAVY/).

**No network on the box?** Use a rootfs directory or tarball: `pull base-mini --url=/srv/rootfs
--dest=/opt/rootfs --sha256=<sum>`, then `run --rootfs=/opt/rootfs /bin/sh`.

## When something goes wrong

| You see | What it means / what to do |
|---|---|
| `check` prints `MISSING` | the line below it starts with `fix:` and says exactly what to run |
| `no image given (and the default rootfs /opt/rootfs is empty)` | add `--image=NAME` (see `images`, or `pull alpine:3.19`) |
| `-p/--publish needs --net=bridge` | publishing a port only works on the bridge: add `--net=bridge` |
| `bind: Permission denied` inside the container for port 80 | ports < 1024 cannot be bound; listen on 8080 and publish `-p 80:8080` |
| `initgroups … EPERM` (nginx, mosquitto, …) | the image drops privileges; use the [recipes/](recipes/) version |
| `EACCES` on a `0600 root:root` device (e.g. `/dev/watchdog`) | make it `0660` with a group, or use the host-side `minicontainer watchdog` |
| a Python server takes ~5 s to start | the image has no `/etc/resolv.conf`; bind a plain address or add one (see [recipes/python](recipes/python/)) |
| `this rootfs is aarch64, this machine is x86_64` | no emulation by design: `ship --arch=<cpu>` or `export --arch=<cpu>` |

More cases and the reason behind each: [COMPAT.md](COMPAT.md) and [GUIDE.md](GUIDE.md) §8.

## Where it runs

| Host | Status |
|---|---|
| Linux aarch64 / x86_64 | supported (tested on the S905W box and on x86_64 laptops) |
| Linux armv7l / riscv64 | experimental (builds in CI, not run on hardware) |
| Windows | inside **WSL2** (Ubuntu/Debian): same binary, same commands |
| macOS | `mac/minicontainer-mac`: one small Lima VM (Apple Virtualization.framework, aarch64 on M-series) running minicontainer built from this repo; same commands, `ship` files land on the Mac — see [mac/README.md](mac/README.md) |

Needs: kernel ≥ 5.0, **cgroup v2**, user namespaces, root (`sudo`). `iptables` only for
`--net=bridge`, `curl` only to pull from a registry. `minicontainer check` tests all of these.

## Limits (read before deploying)

- Linux only, root required, cgroup v2 only (no v1 fallback).
- No emulation: a rootfs runs only on its own CPU (see `ship --arch` above).
- The root switch is `chroot`, not `pivot_root` (`pivot_root` returns `EPERM` under this kernel's
  user namespace).
- The bridge has no DNS server: names resolve through `/etc/hosts`. Outbound NAT and published
  ports work; ports < 1024 cannot be bound inside.
- One uid is mapped (container root → host 65534): `--user` with another uid and images that
  switch users need the recipe approach.
- `--device` maps one host group for the whole container; devices from different groups fail
  loudly. `:r` makes the bind read-only, it is not a device-cgroup write filter.
- OCI/Docker **subset**: no compose (removed in 2.2.0), no volumes-from, no Kubernetes, no rootless.
  Docker seccomp JSON is read through a syscall-name subset.

Full requirement-by-requirement table with a verification command per row: [COMPAT.md](COMPAT.md).

## Performance

Starting a container that runs `/bin/true`, 20 runs per runtime, same Alpine rootfs
(measured 22 Nov 2026; raw data in [progress/VERIFICATION_LOG.md](progress/VERIFICATION_LOG.md)):

| | TV Box S905W (aarch64) | Laptop (x86_64) |
|---|---|---|
| minicontainer start p50 / p95 | **64 / 77 ms** | **2 / 5 ms** |
| Docker start p50 / p95 | 1641 / 1743 ms | 568 / 593 ms |
| Idle processes / RAM | **0 / 0 KB** (Docker: dockerd + containerd, 250 MB) | **0 / 0 KB** (Docker: 120 MB) |
| RAM of the runtime while a container runs | 512 KB | 924 KB |

These are cold starts of a trivial container, not throughput benchmarks. On the box both run as
root; the box's Docker was also serving other containers. 100 start/stop/remove cycles: 0 failed
spawns, 0 cgroups left behind.

## Build and test

```bash
cd build
make                  # build ./minicontainer (0 warnings expected)
make check            # smoke tests: no root, no box, no image (same as CI)
sudo make install     # /usr/local/bin/minicontainer  (PREFIX=… DESTDIR=… to change)

# full suites (root on a real Linux host / the box)
bash local-test.sh    # integration matrix on any root Linux host
bash test.sh          # full matrix on the box
```

Cross builds, release builds and the CI toolchain: [GUIDE.md](GUIDE.md) §2 and
[docs/REPRODUCIBLE.md](docs/REPRODUCIBLE.md). Rules for contributors (and AI agents):
[CONTRIBUTING.md](CONTRIBUTING.md), [AGENTS.md](AGENTS.md).

## Documentation

| File | For |
|---|---|
| [GUIDE.md](GUIDE.md) | full user guide in Vietnamese: build, deploy, every command, troubleshooting |
| [COMPAT.md](COMPAT.md) | kernel/arch/feature matrix, each row with a command that proves it |
| [CHANGELOG.md](CHANGELOG.md) | what changed in each version |
| [docs/FINAL.md](docs/FINAL.md) | architecture: modules, syscall flow of `run`, kernel traps, evidence |
| [docs/](docs/) | plans, task split, report and slides of the course project |
| [progress/](progress/) | phase logs and every measured number (history, not current state) |
| [recipes/](recipes/) · [demo-cross-ship/](demo-cross-ship/) · [catalog/](catalog/) | ready images, cross-CPU demos (`bash demo-cross-ship/demo.sh`), the menu's image list |

## Security

One root binary: namespaces + chroot + cgroup v2 + seccomp; no network listener, no daemon, no
socket. Report vulnerabilities privately as described in [SECURITY.md](SECURITY.md) — not in a
public issue.

## License

MIT — see [LICENSE](LICENSE).
