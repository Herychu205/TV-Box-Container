# Makefile — build minicontainer tu src/*.c (1 binary static)
#
#   make            build (tu chon toolchain, xem duoi)
#   make check      smoke test khong can root/box (help + menu + ship)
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
SRC = $(wildcard src/*.c)
OUT = minicontainer

all: $(OUT)

$(OUT): $(SRC) src/common.h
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
	MC=$(CURDIR)/$(OUT) bash smoke-ui.sh

help:
	@echo "make               build ./minicontainer (toolchain: Buildroot musl > musl-gcc > cc)"
	@echo "make check         smoke tests, no root / box / image needed"
	@echo "sudo make install  install to $(PREFIX)/bin (PREFIX=... DESTDIR=... to change)"
	@echo "make uninstall     remove $(PREFIX)/bin/minicontainer"
	@echo "make tools         bomb/breakout helpers for test.sh"
	@echo "make deploy BOX=<IP_BOX> [SSHPASS_FILE=file]   copy the binary to the box"
	@echo "make clean         remove build outputs"

.PHONY: all tools deploy clean install uninstall check help