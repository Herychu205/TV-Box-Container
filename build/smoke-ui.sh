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

    # 9c. Ship asks for a name only: no folder, no extension, and no CLI plumbing
    #     on screen (the old prompt asked for a path and ran with an empty -o).
    st2="$tmp/home"; mkdir -p "$st2"
    sleep 600 & squatter2=$!
    mkdir -p "$tmp/state2/packme" "$tmp/base2/images/alpine-3.19/rootfs/bin"
    printf 'base\n' >"$tmp/base2/images/alpine-3.19/rootfs/bin/base"
    printf 'name=alpine-3.19\ntag=alpine:3.19\narch=%s\n' "$(uname -m)" \
        >"$tmp/base2/images/alpine-3.19/meta"
    printf 'rootfs=/tmp/not-real\nimage=alpine-3.19\nnet=host\n' >"$tmp/state2/packme/config"
    printf '/tmp/not-real\n' >"$tmp/state2/packme/rootfs"
    printf '/bin/sh\000-i\000' >"$tmp/state2/packme/argv"
    printf '%s\n' "$squatter2" >"$tmp/state2/packme/pid"
    ( sleep 1; printf '7'; sleep 0.6; printf '\r'; sleep 0.8; printf '\r'; sleep 0.8
      printf '\r'; sleep 0.8; printf '\r'; sleep 3 ) \
        | timeout 30 script -qec "HOME=$st2 MC_STATE_BASE=$tmp/state2 MC_IMG_BASE=$tmp/base2 $MC menu" /dev/null >"$tmp/tui5b" 2>&1
    rc=$?
    kill "$squatter2" 2>/dev/null
    pkill -f "minicontainer menu" 2>/dev/null
    if grep -aq "name for the file (folder and .tar.gz are added for you) \[packme\]" "$tmp/tui5b" \
        && grep -aq "The container could not be packed" "$tmp/tui5b" \
        && ! grep -aq "^  \$ ship" "$tmp/tui5b" \
        && ! grep -aq "press Enter to go back" "$tmp/tui5b"; then
        ok "menu (pty): Ship asks for a name only and hides the CLI plumbing"
    else
        bad "menu pty ship default path" "rc=$rc"
    fi

    # 10. Ship is the "container in one file" screen: pack / unpack / look inside
    ( sleep 1; printf '7'; sleep 0.8; printf 'q'; sleep 0.5; printf 'q'; sleep 0.5 ) \
        | timeout 30 script -qec "$MC menu" /dev/null >"$tmp/tui4" 2>&1
    rc=$?
    if [ $rc -eq 0 ] && grep -aq "Ship  -  move a container to another machine" "$tmp/tui4" \
        && grep -aq "Pack this container into one file" "$tmp/tui4" \
        && grep -aq "Unpack a file onto this machine" "$tmp/tui4" \
        && grep -aq "Look inside a file" "$tmp/tui4"; then
        ok "menu (pty): Ship offers pack a container / unpack / look inside"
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
    mkdir -p "$tmp/store2/images/aa" "$tmp/store2/images/bb" "$tmp/store2/images/alpine-3.19"
    printf 'arch=aarch64\n' >"$tmp/store2/images/aa/meta"
    printf 'arch=aarch64\n' >"$tmp/store2/images/bb/meta"
    : >"$tmp/store2/images/alpine-3.19/meta"      # arch unknown: usable here
    conf2="$tmp/etc/ui2.conf"
    printf 'image=alpine-3.19\nname=app\nram=64M\ncpu=50\nnet=host\ndetach=1\n' >"$conf2"
    ( sleep 1; printf '2'; sleep 0.8; printf '\r'; sleep 0.8; printf '\033[A'; sleep 0.4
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
        | timeout 30 script -qec "MC_UI_CONF=$conf2 MC_IMG_BASE=$tmp/store2 MC_STATE_BASE=$tmp/empty $MC menu" /dev/null >"$tmp/tui8" 2>&1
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
        | timeout 30 script -qec "MC_UI_CONF=$conf2 MC_IMG_BASE=$tmp/store2 MC_STATE_BASE=$tmp/empty $MC menu" /dev/null >"$tmp/tui9" 2>&1
    rc=$?
    if [ $rc -eq 0 ] && grep -aq "is not usable" "$tmp/tui9" \
        && grep -aq "name       (none)" "$tmp/tui9"; then
        ok "menu (pty): Settings rejects a name with a space, form reopens on the name"
    else
        bad "menu pty settings name" "rc=$rc"
    fi
    # 15. ports is a picker of free host ports; no typing
    ( sleep 1; printf '2'; sleep 0.8
      printf '\033[B\033[B\033[B\033[B\033[B'; sleep 0.5; printf '\r'; sleep 0.8
      printf '\033'; sleep 0.5; printf '\033'; sleep 0.5; printf 'q' ) \
        | timeout 30 script -qec "MC_UI_CONF=$conf2 MC_IMG_BASE=$tmp/store2 MC_STATE_BASE=$tmp/empty $MC menu" /dev/null >"$tmp/tui10" 2>&1
    rc=$?
    if [ $rc -eq 0 ] && grep -aq "Publish a port" "$tmp/tui10" \
        && grep -aqF "(none)  no published port" "$tmp/tui10"; then
        ok "menu (pty): ports opens a picker of free host ports (no typing)"
    else
        bad "menu pty ports picker" "rc=$rc"
    fi

    # 16. volume opens a browser of real host directories
    ( sleep 1; printf '2'; sleep 0.8
      printf '\033[B\033[B\033[B\033[B\033[B\033[B'; sleep 0.5; printf '\r'; sleep 0.8
      printf '\033'; sleep 0.5; printf '\033'; sleep 0.5; printf 'q' ) \
        | timeout 30 script -qec "MC_UI_CONF=$conf2 MC_IMG_BASE=$tmp/store2 MC_STATE_BASE=$tmp/empty $MC menu" /dev/null >"$tmp/tui11" 2>&1
    rc=$?
    if [ $rc -eq 0 ] && grep -aq "Pick a host directory" "$tmp/tui11" \
        && grep -aqF "(none)  no extra directory" "$tmp/tui11" && grep -aq "bin/" "$tmp/tui11"; then
        ok "menu (pty): volume opens a picker of real directories"
    else
        bad "menu pty volume picker" "rc=$rc"
    fi

    # 17. command offers presets, with typing only behind an explicit row
    ( sleep 1; printf '2'; sleep 0.8
      printf '\033[B\033[B\033[B\033[B\033[B\033[B\033[B'; sleep 0.5; printf '\r'; sleep 0.8
      printf '\033'; sleep 0.5; printf '\033'; sleep 0.5; printf 'q' ) \
        | timeout 30 script -qec "MC_UI_CONF=$conf2 MC_IMG_BASE=$tmp/store2 MC_STATE_BASE=$tmp/empty $MC menu" /dev/null >"$tmp/tui12" 2>&1
    rc=$?
    if [ $rc -eq 0 ] && grep -aq "Command" "$tmp/tui12" \
        && grep -aqF "/bin/sh -i   interactive shell" "$tmp/tui12" \
        && grep -aqF "Type a custom command" "$tmp/tui12"; then
        ok "menu (pty): command is a preset list (typing is an explicit row)"
    else
        bad "menu pty command picker" "rc=$rc"
    fi

    # 18. Esc in a text prompt cancels; it is not stored as text (^[)
    printf 'image=alpine-3.19\nname=app\nram=64M\ncpu=50\nnet=host\ndetach=1\n' >"$conf2"
    ( sleep 1; printf '5'; sleep 0.8; printf '\033[B'; sleep 0.3; printf '\r'; sleep 0.5
      printf 'zz'; sleep 0.3; printf '\033'; sleep 0.6
      printf '\033'; sleep 0.5; printf 'q' ) \
        | timeout 30 script -qec "MC_UI_CONF=$conf2 MC_IMG_BASE=$tmp/store2 MC_STATE_BASE=$tmp/empty $MC menu" /dev/null >"$tmp/tui13" 2>&1
    rc=$?
    if [ $rc -eq 0 ] && grep -aq "(cancelled)" "$tmp/tui13" \
        && grep -aq "name       app" "$tmp/tui13"; then
        ok "menu (pty): Esc cancels a text prompt instead of storing ^["
    else
        bad "menu pty esc cancel" "rc=$rc"
    fi
    # 19. a ref that was pulled before is mapped to its store name
    mkdir -p "$tmp/store2/images/busybox-latest"
    : >"$tmp/store2/images/busybox-latest/meta"
    printf 'image=busybox:latest\nname=app\nram=64M\ncpu=50\nnet=host\ndetach=1\n' >"$conf2"
    ( sleep 1; printf '2'; sleep 0.8; printf '\r'; sleep 0.8; printf '\033'; sleep 0.5
      printf '\033'; sleep 0.5; printf 'q' ) \
        | timeout 30 script -qec "MC_UI_CONF=$conf2 MC_IMG_BASE=$tmp/store2 MC_STATE_BASE=$tmp/empty $MC menu" /dev/null >"$tmp/tui14" 2>&1
    rc=$?
    if [ $rc -eq 0 ] && grep -aq "busybox-latest" "$tmp/tui14" \
        && ! grep -aq "not in the store" "$tmp/tui14"; then
        ok "menu (pty): a pulled ref maps to its store name in the picker"
    else
        bad "menu pty ref mapping" "rc=$rc"
    fi
    # 20. volume: open the first directory under / (usually bin/; /app or other
    # names on some hosts sort first), use it, and the form stores HOST:CONTAINER
    first=$(for d in /*/; do basename "$d"; done | LC_ALL=C sort | head -1)
    ( sleep 1; printf '2'; sleep 0.8
      printf '\033[B\033[B\033[B\033[B\033[B\033[B'; sleep 0.5; printf '\r'; sleep 0.8
      printf '\033[B'; sleep 0.4; printf '\r'; sleep 0.8     # open the first directory
      printf '\033[B'; sleep 0.4; printf '\r'; sleep 0.8     # [ Use /<first> ]
      printf '\033'; sleep 0.5; printf 'q' ) \
        | timeout 30 script -qec "MC_UI_CONF=$conf2 MC_IMG_BASE=$tmp/store2 MC_STATE_BASE=$tmp/empty $MC menu" /dev/null >"$tmp/tui15" 2>&1
    rc=$?
    if [ $rc -eq 0 ] && grep -aqF "volume     /$first:/$first" "$tmp/tui15"; then
        ok "menu (pty): volume picker stores HOST:CONTAINER for -v"
    else
        bad "menu pty volume value" "rc=$rc"
    fi

    # 21. Ship really packs the container: pick it, name the file, read the result.
    #     The name is all the user types; the folder and .tar.gz are the tool's job.
    st="$tmp/shipstate"; mkdir -p "$st/app" "$tmp/shiproot/bin" "$tmp/shiphome"
    printf 'hi\n' >"$tmp/shiproot/bin/hi"
    mkdir -p "$tmp/shipimg/images/alpine-3.19/rootfs/bin"
    printf 'base\n' >"$tmp/shipimg/images/alpine-3.19/rootfs/bin/base"
    printf 'name=alpine-3.19\ntag=alpine:3.19\narch=%s\n' "$(uname -m)" \
        >"$tmp/shipimg/images/alpine-3.19/meta"
    printf 'rootfs=%s\nimage=alpine-3.19\nnet=host\nram=64M\n' "$tmp/shiproot" >"$st/app/config"
    printf '/bin/sh\000-i\000' >"$st/app/argv"
    printf '/bin/sh -i\n' >"$st/app/cmd"
    echo 0 >"$st/app/pid"
    echo "$tmp/shiproot" >"$st/app/rootfs"
    ( sleep 1; printf '7'; sleep 0.6; printf '\r'; sleep 0.6; printf '\r'; sleep 0.6
      printf 'bundle\r'; sleep 0.8; printf '\r'; sleep 2
      printf 'q'; sleep 0.5; printf 'q'; sleep 0.5; printf 'q'; sleep 0.5 ) \
        | timeout 40 script -qec "HOME=$tmp/shiphome MC_STATE_BASE=$st MC_IMG_BASE=$tmp/shipimg $MC menu" /dev/null >"$tmp/tui16" 2>&1
    rc=$?
    if grep -aq "saved as   $tmp/shiphome/ship/bundle.tar.gz" "$tmp/tui16" \
        && tar tzf "$tmp/shiphome/ship/bundle.tar.gz" 2>/dev/null | grep -q "v-.*/container-.*\.tar"; then
        ok "menu (pty): Ship packs the container into HOME/ship/<name>.tar.gz"
    else
        bad "menu pty ship pack" "rc=$rc"
    fi

    # 21b. A whole-rootfs bundle from another architecture is refused, and the
    #      message names the portable bundle (no emulation in this build).
    foreign=aarch64
    [ "$(uname -m)" = "aarch64" ] && foreign=x86_64
    bx="$tmp/xbundle"; mkdir -p "$bx/container/rootfs/bin"
    printf 'rootfs=/nowhere\nimage=busybox-latest\nnet=host\n' >"$bx/container/config"
    printf '/bin/sh\000-i\000' >"$bx/container/argv"
    printf 'x\n' >"$bx/container/rootfs/bin/marker"
    ( cd "$bx/container" && tar cf ../container.tar . ) 2>/dev/null
    sum=$(sha256sum "$bx/container.tar" | cut -c1-64)
    sz=$(wc -c <"$bx/container.tar")
    cat >"$bx/manifest.json" <<JSON
{ "kind": "container", "name": "faraway", "arch": "$foreign",
  "sha256": "$sum", "size": $sz, "created": "2026-01-01T00:00:00Z" }
JSON
    mkdir -p "$bx/v-$foreign"
    ( cd "$bx/container" && tar cf ../v-$foreign/container-$foreign.tar . ) 2>/dev/null
    cat >"$bx/manifest.json" <<JSON
{ "kind": "container", "name": "faraway", "base": "busybox-latest",
  "created": "2026-01-01T00:00:00Z",
  "variants": [ { "arch": "$foreign", "tar": "v-$foreign/container-$foreign.tar",
                  "sha256": "$sum", "size": $sz } ] }
JSON
    ( cd "$bx" && tar czf ../faraway.tar.gz manifest.json v-$foreign ) 2>/dev/null
    out=$(HOME="$tmp/xhome" MC_STATE_BASE="$tmp/xstate" MC_IMG_BASE="$tmp/ximg" \
          "$MC" ship --unpack "$tmp/faraway.tar.gz" 2>&1)
    if printf '%s' "$out" | grep -q "this bundle has" \
        && printf '%s' "$out" | grep -q -- "--arch="; then
        ok "ship: a bundle built for another CPU says so and how to repack"
    else
        bad "ship cross-arch" "$(printf '%s' "$out" | head -2)"
    fi

    # 22. Update compares against a feed we control (file://) and shows the command
    printf '{ "tag_name": "v9.9.9", "name": "fake" }\n' >"$tmp/rel.json"
    ( sleep 1; printf '8'; sleep 1.2; printf 'q'; sleep 0.5; printf 'q'; sleep 0.5 ) \
        | timeout 30 script -qec "MC_RELEASES_URL=file://$tmp/rel.json $MC menu" /dev/null >"$tmp/tui17" 2>&1
    rc=$?
    if [ $rc -eq 0 ] && grep -aq "update available" "$tmp/tui17" \
        && grep -aq "9.9.9" "$tmp/tui17" && grep -aq "asked  curl -fsSL file://" "$tmp/tui17"; then
        ok "menu (pty): Update reads the release feed, shows the command and the verdict"
    else
        bad "menu pty update" "rc=$rc"
    fi

    # 23. Help pages: a long page shows its position and space pages down
    ( sleep 1; printf '9'; sleep 0.6; printf '\r'; sleep 0.6; printf ' '; sleep 0.6
      printf 'q'; sleep 0.5; printf 'q'; sleep 0.5; printf 'q'; sleep 0.5 ) \
        | timeout 30 script -qec "$MC menu" /dev/null >"$tmp/tui18" 2>&1
    rc=$?
    if [ $rc -eq 0 ] && grep -aq "lines 1-16 of 22" "$tmp/tui18" \
        && grep -aq "lines 7-22 of 22" "$tmp/tui18" && grep -aq "b - up" "$tmp/tui18"; then
        ok "menu (pty): Help pages show 'lines X-Y of N' and space moves down"
    else
        bad "menu pty help paging" "rc=$rc"
    fi
else
    note "menu pty (no 'script' command to create a pty)"
    note "menu pty navigation (no 'script' command)"
    note "menu pty catalog (no 'script' command)"
fi

printf "\nTOTAL: %d PASS / %d FAIL / %d SKIP\n" "$pass" "$fail" "$skip"
[ "$fail" -eq 0 ]
