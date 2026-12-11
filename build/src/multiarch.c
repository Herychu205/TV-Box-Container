/* multiarch.c — export mot image cho nhieu kien truc (v2.1).
 *
 * Y tuong: image build giu `base=<ref>` + `delta` (A/M/D so voi rootfs base).
 * Khi export --arch=T khac arch cua image, ta chi:
 *   1. lay base T (co san trong store, hoac pull dung platform vao store tam),
 *   2. copy rootfs base T,
 *   3. ap delta A/M, xoa D,
 * => rootfs T = base T + dung phan app da thay doi. Khong qemu, khong container
 * trung gian, khong temp image trong store chinh.
 *
 * Bundle ngoai: multiarch.json + <arch>.tar (moi file la bundle ship binh thuong).
 * Import tren may dich tu chon bien the theo MC_ARCH (ship.c da lam san).
 */
#include "common.h"

#define MAX_VARIANTS 16

struct variant {
    char arch[BUF_SIZE_SMALL];
    char path[PATH_MAX];
};

struct delta_ent {
    char op; /* 'A' | 'M' | 'D' */
    char *path; /* relative to rootfs, no leading '/' */
};

struct delta_list {
    struct delta_ent *v;
    size_t n, cap;
};

/* ---- shell helpers ---------------------------------------------------- */

static int mkdir_p(const char *p) {
    char *const a[] = { "/usr/bin/mkdir", "-p", (char *)p, NULL };
    return run_wait(a) == 0 ? 0 : -1;
}

static int rm_rf(const char *p) {
    char *const a[] = { "/usr/bin/rm", "-rf", (char *)p, NULL };
    return run_wait(a) == 0 ? 0 : -1;
}

static int cp_a(const char *src, const char *dst) {
    char *const a[] = { "/usr/bin/cp", "-a", "--", (char *)src, (char *)dst, NULL };
    return run_wait(a) == 0 ? 0 : -1;
}

static int cp_a_contents(const char *src, const char *dst) {
    char s[PATH_MAX];
    if (fmt_path(s, sizeof s, "%s/.", src) < 0) return -1;
    return cp_a(s, dst);
}

static int join(char *out, size_t n, const char *root, const char *rel) {
    if (fmt_path(out, n, "%s/%s", root, rel) < 0) return -1;
    return 0;
}

static int ensure_parent(const char *dst) {
    char parent[PATH_MAX];
    if (fmt_path(parent, sizeof parent, "%s", dst) < 0) return -1;
    char *s = strrchr(parent, '/');
    if (!s || s == parent) return 0;
    *s = 0;
    if (access(parent, F_OK) == 0) return 0;
    return mkdir_p(parent);
}

/* ---- arch + ELF ------------------------------------------------------- */

static void arch_norm(const char *in, char *out, size_t n) {
    const char *s = strchr(in, '/');
    s = s ? s + 1 : in;
    if (!strcmp(s, "amd64") || !strcmp(s, "x86_64") || !strcmp(s, "x86-64")) s = "x86_64";
    else if (!strcmp(s, "arm64") || !strcmp(s, "aarch64")) s = "aarch64";
    else if (!strcmp(s, "arm") || !strcmp(s, "armv7l") || !strcmp(s, "armv7")) s = "armv7l";
    else if (!strcmp(s, "386") || !strcmp(s, "i386") || !strcmp(s, "x86")) s = "i386";
    snprintf(out, n, "%s", s);
}

static const char *oci_arch(const char *a) {
    if (!strcmp(a, "x86_64")) return "amd64";
    if (!strcmp(a, "aarch64")) return "arm64";
    if (!strcmp(a, "armv7l")) return "arm";
    if (!strcmp(a, "i386")) return "386";
    return a;
}

/* Read e_machine; return 0 and set out if the file is ELF. */
static int elf_machine(const char *path, char *out, size_t n) {
    unsigned char b[20];
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 1;
    ssize_t r = read(fd, b, sizeof b);
    close(fd);
    if (r < (ssize_t)sizeof b) return 1;
    if (b[0] != 0x7f || b[1] != 'E' || b[2] != 'L' || b[3] != 'F') return 1;
    unsigned m;
    if (b[5] == 2) m = ((unsigned)b[18] << 8) | b[19];
    else m = b[18] | ((unsigned)b[19] << 8);
    const char *s = NULL;
    switch (m) {
    case 62: s = "x86_64"; break;
    case 183: s = "aarch64"; break;
    case 40: s = "armv7l"; break;
    case 243: s = "riscv64"; break;
    case 3: s = "i386"; break;
    default: break;
    }
    if (s) snprintf(out, n, "%s", s);
    else snprintf(out, n, "unknown-%u", m);
    return 0;
}

