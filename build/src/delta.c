/* delta.c — manifest cua mot rootfs + delta A/M/D so voi base.
 *
 * Build ghi lai manifest cua base rootfs NGAY sau khi copy base (truoc moi
 * directive), roi so voi rootfs cuoi de sinh `delta`: chi liet ke path app
 * thay doi, khong snapshot ca rootfs (~50 MB/image).
 *
 * Manifest la thu muc + metadata + hash noi dung (FNV-1a 64 bit) cua file
 * thuong; symlink so target. Nho vay COPY de file cung size/mtime van duoc
 * phat hien, va quyen/owner duoc giu.
 */
#include "common.h"

#define MANIFEST_MAX 1000000

struct mc_file_ent {
    char *path;
    unsigned char type; /* 'd' dir, 'f' file, 'l' symlink, 'o' other */
    unsigned long long hash;
    long long size;
    long long mtime_sec;
    long mtime_nsec;
    unsigned mode;
    unsigned uid, gid;
};

struct mc_manifest {
    struct mc_file_ent *v;
    size_t n, cap;
};

static unsigned long long fnv_bytes(unsigned long long h, const void *p, size_t n) {
    const unsigned char *b = p;
    for (size_t i = 0; i < n; i++) {
        h ^= b[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static int hash_file(const char *path, unsigned long long *out) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        fprintf(stderr, "delta: open(%s): %s\n", path, strerror(errno));
        return -1;
    }
    unsigned char buf[BUF_SIZE_HUGE / 2];
    unsigned long long h = 1469598103934665603ULL;
    for (;;) {
        ssize_t r = read(fd, buf, sizeof buf);
        if (r < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return -1;
        }
        if (r == 0) break;
        h = fnv_bytes(h, buf, (size_t)r);
    }
    close(fd);
    *out = h;
    return 0;
}

static int manifest_add(struct mc_manifest *m, const char *path, const struct stat *st,
                        const char *full) {
    if (strchr(path, '\n')) return -1;
    if (m->n >= MANIFEST_MAX) return -1;
    if (m->n == m->cap) {
        size_t nc = m->cap ? m->cap * 2 : 256;
        struct mc_file_ent *nv = realloc(m->v, nc * sizeof *nv);
        if (!nv) return -1;
        m->v = nv;
        m->cap = nc;
    }
    struct mc_file_ent *e = &m->v[m->n];
    memset(e, 0, sizeof *e);
    e->path = strdup(path);
    if (!e->path) return -1;
    e->mode = (unsigned)(st->st_mode & 07777);
    e->uid = (unsigned)st->st_uid;
    e->gid = (unsigned)st->st_gid;
    e->size = (long long)st->st_size;
    e->mtime_sec = (long long)st->st_mtim.tv_sec;
    e->mtime_nsec = (long)st->st_mtim.tv_nsec;
    if (S_ISDIR(st->st_mode)) {
        e->type = 'd';
    } else if (S_ISLNK(st->st_mode)) {
        e->type = 'l';
        char target[PATH_MAX];
        ssize_t r = readlink(full, target, sizeof target - 1);
        if (r < 0) {
            fprintf(stderr, "delta: readlink(%s): %s\n", path, strerror(errno));
            free(e->path);
            return -1;
        }
        target[r] = 0;
        e->hash = fnv_bytes(1469598103934665603ULL, target, (size_t)r);
    } else if (S_ISREG(st->st_mode)) {
        e->type = 'f';
        if (hash_file(full, &e->hash) < 0) {
            fprintf(stderr, "delta: cannot hash %s: %s\n", path, strerror(errno));
            free(e->path);
            return -1;
        }
    } else {
        e->type = 'o';
    }
    m->n++;
    return 0;
}

static int manifest_walk_dev(struct mc_manifest *m, const char *root, const char *rel,
                             dev_t rootdev);

static int manifest_walk(struct mc_manifest *m, const char *root, const char *rel) {
    struct stat rst;
    if (lstat(root, &rst) < 0) return -1;
    return manifest_walk_dev(m, root, rel, rst.st_dev);
}

static int manifest_walk_dev(struct mc_manifest *m, const char *root, const char *rel,
                             dev_t rootdev) {
    char full[PATH_MAX];
    if (rel[0]) {
        if (fmt_path(full, sizeof full, "%s/%s", root, rel) < 0) return -1;
    } else {
        if (fmt_path(full, sizeof full, "%s", root) < 0) return -1;
    }
    DIR *d = opendir(full);
    if (!d) {
        fprintf(stderr, "delta: opendir(%s): %s\n", full, strerror(errno));
        return -1;
    }
    struct dirent *de;
    int rc = 0;
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        char nrel[PATH_MAX];
        if (rel[0]) {
            if (fmt_path(nrel, sizeof nrel, "%s/%s", rel, de->d_name) < 0) { rc = -1; break; }
        } else {
            if (fmt_path(nrel, sizeof nrel, "%s", de->d_name) < 0) { rc = -1; break; }
        }
        char nfull[PATH_MAX];
        if (fmt_path(nfull, sizeof nfull, "%s/%s", root, nrel) < 0) { rc = -1; break; }
        struct stat st;
        if (lstat(nfull, &st) < 0) {
            fprintf(stderr, "delta: lstat(%s): %s\n", nfull, strerror(errno));
            rc = -1;
            break;
        }
        /* A container rootfs has /proc, /dev and friends mounted while it runs:
         * they are not part of the filesystem, and walking them is endless. */
        if (st.st_dev != rootdev && !S_ISLNK(st.st_mode)) continue;
        if (manifest_add(m, nrel, &st, nfull) < 0) {
            fprintf(stderr, "delta: cannot record %s: %s\n", nrel, strerror(errno));
            rc = -1;
            break;
        }
        if (S_ISDIR(st.st_mode) && !S_ISLNK(st.st_mode)) {
            if (manifest_walk_dev(m, root, nrel, rootdev) < 0) { rc = -1; break; }
        }
    }
    closedir(d);
    return rc;
}

