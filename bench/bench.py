#!/usr/bin/env python3
"""Benchmark wperfk against other HTTP load generators, and gate CI on wrk/wrk2.

    bench/bench.py [--tools wperfk,wperfk-busy,wrk,wrk2,oha,vegeta,bombardier,k6] [--scenarios ...]
                   [--repeat 3] [--duration 10] [--rate 20000] [--gate] [--out results]

Tools are found on PATH, or given as NAME=PATH (e.g. --tools wperfk=./wperfk,wrk=/opt/wrk);
missing ones are skipped. wperfk-busy is wperfk (the same binary unless given) with
--busy-poll 20us, closed loop only. The server is bench/server (Go, standard library), built on first
use. On Linux the client and server are pinned to separate CPUs with taskset (--client-cpus,
--server-cpus; default: client on the last CPU, server on the rest).

Scenarios (each tool runs only the ones it supports):
  throughput  closed loop, 64 connections: req/s and client CPU per request
  rate        open loop at --rate, 64 connections: client CPU per request at a fixed load
  conns       closed loop, 2000 connections: peak client memory
  latency     open loop at 1000 req/s, 10 connections: p50/p99 the tool reports (its own floor)

Client CPU and peak memory come from wait4(): what the kernel charged the tool, not what it
says. When the server is the bottleneck every tool shows similar req/s, so CPU per request is
the number that separates them.

On one host, a client that sleeps between responses makes the server pay for a cross-CPU
wakeup per response, so a busier client gets more req/s from the same server (P24: that is
most of oha's lead). wperfk-busy shows what wperfk gets without that cost.

--gate: throughput against wrk and rate against wrk2 (median of --repeat runs). Exit 1 if
wperfk's req/s falls below --rps-tolerance x wrk's, its closed-loop CPU per request rises
above wrk's / --tolerance, or its rate-mode CPU per request above --rate-cpu-budget x wrk2's.
req/s gets the looser tolerance because it is the noisier number on shared runners (±20% run
to run, against ±5% for CPU per request).
That budget is separate because wperfk schedules sends to ~0.1 ms where wrk2 rounds to
whole milliseconds and sends in bursts: more wakeups, by design (P16). Since P26 the sends are
also spaced evenly across all connections (wrk2's 5 ms connection stagger clustered them), which
costs more wakeups again: about 1.4-1.5x wrk2's CPU per request at 20k req/s on one thread
on a 2-vCPU VM, and a steady 1.75x on GitHub's ubuntu-24.04 runners (wrk2 8.1, wperfk 14.2 us/req,
within 2% over 5 runs), hence 2.0x.
"""
import argparse, json, os, re, resource, shutil, socket, statistics, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
SCENARIOS = {
    'throughput': dict(conns=64,   rate=None),
    'rate':       dict(conns=64,   rate='RATE'),
    'conns':      dict(conns=2000, rate=None),
    'latency':    dict(conns=10,   rate=1000),
}
TOOLS = ['wperfk', 'wperfk-busy', 'wrk', 'wrk2', 'oha', 'vegeta', 'bombardier', 'k6']


# ---------- parsing helpers

def to_us(value, unit):
    return float(value) * {'ns': 1e-3, 'us': 1, 'µs': 1, 'ms': 1e3, 's': 1e6, 'm': 6e7}[unit]

def wrk_text(out, pct_re):
    """wrk and wrk2 text output: Requests/sec, total requests, p50/p99 from --latency / -L."""
    r = {}
    m = re.search(r'(\d+) requests in', out);       r['requests'] = int(m.group(1)) if m else None
    m = re.search(r'Requests/sec:\s+([\d.]+)', out); r['rps'] = float(m.group(1)) if m else None
    for p in ('50', '99'):
        m = re.search(pct_re % p + r'\s+([\d.]+)(us|ms|s|m)\b', out, re.M)
        r['p' + p] = to_us(*m.groups()) if m else None
    return r


# ---------- tool adapters: argv for a scenario, and a parser for its output

class Tool:
    rate_only = closed_only = False
    def __init__(self, name, path): self.name, self.path = name, path
    def supports(self, rate):
        return not (self.rate_only and not rate) and not (self.closed_only and rate)

class Wperfk(Tool):
    def argv(self, url, c, d, rate, t, tmp):
        return [self.path, f'-t{t}', f'-c{c}', f'-d{d}s', '--json'] + (['-R', str(rate)] if rate else []) + [url]
    def parse(self, out, tmp):
        j = json.loads(out)
        return dict(requests=j['requests'], rps=j['requests_per_sec'],
                    p50=j['latency']['p50'], p99=j['latency']['p99'])

