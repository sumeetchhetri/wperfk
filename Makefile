CFLAGS  += -std=c99 -Wall -O2 -D_REENTRANT -Ideps/llhttp
ODIR    := obj
ifneq ($(VERSION),)
	CFLAGS += -DVERSION='"$(VERSION)"'
endif
LIBS     = -lm $(SSL_LIBS) -lpthread

TARGET  := $(shell uname -s | tr '[A-Z]' '[a-z]' 2>/dev/null || echo unknown)
# Windows: native MSYS2 (MINGW64/UCRT64/CLANGARM64) or a MinGW cross compiler.
ifneq ($(filter %-mingw32 %-windows-gnu,$(shell $(CC) -dumpmachine 2>/dev/null)),)
	TARGET := windows
endif

ifeq ($(TARGET), sunos)
	CFLAGS += -D_PTHREADS -D_POSIX_C_SOURCE=200112L
	LIBS   += -lsocket
else ifeq ($(TARGET), darwin)
	# LuaJIT forces 10.4 if unset; 11.0 is the arm64 minimum.
	export MACOSX_DEPLOYMENT_TARGET ?= 11.0
	WITH_OPENSSL ?= $(shell brew --prefix openssl@3 2>/dev/null)
else ifeq ($(TARGET), linux)
	CFLAGS  += -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE
	LIBS    += -ldl
	LDFLAGS += -Wl,-E
else ifeq ($(TARGET), freebsd)
	CFLAGS  += -D_DECLARE_C99_LDBL_MATH
	LDFLAGS += -Wl,-E
	# LuaJIT defaults to CC=gcc; FreeBSD ships only cc (clang).
	LUAJIT_MAKEFLAGS ?= CC=$(CC)
else ifeq ($(TARGET), windows)
	# gnu99: MinGW hides POSIX names (fdopen, dup, ...) under strict C99.
	CFLAGS  := $(filter-out -std=c99,$(CFLAGS)) -std=gnu99
	CFLAGS  += -D_WIN32_WINNT=0x0601 -DWIN32_LEAN_AND_MEAN -DNOGDI -DNOMINMAX
	# MinGW's own printf: the UCRT one prints an 80-bit long double (%Lf, used by every
	# report line) as 0, so Windows reports showed 0.00 for latency, rates and durations.
	CFLAGS  += -D__USE_MINGW_ANSI_STDIO=1
	CFLAGS  += -Isrc/compat/win32 -Ideps/wepoll
	LIBS    += -lws2_32 -lcrypt32 -lbcrypt -luser32 -ladvapi32 -lgdi32 -lwinmm
	# Native MSYS2: don't rely on LuaJIT parsing `uname -s` (which varies by
	# MSYS2 environment). Cross builds set LUAJIT_MAKEFLAGS themselves.
	ifeq ($(OS),Windows_NT)
		LUAJIT_MAKEFLAGS ?= HOST_SYS=Windows HOST_MSYS=mingw TARGET_SYS=Windows
	endif
	WIN_SRC := compat_win32.c
	WIN_OBJ := $(ODIR)/wepoll.o
	EXE     := .exe
endif

# STATIC=1: fully static on Linux (use musl, e.g. Alpine); on macOS link
# OpenSSL statically (libSystem is always dynamic there).
SSL_LIBS := -lssl -lcrypto
ifeq ($(STATIC),1)
	ifeq ($(TARGET), darwin)
		SSL_LIBS := $(WITH_OPENSSL)/lib/libssl.a $(WITH_OPENSSL)/lib/libcrypto.a
	else
		LDFLAGS  += -static
	endif
endif

SRC  := wrk.c net.c ssl.c aprintf.c stats.c script.c units.c \
		ae.c zmalloc.c url.c tinymt64.c hdr_histogram.c prometheus.c thresholds.c stages.c intervals.c \
		hreq.c h2.c h3.c $(WIN_SRC)
BIN  := wperfk$(EXE)

LLHTTP_OBJ := $(ODIR)/llhttp_api.o $(ODIR)/llhttp_http.o $(ODIR)/llhttp.o