static int ent_cmp(const void *a, const void *b) {
    const struct mc_file_ent *x = a, *y = b;
    return strcmp(x->path, y->path);
}

int mc_manifest_build(const char *rootfs, struct mc_manifest **out) {
    struct mc_manifest *m = calloc(1, sizeof *m);
    if (!m) return -1;
    if (manifest_walk(m, rootfs, "") < 0) {
        mc_manifest_free(m);
        return -1;
    }
    if (m->n > 1) qsort(m->v, m->n, sizeof m->v[0], ent_cmp);
    *out = m;
    return 0;
}

void mc_manifest_free(struct mc_manifest *m) {
    if (!m) return;
    for (size_t i = 0; i < m->n; i++) free(m->v[i].path);
    free(m->v);
    free(m);
}

static const struct mc_file_ent *manifest_find(const struct mc_manifest *m, const char *path) {
    size_t lo = 0, hi = m->n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int c = strcmp(path, m->v[mid].path);
        if (c == 0) return &m->v[mid];
        if (c < 0) hi = mid;
        else lo = mid + 1;
    }
    return NULL;
}

/* Persist a manifest next to an image, so a later pack can tell what the
 * container added without needing the pristine image again. Text, one entry a
 * line: <type> <hash-hex> <mode> <uid> <gid> <size> <path> */
int mc_manifest_save(const struct mc_manifest *m, const char *path) {
    char tmp[PATH_MAX];
    if (fmt_path(tmp, sizeof tmp, "%s.tmp", path) < 0) return -1;
    FILE *f = fopen(tmp, "w");
    if (!f) return -1;
    for (size_t i = 0; i < m->n; i++) {
        const struct mc_file_ent *e = &m->v[i];
        if (fprintf(f, "%c %016llx %o %u %u %lld %lld.%ld %s\n", e->type,
                    (unsigned long long)e->hash, e->mode, e->uid, e->gid, e->size,
                    e->mtime_sec, e->mtime_nsec, e->path) < 0) {
            fclose(f);
            unlink(tmp);
            return -1;
        }
    }
    if (fclose(f) != 0) { unlink(tmp); return -1; }
    return rename(tmp, path);
}

