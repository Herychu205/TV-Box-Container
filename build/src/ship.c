/* ship.c — export/import one image as a single signed bundle (P1.8).
 *
 * bundle.tar.gz
 *   manifest.json   {"name","arch","sha256","size","created"}
 *   image.tar       config.json + argv + env + meta + rootfs/
 *
 * `import` always verifies the sha256 of image.tar; with --verify KEY it also
 * checks <bundle>.sig (minisign/Ed25519) before touching the store. This is
 * how an image travels to a box with no network: scp one file.
 */
#include "common.h"
#include "jsmn.h"
#include "shipwheel.h"

static void store_key(const char *ref, char *out, size_t n) {
 const char *p = strrchr(ref, '/');
 p = p ? p + 1 : ref;
 size_t o = 0;
 for (; *p && o + 1 < n; p++) {
  char c = *p;
  if (c == ':' || c == '/' || c == '@') c = '-';
  out[o++] = c;
 }
 out[o] = 0;
}

int do_export(const char *image, const char *out) {
 if (!valid_name(image)) { fprintf(stderr, "invalid image name\n"); return 1; }
 char key[BUF_SIZE_MEDIUM], dir[PATH_MAX];
 store_key(image, key, sizeof key);
 fmt_path(dir, sizeof dir, "%s/images/%s", img_base(), key);
 if (access(dir, F_OK) != 0) {
  fprintf(stderr, "no such image '%s'\n", image);
  return 1;
 }
 return export_image_dir(dir, image, out, NULL, 1);
}

/* Package the image dir `dir` into `out` (bundle.tar.gz + .sha256).
 * label is what we print; name_override replaces meta name= (multi-arch
 * variants share one name so import lands it as the same image). */
int export_image_dir(const char *dir, const char *label, const char *out,
                     const char *name_override, int sidecar) {

    char stage[] = "/var/tmp/mc-exp-XXXXXX";
    if (!mkdtemp(stage)) { fprintf(stderr, "minicontainer: export: mkdtemp: %s\n", strerror(errno)); return 1; }

    char img_tar[PATH_MAX];
    fmt_path(img_tar, sizeof img_tar, "%s/image.tar", stage);
    char *const tav[] = { "/usr/bin/tar", "-cf", img_tar, "-C", (char *)dir,
                          "--numeric-owner", "--xattrs", "--xattrs-include=*", ".", NULL };
    if (run_wait(tav) != 0) {
        fprintf(stderr, "minicontainer: export: cannot archive image\n");
        char *const r1[] = { "/usr/bin/rm", "-rf", stage, NULL };
        run_wait(r1);
        return 1;
    }

    char hex[65] = "", buf[BUF_SIZE_XLARGE];
    char *const sh[] = { "/usr/bin/sha256sum", img_tar, NULL };
    if (run_capture(sh, buf, sizeof buf) != 0) {
        char *const r0[] = { "/usr/bin/rm", "-rf", stage, NULL };
        run_wait(r0);
        return 1;
    }
    memcpy(hex, buf, 64); hex[64] = 0;
    struct stat st;
    long long sz = (stat(img_tar, &st) == 0) ? (long long)st.st_size : 0;

    char arch[BUF_SIZE_SMALL] = MC_ARCH, name[BUF_SIZE_MEDIUM] = "";
    char meta[PATH_MAX], line[BUF_SIZE_MEDIUM];
    fmt_path(meta, sizeof meta, "%s/meta", dir);
    FILE *f = fopen(meta, "r");
    if (f) {
        while (fgets(line, sizeof line, f)) {
            char *nl = strchr(line, '\n'); if (nl) *nl = 0;
            if (strncmp(line, "arch=", 5) == 0) snprintf(arch, sizeof arch, "%.*s", (int)sizeof arch - 1, line + 5);
            else if (strncmp(line, "name=", 5) == 0) snprintf(name, sizeof name, "%.*s", (int)sizeof name - 1, line + 5);
        }
        fclose(f);
    }
    if (name_override && *name_override) snprintf(name, sizeof name, "%s", name_override);
    else if (!name[0]) snprintf(name, sizeof name, "%s", label);

    char ts[BUF_SIZE_SMALL];
    time_t now = time(NULL);
    struct tm tmv;
    gmtime_r(&now, &tmv);
    strftime(ts, sizeof ts, "%Y-%m-%dT%H:%M:%SZ", &tmv);

    char mpath[PATH_MAX], mb[BUF_SIZE_XLARGE];
    fmt_path(mpath, sizeof mpath, "%s/manifest.json", stage);
    snprintf(mb, sizeof mb,
             "{\n  \"name\": \"%s\",\n  \"arch\": \"%s\",\n  \"sha256\": \"%s\",\n"
             "  \"size\": %lld,\n  \"created\": \"%s\"\n}\n", name, arch, hex, sz, ts);
    write_file(mpath, mb);

    char *const tav2[] = { "/usr/bin/tar", "-czf", (char *)out, "-C", stage, ".", NULL };
    int rc = run_wait(tav2);
    char *const r2[] = { "/usr/bin/rm", "-rf", stage, NULL };
    run_wait(r2);
    if (rc != 0) { fprintf(stderr, "minicontainer: export: cannot write %s\n", out); return 1; }

    char sumf[PATH_MAX];
    if (sidecar && fmt_path(sumf, sizeof sumf, "%s.sha256", out) == 0) {
        char sline[BUF_SIZE_LARGE], base[PATH_MAX];
        snprintf(base, sizeof base, "%s", out);
        const char *bn = strrchr(base, '/');
        bn = bn ? bn + 1 : base;
        char *const sh2[] = { "/usr/bin/sha256sum", (char *)out, NULL };
        if (run_capture(sh2, buf, sizeof buf) == 0) {
            char bhex[65];
            memcpy(bhex, buf, 64); bhex[64] = 0;
            if (fmt_path(sline, sizeof sline, "%s  %s\n", bhex, bn) == 0) write_file(sumf, sline);
        }
    }
    long long bsz = (stat(out, &st) == 0) ? (long long)st.st_size : sz;
    printf("export: %s -> %s (%.1f MB)\n", label, out, bsz / 1048576.0);
    printf("  on the target machine: minicontainer import %s\n", out);
    return 0;
}

