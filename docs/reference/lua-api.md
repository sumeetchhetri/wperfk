---
title: Lua API
sidebar_position: 6
description: The complete Lua scripting API - the wrk table, hooks, thread objects and statistics objects - compatible with wrk and wrk2.
---

# Lua API

Scripts run on LuaJIT 2.1 (Lua 5.1 syntax, with LuaJIT's `ffi` and `bit` libraries). The API is wrk's and wrk2's, so their scripts run unchanged. Load a script with `-s FILE`; arguments after `--` on the command line go to `init(args)`.

## Lua states

- **One state per thread** runs `init`, `request`, `response` and `delay`. Globals are per thread: there is no shared state and no locking.
- **A main state** runs the script once first, then `setup` (once per thread, before the threads start) and `done` (once, at the end). It does not take part in sending requests.

## The `wrk` table

| Field | Meaning |
|---|---|
| `wrk.scheme`, `wrk.host`, `wrk.port` | From the URL (`port` is `nil` when the URL has none) |
| `wrk.method` | Default method: `-m`, else `"GET"` |
| `wrk.path` | The URL's path and query |
| `wrk.headers` | Default headers: `-H` and `Host` (a table, `name → value`) |
| `wrk.body` | Default body: `--body` / `--body-file`, else `nil` |
| `wrk.thread` | In a thread's state: this thread's [thread object](#thread-objects) |

Setting these in the script's top level or in `init` changes the default request, as in wrk:

```lua
wrk.method = "POST"
wrk.body   = '{"name":"demo"}'
wrk.headers["Content-Type"] = "application/json"
```

## Functions

### `wrk.format(method, path, headers, body)`

Returns an HTTP/1.1 request string. Any argument that is `nil` comes from the `wrk` table (`headers` replaces the default headers as a whole; `Host` is always added). `Content-Length` is set from the body. Over HTTP/2 and HTTP/3, wperfk converts the string to frames.

```lua
local req = wrk.format("POST", "/orders", { ["Content-Type"] = "application/json" }, '{"qty":1}')
```

### `wrk.lookup(host, service)`

Returns a table of the addresses `host` and `service` (a port or a service name) resolve to, as `getaddrinfo()` does. Each is an address userdata that prints as `ip:port`.

### `wrk.connect(addr)`

Returns `true` if a TCP connection to `addr` (from `wrk.lookup`) can be opened, else `false`.

### `wrk.time_us()`

Wall-clock time in microseconds since the Unix epoch, as a number.

## Hooks

All are optional globals.

### `setup(thread)`

Called in the main state for each thread, after the target address has been resolved and before the threads start. `thread` is a [thread object](#thread-objects).

### `init(args)`

Called once in each thread's state when the thread starts. `args` is a table of the command-line arguments after `--`.

### `request()`

Called for each request; returns the request string to send (usually from `wrk.format`). If `request` is not defined, wperfk sends the default request, built once. With `-p N`, it is called N times per batch. A string holding several requests is sent as one batch (wrk's pipelining idiom); `-p` is then ignored with a warning. Not allowed with `--targets`.

### `response(status, headers, body)`

Called for each response with the status code (number), the headers (a table; lowercase names over HTTP/2 and HTTP/3, trailers included) and the body (string). If `response` is not defined after `init`, wperfk does not collect headers and bodies for Lua, which is much cheaper.

### `delay()`

Called before each request; returns the number of milliseconds to wait before sending it. Use it for think time in a closed loop.

### `done(summary, latency, requests)`

Called once in the main state after the run.

`summary`:

```lua
summary = {
  duration = N,   -- measured run time, µs
  requests = N,   -- completed responses
  bytes    = N,   -- bytes read
  errors   = {
    connect = N, read = N, write = N, status = N, timeout = N,
    mismatch = N, -- --expect-status / --expect-body failures
    reset   = N,  -- HTTP/2 and HTTP/3 streams reset by the server
  },
}
```

`latency` (µs) and `requests` (per-thread requests per second, sampled during the run) are [statistics objects](#statistics-objects).

## Thread objects

| Member | Meaning |
|---|---|
| `thread.addr` | Get or set the thread's server address (an address from `wrk.lookup`) |
| `thread:get(name)` | The value of global `name` in the thread's state |
| `thread:set(name, value)` | Set global `name` in the thread's state |
| `thread:stop()` | Stop the thread (only while it is running, e.g. from `response`) |

Only booleans, `nil`, numbers, strings, and tables of these can be passed with `get` and `set`. In a thread's own state, `wrk.thread` is its thread object, so `wrk.thread:stop()` stops the current thread.

## Statistics objects

| Member | Meaning |
|---|---|
| `s.min`, `s.max`, `s.mean`, `s.stdev` | Minimum, maximum, mean and standard deviation |
| `s:percentile(p)` | The value at percentile `p` (0–100), e.g. `latency:percentile(99.9)` |
| `s(p)` | Same as `s:percentile(p)` |
| `s[i]` | The *i*-th value in order (by sample count) |
| `#s` | The number of samples |

The `latency` object is the run's reported latency histogram: corrected in rate mode.

## Output

`print` and `io.write` go to stdout, or to stderr with `--json` so stdout stays valid JSON. Write to `io.stderr` for messages that should never mix with results.

## Examples

The repository's [`scripts/`](../../scripts/) folder has runnable examples: `post.lua`, `counter.lua`, `auth.lua`, `login-token.lua`, `unique-id.lua`, `pipeline.lua`, `setup.lua`, `addr.lua`, `stop.lua`, `report.lua`. [Lua scripts](../how-to/lua-scripts.md) walks through the common jobs.
