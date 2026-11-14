---
title: Same-host benchmarks
sidebar_position: 19
description: When client and server share a machine, use --busy-poll so the client's sleeps don't cost the server CPU, and pin each side to its own cores.
---

# Same-host benchmarks

Benchmarking a server on the machine that runs the load generator (a laptop, a single CI runner, a TechEmpower-style setup) measures both. Two things keep the client out of the server's numbers.

## 1. Give each side its own cores

```bash
taskset -c 0-3 ./server &                                    # Linux: server on cores 0-3
taskset -c 4-7 wperfk -t4 -c256 -d30s http://127.0.0.1:8080/  # client on cores 4-7
```

Without pinning, the scheduler moves both around and the result changes from run to run. Keep `-t` at or below the client's cores.

## 2. Stop the client's sleeps from costing the server: `--busy-poll`

When a client thread has nothing to do, it sleeps in its event loop. The next response the server writes to it must wake it on another CPU: an inter-processor interrupt, and on a virtual machine a hypervisor exit. On one host that cost lands on the **server's** CPU. The more efficient the client, the more it sleeps, and the more the server pays.

Measured on a 2-vCPU VM with a one-core Go server:

| Client | Client sleeps per request | Server CPU per request | Req/s |
|---|---|---|---|
| wperfk | 0.74 | 18.7 µs | 52–54k |
| wrk | 0.59 | 16.8 µs | 58–60k |
| oha | 0.27–0.36 | 15–16.5 µs | 60–66k |
| wperfk `--busy-poll 20us` | rarely | ~10.7 µs | 72–96k |

```bash
wperfk -t4 -c256 -d30s --busy-poll 20us http://127.0.0.1:8080/
```

`--busy-poll T` makes each thread poll for up to T (`20us`; a bare number is µs; at most `10ms`) before it sleeps, never past its next send timer. Responses that arrive in that window are handled without a sleep, so the server no longer pays for waking the client.

The cost: each thread keeps its core busy, about 30–50% more client CPU per request. So:

- **Use it on one host**, in closed-loop throughput tests, with no more threads than free cores.
- **Don't use it over a real network**: the server never pays for a remote client's wakeups, so it buys little there.
- **Don't use it with more threads than cores**: spinning threads would take CPU from each other.
- In rate mode it lowers the latency floor a little, for a lot more CPU. It is rarely worth it there.

It is off by default.

## 3. Report both

If you publish numbers from one host, say how the client ran. wperfk's own [benchmark harness](benchmark-wperfk.md) reports `wperfk` and `wperfk-busy` side by side for this reason.
