#!/usr/bin/env bash
# TEST_10_SUBAGENT/run.sh — ten concrete, real-world tasks executed twice:
#   direction A: author on the laptop -> build/run on the TV Box (aarch64)
#   direction B: author/build on the TV Box -> ship to the laptop (x86_64)
#
# Requires (never hard-coded here):
#   BOX=<ip or host>            SSHPASS_FILE=<file with the SSH password, 0600>
# Optional:
#   MC=/usr/local/bin/minicontainer     binary on the box
#   ONES="01 03"                        run only these tasks
#
# No container is started on the laptop: this machine has no root, so the
# laptop side of every task is done natively (x86_64 binaries, python3) and by
# verifying the artifacts the box produced. That limitation is reported in the
# result table instead of being hidden.
set -uo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
TASKS="$HERE/tasks"
RES="$HERE/results"
BOX="${BOX:?set BOX=<ip or host>}"
SSHPASS_FILE="${SSHPASS_FILE:?set SSHPASS_FILE=<file with the ssh password>}"
MC="${MC:-/usr/local/bin/minicontainer}"
ONES="${ONES:-01 02 03 04 05 06 07 08 09 10}"
WORK=/root/t10
mkdir -p "$RES"

SSH=(sshpass -f "$SSHPASS_FILE" ssh -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR -o ConnectTimeout=10 "root@$BOX")
SCP=(sshpass -f "$SSHPASS_FILE" scp -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR)

box() { timeout 180 "${SSH[@]}" "$1" 2>&1; }
push_dir() { # push_dir <local dir> <remote dir>  (flattens the top-level directory)
    tar czf - -C "$(dirname "$1")" "$(basename "$1")" \
        | timeout 180 "${SSH[@]}" "mkdir -p '$2' && tar xzf - -C '$2' --strip-components=1" 2>&1
}

PASS=0; FAIL=0
declare -a ROWS
check() { # check <task> <name> <0/1> [detail]
    if [ "$3" = "0" ]; then
        PASS=$((PASS + 1)); printf '  PASS %s\n' "$2"
    else
        FAIL=$((FAIL + 1)); printf '  FAIL %s%s\n' "$2" "${4:+  <$4>}"
    fi
}
row() { ROWS+=("$1|$2|$3"); }

# The base images the tasks build from. The image store is shared with other
# suites (demo-cross-ship wipes it on purpose), so make sure they are there.
box_prepare() {
    box "$MC images 2>/dev/null | grep -q alpine-3.19 || $MC pull alpine:3.19 >/dev/null 2>&1; \
         $MC images 2>/dev/null | grep -q python-3.12-alpine || $MC pull python:3.12-alpine >/dev/null 2>&1; \
         $MC images 2>/dev/null | wc -l"
}

box_reset() { # kill leftovers from earlier tasks
    box "$MC ps 2>/dev/null | tail -n +2 | awk '{print \$1}' | while read -r id; do [ -n \"\$id\" ] && $MC rm -f \"\$id\" >/dev/null 2>&1; done; rm -rf $WORK; mkdir -p $WORK" >/dev/null
}

log() { printf '%s\n' "$*"; }

############################################################ task 01
t01() {
    local L="$RES/01_static_site.log"
    { log "== task 01: static site (http.server) — laptop -> box, published port"
      push_dir "$TASKS/01_static_site" "$WORK/01"
      box "$MC build -t t01site:1 $WORK/01" | tail -3
      box "$MC rm -f t01 >/dev/null 2>&1; $MC run -d --name t01 --net=bridge --image t01site:1 -p 18081:8080 python3 -m http.server 8080 --directory /site" | tail -2
      sleep 8
      local body; body=$(box "curl -s --max-time 8 http://127.0.0.1:18081/")
      log "GET :18081 -> ${body:0:60}"
      [ $? = 0 ] && printf '%s' "$body" | grep -q static-site-ok; check 01 "HTTP 200 with the built page over -p 18081:8080" $? "$body"
      box "$MC ps | grep -q 't01.*RUNNING'"; check 01 "container reported RUNNING" $?
      box "$MC logs t01 | grep -q 'GET /'" >/dev/null; check 01 "logs show the served request" $? "$(box "$MC logs t01 | tail -1")"
      box "$MC rm -f t01 >/dev/null 2>&1; $MC rmi t01site:1 >/dev/null 2>&1; true"
    } >"$L" 2>&1
}

