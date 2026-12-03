#!/usr/bin/env bash
# demo-v3.sh — cùng 1 Dockerfile, build image OCI native trên box và laptop,
# export 1 bundle đa arch, import tự chọn biến thể, rồi kiểm HAL 6 ca.
# Cách chạy: ./build-local.sh (1 lần) rồi BOX=<IP_BOX> SSHPASS_FILE=<file> bash demo-v3.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
DEMO="$(dirname "$HERE")"
RES="$HERE/results-v3"
mkdir -p "$RES"

: "${BOX:?Cần đặt BOX=<IP_BOX>}"
: "${SSHPASS_FILE:?Cần đặt SSHPASS_FILE=<file>}"
RELEASE_URL="https://github.com/NAMKHANH145/TV-Box-Container/releases/download/v2.1.0"
LOCAL_ARM="$DEMO/minicontainer-linux-aarch64"
LOCAL_X86="$DEMO/minicontainer-linux-x86_64"
SO=(-q -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o ConnectTimeout=15)
MOUNTS=(--mount bind:/dev:/hostdev:ro,rbind --mount bind:/sys:/hostsys:ro,rbind)

# Mô tả từng bước: máy nào, làm gì, gõ lệnh gì, thấy gì.
declare -A NOTE=(
[P1]='MÁY : Laptop
VIỆC : Dùng binary build từ source
GÕ : $ ./minicontainer-linux-x86_64 --version
THẤY : 2.1.0'
[P2]='MÁY : Laptop -> TV BOX
VIỆC : Cài binary + gửi build context app/ (Dockerfile + hwprobe.py)
GÕ : $ tar czf app.tar.gz -C demo-v3 app && scp ... && tar xzf ...
THẤY : box có /root/demo-mc/v3/app/Dockerfile + hwprobe.py'
[A1]='MÁY : TV BOX (Amlogic S905W)
VIỆC : Build image OCI arm64 từ CÙNG Dockerfile, chạy tự detect
GÕ : $ minicontainer pull --platform=linux/arm64 python:3.12-alpine
 $ minicontainer build --platform=linux/arm64 -t hwprobe-box:1 app
 $ minicontainer run --rm --image=hwprobe-box-1 ... python /hwprobe.py
THẤY : backend=amlogic, selected_by=auto:ttyAML, status=OK'
[A2]='MÁY : TV BOX
VIỆC : Ép HW_BACKEND=pc_x86 dù board là Amlogic → phản diện
GÕ : $ minicontainer run ... --env HW_BACKEND=pc_x86 python /hwprobe.py
THẤY : UART=0 · missing=[uart] · status=WRONG_BACKEND'
[A3]='MÁY : TV BOX
VIỆC : Ép HW_BACKEND=amlogic đúng board → phải OK
GÕ : $ minicontainer run ... --env HW_BACKEND=amlogic python /hwprobe.py
THẤY : backend=amlogic · selected_by=forced · status=OK'
[A4]='MÁY : TV BOX
VIỆC : Chỉ build bản arm64, export tự tạo bản x86_64 rồi gộp 1 bundle
GÕ : $ minicontainer export --arch=x86_64 hwprobe-box-1 -o hwprobe-multi.tar.gz
THẤY : 1 file chứa aarch64.tar + x86_64.tar + multiarch.json'
[B1]='MÁY : Laptop (x86_64)
VIỆC : Build image OCI x86_64 từ CÙNG Dockerfile, chạy tự detect
GÕ : $ minicontainer pull --platform=linux/amd64 python:3.12-alpine
 $ minicontainer build --platform=linux/amd64 -t hwprobe-lap:1 app
 $ minicontainer run --rm --image=hwprobe-lap-1 ... python /hwprobe.py
THẤY : backend=pc_x86, selected_by=auto:ttyS, status=OK'
[B2]='MÁY : Laptop
VIỆC : Ép HW_BACKEND=amlogic trên laptop → phản diện
GÕ : $ minicontainer run ... --env HW_BACKEND=amlogic python /hwprobe.py
THẤY : UART=0 · missing=[uart] · status=WRONG_BACKEND'
[B3]='MÁY : Laptop
VIỆC : Ép HW_BACKEND=pc_x86 đúng máy → phải OK
GÕ : $ minicontainer run ... --env HW_BACKEND=pc_x86 python /hwprobe.py
THẤY : backend=pc_x86 · selected_by=forced · status=OK'
[B4]='MÁY : TV BOX -> Laptop (scp)
VIỆC : Chỉ gửi 1 bundle duy nhất sang laptop
GÕ : $ scp root@<IP_BOX>:/root/demo-mc/hwprobe-multi.tar.gz results-v3/
THẤY : sha256 trùng khớp với bên box'
[B5]='MÁY : Laptop (trong harness ubuntu:24.04)
VIỆC : Import bundle — runtime TỰ CHỌN đúng biến thể x86_64
GÕ : $ minicontainer import hwprobe-multi.tar.gz
 $ minicontainer run --rm --image=hwprobe-box-1 ... python /hwprobe.py
THẤY : "chon bien the x86_64", chạy native, backend=pc_x86/OK'
[Z]='VIỆC : Tổng kết 6 ca HAL + 1 bundle — log trong results-v3/'
)

