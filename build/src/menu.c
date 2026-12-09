/* menu.c - full-screen terminal UI (no ncurses) + `setup`.
 *
 * Why no ncurses: the binary has to stay a single static file under the CI gate;
 * ANSI escape sequences plus termios are enough for a full-screen list, a form and
 * a scrollable text page, and they add no dependency to the device.
 *
 * Layout (every screen fills the terminal):
 *   line 1        identity + live status, right aligned
 *   line 2        rule
 *                 title
 *                 body (list / form / text), padded to the bottom
 *   last two      hint for the selected row, then the key line
 *
 * Keys: up/down (or j/k) move, Enter chooses, Esc leaves, Ctrl-C quits. The
 * number keys jump straight to an entry. Every action prints the CLI command it
 * runs, so the menu teaches the CLI instead of hiding it.
 */
#include "common.h"
#include "jsmn.h"
#include <termios.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#define UI_CONF_DEFAULT "/etc/minicontainer/ui.conf"
#define UI_LINE 256
#define UI_ITEMS 24
#define UI_MENU_MAX 160   /* rows ui_menu_ex() can scroll through */
#define UI_DIR_MAX 150    /* sub-directories the volume picker lists */
#define UI_FIELDS 12

static struct termios ui_orig;
static int ui_raw_on;
static int ui_sel[8];
static int ui_depth;

/* ---------------------------------------------------------------- terminal */

static void ui_restore(void) {
    if (!ui_raw_on) return;
    static const char seq[] = "\033[?1049l\033[?25h\033[0m";
    ssize_t w = write(STDOUT_FILENO, seq, sizeof seq - 1);
    (void)w;
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &ui_orig);
    ui_raw_on = 0;
}

static void ui_on_signal(int sig) {
    /* Only async-signal-safe work here: give the terminal back, then exit. */
    ui_raw_on = 1;
    ui_restore();
    _exit(128 + sig);
}

static int ui_begin(void) {
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) return -1;
    if (tcgetattr(STDIN_FILENO, &ui_orig) != 0) return -1;
    struct termios t = ui_orig;
    t.c_lflag &= (tcflag_t)~(ICANON | ECHO);
    t.c_iflag &= (tcflag_t)~(IXON | ICRNL);
    t.c_cc[VMIN] = 1;
    t.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &t) != 0) return -1;
    ui_raw_on = 1;
    atexit(ui_restore);
    signal(SIGINT, ui_on_signal);
    signal(SIGTERM, ui_on_signal);
    static const char seq[] = "\033[?1049h\033[?25l";
    ssize_t w = write(STDOUT_FILENO, seq, sizeof seq - 1);
    (void)w;
    return 0;
}

/* Read one byte, waiting at most ~100 ms. The byte after ESC is read this way:
 * a lone Esc must mean "back", not block until the next key arrives. */
static int ui_read_timeout(unsigned char *c) {
    struct termios t, s;
    if (tcgetattr(STDIN_FILENO, &t) != 0) return read(STDIN_FILENO, c, 1) == 1;
    s = t;
    s.c_cc[VMIN] = 0;
    s.c_cc[VTIME] = 1;                             /* 100 ms */
    if (tcsetattr(STDIN_FILENO, TCSANOW, &s) != 0) return read(STDIN_FILENO, c, 1) == 1;
    ssize_t r = read(STDIN_FILENO, c, 1);
    tcsetattr(STDIN_FILENO, TCSANOW, &t);
    return r == 1;
}

/* 'U'/'D'/'L'/'R' (moves), '\r' (select), 'q' (back/quit), digit, 's' (list
 * shortcut), or 0 on EOF. '0' selects the tenth row (Quit on the main screen). */
static int ui_key(void) {
    unsigned char c;
    for (;;) {
        ssize_t r = read(STDIN_FILENO, &c, 1);
        if (r <= 0) return 0;
        if (c == 27) {
            unsigned char s[2];
            if (!ui_read_timeout(&s[0])) return 'q';       /* lone Esc = back */
            if (s[0] != '[') return 'q';
            if (!ui_read_timeout(&s[1])) return 'q';
            if (s[1] == 'A') return 'U';
            if (s[1] == 'B') return 'D';
            if (s[1] == 'C') return 'R';
            if (s[1] == 'D') return 'L';
            continue;
        }
        if (c == '\r' || c == '\n') return '\r';
        if (c == 'k') return 'U';
        if (c == 'j') return 'D';
        if (c == 'h') return 'L';
        if (c == 'l') return 'R';
        if (c == 'b') return 'B';                  /* page up in a text page */
        if (c == 's') return 's';
        if (c >= '1' && c <= '9') return (int)c;
        if (c == '0') return '0';
        if (c == 3) return 'q';                    /* Ctrl-C */
        if (c == 'q' || c == 'Q') return 'q';
        if (c == ' ') return '\r';
    }
}

/* ------------------------------------------------------------ screen paint */

static int ui_rows = 24;
static int ui_cols = 80;

static void ui_size(void) {
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_row > 8 && ws.ws_col > 40) {
        ui_rows = ws.ws_row;
        ui_cols = ws.ws_col;
    }
    if (ui_cols > 120) ui_cols = 120;               /* keep the frame readable on wide screens */
}

static void ui_home(void) {
    static const char seq[] = "\033[H\033[2J\033[0m";
    ssize_t w = write(STDOUT_FILENO, seq, sizeof seq - 1);
    (void)w;
}

/* Shorten a string to n display columns (assumes no wide characters). */
static const char *ui_cut(const char *s, size_t n) {
    static char buf[4][UI_LINE];
    static int slot;
    char *out = buf[slot = (slot + 1) % 4];
    size_t i = 0;
    for (; s && s[i] && i + 1 < n && i + 1 < sizeof buf[0]; i++) out[i] = s[i];
    out[i] = 0;
    return out;
}

static void ui_rule(char c) {
    putchar(' ');
    for (int i = 0; i < ui_cols - 2; i++) putchar(c);
    putchar('\n');
}

/* Header: identity on the left, live status on the right. */
static void ui_header(const char *status) {
    ui_size();
    ui_home();
    char left[UI_LINE];
    snprintf(left, sizeof left, "minicontainer %s", MC_VERSION);
    int pad = ui_cols - 2 - (int)strlen(left) - (int)(status ? strlen(status) : 0);
    if (pad < 1) pad = 1;                           /* never glue status onto the name */
    printf(" %s", left);
    for (int i = 0; i < pad; i++) putchar(' ');
    printf("%s\n", status ? status : "");
    ui_rule('-');
}

/* Fill the body so the hint and the key line sit on the last two rows. */
static void ui_body_end(int used, const char *hint, const char *keys) {
    int has_hint = hint && hint[0];
    int blanks = ui_rows - used - 2 - (has_hint ? 1 : 0);
    for (int i = 0; i < blanks; i++) putchar('\n');
    ui_rule('-');
    if (has_hint) printf(" %s\n", ui_cut(hint, (size_t)ui_cols - 3));
    printf(" %s\n", keys);
    fflush(stdout);
}

static const char *UI_KEYS = "up/down - move    enter - choose    esc - back";
static const char *UI_KEYS_FORM = "up/down - field    left/right - change    enter - edit    esc - back";

/* One list screen. Returns the chosen index, -1 for back/quit, or -2 when the
 * `s` shortcut is enabled and pressed (the Containers list uses it for "shell"). */
static int ui_menu_ex(const char *title, const char *const *label, const char *const *help,
                      int n, int *selp, const char *keys, const char *status, int allow_s) {
    if (n > UI_MENU_MAX) n = UI_MENU_MAX;
    if (n <= 0) return -1;
    int sel = *selp;
    if (sel < 0 || sel >= n) sel = 0;
    for (;;) {
        ui_header(status);
        printf("\n %s\n\n", title);
        int used = 5;
        int first = 0;
        int room = ui_rows - 8;                      /* body lines available */
        if (n > room) room -= 2;                     /* reserve the two ... rows */
        if (room < 1) room = 1;
        if (n > room) {
            if (sel >= room) first = sel - room + 1;
            if (first > n - room) first = n - room;
        }
        int last = first + room < n ? first + room : n;
        if (first > 0) { printf("        ... %d above\n", first); used++; }
        for (int i = first; i < last; i++) {
            if (i == sel) printf("\033[7m    %2d  %-*s\033[0m\n", i + 1, ui_cols - 8, ui_cut(label[i], (size_t)ui_cols - 8));
            else printf("    %2d  %s\n", i + 1, ui_cut(label[i], (size_t)ui_cols - 8));
            used++;
        }
        if (last < n) { printf("        ... %d below\n", n - last); used++; }
        ui_body_end(used, help && help[sel] ? help[sel] : "", keys ? keys : UI_KEYS);
        int k = ui_key();
        *selp = sel;
        if (k == 'q' || k == 0) return -1;
        if (k == 's' && allow_s) return -2;
        if (k == 'U') sel = (sel + n - 1) % n;
        else if (k == 'D') sel = (sel + 1) % n;
        else if (k == '\r') return sel;
        else if (k == '0' && n >= 10) { *selp = 9; return 9; }
        else if (k >= '1' && k <= '9' && k - '1' < n) { *selp = k - '1'; return k - '1'; }
    }
}

static int ui_menu(const char *title, const char *const *label, const char *const *help,
                   int n, int *selp, const char *keys, const char *status) {
    return ui_menu_ex(title, label, help, n, selp, keys, status, 0);
}

/* Hold the normal screen (not the menu's alt screen) so the command and its
 * output stay visible until the user presses a key. Raw mode here so one key
 * is enough and no newline is left for the next screen to consume. */
static void ui_pause(void) {
    printf("\n  -- press Enter to go back --");
    fflush(stdout);
    struct termios old, raw;
    int raw_ok = tcgetattr(STDIN_FILENO, &old) == 0;
    if (raw_ok) {
        raw = old;
        raw.c_lflag &= (tcflag_t)~(ICANON | ECHO);
        raw.c_iflag &= (tcflag_t)~(IXON | ICRNL);
        raw.c_cc[VMIN] = 1;
        raw.c_cc[VTIME] = 0;
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw);
    }
    for (;;) {
        int k = ui_key();
        if (k == '\r' || k == 'q' || k == 0) break;   /* 0 = EOF: never spin here */
    }
    if (raw_ok) tcsetattr(STDIN_FILENO, TCSAFLUSH, &old);
    putchar('\n');
    fflush(stdout);
}

/* A child that turned on job control (an interactive `sh -i`, for instance) made
 * its own process group the terminal's foreground group. Once it is gone this
 * process is in the background, so the tcsetattr() inside ui_begin() would raise
 * SIGTTOU and stop the menu ("[1]+ Stopped minicontainer", dropped at the host
 * prompt). Take the terminal back first, with SIGTTOU ignored for the call. */
static void ui_take_terminal(void) {
    struct sigaction ign, old;
    memset(&ign, 0, sizeof ign);
    ign.sa_handler = SIG_IGN;
    sigaction(SIGTTOU, &ign, &old);
    if (isatty(STDIN_FILENO)) tcsetpgrp(STDIN_FILENO, getpgrp());
    sigaction(SIGTTOU, &old, NULL);
}

/* Run a child command at the real terminal, then come back to the menu. */
static int ui_run_p(char *const *argv, int pause);
static int ui_run_quiet(char *const *argv, char *out, size_t outn);
static void ui_show_text(const char *title, const char *text);
static const char *ui_home_dir(void);

static int ui_run(char *const *argv) {
    return ui_run_p(argv, 1);
}

static int ui_run_p(char *const *argv, int pause) {
    ui_restore();
    printf("\n  $");
    for (int i = 1; argv[i]; i++) printf(" %s", argv[i]);
    putchar('\n');
    fflush(stdout);
    int rc = 1;
    pid_t p = fork();
    if (p == 0) {
        execv(argv[0], argv);
        fprintf(stderr, "  cannot exec %s: %s\n", argv[0], strerror(errno));
        _exit(127);
    }
    if (p > 0) {
        int st = 0;
        waitpid(p, &st, 0);
        rc = WIFEXITED(st) ? WEXITSTATUS(st) : 1;
    }
    printf("\n  [exit %d]\n", rc);
    fflush(stdout);
    ui_take_terminal();
    if (pause || rc != 0) ui_pause();          /* output stays on screen until Enter */
    if (ui_begin() != 0) return rc;
    return rc;
}

/* Run a child with no plumbing on screen: no "$ command", no "[exit N]", no
 * extra Enter. Menu actions use this so the user sees the result, not the CLI.
 * stdout and stderr are kept in 'out' so a failure can be shown as a page. */
static int ui_run_quiet(char *const *argv, char *out, size_t outn) {
    if (outn) out[0] = 0;
    int fds[2];
    if (pipe(fds) < 0) return ui_run_p(argv, 0);
    pid_t p = fork();
    if (p == 0) {
        close(fds[0]);
        dup2(fds[1], STDOUT_FILENO);
        dup2(fds[1], STDERR_FILENO);
        close(fds[1]);
        execv(argv[0], argv);
        _exit(127);
    }
    close(fds[1]);
    size_t used = 0;
    char buf[256];
    ssize_t r;
    while ((r = read(fds[0], buf, sizeof buf)) > 0) {
        if (outn && used + (size_t)r + 1 < outn) {
            memcpy(out + used, buf, (size_t)r);
            used += (size_t)r;
            out[used] = 0;
        }
    }
    close(fds[0]);
    int st = 0;
    while (waitpid(p, &st, 0) < 0 && errno == EINTR) {}
    return WIFEXITED(st) ? WEXITSTATUS(st) : 1;
}

/* Last non-empty line of captured output: that is the id the runtime used. */
static void ui_last_line(const char *s, char *out, size_t n) {
    out[0] = 0;
    const char *best = NULL;
    size_t bestlen = 0;
    for (const char *p = s; p && *p;) {
        const char *e = strchr(p, '\n');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        size_t b = 0, en = len;
        while (b < en && (p[b] == ' ' || p[b] == '\t' || p[b] == '\r')) b++;
        while (en > b && (p[en - 1] == ' ' || p[en - 1] == '\t' || p[en - 1] == '\r')) en--;
        if (en > b) { best = p + b; bestlen = en - b; }
        p = e ? e + 1 : NULL;
    }
    if (best && bestlen < n) { memcpy(out, best, bestlen); out[bestlen] = 0; }
}


/* Run a child with no plumbing on screen: no "$ command", no "[exit N]", no
 * extra Enter. Menu actions use this so the user sees the result, not the CLI.
 * stdout and stderr are kept in 'out' so a failure can be shown as a page. */


static const char *ui_self(void) {
    static char exe[PATH_MAX];
    if (exe[0]) return exe;
    ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (n <= 0) snprintf(exe, sizeof exe, "minicontainer");
    else exe[n] = 0;
    return exe;
}

/* Ask for one line of text on the bottom two rows. Raw mode on purpose: Esc
 * cancels the edit, and arrow keys do not end up inside the value (in canonical
 * mode they used to be stored as literal ^[[A, and an Esc became ^[). */
