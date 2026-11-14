---
title: Lua scripts
sidebar_position: 9
description: Dynamic requests, logins and tokens, unique ids, think time and custom reports with wperfk's Lua API, with the cost of each hook.
---

# Lua scripts

When options and target files are not enough, a Lua script builds requests, reads responses and writes reports. wperfk runs LuaJIT 2.1 and keeps wrk's API, so wrk and wrk2 scripts work unchanged. The full API is in the [Lua API reference](../reference/lua-api.md); this page shows the common jobs. Every example here is in the repository's [`scripts/`](../../scripts/) folder or runs as shown.

```bash
wperfk -t4 -c100 -d30s -s script.lua https://api.example.com
wperfk -t4 -c100 -d30s -s script.lua https://api.example.com -- arg1 arg2   # arguments for init(args)
```

## How scripts run

Each thread has its **own Lua state**: globals are per thread, never shared, so no locks are needed. A separate main state runs `setup()` (once per thread, before they start) and `done()` (once, after the run). The hooks, all optional:

| Hook | Runs | Use it to |
|---|---|---|
| `setup(thread)` | Main state, once per thread | Pass values to a thread (`thread:set`), pick its address |
| `init(args)` | Each thread, once | Read arguments, pre-build requests |
| `request()` | Each thread, per request | Return the request to send (a string) |
| `response(status, headers, body)` | Each thread, per response | Read responses: tokens, checks, counters |
| `delay()` | Each thread, per request | Return a think time in ms before the next request |
| `done(summary, latency, requests)` | Main state, once | Print a custom report |

**Cost:** `request()` and `response()` run for every request. A script without `request()` sends a pre-built static request at C speed. Defining `response()` makes wperfk parse every response's headers and body for Lua. Build what you can in `init()` and keep per-request work small. In wperfk's benchmarks a minimal `request()` costs about 19% more client CPU per request than a static request.

## Set method, body and headers

No script needed: `-m POST --body '...' -H 'Content-Type: ...'` (or `--body-file`). The script way, as in `scripts/post.lua`:

```lua
wrk.method = "POST"
wrk.body   = '{"name":"demo"}'
wrk.headers["Content-Type"] = "application/json"
```

## A different request each time

```lua
-- adapted from scripts/counter.lua: a new path and header per request
counter = 0
request = function()
   counter = counter + 1
   return wrk.format(nil, "/items/" .. counter, { ["X-Counter"] = tostring(counter) })
end
```

`wrk.format(method, path, headers, body)` builds an HTTP/1.1 request string; anything `nil` comes from the `wrk` table (the URL, `-m`, `-H`, `--body`). The same string works over HTTP/2 and HTTP/3: wperfk converts it.

For a fixed mix of requests, a [targets file](targets-and-har.md) is faster and gives statistics per request.

## Log in once, reuse the token

```lua
-- scripts/login-token.lua
local token = nil

request = function()
   if not token then
      return wrk.format("POST", "/login", { ["Content-Type"] = "application/json" },
                        '{"user":"demo","password":"demo"}')
   end
   return wrk.format("GET", "/profile", { ["Authorization"] = "Bearer " .. token })
end

response = function(status, headers, body)
   if not token and status == 200 then
      token = body:match('"token"%s*:%s*"([^"]+)"')
   end
end
```

Each thread logs in on its first request and reuses the token. Connections that send before the first login response arrives log in too.

## Unique ids

```lua
-- adapted from scripts/unique-id.lua: ids distinct per thread and per run
local counter, prefix = 0
init = function(args)
   prefix = string.format("%.0f-%s", wrk.time_us(), tostring(wrk.thread):match("0x%x+") or "t")
end
request = function()
   counter = counter + 1
   return wrk.format("POST", nil, { ["Content-Type"] = "application/json" },
                     string.format('{"id":"%s-%d"}', prefix, counter))
end
```

## Think time

```lua
delay = function()
   return math.random(50, 150)   -- milliseconds before this connection's next request
end
```

`delay()` paces a closed loop like users who pause between clicks. In rate mode the schedule already sets the pace.

## Pass data between setup and threads

```lua
-- adapted from scripts/setup.lua
local counter, threads = 1, {}

function setup(thread)
   thread:set("id", counter)     -- becomes the global id in that thread
   table.insert(threads, thread)
   counter = counter + 1
end

function init(args)
   requests, responses = 0, 0
end

function response() responses = responses + 1 end

function done(summary, latency, requests)
   for _, t in ipairs(threads) do
      io.write(string.format("thread %d made %d responses\n", t:get("id"), t:get("responses")))
   end
end
```

Only booleans, nil, numbers, strings and tables of them cross between states with `get` and `set`.

## A custom report

```lua
-- adapted from scripts/report.lua: percentiles as CSV
done = function(summary, latency, requests)
   for _, p in pairs({ 50, 90, 99, 99.999 }) do
      io.write(string.format("%g%%,%d\n", p, latency:percentile(p)))
   end
end
```

`summary` has `duration` (µs), `requests`, `bytes` and `errors` (`connect`, `read`, `write`, `status`, `timeout`, `mismatch`, `reset`). `latency` is in µs: `latency.min`, `.max`, `.mean`, `.stdev`, `latency:percentile(p)` or `latency(p)`. For anything a tool reads, prefer `--json`.

## Stop a thread

```lua
-- scripts/stop.lua: stop each thread after 100 responses
local counter = 1
function response()
   if counter == 100 then wrk.thread:stop() end
   counter = counter + 1
end
```

## Output and --json

With `--json`, Lua `print` and `io.write` go to stderr, so stdout stays valid JSON.

## Pipelining from a script

`-p N` calls `request()` N times per batch and writes the batch at once. A `request()` that returns several requests in one string (wrk's old trick, `scripts/pipeline.lua`) keeps its own batch, and `-p` is ignored with a warning.
