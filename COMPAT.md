# Compatibility

`minicontainer` is a Linux runtime, not a portability layer. Every row below is a real requirement
with the command used to check it. If a mandatory row fails, `minicontainer check` exits non-zero.

## Mandatory

| Requirement | Why | Verify |
|---|---|---|
| Linux kernel ≥ 5.0 | user namespaces, cgroup v2, modern seccomp | `uname -r` |
| cgroup v2 mounted at `/sys/fs/cgroup` | memory/cpu/pids/io limits; **no cgroup v1 fallback** | `test -f /sys/fs/cgroup/cgroup.controllers && cat /sys/fs/cgroup/cgroup.controllers` |
| user namespaces enabled | uid/gid mapping for the container | `cat /proc/sys/user/max_user_namespaces` (or `kernel.unprivileged_userns_clone=1`) |
| root | `chroot`, cgroup creation and mount setup | `id -u` → `0` |
| `/bin/sh` in every rootfs/image | health checks, shell commands | `test -x /opt/rootfs/bin/sh` |
| xattr support on the data filesystem | preserve file capabilities from image layers | `setfattr -n user.test -v 1 /var/lib/test && getfattr -n user.test /var/lib/test` |
| writable `/run` and `/var/lib` | state and image store | `minicontainer check --json` |

## Feature requirements

| Feature | Requirement | Verify |
|---|---|---|
| `--net=bridge` | `ip` (iproute2) and `iptables` with NAT | `command -v ip iptables && iptables -t nat -L` |
| `pull registry` | `curl` and outbound HTTPS | `minicontainer check` (`curl` row) |
| catalog | `curl` for the first fetch; afterwards the cached JSON is used | `MC_CATALOG_FILE=… minicontainer menu` |
| `--seccomp=FILE.json` | JSON profile using syscall names in the built-in subset | `minicontainer run --seccomp=profile.json ...` |
| `--verify=KEY` / `pull --sig=KEY` | `openssl` on the host, plus a **pure Ed25519** minisign signature (algorithm `Ed`); the newer prehashed `ED` mode (Ed25519ph + BLAKE2b-512) is **not** accepted — sign with `build/sign-package.py` | `minicontainer pull alpine:3.19 --sig=key.pub` |
| hardware watchdog | `/dev/watchdog` exposed by the board | `test -c /dev/watchdog` |
| journald events | `/run/systemd/journal/socket` (optional) | `test -S /run/systemd/journal/socket` |
| `shell` / `exec <id>` | a `/bin/sh` inside the image, and the container running | `minicontainer shell <id>` |
| `service create` | systemd | `systemctl --version` |
| OCI bundle | `ociVersion` subset, `process.args`, `env`, `cwd`, `mounts[]` | `minicontainer oci-run BUNDLE` |

## Architectures

| Arch | Binary | Status |
|---|---|---|
| x86_64 | musl static (CI) / glibc static (local tests) | supported; full local matrix passes |
| aarch64 | musl static (release) | **verified on S905W** (`6.18.38-meson64`): 203 PASS / 0 FAIL / 1 SKIP of 204 (v2.2.0), plus 14/0/0 device suite |
| armv7l | musl static (CI) | build-only, experimental |
| riscv64 | musl static (CI) | build-only, experimental |
| i386 | not released | build may work, unsupported |

## Root filesystem

| Item | Support |
|---|---|
| Buildroot rootfs | yes (primary target) |
| Alpine / musl | yes (absolute `/bin/sh → /bin/busybox` symlinks are handled) |
| glibc images | yes if the rootfs ships its own loader and libs |
| overlayfs | used by the image store; `chroot` is used at runtime |
| `pivot_root` | **not used** — returns `EPERM` under this kernel's userns |
| read-only rootfs | `--read-only`; writable paths become tmpfs, symlinks are skipped |
| writes inside an image rootfs | only where the image is world-writable (`/tmp`); the rest is owned by the unmapped host root and returns `EACCES`. Use `-v`, `--mount tmpfs`, or `export`/`import` for writable layers |
| images that drop privileges (`user nginx;`, Dockerfile `USER`) | **fails at start** — `setgroups`/`initgroups` returns `EPERM` in the mapped-root userns (nginx:alpine errors on `/var/cache/nginx`). Use the shipped `recipes/*` images (`user root; master_process off;`, mosquitto `user root`) or run the binary as root |
| device nodes inside images | rejected by image extraction; `/dev` is created by the runtime |
| host device passthrough | `--device=SRC[:DST[:rwm]]` bind-mounts existing char/block nodes; all sources must share one host gid, mapped to container gid 0. No cgroup device allowlist; DAC and driver checks still apply. `:r` is mount-level only, so a driver may still accept writes. |
| regular-file bind | `-v HOST_FILE:CTR_FILE` is supported; the target is created as a regular file, not a directory. |
| read-only bind | `:ro` is enforced with a legacy remount or `mount_setattr(MOUNT_ATTR_RDONLY)`; it is not a substitute for device-level access control. |
| device node `0600 root:root` | **not usable** — the container runs as host uid 65534 and the group bits are 0, so `--device=/dev/watchdog` style nodes return `EACCES`. Use a `0660` node or `chgrp`/`chmod` on the host. |
| side effect of the device gid map | the whole container gets gid 0 == the device's host gid: files it creates in a bind mount carry that gid, and it holds that host group's DAC rights on paths it can see. Visible with `stat -c %g` on a file the container wrote. |

