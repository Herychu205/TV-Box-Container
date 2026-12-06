#!/bin/sh
# test-compat.sh — focused tests for the Docker-like --device/file-bind layer.
# Run directly on the box as root (namespaces + mounts need real root):
#   MC=/usr/local/bin/minicontainer ROOTFS=/opt/rootfs IMAGE=alpine-3.19 \
#       sh build/test-compat.sh
# It does NOT invoke Docker and never runs minicontainer inside Docker.
set -u

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
MC=${MC:-$SCRIPT_DIR/minicontainer}
ROOTFS=${ROOTFS:-/opt/rootfs}
IMAGE=${IMAGE:-alpine-3.19}
IR_ROOTFS=${IR_ROOTFS:-}

pass=0
fail=0
skip=0
ok()   { pass=$((pass + 1)); printf "PASS %s\n" "$1"; }
bad()  { fail=$((fail + 1)); printf "FAIL %s\n" "$1"; [ $# -gt 1 ] && printf "  %s\n" "$2"; }
note() { skip=$((skip + 1)); printf "SKIP %s\n" "$1"; }

if [ "$(id -u)" != 0 ]; then
    echo "SKIP: must run as root (user namespaces/mounts)"
    exit 77
fi
if [ ! -x "$MC" ]; then
    echo "FAIL: minicontainer binary not executable: $MC"
    exit 1
fi
if [ ! -x "$ROOTFS/bin/sh" ]; then
    echo "FAIL: rootfs has no /bin/sh: $ROOTFS"
    exit 1
fi

tmpdir=$(mktemp -d /tmp/mc-compat.XXXXXX) || exit 1
det_name="mc-compat-dev-$$"
cleanup() {
    "$MC" rm -f "$det_name" >/dev/null 2>&1 || true
    rm -rf "/run/minicontainer/$det_name"
    rm -rf "$tmpdir"
    if [ -n "$ROOTFS" ]; then
        rm -f "$ROOTFS/tmp/mc-compat-file" "$ROOTFS/tmp/mc-compat-replay" "$ROOTFS/dev/mc-null" \
              "$ROOTFS/dev/mc-zero"
        rm -rf "$ROOTFS/tmp/mc-compat-dir" "$ROOTFS/mnt/mc-share"
    fi
}
trap cleanup EXIT HUP INT TERM

printf "== file bind ==\n"
printf "compat-file-42\n" >"$tmpdir/file"
chmod 755 "$tmpdir"
out=$("$MC" run --rootfs "$ROOTFS" -v "$tmpdir/file:/tmp/mc-compat-file:ro" \
    /bin/sh -c 'cat /tmp/mc-compat-file' 2>&1)
rc=$?
if [ $rc -eq 0 ] && [ "$out" = "compat-file-42" ]; then
    ok "regular file -v HOST:CTR is bind-mounted onto a file target"
else
    bad "regular file -v HOST:CTR" "rc=$rc out=$out"
fi

out=$("$MC" run --rootfs "$ROOTFS" -v "$tmpdir/file:/tmp/mc-compat-file:ro" \
    /bin/sh -c 'if echo x >/tmp/mc-compat-file 2>/dev/null; then echo writable; else echo ro-ok; fi' 2>/dev/null)
rc=$?
if [ $rc -eq 0 ] && [ "$out" = "ro-ok" ]; then
    ok "file -v ...:ro is enforced (mount_setattr fallback in userns)"
else
    bad "file -v ...:ro enforcement" "rc=$rc out=$out"
fi

printf "== device bind ==\n"
out=$("$MC" run --rootfs "$ROOTFS" --device=/dev/null:/dev/mc-null \
    /bin/sh -c 'test -c /dev/mc-null && test -r /dev/mc-null && test -w /dev/mc-null && echo null-ok' 2>&1)
rc=$?
if [ $rc -eq 0 ] && [ "$out" = "null-ok" ]; then
    ok "--device /dev/null is a char node and is r/w in the container"
else
    bad "--device /dev/null" "rc=$rc out=$out"
fi

printf "== detached device replay ==\n"
out=""
rm -f "$ROOTFS/tmp/mc-compat-replay"
"$MC" run -d --name "$det_name" --rootfs "$ROOTFS" --device=/dev/null:/dev/mc-null \
    /bin/sh -c 'test -c /dev/mc-null && echo replay-ok >/tmp/mc-compat-replay' \
    >/tmp/mc-compat-detach.log 2>&1
rc=$?
i=0
while [ $i -lt 30 ]; do
    pid=$(cat "/run/minicontainer/$det_name/pid" 2>/dev/null || true)
    [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null || break
    i=$((i + 1)); sleep 0.1
done
if [ $rc -eq 0 ]; then
    out=$("$MC" start "$det_name" 2>&1)
    rc=$?
    i=0
    while [ $i -lt 30 ] && [ ! -e "$ROOTFS/tmp/mc-compat-replay" ]; do
        i=$((i + 1)); sleep 0.1
    done
fi
if [ $rc -eq 0 ] && [ "$(cat "$ROOTFS/tmp/mc-compat-replay" 2>/dev/null)" = "replay-ok" ]; then
    ok "detached --device config replays through start (fresh userns/mount)"
else
    bad "detached --device replay" "rc=$rc out=$out"
fi
rm -f "$ROOTFS/tmp/mc-compat-replay"
"$MC" rm -f "$det_name" >/dev/null 2>&1 || true
rm -rf "/run/minicontainer/$det_name"

if [ -c /dev/input/event0 ]; then
    out=$("$MC" run --rootfs "$ROOTFS" --device=/dev/input/event0:/dev/input/event0 \
        /bin/sh -c 'test -c /dev/input/event0 && test -r /dev/input/event0 && test -w /dev/input/event0 && exec 3</dev/input/event0 && echo event-ok' 2>&1)
    rc=$?
    if [ $rc -eq 0 ] && [ "$out" = "event-ok" ]; then
        ok "--device event0 gets the host input gid (0660 root:input works)"
    else
        bad "--device event0" "rc=$rc out=$out"
    fi
else
    note "--device event0 (no /dev/input/event0 on this host)"
fi

printf "== one gid limit ==\n"
g1=$(stat -c %g /dev/null 2>/dev/null || echo "")
g2=$(stat -c %g /dev/input/event0 2>/dev/null || echo "")
if [ -n "$g1" ] && [ -n "$g2" ] && [ "$g1" != "$g2" ]; then
    out=$("$MC" run --rootfs "$ROOTFS" --device=/dev/null --device=/dev/input/event0 \
        /bin/true 2>&1)
    rc=$?
    if [ $rc -ne 0 ] && printf "%s\n" "$out" | grep -q "share one host gid"; then
        ok "different device gids fail loudly instead of silently mis-mapping"
    else
        bad "different device gids" "rc=$rc out=$out"
    fi
else
    note "different device gids (host gids equal or device missing)"
fi

printf "== read-only directory bind ==\n"
mkdir -p "$tmpdir/dir"
printf "keep\n" >"$tmpdir/dir/host-file"
out=$("$MC" run --rootfs "$ROOTFS" -v "$tmpdir/dir:/tmp/mc-compat-dir:ro" \
    /bin/sh -c 'if echo x >/tmp/mc-compat-dir/new 2>/dev/null; then echo writable; else echo ro-ok; fi' 2>/dev/null)
rc=$?
if [ $rc -eq 0 ] && [ "$out" = "ro-ok" ] && [ ! -e "$tmpdir/dir/new" ]; then
    ok "directory -v ...:ro is enforced (no file appears on the host)"
else
    bad "directory :ro enforcement" "rc=$rc out=$out host_new=$([ -e "$tmpdir/dir/new" ] && echo yes || echo no)"
fi

printf "== two devices, one gid ==\n"
if [ -c /dev/zero ]; then
    out=$("$MC" run --rootfs "$ROOTFS" --device=/dev/null:/dev/mc-null \
        --device=/dev/zero:/dev/mc-zero \
        /bin/sh -c 'test -c /dev/mc-null && test -c /dev/mc-zero && echo both-ok' 2>&1)
    rc=$?
    if [ $rc -eq 0 ] && [ "$out" = "both-ok" ]; then
        ok "two --device sources sharing one host gid both work"
    else
        bad "two --device same gid" "rc=$rc out=$out"
    fi
else
    note "two --device same gid (no /dev/zero on this host)"
fi

printf "== gid of files created by the container ==\n"
mkdir -p "$tmpdir/share"
chmod 777 "$tmpdir/share"
if "$MC" run --rootfs "$ROOTFS" --device=/dev/null -v "$tmpdir/share:/mnt/mc-share" \
    /bin/sh -c 'touch /mnt/mc-share/created' >/dev/null 2>&1 && [ -e "$tmpdir/share/created" ]; then
    want=$(stat -c %g /dev/null)
    got=$(stat -c %g "$tmpdir/share/created")
    if [ "$got" = "$want" ]; then
        ok "a file created in a bind mount carries the device gid ($got)"
    else
        bad "device gid on created files" "want gid=$want got gid=$got"
    fi
else
    bad "device gid on created files" "container did not create the file"
fi

printf "== docker facade ==\n"
out=$("$MC" docker run --dry-run --rm --name=mc-compat --device=/dev/null \
    --entrypoint=/bin/sh "$IMAGE" -c 'echo compat' 2>&1)
rc=$?
if [ $rc -eq 0 ] && printf "%s\n" "$out" | grep -q -- "--device /dev/null" \
    && printf "%s\n" "$out" | grep -q -- "--image $IMAGE" \
    && printf "%s\n" "$out" | grep -q -- "/bin/sh -c echo"; then
    ok "docker dry-run translates --device/--entrypoint/--name/--rm"
else
    bad "docker dry-run" "rc=$rc out=$out"
fi

out=$("$MC" docker run --dry-run --mount "type=bind,src=$tmpdir,dst=/mnt/mc,readonly" \
    --cpus=0.5 "$IMAGE" 2>&1)
rc=$?
if [ $rc -eq 0 ] && printf "%s\n" "$out" | grep -q -- "--mount bind:$tmpdir:/mnt/mc:ro" \
    && printf "%s\n" "$out" | grep -q -- "--cpu 50"; then
    ok "docker --mount bind/readonly and --cpus are translated"
else
    bad "docker --mount/--cpus" "rc=$rc out=$out"
fi

out=$("$MC" docker run --dry-run --privileged "$IMAGE" 2>&1)
rc=$?
if [ $rc -ne 0 ] && printf "%s\n" "$out" | grep -q "unsupported option --privileged"; then
    ok "unsupported Docker flags fail loudly (no silent drop)"
else
    bad "unsupported Docker flag" "rc=$rc out=$out"
fi

if "$MC" images 2>/dev/null | awk -v want="$IMAGE" 'NR > 1 && $1 == want { found = 1 } END { exit !found }'; then
    out=$("$MC" docker run --rm --device=/dev/null --entrypoint=/bin/sh "$IMAGE" \
        -c 'test -c /dev/null && echo compat-device-ok' 2>&1)
    rc=$?
    if [ $rc -eq 0 ] && [ "$out" = "compat-device-ok" ]; then
        ok "docker facade runs a real image with --device (not nested Docker)"
    else
        bad "docker facade real run" "rc=$rc out=$out"
    fi
else
    note "docker facade real run (image $IMAGE not installed)"
fi

if [ -n "$IR_ROOTFS" ] && [ -x "$IR_ROOTFS/bin/ird" ] && [ -c /dev/input/event0 ]; then
    out=$("$MC" run --rootfs "$IR_ROOTFS" --device=/dev/input/event0:/dev/input/event0 \
        /bin/ird --probe --device /dev/input/event0 2>&1)
    rc=$?
    if [ $rc -eq 0 ] && printf "%s\n" "$out" | grep -q '"name":"meson-ir"'; then
        ok "real ird --probe opens event0 through --device"
    else
        bad "real ird --probe" "rc=$rc out=$out"
    fi
else
    note "real ird --probe (set IR_ROOTFS to a rootfs containing /bin/ird)"
fi

printf "\nTOTAL: %d PASS / %d FAIL / %d SKIP\n" "$pass" "$fail" "$skip"
[ "$fail" -eq 0 ]
