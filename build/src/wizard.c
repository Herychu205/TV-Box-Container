/* wizard.c - hoi vai cau de tao lenh run, khong can nho flag. */
#include "common.h"
#include <sys/stat.h>

#define WIZ_NAME_LEN 64
#define WIZ_LINE 512

static void trim_nl(char *s) {
    size_t n = strlen(s);
    while (n > 0 && (s[n-1] == '\n' || s[n-1] == '\r')) s[--n] = 0;
}

static void copy_trunc(char *dst, size_t n, const char *src) {
    if (!n) return;
    size_t len = strlen(src);
    if (len >= n) len = n - 1;
    memcpy(dst, src, len);
    dst[len] = 0;
}

static int ask(const char *prompt, const char *def, char *out, size_t n) {
    char line[WIZ_LINE];
    for (;;) {
        printf("%s", prompt);
        if (def && *def) printf(" [%s]", def);
        printf(": ");
        fflush(stdout);
        if (!fgets(line, sizeof line, stdin)) { putchar('\n'); return -1; }
        trim_nl(line);
        if (!line[0] && def) copy_trunc(out, n, def);
        else copy_trunc(out, n, line);
        if (out[0]) return 0;
        printf("  -> cannot be empty\n");
    }
}

static int ask_opt(const char *prompt, const char *def, char *out, size_t n) {
    char line[WIZ_LINE];
    printf("%s", prompt);
    if (def && *def) printf(" [%s]", def);
    printf(": ");
    fflush(stdout);
    if (!fgets(line, sizeof line, stdin)) { putchar('\n'); return -1; }
    trim_nl(line);
    if (!line[0] && def) copy_trunc(out, n, def);
    else copy_trunc(out, n, line);
    return 0;
}

static int ask_yesno(const char *prompt, int def) {
    char line[32];
    for (;;) {
        printf("%s [%s]: ", prompt, def ? "Y/n" : "y/N");
        fflush(stdout);
        if (!fgets(line, sizeof line, stdin)) { putchar('\n'); return -1; }
        trim_nl(line);
        if (!line[0]) return def;
        if (!strcmp(line, "y") || !strcmp(line, "Y") || !strcmp(line, "yes")) return 1;
        if (!strcmp(line, "n") || !strcmp(line, "N") || !strcmp(line, "no")) return 0;
        printf("  -> answer y or n\n");
    }
}

static int choose(const char *title, const char *const *opts, int n, int def) {
    printf("\n%s\n", title);
    for (int i = 0; i < n; i++)
        printf("  %d) %s%s\n", i + 1, opts[i], i + 1 == def ? "  (default)" : "");
    char d[16];
    snprintf(d, sizeof d, "%d", def);
    for (;;) {
        char line[32];
        if (ask("Choose", d, line, sizeof line) < 0) return -1;
        char *end = NULL;
        long v = strtol(line, &end, 10);
        if (end && *end == 0 && v >= 1 && v <= n) return (int)v;
        printf("  -> pick a number from 1 to %d\n", n);
    }
}

static int image_exists(const char *name) {
    char p[PATH_MAX];
    if (fmt_path(p, sizeof p, "%s/images/%s/meta", img_base(), name) < 0) return 0;
    return access(p, R_OK) == 0;
}

static void norm_ref(const char *ref, char *out, size_t n) {
    const char *p = strrchr(ref, '/');
    p = p ? p + 1 : ref;
    size_t o = 0;
    for (; *p && o + 1 < n; p++) {
        char c = *p;
        if (c == ':' || c == '/' || c == '@') c = '-';
        out[o++] = c;
    }
    out[o] = 0;
    if (!o) snprintf(out, n, "image");
}

static int state_exists(const char *name) {
    char p[PATH_MAX];
    if (fmt_path(p, sizeof p, STATE_BASE "/%s", name) < 0) return 0;
    return access(p, F_OK) == 0;
}

static int wiz_valid_name(const char *s) {
    if (!s[0] || strlen(s) >= WIZ_NAME_LEN) return 0;
    for (const char *p = s; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
              (*p >= '0' && *p <= '9') || *p == '-' || *p == '_' || *p == '.'))
            return 0;
    return 1;
}

static int ask_image(char *out, size_t n) {
    printf("\n[1/7] Image\n");
    do_images(0);
    for (;;) {
        char ref[WIZ_LINE], alias[WIZ_NAME_LEN];
        if (ask("Image (a name from the table, or a ref to pull)", "", ref, sizeof ref) < 0) return -1;
        if (!ref[0]) continue;
        if (image_exists(ref)) { copy_trunc(out, n, ref); return 0; }
        norm_ref(ref, alias, sizeof alias);
        if (image_exists(alias)) { copy_trunc(out, n, alias); return 0; }
        printf("  Image '%s' is not in the store yet.\n", ref);
        if (!ask_yesno("  Pull ngay?", 1)) continue;
        char *pargv[] = { "minicontainer", "pull", ref, NULL };
        if (do_pull(3, pargv) != 0) { printf("  Pull failed.\n"); return -1; }
        if (!image_exists(alias)) {
            printf("  Pulled, but image '%s' did not appear.\n", alias);
            return -1;
        }
        copy_trunc(out, n, alias);
        return 0;
    }
}

