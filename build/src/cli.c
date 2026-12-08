/* cli.c — parse run flags (both --opt=value and --opt value) */
#include "common.h"
#include <getopt.h>

/* print_usage is defined below */

static const struct option run_options[] = {
	{"ram", required_argument, NULL, 'r'},
	{"memory", required_argument, NULL, 'r'},   /* docker spelling; -m is accepted too */
	{"cpu", required_argument, NULL, 'c'},
	{"pids", required_argument, NULL, 'q'},
	{"io", required_argument, NULL, 'i'},
	{"disk", required_argument, NULL, 'k'},
	{"name", required_argument, NULL, 'n'},
	{"detach", no_argument, NULL, 'D'},
	{"read-only", no_argument, NULL, 'R'},
	{"seccomp", required_argument, NULL, 's'},
	{"health-cmd", required_argument, NULL, 'h'},
	{"rootfs", required_argument, NULL, 'o'},
	{"image", required_argument, NULL, 'I'},
	{"net", required_argument, NULL, 'N'},
	{"hostname", required_argument, NULL, 'H'},
	{"publish", required_argument, NULL, 'p'},
	{"env", required_argument, NULL, 'e'},
	{"workdir", required_argument, NULL, 'w'},
	{"user", required_argument, NULL, 'u'},
	{"mount", required_argument, NULL, 'M'},
	/* P3 */
	{"rm", no_argument, NULL, 1001},
	{"init", no_argument, NULL, 1002},
	{"emulate", no_argument, NULL, 1003},
	{"restart", required_argument, NULL, 1004},
	{"memory-high", required_argument, NULL, 1005},
	{"memory-reservation", required_argument, NULL, 1005},
	{"cpu-weight", required_argument, NULL, 1006},
	{"cpu-shares", required_argument, NULL, 1006},
	{"ulimit", required_argument, NULL, 1007},
	{"volume", required_argument, NULL, 1008},
	{"device", required_argument, NULL, 1009},
	{"help", no_argument, NULL, 1},
	{NULL, 0, NULL, 0}
};

/* -v HOST:CTR[:ro] is Docker spelling; internally it is a bind mount. */
static void add_volume(struct cfg *cf, const char *v) {
	char spec[PATH_MAX * 2];
	const char *src = v, *dst = NULL;
	/* Split at the first ':' that is not the leading one of a Windows path;
	 * on Linux a host path with ':' is rare enough to require --mount. */
	const char *c = strchr(v, ':');
	if (!c) {
		fprintf(stderr, "minicontainer: -v wants HOST:CONTAINER[:ro]\n");
		exit(1);
	}
	char host[PATH_MAX];
	size_t hl = (size_t)(c - v);
	if (hl == 0 || hl >= sizeof host) {
		fprintf(stderr, "minicontainer: -v: bad host path\n");
		exit(1);
	}
	memcpy(host, v, hl);
	host[hl] = '\0';
	dst = c + 1;
	char dstbuf[PATH_MAX], opts[16] = "";
	size_t dl = strlen(dst);
	const char *ro = strstr(dst, ":ro");
	if (ro) {
		dl = (size_t)(ro - dst);
		snprintf(opts, sizeof opts, "ro");
	}
	if (dl == 0 || dl >= sizeof dstbuf) {
		fprintf(stderr, "minicontainer: -v: bad container path\n");
		exit(1);
	}
	memcpy(dstbuf, dst, dl);
	dstbuf[dl] = '\0';
	if (snprintf(spec, sizeof spec, "bind:%s:%s%s%s", host, dstbuf,
	             opts[0] ? ":" : "", opts) >= (int)sizeof spec) {
		fprintf(stderr, "minicontainer: -v: spec too long\n");
		exit(1);
	}
	char **m = realloc(cf->mounts, (cf->nmounts + 2) * sizeof *cf->mounts);
	if (!m) { fprintf(stderr, "minicontainer: mount list: out of memory\n"); exit(1); }
	cf->mounts = m;
	char *copy = strdup(spec);
	if (!copy) { fprintf(stderr, "minicontainer: mount list: out of memory\n"); exit(1); }
	cf->mounts[cf->nmounts++] = copy;
	cf->mounts[cf->nmounts] = NULL;
	(void)src;
}

/* --device=SRC[:DST[:PERMS]] is Docker spelling for a device bind. Keep it
 * explicit: unlike -v, this also asks userns_map() to map the node's host gid
 * to container gid 0, so a 0660 root:input node is usable without chmod. */