/* ---- delta list ------------------------------------------------------- */

static int dl_add(struct delta_list *dl, char op, const char *path) {
    if (dl->n == dl->cap) {
        size_t nc = dl->cap ? dl->cap * 2 : 64;
        struct delta_ent *nv = realloc(dl->v, nc * sizeof *nv);
        if (!nv) return -1;
        dl->v = nv;
        dl->cap = nc;
    }
    char *p = strdup(path);
    if (!p) return -1;
    dl->v[dl->n].op = op;
    dl->v[dl->n].path = p;
    dl->n++;
    return 0;
}

static void dl_free(struct delta_list *dl) {
    for (size_t i = 0; i < dl->n; i++) free(dl->v[i].path);
    free(dl->v);
    dl->v = NULL;
    dl->n = dl->cap = 0;
}

static int dent_cmp(const void *a, const void *b) {
    const struct delta_ent *x = a, *y = b;
    return strcmp(x->path, y->path);
}

static void dl_sort(struct delta_list *dl) {
    if (dl->n > 1) qsort(dl->v, dl->n, sizeof dl->v[0], dent_cmp);
}

static struct delta_ent *dent_find(struct delta_list *dl, const char *path) {
    size_t lo = 0, hi = dl->n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int c = strcmp(path, dl->v[mid].path);
        if (c == 0) return &dl->v[mid];
        if (c < 0) hi = mid;
        else lo = mid + 1;
    }
    return NULL;
}

static int rel_ok(const char *p) {
    if (!p[0] || p[0] == '/') return 0;
    const char *s = p;
    for (;;) {
        const char *e = strchr(s, '/');
        size_t l = e ? (size_t)(e - s) : strlen(s);
        if (l == 0) return 0;
        if ((l == 1 && s[0] == '.') || (l == 2 && s[0] == '.' && s[1] == '.')) return 0;
        if (!e) break;
        s = e + 1;
    }
    return 1;
}

/* 0 = read, 1 = no delta file, -1 = malformed */
static int delta_read(const char *srcdir, struct delta_list *dl) {
    char path[PATH_MAX];
    if (fmt_path(path, sizeof path, "%s/delta", srcdir) < 0) return -1;
    FILE *f = fopen(path, "r");
    if (!f) return errno == ENOENT ? 1 : -1;
    char line[BUF_SIZE_JSON];
    int rc = 0;
    while (fgets(line, sizeof line, f)) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        size_t l = strlen(line);
        if (l == 0) continue;
        if (l < 3 || line[1] != ' ' || (line[0] != 'A' && line[0] != 'M' && line[0] != 'D') ||
            !rel_ok(line + 2)) { rc = -1; break; }
        if (dl_add(dl, line[0], line + 2) < 0) { rc = -1; break; }
    }
    fclose(f);
    if (rc < 0) { dl_free(dl); return -1; }
    dl_sort(dl);
    return 0;
}

static int delta_write(struct delta_list *dl, const char *path) {
    FILE *f = fopen(path, "w");
    if (!f) return -1;
    int rc = 0;
    for (size_t i = 0; i < dl->n; i++)
        if (fprintf(f, "%c %s\n", dl->v[i].op, dl->v[i].path) < 0) { rc = -1; break; }
    if (fclose(f) != 0) rc = -1;
    return rc;
}

/* ---- meta helpers ----------------------------------------------------- */

static int meta_get(const char *dir, const char *key, char *out, size_t n) {
    char path[PATH_MAX], line[BUF_SIZE_MEDIUM];
    if (fmt_path(path, sizeof path, "%s/meta", dir) < 0) return -1;
    out[0] = 0;
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    size_t kl = strlen(key);
    while (fgets(line, sizeof line, f)) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        if (strncmp(line, key, kl) == 0 && line[kl] == '=') {
            snprintf(out, n, "%s", line + kl + 1);
            break;
        }
    }
    fclose(f);
    return out[0] ? 0 : -1;
}

static int dir_arch(const char *dir, char *out, size_t n) {
    return meta_get(dir, "arch", out, n);
}