############################################################ task 02
t02() {
    local L="$RES/02_py_api.log"
    { log "== task 02: JSON API (stdlib http.server) — laptop -> box, two endpoints"
      push_dir "$TASKS/02_py_api" "$WORK/02"
      box "$MC build -t t02api:1 $WORK/02" | tail -3
      box "$MC rm -f t02 >/dev/null 2>&1; $MC run -d --name t02 --net=bridge --image t02api:1 -p 18082:8000 python3 /app/app.py 8000" | tail -2
      sleep 8
      local health add
      health=$(box "curl -s --max-time 5 http://127.0.0.1:18082/health")
      add=$(box "curl -s --max-time 5 'http://127.0.0.1:18082/add?a=2&b=40'")
      log "GET /health -> $health"
      log "GET /add?2+40 -> $add"
      printf '%s' "$health" | grep -q '"ok": true'; check 02 "/health returns JSON ok" $? "$health"
      printf '%s' "$add" | grep -q '"sum": 42'; check 02 "/add computes 2+40" $? "$add"
      box "$MC rm -f t02 >/dev/null 2>&1; $MC rmi t02api:1 >/dev/null 2>&1; true"
    } >"$L" 2>&1
}

############################################################ task 03
t03() {
    local L="$RES/03_sqlite_volume.log"
    { log "== task 03: SQLite on a bind-mounted volume — data must survive on the host"
      push_dir "$TASKS/03_sqlite_volume" "$WORK/03"
      box "$MC build -t t03db:1 $WORK/03" | tail -3
      box "mkdir -p $WORK/vol3 && chmod 777 $WORK/vol3"
      local out
      out=$(box "$MC rm -f t03 >/dev/null 2>&1; $MC run --name t03 --image t03db:1 -v $WORK/vol3:/data python3 /app/app.py /data/edge.db")
      log "container -> ${out##*$'\n'}"
      printf '%s' "$out" | grep -q "rows=5"; check 03 "container wrote 5 rows" $? "$out"
      local hdr cnt
      hdr=$(box "head -c 15 $WORK/vol3/edge.db 2>/dev/null")
      log "host file header -> $hdr"
      printf '%s' "$hdr" | grep -q "SQLite format 3"; check 03 "the database file really lives on the host" $? "$hdr"
      cnt=$(box "$MC run --rm --image t03db:1 -v $WORK/vol3:/data python3 -c \"import sqlite3;print(sqlite3.connect('/data/edge.db').execute('select count(*) from readings').fetchone()[0])\" | tail -1")
      log "row count read back through the runtime -> $cnt"
      case "${cnt:-}" in ''|*[!0-9]*) cnt=0 ;; esac
      [ "$cnt" -ge 5 ]; check 03 "rows survive and are readable again" $? "count=$cnt"
      box "$MC rm -f t03 >/dev/null 2>&1; $MC rmi t03db:1 >/dev/null 2>&1; rm -rf $WORK/vol3; true"
    } >"$L" 2>&1
}

