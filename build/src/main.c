/* main.c — command dispatch: run/ps/stats/stop/rm/oci-run */
#include "common.h"
#include <sys/prctl.h>

#define VERSION MC_VERSION

static int print_version(int json) {
    if (json)
        printf("{\"version\":\"%s\",\"arch\":\"%s\",\"libc\":\"%s\",\"static\":true,"
               "\"features\":[\"namespaces\",\"cgroup-v2\",\"seccomp\",\"bridge\","
               "\"registry-pull\",\"ship\",\"metrics\",\"watchdog\"]}\n",
               VERSION, MC_ARCH, MC_LIBC);
    else
        printf("minicontainer %s (%s, %s, static)\n", VERSION, MC_ARCH, MC_LIBC);
    return 0;
}

/* Every subcommand and its one-line synopsis. Used for "did you mean" on a typo
 * and for a short usage line when a known command is missing its arguments, so
 * neither falls through to `run` and fails with "--rootfs must contain /bin/sh". */
static const struct { const char *name, *syn; } commands[] = {
    { "run",      "run [options] --image=NAME [command...]   (see: help run)" },
    { "ps",       "ps [--json]" },
    { "stats",    "stats <id> [--json]" },
    { "logs",     "logs [-f] [--tail=N] <id>" },
    { "inspect",  "inspect <id> [--json]" },
    { "stop",     "stop [--timeout N] <id>..." },
    { "rm",       "rm [-f] <id>..." },
    { "start",    "start [--no-enter] <id>..." },
    { "restart",  "restart <id>..." },
    { "shell",    "shell <id> [command...]   go inside; exit keeps it running" },
    { "enter",    "enter <id> [command...]   same as shell" },
    { "exec",     "exec <id> [command...]" },
    { "cp",       "cp <id>:<path> <path>  |  cp <path> <id>:<path>" },
    { "pull",     "pull <image>[:tag]  |  pull <profile> [--url=BASE] [--dest=DIR] [--sha256=SUM]" },
    { "images",   "images [--json]" },
    { "build",    "build -t NAME[:TAG] [-f Dockerfile] CONTEXT" },
    { "load",     "load <file.tar> [--tag=NAME]" },
    { "save",     "save <name> -o <file.tar>" },
    { "rmi",      "rmi <name>" },
    { "gc",       "gc [--dry-run] [--all]" },
    { "init",     "init <dir> [--pip=PKG]... [--base=IMAGE]" },
    { "export",   "export [--arch=ARCH] <image> -o <bundle>" },
    { "import",   "import <bundle> [--verify=PUBKEY]" },
    { "ship",     "ship --container <id> -o <file>  |  ship --unpack <file>  |  ship --inspect <file>" },
    { "docker",   "docker run [Docker flags] IMAGE [command...]" },
    { "service",  "service create <name> <cmd>...  |  service gc" },
    { "metrics",  "metrics [--stdout] [--dir=DIR]" },
    { "watchdog", "watchdog [--pid=PID] [--timeout=30] [--device=PATH]" },
    { "oci-run",  "oci-run <bundle>" },
    { "sdk",      "sdk init <dir>  |  sdk pack <dir> [-o OUT] [--force]" },
    { "menu",     "menu        full-screen menu" },
    { "wizard",   "wizard      step-by-step questions" },
    { "setup",    "setup [-y]  check the machine and get a first image" },
    { "check",    "check [--json]" },
    { "version",  "version [--json]" },
    { "help",     "help [command]" },
};
#define NCOMMANDS (int)(sizeof commands / sizeof commands[0])

static int find_command(const char *s) {
    for (int i = 0; i < NCOMMANDS; i++)
        if (strcmp(commands[i].name, s) == 0) return i;
    return -1;
}