/* img.c keys by the last component, replacing ':' '/' '@' with '-'. */
static void store_name(const char *ref, char *out, size_t n) {
    img_store_name(ref, out, n);
}

static int image_dir(const char *image, char *out, size_t n) {
    char dir[PATH_MAX], meta[PATH_MAX];
    char name[BUF_SIZE_MEDIUM];
    store_name(image, name, sizeof name);
    if (fmt_path(dir, sizeof dir, "%s/images/%s", img_base(), name) < 0) return -1;
    if (fmt_path(meta, sizeof meta, "%s/meta", dir) < 0) return -1;
    if (access(meta, R_OK) != 0) return -1;
    if (fmt_path(out, n, "%s", dir) < 0) return -1;
    return 0;
}

static int find_local_base(const char *ref, const char *arch, char *rootfs, size_t n) {
    char name[BUF_SIZE_MEDIUM], dir[PATH_MAX], a[BUF_SIZE_SMALL];
    store_name(ref, name, sizeof name);
    if (fmt_path(dir, sizeof dir, "%s/images/%s", img_base(), name) < 0) return 0;
    if (dir_arch(dir, a, sizeof a) < 0 || strcmp(a, arch) != 0) return 0;
    if (fmt_path(rootfs, n, "%s/rootfs", dir) < 0) return 0;
    return access(rootfs, F_OK) == 0;
}

/* Lay rootfs base cho arch dich: store chinh neu co, khong thi pull vao store tam. */
static int target_base(const char *ref, const char *target, const char *store,
                       char *rootfs, size_t n) {
    if (find_local_base(ref, target, rootfs, n)) return 0;

    char lname[BUF_SIZE_MEDIUM], ldir[PATH_MAX], larch[BUF_SIZE_SMALL];
    store_name(ref, lname, sizeof lname);
    fmt_path(ldir, sizeof ldir, "%s/images/%s", img_base(), lname);
    if (dir_arch(ldir, larch, sizeof larch) == 0 && strcmp(larch, target) != 0)
        fprintf(stderr, "export: base '%s' on this machine is %s, need %s\n",
                ref, larch, target);

    /* A container records its image by store name ("alpine-3.19"); the registry
     * needs the ref it was pulled as ("alpine:3.19"), kept as tag= in the meta.
     * Without this, "alpine-3.19" was sent as library/alpine-3.19 -> HTTP 401. */
    char pull_ref[BUF_SIZE_MEDIUM];
    snprintf(pull_ref, sizeof pull_ref, "%s", ref);
    {
        char tag[BUF_SIZE_MEDIUM];
        if (meta_get(ldir, "tag", tag, sizeof tag) == 0 && (strchr(tag, ':') || strchr(tag, '/')))
            snprintf(pull_ref, sizeof pull_ref, "%s", tag);
    }
    ref = pull_ref;

    int registry = strchr(ref, ':') || strchr(ref, '/') || strchr(ref, '.');
    if (!registry) {
        fprintf(stderr, "export: base '%s' has no %s variant (this machine is %s); "
                "add --base=<image %s> or rebuild the base\n",
                ref, target, MC_ARCH, target);
        return -1;
    }

    if (mkdir_p(store) < 0) return -1;

    char old[PATH_MAX] = "";
    const char *env = getenv("MC_IMG_BASE");
    int had = env && *env;
    if (had) snprintf(old, sizeof old, "%s", env);
    if (setenv("MC_IMG_BASE", store, 1) < 0) return -1;
    char plat[BUF_SIZE_SMALL];
    snprintf(plat, sizeof plat, "linux/%s", oci_arch(target));
    int prc = do_pull_registry(ref, plat);
    if (had) setenv("MC_IMG_BASE", old, 1);
    else unsetenv("MC_IMG_BASE");
    if (prc != 0) {
        fprintf(stderr, "export: cannot download the %s variant of base '%s' (this machine is %s); "
                "check the network and try again\n",
                target, ref, MC_ARCH);
        return -1;
    }

    char name[BUF_SIZE_MEDIUM], dir[PATH_MAX], a[BUF_SIZE_SMALL];
    store_name(ref, name, sizeof name);
    if (fmt_path(dir, sizeof dir, "%s/images/%s", store, name) < 0) return -1;
    if (dir_arch(dir, a, sizeof a) < 0 || strcmp(a, target) != 0) {
        fprintf(stderr, "export: after pull base '%s' is %s, need %s; "
                "check --base, or pull --platform=linux/%s\n",
                ref, a, target, target);
        return -1;
    }
    if (fmt_path(rootfs, n, "%s/rootfs", dir) < 0) return -1;
    if (access(rootfs, F_OK) != 0) {
        fprintf(stderr, "export: base '%s' has no rootfs\n", ref);
        return -1;
    }
    printf("export: base %s (%s) -> temp rootfs\n", ref, target);
    return 0;
}

