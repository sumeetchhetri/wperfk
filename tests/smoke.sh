#!/usr/bin/env bash
# Smoke test: plain HTTP, HTTPS, and every script in scripts/ must run
# without Lua errors and complete requests.
set -u
BIN=${1:-./wperfk}
PY=${PYTHON:-python3}
OFF=${WPK_PORT_OFFSET:-0}   # shift every port, so parallel runs do not collide
HTTP=$((18080+OFF)); HTTPS=$((18443+OFF))
tmp=$(mktemp -d)
# MSYS2 would rewrite /CN=... as a path for native openssl.exe; no-op elsewhere.
# The names go in subjectAltName: OpenSSL 4 (MSYS2's) no longer matches a host name against the CN.
# (An openssl without -addext, such as an old LibreSSL, gets the CN only.)
MSYS2_ARG_CONV_EXCL='/CN=' openssl req -x509 -newkey rsa:2048 -nodes -keyout "$tmp/k.pem" -out "$tmp/c.pem" \
  -days 1 -subj /CN=localhost -addext "subjectAltName=DNS:localhost,IP:127.0.0.1" >/dev/null 2>&1 ||
MSYS2_ARG_CONV_EXCL='/CN=' openssl req -x509 -newkey rsa:2048 -nodes -keyout "$tmp/k.pem" -out "$tmp/c.pem" \
  -days 1 -subj /CN=localhost >/dev/null 2>&1
$PY tests/server.py $HTTP </dev/null >/dev/null 2>"$tmp/srv-p1.log" & p1=$!
MSYS2_ARG_CONV_EXCL='/CN=' openssl req -x509 -newkey rsa:2048 -nodes -keyout "$tmp/ck.pem" -out "$tmp/cc.pem" \
  -days 1 -subj /CN=wperfk-client >/dev/null 2>&1
$PY tests/server.py $HTTPS "$tmp/c.pem" "$tmp/k.pem" </dev/null >/dev/null 2>"$tmp/srv-p2.log" & p2=$!
MTLS=$((18444+OFF))   # requires a client certificate
$PY tests/server.py $MTLS "$tmp/c.pem" "$tmp/k.pem" "$tmp/cc.pem" </dev/null >/dev/null 2>"$tmp/srv-p3.log" & p3=$!
IDLE=$((18082+OFF))   # closes keep-alive connections idle for 0.3 s
WPK_IDLE=0.3 $PY tests/server.py $IDLE </dev/null >/dev/null 2>"$tmp/srv-p4.log" & p4=$!
p5=
trap 'kill $p1 $p2 $p3 $p4 $p5 2>/dev/null; rm -rf "$tmp"' EXIT
# Wait until each server accepts connections (up to 30 s): a fixed sleep was too short for
# the TLS servers on slow macOS runners.
wait_ports() {
  $PY -c "
import socket, sys, time
end = time.time() + 30
for p in map(int, sys.argv[1:]):
    while True:
        try: socket.create_connection(('127.0.0.1', p), 1).close(); break
        except OSError:
            if time.time() > end: sys.exit('server on port %d did not start' % p)
            time.sleep(0.1)
" "$@"
}
wait_ports $HTTP $HTTPS $MTLS $IDLE || { for f in "$tmp"/srv-*.log; do echo "== $f"; cat "$f"; done; exit 1; }

fail=0
run() { # name, args...
  local name=$1; shift
  out=$("$BIN" -t2 -c4 -d2s -R100 "$@" 2>&1); rc=$?
  req=$(echo "$out" | sed -nE 's/^ *([0-9]+) requests in.*/\1/p' | head -1)
  if [ $rc -ne 0 ] || [ "${req:-0}" -eq 0 ] || echo "$out" | grep -qiE "stack traceback|attempt to"; then
    echo "FAIL $name rc=$rc requests=${req:-0}"; echo "$out"; fail=1
  else
    echo "ok   $name requests=$req"
  fi
}

