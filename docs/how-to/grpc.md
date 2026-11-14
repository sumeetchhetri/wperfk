---
title: gRPC (unary)
sidebar_position: 12
description: Load-test a unary gRPC method over HTTP/2 by sending a framed protobuf body, and check grpc-status in Lua.
---

# gRPC (unary)

gRPC is HTTP/2 with a framed protobuf body and the status in a trailer, so wperfk can load a unary gRPC method with no gRPC library: you prepare the request bytes once, wperfk sends them.

## 1. Build the request body

A gRPC request body is one message: a 1-byte compressed flag (`0`), a 4-byte big-endian length, then the serialized protobuf. With `protoc` and a message in text format:

```bash
# hello.txt holds the request in protobuf text format, e.g.:  name: "world"
protoc --encode=helloworld.HelloRequest helloworld.proto < hello.txt > msg.bin
python3 -c "import sys,struct; d=open('msg.bin','rb').read(); sys.stdout.buffer.write(b'\x00'+struct.pack('>I',len(d))+d)" > body.bin
```

## 2. Send it

```bash
wperfk --h2c -t2 -c8 -p 32 -d30s -R 5000 \
       -m POST --body-file body.bin \
       -H 'content-type: application/grpc' -H 'te: trailers' \
       -s grpc-check.lua \
       http://127.0.0.1:50051/helloworld.Greeter/SayHello
```

- `--h2c` for a plaintext gRPC server, `--http2` (and an `https://` URL) for TLS.
- The path is `/package.Service/Method`.
- `te: trailers` is required by gRPC, and is the one `TE` value HTTP/2 allows.

## 3. Check the gRPC status

gRPC reports errors as HTTP 200 with a non-zero `grpc-status` trailer, so `--expect-status` cannot see them. Check the trailer in Lua (wperfk passes trailers to `response()` with lowercase names):

```lua
-- grpc-check.lua: count calls whose grpc-status is not 0 (OK)
local threads = {}
function setup(thread) table.insert(threads, thread) end

failed = 0
function response(status, headers, body)
   if headers["grpc-status"] ~= "0" then failed = failed + 1 end
end

function done(summary, latency, requests)
   local n = 0
   for _, t in ipairs(threads) do n = n + t:get("failed") end
   io.stderr:write(string.format("gRPC calls not OK: %d\n", n))
end
```

## Different messages per call

Build several framed bodies, and use a [targets file](targets-and-har.md) with one target per body (`@body1.bin`, `@body2.bin`, …) and the headers in each block (or `-H`). You get statistics per target.

## Limits

Unary calls only: streaming RPCs are out of scope. gRPC over HTTP/3 is not standardised; use `--http2` or `--h2c`. For scenario-level gRPC testing (several calls, assertions on fields), use [GATF](../GATF.md), which drives wperfk for the load.
