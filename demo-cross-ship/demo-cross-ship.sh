#!/usr/bin/env bash
# demo-cross-ship.sh - ship a container in both directions (TV Box <-> laptop) with minicontainer
#
# How to run (no hard-coded IP or password):
#   ./build-local.sh            # once: build the aarch64 + x86_64 binaries from source
#   BOX=<IP_BOX> SSHPASS_FILE=/path/to/pass.txt bash demo-cross-ship.sh
# Without build-local.sh the script downloads the binaries from the GitHub release (v2.0.0).
#
# Required variables:
#   BOX           Tailscale/LAN address of the TV Box
#   SSHPASS_FILE  file holding the SSH password (chmod 600)
# Optional variables:
#   SKIP_CLEANUP=1   skip the cleanup at the start of the script
#   RELEASE_VER=2.0.0
set -euo pipefail

DEMO_DIR="$(cd "$(dirname "$0")" && pwd)"
RESULTS="$DEMO_DIR/results"
mkdir -p "$RESULTS"

: "${BOX:?set BOX=<IP_BOX>}"
: "${SSHPASS_FILE:?set SSHPASS_FILE=<file with the ssh password>}"
[ -r "$SSHPASS_FILE" ] || { echo "cannot read SSHPASS_FILE" >&2; exit 1; }

RELEASE_VER="${RELEASE_VER:-2.0.0}"
# Where the demo installs and uses minicontainer on the box. Change it to keep an
# existing install (e.g. one that a long soak is using) untouched:
#   MC_DIR=/opt/mc-demo bash demo-cross-ship.sh
MC_DIR="${MC_DIR:-/usr/local/bin}"
MCBIN="$MC_DIR/minicontainer"
RELEASE_URL="https://github.com/NAMKHANH145/TV-Box-Container/releases/download/v${RELEASE_VER}"
# Prefer the binary built from source (./build-local.sh); only download the release otherwise.
LOCAL_ARM="$DEMO_DIR/minicontainer-linux-aarch64"
LOCAL_X86="$DEMO_DIR/minicontainer-linux-x86_64"
SCIP_OPTS=(-q -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o ConnectTimeout=15)
SSH_OPTS=(-q -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o ConnectTimeout=15)

