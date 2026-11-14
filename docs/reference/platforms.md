---
title: Platforms and release assets
sidebar_position: 11
description: Supported operating systems and architectures, how each release binary is built, and what each release publishes.
---

# Platforms and release assets

## Release assets

Each `v<version>` tag publishes:

| Asset | Contents |
|---|---|
| `wperfk_<version>_<os>_<arch>.tar.gz` (`.zip` for Windows) | The binary, LICENSE, NOTICE and README at the archive root. `os`: `linux`, `darwin`, `windows`; `arch`: `amd64`, `arm64` |
| `wperfk_<version>_darwin_universal.tar.gz` | One macOS binary for Intel and Apple Silicon |
| `wperfk_<version>_freebsd_amd64.tar.gz` | Tier 2: published when the FreeBSD build passes; never blocks a release |
| `wperfk_<version>_checksums.txt` | One `sha256  filename` line per archive (`sha256sum -c` format) |
| Build-provenance attestations | One per archive, verifiable with `gh attestation verify FILE --repo sumeetchhetri/wperfk` |

## Builds

| Platform | Linking | Runs on | HTTP/3 |
|---|---|---|---|
| Linux amd64, arm64 | Fully static (musl; Alpine's OpenSSL 3.5) | Any distribution, glibc or musl | Yes |
| macOS amd64, arm64, universal | OpenSSL 3.5 LTS built from source and linked statically | macOS 11 Big Sur and later | Yes |
| Windows amd64, arm64 | Fully static (MinGW, UCRT; MSYS2's OpenSSL) | Windows 10 / Server 2016 and later; system DLLs only | Yes |
| FreeBSD amd64 | Fully static (the `openssl` package, 3.5) | FreeBSD 14 and later | Yes, if that package installs; not checked |

Every binary is stripped and smoke-tested before it is packaged. A release stays a draft until every archive passes `tools/verify-release.sh` on a clean runner of its own platform: checksum, version, static linking (or, on macOS, only system dylibs and the minimum OS version), HTTP/3 present, and a real load run.

## Event loops

| OS | Backend |
|---|---|
| Linux | epoll (`epoll_pwait2` on 5.11+, for microsecond timers) |
| macOS, FreeBSD | kqueue |
| illumos / Solaris (from source) | event ports |
| Windows | wepoll (the AFD interface, as libuv uses) |

`wperfk -v` prints the backend in use.

## Limits by platform

- **Architectures** follow LuaJIT: x86/x64, arm64, ppc, mips. riscv64 is not supported yet; a PUC Lua 5.1 build is planned, on which scripts using `ffi` won't run.
- **Windows**: lower throughput than Linux on the same hardware; output uses CRLF line endings (`--json` included); `--unix-socket` uses AF_UNIX (Windows 10 1803+), and named pipes are not supported.
- **Timer precision** in rate mode is about 0.1 ms on Linux 5.11+, macOS and FreeBSD; elsewhere wperfk waits in whole milliseconds and polls the last 0.1 ms ([Scheduling](../guide/concepts/scheduling.md#how-precisely-requests-go-out)).
