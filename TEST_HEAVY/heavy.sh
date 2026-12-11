#!/usr/bin/env bash
# TEST_HEAVY - heavy, real workloads shipped between CPUs with minicontainer.
#
#   sudo bash heavy.sh pack   [NN ...]       on machine A: build, run, make reference, ship for both CPUs
#   sudo bash heavy.sh verify [BUNDLE_DIR]   on machine B: unpack, start, check against A's reference
#   sudo bash heavy.sh clean                 remove the test containers/images made by this script
#
# Env: MC (binary, default: minicontainer)  ARCHS (default x86_64,aarch64)
#      OUT (bundle dir, default ./bundles)  RESULTS (default ./results)  KEEP=1 keeps images
# Results: results/<this cpu>/{pack,verify}.tsv, *.log, summary-*.md
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
MC=${MC:-minicontainer}
ARCH=$(uname -m)
ARCHS=${ARCHS:-x86_64,aarch64}
OUT=${OUT:-$HERE/bundles}
RES=${RESULTS:-$HERE/results}/$ARCH
STATE=${MC_STATE_BASE:-/run/minicontainer}
mkdir -p "$RES" "$OUT"

say()  { printf '%s\n' "$*" | tee -a "$RES/run.log"; }
now()  { date +%s.%N; }
secs() { awk -v a="$1" -v b="$2" 'BEGIN{printf "%.1f", b-a}'; }
mib()  { awk -v b="${1:-0}" 'BEGIN{printf "%.0f", b/1048576}'; }
peak() { local cg; cg=$(cat "$STATE/$1/cgdir" 2>/dev/null) || { echo 0; return; }
         cat "$cg/memory.peak" 2>/dev/null || cat "$cg/memory.current" 2>/dev/null || echo 0; }
tval() { sed -n "s/^$2=//p" "$1/task.env" | tail -1 | sed 's/^"//; s/"$//'; }
mcrss(){ local s=0 p; for p in $(pgrep -x minicontainer); do
           s=$((s + $(awk '/VmRSS/{print $2}' /proc/$p/status 2>/dev/null || echo 0))); done; echo "$s"; }

[ "$(id -u)" -eq 0 ] || { echo "run with sudo (containers need root)"; exit 1; }
command -v "$MC" >/dev/null || { echo "minicontainer not found (MC=$MC)"; exit 1; }

host_info() {
    say "host: $(uname -srm) | $(awk '/MemTotal/{printf "%.1f GB RAM", $2/1048576}' /proc/meminfo) | $(nproc) CPU"
    say "minicontainer: $($MC --version 2>&1 | head -1) | $(stat -c %s "$(command -v "$MC")") bytes"
    say "idle before: minicontainer processes=$(pgrep -c -x minicontainer) cgroups=$(ls -d /sys/fs/cgroup/minicontainer-* 2>/dev/null | wc -l)"
    if ls /proc/sys/fs/binfmt_misc 2>/dev/null | grep -qi qemu; then
        say "note: a qemu binfmt handler is registered on this host; the ELF census below proves it is not used"
    fi
}

