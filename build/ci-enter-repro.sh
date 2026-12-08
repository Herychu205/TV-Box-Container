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
enter_flow() {   # open the menu, walk to the container, choose "Enter it", run one marker
    ( sleep 1.2
      printf '1'; sleep 0.8        # Containers
      printf '\r'; sleep 0.8      # the container
      printf '\r'; sleep 0.8      # Actions
      printf '7'; sleep 1.5        # Enter it (interactive shell)
      printf "echo $1\r"; sleep 0.8
      printf 'exit\r'; sleep 1.5
      printf 'q'; sleep 0.3
    ) | timeout 60 script -qec "$MC menu" /dev/null 2>&1 | tr -d '\r'
}

echo "=== first entry ==="
enter_flow FIRST-MARKER
echo "=== second entry (fresh menu) ==="
enter_flow SECOND-MARKER

echo "=== create flow: menu -> Create -> it enters by itself ==="
CREATEOUT=$( ( sleep 1.2
  printf '2'; sleep 1.2                                  # Create a container
  i=0; while [ $i -lt 9 ]; do printf '\033[B'; i=$((i+1)); sleep 0.1; done
  sleep 0.3; printf '\r'; sleep 1.5                     # Create -> runs, then enters
  printf 'echo CREATE-MARKER\r'; sleep 0.9
  printf 'exit\r'; sleep 1.2
  printf 'q'; sleep 0.3
) | timeout 60 script -qec "$MC menu" /dev/null 2>&1 | tr -d '\r' )
echo "$CREATEOUT" | grep -E "CREATE-MARKER|entering|no /bin/sh|exited before|left " | head -6
echo "=== container list after create ==="; $MC ps | head -3

echo "=== after first exit (from inside the pty) ==="; cat /tmp/repro-ps.txt 2>/dev/null | head -4
echo "=== after: container state ==="; $MC ps | head -3
$MC rm -f "$ID" >/dev/null 2>&1
