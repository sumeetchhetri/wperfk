#!/usr/bin/env bash
# Run every libFuzzer target built by `make fuzz` for SECONDS each (default 30),
# starting from the seeds in tests/fuzz/<target>/. Exit 1 on any crash or hang.
set -u
SECONDS_EACH=${1:-30}
fail=0
for t in threshold args hist targets intervals hreq; do
  bin=obj/fuzz-$t
  [ -x "$bin" ] || { echo "missing $bin: run make fuzz"; exit 1; }
  corpus=$(mktemp -d)
  cp tests/fuzz/$t/* "$corpus"/ 2>/dev/null
  # -close_fd_mask=3: the parsers print to stdout/stderr; libFuzzer keeps its own output.
  # no leak checks: --resolve keeps its parsed copy for the whole run by design.
  if ASAN_OPTIONS=detect_leaks=0 "$bin" "$corpus" -max_total_time="$SECONDS_EACH" -timeout=5 -rss_limit_mb=1024 \
       -close_fd_mask=3 -detect_leaks=0 -artifact_prefix="obj/crash-$t-" > "obj/fuzz-$t.log" 2>&1; then
    echo "ok   fuzz-$t $(sed -n 's/^Done \([0-9]*\) runs.*/\1/p' "obj/fuzz-$t.log") runs"
  else
    echo "FAIL fuzz-$t (see obj/fuzz-$t.log)"; tail -40 "obj/fuzz-$t.log"; fail=1
  fi
  rm -rf "$corpus"
done
exit $fail
