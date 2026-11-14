---
title: Build from source
sidebar_position: 20
description: Build wperfk on Linux, macOS, FreeBSD and Windows, with or without HTTP/3, static or dynamic, and run its tests.
---

# Build from source

## Linux, macOS, FreeBSD

```bash
git clone https://github.com/sumeetchhetri/wperfk
cd wperfk
git submodule update --init   # not --recursive: the dependencies' own submodules are not needed
make
./wperfk -v
```

You need a C compiler, `make`, and OpenSSL 3 headers: `libssl-dev` on Debian and Ubuntu, `openssl-devel` on Fedora, `brew install openssl@3` on macOS (found automatically), the `openssl` package on FreeBSD. LuaJIT, llhttp, nghttp2, ngtcp2, nghttp3 and wepoll are pinned submodules under `deps/`, built by the Makefile with no cmake or autotools.

| Option | Effect |
|---|---|
| `make WITH_OPENSSL=/prefix` | Use the OpenSSL installed at `/prefix`. 3.5 or later adds HTTP/3 |
| `make HTTP3=0` | Build without HTTP/3 even with OpenSSL 3.5 (`HTTP3=1` forces it on, skipping the version check) |
| `make WITH_LUAJIT=/prefix` | Use an installed LuaJIT 2.1 instead of the submodule |
| `make STATIC=1 VERSION=x.y` | Release-style static build (use Alpine/musl on Linux) |

`wperfk -v` prints the protocols the binary speaks.

## HTTP/3

HTTP/3 needs OpenSSL 3.5 or later at build time (its QUIC API). Many distributions still ship 3.0; build 3.5 into a prefix and point the build at it:

```bash
tools/build-openssl.sh /opt/openssl-3.5      # or any OpenSSL >= 3.5 install
make WITH_OPENSSL=/opt/openssl-3.5
./wperfk -v                                  # Protocols: HTTP/1.1, HTTP/2, HTTP/3
```

## Windows

Build in an [MSYS2](https://www.msys2.org) UCRT64 shell (CLANGARM64 on ARM64):

```bash
pacman -S --needed make git zip mingw-w64-ucrt-x86_64-toolchain mingw-w64-ucrt-x86_64-openssl
make STATIC=1                    # produces wperfk.exe; on CLANGARM64: make STATIC=1 CC=clang
```

Cross-compiling for Windows from Linux with MinGW-w64 needs a host LuaJIT 2.1 for the embedded bytecode:

```bash
make STATIC=1 CC=x86_64-w64-mingw32-gcc-posix WITH_OPENSSL=/path/to/mingw/openssl \
     HOST_LUAJIT=/path/to/host/luajit \
     LUAJIT_MAKEFLAGS="CC=gcc HOST_CC=gcc CROSS=x86_64-w64-mingw32- TARGET_SYS=Windows"
```

## Tests

```bash
make check                      # unit tests: parsers, thresholds, histogram files, targets/HAR, stages, timers
tests/smoke.sh ./wperfk         # end to end: HTTP, HTTPS, mTLS, every script in scripts/, the CO correction,
                                # HTTP/2 (pip install h2) and HTTP/3 (pip install aioquic) when built in
make fuzz && tests/fuzz.sh 60   # libFuzzer + ASan/UBSan on every input parser (needs clang)
```

`WPK_PORT_OFFSET=1000 tests/smoke.sh ./wperfk` moves the smoke test's servers to other ports, so two suites can run on one machine.

## Releases

Tagging `v<version>` runs the release workflow: static builds for every platform, a smoke test per binary, checksums and build-provenance attestations, then a draft release that is published only after every archive passes `tools/verify-release.sh` on a clean runner of its own platform. Running the workflow by hand from the Actions tab is a dry run that publishes nothing. See [Platforms and release assets](../reference/platforms.md).
