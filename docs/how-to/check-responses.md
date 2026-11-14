---
title: Check responses
sidebar_position: 6
description: Count wrong status codes and bodies as errors with --expect-status and --expect-body, see status codes, and stop a broken run early.
---

# Check responses

A fast error page is still an error. By default wperfk counts responses with status 400 or above in `errors.status`; these options check more.

## Expected status codes

```bash
wperfk -t2 -c20 -d30s --expect-status 200,204 URL
wperfk -t2 -c20 -d30s --expect-status 2xx,304 URL
```

A list of codes, or classes such as `2xx`. Any other status is a **mismatch**: it counts in `errors.mismatch` (the report's `Unexpected responses (--expect-*)` line), in the target's errors with `--targets`, and makes the exit code 3.

## Expected body

```bash
wperfk -t2 -c20 -d30s --expect-body '"status":"ok"' URL
```

The response body must contain the string. Reading bodies costs some CPU, so expect slightly lower maximum throughput with it.

## Status codes

```bash
wperfk -t2 -c20 -d30s --status-codes URL
```

Prints `Status codes: 200=98123 503=17`. `--json` always has the counts in `status_codes`.

## Stop a broken run early

```bash
wperfk -t2 -c20 -d10m --bailout 100 URL
```

Stops after 100 errors of any kind, with exit code 2, so a CI job does not spend ten minutes measuring a broken deployment. Errors during `--warmup` count towards the limit.

## Checks in Lua

For anything more specific (a JSON field, a header, a value that depends on the request), check in a script's `response()` and count or stop as you need. A script that defines `response()` makes wperfk parse every response's headers and body, which costs throughput:

```lua
-- check-items.lua: count 200 responses without an "items" array
local threads = {}

function setup(thread)            -- runs once per thread, in the main Lua state
   table.insert(threads, thread)
end

bad = 0                           -- a global, so setup/done can read it with thread:get

function response(status, headers, body)
   if status == 200 and not body:find('"items":%[') then
      bad = bad + 1
   end
end

function done(summary, latency, requests)
   local total = 0
   for _, t in ipairs(threads) do total = total + t:get("bad") end
   io.stderr:write(string.format("responses without items: %d\n", total))
end
```

```bash
wperfk -t4 -c50 -d30s -s check-items.lua URL
```

See [Lua scripts](lua-scripts.md) and the [Lua API](../reference/lua-api.md).
