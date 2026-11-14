---
title: Migration
sidebar_position: 1
description: Moving to wperfk from wrk, wrk2, vegeta or autocannon - what carries over unchanged and what to change.
---

# Migration

| From | What carries over | Guide |
|---|---|---|
| wrk | Every option and every Lua script, unchanged | [From wrk and wrk2](from-wrk.md) |
| wrk2 | Every option (`-R` is now optional) and every Lua script | [From wrk and wrk2](from-wrk.md) |
| vegeta | Target files (HTTP format), rate units, multi-machine merging | [From vegeta](from-vegeta.md) |
| autocannon | Pipelining, request counts, warm-up, bailout, JSON results | [From autocannon](from-autocannon.md) |

If you use these tools through GATF, change `perfConfig.type` to `wperfk`: the [GATF integration contract](../../GATF.md) maps every setting.