# What each step does: which machine, what it does, which command, what you should see.
# Printed before the step runs so a reader can follow along as if typing it.
declare -A NOTE=(
[P1]='MACHINE : Laptop (the terminal you are in)
TASK    : prepare the minicontainer binary for the laptop
TYPE    : $ ./build-local.sh
          $ ./minicontainer-linux-x86_64 --version
SEE     : minicontainer 2.2.0 (x86_64, glibc, static)'
[P2]='MACHINE : TV BOX (over SSH)
TASK    : clear old containers/images so the demo starts clean
TYPE    : $ minicontainer ps
          $ minicontainer rm -f <id>      (for every container left behind)
          $ minicontainer rmi <image>     (for every image left behind)
SEE     : containers: (empty) - images: 0 or 1'
[P3]='MACHINE : Laptop -> TV BOX (archive)
TASK    : pack app-box/ into one .tar.gz and unpack it on the box
TYPE    : $ tar czf app-box.tar.gz -C . app-box
          $ scp app-box.tar.gz root@<IP_BOX>:/root/demo-mc/
          $ ssh root@<IP_BOX> "cd /root/demo-mc && rm -rf app-box && tar xzf app-box.tar.gz"
SEE     : matching sha256, 3 files: Dockerfile, resolv.conf, weather.py'
[A1]='MACHINE : Laptop -> TV BOX (scp)
TASK    : copy the aarch64 binary built from source to the box
TYPE    : $ scp minicontainer-linux-aarch64 root@<IP_BOX>:/root/
          $ sha256sum /root/minicontainer-linux-aarch64
SEE     : the sha256 of the aarch64 binary'
[A2]='MACHINE : TV BOX
TASK    : install the binary and check the machine
TYPE    : $ install -m755 /root/minicontainer-linux-aarch64 $MCBIN
          $ minicontainer --version
          $ minicontainer check
SEE     : 2.2.0 (aarch64, musl, static) and 11 ok lines'
[A3]='MACHINE : TV BOX
TASK    : build the weather app for arm64 and run it
TYPE    : $ minicontainer pull --platform=linux/arm64 python:3.12-alpine
          $ minicontainer build --no-cache --platform=linux/arm64 -t weather-arm:1 /root/demo-mc/app-box
          $ minicontainer run -d --name weather-box --image=weather-arm-1 --ram=96M --net=bridge python /app/weather.py
          $ minicontainer logs weather-box
SEE     : Hanoi weather JSON, ran_on.arch = aarch64'
[A4]='MACHINE : TV BOX
TASK    : build only the arm64 variant, then let export create the x86_64 one from the app delta
TYPE    : $ minicontainer export --arch=x86_64 weather-arm-1 -o /root/demo-mc/weather-multi.tar.gz
SEE     : one command: it downloads the x86_64 base, applies the app delta and writes one file
          holding aarch64.tar + x86_64.tar + multiarch.json'
[A5]='MACHINE : TV BOX -> Laptop (scp)
TASK    : send that single bundle back to the laptop
TYPE    : $ scp root@<IP_BOX>:/root/demo-mc/weather-multi.tar.gz results/
SEE     : sha256 identical to the one on the box'
[A6]='MACHINE : Laptop (inside the ubuntu:24.04 harness)
TASK    : import the bundle - the runtime PICKS the x86_64 variant for this machine
TYPE    : $ minicontainer import /demo/results/weather-multi.tar.gz
          $ minicontainer run -d --name weather-from-box --image=weather-arm-1 --ram=96M --net=bridge python /app/weather.py
          $ minicontainer logs weather-from-box
SEE     : "selected the x86_64 variant", native run, same temperature/humidity'
[B1]='MACHINE : Laptop
TASK    : confirm the x86_64 binary really is the one built from source
TYPE    : $ ./minicontainer-linux-x86_64 --version
SEE     : 2.2.0 (x86_64, glibc, static)'
[B2]='MACHINE : Laptop (inside the harness)
TASK    : check that this machine can run containers
TYPE    : $ minicontainer check
SEE     : 12 ok lines'
[B3]='MACHINE : Laptop
TASK    : build the GitHub app for x86 and try it, build the arm version, export one multi-arch
          bundle plus one x86-only bundle for the negative case
TYPE    : $ minicontainer pull --platform=linux/amd64 python:3.12-alpine
          $ minicontainer build --no-cache --platform=linux/amd64 -t repoinfo-x86:1 /demo/app-laptop
          $ minicontainer run -d --name repoinfo-local --image=repoinfo-x86-1 --ram=96M --net=bridge python /app/repoinfo.py
          $ minicontainer logs repoinfo-local
          $ minicontainer pull --platform=linux/arm64 python:3.12-alpine
          $ minicontainer build --no-cache --platform=linux/arm64 -t repoinfo-arm:1 /demo/app-laptop
          $ minicontainer export repoinfo-x86-1 -o /demo/results/repoinfo-x86-only.tar.gz
          $ minicontainer export --arch=aarch64 repoinfo-arm-1 repoinfo-x86-1 -o /demo/results/repoinfo-multi.tar.gz
SEE     : the x86_64 log; one multi-arch bundle and one x86_64-only bundle'
[B4]='MACHINE : Laptop -> TV BOX (scp)
TASK    : send one multi-arch bundle and the x86-only bundle (negative case)
TYPE    : $ scp repoinfo-multi.tar.gz repoinfo-x86-only.tar.gz root@<IP_BOX>:/root/demo-mc/
SEE     : matching sha256'
[B5]='MACHINE : TV BOX
TASK    : try the x86-only bundle (must fail), then import the multi-arch one - the runtime picks aarch64
TYPE    : $ minicontainer import /root/demo-mc/repoinfo-x86-only.tar.gz
          $ minicontainer run --image=repoinfo-x86-1 python /app/repoinfo.py      -> Exec format error
          $ minicontainer import /root/demo-mc/repoinfo-multi.tar.gz             -> selected the aarch64 variant
          $ minicontainer run -d --name repoinfo-box --image=repoinfo-arm-1 python /app/repoinfo.py
SEE     : FAILS on x86, then runs natively on aarch64, same repo/stars'
[Z]='TASK : wrap up - one log per step lives in results/'
)

