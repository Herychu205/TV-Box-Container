/* multiarch.c — a base image's rootfs for another CPU, for `ship --arch`.
 *
 * mc_base_for_arch(): the native CPU reads the store; another CPU pulls that
 * platform once into /var/tmp/mc-base-<arch> and reuses it. No qemu.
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

/* ---- arch + ELF ------------------------------------------------------- */

static const char *oci_arch(const char *a) {
    if (!strcmp(a, "x86_64")) return "amd64";
    if (!strcmp(a, "aarch64")) return "arm64";
    if (!strcmp(a, "armv7l")) return "arm";
    if (!strcmp(a, "i386")) return "386";
    return a;
}

/* ---- delta list ------------------------------------------------------- */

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
