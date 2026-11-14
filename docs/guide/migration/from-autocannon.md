---
title: From autocannon
sidebar_position: 4
description: Mapping autocannon's options to wperfk - connections, pipelining, request counts, warm-up, bailout and JSON output.
---

# From autocannon

wperfk adopted autocannon's most useful options, so most command lines translate one to one. The difference underneath: autocannon runs on Node.js, one JavaScript event loop per worker, and becomes CPU-bound on fast servers; wperfk's threads are C event loops, with Lua only where you script.

## Command lines

| autocannon | wperfk |
|---|---|
| `autocannon -c 100 -d 30 http://host/` | `wperfk -c100 -d30s http://host/` |
| `-p 10` (pipelining) | `-p 10` |
| `-a 10000` (amount) | `-n 10000` |
| `-R 2000` (overall rate) | `-R 2000`, with corrected latency |
| `-w 4` (workers) | `-t4` |
| `-m POST -b '{"a":1}' -H 'Content-Type: application/json'` | `-m POST --body '{"a":1}' -H 'Content-Type: application/json'` |
| `--warmup [ -c 1 -d 5 ]` | `--warmup 5s` (same connections; excluded from every result) |
| `-B 100` (bailout) | `--bailout 100` (exit code 2) |
| `-j` (JSON) | `--json` |
| `-t 5` (timeout, s) | `--timeout 5s` |
| `--expectBody`, non-2xx checks | `--expect-body`, `--expect-status 2xx` (exit code 3) |
| `--renderStatusCodes` | `--status-codes` |
| `-S` (socket path) | `--unix-socket PATH` |
| `--cert`, `--key`, `--ca` | `--cert`, `--key`, `--cacert` |
| `--servername` | `--sni` |
| Requests array in the API | `--targets` file, or a Lua `request()` |

## Things that work differently

- **Latency in rate mode is corrected** for coordinated omission: a delayed request is measured from when it was due. autocannon's rate option limits sending, and measures from the actual send. Expect wperfk's tail percentiles to be higher when the server stalls, and closer to what users see.
- **Durations take units**: `-d30s`, `-d2m`. A bare number is seconds.
- **Scripting is Lua**, per thread: `request()` builds each request and `response()` sees each answer. Setup that autocannon does in JavaScript (a login, unique ids) has examples in `scripts/` ([Lua scripts](../../how-to/lua-scripts.md)).
- **No library API**: wperfk is a command-line tool. Its JSON output and exit codes are the integration points.