step() {
    local id="$1" title="$2"; shift 2
    local log="$RESULTS/${id}-${title}.log"
    {
        echo "===== $id: $title ====="
        echo "time: $(date -Is)"
        if [ -n "${NOTE[$id]:-}" ]; then
            echo
            printf '%s\n' "${NOTE[$id]}"
        fi
        echo
    } | tee "$log"
    "$@" 2>&1 | tee -a "$log"
}

box() {
    sshpass -f "$SSHPASS_FILE" ssh "${SSH_OPTS[@]}" "root@${BOX}" "$@"
}
box_sh() {
    local script="${1//__MCBIN__/$MCBIN}"
    box "set -eu; $script"
}
from_box() {
    sshpass -f "$SSHPASS_FILE" scp "${SCIP_OPTS[@]}" "root@${BOX}:$1" "$2"
}
put_box() {
    sshpass -f "$SSHPASS_FILE" scp "${SCIP_OPTS[@]}" "$1" "root@${BOX}:$2"
}
laptop() {
    local script="${1//__MCBIN__//usr/local/bin/minicontainer}"
    docker run --rm --privileged -e MC_SETUP="$LAPTOP_SETUP" \
        -v "$DEMO_DIR":/demo -w /demo mc-demo-laptop \
        bash -c 'set -eu; eval "$MC_SETUP"; eval "$1"' _ "$script"
}

LAPTOP_SETUP='
mkdir -p /sys/fs/cgroup/mc-host
for p in $(cat /sys/fs/cgroup/cgroup.procs); do
  echo "$p" > /sys/fs/cgroup/mc-host/cgroup.procs 2>/dev/null || true
done
echo "+cpu +memory +pids +io" > /sys/fs/cgroup/cgroup.subtree_control 2>/dev/null || true
mkdir -p /var/lib/minicontainer/images /run/minicontainer /var/log/minicontainer
install -m755 /demo/minicontainer-linux-x86_64 /usr/local/bin/minicontainer
'

echo "############################################################"
echo "# MACHINES: TV BOX (aarch64) and Laptop (x86_64 harness)     #"
echo "############################################################"

step P1 "binary-from-source-or-release-x86_64" bash -c "
cd '$DEMO_DIR'
if [ -x '$LOCAL_X86' ]; then
  echo '--- using the binary built from source (demo-cross-ship/build-local.sh) ---'
  sha256sum '$LOCAL_X86'
else
  echo '--- no local binary, downloading the GitHub release ---'
  curl -fsSL -o minicontainer-linux-x86_64 '$RELEASE_URL/minicontainer-linux-x86_64'
  curl -fsSL -o SHA256SUMS.txt '$RELEASE_URL/SHA256SUMS.txt'
  grep ' minicontainer-linux-x86_64\$' SHA256SUMS.txt | sha256sum -c -
fi
chmod +x minicontainer-linux-x86_64
./minicontainer-linux-x86_64 --version
"

if ! docker image inspect mc-demo-laptop >/dev/null 2>&1; then
    docker build -q -t mc-demo-laptop -f "$DEMO_DIR/Dockerfile.laptop" "$DEMO_DIR" >/dev/null
fi

if [ "${SKIP_CLEANUP:-0}" != 1 ]; then
    step P2 "clean-box-junk" box_sh '
MC=__MCBIN__
[ -x "$MC" ] || MC=/bin/true
for id in $($MC ps 2>/dev/null | awk "\$2 == \"RUNNING\" || \$2 == \"STOPPED\" {print \$1}"); do $MC rm -f "$id" >/dev/null 2>&1 || true; done
rm -f /root/mc-test*.log /root/mc-test*.done /root/rb.log /root/box-*.sh /root/box-*.log \
      /root/extra.sh /root/extra.log /root/dod*.sh /root/dod*.log /root/ship-*.sh /root/ship-*.log \
      /root/box-all* /root/task-svc-*.tar.gz /root/task-svc-*.sha256 \
      /root/gate-box.sh /root/gate-box.log /root/gate-box.progress /root/recipe-gate.sh \
      /root/final-*.log /root/test-v15*.log /root/soak-v152.log /root/minicontainer \
      /root/SHA256SUMS.txt /root/minicontainer-linux-aarch64 /root/"&&"
