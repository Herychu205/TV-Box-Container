package main

import (
	"crypto/sha256"
	"encoding/binary"
	"fmt"
	"os"
	"runtime"
	"strconv"
	"time"
)

func main() {
	n := 1000000
	if len(os.Args) > 1 {
		n, _ = strconv.Atoi(os.Args[1])
	}
	t := time.Now()
	sieve := make([]bool, n+1)
	count, sum := 0, uint64(0)
	h := sha256.New()
	buf := make([]byte, 8)
	for i := 2; i <= n; i++ {
		if sieve[i] {
			continue
		}
		count++
		sum += uint64(i)
		binary.LittleEndian.PutUint64(buf, uint64(i))
		h.Write(buf)
		for j := i * i; j <= n; j += i {
			sieve[j] = true
		}
	}
	fmt.Printf("primes=%d sum=%d sha=%x %s %dms\n", count, sum, h.Sum(nil)[:8], runtime.GOARCH, time.Since(t).Milliseconds())
}
