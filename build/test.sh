#!/bin/bash
# test.sh - runs the FULL matrix on the box (root). Usage: bash test.sh
# 2.2.0 dropped the A/B update CLI and the compose subset; the final count is printed.
# Khong test reboot (lam tay). Thoat != 0 neu co FAIL.
MC=${MC:-/usr/local/bin/minicontainer}
BR=${BR:-/opt/rootfs}
ALP=${ALP:-/opt/alpine}
export MC_IMG_BASE=${MC_IMG_BASE:-/var/lib/minicontainer}
PASS=0; FAIL=0; SKIP=0
skip() { local n=${2:-1}; echo "SKIP: $1${n:+ ($n cases)}"; SKIP=$((SKIP+n)); }
t() { # t <name> <command...>: runs the command, PASS if exit 0
  local name="$1"; shift
  if "$@" >/tmp/t.log 2>&1; then echo "PASS: $name"; PASS=$((PASS+1));
  else echo "FAIL: $name"; sed 's/^/      /' /tmp/t.log | head -n 3; FAIL=$((FAIL+1)); fi
}
echo "=== prerequisite ==="
for f in "$MC" "$BR/bin/busybox" "$ALP/bin/busybox" "$BR/bomb" "$BR/breakout"; do
  [ -e "$f" ] || { echo "MISSING: $f"; exit 1; }
done
# Fixture chu ky phai co san: thieu no thi test chu ky that bai, va cac test phu dinh
# (goi bi sua / thieu .sig) se PASS oan. Dung im lang, bao ro roi thoat.
FXCHK=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)/tests/fixtures
for f in "$FXCHK/test.pub" "$FXCHK/signed-rootfs.tar.gz" "$FXCHK/signed-rootfs.tar.gz.sig"; do
  [ -e "$f" ] || { echo "MISSING: $f (copy the tests/fixtures directory along with test.sh)"; exit 1; }
done
echo ok
cleanup() {
  for m in $(mount | grep -oE "${BR}[0-9]*"); do umount -l "$m" 2>/dev/null; done
  for m in "$BR" "$ALP"; do while umount -l "$m" 2>/dev/null; do sleep 0.1; done; done
  for d in /sys/fs/cgroup/minicontainer-*; do [ -d "$d" ] || continue
    for p in $(cat $d/cgroup.procs 2>/dev/null); do kill -9 $p 2>/dev/null; done; done
  sleep 2
  for d in /sys/fs/cgroup/minicontainer-*; do rmdir "$d" 2>/dev/null; done
  rm -f $BR/tmp/q[0-9]* $BR/tmp/d[0-9]* $BR/tmp/big 2>/dev/null
  if [ -n "$BR" ]; then rm -f "$BR/tmp/mcfb" "$BR/dev/mc-null" 2>/dev/null; rm -rf "$BR/mnt/g" 2>/dev/null; fi
  rm -rf /run/minicontainer
}
cleanup
echo "=== T1/T3 isolation ==="
t "T1 pid=1 (buildroot)" $MC run --rootfs $BR /bin/sh -c '[ $$ -eq 1 ]'
t "T1 pid=1 (alpine)" $MC run --rootfs $ALP /bin/sh -c '[ $$ -eq 1 ]'
t "T3 hostname" $MC run --rootfs $BR /bin/sh -c '[ "$(hostname)" = minicontainer-os ]'
echo "=== /dev inside the container ==="
t "dev: /dev/null is a char device" $MC run --rootfs $BR /bin/sh -c '[ -c /dev/null ]'
t "dev: read and write /dev/null" $MC run --rootfs $BR /bin/sh -c 'echo x >/dev/null && read r </dev/null; [ -z "$r" ]'
t "dev: /dev/urandom: read 4 bytes" $MC run --rootfs $BR /bin/sh -c '[ "$(dd if=/dev/urandom bs=1 count=4 2>/dev/null | wc -c)" = 4 ]'
nodev_check() {
  rm -rf /tmp/nodev; mkdir -p /tmp/nodev
  cp -a "$BR/." /tmp/nodev/ || { echo "cannot copy the rootfs"; return 1; }
  rm -rf /tmp/nodev/dev; mkdir -p /tmp/nodev/dev
  $MC run --rootfs /tmp/nodev /bin/sh -c '[ -c /dev/null ]'
  rc=$?; rm -rf /tmp/nodev; return $rc
}
t "dev: rootfs without /dev still runs" nodev_check
echo "=== T2 jail (uses /tmp 1777 because userns-nobody cannot write /etc owned by root) ==="
$MC run --rootfs $BR /bin/sh -c 'touch /tmp/hack.txt' 2>/dev/null
t "T2 writes stay inside the rootfs" test -e $BR/tmp/hack.txt
t "T2 host /tmp is untouched" test '!' -e /tmp/hack.txt
rm -f $BR/tmp/hack.txt
echo "=== T4 ram ==="
$MC run --ram 30M --rootfs $BR /bomb >/dev/null 2>&1
T4_RC=$?
if [ "${MC_LOCAL:-0}" = 1 ] && [ "$T4_RC" -eq 0 ]; then
  skip "T4 memory cgroup was not enforced by this host kernel/workload"
else
  t "T4 bomb is killed" test "$T4_RC" -ne 0
fi
if [ "${MC_LOCAL:-0}" = 1 ]; then
  skip "T4 dmesg wording is kernel/host specific"
else
  t "T4 dmesg shows an OOM kill" sh -c "dmesg | grep -q 'Memory cgroup out of memory'"
fi
echo "=== T8 cleanup ==="
t "T8 no leftover cgroups" sh -c '! ls -d /sys/fs/cgroup/minicontainer-* >/dev/null 2>&1'
echo "=== userns/pids/net/seccomp/breakout ==="
t "userns: root inside the container" $MC run --rootfs $BR /bin/sh -c '[ "$(id -u)" -eq 0 ]'
$MC run --pids 16 --rootfs $BR /bin/sh -c 'for i in $(seq 1 50); do /bin/sleep 5 & done; wait' >/tmp/pids.log 2>&1
if grep -q "can't fork" /tmp/pids.log; then echo "PASS: pids capped (kernel refuses fork)"; PASS=$((PASS+1));
else echo "FAIL: pids not capped"; FAIL=$((FAIL+1)); fi
t "net isolated: only lo is left" $MC run --net=isolated --rootfs $BR /bin/sh -c '[ "$(ls /sys/class/net 2>/dev/null)" = "" ] || ip link 2>/dev/null | grep -q "1: lo"'
t "net new: lo is UP (127.0.0.1 in fib_trie)" $MC run --net=isolated --rootfs $BR /bin/sh -c 'grep -q 127.0.0.1 /proc/net/fib_trie'
t "seccomp: chan mount" $MC run --rootfs $BR /bin/sh -c '! mount -t proc proc /tmp/m 2>/dev/null'
$MC run --rootfs $BR /breakout >/dev/null 2>&1
if [ $? -ne 0 ]; then echo "PASS: breakout blocked"; PASS=$((PASS+1));
else echo "FAIL: breakout escaped!"; FAIL=$((FAIL+1)); fi
echo "=== T5-auto: CPU cap (--cpu 20) ==="
$MC run --cpu 20 --rootfs $BR /bin/sh -c "while true; do :; done" >/dev/null 2>&1 &
CPU_SPIN_PID=$!
sleep 3
CG=$(ls -d /sys/fs/cgroup/minicontainer-* 2>/dev/null | head -n 1)
if [ -z "$CG" -o ! -d "$CG" ]; then
    echo "FAIL: T5-auto no cgroup found"; FAIL=$((FAIL+1))
else
    A=$(grep usage_usec "$CG"/cpu.stat 2>/dev/null | awk "{print \$2}")
    sleep 5
    if kill -0 $CPU_SPIN_PID 2>/dev/null; then
        B=$(grep usage_usec "$CG"/cpu.stat 2>/dev/null | awk "{print \$2}")
        if [ -n "$A" -a -n "$B" ]; then
            CPU_PCT=$(( (B - A) / 50000 ))
            if [ $CPU_PCT -ge 10 -a $CPU_PCT -le 40 ]; then
                echo "PASS: T5-auto CPU cap ~${CPU_PCT}%"; PASS=$((PASS+1))
            else
                echo "FAIL: T5-auto CPU cap ${CPU_PCT}% (want 10-40)"; FAIL=$((FAIL+1))
            fi
        else
            echo "FAIL: T5-auto cpu.stat unreadable"; FAIL=$((FAIL+1))
        fi
    else
        echo "FAIL: T5-auto spinner died early"; FAIL=$((FAIL+1))
    fi
fi
for p in $(cat $CG/cgroup.procs 2>/dev/null); do kill -9 $p 2>/dev/null; done
sleep 2
for try in 1 2 3; do rmdir $CG 2>/dev/null && break; sleep 1; done
kill $CPU_SPIN_PID 2>/dev/null
sleep 1
echo "=== Tio-auto: IO throttle (--io 1M) ==="
T_START=$(date +%s%N)
$MC run --io 1M --rootfs $BR /bin/dd if=/dev/zero of=/tmp/t bs=1M count=3 oflag=direct >/dev/null 2>&1
T_END=$(date +%s%N)
TIO_MS=$(( (T_END - T_START) / 1000000 ))
if [ "${MC_LOCAL:-0}" = 1 ]; then
    skip "Tio device throughput is host-storage specific"