static int ask_ram(long *out) {
    static const char *const opts[] = {
        "32M  - very light", "64M  - light (recommended)",
        "128M - medium", "256M - large app", "Enter manually"
    };
    int c = choose("RAM", opts, 5, 2);
    if (c < 0) return -1;
    static const long vals[] = { 32L << 20, 64L << 20, 128L << 20, 256L << 20 };
    if (c <= 4) { *out = vals[c - 1]; return 0; }
    for (;;) {
        char b[32];
        if (ask("RAM (vd 64M, 1G)", "64M", b, sizeof b) < 0) return -1;
        long v = parse_bytes(b);
        if (v >= (8L << 20) && v <= (4L << 30)) { *out = v; return 0; }
        printf("  -> RAM must be between 8M and 4G\n");
    }
}

static int ask_cpu(int *out) {
    static const char *const opts[] = {
        "20%  - background, power saving", "50%  - balanced (recommended)",
        "100% - maximum", "Enter manually"
    };
    int c = choose("CPU", opts, 4, 2);
    if (c < 0) return -1;
    static const int vals[] = { 20, 50, 100 };
    if (c <= 3) { *out = vals[c - 1]; return 0; }
    for (;;) {
        char b[16];
        if (ask("CPU % (1-100)", "50", b, sizeof b) < 0) return -1;
        char *end = NULL;
        long v = strtol(b, &end, 10);
        if (end && *end == 0 && v >= 1 && v <= 100) { *out = (int)v; return 0; }
        printf("  -> pick 1..100\n");
    }
}

static int ask_net(const char **out) {
    static const char *const opts[] = {
        "host     - simplest, ports used directly",
        "isolated - no network",
        "bridge   - NAT, needs published ports"
    };
    static const char *const names[] = { "host", "isolated", "bridge" };
    int c = choose("Mang", opts, 3, 1);
    if (c < 0) return -1;
    *out = names[c - 1];
    return 0;
}

static int valid_publish(const char *s) {
    int hp = 0, cp = 0;
    char tail[8] = "";
    if (sscanf(s, "%d:%d%7s", &hp, &cp, tail) != 2) return 0;
    if (hp < 1 || hp > 65535 || cp < 1 || cp > 65535) return 0;
    if (tail[0] && strcmp(tail, "/udp") != 0) return 0;
    return 1;
}

static int ask_volume(char *spec, size_t n) {
    if (!ask_yesno("\n[6/7] Volume - mount one to keep data?", 0)) return 0;
    char host[PATH_MAX], ctr[PATH_MAX];
    for (;;) {
        if (ask("Host directory (Enter to skip)", "", host, sizeof host) < 0) return -1;
        if (!host[0]) return 0;
        struct stat st;
        if (host[0] != '/' || stat(host, &st) != 0 || !S_ISDIR(st.st_mode)) {
            printf("  -> must be an existing absolute directory\n");
            continue;
        }
        break;
    }
    for (;;) {
        if (ask("Directory inside the container", "/data", ctr, sizeof ctr) < 0) return -1;
        if (ctr[0] == '/' && ctr[1]) break;
        printf("  -> must be an absolute path, e.g. /data\n");
    }
    snprintf(spec, n, "bind:%s:%s", host, ctr);
    return 0;
}

void print_wizard_help(const char *prog) {
    printf("Usage: %s wizard\n\n"
           "Answer a few questions to create a container, no flags to memorise:\n"
           "  - pick an image already in the store, or pull a new one\n"
           "  - RAM/CPU presets\n"
           "  - host/isolated/bridge, ports, volumes\n"
           "  - review a summary and confirm before running\n\n"
           "Examples:\n  %s wizard\n  %s   # opens the menu when run without arguments\n",
           prog, prog, prog);
}