/* Optimal string alignment distance: a swap of two letters ("sotp") costs 1. */
static int edit_distance(const char *a, const char *b) {
    int la = (int)strlen(a), lb = (int)strlen(b);
    if (la > 32 || lb > 32) return 99;
    int d[33][33];
    for (int i = 0; i <= la; i++) d[i][0] = i;
    for (int j = 0; j <= lb; j++) d[0][j] = j;
    for (int i = 1; i <= la; i++)
        for (int j = 1; j <= lb; j++) {
            int cost = a[i - 1] != b[j - 1];
            int v = d[i - 1][j] + 1;
            if (d[i][j - 1] + 1 < v) v = d[i][j - 1] + 1;
            if (d[i - 1][j - 1] + cost < v) v = d[i - 1][j - 1] + cost;
            if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1] && d[i - 2][j - 2] + 1 < v)
                v = d[i - 2][j - 2] + 1;
            d[i][j] = v;
        }
    return d[la][lb];
}

static int unknown_command(const char *prog, const char *s) {
    fprintf(stderr, "minicontainer: unknown command '%s'\n", s);
    int best = -1, bd = 99;
    for (int i = 0; i < NCOMMANDS; i++) {
        int dd = edit_distance(s, commands[i].name);
        if (dd < bd) { bd = dd; best = i; }
    }
    size_t len = strlen(s);
    int limit = len <= 3 ? 1 : 2;
    if (best >= 0 && bd <= limit)
        fprintf(stderr, "  did you mean:  %s %s\n", prog, commands[best].syn);
    fprintf(stderr, "  all commands:  %s --help     (or just `%s` for the menu)\n", prog, prog);
    return 1;
}

static int command_needs_args(const char *prog, int idx) {
    fprintf(stderr, "minicontainer: `%s` needs more arguments\n"
                    "Usage: %s %s\n", commands[idx].name, prog, commands[idx].syn);
    return 1;
}