int mc_manifest_load(const char *path, struct mc_manifest **out) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    struct mc_manifest *m = calloc(1, sizeof *m);
    if (!m) { fclose(f); return -1; }
    char line[PATH_MAX + 128];
    while (fgets(line, sizeof line, f)) {
        char type, hex[32], mode[16], mt[40];
        unsigned uid, gid;
        long long size;
        char rel[PATH_MAX];
        if (sscanf(line, " %c %31s %15s %u %u %lld %39s %[^\n]", &type, hex, mode, &uid, &gid,
                   &size, mt, rel) != 8) {
            free(m->v);
            free(m);
            fclose(f);
            return -1;
        }
        if (m->n == m->cap) {
            size_t nc = m->cap ? m->cap * 2 : 256;
            struct mc_file_ent *nv = realloc(m->v, nc * sizeof *nv);
            if (!nv) { free(m->v); free(m); fclose(f); return -1; }
            m->v = nv;
            m->cap = nc;
        }
        struct mc_file_ent *e = &m->v[m->n];
        memset(e, 0, sizeof *e);
        e->path = strdup(rel);
        if (!e->path) { free(m->v); free(m); fclose(f); return -1; }
        e->type = (unsigned char)type;
        e->hash = strtoull(hex, NULL, 16);
        e->mode = (unsigned)strtoul(mode, NULL, 8);
        e->uid = uid;
        e->gid = gid;
        e->size = size;
        {
            char *dot = strchr(mt, '.');
            if (dot) {
                *dot = 0;
                e->mtime_nsec = strtol(dot + 1, NULL, 10);
            }
            e->mtime_sec = strtoll(mt, NULL, 10);
        }
        m->n++;
    }
    fclose(f);
    *out = m;
    return 0;
}

int mc_manifest_has(const struct mc_manifest *m, const char *path) {
    return manifest_find(m, path) != NULL;
}

static int ent_same(const struct mc_file_ent *a, const struct mc_file_ent *b) {
    if (a->type != b->type) return 0;
    if (a->uid != b->uid || a->gid != b->gid || a->mode != b->mode) return 0;
    if (a->type == 'd') return 1; /* size/mtime cua dir doi khi them con */
    if (a->type == 'l') return a->hash == b->hash;
    if (a->type == 'f')
        return a->size == b->size && a->hash == b->hash &&
               a->mtime_sec == b->mtime_sec && a->mtime_nsec == b->mtime_nsec;
    return 1;
}

/* Gop 2 mang da sort; base = rootfs truoc directive, cur = rootfs cuoi. */
static int manifest_merge(const struct mc_manifest *base, const struct mc_manifest *cur,
                          int (*cb)(char op, const char *path, void *ctx), void *ctx) {
    size_t i = 0, j = 0;
    while (i < base->n || j < cur->n) {
        int c;
        if (i >= base->n) c = 1;
        else if (j >= cur->n) c = -1;
        else c = strcmp(base->v[i].path, cur->v[j].path);
        if (c < 0) {
            if (cb('D', base->v[i].path, ctx) < 0) return -1;
            i++;
        } else if (c > 0) {
            if (cb('A', cur->v[j].path, ctx) < 0) return -1;
            j++;
        } else {
            if (!ent_same(&base->v[i], &cur->v[j])) {
                if (cb('M', cur->v[j].path, ctx) < 0) return -1;
            }
            i++;
            j++;
        }
    }
    return 0;
}

struct delta_file_ctx {
    FILE *f;
    int err;
};

static int delta_emit(char op, const char *path, void *vctx) {
    struct delta_file_ctx *c = vctx;
    if (fprintf(c->f, "%c %s\n", op, path) < 0) {
        c->err = 1;
        return -1;
    }
    return 0;
}

int mc_manifest_delta(const struct mc_manifest *base, const struct mc_manifest *cur,
                      const char *outpath) {
    FILE *f = fopen(outpath, "w");
    if (!f) return -1;
    struct delta_file_ctx c = { .f = f, .err = 0 };
    int rc = manifest_merge(base, cur, delta_emit, &c);
    if (fclose(f) != 0 || c.err) rc = -1;
    return rc;
}

int mc_manifest_diff(const struct mc_manifest *base, const struct mc_manifest *cur,
                     int (*cb)(char op, const char *path, void *ctx), void *ctx) {
    return manifest_merge(base, cur, cb, ctx);
}