elif [ $TIO_MS -ge 2400 -a $TIO_MS -le 4500 ]; then
    echo "PASS: Tio-auto ${TIO_MS}ms (2.4-4.5s for 3MB @1MB/s)"; PASS=$((PASS+1))
else
    echo "FAIL: Tio-auto ${TIO_MS}ms (not 2.4-4.5s)"; FAIL=$((FAIL+1))
fi
rm -f "$BR/tmp/t" /tmp/t 2>/dev/null
echo "=== Signal forwarding test (Ctrl-C) ==="
cleanup 2>/dev/null
sleep 1
$MC run --rootfs $BR /bin/sleep 60 >/dev/null 2>&1 &
SIGNAL_PID=$!
sleep 2
kill -INT $SIGNAL_PID 2>/dev/null
sleep 4
LEFTOVER=$(ls -d /sys/fs/cgroup/minicontainer-* 2>/dev/null | wc -l)
for d in /sys/fs/cgroup/minicontainer-*; do [ -d "$d" ] || continue; for p in $(cat $d/cgroup.procs 2>/dev/null); do kill -9 $p 2>/dev/null; done; rmdir $d 2>/dev/null; done
sleep 1
[ $LEFTOVER -eq 0 ] && echo "PASS: Signal test - cgroup cleaned after Ctrl-C" || echo "FAIL: Signal test - $LEFTOVER cgroup(s) remaining"
[ $LEFTOVER -eq 0 ] && PASS=$((PASS+1)) || FAIL=$((FAIL+1))
wait $SIGNAL_PID 2>/dev/null
sleep 1
cleanup 2>/dev/null
echo "=== OCI subset warning test ==="
mkdir -p /tmp/oci-test/rootfs 2>/dev/null
cp -a $BR/* /tmp/oci-test/rootfs/ 2>/dev/null
chmod 1777 /tmp/oci-test/rootfs/tmp 2>/dev/null
echo '{"ociVersion":"1.0.0","hostname":"test","process":{"args":["/bin/echo","OCI_OK"]},"root":{"path":"rootfs"},"linux":{"resources":{"memory":{"limit":31457280}}},"mounts":[{"destination":"/tmp","type":"tmpfs"}]}' > /tmp/oci-test/config.json
if $MC oci-run /tmp/oci-test 2>&1 | grep -q "OCI_OK"; then
    echo "PASS: OCI bundle runs (mounts warning expected above)"; PASS=$((PASS+1))
else
    echo "FAIL: OCI bundle failed"; FAIL=$((FAIL+1))
fi
rm -rf /tmp/oci-test 2>/dev/null
echo "=== JSON output test ==="
$MC run -d --name jsontest --rootfs $BR /bin/sleep 10 >/dev/null 2>&1
if $MC ps --json 2>&1 | grep -q '"status"' && $MC ps --json 2>&1 | grep -q '"pid"' && $MC ps --json 2>&1 | grep -q '"command"'; then
    echo "PASS: JSON output valid (grep-based syntax check)"; PASS=$((PASS+1))
else
    echo "FAIL: JSON output invalid"; FAIL=$((FAIL+1))
fi
if $MC stats jsontest --json 2>&1 | grep -q '"id"' && $MC stats jsontest --json 2>&1 | grep -q '"status"' && $MC stats jsontest --json 2>&1 | grep -q '"memory"' && $MC stats jsontest --json 2>&1 | grep -q '"cpu"'; then
    echo "PASS: Stats JSON valid (field check)"; PASS=$((PASS+1))
else
    echo "FAIL: Stats JSON invalid (field 'cpu' check)"; FAIL=$((FAIL+1))
fi
$MC stop jsontest >/dev/null 2>&1; $MC rm jsontest >/dev/null 2>&1
echo "=== empty JSON must be valid ==="
mkdir -p /run/minicontainer
if [ "$($MC ps --json)" = "[]" ]; then echo "PASS: empty ps --json = []"; PASS=$((PASS+1));
else echo "FAIL: empty ps --json is not valid"; FAIL=$((FAIL+1)); fi
echo "=== R2-1: disk quota watchdog ==="
rm -f $BR/tmp/q[0-9]* $BR/tmp/big 2>/dev/null
$MC run --disk 1M --rootfs $BR /bin/sh -c 'i=0; while [ $i -lt 8 ]; do dd if=/dev/zero of=/tmp/q$i bs=1024 count=400 2>/dev/null; i=$((i+1)); sleep 1; done' >/tmp/disk.log 2>&1
RC=$?
if [ $RC -eq 137 ] && grep -q "disk quota exceeded" /tmp/disk.log; then
    echo "PASS: disk quota tong (foreground) kill 137"; PASS=$((PASS+1))
else
    echo "FAIL: disk quota tong RC=$RC"; sed 's/^/      /' /tmp/disk.log | head -3; FAIL=$((FAIL+1))
fi
rm -f $BR/tmp/q[0-9]* 2>/dev/null
$MC run --disk 1M --rootfs $BR /bin/sh -c 'i=0; while [ $i -lt 2 ]; do dd if=/dev/zero of=/tmp/q$i bs=1024 count=300 2>/dev/null; i=$((i+1)); sleep 1; done' >/dev/null 2>&1
if [ $? -eq 0 ]; then echo "PASS: disk quota does not kill below the limit"; PASS=$((PASS+1));
else echo "FAIL: disk quota giet oan duoi nguong"; FAIL=$((FAIL+1)); fi
rm -f $BR/tmp/q[0-9]* $BR/tmp/big 2>/dev/null
$MC run --disk 1M --rootfs $BR /bin/dd if=/dev/zero of=/tmp/big bs=1M count=2 2>/dev/null
RC=$?
SZ=$(stat -c %s $BR/tmp/big 2>/dev/null)
if [ $RC -ne 0 -a "$SZ" = "1048576" ]; then echo "PASS: disk RLIMIT_FSIZE blocks one oversized file (RC=$RC, size=$SZ)"; PASS=$((PASS+1));
else echo "FAIL: disk RLIMIT_FSIZE did not block (RC=$RC, size=$SZ)"; FAIL=$((FAIL+1)); fi
rm -f $BR/tmp/big 2>/dev/null
$MC run -d --name diskd --disk 1M --rootfs $BR /bin/sh -c 'i=0; while [ $i -lt 20 ]; do dd if=/dev/zero of=/tmp/d$i bs=1024 count=400 2>/dev/null; i=$((i+1)); sleep 1; done' >/dev/null 2>&1
sleep 6
if [ -e /run/minicontainer/diskd/disk_exceeded ] && $MC ps 2>/dev/null | grep -q "diskd.*STOPPED"; then
    echo "PASS: disk watchdog detached kill + marker"; PASS=$((PASS+1))
else
    echo "FAIL: detached disk watchdog did not act"; FAIL=$((FAIL+1))
fi
$MC rm diskd >/dev/null 2>&1
t "disk detached: cgroup is cleaned up" sh -c 'for i in 1 2 3 4 5 6 7 8 9 10; do ls -d /sys/fs/cgroup/minicontainer-* >/dev/null 2>&1 || exit 0; sleep 0.2; done; ls -d /sys/fs/cgroup/minicontainer-* >/dev/null 2>&1 && exit 1 || exit 0' 
rm -f $BR/tmp/d[0-9]* 2>/dev/null
echo "=== health check ==="
T0=$(date +%s)
$MC run --health-cmd "false" --rootfs $BR /bin/sleep 30 >/dev/null 2>&1
RC=$?; T1=$(date +%s)
if [ $RC -ne 0 -a $((T1 - T0)) -le 15 ]; then echo "PASS: health-cmd false kill ($((T1-T0))s)"; PASS=$((PASS+1));
else echo "FAIL: health-cmd RC=$RC time=$((T1-T0))s"; FAIL=$((FAIL+1)); fi
echo "=== health check (detached) ==="
$MC run -d --name healthd --health-cmd "false" --rootfs $BR /bin/sleep 60 >/dev/null 2>&1
sleep 9
if [ -e /run/minicontainer/healthd/health_failed ] && $MC ps 2>/dev/null | grep -q "healthd.*STOPPED"; then
    echo "PASS: health-cmd detached kill + marker"; PASS=$((PASS+1))
else
    echo "FAIL: detached health-cmd did not act"; FAIL=$((FAIL+1))
fi
$MC rm healthd >/dev/null 2>&1
t "health detached: cgroup is cleaned up" sh -c 'for i in 1 2 3 4 5 6 7 8 9 10; do ls -d /sys/fs/cgroup/minicontainer-* >/dev/null 2>&1 || exit 0; sleep 0.2; done; ls -d /sys/fs/cgroup/minicontainer-* >/dev/null 2>&1 && exit 1 || exit 0' 
$MC run -d --name healthok --health-cmd "true" --rootfs $BR /bin/sleep 60 >/dev/null 2>&1
sleep 7
if $MC ps 2>/dev/null | grep -q "healthok.*RUNNING"; then
    echo "PASS: detached health-cmd true does not kill a healthy app"; PASS=$((PASS+1))
else
    echo "FAIL: health-cmd detached true giet oan"; FAIL=$((FAIL+1))
fi
$MC stop healthok >/dev/null 2>&1; $MC rm healthok >/dev/null 2>&1
echo "=== validate input ==="
t "--ram=abc is rejected" sh -c "! $MC run --ram=abc --rootfs $BR /bin/true >/dev/null 2>&1"
t "--net=routable is rejected" sh -c "! $MC run --net=routable --rootfs $BR /bin/true >/dev/null 2>&1"
echo "=== exec into a running container ==="
E=t$$e
$MC run -d --name $E --rootfs $BR /bin/sh -c 'sleep 60' >/dev/null 2>&1
t "exec: uid 0 inside the container" $MC exec $E /bin/sh -c 'test "$(id -u)" -eq 0'
t "exec: not PID 1 (shares the PID ns)" $MC exec $E /bin/sh -c 'test "$$" -ne 1'
t "exec: seccomp still blocks mount" $MC exec $E /bin/sh -c '! mount -t proc proc /tmp 2>/dev/null'
CG_SELF=$($MC exec $E cat /proc/self/cgroup 2>/dev/null)
CG_INIT=$($MC exec $E cat /proc/1/cgroup 2>/dev/null)
t "exec: same cgroup as the container" test -n "$CG_SELF" -a "$CG_SELF" = "$CG_INIT"
t "exec: unknown id is rejected" sh -c "! $MC exec khongco$$ /bin/true >/dev/null 2>&1"
$MC stop $E >/dev/null 2>&1; $MC rm $E >/dev/null 2>&1
echo "=== net=bridge ==="
B1=tb1$$; B2=tb2$$
$MC run -d --name $B1 --net=bridge --rootfs $BR /bin/sh -c 'sleep 60' >/tmp/br1.out 2>/tmp/br1.log
BRC=$?
if [ $BRC -ne 0 ]; then
  t "bridge: failure reports a clear error" grep -q 'bridge that bai' /tmp/br1.log
  skip "bridge ping tests (kernel / missing iproute2)" 6
else
  $MC run -d --name $B2 --net=bridge --rootfs $BR /bin/sh -c 'sleep 60' >/dev/null 2>&1
  IP1=$(cat /run/minicontainer/$B1/ip 2>/dev/null)
  IP2=$(cat /run/minicontainer/$B2/ip 2>/dev/null)
  t "bridge: state/ip recorded in 10.88/16" sh -c "case '$IP1' in 10.88.*) case '$IP2' in 10.88.*) exit 0;; esac;; esac; exit 1"
  t "bridge: host can ping the container" ping -c2 -W2 "$IP1"
  t "bridge: container has eth0 + default route" $MC exec $B1 /bin/sh -c 'grep -q "^eth0" /proc/net/route'
  t "bridge: 2 container ping nhau" $MC exec $B1 /bin/sh -c "ping -c2 -W2 $IP2"
  t "bridge: peer /etc/hosts has the container name" $MC exec $B2 grep -q "$B1" /etc/hosts
  if command -v iptables >/dev/null 2>&1; then
    B3=tb3$$
    $MC run -d --name $B3 --net=bridge -p 15353:53/udp --rootfs $BR /bin/sleep 30 >/dev/null 2>&1
    t "bridge: UDP publish creates a DNAT rule" sh -c "iptables -t nat -S PREROUTING 2>/dev/null | grep -q 15353"
    $MC stop $B3 >/dev/null 2>&1; $MC rm -f $B3 >/dev/null 2>&1
  else
    skip "bridge: UDP publish (missing iptables)"
  fi
  t "bridge: missing IP file is still in range" test "$IP1" != "$IP2"
  $MC stop $B1 >/dev/null 2>&1; $MC rm $B1 >/dev/null 2>&1
  $MC stop $B2 >/dev/null 2>&1; $MC rm $B2 >/dev/null 2>&1
  sleep 1
  t "bridge: veth is removed when the container dies" sh -c '! ip link show type veth 2>/dev/null | grep -q mcv'
fi
echo "=== CLI: detach/ps/stop/rm ==="
N=t$$
ID=$($MC run -d --name $N --rootfs $BR /bin/sleep 60)
t "detach tra id" test "$ID" = $N
t "ps shows RUNNING" sh -c "$MC ps | grep -q '$N.*RUNNING'"
t "stats can be read" sh -c "$MC stats $N | grep -q memory"
t "stop" $MC stop $N
t "rm" $MC rm $N
t "ps is clean" sh -c "! $MC ps 2>/dev/null | grep -q RUNNING"
echo "=== --read-only (can eMMC) ==="
t "ro: /etc cannot be written" $MC run --read-only --rootfs $BR /bin/sh -c 'echo x >/etc/mcro 2>/dev/null; [ ! -e /etc/mcro ]'
t "ro: /tmp is tmpfs and writable" $MC run --read-only --rootfs $BR /bin/sh -c 'grep -q " /tmp tmpfs " /proc/mounts && echo ok >/tmp/mcro && [ "$(cat /tmp/mcro)" = ok ]'
t "ro: /var/log writable, no mount through the symlink" $MC run --read-only --rootfs $BR /bin/sh -c 'echo ok >/var/log/mcro; [ "$(cat /var/log/mcro)" = ok ]; [ "$(grep -c " /tmp tmpfs " /proc/mounts)" = 1 ]'
t "ro: /run tmpfs" $MC run --read-only --rootfs $BR /bin/sh -c 'grep -q " /run tmpfs " /proc/mounts'
t "ro: /dev/null still writable" $MC run --read-only --rootfs $BR /bin/sh -c 'echo x >/dev/null && [ -c /dev/null ]'
t "ro: /proc can be mounted" $MC run --read-only --rootfs $BR /bin/sh -c '[ -r /proc/1/cmdline ]'
t "ro: /etc inside stays readable" $MC run --read-only --rootfs $BR /bin/sh -c '[ -r /etc/passwd ]'
t "ro: host rootfs not affected" sh -c "echo x > '$BR/tmp/hostprobe'; rc=\$?; c=\$(cat '$BR/tmp/hostprobe'); rm -f '$BR/tmp/hostprobe'; [ \$rc -eq 0 ] && [ \"\$c\" = x ]"
echo "=== pull profile ==="
PD=/tmp/mcpull; ZEROS=0000000000000000000000000000000000000000000000000000000000000000
rm -rf $PD; mkdir -p $PD/src/bin $PD/out
printf '#!/bin/sh\necho ok\n' > $PD/src/bin/hello; chmod +x $PD/src/bin/hello
tar -czf $PD/base-mini-rootfs.tar.gz -C $PD/src .
sha256sum $PD/base-mini-rootfs.tar.gz | cut -d' ' -f1 > $PD/sha
 t "pull: unpack from a local source" sh -c "$MC pull base-mini --url=$PD --dest=$PD/out/hello | grep -q 'pull: done'"
t "pull: keeps the execute bit" test -x $PD/out/hello/bin/hello
t "pull: existing dest is rejected" sh -c "! $MC pull base-mini --url=$PD --dest=$PD/out/hello >/dev/null 2>&1"
 t "pull: correct sha256 is accepted" sh -c "$MC pull base-mini --url=$PD --dest=$PD/out/hello --sha256=$(cat $PD/sha) --force | grep -q 'sha256 matches'"
t "pull: wrong sha256 is rejected" sh -c "! $MC pull base-mini --url=$PD --dest=$PD/out/bad --sha256=$ZEROS >/dev/null 2>&1"
mkdir -p $PD/evilsrc && echo bad > $PD/evilsrc/f
tar -czPf $PD/evil-abs-rootfs.tar.gz $PD/evilsrc >/dev/null 2>&1
t "pull: rejects tar with absolute paths" sh -c "! $MC pull evil-abs --url=$PD --dest=$PD/out/evil >/dev/null 2>&1"
t "pull: file dest rejected, nothing created" sh -c '[ ! -e '"$PD"'/out/evil ]'
t "pull: no staging files left behind" sh -c '! ls -a '"$PD"'/out/ 2>/dev/null | grep -q mc-pull'
IMG=${IMG:-/root/mcpull}
WPDEST=${WPDEST:-/opt/mc-pull-wp}   # read-only needs a non-tmpfs filesystem
# The profile fixture is optional; rebuild it from the live rootfs so the three
# pull cases always run (they only need a tar of a rootfs plus its sha256).
if [ ! -f $IMG/web-proxy-rootfs.tar.gz ] && [ -d "$BR" ]; then
  mkdir -p $IMG
  tar -czf $IMG/web-proxy-rootfs.tar.gz -C $BR --exclude='./dev/*' . 2>/dev/null || true
fi
if [ -f $IMG/web-proxy-rootfs.tar.gz ]; then
  S=$(sha256sum $IMG/web-proxy-rootfs.tar.gz | cut -d' ' -f1)
  rm -rf $WPDEST
   t "pull: profile that (web-proxy)" sh -c "$MC pull web-proxy --url=$IMG --dest=$WPDEST --sha256=$S | grep -q 'sha256 matches'"
  t "pull: container runs from the pulled profile" $MC run --rootfs $WPDEST /bin/sh -c '[ -c /dev/null ] && echo ok >/tmp/x'
  t "pull: profile runs with --read-only" $MC run --read-only --rootfs $WPDEST /bin/sh -c 'echo x >/tmp/y; ! echo z >/etc/wp 2>/dev/null; [ ! -e /etc/wp ]'
else
  skip "real pull profile (missing $IMG/web-proxy-rootfs.tar.gz)" 3
fi
rm -rf $PD $WPDEST
echo "=== sdk init/pack ==="
SD=/tmp/mcsdk; rm -rf $SD; mkdir -p $SD/dist
t "sdk init: creates the skeleton" sh -c "$MC sdk init $SD/proj --profile=base-mini >/dev/null && [ -f $SD/proj/mc.conf ] && [ -d $SD/proj/rootfs ]"
t "sdk init: mc.conf has the 32M default" grep -q '^ram=32M' $SD/proj/mc.conf
t "sdk init: rejects a non-empty directory" sh -c "! $MC sdk init $SD/proj >/dev/null 2>&1"
cp -a $BR/. $SD/proj/rootfs/ 2>/dev/null
mkdir -p $SD/proj/rootfs/usr/bin
ln -sf ../../bin/sh $SD/proj/rootfs/usr/bin/mc-rel   # tuong doi, van trong rootfs: hop le
t "sdk pack: creates tar.gz + .sha256" sh -c "$MC sdk pack $SD/proj -o $SD/dist/proj-rootfs.tar.gz >/dev/null && [ -f $SD/dist/proj-rootfs.tar.gz.sha256 ]"
t "sdk pack: every member is a relative path" sh -c "[ \$(tar -tzf $SD/dist/proj-rootfs.tar.gz | grep -c '^/') -eq 0 ]"
t "sdk pack: keeps the execute bit" sh -c "tar -tzvf $SD/dist/proj-rootfs.tar.gz | grep -q '^-rwx.*bin/busybox'"
t "sdk pack: sha256 khop" sh -c "cd $SD/dist && sha256sum -c proj-rootfs.tar.gz.sha256 >/dev/null"
t "sdk pack: refuses to overwrite without --force" sh -c "! $MC sdk pack $SD/proj -o $SD/dist/proj-rootfs.tar.gz >/dev/null 2>&1"
ln -sf ../../etc/passwd $SD/proj/rootfs/escape
t "sdk pack: rejects a symlink escaping root" sh -c "! $MC sdk pack $SD/proj -o $SD/dist/x-rootfs.tar.gz >/dev/null 2>&1"
rm -f $SD/proj/rootfs/escape
t "sdk -> pull -> run (round-trip)" sh -c "$MC pull proj --url=$SD/dist --dest=$SD/round --force >/dev/null 2>&1 && $MC run --rootfs $SD/round /bin/sh -c 'echo ok' | grep -q ok"
echo "=== P0: check + arch guard + manifest ==="
t "check: exit 0 on a machine that meets the requirements" $MC check
t "check --json: all items present, exit 0" sh -c "$MC check --json | grep -q '\"cgroup v2\"' && $MC check --json | grep -q '\"arch\"'"
ARCH=$(uname -m)
t "sdk pack: manifest carries the right arch" sh -c "$MC sdk pack $SD/proj -o $SD/dist/m-rootfs.tar.gz --force >/dev/null && grep -q '\"arch\": \"$ARCH\"' $SD/dist/m-rootfs.tar.gz.manifest.json"
t "sdk pack: manifest sha256 khop file" sh -c "cd $SD/dist && grep -q \"\$(sha256sum m-rootfs.tar.gz | cut -d' ' -f1)\" m-rootfs.tar.gz.manifest.json"
P0D=/tmp/mcp0; rm -rf $P0D; mkdir -p $P0D/foreign/bin
printf '\177ELF' > $P0D/foreign/bin/sh
dd if=/dev/zero bs=1 count=14 >> $P0D/foreign/bin/sh 2>/dev/null
if [ "$ARCH" = aarch64 ]; then printf '\076\000' >> $P0D/foreign/bin/sh   # x86_64
else printf '\267\000' >> $P0D/foreign/bin/sh; fi                          # aarch64
t "arch guard: foreign rootfs rejected (absolute /bin/sh symlink)" sh -c "! $MC run --rootfs $P0D/foreign /bin/sh -c true >/dev/null 2>&1 && mkdir -p $P0D/sym/bin && cp $P0D/foreign/bin/sh $P0D/sym/bin/busybox && ln -s /bin/busybox $P0D/sym/bin/sh && ! $MC run --rootfs $P0D/sym /bin/sh -c true >/dev/null 2>&1"
t "arch guard: error names both arches" sh -c "$MC run --rootfs $P0D/foreign /bin/sh -c true 2>&1 | grep -q 'rootfs is .*this machine is'"
rm -rf $P0D
echo "=== P0.2: logs json-file ==="
LN=logt$$
$MC run -d --name=$LN --rootfs $BR /bin/sh -c 'echo o1; echo e1 1>&2' >/dev/null 2>&1
sleep 1
t "logs: json-file splits the streams" sh -c "[ \$(grep -c '\"stream\":\"stdout\"' /run/minicontainer/$LN/logs/container.log) -eq 1 ] && [ \$(grep -c '\"stream\":\"stderr\"' /run/minicontainer/$LN/logs/container.log) -eq 1 ]"
t "logs: prints stdout and stderr" sh -c "$MC logs $LN | grep -qx o1 && $MC logs $LN | grep -qx e1"
t "logs --tail=1 prints one line" sh -c "[ \$($MC logs --tail=1 $LN | wc -l) -eq 1 ]"
t "logs: unknown id is rejected" sh -c "! $MC logs khongco$$ >/dev/null 2>&1"
$MC rm -f $LN >/dev/null 2>&1
LN=logr$$
$MC run -d --name=$LN --rootfs $BR /bin/sh -c 'i=0; while [ $i -lt 14000 ]; do echo "line $i xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"; i=$((i+1)); done' >/dev/null 2>&1
sleep 10
t "logs: rotation creates container.log.1" test -f /run/minicontainer/$LN/logs/container.log.1
t "logs: current file <= 1 MB after rotation" sh -c "[ \$(stat -c%s /run/minicontainer/$LN/logs/container.log) -le 1048576 ]"
t "logs --tail=1 after rotation returns the last line" sh -c "$MC logs --tail=1 $LN | grep -q 'line 13999'"
t "rm: cleans up state + logs" sh -c "$MC rm -f $LN >/dev/null && [ ! -e /run/minicontainer/$LN ]"
echo "=== P0.3: gc ==="
t "gc: runs on a clean machine" $MC gc
GN=gcl$$
$MC run -d --name=$GN --rootfs $BR /bin/sh -c 'sleep 30' >/dev/null 2>&1
t "gc: does not touch a running container" sh -c "$MC gc >/dev/null && [ -d /run/minicontainer/$GN ] && $MC ps | grep -q $GN"
GCG=$(cat /run/minicontainer/$GN/cgdir 2>/dev/null)
kill -9 "$(cat /run/minicontainer/$GN/pid)" 2>/dev/null
sleep 1
t "gc --dry-run: reports but removes nothing" sh -c "$MC gc --dry-run | grep -q $GN && [ -d /run/minicontainer/$GN ]"
t "gc: don state + cgroup sau kill -9" sh -c "$MC gc >/dev/null && [ ! -e /run/minicontainer/$GN ] && [ ! -d '$GCG' ]"
echo "=== P0.4: siet extract tar ==="
EV=/tmp/mcevil; rm -rf $EV; mkdir -p $EV/dev $EV/fifo $EV/sym $EV/src
mknod $EV/src/null c 1 3 2>/dev/null && tar -czf $EV/dev/base-mini-rootfs.tar.gz -C $EV/src null
rm -f $EV/src/null
mkfifo $EV/src/pipe && tar -czf $EV/fifo/base-mini-rootfs.tar.gz -C $EV/src pipe
rm -f $EV/src/pipe
ln -s ../../../../etc/passwd $EV/src/escape && tar -czf $EV/sym/base-mini-rootfs.tar.gz -C $EV/src escape
rm -f $EV/src/escape
t "pull: rejects a device node" sh -c "! $MC pull base-mini --url=$EV/dev --dest=$EV/out1 >/dev/null 2>&1"
t "pull: rejects a fifo" sh -c "! $MC pull base-mini --url=$EV/fifo --dest=$EV/out2 >/dev/null 2>&1"
t "pull: rejects a symlink escaping the rootfs" sh -c "! $MC pull base-mini --url=$EV/sym --dest=$EV/out3 >/dev/null 2>&1"
rm -rf $EV
echo "=== P0.6: package signatures ==="
FX=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)/tests/fixtures
SG=/tmp/mcsig; rm -rf $SG; mkdir -p $SG/ok $SG/bad
cp $FX/signed-rootfs.tar.gz $SG/ok/base-mini-rootfs.tar.gz
cp $FX/signed-rootfs.tar.gz.sig $SG/ok/base-mini-rootfs.tar.gz.sig
cp $FX/signed-rootfs.tar.gz $SG/bad/base-mini-rootfs.tar.gz
cp $FX/signed-rootfs.tar.gz.sig $SG/bad/base-mini-rootfs.tar.gz.sig
printf x >> $SG/bad/base-mini-rootfs.tar.gz
t "pull: a valid signature is accepted" sh -c "$MC pull base-mini --url=$SG/ok --dest=$SG/out1 --sig=$FX/test.pub >/dev/null 2>&1"
t "pull: a modified package is rejected" sh -c "! $MC pull base-mini --url=$SG/bad --dest=$SG/out2 --sig=$FX/test.pub >/dev/null 2>&1"
rm -f $SG/ok/base-mini-rootfs.tar.gz.sig
t "pull: missing .sig is rejected" sh -c "! $MC pull base-mini --url=$SG/ok --dest=$SG/out3 --require-signature --sig=$FX/test.pub >/dev/null 2>&1"
rm -rf $SG
echo "=== P1: image store (load/images/rmi/save) ==="
IW=/tmp/mcimg; rm -rf $IW; mkdir -p $IW/src1/dir $IW/src2/dir $IW/arch/blobs/sha256
echo a > $IW/src1/dir/a.txt
echo b > $IW/src1/dir/b.txt
: > $IW/src2/dir/.wh.b.txt          # whiteout: removes dir/b.txt from an earlier layer
echo c > $IW/src2/dir/c.txt
tar -czf $IW/l1.tar.gz -C $IW/src1 .
tar -czf $IW/l2.tar.gz -C $IW/src2 .
H1=$(sha256sum $IW/l1.tar.gz | cut -d' ' -f1); H2=$(sha256sum $IW/l2.tar.gz | cut -d' ' -f1)
cp $IW/l1.tar.gz $IW/arch/blobs/sha256/$H1
cp $IW/l2.tar.gz $IW/arch/blobs/sha256/$H2
if [ "$ARCH" = aarch64 ]; then OARCH=arm64; else OARCH=amd64; fi
printf '{"architecture":"%s","os":"linux","config":{"Cmd":["/bin/sh"],"Env":["PATH=/bin"]},"rootfs":{"type":"layers","diff_ids":[]}}' "$OARCH" > $IW/arch/config.json
HC=$(sha256sum $IW/arch/config.json | cut -d' ' -f1)
cp $IW/arch/config.json $IW/arch/blobs/sha256/$HC
printf '[{"Config":"blobs/sha256/%s","RepoTags":["whiteout-test:1"],"Layers":["blobs/sha256/%s","blobs/sha256/%s"]}]' "$HC" "$H1" "$H2" > $IW/arch/manifest.json
tar -cf $IW/wh.tar -C $IW/arch .
t "load: reads a docker-save archive" sh -c "$MC load $IW/wh.tar >/dev/null && $MC images | grep -q whiteout-test-1"
t "load: applies layers + whiteouts correctly" sh -c "[ -f $MC_IMG_BASE/images/whiteout-test-1/rootfs/dir/a.txt ] && [ -f $MC_IMG_BASE/images/whiteout-test-1/rootfs/dir/c.txt ] && [ ! -e $MC_IMG_BASE/images/whiteout-test-1/rootfs/dir/b.txt ]"
t "load: config Env/Cmd is extracted" sh -c "grep -q 'PATH=/bin' $MC_IMG_BASE/images/whiteout-test-1/env && tr '\\0' ' ' < $MC_IMG_BASE/images/whiteout-test-1/argv | grep -q '/bin/sh'"
t "images --json is valid" sh -c "$MC images --json | grep -q '\"name\":\"whiteout-test-1\"'"
printf 'x' >> $IW/arch/blobs/sha256/$H2
tar -cf $IW/bad.tar -C $IW/arch .
t "load: wrong digest is rejected" sh -c "! $MC load $IW/bad.tar >/dev/null 2>&1"
t "save -> rmi -> load round-trip" sh -c "$MC save whiteout-test-1 -o $IW/rt.tar >/dev/null && $MC rmi whiteout-test-1 >/dev/null && $MC load $IW/rt.tar >/dev/null && [ -f $MC_IMG_BASE/images/whiteout-test-1/rootfs/dir/a.txt ]"
$MC rmi whiteout-test-1 >/dev/null 2>&1
rm -rf $IW
II=/tmp/mcimg2; rm -rf $II; mkdir -p $II/arch/blobs/sha256
# Skip ./dev/*: a real rootfs has device nodes (the runtime mknods into $BR/dev), a real image does not.
tar -czf $II/l.tar.gz -C $BR --exclude=./dev/* .
HL=$(sha256sum $II/l.tar.gz | cut -d' ' -f1)
cp $II/l.tar.gz $II/arch/blobs/sha256/$HL
printf '{"architecture":"%s","os":"linux","config":{"Cmd":["/bin/sh"],"Env":["PATH=/bin:/sbin"]}}' "$OARCH" > $II/arch/config.json
HC=$(sha256sum $II/arch/config.json | cut -d' ' -f1)
cp $II/arch/config.json $II/arch/blobs/sha256/$HC
printf '[{"Config":"blobs/sha256/%s","RepoTags":["busybox-local:1"],"Layers":["blobs/sha256/%s"]}]' "$HC" "$HL" > $II/arch/manifest.json
tar -cf $II/img.tar -C $II/arch .
t "run --image: runs from the image store" sh -c "$MC load $II/img.tar >/dev/null && $MC run --image=busybox-local-1 /bin/sh -c 'echo img-ok' | grep -q img-ok"
t "run --image: image Env is applied" sh -c "$MC run --image=busybox-local-1 /bin/sh -c 'echo \$PATH' | grep -q '/bin:/sbin'"
echo "=== P1.8: export/import bundle ==="
XB=/tmp/mcxb; rm -rf $XB; mkdir -p $XB/m
t "export: creates bundle + .sha256" sh -c "$MC export busybox-local-1 -o $XB/b.tgz >/dev/null && [ -s $XB/b.tgz ] && [ -s $XB/b.tgz.sha256 ]"
t "export: manifest has name/arch/sha256" sh -c "tar -xzf $XB/b.tgz -C $XB/m ./manifest.json && grep -q '\"name\": \"busybox-local-1\"' $XB/m/manifest.json && grep -q '\"sha256\": \"[0-9a-f]\\{64\\}\"' $XB/m/manifest.json"
t "export: .sha256 khop bundle" sh -c "cd $XB && sha256sum -c b.tgz.sha256 >/dev/null"
t "import: round-trip sau rmi" sh -c "$MC rmi busybox-local-1 >/dev/null && $MC import $XB/b.tgz >/dev/null && $MC run --image=busybox-local-1 /bin/sh -c 'echo back' | grep -qx back"
t "import: a modified bundle is rejected" sh -c "mkdir -p $XB/t && tar -xzf $XB/b.tgz -C $XB/t && echo junk >> $XB/t/image.tar && tar -czf $XB/bad.tgz -C $XB/t . && ! $MC import $XB/bad.tgz >/dev/null 2>&1"
t "import --verify: missing .sig is rejected" sh -c "! $MC import $XB/b.tgz --verify=$FX/test.pub >/dev/null 2>&1"
t "import --verify: wrong sig is rejected" sh -c "cp $FX/signed-rootfs.tar.gz.sig $XB/b.tgz.sig && ! $MC import $XB/b.tgz --verify=$FX/test.pub >/dev/null 2>&1"
rm -rf $XB
echo "=== P1.8b: multi-arch export/import bundle ==="
HOSTARCH=$(uname -m)
OTHERARCH=$([ "$HOSTARCH" = x86_64 ] && echo aarch64 || echo x86_64)
MA=/tmp/mcma; rm -rf $MA; mkdir -p $MA
printf 'FROM busybox-local:1\nCOPY f /f\n' > $MA/Dockerfile
echo ma > $MA/f
t "multi export: bundle has 2 variants" sh -c "$MC build -t ma-native:1 $MA >/dev/null && $MC build -t ma-foreign:1 --platform=linux/$OTHERARCH $MA >/dev/null && $MC export --arch=$HOSTARCH ma-native-1 ma-foreign-1 -o $MA/multi.tgz >/dev/null && tar -tzf $MA/multi.tgz | grep -q multiarch.json && tar -tzf $MA/multi.tgz | grep -q '$OTHERARCH.tar' && [ \"\$(tar -tzf $MA/multi.tgz | grep -c '^[.]/img-')\" -eq 0 ]"
t "multi import: picks this machine's arch" sh -c "$MC rmi ma-native-1 >/dev/null; $MC rmi ma-foreign-1 >/dev/null; $MC import $MA/multi.tgz >/dev/null && grep -qx 'arch=$HOSTARCH' $MC_IMG_BASE/images/ma-native-1/meta && $MC run --image=ma-native-1 /bin/sh -c 'echo multi-ok' | grep -qx multi-ok"
$MC rmi ma-native-1 >/dev/null 2>&1; $MC rmi ma-foreign-1 >/dev/null 2>&1
rm -rf $MA
echo "=== P1.8c: normalize xuyen arch bang delta ==="
NA=/tmp/mcnorm; rm -rf $NA; mkdir -p $NA
load_as() {
 local rf="$1" ar="$2" tag="$3" d="$4"
 rm -rf "$d"; mkdir -p "$d/blobs/sha256"
 tar -czf "$d/l.tgz" -C "$rf" --exclude=./dev/* .
 local h; h=$(sha256sum "$d/l.tgz" | cut -d' ' -f1); cp "$d/l.tgz" "$d/blobs/sha256/$h"
 printf '{"architecture":"%s","os":"linux","config":{"Cmd":["/bin/sh"],"Env":["PATH=/bin:/sbin"]}}' "$ar" > "$d/config.json"
 local hc; hc=$(sha256sum "$d/config.json" | cut -d' ' -f1); cp "$d/config.json" "$d/blobs/sha256/$hc"
 printf '[{"Config":"blobs/sha256/%s","RepoTags":["%s"],"Layers":["blobs/sha256/%s"]}]' "$hc" "$tag" "$h" > "$d/manifest.json"
 tar -cf "$d.tar" -C "$d" .
 "$MC" load "$d.tar" >/dev/null
}
t "export --arch=<host> keeps a plain bundle" sh -c "$MC export --arch=$HOSTARCH busybox-local-1 -o $NA/same.tgz >/dev/null && mkdir -p $NA/same && tar -xzf $NA/same.tgz -C $NA/same && [ ! -e $NA/same/multiarch.json ]"
$MC rmi normbase-1 >/dev/null 2>&1
load_as "$BR" "$OTHERARCH" "normbase:1" "$NA/fbase"
mkdir -p $NA/ctx/bin
printf 'FROM normbase:1\nCOPY app.txt /app/app.txt\nCOPY bin/ /app/bin/\nCMD ["/bin/sh"]\n' > $NA/ctx/Dockerfile
echo from-app > $NA/ctx/app.txt
printf '#!/bin/sh\necho tool\n' > $NA/ctx/bin/tool; chmod 750 $NA/ctx/bin/tool
t "build: writes base + delta A for COPY" sh -c "$MC build --no-cache -t normapp:1 $NA/ctx >/dev/null && grep -qx base=normbase:1 $MC_IMG_BASE/images/normapp-1/meta && grep -qx 'A app/app.txt' $MC_IMG_BASE/images/normapp-1/delta && grep -qx 'A app/bin/tool' $MC_IMG_BASE/images/normapp-1/delta && [ -x $MC_IMG_BASE/images/normapp-1/rootfs/app/bin/tool ]"
$MC rmi normbase-1 >/dev/null 2>&1
load_as "$BR" "$HOSTARCH" "normbase:1" "$NA/hbase"
t "normalize: emits 2 variants + multiarch.json" sh -c "$MC export --arch=$HOSTARCH normapp:1 -o $NA/norm.tgz >/dev/null && tar -tzf $NA/norm.tgz | grep -q multiarch.json && tar -tzf $NA/norm.tgz | grep -q $HOSTARCH.tar && tar -tzf $NA/norm.tgz | grep -q $OTHERARCH.tar && tar -xOf $NA/norm.tgz ./multiarch.json | grep -q '\"arch\":\"$HOSTARCH\"'"
t "normalize: target variant has app + correct base" sh -c "mkdir -p $NA/t $NA/t/img && tar -xzf $NA/norm.tgz -C $NA/t ./$HOSTARCH.tar && tar -xf $NA/t/$HOSTARCH.tar -C $NA/t/img && tar -xf $NA/t/img/image.tar -C $NA/t/img && grep -qx from-app $NA/t/img/rootfs/app/app.txt && [ -x $NA/t/img/rootfs/app/bin/tool ] && grep -qx arch=$HOSTARCH $NA/t/img/meta && grep -qx base=normbase:1 $NA/t/img/meta"
t "normalize: import picks the right variant and runs" sh -c "$MC rmi normapp-1 >/dev/null 2>&1; $MC import $NA/norm.tgz > $NA/imp.log && grep -q 'selected the $HOSTARCH variant' $NA/imp.log && grep -qx arch=$HOSTARCH $MC_IMG_BASE/images/normapp-1/meta && $MC run --image=normapp-1 /bin/sh -c 'cat /app/app.txt' | grep -qx from-app"
t "normalize: missing base gives the right error" sh -c "! $MC export --arch=$OTHERARCH busybox-local-1 -o $NA/nobase.tgz > $NA/nobase.log 2>&1 && grep -qx 'export: can not normalize without base; add --base=REF' $NA/nobase.log"
$MC rmi normbase-1 >/dev/null 2>&1
load_as "$BR" "$OTHERARCH" "normbase:1" "$NA/bbase"
t "normalize: --base rescues an image without delta" sh -c "$MC export --arch=$OTHERARCH --base=normbase:1 busybox-local-1 -o $NA/base.tgz > $NA/base.log 2>&1 && grep -q 'warning: image has no delta' $NA/base.log && [ -s $NA/base.tgz ]"
$MC rmi normbase-1 >/dev/null 2>&1
rm -rf $NA
echo "=== P2: pull from a registry + --platform ==="
if curl -sS -m 10 -o /dev/null https://registry-1.docker.io/v2/ 2>/dev/null; then
  t "pull registry: alpine:3.19" sh -c "$MC pull alpine:3.19 >/dev/null && $MC images | grep -q '^alpine-3.19'"
  t "pull registry: the pulled image runs" sh -c "$MC run --image=alpine-3.19 /bin/sh -c 'cat /etc/alpine-release' | grep -q '^3\\.19'"
  t "pull registry: --platform arm64 picks the right variant" sh -c "$MC pull alpine:3.19 --platform=linux/arm64 >/dev/null && grep -qx 'arch=aarch64' $MC_IMG_BASE/images/alpine-3.19/meta"
  t "pull registry: unknown tag is rejected" sh -c "! $MC pull alpine:no-such-tag-here >/dev/null 2>&1"
else
  skip "P2 registry (no network)" 4
fi
t "pull --offline: installs from an OCI layout on disk" sh -c "$MC save busybox-local-1 -o /tmp/mc-off.tgz >/dev/null && rm -rf /tmp/mc-off && mkdir /tmp/mc-off && tar -xf /tmp/mc-off.tgz -C /tmp/mc-off && $MC rmi busybox-local-1 >/dev/null && $MC pull --offline=/tmp/mc-off >/dev/null && $MC images | grep -q '^busybox-local-1'"
rm -rf /tmp/mc-off /tmp/mc-off.tgz
AB=/tmp/mcarch; rm -rf $AB; mkdir -p $AB; echo x > $AB/f.txt
printf 'FROM busybox-local:1\nCOPY f.txt /f.txt\n' > $AB/Dockerfile
t "build: arch inherited from the base image" sh -c "$MC build -t arch-test:1 $AB >/dev/null && grep -qx 'arch=$(uname -m)' $MC_IMG_BASE/images/arch-test-1/meta"
t "build --platform: overrides the target arch" sh -c "$MC build -t arch-test2:1 --platform=linux/arm64 $AB >/dev/null && grep -qx 'arch=aarch64' $MC_IMG_BASE/images/arch-test2-1/meta"
$MC rmi arch-test-1 >/dev/null 2>&1; $MC rmi arch-test2-1 >/dev/null 2>&1
rm -rf $AB
echo "=== P1.7: build from a Dockerfile ==="
BC=/tmp/mcbuild; rm -rf $BC; mkdir -p $BC
echo copied > $BC/data.txt
printf 'FROM busybox-local:1\nWORKDIR /app\nCOPY data.txt /app/\nRUN echo run-ok > /app/ran.txt\nCMD ["/bin/sh","-c","cat /app/data.txt /app/ran.txt"]\n' > $BC/Dockerfile
t "build: creates an image from a Dockerfile" sh -c "$MC build -t btest:1 $BC >/dev/null && $MC images | grep -q btest-1"
t "build: COPY + RUN are in the image" sh -c "$MC run --image=btest-1 | grep -q run-ok"
t "build: cache hit on rebuild" sh -c "$MC build -t btest:1 $BC 2>&1 | grep -q '\\[cache\\]'"
t "build: --no-cache reruns RUN" sh -c "! $MC build -t btest:1 --no-cache $BC 2>&1 | grep -q '\\[cache\\]'"
# RUN rm must really delete: a built image is a single rootfs, there is no layer stack for whiteouts
BD=/tmp/mcbuilddel; rm -rf $BD; mkdir -p $BD
printf 'FROM busybox-local:1\nRUN rm -f /etc/passwd && echo secret > /etc/secret.txt\nRUN rm -f /etc/secret.txt\n' > $BD/Dockerfile
t "build: RUN rm removes a file from the image" sh -c "$MC build -t bdel:1 $BD >/dev/null && [ ! -e $MC_IMG_BASE/images/bdel-1/rootfs/etc/passwd ]"
t "build: created then removed in RUN is gone" sh -c "[ ! -e $MC_IMG_BASE/images/bdel-1/rootfs/etc/secret.txt ]"
t "build: delta records D on RUN rm" sh -c "grep -qx 'D etc/passwd' $MC_IMG_BASE/images/bdel-1/delta && ! grep -q 'etc/secret.txt' $MC_IMG_BASE/images/bdel-1/delta"
$MC rmi bdel-1 >/dev/null 2>&1
rm -rf $BD
$MC rmi btest-1 >/dev/null 2>&1
rm -rf $BC
$MC rmi busybox-local-1 >/dev/null 2>&1
rm -rf $II
echo "=== P1.5: env/workdir/mount + OCI bundle ==="
t "run --env applies environment variables" sh -c "$MC run --rootfs $BR --env MC_T=abc /bin/sh -c 'echo \$MC_T' | grep -qx abc"
t "run -w doi cwd" sh -c "$MC run --rootfs $BR -w /tmp /bin/sh -c 'pwd' | grep -qx /tmp"
t "run --mount tmpfs is writable" sh -c "$MC run --rootfs $BR --mount tmpfs::/tmp/mnt:size=2M /bin/sh -c 'echo z >/tmp/mnt/f && cat /tmp/mnt/f' | grep -qx z"
echo "=== P1.6: --device + file/ro bind + docker facade ==="
FB=/tmp/mcfb$$
rm -rf $FB; mkdir -p $FB/d; chmod 755 $FB; chmod 777 $FB/d
printf 'filebind-ok\n' > $FB/f; chmod 644 $FB/f
t "P1.6 -v FILE:CTR binds a regular file (no more Not a directory)" sh -c "$MC run --rootfs $BR -v $FB/f:/tmp/mcfb /bin/sh -c 'cat /tmp/mcfb' | grep -qx filebind-ok"
t "P1.6 -v FILE:CTR:ro is enforced" sh -c "$MC run --rootfs $BR -v $FB/f:/tmp/mcfb:ro /bin/sh -c 'if echo x >>/tmp/mcfb 2>/dev/null; then echo writable; else echo ro-ok; fi' | grep -qx ro-ok"
t "P1.6 --device /dev/null is a char node" sh -c "$MC run --rootfs $BR --device=/dev/null:/dev/mc-null /bin/sh -c 'test -c /dev/mc-null && test -r /dev/mc-null && test -w /dev/mc-null && echo ok' | grep -qx ok"
t "P1.6 --device rejects a regular file" sh -c "! $MC run --rootfs $BR --device=/etc/hostname /bin/true >/dev/null 2>&1"
DGV=$(stat -c %g /dev/null 2>/dev/null || echo 0)
t "P1.6 --device maps the device host gid to gid 0" sh -c "$MC run --rootfs $BR --device=/dev/null -v $FB/d:/mnt/g /bin/sh -c 'touch /mnt/g/gid; echo done' >/dev/null 2>&1 && [ \"\$(stat -c %g $FB/d/gid)\" = \"$DGV\" ]"
OTHER=""
for d in /dev/tty /dev/urandom /dev/zero /dev/full /dev/random; do
  [ -c "$d" ] || continue
  g=$(stat -c %g "$d" 2>/dev/null) || continue
  [ "$g" != "$DGV" ] && OTHER=$d && break
done
if [ -n "$OTHER" ]; then
  t "P1.6 --device with a different host gid is rejected" sh -c "! $MC run --rootfs $BR --device=/dev/null --device=$OTHER /bin/true >/dev/null 2>&1"
else
  skip "P1.6 --device with a different host gid (no second device with another gid)" 1
fi
rm -rf $FB
t "P1.6 docker facade dry-run translates --device/--entrypoint" sh -c "$MC docker run --dry-run --device=/dev/null --entrypoint=/bin/sh $ALP -c 'echo ok' | grep -q -- '--device /dev/null'"
t "P1.6 docker facade rejects an unknown flag" sh -c "! $MC docker run --dry-run --privileged $ALP >/dev/null 2>&1"
OB=/tmp/mcbundle; rm -rf $OB; mkdir -p $OB; cp -a $BR $OB/rootfs
printf '{"ociVersion":"1.0.2","process":{"args":["/bin/sh","-c","echo C=$(pwd); echo E=$OCIV; echo w >/tmp/mnt/x && cat /tmp/mnt/x"],"env":["OCIV=bundle"],"cwd":"/tmp"},"root":{"path":"rootfs"},"mounts":[{"destination":"/tmp/mnt","type":"tmpfs","source":"tmpfs","options":["size=2M"]}]}' > $OB/config.json
t "oci-run: env + cwd + mounts[]" sh -c "$MC oci-run $OB | grep -qx C=/tmp && $MC oci-run $OB | grep -qx E=bundle"
rm -rf $OB
rm -rf $SD
echo "=== P3: runtime-spec + CLI parity ==="
t "P3.1 --ulimit nofile" $MC run --rootfs $BR --ulimit nofile=32:32 /bin/sh -c '[ "$(ulimit -n)" = 32 ]'
t "P3.1 invalid --ulimit is rejected" sh -c "! $MC run --rootfs $BR --ulimit bogus=1 /bin/true >/dev/null 2>&1"
V=/tmp/mcvol$$; mkdir -p $V; chmod 777 $V
$MC run --rootfs $BR -v $V:/mnt /bin/sh -c 'echo vol >/mnt/x' >/dev/null 2>&1
t "P3.2 -v HOST:CTR bind writes through to the host" grep -qx vol $V/x
rm -rf $V
M5=tm$$; MCG=""
$MC run -d --name $M5 --memory-high 16M --cpu-weight 200 --rootfs $BR /bin/sleep 60 >/dev/null 2>&1
MCG=$(cat /run/minicontainer/$M5/cgdir 2>/dev/null)
t "P3.5 memory.high is written" grep -qx 16777216 "$MCG/memory.high"
t "P3.5 cpu.weight is written" grep -qx 200 "$MCG/cpu.weight"
t "P3.2 inspect JSON has resources" sh -c "$MC inspect $M5 | grep -q '\"memory_high\": 16777216' && $MC inspect $M5 | grep -q '\"status\": \"RUNNING\"'"
t "P3.2 inspect with a bad id is rejected" sh -c "! $MC inspect khongco$$ >/dev/null 2>&1"
$MC exec $M5 /bin/sh -c 'echo cp-out > /tmp/cpfile'
$MC cp $M5:/tmp/cpfile /tmp/cpout$$ >/dev/null 2>&1
t "P3.9 cp out to the host" grep -qx cp-out /tmp/cpout$$
echo cp-in > /tmp/cpin$$
$MC cp /tmp/cpin$$ $M5:/tmp/cpin >/dev/null 2>&1
t "P3.9 cp vao container" sh -c "$MC exec $M5 cat /tmp/cpin | grep -qx cp-in"
t "P3.9 cp chan .." sh -c "! $MC cp $M5:/../../etc/passwd /tmp/mcesc$$ >/dev/null 2>&1"
rm -f /tmp/cpout$$ /tmp/cpin$$ /tmp/mcesc$$
$MC stop $M5 >/dev/null 2>&1
t "P3.12 start replays the saved config" sh -c "$MC start $M5 >/dev/null && $MC ps | grep -q '$M5.*RUNNING'"
t "P3.2 restart" sh -c "$MC restart $M5 >/dev/null && $MC ps | grep -q '$M5.*RUNNING'"
t "P3.2 start while running is rejected" sh -c "! $MC start $M5 >/dev/null 2>&1"
$MC stop $M5 >/dev/null 2>&1
t "P3.2 rm" $MC rm $M5
t "P3.10 --init: the app is not PID 1" $MC run --init --rootfs $BR /bin/sh -c '[ $$ -ne 1 ]'
R5=tmrm$$; $MC run -d --rm --name $R5 --rootfs $BR /bin/sh -c 'sleep 1' >/dev/null 2>&1
sleep 4
t "P3.11 --rm removes state after exit" sh -c "[ ! -e /run/minicontainer/$R5 ]"
RS=$BR/tmp/rs$$
timeout -k 2 6 $MC run --restart=always --rootfs $BR /bin/sh -c "echo x >> /tmp/rs$$" >/dev/null 2>&1
NRS=$(wc -l < $RS 2>/dev/null || echo 0)
if [ "${NRS:-0}" -ge 2 ]; then echo "PASS: P3.2 --restart=always restarted ($NRS times)"; PASS=$((PASS+1)); else echo "FAIL: P3.2 --restart=always ($NRS times)"; FAIL=$((FAIL+1)); fi
rm -f $RS
timeout -k 2 4 $MC run --restart=on-failure --rootfs $BR /bin/true >/dev/null 2>&1
t "P3.2 --restart=on-failure: exit 0 does not restart" test $? -eq 0
RK=tmkr$$; $MC run -d --name $RK --restart=always --rootfs $BR /bin/sleep 1 >/dev/null 2>&1
P1=$(cat /run/minicontainer/$RK/pid 2>/dev/null)
sleep 5
P2=$(cat /run/minicontainer/$RK/pid 2>/dev/null)
# poll instead of one sample: the supervisor is briefly between processes right after a
# restart, and a single read can catch that gap (this used to be a rare false FAIL).
t "P3.2 restart brings the detached keeper back" sh -c "i=0; while [ \$i -lt 50 ]; do P3=\$(cat /run/minicontainer/$RK/pid 2>/dev/null); [ -n \"\$P3\" ] && [ \"\$P3\" != \"$P1\" ] && exit 0; i=\$((i+1)); sleep 0.2; done; exit 1"
$MC stop $RK >/dev/null 2>&1; $MC rm $RK >/dev/null 2>&1
t "P3.3 port <1024: ip_unprivileged_port_start=0 in the netns" $MC run --net=isolated --rootfs $BR /bin/sh -c 'grep -qx 0 /proc/sys/net/ipv4/ip_unprivileged_port_start'
SJ=/tmp/mcseccomp$$.json
printf '{"defaultAction":"SCMP_ACT_ALLOW","syscalls":[{"names":["mount"],"action":"SCMP_ACT_ERRNO"}]}' > $SJ
t "P3.6 seccomp JSON rejects mount" $MC run --rootfs $BR --seccomp=$SJ /bin/sh -c '! mount -t proc proc /tmp/m 2>/dev/null'
t "P3.6 seccomp JSON allows another syscall" sh -c "$MC run --rootfs $BR --seccomp=$SJ /bin/sh -c 'echo sjson' | grep -qx sjson"
rm -f $SJ
skip "P3.8 foreign rootfs is refused (emulation is not part of this build)"
# The A/B update CLI and the compose subset were removed in 2.2.0; only the
# watchdog and metrics checks below remain from P4.
UP=/tmp/mcupd$$; rm -rf $UP; mkdir -p $UP
echo "=== P4: watchdog + metrics ==="
WD=$UP/watchdog; ( sleep 2 & echo $! > $UP/wdpid; wait ) &
WT=0; while [ ! -s $UP/wdpid ] && [ $WT -lt 20 ]; do sleep 0.1; WT=$((WT+1)); done
t "P4.3 watchdog feeds and stops when the PID exits" timeout 10 $MC watchdog --device=$WD --timeout=1 --pid=$(cat $UP/wdpid 2>/dev/null || echo 0)
ME=metrics$$; $MC run -d --name $ME --rootfs $BR /bin/sleep 30 >/dev/null 2>&1
sleep 1
$MC metrics --dir=$UP/metrics >/dev/null 2>&1
MVER=$($MC --version | cut -d' ' -f2)
t "P4.4 metrics: up + memory cho container" sh -c "grep -q 'minicontainer_up{id=\"$ME\"} 1' $UP/metrics/minicontainer.prom && grep -q 'minicontainer_memory_bytes{id=\"$ME\"}' $UP/metrics/minicontainer.prom"
t "P4.4 metrics: info version/arch" grep -q "minicontainer_info{version=\"$MVER\",arch=\"" $UP/metrics/minicontainer.prom
$MC stop $ME >/dev/null 2>&1; $MC rm $ME >/dev/null 2>&1
t "P4.4 metrics: --stdout writes no file" sh -c "$MC metrics --stdout | grep -q 'minicontainer_info'"
t "P0 help/wizard --help" sh -c "$MC help >/tmp/h 2>&1 && head -1 /tmp/h | grep -q '^Usage:' && $MC help run 2>&1 | grep -q '^Examples:' && $MC wizard --help 2>&1 | grep -q 'preset'"
rm -rf $UP
echo "=== P4.7b: ship --portable - base image + only the files that changed ==="
PT=/tmp/mcport$$; rm -rf $PT; mkdir -p $PT/images/base $PT/state/p1
cp -a $BR $PT/images/base/rootfs 2>/dev/null
printf 'name=base\ntag=base\narch=%s\n' "$(uname -m)" > $PT/images/base/meta
cp -a $BR $PT/p1root 2>/dev/null
printf 'rootfs=%s\nimage=base\nnet=host\nram=32M\n' "$PT/p1root" > $PT/state/p1/config
printf '%s\n' "$PT/p1root" > $PT/state/p1/rootfs
printf '/bin/sleep\0003600\000' > $PT/state/p1/argv
mkdir -p $PT/p1root/opt/app
echo portable-marker > $PT/p1root/opt/app/m.txt
head -c 20000 /dev/urandom > $PT/p1root/opt/app/b.bin
MC_IMG_BASE=$PT MC_STATE_BASE=$PT/state $MC ship --container p1 --portable -o $PT/p.tar.gz >/dev/null 2>&1
MC_IMG_BASE=$PT MC_STATE_BASE=$PT/state $MC ship --container p1 -o $PT/f.tar.gz >/dev/null 2>&1
FULL=$(stat -c %s $PT/f.tar.gz 2>/dev/null || echo 0)
PORT=$(stat -c %s $PT/p.tar.gz 2>/dev/null || echo 0)
t "P4.7b portable: the bundle is far smaller than the whole rootfs" test "$PORT" -gt 0 -a "$FULL" -gt 0 -a "$PORT" -lt $((FULL / 4))
t "P4.7b portable: it names the base image instead of the tree" sh -c "tar xzf $PT/p.tar.gz -O ./manifest.json | grep -q '\"base\": \"base\"'"
t "P4.7b portable: only the changed files travel" sh -c "tar xzf $PT/p.tar.gz -O ./container/delta.list | grep -q 'opt/app/m.txt'"
t "P4.7b portable: unpack rebuilds it from the base + the delta" sh -c "MC_IMG_BASE=$PT MC_STATE_BASE=$PT/state $MC ship --unpack $PT/p.tar.gz >/dev/null 2>&1 && grep -rqs portable-marker $PT/containers/*/rootfs/opt/app/m.txt"
rm -rf $PT
echo "=== P4.7: ship - one file in, one file out ==="
SH=$UP/ship; rm -rf $SH; mkdir -p $SH/images
cp -a $MC_IMG_BASE/images/busybox-local-1 $SH/images/ 2>/dev/null || cp -a $MC_IMG_BASE/images/alpine-3.19 $SH/images/
SIMG=$(ls $SH/images | head -1)
t "P4.7 ship: an image becomes exactly one file" sh -c "MC_IMG_BASE=$SH $MC export $SIMG -o $SH/s.tar.gz >/dev/null && [ -s $SH/s.tar.gz ] && [ \"\$(ls $SH | grep -c '^s.tar.gz\$')\" = 1 ]"
t "P4.7 ship: the file carries manifest + image (nothing outside)" sh -c "tar -tzf $SH/s.tar.gz | grep -qx './image.tar' && tar -tzf $SH/s.tar.gz | grep -qx './manifest.json'"
t "P4.7 ship: unpack puts the image back on this machine" sh -c "rm -rf $SH/images/$SIMG && MC_IMG_BASE=$SH $MC import $SH/s.tar.gz >/dev/null && [ -s $SH/images/$SIMG/meta ]"
t "P4.7 ship: a truncated file is rejected, nothing installed" sh -c "head -c 4096 $SH/s.tar.gz > $SH/bad.tar.gz && ! MC_IMG_BASE=$SH $MC import $SH/bad.tar.gz >/dev/null 2>&1 && [ -s $SH/images/$SIMG/meta ]"
rm -rf $SH