static void add_device(struct cfg *cf, const char *v) {
	char src[PATH_MAX], dst[PATH_MAX], perms[BUF_SIZE_SMALL] = "rwm";
	const char *first = strchr(v, ':');
	if (!first) {
		if (strlen(v) >= sizeof src) { fprintf(stderr, "minicontainer: --device: path too long\n"); exit(1); }
		snprintf(src, sizeof src, "%s", v);
		snprintf(dst, sizeof dst, "%s", v);
	} else {
		size_t sl = (size_t)(first - v);
		if (sl == 0 || sl >= sizeof src) {
			fprintf(stderr, "minicontainer: --device: bad source path\n"); exit(1);
		}
		memcpy(src, v, sl); src[sl] = 0;
		const char *d = first + 1;
		const char *second = strchr(d, ':');
		size_t dl = second ? (size_t)(second - d) : strlen(d);
		if (dl == 0 || dl >= sizeof dst) {
			fprintf(stderr, "minicontainer: --device: bad destination path\n"); exit(1);
		}
		memcpy(dst, d, dl); dst[dl] = 0;
		if (second) {
			if (strlen(second + 1) >= sizeof perms || !second[1]) {
				fprintf(stderr, "minicontainer: --device: bad permissions\n"); exit(1);
			}
			snprintf(perms, sizeof perms, "%s", second + 1);
		}
	}
	if (src[0] != '/' || dst[0] != '/') {
		fprintf(stderr, "minicontainer: --device needs absolute SRC and DST paths\n");
		exit(1);
	}
	for (const char *p = perms; *p; p++)
		if (*p != 'r' && *p != 'w' && *p != 'm') {
			fprintf(stderr, "minicontainer: --device permissions must be a mix of rwm\n");
			exit(1);
		}
	struct stat st;
	if (stat(src, &st) < 0) {
		fprintf(stderr, "minicontainer: --device source %s: %s\n", src, strerror(errno));
		exit(1);
	}
	if (!S_ISCHR(st.st_mode) && !S_ISBLK(st.st_mode)) {
		fprintf(stderr, "minicontainer: --device source '%s' is not a char/block device\n", src);
		exit(1);
	}
	char spec[PATH_MAX * 3];
	int ro = strchr(perms, 'r') && !strchr(perms, 'w');
	if (snprintf(spec, sizeof spec, "bind:%s:%s:device%s", src, dst, ro ? ",ro" : "")
	    >= (int)sizeof spec) {
		fprintf(stderr, "minicontainer: --device: spec too long\n");
		exit(1);
	}
	char **m = realloc(cf->mounts, (cf->nmounts + 2) * sizeof *cf->mounts);
	if (!m) { fprintf(stderr, "minicontainer: mount list: out of memory\n"); exit(1); }
	cf->mounts = m;
	char *copy = strdup(spec);
	if (!copy) { fprintf(stderr, "minicontainer: mount list: out of memory\n"); exit(1); }
	cf->mounts[cf->nmounts++] = copy;
	cf->mounts[cf->nmounts] = NULL;
}

/* Numeric value must be valid: reject "--ram=abc" silently ignored (-1 = unset). */
static long need_bytes(const char *opt, const char *val) {
	long v = parse_bytes(val);
	if (v <= 0) {
		fprintf(stderr, "minicontainer: %s: invalid value '%s'\n", opt, val ? val : "");
		exit(1);
	}
	return v;
}

