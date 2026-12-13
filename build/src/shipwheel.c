/* shipwheel.c - carry native Python packages to another CPU without emulation.
 *
 * A container's own files are copied onto the target CPU's base image when it is
 * shipped (`ship --arch=...`). Plain files and Python sources travel as they are,
 * but a compiled extension (numpy, torch, tensorflow: *.so, ELF for this CPU)
 * cannot run on another CPU. Those packages are not copied: for each target CPU
 * the same name==version is installed again from the official wheel built for
 * that CPU, by the container's own pip with --platform/--target. pip only
 * downloads and unzips the foreign wheel; no code of the other CPU runs here.
 *
 *   scan     - which pip packages in the container's own files contain ELF
 *   owned    - is a file part of such a package (then it is not copied)
 *   install  - fetch the target CPU's wheels into <variant rootfs>/<site-packages>
 */
#include "common.h"
#include "shipwheel.h"

#include <ctype.h>
#include <dirent.h>
#include <sys/mount.h>
#include <sys/wait.h>

#define PYW_MAX_DISTS 512

struct pyw_dist {
    char sp[PATH_MAX];      /* site-packages dir, relative to the rootfs */
    char name[128];
    char version[96];       /* full version, local label included: "2.5.1+cpu" */
    char label[32];         /* "cpu", "cu121", "rocm6.2"... or "" */
};

struct pyw {
    struct pyw_dist d[PYW_MAX_DISTS];
    int n;
    char **owned;           /* sorted rootfs-relative paths of those packages */
    size_t nowned, capowned;
};

static int is_elf(const char *path) {
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return 0;
    unsigned char h[4];
    ssize_t r = read(fd, h, sizeof h);
    close(fd);
    return r == 4 && h[0] == 0x7f && h[1] == 'E' && h[2] == 'L' && h[3] == 'F';
}

static int ends_with(const char *s, const char *suf) {
    size_t a = strlen(s), b = strlen(suf);
    return a >= b && strcmp(s + a - b, suf) == 0;
}

/* Join base + "/" + rel and fold "." / ".." (RECORD uses ../../../bin/x). */
static int norm_join(const char *base, const char *rel, char *out, size_t n) {
    char tmp[PATH_MAX * 2];
    if (rel[0] == '/') snprintf(tmp, sizeof tmp, "%s", rel + 1);
    else snprintf(tmp, sizeof tmp, "%s/%s", base, rel);
    char *parts[512];
    int np = 0;
    for (char *s = strtok(tmp, "/"); s; s = strtok(NULL, "/")) {
        if (!strcmp(s, ".")) continue;
        if (!strcmp(s, "..")) { if (np == 0) return -1; np--; continue; }
        if (np == 512) return -1;
        parts[np++] = s;
    }
    size_t o = 0;
    out[0] = 0;
    for (int i = 0; i < np; i++) {
        int w = snprintf(out + o, n - o, "%s%s", i ? "/" : "", parts[i]);
        if (w < 0 || (size_t)w >= n - o) return -1;
        o += (size_t)w;
    }
    return np ? 0 : -1;
}

static int owned_add(struct pyw *p, const char *rel) {
    if (p->nowned == p->capowned) {
        size_t cap = p->capowned ? p->capowned * 2 : 1024;
        char **nv = realloc(p->owned, cap * sizeof *nv);
        if (!nv) return -1;
        p->owned = nv;
        p->capowned = cap;
    }
    p->owned[p->nowned] = strdup(rel);
    if (!p->owned[p->nowned]) return -1;
    p->nowned++;
    return 0;
}

static int cmp_str(const void *a, const void *b) {
    return strcmp(*(char *const *)a, *(char *const *)b);
}

/* Only characters that can appear in a normalised PyPI name / public version:
 * the spec goes into a shell command line. */
static int spec_safe(const char *s) {
    if (!*s) return 0;
    for (; *s; s++)
        if (!isalnum((unsigned char)*s) && *s != '.' && *s != '-' && *s != '_' && *s != '!')
            return 0;
    return 1;
}

static void meta_field(const char *metadata, const char *key, char *out, size_t n) {
    out[0] = 0;
    FILE *f = fopen(metadata, "r");
    if (!f) return;
    char line[1024];
    size_t kl = strlen(key);
    while (fgets(line, sizeof line, f)) {
        if (line[0] == '\n' || line[0] == '\r') break;           /* end of headers */
        if (strncmp(line, key, kl) == 0 && line[kl] == ':') {
            char *v = line + kl + 1;
            while (*v == ' ') v++;
            v[strcspn(v, "\r\n")] = 0;
            snprintf(out, n, "%s", v);
            break;
        }
    }
    fclose(f);
}