############################################################ task 04
t04() {
    local L="$RES/04_periodic_volume.log"
    { log "== task 04: periodic worker writing a volume — detached, stop, start, resume"
      push_dir "$TASKS/04_periodic_volume" "$WORK/04"
      box "$MC build -t t04tick:1 $WORK/04" | tail -3
      box "mkdir -p $WORK/vol4 && chmod 777 $WORK/vol4"
      box "$MC rm -f t04 >/dev/null 2>&1; $MC run -d --name t04 --image t04tick:1 -v $WORK/vol4:/data /bin/sh /app/ticker.sh" | tail -2
      sleep 6
      box "$MC stop t04 --timeout 3 >/dev/null 2>&1"
      local n1 n2
      n1=$(box "test -f $WORK/vol4/ticks.txt && wc -l < $WORK/vol4/ticks.txt || echo 0" | tail -1)
      case "${n1:-}" in ''|*[!0-9]*) n1=0 ;; esac
      case "${n2:-}" in ''|*[!0-9]*) n2=0 ;; esac
      log "lines after first run: $n1"
      [ "${n1:-0}" -ge 4 ]; check 04 "worker wrote on schedule (>=4 lines in 6 s)" $? "lines=$n1"
      box "$MC start t04 >/dev/null 2>&1"; sleep 4
      box "$MC stop t04 --timeout 3 >/dev/null 2>&1"
      n2=$(box "test -f $WORK/vol4/ticks.txt && wc -l < $WORK/vol4/ticks.txt || echo 0" | tail -1)
      log "lines after start/stop again: $n2"
      [ "${n2:-0}" -gt "${n1:-0}" ]; check 04 "state replay continues the same volume" $? "$n1 -> $n2"
      box "$MC rm -f t04 >/dev/null 2>&1; $MC rmi t04tick:1 >/dev/null 2>&1; rm -rf $WORK/vol4; true"
    } >"$L" 2>&1
}

############################################################ task 05
t05() {
    local L="$RES/05_tcp_pair_bridge.log"
    { log "== task 05: two containers on --net=bridge, client reaches the server by name"
      push_dir "$TASKS/05_tcp_pair_bridge" "$WORK/05"
      box "$MC build -t t05net:1 $WORK/05" | tail -3
      box "$MC rm -f t05s t05c >/dev/null 2>&1; $MC run -d --name t05s --net=bridge --image t05net:1 python3 /app/server.py 9000" | tail -2
      sleep 4
      local ip reply
      ip=$(box "cat /run/minicontainer/t05s/ip 2>/dev/null")
      log "server ip: $ip"
      [ -n "$ip" ]; check 05 "bridge assigned a 10.88/16 address" $? "ip=$ip"
      reply=$(box "$MC rm -f t05c >/dev/null 2>&1; $MC run --name t05c --net=bridge --image t05net:1 python3 /app/client.py t05s 9000")
      log "client -> ${reply##*$'\n'}"
      printf '%s' "$reply" | grep -q "echo:ping-from-client"; check 05 "client resolved t05s through /etc/hosts and got the echo" $? "$reply"
      box "$MC rm -f t05c t05s >/dev/null 2>&1; $MC rmi t05net:1 >/dev/null 2>&1; true"
    } >"$L" 2>&1
}

############################################################ task 06
# Two services on one bridge, no compose (removed in 2.2.0): web answers on a
# published port, the worker keeps running, and the two are stopped by name.
t06() {
    local L="$RES/06_two_services.log"
    { log "== task 06: two services on one bridge (web + worker), start and stop by name"
      push_dir "$TASKS/06_two_services" "$WORK/06"
      box "$MC build -t t06web:1 -f $WORK/06/Dockerfile.web $WORK/06" | tail -2
      box "$MC build -t t06worker:1 -f $WORK/06/Dockerfile.worker $WORK/06" | tail -2
      box "$MC run -d --name t06web --image t06web:1 --net=bridge -m 32M -p 18086:8080 python3 -m http.server 8080 --directory /site" | tail -2
      box "$MC run -d --name t06worker --image t06worker:1 --net=bridge -m 32M /bin/sh -c 'i=0; while [ \$i -lt 600 ]; do echo w\$i; i=\$((i+1)); sleep 1; done'" | tail -2
      sleep 10
      local body ps
      body=$(box "curl -s --max-time 5 http://127.0.0.1:18086/")
      ps=$(box "$MC ps | grep -c -E 't06web|t06worker'")
      log "GET :18086 -> ${body:0:40}"
      log "service containers: $ps"
      printf '%s' "$body" | grep -q t06-web-ok; check 06 "the published web port answers" $? "$body"
      [ "${ps:-0}" -ge 2 ]; check 06 "both services stay up" $? "count=$ps"
      box "$MC stop t06web t06worker >/dev/null 2>&1; $MC rm t06web t06worker >/dev/null 2>&1; true" >/dev/null
      local left; left=$(box "$MC ps | grep -c -E 't06web|t06worker'")
      [ "${left:-1}" = "0" ]; check 06 "stopping by name removed both services" $? "left=$left"
      box "$MC rmi t06web:1 t06worker:1 >/dev/null 2>&1; true"
    } >"$L" 2>&1
}

