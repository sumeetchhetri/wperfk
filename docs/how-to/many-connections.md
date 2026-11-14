---
title: Many connections
sidebar_position: 14
description: Open tens of thousands of connections from one machine - file descriptors, ephemeral ports, --source-ip, and Windows settings.
---

# Many connections

wperfk's memory per connection is small (18 MB peak RSS at 2000 connections in its benchmarks), so the limits you meet first are the operating system's.

## 1. File descriptors

Each connection is a file descriptor. The default limit is often 1024:

```bash
ulimit -n 65536        # this shell; raise the hard limit in /etc/security/limits.conf or with systemd if needed
wperfk -t8 -c20000 -d2m URL
```

On macOS, `ulimit -n` is capped by `launchctl limit maxfiles`.

## 2. Ephemeral ports

Each connection from one local address to one server address and port needs its own local port. The usable range is about 28k ports on Linux by default (`net.ipv4.ip_local_port_range`, often 32768–60999), and about 16k on Windows and macOS. Widen it, or use more local addresses:

```bash
sudo sysctl -w net.ipv4.ip_local_port_range="1024 65535"            # Linux
netsh int ipv4 set dynamicport tcp start=10000 num=55535             # Windows (as administrator)
```

```bash
wperfk -t8 -c100000 --source-ip 10.0.0.11,10.0.0.12,10.0.0.13,10.0.0.14 -d5m URL
```

`--source-ip` binds new connections to the listed local addresses, round-robin. Each connection uses an address of the target's family (IPv4 or IPv6). On Linux, wperfk sets `IP_BIND_ADDRESS_NO_PORT`, so the port is chosen per destination and one source address can carry more than 64k connections to different servers. `--source-ip` does not apply to `--unix-socket`.

Closed connections linger in `TIME_WAIT` on the side that closed first. With `--no-keepalive` the client closes every connection, and ports run out quickly; on Linux, `net.ipv4.tcp_tw_reuse=1` lets new connections reuse them.

## 3. Opening the connections

- **Plain `-R`** opens each thread's connections 5 ms apart: 10,000 connections on 8 threads take about 6 seconds. Add `--warmup` to keep that out of the results, or use `--stages`, which opens them at once and spreads the requests instead.
- **Closed loop** opens all connections at once.
- **Connection stages** (`--stages 2m:20000c,…`) open them along a ramp, which is gentler on the server's accept queue.

Connect time is in `connect` (`--json`) and the `Connect:` line with `--latency`. Refused or failed connects count in `errors.connect`.

## 4. The server side

A server accepting tens of thousands of connections needs its own limits raised: its file descriptor limit, its listen backlog (`net.core.somaxconn`), and whatever its framework caps. If `errors.connect` grows or connect times jump, look there.

## Many connections, little load

In rate mode, connections and rate are independent: `-c 50000 -R 1000` holds 50,000 mostly idle connections and sends 1000 req/s spread over them, as a fleet of clients with keep-alive would. Idle connections never time out on wperfk's side; the server may close them, which counts as a reconnect.