static int ui_ask(const char *prompt, const char *def, char *out, size_t n) {
    /* 'def' may point at 'out' (callers do ui_ask(p, buf, buf, n)); copy it first so
     * the write back at the end cannot alias. */
    char defbuf[UI_LINE];
    snprintf(defbuf, sizeof defbuf, "%s", def ? def : "");
    def = defbuf;
    ui_restore();
    printf("\n  %s%s%s%s: ", prompt, *def ? " [" : "", def, *def ? "]" : "");
    fflush(stdout);
    char buf[UI_LINE];
    size_t l = 0;
    buf[0] = 0;
    struct termios old, raw;
    int raw_ok = tcgetattr(STDIN_FILENO, &old) == 0;
    if (raw_ok) {
        raw = old;
        raw.c_lflag &= (tcflag_t)~(ICANON | ECHO);
        raw.c_iflag &= (tcflag_t)~(IXON | ICRNL);
        raw.c_cc[VMIN] = 1;
        raw.c_cc[VTIME] = 0;
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw);
    }
    int rc = -1;
    for (;;) {
        unsigned char c;
        if (read(STDIN_FILENO, &c, 1) != 1) break;
        if (c == '\r' || c == '\n') { rc = 0; break; }
        if (c == 27 || c == 3) {                  /* Esc / Ctrl-C: cancel */
            printf(" (cancelled)\n");
            fflush(stdout);
            break;
        }
        if (c == 127 || c == 8) {                 /* backspace */
            if (l > 0) { l--; buf[l] = 0; printf("\b \b"); fflush(stdout); }
            continue;
        }
        if (c == 21) {                            /* Ctrl-U: clear the line */
            while (l > 0) { l--; printf("\b \b"); }
            buf[0] = 0;
            fflush(stdout);
            continue;
        }
        if (c == 4) { if (l == 0) break; continue; }   /* Ctrl-D on empty: cancel */
        if (c < 32) continue;                     /* other control bytes are ignored */
        if (l + 1 < sizeof buf && l + 1 < n) {
            buf[l++] = (char)c;
            buf[l] = 0;
            putchar(c);
            fflush(stdout);
        }
    }
    if (raw_ok) tcsetattr(STDIN_FILENO, TCSAFLUSH, &old);   /* drops any ESC tail */
    if (rc == 0) snprintf(out, n, "%s", l == 0 ? def : buf);
    if (ui_begin() != 0) return -1;
    return rc;
}

/* ------------------------------------------------------------- settings */

struct ui_cfg {
    char image[UI_LINE];
    char name[64];
    char ram[32];
    char cpu[16];
    char net[16];
    char ports[64];
    char volume[PATH_MAX + 64];
    int detach;
};

static struct ui_cfg *ui_cfg_ptr;    /* the menu's live settings (image picker) */

static const char *ui_conf_path(void) {
    const char *p = getenv("MC_UI_CONF");
    return (p && *p) ? p : UI_CONF_DEFAULT;
}

static int ui_name_ok(const char *s);      /* defined below, used when loading */

static void ui_cfg_defaults(struct ui_cfg *c) {
    memset(c, 0, sizeof *c);
    snprintf(c->image, sizeof c->image, "alpine-3.19");
    snprintf(c->name, sizeof c->name, "app");
    snprintf(c->ram, sizeof c->ram, "64M");
    snprintf(c->cpu, sizeof c->cpu, "50");
    snprintf(c->net, sizeof c->net, "host");
    c->detach = 1;
}

/* A publish spec the runtime can actually use: HOST:CONTAINER, both numeric.
 * The container side must be >= 1024 - mapped root has no CAP_NET_BIND_SERVICE,
 * so an app cannot listen on a low port inside the container. */
static int ui_ports_ok(const char *v) {
    if (!v || !*v) return 1;
    int h = 0, c = 0, used = 0;
    if (sscanf(v, "%d:%d%n", &h, &c, &used) != 2 || v[used] != 0) return 0;
    return h >= 1 && h <= 65535 && c >= 1024 && c <= 65535;
}

/* -v wants HOST:CONTAINER, and the host side has to be a real directory. */
static int ui_volume_ok(const char *v) {
    if (!v || !*v) return 1;
    char host[PATH_MAX];
    snprintf(host, sizeof host, "%s", v);
    char *colon = strchr(host, ':');
    if (!colon) return 0;
    *colon = 0;
    struct stat st;
    return host[0] == '/' && stat(host, &st) == 0 && S_ISDIR(st.st_mode);
}

static void ui_cfg_load(struct ui_cfg *c) {
    ui_cfg_defaults(c);
    FILE *f = fopen(ui_conf_path(), "r");
    if (!f) return;
    char line[UI_LINE * 2];
    while (fgets(line, sizeof line, f)) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        char *v = eq + 1;
        size_t n = strlen(v);
        while (n && (v[n - 1] == '\n' || v[n - 1] == '\r')) v[--n] = 0;
        if (!strcmp(line, "image")) snprintf(c->image, sizeof c->image, "%s", v);
        else if (!strcmp(line, "name")) snprintf(c->name, sizeof c->name, "%s", v);
        else if (!strcmp(line, "ram")) snprintf(c->ram, sizeof c->ram, "%s", v);
        else if (!strcmp(line, "cpu")) snprintf(c->cpu, sizeof c->cpu, "%s", v);
        else if (!strcmp(line, "net")) snprintf(c->net, sizeof c->net, "%s", v);
        else if (!strcmp(line, "ports")) snprintf(c->ports, sizeof c->ports, "%s", v);
        else if (!strcmp(line, "volume")) snprintf(c->volume, sizeof c->volume, "%s", v);
        else if (!strcmp(line, "detach")) c->detach = atoi(v) != 0;
    }
    fclose(f);
    /* A name saved before names were validated (or edited by hand) must not
     * block Create: fall back to the default instead of failing every run. */
    if (!ui_name_ok(c->name)) snprintf(c->name, sizeof c->name, "app");
    /* Same for the fields that are pickers now: drop values the runtime would
     * refuse, and keep the network/publish pair consistent. */
    if (!ui_ports_ok(c->ports)) c->ports[0] = 0;
    if (c->ports[0]) snprintf(c->net, sizeof c->net, "bridge");
    if (!ui_volume_ok(c->volume)) c->volume[0] = 0;
}

/* mkdir -p for the config directory (no external command needed). */
static void ui_mkdir_p(const char *path) {
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof tmp, "%s", path);
    for (char *q = tmp + 1; *q; q++) {
        if (*q != '/') continue;
        *q = 0;
        mkdir(tmp, 0755);
        *q = '/';
    }
    mkdir(tmp, 0755);
}

static int ui_cfg_save(const struct ui_cfg *c) {
    const char *p = ui_conf_path();
    char dir[PATH_MAX];
    snprintf(dir, sizeof dir, "%s", p);
    char *slash = strrchr(dir, '/');
    if (slash) { *slash = 0; if (dir[0]) ui_mkdir_p(dir); }
    FILE *f = fopen(p, "w");
    if (!f) return -1;
    fprintf(f, "# minicontainer menu defaults (edit freely)\n");
    fprintf(f, "image=%s\nname=%s\nram=%s\ncpu=%s\nnet=%s\nports=%s\ndetach=%d\n",
            c->image, c->name, c->ram, c->cpu, c->net, c->ports, c->detach);
    if (c->volume[0]) fprintf(f, "volume=%s\n", c->volume);
    fclose(f);
    return 0;
}

/* ------------------------------------------------------------- form widget */

struct uifield {
    const char *label;
    char *value;
    size_t vlen;
    int kind;                     /* 0 text, 1 enum, 2 number, 3 toggle */
    const char *const *choices;
    int nchoices;
    long min, max, step;
};

static void ui_field_change(struct uifield *f, int dir) {
    if (f->kind == 4) return;                       /* read-only row (details screen) */
    if (f->kind == 1 && f->choices && f->nchoices > 0) {
        int cur = 0;
        for (int i = 0; i < f->nchoices; i++) if (!strcmp(f->choices[i], f->value)) cur = i;
        cur = (cur + (dir > 0 ? 1 : f->nchoices - 1)) % f->nchoices;
        snprintf(f->value, f->vlen, "%s", f->choices[cur]);
    } else if (f->kind == 2) {
        long v = strtol(f->value, NULL, 10) + dir * (f->step ? f->step : 1);
        if (v < f->min) v = f->min;
        if (f->max && v > f->max) v = f->max;
        snprintf(f->value, f->vlen, "%ld", v);
    } else if (f->kind == 3) {
        snprintf(f->value, f->vlen, "%ld", strtol(f->value, NULL, 10) ? 0L : 1L);
    }
}

/* Render fields + one action row. 0 = action chosen, -1 = back. */

static int ui_pick_image(char *value, size_t vlen);   /* defined after the inventory */
static int ui_pick_port(char *value, size_t vlen);
static int ui_pick_dir(char *value, size_t vlen);
static int ui_pick_command(char *value, size_t vlen);
static void ui_act_images(struct ui_cfg *c);

/* Publishing needs --net=bridge. Keep the two rows consistent while editing:
 * choosing a port switches the network, and switching away clears the port. */
static void ui_form_set(struct uifield *f, int nf, const char *label, const char *v) {
    for (int i = 0; i < nf; i++)
        if (!strcmp(f[i].label, label)) snprintf(f[i].value, f[i].vlen, "%s", v);
}

static int ui_form_keys(const char *title, struct uifield *f, int nf, const char *action,
                        const char *hint, const char *status, const char *keys, int start_sel) {
    int sel = start_sel;
    for (;;) {
        ui_header(status);
        printf("\n %s\n\n", title);
        int used = 5;
        for (int i = 0; i < nf; i++) {
            char shown[UI_LINE];
            if (f[i].kind == 3) snprintf(shown, sizeof shown, "%s", strtol(f[i].value, NULL, 10) ? "yes" : "no");
            else snprintf(shown, sizeof shown, "%s", f[i].value[0] ? f[i].value : "(none)");
            char row[UI_LINE];
            snprintf(row, sizeof row, "%-10s %s", f[i].label, shown);
            if (i == sel) printf("\033[7m    %s\033[0m\n", ui_cut(row, (size_t)ui_cols - 6));
            else printf("    %s\n", ui_cut(row, (size_t)ui_cols - 6));
            used++;
        }
        printf("\n");
        used++;
        char act[UI_LINE];
        snprintf(act, sizeof act, "[ %s ]", action);
        if (sel == nf) printf("\033[7m    %-*s\033[0m\n", ui_cols - 6, act);
        else printf("    %s\n", act);
        used++;
        ui_body_end(used, hint, keys);
        int k = ui_key();
        if (k == 'q' || k == 0) return -1;
        if (k == 'U') sel = (sel + nf) % (nf + 1);
        else if (k == 'D') sel = (sel + 1) % (nf + 1);
        else if (k == 'L' && sel < nf) {
            ui_field_change(&f[sel], -1);
            if (!strcmp(f[sel].label, "network") && strcmp(f[sel].value, "bridge"))
                ui_form_set(f, nf, "ports", "");      /* -p needs bridge */
        }
        else if (k == 'R' && sel < nf) {
            ui_field_change(&f[sel], 1);
            if (!strcmp(f[sel].label, "network") && strcmp(f[sel].value, "bridge"))
                ui_form_set(f, nf, "ports", "");
        }
        else if (k == '\r') {
            if (sel == nf) return 0;
            if (f[sel].kind == 4) return 0;   /* read-only form: the only action is Actions */
            if (f[sel].kind == 0) {
                char v[UI_LINE];
                if (ui_ask(f[sel].label, f[sel].value, v, sizeof v) == 0)
                    snprintf(f[sel].value, f[sel].vlen, "%s", v);
            } else if (f[sel].kind == 5) {
                ui_pick_image(f[sel].value, f[sel].vlen);
            } else if (f[sel].kind == 6) {
                if (ui_pick_port(f[sel].value, f[sel].vlen) == 0 && f[sel].value[0])
                    ui_form_set(f, nf, "network", "bridge");
            } else if (f[sel].kind == 7) {
                ui_pick_dir(f[sel].value, f[sel].vlen);
            } else if (f[sel].kind == 8) {
                ui_pick_command(f[sel].value, f[sel].vlen);
            } else {
                ui_field_change(&f[sel], 1);
            }
        }
    }
}

/* The usual form: standard key line. start_sel = row to focus first. */
static int ui_form(const char *title, struct uifield *f, int nf, const char *action,
                   const char *hint, const char *status, int start_sel) {
    return ui_form_keys(title, f, nf, action, hint, status, UI_KEYS_FORM, start_sel);
}

/* --------------------------------------------------------------- inventory */

static const char *ui_state_base(void) {
    const char *p = getenv("MC_STATE_BASE");
    return (p && *p) ? p : STATE_BASE;
}

/* One pass over the state dir: total containers and how many are alive. */
static int ui_count_containers(int *running) {
    DIR *d = opendir(ui_state_base());
    if (!d) return 0;
    int n = 0, run = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.' || !valid_name(e->d_name)) continue;
        n++;
        char f[PATH_MAX + 64], buf[64] = "";
        if (fmt_path(f, sizeof f, "%s/%s/pid", ui_state_base(), e->d_name) == 0)
            read_small(f, buf, sizeof buf);
        long pid = strtol(buf, NULL, 10);
        if (pid > 0 && kill((pid_t)pid, 0) == 0) run++;
    }
    closedir(d);
    if (running) *running = run;
    return n;
}

static int ui_count_images(void) {
    char dir[PATH_MAX];
    if (fmt_path(dir, sizeof dir, "%s/images", img_base()) < 0) return 0;
    DIR *d = opendir(dir);
    if (!d) return 0;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d))) if (e->d_name[0] != '.' && valid_name(e->d_name)) n++;
    closedir(d);
    return n;
}

static void ui_status(char *out, size_t n) {
    int run = 0;
    int total = ui_count_containers(&run);
    int img = ui_count_images();
    const char *in = getenv("MC_CONTAINER");        /* set by `shell` */
    if (in && *in)
        snprintf(out, n, "inside %s   %d running / %d container%s   %d image%s",
                 in, run, total, total == 1 ? "" : "s", img, img == 1 ? "" : "s");
    else
        snprintf(out, n, "%d running / %d container%s   %d image%s",
                 run, total, total == 1 ? "" : "s", img, img == 1 ? "" : "s");
}

static int ui_list_containers(char names[][64], char states[][16], char cmds[][96], int max) {
    DIR *d = opendir(ui_state_base());
    if (!d) return 0;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) && n < max) {
        if (e->d_name[0] == '.' || !valid_name(e->d_name)) continue;
        char f[PATH_MAX + 64], buf[64] = "";
        snprintf(names[n], 64, "%s", e->d_name);
        if (fmt_path(f, sizeof f, "%s/%s/pid", ui_state_base(), e->d_name) == 0) read_small(f, buf, sizeof buf);
        long pid = strtol(buf, NULL, 10);
        snprintf(states[n], 16, "%s", (pid > 0 && kill((pid_t)pid, 0) == 0) ? "RUNNING" : "STOPPED");
        buf[0] = 0;
        if (fmt_path(f, sizeof f, "%s/%s/cmd", ui_state_base(), e->d_name) == 0) read_small(f, buf, sizeof buf);
        snprintf(cmds[n], 96, "%s", buf);
        n++;
    }
    closedir(d);
    /* readdir order changes as containers come and go; sort so a row keeps its
     * place while you look at it. */
    for (int i = 1; i < n; i++) {
        char tn[64], ts[16], tc[96];
        snprintf(tn, sizeof tn, "%s", names[i]);
        snprintf(ts, sizeof ts, "%s", states[i]);
        snprintf(tc, sizeof tc, "%s", cmds[i]);
        int j = i - 1;
        while (j >= 0 && strcmp(names[j], tn) > 0) {
            snprintf(names[j + 1], 64, "%s", names[j]);
            snprintf(states[j + 1], 16, "%s", states[j]);
            snprintf(cmds[j + 1], 96, "%s", cmds[j]);
            j--;
        }
        snprintf(names[j + 1], 64, "%s", tn);
        snprintf(states[j + 1], 16, "%s", ts);
        snprintf(cmds[j + 1], 96, "%s", tc);
    }
    return n;
}