void parse_args(int argc, char **argv, struct cfg *cf) {
	int opt;
	int option_index = 0;
	const char *prog = argv[0];

	/* Skip "run" subcommand if present */
	if (argc > 1 && strcmp(argv[1], "run") == 0) {
		argc--;
		argv++;
	}

	/* Reset getopt */
	optind = 1;

	while ((opt = getopt_long(argc, argv, "+r:m:c:i:k:n:dDRs:h:o:I:N:H:P:p:e:w:u:M:v:", run_options, &option_index)) != -1) {
		switch (opt) {
			case 'r':
			case 'm': cf->ram = need_bytes("--ram", optarg); break;
			case 'c': cf->cpu = (int)need_bytes("--cpu", optarg); break;
			case 'q': cf->pids = need_bytes("--pids", optarg); break;
			case 'i': cf->io = need_bytes("--io", optarg); break;
			case 'k': cf->max_disk = need_bytes("--disk", optarg); break;
			case 'd': cf->detach = 1; break;
			case 'n': cf->name = optarg; break;
			case 'D': cf->detach = 1; break;
			case 'R': cf->read_only = 1; break;
			case 's':
				if (strcmp(optarg, "strict") == 0) cf->seccomp_mode = 1;
				else if (strcmp(optarg, "off") == 0) cf->seccomp_mode = 2;
				else if (strcmp(optarg, "default") == 0) cf->seccomp_mode = 0;
				else {
					/* P3.6: whole OCI seccomp profile (Docker default.json). */
					struct stat st;
					if (stat(optarg, &st) == 0 && S_ISREG(st.st_mode)) {
						cf->seccomp_mode = SECCOMP_MODE_PROFILE;
						cf->seccomp_profile = optarg;
					} else {
						fprintf(stderr, "minicontainer: --seccomp must be default, strict, off, or a profile .json file\n");
						exit(1);
					}
				}
				break;
			case 'h': cf->health_cmd = optarg; break;
			case 'o': cf->rootfs = optarg; break;
			case 'I': cf->image = optarg; break;
			case 'N': cf->net = optarg; break;
			case 'H': cf->hostname = optarg; break;
			case 'e':
				cf->env = realloc(cf->env, (cf->nenv + 2) * sizeof *cf->env);
				cf->env[cf->nenv++] = (char *)optarg;
				cf->env[cf->nenv] = NULL;
				break;
			case 'w': cf->workdir = optarg; break;
			case 'u': cf->user = optarg; break;
			case 'M':
				cf->mounts = realloc(cf->mounts, (cf->nmounts + 2) * sizeof *cf->mounts);
				cf->mounts[cf->nmounts++] = (char *)optarg;
				cf->mounts[cf->nmounts] = NULL;
				break;
			case 'p':
			case 'P':
				cf->publish = realloc(cf->publish, (cf->npublish + 2) * sizeof *cf->publish);
				cf->publish[cf->npublish++] = (char *)optarg;
				cf->publish[cf->npublish] = NULL;
				break;
			case 'v':
			case 1008:
				add_volume(cf, optarg);
				break;
			case 1009:
				add_device(cf, optarg);
				break;
			case 1001: cf->rm_after = 1; break;
			case 1002: cf->init_enabled = 1; break;
			case 1003: cf->emulate = 1; break;
			case 1004:
				if (strcmp(optarg, "no") && strcmp(optarg, "on-failure") && strcmp(optarg, "always")) {
					fprintf(stderr, "minicontainer: --restart must be no, on-failure or always\n");
					exit(1);
				}
				cf->restart = optarg;
				break;
			case 1005: cf->memory_high = need_bytes("--memory-high", optarg); break;
			case 1006: {
				long w = need_bytes("--cpu-weight", optarg);
				if (w < 1 || w > 10000) {
					fprintf(stderr, "minicontainer: --cpu-weight must be 1..10000\n");
					exit(1);
				}
				cf->cpu_weight = w;
				break;
			}
			case 1007:
				cf->ulimits = realloc(cf->ulimits, (cf->nulimits + 2) * sizeof *cf->ulimits);
				cf->ulimits[cf->nulimits++] = (char *)optarg;
				cf->ulimits[cf->nulimits] = NULL;
				break;
			case 1:
				print_run_help(prog);
				exit(0);
			case '?':
				fprintf(stderr, "minicontainer: unknown option or missing argument\n");
				print_usage(prog);
				exit(1);
			default:
				/* Unknown option or missing argument */
				exit(1);
		}
	}

	/* -p/--publish is DNAT + MASQUERADE on mcbr0: the host port is forwarded to a
	 * container address that only exists inside the bridge netns. On the host
	 * netns there is nothing to forward to, so accepting -p there would look
	 * like it worked while publishing nothing (found by TEST_10_SUBAGENT 01). */
	if (cf->npublish > 0 && (!cf->net || strcmp(cf->net, "bridge") != 0)) {
		fprintf(stderr,
		        "minicontainer: -p/--publish needs --net=bridge (got --net=%s):\n"
		        "  the host port is DNAT'ed to the container address, which does not exist\n"
		        "  in the host netns. Use --net=bridge, or drop -p and reach the port directly.\n",
		        cf->net ? cf->net : "host");
		exit(1);
	}

	/* Remaining arguments are the command */
	if (optind < argc) {
		cf->cmd = &argv[optind];
	}
}