rm -rf /root/tasksvc /root/recipes /root/tests /root/demo-mc
mkdir -p /root/demo-mc
for i in $($MC images 2>/dev/null | awk "NR>1{print \$1}"); do $MC rmi "$i" >/dev/null 2>&1 || true; done
echo "containers: $($MC ps 2>&1 | head -1)"
echo "images: $($MC images 2>/dev/null | grep -vc "IMAGE\|no images yet")"
'
fi

do_p3() {
    box 'mkdir -p /root/demo-mc'
    tar -czf "$DEMO_DIR/app-box.tar.gz" -C "$DEMO_DIR" app-box
    sha256sum "$DEMO_DIR/app-box.tar.gz"
    put_box "$DEMO_DIR/app-box.tar.gz" /root/demo-mc/
    box 'set -eu; cd /root/demo-mc; sha256sum app-box.tar.gz; rm -rf app-box; tar xzf app-box.tar.gz; ls -l app-box'
}
step P3 "copy-app-to-box" do_p3

###############################################################################
# DIRECTION A: TV BOX -> LAPTOP (a program that reads the weather from Open-Meteo)
###############################################################################

do_a1() {
    if [ -f "$LOCAL_ARM" ]; then
        echo "--- using the binary built from source ---"
        put_box "$LOCAL_ARM" /root/minicontainer-linux-aarch64
        box 'sha256sum /root/minicontainer-linux-aarch64'
    else
        echo "--- no local binary, downloading the GitHub release on the box ---"
        box_sh "
cd /root
curl -fsSL -o minicontainer-linux-aarch64 '$RELEASE_URL/minicontainer-linux-aarch64'
curl -fsSL -o SHA256SUMS.txt '$RELEASE_URL/SHA256SUMS.txt'
grep ' minicontainer-linux-aarch64\$' SHA256SUMS.txt | sha256sum -c -
sha256sum minicontainer-linux-aarch64
"
    fi
}
step A1 "box-binary-from-source-or-release" do_a1

step A2 "box-install-and-check" box_sh '
mkdir -p "$(dirname __MCBIN__)" && install -m755 /root/minicontainer-linux-aarch64 __MCBIN__
__MCBIN__ --version
__MCBIN__ check
'

step A3 "box-build-and-run-weather" box_sh '
set -eu
MC=__MCBIN__
$MC pull --platform=linux/arm64 python:3.12-alpine
$MC build --no-cache --platform=linux/arm64 -t weather-arm:1 /root/demo-mc/app-box
$MC run -d --name weather-box --image=weather-arm-1 --ram=96M --net=bridge python /app/weather.py
sleep 12
$MC logs weather-box
'

step A4 "box-export-normalized-x86" box_sh '
set -eu
MC=__MCBIN__
$MC export --arch=x86_64 weather-arm-1 -o /root/demo-mc/weather-multi.tar.gz
sha256sum /root/demo-mc/weather-multi.tar.gz
ls -lh /root/demo-mc/weather-multi.tar.gz
tar -tzf /root/demo-mc/weather-multi.tar.gz | grep -E "multiarch.json|aarch64.tar|x86_64.tar"
'

do_a5() {
    from_box /root/demo-mc/weather-multi.tar.gz "$RESULTS/weather-multi.tar.gz"
    sha256sum "$RESULTS/weather-multi.tar.gz"
    tar -tzf "$RESULTS/weather-multi.tar.gz"
}
step A5 "scp-bundle-box-to-laptop" do_a5

step A6 "laptop-import-and-confirm" laptop '
MC=__MCBIN__
echo "--- version ---"; $MC --version
echo "--- import the multi-arch bundle ---"; $MC import /demo/results/weather-multi.tar.gz | tee /dev/stderr | grep -q "selected the x86_64 variant"
echo "--- run ---"; $MC run -d --name weather-from-box --image=weather-arm-1 --ram=96M --net=bridge python /app/weather.py
sleep 12
echo "--- log ---"; OUT=$($MC logs weather-from-box); echo "$OUT"
echo "$OUT" | grep -q "\"program\": \"weather.py\""
echo "$OUT" | grep -q "\"arch\": \"x86_64\""
echo "=> CONFIRMED: runs on the laptop (x86_64), same weather.py program"
'

###############################################################################
# DIRECTION B: LAPTOP -> TV BOX (a program that reads repo info from the GitHub API)
###############################################################################