/* Public: a rootfs of 'ref' for 'arch'. The native arch comes from the real
 * store; another arch is pulled once into /var/tmp/mc-base-<arch> and reused. */
int mc_base_for_arch(const char *ref, const char *arch, char *rootfs, size_t n) {
    if (!arch || !*arch) return -1;
    if (strcmp(arch, MC_ARCH) == 0) {
        char name[BUF_SIZE_MEDIUM], dir[PATH_MAX];
        store_name(ref, name, sizeof name);
        if (fmt_path(dir, sizeof dir, "%s/images/%s/rootfs", img_base(), name) < 0) return -1;
        if (access(dir, F_OK) != 0) return -1;
        snprintf(rootfs, n, "%s", dir);
        return 0;
    }
    char store[PATH_MAX];
    if (fmt_path(store, sizeof store, "/var/tmp/mc-base-%s", arch) < 0) return -1;
    return target_base(ref, arch, store, rootfs, n);
}

/* ---- delta apply ------------------------------------------------------ */

static int dent_skipped(struct delta_list *dl, const struct delta_ent *e,
                        const char *srcroot, int is_delete) {
    char parent[PATH_MAX];
    if (fmt_path(parent, sizeof parent, "%s", e->path) < 0) return 0;
    char *s = strrchr(parent, '/');
    if (!s) return 0;
    *s = 0;
    struct delta_ent *p = dent_find(dl, parent);
    if (!p) return 0;
    if (is_delete) return p->op == 'D';
    if (p->op != 'A') return 0;
    char full[PATH_MAX];
    struct stat st;
    if (join(full, sizeof full, srcroot, parent) < 0) return 0;
    return lstat(full, &st) == 0 && S_ISDIR(st.st_mode);
}

static int apply_one(const char *srcroot, const char *dstroot, const struct delta_ent *e) {
    char src[PATH_MAX], dst[PATH_MAX];
    if (join(src, sizeof src, srcroot, e->path) < 0 ||
        join(dst, sizeof dst, dstroot, e->path) < 0) return -1;
    struct stat st;
    if (lstat(src, &st) < 0) {
        fprintf(stderr, "export: delta is missing a source file: %s\n", e->path);
        return -1;
    }
    if (e->op == 'M' && S_ISDIR(st.st_mode)) {
        if (mkdir_p(dst) < 0) return -1;
        return 0;
    }
    if (rm_rf(dst) < 0) return -1;
    if (ensure_parent(dst) < 0 || cp_a(src, dst) < 0) {
        fprintf(stderr, "export: cannot apply the delta to %s\n", e->path);
        return -1;
    }
    return 0;
}

static int apply_delta(const char *srcroot, const char *dstroot, struct delta_list *dl,
                       int deletes, int metadata) {
    if (deletes) {
        for (size_t i = 0; i < dl->n; i++) {
            struct delta_ent *e = &dl->v[i];
            if (e->op != 'D' || dent_skipped(dl, e, srcroot, 1)) continue;
            char dst[PATH_MAX];
            if (join(dst, sizeof dst, dstroot, e->path) < 0 || rm_rf(dst) < 0) return -1;
        }
    }
    for (size_t i = 0; i < dl->n; i++) {
        struct delta_ent *e = &dl->v[i];
        if (e->op == 'D' || dent_skipped(dl, e, srcroot, 0)) continue;
        if (apply_one(srcroot, dstroot, e) < 0) return -1;
    }
    if (metadata) {
        for (size_t i = 0; i < dl->n; i++) {
            struct delta_ent *e = &dl->v[i];
            if (e->op != 'M' || dent_skipped(dl, e, srcroot, 0)) continue;
            char src[PATH_MAX], dst[PATH_MAX];
            struct stat st;
            if (join(src, sizeof src, srcroot, e->path) < 0 ||
                join(dst, sizeof dst, dstroot, e->path) < 0) return -1;
            if (lstat(src, &st) < 0 || !S_ISDIR(st.st_mode)) continue;
            if (chmod(dst, st.st_mode & 07777) < 0) return -1;
            if (lchown(dst, st.st_uid, st.st_gid) < 0) return -1;
            struct timespec ts[2] = { st.st_atim, st.st_mtim };
            (void)utimensat(AT_FDCWD, dst, ts, AT_SYMLINK_NOFOLLOW);
        }
    }
    return 0;
}

