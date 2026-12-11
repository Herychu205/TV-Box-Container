#!/bin/sh
got=$(/app/run.sh 3000000) || { echo "MISMATCH binary for $(uname -m) did not run"; exit 1; }
ref=$(cat /app/out/ref.txt)
a=$(echo "$got" | cut -d' ' -f1-3); b=$(echo "$ref" | cut -d' ' -f1-3)
others=$(ls /app/bin | grep -v "primes-$(uname -m)" | tr '\n' ' ')
if [ "$a" = "$b" ]; then echo "MATCH {\"runs_on\":\"$(uname -m)\",\"result\":\"$a\",\"made_on\":\"$(echo "$ref" | cut -d' ' -f4)\",\"other_cpu_binaries_left\":\"${others}\"}"; exit 0; fi
echo "MISMATCH got='$got' ref='$ref'"; exit 1