run http  http://127.0.0.1:$HTTP/
run https https://localhost:$HTTPS/
for s in scripts/*.lua; do run "$s" -s "$s" http://127.0.0.1:$HTTP/; done

# closed loop (no -R), wrk-compatible flags
out=$("$BIN" -t2 -c4 -d2s --latency http://127.0.0.1:$HTTP/ 2>&1)
if echo "$out" | grep -q "closed loop" && ! echo "$out" | grep -q nan; then
  echo "ok   closed-loop"; else echo "FAIL closed-loop"; echo "$out"; fail=1; fi

# --json + request options without Lua: stdout must be pure JSON, all 200s
printf 'hello-wperfk' > "$tmp/body"
check_json() { # name, expected status code, args...
  local name=$1 code=$2; shift 2
  "$BIN" -t1 -c2 -d1s --json "$@" 2>/dev/null > "$tmp/out.json"
  if $PY - "$tmp/out.json" "$code" <<'PYEOF'
import json, sys
d = json.load(open(sys.argv[1]))
code = sys.argv[2]
assert d["requests"] > 0, d
assert set(d["status_codes"]) == {code}, d["status_codes"]
for k in ("requests_per_sec", "bytes", "errors", "latency", "latency_uncorrected", "mode"):
    assert k in d, k
PYEOF
  then echo "ok   $name"; else echo "FAIL $name"; cat "$tmp/out.json"; fail=1; fi
}
U=http://127.0.0.1:$HTTP/expect-post
check_json json-cli-request 200 -m POST --body-file "$tmp/body" -H "X-Test: 1" $U
check_json json-cli-negative 400 --body-file "$tmp/body" -H "X-Test: 1" $U
check_json json-rate-mode 200 -R50 http://127.0.0.1:$HTTP/
check_json json-lua-print 200 -s scripts/report.lua http://127.0.0.1:$HTTP/

# P1b: -n, rate units, delay(), -p, --warmup, --bailout, stats(p)
expect() { # name, python-expr over d (JSON) and rc, args...
  local name=$1 cond=$2; shift 2
  "$BIN" --json "$@" 2>"$tmp/err" > "$tmp/out.json"; local rc=$?
  if $PY -c "import json,sys; d=json.load(open(sys.argv[1])); rc=int(sys.argv[2]); sys.exit(0 if ($cond) else 1)" "$tmp/out.json" $rc
  then echo "ok   $name"; else echo "FAIL $name (rc=$rc)"; cat "$tmp/out.json" "$tmp/err"; fail=1; fi
}
B=http://127.0.0.1:$HTTP/
printf 'function delay() return 100 end\n' > "$tmp/delay.lua"
cat > "$tmp/stats.lua" <<'LUA'
done = function(s, latency, r)
  assert(latency(99) == latency:percentile(99))
  io.stderr:write("STATS_OK\n")
end
LUA
expect requests-exact   "d['requests']==50 and d['stopped_by']=='requests' and rc==0" -t2 -c4 -n 50 $B
expect rate-units       "d['rate']==50 and 80<=d['requests']<=120"                   -t1 -c2 -d2s -R 3000/1m $B
expect delay            "10<=d['requests']<=25"                                        -t1 -c1 -d2s -s "$tmp/delay.lua" $B
expect pipeline         "d['pipeline']==4 and set(d['status_codes'])=={'200'}"        -t1 -c2 -d1s -p 4 $B
expect warmup           "80<=d['requests']<=120 and d['runtime_us']<2500000"          -t1 -c2 -R 50 --warmup 1s -d 2s $B
expect bailout          "d['stopped_by']=='bailout' and d['errors']['total']==5 and rc==2" -t2 -c4 -d30s --bailout 5 http://127.0.0.1:$HTTP/expect-post
expect stats-call       "open(sys.argv[1]).read() and True"                            -t1 -c2 -d1s -s "$tmp/stats.lua" $B
grep -q STATS_OK "$tmp/err" || { echo "FAIL stats-call (assert)"; cat "$tmp/err"; fail=1; }

# P5: targets, expectations, histograms + merge, progress, TLS options, --resolve
native() { command -v cygpath >/dev/null && cygpath -m "$1" || echo "$1"; }  # MSYS2: file contents aren't path-converted
hits() { $PY -c "import json,urllib.request as u;print(json.dumps(json.load(u.urlopen('http://127.0.0.1:$HTTP/__hits'))))"; }
printf 'hello-wperfk' > "$tmp/tbody"
cat > "$tmp/targets.txt" <<EOF
# two targets, sent round-robin
GET http://127.0.0.1:$HTTP/t-get

POST http://127.0.0.1:$HTTP/expect-post
X-Test: 1
@$(native "$tmp/tbody")
EOF
$PY -c "import urllib.request as u;u.urlopen('http://127.0.0.1:$HTTP/__reset')"
expect targets          "d['requests']>0 and set(d['status_codes'])=={'200'}" -t1 -c2 -d1s --targets "$tmp/targets.txt"
if hits | $PY -c "import json,sys; h=json.load(sys.stdin); a,b=h.get('GET /t-get',0),h.get('POST /expect-post',0); sys.exit(0 if a>0 and b>0 and abs(a-b)<=4 else 1)"
then echo "ok   targets-round-robin"; else echo "FAIL targets-round-robin"; hits; fail=1; fi
expect expect-status    "rc==3 and d['errors']['mismatch']==d['requests']>0"    -t1 -c2 -d1s --expect-status 204 $B
expect expect-body      "rc==0 and d['errors']['mismatch']==0 and d['requests']>0" -t1 -c2 -d1s --expect-body token --expect-status 2xx $B
expect hist-a           "d['requests']>0" -t1 -c2 -d1s --hist-out "$tmp/a.hist" $B
cp "$tmp/out.json" "$tmp/a.json"
expect hist-b           "d['requests']>0" -t1 -c2 -d1s --hist-out "$tmp/b.hist" $B
"$BIN" merge --json "$tmp/a.hist" "$tmp/b.hist" > "$tmp/m.json" 2>"$tmp/err"
if $PY - "$tmp/a.json" "$tmp/out.json" "$tmp/m.json" <<'PYEOF2'
import json, sys
a, b, m = (json.load(open(f)) for f in sys.argv[1:])
assert m['requests'] == a['requests'] + b['requests'] and m['stopped_by'] == 'merged'
assert m['latency']['max'] == max(a['latency']['max'], b['latency']['max'])
PYEOF2
then echo "ok   merge"; else echo "FAIL merge"; cat "$tmp/m.json" "$tmp/err"; fail=1; fi
if "$BIN" -t1 -c2 -d2s --progress 1s $B 2>&1 | grep -q "\[run"; then echo "ok   progress"; else echo "FAIL progress"; fail=1; fi
expect tls-verify-fail  "d['requests']==0 and d['errors']['connect']>0" -t1 -c2 -d1s --verify https://localhost:$HTTPS/
expect tls-cacert       "d['requests']>0 and d['errors']['total']==0"   -t1 -c2 -d1s --cacert "$tmp/c.pem" https://localhost:$HTTPS/
expect tls-sni          "d['requests']>0 and d['errors']['total']==0"   -t1 -c2 -d1s --cacert "$tmp/c.pem" --sni localhost https://127.0.0.1:$HTTPS/
expect mtls-no-cert     "d['requests']==0"                              -t1 -c2 -d1s https://localhost:$MTLS/
expect mtls-cert        "d['requests']>0 and d['errors']['total']==0"   -t1 -c2 -d1s --cert "$tmp/cc.pem" --key "$tmp/ck.pem" https://localhost:$MTLS/
expect resolve          "d['requests']>0 and d['errors']['total']==0"   -t1 -c2 -d1s --resolve wperfk.invalid:$HTTP:127.0.0.1 http://wperfk.invalid:$HTTP/

# P6: response framings (llhttp), dropped connections, Unix sockets, HAR, Prometheus
for f in chunked close http10 lf 204 big; do
  expect "framing-$f" "d['requests']>0 and d['errors']['total']==0" -t1 -c2 -d1s http://127.0.0.1:$HTTP/$f
done
# server drops keep-alive connections: a reconnect if nothing was in flight yet, a read
# error if the next request already was; either way it must not spin
expect framing-drop     "d['requests']>50 and d['errors']['read']+d['reconnects']>0" -t1 -c2 -d1s http://127.0.0.1:$HTTP/drop

# Windows AF_UNIX is not yet verified, so it is opt-in there (WPK_TEST_UNIX=1) and
# never blocks a release. WPK_SKIP_UNIX=1 skips it anywhere (e.g. Wine lacks AF_UNIX).
if [ -z "${WPK_SKIP_UNIX:-}" ] && { [ "${OS:-}" != Windows_NT ] || [ -n "${WPK_TEST_UNIX:-}" ]; } &&
   $PY -c "import socket,sys; sys.exit(0 if hasattr(socket,'AF_UNIX') else 1)"; then
  $PY tests/server.py "unix:$tmp/s.sock" </dev/null >/dev/null 2>&1 & p5=$!
  sleep 1
  expect unix-socket    "d['requests']>0 and d['errors']['total']==0"   -t1 -c2 -d1s --unix-socket "$tmp/s.sock" http://localhost/
  kill $p5 2>/dev/null
else
  echo "skip unix-socket (no AF_UNIX test server here)"
fi

$PY - "$tmp/t.har" $HTTP <<'PYEOF2'
import json, sys
u = "http://127.0.0.1:%s" % sys.argv[2]
e = lambda m, url, h=(), body=None: {"request": {"method": m, "url": url,
     "headers": [{"name": k, "value": v} for k, v in h],
     **({"postData": {"mimeType": "text/plain", "text": body}} if body else {})}}
json.dump({"log": {"version": "1.2", "entries": [
    e("GET", u + "/har-get", [(":authority", "x"), ("Accept", "*/*")]),
    e("POST", u + "/expect-post", [("X-Test", "1"), ("Content-Length", "999")], "hello-wperfk"),
    e("GET", "wss://cdn.example.com/skipped")]}}, open(sys.argv[1], "w"))