static int ui_list_images(char names[][64], char archs[][16], int max) {
    char dir[PATH_MAX];
    if (fmt_path(dir, sizeof dir, "%s/images", img_base()) < 0) return 0;
    DIR *d = opendir(dir);
    if (!d) return 0;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) && n < max) {
        if (e->d_name[0] == '.' || !valid_name(e->d_name)) continue;
        snprintf(names[n], 64, "%s", e->d_name);
        char f[PATH_MAX + 64], meta[1024] = "";
        archs[n][0] = 0;
        if (fmt_path(f, sizeof f, "%s/images/%s/meta", img_base(), e->d_name) == 0) read_small(f, meta, sizeof meta);
        char *a = strstr(meta, "arch=");
        if (a) sscanf(a + 5, "%15s", archs[n]);
        n++;
    }
    closedir(d);
    for (int i = 1; i < n; i++) {
        char tn[64], ta[16];
        snprintf(tn, sizeof tn, "%s", names[i]);
        snprintf(ta, sizeof ta, "%s", archs[i]);
        int j = i - 1;
        while (j >= 0 && strcmp(names[j], tn) > 0) {
            snprintf(names[j + 1], 64, "%s", names[j]);
            snprintf(archs[j + 1], 16, "%s", archs[j]);
            j--;
        }
        snprintf(names[j + 1], 64, "%s", tn);
        snprintf(archs[j + 1], 16, "%s", ta);
    }
    return n;
}

/* Pick an image from the store with up/down/enter - no typing a ref by hand.
 * The last row opens Images for pull/build, then comes back to this list. */
/* Is this name a stored image? Fills arch from its meta when it has one.
 * A Docker ref is flattened the way `run` looks it up (':' and '/' -> '-'), so
 * a ref that run would resolve also passes this check. */
static int ui_image_arch(const char *name, char *arch, size_t an) {
    char dir[PATH_MAX], alt[64] = "";
    const char *cands[2];
    arch[0] = 0;
    /* valid_name() allows ':', so try the literal name first and the flattened
     * spelling second; run accepts either. */
    size_t o = 0;
    for (const char *p = name; *p && o + 1 < sizeof alt; p++)
        alt[o++] = (*p == ':' || *p == '/') ? '-' : *p;
    alt[o] = 0;
    cands[0] = name;
    cands[1] = strcmp(alt, name) ? alt : NULL;
    for (int i = 0; i < 2 && cands[i]; i++) {
        if (!valid_name(cands[i])) continue;
        if (fmt_path(dir, sizeof dir, "%s/images/%s", img_base(), cands[i]) < 0) continue;
        if (access(dir, F_OK) != 0) continue;
        char f[PATH_MAX], meta[1024] = "";
        if (fmt_path(f, sizeof f, "%s/meta", dir) == 0 && read_small(f, meta, sizeof meta) >= 0) {
            char *a = strstr(meta, "arch=");
            if (a) { char tmp[16] = ""; sscanf(a + 5, "%15s", tmp); snprintf(arch, an, "%s", tmp); }
        }
        return 1;
    }
    return 0;
}

/* The store flattens a Docker ref the same way the runtime does when it looks
 * one up: "docker.io/library/busybox:latest" -> "busybox-latest". */
static void ui_store_name(const char *ref, char *out, size_t n) {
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

static int ui_pick_image(char *value, size_t vlen) {
    for (;;) {
        char names[UI_ITEMS][64], archs[UI_ITEMS][16];
        int nimg = ui_list_images(names, archs, UI_ITEMS);
        static char row[UI_ITEMS + 2][UI_LINE];
        static const char *rows[UI_ITEMS + 2];
        static const char *helps[UI_ITEMS + 2];
        static const char *vals[UI_ITEMS + 2];
        int n = 0, cur = -1, more;
        char alt[64] = "";
        int in_store = 0;
        for (int i = 0; i < nimg; i++) if (!strcmp(names[i], value)) in_store = 1;
        /* A ref that was pulled earlier is stored under its flattened name; use
         * that row instead of showing a misleading "(not in the store)". */
        if (value[0] && !in_store) {
            ui_store_name(value, alt, sizeof alt);
            for (int i = 0; i < nimg; i++) if (!strcmp(names[i], alt)) { in_store = 1; break; }
        }
        if (value[0] && !in_store) {
            snprintf(row[n], UI_LINE, "%s   (not in the store)", value);
            rows[n] = row[n];
            helps[n] = "kept as typed - pull it from Images, or pick one below";
            vals[n] = value;
            cur = n++;
        }
        for (int i = 0; i < nimg && n < UI_ITEMS; i++) {
            int here = !archs[i][0] || !strcmp(archs[i], MC_ARCH);
            snprintf(row[n], UI_LINE, "%-28s %s%s", names[i], archs[i][0] ? archs[i] : "-",
                     here ? "" : "  (not this machine)");
            rows[n] = row[n];
            helps[n] = here ? "in the store - used as-is"
                            : "in the store for another arch; Create will refuse it";
            vals[n] = names[i];
            if (!strcmp(names[i], value) || (alt[0] && !strcmp(names[i], alt))) cur = n;
            n++;
        }
        more = n;
        rows[n] = "Get more images  (pull or build)";
        helps[n] = "opens Images; the list here is refreshed when you come back";
        vals[n] = NULL;
        n++;
        char status[64];
        ui_status(status, sizeof status);
        int sel = cur >= 0 ? cur : 0;
        int r = ui_menu("Pick an image", rows, helps, n, &sel,
                        "up/down - move    enter - choose    esc - back", status);
        if (r < 0) return -1;
        if (sel == more) {
            if (ui_cfg_ptr) ui_act_images(ui_cfg_ptr);
            continue;
        }
        snprintf(value, vlen, "%s", vals[sel]);
        return 0;
    }
}

/* Can this host port be published right now? bind() to 0.0.0.0 is the same
 * check the kernel does for a real listener; a failure means the port is taken. */
static int ui_port_free(int port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return 1;                     /* cannot tell: do not hide it */
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_ANY);
    sa.sin_port = htons((unsigned short)port);
    int free_now = bind(fd, (struct sockaddr *)&sa, sizeof sa) == 0;
    close(fd);
    return free_now;
}

/* Publish a port by choosing it. Only free host ports are listed, and every row
 * keeps host == container: a container port below 1024 cannot be bound by the
 * app inside, so those mappings are not offered at all. */
static int ui_pick_port(char *value, size_t vlen) {
    static const int ports[] = { 8080, 8000, 3000, 5000, 9000, 1883, 5432, 6379, 2222 };
    static const char *const what[] = {
        "web / app", "python http.server", "node / app", "flask / app",
        "app / portainer", "mqtt", "postgres", "redis", "ssh (if it listens on 2222)",
    };
    static char row[UI_ITEMS][UI_LINE];
    static const char *rows[UI_ITEMS];
    static const char *helps[UI_ITEMS];
    static char vals[UI_ITEMS][32];
    int n = 0;
    snprintf(row[n], UI_LINE, "(none)  no published port");
    rows[n] = row[n];
    helps[n] = "reachable from inside the container only";
    vals[n][0] = 0;
    n++;
    for (int i = 0; i < (int)(sizeof ports / sizeof ports[0]) && n < UI_ITEMS; i++) {
        if (!ui_port_free(ports[i])) continue;
        snprintf(row[n], UI_LINE, "host %d -> container %d   %s", ports[i], ports[i], what[i]);
        rows[n] = row[n];
        helps[n] = "free on this machine now; choosing it switches network to bridge";
        snprintf(vals[n], sizeof vals[n], "%d:%d", ports[i], ports[i]);
        n++;
    }
    char status[64];
    ui_status(status, sizeof status);
    int sel = 0;
    for (int i = 0; i < n; i++) if (!strcmp(vals[i], value)) sel = i;
    int r = ui_menu("Publish a port", rows, helps, n, &sel,
                    "up/down - move    enter - use    esc - keep the current value", status);
    if (r < 0) return -1;
    snprintf(value, vlen, "%s", vals[r]);
    return 0;
}

/* Pick a host directory that exists (only real ones are listed), then bind it
 * inside at the same path: the form stores HOST:CONTAINER for `-v`. */
