/* docker.c — optional Docker-CLI compatibility façade for `run`.
 *
 * This does not run Docker and does not pretend to be a full Docker parser.
 * It translates the flags minicontainer can honour, rejects the rest, and
 * re-execs the same binary as `run`. The point is UX: users can keep
 * `--device`, `--entrypoint`, `-v`, `--name`, `-e`, ... in muscle memory.
 */
#include "common.h"

#define DOCKER_MAX_ARGS 256

static void docker_need(const char *opt) {
    fprintf(stderr, "minicontainer: docker: %s needs a value\n", opt);
    exit(1);
}

static void docker_unknown(const char *opt) {
    fprintf(stderr,
            "minicontainer: docker: unsupported option %s\n"
            "  supported: --name --device -e/--env -v/--volume --mount --workdir\n"
            "  -u/--user -p/--publish --network --rm --init --read-only --restart\n"
            "  --entrypoint --memory/-m --cpus --hostname -d/--detach\n"
            "  no-op: -i/-t/-it/-dit (stdio is inherited; no TTY is allocated)\n",
            opt);
    exit(1);
}

/* Docker's -i/-t allocate a pseudo-TTY; this runtime inherits stdio instead.
 * Accept them (and bundles like -dit) as no-ops so muscle memory works, but
 * still map -d. Only bundles made of d/i/t qualify, so -v/-p/-e fall through
 * to their own handlers. */
static int take_stdio_bundle(const char *a, int *detach) {
    if (a[0] != '-' || a[1] == '-' || a[1] == '\0') return 0;
    for (const char *p = a + 1; *p; p++)
        if (*p != 'd' && *p != 'i' && *p != 't') return 0;
    if (strchr(a + 1, 'd')) *detach = 1;
    return 1;
}

static const char *take_long(int argc, char **argv, int *i, const char *name) {
    const char *a = argv[*i];
    size_t n = strlen(name);
    if (strncmp(a, name, n) == 0 && a[n] == '=') return a + n + 1;
    if (strcmp(a, name) == 0) {
        if (++*i >= argc) docker_need(name);
        return argv[*i];
    }
    return NULL;
}

static const char *take_short(int argc, char **argv, int *i, char s) {
    const char *a = argv[*i];
    if (a[0] != '-' || a[1] != s) return NULL;
    if (a[2] == '=') return a + 3;
    if (a[2] != '\0') return NULL;
    if (++*i >= argc) {
        char o[3] = { '-', s, 0 };
        docker_need(o);
    }
    return argv[*i];
}

static int is_flag(const char *a, const char *name) { return strcmp(a, name) == 0; }

static void add_arg(char **out, int *n, const char *v) {
    if (*n >= DOCKER_MAX_ARGS - 1) {
        fprintf(stderr, "minicontainer: docker: too many arguments\n");
        exit(1);
    }
    out[(*n)++] = (char *)v;
}

/* Docker --mount type=bind,src=HOST,dst=CTR[,readonly] -> minicontainer spec. */
static char *translate_mount(const char *v) {
    char tmp[PATH_MAX * 2];
    if (strlen(v) >= sizeof tmp) {
        fprintf(stderr, "minicontainer: docker: --mount value too long\n");
        return NULL;
    }
    snprintf(tmp, sizeof tmp, "%s", v);
    char *src = NULL, *dst = NULL;
    int ro = 0, bind = 0;
    char *save = NULL;
    for (char *p = strtok_r(tmp, ",", &save); p; p = strtok_r(NULL, ",", &save)) {
        if (strcmp(p, "type=bind") == 0) bind = 1;
        else if (strncmp(p, "type=", 5) == 0) {
            fprintf(stderr, "minicontainer: docker: --mount type=%s unsupported; only bind\n", p + 5);
            return NULL;
        } else if (strncmp(p, "src=", 4) == 0) src = p + 4;
        else if (strncmp(p, "source=", 7) == 0) src = p + 7;
        else if (strncmp(p, "dst=", 4) == 0) dst = p + 4;
        else if (strncmp(p, "target=", 7) == 0) dst = p + 7;
        else if (strcmp(p, "readonly") == 0 || strcmp(p, "ro") == 0 ||
                 strcmp(p, "readonly=true") == 0 || strcmp(p, "ro=true") == 0) ro = 1;
        else {
            fprintf(stderr, "minicontainer: docker: --mount option unsupported: %s\n", p);
            return NULL;
        }
    }
    if (!bind || !src || !*src || !dst || !*dst) {
        fprintf(stderr, "minicontainer: docker: --mount wants type=bind,src=HOST,dst=CTR[,readonly]\n");
        return NULL;
    }
    char spec[PATH_MAX * 2];
    if (snprintf(spec, sizeof spec, "bind:%s:%s%s", src, dst, ro ? ":ro" : "") >= (int)sizeof spec) {
        fprintf(stderr, "minicontainer: docker: --mount value too long\n");
        return NULL;
    }
    return strdup(spec);
}

