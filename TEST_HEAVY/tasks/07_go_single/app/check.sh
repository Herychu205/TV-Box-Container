#!/bin/sh
# Same CPU as the machine that built it: the binary must run and match the reference.
# (On the other CPU this bundle never gets here: unpack refuses it.)
got=$(/app/bin/primes 3000000) || { echo "MISMATCH binary did not run on $(uname -m)"; exit 1; }
a=$(echo "$got" | cut -d' ' -f1-3); b=$(cut -d' ' -f1-3 /app/out/ref.txt)
if [ "$a" = "$b" ]; then echo "MATCH {\"runs_on\":\"$(uname -m)\",\"result\":\"$a\"}"; exit 0; fi
echo "MISMATCH got='$got' ref='$(cat /app/out/ref.txt)'"; exit 1
