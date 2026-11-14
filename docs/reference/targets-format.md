---
title: Targets file format
sidebar_position: 7
description: The grammar of --targets files (vegeta's HTTP format) and how HAR files are read.
---

# Targets file format

`--targets FILE` reads either vegeta's HTTP target format or a HAR file. A file whose first non-blank character is `{` is read as HAR.

## HTTP format

```text
# a comment
GET https://api.example.com/users
Authorization: Bearer abc

POST https://api.example.com/orders
Content-Type: application/json
@bodies/order.json

DELETE http://localhost:8080/orders/42
```

The file is a sequence of **targets** separated by one or more blank lines. Within a target:

| Line | Rule |
|---|---|
| `METHOD URL` | First line of a target. `METHOD` is upper-case letters (`GET`, `POST`, `PATCH`, any other). `URL` is absolute, `http://` or `https://`, with an optional port and an optional path and query (default path `/`) |
| `Name: value` | A header. Any number. Surrounding spaces are trimmed |
| `@PATH` | The body is the contents of the file at `PATH`, relative to the current directory, read as bytes. At most one per target |
| `# …` | A comment (anywhere; a comment line does not end a target) |

Lines may end in `\n` or `\r\n`. A file with no targets, a malformed line, or an unreadable body file stops wperfk at start-up with the file name and line number.

## Merging with the command line

Each target's request is built from, in order of precedence:

1. the target's own headers and body;
2. `-H` headers and `--body` / `--body-file`;
3. wperfk's defaults: `Host`, and `Content-Length` for a body.

`Host` is the target's own authority, except on the URL's origin (the URL argument, or the first target's), which keeps the URL's or `-H` `Host`.

## HAR

A HAR file (HTTP Archive, as saved by browser developer tools) is read as follows:

- Every entry in `log.entries` whose `request.url` is `http://` or `https://` and that has a `method` becomes a target, in file order. Others are skipped, and the count is printed on stderr.
- Headers come from `request.headers`, except pseudo-headers (names starting with `:`) and `Host`, `Content-Length`, `Connection`, `Transfer-Encoding` and `Keep-Alive`, which wperfk sets itself.
- The body is `request.postData.text`, if present.
- Characters outside printable ASCII in the path are percent-encoded.

## Limits

- Each thread builds every target's request once, at start-up, and keeps it in memory.
- With `--latency` or `--json`, per-target histograms cost about 31 KB per target per thread, capped at 256 MB in total; later targets then report no latency.
- `--unix-socket` allows targets on one origin only.
