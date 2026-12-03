#!/usr/bin/env bash
# demo-ml.sh — train a decision tree on the laptop, run inference in
# minicontainer, then ship the same model to the TV Box and run it native there.
#
# Run: BOX=<IP_BOX> SSHPASS_FILE=<file> bash demo-ml/demo-ml.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
DEMO="$(dirname "$HERE")"
RES="$HERE/results-ml"
WORK="$HERE/work"
mkdir -p "$RES" "$WORK"

: "${BOX:?Cần đặt BOX=<IP_BOX>}"
: "${SSHPASS_FILE:?Cần đặt SSHPASS_FILE=<file>}"
LOCAL_ARM="$DEMO/minicontainer-linux-aarch64"
LOCAL_X86="$DEMO/minicontainer-linux-x86_64"
[ -x "$LOCAL_X86" ] && [ -x "$LOCAL_ARM" ] || {
    echo "Cần binary local: $LOCAL_X86 và $LOCAL_ARM" >&2
    exit 1
}
SO=(-q -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o ConnectTimeout=15)

declare -A NOTE=(
[P1]='MÁY : Laptop + TV BOX
VIỆC : Dùng binary 2.1.0 build từ source; dọn image/container demo cũ
GÕ : $ ./minicontainer-linux-x86_64 --version
       $ minicontainer rm -f ml-basic / rmi mltrain-1 mlapp-lap-1
THẤY : 2.1.0 (x86_64) + 2.1.0 (aarch64), state demo sạch'
[P2]='MÁY : Laptop (minicontainer)
VIỆC : Train DecisionTreeClassifier(max_depth=3) trên Iris trong container
GÕ : $ minicontainer build -t mltrain:1 train
       $ minicontainer run --rm --image=mltrain-1 python /app/train.py
THẤY : train_acc=0.980952, test_acc=0.977778; in ra MODEL_JSON + TEST_JSON'
[P3]='MÁY : Laptop (minicontainer)
VIỆC : Build image suy luận CHỈ có Python stdlib + model JSON, chạy và kiểm lệnh cơ bản
GÕ : $ minicontainer build -t mlapp-lap:1 work/ctx
       $ minicontainer run --rm --image=mlapp-lap-1 python /app/app.py
       $ minicontainer run -d --name ml-basic ...; ps; logs; stop; rm
THẤY : accuracy=0.977778, model_sha256 trùng; ps RUNNING/STOPPED, logs OK'
[P4]='MÁY : Laptop
VIỆC : Chỉ build bản x86_64, export tự tạo bản aarch64 từ delta app
GÕ : $ minicontainer export --arch=aarch64 mlapp-lap-1 -o results-ml/mlapp-multi.tar.gz
THẤY : 1 bundle gồm multiarch.json + aarch64.tar + x86_64.tar'
[P5]='MÁY : TV BOX (Amlogic S905W)
VIỆC : Import bundle — runtime tự chọn aarch64 — rồi chạy cùng app/model
GÕ : $ minicontainer import /root/demo-mc/ml/mlapp-multi.tar.gz
       $ minicontainer run --rm --image=mlapp-lap-1 python /app/app.py
THẤY : "chon bien the aarch64", accuracy/model_sha/predictions giống hệt laptop'
[Z]='VIỆC : Tổng kết — log trong results-ml/'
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
boxsh() { box "set -eu; $1"; }
put() { sshpass -f "$SSHPASS_FILE" scp "${SO[@]}" "$1" "root@${BOX}:$2"; }
lap() {
    local s="$1"
    docker run --rm --privileged -e MC_SETUP="$LAP_SETUP" \
        -v mc-demo-store:/var/tmp -v "$DEMO":/demo -w /demo mc-demo-laptop \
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

if ! docker image inspect mc-demo-laptop >/dev/null 2>&1; then
    docker build -q -t mc-demo-laptop -f "$DEMO/Dockerfile.laptop" "$DEMO" >/dev/null
fi

echo "############################################################"
echo "# ML decision tree: train trên laptop -> chạy trong container #"
echo "# rồi ship nguyên model + image sang TV Box chạy native       #"
echo "############################################################"

do_p1() {
    "$LOCAL_X86" --version
    "$LOCAL_ARM" --version
    rm -rf "$WORK"
    mkdir -p "$WORK/ctx"
    rm -f "$RES/mlapp-multi.tar.gz" "$RES/mlapp-multi.tar.gz.sha256"
    lap '
        MC=/usr/local/bin/minicontainer
        for c in ml-basic; do $MC rm -f "$c" >/dev/null 2>&1 || true; done
        $MC rmi mltrain-1 >/dev/null 2>&1 || true
        $MC rmi mlapp-lap-1 >/dev/null 2>&1 || true
        echo "laptop state: $($MC ps | wc -l) dòng ps"
    '
    if [ -f "$LOCAL_ARM" ]; then
        put "$LOCAL_ARM" /root/minicontainer-linux-aarch64
        boxsh 'install -m755 /root/minicontainer-linux-aarch64 /usr/local/bin/minicontainer; /usr/local/bin/minicontainer --version'
    fi
    boxsh '
        MC=/usr/local/bin/minicontainer
        $MC rm -f ml-box ml-basic >/dev/null 2>&1 || true
        $MC rmi mlapp-lap-1 >/dev/null 2>&1 || true
        mkdir -p /root/demo-mc/ml
        echo "box state: $($MC ps | wc -l) dòng ps"
    '
}
step P1 "prepare-binary-va-clean-state" do_p1

do_train() {
    lap '
        MC=/usr/local/bin/minicontainer
        $MC pull --platform=linux/amd64 python:3.12-slim 2>&1 | tail -1
        $MC build --no-cache --platform=linux/amd64 -t mltrain:1 /demo/demo-ml/train
        $MC run --rm --image=mltrain-1 --net=isolated python /app/train.py
    ' | tee "$WORK/train.log"
    grep '^MODEL_JSON=' "$WORK/train.log" | tail -1 | cut -d= -f2- > "$WORK/ctx/model.json"
    grep '^TEST_JSON=' "$WORK/train.log" | tail -1 | cut -d= -f2- > "$WORK/ctx/test.json"
    cp "$HERE/app/app.py" "$HERE/app/Dockerfile" "$WORK/ctx/"
    chmod 644 "$WORK/ctx"/*
    python3 -m json.tool "$WORK/ctx/model.json" >/dev/null
    python3 -m json.tool "$WORK/ctx/test.json" >/dev/null
    echo "artifact: model.json $(wc -c < "$WORK/ctx/model.json") B, test.json $(wc -c < "$WORK/ctx/test.json") B"
}
step P2 "train-decision-tree-trong-container" do_train

do_laptop() {
    lap '
        MC=/usr/local/bin/minicontainer
        $MC pull --platform=linux/amd64 python:3.12-alpine 2>&1 | tail -1
        $MC build --no-cache --platform=linux/amd64 -t mlapp-lap:1 /demo/demo-ml/work/ctx
        echo "--- inference x86_64 ---"
        $MC run --rm --image=mlapp-lap-1 --net=isolated python /app/app.py
        echo "--- lệnh cơ bản: run -d / ps / logs / stop / rm ---"
        $MC run -d --name ml-basic --image=mlapp-lap-1 --net=isolated --env MC_ML_HOLD=1 python -u /app/app.py >/dev/null
        sleep 3
        $MC ps | grep "ml-basic.*RUNNING"
        $MC logs ml-basic | grep -q "\"status\":\"OK\""
        echo "logs: status OK"
        $MC stop ml-basic >/dev/null
        $MC ps | grep "ml-basic.*STOPPED"
        $MC rm -f ml-basic >/dev/null
        ! $MC ps | grep -q ml-basic
        $MC images | grep "^mlapp-lap-1"
    ' | tee "$WORK/laptop.log"
    grep '^{' "$WORK/laptop.log" | tail -1 > "$WORK/laptop.json"
    python3 -m json.tool "$WORK/laptop.json" >/dev/null
}
step P3 "laptop-inference-va-lenh-co-ban" do_laptop

do_export() {
    lap '
        MC=/usr/local/bin/minicontainer
        $MC export --arch=aarch64 mlapp-lap-1 -o /demo/demo-ml/results-ml/mlapp-multi.tar.gz
    '
    sha256sum "$RES/mlapp-multi.tar.gz"
    tar -tzf "$RES/mlapp-multi.tar.gz" | grep -E "multiarch.json|aarch64.tar|x86_64.tar"
}
step P4 "laptop-export-multiarch" do_export

do_box() {
    put "$RES/mlapp-multi.tar.gz" /root/demo-mc/ml/mlapp-multi.tar.gz
    box '
        set -eu
        MC=/usr/local/bin/minicontainer
        sha256sum /root/demo-mc/ml/mlapp-multi.tar.gz
        $MC import /root/demo-mc/ml/mlapp-multi.tar.gz
        $MC run --rm --image=mlapp-lap-1 --net=isolated python /app/app.py
    ' | tee "$WORK/box.log"
    grep '^{' "$WORK/box.log" | tail -1 > "$WORK/box.json"
    python3 - "$WORK/laptop.json" "$WORK/box.json" <<'PY'
import json, sys
lap = json.load(open(sys.argv[1]))
box = json.load(open(sys.argv[2]))
keys = ("model_sha256", "predictions_sha256", "accuracy", "expected_accuracy", "n_test")
for key in keys:
    if lap[key] != box[key]:
        raise SystemExit("MISMATCH %s: laptop=%r box=%r" % (key, lap[key], box[key]))
if lap["arch"] != "x86_64" or box["arch"] != "aarch64":
    raise SystemExit("arch la: laptop=%s box=%s" % (lap["arch"], box["arch"]))
if lap.get("elf_e_machine") != 62 or box.get("elf_e_machine") != 183:
    raise SystemExit("ELF e_machine la: laptop=%r box=%r" %
                     (lap.get("elf_e_machine"), box.get("elf_e_machine")))
print("MATCH: model_sha=%s predictions=%s accuracy=%s n_test=%s" % (
    box["model_sha256"][:16], box["predictions_sha256"][:16],
    box["accuracy"], box["n_test"]))
PY
    grep -q "chon bien the aarch64" "$WORK/box.log"
}
step P5 "box-import-va-chay-cung-model" do_box

step Z "summary" bash -c '
echo "ML demo xong. Log + bundle: '"$RES"'"
echo "MODEL_JSON/TEST_JSON tạm: '"$WORK"'"
'
