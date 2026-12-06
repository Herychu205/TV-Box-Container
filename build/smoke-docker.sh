#!/bin/sh
# smoke-docker.sh — kiem tra `minicontainer docker run` chi o muc dich dich
# flag (--dry-run). Khong can root, khong can image, khong chay container,
# khong chay Docker. Dung duoc tren CI va tren laptop.
#
#   MC=build/minicontainer sh build/smoke-docker.sh
#
# Test can root + device that nam trong build/test-compat.sh.
set -u

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
MC=${MC:-$SCRIPT_DIR/minicontainer}
IMAGE=${IMAGE:-alpine-3.19}

pass=0
fail=0
ok()  { pass=$((pass + 1)); printf "PASS %s\n" "$1"; }
bad() { fail=$((fail + 1)); printf "FAIL %s\n" "$1"; [ $# -gt 1 ] && printf "  %s\n" "$2"; }

if [ ! -x "$MC" ]; then
    echo "FAIL: minicontainer binary not executable: $MC"
    exit 1
fi

# contains <output> <needle>
contains() { printf "%s\n" "$1" | grep -qF -- "$2"; }

# Case 1: --help
out=$("$MC" docker run --help 2>&1)
if contains "$out" "compatibility facade" && contains "$out" "Accepted as no-ops"; then
    ok "docker run --help documents the facade and the -i/-t no-ops"
else
    bad "docker run --help" "$out"
fi

out=$("$MC" help docker 2>&1)
if contains "$out" "compatibility facade"; then
    ok "help docker reaches the same help"
else
    bad "help docker" "$out"
fi

# Case 2: device/entrypoint/name/rm translation
out=$("$MC" docker run --dry-run --rm --name=smk --device=/dev/null \
    --entrypoint=/bin/sh "$IMAGE" -c 'echo hi' 2>&1)
rc=$?
if [ $rc -eq 0 ] && contains "$out" "--device /dev/null" \
    && contains "$out" "--name smk" && contains "$out" "--rm" \
    && contains "$out" "--image $IMAGE /bin/sh -c echo hi"; then
    ok "dry-run translates --device/--entrypoint/--name/--rm into run flags"
else
    bad "dry-run translation" "rc=$rc out=$out"
fi

# Case 3: --mount bind,readonly -> bind spec with :ro
out=$("$MC" docker run --dry-run --mount "type=bind,src=/tmp,dst=/mnt/smk,readonly" "$IMAGE" 2>&1)
rc=$?
if [ $rc -eq 0 ] && contains "$out" "--mount bind:/tmp:/mnt/smk:ro"; then
    ok "--mount type=bind,readonly becomes --mount bind:...:ro"
else
    bad "--mount translation" "rc=$rc out=$out"
fi

out=$("$MC" docker run --dry-run --mount "type=volume,src=/tmp,dst=/mnt" "$IMAGE" 2>&1)
rc=$?
if [ $rc -ne 0 ] && contains "$out" "type=volume unsupported"; then
    ok "--mount type=volume is rejected loudly"
else
    bad "--mount type=volume" "rc=$rc out=$out"
fi

# Case 4: --cpus -> integer percent, no silent rounding to zero
cpus_case() { # cpus_case <value> <expected --cpu arg|-> <name>
    _v=$1; _want=$2; _name=$3
    _out=$("$MC" docker run --dry-run --cpus="$_v" "$IMAGE" 2>&1)
    _rc=$?
    if [ "$_want" = "-" ]; then
        if [ $_rc -ne 0 ]; then ok "$_name"; else bad "$_name" "expected a rejection, got: $_out"; fi
    elif [ $_rc -eq 0 ] && contains "$_out" "--cpu $_want "; then
        ok "$_name"
    else
        bad "$_name" "rc=$_rc out=$_out"
    fi
}
cpus_case 0.5 50 "--cpus=0.5 becomes --cpu 50"
cpus_case 1 100 "--cpus=1 becomes --cpu 100"
cpus_case 0.01 1 "--cpus=0.01 becomes --cpu 1"
cpus_case 0.005 - "--cpus below 1% is rejected instead of becoming --cpu 0"
cpus_case 1.5 - "--cpus above 1 is rejected"

# Case 5: --network mapping keeps the native names
net_case() { # net_case <docker-net> <mc-net>
    _out=$("$MC" docker run --dry-run --network "$1" "$IMAGE" 2>&1)
    _rc=$?
    if [ $_rc -eq 0 ] && contains "$_out" "--net $2 "; then
        ok "--network $1 becomes --net $2"
    else
        bad "--network $1" "rc=$_rc out=$_out"
    fi
}
net_case host host
net_case none isolated
net_case bridge bridge

out=$("$MC" docker run --dry-run --network container:other "$IMAGE" 2>&1)
rc=$?
if [ $rc -ne 0 ] && contains "$out" "unsupported"; then
    ok "--network container:... is rejected"
else
    bad "--network container:..." "rc=$rc out=$out"
fi

# Case 6: -i/-t accepted as no-ops, -d still detaches
out=$("$MC" docker run --dry-run -it "$IMAGE" 2>&1)
rc=$?
if [ $rc -eq 0 ] && ! contains "$out" "--detach"; then
    ok "-it is accepted as a no-op (no --detach added)"
else
    bad "-it no-op" "rc=$rc out=$out"
fi

out=$("$MC" docker run --dry-run -dit --name=smk "$IMAGE" 2>&1)
rc=$?
if [ $rc -eq 0 ] && contains "$out" "--detach"; then
    ok "-dit is accepted and keeps the detach flag"
else
    bad "-dit" "rc=$rc out=$out"
fi

# Case 7: unknown/unsupported flags fail loudly
out=$("$MC" docker run --dry-run --privileged "$IMAGE" 2>&1)
rc=$?
if [ $rc -ne 0 ] && contains "$out" "unsupported option --privileged"; then
    ok "--privileged fails loudly (never silently dropped)"
else
    bad "--privileged" "rc=$rc out=$out"
fi

out=$("$MC" docker run --dry-run -it --ulimit nofile=1024 "$IMAGE" 2>&1)
rc=$?
if [ $rc -ne 0 ] && contains "$out" "unsupported option"; then
    ok "untranslatable flags are rejected, not dropped"
else
    bad "untranslatable flag" "rc=$rc out=$out"
fi

# Case 8: error paths
out=$("$MC" docker run --dry-run 2>&1)
rc=$?
if [ $rc -ne 0 ] && contains "$out" "missing IMAGE"; then
    ok "missing IMAGE is an error"
else
    bad "missing IMAGE" "rc=$rc out=$out"
fi

out=$("$MC" docker ps 2>&1)
rc=$?
if [ $rc -ne 0 ] && contains "$out" "only \`run\` is supported"; then
    ok "unsupported docker subcommand is rejected"
else
    bad "docker ps" "rc=$rc out=$out"
fi

# Case 9: --entrypoint= (empty) warns instead of silently pretending
out=$("$MC" docker run --dry-run --entrypoint= "$IMAGE" 2>&1)
rc=$?
if [ $rc -eq 0 ] && contains "$out" "cannot clear it"; then
    ok "--entrypoint= warns that the image entrypoint cannot be cleared"
else
    bad "--entrypoint=" "rc=$rc out=$out"
fi

# Case 10: env/volume/workdir/memory/hostname/restart/publish/read-only/init
out=$("$MC" docker run --dry-run -e A=B --env=C=D -v /tmp:/mnt --workdir=/w \
    -m 512m --hostname h --restart=always --publish 8080:80 \
    --read-only --init "$IMAGE" 2>&1)
rc=$?
if [ $rc -eq 0 ] && contains "$out" "--env A=B" && contains "$out" "--env C=D" \
    && contains "$out" "--volume /tmp:/mnt" && contains "$out" "--workdir /w" \
    && contains "$out" "--ram 512m" && contains "$out" "--hostname h" \
    && contains "$out" "--restart always" && contains "$out" "--publish 8080:80" \
    && contains "$out" "--read-only" && contains "$out" "--init"; then
    ok "the documented flag set translates end to end"
else
    bad "documented flag set" "rc=$rc out=$out"
fi

# Case 11: the main usage advertises the facade
out=$("$MC" 2>&1)
if contains "$out" "docker run"; then
    ok "top-level usage lists 'docker run'"
else
    bad "top-level usage" "$out"
fi

printf "\nTOTAL: %d PASS / %d FAIL\n" "$pass" "$fail"
[ "$fail" -eq 0 ]
