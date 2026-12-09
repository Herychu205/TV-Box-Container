# Makefile — build minicontainer tu src/*.c (1 binary static)
#
#   make            build (tu chon toolchain, xem duoi)
#   make check      smoke test khong can root/box (sdk + docker facade + menu)
#   sudo make install [PREFIX=/usr/local]
#   make help       liet ke target
#
# Chon toolchain (khi khong truyen CC=):
#   1. musl noi bo cua Buildroot (build/buildroot/..., dung cho TV Box aarch64)
#   2. musl-gcc cua may, neu co kernel header (linux/*.h) cho musl -> binary nho
#   3. cc cua may (glibc static)                  -> binary lon hon, van chay duoc
# Doi toolchain: make CC=aarch64-linux-gnu-gcc STRIP=aarch64-linux-gnu-strip
TOOLCHAIN ?= $(CURDIR)/buildroot/output/host/bin/aarch64-buildroot-linux-musl-
# NOTE: make tu dinh nghia CC=cc nen ?= khong tac dung — phai kiem origin
ifeq ($(origin CC),default)
  ifneq ($(wildcard $(TOOLCHAIN)gcc),)
    CC := $(TOOLCHAIN)gcc
    STRIP ?= $(TOOLCHAIN)strip
  else ifeq ($(shell printf '\043include <linux/audit.h>\n' | musl-gcc -E -x c - >/dev/null 2>&1 && echo ok),ok)
    CC := musl-gcc
    $(info make: Buildroot toolchain not found, using musl-gcc of this machine)
  else
    CC := cc
    $(info make: Buildroot toolchain not found, using cc of this machine (glibc, static))
  endif
endif
STRIP ?= strip
PREFIX ?= /usr/local
DESTDIR ?=
CFLAGS ?= -static -Os -Wall -ffunction-sections -fdata-sections -fno-unwind-tables -fno-asynchronous-unwind-tables -fno-ident -flto=auto -Wl,--gc-sections -Wl,--build-id=none
SRC = $(filter-out src/seccomp_strict_%.c,$(wildcard src/*.c))
OUT = minicontainer

# Detect target architecture from compiler (for seccomp filter generation)
# Cross-compile: aarch64-linux-musl-gcc -> aarch64
# Native: gcc -> x86_64 (or whatever host is)
TARGET_ARCH := $(shell $(CC) -dumpmachine 2>/dev/null | cut -d- -f1)
ifeq ($(TARGET_ARCH),)
    TARGET_ARCH := $(shell uname -m)
endif

# Map compiler architecture to our seccomp architecture names
SECCOMP_ARCH := $(TARGET_ARCH)
ifeq ($(TARGET_ARCH),aarch64)
    SECCOMP_ARCH := aarch64
endif
ifeq ($(TARGET_ARCH),x86_64)
    SECCOMP_ARCH := x86_64
endif
ifeq ($(TARGET_ARCH),arm)
    SECCOMP_ARCH := arm
endif
ifeq ($(TARGET_ARCH),riscv64)
    SECCOMP_ARCH := riscv64
endif
ifeq ($(TARGET_ARCH),i386)
    SECCOMP_ARCH := i386
endif
ifeq ($(TARGET_ARCH),i686)
    SECCOMP_ARCH := i386
endif

# Generated strict seccomp filter file
SECCOMP_STRICT_SRC := src/seccomp_strict_$(SECCOMP_ARCH).c

all: $(OUT)

# Generate strict seccomp filter before building
$(SECCOMP_STRICT_SRC): generate_seccomp.py
	python3 generate_seccomp.py $(SECCOMP_ARCH) $(SECCOMP_STRICT_SRC)

$(OUT): $(SRC) src/common.h $(SECCOMP_STRICT_SRC)
	$(CC) $(CFLAGS) -o $@ $(SRC)
	$(STRIP) $@
	ls -la $@

# Tool test (bomb/breakout) cho /opt/rootfs
tools: bomb.c breakout.c
	$(CC) $(CFLAGS) -o bomb bomb.c
	$(CC) $(CFLAGS) -o breakout breakout.c
	$(STRIP) bomb breakout

# Deploy len box: make deploy BOX=<IP_BOX> (can SSHPASS env, recommend SSH key)
deploy: $(OUT)
	@if [ -n "$(SSHPASS_FILE)" ]; then sshpass -p "$$(cat $(SSHPASS_FILE))" scp -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null $(OUT) root@$(BOX):/usr/local/bin/; \
	elif [ -n "$(SSHPASS)" ]; then echo "Warning: passing SSHPASS on command line is visible in ps; use SSHPASS_FILE instead."; \
	sshpass -p "$(SSHPASS)" scp -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null $(OUT) root@$(BOX):/usr/local/bin/; \
	else scp -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null $(OUT) root@$(BOX):/usr/local/bin/; fi

# Regenerate seccomp filter for current target
seccomp-gen: $(SECCOMP_STRICT_SRC)

# src/seccomp_strict_*.c are tracked in git: clean keeps them (they are rebuilt
# by the rule above whenever generate_seccomp.py changes).
clean:
	rm -f $(OUT) bomb breakout

# Cai vao $(DESTDIR)$(PREFIX)/bin (mac dinh /usr/local/bin) + tao thu muc state
install: $(OUT)
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 0755 $(OUT) $(DESTDIR)$(PREFIX)/bin/minicontainer
	@if [ -z "$(DESTDIR)" ] && [ "$$(id -u)" -eq 0 ]; then \
		mkdir -p /var/lib/minicontainer /run/minicontainer /var/log/minicontainer; fi
	@echo "installed $(DESTDIR)$(PREFIX)/bin/minicontainer"
	@echo "next: sudo minicontainer check   then: sudo minicontainer   (menu)"

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/minicontainer

# Smoke test khong can root, khong can box, khong can image (giong CI)
check: $(OUT)
	MC=$(CURDIR)/$(OUT) bash smoke-sdk.sh
	MC=$(CURDIR)/$(OUT) bash smoke-docker.sh
	MC=$(CURDIR)/$(OUT) bash smoke-ui.sh

help:
	@echo "make               build ./minicontainer (toolchain: Buildroot musl > musl-gcc > cc)"
	@echo "make check         smoke tests, no root / box / image needed"
	@echo "sudo make install  install to $(PREFIX)/bin (PREFIX=... DESTDIR=... to change)"
	@echo "make uninstall     remove $(PREFIX)/bin/minicontainer"
	@echo "make tools         bomb/breakout helpers for test.sh"
	@echo "make deploy BOX=<IP_BOX> [SSHPASS_FILE=file]   copy the binary to the box"
	@echo "make clean         remove build outputs"

.PHONY: all tools deploy clean seccomp-gen install uninstall check help