PYEOF2
$PY -c "import urllib.request as u;u.urlopen('http://127.0.0.1:$HTTP/__reset')"
expect har              "d['requests']>0 and set(d['status_codes'])=={'200'}" -t1 -c2 -d1s --targets "$tmp/t.har"
if hits | $PY -c "import json,sys; h=json.load(sys.stdin); a,b=h.get('GET /har-get',0),h.get('POST /expect-post',0); sys.exit(0 if a>0 and b>0 and abs(a-b)<=4 else 1)"
then echo "ok   har-round-robin"; else echo "FAIL har-round-robin"; hits; fail=1; fi

# P12: --threshold (exit 4) and target-rate reporting
expect threshold-pass   "rc==0 and d['thresholds']['passed'] and len(d['thresholds']['results'])==4" \
       -t1 -c2 -d2s -R50 --threshold 'p99<5s,errors<1%' --threshold 'rps>=10' --threshold 'achieved>=80%' $B
expect threshold-fail   "rc==4 and not d['thresholds']['passed'] and d['thresholds']['results'][0]['actual']>0" \
       -t1 -c2 -d1s --threshold 'p50<1us' $B
# 2 connections x 50 ms responses carry ~40 req/s: well short of 200, and the cause is named
expect rate-not-reached "rc==4 and d['rate_limited_by']=='connections' and d['rate_achieved_pct']<50 and d['schedule_lag_max_us']>100000" \
       -t1 -c2 -d2s -R200 --threshold 'achieved>=95%' $B/slow
expect closed-no-rate   "rc==0 and d['rate_achieved_pct'] is None and d['thresholds']=={'passed':True,'results':[]}" -t1 -c2 -d1s $B
for bad in 'p99<<1' 'foo<1' 'p99<1min' 'achieved>90'; do   # the last needs -R
  "$BIN" -t1 -c2 -d1s --threshold "$bad" $B >/dev/null 2>&1; rc=$?
  if [ $rc -eq 1 ]; then echo "ok   threshold-invalid $bad"; else echo "FAIL threshold-invalid $bad rc=$rc"; fail=1; fi
done
"$BIN" merge --threshold 'requests>0' "$tmp/a.hist" "$tmp/b.hist" >/dev/null 2>&1; r1=$?
"$BIN" merge --json --threshold 'requests<1' "$tmp/a.hist" "$tmp/b.hist" >"$tmp/m.json" 2>&1; r2=$?
if [ $r1 -eq 0 ] && [ $r2 -eq 4 ] && grep -q '"passed":false' "$tmp/m.json"; then echo "ok   merge-threshold"
else echo "FAIL merge-threshold rc=$r1/$r2"; cat "$tmp/m.json"; fail=1; fi

# P13: prove the coordinated-omission correction. One connection, 100 req/s for 4 s;
# the server freezes once for 1 s. ~100 requests were due during the freeze, so the
# corrected p99 must be close to 1 s and p90 well above 0.3 s. Measured from when
# each request was actually sent (uncorrected, and wrk's closed loop), only one
# request saw the freeze, so p99 stays low: that gap is coordinated omission.
reset() { $PY -c "import urllib.request as u;u.urlopen('http://127.0.0.1:$HTTP/__reset')"; }
reset
expect co-corrected     "d['latency']['p99']>=800000 and d['latency']['p90']>=300000 and d['latency_uncorrected']['p99']<300000 and d['latency_uncorrected']['max']>=900000" \
       -t1 -c1 -d4s -R100 $B/stall
reset
# the same with millisecond-only timers (the path Windows and old kernels take)
WPERFK_NO_EPOLL_PWAIT2=1 expect co-corrected-mstimers "d['latency']['p99']>=800000 and d['latency']['p90']>=300000 and d['latency_uncorrected']['p99']<300000" \
       -t1 -c1 -d4s -R100 $B/stall
reset
expect co-closed-loop   "d['mode']=='closed' and d['latency']['max']>=900000 and d['latency']['p99']<300000" \
       -t1 -c1 -d4s $B/stall

# P14: connection lifecycle
# -R 4 over 2 connections: each sends every 0.5 s, the server closes after 0.3 s idle.
# Those closes are reconnects, not read errors.
expect idle-close       "d['errors']['total']==0 and d['reconnects']>=4 and d['requests']>=6" \
       -t1 -c2 -d2s -R4 http://127.0.0.1:$IDLE/
expect no-keepalive     "d['errors']['total']==0 and d['requests']>10 and d['connections_opened']>=d['requests'] and d['reconnects']>=d['requests']-2 and d['connect']['max']>0" \
       -t1 -c2 -d1s --no-keepalive $B
expect no-keepalive-tls "d['errors']['total']==0 and d['requests']>5 and d['tls_handshakes']>=d['requests'] and d['tls']['p50']>0" \
       -t1 -c2 -d1s --no-keepalive https://localhost:$HTTPS/
expect keepalive-timing "d['connections_opened']==2 and d['reconnects']==0 and d['tls_handshakes']==0" -t1 -c2 -d1s $B
# a listener that accepts only wperfk's startup probe, then closes: every connection is
# refused. Those are connect errors (not read errors), with no connect time recorded.
GONE=$((18083+OFF))
$PY -c "
import socket; s=socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind(('127.0.0.1', $GONE)); s.listen(8); c, _ = s.accept(); c.close(); s.close()" & gone=$!
sleep 0.5
# (Windows retries a refused connect for about 2 s before failing it, hence -d3s.)
# (up to -c connections can reach its accept queue before it closes: those connect, then
# reset as read errors; every later attempt is refused)
expect refused          "d['requests']==0 and d['errors']['connect']>0 and d['errors']['read']<=d['connections'] and d['connections_opened']<=d['connections']" \
       -t1 -c2 -d3s http://127.0.0.1:$GONE/
kill $gone 2>/dev/null
# timeouts count only requests in flight: 4 connections at 1 req/s idle 4 s each, no timeouts;
# a response slower than --timeout still counts. P26: one schedule for all connections, so 1 req/s
# for 5 s is 5 requests (wrk2's per-connection start sent one per connection at once).
expect idle-no-timeout  "d['errors']['timeout']==0 and 4<=d['requests']<=6" -t1 -c4 -d5s -R1 --timeout 1s $B
expect timeout          "d['errors']['timeout']>0" -t1 -c1 -d3s --timeout 1s ${B}hang
expect source-ip        "d['errors']['total']==0 and d['requests']>0" -t1 -c2 -d1s --source-ip 127.0.0.1 $B
if [ "$(uname -s)" = Linux ]; then   # 127.0.0.0/8 is all loopback on Linux: the server must see .2
  expect source-ip-peer "d['errors']['total']==0 and d['requests']>0" -t1 -c2 -d1s --source-ip 127.0.0.2 --expect-body 127.0.0.2 ${B}peer