int do_import(const char *bundle, const char *key) {
    if (key && verify_signature(bundle, key) < 0) return 1;

    char stage[] = "/var/tmp/mc-imp-XXXXXX";
    if (!mkdtemp(stage)) { fprintf(stderr, "minicontainer: import: mkdtemp: %s\n", strerror(errno)); return 1; }
    char *const tav[] = { "/usr/bin/tar", "-xf", (char *)bundle, "-C", stage, NULL };
    if (run_wait(tav) != 0) {
        fprintf(stderr, "minicontainer: import: cannot unpack %s\n", bundle);
        char *const r[] = { "/usr/bin/rm", "-rf", stage, NULL };
        run_wait(r);
        return 1;
    }

    /* Multi-arch bundle: multiarch.json + <arch>.tar (each a normal ship
     * bundle). Pick the variant matching this machine and reuse do_import(). */
    char midx[PATH_MAX];
    fmt_path(midx, sizeof midx, "%s/multiarch.json", stage);
    if (access(midx, R_OK) == 0) {
        char *mj; jsmntok_t *mt; int mnt;
        int rc = 1;
        if (json_parse_file(midx, &mj, &mt, &mnt) < 0) {
            fprintf(stderr, "minicontainer: import: bad multiarch.json\n");
        } else {
            int vs = json_obj_get(mj, mt, 0, "variants");
            char parch[BUF_SIZE_SMALL] = "", ppath[PATH_MAX] = "";
            for (int i = 0; vs >= 0 && i < mt[vs].size; i++) {
                int e = json_arr_nth(mt, vs, i);
                int av = json_obj_get(mj, mt, e, "arch");
                if (av < 0) continue;
                char raw[BUF_SIZE_SMALL] = "";
                json_tok_copy(mj, &mt[av], raw, sizeof raw);
                char want[BUF_SIZE_SMALL];
                if (!strcmp(raw, "amd64")) snprintf(want, sizeof want, "x86_64");
                else if (!strcmp(raw, "arm64")) snprintf(want, sizeof want, "aarch64");
                else snprintf(want, sizeof want, "%s", raw);
                if (strcmp(want, MC_ARCH) == 0) {
                    int pv = json_obj_get(mj, mt, e, "path");
                    snprintf(parch, sizeof parch, "%s", raw);
                    if (pv >= 0) json_tok_copy(mj, &mt[pv], ppath, sizeof ppath);
                    break;
                }
            }
            json_free(mj, mt);
            if (!ppath[0]) {
                fprintf(stderr, "minicontainer: import: the bundle has no variant for %s\n", MC_ARCH);
            } else {
                char inner[PATH_MAX];
                fmt_path(inner, sizeof inner, "%s/%s", stage, ppath);
                printf("import: multi-arch bundle - selected the %s variant (this machine is %s)\n", parch, MC_ARCH);
                rc = do_import(inner, NULL);
            }
        }
        char *const rav[] = { "/usr/bin/rm", "-rf", stage, NULL };
        run_wait(rav);
        return rc;
    }

    char mpath[PATH_MAX];
    fmt_path(mpath, sizeof mpath, "%s/manifest.json", stage);
    char *js; jsmntok_t *t; int nt;
    if (json_parse_file(mpath, &js, &t, &nt) < 0) {
        fprintf(stderr, "minicontainer: import: bad manifest.json\n");
        char *const r[] = { "/usr/bin/rm", "-rf", stage, NULL };
        run_wait(r);
        return 1;
    }
    char name[BUF_SIZE_MEDIUM] = "", want[65] = "";
    int nk = json_obj_get(js, t, 0, "name");
    int sk = json_obj_get(js, t, 0, "sha256");
    if (nk >= 0) json_tok_copy(js, &t[nk], name, sizeof name);
    if (sk >= 0) json_tok_copy(js, &t[sk], want, sizeof want);
    json_free(js, t);
    if (!valid_name(name) || !want[0]) {
        fprintf(stderr, "minicontainer: import: manifest missing name/sha256\n");
        char *const r[] = { "/usr/bin/rm", "-rf", stage, NULL };
        run_wait(r);
        return 1;
    }

    char img_tar[PATH_MAX], hex[65] = "", buf[BUF_SIZE_XLARGE];
    fmt_path(img_tar, sizeof img_tar, "%s/image.tar", stage);
    char *const sh[] = { "/usr/bin/sha256sum", img_tar, NULL };
    if (run_capture(sh, buf, sizeof buf) != 0 || strlen(buf) < 64) {
        fprintf(stderr, "minicontainer: import: image.tar missing\n");
        char *const r[] = { "/usr/bin/rm", "-rf", stage, NULL };
        run_wait(r);
        return 1;
    }
    memcpy(hex, buf, 64); hex[64] = 0;
    if (strcmp(hex, want) != 0) {
        fprintf(stderr, "minicontainer: import: sha256 mismatch\n  expected: %s\n  actual  : %s\n", want, hex);
        char *const r[] = { "/usr/bin/rm", "-rf", stage, NULL };
        run_wait(r);
        return 1;
    }

    char dir[PATH_MAX];
    fmt_path(dir, sizeof dir, "%s/images/%s", img_base(), name);
    char *const r1[] = { "/usr/bin/rm", "-rf", dir, NULL };
    run_wait(r1);
    char *const mkd[] = { "/usr/bin/mkdir", "-p", dir, NULL };
    if (run_wait(mkd) != 0) {
        fprintf(stderr, "minicontainer: import: cannot create %s\n", dir);
        return 1;
    }
    char *const tav2[] = { "/usr/bin/tar", "-xf", img_tar, "-C", dir,
                           "--numeric-owner", "--xattrs", "--xattrs-include=*", NULL };
    if (run_wait(tav2) != 0) {
        fprintf(stderr, "minicontainer: import: extraction failed\n");
        char *const r[] = { "/usr/bin/rm", "-rf", dir, NULL };
        run_wait(r);
        char *const r2[] = { "/usr/bin/rm", "-rf", stage, NULL };
        run_wait(r2);
        return 1;
    }
    char *const r3[] = { "/usr/bin/rm", "-rf", stage, NULL };
    run_wait(r3);
    printf("import: %s -> %s\n", bundle, name);
    printf("  run: minicontainer run --image=%s\n", name);
    return 0;
}

/* ------------------------------------------------------------------ containers
 *
 * An image bundle carries a program. A container bundle carries the project:
 * the whole rootfs plus the saved run config, so another machine can unpack it,
 * `start` it, and be inside the same filesystem. Same-arch only: a rootfs holds
 * binaries, unlike an image bundle that re-applies the app on the target base.
 *
 * bundle.tar.gz
 *   manifest.json    {"kind":"container","name","arch","sha256","size","created"}
 *   container.tar    config + argv + rootfs/
 */

/* The menu and the tests can point the state dir elsewhere (MC_STATE_BASE). */
static const char *ship_state_base(void) {
    const char *p = getenv("MC_STATE_BASE");
    return p && *p ? p : STATE_BASE;
}

struct ship_manifest {
    char kind[16], name[BUF_SIZE_MEDIUM], arch[BUF_SIZE_SMALL], sha[65], created[64];
    char base[BUF_SIZE_MEDIUM];
    long long size;
};

static int ship_manifest_read(const char *stage, struct ship_manifest *m) {
    memset(m, 0, sizeof *m);
    snprintf(m->kind, sizeof m->kind, "image");
    char mpath[PATH_MAX];
    fmt_path(mpath, sizeof mpath, "%s/manifest.json", stage);
    char *js; jsmntok_t *t; int nt;
    if (json_parse_file(mpath, &js, &t, &nt) < 0) return -1;
    int k = json_obj_get(js, t, 0, "kind");
    int nk = json_obj_get(js, t, 0, "name");
    int ak = json_obj_get(js, t, 0, "arch");
    int sk = json_obj_get(js, t, 0, "sha256");
    int ck = json_obj_get(js, t, 0, "created");
    int bk = json_obj_get(js, t, 0, "base");
    if (k >= 0) json_tok_copy(js, &t[k], m->kind, sizeof m->kind);
    if (nk >= 0) json_tok_copy(js, &t[nk], m->name, sizeof m->name);
    if (ak >= 0) json_tok_copy(js, &t[ak], m->arch, sizeof m->arch);
    if (sk >= 0) json_tok_copy(js, &t[sk], m->sha, sizeof m->sha);
    if (ck >= 0) json_tok_copy(js, &t[ck], m->created, sizeof m->created);
    if (bk >= 0) json_tok_copy(js, &t[bk], m->base, sizeof m->base);
    json_free(js, t);
    return 0;
}

