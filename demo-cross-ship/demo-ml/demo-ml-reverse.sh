#!/usr/bin/env bash
# demo-ml-reverse.sh — train a decision tree on the TV Box, run inference
# there, export the bundle to x86_64, and run the same model natively on the laptop.
#
# Run: BOX=<IP_BOX> SSHPASS_FILE=<file> bash demo-ml/demo-ml-reverse.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
DEMO="$(dirname "$HERE")"
RES="$HERE/results-ml"
WORK="$HERE/work-reverse"
SEED="${MC_ML_REVERSE_SEED:-2026}"
DEPTH="${MC_ML_REVERSE_DEPTH:-4}"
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
[R1]='MÁY : Laptop + TV BOX
VIỆC : Dùng binary 2.1.0; đóng gói train context; dọn state demo cũ
GÕ : $ ./minicontainer-linux-x86_64 --version
       $ scp train.tar.gz root@<IP_BOX>:/root/
       $ minicontainer rm -f mlrev-* / rmi mlrev-app-1
THẤY : 2.1.0 (x86_64) + 2.1.0 (aarch64); box còn đủ RAM/disk để train'
[R2]='MÁY : TV BOX (Amlogic S905W, aarch64)
VIỆC : Train DecisionTreeClassifier trên Iris NGAY TRONG container trên box
GÕ : $ minicontainer build --platform=linux/arm64 -t mlrev-train:1 train
       $ minicontainer run --rm --image=mlrev-train-1 --net=isolated \
           --env MC_ML_SEED=2026 --env MC_ML_MAX_DEPTH=4 python /app/train.py
THẤY : wheel scikit-learn/numpy/scipy aarch64; in MODEL_JSON + TEST_JSON + TRAIN_SUMMARY'
[R3]='MÁY : TV BOX (Amlogic S905W, aarch64)
VIỆC : Build image suy luận CHỈ có Python stdlib + model vừa train; chạy native rồi export
GÕ : $ minicontainer build --platform=linux/arm64 -t mlrev-app:1 ctx
       $ minicontainer run --rm --image=mlrev-app-1 python /app/app.py
       $ minicontainer export --arch=x86_64 mlrev-app-1 -o mlrev-multi.tar.gz
THẤY : e_machine=183, accuracy/model_sha; bundle có x86_64.tar + aarch64.tar + multiarch.json'
[R4]='MÁY : Laptop (x86_64)
VIỆC : Import bundle do box export — tự chọn x86_64 — chạy native và kiểm lệnh cơ bản
GÕ : $ minicontainer import mlrev-multi.tar.gz
       $ minicontainer run --rm --image=mlrev-app-1 python /app/app.py
       $ minicontainer run -d ...; ps; logs; stop; rm
THẤY : "chon bien the x86_64", e_machine=62, model/predictions/accuracy giống hệt box'
[Z]='VIỆC : Tổng kết — log trong results-ml/ (tiền tố R*)'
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
from_box() { sshpass -f "$SSHPASS_FILE" scp "${SO[@]}" "root@${BOX}:$1" "$2"; }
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
echo "# ML decision tree: train trên TV Box -> export x86_64       #"
echo "# -> import và chạy native trên laptop                       #"
echo "############################################################"