class WperfkBusy(Wperfk):
    closed_only = True
    def argv(self, url, c, d, rate, t, tmp):
        return super().argv(url, c, d, rate, t, tmp)[:-1] + ['--busy-poll', '20us', url]

class Wrk(Tool):
    closed_only = True
    def argv(self, url, c, d, rate, t, tmp):
        return [self.path, f'-t{t}', f'-c{c}', f'-d{d}s', '--latency', url]
    def parse(self, out, tmp):
        return wrk_text(out, r'^\s+%s%%')

class Wrk2(Tool):
    rate_only = True
    def argv(self, url, c, d, rate, t, tmp):
        return [self.path, f'-t{t}', f'-c{c}', f'-d{d}s', f'-R{rate}', '-L', url]
    def parse(self, out, tmp):
        return wrk_text(out, r'^\s+%s\.000%%')

class Oha(Tool):
    def argv(self, url, c, d, rate, t, tmp):
        return ([self.path, '-z', f'{d}s', '-c', str(c), '--no-tui', '--output-format', 'json']
                + (['-q', str(rate), '--latency-correction'] if rate else []) + [url])   # CO-corrected, like wperfk/wrk2
    def parse(self, out, tmp):
        j = json.loads(out)
        lp = j.get('latencyPercentiles', {})
        return dict(requests=sum(j.get('statusCodeDistribution', {}).values()),
                    rps=j['summary']['requestsPerSec'],
                    p50=lp.get('p50') and lp['p50'] * 1e6, p99=lp.get('p99') and lp['p99'] * 1e6)

class Vegeta(Tool):
    def argv(self, url, c, d, rate, t, tmp):
        with open(os.path.join(tmp, 'targets'), 'w') as f: f.write(f'GET {url}\n')
        load = [f'-rate={rate}', f'-connections={c}', f'-max-connections={c}'] if rate else \
               ['-rate=0', f'-max-workers={c}', f'-connections={c}', f'-max-connections={c}']
        return [self.path, 'attack', f'-duration={d}s', f'-targets={tmp}/targets',
                f'-output={tmp}/results.bin'] + load
    def parse(self, out, tmp):   # the report runs after the measured attack
        j = json.loads(subprocess.run([self.path, 'report', '-type=json', f'{tmp}/results.bin'],
                                      capture_output=True, text=True, check=True).stdout)
        return dict(requests=j['requests'], rps=j['throughput'],
                    p50=j['latencies']['50th'] / 1e3, p99=j['latencies']['99th'] / 1e3)

class Bombardier(Tool):
    def argv(self, url, c, d, rate, t, tmp):
        return ([self.path, '-c', str(c), '-d', f'{d}s', '-l', '-p', 'r', '-o', 'json']
                + (['-r', str(rate)] if rate else []) + [url])
    def parse(self, out, tmp):
        r = json.loads(out[out.index('{'):])['result']
        pct = r.get('latency', {}).get('percentiles', {})
        reqs = sum(r.get(k, 0) for k in ('req1xx', 'req2xx', 'req3xx', 'req4xx', 'req5xx'))
        return dict(requests=reqs, rps=r['rps']['mean'], p50=pct.get('50'), p99=pct.get('99'))

class K6(Tool):
    def argv(self, url, c, d, rate, t, tmp):
        scen = (f"{{executor:'constant-arrival-rate',rate:{rate},timeUnit:'1s',duration:'{d}s',"
                f"preAllocatedVUs:{c},maxVUs:{c}}}" if rate else
                f"{{executor:'constant-vus',vus:{c},duration:'{d}s'}}")
        script = os.path.join(tmp, 'k6.js')
        with open(script, 'w') as f:
            f.write("import http from 'k6/http';\n"
                    f"export const options = {{scenarios:{{s:{scen}}},summaryTrendStats:['p(50)','p(99)']}};\n"
                    f"export default function () {{ http.get('{url}'); }}\n"
                    f"export function handleSummary(d) {{ return {{'{tmp}/summary.json': JSON.stringify(d)}}; }}\n")
        return [self.path, 'run', '--quiet', '--no-color', script]
    def parse(self, out, tmp):
        m = json.load(open(os.path.join(tmp, 'summary.json')))['metrics']
        dur = m['http_req_duration']['values']
        return dict(requests=m['http_reqs']['values']['count'], rps=m['http_reqs']['values']['rate'],
                    p50=dur['p(50)'] * 1e3, p99=dur['p(99)'] * 1e3)

ADAPTERS = dict(wperfk=Wperfk, **{'wperfk-busy': WperfkBusy}, wrk=Wrk, wrk2=Wrk2, oha=Oha, vegeta=Vegeta, bombardier=Bombardier, k6=K6)