/* Replace the rootfs= line with the path the bundle landed on. */
static int ship_rewrite_rootfs(const char *cfg, const char *root) {
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof tmp, "%s.tmp", cfg);
    FILE *in = fopen(cfg, "r");
    if (!in) return -1;
    FILE *out = fopen(tmp, "w");
    if (!out) { fclose(in); return -1; }
    char line[PATH_MAX * 2];
    int wrote = 0;
    while (fgets(line, sizeof line, in)) {
        if (strncmp(line, "rootfs=", 7) == 0) { fprintf(out, "rootfs=%s\n", root); wrote = 1; }
        else fputs(line, out);
    }
    if (!wrote) fprintf(out, "rootfs=%s\n", root);
    fclose(in);
    if (fclose(out) != 0) return -1;
    return rename(tmp, cfg);
}

static int ship_cp(const char *src, const char *dst) {
    char *const cp[] = { "/usr/bin/cp", "-f", (char *)src, (char *)dst, NULL };
    return run_wait(cp);
}

static int ship_mkdirs(const char *dir) {
    char *const mk[] = { "/usr/bin/mkdir", "-p", (char *)dir, NULL };
    return run_wait(mk);
}


/* ---------------------------------------------------------- portable bundle
 *
 * A rootfs is tied to one CPU; an image is not. So a portable bundle carries the
 * base image *name* plus only the files this container added or changed. The
 * other machine resolves the same base for its own arch (store or pull) and
 * applies the delta - native speed, no emulation, and the file on the wire is
 * the project, not the whole rootfs.
 *
 *   manifest.json  {"kind":"portable","base":"busybox-latest", ...}
 *   container.tar  config, argv, cmd, delta.list, rootfs/ (only the delta)
 */
struct portable_list {
    char **v;
    size_t n, cap;
    int err;
};

static int pl_add(struct portable_list *pl, char op, const char *path) {
    if (pl->n == pl->cap) {
        size_t nc = pl->cap ? pl->cap * 2 : 256;
        char **nv = realloc(pl->v, nc * sizeof *nv);
        if (!nv) { pl->err = 1; return -1; }
        pl->v = nv;
        pl->cap = nc;
    }
    size_t l = strlen(path) + 3;
    char *e = malloc(l);
    if (!e) { pl->err = 1; return -1; }
    snprintf(e, l, "%c %s", op, path);
    pl->v[pl->n++] = e;
    return 0;
}

/* Runtime-made paths are not the user's project: they appear in the image rootfs
 * the moment a container starts, and the target recreates them anyway. */
static int pl_skip(const char *path) {
    static const char *const skip[] = {
        ".oldroot", "proc", "dev", "sys", "run", "tmp",
        "etc/hosts", "etc/resolv.conf", "etc/hostname",
    };
    for (size_t i = 0; i < sizeof skip / sizeof skip[0]; i++) {
        size_t l = strlen(skip[i]);
        if (strncmp(path, skip[i], l) == 0 && (path[l] == 0 || path[l] == '/')) return 1;
    }
    return 0;
}

static int pl_collect(char op, const char *path, void *ctx) {
    if (pl_skip(path)) return 0;
    return pl_add((struct portable_list *)ctx, op, path);
}

static void pl_free(struct portable_list *pl) {
    for (size_t i = 0; i < pl->n; i++) free(pl->v[i]);
    free(pl->v);
    pl->v = NULL;
    pl->n = pl->cap = 0;
}

/* "<root>/a/b/c" -> mkdir -p "<root>/a/b" */
static int mkdir_parent(const char *path) {
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof tmp, "%s", path);
    char *slash = strrchr(tmp, '/');
    if (!slash || slash == tmp) return 0;
    *slash = 0;
    return ship_mkdirs(tmp);
}

/* relative path with no "..", no leading "/" */
static int rel_safe(const char *p) {
    if (!p || !*p || p[0] == '/') return 0;
    for (const char *q = p; *q;) {
        const char *end = strchr(q, '/');
        size_t len = end ? (size_t)(end - q) : strlen(q);
        if (len == 2 && q[0] == '.' && q[1] == '.') return 0;
        q = end ? end + 1 : q + len;
    }
    return 1;
}

/* Copy one file/dir/symlink from srcroot/<rel> into dstage/<rel>. */
static int portable_copy(const char *srcroot, const char *rel, const char *dstage) {
    if (!rel_safe(rel)) return -1;
    char src[PATH_MAX], dst[PATH_MAX];
    if (fmt_path(src, sizeof src, "%s/%s", srcroot, rel) < 0 ||
        fmt_path(dst, sizeof dst, "%s/%s", dstage, rel) < 0) return -1;
    if (mkdir_parent(dst) != 0) return -1;
    struct stat st;
    if (lstat(src, &st) == 0 && S_ISDIR(st.st_mode)) {
        /* The delta lists every entry, a new directory's children included, so
         * only the directory itself is made here. Copying its contents too (as
         * before) copied every file twice and slipped a new directory's ELF files
         * (the .so files under site-packages/torch) past the per-file CPU check below. */
        if (ship_mkdirs(dst) != 0) return -1;
        if (lchown(dst, st.st_uid, st.st_gid) != 0 && errno != EPERM) return -1;
        chmod(dst, st.st_mode & 07777);
        return 0;
    }
    char *const cp[] = { "/usr/bin/cp", "-a", src, dst, NULL };
    return run_wait(cp);
}

/* Re-apply a portable delta.tar content onto a fresh base rootfs copy. */
static int portable_apply(const char *listdir, const char *filesdir, const char *dstroot) {
    char list[PATH_MAX];
    fmt_path(list, sizeof list, "%s/delta.list", listdir);
    FILE *f = fopen(list, "r");
    if (!f) return -1;
    char line[PATH_MAX + 8];
    int rc = 0;
    while (fgets(line, sizeof line, f)) {
        size_t l = strlen(line);
        while (l && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = 0;
        if (l < 3) continue;
        char op = line[0];
        const char *rel = line + 2;
        if (!rel_safe(rel)) { rc = -1; break; }
        char dst[PATH_MAX];
        if (fmt_path(dst, sizeof dst, "%s/%s", dstroot, rel) < 0) { rc = -1; break; }
        if (op == 'D') {
            char *const rm[] = { "/usr/bin/rm", "-rf", dst, NULL };
            run_wait(rm);
            continue;
        }
        if (portable_copy(filesdir, rel, dstroot) != 0) {
            fprintf(stderr, "unpack: cannot apply /%s\n", rel);
            rc = -1;
            break;
        }
        if (getenv("MC_SHIP_DEBUG")) fprintf(stderr, "apply: %c %s\n", op, rel);
    }
    fclose(f);
    return rc;
}

/* Architecture of an ELF file, or -1 when it is not ELF (scripts, data, ...). */
static int ship_elf_arch(const char *path, char *out, size_t n) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    unsigned char h[20];
    ssize_t r = read(fd, h, sizeof h);
    close(fd);
    if (r < (ssize_t)sizeof h) return -1;
    if (h[0] != 0x7f || h[1] != 'E' || h[2] != 'L' || h[3] != 'F') return -1;
    unsigned m = (unsigned)h[18] | ((unsigned)h[19] << 8);
    const char *a = NULL;
    switch (m) {
    case 183: a = "aarch64"; break;
    case 62:  a = "x86_64"; break;
    case 40:  a = "armv7l"; break;
    case 243: a = "riscv64"; break;
    case 3:   a = "i386"; break;
    default: return -1;
    }
    snprintf(out, n, "%s", a);
    return 0;
}