fi
for bad in "--source-ip ::1" "--source-ip nope" "--source-ip 127.0.0.1:80" "--no-keepalive -p 2"; do
  "$BIN" -t1 -c2 -d1s $bad $B >/dev/null 2>&1; rc=$?
  if [ $rc -eq 1 ]; then echo "ok   lifecycle-invalid $bad"; else echo "FAIL lifecycle-invalid $bad rc=$rc"; fail=1; fi
done

# P17: -p batches any request source. pipecount.py reports how many requests
# arrived in the first read of a connection: a batch is written in one go.
pipecount() {   # name expected-count expected-warnings wperfk-args...
  local name=$1 want=$2 warns=$3 port=$((18310+OFF)); shift 3
  $PY tests/pipecount.py $port > "$tmp/pc.out" & local pc=$!
  sleep 0.4
  "$BIN" -t1 -c1 -d1s "$@" http://127.0.0.1:$port/ > "$tmp/pc.log" 2>&1
  wait $pc
  local got w; got=$(tr -d '\r\n' < "$tmp/pc.out"); w=$(grep -c 'warning: -p' "$tmp/pc.log")
  if [ "$got" = "$want" ] && [ "$w" = "$warns" ]; then echo "ok   $name"
  else echo "FAIL $name: $got requests in the first read (want $want), $w -p warnings (want $warns)"; fail=1; fi
}
printf 'GET http://127.0.0.1:%d/a\n\nGET http://127.0.0.1:%d/b\n' $((18310+OFF)) $((18310+OFF)) > "$tmp/pc-targets.txt"
pipecount pipeline-targets 4 0 -p 4 --targets "$tmp/pc-targets.txt"
pipecount pipeline-dynamic 4 0 -p 4 -s scripts/counter.lua
pipecount pipeline-static  5 0 -p 5
pipecount pipeline-script  3 1 -p 2 -s scripts/pipeline.lua   # request() pipelines itself: -p ignored
# end to end: every pipelined response is paired with its request
# (counter.lua requests /0, /1, ...: the test server answers /204 with 204)
expect pipeline-dynamic-run "d['pipeline']==4 and d['requests']>20 and d['errors']['total']==0 and set(d['status_codes'])<={'200','204'}" \
       -t1 -c2 -d1s -p 4 -s scripts/counter.lua $B
expect pipeline-targets-rate "d['pipeline']==4 and d['errors']['total']==0 and d['rate_achieved_pct']>80" \
       -t1 -c2 -d2s -R 200 -p 4 --targets "$tmp/targets.txt"

# P18: --stages. Rate stages complete exactly the requests their ramps schedule
# (areas: 50, 100, 0 for the step, 200); per-stage stats; achieved from the curve.
expect stages-rate      "d['mode']=='rate' and [s['requests'] for s in d['stages']]==[50,100,0,200] and min(s['achieved_pct'] or 100 for s in d['stages'])>=95 and d['errors']['total']==0 and d['rate_achieved_pct']>=95" \
       -t1 -c4 --stages 1s:100,1s:100,0s:200,1s:200 --threshold 'achieved>=90%' $B
expect stages-conns     "d['mode']=='closed' and d['connections']==4 and d['errors']['total']==0 and all(s['requests']>0 for s in d['stages'] if s['duration_s']>0) and d['stages'][1]['achieved_pct'] is None" \
       -t2 --stages 0s:4c,1s:4c,0s:2c,1s:2c $B

# P24: --busy-poll spins before the loop sleeps, but never past a send timer:
# the rate schedule is still met exactly.
# P26: plain -R uses one schedule for all connections and opens them at once (wrk2 opened them 5 ms
# apart: 400 connections took 2 s); an uneven -t/-c split opens every connection; no calibration,
# so a run past 10 s keeps its first seconds and its interval lines add up to its latency.
expect rate-no-stagger  "d['connections_opened']==400 and d['rate_achieved_pct']>=95 and d['errors']['total']==0" -t1 -c400 -d2s -R400 $B
expect rate-uneven-split "d['connections_opened']==10 and d['rate_achieved_pct']>=95" -t3 -c10 -d2s -R200 $B
"$BIN" --json --interval-out "$tmp/cal.jsonl" -t1 -c4 -d12s -R100 $B > "$tmp/cal.json" 2>"$tmp/cal.err"
if ! grep -q calibration "$tmp/cal.err" "$tmp/cal.json" && $PY -c "
import json,sys
d=json.load(open(sys.argv[1])); iv=[json.loads(l) for l in open(sys.argv[2])]
n=sum(i['latency']['hist']['count'] for i in iv)
sys.exit(0 if n==d['requests']>=1150 and max(i['latency']['max'] for i in iv)==d['latency']['max'] else 1)" "$tmp/cal.json" "$tmp/cal.jsonl"
then echo "ok   rate-no-calibration"; else echo "FAIL rate-no-calibration"; cat "$tmp/cal.json" "$tmp/cal.err"; fail=1; fi
expect busy-poll-closed "d['errors']['total']==0 and d['requests']>0" -t1 -c2 -d1s --busy-poll 20us $B
expect busy-poll-rate   "[s['requests'] for s in d['stages']]==[50,100] and d['errors']['total']==0 and d['rate_achieved_pct']>=95" \
       -t1 -c4 --stages 1s:100,1s:100 --busy-poll 500 $B
for bad in 20ms x -1; do
  "$BIN" -t1 -c2 -d1s --busy-poll "$bad" $B >/dev/null 2>&1; rc=$?
  if [ $rc -eq 1 ]; then echo "ok   busy-poll-invalid $bad"; else echo "FAIL busy-poll-invalid $bad rc=$rc"; fail=1; fi
done
if [ "$(uname -s)" = Linux ]; then   # the ramp really closes connections: 6 open, then 2
  "$BIN" -t2 --stages 0s:6c,2s:6c,0s:2c,2s:2c http://127.0.0.1:$HTTP/ >/dev/null 2>&1 & st=$!
  hexport=$(printf '%04X' $HTTP)
  open_now() { awk -v p=":$hexport" '$3 ~ p"$" && $4 == "01"' /proc/net/tcp | wc -l; }
  sleep 1; n1=$(open_now); sleep 2; n2=$(open_now); wait $st
  if [ "$n1" = 6 ] && [ "$n2" = 2 ]; then echo "ok   stages-conns-close"; else echo "FAIL stages-conns-close: $n1 then $n2 open (want 6 then 2)"; fail=1; fi
fi
"$BIN" -t1 -c2 --stages 1s:50,1s:50 --hist-out "$tmp/s1.hist" $B >/dev/null 2>&1
"$BIN" -t1 -c2 --stages 1s:50,1s:50 --hist-out "$tmp/s2.hist" $B >/dev/null 2>&1
"$BIN" merge --json "$tmp/s1.hist" "$tmp/s2.hist" > "$tmp/sm.json" 2>/dev/null
if $PY -c "import json,sys;d=json.load(open(sys.argv[1]));sys.exit(0 if d['requests']==150 and d['rate_achieved_pct']>=95 else 1)" "$tmp/sm.json"
then echo "ok   stages-merge"; else echo "FAIL stages-merge"; cat "$tmp/sm.json"; fail=1; fi
for bad in "--stages 1s:10 -R 10" "--stages 1s:10 -d 5s" "--stages 1s:10 --warmup 1s" "--stages 1s" "--stages 1s:10,1s:5c" "--stages 1s:5c --threshold achieved>=90%"; do
  "$BIN" -t1 -c2 $bad $B >/dev/null 2>&1; rc=$?
  if [ $rc -eq 1 ]; then echo "ok   stages-invalid $bad"; else echo "FAIL stages-invalid $bad rc=$rc"; fail=1; fi