int do_wizard(int argc, char **argv) {
    if (argc >= 3 && (!strcmp(argv[2], "--help") || !strcmp(argv[2], "-h"))) {
        print_wizard_help(argv[0]);
        return 0;
    }

    printf("\n=== minicontainer wizard ===\n");
    printf("Answer a few questions; Enter accepts the default, Ctrl-C quits.\n");

    char image[WIZ_NAME_LEN];
    if (ask_image(image, sizeof image) < 0) return 1;

    char name[WIZ_NAME_LEN], ndef[WIZ_NAME_LEN + 4];
    snprintf(ndef, sizeof ndef, "%s", image);
    if (state_exists(ndef)) snprintf(ndef, sizeof ndef, "%s-2", image);
    for (;;) {
        if (ask("\n[2/7] Ten container", ndef, name, sizeof name) < 0) return 1;
        if (!wiz_valid_name(name)) { printf("  -> the name may only use letters, digits, . _ -\n"); continue; }
        if (state_exists(name)) { printf("  -> that name is in use, pick another\n"); continue; }
        break;
    }

    long ram;
    int cpu;
    const char *net;
    if (ask_ram(&ram) < 0 || ask_cpu(&cpu) < 0 || ask_net(&net) < 0) return 1;

    char pub[64] = "";
    if (!strcmp(net, "bridge")) {
        for (;;) {
            if (ask_opt("\n[5/7] host:container port (Enter to skip)", "", pub, sizeof pub) < 0) return 1;
            if (!pub[0] || valid_publish(pub)) break;
            printf("  -> use 8080:80 or 8080:80/udp\n");
        }
    }

    char mnt[PATH_MAX * 2 + 16] = "";
    if (ask_volume(mnt, sizeof mnt) < 0) return 1;

    char cmd[WIZ_LINE] = "";
    printf("\n[7/7] Lenh\n");
    if (ask("Command (Enter = the image default; e.g. nginx -g 'daemon off;')", "", cmd, sizeof cmd) < 0) return 1;
    int detach = ask_yesno("Run detached?", 1);
    if (detach < 0) return 1;

    printf("\n--- Summary ---\n");
    printf("  Image      : %s\n", image);
    printf("  Name       : %s\n", name);
    printf("  RAM / CPU  : %ldM / %d%%\n", ram / (1024L * 1024L), cpu);
    printf("  Network    : %s%s%s\n", net, pub[0] ? ", port " : "", pub);
    printf("  Volumes    : %s\n", mnt[0] ? mnt : "(none)");
    printf("  Command    : %s\n", cmd[0] ? cmd : "(image default)");
    printf("  Mode       : %s\n", detach ? "detached" : "foreground");
    if (detach && !cmd[0])
        printf("  Note       : the image needs a long-running CMD, otherwise it exits at once.\n");

    printf("\nEquivalent command:\n  minicontainer run%s --name %s --image=%s --ram=%ld --cpu=%d --net=%s",
           detach ? " -d" : "", name, image, ram, cpu, net);
    if (pub[0]) printf(" -p %s", pub);
    if (mnt[0]) printf(" --mount %s", mnt);
    printf("\n");
    if (cmd[0]) printf("    /bin/sh -c \"%s\"\n", cmd);

    if (!ask_yesno("\nRun it now?", 1)) { printf("Cancelled.\n"); return 0; }

    char *cmdv[4] = {0};
    int ncmd = 0;
    if (cmd[0]) { cmdv[0] = "/bin/sh"; cmdv[1] = "-c"; cmdv[2] = cmd; ncmd = 3; }
    char *pubv[2] = {0};
    int npub = 0;
    if (pub[0]) { pubv[0] = pub; npub = 1; }
    char *mntv[2] = {0};
    int nmnt = 0;
    if (mnt[0]) { mntv[0] = mnt; nmnt = 1; }

    struct cfg c = {0};
    c.ram = ram; c.cpu = cpu; c.pids = 64; c.io = -1; c.max_disk = -1;
    c.detach = detach; c.name = name; c.image = image; c.net = net;
    c.hostname = "minicontainer-os"; c.cmd = ncmd ? cmdv : NULL;
    c.publish = npub ? pubv : NULL; c.npublish = npub;
    c.mounts = nmnt ? mntv : NULL; c.nmounts = nmnt; c.restart = "no";

    char **av = calloc(64, sizeof *av);
    if (!av) { fprintf(stderr, "minicontainer: out of memory\n"); return 1; }
    int ac = 0;
    av[ac++] = argv[0]; av[ac++] = "run";
    if (detach) av[ac++] = "-d";
    av[ac++] = "--name"; av[ac++] = name;
    av[ac++] = "--image"; av[ac++] = image;
    char ramstr[32], cpustr[16];
    snprintf(ramstr, sizeof ramstr, "%ld", ram);
    snprintf(cpustr, sizeof cpustr, "%d", cpu);
    av[ac++] = "--ram"; av[ac++] = ramstr;
    av[ac++] = "--cpu"; av[ac++] = cpustr;
    av[ac++] = "--net"; av[ac++] = (char *)net;
    if (pub[0]) { av[ac++] = "--publish"; av[ac++] = pub; }
    if (mnt[0]) { av[ac++] = "--mount"; av[ac++] = mnt; }
    if (ncmd) { av[ac++] = "--"; av[ac++] = "/bin/sh"; av[ac++] = "-c"; av[ac++] = cmd; }
    av[ac] = NULL;
    c.orig_argc = ac; c.orig_argv = av;
    return do_run(&c);
}