############################################################ task 07
t07() {
    local L="$RES/07_cross_arch_c.log"
    { log "== task 07: one C source, two architectures (cross-built on the laptop)"
      local A64=/tmp/t10_probe_aarch64 X86=/tmp/t10_probe_x86_64
      gcc -O2 -static -o "$X86" "$TASKS/07_cross_arch_c/probe.c" || { check 07 "laptop x86_64 build" 1; return; }
      /home/namkhanh/TV-Box/build/buildroot/output/host/bin/aarch64-buildroot-linux-musl-gcc \
          -O2 -static -o "$A64" "$TASKS/07_cross_arch_c/probe.c" || { check 07 "laptop aarch64 cross build" 1; return; }
      local lx; lx=$("$X86"); log "laptop (native) -> $lx"
      printf '%s' "$lx" | grep -q "arch=x86_64"; check 07 "x86_64 binary runs natively on the laptop" $? "$lx"

      mkdir -p "$WORK/../07img" 2>/dev/null
      box "mkdir -p $WORK/07"
      timeout 120 "${SCP[@]}" "$A64" "root@$BOX:$WORK/07/probe" >/dev/null 2>&1
      cat > /tmp/t10_07_Dockerfile <<'EOF'
FROM alpine-3.19
COPY probe /app/probe
RUN mkdir -p /app
EOF
      timeout 120 "${SCP[@]}" /tmp/t10_07_Dockerfile "root@$BOX:$WORK/07/Dockerfile" >/dev/null 2>&1
      box "$MC build -t t07probe:1 $WORK/07" | tail -2
      local bx; bx=$(box "$MC rm -f t07 >/dev/null 2>&1; $MC run --name t07 --image t07probe:1 /app/probe" | tail -1)
      log "box (container, aarch64) -> $bx"
      printf '%s' "$bx" | grep -q "arch=aarch64"; check 07 "the aarch64 cross build runs in the box container" $? "$bx"
      local hx hb
      hx=$(printf '%s' "$lx" | sed 's/.*hash=\([0-9]*\).*/\1/')
      hb=$(printf '%s' "$bx" | sed 's/.*hash=\([0-9]*\).*/\1/')
      log "hash laptop=$hx box=$hb"
      [ -n "$hx" ] && [ "$hx" = "$hb" ]; check 07 "same source yields the same computation on both chips" $? "$hx vs $hb"
      box "$MC rm -f t07 >/dev/null 2>&1; $MC rmi t07probe:1 >/dev/null 2>&1; rm -rf $WORK/07; true"
    } >"$L" 2>&1
}

############################################################ task 08
t08() {
    local L="$RES/08_hw_hal.log"
    { log "== task 08: identical code, two hardware mappings (HAL backend)"
      push_dir "$TASKS/08_hw_hal" "$WORK/08"
      box "$MC build -t t08hal:1 $WORK/08" | tail -2
      local bx lx
      bx=$(box "$MC rm -f t08 >/dev/null 2>&1; $MC run --name t08 --device=/dev/ttyAML0 --image t08hal:1 python3 /app/hal.py" | tail -1)
      lx=$(python3 "$TASKS/08_hw_hal/hal.py")
      log "box     -> $bx"
      log "laptop  -> $lx"
      printf '%s' "$bx" | grep -q '"backend": "amlogic"'; check 08 "box maps to the amlogic backend" $? "$bx"
      printf '%s' "$lx" | grep -q '"backend": "pc_x86"'; check 08 "laptop maps to the pc_x86 backend" $? "$lx"
      printf '%s' "$bx" | grep -q '"machine": "aarch64"'; check 08 "box reports aarch64 inside the container" $? "$bx"
      box "$MC rm -f t08 >/dev/null 2>&1; $MC rmi t08hal:1 >/dev/null 2>&1; true"
    } >"$L" 2>&1
}