step B1 "laptop-binary-from-source-or-release" bash -c "
cd '$DEMO_DIR'
if [ -x '$LOCAL_X86' ]; then
  echo '--- using the binary built from source ---'
  sha256sum '$LOCAL_X86'
else
  curl -fsSL -o minicontainer-linux-x86_64 '$RELEASE_URL/minicontainer-linux-x86_64'
  curl -fsSL -o SHA256SUMS.txt '$RELEASE_URL/SHA256SUMS.txt'
  grep ' minicontainer-linux-x86_64\$' SHA256SUMS.txt | sha256sum -c -
fi
chmod +x minicontainer-linux-x86_64
./minicontainer-linux-x86_64 --version
"

step B2 "laptop-check" laptop '
__MCBIN__ check
'

step B3 "laptop-build-run-x86-and-export-arm" laptop '
set -eu
MC=__MCBIN__
echo "--- x86 base + build + try it on the laptop ---"
$MC pull --platform=linux/amd64 python:3.12-alpine
$MC build --no-cache --platform=linux/amd64 -t repoinfo-x86:1 /demo/app-laptop
$MC run -d --name repoinfo-local --image=repoinfo-x86-1 --ram=96M --net=bridge python /app/repoinfo.py
sleep 12
OUT=$($MC logs repoinfo-local); echo "$OUT"
echo "$OUT" | grep -q "\"program\": \"repoinfo.py\""
echo "--- arm64 base + build for the box + export ---"
$MC pull --platform=linux/arm64 python:3.12-alpine
$MC build --no-cache --platform=linux/arm64 -t repoinfo-arm:1 /demo/app-laptop
$MC export repoinfo-x86-1 -o /demo/results/repoinfo-x86-only.tar.gz
$MC export --arch=aarch64 repoinfo-arm-1 repoinfo-x86-1 -o /demo/results/repoinfo-multi.tar.gz
sha256sum /demo/results/repoinfo-x86-only.tar.gz /demo/results/repoinfo-multi.tar.gz
tar -tzf /demo/results/repoinfo-multi.tar.gz | grep -E "multiarch.json|aarch64.tar|x86_64.tar"
'

do_b4() {
    put_box "$RESULTS/repoinfo-x86-only.tar.gz" /root/demo-mc/
    put_box "$RESULTS/repoinfo-multi.tar.gz" /root/demo-mc/
    box 'sha256sum /root/demo-mc/repoinfo-x86-only.tar.gz /root/demo-mc/repoinfo-multi.tar.gz'
}
step B4 "scp-bundle-laptop-to-box" do_b4

step B5 "box-import-and-run" box_sh '
set -eu
MC=__MCBIN__
echo "--- negative case: an x86-only bundle on the ARM box ---"
$MC import /root/demo-mc/repoinfo-x86-only.tar.gz >/dev/null
set +e
WRONG=$($MC run --rm --image=repoinfo-x86-1 --ram=96M python /app/repoinfo.py 2>&1); RC=$?
set -e
echo "$WRONG"
[ $RC -ne 0 ] || { echo "unexpected: an x86 binary ran on ARM?"; exit 1; }
echo "=> FAILS AS EXPECTED: an x86-only bundle cannot run on the ARM box"
echo "--- multi-arch bundle: picks aarch64 by itself ---"
$MC import /root/demo-mc/repoinfo-multi.tar.gz | tee /dev/stderr | grep -q "selected the aarch64 variant"
$MC run -d --name repoinfo-box --image=repoinfo-arm-1 --ram=96M --net=bridge python /app/repoinfo.py
sleep 12
OUT=$($MC logs repoinfo-box); echo "$OUT"
echo "$OUT" | grep -q "\"program\": \"repoinfo.py\""
echo "$OUT" | grep -q "\"arch\": \"aarch64\""
echo "$OUT" | grep -q "\"kernel\": \"6.18.38-meson64\""
echo "=> CONFIRMED: runs on the TV Box (aarch64), same repoinfo.py program"
'

step Z "summary" bash -c '
echo "Both directions are done: Box -> Laptop and Laptop -> Box."
echo "One log per step lives in: '"$RESULTS"'"
ls -1 '"$RESULTS"'/*.log
'