/* Does the directory holding 'path' contain an ELF file built for 'arch'? */
static int dir_has_elf_for(const char *path, const char *arch) {
    char dir[PATH_MAX];
    snprintf(dir, sizeof dir, "%s", path);
    char *slash = strrchr(dir, '/');
    if (!slash) return 0;
    *slash = 0;
    DIR *d = opendir(dir);
    if (!d) return 0;
    struct dirent *e;
    int found = 0;
    while (!found && (e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char f[PATH_MAX], a[BUF_SIZE_SMALL];
        struct stat st;
        if (fmt_path(f, sizeof f, "%s/%s", dir, e->d_name) < 0) continue;
        if (lstat(f, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        if (ship_elf_arch(f, a, sizeof a) == 0 && strcmp(a, arch) == 0) found = 1;
    }
    closedir(d);
    return found;
}

int do_ship_container(const char *id, const char *out, const char *archlist) {
    if (!valid_name(id)) {
        fprintf(stderr, "minicontainer: ship: invalid container id\n");
        return 1;
    }
    char dir[PATH_MAX], f[PATH_MAX], cfg[PATH_MAX], rootfs[PATH_MAX], image[BUF_SIZE_MEDIUM] = "";
    snprintf(dir, sizeof dir, "%s/%s", ship_state_base(), id);
    fmt_path(cfg, sizeof cfg, "%s/config", dir);
    if (access(cfg, R_OK) != 0) {
        fprintf(stderr, "minicontainer: ship: no container '%s' with a saved config\n", id);
        return 1;
    }
    fmt_path(f, sizeof f, "%s/rootfs", dir);
    if (read_small(f, rootfs, sizeof rootfs) < 0 || access(rootfs, F_OK) != 0) {
        fprintf(stderr, "minicontainer: ship: container '%s' has no rootfs on disk\n", id);
        return 1;
    }
    {   /* image= is the base this container was made from */
        FILE *c = fopen(cfg, "r");
        char line[BUF_SIZE_LARGE];
        while (c && fgets(line, sizeof line, c)) {
            if (strncmp(line, "image=", 6) == 0) {
                size_t l = strlen(line + 6);
                while (l && (line[6 + l - 1] == '\n' || line[6 + l - 1] == '\r')) l--;
                snprintf(image, sizeof image, "%.*s", (int)l, line + 6);
            }
        }
        if (c) fclose(c);
    }
    char orig_image[BUF_SIZE_MEDIUM];          /* before following FROM below */
    snprintf(orig_image, sizeof orig_image, "%s", image);

    /* An image made here by `build` keeps its FROM as base= in its meta. Only
     * that FROM exists on a registry for other CPUs, so pack against it: the
     * Dockerfile's own files (pip install torch, COPY app/) then travel as part
     * of the delta, and the other CPU's FROM is fetched as usual. Without this a
     * container of a locally built image could not leave this CPU at all. */
    for (int depth = 0; image[0] && depth < 4; depth++) {
        char sn[BUF_SIZE_MEDIUM], mp[PATH_MAX], mb[BUF_SIZE_LARGE], from[BUF_SIZE_MEDIUM] = "";
        img_store_name(image, sn, sizeof sn);
        if (fmt_path(mp, sizeof mp, "%s/images/%s/meta", img_base(), sn) < 0 ||
            read_small(mp, mb, sizeof mb) < 0) break;
        for (char *ln = strtok(mb, "\n"); ln; ln = strtok(NULL, "\n"))
            if (strncmp(ln, "base=", 5) == 0) snprintf(from, sizeof from, "%s", ln + 5);
        char fsn[BUF_SIZE_MEDIUM], froot[PATH_MAX];
        img_store_name(from, fsn, sizeof fsn);
        if (!from[0] || img_rootfs(fsn, froot, sizeof froot) != 0 || access(froot, F_OK) != 0) break;
        printf("ship: image %s was built here FROM %s - packing against %s\n", image, from, from);
        snprintf(image, sizeof image, "%s", from);
    }

    char base[PATH_MAX], store[PATH_MAX];
    img_store_name(image, store, sizeof store);
    if (!image[0] || img_rootfs(store, base, sizeof base) != 0 || access(base, F_OK) != 0) {
        fprintf(stderr, "minicontainer: ship --portable: '%s' has no base image in the store here.\n"
                        "  A portable bundle needs the base to compute what changed.\n"
                        "  Pull it first (minicontainer pull %s), or pack the whole container.\n",
                id, image[0] ? image : "<image>");
        return 1;
    }

    /* The pristine image is what we diff against. Images keep that manifest from
     * the moment they land (img.c); a container made with --image shares the
     * image rootfs, so without it there is no way to tell user files apart. */
    char imgdir[PATH_MAX], man[PATH_MAX];
    snprintf(imgdir, sizeof imgdir, "%s", base);
    {
        char *slash = strrchr(imgdir, '/');
        if (slash) *slash = 0;
    }
    fmt_path(man, sizeof man, "%s/manifest", imgdir);
    int shared = (strcmp(rootfs, base) == 0);
    struct mc_manifest *mb = NULL, *mc = NULL;
    if (mc_manifest_load(man, &mb) != 0) {
        if (shared) {
            fprintf(stderr,
                    "minicontainer: ship --portable: this container runs directly on the image\n"
                    "  rootfs, and the image has no recorded clean copy to compare with.\n"
                    "  Pull the image once more (minicontainer pull %s) so it is recorded, then\n"
                    "  pack again - or pack the whole container (without --portable).\n", image);
            return 1;
        }
        if (mc_manifest_build(base, &mb) < 0) {
            fprintf(stderr, "minicontainer: ship --portable: cannot read the base image\n");
            return 1;
        }
        mc_manifest_save(mb, man);            /* remember it for next time */
    }
    struct portable_list pl;
    memset(&pl, 0, sizeof pl);
    if (mc_manifest_build(rootfs, &mc) < 0) {
        fprintf(stderr, "minicontainer: ship --portable: cannot read the rootfs\n");
        mc_manifest_free(mb);
        mc_manifest_free(mc);
        return 1;
    }
    int drc = mc_manifest_diff(mb, mc, pl_collect, &pl);
    mc_manifest_free(mb);
    mc_manifest_free(mc);
    if (drc < 0 || pl.err) {
        fprintf(stderr, "minicontainer: ship --portable: cannot compute the delta\n");
        pl_free(&pl);
        return 1;
    }

    char stage[] = "/var/tmp/mc-ship-XXXXXX";
    if (!mkdtemp(stage)) {
        fprintf(stderr, "minicontainer: ship: mkdtemp: %s\n", strerror(errno));
        pl_free(&pl);
        return 1;
    }

    /* Which machines this one file should run on. Default: this CPU plus the two
     * mainstream ones; a base image for another CPU is fetched here, once. */
    char archs[6][32];
    int na = 0;
    if (archlist && *archlist) {
        char tmp[BUF_SIZE_MEDIUM];
        snprintf(tmp, sizeof tmp, "%s", archlist);
        for (char *t = strtok(tmp, ","); t && na < 6; t = strtok(NULL, ",")) {
            while (*t == ' ') t++;
            if (*t) snprintf(archs[na++], 32, "%s", t);
        }
    } else {
        /* Default: this machine only. Another CPU means downloading its base image
         * here, so that is an explicit choice (--arch, or the menu's question). */
        snprintf(archs[na++], 32, "%s", MC_ARCH);
    }

    /* pip packages with compiled code: fetched again per foreign CPU instead
     * of being copied (shipwheel.c). Scanned once, only when it can matter. */
    struct pyw *wplan = NULL;
    for (int ai = 0; ai < na; ai++)
        if (strcmp(archs[ai], MC_ARCH) != 0) {
            wplan = pyw_scan(rootfs, pl.v, pl.n);
            if (!wplan) {
                fprintf(stderr, "minicontainer: ship: cannot read the Python packages\n");
                pl_free(&pl);
                return 1;
            }
            break;
        }

    char varch[6][32], vtar[6][64], vsha[6][65];
    long long vsize[6];
    int nv = 0;
    int rc = 1;

    for (int ai = 0; ai < na; ai++) {
        char base[PATH_MAX];
        if (mc_base_for_arch(image, archs[ai], base, sizeof base) != 0) {
            /* No `pull --platform=... <image>` hint here: that would put the other
             * CPU's image into this machine's store under the same name and replace
             * the native one. The base is fetched into /var/tmp/mc-base-<cpu>;
             * running ship again resumes that download. */
            printf("ship: skipping %s - no '%s' base for that CPU here\n", archs[ai], image);
            printf("      (it is downloaded once from the registry: check the network and run ship again)\n");
            continue;
        }
        char adir[PATH_MAX], aroot[PATH_MAX], acfg[PATH_MAX], aargv[PATH_MAX], acmd[PATH_MAX];
        fmt_path(adir, sizeof adir, "%s/v-%s", stage, archs[ai]);
        fmt_path(aroot, sizeof aroot, "%s/rootfs", adir);
        fmt_path(acfg, sizeof acfg, "%s/config", adir);
        fmt_path(aargv, sizeof aargv, "%s/argv", adir);
        fmt_path(acmd, sizeof acmd, "%s/cmd", adir);   /* was left uninitialised: cp to '' */
        if (ship_mkdirs(adir) != 0 || ship_cp(cfg, acfg) != 0) {
            fprintf(stderr, "minicontainer: ship: cannot stage %s\n", archs[ai]);
            continue;
        }
        {   /* the base for this CPU, then this container's own files on top */
            char *const cp[] = { "/usr/bin/cp", "-a", base, aroot, NULL };
            if (run_wait(cp) != 0) {
                fprintf(stderr, "minicontainer: ship: cannot copy the %s base\n", archs[ai]);
                continue;
            }
        }
        {
            char srcargv[PATH_MAX], srccmd[PATH_MAX];
            fmt_path(srcargv, sizeof srcargv, "%s/argv", dir);
            fmt_path(srccmd, sizeof srccmd, "%s/cmd", dir);
            if (access(srcargv, R_OK) == 0) ship_cp(srcargv, aargv);
            if (access(srccmd, R_OK) == 0) ship_cp(srccmd, acmd);
            /* The environment travels too (image ENV: PATH, JAVA_HOME ...): the
             * other machine may not have the image it came from. */
            char srcenv[PATH_MAX], aenv[PATH_MAX];
            fmt_path(aenv, sizeof aenv, "%s/env", adir);
            fmt_path(srcenv, sizeof srcenv, "%s/env", dir);
            if (access(srcenv, R_OK) != 0 && orig_image[0]) {
                char osn[BUF_SIZE_MEDIUM];
                img_store_name(orig_image, osn, sizeof osn);
                fmt_path(srcenv, sizeof srcenv, "%s/images/%s/env", img_base(), osn);
            }
            if (access(srcenv, R_OK) == 0) ship_cp(srcenv, aenv);
        }
        int bad = 0;
        for (size_t i = 0; i < pl.n; i++) {
            const char *rel = pl.v[i] + 2;
            if (pl.v[i][0] == 'D') {
                char dst[PATH_MAX];
                if (fmt_path(dst, sizeof dst, "%s/%s", aroot, rel) == 0) {
                    char *const rm[] = { "/usr/bin/rm", "-rf", dst, NULL };
                    run_wait(rm);
                }
                continue;
            }
            char src[PATH_MAX], a[BUF_SIZE_SMALL];
            int foreign = strcmp(archs[ai], MC_ARCH) != 0;
            if (foreign && pyw_owned(wplan, rel)) continue;      /* fetched for that CPU below */
            if (fmt_path(src, sizeof src, "%s/%s", rootfs, rel) < 0) { bad = 1; break; }
            if (foreign && ship_elf_arch(src, a, sizeof a) == 0 && strcmp(a, archs[ai]) != 0) {
                /* Multi-CPU app directory (app-x86_64 + app-aarch64 built side by
                 * side, e.g. GOARCH=...): each variant keeps only its own CPU's
                 * binaries. A lone binary for another CPU is still refused. */
                if (dir_has_elf_for(src, archs[ai])) continue;
                fprintf(stderr, "ship: /%s is a %s binary, cannot carry it to %s\n"
                                "      (no emulation: build it on a %s machine, or install it with pip so\n"
                                "       ship can fetch the %s wheel)\n",
                        rel, a, archs[ai], archs[ai], archs[ai]);
                bad = 1;
                break;
            }
            if (portable_copy(rootfs, rel, aroot) != 0) {
                fprintf(stderr, "minicontainer: ship: cannot copy /%s\n", rel);
                bad = 1;
                break;
            }
        }
        if (!bad && strcmp(archs[ai], MC_ARCH) != 0 && pyw_count(wplan) > 0 &&
            pyw_install(wplan, rootfs, archs[ai], aroot) < 0)
            bad = 1;
        if (bad) {
            printf("ship: skipping %s (see above)\n", archs[ai]);
            continue;
        }
        /* Archive v-<arch>/ into a file *outside* it, then keep only that tar
         * in v-<arch>/. Writing the tar inside the directory being archived made
         * tar warn "archive cannot contain itself", and the unpacked rootfs/ was
         * left next to the tar, so the bundle carried every file twice. */
        char ctar[PATH_MAX], ttmp[PATH_MAX];
        fmt_path(ctar, sizeof ctar, "%s/container-%s.tar", adir, archs[ai]);
        fmt_path(ttmp, sizeof ttmp, "%s/.container-%s.tar", stage, archs[ai]);
        {
            char *const tav[] = { "/usr/bin/tar", "-cf", ttmp, "-C", adir,
                                  "--numeric-owner", "--xattrs", "--xattrs-include=*", ".", NULL };
            if (run_wait(tav) != 0) {
                fprintf(stderr, "minicontainer: ship: cannot archive %s\n", archs[ai]);
                continue;
            }
            char *const rmv[] = { "/usr/bin/rm", "-rf", adir, NULL };
            if (run_wait(rmv) != 0 || ship_mkdirs(adir) != 0 || rename(ttmp, ctar) != 0) {
                fprintf(stderr, "minicontainer: ship: cannot stage %s\n", archs[ai]);
                continue;
            }
        }
        char hex[65] = "", buf[BUF_SIZE_XLARGE];
        {
            char *const sh[] = { "/usr/bin/sha256sum", ctar, NULL };
            if (run_capture(sh, buf, sizeof buf) != 0 || strlen(buf) < 64) {
                fprintf(stderr, "minicontainer: ship: cannot hash %s\n", archs[ai]);
                continue;
            }
            memcpy(hex, buf, 64);
            hex[64] = 0;
        }
        struct stat st;
        snprintf(varch[nv], sizeof varch[0], "%s", archs[ai]);
        fmt_path(vtar[nv], sizeof vtar[0], "v-%s/container-%s.tar", archs[ai], archs[ai]);
        snprintf(vsha[nv], sizeof vsha[0], "%s", hex);
        vsize[nv] = (stat(ctar, &st) == 0) ? (long long)st.st_size : 0;
        printf("ship: %-8s ready (%lld bytes)\n", archs[ai], vsize[nv]);
        nv++;
    }
    if (nv == 0) {
        fprintf(stderr, "minicontainer: ship: no variant could be built (no base image for any CPU?)\n");
        goto out;
    }

    {
        char ts[BUF_SIZE_SMALL];
        time_t now = time(NULL);
        struct tm tmv;
        gmtime_r(&now, &tmv);
        strftime(ts, sizeof ts, "%Y-%m-%dT%H:%M:%SZ", &tmv);
        char mpath[PATH_MAX], mbuf[BUF_SIZE_XLARGE * 2];
        fmt_path(mpath, sizeof mpath, "%s/manifest.json", stage);
        int w = snprintf(mbuf, sizeof mbuf,
                         "{\n  \"kind\": \"container\",\n  \"name\": \"%s\",\n"
                         "  \"base\": \"%s\",\n  \"created\": \"%s\",\n"
                         "  \"files\": %zu,\n  \"variants\": [",
                         id, image, ts, pl.n);
        for (int v = 0; v < nv; v++) {
            w += snprintf(mbuf + w, sizeof mbuf - (size_t)w,
                          "%s\n    { \"arch\": \"%s\", \"tar\": \"%s\", \"sha256\": \"%s\","
                          " \"size\": %lld }",
                          v ? "," : "", varch[v], vtar[v], vsha[v], vsize[v]);
        }
        snprintf(mbuf + w, sizeof mbuf - (size_t)w, "\n  ]\n}\n");
        write_file(mpath, mbuf);
    }
    {
        /* Write next to the target, then rename: a failed or interrupted write
         * must not leave a truncated bundle that looks finished. */
        char otmp[PATH_MAX];
        if (fmt_path(otmp, sizeof otmp, "%s.part", out) < 0) goto out;
        char *const tav2[] = { "/usr/bin/tar", "-czf", otmp, "-C", stage, ".", NULL };
        if (run_wait(tav2) != 0 || rename(otmp, out) != 0) {
            fprintf(stderr, "minicontainer: ship: cannot write %s\n", out);
            unlink(otmp);
            goto out;
        }
    }
    printf("ship: %s -> %s (%d variant%s, base image %s)\n", id, out, nv, nv == 1 ? "" : "s", image);
    printf("      %zu file%s of its own travel with it\n", pl.n, pl.n == 1 ? "" : "s");
    rc = 0;
out:
    {
        char *const r[] = { "/usr/bin/rm", "-rf", stage, NULL };
        run_wait(r);
    }
    pyw_free(wplan);
    pl_free(&pl);
    return rc;
}

/* Multi-variant bundle: pick the tar for 'want'. Returns 0 with tar name + sha in
 * out, 1 when the manifest has no variants, -1 with a list of what it does have. */
static int ship_variant_pick(const char *stage, const char *want, char *tar, size_t tn,
                             char *sha, size_t sn, char *have, size_t hn) {
    char mpath[PATH_MAX];
    fmt_path(mpath, sizeof mpath, "%s/manifest.json", stage);
    char *js; jsmntok_t *t; int nt;
    if (json_parse_file(mpath, &js, &t, &nt) < 0) return 1;
    int vs = json_obj_get(js, t, 0, "variants");
    if (vs < 0 || t[vs].type != JSMN_ARRAY) { json_free(js, t); return 1; }
    int found = -1, count = 0;
    if (have && hn) have[0] = 0;
    for (int i = 0; i < t[vs].size; i++) {
        int e = json_arr_nth(t, vs, i);
        if (e < 0) continue;
        char a[BUF_SIZE_SMALL] = "", tf[BUF_SIZE_MEDIUM] = "", sh[65] = "";
        int ak = json_obj_get(js, t, e, "arch");
        int tk = json_obj_get(js, t, e, "tar");
        int sk = json_obj_get(js, t, e, "sha256");
        if (ak >= 0) json_tok_copy(js, &t[ak], a, sizeof a);
        if (tk >= 0) json_tok_copy(js, &t[tk], tf, sizeof tf);
        if (sk >= 0) json_tok_copy(js, &t[sk], sh, sizeof sh);
        count++;
        if (have && hn) {
            size_t l = strlen(have);
            snprintf(have + l, hn - l, "%s%s", l ? ", " : "", a);
        }
        if (!strcmp(a, want) && tf[0]) {
            snprintf(tar, tn, "%s", tf);
            snprintf(sha, sn, "%s", sh);
            found = 1;
        }
    }
    json_free(js, t);
    if (found > 0) return 0;
    return count ? -1 : 1;
}

int do_ship_unpack(const char *bundle) {
    char stage[] = "/var/tmp/mc-ship-XXXXXX";
    if (!mkdtemp(stage)) {
        fprintf(stderr, "minicontainer: unpack: mkdtemp: %s\n", strerror(errno));
        return 1;
    }
    char *const tav[] = { "/usr/bin/tar", "-xf", (char *)bundle, "-C", stage, NULL };
    if (run_wait(tav) != 0) {
        fprintf(stderr, "minicontainer: unpack: cannot read %s\n", bundle);
        char *const r[] = { "/usr/bin/rm", "-rf", stage, NULL };
        run_wait(r);
        return 1;
    }
    struct ship_manifest m;
    if (ship_manifest_read(stage, &m) < 0) {
        char *const r[] = { "/usr/bin/rm", "-rf", stage, NULL };
        run_wait(r);
        return do_import(bundle, NULL);         /* no manifest: let import explain */
    }
    const char *tarname = "container.tar";
    char vtar[BUF_SIZE_MEDIUM] = "", vhave[BUF_SIZE_MEDIUM] = "";
    if (strcmp(m.kind, "container") == 0) {
        int vp = ship_variant_pick(stage, MC_ARCH, vtar, sizeof vtar, m.sha, sizeof m.sha,
                                   vhave, sizeof vhave);
        if (vp == 0) tarname = vtar;
        else if (vp < 0) {
            fprintf(stderr,
                    "minicontainer: unpack: this bundle has %s; this machine is %s.\n"
                    "  Pack it again for this CPU:  minicontainer ship --container <id>"
                    " --arch=%s -o <file>\n",
                    vhave, MC_ARCH, MC_ARCH);
            char *const r[] = { "/usr/bin/rm", "-rf", stage, NULL };
            run_wait(r);
            return 1;
        }
    }
    if (strcmp(m.kind, "portable") == 0) {
        /* Base image for THIS machine + the delta the bundle carries. */
        char base[PATH_MAX];
        if (!m.base[0] || img_rootfs(m.base, base, sizeof base) != 0 || access(base, F_OK) != 0) {
            printf("unpack: this bundle needs the base image '%s' for %s; fetching it once\n",
                   m.base, MC_ARCH);
            char *const pv[] = { (char *)"/usr/local/bin/minicontainer", (char *)"pull",
                                 (char *)m.base, NULL };
            if (run_wait(pv) != 0 || img_rootfs(m.base, base, sizeof base) != 0 ||
                access(base, F_OK) != 0) {
                fprintf(stderr, "minicontainer: unpack: base image '%s' is not here and could not be"
                                " pulled.\n  Get it once:  minicontainer pull %s\n", m.base, m.base);
                char *const r[] = { "/usr/bin/rm", "-rf", stage, NULL };
                run_wait(r);
                return 1;
            }
        }
        char cdir[PATH_MAX], delta[PATH_MAX], ctar[PATH_MAX];
        fmt_path(cdir, sizeof cdir, "%s/container", stage);
        fmt_path(delta, sizeof delta, "%s/delta-files", stage);
        fmt_path(ctar, sizeof ctar, "%s/container.tar", stage);
        if (ship_mkdirs(cdir) != 0) {
            char *const r[] = { "/usr/bin/rm", "-rf", stage, NULL };
            run_wait(r);
            return 1;
        }
        {
            char *const tx[] = { "/usr/bin/tar", "-xf", ctar, "-C", cdir,
                                 "--numeric-owner", "--xattrs", "--xattrs-include=*", NULL };
            if (run_wait(tx) != 0) {
                fprintf(stderr, "minicontainer: unpack: extraction failed\n");
                char *const r[] = { "/usr/bin/rm", "-rf", stage, NULL };
                run_wait(r);
                return 1;
            }
        }
        {   /* keep the delta files aside, then lay the native base under them */
            char d0[PATH_MAX];
            fmt_path(d0, sizeof d0, "%s/rootfs", cdir);
            if (rename(d0, delta) != 0) {
                char *const cp[] = { "/usr/bin/cp", "-a", d0, delta, NULL };
                if (run_wait(cp) != 0) {
                    fprintf(stderr, "minicontainer: unpack: cannot read the delta\n");
                    char *const r[] = { "/usr/bin/rm", "-rf", stage, NULL };
                    run_wait(r);
                    return 1;
                }
                char *const rr[] = { "/usr/bin/rm", "-rf", d0, NULL };
                run_wait(rr);
            }
            char *const cp[] = { "/usr/bin/cp", "-a", base, d0, NULL };
            if (run_wait(cp) != 0) {
                fprintf(stderr, "minicontainer: unpack: cannot copy the base image\n");
                char *const r[] = { "/usr/bin/rm", "-rf", stage, NULL };
                run_wait(r);
                return 1;
            }
            if (portable_apply(cdir, delta, d0) != 0) {
                fprintf(stderr, "minicontainer: unpack: cannot apply the delta\n");
                char *const r[] = { "/usr/bin/rm", "-rf", stage, NULL };
                run_wait(r);
                return 1;
            }
        }
        {   /* Hand the shared install path a complete container.tar: it checks the
             * hash, extracts it, then moves rootfs/ into place. */
            char *const r2[] = { "/usr/bin/rm", "-rf", delta, NULL };
            run_wait(r2);
            char *const ht[] = { "/usr/bin/tar", "-cf", ctar, "-C", cdir,
                                 "--numeric-owner", "--xattrs", "--xattrs-include=*", ".", NULL };
            if (run_wait(ht) != 0) {
                fprintf(stderr, "minicontainer: unpack: cannot repack the composed rootfs\n");
                char *const r[] = { "/usr/bin/rm", "-rf", stage, NULL };
                run_wait(r);
                return 1;
            }
            char hb[BUF_SIZE_XLARGE];
            char *const sh[] = { "/usr/bin/sha256sum", ctar, NULL };
            if (run_capture(sh, hb, sizeof hb) == 0 && strlen(hb) >= 64)
                snprintf(m.sha, sizeof m.sha, "%.64s", hb);
        }
        snprintf(m.kind, sizeof m.kind, "container");   /* the rest of the install path is the same */
    }
    if (strcmp(m.kind, "container") != 0) {
        char *const r[] = { "/usr/bin/rm", "-rf", stage, NULL };
        run_wait(r);
        return do_import(bundle, NULL);         /* an image bundle */
    }
    if (m.arch[0] && strcmp(m.arch, MC_ARCH) != 0) {
        /* A rootfs holds binaries of one architecture, and we do not emulate.
         * The portable bundle carries the base image + your files instead, so the
         * other machine builds it for its own CPU. */
        fprintf(stderr,
                "minicontainer: unpack: this bundle is a %s container, this machine is %s.\n"
                "  A whole rootfs cannot move between architectures. Ask for a portable\n"
                "  bundle instead:\n"
                "     minicontainer ship --container <id> --portable -o <file>\n"
                "  (that one carries the base image name plus your own files)\n",
                m.arch, MC_ARCH);
        char *const r[] = { "/usr/bin/rm", "-rf", stage, NULL };
        run_wait(r);
        return 1;
    }
    if (!valid_name(m.name) || !m.sha[0]) {
        fprintf(stderr, "minicontainer: unpack: manifest missing name/sha256\n");
        char *const r[] = { "/usr/bin/rm", "-rf", stage, NULL };
        run_wait(r);
        return 1;
    }
    char ctar[PATH_MAX], hex[65] = "", buf[BUF_SIZE_XLARGE];
    fmt_path(ctar, sizeof ctar, "%s/%s", stage, tarname);
    {
        char *const sh[] = { "/usr/bin/sha256sum", ctar, NULL };
        if (run_capture(sh, buf, sizeof buf) != 0 || strlen(buf) < 64) {
            fprintf(stderr, "minicontainer: unpack: container.tar missing\n");
            char *const r[] = { "/usr/bin/rm", "-rf", stage, NULL };
            run_wait(r);
            return 1;
        }
        memcpy(hex, buf, 64);
        hex[64] = 0;
    }
    if (strcmp(hex, m.sha) != 0) {
        fprintf(stderr, "minicontainer: unpack: sha256 mismatch\n  expected: %s\n  actual  : %s\n",
                m.sha, hex);
        char *const r[] = { "/usr/bin/rm", "-rf", stage, NULL };
        run_wait(r);
        return 1;
    }
    char cdir[PATH_MAX];
    fmt_path(cdir, sizeof cdir, "%s/c", stage);
    if (ship_mkdirs(cdir) != 0) {
        char *const r[] = { "/usr/bin/rm", "-rf", stage, NULL };
        run_wait(r);
        return 1;
    }
    {
        char *const tx[] = { "/usr/bin/tar", "-xf", ctar, "-C", cdir,
                             "--numeric-owner", "--xattrs", "--xattrs-include=*", NULL };
        if (run_wait(tx) != 0) {
            fprintf(stderr, "minicontainer: unpack: extraction failed\n");
            char *const r[] = { "/usr/bin/rm", "-rf", stage, NULL };
            run_wait(r);
            return 1;
        }
    }
    /* Pick a name nobody uses, in both the state dir and the container store. */
    char final[BUF_SIZE_MEDIUM] = "";
    for (int i = 0; i < 100 && !final[0]; i++) {
        char try[BUF_SIZE_MEDIUM];
        if (i == 0) snprintf(try, sizeof try, "%s", m.name);
        else snprintf(try, sizeof try, "%s-%d", m.name, i);
        char sd[PATH_MAX], rd[PATH_MAX];
        snprintf(sd, sizeof sd, "%s/%s", ship_state_base(), try);
        fmt_path(rd, sizeof rd, "%s/containers/%s", img_base(), try);
        if (access(sd, F_OK) != 0 && access(rd, F_OK) != 0) snprintf(final, sizeof final, "%s", try);
    }
    if (!final[0]) {
        fprintf(stderr, "minicontainer: unpack: too many copies of '%s' already here\n", m.name);
        char *const r[] = { "/usr/bin/rm", "-rf", stage, NULL };
        run_wait(r);
        return 1;
    }
    char croot[PATH_MAX], dstroot[PATH_MAX], dstparent[PATH_MAX], dststate[PATH_MAX];
    fmt_path(croot, sizeof croot, "%s/rootfs", cdir);
    fmt_path(dstroot, sizeof dstroot, "%s/containers/%s/rootfs", img_base(), final);
    fmt_path(dstparent, sizeof dstparent, "%s/containers/%s", img_base(), final);
    snprintf(dststate, sizeof dststate, "%s/%s", ship_state_base(), final);
    int ok = 0;
    if (ship_mkdirs(dstparent) == 0) {
        if (rename(croot, dstroot) == 0) ok = 1;
        else {
            char *const cp[] = { "/usr/bin/cp", "-a", croot, dstroot, NULL };
            if (run_wait(cp) == 0) {
                char *const rr[] = { "/usr/bin/rm", "-rf", croot, NULL };
                run_wait(rr);
                ok = 1;
            }
        }
    }
    char srcfg[PATH_MAX], srcargv[PATH_MAX], dstcfg[PATH_MAX], dstargv[PATH_MAX], dstptr[PATH_MAX];
    fmt_path(srcfg, sizeof srcfg, "%s/config", cdir);
    fmt_path(srcargv, sizeof srcargv, "%s/argv", cdir);
    fmt_path(dstcfg, sizeof dstcfg, "%s/config", dststate);
    fmt_path(dstargv, sizeof dstargv, "%s/argv", dststate);
    fmt_path(dstptr, sizeof dstptr, "%s/rootfs", dststate);
    if (!ok || ship_mkdirs(dststate) != 0 || ship_cp(srcfg, dstcfg) != 0 ||
        ship_cp(srcargv, dstargv) != 0 || ship_rewrite_rootfs(dstcfg, dstroot) != 0) {
        fprintf(stderr, "minicontainer: unpack: cannot install the container\n");
        char *const r1[] = { "/usr/bin/rm", "-rf", dstparent, NULL };
        run_wait(r1);
        char *const r2[] = { "/usr/bin/rm", "-rf", dststate, NULL };
        run_wait(r2);
        char *const r3[] = { "/usr/bin/rm", "-rf", stage, NULL };
        run_wait(r3);
        return 1;
    }
    {
        char srccmd[PATH_MAX], dstcmd[PATH_MAX];
        fmt_path(srccmd, sizeof srccmd, "%s/cmd", cdir);
        fmt_path(dstcmd, sizeof dstcmd, "%s/cmd", dststate);
        if (access(srccmd, R_OK) == 0) ship_cp(srccmd, dstcmd);
        char srcenv[PATH_MAX], dstenv[PATH_MAX];      /* applied on start (ns.c) */
        fmt_path(srcenv, sizeof srcenv, "%s/env", cdir);
        fmt_path(dstenv, sizeof dstenv, "%s/env", dststate);
        if (access(srcenv, R_OK) == 0) ship_cp(srcenv, dstenv);
    }
    write_file(dstptr, dstroot);
    {
        char pidp[PATH_MAX];
        fmt_path(pidp, sizeof pidp, "%s/pid", dststate);
        write_file(pidp, "0");
    }
    /* Say out loud about bind mounts: their host paths are not in the bundle. */
    {
        FILE *cf = fopen(dstcfg, "r");
        if (cf) {
            char line[PATH_MAX];
            while (fgets(line, sizeof line, cf)) {
                if (strncmp(line, "mount=", 6) == 0) {
                    char *nl = strchr(line, '\n');
                    if (nl) *nl = 0;
                    printf("  note: it uses a bind mount: %s - that host path must exist here too\n",
                           line + 6);
                }
            }
            fclose(cf);
        }
    }
    char *const r[] = { "/usr/bin/rm", "-rf", stage, NULL };
    run_wait(r);
    printf("unpacked: %s (stopped)\n", final);
    printf("  files: %s\n", dstroot);
    printf("  start: minicontainer start %s\n", final);
    return 0;
}

int do_ship_inspect(const char *bundle) {
    char stage[] = "/var/tmp/mc-ship-XXXXXX";
    if (!mkdtemp(stage)) {
        fprintf(stderr, "minicontainer: inspect: mkdtemp: %s\n", strerror(errno));
        return 1;
    }
    char *const tav[] = { "/usr/bin/tar", "-xf", (char *)bundle, "-C", stage, NULL };
    int rc = 1;
    if (run_wait(tav) != 0) {
        fprintf(stderr, "minicontainer: inspect: cannot read %s\n", bundle);
    } else {
        struct ship_manifest m;
        if (ship_manifest_read(stage, &m) < 0) {
            fprintf(stderr, "minicontainer: inspect: no manifest.json in %s\n", bundle);
        } else {
            printf("file:    %s\n", bundle);
            int portable = strcmp(m.kind, "portable") == 0;
            char vhave[BUF_SIZE_MEDIUM] = "";
            ship_variant_pick(stage, "", NULL, 0, NULL, 0, vhave, sizeof vhave);
            printf("kind:    %s\n", portable ? "container (base image + your files)"
                                    : strcmp(m.kind, "container") == 0
                                       ? "container (files + settings)" : "image (a program)");
            printf("name:    %s\n", m.name);
            if (portable) printf("base:    %s\n", m.base[0] ? m.base : "(not recorded)");
            if (vhave[0]) printf("runs on: %s\n", vhave);
            else printf("arch:    %s\n", m.arch[0] ? m.arch : "(not recorded)");
            printf("created: %s\n", m.created[0] ? m.created : "(not recorded)");
            if (portable) {
                printf("\ninside container.tar:\n");
                printf("  config      the saved run settings\n");
                printf("  delta.list  what this container added, changed or removed\n");
                printf("  rootfs/     only those files - the base comes from the target\n");
                printf("\nthe other machine needs the base image '%s' for its own CPU\n"
                       "  (it pulls it once, then unpacks): minicontainer ship --unpack %s\n",
                       m.base, bundle);
                rc = 0;
            } else if (strcmp(m.kind, "container") == 0) {
                printf("\ninside each variant: config, argv and a ready rootfs (base + your files)\n");
                printf("unpack it here:  minicontainer ship --unpack %s\n", bundle);
                printf("then start it:   minicontainer start <name printed by unpack>\n");
            } else {
                printf("\ninside image.tar: config.json, env, argv, meta, rootfs/\n");
                printf("unpack it here:  minicontainer import %s\n", bundle);
            }
            rc = 0;
        }
    }
    char *const r[] = { "/usr/bin/rm", "-rf", stage, NULL };
    run_wait(r);
    return rc;
}
