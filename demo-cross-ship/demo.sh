#!/usr/bin/env bash
# demo.sh - the single entry point for the four demos in this folder.
#
#   bash demo.sh                 # menu (arrow keys + Enter)
#   bash demo.sh --list          # list only
#   bash demo.sh v1|v2|v3|ml     # run one demo directly
#
# The demos need a real box (SSH). No IP or password lives in this file:
#   BOX=<IP_BOX> SSHPASS_FILE=/path/pass.txt bash demo.sh
set -uo pipefail

DEMO_DIR="$(cd "$(dirname "$0")" && pwd)"
cd "$DEMO_DIR" || exit 1

declare -a NAMES=( "v1    two-way bundle ship (weather/repoinfo)" \
                   "v2    pip wheels per CPU (laptop <-> box)" \
                   "v3    hardware HAL: amlogic vs pc_x86" \
                   "ml    decision tree both ways (train <-> run native)" \
                   "bin   build both architectures from source (build-local.sh)" \
                   "check check prerequisites (BOX, sshpass, binaries)" \
                   "quit  exit" )
declare -a KEYS=( v1 v2 v3 ml bin check quit )

say()  { printf "%s\n" "$*"; }
have() { command -v "$1" >/dev/null 2>&1; }

precheck() {
    local ok=0
    say ""
    say "  prerequisites for the box demos:"
    if [ -n "${BOX:-}" ]; then say "    ok    BOX=$BOX"; else say "    MISSING BOX (e.g. BOX=<IP_BOX>)"; ok=1; fi
    if [ -n "${SSHPASS_FILE:-}" ] && [ -r "${SSHPASS_FILE:-}" ]; then
        say "    ok    SSHPASS_FILE (readable)"
    else
        say "    MISSING SSHPASS_FILE (file with the SSH password, chmod 600)"; ok=1
    fi
    if have sshpass; then say "    ok    sshpass"; else say "    MISSING sshpass  (apt install sshpass)"; ok=1; fi
    if [ -x "$DEMO_DIR/minicontainer-linux-aarch64" ] && [ -x "$DEMO_DIR/minicontainer-linux-x86_64" ]; then
        say "    ok    aarch64 + x86_64 binaries (build-local.sh already ran)"
    else
        say "    binaries missing -> pick 'bin' in the menu to build from source"; ok=2
    fi
    say ""
    case $ok in
        0) say "  -> ready: pick any demo." ;;
        1) say "  -> cannot run against the box yet; 'bin' still works." ;;
        2) say "  -> build the binaries first (pick 'bin')." ;;
    esac
    say ""
}

run_key() {
    case "$1" in
        v1) exec bash "$DEMO_DIR/demo-cross-ship.sh" ;;
        v2) exec bash "$DEMO_DIR/demo-ver2/demo-ver2.sh" ;;
        v3) exec bash "$DEMO_DIR/demo-v3/demo-v3.sh" ;;
        ml) exec bash "$DEMO_DIR/demo-ml/demo-ml.sh" ;;
        bin) exec bash "$DEMO_DIR/build-local.sh" ;;
        check) precheck; read -rp "  Press Enter to go back " _ ;;
        *) return 0 ;;
    esac
}

if [ "${1:-}" = "--list" ]; then
    for n in "${NAMES[@]}"; do say "  $n"; done
    exit 0
fi
if [ -n "${1:-}" ]; then
    for k in "${KEYS[@]}"; do
        [ "$k" = "$1" ] && { run_key "$k"; exit $?; }
    done
    say "demo.sh: no demo '$1' (use: v1|v2|v3|ml|bin|check, or --list)" >&2
    exit 1
fi

# Menu only on a terminal; without a TTY it prints the list (so CI/pipes never hang).
if [ ! -t 0 ] || [ ! -t 1 ]; then
    say "demo.sh: no terminal - use 'bash demo.sh v1|v2|v3|ml|bin' or --list"
    exit 1
fi

sel=0
n=${#KEYS[@]}
while :; do
    clear
    say "  minicontainer - cross-ship demos (S905W box <-> laptop)"
    say "  ---------------------------------------------------------"
    say ""
    for i in "${!NAMES[@]}"; do
        if [ "$i" -eq "$sel" ]; then
            printf "   \033[7m > %s \033[0m\n" "${NAMES[$i]}"
        else
            printf "     %s\n" "${NAMES[$i]}"
        fi
    done
    say ""
    say "  ---------------------------------------------------------"
    case "${KEYS[$sel]}" in
        v1) say "  box->laptop and laptop->box: one multi-arch bundle, the runtime picks the variant." ;;
        v2) say "  pip picks the wheel itself: the wrong arch is slow or Exec format error." ;;
        v3) say "  one Python program, the HAL backend follows the real tty of the machine." ;;
        ml) say "  train on the laptop -> run native on the box, and the other way round." ;;
        bin) say "  build aarch64 + x86_64 from ../build/src (no box needed)." ;;
        check) say "  check BOX/SSHPASS_FILE/sshpass/binaries before running." ;;
        quit) say "  exit." ;;
    esac
    say ""
    say "  Up/Down select   Enter run   q quit"
    IFS= read -rsn1 k || exit 0
    case "$k" in
        $'\x1b')
            IFS= read -rsn2 -t 1 seq || seq=""
            case "$seq" in
                "[A") sel=$(( (sel + n - 1) % n )) ;;
                "[B") sel=$(( (sel + 1) % n )) ;;
            esac ;;
        k) sel=$(( (sel + n - 1) % n )) ;;
        j) sel=$(( (sel + 1) % n )) ;;
        ""|" ") run_key "${KEYS[$sel]}"; continue ;;
        q|Q) exit 0 ;;
        [1-6]) sel=$(( k - 1 )); run_key "${KEYS[$sel]}"; continue ;;
    esac
done