/* ---- guard: khong cho mang ELF native cua may build sang arch khac ----- */

static int guard_native(const char *srcroot, struct delta_list *dl, const char *target) {
    for (size_t i = 0; i < dl->n; i++) {
        struct delta_ent *e = &dl->v[i];
        if (e->op == 'D') continue;
        char full[PATH_MAX], a[BUF_SIZE_SMALL];
        struct stat st;
        if (join(full, sizeof full, srcroot, e->path) < 0) return -1;
        if (lstat(full, &st) < 0 || !S_ISREG(st.st_mode)) continue;
        if (elf_machine(full, a, sizeof a) != 0) continue;
        if (strcmp(a, target) != 0) {
            fprintf(stderr, "cannot normalize: /%s contains ELF %s (need %s)\n",
                    e->path, a, target);
            return -1;
        }
    }
    return 0;
}

/* ---- sinh delta khi image khong co file delta (save/load, load tay) ---- */

struct collect_ctx {
    struct delta_list *dl;
    int err;
};

static int collect_all(char op, const char *path, void *vctx) {
    struct collect_ctx *c = vctx;
    if (dl_add(c->dl, op, path) < 0) { c->err = 1; return -1; }
    return 0;
}

static int build_exact_delta(const char *base_rootfs, const char *src_rootfs,
                             struct delta_list *dl) {
    struct mc_manifest *mb = NULL, *ms = NULL;
    if (mc_manifest_build(base_rootfs, &mb) < 0 ||
        mc_manifest_build(src_rootfs, &ms) < 0) {
        mc_manifest_free(mb);
        mc_manifest_free(ms);
        fprintf(stderr, "export: cannot read the rootfs to compute a delta\n");
        return -1;
    }
    struct collect_ctx c = { .dl = dl, .err = 0 };
    int rc = mc_manifest_diff(mb, ms, collect_all, &c);
    mc_manifest_free(mb);
    mc_manifest_free(ms);
    if (rc < 0 || c.err) { dl_free(dl); return -1; }
    dl_sort(dl);
    return 0;
}

struct fallback_ctx {
    const char *srcroot;
    const char *target;
    const struct mc_manifest *baseman;
    struct delta_list *dl;
    int err;
};

static int fallback_emit(char op, const char *path, void *vctx) {
    struct fallback_ctx *c = vctx;
    if (op == 'D') return 0; /* khong biet day la file app hay cua base: bo qua */
    char full[PATH_MAX], a[BUF_SIZE_SMALL];
    struct stat st;
    if (join(full, sizeof full, c->srcroot, path) < 0) return -1;
    if (lstat(full, &st) == 0 && S_ISREG(st.st_mode) &&
        elf_machine(full, a, sizeof a) == 0 && strcmp(a, c->target) != 0) {
        if (mc_manifest_has(c->baseman, path)) return 0; /* base T cung cap */
        fprintf(stderr, "cannot normalize: /%s contains ELF %s (need %s)\n",
                path, a, c->target);
        c->err = 1;
        return -1;
    }
    if (dl_add(c->dl, op, path) < 0) { c->err = 1; return -1; }
    return 0;
}

static int build_fallback_delta(const char *target_rootfs, const char *srcroot,
                                const char *target, struct delta_list *dl) {
    struct mc_manifest *mb = NULL, *ms = NULL;
    if (mc_manifest_build(target_rootfs, &mb) < 0 ||
        mc_manifest_build(srcroot, &ms) < 0) {
        mc_manifest_free(mb);
        mc_manifest_free(ms);
        return -1;
    }
    struct fallback_ctx c = { .srcroot = srcroot, .target = target,
                              .baseman = mb, .dl = dl, .err = 0 };
    int rc = mc_manifest_diff(mb, ms, fallback_emit, &c);
    mc_manifest_free(mb);
    mc_manifest_free(ms);
    if (rc < 0 || c.err) { dl_free(dl); return -1; }
    dl_sort(dl);
    printf("export: warning: image has no delta, falling back to a best-effort diff\n");
    return 0;
}