int main(int argc, char **argv) {
    /* Become a subreaper to reap descendant zombies and ensure cgroup cleanup */
    prctl(PR_SET_CHILD_SUBREAPER, 1);

    if (argc >= 2 && strcmp(argv[1], "--version") == 0) {
        int json = argc >= 3 && strcmp(argv[2], "--json") == 0;
        return print_version(json);
    }
    if (argc >= 2 && strcmp(argv[1], "version") == 0) {
        int json = 0;
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--json") == 0) json = 1;
            else { fprintf(stderr, "Usage: %s version [--json]\n", argv[0]); return 1; }
        }
        return print_version(json);
    }
    if (argc >= 2 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0)) {
        print_usage(argv[0]);
        return 0;
    }
    if (argc >= 2 && strcmp(argv[1], "help") == 0) {
        int idx = argc >= 3 ? find_command(argv[2]) : -1;
        if (argc >= 3 && strcmp(argv[2], "run") == 0) print_run_help(argv[0]);
        else if (argc >= 3 && strcmp(argv[2], "wizard") == 0) print_wizard_help(argv[0]);
        else if (argc >= 3 && strcmp(argv[2], "menu") == 0) print_menu_help(argv[0]);
        else if (argc >= 3 && strcmp(argv[2], "docker") == 0) print_docker_help(argv[0]);
        else if (idx >= 0 && strcmp(argv[2], "help") != 0)
            printf("Usage: %s %s\n\nAll commands: %s --help\n", argv[0], commands[idx].syn, argv[0]);
        else if (argc >= 3 && strcmp(argv[2], "help") != 0) return unknown_command(argv[0], argv[2]);
        else print_usage(argv[0]);
        return 0;
    }
    if (argc >= 2 && strcmp(argv[1], "menu") == 0)
        return do_menu(argc, argv);
    if (argc >= 2 && strcmp(argv[1], "setup") == 0)
        return do_setup(argc, argv);
    if (argc >= 2 && strcmp(argv[1], "docker") == 0)
        return do_docker(argc, argv);
    if (argc >= 2 && strcmp(argv[1], "wizard") == 0)
        return do_wizard(argc, argv);
    if (argc >= 2 && strcmp(argv[1], "check") == 0) {
        int json = 0;
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--json") == 0) json = 1;
            else { fprintf(stderr, "Usage: %s check [--json]\n", argv[0]); return 1; }
        }
        return do_check(json);
    }
    /* `metrics` alone writes to the default directory; a bare `watchdog` stays
     * a usage error on purpose (it would arm /dev/watchdog with no PID to watch). */
    if ((argc >= 3 && (strcmp(argv[1], "watchdog") == 0 || strcmp(argv[1], "metrics") == 0))
        || (argc == 2 && strcmp(argv[1], "metrics") == 0)) {
        if (strcmp(argv[1], "watchdog") == 0) return do_watchdog(argc, argv);
        return do_metrics(argc, argv);
    }
    if (argc >= 3 && strcmp(argv[1], "sdk") == 0)
        return do_sdk(argc, argv);
    if (argc >= 2 && strcmp(argv[1], "sdk") == 0) {
        fprintf(stderr, "Usage: %s sdk init <dir> [flags]  |  sdk pack <dir> [-o OUT] [--force]\n", argv[0]);
        return 1;
    }
    if (argc >= 2 && strcmp(argv[1], "stats") == 0) {
        int json = 0;
        const char *id = NULL;
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--json") == 0) json = 1;
            else if (!id) id = argv[i];
        }
        if (!id) { fprintf(stderr, "Usage: %s stats [--json] <id>\n", argv[0]); return 1; }
        return do_stats(id, json);
    }
    if (argc >= 2 && strcmp(argv[1], "ps") == 0) {
        int json = 0;
        for (int i = 2; i < argc; i++)
            if (strcmp(argv[i], "--json") == 0) json = 1;
            else { fprintf(stderr, "Usage: %s ps [--json]\n", argv[0]); return 1; }
        return do_ps(json);
    }
    if (argc >= 2 && strcmp(argv[1], "export") == 0)
        return do_export_multi(argc, argv);
    if (argc >= 3 && strcmp(argv[1], "import") == 0) {
        const char *key = NULL;
        for (int i = 3; i < argc; i++) {
            if (strncmp(argv[i], "--verify=", 9) == 0) key = argv[i] + 9;
            else if (strcmp(argv[i], "--verify") == 0 && i + 1 < argc) key = argv[++i];
        }
        return do_import(argv[2], key);
    }
    if (argc >= 2 && strcmp(argv[1], "ship") == 0) {
        const char *id = NULL, *out = NULL, *unpack = NULL, *inspect = NULL;
        const char *archs = NULL;
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--container") == 0 && i + 1 < argc) id = argv[++i];
            else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) out = argv[++i];
            else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) out = argv[++i];
            else if (strcmp(argv[i], "--unpack") == 0 && i + 1 < argc) unpack = argv[++i];
            else if (strcmp(argv[i], "--inspect") == 0 && i + 1 < argc) inspect = argv[++i];
            else if (strcmp(argv[i], "--arch") == 0 && i + 1 < argc) archs = argv[++i];
            else if (strncmp(argv[i], "--arch=", 7) == 0) archs = argv[i] + 7;
            else {
                fprintf(stderr, "ship: unknown argument %s\n", argv[i]);
                id = out = unpack = inspect = NULL;
                break;
            }
        }
        if (id && out) return do_ship_container(id, out, archs);
        if (unpack && !id) return do_ship_unpack(unpack);
        if (inspect && !id) return do_ship_inspect(inspect);
        fprintf(stderr,
                "Usage: %s ship --container <id> -o <file>   one container, for another machine\n"
                "       %s ship --container <id> [--arch=a,b] -o <file>  runs on those CPUs, offline\n"
                "       %s ship --unpack <file>               put that container on this machine\n"
                "       %s ship --inspect <file>              what is inside the file\n",
                argv[0], argv[0], argv[0], argv[0]);
        return 1;
    }
    if (argc >= 3 && strcmp(argv[1], "init") == 0)
        return do_init(argc, argv);
    if (argc >= 2 && strcmp(argv[1], "init") == 0) {
        fprintf(stderr, "Usage: %s init <dir> [--pip=PKG]... [--base=IMAGE]\n", argv[0]);
        return 1;
    }
    if (argc >= 2 && strcmp(argv[1], "build") == 0)
        return do_build(argc, argv);
    if (argc >= 2 && strcmp(argv[1], "images") == 0) {
        int json = 0;
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--json") == 0) json = 1;
            else { fprintf(stderr, "Usage: %s images [--json]\n", argv[0]); return 1; }
        }
        return do_images(json);
    }
    if (argc >= 2 && strcmp(argv[1], "load") == 0) {
        const char *file = NULL, *tag = NULL;
        for (int i = 2; i < argc; i++) {
            if (strncmp(argv[i], "--tag=", 6) == 0) tag = argv[i] + 6;
            else if (strcmp(argv[i], "--tag") == 0 && i + 1 < argc) tag = argv[++i];
            else if (!file) file = argv[i];
            else { fprintf(stderr, "Usage: %s load <file.tar> [--tag=NAME]\n", argv[0]); return 1; }
        }
        if (!file) { fprintf(stderr, "Usage: %s load <file.tar> [--tag=NAME]\n", argv[0]); return 1; }
        return img_load(file, tag);
    }
    if (argc >= 3 && strcmp(argv[1], "save") == 0) {
        const char *out = NULL;
        for (int i = 3; i < argc; i++) {
            if (strncmp(argv[i], "-o", 2) == 0) {
                if (argv[i][2]) out = argv[i] + 2;
                else if (i + 1 < argc) out = argv[++i];
            } else if (strncmp(argv[i], "--output=", 9) == 0) out = argv[i] + 9;
        }
        if (!out) { fprintf(stderr, "Usage: %s save <name> -o <file.tar>\n", argv[0]); return 1; }
        return img_save(argv[2], out);
    }
    if (argc == 3 && strcmp(argv[1], "rmi") == 0)
        return do_rmi(argv[2]);
    if (argc == 2 && strcmp(argv[1], "rmi") == 0) {
        fprintf(stderr, "Usage: %s rmi <name>\n", argv[0]);
        return 1;
    }
    if (argc >= 2 && strcmp(argv[1], "gc") == 0) {
        int dry = 0, all = 0;
        for (int i = 2; i < argc; i++) {
            if (!strcmp(argv[i], "--dry-run")) dry = 1;
            else if (!strcmp(argv[i], "--all")) all = 1;
            else { fprintf(stderr, "Usage: %s gc [--dry-run] [--all]\n", argv[0]); return 1; }
        }
        return all ? do_gc_all(dry) : do_gc(dry);
    }
    if (argc >= 2 && strcmp(argv[1], "logs") == 0) {
        int follow = 0, tail = 0;
        const char *id = NULL;
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "-f") == 0 || strcmp(argv[i], "--follow") == 0) follow = 1;
            else if (strncmp(argv[i], "--tail=", 7) == 0) tail = atoi(argv[i] + 7);
            else if (!id) id = argv[i];
            else { fprintf(stderr, "Usage: %s logs [-f] [--tail=N] <id>\n", argv[0]); return 1; }
        }
        if (!id) { fprintf(stderr, "Usage: %s logs [-f] [--tail=N] <id>\n", argv[0]); return 1; }
        return do_logs(id, follow, tail);
    }
    if (argc >= 2 && strcmp(argv[1], "stop") == 0) {
        /* stop a b c - several ids, like docker */
        int timeout = 3, nid = 0, rc = 0;
        const char *ids[32];
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--timeout") == 0 && i + 1 < argc) timeout = atoi(argv[++i]);
            else if (nid < 32) ids[nid++] = argv[i];
        }
        if (!nid) { fprintf(stderr, "Usage: %s stop [--timeout N] <id>...\n", argv[0]); return 1; }
        for (int i = 0; i < nid; i++) if (do_stop(ids[i], timeout) != 0) rc = 1;
        return rc;
    }
    if (argc >= 2 && strcmp(argv[1], "rm") == 0) {
        /* rm [-f] a b c - several ids, like docker */
        int force = 0, nid = 0, rc = 0;
        const char *ids[32];
        for (int i = 2; i < argc; i++) {
            if (!strcmp(argv[i], "-f") || !strcmp(argv[i], "--force")) force = 1;
            else if (nid < 32) ids[nid++] = argv[i];
        }
        if (!nid) { fprintf(stderr, "Usage: %s rm [-f] <id>...\n", argv[0]); return 1; }
        for (int i = 0; i < nid; i++) if (do_rm(ids[i], force) != 0) rc = 1;
        return rc;
    }
    if (argc >= 3 && strcmp(argv[1], "oci-run") == 0) {
        static char *av[40];
        int an = oci_to_argv(argv[2], av, 39);
        if (an < 0) return 1;
        argc = an;
        argv = av;
    }
    if (argc >= 3 && strcmp(argv[1], "inspect") == 0) {
        int json = 0;
        for (int i = 3; i < argc; i++) {
            if (strcmp(argv[i], "--json") == 0) json = 1;
            else { fprintf(stderr, "Usage: %s inspect <id> [--json]\n", argv[0]); return 1; }
        }
        return do_inspect(argv[2], json);
    }
    if (argc >= 3 && strcmp(argv[1], "start") == 0) {
        int no_enter = 0, ids = 0;
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--no-enter") == 0 || strcmp(argv[i], "-n") == 0) { no_enter = 1; continue; }
            ids++;
        }
        if (ids == 0) {
            fprintf(stderr, "Usage: %s start [--no-enter] <id>...\n", argv[0]);
            return 1;
        }
        int rc = 0;
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--no-enter") == 0 || strcmp(argv[i], "-n") == 0) continue;
            if (do_start(argv[i]) != 0) { rc = 1; continue; }
            /* On a terminal, "start the container" means "put me inside": the
             * shell prompt names the container, and exit leaves it running.
             * Scripts (no TTY) and --no-enter keep the detached behaviour. */
            if (!no_enter && ids == 1 && isatty(STDIN_FILENO) && isatty(STDOUT_FILENO))
                return do_shell(argv[i], NULL);
        }
        return rc;
    }
    if (argc >= 3 && strcmp(argv[1], "restart") == 0) {
        int rc = 0;
        for (int i = 2; i < argc; i++) {
            if (do_stop(argv[i], 3) != 0 || do_start(argv[i]) != 0) rc = 1;
        }
        return rc;
    }
    if (argc == 4 && strcmp(argv[1], "cp") == 0)
        return do_cp(argv[2], argv[3]);
    if (argc >= 2 && strcmp(argv[1], "cp") == 0) {
        fprintf(stderr, "Usage: %s cp <id>:<path> <path>  |  cp <path> <id>:<path>\n", argv[0]);
        return 1;
    }
    if (argc >= 3 && (strcmp(argv[1], "shell") == 0 || strcmp(argv[1], "enter") == 0)) {
        /* shell <id> [cmd...] - interactive, or one command inside */
        char **c = (argc > 3) ? &argv[3] : NULL;
        return do_shell(argv[2], c);
    }
    if (argc >= 4 && strcmp(argv[1], "exec") == 0)
        return do_exec(argv[2], &argv[3]);
    if (argc == 3 && strcmp(argv[1], "exec") == 0)
        return do_shell(argv[2], NULL);        /* exec <id> = go inside */
    if (argc == 2 && (strcmp(argv[1], "shell") == 0 || strcmp(argv[1], "enter") == 0)) {
        fprintf(stderr, "Usage: %s shell <id> [command...]   (interactive shell inside)\n", argv[0]);
        return 1;
    }
    if (argc >= 3 && strcmp(argv[1], "service") == 0 && strcmp(argv[2], "gc") == 0)
        return do_service_gc();
    if (argc >= 2 && strcmp(argv[1], "service") == 0 && argc >= 4 && strcmp(argv[2], "create") == 0) {
        return do_service_create(argc, argv);
    }
    if (argc >= 3 && strcmp(argv[1], "pull") == 0)
        return do_pull(argc, argv);
    if (argc >= 2 && strcmp(argv[1], "pull") == 0) {
        fprintf(stderr, "Usage: %s pull <profile> [--url=BASE] [--dest=DIR] [--sha256=SUM] [--force]\n", argv[0]);
        return 1;
    }
    if (argc == 1) {
        if (isatty(STDIN_FILENO) && isatty(STDOUT_FILENO)) return do_menu(argc, argv);
        print_usage(argv[0]);
        return 1;
    }
    if (argc == 2 && strcmp(argv[1], "run") == 0) {
        print_run_help(argv[0]);
        return 1;
    }
    /* A word that is not `run` and not an option: either a known command that
     * is missing its arguments, or a typo. Options first (`--ram=… CMD`) keep the
     * old implicit-run form working. */
    if (argc >= 2 && argv[1][0] != '-' && strcmp(argv[1], "run") != 0
        && strcmp(argv[1], "update") != 0 && strcmp(argv[1], "compose") != 0) {
        int idx = find_command(argv[1]);
        if (idx >= 0) return command_needs_args(argv[0], idx);
        return unknown_command(argv[0], argv[1]);
    }
    /* Two commands were deliberately removed in 2.2.0; say so instead of
     * falling through to `run` and complaining about --rootfs. */
    if (argc >= 2 && (strcmp(argv[1], "update") == 0 || strcmp(argv[1], "compose") == 0)) {
        fprintf(stderr,
                "minicontainer: `%s` is not part of this build.\n"
                "  A/B rootfs updates and the compose subset were removed in 2.2.0.\n"
                "  - update the binary:      the menu entry `Update` (or install.sh)\n"
                "  - several services:       start one container each with `run -d`,\n"
                "                            or use `docker run ...` (the facade translates flags)\n"
                "  - move an app to a box:   `export --arch=...` / `import` (menu: Ship)\n", argv[1]);
        return 1;
    }
    struct cfg c = { .ram = -1, .cpu = -1, .pids = 64, .io = -1, .max_disk = -1, .detach = 0, .name = NULL,
                     .rootfs = NULL, .image = NULL,
                     .net = "host", .hostname = "minicontainer-os", .cmd = NULL };
    c.orig_argc = argc;
    c.orig_argv = argv;
    parse_args(argc, argv, &c);
    if (!c.rootfs && !c.image) {
        c.rootfs = "/opt/rootfs";
        /* No --image and no --rootfs: say which one is missing instead of the
         * bare "--rootfs must contain /bin/sh" about a path the user never typed. */
        struct stat st;
        if (lstat("/opt/rootfs/bin/sh", &st) != 0) {
            fprintf(stderr,
                    "minicontainer: no image given (and the default rootfs /opt/rootfs is empty)\n"
                    "  pick one:   %s images                     (what is here)\n"
                    "              %s pull alpine:3.19           (get one)\n"
                    "  then:       %s run --image=alpine-3.19 /bin/sh\n"
                    "  or simply:  %s                            (menu)\n",
                    argv[0], argv[0], argv[0], argv[0]);
            return 1;
        }
    }
    validate_input(&c);
    if ((!c.cmd || !c.cmd[0]) && !c.image) {
        print_usage(argv[0]);
        return 1;
    }
    return do_run(&c);
}
