/* shipwheel.h - native Python packages across CPUs for `ship --arch` (shipwheel.c) */
#ifndef MC_SHIPWHEEL_H
#define MC_SHIPWHEEL_H

#include <stddef.h>

struct pyw;

/* entries: the delta list ("A path", "M path", "D path"), paths relative to rootfs.
 * Returns NULL on error; an empty plan when nothing native was pip-installed. */
struct pyw *pyw_scan(const char *rootfs, char *const *entries, size_t n);
int pyw_count(const struct pyw *p);
/* 1 if rootfs-relative path belongs to a native package (fetched per CPU instead). */
int pyw_owned(const struct pyw *p, const char *rel);
/* Install the plan's packages for `arch` into aroot. Returns packages placed, -1 on error. */
int pyw_install(const struct pyw *p, const char *rootfs, const char *arch, const char *aroot);
void pyw_free(struct pyw *p);

#endif
