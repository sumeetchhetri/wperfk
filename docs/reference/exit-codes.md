---
title: Exit codes
sidebar_position: 9
description: What each wperfk exit code means, and which wins when several apply.
---

# Exit codes

| Code | Meaning | Treat as |
|---|---|---|
| 0 | The run completed; no `--bailout`, no mismatches, every threshold passed | Pass |
| 1 | Usage or setup error: invalid option, conflicting options, unreachable server at start, unreadable file, HTTP/2 not negotiated, HTTP/3 not built in | Broken job: fix the command or the environment |
| 2 | `--bailout` reached: the run stopped after N errors | Test failure |
| 3 | `--expect-status` or `--expect-body` mismatches | Test failure |
| 4 | A `--threshold` failed | Test failure |

When several apply, the **lowest** code wins: a run that hit its bailout and also failed a threshold exits 2.

The `--json` output is complete for codes 0, 2, 3 and 4. With code 1 there is no result.

`wperfk merge` uses the same codes: 1 for an unreadable or incompatible file, 4 for a failed threshold.

A run stopped with Ctrl+C (or SIGTERM) still prints its results, with `stopped_by: "signal"` in `--json`, and exits with the code its results give.
