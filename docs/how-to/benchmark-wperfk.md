---
title: Benchmark wperfk itself
sidebar_position: 21
description: Compare wperfk with wrk, wrk2, oha, vegeta, bombardier and k6 on your hardware with bench/bench.py, and the CI regression gate.
---

# Benchmark wperfk itself

A load generator must be cheaper than the server it measures, and must not add latency of its own. `bench/bench.py` measures both, for wperfk and the tools you might use instead, on your hardware.

## Run the comparison

```bash
bench/bench.py --tools wperfk=./wperfk,wperfk-busy=./wperfk,wrk=/path/wrk,wrk2=/path/wrk2,oha=/path/oha \
               --repeat 3 --duration 5 --rate 10000 --out results
```

It builds a small Go server (`bench/server`; needs Go) and pins it and the client to different CPUs, then runs each tool through four scenarios: closed loop with 64 and 2000 connections, and constant rates of 10,000 and 1,000 req/s. For each it records requests per second, client CPU per request, peak memory, and p50/p99 latency (CO-corrected for every tool in the rate scenarios), and prints a Markdown table; `--out results` also writes it to `results.md` and the raw numbers to `results.json`.

- Tools: `wperfk`, `wperfk-busy` (wperfk with `--busy-poll 20us`), `wrk`, `wrk2`, `oha`, `vegeta`, `bombardier`, `k6`. Give a path with `name=path`; missing tools are skipped.
- Compare **client CPU per request** first: on a shared or virtual machine, requests per second vary ±20% from run to run, CPU per request about ±5%.
- On one host, the client's sleeps cost the server CPU, so a busier client gets more req/s ([Same-host benchmarks](same-host-benchmarks.md)). The `wperfk-busy` row shows the difference.

Results from wperfk's own runs are on the [Benchmarks](https://sumeetchhetri.github.io/wperfk/benchmarks) page.

## The regression gate

```bash
bench/bench.py --gate --tools wperfk=./wperfk,wrk=/path/wrk,wrk2=/path/wrk2 --repeat 3 --duration 5 --rate 20000
```

CI runs this on every push. It fails (exit 1) when, as medians of `--repeat` runs:

| Check | Fails when |
|---|---|
| Closed-loop req/s vs wrk | Below `--rps-tolerance` (default 0.80) × wrk's |
| Closed-loop CPU per request vs wrk | Above wrk's ÷ `--tolerance` (default 0.90) |
| Rate-mode CPU per request vs wrk2 | Above `--rate-cpu-budget` (default 1.35) × wrk2's |

Requests per second has the looser tolerance because it is the noisier number on shared runners.

## All tools on GitHub

vegeta, bombardier and k6 are not always easy to build locally. The repository's `bench` workflow (run it from the Actions tab) installs and runs all of them on a GitHub runner, shows the table in the run's summary, and keeps `bench-results.md` and `.json` as an artifact.
