/* task 07 - same C source, two architectures: prints the arch it was built for
 * and a stable fingerprint so both sides can be compared. */
#include <stdio.h>
#include <string.h>

static const char *arch_name(void) {
#if defined(__aarch64__)
    return "aarch64";
#elif defined(__x86_64__)
    return "x86_64";
#elif defined(__arm__)
    return "armv7l"
#elif defined(__riscv)
    return "riscv64"
#else
    return "unknown";
#endif
}

int main(void) {
    unsigned long acc = 0;
    for (int i = 1; i <= 1000; i++) acc += (unsigned long)i * 2654435761u;
    printf("arch=%s hash=%lu words=%d\n", arch_name(), acc & 0xffffffu, 1000);
    return 0;
}