done

# P19: --interval-out. One line per interval, in order, aligned to the run origin (after
# --warmup); the lines' counts add up to the --json totals and their histograms, bucket
# by bucket, to the run's (--hist-out); merge --intervals adds the nodes' lines per index.
ivrun() { # name, wperfk-args...
  local name=$1; shift
  "$BIN" -t2 -c4 --interval-out "$tmp/$name.jsonl" --hist-out "$tmp/$name.hist" --json "$@" > "$tmp/$name.json" 2>"$tmp/err" || true
}
ivrun iv-closed -d2s --interval 500ms $B
ivrun iv-rate   -d2s --interval 500ms -R 200 --warmup 1s $B
ivrun iv-rate2  -d2s --interval 500ms -R 200 --warmup 1s $B
ivrun iv-stages --stages 1s:100,0s:200,1s:200 $B
if $PY - "$tmp" <<'PYEOF2'
import json, sys
t = sys.argv[1]
def hist(path, name):   # the bucket counts of one section of a --hist-out file
    c, cur = {}, None
    for l in open(path):
        if l.startswith('hist '): cur = l.split()[1]; continue
        if l.startswith('end'): cur = None; continue
        if cur == name: i, n = map(int, l.split()); c[i] = n
    return c
def add(c, pairs):
    for i, n in pairs: c[i] = c.get(i, 0) + n
for name, n, rate in (('iv-closed', 4, False), ('iv-rate', 4, True), ('iv-stages', 2, True)):
    d = json.load(open('%s/%s.json' % (t, name)))
    L = [json.loads(l) for l in open('%s/%s.jsonl' % (t, name))]
    assert [l['interval'] for l in L] == list(range(n)), (name, [l['interval'] for l in L])
    step = L[0]['end_us'] - L[0]['start_us']
    assert all(l['start_us'] == i * step and l['nodes'] == 1 for i, l in enumerate(L)), name
    assert L[-1]['end_us'] <= d['runtime_us'] and L[-1]['end_us'] > L[-1]['start_us'], name
    for k in ('requests', 'bytes'):
        assert sum(l[k] for l in L) == d[k], (name, k, sum(l[k] for l in L), d[k])
    for k in d['errors']:
        assert sum(l['errors'][k] for l in L) == d['errors'][k], (name, k)
    codes = {}
    for l in L:
        for c, v in l['status_codes'].items(): codes[c] = codes.get(c, 0) + v
    assert codes == d['status_codes'], name
    for key, sect in (('latency', 'latency'), ('latency_uncorrected', 'u_latency')):
        if not rate and key == 'latency_uncorrected':
            assert key not in L[0]; continue
        c = {}
        for l in L: add(c, l[key]['hist']['counts'])
        assert c == hist('%s/%s.hist' % (t, name), sect), (name, key)
        assert sum(c.values()) == sum(l[key]['hist']['count'] for l in L), name
    assert all(l['stage'] is None for l in L) if name != 'iv-stages' else [l['stage'] for l in L] == [0, 2], name
PYEOF2
then echo "ok   interval-out"; else echo "FAIL interval-out"; cat "$tmp/err"; fail=1; fi
# the run's own p50/p99/max from the merged lines equal --json's (merge recomputes them)
"$BIN" merge --intervals "$tmp/iv-rate.jsonl" "$tmp/iv-rate2.jsonl" > "$tmp/ivm.jsonl" 2>"$tmp/err"; rc=$?
if [ $rc -eq 0 ] && $PY - "$tmp" <<'PYEOF2'
import json, sys
t = sys.argv[1]
A, B, M = ([json.loads(l) for l in open('%s/%s.jsonl' % (t, f))] for f in ('iv-rate', 'iv-rate2', 'ivm'))
assert [m['interval'] for m in M] == sorted({l['interval'] for l in A + B})
for m in M:
    parts = [l for l in A + B if l['interval'] == m['interval']]
    assert m['nodes'] == len(parts) and m['requests'] == sum(p['requests'] for p in parts), m['interval']
    for key in ('latency', 'latency_uncorrected'):
        assert m[key]['hist']['count'] == sum(p[key]['hist']['count'] for p in parts)
        assert m[key]['max'] == max(p[key]['max'] for p in parts)
PYEOF2
then echo "ok   merge-intervals"; else echo "FAIL merge-intervals rc=$rc"; cat "$tmp/err"; fail=1; fi
# all lines of one run merged into one histogram give the run's percentiles
$PY - "$tmp/iv-rate.jsonl" > "$tmp/ivone.jsonl" <<'PYEOF2'
import json, sys
for l in open(sys.argv[1]):
    d = json.loads(l); d['interval'] = 0; print(json.dumps(d))
PYEOF2
"$BIN" merge --intervals "$tmp/ivone.jsonl" > "$tmp/ivall.jsonl" 2>"$tmp/err"
if $PY -c "
import json,sys
m=json.load(open(sys.argv[1])); d=json.load(open(sys.argv[2]))
for k in ('latency','latency_uncorrected'):
    assert all(m[k][p]==d[k][p] for p in ('p50','p99','max','min')), (k, m[k], d[k])
assert m['requests']==d['requests']" "$tmp/ivall.jsonl" "$tmp/iv-rate.json"
then echo "ok   interval-percentiles"; else echo "FAIL interval-percentiles"; cat "$tmp/ivall.jsonl" "$tmp/err" | head -c 2000; fail=1; fi
if "$BIN" -t1 -c2 -d1s --interval-out - $B 2>&1 >/dev/null | grep -q '^{"interval":0,'; then echo "ok   interval-stderr"
else echo "FAIL interval-stderr"; fail=1; fi
for bad in "--interval 50ms --interval-out $tmp/x" "--interval 1s" "--interval-out /nonexistent/dir/x"; do
  "$BIN" -t1 -c2 -d1s $bad $B >/dev/null 2>&1; rc=$?
  if [ $rc -eq 1 ]; then echo "ok   interval-invalid $bad"; else echo "FAIL interval-invalid $bad rc=$rc"; fail=1; fi
done
# P20: per-target stats. Each target's requests match what the server saw, errors
# land on the target that caused them (also when -p pipelines targets), and the
# slow target's latency is its own.
cat > "$tmp/pt.txt" <<EOF
GET http://127.0.0.1:$HTTP/pt-a

POST http://127.0.0.1:$HTTP/expect-post

