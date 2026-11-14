---
title: Thresholds in CI
sidebar_position: 5
description: Fail a CI job when latency, errors or throughput miss their targets, keep the JSON as an artifact, and gate distributed runs.
---

# Thresholds in CI

`--threshold` turns a run into a pass/fail check: any failed threshold makes the exit code **4**, which fails a CI step like a failed test.

```bash
wperfk -t2 -c50 -d60s -R 1000 \
       --threshold 'p99<250ms,p99.9<1s,errors<0.1%' \
       --threshold 'achieved>=95%' \
       --json https://staging.example.com/api/orders > perf.json
```

- Thresholds are repeatable, or comma-separated in one argument.
- Latency thresholds use the latency in the report: CO-corrected in rate mode.
- `achieved>=95%` makes sure the client delivered the rate: without it, a run that sent only half the requests could pass on latency. It needs `-R` (or rate `--stages`).
- They are checked once, on the final results, after `--warmup`. A metric with no data (latency when nothing completed) fails.

Every metric, unit and operator is in [Thresholds](../reference/thresholds.md).

## What the job sees

The report ends with the verdicts:

```text
Thresholds: 2 passed, 1 failed
  FAIL  p99<250ms                312.40ms
  PASS  errors<0.1%              0.00%
  PASS  achieved>=95%            99.71%
```

`--json` has them in `thresholds.results`, each with `expr`, `pass`, `actual` and `limit` (latency in µs). Exit codes: 0 pass, 1 usage or setup error, 2 `--bailout` reached, 3 `--expect-*` mismatches, 4 a threshold failed; when several apply, the lowest wins ([Exit codes](../reference/exit-codes.md)). Treat 2–4 as a failed test, and 1 as a broken job.

## GitHub Actions

```yaml
- name: Load test
  run: |
    curl -fsSL https://github.com/sumeetchhetri/wperfk/releases/download/v0.1-alpha/wperfk_0.1-alpha_linux_amd64.tar.gz | tar -xz
    ./wperfk -t2 -c50 -d60s -R 1000 --json \
      --threshold 'p99<250ms,errors<0.1%' --threshold 'achieved>=95%' \
      "$STAGING_URL" > perf.json
- name: Keep the results
  if: always()
  uses: actions/upload-artifact@v4
  with:
    name: perf
    path: perf.json
```

GitHub-hosted runners are shared machines: their throughput varies run to run. Keep thresholds on latency at a fixed rate, which is much steadier than maximum throughput, and leave headroom. Hosted runners also run the load generator next to other jobs, so for strict gates use a dedicated runner.

## Compare against a baseline

Thresholds are absolute. To catch regressions relative to the last release, run the same test against both and compare the JSON, for example with `jq`:

```bash
base=$(jq .latency.p99 base.json); new=$(jq .latency.p99 new.json)
awk -v b="$base" -v n="$new" 'BEGIN { exit !(n <= b * 1.10) }' || { echo "p99 regressed: $base -> $new us"; exit 1; }
```

## Distributed runs

Never average per-node percentiles. Gate on the merge, which reads percentiles from the combined histogram:

```bash
wperfk merge --json --threshold 'p99<250ms,errors<0.1%' node1.hist node2.hist node3.hist > merged.json
```

`merge` uses the same exit codes. See [Distributed runs](distributed-runs.md).

## Through GATF

GATF translates its SLOs to `--threshold` arguments and reports exit code 4 as a failed check; see the [GATF integration](../GATF.md).