static int ui_pick_dir(char *value, size_t vlen) {
    char cur[PATH_MAX] = "/";
    if (value[0]) {
        char tmp[PATH_MAX];
        snprintf(tmp, sizeof tmp, "%s", value);
        char *colon = strchr(tmp, ':');
        if (colon) *colon = 0;
        struct stat st;
        if (tmp[0] == '/' && stat(tmp, &st) == 0 && S_ISDIR(st.st_mode))
            snprintf(cur, sizeof cur, "%s", tmp);
    }
    for (;;) {
        /* Sized for a full directory, not for one screen: ui_menu scrolls, and
         * a list cut at 21 entries *before* sorting used to drop folders such as
         * /bin or /srv depending on readdir() order. */
        static char row[UI_DIR_MAX + 4][UI_LINE];
        static const char *rows[UI_DIR_MAX + 4];
        static const char *helps[UI_DIR_MAX + 4];
        static char paths[UI_DIR_MAX + 4][PATH_MAX];
        int act[UI_DIR_MAX + 4];               /* 0 none, 1 use, 2 up, 3 open */
        int n = 0;
        snprintf(row[n], UI_LINE, "(none)  no extra directory");
        rows[n] = row[n];
        helps[n] = "the container keeps its own filesystem";
        paths[n][0] = 0;
        act[n] = 0;
        n++;
        if (strcmp(cur, "/") != 0) {          /* never bind the host root over / */
            snprintf(row[n], UI_LINE, "[ Use %s ]", cur);
            rows[n] = row[n];
            helps[n] = "bind-mount it inside at the same path";
            snprintf(paths[n], PATH_MAX, "%s", cur);
            act[n] = 1;
            n++;
            snprintf(row[n], UI_LINE, "..  (up one level)");
            rows[n] = row[n];
            helps[n] = "go to the parent directory";
            paths[n][0] = 0;
            act[n] = 2;
            n++;
        }
        /* readdir order is arbitrary; sort so the rows never jump. */
        static char names[UI_DIR_MAX][256];
        int nd = 0, more = 0;
        DIR *d = opendir(cur);
        int readable = d != NULL;
        if (d) {
            struct dirent *e;
            while ((e = readdir(d))) {
                if (e->d_name[0] == '.') continue;
                char full[PATH_MAX];
                struct stat st;
                if (fmt_path(full, sizeof full, "%s/%s", cur, e->d_name) < 0) continue;
                if (stat(full, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
                if (nd >= UI_DIR_MAX) { more++; continue; }
                snprintf(names[nd], sizeof names[nd], "%s", e->d_name);
                nd++;
            }
            closedir(d);
        }
        for (int i = 1; i < nd; i++) {
            char tn[256];
            snprintf(tn, sizeof tn, "%s", names[i]);
            int j = i - 1;
            while (j >= 0 && strcmp(names[j], tn) > 0) {
                snprintf(names[j + 1], sizeof names[0], "%s", names[j]);
                j--;
            }
            snprintf(names[j + 1], sizeof names[0], "%s", tn);
        }
        for (int i = 0; i < nd && n < UI_DIR_MAX + 3; i++) {
            snprintf(row[n], UI_LINE, "%s/", names[i]);
            rows[n] = row[n];
            helps[n] = "open this directory";
            snprintf(paths[n], PATH_MAX, "%s/%s", strcmp(cur, "/") ? cur : "", names[i]);
            act[n] = 3;
            n++;
        }
        if (more && n < UI_DIR_MAX + 4) {
            snprintf(row[n], UI_LINE, "(%d more not shown - use the CLI: -v HOST:CONTAINER)", more);
            rows[n] = row[n];
            helps[n] = "this directory has too many sub-directories for one list";
            paths[n][0] = 0;
            act[n] = 2;
            n++;
        }
        if (!readable && n < UI_DIR_MAX + 4) {
            snprintf(row[n], UI_LINE, "(cannot read %s)", cur);
            rows[n] = row[n];
            helps[n] = "permission denied - go up and pick another one";
            paths[n][0] = 0;
            act[n] = 2;
            n++;
        }
        char status[64];
        ui_status(status, sizeof status);
        int sel = 0;
        int r = ui_menu("Pick a host directory", rows, helps, n, &sel,
                        "up/down - move    enter - open or use    esc - back", status);
        if (r < 0) return -1;
        if (act[r] == 0) { value[0] = 0; return 0; }
        if (act[r] == 1) { snprintf(value, vlen, "%s:%s", paths[r], paths[r]); return 0; }
        if (act[r] == 2) {
            char *slash = strrchr(cur, '/');
            if (!slash || slash == cur) snprintf(cur, sizeof cur, "/");
            else *slash = 0;
            continue;
        }
        snprintf(cur, sizeof cur, "%s", paths[r]);
    }
}

/* Command presets, so the common cases need no typing. "Custom" is the only
 * row that opens a text prompt, and Esc cancels it. */
static int ui_pick_command(char *value, size_t vlen) {
    static const char *const vals[] = { "", "/bin/sh -i", "/bin/sh", "sleep 3600" };
    static const char *const rows[] = {
        "(none)  hold it open, then enter it",
        "/bin/sh -i   interactive shell",
        "/bin/sh      shell",
        "sleep 3600   stay up, nothing to do",
        "Type a custom command...",
    };
    static const char *const helps[] = {
        "the runtime keeps the container alive with a sleep loop",
        "a prompt inside; exit returns to this menu",
        "a shell that reads the terminal",
        "a quiet container you can exec into later",
        "opens the text prompt; esc cancels",
    };
    char status[64];
    ui_status(status, sizeof status);
    int sel = 0;
    for (int i = 0; i < 4; i++) if (!strcmp(value, vals[i])) sel = i;
    int r = ui_menu("Command", rows, helps, 5, &sel,
                    "up/down - move    enter - choose    esc - back", status);
    if (r < 0) return -1;
    if (r == 4) {
        char v[UI_LINE];
        if (ui_ask("command", value, v, sizeof v) < 0) return -1;
        snprintf(value, vlen, "%s", v);
        return 0;
    }
    snprintf(value, vlen, "%s", vals[r]);
    return 0;
}

static void ui_run_simple(const char *a1, const char *a2, const char *a3, const char *a4, const char *a5) {
    char *a[8];
    int n = 0;
    a[n++] = (char *)ui_self();
    if (a1) a[n++] = (char *)a1;
    if (a2) a[n++] = (char *)a2;
    if (a3) a[n++] = (char *)a3;
    if (a4) a[n++] = (char *)a4;
    if (a5) a[n++] = (char *)a5;
    a[n] = NULL;
    ui_run(a);
}

/* Run a shell snippet at the real terminal (for the doctor checks). */
static int ui_shell(const char *cmd) {
    ui_restore();
    printf("\n  $ %s\n\n", cmd);
    fflush(stdout);
    int rc = 1;
    pid_t p = fork();
    if (p == 0) {
        execl("/bin/sh", "/bin/sh", "-c", cmd, (char *)NULL);
        _exit(127);
    }
    if (p > 0) {
        int st = 0;
        waitpid(p, &st, 0);
        rc = WIFEXITED(st) ? WEXITSTATUS(st) : 1;
    }
    printf("\n  [exit %d]", rc);
    fflush(stdout);
    ui_pause();                                /* output stays on screen until Enter */
    if (ui_begin() != 0) return rc;
    return rc;
}

/* Scrollable text page (Help, update result). */
static void ui_text_page(const char *title, const char *const *lines, int n) {
    int top = 0;
    char status[64];
    ui_status(status, sizeof status);
    for (;;) {
        ui_header(status);
        printf("\n %s\n\n", title);
        int room = ui_rows - 8;
        if (room < 1) room = 1;
        int last = top + room < n ? top + room : n;
        for (int i = top; i < last; i++) printf("  %s\n", ui_cut(lines[i], (size_t)ui_cols - 4));
        char pos[96];
        if (n > room) snprintf(pos, sizeof pos, "lines %d-%d of %d", top + 1, last, n);
        else snprintf(pos, sizeof pos, "all %d lines", n);
        ui_body_end(room + 5, pos, "up/down - line   space/enter - page   b - up   esc - back");
        int k = ui_key();
        if (k == 'q' || k == 0) return;
        if (k == 'D' && top + room < n) top++;
        else if (k == 'U' && top > 0) top--;
        else if ((k == '\r' || k == 'B') && n > room) {
            /* space/enter: page down, b: page up. A page that already fits
             * must not jump to the last line. */
            top += (k == '\r') ? room : -room;
            if (top > n - room) top = n - room;
            if (top < 0) top = 0;
        }
    }
}

/* --------------------------------------------------------------- screens */

static void ui_act_create(struct ui_cfg *c);
static void ui_act_run_saved(struct ui_cfg *c);

static int ui_container_alive(const char *id);
static void ui_enter_container(const char *id, const char *note);
static void ui_start_and_enter(const char *id);
static void ui_act_images(struct ui_cfg *c);
static void ui_act_doctor(struct ui_cfg *c);

/* One container: show its saved config, then the actions that make sense. */
static void ui_container_details(const char *id, struct ui_cfg *c);

static void ui_act_containers(struct ui_cfg *c) {
    int sel = ui_sel[ui_depth];
    for (;;) {
        char names[UI_ITEMS][64], states[UI_ITEMS][16], cmds[UI_ITEMS][96];
        int n = ui_list_containers(names, states, cmds, UI_ITEMS);
        char status[64];
        ui_status(status, sizeof status);

        if (n == 0) {
            /* Nothing to list, so the only useful next step is Create. If the
             * user backs out of the form, go to the main menu - re-opening the
             * form would trap them. */
            ui_act_create(c);
            if (ui_count_containers(NULL) == 0) return;
            continue;
        }

        static char row[UI_ITEMS][UI_LINE];
        const char *rows[UI_ITEMS];
        const char *helps[UI_ITEMS];
        const char *inside = getenv("MC_CONTAINER");
        for (int i = 0; i < n; i++) {
            /* '*' marks the container whose shell you came from, if any. */
            snprintf(row[i], UI_LINE, "%c %-18s %-8s %s",
                     (inside && !strcmp(inside, names[i])) ? '*' : ' ',
                     names[i], states[i], cmds[i]);
            rows[i] = row[i];
            helps[i] = !strcmp(states[i], "RUNNING")
                ? "enter - details    s - shell now (exit keeps it running)"
                : "enter - details    s - start it, then open a shell";
        }
        static const char *const ckeys =
            "up/down - move    enter - details    s - shell    esc - back";
        int r = ui_menu_ex("Containers", rows, helps, n, &sel, ckeys, status, 1);
        ui_sel[ui_depth] = sel;
        if (r == -2) {                              /* `s`: skip the details screen */
            if (!strcmp(states[sel], "RUNNING")) ui_enter_container(names[sel], NULL);
            else ui_start_and_enter(names[sel]);
            continue;
        }
        if (r < 0) return;
        ui_container_details(names[r], c);
    }
}

/* Build "<label> <value>" read-only rows from the container's saved config. */
static void ui_container_details(const char *id, struct ui_cfg *c) {
    char dir[PATH_MAX];
    snprintf(dir, sizeof dir, "%s/%s", ui_state_base(), id);
    char cfgp[PATH_MAX];
    snprintf(cfgp, sizeof cfgp, "%s/config", dir);
    char v_image[PATH_MAX + 16] = "", v_net[16] = "", v_ram[32] = "", v_cpu[32] = "", v_pids[32] = "",
         v_restart[16] = "", v_host[64] = "", v_ip[32] = "", v_pid[32] = "", v_state[16] = "",
         v_root[PATH_MAX] = "";
    FILE *f = fopen(cfgp, "r");
    if (f) {
        char line[UI_LINE * 2];
        while (fgets(line, sizeof line, f)) {
            char *eq = strchr(line, '=');
            if (!eq) continue;
            *eq = 0;
            char *v = eq + 1;
            size_t l = strlen(v);
            while (l && (v[l - 1] == '\n' || v[l - 1] == '\r')) v[--l] = 0;
            if (!strcmp(line, "image")) snprintf(v_image, sizeof v_image, "%s", v);
            else if (!strcmp(line, "net")) snprintf(v_net, sizeof v_net, "%s", v);
            else if (!strcmp(line, "ram")) {
                long long n = strtoll(v, NULL, 10);
                snprintf(v_ram, sizeof v_ram, "%lld", n > 0 ? n : -1);
            }
            else if (!strcmp(line, "cpu")) {
                long n = strtol(v, NULL, 10);
                snprintf(v_cpu, sizeof v_cpu, "%ld", n > 0 ? n : -1);
            }
            else if (!strcmp(line, "pids")) snprintf(v_pids, sizeof v_pids, "%s", v[0] ? v : "unlimited");
            else if (!strcmp(line, "restart")) snprintf(v_restart, sizeof v_restart, "%s", v);
            else if (!strcmp(line, "hostname")) snprintf(v_host, sizeof v_host, "%s", v);
            else if (!strcmp(line, "rootfs")) snprintf(v_root, sizeof v_root, "%s", v);
        }
        fclose(f);
    }
    char tmpf[PATH_MAX], buf[64];
    if (fmt_path(tmpf, sizeof tmpf, "%s/pid", dir) == 0 && read_small(tmpf, buf, sizeof buf) >= 0) {
        long pid = strtol(buf, NULL, 10);
        snprintf(v_pid, sizeof v_pid, "%ld", pid);
        snprintf(v_state, sizeof v_state, "%s", (pid > 0 && kill((pid_t)pid, 0) == 0) ? "RUNNING" : "STOPPED");
    }
    if (fmt_path(tmpf, sizeof tmpf, "%s/ip", dir) == 0) read_small(tmpf, v_ip, sizeof v_ip);

    if (!v_image[0] && v_root[0])
        snprintf(v_image, sizeof v_image, "rootfs %s", v_root);
    char ram_h[64];
    {
        long long v = strtoll(v_ram, NULL, 10);
        if (v <= 0) snprintf(ram_h, sizeof ram_h, "unlimited");
        else if (v >= 1073741824LL)                         /* GiB with one decimal */
            snprintf(ram_h, sizeof ram_h, "%lld.%lld GiB", v / 1073741824LL,
                     (v % 1073741824LL) / 107374182LL);
        else if (v >= 1048576LL) snprintf(ram_h, sizeof ram_h, "%lld MiB", v / 1048576LL);
        else snprintf(ram_h, sizeof ram_h, "%lld KiB", v / 1024LL);
    }
    struct uifield fields[] = {
        { "name", (char *)id, 0, 4, NULL, 0, 0, 0, 0 },
        { "state", v_state, 0, 4, NULL, 0, 0, 0, 0 },
        { "pid", v_pid, 0, 4, NULL, 0, 0, 0, 0 },
        { "image", v_image, 0, 4, NULL, 0, 0, 0, 0 },
        { "network", v_net, 0, 4, NULL, 0, 0, 0, 0 },
        { "ip", v_ip, 0, 4, NULL, 0, 0, 0, 0 },
        { "ram", ram_h, 0, 4, NULL, 0, 0, 0, 0 },
        { "cpu %", strcmp(v_cpu, "-1") ? v_cpu : (char *)"unlimited", 0, 4, NULL, 0, 0, 0, 0 },
        { "pids", v_pids, 0, 4, NULL, 0, 0, 0, 0 },
        { "restart", v_restart, 0, 4, NULL, 0, 0, 0, 0 },
        { "hostname", v_host, 0, 4, NULL, 0, 0, 0, 0 },
    };
    char status[64];
    ui_status(status, sizeof status);
    if (ui_form_keys(id, fields, 11, "Actions",
                     "read-only view of the saved config; Actions opens the operations", status,
                     "up/down - move    enter - Actions    esc - back", 0) < 0)
        return;

    /* Actions that make sense for the current state. Entering the shell is the
     * main verb, so it is always the first row (Start & enter when stopped). */
    enum { OP_SH, OP_LOGS, OP_STATS, OP_INSPECT, OP_START, OP_STOP, OP_RESTART, OP_CP, OP_RM };
    static const char *const all_label[] = {
        "Enter it (interactive shell)", "Logs (tail 50)", "Stats", "Inspect (raw)",
        "Start", "Stop", "Restart", "Copy a file out", "Remove",
    };
    static const char *const all_help[] = {
        "type exit or Ctrl-D to come back - it keeps running",
        "logs --tail=50 <id>", "memory/CPU/PID now", "the full saved config, as the CLI prints it",
        "start from the saved config", "SIGTERM, then SIGKILL after the timeout",
        "stop then start", "cp <id>:<path> <local path>", "rm -f <id>",
    };
    int running = !strcmp(v_state, "RUNNING");
    int ops[9], nops = 0;
    const char *labels[9], *helps[9];
    int map[] = { OP_SH, OP_LOGS, OP_STATS, OP_INSPECT, OP_START, OP_STOP, OP_RESTART, OP_CP, OP_RM };
    for (int i = 0; i < 9; i++) {
        int op = map[i];
        if (op == OP_STATS && !running) continue;
        if ((op == OP_STOP || op == OP_RESTART || op == OP_CP) && !running) continue;
        if (op == OP_START && running) continue;
        ops[nops] = op;
        labels[nops] = all_label[i];
        helps[nops] = all_help[i];
        if (op == OP_SH && !running) {
            labels[nops] = "Start & enter shell";
            helps[nops] = "start <id>, then open /bin/sh inside it";
        }
        nops++;
    }
    int asel = 0;
    char atitle[128];
    snprintf(atitle, sizeof atitle, "Actions  -  %s  (%s)", id, v_state);
    int ra = ui_menu(atitle, labels, helps, nops, &asel, UI_KEYS, status);
    if (ra < 0) return;
    char inside[UI_LINE] = "/etc/os-release", out[UI_LINE] = "/tmp/container-file";
    char *a[10];
    int m = 0;
    a[m++] = (char *)ui_self();
    switch (ops[ra]) {
    case OP_LOGS: a[m++] = (char *)"logs"; a[m++] = (char *)"--tail=50"; a[m++] = (char *)id; break;
    case OP_STATS: a[m++] = (char *)"stats"; a[m++] = (char *)id; break;
    case OP_INSPECT: a[m++] = (char *)"inspect"; a[m++] = (char *)id; break;
    case OP_START: a[m++] = (char *)"start"; a[m++] = (char *)"--no-enter"; a[m++] = (char *)id; break;
    case OP_STOP: a[m++] = (char *)"stop"; a[m++] = (char *)id; break;
    case OP_RESTART: a[m++] = (char *)"restart"; a[m++] = (char *)id; break;
    case OP_SH:
        if (!running) {
            char *sargv[] = { (char *)ui_self(), (char *)"start", (char *)"--no-enter", (char *)id, NULL };
            if (ui_run_p(sargv, 0) != 0) return;    /* the error is on screen */
        }
        ui_enter_container(id, NULL);
        return;
    case OP_RM: {
        char ans[8] = "n";
        if (ui_ask("remove it? type y to confirm", "n", ans, sizeof ans) < 0) return;
        if (strcmp(ans, "y") != 0 && strcmp(ans, "Y") != 0) return;
        a[m++] = (char *)"rm"; a[m++] = (char *)"-f"; a[m++] = (char *)id;
        break;
    }
    case OP_CP: {
        if (ui_ask("path inside the container", inside, inside, sizeof inside) < 0) return;
        if (ui_ask("path on this machine", out, out, sizeof out) < 0) return;
        a[m++] = (char *)"cp";
        static char spec[2 * UI_LINE];
        snprintf(spec, sizeof spec, "%s:%s", id, inside);
        a[m++] = spec;
        a[m++] = out;
        break;
    }
    }
    a[m] = NULL;
    /* No "$ command" and no "[exit N]" here: the menu runs this for the user.
     * Actions whose output *is* the result open a page; start/stop/restart/rm
     * just change the state column, and a failure shows its own reason. */
    static char body[8192];
    body[0] = 0;
    int rc = ui_run_quiet(a, body, sizeof body);
    if (ops[ra] == OP_LOGS || ops[ra] == OP_STATS || ops[ra] == OP_INSPECT || ops[ra] == OP_CP) {
        ui_show_text(id, body);
        return;
    }
    if (rc != 0) ui_show_text("That did not work", body);
    (void)c;
}


/* Split a command line the way a shell would, so `sh -c 'echo hi'` works from the
 * Create form (strtok used to hand the quotes to the program). Returns the count. */
static int ui_split_words(char *s, char **out, int max) {
    int n = 0;
    char *p = s;
    while (*p && n < max - 1) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        char quote = 0;
        char *w = p;
        char *o = p;
        while (*p) {
            if (quote) {
                if (*p == quote) { quote = 0; p++; continue; }
                if (*p == '\\' && quote == '"' && p[1]) { p++; *o++ = *p++; continue; }
                *o++ = *p++;
                continue;
            }
            if (*p == '\'' || *p == '"') { quote = *p++; continue; }
            if (*p == '\\' && p[1]) { p++; *o++ = *p++; continue; }
            if (*p == ' ' || *p == '\t') break;
            *o++ = *p++;
        }
        if (o == w) { p++; continue; }        /* empty token (e.g. '') */
        int had_sep = (*p != 0);
        *o = 0;                               /* o may be p itself: remember first */
        out[n++] = w;
        if (had_sep) p++;
    }
    out[n] = NULL;
    return n;
}

/* A name the CLI can take as one argument: no spaces, no shell characters. */
static int ui_name_ok(const char *s) {
    if (!s || !*s) return 0;
    for (const char *p = s; *p; p++) {
        int c = (unsigned char)*p;
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
        if (!ok) return 0;
        if (p == s && (c == '-' || c == '.')) return 0;
    }
    return 1;
}

/* Shared by Create, Settings and Quick Run: only values the runtime can use.
 * Returns 1 when fine; otherwise msg says why and *sel is the row to focus
 * (image 0, name 1, network 4, ports 5, volume 6 in both forms). */
static int ui_cfg_check(const struct ui_cfg *c, char *msg, size_t mn, int *sel) {
    char arch[16];
    if (!ui_image_arch(c->image, arch, sizeof arch)) {
        snprintf(msg, mn, "image '%s' is not in the store - pull it from Images first", c->image);
        *sel = 0;
        return 0;
    }
    if (arch[0] && strcmp(arch, MC_ARCH)) {
        snprintf(msg, mn, "image '%s' is for %s; this machine is %s", c->image, arch, MC_ARCH);
        *sel = 0;
        return 0;
    }
    if (!ui_name_ok(c->name)) {
        snprintf(msg, mn, "name '%s' is not usable - use letters, digits, '.', '_' or '-' (no spaces)",
                 c->name);
        *sel = 1;
        return 0;
    }
    if (c->ports[0] && strcmp(c->net, "bridge")) {
        snprintf(msg, mn, "ports need network=bridge (got %s) - pick a port again", c->net);
        *sel = 5;
        return 0;
    }
    if (!ui_ports_ok(c->ports)) {
        snprintf(msg, mn, "ports '%s' is not HOST:CONTAINER with a container port 1024-65535", c->ports);
        *sel = 5;
        return 0;
    }
    if (!ui_volume_ok(c->volume)) {
        snprintf(msg, mn, "volume '%s' needs an existing host directory (HOST:CONTAINER)", c->volume);
        *sel = 6;
        return 0;
    }
    return 1;
}

/* Create a container: one form, then `run` with exactly those values. */
static void ui_act_create(struct ui_cfg *c) {
    struct ui_cfg f = *c;
    static const char *const rams[] = { "16M", "32M", "64M", "96M", "128M", "256M", "512M", "1G" };
    static const char *const nets[] = { "host", "bridge", "isolated" };
    char cpu[16], detach[8], cmd[UI_LINE] = "";
    snprintf(cpu, sizeof cpu, "%d", atoi(f.cpu) > 0 ? atoi(f.cpu) : 50);
    snprintf(detach, sizeof detach, "%d", f.detach);
    struct uifield fields[] = {
        { "image", f.image, sizeof f.image, 5, NULL, 0, 0, 0, 0 },
        { "name", f.name, sizeof f.name, 0, NULL, 0, 0, 0, 0 },
        { "ram", f.ram, sizeof f.ram, 1, rams, 8, 0, 0, 0 },
        { "cpu %", cpu, sizeof cpu, 2, NULL, 0, 1, 100, 5 },
        { "network", f.net, sizeof f.net, 1, nets, 3, 0, 0, 0 },
        { "ports", f.ports, sizeof f.ports, 6, NULL, 0, 0, 0, 0 },
        { "volume", f.volume, sizeof f.volume, 7, NULL, 0, 0, 0, 0 },
        { "command", cmd, sizeof cmd, 8, NULL, 0, 0, 0, 0 },
        { "detach", detach, sizeof detach, 3, NULL, 0, 0, 0, 0 },
    };
    char status[64];
    ui_status(status, sizeof status);
    int start_sel = 0;
    /* A stale or hand-edited Settings name must not block the form: clear it and
     * put the cursor on the name row so the next Enter types a fresh one. */
    if (!ui_name_ok(f.name)) {
        f.name[0] = 0;
        start_sel = 1;
    }
    for (;;) {
        if (ui_form("Create a container", fields, 9, "Create",
                    "", status, start_sel) < 0)
            return;
        char msg[UI_LINE];
        int sel = 0;
        if (ui_cfg_check(&f, msg, sizeof msg, &sel)) break;
        ui_restore();
        printf("\n  %s\n", msg);
        fflush(stdout);
        ui_pause();                    /* keep the message visible */
        if (ui_begin() != 0) return;
        if (sel == 1) f.name[0] = 0;   /* land on the name row, empty, ready to type */
        start_sel = sel;
    }
    char *a[32];
    int n = 0;
    /* No command given: there is nothing to run, so the container would exit the
     * instant it starts. Hold it open with a shell loop and enter it - "create a
     * container" means "create it and put me inside". */
    int hold = (cmd[0] == 0);
    if (hold) snprintf(cmd, sizeof cmd, "%s", "/bin/sh -c 'while :; do sleep 3600; done'");
    int det = atoi(detach) || hold;
    a[n++] = (char *)ui_self();
    a[n++] = (char *)"run";
    if (det) a[n++] = (char *)"-d";
    a[n++] = (char *)"--name";  a[n++] = f.name;
    a[n++] = (char *)"--image"; a[n++] = f.image;
    a[n++] = (char *)"--ram";   a[n++] = f.ram;
    a[n++] = (char *)"--cpu";   a[n++] = cpu;
    a[n++] = (char *)"--net";   a[n++] = f.net;
    if (f.ports[0]) { a[n++] = (char *)"--publish"; a[n++] = f.ports; }
    if (f.volume[0]) { a[n++] = (char *)"-v"; a[n++] = f.volume; }
    if (cmd[0]) {
        /* the CLI wants argv, not a shell line: split with quote handling */
        static char cbuf[UI_LINE];
        snprintf(cbuf, sizeof cbuf, "%s", cmd);
        static char *words[16];
        int nw = ui_split_words(cbuf, words, 16);
        for (int i = 0; i < nw && n < 30; i++) a[n++] = words[i];
    }
    a[n] = NULL;
    snprintf(f.cpu, sizeof f.cpu, "%s", cpu);
    f.detach = atoi(detach) != 0;
    *c = f;
    ui_cfg_save(c);

    char out[1024] = "";
    int rc = ui_run_quiet(a, out, sizeof out);
    if (!det) {
        /* Foreground run (detach=no): its output is the result. */
        ui_show_text(f.name, out);
        return;
    }
    if (rc != 0) {
        /* `run` refused (no image, wrong arch, no root...): show its reason as a
         * page, not as a raw terminal dump. */
        ui_show_text("The container did not start", out);
        return;
    }
    /* run suffixes a duplicate name (app -> app-1), so enter what it printed. */
    char actual[64] = "";
    ui_last_line(out, actual, sizeof actual);
    if (!actual[0]) snprintf(actual, sizeof actual, "%s", f.name);
    /* Say it out loud when the name had to change; otherwise the user wonders
     * why they are in app-1 when they asked for app. */
    char note[200] = "";
    if (strcmp(actual, f.name) != 0)
        snprintf(note, sizeof note, "'%s' was already taken, so the runtime named it '%s'",
                 f.name, actual);
    /* Give a just-started container a moment to appear, then go inside: with no
     * command we hold it open, so this is "create and land inside". If it exits
     * anyway, say so with the last log lines instead of a namespace error. */
    if (det) {
        for (int i = 0; i < 12 && !ui_container_alive(actual); i++) usleep(150 * 1000);
    }
    if (det && !ui_container_alive(actual)) {
        char logs[2048] = "";
        char *lg[] = { (char *)ui_self(), (char *)"logs", (char *)"--tail=5", actual, NULL };
        ui_run_quiet(lg, logs, sizeof logs);
        char page[UI_LINE * 3];
        snprintf(page, sizeof page,
                 "%s exited right after it started - there is nothing to enter.\n\n"
                 "Leave the command empty to get a shell, or give a long-running one.\n\n%s",
                 actual, logs);
        ui_show_text("The container did not stay up", page);
        return;
    }
    /* Created and running: offer to go inside, the way `conda create -n x` then
     * `conda activate x` would. Leaving the shell keeps it running. */
    if (det && ui_container_alive(actual)) {
        char status2[64];
        ui_status(status2, sizeof status2);
        char title[160];
        snprintf(title, sizeof title, "%s is running", actual);
        static const char *const opts[] = {
            "Enter it now (interactive shell)",
            "Leave it running and go back to the menu",
        };
        const char *opts_help[2] = {
            note[0] ? note : "the prompt becomes (<id>) <host>:/ #; exit keeps it running",
            "the container stays up; open it later from Containers",
        };
        int sel = 0;
        if (hold || ui_menu(title, opts, opts_help, 2, &sel, UI_KEYS, status2) == 0)
            ui_enter_container(actual, note[0] ? note : NULL);   /* create -> enter, one step */
    }
}

/* Quick Run is Create without the form: show the saved values first, so the
 * entry has an obvious purpose and nothing starts by accident. Enter on any row
 * is "Run it" (the rows are read-only), Esc cancels. */
static int ui_quick_confirm(const struct ui_cfg *c) {
    char status[64];
    ui_status(status, sizeof status);
    struct uifield fields[] = {
        { "image", (char *)c->image, 0, 4, NULL, 0, 0, 0, 0 },
        { "name", (char *)c->name, 0, 4, NULL, 0, 0, 0, 0 },
        { "ram", (char *)c->ram, 0, 4, NULL, 0, 0, 0, 0 },
        { "cpu %", (char *)c->cpu, 0, 4, NULL, 0, 0, 0, 0 },
        { "network", (char *)c->net, 0, 4, NULL, 0, 0, 0, 0 },
        { "ports", (char *)c->ports, 0, 4, NULL, 0, 0, 0, 0 },
        { "volume", (char *)c->volume, 0, 4, NULL, 0, 0, 0, 0 },
        { "command", (char *)"(the image's default)", 0, 4, NULL, 0, 0, 0, 0 },
    };
    return ui_form_keys("Quick Run  -  a new container from the saved Settings",
                        fields, 8, "Run it",
                        "nothing starts until you choose Run it; change the values in Settings",
                        status, "enter - Run it    esc - cancel", 0);
}

/* Run the saved settings, showing exactly what will be used first. */
static void ui_act_run_saved(struct ui_cfg *c) {
    char msg[UI_LINE];
    int sel = 0;
    if (!ui_cfg_check(c, msg, sizeof msg, &sel)) {
        ui_restore();
        printf("\n  Settings: %s\n", msg);
        fflush(stdout);
        ui_pause();                    /* keep the reason visible */
        (void)ui_begin();
        return;
    }
    if (ui_quick_confirm(c) < 0) return;
    /* The saved Settings carry no command, so a bare run would exit at once (the
     * image's default shell reads EOF). Hold it open and land inside, exactly like
     * Create with an empty command. */
    char *a[24];
    int n = 0;
    a[n++] = (char *)ui_self();
    a[n++] = (char *)"run";
    a[n++] = (char *)"-d";
    a[n++] = (char *)"--name";  a[n++] = c->name;
    a[n++] = (char *)"--image"; a[n++] = c->image;
    a[n++] = (char *)"--ram";   a[n++] = c->ram;
    a[n++] = (char *)"--cpu";   a[n++] = c->cpu;
    a[n++] = (char *)"--net";   a[n++] = c->net;
    if (c->ports[0]) { a[n++] = (char *)"--publish"; a[n++] = c->ports; }
    if (c->volume[0]) { a[n++] = (char *)"-v"; a[n++] = c->volume; }
    a[n++] = (char *)"/bin/sh";
    a[n++] = (char *)"-c";
    a[n++] = (char *)"while :; do sleep 3600; done";
    a[n] = NULL;

    char out[1024] = "";
    int rc = ui_run_quiet(a, out, sizeof out);
    if (rc != 0) { ui_show_text("The container did not start", out); return; }
    char actual[64] = "";
    ui_last_line(out, actual, sizeof actual);
    if (!actual[0]) snprintf(actual, sizeof actual, "%s", c->name);
    char note[200] = "";
    if (strcmp(actual, c->name) != 0)
        snprintf(note, sizeof note, "'%s' was already taken, so the runtime named it '%s'",
                 c->name, actual);
    for (int i = 0; i < 12 && !ui_container_alive(actual); i++) usleep(150 * 1000);
    if (!ui_container_alive(actual)) {
        ui_show_text("The container did not stay up",
                     "It exited right after it started, so there is nothing to enter.");
        return;
    }
    ui_enter_container(actual, note[0] ? note : NULL);
}

static void ui_act_settings(struct ui_cfg *c) {
    char detach[8];
    snprintf(detach, sizeof detach, "%d", c->detach);
    static const char *const rams[] = { "16M", "32M", "64M", "96M", "128M", "256M", "512M", "1G" };
    static const char *const nets[] = { "host", "bridge", "isolated" };
    struct uifield fields[] = {
        { "image", c->image, sizeof c->image, 5, NULL, 0, 0, 0, 0 },
        { "name", c->name, sizeof c->name, 0, NULL, 0, 0, 0, 0 },
        { "ram", c->ram, sizeof c->ram, 1, rams, 8, 0, 0, 0 },
        { "cpu %", c->cpu, sizeof c->cpu, 2, NULL, 0, 1, 100, 5 },
        { "network", c->net, sizeof c->net, 1, nets, 3, 0, 0, 0 },
        { "ports", c->ports, sizeof c->ports, 6, NULL, 0, 0, 0, 0 },
        { "volume", c->volume, sizeof c->volume, 7, NULL, 0, 0, 0, 0 },
        { "detach", detach, sizeof detach, 3, NULL, 0, 0, 0, 0 },
    };
    char status[64];
    ui_status(status, sizeof status);
    char hint[PATH_MAX + 96];
    snprintf(hint, sizeof hint, "saved to %s; used by Run and as the Create prefill",
             ui_conf_path());
    int start_sel = 0;
    for (;;) {
        if (ui_form("Settings  (defaults for Run / Create)", fields, 8, "Save",
                    hint, status, start_sel) < 0)
            return;
        char msg[UI_LINE];
        int sel = 0;
        if (ui_cfg_check(c, msg, sizeof msg, &sel)) break;
        ui_restore();
        printf("\n  %s\n", msg);
        fflush(stdout);
        ui_pause();                    /* keep the message visible */
        if (ui_begin() != 0) return;
        if (sel == 1) c->name[0] = 0;
        start_sel = sel;
    }
    c->detach = atoi(detach) != 0;
    if (ui_cfg_save(c) != 0) fprintf(stderr, "  cannot write %s: %s\n", ui_conf_path(), strerror(errno));
}


/* --- enter a container (the `conda activate` half of the flow) ---
 *
 * Entering runs `minicontainer shell <id>` as a child and waits for it: the terminal
 * belongs to the container until you type exit, Ctrl-D or `minicontainer`, then the
 * menu comes back on the same screen and the container is still running. */
static int ui_container_alive(const char *id) {
    char f[PATH_MAX], buf[64];
    snprintf(f, sizeof f, "%s/%s/pid", ui_state_base(), id);
    if (read_small(f, buf, sizeof buf) < 0) return 0;
    return pid_running((pid_t)atoi(buf));
}

/* Start a stopped container and, if it came up, enter it. */
static void ui_start_and_enter(const char *id) {
    char *a[] = { (char *)ui_self(), (char *)"start", (char *)"--no-enter", (char *)id, NULL };
    if (ui_run_p(a, 0) != 0) return;        /* ui_run_p already paused on the error */
    ui_enter_container(id, NULL);
}

static void ui_enter_container(const char *id, const char *note) {
    char *a[] = { (char *)ui_self(), (char *)"shell", (char *)id, NULL };
    ui_restore();
    if (note && *note) printf("\n  Note: %s\n", note);
    fflush(stdout);
    pid_t p = fork();
    if (p == 0) {
        execv(a[0], a);
        fprintf(stderr, "  cannot start the shell for %s: %s\n", id, strerror(errno));
        _exit(127);
    }
    if (p < 0) {
        printf("\n  cannot start the shell for %s: %s\n", id, strerror(errno));
        fflush(stdout);
    }
    /* While the shell owns the terminal, Ctrl-C belongs to it, not to us. */
    struct sigaction ign, old_int, old_quit;
    memset(&ign, 0, sizeof ign);
    ign.sa_handler = SIG_IGN;
    sigaction(SIGINT, &ign, &old_int);
    sigaction(SIGQUIT, &ign, &old_quit);
    int rc = (p < 0) ? 127 : 1;
    if (p > 0) {
        int st = 0;
        while (waitpid(p, &st, 0) < 0 && errno == EINTR) {}
        rc = WIFEXITED(st) ? WEXITSTATUS(st) : 1;
    }
    sigaction(SIGQUIT, &old_quit, NULL);
    ui_take_terminal();
    /* `exit`, Ctrl-D, or `minicontainer` inside the container lands here: back
     * in the menu, not at the host prompt. ui_begin() re-installs SIGINT. */
    if (rc == 127 || rc == EXIT_SETUP_ERROR || rc == EXIT_CHILD_ERROR)
        ui_pause();                             /* read the failure before the menu redraws */
    if (ui_begin() != 0) { sigaction(SIGINT, &old_int, NULL); return; }
}

/* ---- catalog: a JSON list of ready images, fetched once and cached ---- */
struct ui_app { char name[48], image[72], arch[24], size[16], desc[200]; };

static const char *ui_catalog_path(void) {
    const char *p = getenv("MC_CATALOG_FILE");
    if (p && *p) return p;
    if (access("/var/lib/minicontainer", W_OK) == 0)
        return "/var/lib/minicontainer/catalog.json";
    static char alt[PATH_MAX];
    const char *home = getenv("HOME");
    snprintf(alt, sizeof alt, "%s/.cache/minicontainer/catalog.json", home && *home ? home : "/tmp");
    return alt;
}

static const char *ui_catalog_url(void) {
    const char *p = getenv("MC_CATALOG_URL");
    return (p && *p) ? p
        : "https://raw.githubusercontent.com/NAMKHANH145/TV-Box-Container/main/catalog/apps.json";
}

/* Returns the number of apps, or -1 with a message in msg. refresh=1 always asks the network. */
static int ui_catalog_load(struct ui_app *apps, int max, int refresh, char *msg, size_t msgn) {
    const char *path = ui_catalog_path();
    struct stat st;
    int have = stat(path, &st) == 0 && st.st_size > 0;
    const char *src = "cache";
    if (refresh || !have) {
        char mp[PATH_MAX];
        snprintf(mp, sizeof mp, "%s", path);
        char *slash = strrchr(mp, '/');
        if (slash) { *slash = 0; ui_mkdir_p(mp); }
        char tmp[PATH_MAX], err[256] = "";
        snprintf(tmp, sizeof tmp, "%s.tmp", path);
        char *c[] = { (char *)"/usr/bin/curl", (char *)"-fsSL", (char *)"--max-time", (char *)"12",
                      (char *)"-o", tmp, (char *)ui_catalog_url(), NULL };
        if (run_capture(c, err, sizeof err) == 0) {
            rename(tmp, path);
            have = 1;
            src = "download";
        } else {
            unlink(tmp);
            if (!have) {
                snprintf(msg, msgn, "could not reach the catalog (%s)", ui_catalog_url());
                return -1;
            }
            src = "offline copy";
        }
    }
    if (!have) { snprintf(msg, msgn, "no catalog at %s", path); return -1; }

    char *js = NULL;
    struct jsmntok *tok = NULL;
    int nt = 0;
    if (json_parse_file(path, &js, &tok, &nt) < 0) {
        snprintf(msg, msgn, "catalog file is not valid JSON: %s", path);
        return -1;
    }
    int arr = json_obj_get(js, tok, 0, "apps");
    int n = (arr >= 0 && tok[arr].type == JSMN_ARRAY) ? tok[arr].size : 0;
    if (n > max) n = max;
    for (int i = 0; i < n; i++) {
        int o = json_arr_nth(tok, arr, i);
        if (o < 0) continue;
        struct ui_app *a = &apps[i];
        memset(a, 0, sizeof *a);
        int t;
        if ((t = json_obj_get(js, tok, o, "name")) >= 0) json_tok_copy(js, &tok[t], a->name, sizeof a->name);
        if ((t = json_obj_get(js, tok, o, "image")) >= 0) json_tok_copy(js, &tok[t], a->image, sizeof a->image);
        if ((t = json_obj_get(js, tok, o, "arch")) >= 0) json_tok_copy(js, &tok[t], a->arch, sizeof a->arch);
        if ((t = json_obj_get(js, tok, o, "size")) >= 0) json_tok_copy(js, &tok[t], a->size, sizeof a->size);
        if ((t = json_obj_get(js, tok, o, "desc")) >= 0) json_tok_copy(js, &tok[t], a->desc, sizeof a->desc);
        if (!a->image[0]) { a->name[0] = 0; apps[i].arch[0] = 0; }
    }
    json_free(js, tok);
    /* compact out entries without an image */
    int k = 0;
    for (int i = 0; i < n; i++) if (apps[i].image[0]) apps[k++] = apps[i];
    snprintf(msg, msgn, "%d apps (%s) - %s", k, src, path);
    return k;
}

/* Does the store already hold this ref? (alpine:3.19 -> alpine-3.19) */
static int ui_image_installed(const char *ref) {
    char want[80];
    size_t o = 0;
    for (const char *p = ref; *p && o + 1 < sizeof want; p++)
        want[o++] = (*p == ':' || *p == '/' || *p == '@') ? '-' : *p;
    want[o] = 0;
    char names[UI_ITEMS][64], archs[UI_ITEMS][16];
    int n = ui_list_images(names, archs, UI_ITEMS);
    for (int i = 0; i < n; i++) if (!strcmp(names[i], want)) return 1;
    return 0;
}

static void ui_act_catalog(struct ui_cfg *c) {
    static struct ui_app apps[UI_ITEMS];
    static char row[UI_ITEMS][UI_LINE];
    const char *rows[UI_ITEMS];
    char msg[256] = "";
    int sel = 0;
    for (;;) {
        int n = ui_catalog_load(apps, UI_ITEMS, 0, msg, sizeof msg);
        char status[64];
        ui_status(status, sizeof status);
        if (n <= 0) {
            char hint[300];
            snprintf(hint, sizeof hint, "%s", msg);
            ui_text_page("Catalog", (const char *const[]){
                             "",
                             "  The catalog is a JSON list of ready images: name, image ref,",
                             "  size and one line about what it is for. It is downloaded once and",
                             "  kept on disk, so this screen also works offline afterwards.",
                             "",
                             hint,
                             "",
                             "  Point it somewhere else with environment variables:",
                             "    MC_CATALOG_URL=https://.../apps.json     (fetch from here)",
                             "    MC_CATALOG_FILE=/path/apps.json          (use this file as is)",
                             "",
                             "  In the repo: catalog/apps.json",
                             "",
                             "  Pulling still works the old way: Images -> Pull an image from a registry.",
                         }, 17);
            return;
        }
        for (int i = 0; i < n; i++) {
            snprintf(row[i], UI_LINE, "%-22s %-26s %s%s", apps[i].name, apps[i].image, apps[i].size,
                     ui_image_installed(apps[i].image) ? "  (installed)" : "");
            rows[i] = row[i];
        }
        int r = ui_menu("Catalog  -  ready images", rows, NULL, n, &sel, UI_KEYS, status);
        if (r < 0) return;

        char about[3][UI_LINE], size_l[32], arch_l[32];
        {   /* wrap the one-line description over up to three rows */
            const char *p2 = apps[r].desc;
            for (int li = 0; li < 3; li++) {
                about[li][0] = 0;
                if (!*p2) continue;
                size_t take = strlen(p2);
                if (take > 62) {
                    take = 62;
                    while (take > 0 && p2[take] != ' ') take--;
                    if (take == 0) take = 62;
                }
                memcpy(about[li], p2, take);
                about[li][take] = 0;
                p2 += take;
                while (*p2 == ' ') p2++;
            }
        }
        snprintf(size_l, sizeof size_l, "%s", apps[r].size[0] ? apps[r].size : "unknown");
        snprintf(arch_l, sizeof arch_l, "%s", apps[r].arch[0] ? apps[r].arch : "all");
        struct uifield f[] = {
            { "name", apps[r].name, 0, 4, NULL, 0, 0, 0, 0 },
            { "image", apps[r].image, 0, 4, NULL, 0, 0, 0, 0 },
            { "arch", arch_l, 0, 4, NULL, 0, 0, 0, 0 },
            { "size", size_l, 0, 4, NULL, 0, 0, 0, 0 },
            { "state", (char *)(ui_image_installed(apps[r].image) ? "already in the store"
                                                                  : "not pulled yet"), 0, 4, NULL, 0, 0, 0, 0 },
            { "about", about[0], 0, 4, NULL, 0, 0, 0, 0 },
            { "", about[1], 0, 4, NULL, 0, 0, 0, 0 },
            { "", about[2], 0, 4, NULL, 0, 0, 0, 0 },
        };
        int nf = 6 + (about[1][0] ? 1 : 0) + (about[2][0] ? 1 : 0);
        if (ui_form_keys(apps[r].name, f, nf, "Pull", "enter = pull this image", status,
                         "up/down - move    enter - Pull    esc - back", 0) < 0)
            continue;

        char *a[6];
        int m = 0;
        a[m++] = (char *)ui_self();
        a[m++] = (char *)"pull";
        a[m++] = apps[r].image;
        a[m] = NULL;
        ui_run(a);
        if (!ui_image_installed(apps[r].image)) continue;

        static const char *const next[] = {
            "Configure a container with it now", "Back to the catalog",
        };
        int nsel = 0;
        if (ui_menu("Pulled", next, NULL, 2, &nsel, UI_KEYS, status) == 0) {
            snprintf(c->image, sizeof c->image, "%s", apps[r].image);
            ui_cfg_save(c);
            ui_act_create(c);
        }
    }
}

/* Images: the store, plus the two things you do to fill it (catalog, pull, build). */
static void ui_act_images_store(struct ui_cfg *c) {
    static const char *const label[] = {
        "Use as the default image", "Save it to a file", "Remove it",
    };
    static const char *const help[] = {
        "writes image= into the menu defaults used by Run and Create",
        "save <name> -o <file.tar>",
        "rmi <name>: deletes it from the store",
    };
    int sel = ui_sel[ui_depth];
    for (;;) {
        char names[UI_ITEMS][64], archs[UI_ITEMS][16];
        int n = ui_list_images(names, archs, UI_ITEMS);
        static char row[UI_ITEMS][UI_LINE];
        const char *rows[UI_ITEMS];
        for (int i = 0; i < n; i++) {
            snprintf(row[i], UI_LINE, "%-28s %s", names[i], archs[i][0] ? archs[i] : "-");
            rows[i] = row[i];
        }
        char status[64];
        ui_status(status, sizeof status);
        if (n == 0) {
            ui_text_page("Images in the store", (const char *const[]){
                             "",
                             "  The store is empty, so there is nothing to pick.",
                             "",
                             "  Fill it from one of these:",
                             "    Images -> Browse the catalog       ready images with a description",
                             "    Images -> Pull an image            a ref you already know",
                             "    Images -> Build from a Dockerfile  your own app",
                             "",
                             "  Everything you pull lands in /var/lib/minicontainer,",
                             "  one flat image per name (alpine:3.19 -> alpine-3.19).",
                         }, 11);
            return;
        }
        int r = ui_menu("Images in the store", rows, NULL, n, &sel, UI_KEYS, status);
        ui_sel[ui_depth] = sel;
        if (r < 0) return;
        int asel = 0;
        int ra = ui_menu(names[r], label, help, 3, &asel, UI_KEYS, status);
        if (ra < 0) continue;
        char v1[UI_LINE] = "";
        char *a[8];
        int m = 0;
        a[m++] = (char *)ui_self();
        switch (ra) {
        case 0: {
            snprintf(c->image, sizeof c->image, "%s", names[r]);
            ui_cfg_save(c);
            ui_restore();
            printf("\n  saved default image: %s  (%s)\n", names[r], ui_conf_path());
            fflush(stdout);
            ui_pause();                    /* keep the message visible */
            if (ui_begin() != 0) return;
            continue;
        }
        case 1:
            snprintf(v1, sizeof v1, "/tmp/%s.tar", names[r]);
            if (ui_ask("output file", v1, v1, sizeof v1) < 0) continue;
            a[m++] = (char *)"save"; a[m++] = names[r]; a[m++] = (char *)"-o"; a[m++] = v1;
            break;
        case 2: a[m++] = (char *)"rmi"; a[m++] = names[r]; break;
        }
        a[m] = NULL;
        ui_run(a);
    }
}

static void ui_act_images(struct ui_cfg *c) {
    int sel = ui_sel[ui_depth];
    for (;;) {
        int have = ui_count_images();
        char browse[96], store[96];
        snprintf(browse, sizeof browse, "Browse the catalog (ready images, no typing)");
        snprintf(store, sizeof store, "Images in the store (%d now: default, save, remove)", have);
        const char *label[4] = { browse, "Pull an image from a registry", store,
                                 "Build an image from a Dockerfile" };
        static const char *const help[4] = {
            "a JSON list of ready images with a one-line description, then Pull",
            "pull <ref>, e.g. docker.io/library/alpine:3.19",
            "pick one to make it the default, save it to a file, or delete it",
            "build -t name:tag <context dir with Dockerfile>",
        };
        char status[64];
        ui_status(status, sizeof status);
        int r = ui_menu("Images", label, help, 4, &sel, UI_KEYS, status);
        ui_sel[ui_depth] = sel;
        if (r < 0) return;
        char v1[UI_LINE] = "", v2[UI_LINE] = "";
        char *a[8];
        int m = 0;
        a[m++] = (char *)ui_self();
        switch (r) {
        case 0: ui_act_catalog(c); continue;
        case 1:
            if (ui_ask("image ref", "docker.io/library/alpine:3.19", v1, sizeof v1) < 0) continue;
            a[m++] = (char *)"pull"; a[m++] = v1;
            break;
        case 2: ui_act_images_store(c); continue;
        case 3:
            if (ui_ask("context directory", ".", v1, sizeof v1) < 0) continue;
            snprintf(v2, sizeof v2, "app:%ld", (long)time(NULL));
            if (ui_ask("image name", v2, v2, sizeof v2) < 0) continue;
            a[m++] = (char *)"build"; a[m++] = (char *)"-t"; a[m++] = v2; a[m++] = v1;
            break;
        }
        a[m] = NULL;
        ui_run(a);
    }
}

/* Doctor: named checks, each one a real command, plus "run all". */
static void ui_act_doctor(struct ui_cfg *c) {
    static const char *const label[] = {
        "Run all checks",
        "Environment (arch, kernel, cgroup v2, userns, xattr, root)",
        "Run a container end to end",
        "Resource limits are really applied",
        "Image store integrity",
        "Nothing left behind (cgroups, mounts, state)",
        "Published ports and NAT rules",
        "Doctor report for a support ticket",
    };
    static const char *const help[] = {
        "runs every check below in order, then the summary",
        "same as `minicontainer check`",
        "run --rm with the default image and print the result",
        "creates a container with --ram/--cpu/--pids and reads its cgroup files",
        "lists the store and checks each image has a rootfs",
        "counts leftover cgroups, mounts and /run state dirs",
        "shows the DNAT/MASQUERADE rules used by -p",
        "machine, versions, containers, images, leftovers - one page",
    };
    int sel = ui_sel[ui_depth];
    char status[64];
    ui_status(status, sizeof status);
    int r = ui_menu("Doctor", label, help, 8, &sel, UI_KEYS, status);
    ui_sel[ui_depth] = sel;
    if (r < 0) return;

    char cmd[4096];
    switch (r) {
    case 0:
        ui_run_simple("check", NULL, NULL, NULL, NULL);
        snprintf(cmd, sizeof cmd, "%s run --rm --image=%s /bin/true; "
                 "echo; echo 'limits:'; %s run -d --name doctor-lim --image=%s --ram=32M --cpu=20 --pids=32 /bin/sleep 30 >/dev/null 2>&1; "
                 "cg=$(cat " STATE_BASE "/doctor-lim/cgdir 2>/dev/null); "
                 "echo \"  memory.max=$(cat $cg/memory.max 2>/dev/null)\"; "
                 "echo \"  cpu.max=$(cat $cg/cpu.max 2>/dev/null)\"; "
                 "echo \"  pids.max=$(cat $cg/pids.max 2>/dev/null)\"; "
                 "%s rm -f doctor-lim >/dev/null 2>&1; "
                 "echo; echo 'leftovers:'; "
                 "echo \"  cgroups=$(ls -d /sys/fs/cgroup/minicontainer-* 2>/dev/null | wc -l) "
                 "mounts=$(mount | grep -c 'minicontainer') state=$(ls " STATE_BASE " 2>/dev/null | wc -l)\"",
                 ui_self(), c->image, ui_self(), c->image, ui_self());
        ui_shell(cmd);
        break;
    case 1: ui_run_simple("check", NULL, NULL, NULL, NULL); break;
    case 2: ui_run_simple("run", "--rm", c->image, "/bin/true", NULL); break;
    case 3:
        snprintf(cmd, sizeof cmd,
                 "%s run -d --name doctor-lim --image=%s --ram=32M --cpu=20 --pids=32 /bin/sleep 30 >/dev/null 2>&1; "
                 "cg=$(cat " STATE_BASE "/doctor-lim/cgdir 2>/dev/null); "
                 "echo \"cgroup: $cg\"; "
                 "echo \"memory.max: $(cat $cg/memory.max 2>/dev/null)\"; "
                 "echo \"cpu.max:    $(cat $cg/cpu.max 2>/dev/null)\"; "
                 "echo \"pids.max:   $(cat $cg/pids.max 2>/dev/null)\"; "
                 "echo \"cpu.stat:   $(tr '\\n' ' ' < $cg/cpu.stat 2>/dev/null)\"; "
                 "%s rm -f doctor-lim >/dev/null 2>&1",
                 ui_self(), c->image, ui_self());
        ui_shell(cmd);
        break;
    case 4:
        snprintf(cmd, sizeof cmd,
                 "for d in %s/images/*; do [ -d \"$d\" ] || continue; "
                 "n=$(basename \"$d\"); if [ -d \"$d/rootfs\" ]; then echo \"ok   $n\"; "
                 "else echo \"BAD  $n (no rootfs)\"; fi; done", img_base());
        ui_shell(cmd);
        break;
    case 5:
        snprintf(cmd, sizeof cmd,
                 "echo \"cgroups:  $(ls -d /sys/fs/cgroup/minicontainer-* 2>/dev/null | wc -l)\"; "
                 "echo \"mounts:   $(mount | grep -c minicontainer)\"; "
                 "echo \"state:    $(ls " STATE_BASE " 2>/dev/null | wc -l)\"; "
                 "echo \"images:   $(ls %s/images 2>/dev/null | wc -l)\"; "
                 "echo \"uptime:   $(uptime | sed 's/.*up //;s/,.*//')\"", img_base());
        ui_shell(cmd);
        break;
    case 6:
        ui_shell("iptables -t nat -S 2>/dev/null | grep -E 'DNAT|MASQUERADE' | head -20; "
                 "echo; echo \"route_localnet(mcbr0) = $(cat /proc/sys/net/ipv4/conf/mcbr0/route_localnet 2>/dev/null)\"");
        break;
    case 7:
        snprintf(cmd, sizeof cmd,
                 "echo \"minicontainer: $(%s --version 2>&1)\"; echo \"kernel: $(uname -srm)\"; "
                 "echo \"containers:\"; %s ps 2>&1 | sed 's/^/  /'; "
                 "echo \"images:\"; %s images 2>&1 | sed 's/^/  /'; "
                 "echo \"leftovers: cgroups=$(ls -d /sys/fs/cgroup/minicontainer-* 2>/dev/null | wc -l) "
                 "mounts=$(mount | grep -c minicontainer)\"",
                 ui_self(), ui_self(), ui_self());
        ui_shell(cmd);
        break;
    }
}

/* Ship: carry a whole container to another machine, or take one in.
 *
 * An image bundle carries a program; this carries the project - the rootfs with
 * everything you changed in it, plus the saved run settings - in one .tar.gz the
 * user hands over themselves. No registry, no network, no second step. */
/* Show text captured from a child as one page (errors, command output). */
static void ui_show_text(const char *title, const char *text) {
    static char lines[40][UI_LINE];
    const char *lp[40];
    int n = 0;
    for (const char *p = text; p && *p && n < 40;) {
        const char *e = strchr(p, '\n');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        if (len >= UI_LINE) len = UI_LINE - 1;
        memcpy(lines[n], p, len);
        lines[n][len] = 0;
        while (len && (lines[n][len - 1] == '\r' || lines[n][len - 1] == ' ')) lines[n][--len] = 0;
        lp[n] = lines[n];
        n++;
        p = e ? e + 1 : NULL;
    }
    if (n == 0) { snprintf(lines[0], UI_LINE, "  (it printed nothing)"); lp[0] = lines[0]; n = 1; }
    ui_text_page(title, lp, n);
}

/* "<name>" -> "$HOME/ship/<name>.tar.gz": the user types a name, we own the
 * folder and the extension. Refuses an empty name or one with a slash. */
static int ui_ship_path(const char *name, char *path, size_t n) {
    while (*name == ' ') name++;
    char clean[128];
    snprintf(clean, sizeof clean, "%s", name);
    size_t l = strlen(clean);
    if (l > 7 && !strcmp(clean + l - 7, ".tar.gz")) clean[l - 7] = 0;   /* typed the suffix too */
    for (l = strlen(clean); l && clean[l - 1] == ' '; l--) clean[l - 1] = 0;
    if (!clean[0] || strchr(clean, '/') || !strcmp(clean, ".") || !strcmp(clean, "..")) return -1;
    char dir[PATH_MAX];
    snprintf(dir, sizeof dir, "%s/ship", ui_home_dir());
    mkdir(dir, 0755);
    snprintf(path, n, "%s/%s.tar.gz", dir, clean);
    return 0;
}

/* Bundles already in $HOME/ship, newest-looking first (plain name order). */
static int ui_ship_files(char names[][80], int max) {
    char dir[PATH_MAX];
    snprintf(dir, sizeof dir, "%s/ship", ui_home_dir());
    DIR *d = opendir(dir);
    if (!d) return 0;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) && n < max) {
        size_t l = strlen(e->d_name);
        if (l < 8 || strcmp(e->d_name + l - 7, ".tar.gz")) continue;
        snprintf(names[n], 80, "%s", e->d_name);
        n++;
    }
    closedir(d);
    for (int i = 1; i < n; i++) {                    /* insertion sort */
        char t[80];
        snprintf(t, sizeof t, "%s", names[i]);
        int j = i - 1;
        while (j >= 0 && strcmp(names[j], t) > 0) { snprintf(names[j + 1], 80, "%s", names[j]); j--; }
        snprintf(names[j + 1], 80, "%s", t);
    }
    return n;
}

