#!/bin/sh
exec /app/bin/primes-"$(uname -m)" "$@"