/* One dist-info/RECORD: collect its files; keep the dist if any of them is ELF. */
static int scan_record(struct pyw *p, const char *rootfs, const char *record_rel) {
    char sp[PATH_MAX], di[PATH_MAX];
    snprintf(di, sizeof di, "%s", record_rel);
    char *s1 = strrchr(di, '/');                   /* .../x.dist-info/RECORD */
    if (!s1) return 0;
    *s1 = 0;
    snprintf(sp, sizeof sp, "%s", di);
    char *s2 = strrchr(sp, '/');                   /* .../site-packages */
    if (!s2) return 0;
    *s2 = 0;

    char rpath[PATH_MAX];
    if (fmt_path(rpath, sizeof rpath, "%s/%s", rootfs, record_rel) < 0) return 0;
    FILE *f = fopen(rpath, "r");
    if (!f) return 0;
    size_t first = p->nowned;
    int native = 0;
    char *line = NULL;
    size_t cap = 0;
    while (getline(&line, &cap, f) > 0) {
        char *path = line, *end;
        if (*path == '"') {                        /* "a,b.py",sha256=...,12 */
            path++;
            end = strchr(path, '"');
        } else {
            end = strchr(path, ',');
        }
        if (!end) continue;
        *end = 0;
        char rel[PATH_MAX], abs[PATH_MAX];
        if (norm_join(sp, path, rel, sizeof rel) < 0) continue;
        if (fmt_path(abs, sizeof abs, "%s/%s", rootfs, rel) < 0) continue;
        if (!native && is_elf(abs)) native = 1;
        /* Files outside site-packages (console scripts in bin/) are plain text
         * and keep travelling as they are. */
        size_t spl = strlen(sp);
        if (strncmp(rel, sp, spl) == 0 && rel[spl] == '/')
            if (owned_add(p, rel) < 0) { free(line); fclose(f); return -1; }
    }
    free(line);
    fclose(f);
    if (!native || p->n == PYW_MAX_DISTS) {         /* pure Python: drop again */
        while (p->nowned > first) free(p->owned[--p->nowned]);
        return 0;
    }
    struct pyw_dist *d = &p->d[p->n];
    char meta[PATH_MAX];
    fmt_path(meta, sizeof meta, "%s/%s/METADATA", rootfs, di);
    meta_field(meta, "Name", d->name, sizeof d->name);
    meta_field(meta, "Version", d->version, sizeof d->version);
    /* A local label (torch "2.15.0+cpu") names a build that is not on PyPI:
     * PyPI's plain 2.15.0 for x86_64 is the CUDA build (~900 MB, and it will
     * not import without the nvidia-* packages). Keep the label and ask the
     * index that publishes it (see pyw_install). */
    d->label[0] = 0;
    char *plus = strchr(d->version, '+');
    if (plus) {
        snprintf(d->label, sizeof d->label, "%s", plus + 1);
        *plus = 0;                                  /* check the parts apart */
    }
    snprintf(d->sp, sizeof d->sp, "%s", sp);
    int bad = !spec_safe(d->name) || !spec_safe(d->version) || (plus && !spec_safe(d->label));
    if (plus) *plus = '+';
    if (bad) {
        fprintf(stderr, "ship: cannot read the name/version of /%s\n", di);
        return -1;
    }
    p->n++;
    return 0;
}

struct pyw *pyw_scan(const char *rootfs, char *const *entries, size_t n) {
    struct pyw *p = calloc(1, sizeof *p);
    if (!p) return NULL;
    for (size_t i = 0; i < n; i++) {
        const char *e = entries[i];
        if (e[0] == 'D' || strlen(e) < 3) continue;
        const char *rel = e + 2;
        if (!ends_with(rel, ".dist-info/RECORD")) continue;
        if (strstr(rel, "/site-packages/") == NULL && strstr(rel, "/dist-packages/") == NULL) continue;
        if (scan_record(p, rootfs, rel) < 0) { pyw_free(p); return NULL; }
    }
    if (p->nowned > 1) qsort(p->owned, p->nowned, sizeof *p->owned, cmp_str);
    return p;
}

int pyw_count(const struct pyw *p) { return p ? p->n : 0; }

int pyw_owned(const struct pyw *p, const char *rel) {
    if (!p || !p->nowned) return 0;
    const char *key = rel;
    return bsearch(&key, p->owned, p->nowned, sizeof *p->owned, cmp_str) != NULL;
}

void pyw_free(struct pyw *p) {
    if (!p) return;
    for (size_t i = 0; i < p->nowned; i++) free(p->owned[i]);
    free(p->owned);
    free(p);
}

