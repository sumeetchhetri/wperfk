---
title: Install
sidebar_position: 2
description: Download a static wperfk binary for Linux, macOS, Windows or FreeBSD, verify it, or build it from source.
---

# Install

wperfk is one static binary with no runtime dependencies. Pick one of these.

## Download a release

Every release on [GitHub Releases](https://github.com/sumeetchhetri/wperfk/releases) has an archive per platform, named `wperfk_<version>_<os>_<arch>.tar.gz` (`.zip` on Windows), with the binary, LICENSE, NOTICE and README at its root:

| Platform | Archive | Runs on |
|---|---|---|
| Linux x86-64 / ARM64 | `wperfk_<version>_linux_amd64.tar.gz`, `..._linux_arm64.tar.gz` | Any distribution, glibc or musl (fully static) |
| macOS, Intel and Apple Silicon | `wperfk_<version>_darwin_universal.tar.gz` (or `_amd64`, `_arm64`) | macOS 11 Big Sur and later |
| Windows x64 / ARM64 | `wperfk_<version>_windows_amd64.zip`, `..._windows_arm64.zip` | Windows 10 / Server 2016 and later |
| FreeBSD x86-64 | `wperfk_<version>_freebsd_amd64.tar.gz` | FreeBSD 14 and later (tier 2) |

Linux or macOS:

```bash
curl -fLO https://github.com/sumeetchhetri/wperfk/releases/download/v0.1-alpha/wperfk_0.1-alpha_linux_amd64.tar.gz
tar -xzf wperfk_0.1-alpha_linux_amd64.tar.gz
sudo install wperfk /usr/local/bin/    # or anywhere on your PATH
wperfk -v
```

Windows (PowerShell):

```powershell
Invoke-WebRequest https://github.com/sumeetchhetri/wperfk/releases/download/v0.1-alpha/wperfk_0.1-alpha_windows_amd64.zip -OutFile wperfk.zip
Expand-Archive wperfk.zip -DestinationPath wperfk
.\wperfk\wperfk.exe -v
```

The [Downloads page](https://sumeetchhetri.github.io/wperfk/downloads) links the current release's archives. What each platform build contains is in [Platforms and release assets](../../reference/platforms.md).

### Verify the download

Each release has `wperfk_<version>_checksums.txt` (one `sha256  filename` line per archive) and a GitHub build-provenance attestation for every archive:

```bash
sha256sum -c --ignore-missing wperfk_0.1-alpha_checksums.txt
gh attestation verify wperfk_0.1-alpha_linux_amd64.tar.gz --repo sumeetchhetri/wperfk
```

## Package managers

From the first stable release, wperfk is also published to:

```bash
# macOS and Linux (Homebrew)
brew tap sumeetchhetri/wperfk https://github.com/sumeetchhetri/wperfk
brew install wperfk

# Windows (Scoop)
scoop bucket add wperfk https://github.com/sumeetchhetri/wperfk
scoop install wperfk

# Windows (winget), once the package is accepted into winget-pkgs
winget install SumeetChhetri.wperfk
```

## Build from source

```bash
git clone https://github.com/sumeetchhetri/wperfk
cd wperfk
git submodule update --init
make            # Linux: needs libssl-dev; macOS: brew install openssl@3
./wperfk -v
```

[Build from source](../../how-to/build-from-source.md) covers static builds, HTTP/3, Windows and cross-compiling.

## Check what you have

```text
$ wperfk -v
wperfk 0.1.0-dev [epoll]
Protocols: HTTP/1.1, HTTP/2 (built without HTTP/3)
```

The first line names the event loop backend (`epoll` on Linux, `kqueue` on macOS and FreeBSD, `wepoll` on Windows). The second lists the protocols this build speaks: HTTP/3 is built in when the OpenSSL used at build time is 3.5 or later, as it is in every release binary except FreeBSD's.

Next: [run a first test](first-run.md).