# ---------- running

def pin(cpus):
    return ['taskset', '-c', ','.join(map(str, cpus))] if cpus and shutil.which('taskset') else []

def wait_port(port, timeout=10):
    end = time.time() + timeout
    while time.time() < end:
        try:
            socket.create_connection(('127.0.0.1', port), 0.2).close(); return True
        except OSError:
            time.sleep(0.1)
    return False

def start_server(port, cpus):
    exe = os.path.join(HERE, 'server', 'server' + ('.exe' if os.name == 'nt' else ''))
    if not os.path.exists(exe):
        subprocess.run(['go', 'build', '-o', exe, '.'], cwd=os.path.join(HERE, 'server'), check=True)
    procs = len(cpus) if cpus else os.cpu_count()
    p = subprocess.Popen(pin(cpus) + [exe, '-addr', f'127.0.0.1:{port}', '-procs', str(procs)])
    if not wait_port(port):
        p.kill(); sys.exit('bench server did not start')
    return p

def measure(tool, url, scen, d, rate, cpus):
    """One run: (result dict, None) or (None, reason). CPU and memory from wait4."""
    c = SCENARIOS[scen]['conns']
    with tempfile.TemporaryDirectory() as tmp:
        argv = pin(cpus) + tool.argv(url, c, d, rate, max(1, len(cpus) if cpus else 1), tmp)
        with open(os.path.join(tmp, 'out'), 'w+') as out, open(os.path.join(tmp, 'err'), 'w+') as err:
            p = subprocess.Popen(argv, stdout=out, stderr=err)
            _, status, ru = os.wait4(p.pid, 0)
            out.seek(0); err.seek(0)
            text, errtext = out.read(), err.read()
        tail = lambda: (errtext + text).strip()[-300:].replace('\n', ' ')
        if os.waitstatus_to_exitcode(status) != 0:
            return None, f'exit {os.waitstatus_to_exitcode(status)}: {tail()}'
        try:
            r = tool.parse(text, tmp)
        except Exception as e:   # noqa: BLE001  (a tool's output changed: report, don't crash)
            return None, f'unparsable output ({e}): {tail()}'
    cpu = ru.ru_utime + ru.ru_stime
    r['cpu_s'] = cpu
    r['cpu_us_per_req'] = cpu * 1e6 / r['requests'] if r.get('requests') else None
    r['rss_mb'] = ru.ru_maxrss / (1024 if sys.platform != 'darwin' else 1024 * 1024)
    return r, None

def median(runs, key):
    vals = [r[key] for r in runs if r.get(key) is not None]
    return statistics.median(vals) if vals else None

def fmt(v, kind):
    if v is None: return '–'
    if kind == 'us': return f'{v:.0f}µs' if v < 1000 else f'{v/1000:.2f}ms'
    if kind == 'f1': return f'{v:,.1f}'
    if kind == 'f2': return f'{v:.2f}'
    return f'{v:,.0f}'