# nghttp2 (HTTP/2): its library sources only, no cmake/autotools. The version
# header is generated from configure.ac; the HAVE_* are what its configure finds.
NGHTTP2     := deps/nghttp2/lib
NGHTTP2_SRC := $(wildcard $(NGHTTP2)/*.c)
NGHTTP2_OBJ := $(patsubst $(NGHTTP2)/%.c,$(ODIR)/nghttp2/%.o,$(NGHTTP2_SRC))
NGHTTP2_VER := $(ODIR)/nghttp2/nghttp2/nghttp2ver.h
CFLAGS      += -DNGHTTP2_STATICLIB -I$(NGHTTP2)/includes -I$(ODIR)/nghttp2
ifeq ($(TARGET), windows)
	NGHTTP2_DEFS := -DWIN32 -DHAVE_WINDOWS_H -DHAVE_GETTICKCOUNT64
else
	NGHTTP2_DEFS := -DHAVE_ARPA_INET_H -DHAVE_NETINET_IN_H -DHAVE_CLOCK_GETTIME -DHAVE_DECL_CLOCK_MONOTONIC=1
endif

OBJ  := $(patsubst %.c,$(ODIR)/%.o,$(SRC)) $(ODIR)/bytecode.o $(LLHTTP_OBJ) $(NGHTTP2_OBJ) $(WIN_OBJ)

LUAJIT_DIR := deps/LuaJIT/src

ifneq ($(WITH_LUAJIT),)
	CFLAGS     += -I$(WITH_LUAJIT)/include/luajit-2.1
	LDFLAGS    += -L$(WITH_LUAJIT)/lib
	LIBS       := -lluajit-5.1 $(LIBS)
	LUAJIT_DEP :=
	LUAJIT_BC   = $(WITH_LUAJIT)/bin/luajit -b $(CURDIR)/$< $(CURDIR)/$@
else
	CFLAGS     += -I$(LUAJIT_DIR)
	LIBS       := $(LUAJIT_DIR)/libluajit.a $(LIBS)
	LUAJIT_DEP := $(LUAJIT_DIR)/libluajit.a
	LUAJIT_BC   = cd $(LUAJIT_DIR) && ./luajit -b $(CURDIR)/$< $(CURDIR)/$@
endif

# Cross builds can't run the target luajit: point HOST_LUAJIT at a host
# LuaJIT 2.1 (same pointer size) and pass the cross settings to LuaJIT, e.g.
#   make CC=x86_64-w64-mingw32-gcc HOST_LUAJIT=/usr/bin/luajit \
#        LUAJIT_MAKEFLAGS="CC=gcc HOST_CC=gcc CROSS=x86_64-w64-mingw32- TARGET_SYS=Windows"
ifneq ($(HOST_LUAJIT),)
	# cd: an uninstalled luajit finds its jit.* modules relative to cwd
	LUAJIT_BC   = cd $(dir $(abspath $(HOST_LUAJIT))) && $(abspath $(HOST_LUAJIT)) -b $(CURDIR)/$< $(CURDIR)/$@
endif

ifneq ($(WITH_OPENSSL),)
	CFLAGS  += -I$(WITH_OPENSSL)/include
	LDFLAGS += -L$(WITH_OPENSSL)/lib
endif

# HTTP/3: ngtcp2 + nghttp3, built in only when OpenSSL >= 3.5 (ngtcp2's crypto
# backend uses OpenSSL 3.5's QUIC TLS API). HTTP3=0 or 1 overrides the check.
ifeq ($(origin HTTP3), undefined)
	HASH  := \#
	HTTP3 := $(shell printf '$(HASH)include <openssl/opensslv.h>\n$(HASH)if OPENSSL_VERSION_NUMBER < 0x30500000L\n$(HASH)error old\n$(HASH)endif\n' | \
	           $(CC) $(CFLAGS) -E -x c - >/dev/null 2>&1 && echo 1 || echo 0)
endif
ifeq ($(HTTP3),1)
	NGTCP2  := deps/ngtcp2
	NGHTTP3 := deps/nghttp3/lib
	H3_OBJ  := $(patsubst $(NGTCP2)/lib/%.c,$(ODIR)/h3/%.o,$(wildcard $(NGTCP2)/lib/*.c)) \
	           $(patsubst $(NGHTTP3)/%.c,$(ODIR)/h3/%.o,$(wildcard $(NGHTTP3)/*.c)) \
	           $(ODIR)/h3/crypto_shared.o $(ODIR)/h3/crypto_ossl.o
	H3_GEN  := $(ODIR)/h3/ngtcp2/version.h $(ODIR)/h3/nghttp3/version.h $(ODIR)/h3/sfparse/sfparse.h
	# -I, not -isystem: an installed ngtcp2 (Homebrew's, in /usr/local/include on Intel macOS)
	# must not shadow the vendored headers. Their headers warn under -std=c99 with clang
	# (a C11 typedef redefinition), hence -Wno-typedef-redefinition there.
	CFLAGS  := -I$(NGTCP2)/lib/includes -I$(NGTCP2)/crypto/includes -I$(NGHTTP3)/includes -I$(ODIR)/h3 \
	           $(CFLAGS) -DHAVE_HTTP3 -DNGTCP2_STATICLIB -DNGHTTP3_STATICLIB
	ifneq ($(findstring clang,$(shell $(CC) --version 2>/dev/null)),)
		CFLAGS += -Wno-typedef-redefinition
	endif
	OBJ     += $(H3_OBJ)
	# what their configure scripts find; WORDS_BIGENDIAN from the compiler
	H3_DEFS := $(NGHTTP2_DEFS) -DHAVE_UNISTD_H
	ifeq ($(shell echo __BYTE_ORDER__ | $(CC) -E -x c - 2>/dev/null | tail -1),4321)
		H3_DEFS += -DWORDS_BIGENDIAN
	endif
endif

all: $(BIN)

clean:
	$(RM) -r wperfk wperfk.exe $(ODIR)
	@$(MAKE) -C $(LUAJIT_DIR) clean

$(BIN): $(OBJ)
	@echo LINK $(BIN)
	@$(CC) $(LDFLAGS) -o $@ $^ $(LIBS)

# Every object depends on every header: struct layouts are shared across files.
$(OBJ): config.h Makefile $(LUAJIT_DEP) $(wildcard src/*.h) $(NGHTTP2_VER) $(H3_GEN) | $(ODIR)

$(ODIR):
	@mkdir -p $@

# Emit bytecode as C (not a host object file) so cross builds work.
$(ODIR)/bytecode.c: src/wrk.lua $(LUAJIT_DEP) | $(ODIR)
	@echo LUAJIT $<
	@$(SHELL) -c '$(LUAJIT_BC)'
	@printf 'const unsigned long luaJIT_BC_wrk_size = sizeof(luaJIT_BC_wrk);\n' >> $@

$(ODIR)/bytecode.o: $(ODIR)/bytecode.c
	@echo CC $<
	@$(CC) $(CFLAGS) -c -o $@ $<

$(ODIR)/%.o : %.c
	@echo CC $<
	@$(CC) $(CFLAGS) -c -o $@ $<

# Vendored third-party code: build quietly.
$(ODIR)/wepoll.o: deps/wepoll/wepoll.c | $(ODIR)
	@echo CC $<
	@$(CC) $(CFLAGS) -w -c -o $@ $<

$(ODIR)/llhttp_%.o: deps/llhttp/%.c deps/llhttp/llhttp.h | $(ODIR)
	@echo CC $<
	@$(CC) $(CFLAGS) -w -c -o $@ $<

$(ODIR)/llhttp.o: deps/llhttp/llhttp.c deps/llhttp/llhttp.h | $(ODIR)
	@echo CC $<
	@$(CC) $(CFLAGS) -w -c -o $@ $<

$(NGHTTP2)/includes/nghttp2/nghttp2ver.h.in deps/nghttp2/configure.ac:
	@echo "deps/nghttp2 missing: run git submodule update --init"; exit 1

# A version header from its autotools template: $(call version_h,template,configure.ac)
define version_h
	@mkdir -p $(dir $@)
	@v=$$(sed -n 's/^AC_INIT(\[[a-z0-9]*\], \[\([0-9.]*\)\].*/\1/p' $2); \
	 n=$$(echo $$v | awk -F. '{ printf "0x%02x%02x%02x", $$1, $$2, $$3 }'); \
	 sed -e "s/@PACKAGE_VERSION@/$$v/" -e "s/@PACKAGE_VERSION_NUM@/$$n/" $1 > $@
endef

$(NGHTTP2_VER): $(NGHTTP2)/includes/nghttp2/nghttp2ver.h.in deps/nghttp2/configure.ac
	$(call version_h,$<,deps/nghttp2/configure.ac)

$(ODIR)/nghttp2/%.o: $(NGHTTP2)/%.c $(NGHTTP2_VER)
	@echo CC $<
	@$(CC) $(CFLAGS) $(NGHTTP2_DEFS) -DBUILDING_NGHTTP2 -w -c -o $@ $<

# HTTP/3 sources (HTTP3=1)
ifeq ($(HTTP3),1)
$(NGTCP2)/lib/includes/ngtcp2/version.h.in $(NGHTTP3)/includes/nghttp3/version.h.in:
	@echo "$@ missing: run git submodule update --init"; exit 1
endif

$(ODIR)/h3/ngtcp2/version.h: $(NGTCP2)/lib/includes/ngtcp2/version.h.in $(NGTCP2)/configure.ac
	$(call version_h,$<,$(NGTCP2)/configure.ac)

$(ODIR)/h3/nghttp3/version.h: $(NGHTTP3)/includes/nghttp3/version.h.in deps/nghttp3/configure.ac
	$(call version_h,$<,deps/nghttp3/configure.ac)

# nghttp3 pins the same sfparse that nghttp2 vendors (identical files): reuse
# it instead of a nested submodule (deps/nghttp3/lib/sfparse).
$(ODIR)/h3/sfparse/sfparse.h: $(NGHTTP2)/sfparse.h
	@mkdir -p $(dir $@)
	@cp $< $@

$(ODIR)/h3/%.o: $(NGTCP2)/lib/%.c $(H3_GEN)
	@echo CC $<
	@$(CC) $(CFLAGS) $(H3_DEFS) -DBUILDING_NGTCP2 -w -c -o $@ $<

$(ODIR)/h3/%.o: $(NGHTTP3)/%.c $(H3_GEN)
	@echo CC $<
	@$(CC) $(CFLAGS) $(H3_DEFS) -DBUILDING_NGHTTP3 -w -c -o $@ $<

$(ODIR)/h3/crypto_%.o: $(NGTCP2)/crypto/%.c $(H3_GEN)
	@echo CC $<
	@$(CC) $(CFLAGS) $(H3_DEFS) -DBUILDING_NGTCP2 -I$(NGTCP2)/lib -I$(NGTCP2)/crypto -w -c -o $@ $<

$(ODIR)/h3/crypto_ossl.o: $(NGTCP2)/crypto/ossl/ossl.c $(H3_GEN)
	@echo CC $<
	@$(CC) $(CFLAGS) $(H3_DEFS) -DBUILDING_NGTCP2 -I$(NGTCP2)/lib -I$(NGTCP2)/crypto -w -c -o $@ $<

# Unit tests (wrk.c is compiled into the test, so link every other object).
UNIT_BIN := $(ODIR)/unit$(EXE)
UNIT_OBJ := $(filter-out $(ODIR)/wrk.o,$(OBJ))

$(UNIT_BIN): tests/unit.c src/wrk.c $(UNIT_OBJ)
	@echo LINK $@
	@$(CC) $(CFLAGS) $(LDFLAGS) -o $@ tests/unit.c $(UNIT_OBJ) $(LIBS)

check: $(UNIT_BIN)
	@d=$$(mktemp -d) && ./$(UNIT_BIN) $$d 2>$$d/stderr.log; rc=$$?; \
	 [ $$rc -eq 0 ] || cat $$d/stderr.log; rm -rf $$d; exit $$rc

# libFuzzer targets (clang). The code under test is compiled into each target
# so it is instrumented; run them with tests/fuzz.sh.
FUZZ_CC      ?= clang
FUZZ_FLAGS   ?= -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined
FUZZ_TARGETS := threshold args hist targets intervals hreq
FUZZ_OBJ     := $(filter-out $(ODIR)/wrk.o $(ODIR)/thresholds.o $(ODIR)/units.o $(ODIR)/stages.o $(ODIR)/intervals.o $(ODIR)/hreq.o,$(OBJ))

fuzz: $(FUZZ_OBJ)
	@for t in $(FUZZ_TARGETS); do \
	  echo FUZZ $(ODIR)/fuzz-$$t; \
	  $(FUZZ_CC) $(CFLAGS) $(FUZZ_FLAGS) -DFUZZ_TARGET=FUZZ_$$t $(LDFLAGS) -o $(ODIR)/fuzz-$$t \
	    tests/fuzz.c $(FUZZ_OBJ) $(LIBS) || exit 1; \
	done

$(LUAJIT_DIR)/libluajit.a:
	@echo Building LuaJIT...
	@test -f $(LUAJIT_DIR)/Makefile || { echo "deps/LuaJIT missing: run git submodule update --init"; exit 1; }
	@$(MAKE) -C $(LUAJIT_DIR) BUILDMODE=static $(LUAJIT_MAKEFLAGS)

.PHONY: all clean check fuzz
.SUFFIXES:
.SUFFIXES: .c .o .lua

vpath %.c   src
vpath %.h   src
vpath %.lua scripts
