/* exec.c — run additional command in running container.
 *
 * Use setns() into user/mnt/uts/ipc/net/pid of PID 1, then fork (PID ns only
 * applies to child), chroot to container root, install seccomp and exec.
 * No nsenter needed; just need root on host. */
#include "common.h"
#include "namespace_setup.h"

struct nsfd {
    const char *name;
    int fd;
};

static int open_ns(pid_t pid, const char *name) {
    char p[BUF_SIZE_SMALL];
    snprintf(p, sizeof p, "/proc/%d/ns/%s", pid, name);
    return open(p, O_RDONLY | O_CLOEXEC);
}

/* Container uses --net=host (or other ns same as host): setns into host ns
 * after entering userns will EPERM, and is not needed. */
static int same_ns(pid_t pid, const char *name) {
    char a[BUF_SIZE_SMALL], b[BUF_SIZE_SMALL];
    struct stat sa, sb;
    snprintf(a, sizeof a, "/proc/self/ns/%s", name);
    snprintf(b, sizeof b, "/proc/%d/ns/%s", pid, name);
    if (stat(a, &sa) < 0 || stat(b, &sb) < 0) return 0;
    return sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino;
}

/* P3.9: copy files in/out of a running container. The copy itself runs in a
 * forked child after setns(user, mnt) + chroot, so container symlinks can
 * never be resolved against the host root. Data moves over a pipe. */
static int cp_relpath(const char *p, char *out, size_t n) {
    while (*p == '/') p++;
    if (!*p) return -1;
    for (const char *s = p; *s;) {
        const char *e = strchr(s, '/');
        size_t l = e ? (size_t)(e - s) : strlen(s);
        if (l == 0 || (l == 1 && s[0] == '.') || (l == 2 && s[0] == '.' && s[1] == '.'))
            return -1;
        s = e ? e + 1 : s + l;
    }
    if (strlen(p) >= n) return -1;
    snprintf(out, n, "%s", p);
    return 0;
}

static int cp_pid(const char *id, pid_t *pid) {
    if (!valid_name(id)) return -1;
    char dir[BUF_SIZE_LARGE], f[PATH_MAX + BUF_SIZE_SMALL], buf[BUF_SIZE_SMALL];
    if (fmt_path(dir, sizeof dir, STATE_BASE "/%s", id) < 0) return -1;
    snprintf(f, sizeof f, "%s/pid", dir);
    if (read_small(f, buf, sizeof buf) < 0) return -1;
    *pid = (pid_t)atoi(buf);
    snprintf(f, sizeof f, "/proc/%d/ns/mnt", *pid);
    return access(f, F_OK) == 0 ? 0 : -1;
}

static int enter_container_root(pid_t pid) {
    char rp[BUF_SIZE_SMALL];
    snprintf(rp, sizeof rp, "/proc/%d/root", pid);
    int rootfd = open(rp, O_PATH | O_DIRECTORY | O_CLOEXEC);
    if (rootfd < 0) return -1;

    if (!same_ns(pid, "user")) {
        int u = open_ns(pid, "user");
        if (u < 0 || setns(u, 0) < 0) { if (u >= 0) close(u); close(rootfd); return -1; }
        close(u);
        if (setresgid(0, 0, 0) < 0 || setresuid(0, 0, 0) < 0) { close(rootfd); return -1; }
    }
    int m = open_ns(pid, "mnt");
    if (m < 0 || setns(m, 0) < 0) { if (m >= 0) close(m); close(rootfd); return -1; }
    close(m);

    if (fchdir(rootfd) < 0 || chroot(".") < 0 || chdir("/") < 0) { close(rootfd); return -1; }
    close(rootfd);
    return 0;
}

static int copy_fd(int in, int out) {
    char buf[BUF_SIZE_HUGE];
    for (;;) {
        ssize_t r = read(in, buf, sizeof buf);
        if (r == 0) return 0;
        if (r < 0) { if (errno == EINTR) continue; return -1; }
        for (ssize_t off = 0; off < r;) {
            ssize_t w = write(out, buf + off, (size_t)(r - off));
            if (w < 0) { if (errno == EINTR) continue; return -1; }
            off += w;
        }
    }
}