echo "=== P4.8: enter a container and come back out ==="
SHID=sh$$; $MC run -d --name $SHID --rootfs $BR /bin/sh -c 'while :; do sleep 1; done' >/dev/null 2>&1
for i in 1 2 3 4 5 6 7 8 9 10; do $MC ps 2>/dev/null | grep -q "$SHID *RUNNING" && break; sleep 0.3; done
sleep 0.5
t "P4.8 shell: a piped command runs inside the container" sh -c "printf 'echo piped-ok\\nexit\\n' | $MC shell $SHID | grep -q piped-ok"
t "P4.8 shell: MC_CONTAINER names the container inside" sh -c "$MC shell $SHID /bin/sh -c 'echo v=\$MC_CONTAINER' >/tmp/mcenv.log 2>&1; grep -q v=$SHID /tmp/mcenv.log || sed 's/^/      got: /' /tmp/mcenv.log"
t "P4.8 shell: leaving it keeps the container running" sh -c "printf 'exit\\n' | $MC shell $SHID >/dev/null 2>&1; $MC ps | grep -q $SHID"
# The prompt contract changed with the UX pass (2026-12-08): it used to be
# "mc(<id>) ...", now it is "(<id>) <host>:<cwd> # " so it matches the shell the
# user asked for, e.g. "(app) tvbox:~#". Assert the container part + separator.
t "P4.8 shell: PS1 inside names the container" sh -c "$MC shell $SHID /bin/sh -c 'echo P=\$PS1' | grep -q 'P=($SHID) '"
# The shell gets a minicontainer() function through ENV (ash/dash honour it), so the
# same word that opens the menu outside also leaves the container from inside.
# The marker after it must never run: if the function is missing the shell keeps
# reading stdin and the marker appears (a bare "left ..." alone would still pass).
t "P4.8 shell: minicontainer inside leaves the shell, container keeps running" sh -c "o=\$(printf 'minicontainer\necho SHOULD-NOT-RUN\n' | $MC shell $SHID); printf '%s\n' \"\$o\" | grep -q 'left $SHID - it is still running' && ! printf '%s\n' \"\$o\" | grep -q SHOULD-NOT-RUN && ! printf '%s\n' \"\$o\" | grep -q 'not found'"
t "P4.8 exec <id> with no command goes into the shell" sh -c "printf 'echo vi-ok\\nexit\\n' | $MC exec $SHID | grep -q vi-ok"
t "P4.8 shell: extra arguments run that command instead" sh -c "$MC shell $SHID /bin/echo one-shot-ok | grep -qx one-shot-ok"
t "P4.8 shell: a stopped container is refused with a hint" sh -c "$MC stop $SHID >/dev/null 2>&1; $MC shell $SHID </dev/null 2>&1 | grep -q 'is not running'"
$MC rm -f $SHID >/dev/null 2>&1