step() {
 local id="$1" title="$2"; shift 2
 local log="$RES/${id}-${title}.log"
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
box() { sshpass -f "$SSHPASS_FILE" ssh "${SO[@]}" "root@${BOX}" "$@"; }
boxsh(){ box "set -eu; $1"; }
put() { sshpass -f "$SSHPASS_FILE" scp "${SO[@]}" "$1" "root@${BOX}:$2"; }
from_box() { sshpass -f "$SSHPASS_FILE" scp "${SO[@]}" "root@${BOX}:$1" "$2"; }
lap() {
 local s="$1"
 docker run --rm --privileged -e MC_SETUP="$LAP_SETUP" \
 -v mc-demo-store:/var/tmp \
 -v "$DEMO":/demo -w /demo mc-demo-laptop \
 bash -c 'set -eu; eval "$MC_SETUP"; eval "$1"' _ "$s"
}
LAP_SETUP='
mkdir -p /sys/fs/cgroup/mc-host
for p in $(cat /sys/fs/cgroup/cgroup.procs); do echo "$p" > /sys/fs/cgroup/mc-host/cgroup.procs 2>/dev/null || true; done
echo "+cpu +memory +pids +io" > /sys/fs/cgroup/cgroup.subtree_control 2>/dev/null || true
mkdir -p /var/tmp/minicontainer/images /run/minicontainer /var/log/minicontainer
export MC_IMG_BASE=/var/tmp/minicontainer
install -m755 /demo/minicontainer-linux-x86_64 /usr/local/bin/minicontainer
'

echo "############################################################"
echo "# MÁY: TV BOX (image OCI) + Laptop (image OCI) #"
echo "# ship 1 image đa arch chạy native + HAL dịch phần cứng #"
echo "# 6 ca: auto/ép-sai/ép-đúng trên mỗi máy #"
echo "############################################################"

step P1 "prepare" bash -c '
set -eu
cd "'$DEMO'"
if [ -x minicontainer-linux-x86_64 ]; then
 echo "--- binary build từ source (build-local.sh) ---"
 sha256sum minicontainer-linux-x86_64
else
 echo "--- không có binary local, tải release GitHub ---"
 curl -fsSL -o minicontainer-linux-x86_64 "'$RELEASE_URL'/minicontainer-linux-x86_64"
 curl -fsSL -o SHA256SUMS.txt "'$RELEASE_URL'/SHA256SUMS.txt"
 grep " minicontainer-linux-x86_64$" SHA256SUMS.txt | sha256sum -c -
fi
chmod +x minicontainer-linux-x86_64
./minicontainer-linux-x86_64 --version
'

do_p2() {
 box 'mkdir -p /root/demo-mc/v3'
 if [ -f "$LOCAL_ARM" ]; then
 put "$LOCAL_ARM" /root/minicontainer-linux-aarch64
 boxsh 'install -m755 /root/minicontainer-linux-aarch64 /usr/local/bin/minicontainer; /usr/local/bin/minicontainer --version'
 fi
 tar -czf "$HERE/app.tar.gz" -C "$HERE" app
 sha256sum "$HERE/app.tar.gz"
 put "$HERE/app.tar.gz" /root/demo-mc/v3/
 boxsh 'cd /root/demo-mc/v3; sha256sum app.tar.gz; rm -rf app; tar xzf app.tar.gz; ls -l app; cat app/Dockerfile'
}
step P2 "deploy-binary-va-build-context" do_p2

if ! docker image inspect mc-demo-laptop >/dev/null 2>&1; then
 docker build -q -t mc-demo-laptop -f "$DEMO/Dockerfile.laptop" "$DEMO" >/dev/null
fi

###############################################################################
# A: BOX — image OCI arm64, HAL tự chọn backend amlogic
###############################################################################

step A1 "box-build-and-auto-backend" boxsh '
MC=/usr/local/bin/minicontainer
$MC pull --platform=linux/arm64 python:3.12-alpine
$MC build --no-cache --platform=linux/arm64 -t hwprobe-box:1 /root/demo-mc/v3/app
OUT=$($MC run --rm --image=hwprobe-box-1 \
 --mount bind:/dev:/hostdev:ro,rbind --mount bind:/sys:/hostsys:ro,rbind \
 python /hwprobe.py)
echo "$OUT"
echo "$OUT" | grep -q "\"status\": \"OK\""
echo "$OUT" | grep -q "\"backend\": \"amlogic\""
echo "$OUT" | grep -q "\"selected_by\": \"auto:ttyAML\""
echo "=> XÁC NHẬN: box image OCI tự chọn amlogic, status OK"
'

step A2 "box-FORCED-wrong-backend" boxsh '
MC=/usr/local/bin/minicontainer
OUT=$($MC run --rm --image=hwprobe-box-1 \
 --mount bind:/dev:/hostdev:ro,rbind --mount bind:/sys:/hostsys:ro,rbind \
 --env HW_BACKEND=pc_x86 \
 python /hwprobe.py)
echo "$OUT"
echo "$OUT" | grep -q "WRONG_BACKEND"
echo "$OUT" | grep -q "\"uart\": {\"count\": 0"
echo "=> XÁC NHẬN: ép pc_x86 trên board Amlogic → mất UART"
'

step A3 "box-FORCED-correct-backend" boxsh '
MC=/usr/local/bin/minicontainer
OUT=$($MC run --rm --image=hwprobe-box-1 \
 --mount bind:/dev:/hostdev:ro,rbind --mount bind:/sys:/hostsys:ro,rbind \
 --env HW_BACKEND=amlogic \
 python /hwprobe.py)
echo "$OUT"
echo "$OUT" | grep -q "\"status\": \"OK\""
echo "$OUT" | grep -q "\"selected_by\": \"forced\""
echo "$OUT" | grep -q "\"backend\": \"amlogic\""
echo "=> XÁC NHẬN: ép đúng amlogic → OK, selected_by=forced"
'

step A4 "box-export-normalized-x86" boxsh '
MC=/usr/local/bin/minicontainer
$MC export --arch=x86_64 hwprobe-box-1 -o /root/demo-mc/hwprobe-multi.tar.gz
sha256sum /root/demo-mc/hwprobe-multi.tar.gz
ls -lh /root/demo-mc/hwprobe-multi.tar.gz
tar -tzf /root/demo-mc/hwprobe-multi.tar.gz | grep -E "multiarch.json|aarch64.tar|x86_64.tar"
'

###############################################################################
# B: LAPTOP — image OCI x86_64, cùng Dockerfile, cùng HAL
###############################################################################

step B1 "laptop-build-and-auto-backend" lap '
set -eu
MC=/usr/local/bin/minicontainer
rm -rf /var/tmp/minicontainer /run/minicontainer /var/log/minicontainer
mkdir -p /var/tmp/minicontainer/images /run/minicontainer /var/log/minicontainer
$MC pull --platform=linux/amd64 python:3.12-alpine 2>&1 | tail -1
$MC build --no-cache --platform=linux/amd64 -t hwprobe-lap:1 /demo/demo-v3/app
OUT=$($MC run --rm --image=hwprobe-lap-1 \
 --mount bind:/dev:/hostdev:ro,rbind --mount bind:/sys:/hostsys:ro,rbind \
 python /hwprobe.py)
echo "$OUT"
echo "$OUT" | grep -q "\"status\": \"OK\""
echo "$OUT" | grep -q "\"backend\": \"pc_x86\""
echo "$OUT" | grep -q "\"selected_by\": \"auto:ttyS\""
echo "=> XÁC NHẬN: laptop image OCI tự chọn pc_x86, status OK"
'

step B2 "laptop-FORCED-wrong-backend" lap '
set -eu
MC=/usr/local/bin/minicontainer
OUT=$($MC run --rm --image=hwprobe-lap-1 \
 --mount bind:/dev:/hostdev:ro,rbind --mount bind:/sys:/hostsys:ro,rbind \
 --env HW_BACKEND=amlogic \
 python /hwprobe.py)
echo "$OUT"
echo "$OUT" | grep -q "WRONG_BACKEND"
echo "$OUT" | grep -q "\"uart\": {\"count\": 0"
echo "=> XÁC NHẬN: ép amlogic trên laptop → mất UART"
'

step B3 "laptop-FORCED-correct-backend" lap '
set -eu
MC=/usr/local/bin/minicontainer
OUT=$($MC run --rm --image=hwprobe-lap-1 \
 --mount bind:/dev:/hostdev:ro,rbind --mount bind:/sys:/hostsys:ro,rbind \
 --env HW_BACKEND=pc_x86 \
 python /hwprobe.py)
echo "$OUT"
echo "$OUT" | grep -q "\"status\": \"OK\""
echo "$OUT" | grep -q "\"selected_by\": \"forced\""
echo "$OUT" | grep -q "\"backend\": \"pc_x86\""
echo "=> XÁC NHẬN: ép đúng pc_x86 → OK, selected_by=forced"
'

step B4 "scp-bundle-box-to-laptop" from_box /root/demo-mc/hwprobe-multi.tar.gz "$RES/hwprobe-multi.tar.gz"

step B5 "laptop-import-and-run" lap '
set -eu
MC=/usr/local/bin/minicontainer
$MC import /demo/demo-v3/results-v3/hwprobe-multi.tar.gz | tee /tmp/imp.log
grep -q "chon bien the x86_64" /tmp/imp.log
OUT=$($MC run --rm --image=hwprobe-box-1 \
 --mount bind:/dev:/hostdev:ro,rbind --mount bind:/sys:/hostsys:ro,rbind \
 python /hwprobe.py)
echo "$OUT"
echo "$OUT" | grep -q "\"status\": \"OK\""
echo "$OUT" | grep -q "\"backend\": \"pc_x86\""
echo "=> XÁC NHẬN: bundle từ box chạy native x86_64 trên laptop"
'

step Z "summary" bash -c '
echo "=> BOX auto amlogic/OK | ép pc_x86 WRONG_BACKEND | ép amlogic OK/forced"
echo "=> LAPTOP auto pc_x86/OK | ép amlogic WRONG_BACKEND | ép pc_x86 OK/forced"
echo "=> 1 bundle box->laptop: import chọn x86_64, chạy native"
echo "Log: "'$RES'
'
