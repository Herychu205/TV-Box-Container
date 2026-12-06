#!/bin/bash
# soak.sh - run many container rounds and check for leaks after each one.
# Usage (on the box, as root): bash soak.sh            # 100 rounds
#                             ITER=1000 bash soak.sh   # dai hon
#                              HOUR=24 bash soak.sh     # run by hours (overrides ITER)
MC=${MC:-/usr/local/bin/minicontainer}
BR=${BR:-/opt/rootfs}
ITER=${ITER:-100}
if [ -n "${HOUR:-}" ]; then ITER=$(( HOUR * 3000 )); fi  # ~3 vong/giay -> ~3000/gio

count_cgroups() { ls -d /sys/fs/cgroup/minicontainer-* 2>/dev/null | wc -l; }
count_mounts()  { mount 2>/dev/null | grep -cE "$BR/"; }
count_state()   { ls -d /run/minicontainer/* 2>/dev/null | wc -l; }
mem_avail()     { awk '/MemAvailable/{print $2}' /proc/meminfo; }

LEAK=0; ERR=0
MEM0=$(mem_avail)
# bridge needs iproute2 + the veth module; without them the bridge round is skipped
NB=$(cat /proc/sys/kernel/random/uuid 2>/dev/null | cut -c1-8)
if $MC run -d --name probe$NB --net=bridge --rootfs $BR /bin/sh -c 'sleep 5' >/dev/null 2>&1; then
  $MC stop probe$NB >/dev/null 2>&1; $MC rm probe$NB >/dev/null 2>&1; HAVE_BRIDGE=1
else
  HAVE_BRIDGE=0; echo "soak: no bridge available -> bridge rounds will be skipped"
fi
echo "soak: ITER=$ITER  start cgroups=$(count_cgroups) mounts=$(count_mounts) state=$(count_state) MemAvailable=${MEM0}kB"

start=$(date +%s)
i=0
while [ $i -lt $ITER ]; do
  i=$((i+1))
  case $(( i % 6 )) in
    0) $MC run --rootfs $BR /bin/true || ERR=$((ERR+1)) ;;
    1) $MC run --ram=64M --cpu=20 --rootfs $BR /bin/sh -c 'echo hi >/dev/null' || ERR=$((ERR+1)) ;;
    2) $MC run --net=isolated --rootfs $BR /bin/sh -c 'cat /proc/net/route >/dev/null' || ERR=$((ERR+1)) ;;
    3) $MC run --pids=64 --disk=50M --rootfs $BR /bin/sh -c 'true' || ERR=$((ERR+1)) ;;
    4) $MC run --read-only --rootfs $BR /bin/sh -c 'echo x >/tmp/sk; echo y >/var/log/sk; (echo z >/etc/sk) 2>/dev/null; [ ! -e /etc/sk ]' || ERR=$((ERR+1)) ;;
    5)
      [ $HAVE_BRIDGE = 1 ] || continue
      N=s$$
      $MC run -d --name $N --net=bridge --rootfs $BR /bin/sh -c 'sleep 30' >/dev/null 2>&1 || { ERR=$((ERR+1)); continue; }
      $MC exec $N /bin/sh -c 'test "$(id -u)" -eq 0' >/dev/null 2>&1 || ERR=$((ERR+1))
      [ -f /run/minicontainer/$N/ip ] || ERR=$((ERR+1))
      $MC stop $N >/dev/null 2>&1 || ERR=$((ERR+1))
      $MC rm $N >/dev/null 2>&1 || ERR=$((ERR+1))
      ;;
  esac
  if [ $(( i % 20 )) -eq 0 ]; then
    sleep 1   # let the previous round finish its watchdog/cgroup cleanup
    C=$(count_cgroups); M=$(count_mounts); S=$(count_state)
    if [ "$C" != 0 ] || [ "$M" != 0 ] || [ "$S" != 0 ]; then
      echo "LEAK at round $i: cgroups=$C mounts=$M state=$S"; LEAK=$((LEAK+1))
    fi
    [ $(( i % 100 )) -eq 0 ] && echo "  $i/$ITER  elapsed=$(( $(date +%s) - start ))s  MemAvailable=$(mem_avail)kB  err=$ERR leak=$LEAK"
  fi
done

MEM1=$(mem_avail)
DROP=$(( (MEM0 - MEM1) / 1024 ))
echo "soak done: $i rounds, elapsed=$(( $(date +%s) - start ))s, errors=$ERR, leak-rounds=$LEAK"
echo "  end: cgroups=$(count_cgroups) mounts=$(count_mounts) state=$(count_state) MemAvailable=${MEM1}kB (drop ${DROP}kB)"
# MemAvailable bien dong theo chuong trinh khac -> bao dong 64MB rieng cho leak
[ $DROP -gt 65536 ] && { echo " SUSPECT: memory dropped by more than 64MB over $i rounds"; LEAK=$((LEAK+1)); }
[ $ERR -eq 0 ] && [ $LEAK -eq 0 ] || exit 1
echo "SOAK OK"