do_r1() {
    "$LOCAL_X86" --version
    "$LOCAL_ARM" --version
    rm -rf "$WORK"
    mkdir -p "$WORK/train" "$WORK/ctx"
    cp "$HERE/train/Dockerfile" "$HERE/train/train.py" "$WORK/train/"
    chmod 644 "$WORK/train"/*
    chmod 755 "$WORK/train"
    tar czf "$WORK/train-context.tar.gz" -C "$WORK/train" .
    rm -f "$RES/mlrev-multi.tar.gz" "$RES/mlrev-multi.tar.gz.sha256"
    lap '
        MC=/usr/local/bin/minicontainer
        $MC rm -f mlrev-basic >/dev/null 2>&1 || true
        $MC rmi mlrev-app-1 >/dev/null 2>&1 || true
        echo "laptop state: $($MC ps | wc -l) dòng ps"
    '
    put "$LOCAL_ARM" /root/minicontainer-linux-aarch64
    boxsh '
        install -m755 /root/minicontainer-linux-aarch64 /usr/local/bin/minicontainer
        /usr/local/bin/minicontainer --version
        free -m | awk "NR==1 || NR==2"
        df -h / | tail -1
    '
    box "set -eu
        MC=/usr/local/bin/minicontainer
        \$MC rm -f mlrev-train mlrev-app mlrev-basic >/dev/null 2>&1 || true
        \$MC rmi mlrev-train-1 >/dev/null 2>&1 || true
        \$MC rmi mlrev-app-1 >/dev/null 2>&1 || true
        rm -rf /root/demo-mc/mlrev
        mkdir -p /root/demo-mc/mlrev/train /root/demo-mc/mlrev/ctx
        echo \"box state: \$(\$MC ps | wc -l) dòng ps\"
    "
    put "$WORK/train-context.tar.gz" /root/demo-mc/mlrev/train-context.tar.gz
    boxsh 'tar xzf /root/demo-mc/mlrev/train-context.tar.gz -C /root/demo-mc/mlrev/train && chmod -R a+rX /root/demo-mc/mlrev/train && ls -l /root/demo-mc/mlrev/train'
}
step R1 "prepare-va-dong-goi-train-context" do_r1

do_r2() {
    box "set -eu
        MC=/usr/local/bin/minicontainer
        \$MC pull --platform=linux/arm64 python:3.12-slim 2>&1 | tail -1
        \$MC build --no-cache --platform=linux/arm64 -t mlrev-train:1 /root/demo-mc/mlrev/train
        \$MC run --rm --image=mlrev-train-1 --net=isolated \
            --env MC_ML_SEED='$SEED' --env MC_ML_MAX_DEPTH='$DEPTH' python /app/train.py
    " | tee "$WORK/box-train.log"
    grep '^MODEL_JSON=' "$WORK/box-train.log" | tail -1 | cut -d= -f2- > "$WORK/ctx/model.json"
    grep '^TEST_JSON=' "$WORK/box-train.log" | tail -1 | cut -d= -f2- > "$WORK/ctx/test.json"
    cp "$HERE/app/app.py" "$HERE/app/Dockerfile" "$WORK/ctx/"
    chmod 644 "$WORK/ctx"/*
    chmod 755 "$WORK/ctx"
    python3 -m json.tool "$WORK/ctx/model.json" >/dev/null
    python3 -m json.tool "$WORK/ctx/test.json" >/dev/null
    grep '^TRAIN_SUMMARY=' "$WORK/box-train.log" | tail -1
    echo "artifact: model.json $(wc -c < "$WORK/ctx/model.json") B, test.json $(wc -c < "$WORK/ctx/test.json") B"
    tar czf "$WORK/ctx.tar.gz" -C "$WORK/ctx" .
}
step R2 "box-train-decision-tree" do_r2

do_r3() {
    put "$WORK/ctx.tar.gz" /root/demo-mc/mlrev/ctx.tar.gz
    box "set -eu
        MC=/usr/local/bin/minicontainer
        rm -rf /root/demo-mc/mlrev/ctx/*
        tar xzf /root/demo-mc/mlrev/ctx.tar.gz -C /root/demo-mc/mlrev/ctx
        chmod -R a+rX /root/demo-mc/mlrev/ctx
        \$MC pull --platform=linux/arm64 python:3.12-alpine 2>&1 | tail -1
        \$MC build --no-cache --platform=linux/arm64 -t mlrev-app:1 /root/demo-mc/mlrev/ctx
        echo '--- box inference ---'
        \$MC run --rm --image=mlrev-app-1 --net=isolated python /app/app.py
        echo '--- export bundle x86_64 ---'
        \$MC export --arch=x86_64 mlrev-app-1 -o /root/demo-mc/mlrev/mlrev-multi.tar.gz
        sha256sum /root/demo-mc/mlrev/mlrev-multi.tar.gz
        tar -tzf /root/demo-mc/mlrev/mlrev-multi.tar.gz | grep -E 'multiarch.json|aarch64.tar|x86_64.tar'
    " | tee "$WORK/box-app.log"
    grep '^{' "$WORK/box-app.log" | tail -1 > "$WORK/box.json"
    python3 -m json.tool "$WORK/box.json" >/dev/null
    from_box /root/demo-mc/mlrev/mlrev-multi.tar.gz "$RES/mlrev-multi.tar.gz"
    (cd "$RES" && sha256sum mlrev-multi.tar.gz > mlrev-multi.tar.gz.sha256)
    sha256sum "$RES/mlrev-multi.tar.gz"
}
step R3 "box-inference-va-export-x86_64" do_r3

do_r4() {
    lap '
        MC=/usr/local/bin/minicontainer
        $MC import /demo/demo-ml/results-ml/mlrev-multi.tar.gz
        echo "--- laptop inference ---"
        $MC run --rm --image=mlrev-app-1 --net=isolated python /app/app.py
        echo "--- lệnh cơ bản: run -d / ps / logs / stop / rm ---"
        $MC run -d --name mlrev-basic --image=mlrev-app-1 --net=isolated --env MC_ML_HOLD=1 python -u /app/app.py >/dev/null
        sleep 3
        $MC ps | grep "mlrev-basic.*RUNNING"
        $MC logs mlrev-basic | grep -q status
        echo "logs: status OK"
        $MC stop mlrev-basic >/dev/null
        $MC ps | grep "mlrev-basic.*STOPPED"
        $MC rm -f mlrev-basic >/dev/null
        ! $MC ps | grep -q mlrev-basic
        $MC images | grep "^mlrev-app-1"
    ' | tee "$WORK/laptop.log"
    grep '^{' "$WORK/laptop.log" | tail -1 > "$WORK/laptop.json"
    python3 - "$WORK/box.json" "$WORK/laptop.json" <<'PY'
import json, sys
box = json.load(open(sys.argv[1]))
lap = json.load(open(sys.argv[2]))
keys = ("model_sha256", "predictions_sha256", "accuracy", "expected_accuracy", "n_test")
for key in keys:
    if box[key] != lap[key]:
        raise SystemExit("MISMATCH %s: box=%r laptop=%r" % (key, box[key], lap[key]))
if box["arch"] != "aarch64" or lap["arch"] != "x86_64":
    raise SystemExit("arch la: box=%s laptop=%s" % (box["arch"], lap["arch"]))
if box.get("elf_e_machine") != 183 or lap.get("elf_e_machine") != 62:
    raise SystemExit("ELF e_machine la: box=%r laptop=%r" %
                     (box.get("elf_e_machine"), lap.get("elf_e_machine")))
print("MATCH: box aarch64 -> laptop x86_64 | model_sha=%s predictions=%s accuracy=%s n_test=%s" % (
    box["model_sha256"][:16], box["predictions_sha256"][:16],
    box["accuracy"], box["n_test"]))
PY
    grep -q 'chon bien the x86_64' "$WORK/laptop.log"
}
step R4 "laptop-import-va-chay-native" do_r4

do_z() {
    python3 - "$WORK/box.json" "$RES" "$WORK" <<'PY'
import json, sys
box = json.load(open(sys.argv[1]))
print("Reverse ML demo xong. Log + bundle:", sys.argv[2])
print("model_sha256:", box["model_sha256"])
print("accuracy:", box["accuracy"], "| n_test:", box["n_test"])
print("train context tam:", sys.argv[3])
PY
}
step Z "summary" do_z
