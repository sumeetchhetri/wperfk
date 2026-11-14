---
title: Concepts
sidebar_position: 1
description: The ideas behind wperfk's numbers - load models, coordinated omission, send scheduling, connections, protocols and histograms.
---

# Concepts

A load test answers a question only if you know what it measured. These pages explain the ideas behind wperfk's numbers, in the order you need them:

| Page | What it explains |
|---|---|
| [Load models](load-models.md) | Closed loop (wrk) and open loop (wrk2): what each measures, and which to use |
| [Coordinated omission](coordinated-omission.md) | Why closed-loop latency hides stalls, and how rate mode corrects for it |
| [Scheduling and the target rate](scheduling.md) | How `-R` and `--stages` place every request in time, how precisely, and how wperfk reports falling behind |
| [Connections](connections.md) | Threads, connections, keep-alive, reconnects, timeouts and errors |
| [Protocols](protocols.md) | HTTP/1.1 pipelining, HTTP/2 streams and HTTP/3 over QUIC, and what changes between them |
| [Histograms and merging](histograms.md) | HdrHistogram, why merged percentiles are exact, and what each output keeps |
