# TEST_10_SUBAGENT — ten realistic workloads, run in both directions

Ten independent "subagents", each with one concrete job: take a realistic scenario (the kind of
thing people run from a GitHub project), make it work on a **laptop**, ship it to the **TV Box**
(Amlogic S905W, aarch64) and confirm it keeps running there — and the other way round, author and
build on the **TV Box**, ship to the **laptop** (x86_64) and confirm it runs there just as well.
"Different chip architecture must not matter" is the acceptance rule for every task.

```
TEST_10_SUBAGENT/
├── run.sh                 # the harness: runs every task, writes results/<task>.log
├── tasks/<NN_name>/       # one folder per task: Dockerfile + app + compose file
└── results/               # <NN_name>.log (PASS/FAIL lines) + the shipped bundles
```

## How it runs

```bash
BOX=<IP_BOX> SSHPASS_FILE=/tmp/.pass bash TEST_10_SUBAGENT/run.sh
ONES="01 03" BOX=... SSHPASS_FILE=... bash TEST_10_SUBAGENT/run.sh   # only some tasks
```

* Everything on the box happens under `/root/t10/<NN>`; the harness resets that folder and removes
  leftover containers before task 01, so a task can never inherit another task's mess.
* The laptop side is this machine. It has **no root and no Docker daemon**, so the laptop half of a
  task is done natively (`python3`, `gcc`, `sha256sum`, `tar`) and by verifying the artifact the box
  produced. This is stated per task in the results instead of being hidden: containers themselves
  only ever run on the box, which is the real target.
* No IP, password or token is stored in this folder: `BOX` and `SSHPASS_FILE` come from the
  environment, exactly like `make deploy`.

## The ten tasks

| # | Task | Real-world analogue | Direction | What must hold |
|---|------|--------------------|-----------|----------------|
| 01 | static site | nginx serving a built page | laptop → box | page served over `-p 18081:8080`, container RUNNING, request in the logs |
| 02 | JSON API | FastAPI/Flask `/health`, `/add` | laptop → box | both endpoints answer with the right JSON |
| 03 | SQLite volume | edge DB writing to a mounted disk | laptop → box | 5 rows written, DB file really on the host, rows readable again |
| 04 | periodic worker | cron-like ticker writing a volume | laptop → box | writes on schedule, `stop`/`start` continues the same volume |
| 05 | TCP pair on a bridge | two services talking by name | laptop → box | bridge assigns 10.88/16, client resolves `t05s` and gets the echo |
| 06 | two services, one bridge | web + worker, no compose | laptop → box | published port answers, both stay up, `stop`+`rm` by name remove both |
| 07 | cross-arch C probe | one source, two chips | laptop → box | x86_64 binary runs natively, aarch64 build runs in the box container, same computed hash |
| 08 | hardware HAL | one program, two boards | laptop + box | box maps to `amlogic`, laptop to `pc_x86`, both report their own machine |
| 09 | resource limits | a service under a tight cgroup budget | laptop → box | `memory.max`/`pids.max`/`cpu.max` exactly as asked, service answers, quota throttles |
| 10 | reverse bundle | build on the box, ship to x86 | box → laptop | image runs on the box, `export --arch=x86_64` bundle arrives intact (sha256) and the app runs on the laptop |

Task 07 is the "architecture does not matter" proof: the same `probe.c` is compiled twice and must
produce an identical computed value; task 10 is the reverse-direction proof, where the laptop runs
an app tree that was authored, built and normalized on the TV Box.

## What the suite found (and what was fixed because of it)

The point of running real workloads was to break the runtime, not to admire it. Each finding below
was reproduced, fixed in `build/src/`, rebuilt and re-run:

1. **Build cache could silently put the wrong file in an image** (task 03, first run).
   `minicontainer build` keys cached `RUN` layers on the instruction text only, so two
   Dockerfiles with the same `RUN` but different `COPY` sources replayed one layer over the other —
   image `t03db:1` ended up containing task 02's `app.py`. Fixed by folding a **content fingerprint
   of the build context** into the cache key (`ctx_fingerprint()` in `build.c`), and old cache
   entries must be dropped once (`rm -rf /var/lib/minicontainer/build-cache`).
2. **The builder overwrote `/etc/resolv.conf` inside the image** (task 09).
   The DNS file was copied into the rootfs for the duration of a `RUN`, which replaced whatever the
   Dockerfile had shipped and made the image depend on the build host. Now it is **bind-mounted only
   for the RUN** and the image keeps the file the Dockerfile wrote.
3. **`-p HOST:CTR` with `--net=host` silently published nothing** (tasks 01/02, first run).
   The DNAT rules pointed at a container address that only exists in the bridge netns. Now it is a
   hard error that says which flag is missing.
4. **`--platform=linux/aarch64` was rejected while `linux/arm64` worked** (found while restoring the
   base image). `pull` now normalizes both spellings (`aarch64|arm64|arm64/v8`, `x86_64|amd64`, …).
5. **A bridge container had no `/etc/hosts` entry for itself** (task 09).
   Python's `HTTPServer.server_bind()` calls `socket.getfqdn()`; without a hosts entry musl asked DNS
   twice with a 5 s timeout, so every Python service needed ~13-20 s before it listened. The generated
   `/etc/hosts` now starts with the container's own IP, name and hostname.
6. **Open observation, not a minicontainer bug (yet):** with `--cpu=20` (`cpu.max = 20000 100000`) on
   this kernel (`6.18.38-meson64`) a container that sits in a blocking `accept()` keeps the quota
   pinned at ~20 % CPU and the service stays unreachable for 20 s+, while a `select()` loop under the
   same quota sleeps normally. Task 09 therefore checks the quota is applied and really throttles
   (`nr_throttled > 0`) and checks service reachability under the memory/pids budget, instead of
   pretending the CPU case works. Worth a follow-up with a host-side cgroup test.

## Results

See `results/*.log` for the per-task transcript (commands, cgroup files read back, HTTP bodies,
sha256 sums) and the summary printed by `run.sh`.
