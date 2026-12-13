# SPDX-License-Identifier: MIT
CC       ?= gcc
PKG_CONFIG ?= pkg-config
BUILDDIR ?= build
PREFIX   ?= /usr

SD_CFLAGS := $(shell $(PKG_CONFIG) --cflags libsystemd)
SD_LIBS   := $(shell $(PKG_CONFIG) --libs libsystemd)

CFLAGS    ?= -O2
ALL_CFLAGS = -std=c11 -O2 -Wall -Wextra -Werror -D_GNU_SOURCE $(CFLAGS) $(SD_CFLAGS)
ALL_LDFLAGS = $(LDFLAGS) $(SD_LIBS)

BINS = $(BUILDDIR)/omamobile-doubletap-c \
       $(BUILDDIR)/omamobile-sleepd-c \
       $(BUILDDIR)/omamobile-bt-agent-c

TESTS = $(BUILDDIR)/test_doubletap \
        $(BUILDDIR)/test_sleepd \
        $(BUILDDIR)/test_bt_agent

.PHONY: all tests clean install

all: $(BINS)

tests: $(BINS) $(TESTS)

$(BUILDDIR):
	mkdir -p $(BUILDDIR)

$(BUILDDIR)/omamobile-doubletap-c: src/doubletap.c | $(BUILDDIR)
	$(CC) $(ALL_CFLAGS) -o $@ $< $(ALL_LDFLAGS)

$(BUILDDIR)/omamobile-sleepd-c: src/sleepd.c | $(BUILDDIR)
	$(CC) $(ALL_CFLAGS) -o $@ $< $(ALL_LDFLAGS)

$(BUILDDIR)/omamobile-bt-agent-c: src/bt-agent.c | $(BUILDDIR)
	$(CC) $(ALL_CFLAGS) -o $@ $< $(ALL_LDFLAGS)

$(BUILDDIR)/test_doubletap: test/test_doubletap.c src/doubletap.c | $(BUILDDIR)
	$(CC) $(ALL_CFLAGS) -Isrc -o $@ test/test_doubletap.c $(ALL_LDFLAGS)

$(BUILDDIR)/test_sleepd: test/test_sleepd.c src/sleepd.c | $(BUILDDIR)
	$(CC) $(ALL_CFLAGS) -Isrc -o $@ test/test_sleepd.c $(ALL_LDFLAGS)

$(BUILDDIR)/test_bt_agent: test/test_bt_agent.c src/bt-agent.c | $(BUILDDIR)
	$(CC) $(ALL_CFLAGS) -Isrc -o $@ test/test_bt_agent.c $(ALL_LDFLAGS)

install: all
	install -Dm755 $(BUILDDIR)/omamobile-doubletap-c $(DESTDIR)$(PREFIX)/bin/omamobile-doubletap-c
	install -Dm755 $(BUILDDIR)/omamobile-sleepd-c $(DESTDIR)$(PREFIX)/bin/omamobile-sleepd-c
	install -Dm755 $(BUILDDIR)/omamobile-bt-agent-c $(DESTDIR)$(PREFIX)/bin/omamobile-bt-agent-c

clean:
	rm -rf $(BUILDDIR)
