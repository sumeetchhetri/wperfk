---
title: Unix sockets
sidebar_position: 15
description: Load a server listening on a Unix domain socket, over HTTP/1.1 or h2c.
---

# Unix sockets

```bash
wperfk -t2 -c32 -d30s --unix-socket /run/app/app.sock http://localhost/api/health
wperfk -t2 -c8 -p 32 -d30s --h2c --unix-socket /run/app/app.sock http://localhost/
```

`--unix-socket PATH` connects to the socket instead of resolving the URL's host. The URL still sets the `Host` header, the path, and the scheme (as with curl), so write the URL the application expects to see.

- Works with HTTP/1.1 (pipelining included) and `--h2c`. Not with `--http3` (QUIC is UDP), and `--source-ip` does not apply.
- With `--targets`, every target must be on one origin: the socket.

A Unix socket removes the TCP stack from the measurement: useful to see the application's own cost, for example behind a local reverse proxy.

On Windows, `--unix-socket` uses AF_UNIX sockets (Windows 10 1803 and later). Named pipes are not supported.