static const char *ui_home_dir(void) {
    const char *h = getenv("HOME");
    return h && *h ? h : "/tmp";
}

static void ui_ship_done(const char *out) {
    char size[64] = "", sum[128] = "", buf[512];
    struct stat st;
    if (stat(out, &st) == 0)
        snprintf(size, sizeof size, "%lld.%lld MB", (long long)st.st_size / 1048576LL,
                 ((long long)st.st_size % 1048576LL) * 10 / 1048576LL);
    char *const sh[] = { "/usr/bin/sha256sum", (char *)out, NULL };
    char hex[80] = "";
    if (run_capture(sh, buf, sizeof buf) == 0) {
        memcpy(hex, buf, strlen(buf) < 64 ? strlen(buf) : 64);
        hex[64] = 0;
        while (strlen(hex) && hex[strlen(hex) - 1] == '\n') hex[strlen(hex) - 1] = 0;
        snprintf(sum, sizeof sum, "%s", hex);
    }
    char l_file[PATH_MAX + 8], l_size[80], l_sum[100];
    snprintf(l_file, sizeof l_file, "  saved as   %s", out);
    snprintf(l_size, sizeof l_size, "  size       %s", size[0] ? size : "unknown");
    snprintf(l_sum, sizeof l_sum, "  sha256     %s", sum[0] ? sum : "(cannot read it back)");
    ui_text_page("Saved - the whole container is in that one file",
                 (const char *const[]){
                     "",
                     l_file,
                     l_size,
                     l_sum,
                     "",
                     "  Move that file to the other machine however you like (USB, scp, -",
                     "  it is one ordinary file). There: Ship -> Unpack, then start it.",
                     "",
                     "  Only a machine with the same CPU architecture can run it.",
                 }, 9);
}

