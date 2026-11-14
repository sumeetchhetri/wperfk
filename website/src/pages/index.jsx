import React from 'react';
import Link from '@docusaurus/Link';
import Layout from '@theme/Layout';
import CodeBlock from '@theme/CodeBlock';
import useBaseUrl from '@docusaurus/useBaseUrl';
import useDocusaurusContext from '@docusaurus/useDocusaurusContext';
import { useDocPath } from '../components/docLinks';
import styles from './index.module.css';

// Output of a real run (wperfk -t2 -c64 -d10s -R 10000 --latency, trimmed), on a 2-vCPU VM against a one-core server.
const SAMPLE_CMD = `wperfk -t2 -c64 -d10s -R 10000 --latency http://127.0.0.1:8080/`;
const SAMPLE_OUT = `Running 10s test @ http://127.0.0.1:8080/
  2 threads and 64 connections
  Mode: constant rate 10000 req/s (latency corrected for coordinated omission)
  Thread Stats   Avg      Stdev     Max   +/- Stdev
    Latency    71.62us  159.57us   9.62ms   98.94%
    Req/Sec     9.92k     0.00     9.92k     0.00%
  Latency Distribution (HdrHistogram - Recorded Latency)
 50.000%   55.00us
 90.000%  102.00us
 99.000%  244.00us
 99.900%    2.87ms
  99247 requests in 10.00s, 10.88MB read
Requests/sec:   9924.58
Rate: target 10000 req/s, achieved 99.2%, max schedule lag 9.48ms`;

// Each item states what wperfk does today; the docs page holds the details.
const FEATURES = [
  {
    title: 'Both load models, one binary',
    doc: 'guide/concepts/load-models',
    body: 'Closed loop for maximum throughput (wrk) and open loop at a constant rate (wrk2), with ramps and steps in one continuous run (`--stages`).',
  },
  {
    title: 'Latency you can trust',
    doc: 'guide/concepts/coordinated-omission',
    body: 'In rate mode latency is corrected for coordinated omission, sends are scheduled to about 0.1 ms, and the report says when the client, not the server, fell behind.',
  },
  {
    title: 'HTTP/1.1, HTTP/2, HTTP/3',
    doc: 'guide/concepts/protocols',
    body: 'Pipelining for every request source, HTTP/2 over TLS or h2c with concurrent streams, and HTTP/3 over QUIC. Per-stream latency, CO-corrected the same way.',
  },
  {
    title: 'Made for CI',
    doc: 'how-to/thresholds-in-ci',
    body: "`--threshold 'p99<250ms,errors<0.1%'` fails the job with exit code 4. `--json` and `--interval-out` give machine-readable results; `--expect-*` checks responses.",
  },
  {
    title: 'Exact distributed results',
    doc: 'how-to/distributed-runs',
    body: 'Each node saves its HdrHistograms; `wperfk merge` adds the buckets, so merged percentiles are exact, not averaged. Interval lines merge the same way.',
  },
  {
    title: 'Every OS, one static file',
    doc: 'guide/getting-started/install',
    body: 'Linux (any distro), macOS 11+ (Intel and Apple Silicon), Windows x64 and ARM64, FreeBSD. Checksums and build-provenance attestations for every archive.',
  },
  {
    title: 'wrk scripts run unchanged',
    doc: 'reference/lua-api',
    body: 'The wrk and wrk2 Lua API (setup, init, request, response, delay, done) on LuaJIT 2.1, plus target files and HAR import when you need no script at all.',
  },
  {
    title: 'The load engine of GATF',
    doc: 'GATF',
    body: 'GATF drives wperfk for scenarios, stage plans, SLOs, live views and distributed workers. wperfk stays a fast, portable HTTP engine.',
  },
];

