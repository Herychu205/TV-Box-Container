#!/bin/bash
# test-claims.sh - prove the six advertised capabilities with measurements, not words.
#
#   bash test-claims.sh            # run as root on the target machine
#   MC=/usr/local/bin/minicontainer ROOTFS=/opt/rootfs IMAGE=alpine-3.19 bash test-claims.sh
#
# C1 packaging size   : does building bloat the store?
# C2 isolation        : 10 containers, 2 overloaded - does that hurt the rest?
# C3 ports            : what exactly happens when a port is published?
# C5 watchdog, metrics: stop the machine only when it hangs, exporter output
#
# C4 (ship between architectures) is covered by TEST_10_SUBAGENT task 07/10 and is skipped here.
set -u
MC=${MC:-/usr/local/bin/minicontainer}
BR=${ROOTFS:-/opt/rootfs}
IMG=${IMAGE:-alpine-3.19}
PY=${PYIMAGE:-python-3.12-alpine}
STORE=${STORE:-/var/lib/minicontainer}
PORT=${PORT:-18080}
W=/tmp/claims
PASS=0
FAIL=0
for id in $(seq 1 8); do "$MC" rm -f "light$id" >/dev/null 2>&1; done
for id in 1 2; do "$MC" rm -f "hog$id" >/dev/null 2>&1; done
for id in hogA hogB memhog portdemo metricdemo claim-app; do "$MC" rm -f "$id" >/dev/null 2>&1; done

ck() { # ck <name> <0|1> [detail]
    if [ "$2" = 0 ]; then printf '  PASS %s\n' "$1"; PASS=$((PASS + 1))
    else printf '  FAIL %s%s\n' "$1" "${3:+  <$3>}"; FAIL=$((FAIL + 1)); fi
}
ms() { # ms <cmd...> -> milliseconds taken (nanoseconds on this busybox-ish date)
    local a b
    a=$(date +%s%N); "$@" >/dev/null 2>&1; b=$(date +%s%N); echo $(((b - a) / 1000000))
}
p50() { # p50 <n> <cmd...> -> median ms
    local n=$1 times; shift
    times=$(for _ in $(seq "$n"); do ms "$@"; done | sort -n)
    echo "$times" | sed -n "$(((n + 1) / 2))p"
}
cgdir() { cat "/run/minicontainer/$1/cgdir" 2>/dev/null; }
cpu_pct() { # cpu_pct <id> <seconds> -> percent of one core used in that window
    local cg a b s=${2:-5}
    cg=$(cgdir "$1") || { echo -1; return; }
    [ -n "$cg" ] && [ -r "$cg/cpu.stat" ] || { echo -1; return; }
    a=$(awk '/usage_usec/{print $2}' "$cg/cpu.stat")
    sleep "$s"
    b=$(awk '/usage_usec/{print $2}' "$cg/cpu.stat")
    echo $(((b - a) / (s * 10000)))
}
memavail() { awk '/MemAvailable/{print $2}' /proc/meminfo; }

echo "# test-claims.sh  MC=$MC IMG=$IMG BR=$BR  $(date -Is)"

##########################################################################
# C1 - packaging: an app image must not carry a second copy of its base
##########################################################################
echo
echo "== C1: image size after build"
base_kb=$(du -sk "$STORE/images/$IMG" 2>/dev/null | cut -f1)
echo "  base $IMG in the store: ${base_kb} KiB"
rm -rf "$W/app"; mkdir -p "$W/app"
head -c 786432 /dev/urandom | base64 >"$W/app/app.txt"     # ~1 MiB of app data
printf 'FROM %s\nCOPY app.txt /app/app.txt\nRUN mkdir -p /app\n' "$IMG" >"$W/app/Dockerfile"
"$MC" rmi claim-app:1 >/dev/null 2>&1
"$MC" build -t claim-app:1 "$W/app" >/dev/null 2>&1
ck "build succeeds on top of $IMG" $?
app_kb=$(du -sk "$STORE/images/claim-app-1" 2>/dev/null | cut -f1)
grow=$((app_kb - base_kb))
echo "  app image: ${app_kb} KiB (grown by ${grow} KiB for a 1024 KiB app)"
[ "$grow" -lt 3000 ]; ck "the app image adds only the app, not a copy of the base" $? "grew ${grow} KiB"
echo "  delta file: $(wc -l <"$STORE/images/claim-app-1/delta" 2>/dev/null || echo '?') line(s) -> $(tr '\n' ' ' <"$STORE/images/claim-app-1/delta" 2>/dev/null | cut -c1-70)"
grep -q 'app/app.txt' "$STORE/images/claim-app-1/delta" 2>/dev/null
ck "the delta records only the changed paths" $?