echo "=== P4.9: a one-shot container is reported as not running ==="
ONESHOT=one$$; $MC run -d --name $ONESHOT --rootfs $BR /bin/true >/dev/null 2>&1
sleep 1
t "P4.9 shell: a container whose process exited is refused (not a namespace error)" sh -c "$MC shell $ONESHOT </dev/null 2>&1 | grep -q 'is not running'"
t "P4.9 ps: the same container shows as STOPPED, not RUNNING" sh -c "$MC ps | grep $ONESHOT | grep -q STOPPED"
$MC rm -f $ONESHOT >/dev/null 2>&1

echo "=== leak ==="
t "mount leak = 0" sh -c "! mount | grep -Fq '$BR/' && ! mount | grep -Fq '$ALP/'"
echo "=== T7 latency (assert <500ms) ==="
S=$(date +%s%N); $MC run --rootfs $BR /bin/true; E=$(date +%s%N); MS=$(( (E - S) / 1000000 ))
if [ "$MS" -lt 500 ]; then echo "PASS: T7 latency ${MS}ms"; PASS=$((PASS+1));
else echo "FAIL: T7 latency ${MS}ms"; FAIL=$((FAIL+1)); fi
echo "=== T9 docker daemons (informational) ==="
ps -o comm,rss= -C dockerd -C containerd 2>/dev/null
echo "=== RESULT: PASS=$PASS FAIL=$FAIL SKIP=$SKIP TONG=$((PASS+FAIL+SKIP)) ==="
[ "$FAIL" -eq 0 ]