// Card text marks code with backticks: `--json` renders as <code>--json</code>.
function rich(text) {
  return text.split(/(`[^`]+`)/).map((part, i) =>
    part.startsWith('`') && part.endsWith('`') ? <code key={i}>{part.slice(1, -1)}</code> : part,
  );
}

function Hero() {
  const docPath = useDocPath();
  return (
    <header className={styles.hero}>
      <div className="container">
        <h1 className={styles.title}>
          <img src={useBaseUrl('/img/brand/wperfk-mark.svg')} alt="" width={72} height={72} className={styles.mark} />
          wperfk
        </h1>
        <p className={styles.lead}>
          wrk and wrk2 in one static binary for Linux, macOS, Windows and FreeBSD: maximum throughput or a constant
          rate with coordinated-omission-corrected latency, over HTTP/1.1, HTTP/2 and HTTP/3, scripted in Lua.
        </p>
        <div className={styles.actions}>
          <Link className="button button--primary button--lg" to={docPath('guide/getting-started/first-run')}>
            Get started
          </Link>
          <Link className="button button--secondary button--lg" to="/downloads">
            Download
          </Link>
        </div>
      </div>
    </header>
  );
}

function Features() {
  const docPath = useDocPath();
  return (
    <section className={styles.section} aria-labelledby="tour">
      <div className="container">
        <h2 id="tour">What it does</h2>
        <div className={styles.grid}>
          {FEATURES.map((f) => (
            <article key={f.title} className={styles.card}>
              <h3>{f.title}</h3>
              <p>{rich(f.body)}</p>
              <Link to={docPath(f.doc)}>Learn more →</Link>
            </article>
          ))}
        </div>
      </div>
    </section>
  );
}

function Sample() {
  const docPath = useDocPath();
  return (
    <section className={styles.section} aria-labelledby="sample">
      <div className="container">
        <h2 id="sample">A constant-rate run</h2>
        <CodeBlock language="bash">{SAMPLE_CMD}</CodeBlock>
        <CodeBlock language="text" title="output (trimmed)">
          {SAMPLE_OUT}
        </CodeBlock>
        <p>
          The <code>Rate:</code> line says whether the schedule was met; <Link to={docPath('guide/reading-the-report')}>reading the report</Link>{' '}
          explains every line.
        </p>
      </div>
    </section>
  );
}

// Rows from the feature matrix in docs/COMPARISON.md (checked November 2026), class A load generators only.
const COMPARE = {
  tools: ['wperfk', 'wrk', 'wrk2', 'oha', 'vegeta'],
  rows: [
    ['Closed loop (max throughput)', '✓', '✓', '—', '✓', '—'],
    ['Open loop (constant rate)', '✓', '—', '✓', '✓', '✓'],
    ['CO-corrected latency', '✓', '—', '✓', 'opt-in', 'open model only'],
    ['Ramps / stages', '✓', '—', '—', '—', 'pacers'],
    ['HTTP/2 · HTTP/3', '✓ · ✓', '— · —', '— · —', '✓ · experimental', '✓ · —'],
    ['Thresholds → exit code', '✓', '—', '—', '—', '—'],
    ['Exact multi-node merge', '✓', '—', '—', '—', 'per-request logs'],
    ['Scripting', 'Lua', 'Lua', 'Lua', '—', '—'],
    ['Prebuilt binaries', 'Linux, macOS, Windows, FreeBSD', '—', '—', '✓', '✓'],
  ],
};

function Compare() {
  const docPath = useDocPath();
  return (
    <section className={styles.section} aria-labelledby="compare">
      <div className="container">
        <h2 id="compare">How wperfk compares</h2>
        <p>
          Against the load generators people choose between. "—" means the tool does not have it. Scenario frameworks
          (k6, Gatling, Locust, JMeter) and the full reasoning are in the <Link to={docPath('COMPARISON')}>comparison</Link>.
        </p>
        <div className={styles.tableWrap}>
          <table className={styles.table}>
            <thead>
              <tr>
                <th scope="col"></th>
                {COMPARE.tools.map((t) => (
                  <th key={t} scope="col">
                    {t}
                  </th>
                ))}
              </tr>
            </thead>
            <tbody>
              {COMPARE.rows.map(([label, ...cells]) => (
                <tr key={label}>
                  <th scope="row">{label}</th>
                  {cells.map((c, i) => (
                    <td key={i}>{c}</td>
                  ))}
                </tr>
              ))}
            </tbody>
          </table>
        </div>
      </div>
    </section>
  );
}

export default function Home() {
  const { siteConfig } = useDocusaurusContext();
  return (
    <Layout title="wperfk" description={siteConfig.tagline}>
      <Hero />
      <main>
        <Features />
        <Sample />
        <Compare />
      </main>
    </Layout>
  );
}