## Networking

| Item | Support |
|---|---|
| `--net=host` | yes (shares the host netns) |
| `--net=isolated` | yes (new netns, `lo` up) |
| `--net=bridge` | yes, 10.88.0.0/16, veth + iptables NAT |
| DNS between containers | **no resolver**; names work through the `/etc/hosts` the bridge writes (`getent hosts <name>`, `ping <name>`) |
| outbound NAT from bridge | yes (MASQUERADE of `10.88.0.0/16` onto the uplink; `ping 1.1.1.1` verified) |
| TCP/UDP publish | yes, `-p host:container[/udp]` — from the LAN (`PREROUTING`) **and** from the host itself (`OUTPUT` + `route_localnet` on `mcbr0`). Needs `--net=bridge`: with `--net=host` there is no container address to forward to, and v2.2.0 refuses the combination instead of publishing nothing silently |
| container's own name | the bridge writes the container's IP, name and hostname into `/etc/hosts`, so `socket.getfqdn()`/`hostname -f` resolve instantly instead of waiting on DNS |
| DNS inside bridge | still **no working resolver** (only `/etc/hosts`): ship a reachable `nameserver` in the image if the app needs real DNS. A `127.0.0.1` nameserver fails fast, but musl still waits ~10 s on a nameserver it cannot reach |
| container port < 1024 | **no** (`CAP_NET_BIND_SERVICE` is not granted) |
| `--user <non-zero uid>` | **no** — the user namespace maps exactly one uid (`0 -> 65534`), so `setuid(1000)` is `EINVAL`; `--user 0:0` works |
| image without a `/proc` directory | **yes** — the mount point is created on the host side before the userns starts |

## Explicitly unsupported

- cgroup v1 kernels, non-Linux hosts.
- Rootless operation (the runtime needs root; userns is used *inside* the container).
- Full Docker Compose, Kubernetes, Swarm, image push, buildkit.
- GPU, swap accounting, NUMA, and a cgroup device allowlist (device nodes are bind-mounted, not allowlisted).
- Live migration, checkpoint/restore.
- Docker `default.json` seccomp profiles that reference syscalls outside the built-in name table.
- Running a container as non-root (`--user <uid≠0`) — see row above; the userns maps exactly one uid.
- `minicontainer docker ...` as a Docker engine: it is a flag translator over `run` (no daemon, no
  image `Entrypoint`/`Cmd` layering, no `--privileged`, no TTY allocation — `-i`/`-t` are no-ops).

## Verified environment

The numbers in this repository were produced on:

- x86_64, Ubuntu 22.04 / Ubuntu 24.04 privileged container, host kernel `6.8.0-124-generic`:
  **186 PASS / 0 FAIL / 10 SKIP** of 196 with the CI job's own command (`bash local-test.sh`) at v2.1.0.
- aarch64 musl: 329,584 bytes (local Buildroot toolchain), 0 warnings.
- S905W, Ubuntu 26.04, kernel `6.18.38-meson64`, 1.8 GB RAM, root **at v2.2.0 (2026-12-06)**:
  `bash test.sh` **203 PASS / 0 FAIL / 1 SKIP (204 total)**, `test-compat.sh` **14/0/0**,
  `run /bin/true` **58–68 ms** (`docker run --rm alpine:3.19 /bin/true` on the same board: 1770 ms),
  matrix run with Docker's own `portainer`+`samba` containers up, and **0 cgroups / 0 mounts /
  0 state** left after it. Earlier (v2.1.0) figures: 195/0/1 of 196, p50 59–67 ms, five reboots with
  live containers leaving no cgroup/veth/iptables/state, `/dev/watchdog` feeding and resetting the
  board, journald receiving `container start/exit`, five recipes plus a microservice shipped from a
  laptop.
- Four architectures build under the 336 KiB gate (300 KiB before v2.2.0): aarch64 277,400 / armv7l 260,092 /
  riscv64 248,696 / x86_64 253,136 bytes at v2.1.0 (aarch64 is 329,584 B at v2.2.0), and
  `install.sh` installs the right asset for each.
- `build/smoke-docker.sh` (23 checks) and `build/smoke-sdk.sh` (11 checks) run without root on every
  push; they also pass against the shipped aarch64 binary under `qemu-aarch64-static`.

At v2.2.0 `test.sh` grew from 196 to **204 cases** and `test-compat.sh` from 11 to **14**; both were
re-measured on the box (see above). Still pending: the 24 h soak (`ITER=117000`, started
2026-12-06 23:49 box time; live rows in [SOAK_LIVE.md](SOAK_LIVE.md)).

Still pending: 24 h soak (deferred on purpose). See
[progress/VERIFICATION_LOG.md](progress/VERIFICATION_LOG.md).