/* ---- tao bien the da normalize ---------------------------------------- */

static int copy_aux(const char *srcdir, const char *vdir) {
    const char *aux[] = { "argv", "env", "config.json" };
    for (size_t i = 0; i < sizeof aux / sizeof aux[0]; i++) {
        char s[PATH_MAX], d[PATH_MAX];
        if (fmt_path(s, sizeof s, "%s/%s", srcdir, aux[i]) < 0 ||
            fmt_path(d, sizeof d, "%s/%s", vdir, aux[i]) < 0) return -1;
        if (access(s, R_OK) == 0 && cp_a(s, d) < 0) return -1;
    }
    return 0;
}

static int write_variant_meta(const char *srcdir, const char *vdir, const char *common,
                              const char *target, const char *base_ref) {
    char tag[BUF_SIZE_MEDIUM] = "";
    char meta[PATH_MAX], buf[BUF_SIZE_JSON];
    meta_get(srcdir, "tag", tag, sizeof tag);
    if (fmt_path(meta, sizeof meta, "%s/meta", vdir) < 0) return -1;
    snprintf(buf, sizeof buf,
             "name=%s\ntag=%s\narch=%s\nlayers=1\nbuilt=%ld\nbase=%s\n",
             common, tag[0] ? tag : common, target, (long)time(NULL), base_ref);
    write_file(meta, buf);
    return 0;
}

static int normalize_image(const char *image, const char *target, const char *base_opt,
                           const char *base_store, const char *stage, int idx,
                           const char *common, char *variant, size_t vn) {
    char srcdir[PATH_MAX], sarch[BUF_SIZE_SMALL];
    if (image_dir(image, srcdir, sizeof srcdir) < 0 ||
        dir_arch(srcdir, sarch, sizeof sarch) < 0) {
        fprintf(stderr, "no such image '%s'\n", image);
        return 1;
    }

    char base_ref[PATH_MAX] = "";
    if (base_opt && *base_opt) snprintf(base_ref, sizeof base_ref, "%s", base_opt);
    else if (meta_get(srcdir, "base", base_ref, sizeof base_ref) < 0) base_ref[0] = 0;
    if (!base_ref[0]) {
        fprintf(stderr, "export: can not normalize without base; add --base=REF\n");
        return 1;
    }

    char srcroot[PATH_MAX];
    if (fmt_path(srcroot, sizeof srcroot, "%s/rootfs", srcdir) < 0) return 1;

    struct delta_list dl = {0};
    int have_delta = 0;
    int dr = delta_read(srcdir, &dl);
    char base_rootfs[PATH_MAX];

    if (dr < 0) {
        fprintf(stderr, "export: delta of '%s' is broken\n", image);
        return 1;
    }
    if (dr == 0) {
        if (guard_native(srcroot, &dl, target) < 0) { dl_free(&dl); return 1; }
        if (target_base(base_ref, target, base_store, base_rootfs, sizeof base_rootfs) < 0) {
            dl_free(&dl);
            return 1;
        }
        have_delta = 1;
    } else {
        char sbase[PATH_MAX];
        if (find_local_base(base_ref, sarch, sbase, sizeof sbase)) {
            if (build_exact_delta(sbase, srcroot, &dl) < 0) return 1;
            if (guard_native(srcroot, &dl, target) < 0) { dl_free(&dl); return 1; }
            if (target_base(base_ref, target, base_store, base_rootfs, sizeof base_rootfs) < 0) {
                dl_free(&dl);
                return 1;
            }
            have_delta = 1;
        } else {
            if (target_base(base_ref, target, base_store, base_rootfs, sizeof base_rootfs) < 0)
                return 1;
            if (build_fallback_delta(base_rootfs, srcroot, target, &dl) < 0) return 1;
            have_delta = 0;
        }
    }

    char vdir[PATH_MAX], rootfs[PATH_MAX];
    if (fmt_path(vdir, sizeof vdir, "%s/img-%d", stage, idx) < 0) { dl_free(&dl); return 1; }
    if (fmt_path(rootfs, sizeof rootfs, "%s/rootfs", vdir) < 0) { dl_free(&dl); return 1; }
    if (mkdir_p(vdir) < 0 || mkdir_p(rootfs) < 0) { dl_free(&dl); return 1; }
    if (cp_a_contents(base_rootfs, rootfs) < 0) {
        fprintf(stderr, "export: cannot copy the base rootfs\n");
        dl_free(&dl);
        return 1;
    }
    if (apply_delta(srcroot, rootfs, &dl, have_delta ? 1 : 0, 1) < 0) {
        dl_free(&dl);
        return 1;
    }
    if (copy_aux(srcdir, vdir) < 0 ||
        write_variant_meta(srcdir, vdir, common, target, base_ref) < 0) {
        dl_free(&dl);
        return 1;
    }
    if (have_delta) {
        char dp[PATH_MAX];
        if (fmt_path(dp, sizeof dp, "%s/delta", vdir) < 0 ||
            delta_write(&dl, dp) < 0) {
            dl_free(&dl);
            return 1;
        }
    }

    if (fmt_path(variant, vn, "%s/%s.tar", stage, target) < 0) { dl_free(&dl); return 1; }
    if (export_image_dir(vdir, image, variant, common, 0) != 0) { dl_free(&dl); return 1; }
    /* vdir la rootfs staging da duoc dong vao <target>.tar; khong de no nam
     * trong stage, neu khong pack_multi se tar ca rootfs nay lan nua. */
    (void)rm_rf(vdir);
    printf("export: %s (%s) + delta -> %s (base %s)\n", image, sarch, target, base_ref);
    dl_free(&dl);
    return 0;
}