GET http://127.0.0.1:$HTTP/slow
EOF
pt_check() {   # name wperfk-args...
  local name=$1; shift
  reset
  "$BIN" --json "$@" --targets "$tmp/pt.txt" 2>"$tmp/err" > "$tmp/out.json"
  if hits | $PY -c "
import json, sys
h = json.load(sys.stdin); d = json.load(open(sys.argv[1])); t = d['targets']
assert [x['url'].rsplit('/', 1)[1] for x in t] == ['pt-a', 'expect-post', 'slow'], t
assert [x['method'] for x in t] == ['GET', 'POST', 'GET']
seen = [h.get('GET /pt-a', 0), h.get('POST /expect-post', 0), h.get('GET /slow', 0)]
assert sum(x['requests'] for x in t) == d['requests'] > 0
for x, s in zip(t, seen): assert 0 <= s - x['requests'] <= d['connections'] * d['pipeline'], (x, s)
assert [x['errors']['status'] for x in t] == [0, t[1]['requests'], 0] and t[1]['requests'] > 0
assert t[1]['errors']['total'] == d['errors']['status'] == d['errors']['total']
assert d['pipeline'] > 1 or t[0]['latency']['p50'] < 30000 <= t[2]['latency']['p50'], t
" "$tmp/out.json"; then echo "ok   $name"; else echo "FAIL $name"; cat "$tmp/out.json" "$tmp/err"; fail=1; fi
}
pt_check targets-stats        -t2 -c4 -d1s
pt_check targets-stats-rate   -t1 -c3 -d2s -R 30   # 100 ms per connection: twice /slow's 50 ms
pt_check targets-stats-pipe   -t1 -c2 -d1s -p 3
out=$("$BIN" -t1 -c2 -d1s --latency --targets "$tmp/pt.txt" 2>&1)
if echo "$out" | grep -q "^Targets" && echo "$out" | grep -qE "^ +3  GET +http://127.0.0.1:$HTTP/slow"; then echo "ok   targets-table"
else echo "FAIL targets-table"; echo "$out"; fail=1; fi
expect targets-null     "d['targets'] is None" -t1 -c2 -d1s $B

# P21: targets on two origins (http and https, the second via --resolve). Both get
# requests with their own Host, connections split by targets per origin (3:1 of 4),
# and the per-target stats stay right.
cat > "$tmp/mo.txt" <<EOF
GET http://127.0.0.1:$HTTP/mo-a

GET http://127.0.0.1:$HTTP/mo-b

POST http://127.0.0.1:$HTTP/expect-post

GET https://wperfk.invalid:$HTTPS/mo-c
EOF
hits_tls() { $PY -c "import json,ssl,urllib.request as u;print(json.dumps(json.load(u.urlopen('https://localhost:$HTTPS/__hits',context=ssl._create_unverified_context()))))"; }
mo_check() {   # name wperfk-args...
  local name=$1; shift
  reset; $PY -c "import ssl,urllib.request as u;u.urlopen('https://localhost:$HTTPS/__reset',context=ssl._create_unverified_context())"
  "$BIN" --json "$@" --resolve wperfk.invalid:$HTTPS:127.0.0.1 --targets "$tmp/mo.txt" 2>"$tmp/err" > "$tmp/out.json"
  hits > "$tmp/h1.json"; hits_tls > "$tmp/h2.json"
  if $PY -c "
import json, sys
d = json.load(open(sys.argv[1])); h1 = json.load(open(sys.argv[2])); h2 = json.load(open(sys.argv[3]))
t, o = d['targets'], d['origins']
assert [(x['origin'], x['targets'], x['connections']) for x in o] == [('http://127.0.0.1:$HTTP', 3, 3), ('https://wperfk.invalid:$HTTPS', 1, 1)], o
seen = [h1.get('GET /mo-a', 0), h1.get('GET /mo-b', 0), h1.get('POST /expect-post', 0), h2.get('GET /mo-c', 0)]
assert all(s > 0 for s in seen), seen
for x, s in zip(t, seen): assert 0 <= s - x['requests'] <= d['pipeline'] * 3, (x, s)
assert h1.get('Host 127.0.0.1:$HTTP', 0) == sum(seen[:3]) and h2.get('Host wperfk.invalid:$HTTPS', 0) == seen[3], (h1, h2)
assert [x['errors']['status'] for x in t] == [0, 0, t[2]['requests'], 0] == [0, 0, d['errors']['total'], 0]
assert d['tls_handshakes'] >= 1 and d['connections_opened'] >= 4
" "$tmp/out.json" "$tmp/h1.json" "$tmp/h2.json"; then echo "ok   $name"; else echo "FAIL $name"; cat "$tmp/out.json" "$tmp/err" "$tmp/h1.json" "$tmp/h2.json"; fail=1; fi
}
mo_check origins             -t2 -c4 -d1s
mo_check origins-rate-pipe   -t1 -c4 -d2s -R 200 -p 2
if "$BIN" -t1 -c4 -d1s --resolve wperfk.invalid:$HTTPS:127.0.0.1 --targets "$tmp/mo.txt" 2>&1 | grep -q "2 origins: http://127.0.0.1:$HTTP (3 conns), https://wperfk.invalid:$HTTPS (1 conns)"
then echo "ok   origins-header"; else echo "FAIL origins-header"; fail=1; fi
for bad in "-t1 -c1"; do
  "$BIN" $bad -d1s --resolve wperfk.invalid:$HTTPS:127.0.0.1 --targets "$tmp/mo.txt" >/dev/null 2>&1; rc=$?
  if [ $rc -eq 1 ]; then echo "ok   origins-invalid $bad"; else echo "FAIL origins-invalid $bad rc=$rc"; fail=1; fi
done
# P22: HTTP/2. h2server.py needs the Python h2 module (pip install h2).
cat > "$tmp/h2resp.lua" <<'LUA'
local n = 0
response = function(status, headers, body)   -- gRPC-style: grpc-status arrives as a trailer (HTTP/2 and HTTP/3)
  if status == 200 and headers["grpc-status"] == "0" and headers["content-type"] == "application/json" and #body == 5 then n = n + 1 end
  if n == 3 then io.stderr:write("H2_RESPONSE_OK\n") end
