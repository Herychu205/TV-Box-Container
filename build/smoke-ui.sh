#!/bin/sh
# smoke-ui.sh — checks the CLI UX layer (grouped help, interactive menu, setup).
# No root, no image, no container needed.
#
#   MC=build/minicontainer sh build/smoke-ui.sh
#
# Phan menu can mot pty: dung `script` neu co (util-linux), thieu thi SKIP.
set -u

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
MC=${MC:-$SCRIPT_DIR/minicontainer}

pass=0
fail=0
skip=0
ok()   { pass=$((pass + 1)); printf "PASS %s\n" "$1"; }
bad()  { fail=$((fail + 1)); printf "FAIL %s\n" "$1"; [ $# -gt 1 ] && printf "  %s\n" "$2"; }
note() { skip=$((skip + 1)); printf "SKIP %s\n" "$1"; }
has()  { printf "%s\n" "$1" | grep -qF -- "$2"; }

if [ ! -x "$MC" ]; then
    echo "FAIL: minicontainer binary not executable: $MC"
    exit 1
fi

tmp=$(mktemp -d /tmp/mc-ui.XXXXXX) || exit 1
trap 'rm -rf "$tmp"' EXIT HUP INT TERM

# 1. help: dong dau phai la Usage (test.sh P0 dua vao day) va co nhom
out=$("$MC" help 2>&1)
if [ "$(printf "%s\n" "$out" | head -1 | cut -c1-6)" = "Usage:" ] && has "$out" "Getting started" \
    && has "$out" "docker run" && has "$out" "Operations"; then
    ok "help: first line is 'Usage:' and the groups are present"
else
    bad "help groups" "$(printf "%s\n" "$out" | head -5)"
fi

# 2. khong tham so, khong TTY -> usage + exit != 0 (CI khong bi treo)
"$MC" </dev/null >"$tmp/o" 2>&1
rc=$?
if [ $rc -ne 0 ] && has "$(cat "$tmp/o")" "Usage:"; then
    ok "no arguments + no TTY: prints usage and exits != 0 (no menu)"
else
    bad "no-arg non-TTY" "rc=$rc"
fi

# 3. per-topic help keeps the anchors test.sh P0 relies on ('Examples:' and 'preset')
if "$MC" help run 2>&1 | grep -q '^Examples:' && "$MC" wizard --help 2>&1 | grep -q 'preset'; then
    ok "help run / wizard --help keep the old anchors"
else
    bad "help run / wizard --help"
fi

if "$MC" help menu 2>&1 | grep -qF "Settings" && "$MC" help docker 2>&1 | grep -qF "facade"; then
    ok "help menu and help docker have their own content"
else
    bad "help menu / help docker"
fi

# 4. menu khi khong co TTY: bao ro va chi sang lenh khac
out=$("$MC" menu </dev/null 2>&1)
if [ $? -ne 0 ] && has "$out" "needs an interactive terminal" && has "$out" "minicontainer help"; then
    ok "menu without a TTY: refuses politely and points at help/setup"
else
    bad "menu non-TTY" "$out"
fi

# 5. setup: --help va chay khong tuong tac
if "$MC" setup --help 2>&1 | grep -q "Usage:"; then
    ok "setup --help"
else
    bad "setup --help"
fi
conf="$tmp/etc/ui.conf"
out=$(MC_UI_CONF="$conf" MC_IMG_BASE="$tmp/store" "$MC" setup </dev/null 2>&1)
rc=$?
if has "$out" "next 3 commands" && has "$(cat "$conf" 2>/dev/null)" "image="; then
    ok "setup (non-interactive) writes ui.conf and prints the next 3 steps"
else
    bad "setup" "rc=$rc out=$(printf "%s\n" "$out" | tail -3)"
fi

# 6. setup doc lai cau hinh da luu
mkdir -p "$tmp/etc"
printf 'image=busybox-local\nname=smoke\nram=32M\ncpu=20\nnet=isolated\ndetach=0\n' >"$conf"
out=$(MC_UI_CONF="$conf" MC_IMG_BASE="$tmp/store" "$MC" setup </dev/null 2>&1)
if has "$out" "image=busybox-local" && has "$out" "ram=32M"; then
    ok "setup reloads the saved ui.conf (defaults do not overwrite it)"
else
    bad "setup reload conf" "$(printf "%s\n" "$out" | grep cau-hinh -A1)"
fi

# 7. menu tuong tac qua pty: ve duoc man hinh va thoat bang q
if command -v script >/dev/null 2>&1; then
    ( sleep 1; printf 'q' ) | timeout 25 script -qec "$MC menu" /dev/null >"$tmp/tui" 2>&1
    rc=$?
    if [ $rc -eq 0 ] && grep -aq "What do you want to do?" "$tmp/tui" && grep -aq "bye." "$tmp/tui"; then
        ok "menu (pty): draws the list, q exits cleanly (exit 0)"
    else
        bad "menu pty" "rc=$rc"
    fi

    # 8. dieu huong mui ten: xuong 4 lan -> Settings, phai hien image da luu
    printf 'image=busybox-local\nname=smoke\nram=32M\ncpu=20\nnet=isolated\ndetach=0\n' >"$conf"
    ( sleep 1; printf '\033[B\033[B\033[B\033[B'; sleep 0.5; printf '\r'
      sleep 0.8; printf 'q'; sleep 0.5; printf 'q' ) \
        | timeout 30 script -qec "MC_UI_CONF=$conf $MC menu" /dev/null >"$tmp/tui2" 2>&1
    rc=$?
    if [ $rc -eq 0 ] && grep -aq "Settings" "$tmp/tui2" \
        && grep -aq "image      busybox-local" "$tmp/tui2" && grep -aq "bye." "$tmp/tui2"; then
        ok "menu (pty): 4x Down -> Settings shows the saved image, q goes back"
    else
        bad "menu pty navigation" "rc=$rc"
    fi
    # 9. catalog: a local JSON file, no network -> list, then the detail screen
    cat >"$tmp/apps.json" <<'JSON'
{ "version": 1, "apps": [
  { "name": "Smoke App", "image": "alpine:3.19", "arch": "all", "size": "~3 MB",
    "desc": "a fake entry used by smoke-ui.sh to check the catalog screen" },
  { "name": "Smoke Web", "image": "nginx:1.25-alpine", "arch": "all", "size": "~25 MB",
    "desc": "second entry, so the list has more than one row" }
] }
JSON
    # open Images -> Catalog -> the first app's detail, then walk back out (no pull)
    ( sleep 1; printf '4'; sleep 0.4; printf '\r'; sleep 0.5; printf '\r'
      sleep 0.8; printf 'q'; sleep 0.5; printf 'q'; sleep 0.5; printf 'q'; sleep 0.5; printf 'q'
      sleep 0.5 ) \
        | timeout 30 script -qec "MC_CATALOG_FILE=$tmp/apps.json $MC menu" /dev/null >"$tmp/tui3" 2>&1
    rc=$?
    if [ $rc -eq 0 ] && grep -aq "Catalog  -  ready images" "$tmp/tui3" \
        && grep -aq "Smoke App" "$tmp/tui3" && grep -aq "alpine:3.19" "$tmp/tui3" \
        && grep -aq "Smoke Web" "$tmp/tui3"; then
        ok "menu (pty): catalog lists the local JSON, first entry shows its image"
    else
        bad "menu pty catalog" "rc=$rc"
    fi
    # 9b. enter/leave flow: a RUNNING container must offer the interactive shell
    st="$tmp/state/running1"; mkdir -p "$st"
    sleep 600 &
    squatter=$!
    printf 'rootfs=/tmp/not-real\nimage=alpine-3.19\nnet=host\n' >"$st/config"
    printf '%s\n' "$squatter" >"$st/pid"
    ( sleep 1; printf '1'; sleep 0.6; printf '\r'; sleep 0.6; printf '\r'; sleep 0.8
      printf 'q'; sleep 0.4; printf 'q'; sleep 0.4; printf 'q'; sleep 0.4 ) \
        | timeout 30 script -qec "MC_STATE_BASE=$tmp/state $MC menu" /dev/null >"$tmp/tui5" 2>&1
    rc=$?
    kill "$squatter" 2>/dev/null
    if [ $rc -eq 0 ] && grep -aq "Enter it (interactive shell)" "$tmp/tui5" \
        && grep -aq "Actions  -  running1  (RUNNING)" "$tmp/tui5"; then
        ok "menu (pty): a running container offers 'Enter it (interactive shell)'"
    else
        bad "menu pty enter" "rc=$rc"
    fi

    # 10. Ship is the "one file" screen: pack / pack for another arch / unpack / what is inside
    ( sleep 1; printf '7'; sleep 0.8; printf 'q'; sleep 0.5; printf 'q'; sleep 0.5 ) \
        | timeout 30 script -qec "$MC menu" /dev/null >"$tmp/tui4" 2>&1
    rc=$?
    if [ $rc -eq 0 ] && grep -aq "Ship  (one file in, one file out)" "$tmp/tui4" \
        && grep -aq "Pack an image into one file" "$tmp/tui4" \
        && grep -aq "Unpack a file onto this machine" "$tmp/tui4"; then
        ok "menu (pty): Ship offers pack / pack for another arch / unpack / what is inside"
    else
        bad "menu pty ship" "rc=$rc"
    fi

    # 11. entry 1 with nothing to list opens Create directly (no four-item submenu)
    mkdir -p "$tmp/empty"
    ( sleep 1; printf '1'; sleep 1; printf '\033'; sleep 0.6; printf 'q' ) \
        | timeout 30 script -qec "MC_STATE_BASE=$tmp/empty $MC menu" /dev/null >"$tmp/tui6" 2>&1
    rc=$?
    if [ $rc -eq 0 ] && grep -aq "Create a container" "$tmp/tui6" \
        && ! grep -aq "none yet" "$tmp/tui6" && grep -aq "bye." "$tmp/tui6"; then
        ok "menu (pty): 1 with no containers opens Create; esc returns to the menu"
    else
        bad "menu pty empty create" "rc=$rc"
    fi

    # 12. the image field is a picker (up/down/enter), not a typed ref
    mkdir -p "$tmp/store2/images/aa" "$tmp/store2/images/bb"
    printf 'arch=aarch64\n' >"$tmp/store2/images/aa/meta"
    printf 'arch=aarch64\n' >"$tmp/store2/images/bb/meta"
    conf2="$tmp/etc/ui2.conf"
    printf 'image=alpine-3.19\nname=app\nram=64M\ncpu=50\nnet=host\ndetach=1\n' >"$conf2"
    ( sleep 1; printf '2'; sleep 0.8; printf '\r'; sleep 0.8; printf '\033[B'; sleep 0.4
      printf '\r'; sleep 0.8; printf '\033'; sleep 0.5; printf '\033'; sleep 0.5; printf 'q' ) \
        | timeout 30 script -qec "MC_UI_CONF=$conf2 MC_IMG_BASE=$tmp/store2 MC_STATE_BASE=$tmp/empty $MC menu" /dev/null >"$tmp/tui7" 2>&1
    rc=$?
    if [ $rc -eq 0 ] && grep -aq "Pick an image" "$tmp/tui7" \
        && grep -aq "aa " "$tmp/tui7" && grep -aq "bb " "$tmp/tui7" \
        && grep -aq "Get more images" "$tmp/tui7" \
        && grep -aq "image      aa" "$tmp/tui7"; then
        ok "menu (pty): image field lists the store (up/down/enter), no typing"
    else
        bad "menu pty image picker" "rc=$rc"
    fi

    # 13. a stale name saved before validation (spaces) must not block Create
    printf 'image=alpine-3.19\nname=hello world\nram=64M\ncpu=50\nnet=host\ndetach=1\n' >"$conf2"
    ( sleep 1; printf '2'; sleep 0.8; printf '\033'; sleep 0.5; printf 'q' ) \
        | timeout 30 script -qec "MC_UI_CONF=$conf2 MC_STATE_BASE=$tmp/empty $MC menu" /dev/null >"$tmp/tui8" 2>&1
    rc=$?
    if [ $rc -eq 0 ] && grep -aq "name       app" "$tmp/tui8"; then
        ok "menu (pty): a saved name with a space falls back to app (Create still works)"
    else
        bad "menu pty stale name" "rc=$rc"
    fi

    # 14. Settings refuses a name with a space and puts the cursor back on it
    printf 'image=alpine-3.19\nname=app\nram=64M\ncpu=50\nnet=host\ndetach=1\n' >"$conf2"
    ( sleep 1; printf '5'; sleep 0.6; printf '\033[B'; sleep 0.3; printf '\r'; sleep 0.5
      printf 'bad name\r'; sleep 0.8
      printf '\033[B\033[B\033[B\033[B\033[B\033[B\033[B'; sleep 0.4; printf '\r'; sleep 0.8
      printf '\r'; sleep 0.6; printf '\033'; sleep 0.5; printf 'q' ) \
        | timeout 30 script -qec "MC_UI_CONF=$conf2 MC_STATE_BASE=$tmp/empty $MC menu" /dev/null >"$tmp/tui9" 2>&1
    rc=$?
    if [ $rc -eq 0 ] && grep -aq "is not usable" "$tmp/tui9" \
        && grep -aq "name       (none)" "$tmp/tui9"; then
        ok "menu (pty): Settings rejects a name with a space, form reopens on the name"
    else
        bad "menu pty settings name" "rc=$rc"
    fi
else
    note "menu pty (no 'script' command to create a pty)"
    note "menu pty navigation (no 'script' command)"
    note "menu pty catalog (no 'script' command)"
fi

printf "\nTOTAL: %d PASS / %d FAIL / %d SKIP\n" "$pass" "$fail" "$skip"
[ "$fail" -eq 0 ]