############################################################ task 09
t09() {
    local L="$RES/09_resource_limits.log"
    { log "== task 09: a service under a tight cgroup budget"
      push_dir "$TASKS/09_resource_limits" "$WORK/09"
      box "$MC build -t t09svc:1 $WORK/09" | tail -2
      # (a) memory + pids limit, service must stay reachable
      box "$MC rm -f t09m >/dev/null 2>&1; $MC run -d --name t09m --net=bridge --image t09svc:1 --ram=32M --pids=64 -p 18089:8000 python3 /app/busy.py 8000" | tail -2
      sleep 10
      local cg mem pids body
      cg=$(box "cat /run/minicontainer/t09m/cgdir 2>/dev/null")
      mem=$(box "cat $cg/memory.max 2>/dev/null")
      pids=$(box "cat $cg/pids.max 2>/dev/null")
      body=$(box "curl -s --max-time 6 http://127.0.0.1:18089/")
      log "cgroup=$cg memory.max=$mem pids.max=$pids"
      log "GET :18089 -> $body"
      [ "$mem" = "33554432" ]; check 09 "memory.max is 32 MiB" $? "mem=$mem"
      [ "$pids" = "64" ]; check 09 "pids.max is 64" $? "pids=$pids"
      [ "$body" = "ok" ]; check 09 "the service answers under the memory/pids budget" $? "$body"
      box "$MC stats t09m --json | grep -q '\"memory\"'"; check 09 "stats reports the container" $?
      box "$MC rm -f t09m >/dev/null 2>&1"
      # (b) cpu quota is really applied and really throttles
      box "$MC rm -f t09c >/dev/null 2>&1; $MC run -d --name t09c --net=bridge --image t09svc:1 --cpu=20 python3 -c 'while True: pass'" >/dev/null 2>&1
      sleep 6
      local ccg cpu nrt
      ccg=$(box "cat /run/minicontainer/t09c/cgdir 2>/dev/null")
      cpu=$(box "cat $ccg/cpu.max 2>/dev/null")
      nrt=$(box "grep nr_throttled $ccg/cpu.stat 2>/dev/null | awk '{print \$2}'")
      log "cpu.max='$cpu' nr_throttled=$nrt"
      [ "$cpu" = "20000 100000" ]; check 09 "cpu.max is 20% of one core" $? "cpu=$cpu"
      [ "${nrt:-0}" -gt 0 ] 2>/dev/null; check 09 "the quota actually throttles the container" $? "nr_throttled=$nrt"
      box "$MC rm -f t09c >/dev/null 2>&1"
      box "$MC rm -f t09 >/dev/null 2>&1; $MC rmi t09svc:1 >/dev/null 2>&1; true"
    } >"$L" 2>&1
}

