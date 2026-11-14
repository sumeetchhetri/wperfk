---
title: TLS, mutual TLS and name overrides
sidebar_position: 13
description: Verify certificates, present a client certificate, set SNI, and point a host name at a test address with --resolve.
---

# TLS, mutual TLS and name overrides

wperfk uses OpenSSL 3 for `https://` URLs. By default, as in wrk, it **does not verify** the server's certificate: load tests often hit staging hosts with self-signed or internal certificates, and verification failures would only get in the way. Turn it on when you need to.

## Verify the server

```bash
wperfk --verify https://api.example.com/                  # system trust store
wperfk --cacert internal-ca.pem https://api.internal/      # your CA; implies --verify
```

`--verify` checks the certificate chain and the host name. Without `--cacert` it uses the system CA bundle on Linux, macOS and FreeBSD, and the Windows certificate store on Windows. A failed verification is a connect error.

## Mutual TLS

```bash
wperfk --cert client.pem --key client-key.pem https://mtls.example.com/
```

Both files are PEM. With TLS 1.3, a server that rejects the client certificate does so after the handshake, so the rejection shows up as read errors rather than connect errors.

## Server name (SNI)

```bash
wperfk --sni api.example.com https://10.0.0.5/
```

`--sni` sets the name sent in the TLS handshake and checked by `--verify`; by default it is the URL's host. With [several origins](multiple-origins.md), it applies to the URL's origin only.

## Point a name at another address

```bash
wperfk --resolve api.example.com:443:10.0.0.5 https://api.example.com/
```

curl's syntax: connect to `10.0.0.5` for `api.example.com` port 443, while `Host`, SNI and verification keep the name. Repeatable, one per host and port. Use it to test one backend behind a DNS name, or a new deployment before the DNS switch.

## TLS cost in the results

- `tls_handshakes` and `tls` in `--json`, and the `TLS:` line with `--latency`: handshake count and time, one sample per connection.
- Keep-alive connections handshake once. To measure handshakes under load, use `--no-keepalive`: every request opens a connection and handshakes.
- `bytes` counts bytes after decryption.

## HTTP/2 and HTTP/3

`--http2` negotiates `h2` with ALPN on the same TLS connection. `--http3` uses TLS 1.3 inside QUIC; the same options (`--verify`, `--cacert`, `--cert`, `--key`, `--sni`) apply.
