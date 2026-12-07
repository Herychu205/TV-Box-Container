#!/bin/sh
# ci-enter-repro.sh - drive the menu through the "Enter it -> exit -> Enter it again" flow
# on a real box (root + an image), recording every frame. CI only.
MC=${MC:-/usr/local/bin/minicontainer}
ID=repro$$
IMG=${IMAGE:-alpine-3.19}
$MC rm -f "$ID" >/dev/null 2>&1
$MC run -d --name "$ID" --image "$IMG" /bin/sh -c 'while :; do sleep 1; done' >/dev/null 2>&1 || {
    echo "cannot start $ID (image $IMG missing?)"; exit 1; }
sleep 2
echo "=== container ==="; $MC ps | head -3
P=$(cat /run/minicontainer/$ID/pid 2>/dev/null)
echo "=== /proc/$P/root/bin ==="
ls -l "/proc/$P/root/bin/sh" 2>&1 | head -2
[ -x "/proc/$P/root/bin/sh" ] && echo "test -x: yes" || echo "test -x: no"
( sleep 1.5
  printf '1'; sleep 0.8        # Containers
  printf '\r'; sleep 0.8       # the container
  printf '\r'; sleep 0.8       # Actions
  printf '7'; sleep 1.5        # Enter it (interactive shell)
  printf 'echo FIRST-MARKER\r'; sleep 0.8
  printf 'exit\r'; sleep 1.5   # back to "still RUNNING"
  $MC ps | head -3 >>/tmp/repro-ps.txt 2>&1
  printf '1'; sleep 2.5        # Enter it again
  printf 'echo SECOND-MARKER\r'; sleep 0.8
  printf 'exit\r'; sleep 1.5
  printf '2'; sleep 0.8        # leave it running
  printf 'q'; sleep 0.5; printf 'q'; sleep 0.5; printf 'q'; sleep 0.5
) | timeout 90 script -qec "$MC menu" /dev/null 2>&1 | tr -d '\r'
echo "=== after first exit (from inside the pty) ==="; cat /tmp/repro-ps.txt 2>/dev/null | head -4
echo "=== after: container state ==="; $MC ps | head -3
$MC rm -f "$ID" >/dev/null 2>&1