before=$(du -sk "$STORE" | cut -f1)
"$MC" build -t claim-app:1 "$W/app" >/dev/null 2>&1
after=$(du -sk "$STORE" | cut -f1)
[ $((after - before)) -lt 3000 ]; ck "rebuilding the same image does not grow the store" $? "${before} -> ${after} KiB"

"$MC" save claim-app-1 -o "$W/claim-app.tar" >/dev/null 2>&1
tar_b=$(stat -c %s "$W/claim-app.tar" 2>/dev/null || echo 0)
[ "$tar_b" -gt 1000000 ] && [ "$tar_b" -lt $((app_kb * 1024 + 2000000)) ]
ck "save writes one bundle about the size of the image" $? "$((tar_b / 1024)) KiB"
"$MC" rmi claim-app-1 >/dev/null 2>&1
"$MC" load "$W/claim-app.tar" >/dev/null 2>&1
"$MC" run --rm --image=claim-app-1 /bin/true >/dev/null 2>&1
ck "save -> load -> run round-trip keeps the image usable" $? "tar=$((tar_b / 1024)) KiB"
"$MC" rmi claim-app-1 >/dev/null 2>&1

##########################################################################
# C2 - isolation: 8 light services + 2 saturated containers on 4 cores
##########################################################################
echo
echo "== C2: ten containers, two of them overloaded"
rm -rf "$W/data"; mkdir -p "$W/data"; chmod 777 "$W/data"
: >"$W/start.log"
for id in $(seq 1 8); do "$MC" rm -f "light$id" >/dev/null 2>&1
    "$MC" run -d --name "light$id" --rootfs "$BR" --ram=16M --cpu=5 --pids=8 \
        -v "$W/data:/data" /bin/sh -c "while :; do date +%s >> /data/light$id.txt; sleep 1; done" >>"$W/start.log" 2>&1
done
for id in 1 2; do "$MC" rm -f "hog$id" >/dev/null 2>&1
    "$MC" run -d --name "hog$id" --rootfs "$BR" --ram=64M --cpu=50 \
        /bin/sh -c 'while :; do :; done' >>"$W/start.log" 2>&1