/* ---- dong goi bundle ngoai -------------------------------------------- */

static int write_sidecar(const char *out) {
    char sumf[PATH_MAX], sline[BUF_SIZE_LARGE], base[PATH_MAX], buf[BUF_SIZE_XLARGE];
    if (fmt_path(sumf, sizeof sumf, "%s.sha256", out) < 0) return -1;
    char *const sh[] = { "/usr/bin/sha256sum", (char *)out, NULL };
    if (run_capture(sh, buf, sizeof buf) != 0 || strlen(buf) < 64) return -1;
    char hex[65];
    memcpy(hex, buf, 64);
    hex[64] = 0;
    snprintf(base, sizeof base, "%s", out);
    const char *bn = strrchr(base, '/');
    bn = bn ? bn + 1 : base;
    if (fmt_path(sline, sizeof sline, "%s %s\n", hex, bn) < 0) return -1;
    write_file(sumf, sline);
    return 0;
}

static int add_variant(struct variant *vars, int *nv, const char *arch, const char *path) {
    for (int k = 0; k < *nv; k++) {
        if (strcmp(vars[k].arch, arch) == 0) return 0; /* first image wins */
    }
    snprintf(vars[*nv].arch, sizeof vars[*nv].arch, "%s", arch);
    snprintf(vars[*nv].path, sizeof vars[*nv].path, "%s", path);
    (*nv)++;
    return 0;
}

static int pack_multi(const char *stage, const char *out, struct variant *vars,
                      int n, const char *common, const char *preferred) {
    char idx[BUF_SIZE_JSON];
    size_t o = (size_t)snprintf(idx, sizeof idx,
                                "{\"name\":\"%s\",\"preferred\":\"%s\",\"variants\":[",
                                common, preferred);
    for (int i = 0; i < n; i++) {
        const char *bn = strrchr(vars[i].path, '/');
        bn = bn ? bn + 1 : vars[i].path;
        o += (size_t)snprintf(idx + o, sizeof idx - o,
                              "%s{\"arch\":\"%s\",\"path\":\"%s\"}",
                              i ? "," : "", vars[i].arch, bn);
    }
    snprintf(idx + o, sizeof idx - o, "]}");
    char ipath[PATH_MAX];
    if (fmt_path(ipath, sizeof ipath, "%s/multiarch.json", stage) < 0) return -1;
    write_file(ipath, idx);

    char *const tav[] = { "/usr/bin/tar", "-czf", (char *)out, "-C", (char *)stage, ".", NULL };
    if (run_wait(tav) != 0) {
        fprintf(stderr, "minicontainer: export: cannot write %s\n", out);
        return -1;
    }
    if (write_sidecar(out) < 0) {
        fprintf(stderr, "minicontainer: export: cannot write %s.sha256\n", out);
        return -1;
    }
    printf("export: %d variants -> %s\n", n, out);
    return 0;
}

static int usage(const char *argv0) {
    fprintf(stderr,
            "Usage: %s export [--arch=ARCH] [--base=REF] <image>... -o OUT.tar.gz\n"
            "  --arch=ARCH  target arch (x86_64/aarch64/armv7l/riscv64); differs from the image arch\n"
            "               then create the matching base and apply the app delta\n"
            "  --base=REF   base used to normalize (default: base= in the image meta)\n",
            argv0);
    return 1;
}

