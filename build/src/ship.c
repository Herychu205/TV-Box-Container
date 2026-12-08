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

/* A static qemu-user for '<arch>', or NULL. Keep the names in step with run.c. */
static int ship_qemu_for(const char *arch, char *out, size_t n) {
    const char *q = NULL;
    if (strcmp(arch, "aarch64") == 0) q = "qemu-aarch64-static";
    else if (strcmp(arch, "x86_64") == 0) q = "qemu-x86_64-static";
    else if (strcmp(arch, "armv7l") == 0) q = "qemu-arm-static";
    else if (strcmp(arch, "riscv64") == 0) q = "qemu-riscv64-static";
    else if (strcmp(arch, "i386") == 0) q = "qemu-i386-static";
    if (!q) return -1;
    static const char *const dirs[] = { "/usr/bin", "/usr/local/bin", "/bin", "/usr/sbin" };
    for (size_t i = 0; i < sizeof dirs / sizeof dirs[0]; i++) {
        char p[PATH_MAX];
        if (fmt_path(p, sizeof p, "%s/%s", dirs[i], q) == 0 && access(p, X_OK) == 0) {
            snprintf(out, n, "%s", p);
            return 0;
        }
    }
    return -1;
}

/* Rewrite one key in a saved config, keeping the rest as it is. */
static int ship_cfg_set(const char *path, const char *key, const char *val) {
    char tmp[PATH_MAX];
    if (fmt_path(tmp, sizeof tmp, "%s.tmp", path) < 0) return -1;
    FILE *in = fopen(path, "r"), *out = fopen(tmp, "w");
    if (!in || !out) { if (in) fclose(in); if (out) fclose(out); return -1; }
    size_t kl = strlen(key);
    char line[BUF_SIZE_MEDIUM];
    int done = 0;
    while (fgets(line, sizeof line, in)) {
        if (strncmp(line, key, kl) == 0 && line[kl] == '=') {
            fprintf(out, "%s=%s\n", key, val);
            done = 1;
        } else {
            fputs(line, out);
        }
    }
    if (!done) fprintf(out, "%s=%s\n", key, val);
    fclose(in);
    if (fclose(out) != 0) return -1;
    return rename(tmp, path);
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
        /* Copy the contents, not the directory itself: the parent usually exists
         * already and `cp -a src dst` would nest it (opt/app/app/...). */
        char sd[PATH_MAX], dd[PATH_MAX];
        if (fmt_path(sd, sizeof sd, "%s/.", src) < 0 || fmt_path(dd, sizeof dd, "%s/.", dst) < 0)
            return -1;
        if (ship_mkdirs(dst) != 0) return -1;
        char *const cpd[] = { "/usr/bin/cp", "-a", sd, dd, NULL };
        return run_wait(cpd);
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

int do_ship_portable(const char *id, const char *out) {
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
    char base[PATH_MAX];
    if (!image[0] || img_rootfs(image, base, sizeof base) != 0 || access(base, F_OK) != 0) {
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
    char cdir[PATH_MAX], ccfg[PATH_MAX], cargv[PATH_MAX], drstage[PATH_MAX], dlist[PATH_MAX];
    fmt_path(cdir, sizeof cdir, "%s/container", stage);
    fmt_path(ccfg, sizeof ccfg, "%s/config", cdir);
    fmt_path(cargv, sizeof cargv, "%s/argv", cdir);
    fmt_path(drstage, sizeof drstage, "%s/rootfs", cdir);
    fmt_path(dlist, sizeof dlist, "%s/delta.list", cdir);
    int rc = 1;
    if (ship_mkdirs(drstage) != 0 || ship_cp(cfg, ccfg) != 0) {
        fprintf(stderr, "minicontainer: ship: cannot stage the container\n");
        goto out;
    }
    {
        char srcargv[PATH_MAX];
        fmt_path(srcargv, sizeof srcargv, "%s/argv", dir);
        if (access(srcargv, R_OK) == 0) ship_cp(srcargv, cargv);
    }
    {
        char srccmd[PATH_MAX], dstcmd[PATH_MAX];
        fmt_path(srccmd, sizeof srccmd, "%s/cmd", dir);
        fmt_path(dstcmd, sizeof dstcmd, "%s/cmd", cdir);
        if (access(srccmd, R_OK) == 0) ship_cp(srccmd, dstcmd);
    }
    {   /* delta.list + the files it names */
        FILE *lf = fopen(dlist, "w");
        if (!lf) { fprintf(stderr, "minicontainer: ship: cannot write the delta list\n"); goto out; }
        for (size_t i = 0; i < pl.n; i++) {
            fprintf(lf, "%s\n", pl.v[i]);
            if (pl.v[i][0] != 'D')
                if (portable_copy(rootfs, pl.v[i] + 2, drstage) != 0) {
                    fprintf(stderr, "minicontainer: ship: cannot copy /%s\n", pl.v[i] + 2);
                    fclose(lf);
                    goto out;
                }
        }
        fclose(lf);
    }
    char ctar[PATH_MAX];
    fmt_path(ctar, sizeof ctar, "%s/container.tar", stage);
    {
        char *const tav[] = { "/usr/bin/tar", "-cf", ctar, "-C", cdir,
                              "--numeric-owner", "--xattrs", "--xattrs-include=*", ".", NULL };
        if (run_wait(tav) != 0) {
            fprintf(stderr, "minicontainer: ship: cannot archive the delta\n");
            goto out;
        }
    }
    char hex[65] = "", buf[BUF_SIZE_XLARGE];
    {
        char *const sh[] = { "/usr/bin/sha256sum", ctar, NULL };
        if (run_capture(sh, buf, sizeof buf) != 0 || strlen(buf) < 64) {
            fprintf(stderr, "minicontainer: ship: cannot hash container.tar\n");
            goto out;
        }
        memcpy(hex, buf, 64);
        hex[64] = 0;
    }
    struct stat st;
    long long sz = (stat(ctar, &st) == 0) ? (long long)st.st_size : 0;
    char ts[BUF_SIZE_SMALL];
    time_t now = time(NULL);
    struct tm tmv;
    gmtime_r(&now, &tmv);
    strftime(ts, sizeof ts, "%Y-%m-%dT%H:%M:%SZ", &tmv);
    char mpath[PATH_MAX], mbuf[BUF_SIZE_XLARGE];
    fmt_path(mpath, sizeof mpath, "%s/manifest.json", stage);
    snprintf(mbuf, sizeof mbuf,
             "{\n  \"kind\": \"portable\",\n  \"name\": \"%s\",\n  \"base\": \"%s\",\n"
             "  \"arch\": \"%s\",\n  \"sha256\": \"%s\",\n  \"size\": %lld,\n"
             "  \"created\": \"%s\"\n}\n",
             id, image, MC_ARCH, hex, sz, ts);
    write_file(mpath, mbuf);
    {
        char *const tav2[] = { "/usr/bin/tar", "-czf", (char *)out, "-C", stage, ".", NULL };
        if (run_wait(tav2) != 0) {
            fprintf(stderr, "minicontainer: ship: cannot write %s\n", out);
            goto out;
        }
    }
    printf("ship: portable bundle %s -> %s\n", id, out);
    printf("      base image: %s (the other machine fetches its own %s build)\n", image, MC_ARCH);
    printf("      files carried: %zu (changed or added by this container)\n", pl.n);
    rc = 0;
out:
    {
        char *const r[] = { "/usr/bin/rm", "-rf", stage, NULL };
        run_wait(r);
    }
    pl_free(&pl);
    return rc;
}

int do_ship_container(const char *id, const char *out) {
    if (!valid_name(id)) {
        fprintf(stderr, "minicontainer: ship: invalid container id\n");
        return 1;
    }
    char dir[PATH_MAX], f[PATH_MAX], cfg[PATH_MAX], rootfs[PATH_MAX];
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
    fmt_path(f, sizeof f, "%s/pid", dir);
    {
        char pb[64];
        if (read_small(f, pb, sizeof pb) == 0 && atoi(pb) > 0 && kill((pid_t)atoi(pb), 0) == 0)
            printf("ship: note: '%s' is running - files may change while they are packed\n", id);
    }

    char stage[] = "/var/tmp/mc-ship-XXXXXX";
    if (!mkdtemp(stage)) {
        fprintf(stderr, "minicontainer: ship: mkdtemp: %s\n", strerror(errno));
        return 1;
    }
    char cdir[PATH_MAX], ccfg[PATH_MAX], cargv[PATH_MAX], srcargv[PATH_MAX], dstroot[PATH_MAX];
    fmt_path(cdir, sizeof cdir, "%s/container", stage);
    fmt_path(ccfg, sizeof ccfg, "%s/config", cdir);
    fmt_path(cargv, sizeof cargv, "%s/argv", cdir);
    fmt_path(srcargv, sizeof srcargv, "%s/argv", dir);
    fmt_path(dstroot, sizeof dstroot, "%s/rootfs", cdir);
    int rc = 1;
    if (ship_mkdirs(cdir) != 0 || ship_cp(cfg, ccfg) != 0 || ship_cp(srcargv, cargv) != 0) {
        fprintf(stderr, "minicontainer: ship: cannot stage the container\n");
        goto out;
    }
    {   /* ps reads this one line; keep it with the bundle */
        char srccmd[PATH_MAX], dstcmd[PATH_MAX];
        fmt_path(srccmd, sizeof srccmd, "%s/cmd", dir);
        fmt_path(dstcmd, sizeof dstcmd, "%s/cmd", cdir);
        if (access(srccmd, R_OK) == 0) ship_cp(srccmd, dstcmd);
    }
    /* Hardlinks: no data copy when /var/tmp and the rootfs share a filesystem. */
    {
        char *const hl[] = { "/usr/bin/cp", "-al", rootfs, dstroot, NULL };
        if (run_wait(hl) != 0) {
            char *const rr[] = { "/usr/bin/rm", "-rf", dstroot, NULL };
            run_wait(rr);
            char *const cp[] = { "/usr/bin/cp", "-a", rootfs, dstroot, NULL };
            if (run_wait(cp) != 0) {
                fprintf(stderr, "minicontainer: ship: cannot copy the rootfs\n");
                goto out;
            }
        }
    }
    char ctar[PATH_MAX];
    fmt_path(ctar, sizeof ctar, "%s/container.tar", stage);
    {
        char *const tav[] = { "/usr/bin/tar", "-cf", ctar, "-C", cdir,
                              "--numeric-owner", "--xattrs", "--xattrs-include=*", ".", NULL };
        if (run_wait(tav) != 0) {
            fprintf(stderr, "minicontainer: ship: cannot archive the container\n");
            goto out;
        }
    }
    char hex[65] = "", buf[BUF_SIZE_XLARGE];
    {
        char *const sh[] = { "/usr/bin/sha256sum", ctar, NULL };
        if (run_capture(sh, buf, sizeof buf) != 0 || strlen(buf) < 64) {
            fprintf(stderr, "minicontainer: ship: cannot hash container.tar\n");
            goto out;
        }
        memcpy(hex, buf, 64);
        hex[64] = 0;
    }
    struct stat st;
    long long sz = (stat(ctar, &st) == 0) ? (long long)st.st_size : 0;
    char ts[BUF_SIZE_SMALL];
    time_t now = time(NULL);
    struct tm tmv;
    gmtime_r(&now, &tmv);
    strftime(ts, sizeof ts, "%Y-%m-%dT%H:%M:%SZ", &tmv);
    char mpath[PATH_MAX], mb[BUF_SIZE_XLARGE];
    fmt_path(mpath, sizeof mpath, "%s/manifest.json", stage);
    snprintf(mb, sizeof mb,
             "{\n  \"kind\": \"container\",\n  \"name\": \"%s\",\n  \"arch\": \"%s\",\n"
             "  \"sha256\": \"%s\",\n  \"size\": %lld,\n  \"created\": \"%s\"\n}\n",
             id, MC_ARCH, hex, sz, ts);
    write_file(mpath, mb);
    {
        char *const tav2[] = { "/usr/bin/tar", "-czf", (char *)out, "-C", stage, ".", NULL };
        if (run_wait(tav2) != 0) {
            fprintf(stderr, "minicontainer: ship: cannot write %s\n", out);
            goto out;
        }
    }
    printf("ship: container %s -> %s\n", id, out);
    printf("  carries the whole rootfs and the saved settings; unpack it on a machine with %s\n", MC_ARCH);
    rc = 0;
out:
    {
        char *const r[] = { "/usr/bin/rm", "-rf", stage, NULL };
        run_wait(r);
    }
    return rc;
}

/* Unpack a bundle. Container bundles land as a stopped container; an image
 * bundle (made by `export`) is handed to do_import(). */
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
        /* native again: the base is this machine's own build */
        {
            char cfgp[PATH_MAX];
            fmt_path(cfgp, sizeof cfgp, "%s/config", cdir);
            ship_cfg_set(cfgp, "emulate", "0");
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
    char qemu[PATH_MAX] = "";
    int emulated = 0;
    if (m.arch[0] && strcmp(m.arch, MC_ARCH) != 0) {
        /* A rootfs holds real binaries of its own architecture. The bundle does
         * not get bigger: the machine needs one static interpreter, and the
         * container then runs through it. */
        if (ship_qemu_for(m.arch, qemu, sizeof qemu) == 0) {
            emulated = 1;
            printf("unpack: this is a %s container and this machine is %s.\n"
                   "        It will run under %s (4-20x slower, same files).\n",
                   m.arch, MC_ARCH, qemu);
        } else {
            fprintf(stderr,
                    "minicontainer: unpack: this bundle is a %s container, this machine is %s,\n"
                    "  and no qemu for %s is installed here.\n"
                    "  Install it once, then unpack again:   apt install qemu-user-static\n"
                    "  (or use an image bundle: minicontainer export/import)\n",
                    m.arch, MC_ARCH, m.arch);
            char *const r[] = { "/usr/bin/rm", "-rf", stage, NULL };
            run_wait(r);
            return 1;
        }
    }
    if (!valid_name(m.name) || !m.sha[0]) {
        fprintf(stderr, "minicontainer: unpack: manifest missing name/sha256\n");
        char *const r[] = { "/usr/bin/rm", "-rf", stage, NULL };
        run_wait(r);
        return 1;
    }
    char ctar[PATH_MAX], hex[65] = "", buf[BUF_SIZE_XLARGE];
    fmt_path(ctar, sizeof ctar, "%s/container.tar", stage);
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
        ship_cp(srcargv, dstargv) != 0 || ship_rewrite_rootfs(dstcfg, dstroot) != 0 ||
        (emulated && ship_cfg_set(dstcfg, "emulate", "1") != 0)) {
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
            printf("kind:    %s\n", portable ? "portable container (base image + your files)"
                                    : strcmp(m.kind, "container") == 0
                                       ? "container (files + settings)" : "image (a program)");
            printf("name:    %s\n", m.name);
            if (portable) printf("base:    %s\n", m.base[0] ? m.base : "(not recorded)");
            printf("arch:    %s\n", m.arch[0] ? m.arch : "(not recorded)");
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
                printf("\ninside container.tar:\n");
                printf("  config    the saved run settings (network, ram, cpu, ports, mounts)\n");
                printf("  argv      the command the container runs\n");
                printf("  rootfs/   the whole filesystem, including the project files\n");
                printf("\nunpack it here:  minicontainer ship --unpack %s\n", bundle);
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