void print_run_help(const char *prog) {
    fprintf(stderr,
        "Usage: %s run [options] [command...]\n\n"
        "Examples:\n"
        "  %s run --image=alpine-3.19 --ram=64M /bin/sh\n"
        "  %s run -d --name web --image=nginx-alpine --net=bridge -p 8080:80 nginx -g 'daemon off;'\n"
        "  %s wizard    # answer a few questions instead of flags\n\n"
        "Options: --image=NAME --name=ID --ram=64M --cpu=50\n"
        "  --net=host|isolated|bridge  -p HOST:CTR[/udp]  -v HOST:CTR[:ro]\n"
        "  --device=SRC[:DST[:rwm]]  --env K=V  -d  --restart=no|on-failure|always  --read-only\n"
        "  --seccomp=default|strict|off|FILE  --emulate\n",
        prog, prog, prog, prog);
}

void print_usage(const char *prog) {
	fprintf(stderr,
		"Usage: %s [command] [options]        (no arguments on a TTY opens the menu)\n"
		"\n"
		"  Getting started\n"
		"    %s                        interactive menu: containers/create/run/images/settings/doctor/ship/update\n"
		"    %s setup [-y]             check the machine, write settings, pull a first image\n"
		"    %s run --image=alpine-3.19 /bin/sh        run one container\n"
		"    %s help run | help menu | help docker     per-topic help\n"
		"\n"
		"  Containers\n"
		"    run [--ram=30M|-m 30M] [--cpu=20] [--pids=64] [--io=1M] [--disk=100M] [-d] [--name=ID]\n"
		"        [--net=host|isolated|bridge] [--rootfs=DIR | --image=NAME] [--hostname=NAME]\n"
		"        [--env K=V]... [-w DIR] [--user UID[:GID]] [--device=SRC[:DST[:rwm]]]...\n"
		"        [--mount type:src:dst[:opts]]... [-v HOST:CTR[:ro]]... [--memory-high=20M]\n"
		"        [--cpu-weight=N] [--ulimit name=soft[:hard]]... [--init] [--emulate] [--rm]\n"
		"        [--restart=no|on-failure|always] [--read-only] [--seccomp=default|strict|off|FILE]\n"
		"        [--publish HOST:CONTAINER[/udp]|-p ...] [--health-cmd CMD] CMD [ARGS...]\n"
		"    ps [--json] | stats <id> [--json] | inspect <id> [--json] | logs [-f] [--tail=N] <id>\n"
		"    stop [--timeout N] <id>... | rm [-f] <id>... | restart <id>...\n"
		"    start [--no-enter] <id>...    on a TTY: start, then go inside; --no-enter stays detached\n"
		"    shell <id> [cmd...] = exec <id> [cmd...]   go inside; exit keeps it running\n"
		"    cp <id>:<path> <path> | cp <path> <id>:<path> | oci-run <bundle> | gc [--dry-run] [--all]\n"
		"    %s docker run [Docker flags] IMAGE [cmd...]    facade over run (not Docker)\n"
		"    %s wizard                                   step-by-step questions, no flags to memorise\n"
		"\n"
		"  Images\n"
		"    pull <image>[:tag] [--platform=linux/arm64] | pull --offline=<oci-layout>\n"
		"    pull <profile> [--url=BASE] [--dest=DIR] [--sha256=SUM] [--sig=PUBKEY]\n"
		"    images [--json] | load <file.tar> [--tag=NAME] | save <name> -o <file.tar> | rmi <name>\n"
		"    build -t NAME[:TAG] [-f Dockerfile] [--no-cache] [--platform=linux/arm64] CONTEXT\n"
		"    init <dir> [--pip=PKG]... [--base=IMAGE] | export [--arch=ARCH] <image> -o <bundle>\n"
		"    import <bundle> [--verify=PUBKEY]\n"
		"\n"
		"  Operations\n"
		"    ship --container <id> -o <file>    one container, files + settings, for another machine\n"
		"    ship --unpack <file> | ship --inspect <file>   take it in / look inside\n"
		"    service create <name> <cmd>... | service gc        (systemd unit, no daemon)\n"
		"    metrics [--stdout] [--dir=DIR] | watchdog [--pid=PID] [--timeout=30] [--device=...]\n"
		"    check [--json] | sdk init <dir> | sdk pack <dir> [-o OUT] [--force]\n"
		"    version [--json] | --version\n"
		"\n"
		"  Run '%s help <command>' for details. Common failures: see COMPAT.md.\n",
		prog, prog, prog, prog, prog, prog, prog, prog);
}