int do_cp(const char *src, const char *dst) {
    const char *src_colon = strchr(src, ':');
    const char *dst_colon = strchr(dst, ':');
    int out = (src_colon && !dst_colon);
    if (!out && !(dst_colon && !src_colon)) {
        fprintf(stderr, "Usage: %s cp <id>:<path> <path>  |  cp <path> <id>:<path>\n", "minicontainer");
        return 1;
    }

    char id[BUF_SIZE_LARGE], cpath[PATH_MAX];
    const char *hostpath;
    if (out) {
        size_t idl = (size_t)(src_colon - src);
        if (idl == 0 || idl >= sizeof id) { fprintf(stderr, "invalid container path\n"); return 1; }
        memcpy(id, src, idl); id[idl] = 0;
        hostpath = dst;
    } else {
        size_t idl = (size_t)(dst_colon - dst);
        if (idl == 0 || idl >= sizeof id) { fprintf(stderr, "invalid container path\n"); return 1; }
        memcpy(id, dst, idl); id[idl] = 0;
        hostpath = src;
    }
    if (cp_relpath(out ? src_colon + 1 : dst_colon + 1, cpath, sizeof cpath) < 0) {
        fprintf(stderr, "minicontainer: cp: path must stay inside the container\n");
        return 1;
    }
    pid_t pid;
    if (cp_pid(id, &pid) < 0) {
        fprintf(stderr, "container '%s' is not running\n", id);
        return 1;
    }

    int pfd[2];
    if (pipe(pfd) < 0) die("pipe cp");

    if (out) {
        int dest = open(hostpath, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        if (dest < 0) { fprintf(stderr, "minicontainer: cp: %s: %s\n", hostpath, strerror(errno)); return 1; }
        pid_t p = fork();
        if (p < 0) die("fork cp");
        if (p == 0) {
            close(pfd[0]);
            if (enter_container_root(pid) < 0) { perror("setns cp"); _exit(EXIT_SETUP_ERROR); }
            int fd = open(cpath, O_RDONLY | O_CLOEXEC);
            if (fd < 0) { perror(cpath); _exit(EXIT_CHILD_ERROR); }
            int rc = copy_fd(fd, pfd[1]);
            close(fd);
            _exit(rc < 0 ? 1 : 0);
        }
        close(pfd[1]);
        int rc = copy_fd(pfd[0], dest);
        close(pfd[0]);
        close(dest);
        int st = 0;
        while (waitpid(p, &st, 0) < 0 && errno == EINTR) {}
        if (rc < 0 || !WIFEXITED(st) || WEXITSTATUS(st) != 0) {
            unlink(hostpath);
            fprintf(stderr, "minicontainer: cp: failed\n");
            return 1;
        }
        return 0;
    }

    int source = open(hostpath, O_RDONLY | O_CLOEXEC);
    if (source < 0) { fprintf(stderr, "minicontainer: cp: %s: %s\n", hostpath, strerror(errno)); return 1; }
    pid_t p = fork();
    if (p < 0) die("fork cp");
    if (p == 0) {
        close(pfd[1]);
        if (enter_container_root(pid) < 0) { perror("setns cp"); _exit(EXIT_SETUP_ERROR); }
        int fd = open(cpath, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        if (fd < 0) { perror(cpath); _exit(EXIT_CHILD_ERROR); }
        int rc = copy_fd(pfd[0], fd);
        close(fd);
        _exit(rc < 0 ? 1 : 0);
    }
    close(pfd[0]);
    int rc = copy_fd(source, pfd[1]);
    close(source);
    close(pfd[1]);
    int st = 0;
    while (waitpid(p, &st, 0) < 0 && errno == EINTR) {}
    if (rc < 0 || !WIFEXITED(st) || WEXITSTATUS(st) != 0) {
        fprintf(stderr, "minicontainer: cp: failed\n");
        return 1;
    }
    return 0;
}

/* The command runs with the container's environment, like `docker exec`: the
 * image's ENV (PATH=/opt/java/openjdk/bin:..., JAVA_HOME) and --env, read from
 * the container's first process. Without it `exec` used the host's PATH. The
 * shell's own prompt variables are kept. */
static void adopt_container_env(pid_t pid) {
    char p[BUF_SIZE_SMALL];
    snprintf(p, sizeof p, "/proc/%d/environ", pid);
    int fd = open(p, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;
    static char eb[BUF_SIZE_HUGE];
    ssize_t n = read(fd, eb, sizeof eb - 1);
    close(fd);
    if (n <= 0) return;
    eb[n] = 0;
    for (char *s = eb; s < eb + n; s += strlen(s) + 1) {
        char *eq = strchr(s, '=');
        if (!eq || eq == s) continue;
        *eq = 0;
        if (strcmp(s, "PS1") != 0 && strcmp(s, "ENV") != 0 && strncmp(s, "MC_", 3) != 0)
            setenv(s, eq + 1, 1);
        *eq = '=';
    }
}

int do_exec(const char *id, char **cmd) {
    if (!valid_name(id)) { fprintf(stderr, "invalid container id\n"); return 1; }
    char dir[BUF_SIZE_LARGE], f[PATH_MAX + BUF_SIZE_SMALL], buf[BUF_SIZE_SMALL];
    char cg[PATH_MAX] = "";
    int seccomp_mode = 0;
    snprintf(dir, sizeof dir, STATE_BASE "/%s", id);
    snprintf(f, sizeof f, "%s/pid", dir);
    if (read_small(f, buf, sizeof buf) < 0) {
        fprintf(stderr, "no container '%s'\n", id);
        return 1;
    }
    pid_t pid = atoi(buf);
    snprintf(f, sizeof f, "/proc/%d/ns/pid", pid);
    if (access(f, F_OK) != 0) {
        fprintf(stderr, "container '%s' not running (pid %d)\n", id, pid);
        return 1;
    }
    snprintf(f, sizeof f, "%s/cgdir", dir);
    read_small(f, cg, sizeof cg);
    snprintf(f, sizeof f, "%s/seccomp", dir);
    { char sm[BUF_SIZE_SMALL];
      if (read_small(f, sm, sizeof sm) != 0 ||
          (strcmp(sm, "0") != 0 && strcmp(sm, "1") != 0 && strcmp(sm, "2") != 0)) {
          fprintf(stderr, "invalid persisted seccomp mode\n"); return 1;
      }
      seccomp_mode = atoi(sm);
    }
    if (!state_relationship_valid(cg, pid)) {
        fprintf(stderr, "container state no longer matches its cgroup\n"); return 1;
    }
    adopt_container_env(pid);

    int rootfd;
    {
        char rp[BUF_SIZE_SMALL];
        snprintf(rp, sizeof rp, "/proc/%d/root", pid);
        rootfd = open(rp, O_PATH | O_DIRECTORY | O_CLOEXEC);
    }
    struct nsfd ns[] = {
        { "user", -1 }, { "mnt", -1 }, { "uts", -1 },
        { "ipc", -1 }, { "net", -1 }, { "pid", -1 },
    };
    int ok = rootfd >= 0;
    for (size_t i = 0; i < sizeof ns / sizeof ns[0]; i++) {
        if (same_ns(pid, ns[i].name)) continue;
        ns[i].fd = open_ns(pid, ns[i].name);
        if (ns[i].fd < 0) ok = 0;
    }
    if (!ok) {
        fprintf(stderr, "container '%s' exited before the shell could start: %s\n", id, strerror(errno));
        if (rootfd >= 0) close(rootfd);
        for (size_t i = 0; i < sizeof ns / sizeof ns[0]; i++)
            if (ns[i].fd >= 0) close(ns[i].fd);
        return 1;
    }

    /* Open before changing mnt ns: after setns(mnt) host paths gone. */
    int cgfd = -1;
    if (cg[0]) {
        snprintf(f, sizeof f, "%s/cgroup.procs", cg);
        cgfd = open(f, O_WRONLY | O_CLOEXEC);
    }

    /* user ns first (get caps in target userns), then remaining ns. */
    for (size_t i = 0; i < sizeof ns / sizeof ns[0]; i++) {
        if (ns[i].fd < 0) continue;
        if (setns(ns[i].fd, 0) < 0) {
            fprintf(stderr, "setns(%s): %s\n", ns[i].name, strerror(errno));
            return 1;
        }
        close(ns[i].fd);
        /* Host uid 0 not in container's uid_map (0 -> 65534),
         * so must setuid(0) to become root in target userns and keep caps. */
        if (strcmp(ns[i].name, "user") == 0) {
            if (setresgid(0, 0, 0) < 0 || setresuid(0, 0, 0) < 0) {
                fprintf(stderr, "setuid in userns: %s\n", strerror(errno));
                return 1;
            }
        }
    }

    pid_t p = fork();
    if (p < 0) die("fork exec");
    if (p == 0) {
        if (fchdir(rootfd) < 0) _exit(EXIT_SETUP_ERROR);
        close(rootfd);
        if (chroot(".") < 0) _exit(EXIT_SETUP_ERROR);
        if (chdir("/") < 0) _exit(EXIT_SETUP_ERROR);
        if (cgfd >= 0) close(cgfd);

        /* Mount /proc and install seccomp (same as child_fn) */
        if (mount("proc", "/proc", "proc", 0, NULL) < 0) {
            if (errno != EBUSY) _exit(EXIT_SETUP_ERROR);
        }
        namespace_drop_capabilities();
        namespace_install_seccomp(seccomp_mode, NULL);
        execvp(cmd[0], cmd);
        fprintf(stderr, "execvp %s: %s\n", cmd[0], strerror(errno));
        _exit(EXIT_CHILD_ERROR);
    }

    close(rootfd);
    if (cgfd >= 0) {
        char v[BUF_SIZE_SMALL];
        int n = snprintf(v, sizeof v, "%d", p);
        if (write(cgfd, v, n) < 0) { /* best-effort: container resources */ }
        close(cgfd);
    }

    int status = 0;
    while (waitpid(p, &status, 0) < 0 && errno == EINTR)
        ;
    return WIFEXITED(status) ? WEXITSTATUS(status) : EXIT_SIGNAL_BASE + WTERMSIG(status);
}

/* Give the interactive shell a `minicontainer` built-in that leaves the
 * container, so the same word works inside and outside. It is a shell function
 * read from a pipe (ENV=/proc/self/fd/N), so nothing is written to the image.
 * ash/dash honour ENV; bash does not, and `exit` still works there. */
static int shell_env_fd(void) {
    static const char script[] =
        "minicontainer() {\n"
        "  if [ $# -eq 0 ]; then exit 0; fi\n"
        "  printf 'inside %s: run minicontainer (no args) or exit to leave\\n' \"$MC_CONTAINER\"\n"
        "}\n";
    int p[2];
    if (pipe(p) < 0) return -1;
    ssize_t w = write(p[1], script, sizeof script - 1);
    close(p[1]);
    if (w != (ssize_t)(sizeof script - 1)) { close(p[0]); return -1; }
    /* The shell inside runs as the container's mapped uid (host 65534), while the
     * pipe belongs to host root: without world-read the open() of
     * /proc/self/fd/N fails EACCES and the shell silently skips ENV. */
    fchmod(p[0], 0644);
    int fd = fcntl(p[0], F_DUPFD, 10);          /* high fd, stays open across exec */
    close(p[0]);
    if (fd < 0) return -1;
    char path[64];
    snprintf(path, sizeof path, "/proc/self/fd/%d", fd);
    setenv("ENV", path, 1);
    return fd;
}

/* Enter a container's shell the way `conda activate` enters an environment:
 * the prompt says where you are, and leaving the shell does NOT stop the
 * container - you are back outside, the container keeps running. */
int do_shell(const char *id, char **cmd) {
    if (!valid_name(id)) { fprintf(stderr, "invalid container id\n"); return 1; }

    char dir[BUF_SIZE_LARGE], f[PATH_MAX + BUF_SIZE_SMALL], buf[BUF_SIZE_SMALL];
    snprintf(dir, sizeof dir, STATE_BASE "/%s", id);
    snprintf(f, sizeof f, "%s/pid", dir);
    if (read_small(f, buf, sizeof buf) < 0) {
        fprintf(stderr, "no container '%s'\n", id);
        return 1;
    }
    pid_t pid = atoi(buf);
    if (!pid_running(pid)) {
        fprintf(stderr, "container '%s' is not running - start it first:\n"
                        "  minicontainer start %s\n", id, id);
        return 1;
    }

    /* Is there a shell in there? Say so instead of an obscure execvp error. */
    char rootp[BUF_SIZE_SMALL], shp[PATH_MAX];
    snprintf(rootp, sizeof rootp, "/proc/%d/root", pid);
    snprintf(shp, sizeof shp, "%s/bin/sh", rootp);
    int have_sh = access(shp, X_OK) == 0;

    static char *sh_argv[] = { "/bin/sh", "-i", NULL };
    char **argv = cmd;
    int want_shell = (!argv || !argv[0]);
    if (want_shell) argv = sh_argv;
    int envfd = want_shell ? shell_env_fd() : -1;

    /* Prompt shows the container and the machine you are on, e.g.
     * "(app) tvbox:/ #". The host name is read before do_exec() changes the
     * UTS namespace, so it stays the machine the container runs on. */
    char host[BUF_SIZE_SMALL] = "";
    if (gethostname(host, sizeof host) != 0) host[0] = 0;
    host[sizeof host - 1] = 0;
    char ps1[BUF_SIZE_MEDIUM];
    snprintf(ps1, sizeof ps1, "(%s) %s:\\w # ", id, host[0] ? host : "container");
    setenv("PS1", ps1, 1);
    setenv("MC_CONTAINER", id, 1);
    setenv("MC_PROMPT", ps1, 1);

    /* have_sh is only a hint: the access() check goes through /proc/<pid>/root and can
     * say no on a box where the shell is perfectly runnable. Try anyway; the hint is
     * printed below only if the exec really fails. */

    pid_t init_pid = pid;                 /* host pid of the container's init */
    printf("entering %s  (prompt: (%s) %s:...)\n", id, id, host[0] ? host : "container");
    printf("  type `exit`, Ctrl-D, or `minicontainer` to come back - the container keeps running\n");
    fflush(stdout);

    /* Ctrl-C inside the shell must interrupt the container command, not us:
     * the parent and the child share the process group. */
    struct sigaction ign, old_int, old_quit;
    memset(&ign, 0, sizeof ign);
    ign.sa_handler = SIG_IGN;
    sigaction(SIGINT, &ign, &old_int);
    sigaction(SIGQUIT, &ign, &old_quit);

    int rc = do_exec(id, argv);
    if (envfd >= 0) close(envfd);

    sigaction(SIGINT, &old_int, NULL);
    sigaction(SIGQUIT, &old_quit, NULL);

    /* Still alive? kill(0) needs no path: after do_exec this process sits in the
     * container's mount namespace, where /run/minicontainer does not exist. */
    int still = pid_running(init_pid);
    if (rc != 0 && want_shell && !have_sh)
        fprintf(stderr,
                "container '%s' has no /bin/sh, so there is no interactive shell.\n"
                "  Run a command instead:  minicontainer exec %s <command> [args...]\n",
                id, id);
    if (still)
        printf("left %s - it is still running  (stop: minicontainer stop %s)\n", id, id);
    else
        printf("left %s - it is no longer running\n", id);
    fflush(stdout);
    return rc;
}