# ---------------------------------------------------------------- pack (machine A)
pack_one() {
    local dir=$1 t; t=$(basename "$dir")
    local nn=${t%%_*}
    local name="hv$nn" img="heavy-$nn-1" log="$RES/pack-$t.log"
    local ram pack expect from
    ram=$(tval "$dir" RAM); pack=$(tval "$dir" PACK); expect=$(tval "$dir" EXPECT)
    from=$(awk 'toupper($1)=="FROM"{print $2; exit}' "$dir/Dockerfile")
    : > "$log"
    say "== pack $t (FROM $from, --ram=$ram)"
    $MC rm -f "$name" >/dev/null 2>&1
    local t0 t1 t2 t3 t4
    t0=$(now)
    $MC pull "$from" >>"$log" 2>&1 || { say "   FAIL pull $from (see $log)"; echo -e "$t\tFAIL\tpull" >>"$RES/pack.tsv"; return; }
    t1=$(now)
    $MC build -t "$img" "$dir" >>"$log" 2>&1 || { say "   FAIL build (see $log)"; echo -e "$t\tFAIL\tbuild" >>"$RES/pack.tsv"; return; }
    t2=$(now)
    $MC run -d --name "$name" --image="$img" --ram="$ram" --net=host \
        /bin/sh -c 'while :; do sleep 3600; done' >>"$log" 2>&1 || { say "   FAIL run"; echo -e "$t\tFAIL\trun" >>"$RES/pack.tsv"; return; }
    $MC exec "$name" sh -c "$pack" >"$RES/ref-$t.txt" 2>>"$log"
    local prc=$?
    t3=$(now)
    local pk; pk=$(peak "$name")
    say "   reference: $(tail -1 "$RES/ref-$t.txt")"
    $MC stop "$name" >>"$log" 2>&1
    [ $prc -eq 0 ] || { say "   FAIL workload exit $prc (see $log)"; echo -e "$t\tFAIL\tworkload" >>"$RES/pack.tsv"; return; }
    local b="$OUT/$t.tar.gz"
    rm -f "$b"
    $MC ship --container "$name" --arch="$ARCHS" -o "$b" >>"$log" 2>&1
    local src=$?
    t4=$(now)
    local runs; runs=$($MC ship --inspect "$b" 2>/dev/null | sed -n 's/^runs on: *//p')
    local status=PASS why="variants: ${runs:-none}"
    if [ "$expect" = native-only ]; then
        # the other CPU must have been refused, loudly, and this CPU kept
        if [ "$runs" = "$ARCH" ] && grep -q "cannot carry it" "$log"; then why="other CPU refused as expected ($runs only)"
        else status=FAIL; why="expected only $ARCH, got '${runs}'"; fi
    elif [ $src -ne 0 ] || [ "$(echo "$runs" | tr ',' '\n' | grep -c .)" -lt "$(echo "$ARCHS" | tr ',' '\n' | grep -c .)" ]; then
        status=FAIL; why="ship produced '${runs}' of $ARCHS (see $log)"
    fi
    grep -E "^ship: .*(fetching|skipping|cannot carry|built here)" "$log" | sed 's/^/   /' | tee -a "$RES/run.log"
    say "   $status - $why | pull $(secs "$t0" "$t1")s build $(secs "$t1" "$t2")s workload $(secs "$t2" "$t3")s ship $(secs "$t3" "$t4")s | peak $(mib "$pk") MiB | bundle $(mib "$(stat -c %s "$b" 2>/dev/null || echo 0)") MiB"
    printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "$t" "$status" "$why" "$(secs "$t1" "$t2")" \
        "$(secs "$t2" "$t3")" "$(secs "$t3" "$t4")" "$(mib "$pk")" "$(mib "$(stat -c %s "$b" 2>/dev/null || echo 0)")" \
        "$(du -sm "$(cat "$STATE/$name/rootfs" 2>/dev/null || echo /nonexistent)" 2>/dev/null | cut -f1)" >>"$RES/pack.tsv"
    $MC rm -f "$name" >>"$log" 2>&1
    [ "${KEEP:-0}" = 1 ] || $MC rmi "$img" >>"$log" 2>&1
}