void print_docker_help(const char *prog) {
    fprintf(stderr,
        "Usage: %s docker run [Docker-like options] IMAGE [COMMAND [ARG...]]\n\n"
        "Translate the flags we can honour, then exec `%s run`. This is a\n"
        "compatibility facade, not Docker-in-Docker and not a full Docker CLI.\n\n"
        "Supported: --name --device -e/--env -v/--volume --mount --workdir\n"
        "  -u/--user -p/--publish --network=host|none|bridge --rm --init\n"
        "  --read-only --restart --entrypoint --memory/-m --cpus --hostname\n"
        "  -d/--detach --dry-run (print the translated command and exit)\n\n"
        "Accepted as no-ops: -i, -t, -it, -dit (stdio is inherited, no TTY is\n"
        "allocated). Unsupported flags fail loudly; they are not ignored.\n",
        prog, prog);
}

int do_docker(int argc, char **argv) {
    if (argc < 3) { print_docker_help(argv[0]); return 1; }
    if (strcmp(argv[2], "--help") == 0 || strcmp(argv[2], "-h") == 0) {
        print_docker_help(argv[0]);
        return 0;
    }
    int i = 2;
    if (strcmp(argv[i], "run") == 0) i++;
    else { fprintf(stderr, "minicontainer: docker: only `run` is supported\n"); return 1; }

    char exe[PATH_MAX];
    ssize_t en = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (en < 0) snprintf(exe, sizeof exe, "%s", argv[0]);
    else exe[en] = 0;

    char *out[DOCKER_MAX_ARGS];
    int n = 0;
    add_arg(out, &n, exe);
    add_arg(out, &n, "run");

    const char *image = NULL;
    const char *entrypoint = NULL;
    int dry = 0, detach = 0;
    for (; i < argc; i++) {
        const char *a = argv[i];
        const char *v = NULL;
        if (strcmp(a, "--") == 0) { if (++i < argc) image = argv[i]; i++; break; }
        if (a[0] != '-') { image = a; i++; break; }
        if (is_flag(a, "--help") || is_flag(a, "-h")) { print_docker_help(argv[0]); return 0; }
        if (is_flag(a, "--dry-run")) { dry = 1; continue; }
        if (is_flag(a, "--detach")) { detach = 1; continue; }
        { int d = 0; if (take_stdio_bundle(a, &d)) { if (d) detach = 1; continue; } }
        if (is_flag(a, "--rm")) { add_arg(out, &n, "--rm"); continue; }
        if (is_flag(a, "--init")) { add_arg(out, &n, "--init"); continue; }
        if (is_flag(a, "--read-only")) { add_arg(out, &n, "--read-only"); continue; }
        if ((v = take_long(argc, argv, &i, "--name"))) { add_arg(out, &n, "--name"); add_arg(out, &n, v); continue; }
        if ((v = take_long(argc, argv, &i, "--device"))) { add_arg(out, &n, "--device"); add_arg(out, &n, v); continue; }
        if ((v = take_long(argc, argv, &i, "--env")) || (v = take_short(argc, argv, &i, 'e'))) {
            add_arg(out, &n, "--env"); add_arg(out, &n, v); continue;
        }
        if ((v = take_long(argc, argv, &i, "--volume")) || (v = take_short(argc, argv, &i, 'v'))) {
            add_arg(out, &n, "--volume"); add_arg(out, &n, v); continue;
        }
        if ((v = take_long(argc, argv, &i, "--mount"))) {
            char *spec = translate_mount(v);
            if (!spec) return 1;
            add_arg(out, &n, "--mount"); add_arg(out, &n, spec); continue;
        }
        if ((v = take_long(argc, argv, &i, "--workdir")) || (v = take_short(argc, argv, &i, 'w'))) {
            add_arg(out, &n, "--workdir"); add_arg(out, &n, v); continue;
        }
        if ((v = take_long(argc, argv, &i, "--user")) || (v = take_short(argc, argv, &i, 'u'))) {
            add_arg(out, &n, "--user"); add_arg(out, &n, v); continue;
        }
        if ((v = take_long(argc, argv, &i, "--publish")) || (v = take_short(argc, argv, &i, 'p'))) {
            add_arg(out, &n, "--publish"); add_arg(out, &n, v); continue;
        }
        if ((v = take_long(argc, argv, &i, "--hostname"))) {
            add_arg(out, &n, "--hostname"); add_arg(out, &n, v); continue;
        }
        if ((v = take_long(argc, argv, &i, "--restart"))) {
            add_arg(out, &n, "--restart"); add_arg(out, &n, v); continue;
        }
        if ((v = take_long(argc, argv, &i, "--entrypoint"))) {
            if (!v[0])
                fprintf(stderr, "minicontainer: docker: --entrypoint= is empty; keeping the "
                                "image entrypoint (this facade cannot clear it)\n");
            entrypoint = v;
            continue;
        }
        if ((v = take_long(argc, argv, &i, "--network"))) {
            const char *mc = strcmp(v, "host") == 0 ? "host" :
                            strcmp(v, "none") == 0 ? "isolated" :
                            strcmp(v, "bridge") == 0 ? "bridge" : NULL;
            if (!mc) { fprintf(stderr, "minicontainer: docker: --network=%s unsupported (host|none|bridge)\n", v); return 1; }
            add_arg(out, &n, "--net"); add_arg(out, &n, mc); continue;
        }
        if ((v = take_long(argc, argv, &i, "--memory")) || (v = take_short(argc, argv, &i, 'm'))) {
            add_arg(out, &n, "--ram"); add_arg(out, &n, v); continue;
        }
        if ((v = take_long(argc, argv, &i, "--cpus"))) {
            char *end = NULL;
            errno = 0;
            double x = strtod(v, &end);
            if (errno || end == v || *end || x != x || x <= 0 || x > 1.0) {
                fprintf(stderr, "minicontainer: docker: --cpus must be (0,1] for this CPU-percent runtime\n");
                return 1;
            }
            /* Native --cpu is an integer percentage of one core, so anything
             * below 1% cannot be expressed. Fail here instead of rounding to
             * --cpu 0, which run rejects further down. */
            double pct_d = x * 100.0;
            if (pct_d < 1.0) {
                fprintf(stderr, "minicontainer: docker: --cpus=%s is finer than this runtime "
                                "can express (1%% of one core); use --cpus>=0.01\n", v);
                return 1;
            }
            long pct = (long)(pct_d + 0.5);
            if (pct < 1) pct = 1;
            if (pct > 100) pct = 100;
            char *buf = malloc(BUF_SIZE_SMALL);
            if (!buf) { fprintf(stderr, "minicontainer: docker: out of memory\n"); return 1; }
            snprintf(buf, BUF_SIZE_SMALL, "%ld", pct);
            add_arg(out, &n, "--cpu"); add_arg(out, &n, buf); continue;
        }
        docker_unknown(a);
    }
    if (!image) { fprintf(stderr, "minicontainer: docker: missing IMAGE\n"); return 1; }

    if (detach) add_arg(out, &n, "--detach");
    add_arg(out, &n, "--image");
    add_arg(out, &n, image);
    if (entrypoint && entrypoint[0]) add_arg(out, &n, entrypoint);
    for (; i < argc; i++) add_arg(out, &n, argv[i]);
    out[n] = NULL;

    if (dry) {
        for (int k = 0; k < n; k++) printf("%s%s", k ? " " : "", out[k]);
        putchar('\n');
        return 0;
    }
    execv(out[0], out);
    fprintf(stderr, "minicontainer: docker: exec %s: %s\n", out[0], strerror(errno));
    return 1;
}