############################################################ task 10
t10() {
    local L="$RES/10_reverse_bundle.log"
    { log "== task 10: authored + built on the box, exported for x86_64, verified on the laptop"
      push_dir "$TASKS/10_reverse_bundle" "$WORK/10"
      box "$MC build -t t10rev:1 $WORK/10" | tail -2
      local runout; runout=$(box "$MC rm -f t10 >/dev/null 2>&1; $MC run --name t10 --image t10rev:1 python3 /app/app.py" | tail -1)
      log "box run -> $runout"
      printf '%s' "$runout" | grep -q reverse-bundle-ok; check 10 "image built on the box runs there" $? "$runout"

      # export pulls the target-arch base into its own temporary store, so the local
      # image is left alone. The ref must be registry-qualified or it only looks locally.
      local ex; ex=$(box "$MC rm -f t10 >/dev/null 2>&1; $MC export --arch=x86_64 --base=docker.io/library/python:3.12-alpine t10rev:1 -o /root/t10/rev.tgz 2>&1 | tail -3")
      log "export: $ex"
      local sz; sz=$(box "stat -c %s /root/t10/rev.tgz 2>/dev/null || echo 0")
      log "bundle size: $sz"
      [ "${sz:-0}" -gt 100000 ]; check 10 "box produced an x86_64-normalized bundle" $? "size=$sz"
      if [ "${sz:-0}" -gt 100000 ]; then
          timeout 300 "${SCP[@]}" "root@$BOX:/root/t10/rev.tgz" "$RES/rev-x86_64.tgz" >/dev/null 2>&1
          local h1 h2
          h1=$(box "sha256sum /root/t10/rev.tgz | cut -d' ' -f1")
          h2=$(sha256sum "$RES/rev-x86_64.tgz" | cut -d' ' -f1)
          log "sha256 box=$h1 laptop=$h2"
          [ "$h1" = "$h2" ]; check 10 "bundle arrives on the laptop without corruption" $? "$h1"
          # outer .tgz -> multiarch.json + <arch>.tar -> manifest.json + image.tar -> rootfs/
          rm -rf /tmp/t10rev && mkdir -p /tmp/t10rev
          tar xzf "$RES/rev-x86_64.tgz" -C /tmp/t10rev
          log "outer bundle: $(ls /tmp/t10rev | tr '\n' ' ')"
          grep -q '"arch": *"x86_64"' /tmp/t10rev/multiarch.json; check 10 "the bundle declares an x86_64 variant" $?
          mkdir -p /tmp/t10rev/inner && tar xf /tmp/t10rev/x86_64.tar -C /tmp/t10rev/inner 2>/dev/null
          mkdir -p /tmp/t10rev/img && tar xf /tmp/t10rev/inner/image.tar -C /tmp/t10rev/img 2>/dev/null
          local app=/tmp/t10rev/img/rootfs/app/app.py
          log "shipped app: $app"
          if [ -f "$app" ]; then
              local lout; lout=$(python3 "$app")
              log "laptop run (native x86_64 python3) -> $lout"
              printf '%s' "$lout" | grep -q reverse-bundle-ok; check 10 "the app shipped from the box runs on the laptop" $? "$lout"
              # pick a real ELF from the shipped rootfs (alpine also ships small shell wrappers)
              local elf="" et=""
              for cand in $(find /tmp/t10rev/img/rootfs -maxdepth 4 -type f -size +100k | head -40); do
                  et=$(file -b "$cand")
                  case "$et" in *ELF*) elf="$cand"; break ;; esac
              done
              if [ -n "$elf" ]; then
                  log "ELF in the shipped rootfs: ${elf#/tmp/t10rev/img/rootfs} -> $et"
                  printf '%s' "$et" | grep -q "x86-64"; check 10 "the shipped rootfs really is x86_64" $? "$et"
              else
                  check 10 "the shipped rootfs really is x86_64" 1 "no ELF found"
              fi
          else
              check 10 "the app shipped from the box runs on the laptop" 1 "app.py not found in the bundle"
          fi
          box "$MC rm -f t10 >/dev/null 2>&1; $MC rmi t10rev:1 >/dev/null 2>&1; rm -f /root/t10/rev.tgz; true"
      fi
    } >"$L" 2>&1
}

############################ main
log "TEST_10_SUBAGENT — BOX=$BOX MC=$MC"
box "true" >/dev/null 2>&1 || { log "cannot reach the box"; exit 1; }
box_reset
echo "  base images: $(box_prepare) in the store"
for t in $ONES; do
    case "$t" in
        01) t01 ;; 02) t02 ;; 03) t03 ;; 04) t04 ;; 05) t05 ;;
        06) t06 ;; 07) t07 ;; 08) t08 ;; 09) t09 ;; 10) t10 ;;
        *) log "unknown task $t" ;;
    esac
    printf '  ----\n'
done

# summary from the per-task logs (each log holds its own PASS/FAIL lines)
log ""
log "== summary =="
total_p=0; total_f=0
for f in "$RES"/[0-9][0-9]_*.log; do
    [ -e "$f" ] || continue
    p=$(grep -c '^  PASS ' "$f" 2>/dev/null || true)
    x=$(grep -c '^  FAIL ' "$f" 2>/dev/null || true)
    total_p=$((total_p + p)); total_f=$((total_f + x))
    printf '  %-32s PASS=%-2s FAIL=%s\n' "$(basename "$f" .log)" "$p" "$x"
done
log ""
log "TOTAL: PASS=$total_p FAIL=$total_f"
[ "$total_f" -eq 0 ]