do_pack() {
    : > "$RES/run.log"
    printf 'task\tstatus\tdetail\tbuild_s\tworkload_s\tship_s\tpeak_MiB\tbundle_MiB\trootfs_MiB\n' >"$RES/pack.tsv"
    host_info
    local d sel=("$@")
    for d in "$HERE"/tasks/*/; do
        d=${d%/}
        if [ ${#sel[@]} -gt 0 ]; then
            local hit=0 s; for s in "${sel[@]}"; do case $(basename "$d") in "$s"*) hit=1;; esac; done
            [ $hit = 1 ] || continue
        fi
        pack_one "$d"
    done
    say "idle after: minicontainer processes=$(pgrep -c -x minicontainer) cgroups=$(ls -d /sys/fs/cgroup/minicontainer-* 2>/dev/null | wc -l)"
    summary pack
    say "bundles in $OUT - copy them to the other machine and run: sudo bash heavy.sh verify <dir>"
}

# ---------------------------------------------------------------- verify (machine B)
elf_census() {   # prints "<native> <foreign>" ELF counts under a rootfs (python3 if present)
    local root=$1
    if command -v python3 >/dev/null; then
        python3 - "$root" "$ARCH" <<'PY'
import os, sys
root, arch = sys.argv[1], sys.argv[2]
want = {"x86_64": 62, "aarch64": 183, "armv7l": 40, "riscv64": 243}.get(arch)
nat = foreign = 0
for d, _, fs in os.walk(root):
    for f in fs:
        p = os.path.join(d, f)
        try:
            if os.path.islink(p) or os.path.getsize(p) < 64: continue
            with open(p, "rb") as h: b = h.read(20)
        except OSError: continue
        if b[:4] != b"\x7fELF": continue
        m = int.from_bytes(b[18:20], "little")
        if m == want: nat += 1
        else: foreign += 1
print(nat, foreign)
PY
    else
        echo "? ?"
    fi
}

verify_one() {
    local b=$1 t; t=$(basename "$b" .tar.gz)
    local log="$RES/verify-$t.log" check expect name root
    local tdir="$HERE/tasks/$t"
    check=$(tval "$tdir" CHECK); expect=$(tval "$tdir" EXPECT)
    : > "$log"
    say "== verify $t"
    local t0 t1 t2 t3
    t0=$(now)
    $MC ship --unpack "$b" >"$log.unpack" 2>&1
    local urc=$?
    cat "$log.unpack" >>"$log"; rm -f "$log.unpack"
    if [ "$expect" = native-only ]; then
        # a bundle made on another CPU must be refused here; one made here may run
        if [ $urc -ne 0 ] && grep -q "this machine is $ARCH" "$log"; then
            say "   PASS - refused here as expected (binary built only for the other CPU)"
            printf '%s\tPASS\trefused as expected\t\t\t\t\t\n' "$t" >>"$RES/verify.tsv"; return
        fi
    fi
    name=$(sed -n 's/^unpacked: \([^ ]*\).*/\1/p' "$log" | head -1)
    root=$(sed -n 's/^ *files: //p' "$log" | head -1)
    [ $urc -eq 0 ] && [ -n "$name" ] || { say "   FAIL unpack (see $log)"; printf '%s\tFAIL\tunpack\n' "$t" >>"$RES/verify.tsv"; return; }
    t1=$(now)
    $MC start --no-enter "$name" >>"$log" 2>&1 || { say "   FAIL start"; printf '%s\tFAIL\tstart\n' "$t" >>"$RES/verify.tsv"; return; }
    t2=$(now)
    local inarch; inarch=$($MC exec "$name" uname -m 2>>"$log")
    local rss; rss=$(mcrss)
    $MC exec "$name" sh -c "$check" >"$RES/check-$t.txt" 2>>"$log"
    local crc=$?
    t3=$(now)
    local pk; pk=$(peak "$name")
    local census; census=$(elf_census "$root")
    local nat=${census% *} foreign=${census#* }
    local line; line=$(grep -E '^(MATCH|MISMATCH)' "$RES/check-$t.txt" | tail -1)
    local status=PASS why
    if [ $crc -ne 0 ] || [ "${line%% *}" != MATCH ]; then status=FAIL; fi
    [ "$inarch" = "$ARCH" ] || status=FAIL
    [ "$foreign" = 0 ] || [ "$foreign" = "?" ] || status=FAIL
    why="${line:-no MATCH line, see check-$t.txt}"
    if [ "$t" = "$(ls "$OUT_V"/*.tar.gz 2>/dev/null | head -1 | xargs -r basename | sed 's/.tar.gz$//')" ]; then isolation_probe "$name"; fi
    say "   $status - container sees $inarch | ELF native=$nat foreign=$foreign | unpack $(secs "$t0" "$t1")s start $(secs "$t1" "$t2")s check $(secs "$t2" "$t3")s | peak $(mib "$pk") MiB | runtime RSS ${rss} KiB"
    say "   $why"
    printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "$t" "$status" "$inarch" "$nat" "$foreign" \
        "$(secs "$t1" "$t2")" "$(secs "$t2" "$t3")" "$(mib "$pk")" "$rss" >>"$RES/verify.tsv"
    $MC stop "$name" >>"$log" 2>&1
    $MC rm -f "$name" >>"$log" 2>&1
}

isolation_probe() {   # what a process inside sees: identity, pids, privileges, limits
    local n=$1 f="$RES/isolation.txt"
    {
        echo "# isolation probe in container $n on $ARCH"
        echo "uid_map:        $($MC exec "$n" cat /proc/self/uid_map 2>&1 | tr -s ' ')"
        echo "id inside:      $($MC exec "$n" id 2>&1)"
        echo "pids visible:   $($MC exec "$n" sh -c 'ls /proc | grep -c "^[0-9]"' 2>&1) (host has $(ls /proc | grep -c '^[0-9]'))"
        echo "hostname:       $($MC exec "$n" cat /proc/sys/kernel/hostname 2>&1) (host: $(hostname))"
        echo "mount tmpfs:    $($MC exec "$n" sh -c 'mkdir -p /tmp/m && mount -t tmpfs x /tmp/m && echo ALLOWED || echo denied' 2>&1 | tail -1)"
        echo "write /etc:     $($MC exec "$n" sh -c 'touch /etc/.probe 2>/dev/null && echo ALLOWED || echo denied' 2>&1)"
        echo "seccomp:        $($MC exec "$n" sh -c 'grep Seccomp: /proc/self/status' 2>&1)"
        echo "memory.max:     $(cat "$(cat "$STATE/$n/cgdir" 2>/dev/null)/memory.max" 2>/dev/null)"
        echo "pids.max:       $(cat "$(cat "$STATE/$n/cgdir" 2>/dev/null)/pids.max" 2>/dev/null)"
    } >"$f" 2>&1
    sed 's/^/   /' "$f" | tee -a "$RES/run.log"
}

do_verify() {
    OUT_V=${1:-$OUT}
    : > "$RES/run.log"
    printf 'task\tstatus\tarch_inside\telf_native\telf_foreign\tstart_s\tcheck_s\tpeak_MiB\truntime_rss_KiB\n' >"$RES/verify.tsv"
    host_info
    local b
    for b in "$OUT_V"/*.tar.gz; do
        [ -e "$b" ] || { say "no bundles in $OUT_V"; exit 1; }
        verify_one "$b"
    done
    say "idle after: minicontainer processes=$(pgrep -c -x minicontainer) cgroups=$(ls -d /sys/fs/cgroup/minicontainer-* 2>/dev/null | wc -l)"
    summary verify
}

summary() {
    local kind=$1
    local f="$RES/$kind.tsv" md="$RES/summary-$kind.md"
    {
        echo "# TEST_HEAVY $kind on $ARCH - $(date -u +%Y-%m-%dT%H:%MZ)"
        echo
        echo '```'
        grep -E "^(host|minicontainer|idle)" "$RES/run.log"
        echo '```'
        echo
        awk -F'\t' 'NR==1{printf "|"; for(i=1;i<=NF;i++) printf " %s |", $i; printf "\n|"; for(i=1;i<=NF;i++) printf "---|"; printf "\n"; next}
                   {printf "|"; for(i=1;i<=NF;i++) printf " %s |", $i; printf "\n"}' "$f"
        echo
        echo "PASS $(awk -F'\t' 'NR>1 && $2=="PASS"' "$f" | wc -l) / FAIL $(awk -F'\t' 'NR>1 && $2!="PASS"' "$f" | wc -l)"
    } >"$md"
    say "$(tail -1 "$md")  -> $md"
}

do_clean() {
    local d nn
    for d in "$HERE"/tasks/*/; do
        nn=$(basename "$d"); nn=${nn%%_*}
        $MC rm -f "hv$nn" >/dev/null 2>&1
        $MC rmi "heavy-$nn-1" >/dev/null 2>&1
    done
    for n in $($MC ps 2>/dev/null | awk 'NR>1{print $1}' | grep -E '^hv[0-9]+(-[0-9]+)?$'); do $MC rm -f "$n" >/dev/null 2>&1; done
    echo "cleaned"
}

case ${1:-} in
    pack)   shift; do_pack "$@" ;;
    verify) shift; do_verify "${1:-}" ;;
    clean)  do_clean ;;
    *) sed -n '2,12p' "$0"; exit 1 ;;
esac