done
sleep 8
n=0
for _ in $(seq 20); do
    n=$(ls -d /run/minicontainer/*/ 2>/dev/null | sed 's:/$::' | grep -cE '/(light|hog)[0-9]$')
    [ "$n" = 10 ] && break
    sleep 1
done
echo "  running test containers: $n/10"
[ "$n" = 10 ] && { echo "  start output: $(tr '\n' ' ' <"$W/start.log" | cut -c1-160)"; } || { "$MC" ps | head -14; }
[ "$n" = 10 ]; ck "all ten started under their own cgroup" $? "only $n"

tick0=$(cat "$W/data"/light*.txt 2>/dev/null | wc -l)
b1=$(cpu_pct hog1 6); b2=$(cpu_pct hog2 6)
l1=$(cpu_pct light1 6); l3=$(cpu_pct light3 6)
echo "  cpu used: hog1 ${b1}% hog2 ${b2}% (cap 50) | light1 ${l1}% light3 ${l3}% (cap 5)"
[ "$b1" -ge 35 ] && [ "$b1" -le 62 ] && [ "$b2" -ge 35 ] && [ "$b2" -le 62 ]
ck "both overloaded containers are held at their 50% quota" $? "hog1=${b1}% hog2=${b2}%"
[ "$l1" -le 14 ] && [ "$l3" -le 14 ]
ck "the light services keep their own small share" $? "light1=${l1}% light3=${l3}%"
tick1=$(cat "$W/data"/light*.txt 2>/dev/null | wc -l)
sleep 5
tick2=$(cat "$W/data"/light*.txt 2>/dev/null | wc -l)
[ "$tick2" -gt "$tick1" ]
ck "light services keep making progress while the hogs spin" $? "ticks $tick0 -> $tick1 -> $tick2"

p_under=$(p50 7 "$MC" run --rm --rootfs "$BR" /bin/true)
for id in 1 2; do "$MC" rm -f "hog$id" >/dev/null 2>&1; done
sleep 2
p_idle=$(p50 7 "$MC" run --rm --rootfs "$BR" /bin/true)
echo "  run /bin/true: ${p_under} ms with 2 hogs spinning, ${p_idle} ms idle"
[ "$p_under" -lt $((p_idle * 3 + 100)) ]
ck "starting a container stays fast while two containers are saturated" $? "${p_under} ms vs ${p_idle} ms idle"

# one container that blows past its memory budget must die alone
"$MC" rm -f memhog >/dev/null 2>&1
"$MC" run -d --name memhog --image "$PY" --ram=32M python3 -c 'x = bytearray(220 * 1024 * 1024)' >/dev/null 2>&1
sleep 10
mcg=$(cgdir memhog)
oom=$(awk '/oom_kill/{print $2}' "$mcg/memory.events" 2>/dev/null)
alive=$(awk 'NR>1' <("$MC" ps) | grep -cE '^light[0-9]')
ma=$(memavail)
echo "  memhog: oom_kill=${oom:-?} in its own cgroup, light services still running: $alive/8, MemAvailable ${ma} kB"
[ "${oom:-0}" -ge 1 ]; ck "the out-of-memory kill stays inside the greedy container" $? "oom_kill=${oom:-?} MemAvailable=${ma} kB"
[ "$alive" = 8 ]; ck "the other eight containers survive that kill" $? "alive=$alive"

for id in $(seq 1 8); do "$MC" rm -f "light$id" >/dev/null 2>&1; done
"$MC" rm -f memhog >/dev/null 2>&1
left=$(ls -d /sys/fs/cgroup/minicontainer-* 2>/dev/null | wc -l)
[ "$left" = 0 ]; ck "ten containers removed, nothing left behind" $? "cgroups=$left"

##########################################################################
# C3 - published ports: which rules carry the traffic
##########################################################################
echo
echo "== C3: published port"
"$MC" rm -f portdemo >/dev/null 2>&1
"$MC" run -d --name portdemo --image "$PY" --net=bridge -p "$PORT:8000" \
    python3 -m http.server 8000 --directory /usr >/dev/null 2>&1
sleep 6
code=$(curl -s -o /dev/null -w '%{http_code}' --max-time 5 "http://127.0.0.1:$PORT/")
ip=$(cat /run/minicontainer/portdemo/ip 2>/dev/null)
echo "  container ip ${ip}, host ${PORT} -> 8000, curl from the host: ${code}"
[ "$code" = 200 ]; ck "'-p' reaches the container from the host itself (OUTPUT DNAT)" $? "http=$code"
d=$(iptables -t nat -S 2>/dev/null | grep -c "dport $PORT")
[ "${d:-0}" -ge 2 ]; ck "both DNAT rules exist (PREROUTING for the LAN, OUTPUT for the host)" $? "rules=$d"
[ "$(cat /proc/sys/net/ipv4/conf/mcbr0/route_localnet 2>/dev/null)" = 1 ]
ck "route_localnet is on for mcbr0 only (127/8 clients can reach the bridge)" $?
out=$("$MC" run --rm --net=host --image "$PY" -p 18099:80 python3 -c 'print(1)' 2>&1)
case "$out" in *"needs --net=bridge"*) r=0 ;; *) r=1 ;; esac
ck "'-p' with --net=host is refused instead of silently doing nothing" $r "${out:0:60}"
"$MC" rm -f portdemo >/dev/null 2>&1

##########################################################################
# C5 - watchdog and metrics (the A/B update CLI was removed in 2.2.0)
##########################################################################
echo
echo "== C5: watchdog and metrics"
UP="$W/up"; rm -rf "$UP"; mkdir -p "$UP"
"$MC" rm -f metricdemo >/dev/null 2>&1
"$MC" run -d --name metricdemo --rootfs "$BR" /bin/sleep 60 >/dev/null 2>&1
sleep 2
m1=$("$MC" metrics --stdout 2>/dev/null | grep -c '^minicontainer_')
mm=$("$MC" metrics --stdout 2>/dev/null | grep -c '^minicontainer_memory_bytes{id="metricdemo"}')
mkdir -p "$W/metrics"
"$MC" metrics --dir="$W/metrics" >/dev/null 2>&1
sleep 1
"$MC" metrics --dir="$W/metrics" >/dev/null 2>&1
m2=$(ls "$W/metrics" 2>/dev/null | wc -l)
echo "  metrics: ${m1} series on stdout (memory series for metricdemo: ${mm}), ${m2} file(s) written"
[ "${mm:-0}" -ge 1 ] && [ "${m2:-0}" -ge 1 ]
ck "metrics reports a running container's memory and writes a file" $? "series=$m1 memory=$mm files=$m2"
"$MC" rm -f metricdemo >/dev/null 2>&1

sleep 3 &
spid=$!
start=$(date +%s)
timeout 15 "$MC" watchdog --pid="$spid" --timeout=5 >/dev/null 2>&1
wrc=$?
kept=$(( $(date +%s) - start ))
echo "  watchdog followed pid $spid, exited $wrc after ${kept}s; the machine is still up"
[ "$wrc" = 0 ] && [ "$kept" -le 12 ]
ck "watchdog follows the process and stops without resetting the board" $? "exit=$wrc after ${kept}s"

echo
echo "=== RESULT: PASS=$PASS FAIL=$FAIL TOTAL=$((PASS + FAIL)) ==="
[ "$FAIL" -eq 0 ]
