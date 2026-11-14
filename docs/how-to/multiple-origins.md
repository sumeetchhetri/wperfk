---
title: Targets on several origins
sidebar_position: 8
description: Load an API, an auth service and a CDN in one run from one targets file, and control how connections are shared between them.
---

# Targets on several origins

A real session touches several hosts: the API, an auth service, a CDN. A targets file (or HAR) may span any number of **origins** (scheme, host and port; http and https mixed), and wperfk loads them all in one run.

```text
GET https://api.example.com/v1/orders

GET https://api.example.com/v1/users/42

POST https://auth.example.com/token
Content-Type: application/x-www-form-urlencoded
@token-form.txt

GET https://cdn.example.com/app.js
```

```bash
wperfk -t2 -c40 -d1m -R 2000 --targets session.txt --latency
```

## How connections are shared

- **Each connection serves one origin**, and cycles through that origin's targets.
- **Connections are split in proportion to targets per origin**: above, api has 2 of 4 targets and gets about half the connections (largest remainder, at least one per origin, so `-c` must be at least the number of origins). They are interleaved across threads.
- **In rate mode** each origin gets exactly its connections' share of the rate, so every target is sent about equally often, as with a single-origin file.
- **In a closed loop** a slower origin completes fewer requests than its share: its connections wait longer.
- **With connection `--stages`**, connections open in that interleaved order, so while fewer are open than there are origins, some origins get none.

The report prints the origins and their connections (`3 origins: https://api.example.com:443 (20 conns), …`), and `--json` lists them in `origins`: `origin`, `targets`, `connections`.

To give an origin more traffic, give it more targets: repeat its blocks.

## Names, addresses and TLS

- **Host header**: each origin gets its own. The URL's origin (the URL argument, else the first target's) keeps the URL's or `-H` `Host`.
- **DNS**: each origin is resolved on its own. `--resolve host:port:addr` is repeatable, one per origin, to point names at test addresses:

  ```bash
  wperfk --targets session.txt --resolve api.example.com:443:10.0.0.5 --resolve auth.example.com:443:10.0.0.6 ...
  ```

- **TLS**: each origin's server name is its host. `--sni` applies to the URL's origin only; `--verify`, `--cacert`, `--cert`/`--key` apply to all.
- `--source-ip` applies to every origin. `--unix-socket` allows one origin.
- Protocol options (`--http2`, `--h2c`, `--http3`) apply to every connection, so every origin must speak that protocol.