/* Ask for a bundle the user wants to read or unpack: pick one from $HOME/ship,
 * or type a path when the file lives somewhere else. */
static int ui_ask_bundle(const char *title, char *path, size_t n) {
    static char files[UI_ITEMS][80];
    int nf = ui_ship_files(files, UI_ITEMS);
    char status[64];
    ui_status(status, sizeof status);
    if (nf <= 0) {
        char in[UI_LINE] = "";
        if (ui_ask("file", "", in, sizeof in) < 0 || !in[0]) return -1;
        snprintf(path, n, "%s", in);
        return 0;
    }
    static char rows[UI_ITEMS + 1][UI_LINE];
    const char *rl[UI_ITEMS + 1], *hp[UI_ITEMS + 1];
    for (int i = 0; i < nf; i++) {
        snprintf(rows[i], UI_LINE, "%s", files[i]);
        rl[i] = rows[i];
        hp[i] = "in your ship folder";
    }
    snprintf(rows[nf], UI_LINE, "Somewhere else - type a path");
    rl[nf] = rows[nf];
    hp[nf] = "a file you copied here yourself";
    static int pick;
    if (pick > nf) pick = 0;
    int p = ui_menu_ex(title, rl, hp, nf + 1, &pick,
                       "up/down - move    enter - choose    esc - back", status, 1);
    if (p < 0) return -1;
    if (p == nf) {
        char in[UI_LINE] = "";
        if (ui_ask("path of the file", "", in, sizeof in) < 0 || !in[0]) return -1;
        snprintf(path, n, "%s", in);
        return 0;
    }
    snprintf(path, n, "%s/ship/%s", ui_home_dir(), files[p]);
    return 0;
}