/* Highest GLIBC_2.N found in the target's libc.so.6, or 0 for musl / not found. */
static int target_glibc_minor(const char *aroot, const char *arch, int *musl) {
    char path[PATH_MAX];
    *musl = 0;
    if (fmt_path(path, sizeof path, "%s/lib/ld-musl-%s.so.1", aroot, arch) == 0 && access(path, F_OK) == 0) {
        *musl = 1;
        return 0;
    }
    static const char *const cand[] = {
        "lib/%s-linux-gnu/libc.so.6", "usr/lib/%s-linux-gnu/libc.so.6",
        "lib64/libc.so.6", "lib/libc.so.6", "usr/lib64/libc.so.6", "usr/lib/libc.so.6",
    };
    for (size_t i = 0; i < sizeof cand / sizeof cand[0]; i++) {
        char rel[256];
        snprintf(rel, sizeof rel, cand[i], arch);
        if (fmt_path(path, sizeof path, "%s/%s", aroot, rel) < 0) continue;
        FILE *f = fopen(path, "rb");
        if (!f) continue;
        int best = 0;
        static char buf[1 << 16];
        size_t r, keep = 0;
        while ((r = fread(buf + keep, 1, sizeof buf - keep, f)) > 0) {
            size_t len = keep + r;
            for (size_t k = 0; k + 9 < len; k++) {
                if (memcmp(buf + k, "GLIBC_2.", 8) == 0 && isdigit((unsigned char)buf[k + 8])) {
                    int v = atoi(buf + k + 8);
                    if (v > best && v < 100) best = v;
                }
            }
            keep = len < 16 ? len : 16;
            memmove(buf, buf + len - keep, keep);
        }
        fclose(f);
        if (best) return best;
    }
    return 0;
}

/* Run a shell script chrooted in the container's rootfs, as `build` runs RUN:
 * private mount namespace, /proc, the host's /dev and DNS. The container's own
 * python/pip run (this machine's CPU); they only download and unpack. */
static int run_chroot(const char *rootfs, const char *script) {
    char rcf[PATH_MAX];
    int created = 0;
    if (fmt_path(rcf, sizeof rcf, "%s/etc/resolv.conf", rootfs) == 0 && access(rcf, F_OK) != 0) {
        int fd = open(rcf, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0644);
        if (fd >= 0) { close(fd); created = 1; }
    }
    pid_t pid = fork();
    if (pid < 0) { if (created) unlink(rcf); return -1; }
    if (pid == 0) {
        if (unshare(CLONE_NEWNS) < 0) {
            fprintf(stderr, "ship: unshare: %s (needs root)\n", strerror(errno));
            _exit(125);
        }
        mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL);
        char pth[PATH_MAX], dv[PATH_MAX];
        fmt_path(pth, sizeof pth, "%s/proc", rootfs);
        fmt_path(dv, sizeof dv, "%s/dev", rootfs);
        mkdir(pth, 0555);
        mkdir(dv, 0755);
        if (mount("proc", pth, "proc", 0, NULL) < 0 && errno != EBUSY) _exit(125);
        if (mount("/dev", dv, NULL, MS_BIND | MS_REC, NULL) < 0) _exit(125);
        mount("/etc/resolv.conf", rcf, NULL, MS_BIND, NULL);
        if (chroot(rootfs) < 0 || chdir("/") < 0) _exit(125);
        setenv("PATH", "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin", 1);
        setenv("HOME", "/tmp", 1);
        setenv("PIP_ROOT_USER_ACTION", "ignore", 1);   /* older pip ignores it */
        execl("/bin/sh", "/bin/sh", "-c", script, (char *)NULL);
        _exit(127);
    }
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    if (created) unlink(rcf);
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