end
LUA
if $PY -c "import h2" 2>/dev/null; then
  H2C=$((18085+OFF)); H2S=$((18446+OFF)); H2MAX=$((18086+OFF)); H2ALPN=$((18447+OFF))
  $PY tests/h2server.py $H2C </dev/null >/dev/null 2>&1 & q1=$!
  $PY tests/h2server.py $H2S "$tmp/c.pem" "$tmp/k.pem" </dev/null >/dev/null 2>&1 & q2=$!
  WPK_H2_MAX=4 $PY tests/h2server.py $H2MAX </dev/null >/dev/null 2>&1 & q3=$!
  WPK_ALPN=http/1.1 $PY tests/h2server.py $H2ALPN "$tmp/c.pem" "$tmp/k.pem" </dev/null >/dev/null 2>&1 & q4=$!
  sleep 1.5
  C=http://127.0.0.1:$H2C; S=https://localhost:$H2S
  h2hits() { $PY -c "import json,sys,socket;import h2.connection as c;s=socket.create_connection(('127.0.0.1',$1));h=c.H2Connection();h.initiate_connection();h.send_headers(1,[(':method','GET'),(':path','/__$2'),(':scheme','http'),(':authority','x')],end_stream=True);s.sendall(h.data_to_send());b=b''
import h2.events as e
while True:
  d=s.recv(65536)
  if not d: break
  done=False
  for ev in h.receive_data(d):
    if isinstance(ev,e.DataReceived): b+=ev.data
    if isinstance(ev,e.StreamEnded): done=True
  s.sendall(h.data_to_send())
  if done: break
print(b.decode() or '{}')"; }
  ok200="d['errors']['total']==0 and set(d['status_codes'])=={'200'} and d['requests']>0"
  expect h2c-closed       "d['protocol']=='h2c' and $ok200"                      -t1 -c2 -d1s --h2c $C/
  expect h2c-rate         "$ok200 and d['rate_achieved_pct']>=90"                -t1 -c2 -d2s -R200 --h2c $C/
  expect h2-tls-closed    "d['protocol']=='h2' and $ok200 and d['tls_handshakes']==2" -t1 -c2 -d1s --http2 $S/
  expect h2-tls-rate      "$ok200 and d['rate_achieved_pct']>=90"                -t1 -c2 -d2s -R200 -p 4 --http2 $S/
  h2hits $H2C reset >/dev/null
  # -p 8: 8 streams in flight per connection (50 ms responses: ~2 x 8 / 50 ms = 320 req/s)
  expect h2c-streams      "$ok200 and d['pipeline']==8 and d['requests']>150"    -t1 -c2 -d1s -p 8 --h2c $C/slow
  if h2hits $H2C hits | $PY -c "import json,sys; sys.exit(0 if json.load(sys.stdin).get('max_streams')==8 else 1)"
  then echo "ok   h2c-streams-concurrent"; else echo "FAIL h2c-streams-concurrent"; h2hits $H2C hits; fail=1; fi
  # the server allows 4 (SETTINGS_MAX_CONCURRENT_STREAMS): never more, and no refused streams
  expect h2c-max-streams  "$ok200 and d['requests']>50"                          -t1 -c1 -d1s -p 8 --h2c http://127.0.0.1:$H2MAX/slow
  if h2hits $H2MAX hits | $PY -c "import json,sys; sys.exit(0 if json.load(sys.stdin).get('max_streams')==4 else 1)"
  then echo "ok   h2c-max-streams-respected"; else echo "FAIL h2c-max-streams-respected"; h2hits $H2MAX hits; fail=1; fi
  printf 'GET %s/t-get\n\nPOST %s/expect-post\nX-Test: 1\n@%s\n' $C $C "$(native "$tmp/tbody")" > "$tmp/h2targets.txt"
  h2hits $H2C reset >/dev/null
  expect h2c-targets      "$ok200"                                               -t1 -c2 -d1s -p 4 --h2c --targets "$tmp/h2targets.txt"
  if h2hits $H2C hits | $PY -c "import json,sys; h=json.load(sys.stdin); a,b=h.get('GET /t-get',0),h.get('POST /expect-post',0); sys.exit(0 if a>0 and b>0 and abs(a-b)<=8 else 1)"
  then echo "ok   h2c-targets-round-robin"; else echo "FAIL h2c-targets-round-robin"; h2hits $H2C hits; fail=1; fi
  expect h2-cli-request   "$ok200" -t1 -c2 -d1s --http2 -m POST --body-file "$tmp/body" -H "X-Test: 1" -H "Connection: keep-alive" $S/expect-post
  expect h2c-dynamic      "d['errors']['total']==0 and d['requests']>20 and set(d['status_codes'])<={'200','204'}" -t1 -c2 -d1s -p 4 -s scripts/counter.lua --h2c $C/
  expect h2c-lua-response "$ok200" -t1 -c2 -d1s -p 4 -s "$tmp/h2resp.lua" --h2c $C/trailers
  grep -q H2_RESPONSE_OK "$tmp/err" || { echo "FAIL h2c-lua-response (trailers)"; cat "$tmp/err"; fail=1; }
  expect h2c-expect-status "rc==3 and d['errors']['mismatch']==d['requests']>0" -t1 -c2 -d1s -p 2 --h2c --expect-status 204 $C/
  expect h2-expect-body   "rc==0 and $ok200"                         -t1 -c2 -d1s -p 2 --http2 --expect-body token $S/
  expect h2c-requests     "d['requests']==50 and d['stopped_by']=='requests'" -t2 -c4 -n 50 -d 20s -p 8 --h2c $C/
  # GOAWAY after every response: reconnects, not errors (streams above its last id were never processed)
  expect h2c-goaway       "$ok200 and d['reconnects']>=d['requests']-2" -t1 -c2 -d1s -p 8 --h2c $C/goaway
  # RST_STREAM: errors.reset, not read errors
  expect h2c-rst          "d['requests']==0 and d['errors']['reset']>0 and d['errors']['read']==0" -t1 -c2 -d1s --h2c $C/rst
  expect h2c-no-keepalive "$ok200 and d['reconnects']>=d['requests']-2 and d['connections_opened']>=d['requests']" -t1 -c2 -d1s --no-keepalive --h2c $C/
  expect h2c-timeout      "d['errors']['timeout']>0" -t1 -c1 -d3s -p 2 --timeout 1s --h2c $C/hang
  # coordinated omission over h2: one stream (-p 1), the response freezes once for 1 s
  h2hits $H2C reset >/dev/null
  expect h2c-co-corrected "d['latency']['p99']>=800000 and d['latency']['p90']>=300000 and d['latency_uncorrected']['p99']<300000" \
         -t1 -c1 -d4s -R100 --h2c $C/stall
  expect h2c-stages-rate  "[s['requests'] for s in d['stages']]==[50,100,0,200] and d['errors']['total']==0" \
         -t1 -c4 -p 2 --h2c --stages 1s:100,1s:100,0s:200,1s:200 $C/
  "$BIN" -t1 -c1 -d1s --http2 https://localhost:$H2ALPN/ >"$tmp/alpn.log" 2>&1; rc=$?
  if [ $rc -eq 1 ] && grep -q "did not select HTTP/2" "$tmp/alpn.log"; then echo "ok   h2-alpn-refused"
  else echo "FAIL h2-alpn-refused rc=$rc"; cat "$tmp/alpn.log"; fail=1; fi
  for bad in "--http2 $C/" "--h2c $S/"; do
    "$BIN" -t1 -c2 -d1s $bad >/dev/null 2>&1; rc=$?
    if [ $rc -eq 1 ]; then echo "ok   h2-invalid $bad"; else echo "FAIL h2-invalid $bad rc=$rc"; fail=1; fi
  done
  kill $q1 $q2 $q3 $q4 2>/dev/null
else
  echo "skip http2 (Python module h2 missing: pip install h2)"
fi

# P23: HTTP/3, when built in (OpenSSL >= 3.5). h3server.py needs aioquic (pip install aioquic).
if ! "$BIN" -v 2>/dev/null | grep -q "HTTP/2, HTTP/3"; then
  "$BIN" -t1 -c1 -d1s --http3 https://localhost:$HTTPS/ >"$tmp/h3.log" 2>&1; rc=$?
  if [ $rc -eq 1 ] && grep -q "built without HTTP/3" "$tmp/h3.log"; then echo "ok   h3-not-built"
  else echo "FAIL h3-not-built rc=$rc"; cat "$tmp/h3.log"; fail=1; fi
  echo "skip http3 (built without HTTP/3)"
elif $PY -c "import aioquic" 2>/dev/null; then
  H3=$((18448+OFF)); H3MAX=$((18449+OFF))
  $PY tests/h3server.py $H3 "$tmp/c.pem" "$tmp/k.pem" </dev/null >/dev/null 2>&1 & r1=$!
  WPK_H3_MAX=4 $PY tests/h3server.py $H3MAX "$tmp/c.pem" "$tmp/k.pem" </dev/null >/dev/null 2>&1 & r2=$!
  sleep 2
  Q=https://localhost:$H3
  h3hits() { $PY -c "import urllib.request as u;print(u.urlopen('http://127.0.0.1:$1/__$2').read().decode())"; }
  ok200="d['errors']['total']==0 and set(d['status_codes'])=={'200'} and d['requests']>0"
  expect h3-closed        "d['protocol']=='h3' and $ok200 and d['connections_opened']==2 and d['tls_handshakes']==2" -t1 -c2 -d1s --http3 $Q/
  expect h3-rate          "$ok200 and d['rate_achieved_pct']>=90"          -t1 -c2 -d2s -R200 --http3 $Q/
  h3hits $H3 reset >/dev/null
  expect h3-streams       "$ok200 and d['pipeline']==8 and d['requests']>150" -t1 -c2 -d1s -p 8 --http3 $Q/slow
  if h3hits $H3 hits | $PY -c "import json,sys; sys.exit(0 if json.load(sys.stdin).get('max_streams')==8 else 1)"
  then echo "ok   h3-streams-concurrent"; else echo "FAIL h3-streams-concurrent"; h3hits $H3 hits; fail=1; fi
  expect h3-max-streams   "$ok200 and d['requests']>50"                    -t1 -c1 -d1s -p 8 --http3 https://localhost:$H3MAX/slow
  if h3hits $H3MAX hits | $PY -c "import json,sys; sys.exit(0 if json.load(sys.stdin).get('max_streams')==4 else 1)"
  then echo "ok   h3-max-streams-respected"; else echo "FAIL h3-max-streams-respected"; h3hits $H3MAX hits; fail=1; fi
  printf 'GET %s/t-get\n\nPOST %s/expect-post\nX-Test: 1\n@%s\n' $Q $Q "$(native "$tmp/tbody")" > "$tmp/h3targets.txt"
  h3hits $H3 reset >/dev/null
  expect h3-targets       "$ok200"                                         -t1 -c2 -d1s -p 4 --http3 --targets "$tmp/h3targets.txt"
  if h3hits $H3 hits | $PY -c "import json,sys; h=json.load(sys.stdin); a,b=h.get('GET /t-get',0),h.get('POST /expect-post',0); sys.exit(0 if a>0 and b>0 and abs(a-b)<=8 else 1)"
  then echo "ok   h3-targets-round-robin"; else echo "FAIL h3-targets-round-robin"; h3hits $H3 hits; fail=1; fi
  expect h3-cli-request   "$ok200" -t1 -c2 -d1s --http3 -m POST --body-file "$tmp/body" -H "X-Test: 1" $Q/expect-post
  expect h3-lua-response  "$ok200" -t1 -c2 -d1s -p 4 -s "$tmp/h2resp.lua" --http3 $Q/trailers
  grep -q H2_RESPONSE_OK "$tmp/err" || { echo "FAIL h3-lua-response (trailers)"; cat "$tmp/err"; fail=1; }
  expect h3-expect-status "rc==3 and d['errors']['mismatch']==d['requests']>0" -t1 -c2 -d1s --http3 --expect-status 204 $Q/
  expect h3-requests      "d['requests']==50 and d['stopped_by']=='requests'" -t2 -c4 -n 50 -d 20s -p 8 --http3 $Q/
  # GOAWAY, then the server closes: reconnects, not errors
  expect h3-goaway        "$ok200 and d['reconnects']>=d['requests']-2"   -t1 -c2 -d1s -p 8 --http3 $Q/goaway
  expect h3-rst           "d['requests']==0 and d['errors']['reset']>0 and d['errors']['read']==0" -t1 -c2 -d1s --http3 $Q/rst
  expect h3-no-keepalive  "$ok200 and d['reconnects']>=d['requests']-2 and d['connections_opened']>=d['requests']" -t1 -c2 -d1s --no-keepalive --http3 $Q/
  h3hits $H3 reset >/dev/null
  expect h3-co-corrected  "d['latency']['p99']>=800000 and d['latency']['p90']>=300000 and d['latency_uncorrected']['p99']<300000" \
         -t1 -c1 -d4s -R100 --http3 $Q/stall
  expect h3-verify-fail   "d['requests']==0 and d['errors']['connect']>0" -t1 -c1 -d1s --verify --http3 $Q/
  expect h3-refused       "d['requests']==0 and d['errors']['connect']>0 and d['connections_opened']==0" -t1 -c1 -d1s --http3 https://localhost:$((18450+OFF))/
  for bad in "--http3 http://127.0.0.1:$H3/" "--http3 --unix-socket $tmp/x.sock $Q/"; do
    "$BIN" -t1 -c2 -d1s $bad >/dev/null 2>&1; rc=$?
    if [ $rc -eq 1 ]; then echo "ok   h3-invalid $bad"; else echo "FAIL h3-invalid $bad rc=$rc"; fail=1; fi
  done
  kill $r1 $r2 2>/dev/null
else
  echo "skip http3 (Python module aioquic missing: pip install aioquic)"
fi

PROM=$((18990+OFF))
"$BIN" -t1 -c2 -d3s --prometheus 127.0.0.1:$PROM $B >/dev/null 2>&1 & pp=$!
sleep 1.5
if $PY - $PROM <<'PYEOF2'
import sys, urllib.request as u
body = u.urlopen("http://127.0.0.1:%s/metrics" % sys.argv[1], timeout=5).read().decode()
vals = dict(l.rsplit(" ", 1) for l in body.splitlines() if l and not l.startswith("#"))
assert float(vals["wperfk_requests_total"]) > 0 and vals["wperfk_running"] == "1", body
assert "# TYPE wperfk_latency_seconds summary" in body
PYEOF2
then echo "ok   prometheus"; else echo "FAIL prometheus"; fail=1; fi
wait $pp
exit $fail