static void ui_act_ship(void) {
    int sel = ui_sel[ui_depth];
    for (;;) {
        static const char *const label[] = {
            "Pack this container into one file",
            "Unpack a file onto this machine",
            "Look inside a file",
        };
        static const char *const help[] = {
            "runs on this CPU and on x86_64/aarch64; the base image is fetched here once",
            "puts the container here as STOPPED, then you start it",
            "which CPUs the file runs on and what it holds",
        };
        char status[64];
        ui_status(status, sizeof status);
        int r = ui_menu("Ship  -  move a container to another machine", label, help, 3, &sel,
                        UI_KEYS, status);
        ui_sel[ui_depth] = sel;
        if (r < 0) return;

        int unpack_ = (r == 1), inspect_ = (r == 2);
        if (unpack_ || inspect_) {
            char path[PATH_MAX] = "";
            char body[4096] = "";
            if (ui_ask_bundle(unpack_ ? "Unpack which file?" : "Which file?", path, sizeof path) < 0)
                continue;
            char *a[] = { (char *)ui_self(), (char *)"ship",
                          (char *)(unpack_ ? "--unpack" : "--inspect"), path, NULL };
            if (ui_run_quiet(a, body, sizeof body) != 0) {
                ui_show_text(unpack_ ? "That file cannot be unpacked here"
                                     : "That file cannot be read here", body);
                continue;
            }
            ui_show_text(unpack_ ? "Unpacked - the container is on this machine"
                                 : "Inside that file", body);
            continue;
        }

        /* Pack: pick the container, then a name. We own the folder and the suffix. */
        static char names[UI_ITEMS][64], states[UI_ITEMS][16], cmds[UI_ITEMS][96];
        int n = ui_list_containers(names, states, cmds, UI_ITEMS);
        if (n <= 0) {
            ui_text_page("Ship", (const char *const[]){
                                    "",
                                    "  There is no container to pack yet.",
                                    "",
                                    "  Make one first:  Create a container, then come back.",
                                    "  A container keeps its files, so it is the project itself.",
                                }, 5);
            continue;
        }
        static char rows[UI_ITEMS][UI_LINE];
        const char *rl[UI_ITEMS], *hp[UI_ITEMS];
        for (int i = 0; i < n; i++) {
            snprintf(rows[i], UI_LINE, "%-18s %-8s %s", names[i], states[i], cmds[i]);
            rl[i] = rows[i];
            hp[i] = "its files and settings travel together";
        }
        static int pick;
        if (pick >= n) pick = 0;
        int p = ui_menu_ex("Which container?", rl, hp, n, &pick,
                           "up/down - move    enter - pack it    esc - back", status, 1);
        if (p < 0) continue;

        /* Name only: no folder to remember, no .tar.gz to type. */
        char name[UI_LINE];
        snprintf(name, sizeof name, "%s", names[p]);
        if (ui_ask("name for the file (folder and .tar.gz are added for you)", name, name,
                   sizeof name) < 0)
            continue;
        char path[PATH_MAX];
        if (ui_ship_path(name, path, sizeof path) != 0) {
            ui_show_text("That name cannot be used",
                         "Use letters, digits, - and _ only. No folders, no extension needed.");
            continue;
        }
        /* Which CPUs should run this file? Anything but this one needs its base
         * image downloaded here, once - so ask instead of surprising the user. */
        static const char *const alabel[] = {
            "This CPU only",
            "This CPU + x86_64",
            "This CPU + x86_64 + aarch64  (both mainstream)",
        };
        static const char *const ahelp[] = {
            "smallest file; another CPU needs a repack",
            "adds the x86_64 base image (a PC class machine)",
            "adds both; the file then runs on either machine offline",
        };
        static int asel2;
        int ap = ui_menu("Which machines should run it?", alabel, ahelp, 3, &asel2, UI_KEYS, status);
        if (ap < 0) continue;
        static char archbuf[128];
        snprintf(archbuf, sizeof archbuf, "%s", MC_ARCH);
        if (ap >= 1) strncat(archbuf, ",x86_64", sizeof archbuf - strlen(archbuf) - 1);
        if (ap >= 2) strncat(archbuf, ",aarch64", sizeof archbuf - strlen(archbuf) - 1);
        char body[4096] = "";
        char *a[] = { (char *)ui_self(), (char *)"ship", (char *)"--container", names[p],
                      (char *)"--arch", archbuf, (char *)"-o", path, NULL };
        if (ui_run_quiet(a, body, sizeof body) != 0) {
            ui_show_text("The container could not be packed", body);
            continue;
        }
        ui_ship_done(path);
    }
}

/* Update: only the minicontainer binary itself (the app images are yours to ship). */
/* Compare dotted numeric versions: <0 current older, 0 same, >0 current newer. */
static int ui_vcmp(const char *a, const char *b) {
    while (*a || *b) {
        long na = strtol(a, (char **)&a, 10);
        long nb = strtol(b, (char **)&b, 10);
        if (na != nb) return na < nb ? -1 : 1;
        while (*a == '.') a++;
        while (*b == '.') b++;
    }
    return 0;
}