def table(rows):
    head = '| Scenario | Tool | Req/s | Client CPU (s) | CPU µs/req | Peak RSS (MB) | p50 | p99 | Runs |'
    lines = [head, '|' + '---|' * 9]
    for s, name, runs, note in rows:
        if not runs:
            lines.append(f'| {s} | {name} | – | – | – | – | – | – | {note} |'); continue
        lines.append(f"| {s} | {name} | {fmt(median(runs,'rps'),'i')} | {fmt(median(runs,'cpu_s'),'f2')} | "
                     f"{fmt(median(runs,'cpu_us_per_req'),'f2')} | {fmt(median(runs,'rss_mb'),'f1')} | "
                     f"{fmt(median(runs,'p50'),'us')} | {fmt(median(runs,'p99'),'us')} | {len(runs)} |")
    return '\n'.join(lines)

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--tools', default=','.join(TOOLS))
    ap.add_argument('--scenarios', default=','.join(SCENARIOS))
    ap.add_argument('--repeat', type=int, default=3)
    ap.add_argument('--duration', type=int, default=10)
    ap.add_argument('--rate', type=int, default=20000)
    ap.add_argument('--port', type=int, default=18180)
    ap.add_argument('--client-cpus', default=None, help='e.g. 3 or 2,3')
    ap.add_argument('--server-cpus', default=None, help='e.g. 0-1 as 0,1')
    ap.add_argument('--gate', action='store_true', help='wperfk vs wrk (throughput) and wrk2 (rate)')
    ap.add_argument('--tolerance', type=float, default=0.90, help='CPU per request vs wrk')
    ap.add_argument('--rps-tolerance', type=float, default=0.80, help='req/s vs wrk')
    ap.add_argument('--rate-cpu-budget', type=float, default=2.0,
                    help='max rate-mode CPU per request relative to wrk2')
    ap.add_argument('--out', default=None, help='write OUT.md and OUT.json')
    a = ap.parse_args()

    n = os.cpu_count() or 1
    client = [int(x) for x in a.client_cpus.split(',')] if a.client_cpus else ([n - 1] if n > 1 else [])
    server = [int(x) for x in a.server_cpus.split(',')] if a.server_cpus else [i for i in range(n) if i not in client]
    soft, hard = resource.getrlimit(resource.RLIMIT_NOFILE)
    resource.setrlimit(resource.RLIMIT_NOFILE, (min(hard, 65536) if hard != resource.RLIM_INFINITY else 65536, hard))

    tools = []
    for spec in a.tools.split(','):
        name, _, path = spec.partition('=')
        path = path or shutil.which(name) or (shutil.which('wperfk') if name == 'wperfk-busy' else None)
        if name not in ADAPTERS: sys.exit(f'unknown tool {name}')
        if path: tools.append(ADAPTERS[name](name, path))
        else: print(f'skip {name}: not found', file=sys.stderr)
    scenarios = ['throughput', 'rate'] if a.gate else a.scenarios.split(',')
    if a.gate:
        tools = [t for t in tools if t.name in ('wperfk', 'wrk', 'wrk2')]
        if {t.name for t in tools} != {'wperfk', 'wrk', 'wrk2'}:
            sys.exit('--gate needs wperfk, wrk and wrk2')

    srv = start_server(a.port, server)
    url = f'http://127.0.0.1:{a.port}/'
    results, rows = {}, []
    try:
        for scen in scenarios:
            rate = a.rate if SCENARIOS[scen]['rate'] == 'RATE' else SCENARIOS[scen]['rate']
            d = 5 if scen == 'conns' else a.duration
            eligible = [t for t in tools if t.supports(rate)]
            runs = {t.name: [] for t in eligible}
            notes = {t.name: '' for t in eligible}
            for i in range(a.repeat):          # interleave tools so drift hits all equally
                for t in eligible:
                    r, err = measure(t, url, scen, d, rate, client)
                    if r: runs[t.name].append(r)
                    else: notes[t.name] = err; print(f'{scen}/{t.name}: {err}', file=sys.stderr)
                    print(f'{scen} {t.name} run {i+1}: {r}', file=sys.stderr)
            for t in eligible:
                rows.append((scen, t.name, runs[t.name], notes[t.name] or 'failed'))
                results.setdefault(scen, {})[t.name] = runs[t.name]
    finally:
        srv.kill()

    md = (f'Client CPUs {client or "all"}, server CPUs {server or "all"}, {a.duration}s per run, '
          f'median of {a.repeat}; rate scenario at {a.rate} req/s.\n\n' + table(rows))
    rc = 0
    if a.gate:
        checks = []
        def ratio(scen, base, key):
            w, b = median(results[scen]['wperfk'], key), median(results[scen][base], key)
            return (w, b) if w is not None and b is not None else (None, None)
        w, b = ratio('throughput', 'wrk', 'rps')
        checks.append((f'throughput req/s vs wrk (tolerance {a.rps_tolerance:.2f})', w, b,
                       w is not None and w >= a.rps_tolerance * b))
        w, b = ratio('throughput', 'wrk', 'cpu_us_per_req')
        checks.append(('throughput CPU µs/req vs wrk', w, b, w is not None and w <= b / a.tolerance))
        w, b = ratio('rate', 'wrk2', 'cpu_us_per_req')
        checks.append((f'rate CPU µs/req vs wrk2 (budget {a.rate_cpu_budget:.2f}×)', w, b,
                       w is not None and w <= b * a.rate_cpu_budget))
        md += f'\n\n**Gate** (CPU tolerance {a.tolerance:.2f}):\n\n| Check | wperfk | baseline | Result |\n|---|---|---|---|\n'
        for name, w, b, ok in checks:
            md += f"| {name} | {fmt(w, 'f2')} | {fmt(b, 'f2')} | {'pass' if ok else 'FAIL'} |\n"
            rc |= 0 if ok else 1
    print(md)
    if a.out:
        open(a.out + '.md', 'w').write(md + '\n')
        json.dump(results, open(a.out + '.json', 'w'), indent=1)
    if os.environ.get('GITHUB_STEP_SUMMARY'):
        open(os.environ['GITHUB_STEP_SUMMARY'], 'a').write(md + '\n')
    sys.exit(rc)

if __name__ == '__main__':
    main()