int do_export_multi(int argc, char **argv) {
    const char *arch_arg = NULL, *base_opt = NULL, *out = NULL;
    const char *images[MAX_VARIANTS];
    int n = 0;

    for (int i = 2; i < argc; i++) {
        const char *a = argv[i];
        if (strncmp(a, "--arch=", 7) == 0) arch_arg = a + 7;
        else if (!strcmp(a, "--arch") && i + 1 < argc) arch_arg = argv[++i];
        else if (strncmp(a, "--base=", 7) == 0) base_opt = a + 7;
        else if (!strcmp(a, "--base") && i + 1 < argc) base_opt = argv[++i];
        else if (!strcmp(a, "-o") && i + 1 < argc) out = argv[++i];
        else if (a[0] == '-') { fprintf(stderr, "export: invalid option: %s\n", a); return usage(argv[0]); }
        else if (n < MAX_VARIANTS) images[n++] = a;
        else { fprintf(stderr, "export: at most %d images\n", MAX_VARIANTS); return 1; }
    }
    if (!out || n == 0) return usage(argv[0]);

    char target[BUF_SIZE_SMALL] = "";
    if (arch_arg && *arch_arg) arch_norm(arch_arg, target, sizeof target);

    if (n == 1 && !target[0]) return do_export(images[0], out);

    if (n == 1 && target[0]) {
        char d[PATH_MAX], sarch[BUF_SIZE_SMALL];
        if (image_dir(images[0], d, sizeof d) == 0 && dir_arch(d, sarch, sizeof sarch) == 0) {
            if (strcmp(target, sarch) == 0) {
                printf("export: %s is already %s, exporting normally\n", images[0], target);
                return do_export(images[0], out);
            }
        }
    }

    char stage[] = "/var/tmp/mc-multi-XXXXXX";
    if (!mkdtemp(stage)) {
        fprintf(stderr, "minicontainer: export: mkdtemp: %s\n", strerror(errno));
        return 1;
    }

    char base_store[] = "/var/tmp/mc-base-XXXXXX";
    if (!mkdtemp(base_store)) {
        fprintf(stderr, "minicontainer: export: mkdtemp: %s\n", strerror(errno));
        char *const r0[] = { "/usr/bin/rm", "-rf", stage, NULL };
        run_wait(r0);
        return 1;
    }

    struct variant vars[MAX_VARIANTS];
    int nv = 0;
    int rc = 1;
    char common[BUF_SIZE_MEDIUM] = "";

    for (int i = 0; i < n; i++) {
        char d[PATH_MAX], sarch[BUF_SIZE_SMALL];
        if (image_dir(images[i], d, sizeof d) < 0 || dir_arch(d, sarch, sizeof sarch) < 0) {
            fprintf(stderr, "no such image '%s'\n", images[i]);
            goto out;
        }
        if (!common[0]) {
            if (meta_get(d, "name", common, sizeof common) < 0)
                snprintf(common, sizeof common, "%s", images[i]);
        }
        const char *va = sarch;
        char vpath[PATH_MAX];
        if (target[0] && strcmp(target, sarch) != 0) {
            char npath[PATH_MAX];
            if (fmt_path(npath, sizeof npath, "%s/%s.tar", stage, sarch) < 0) goto out;
            if (export_image_dir(d, images[i], npath, common, 0) != 0) goto out;
            if (add_variant(vars, &nv, sarch, npath) < 0) goto out;
            if (normalize_image(images[i], target, base_opt, base_store, stage, i, common,
                                vpath, sizeof vpath) != 0) goto out;
            va = target;
        } else {
            if (fmt_path(vpath, sizeof vpath, "%s/%s.tar", stage, sarch) < 0) goto out;
            if (export_image_dir(d, images[i], vpath, common, 0) != 0) goto out;
        }
        if (add_variant(vars, &nv, va, vpath) < 0) goto out;
        printf("export: variant %s -> %s.tar\n", images[i], va);
    }

    if (pack_multi(stage, out, vars, nv, common, target) == 0) rc = 0;

out:
    {
        char *const rmv[] = { "/usr/bin/rm", "-rf", stage, base_store, NULL };
        run_wait(rmv);
    }
    return rc;
}