int pyw_install(const struct pyw *p, const char *rootfs, const char *arch, const char *aroot) {
    if (!p || !p->n) return 0;
    int musl = 0;
    int glibc = target_glibc_minor(aroot, arch, &musl);
    if (!musl && !glibc) {
        fprintf(stderr, "ship: cannot tell which libc the %s base uses\n", arch);
        return -1;
    }
    /* Every wheel platform tag the target can load, newest last. */
    char plats[4096];
    size_t o = 0;
    plats[0] = 0;
    if (musl) {
        o += (size_t)snprintf(plats + o, sizeof plats - o,
                              " --platform musllinux_1_1_%s --platform musllinux_1_2_%s", arch, arch);
    } else {
        o += (size_t)snprintf(plats + o, sizeof plats - o, " --platform manylinux2014_%s", arch);
        for (int m = 17; m <= glibc && o < sizeof plats - 64; m++)
            o += (size_t)snprintf(plats + o, sizeof plats - o, " --platform manylinux_2_%d_%s", m, arch);
    }

    int done = 0;
    for (int i = 0; i < p->n; i++) {
        /* one pip run per site-packages directory */
        int seen = 0;
        for (int j = 0; j < i; j++) if (!strcmp(p->d[j].sp, p->d[i].sp)) seen = 1;
        if (seen) continue;
        char specs[16384];
        size_t so = 0;
        specs[0] = 0;
        int cnt = 0;
        for (int j = i; j < p->n; j++) {
            if (strcmp(p->d[j].sp, p->d[i].sp)) continue;
            int w = snprintf(specs + so, sizeof specs - so, " %s==%s", p->d[j].name, p->d[j].version);
            if (w < 0 || (size_t)w >= sizeof specs - so) return -1;
            so += (size_t)w;
            cnt++;
        }
        /* Labelled builds come from the index that publishes them. PyTorch's
         * labels (cpu, cu124, rocm6.2, xpu) map to download.pytorch.org/whl/<label>;
         * any other label is left to the container's own pip.conf. */
        char idx[1024];
        size_t io = 0;
        idx[0] = 0;
        for (int j = i; j < p->n; j++) {
            const char *l = p->d[j].label;
            if (strcmp(p->d[j].sp, p->d[i].sp) || !l[0]) continue;
            int torch = !strcmp(l, "cpu") || !strcmp(l, "xpu") ||
                        (l[0] == 'c' && l[1] == 'u' && isdigit((unsigned char)l[2])) ||
                        !strncmp(l, "rocm", 4);
            if (!torch) continue;
            char one[128];
            snprintf(one, sizeof one, " --extra-index-url https://download.pytorch.org/whl/%s", l);
            if (strstr(idx, one) || io + strlen(one) + 1 >= sizeof idx) continue;
            io += (size_t)snprintf(idx + io, sizeof idx - io, "%s", one);
        }
        printf("ship: %-8s fetching %d native Python package%s built for %s:%s\n",
               arch, cnt, cnt == 1 ? "" : "s", arch, specs);
        fflush(stdout);

        char tdir_in[64], tdir[PATH_MAX];
        snprintf(tdir_in, sizeof tdir_in, "/tmp/.mc-ship-wheels-%s-%d", arch, (int)getpid());
        if (fmt_path(tdir, sizeof tdir, "%s%s", rootfs, tdir_in) < 0) return -1;
        char script[24576];
        int w = snprintf(script, sizeof script,
            "PY=$(command -v python3 || command -v python) || { echo 'ship: no python in the container' >&2; exit 3; }\n"
            "\"$PY\" -m pip --version >/dev/null 2>&1 || { echo 'ship: no pip in the container (pip is needed to fetch %s wheels)' >&2; exit 4; }\n"
            "PV=$(\"$PY\" -c 'import sys; print(\"%%d%%d\" %% sys.version_info[:2])')\n"
            "rm -rf %s\n"
            "exec \"$PY\" -m pip install --quiet --no-deps --only-binary=:all: --no-cache-dir "
            "--disable-pip-version-check --no-input --no-compile --target %s "
            "--implementation cp --python-version \"$PV\" --abi \"cp$PV\" --abi abi3 --abi none%s%s%s\n",
            arch, tdir_in, tdir_in, idx, plats, specs);
        if (w < 0 || (size_t)w >= sizeof script) return -1;
        int rc = run_chroot(rootfs, script);
        if (rc != 0) {
            fprintf(stderr, "ship: could not fetch the %s wheels (pip exit %d). Each package above needs a\n"
                            "      wheel for %s (%s) on its index; one without it must be built on a %s machine.\n",
                    arch, rc, arch, musl ? "musl" : "glibc", arch);
            char *const rm[] = { "/usr/bin/rm", "-rf", tdir, NULL };
            run_wait(rm);
            return -1;
        }
        /* bin/ from --target holds console scripts made for this tree: the
         * container's own (text) copies already travel with it. */
        char tbin[PATH_MAX], dst[PATH_MAX], src[PATH_MAX];
        fmt_path(tbin, sizeof tbin, "%s/bin", tdir);
        char *const rmb[] = { "/usr/bin/rm", "-rf", tbin, NULL };
        run_wait(rmb);
        if (fmt_path(dst, sizeof dst, "%s/%s", aroot, p->d[i].sp) < 0 ||
            fmt_path(src, sizeof src, "%s/.", tdir) < 0) return -1;
        char *const mk[] = { "/usr/bin/mkdir", "-p", dst, NULL };
        char *const cp[] = { "/usr/bin/cp", "-a", src, dst, NULL };
        int crc = run_wait(mk) == 0 ? run_wait(cp) : -1;
        char *const rm[] = { "/usr/bin/rm", "-rf", tdir, NULL };
        run_wait(rm);
        if (crc != 0) {
            fprintf(stderr, "ship: cannot place the %s wheels in /%s\n", arch, p->d[i].sp);
            return -1;
        }
        done += cnt;
    }
    return done;
}