static void ui_act_update(void) {
    /* MC_RELEASES_URL lets a test (and an air-gapped box) point this at a local
     * JSON file; curl understands file://. The default is the real release feed. */
    const char *url = getenv("MC_RELEASES_URL");
    if (!url || !*url)
        url = "https://api.github.com/repos/NAMKHANH145/TV-Box-Container/releases/latest";
    char body[8192] = "";
    char *c[] = { (char *)"/usr/bin/curl", (char *)"-fsSL", (char *)"--max-time", (char *)"12",
                  (char *)url, NULL };
    run_capture(c, body, sizeof body);
    char latest[64] = "";
    char *tag = strstr(body, "\"tag_name\"");
    if (tag) {
        char *q1 = strchr(tag, ':');
        char *q2 = q1 ? strchr(q1, '"') : NULL;
        char *q3 = q2 ? strchr(q2 + 1, '"') : NULL;
        if (q2 && q3 && q3 - q2 - 1 < (long)sizeof latest) {
            size_t l = (size_t)(q3 - q2 - 1);
            memcpy(latest, q2 + 1, l);
            latest[l] = 0;
            if (latest[0] == 'v') memmove(latest, latest + 1, strlen(latest));
        }
    }

    char v_current[128], v_latest[128], status[256];
    snprintf(v_current, sizeof v_current, "  this binary     %s", MC_VERSION);
    snprintf(v_latest, sizeof v_latest, "  latest release  %s",
             latest[0] ? latest : "(could not ask GitHub)");

    int newer = 0;                                   /* 1 = a newer release exists */
    if (!latest[0])
        snprintf(status, sizeof status, "%s", body[0]
                 ? "status: the feed answered but carried no version"
                 : "status: no answer from GitHub (network, or curl missing)");
    else {
        int cmp = ui_vcmp(MC_VERSION, latest);
        if (cmp < 0) {
            newer = 1;
            snprintf(status, sizeof status, "status: update available, %s -> %s", MC_VERSION, latest);
        } else if (cmp == 0) {
            snprintf(status, sizeof status, "status: up to date (%s)", MC_VERSION);
        } else {
            snprintf(status, sizeof status,
                     "status: this build (%s) is newer than the newest release (%s)", MC_VERSION, latest);
        }
    }

    const char *lines[28];
    int n = 0;
    lines[n++] = "";
    lines[n++] = v_current;
    lines[n++] = v_latest;
    lines[n++] = "";
    lines[n++] = status;
    char l_asked[512];
    snprintf(l_asked, sizeof l_asked, "  asked  curl -fsSL %s", url);
    lines[n++] = l_asked;
    lines[n++] = "";
    if (newer) {
        lines[n++] = "  Only the minicontainer binary is replaced. Containers and images are untouched.";
        lines[n++] = "";
        lines[n++] = "  install the newest release:";
        lines[n++] = "";
        lines[n++] = "    curl -fsSL https://github.com/NAMKHANH145/TV-Box-Container/";
        lines[n++] = "      releases/latest/download/install.sh | sudo sh";
        lines[n++] = "";
        lines[n++] = "  or take the single file for this machine:";
        lines[n++] = "";
        lines[n++] = "    curl -fLO .../releases/latest/download/minicontainer-linux-<arch>";
        lines[n++] = "    chmod +x minicontainer-linux-<arch>";
        lines[n++] = "    sudo install -m755 minicontainer-linux-<arch> /usr/local/bin/minicontainer";
    } else if (latest[0]) {
        lines[n++] = "  Nothing to install - this is the newest build.";
        lines[n++] = "  Containers and images are never touched by this screen.";
    } else {
        lines[n++] = "  Check the machine is online and `curl` is installed, then open this screen again:";
        lines[n++] = "";
        lines[n++] = "    curl -s https://api.github.com/repos/NAMKHANH145/TV-Box-Container/releases/latest";
    }
    lines[n++] = "";
    lines[n++] = "  release page: https://github.com/NAMKHANH145/TV-Box-Container/releases";
    ui_text_page("Update  (the binary only)", lines, n);
}

static void ui_act_help(void) {
    static const char *const label[] = {
        "Keys and layout", "What each menu entry does", "Common CLI commands", "Docs on disk",
    };
    static const char *const help[] = {
        "what every key does, and how the screen is organised",
        "one paragraph per entry, including what it runs",
        "the commands behind the menu, for scripts",
        "README, GUIDE, COMPAT and the verified numbers",
    };
    int sel = ui_sel[ui_depth];
    char status[64];
    ui_status(status, sizeof status);
    int r = ui_menu("Help", label, help, 4, &sel, UI_KEYS, status);
    ui_sel[ui_depth] = sel;
    if (r < 0) return;
    switch (r) {
    case 0:
        ui_text_page("Keys and layout",
                     (const char *const[]){
                         "Layout",
                         "  line 1        minicontainer version + how many containers/images exist",
                         "  rule, title   where you are",
                         "  body          the list, the form, or the text",
                         "  last two      hint for the selected row, then the keys",
                         "",
                         "Keys",
                         "  up/down or j/k   move between rows (wraps around)",
                         "  enter            choose / open / edit the highlighted row",
                         "  left/right  h/l  change a value in a form: left = less, right = more",
                         "  s                (Containers) open a shell now, or start then enter",
                         "  0                choose the tenth row (Quit on the main screen)",
                         "  esc              go back; from the main screen it quits",
                         "  ctrl-c           quit at once; the terminal is always restored",
                         "  1..9             jump straight to an entry on the main screen",
                         "  q                same as esc (kept for old habits)",
                         "",
                         "Every action prints the CLI command it runs before running it,",
                         "so the menu is also a way to learn the command line.",
                         "Forms: left/right cycles choices and numbers, enter edits text.",
                     }, 22);
        break;
    case 1:
        ui_text_page("What each menu entry does",
                     (const char *const[]){
                         "1  Containers",
                         "   the list of containers. With none it opens Create directly.",
                         "   Pick a container to see its saved config (image, network, ip,",
                         "   ram, cpu, pids, restart, hostname), then Actions: logs, stats,",
                         "   inspect, start/stop/restart, remove, Enter it (a shell inside),",
                         "   copy a file. Enter gives a prompt like `(name) tvbox:/ #`;",
                         "   exit, Ctrl-D or `minicontainer` leaves the container running.",
                         "   Only the actions that apply to its state are listed.",
                         "",
                         "2  Create a container",
                         "   one form: image, name, ram, cpu, network, ports, volume,",
                         "   command, detach. left/right changes, enter edits, then Create",
                         "   runs exactly that (and saves it as the new defaults). With no",
                         "   command it holds the container open and puts you inside it.",
                         "",
                         "3  Run (saved settings)",
                         "   runs the saved defaults again without asking anything.",
                         "",
                         "4  Images",
                         "   the catalog: a JSON list of ready images (name, ref, size,",
                         "   one line about it). Pick one, read it, Pull, then configure",
                         "   a container with it in one step. Also pull by ref, build from",
                         "   a Dockerfile, and manage the store: default, save, remove.",
                         "",
                         "5  Settings",
                         "   the same form as Create, but it only saves defaults.",
                         "",
                         "6  Doctor",
                         "   named checks with real output: environment, a container end to",
                         "   end, limits, image integrity, leftovers, NAT rules, a report.",
                         "",
                         "7  Ship",
                         "   packs one container - its files and its settings - into a single",
                         "   .tar.gz you hand to another machine, then unpacks it there as a",
                         "   stopped container. Same CPU architecture only. Inspect shows what",
                         "   is inside before you unpack. Nothing is uploaded.",
                         "",
                         "",
                         "8  Update",
                         "   asks GitHub for the latest release and compares it with this",
                         "   binary. It never touches your containers or images.",
                         "",
                         "9  Help",
                         "   this guide and the CLI command list.",
                         "",
                         "10 Quit",
                         "   leaves the menu; running containers keep running.",
                     }, 40);
        break;
    case 2:
        ui_text_page("Common CLI commands",
                     (const char *const[]){
                         "run       run --image=alpine-3.19 --ram=64M --cpu=50 /bin/sh",
                         "          --net=host|bridge|isolated   -p 8080:80   -v SRC:DST[:ro]",
                         "          --device=SRC   --read-only   --restart=always   --rm   -d",
                         "ps        ps [--json]",
                         "lifecycle stop <id> | start <id> | restart <id> | rm [-f] <id>",
                         "inside    exec <id> <cmd...> | logs [-f] [--tail=N] <id> | stats <id>",
                         "copy      cp <id>:<path> <local>   cp <local> <id>:<path>",
                         "images    images | pull <ref> [--platform=linux/arm64] | rmi <name>",
                         "          save <name> -o <file.tar> | load <file.tar> [--tag=NAME]",
                         "          export [--arch=x86_64] <image> -o <bundle> | import <bundle>",
                         "build     build -t name:tag [-f Dockerfile] [--no-cache] <context>",
                         "ship      ship --container <id> -o <file>   a whole container, one file",
                         "          ship --unpack <file> | ship --inspect <file>",
                         "svc       service create <name> <cmd...> | service gc",
                         "ops       metrics [--stdout|--dir=DIR] | watchdog [--pid=PID]",
                         "          gc [--dry-run] | check [--json] | version [--json]",
                         "docker    docker run [docker flags] IMAGE [cmd...]  (translates, then runs)",
                         "",
                         "Every command: minicontainer help <command>",
                     }, 20);
        break;
    case 3:
        ui_text_page("Docs on disk",
                     (const char *const[]){
                         "README.md      one page: what it is, quick start, evidence",
                         "GUIDE.md       every command with examples and troubleshooting",
                         "COMPAT.md      what is guaranteed, what is not (read this first)",
                         "AGENTS.md      state of the project, how to verify, handoff",
                         "progress/      history: verification log, changelog, research",
                         "  VERIFICATION_LOG.md     every measured number, dated",
                         "  CLAIMS-2026-12-06.md    the six capabilities, measured",
                         "  SOAK_LIVE.md            24 h soak, one row every 2 minutes",
                         "TEST_10_SUBAGENT/         ten real workloads, both directions",
                         "",
                         "On the machine:  minicontainer help | help run | help docker",
                         "                 minicontainer check [--json]",
                     }, 18);
        break;
    }
}

/* ------------------------------------------------------------------ menu */

int do_menu(int argc, char **argv) {
    (void)argc;
    (void)argv;
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        fprintf(stderr, "minicontainer: `menu` needs an interactive terminal.\n"
                        "  No TTY (CI, or ssh without -t)? use:\n"
                        "    minicontainer help | minicontainer setup | minicontainer run --help\n");
        return 1;
    }
    struct ui_cfg c;
    ui_cfg_load(&c);
    ui_cfg_ptr = &c;
    if (ui_begin() != 0) {
        fprintf(stderr, "minicontainer: cannot enter raw terminal mode.\n");
        return 1;
    }
    static const char *const label[] = {
        "Containers        list them, then open one",
        "Create a container",
        "Quick Run         run the saved Settings, shown first",
        "Images            catalog, pull, build, local store",
        "Settings          defaults for Create and Quick Run",
        "Doctor            check kernel, cgroup, network, storage",
        "Ship              move a container to another machine",
        "Update            check the newest release",
        "Help              keys, commands, docs",
        "Quit",
    };
    static const char *const help[] = {
        "enter - details, s - shell; with none, it opens Create",
        "one form; image, ports, volume and command are pickers",
        "shows the saved values and the exact command first; nothing starts until Run it",
        "pull an image, build one, or see what is already stored",
        "edit the values Create and Quick Run start from",
        "each check prints the command it runs and its output",
        "packs a container (its files and config) into one file, or unpacks one",
        "compare this binary with the newest release",
        "what every key does, and the CLI behind each screen",
        "leave the menu; containers keep running",
    };
    static const char *const mkeys = "up/down - move   enter or 1-9,0 - choose   q - quit";
    ui_depth = 0;
    for (;;) {
        char status[64];
        ui_status(status, sizeof status);
        int sel = ui_sel[0];
        int r = ui_menu("What do you want to do?", label, help, 10, &sel, mkeys, status);
        ui_sel[0] = sel;
        if (r < 0) break;
        ui_depth = 1;
        switch (r) {
        case 0: ui_act_containers(&c); break;
        case 1: ui_act_create(&c); break;
        case 2: ui_act_run_saved(&c); break;
        case 3: ui_act_images(&c); break;
        case 4: ui_act_settings(&c); break;
        case 5: ui_act_doctor(&c); break;
        case 6: ui_act_ship(); break;
        case 7: ui_act_update(); break;
        case 8: ui_act_help(); break;
        case 9: goto done;
        }
        ui_depth = 0;
    }
done:
    ui_restore();
    printf("  bye.\n");
    return 0;
}

void print_menu_help(const char *prog) {
    printf("Usage: %s menu\n\n"
           "Full-screen menu (fills the terminal) to do everything without flags:\n"
           "  Containers - Create - Run - Images - Settings - Doctor - Ship - Update - Help\n"
           "  up/down (or j/k) move, enter chooses, left/right changes a value in a form,\n"
           "  esc goes back or quits, ctrl-c quits; 1-9 and 0 (Quit) jump to an entry\n"
           "  in Containers, `s` opens a shell at once (or starts the container first)\n"
           "  Settings stores image/name/ram/cpu/net/ports/volume in\n"
           "    " UI_CONF_DEFAULT " (override with MC_UI_CONF)\n"
           "  every action prints the equivalent CLI command before it runs\n\n"
           "Running `%s` with no arguments on a TTY opens this menu too.\n", prog, prog);
}

/* ----------------------------------------------------------------- setup */

int do_setup(int argc, char **argv) {
    int yes = 0;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--yes") || !strcmp(argv[i], "-y")) yes = 1;
        else if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            printf("Usage: %s setup [--yes]\n\n"
                   "Check kernel/userns/cgroup/iptables/xattr, write the menu defaults,\n"
                   "and (if the image store is empty) offer to pull a base image. No container is created.\n"
                   "  --yes   never prompt (for scripts/CI)\n", argv[0]);
            return 0;
        } else {
            fprintf(stderr, "Usage: %s setup [--yes]\n", argv[0]);
            return 1;
        }
    }
    printf("  minicontainer setup - prepare this machine to run containers\n\n");
    int bad = do_check(0);
    struct ui_cfg c;
    ui_cfg_load(&c);

    if (ui_cfg_save(&c) == 0)
        printf("\n  menu settings: %s (image=%s, ram=%s, cpu=%s, net=%s)\n",
               ui_conf_path(), c.image, c.ram, c.cpu, c.net);
    else
        printf("\n  warning: cannot write %s: %s\n", ui_conf_path(), strerror(errno));

    int have = 0;
    char p[PATH_MAX];
    if (fmt_path(p, sizeof p, "%s/images/%s/meta", img_base(), c.image) == 0 &&
        access(p, R_OK) == 0) have = 1;
    if (!have) {
        printf("\n  the image store has no '%s' yet.\n", c.image);
        int go = yes;
        if (!yes && isatty(STDIN_FILENO)) {
            printf("  Pull it now? (Y/n): ");
            fflush(stdout);
            int k = getchar();
            go = (k != 'n' && k != 'N');
            while (k != '\n' && k != EOF) k = getchar();
        }
        if (go) {
            char *a[] = { argv[0], (char *)"pull", c.image, NULL };
            have = do_pull(3, a) == 0;
        }
        if (!have)
            printf("  skipped the pull. Run it yourself: minicontainer pull %s\n", c.image);
    }

    printf("\n  --- next 3 commands ---\n");
    printf("  1) minicontainer                   # open the menu (Containers / Create / Doctor)\n");
    printf("  2) minicontainer run --image=%s -d /bin/sleep 300\n", c.image);
    printf("  3) minicontainer ps   then   minicontainer logs -f <id>\n");
    printf("\n  docs: minicontainer help | help menu | help run | check --json\n");
    return bad ? 1 : 0;
}
