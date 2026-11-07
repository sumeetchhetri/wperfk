// Copyright (C) 2012 - Will Glozer.  All rights reserved.

#include "wrk.h"
#include "script.h"
#include "main.h"
#include "hdr_histogram.h"
#include "stats.h"
#include "prometheus.h"
#include "h2.h"
#include "h3.h"
#include "mux.h"

// Max recordable latency of 1 day
#define MAX_LATENCY (24LL * 60 * 60 * 1000000)

static struct config {
    uint64_t threads;
    uint64_t connections;
    uint64_t duration;
    uint64_t timeout;
    uint64_t pipeline;
    uint64_t rate;
    uint64_t delay_ms;
    bool     latency;
    bool     u_latency;
    bool     dynamic;
    uint64_t batch;      // >1: request() is called this many times per write (-p)
    bool     record_all_responses;
    bool     json;
    bool     delay;
    bool     duration_set;
    uint64_t requests;
    uint64_t warmup;
    uint64_t bailout;
    char    *method;
    char    *body;
    size_t   body_len;
    char    *host;
    char    *script;
    SSL_CTX *ctx;
    uint64_t progress;
    char    *targets;
    char    *hist_out;
    char    *expect_body;
    bool     expect_status_set;
    bool     expect_status[600];
    bool     status_codes;
    tls_opts tls;
    char    *resolve[MAX_RESOLVE];   // --resolve, repeatable
    int      resolve_count;
    bool     resolve_used[MAX_RESOLVE];
    char    *unix_socket;
    char    *prometheus;
    bool     no_keepalive;
    stage_plan stages;   // --stages (stages.count 0: none)
    char    *interval_out;
    uint64_t interval_us;   // --interval-out: interval length (0: off)
    uint64_t busy_poll_us;  // --busy-poll: spin this long before the loop sleeps
    uint64_t stages_origin;
    int      source_count;
    struct sockaddr_storage source[MAX_SOURCE_IPS];
    socklen_t source_len[MAX_SOURCE_IPS];
    bool     mux;        // multiplexed: --http2 (TLS, ALPN h2), --h2c (prior knowledge) or --http3
    bool     h2c;
    bool     http3;      // --http3: QUIC (ngtcp2 + nghttp3)
    uint64_t streams;    // HTTP/2: -p, max concurrent streams per connection
    char    *authority;  // HTTP/2: :authority of requests without a Host header
} cfg;

bool mux_want_headers, mux_want_body;
uint64_t mux_slots;

static struct {
    stats *requests;
    pthread_mutex_t mutex;
} statistics;

static struct sock plain_sock = {
    .connect  = sock_connect,
    .close    = sock_close,
    .read     = sock_read,
    .write    = sock_write,
    .readable = sock_readable
};

static struct sock tls_sock = {
    .connect  = ssl_connect,
    .close    = ssl_close,
    .read     = ssl_read,
    .write    = ssl_write,
    .readable = ssl_readable
};

// A connection speaks TLS when it has an SSL (its origin is https).
#define SOCK(c) ((c)->ssl ? &tls_sock : &plain_sock)

static llhttp_settings_t parser_settings = {
    .on_message_begin    = response_begin,
    .on_message_complete = response_complete
};

static volatile sig_atomic_t stop = 0;

// Run-level stop reasons and shared counters (updated atomically by threads).
enum { STOP_DURATION, STOP_REQUESTS, STOP_BAILOUT, STOP_SIGNAL, STOP_MERGED };
static const char *stop_names[] = { "duration", "requests", "bailout", "signal", "merged" };
static volatile int stopped_by = STOP_DURATION;
static uint64_t responses_total = 0;
static uint64_t errors_total    = 0;
static uint64_t warmup_end      = 0;
static struct hdr_histogram *stage_total[MAX_STAGES];   // --stages, all threads
static uint64_t stage_req_total[MAX_STAGES];
static int      threads_running = 0;
static thread  *all_threads     = NULL;
static char    *run_url         = NULL;
static target  *targets         = NULL;   // --targets, loaded once (thread 0's Lua)
static uint64_t target_count    = 0;
static uint64_t target_hists    = 0;      // targets [0, target_hists) have latency histograms
static target_origin *origins   = NULL;   // --targets: one per scheme, host and port
static uint32_t origin_count    = 0;
static uint32_t *conn_origin    = NULL;   // connection run_index -> origin

// --interval-out: each worker hands every finished interval (counter deltas and
// its own histograms, swapped out) to this queue; the main thread merges the
// threads' parts by index and writes a line once every thread is past it.
typedef struct iv_part {
    struct iv_part *next;
    uint64_t  thread;
    bool      last;      // the thread's final part: it hands over nothing more
    iv_record r;
} iv_part;
static struct {
    pthread_mutex_t mutex;
    iv_part   *head, *tail;
    FILE      *out;
    int64_t    line;      // next interval to write
    int64_t   *through;   // per thread: last interval handed over (INT64_MAX: done)
    iv_record **acc;      // intervals line, line+1, ... being collected
    int64_t    n;
} ivs;

static void handler(int sig) {
    stopped_by = STOP_SIGNAL;
    stop = 1;
}

static void usage() {
    printf("Usage: wperfk <options> <url>                         \n"
           "  Options:                                            \n"
           "    -c, --connections <N>  Connections to keep open   \n"
           "    -d, --duration    <T>  Duration of test           \n"
           "    -t, --threads     <N>  Number of threads to use   \n"
           "                                                      \n"
           "    -s, --script      <S>  Load Lua script file       \n"
           "    -H, --header      <H>  Add header to request      \n"
           "    -L  --latency          Print latency statistics   \n"
           "    -U  --u_latency        Print uncorrected latency statistics\n"
           "        --timeout     <T>  Socket/request timeout     \n"
           "    -B, --batch_latency    Measure latency of whole   \n"
           "                           batches of pipelined ops   \n"
           "                           (as opposed to each op)    \n"
           "    -v, --version          Print version details      \n"
           "    -R, --rate        <T>  constant rate in requests/sec (total).   \n"
           "                           Omit for closed-loop max throughput.     \n"
           "                           Also N/<dur>: 50/1s, 3000/1m, 5/100ms     \n"
           "    -p, --pipeline    <N>  Pipeline N requests per connection       \n"
           "                           (HTTP/2: N concurrent streams, default 1) \n"
           "        --http2            HTTP/2 over TLS (ALPN h2; https URLs)     \n"
           "        --h2c              HTTP/2 cleartext, prior knowledge (http)  \n"
           "        --http3            HTTP/3 over QUIC (https URLs)             \n"
           "        --busy-poll  <T>   Poll T (e.g. 20us) before sleeping: costs \n"
           "                           client CPU; on one host, spares the server\n"
           "                           a wakeup per response (more req/s)       \n"
           "        --stages     <S>   Load shape: DUR:TARGET,... each a linear  \n"
           "                           ramp from the previous target (from 0);  \n"
           "                           0s steps. TARGET is req/s, or connections\n"
           "                           with a c suffix. E.g. 30s:1k,2m:5k,30s:0  \n"
           "        --no-keepalive     New connection for every request          \n"
           "        --source-ip  <IPs> Bind connections to these local addresses,\n"
           "                           round-robin (comma-separated)             \n"
           "    -n, --requests    <N>  Stop after N responses (no -d: no limit) \n"
           "        --warmup      <T>  Warm up for T, excluded from results     \n"
           "        --bailout     <N>  Stop after N errors (exit code 2)        \n"
           "    -m, --method      <M>  HTTP method (default GET)                \n"
           "        --body        <S>  Request body                             \n"
           "        --body-file   <F>  Request body from file                   \n"
           "        --json             Print JSON summary on stdout; all other   \n"
           "                           output (incl. Lua print) goes to stderr  \n"
           "        --progress    <T>  Print live progress to stderr every T    \n"
           "        --interval-out <F> Write one JSON line per interval to F     \n"
           "                           (- for stderr), with mergeable histograms\n"
           "        --interval    <T>  Interval for --interval-out (default 1s,  \n"
           "                           at least 100ms)                          \n"
           "        --targets     <F>  Request targets: vegeta HTTP format or HAR,\n"
           "                           sent round-robin; URL may be omitted     \n"
           "        --status-codes     Print responses per status code          \n"
           "        --expect-status <L> Allowed codes, e.g. 200,204 or 2xx       \n"
           "        --expect-body <S>  Response body must contain S             \n"
           "                           (mismatches count as errors; exit 3)     \n"
           "        --hist-out    <F>  Save latency histograms for `wperfk merge`\n"
           "        --verify           Verify the server's TLS certificate      \n"
           "        --cacert      <F>  CA bundle for --verify (implies it)      \n"
           "        --cert/--key  <F>  Client certificate and key (mTLS, PEM)   \n"
           "        --sni         <S>  TLS server name (default: URL host)      \n"
           "        --resolve <H:P:A>  Connect to address A for host H port P   \n"
           "                           (repeatable)                             \n"
           "        --unix-socket <P>  Connect to a Unix socket; the URL still   \n"
           "                           sets Host, path and scheme               \n"
           "        --prometheus <[H:]P> Serve live metrics for Prometheus      \n"
           "                           (default host 127.0.0.1)                 \n"
           "        --threshold   <E>  Pass/fail criterion, repeatable; exit 4 on\n"
           "                           failure. E.g. 'p99<250ms', 'errors<0.1%%', \n"
           "                           'rps>=1k', 'achieved>=95%%' (with -R)     \n"
           "                                                      \n"
           "  wperfk merge [--json] [--threshold E]... <hist files...>          \n"
           "                           Combine --hist-out results               \n"
           "  wperfk merge --intervals <interval files...>                      \n"
           "                           Combine --interval-out files by interval \n"
           "                                                      \n"
           "  Numeric arguments may include a SI unit (1k, 1M, 1G)\n"
           "  Time arguments may include a time unit (2s, 2m, 2h)\n");
}

int main(int argc, char **argv) {
    char *url, **headers = zmalloc(argc * sizeof(char *));
    struct http_parser_url parts = {};

    if (argc > 1 && !strcmp(argv[1], "merge")) {
        return merge_main(argc - 1, argv + 1);
    }

    if (parse_args(&cfg, &url, &parts, headers, argc, argv)) {
        usage();
        exit(1);
    }

    if (wpk_net_init()) {
        fprintf(stderr, "unable to initialize networking\n");
        exit(1);
    }

    FILE *json_out = NULL;
    if (cfg.json) {
        fflush(stdout);
        json_out = fdopen(dup(STDOUT_FILENO), "w");
        dup2(STDERR_FILENO, STDOUT_FILENO);
    }

    // HTTP/2: -p is streams, not a pipelined batch: request() makes one request.
    script_request_defaults(cfg.method, cfg.body, cfg.body_len, cfg.mux ? 1 : cfg.pipeline);
    script_targets(cfg.targets);

    char *schema  = copy_url_part(url, &parts, UF_SCHEMA);
    char *host    = copy_url_part(url, &parts, UF_HOST);
    char *port    = copy_url_part(url, &parts, UF_PORT);
    char *service = port ? port : schema;

    if (!strncmp("https", schema, 5)) {
        if (cfg.mux) {
            cfg.tls.alpn     = (const unsigned char *) (cfg.http3 ? "\x02h3" : "\x02h2");
            cfg.tls.alpn_len = 3;
        }
        if ((cfg.ctx = ssl_init(&cfg.tls)) == NULL) {
            fprintf(stderr, "unable to initialize SSL\n");
            ERR_print_errors_fp(stderr);
            exit(1);
        }
    }
	
    cfg.host = cfg.tls.sni ? (char *) cfg.tls.sni : host;
    if (cfg.http3 && h3_init(cfg.ctx, cfg.tls.verify)) {
        fprintf(stderr, "--http3: this wperfk was built without HTTP/3 (it needs OpenSSL >= 3.5 at build time)\n");
        exit(1);
    }
    if (cfg.mux) {
        mux_slots = cfg.streams;
        h2_init();
        bool v6 = strchr(host, ':') != NULL;
        aprintf(&cfg.authority, "%s%s%s%s%s", v6 ? "[" : "", host, v6 ? "]" : "", port ? ":" : "", port ? port : "");
    }

    char *connect_host = host, *connect_service = service;
    for (int r = 0; r < cfg.resolve_count; r++) {   // the first spec for this host and port wins
        char *h = NULL, *sv = NULL;
        int m = resolve_match(cfg.resolve[r], host, service, schema, &h, &sv);
        if (m < 0) exit(1);
        if (m && connect_host == host) { connect_host = h; connect_service = sv; }
        cfg.resolve_used[r] |= m > 0;
        if (!m && !cfg.targets) {
            fprintf(stderr, "warning: --resolve %s ignored, target is %s:%s\n", cfg.resolve[r], host,
                    isdigit((unsigned char) service[0]) ? service : (!strncmp(schema, "https", 5) ? "443" : "80"));
        }
    }
	
#ifdef SIGPIPE
    signal(SIGPIPE, SIG_IGN);
#endif
    signal(SIGINT,  SIG_IGN);

    pthread_mutex_init(&statistics.mutex, NULL);
    statistics.requests = stats_alloc(10);
    thread *threads = zcalloc(cfg.threads * sizeof(thread));
    all_threads = threads;
    run_url     = url;

    hdr_init(1, MAX_LATENCY, 3, &(statistics.requests->histogram));


    if (cfg.no_keepalive) {   // tell the server too, unless the user set Connection
        char **h = headers;
        bool set = false;
        for (; *h; h++) set = set || !strncasecmp(*h, "Connection:", 11);
        if (!set) { *h++ = "Connection: close"; *h = NULL; }   // headers has argc slots: room for one more
    }

    lua_State *L = script_create(cfg.script, url, headers);
    script_udp(cfg.http3);
    if (cfg.unix_socket) {
        if (!script_unix_addr(L, cfg.unix_socket)) {
            fprintf(stderr, "unable to connect to unix socket %s\n", cfg.unix_socket);
            exit(1);
        }
    } else if (!script_resolve(L, connect_host, connect_service)) {
        char *msg = strerror(errno);
        fprintf(stderr, "unable to connect to %s:%s %s\n", connect_host, connect_service, msg);
        exit(1);
    }
    
    uint64_t connections = cfg.connections / cfg.threads;
    double throughput    = (double)cfg.rate / cfg.threads;
    if (cfg.requests && !cfg.duration_set) {
        cfg.duration = 100 * 365 * 24 * 3600ULL; // -n without -d: run until N responses
    }
    if (cfg.prometheus) {
        int rc = prom_start(cfg.prometheus, render_metrics);
        if (rc) {
            fprintf(stderr, "unable to serve Prometheus metrics on %s: %s\n", cfg.prometheus,
                    rc == -2 ? "cannot resolve address" : strerror(errno));
            exit(1);
        }
    }

    if (cfg.interval_out) {
        ivs.out = strcmp(cfg.interval_out, "-") ? fopen(cfg.interval_out, "w") : stderr;
        if (!ivs.out) {
            fprintf(stderr, "unable to write %s: %s\n", cfg.interval_out, strerror(errno));
            exit(1);
        }
        pthread_mutex_init(&ivs.mutex, NULL);
        ivs.through = zmalloc(cfg.threads * sizeof(int64_t));
        for (uint64_t i = 0; i < cfg.threads; i++) ivs.through[i] = -1;
    }

    warmup_end           = time_us() + (cfg.warmup * 1000000);
    uint64_t stop_at     = warmup_end + (cfg.duration * 1000000);
    cfg.stages_origin    = warmup_end;   // --stages cannot have a warmup

    for (uint64_t i = 0; i < cfg.threads; i++) {
        thread *t = &threads[i];
        t->loop        = aeCreateEventLoop(10 + cfg.connections * 3);
        t->loop->spin_us = (long long) cfg.busy_poll_us;
        t->connections = connections;
        t->throughput = throughput;
        t->stop_at     = stop_at;
        t->index       = i;

        t->L = script_create(cfg.script, url, headers);
        script_init(L, t, argc - optind, &argv[optind]);

        if (i == 0) {
            if (cfg.source_count && !cfg.targets && !have_source_for(t->addr->ai_family)) {
                fprintf(stderr, "--source-ip: no %s address for %s\n",
                        t->addr->ai_family == AF_INET6 ? "IPv6" : "IPv4", connect_host);
                exit(1);
            }
            uint64_t pipeline = cfg.pipeline;
            uint64_t per_call = cfg.targets ? 1 : script_verify_request(t->L);   // requests in one request() result
            cfg.dynamic  = !cfg.targets && !script_is_static(t->L);
            cfg.pipeline = per_call;
            if (cfg.targets) {   // HTTP/2, HTTP/3: one target per stream, -p is the stream count
                targets_init(t, cfg.mux ? 1 : pipeline, connect_host);
                if (cfg.mux) cfg.pipeline = cfg.streams;
            } else if (cfg.mux) {
                cfg.pipeline = cfg.streams;   // HTTP/2, HTTP/3: streams, each request its own
            } else if (cfg.dynamic && pipeline > 1) {
                if (per_call == 1) {        // request() returns one: batch -p of them
                    cfg.batch    = pipeline;
                    cfg.pipeline = pipeline;
                } else if (per_call != pipeline) {
                    fprintf(stderr, "warning: -p %"PRIu64" ignored: request() already returns %zu"
                            " pipelined requests\n", pipeline, (size_t) per_call);
                }
            }
            cfg.delay = script_has_delay(t->L);
            if (cfg.delay && cfg.rate) {
                fprintf(stderr, "warning: script delay() ignored in -R mode (the rate scheduler paces requests)\n");
                cfg.delay = false;
            }
            mux_want_headers = script_want_response(t->L);
            mux_want_body    = mux_want_headers || cfg.expect_body;
            if (script_want_response(t->L)) {
                parser_settings.on_header_field = header_field;
                parser_settings.on_header_value = header_value;
                parser_settings.on_body         = response_body;
            }
            if (cfg.expect_body) {
                parser_settings.on_body = response_body;
            }
        }

        __sync_add_and_fetch(&threads_running, 1);
        if (!t->loop || pthread_create(&t->thread, NULL, &thread_main, t)) {
            char *msg = strerror(errno);
            fprintf(stderr, "unable to create thread %"PRIu64": %s\n", i, msg);
            exit(2);
        }
    }

#ifdef _WIN32
    // Ctrl+C / Ctrl+Break: the CRT runs the handler on its own thread;
    // event loops see `stop` within LIMITS_INTERVAL_MS.
    signal(SIGINT,   handler);
    signal(SIGBREAK, handler);
#else
    struct sigaction sa = {
        .sa_handler = handler,
        .sa_flags   = 0,
    };
    sigfillset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
#endif

    if (cfg.requests && !cfg.duration_set) {
        printf("Running until %"PRIu64" responses @ %s\n", cfg.requests, url);
    } else {
        char *time = format_time_s(cfg.duration);
        printf("Running %s test @ %s\n", time, url);
    }
    if (cfg.warmup) {
        printf("  %"PRIu64"s warmup (excluded from results)\n", cfg.warmup);
    }
    printf("  %"PRIu64" threads and %"PRIu64" connections\n",
            cfg.threads, cfg.connections);
    if (origin_count > 1) {
        printf("  %u origins:", origin_count);
        for (uint32_t o = 0; o < origin_count; o++) {
            printf("%s %s (%"PRIu64" conns)", o ? "," : "", origins[o].name, origins[o].connections);
        }
        printf("\n");
    }
    if (cfg.stages.count) {
        printf("  Mode: %d stages, %s up to %.0f%s\n", cfg.stages.count,
               cfg.stages.conns ? "closed loop," : "open loop (latency corrected for coordinated omission),",
               cfg.stages.max, cfg.stages.conns ? " connections" : " req/s");
    } else if (cfg.rate) {
        printf("  Mode: constant rate %"PRIu64" req/s (latency corrected for coordinated omission)\n", cfg.rate);
    } else {
        printf("  Mode: closed loop, max throughput (latency NOT corrected for coordinated omission)\n");
    }

    uint64_t start    = warmup_end;
    uint64_t complete = 0;
    uint64_t bytes    = 0;
    uint64_t lag_max  = 0;
    uint64_t reconnects = 0;
    errors errors     = { 0 };
    uint64_t *status_codes = zcalloc(600 * sizeof(uint64_t));

    struct hdr_histogram* latency_histogram;
    hdr_init(1, MAX_LATENCY, 3, &latency_histogram);
    struct hdr_histogram* u_latency_histogram;
    hdr_init(1, MAX_LATENCY, 3, &u_latency_histogram);
    struct hdr_histogram *connect_histogram, *tls_histogram;
    hdr_init(1, MAX_LATENCY, 3, &connect_histogram);
    hdr_init(1, MAX_LATENCY, 3, &tls_histogram);

    if (cfg.progress || cfg.interval_us) {
        progress_loop(threads);
    }

    for (uint64_t i = 0; i < cfg.threads; i++) {
        thread *t = &threads[i];
        pthread_join(t->thread, NULL);
    }

    uint64_t runtime_us = time_us() - start;
    if (ivs.out) interval_drain(true, runtime_us);

    for (uint64_t i = 0; i < cfg.threads; i++) {
        thread *t = &threads[i];
        complete += t->complete;
        bytes    += t->bytes;
        lag_max   = MAX(lag_max, t->lag_max);
        reconnects += t->reconnects;

        errors.connect += t->errors.connect;
        errors.read    += t->errors.read;
        errors.write   += t->errors.write;
        errors.timeout += t->errors.timeout;
        errors.status  += t->errors.status;
        errors.mismatch += t->errors.mismatch;
        errors.reset   += t->errors.reset;
        for (int s = 0; s < 600; s++) status_codes[s] += t->status_codes[s];

        hdr_add(latency_histogram, t->latency_histogram);
        hdr_add(u_latency_histogram, t->u_latency_histogram);
        hdr_add(connect_histogram, t->connect_histogram);
        hdr_add(tls_histogram, t->tls_histogram);
        for (int s = 0; s < cfg.stages.count; s++) {
            if (!stage_total[s]) hdr_init(1, MAX_LATENCY, 3, &stage_total[s]);
            hdr_add(stage_total[s], t->stage_histogram[s]);
            stage_req_total[s] += t->stage_requests[s];
        }
    }
    conn_report cr = { .reconnects = reconnects, .connect = connect_histogram, .tls = tls_histogram };
    targets_merge(threads);

    long double runtime_s   = runtime_us / 1000000.0;
    long double req_per_s   = complete   / runtime_s;
    long double bytes_per_s = bytes      / runtime_s;

    if (statistics.requests->histogram->total_count == 0) {
        stats_record(statistics.requests, (uint64_t) req_per_s);
    }

    stats *latency_stats = stats_alloc(10);
    latency_stats->min = hdr_min(latency_histogram);
    latency_stats->max = hdr_max(latency_histogram);
    latency_stats->histogram = latency_histogram;

    print_stats_header();
    print_stats("Latency", latency_stats, format_time_us);
    print_stats("Req/Sec", statistics.requests, format_metric);
//    if (cfg.latency) print_stats_latency(latency_stats);

    if (cfg.latency) {
        print_hdr_latency(latency_histogram,
                "Recorded Latency");
        printf("----------------------------------------------------------\n");
    }

    if (cfg.u_latency) {
        printf("\n");
        print_hdr_latency(u_latency_histogram,
                "Uncorrected Latency (measured without taking delayed starts into account)");
        printf("----------------------------------------------------------\n");
    }

    char *runtime_msg = format_time_us(runtime_us);

    printf("  %"PRIu64" requests in %s, %sB read\n",
            complete, runtime_msg, format_binary(bytes));
    if (errors.connect || errors.read || errors.write || errors.timeout || errors.reset) {
        printf("  Socket errors: connect %d, read %d, write %d, timeout %d",
               errors.connect, errors.read, errors.write, errors.timeout);
        if (errors.reset) printf(", reset %u", errors.reset);   // HTTP/2 streams
        printf("\n");
    }
    print_conn_report(&cr, cfg.latency || cfg.no_keepalive);

    if (errors.status) {
        printf("  Non-2xx or 3xx responses: %d\n", errors.status);
    }
    if (errors.mismatch) {
        printf("  Unexpected responses (--expect-*): %d\n", errors.mismatch);
    }
    if (cfg.status_codes) {
        printf("  Status codes:");
        for (int s = 0; s < 600; s++) {
            if (status_codes[s]) printf(" %d=%"PRIu64, s, status_codes[s]);
        }
        printf("\n");
    }

    printf("Requests/sec: %9.2Lf\n", req_per_s);
    printf("Transfer/sec: %10sB\n", format_binary(bytes_per_s));

    uint64_t sched_us = stopped_by == STOP_DURATION ? MIN(runtime_us, cfg.duration * 1000000) : runtime_us;
    double scheduled = cfg.stages.count ? stages_scheduled(&cfg.stages, sched_us) : cfg.rate * (sched_us / 1e6);
    rate_report rr = make_rate_report(cfg.rate, complete, scheduled, lag_max, u_latency_histogram,
                                      cfg.connections, MAX(cfg.pipeline, 1));
    if (cfg.rate) {
        bool complete_run = stopped_by == STOP_DURATION || stopped_by == STOP_REQUESTS;
        print_rate_report(&rr, cfg.rate, u_latency_histogram, cfg.connections,
                          complete_run ? MAX(cfg.pipeline, 1) : 0);
    }
    print_stages(stdout, false, runtime_us);
    if (cfg.latency) print_targets(stdout, false);

    run_result result = {
        .latency = latency_histogram, .requests = complete, .rps = (double) req_per_s,
        .errors = errors, .rate_mode = cfg.rate > 0,
        .achieved_pct = rr.achieved_pct, .lag_max_us = rr.lag_max_us,
    };
    bool thresholds_ok = thresholds_check(&result);
    thresholds_print(stdout);

    if (script_has_done(L)) {
        script_summary(L, runtime_us, complete, bytes);
        script_errors(L, &errors);
        script_done(L, latency_stats, statistics.requests);
    }

    if (json_out) {
        print_json(json_out, url, runtime_us, complete, bytes, &errors,
                   latency_histogram, u_latency_histogram, status_codes, &rr, &cr);
        fclose(json_out);
    }

    if (cfg.hist_out) {
        hist_meta m = {
            .runtime_us = runtime_us, .requests = complete, .bytes = bytes,
            .rate = cfg.rate, .threads = cfg.threads, .connections = cfg.connections,
            .lag_max_us = lag_max, .reconnects = reconnects, .scheduled = cfg.rate ? scheduled : 0,
            .errors = errors,
        };
        if (write_hist(cfg.hist_out, url, &m, status_codes, latency_histogram, u_latency_histogram,
                       connect_histogram, tls_histogram)) {
            fprintf(stderr, "unable to write %s: %s\n", cfg.hist_out, strerror(errno));
            return 1;
        }
    }

    if (ivs.out && (ferror(ivs.out) | (ivs.out != stderr ? fclose(ivs.out) : 0))) {
        fprintf(stderr, "unable to write %s: %s\n", cfg.interval_out, strerror(errno));
        return 1;
    }

    if (stopped_by == STOP_BAILOUT) {
        fflush(stdout);
        fprintf(stderr, "Bailed out after %"PRIu64" errors\n", errors_total);
        return 2;
    }
    if (errors.mismatch) {
        return 3;
    }
    if (!thresholds_ok) {
        return 4;
    }
    return 0;
}

// --stages (rate): when this connection's k-th request is due. Connection j's k-th
// is the run's (k*C + j)-th request, so connections are spread evenly in time.
static uint64_t stage_due(connection *c, uint64_t k) {
    double n = (double) k * cfg.connections + c->run_index;
    uint64_t t = stages_time_of(&cfg.stages, n);
    return t == STAGES_NEVER ? t : cfg.stages_origin + t;
}

// Stop exactly at the end of the run. The response and timeout checks alone could
// let it run on for up to TIMEOUT_INTERVAL_MS when no responses were due (a low
// -R rate, or the end of a --stages plan).
static int stop_thread(aeEventLoop *loop, long long id, void *data) {
    aeStop(loop);
    return AE_NOMORE;
}

static void close_connection(thread *thread, connection *c) {
    if (c->mux) {   // HTTP/2, HTTP/3: streams in flight die with the session (h3_free still sends)
        if (cfg.http3) h3_free(c);
        else           h2_free(c);
        for (uint64_t i = 0; i < cfg.streams; i++) {
            if (c->streams[i].id >= 0) mux_release(c, &c->streams[i]);
        }
    }
    if (c->fd >= 0) {
        aeDeleteFileEvent(thread->loop, c->fd, AE_WRITABLE | AE_READABLE);
        if (!cfg.http3) SOCK(c)->close(c);
        wpk_close(c->fd);
    }
    c->inflight = 0;
    c->mux_sent = 0;
    c->goaway   = false;
    c->out_off  = c->out_len = 0;
    c->fd          = -1;
    c->connected   = false;
    c->has_pending = false;
    c->in_response = false;
    c->pending     = 0;
    c->written     = 0;
    c->send_next   = false;
}

// --stages (connections): open or close connections toward the target. A closing
// connection finishes its request in flight first (response_complete closes it).
static int stage_tick(aeEventLoop *loop, long long id, void *data) {
    thread *thread = data;
    uint64_t now = time_us();
    uint64_t want = (uint64_t) floor(stages_value_at(&cfg.stages, now - cfg.stages_origin) + 0.5);
    connection *c = thread->cs;
    for (uint64_t i = 0; i < thread->connections; i++, c++) {
        bool on = c->run_index < want;
        if (on && !c->active) {
            c->active       = true;
            c->thread_start = now;
            connect_socket(thread, c);
        } else if (!on && c->active) {
            c->active = false;
            if (!c->has_pending && !c->in_response) close_connection(thread, c);
        }
    }
    return STAGE_TICK_MS;
}

void *thread_main(void *arg) {
    thread *thread = arg;
    aeEventLoop *loop = thread->loop;

#ifdef __linux__
    // Timed waits may otherwise wake up to 50 us late (default timer slack),
    // and in -R mode that lateness is reported as latency.
    prctl(PR_SET_TIMERSLACK, 1UL, 0, 0, 0);
#endif

    thread->cs = zcalloc(thread->connections * sizeof(connection));
    tinymt64_init(&thread->rand, time_us());
    hdr_init(1, MAX_LATENCY, 3, &thread->latency_histogram);
    hdr_init(1, MAX_LATENCY, 3, &thread->u_latency_histogram);
    hdr_init(1, MAX_LATENCY, 3, &thread->connect_histogram);
    hdr_init(1, MAX_LATENCY, 3, &thread->tls_histogram);
    for (int s = 0; s < cfg.stages.count; s++) hdr_init(1, MAX_LATENCY, 3, &thread->stage_histogram[s]);
    thread->source_next = (uint64_t) (thread - all_threads);   // spread threads over the addresses

    char *request = NULL;
    size_t length = 0;

    if (!cfg.dynamic && !target_count) {
        script_request(thread->L, &request, &length);
        if (cfg.mux) {
            const char *err;
            if (!(thread->mux_static = hreq_parse(request, length, cfg.h2c ? "http" : "https", cfg.authority, &err))) {
                fprintf(stderr, "request cannot be sent over HTTP/2: %s\n", err);
                exit(1);
            }
        }
    }
    if (target_count) {
        thread->tstats = zcalloc(target_count * sizeof(target_stats));
        thread->tnext  = zcalloc(origin_count * sizeof(uint64_t));
        for (uint64_t k = 0; k < target_hists; k++) {
            hdr_init(1, MAX_LATENCY, TARGET_SIGFIGS, &thread->tstats[k].latency);
        }
    }

    double throughput = (thread->throughput / 1000000.0) / thread->connections;

    connection *c = thread->cs;

    for (uint64_t i = 0; i < thread->connections; i++, c++) {
        c->thread     = thread;
        c->run_index  = i * cfg.threads + thread->index;   // interleaved: ramps spread over threads
        bool tls      = cfg.ctx != NULL;
        if (origins) {   // --targets: this connection serves one origin
            target_origin *o = &origins[conn_origin[c->run_index]];
            c->origin = conn_origin[c->run_index];
            c->addr   = o->addr;
            c->sni    = o->primary ? NULL : o->host;
            tls       = o->tls;
        }
        c->ssl        = tls && !cfg.http3 ? SSL_new(cfg.ctx) : NULL;   // HTTP/3: one per QUIC connection
        c->request    = request;
        c->length     = length;
        c->throughput = throughput;
        c->catch_up_throughput = throughput * 2;
        c->complete   = 0;
        c->caught_up  = true;
        c->active     = !cfg.stages.conns;
        c->fd         = -1;
        if (cfg.mux) {
            c->streams = zcalloc(cfg.streams * sizeof(stream));
            for (uint64_t k = 0; k < cfg.streams; k++) c->streams[k].id = -1;
            c->mux_timer_id = -1;
        }
        // Rate mode: stagger connects 5 msec apart within thread (wrk2); with --stages
        // the schedule itself spreads the connections, so connect now.
        // Closed loop: connect now, like wrk. Zero-delay timers here left the server
        // ~25% idle from 1000 connections (P15 bench: 31k vs wrk's 41k req/s).
        // Connection --stages: stage_tick opens them.
        if (cfg.stages.conns) {
            continue;
        } else if (cfg.rate && !cfg.stages.count) {
            aeCreateTimeEvent(loop, i * 5, delayed_initial_connect, c, NULL);
        } else {
            c->thread_start = time_us();
            connect_socket(thread, c);
        }
    }

    uint64_t stagger = cfg.rate && !cfg.stages.count ? thread->connections * 5 : 0;
    uint64_t timeout_delay = TIMEOUT_INTERVAL_MS + stagger;

    if (cfg.stages.conns) aeCreateTimeEvent(loop, 0, stage_tick, thread, NULL);
    // wrk2's calibration resets the histograms after 10 s: never with --stages,
    // whose first stages would be lost.
    if (cfg.rate && !cfg.stages.count) {
        aeCreateTimeEvent(loop, CALIBRATE_DELAY_MS + stagger, calibrate, thread, NULL);
    } else {
        thread->interval = RECORD_INTERVAL_MS;
        aeCreateTimeEvent(loop, thread->interval, sample_rate, thread, NULL);
    }
    aeCreateTimeEvent(loop, timeout_delay, check_timeouts, thread, NULL);
    aeCreateTimeEvent(loop, LIMITS_INTERVAL_MS, check_limits, thread, NULL);
    if (cfg.warmup) {
        uint64_t now = time_us();
        thread->warming = true;
        aeCreateTimeEvent(loop, warmup_end > now ? (warmup_end - now) / 1000 : 0,
                          end_warmup, thread, NULL);
    }

    thread->iv_next = UINT64_MAX;
    if (cfg.interval_us) {   // the first boundary, one interval after the run origin
        hdr_init(1, MAX_LATENCY, 3, &thread->iv_latency);
        if (cfg.rate) hdr_init(1, MAX_LATENCY, 3, &thread->iv_u_latency);
        uint64_t next = warmup_end + cfg.interval_us, now = time_us();
        thread->iv_next = next < thread->stop_at ? next : UINT64_MAX;
        if (thread->iv_next != UINT64_MAX) {
            aeCreateTimeEventUs(loop, thread->iv_next > now ? thread->iv_next - now : 0, interval_tick, thread, NULL);
        }
    }

    thread->start = time_us();
    if (thread->stop_at > thread->start) {
        aeCreateTimeEventUs(loop, thread->stop_at - thread->start, stop_thread, thread, NULL);
    }
    aeMain(loop);
    if (cfg.interval_us) interval_hand_off(thread, true);   // the rest: the last, partial interval

    aeDeleteEventLoop(loop);
    zfree(thread->cs);

    __sync_sub_and_fetch(&threads_running, 1);
    return NULL;
}

static int connect_socket(thread *thread, connection *c) {
    struct addrinfo *addr = c->addr ? c->addr : thread->addr;
    struct aeEventLoop *loop = thread->loop;
    int fd, flags;

    // HTTP/3: a UDP socket, connected so that send() and recv() need no addresses
    fd = cfg.http3 ? wpk_socket(addr->ai_family, SOCK_DGRAM, IPPROTO_UDP)
                   : wpk_socket(addr->ai_family, addr->ai_socktype, addr->ai_protocol);
    if (fd < 0) goto error;

    wpk_nonblock(fd);

    if (cfg.source_count) {   // next source address of the target's family
        int i;
        do {
            i = thread->source_next++ % cfg.source_count;
        } while (cfg.source[i].ss_family != addr->ai_family);
        if (wpk_bind(fd, (struct sockaddr *) &cfg.source[i], cfg.source_len[i]) == -1) goto error;
    }

    // A new connection has nothing in flight: whatever was pending died with the old one.
    c->connected   = false;
    c->tcp_done    = false;
    c->in_response = false;
    c->has_pending = false;
    c->pending     = 0;
    c->written     = 0;

    if (wpk_connect(fd, addr->ai_addr, addr->ai_addrlen) == -1) {
        if (!wpk_connect_pending()) goto error;
    }

    c->latest_connect = time_us();

    if (cfg.http3) {   // the QUIC handshake starts now; mux_up() when it completes
        c->fd = fd;
        if (h3_open(c, c->sni ? c->sni : cfg.host)) {   // --targets: its origin's name
            c->fd = -1;
            goto error;
        }
        return fd;
    }

    wpk_nodelay(fd);

    flags = AE_READABLE | AE_WRITABLE;
    if (aeCreateFileEvent(loop, fd, flags, socket_connected, c) == AE_OK) {
        c->parser.data = c;
        c->fd = fd;
        return fd;
    }

  error:
    // socket(), bind() or connect() failed outright (e.g. out of ports or fds):
    // retry after a pause; the connection used to be lost for the rest of the run.
    thread->errors.connect++;
    if (fd >= 0) wpk_close(fd);
    aeCreateTimeEvent(loop, CONNECT_RETRY_MS, delayed_reconnect, c, NULL);
    return -1;
}

static int reconnect_socket(thread *thread, connection *c) {
    if (cfg.bailout) report_errors(thread); // every connect/read/write error path lands here
    close_connection(thread, c);
    if (!c->active) return 0;               // a --stages ramp closed it
    return connect_socket(thread, c);
}

static int delayed_reconnect(aeEventLoop *loop, long long id, void *data) {
    connection *c = data;
    if (c->active) connect_socket(c->thread, c);
    return AE_NOMORE;
}

static int delayed_initial_connect(aeEventLoop *loop, long long id, void *data) {
    connection* c = data;
    c->thread_start = time_us();
    connect_socket(c->thread, c);
    return AE_NOMORE;
}

static int calibrate(aeEventLoop *loop, long long id, void *data) {
    thread *thread = data;

    long double mean = hdr_mean(thread->latency_histogram);
    long double latency = hdr_value_at_percentile(
            thread->latency_histogram, 90.0) / 1000.0L;
    long double interval = MAX(latency * 2, 10);

    if (mean == 0) return CALIBRATE_DELAY_MS;

    thread->mean     = (uint64_t) mean;
    hdr_reset(thread->latency_histogram);
    hdr_reset(thread->u_latency_histogram);
    for (uint64_t k = 0; k < target_hists; k++) hdr_reset(thread->tstats[k].latency);

    thread->start    = time_us();
    thread->interval = interval;
    thread->requests = 0;

    printf("  Thread calibration: mean lat.: %.3fms, rate sampling interval: %dms\n",
            (thread->mean)/1000.0,
            thread->interval);

    aeCreateTimeEvent(loop, thread->interval, sample_rate, thread, NULL);

    return AE_NOMORE;
}

static void report_errors(thread *thread) {
    errors *e = &thread->errors;
    uint64_t sum = (uint64_t) e->connect + e->read + e->write + e->timeout + e->status + e->mismatch + e->reset;
    if (sum > thread->errors_reported) {
        uint64_t total = __sync_add_and_fetch(&errors_total, sum - thread->errors_reported);
        thread->errors_reported = sum;
        if (cfg.bailout && total >= cfg.bailout && !stop) {
            stopped_by = STOP_BAILOUT;
            stop = 1;
        }
    }
}

static int check_limits(aeEventLoop *loop, long long id, void *data) {
    thread *thread = data;
    report_errors(thread);
    if (stop) {
        aeStop(loop);
    }
    return LIMITS_INTERVAL_MS;
}

static int end_warmup(aeEventLoop *loop, long long id, void *data) {
    thread *thread = data;
    report_errors(thread); // warmup errors still count towards --bailout

    thread->complete = 0;
    thread->requests = 0;
    thread->bytes    = 0;
    memset(&thread->errors, 0, sizeof(thread->errors));
    memset(thread->status_codes, 0, sizeof(thread->status_codes));
    thread->errors_reported = 0;
    thread->lag_max = 0;
    thread->reconnects = 0;
    hdr_reset(thread->latency_histogram);
    hdr_reset(thread->u_latency_histogram);
    hdr_reset(thread->connect_histogram);
    hdr_reset(thread->tls_histogram);
    if (thread->iv_latency)   hdr_reset(thread->iv_latency);
    if (thread->iv_u_latency) hdr_reset(thread->iv_u_latency);
    thread->iv_complete = thread->iv_bytes = 0;
    memset(&thread->iv_errors, 0, sizeof(thread->iv_errors));
    memset(thread->iv_status, 0, sizeof(thread->iv_status));
    for (uint64_t k = 0; k < target_count; k++) {
        target_stats *ts = &thread->tstats[k];
        ts->requests = 0;
        memset(&ts->errors, 0, sizeof(ts->errors));
        if (ts->latency) hdr_reset(ts->latency);
    }
    thread->start   = time_us();
    thread->warming = false;
    return AE_NOMORE;
}

static int check_timeouts(aeEventLoop *loop, long long id, void *data) {
    thread *thread = data;
    connection *c  = thread->cs;
    uint64_t now   = time_us();

    uint64_t maxAge = now - (cfg.timeout * 1000);

    for (uint64_t i = 0; i < thread->connections; i++, c++) {
        if (c->streams) {   // HTTP/2: every stream in flight
            for (uint64_t k = 0; k < cfg.streams; k++) {
                if (c->streams[k].id >= 0 && maxAge > c->streams[k].start) thread->errors.timeout++;
            }
        } else if (c->has_pending && maxAge > c->start) {   // idle connections cannot time out
            thread->errors.timeout++;
            target_stats *ts = target_in_flight(c);
            if (ts) ts->errors.timeout++;
        }
    }

    if (stop || now >= thread->stop_at) {
        aeStop(loop);
    }

    return TIMEOUT_INTERVAL_MS;
}

static int sample_rate(aeEventLoop *loop, long long id, void *data) {
    thread *thread = data;

    uint64_t elapsed_ms = (time_us() - thread->start) / 1000;
    uint64_t requests = (thread->requests / (double) elapsed_ms) * 1000;

    if (!thread->warming) {
        pthread_mutex_lock(&statistics.mutex);
        stats_record(statistics.requests, requests);
        pthread_mutex_unlock(&statistics.mutex);
    }

    thread->requests = 0;
    thread->start    = time_us();

    return thread->interval;
}

static int header_field(llhttp_t *parser, const char *at, size_t len) {
    connection *c = parser->data;
    if (c->state == VALUE) {
        *c->headers.cursor++ = '\0';
        c->state = FIELD;
    }
    buffer_append(&c->headers, at, len);
    return 0;
}

static int header_value(llhttp_t *parser, const char *at, size_t len) {
    connection *c = parser->data;
    if (c->state == FIELD) {
        *c->headers.cursor++ = '\0';
        c->state = VALUE;
    }
    buffer_append(&c->headers, at, len);
    return 0;
}

static int response_body(llhttp_t *parser, const char *at, size_t len) {
    connection *c = parser->data;
    buffer_append(&c->body, at, len);
    return 0;
}

static uint64_t usec_to_next_send(connection *c) {
    uint64_t now = time_us();

    if (!cfg.rate) return 0; // closed loop: send as soon as possible

    // The next request's place in the schedule (HTTP/2: after those in flight).
    uint64_t k = c->complete + c->inflight;
    uint64_t next_start_time = cfg.stages.count ? stage_due(c, k)
                                                : c->thread_start + (k / c->throughput);

    // How far this send is behind its place in the original schedule.
    thread *t = c->thread;
    if (now > next_start_time && !t->warming && now - next_start_time > t->lag_max) {
        t->lag_max = now - next_start_time;
    }

    bool send_now = true;

    // Due within SEND_WINDOW_US counts as due: one wakeup then serves every send
    // that close, instead of one wakeup per send (-R CPU cost). A send can go
    // out up to that much early; its latency is then measured from the send.
    if (next_start_time > now + SEND_WINDOW_US) {
        // We are on pace. Indicate caught_up and don't send now.
        c->caught_up = true;
        send_now = false;
    } else {
        // We are behind
        if (c->caught_up) {
            // This is the first fall-behind since we were last caught up
            c->caught_up = false;
            c->catch_up_start_time = now;
            c->complete_at_catch_up_start = k;
            if (cfg.stages.count) {   // catch up at twice the rate due now
                double r = stages_value_at(&cfg.stages, now - cfg.stages_origin) / cfg.connections;
                c->catch_up_throughput = MAX(r, 1.0) * 2 / 1e6;
            }
        }

        // Figure out if it's time to send, per catch up throughput:
        uint64_t complete_since_catch_up_start =
                k - c->complete_at_catch_up_start;

        next_start_time = c->catch_up_start_time +
                (complete_since_catch_up_start / c->catch_up_throughput);

        if (next_start_time > now) {
            // Not yet time to send, even at catch-up throughout:
            send_now = false;
        }
    }

    if (send_now) {
        c->latest_should_send_time = now;
        c->latest_expected_start = next_start_time;
    }

    return send_now ? 0 : (next_start_time - now);
}

static int delay_request(aeEventLoop *loop, long long id, void *data) {
    connection* c = data;
    // Stale timer: the connection was replaced (socket_connected restarts sending),
    // or a request is in flight (response_complete restarts it).
    if (!c->connected || c->has_pending) return AE_NOMORE;
    uint64_t time_usec_to_wait = usec_to_next_send(c);
    if (time_usec_to_wait) {   // not yet: wait the exact remainder (re-arming returns ms)
        aeCreateTimeEventUs(loop, time_usec_to_wait, delay_request, c, NULL);
        return AE_NOMORE;
    }
    socket_writeable(loop, c->fd, c, AE_WRITABLE);
    return AE_NOMORE;
}

// --targets: the next cfg.batch targets of this thread's round-robin over the
// connection's origin, written as one batch.
static void next_targets(thread *t, connection *c) {
    target_origin *o = &origins[c->origin];
    c->tfirst = t->tnext[c->origin];
    t->tnext[c->origin] = (c->tfirst + cfg.batch) % o->count;
    if (cfg.batch == 1) {   // no copy: write the shared request directly
        c->request = targets[o->list[c->tfirst]].request;
        c->length  = targets[o->list[c->tfirst]].length;
        return;
    }
    size_t total = 0;
    for (uint64_t i = 0; i < cfg.batch; i++) total += targets[o->list[(c->tfirst + i) % o->count]].length;
    if (total > c->tcap) {
        c->tbuf = zrealloc(c->tbuf, total);
        c->tcap = total;
    }
    char *p = c->tbuf;
    for (uint64_t i = 0; i < cfg.batch; i++) {
        target *g = &targets[o->list[(c->tfirst + i) % o->count]];
        memcpy(p, g->request, g->length);
        p += g->length;
    }
    c->request = c->tbuf;
    c->length  = total;
}

// The target whose response is next on this connection: responses arrive in
// request order, so it is the batch's first plus the responses already in
// (a FIFO of consecutive positions in the origin's round-robin).
static target_stats *target_in_flight(connection *c) {
    if (c->mux) return NULL;   // HTTP/2: each stream carries its own (stream.ts)
    if (!target_count || !c->has_pending || !c->pending || c->pending > cfg.pipeline) return NULL;
    target_origin *o = &origins[c->origin];
    return &c->thread->tstats[o->list[(c->tfirst + cfg.pipeline - c->pending) % o->count]];
}

static int response_begin(llhttp_t *parser) {
    connection *c = parser->data;
    c->in_response = true;
    return 0;
}

// One response, any protocol: counters, status codes, expectations and
// response(). headers NULL: don't call response(). false: the run is over
// (the response is not counted), leave the connection alone.
static bool count_response(connection *c, int status, buffer *headers, buffer *body,
                           target_stats *ts, uint64_t now, int *stage_now, bool *last) {
    thread *thread = c->thread;
    *last = false;

    if (stop) {
        aeStop(thread->loop);
        return false;
    }

    if (cfg.requests && !thread->warming) {
        uint64_t n = __sync_add_and_fetch(&responses_total, 1);
        if (n > cfg.requests) {
            aeStop(thread->loop);
            return false;
        }
        *last = (n == cfg.requests);
    }

    // --interval-out: a response belongs to the interval in which it completed
    if (now >= thread->iv_next && !thread->warming) interval_roll(thread, now);

    thread->complete++;
    thread->requests++;
    if (ts) ts->requests++;
    *stage_now = cfg.stages.count && !thread->warming
               ? stages_index_at(&cfg.stages, now > cfg.stages_origin ? now - cfg.stages_origin : 0) : -1;
    if (*stage_now >= 0) thread->stage_requests[*stage_now]++;

    if (status > 399) {
        thread->errors.status++;
        if (ts) ts->errors.status++;
        if (cfg.bailout) report_errors(thread);
    }
    if (status > 0 && status < 600) {
        thread->status_codes[status]++;
    }

    if ((cfg.expect_status_set && (status <= 0 || status >= 600 || !cfg.expect_status[status])) ||
        (cfg.expect_body && !contains(body->buffer, body->cursor - body->buffer, cfg.expect_body))) {
        thread->errors.mismatch++;
        if (ts) ts->errors.mismatch++;
        if (cfg.bailout) report_errors(thread);
    }

    if (headers) {
        script_response(thread->L, status, headers, body);
    } else if (cfg.expect_body) {
        buffer_reset(body);
    }

    if (now >= thread->stop_at) {
        aeStop(thread->loop);
        return false;
    }

    // Count all responses (including pipelined ones:)
    c->complete++;
    return true;
}

// One response's latency, everywhere it is reported (HTTP/1.1 and HTTP/2 alike).
static void record_latency(thread *thread, uint64_t now, uint64_t corrected_start,
                           uint64_t actual_start, int stage_now, target_stats *ts) {
    uint64_t corrected = now - corrected_start, actual = now - actual_start;
    hdr_record_value(thread->latency_histogram, corrected);
    hdr_record_value(thread->u_latency_histogram, actual);
    if (thread->iv_latency)   hdr_record_value(thread->iv_latency, corrected);
    if (thread->iv_u_latency) hdr_record_value(thread->iv_u_latency, actual);
    if (stage_now >= 0) hdr_record_value(thread->stage_histogram[stage_now], corrected);
    if (ts && ts->latency) hdr_record_value(ts->latency, corrected);
}

static void last_response(thread *thread) {
    stopped_by = STOP_REQUESTS;
    stop = 1;
    aeStop(thread->loop);
}

static int response_complete(llhttp_t *parser) {
    connection *c = parser->data;
    thread *thread = c->thread;
    uint64_t now = time_us();
    int status = parser->status_code, stage_now;
    bool last;

    c->in_response = false;

    if (c->headers.buffer) *c->headers.cursor++ = '\0';
    target_stats *ts = target_in_flight(c);   // before c->pending moves on
    bool counted = count_response(c, status, c->headers.buffer ? &c->headers : NULL, &c->body, ts,
                                  now, &stage_now, &last);
    c->state = FIELD;
    if (!counted) goto done;

    // Note that expected start time is computed based on the completed
    // response count seen at the beginning of the last request batch sent.
    // A single request batch send may contain multiple requests, and
    // result in multiple responses. If we incorrectly calculated expect
    // start time based on the completion count of these individual pipelined
    // requests we can easily end up "gifting" them time and seeing
    // negative latencies.
    uint64_t expected_latency_start = cfg.rate ? c->corrected_start : c->actual_latency_start;

    int64_t expected_latency_timing = now - expected_latency_start;
    uint64_t corrected_start = expected_latency_start;

    if (expected_latency_timing < 0) {
        printf("\n\n ---------- \n\n");
        printf("We are about to crash and die (recoridng a negative #)");
        printf("This wil never ever ever happen...");
        printf("But when it does. The following information will help in debugging");
        printf("response_complete:\n");
        printf("  expected_latency_timing = %lld\n", (long long) expected_latency_timing);
        printf("  now = %lld\n", (long long) now);
        printf("  expected_latency_start = %lld\n", (long long) expected_latency_start);
        printf("  c->thread_start = %lld\n", (long long) c->thread_start);
        printf("  c->complete = %lld\n", (long long) c->complete);
        printf("  throughput = %g\n", c->throughput);
        printf("  latest_should_send_time = %lld\n", (long long) c->latest_should_send_time);
        printf("  latest_expected_start = %lld\n", (long long) c->latest_expected_start);
        printf("  latest_connect = %lld\n", (long long) c->latest_connect);
        printf("  latest_write = %lld\n", (long long) c->latest_write);

        expected_latency_start = c->thread_start +
                ((c->complete ) / c->throughput);
        printf("  next expected_latency_start = %lld\n", (long long) expected_latency_start);
    }

    c->latest_should_send_time = 0;
    c->latest_expected_start = 0;

    if (--c->pending == 0) {
        c->has_pending = false;
        c->idle_since  = now;
        c->send_next   = true;   // socket_readable writes it, once the parser has returned
    }

    // Record if needed, either last in batch or all, depending in cfg:
    if (cfg.record_all_responses || !c->has_pending) {
        record_latency(thread, now, corrected_start, c->actual_latency_start, stage_now, ts);
    }

    if (last) last_response(thread);

    if (!c->active && !c->has_pending) {   // a --stages ramp is closing this connection
        close_connection(thread, c);
        goto done;
    }


    if (!llhttp_should_keep_alive(parser) || cfg.no_keepalive) {
        thread->reconnects++;
        reconnect_socket(thread, c);
        goto done;
    }
    // llhttp continues with the next response on this connection by itself.

  done:
    return 0;
}

static void socket_connected(aeEventLoop *loop, int fd, void *data, int mask) {
    connection *c = data;
    thread *thread = c->thread;

    if (!c->tcp_done) {
        if (wpk_sock_error(fd)) goto error;   // refused, unreachable, timed out
        c->tcp_done = true;
        c->tcp_at   = time_us();
        hdr_record_value(thread->connect_histogram, c->tcp_at - c->latest_connect);
    }

    switch (SOCK(c)->connect(c, c->sni ? c->sni : cfg.host)) {
        case OK:    break;
        case ERROR: goto error;
        case RETRY: return;
    }
    uint64_t now = time_us();
    if (c->ssl) hdr_record_value(thread->tls_histogram, now - c->tcp_at);
    c->connected  = true;
    c->idle_since = now;

    if (cfg.mux) {
        if (cfg.ctx && !ssl_alpn_is(c, "h2")) {
            static volatile int reported = 0;
            if (__sync_bool_compare_and_swap(&reported, 0, 1)) {
                fprintf(stderr, "%s did not select HTTP/2 (ALPN h2); omit --http2 to test HTTP/1.1\n", cfg.host);
                exit(1);
            }
            goto error;
        }
        if (h2_open(c)) goto error;
        aeDeleteFileEvent(loop, fd, AE_WRITABLE);
        aeCreateFileEvent(loop, fd, AE_READABLE, mux_readable, c);
        mux_settle(c);   // SETTINGS and the first requests
        return;
    }

    llhttp_init(&c->parser, HTTP_RESPONSE, &parser_settings);
    llhttp_set_lenient_optional_cr_before_lf(&c->parser, 1); // http_parser accepted bare LF
    c->parser.data = c;
    c->written = 0;

    aeCreateFileEvent(c->thread->loop, fd, AE_READABLE, socket_readable, c);

    aeCreateFileEvent(c->thread->loop, fd, AE_WRITABLE, socket_writeable, c);

    return;

  error:
    // Refused or failed: retry after a pause instead of spinning on a dead server.
    thread->errors.connect++;
    if (cfg.bailout) report_errors(thread);
    close_connection(thread, c);
    aeCreateTimeEvent(thread->loop, CONNECT_RETRY_MS, delayed_reconnect, c, NULL);
}

static void socket_writeable(aeEventLoop *loop, int fd, void *data, int mask) {
    connection *c = data;
    thread *thread = c->thread;

    if (!c->written) {
        uint64_t time_usec_to_wait = usec_to_next_send(c);
        if (time_usec_to_wait) {
            // Not yet time to send: wait exactly that long. (wrk2 rounded up
            // to whole ms plus 0.5, and the lateness showed up as latency.)
            aeDeleteFileEvent(loop, fd, AE_WRITABLE);
            aeCreateTimeEventUs(thread->loop, time_usec_to_wait, delay_request, c, NULL);
            return;
        }
        if (cfg.delay && !c->delayed) {
            uint64_t msec = script_delay(thread->L);
            if (msec > 0) {
                c->delayed = true;
                aeDeleteFileEvent(loop, fd, AE_WRITABLE);
                aeCreateTimeEvent(thread->loop, msec, delay_request, c, NULL);
                return;
            }
        }
        c->delayed = false;
        c->latest_write = time_us();
    }

    if (!c->written && target_count) {
        next_targets(thread, c);
    } else if (!c->written && cfg.dynamic) {
        if (cfg.batch > 1) script_request_batch(thread->L, &c->request, &c->length, cfg.batch);
        else               script_request(thread->L, &c->request, &c->length);
    }

    char  *buf = c->request + c->written;
    size_t len = c->length  - c->written;
    size_t n;

    if (!c->written) {
        c->start = time_us();
        if (!c->has_pending) {
            c->actual_latency_start = c->start;
            c->complete_at_last_batch_start = c->complete;
            c->has_pending = true;
            if (cfg.rate) {
                // Corrected latency starts at the schedule when the server made
                // this send late (the connection was still busy, or not yet
                // connected, at its scheduled time): that is the queueing
                // coordinated omission would hide. If the connection was free
                // on time, any lateness is this client's own (timer granularity,
                // CPU): it starts at the actual send, and shows in the schedule
                // lag and achieved rate instead.
                uint64_t expected = cfg.stages.count ? stage_due(c, c->complete_at_last_batch_start)
                                                     : c->thread_start + c->complete_at_last_batch_start / c->throughput;
                c->corrected_start = c->idle_since <= expected ? c->start : expected;
            }
        }
        c->pending = cfg.pipeline;
    }

    switch (SOCK(c)->write(c, buf, len, &n)) {
        case OK:    break;
        case ERROR: goto error;
        case RETRY: aeCreateFileEvent(loop, fd, AE_WRITABLE, socket_writeable, c); return;
    }

    c->written += n;
    if (c->written == c->length) {
        c->written = 0;
        aeDeleteFileEvent(loop, fd, AE_WRITABLE);   // no syscall unless it was watched
    } else {
        aeCreateFileEvent(loop, fd, AE_WRITABLE, socket_writeable, c);
    }

    return;

  error:
    thread->errors.write++;
    target_stats *ts = target_in_flight(c);
    if (ts) ts->errors.write++;
    reconnect_socket(thread, c);
}


static void socket_readable(aeEventLoop *loop, int fd, void *data, int mask) {
    connection *c = data;
    size_t n;

    do {
        switch (SOCK(c)->read(c, &n)) {
            case OK:    break;
            case ERROR: goto error;
            case RETRY: goto send;
        }

        if (n == 0) {
            // Idle: nothing in flight, so the server closed a keep-alive
            // connection (its idle timeout). Reconnect; not an error.
            if (!c->has_pending && !c->in_response && !c->written) {
                c->thread->reconnects++;
                reconnect_socket(c->thread, c);
                return;
            }
            // EOF completes a close-delimited response (response_complete then
            // reconnects, unless the run is stopping). EOF anywhere else, with
            // a request in flight or mid-body, means the server dropped it: a read error.
            bool completes = c->in_response && llhttp_message_needs_eof(&c->parser);
            if (llhttp_finish(&c->parser) != HPE_OK || !completes) goto error;
            return;
        }
        if (llhttp_execute(&c->parser, c->buf, n) != HPE_OK) goto error;
        c->thread->bytes += n;
    } while (n == RECVBUF && SOCK(c)->readable(c) > 0);

  send:
    // A response completed: write the next request now rather than wait a loop
    // pass for writability (two epoll_ctl calls and a wakeup per request).
    if (c->send_next) {
        c->send_next = false;
        if (!loop->stop) socket_writeable(loop, c->fd, c, AE_WRITABLE);
    }
    return;

  error:
    c->thread->errors.read++;
    target_stats *ts = target_in_flight(c);
    if (ts) ts->errors.read++;
    reconnect_socket(c->thread, c);
}

// ---------------------------------------------------------------------------
// HTTP/2 (P22): one nghttp2 session per connection, up to -p streams in flight
// (fewer if the server's SETTINGS_MAX_CONCURRENT_STREAMS is lower). Each stream
// is one request with its own latency, scheduled like a connection of its own:
// in -R mode request k of a connection is due at thread_start + k/throughput.

#define MUX_OUT_BATCH 16384   // gather frames up to this much per socket write

static uint64_t mux_limit(connection *c) {
    return MIN(cfg.streams, cfg.http3 ? h3_max_streams(c) : h2_max_streams(c));
}

static void mux_release(connection *c, stream *s) {
    s->id = -1;
    hreq_unref(s->req);
    s->req = NULL;
    buffer_reset(&s->headers);
    buffer_reset(&s->body);
}

// The next request to send: the static one, or the next of request()'s results.
static stream *mux_take_request(connection *c, stream *s) {
    thread *thread = c->thread;
    hreq_set *set = thread->mux_static;
    if (cfg.dynamic) {
        if (!c->mux_reqs || c->mux_next >= c->mux_reqs->n) {
            hreq_unref(c->mux_reqs);
            c->mux_next = 0;
            script_request(thread->L, &c->request, &c->length);
            const char *err;
            c->mux_reqs = hreq_parse(c->request, c->length, cfg.h2c ? "http" : "https", cfg.authority, &err);
            if (!c->mux_reqs) {
                static volatile int reported = 0;
                if (__sync_bool_compare_and_swap(&reported, 0, 1)) {
                    fprintf(stderr, "request() result cannot be sent over HTTP/2: %s\n", err);
                }
                return NULL;
            }
        }
        set = c->mux_reqs;
    }
    s->ts = NULL;
    if (target_count) {   // --targets: the next of this connection's origin, one per stream
        target_origin *o = &origins[c->origin];
        uint64_t pos = thread->tnext[c->origin];
        thread->tnext[c->origin] = (pos + 1) % o->count;
        uint64_t k = o->list[pos];
        if (!thread->mux_targets) thread->mux_targets = zcalloc(target_count * sizeof(hreq_set *));
        if (!thread->mux_targets[k]) {   // converted once per thread, on first use
            const char *err;
            hreq_set *t = hreq_parse(targets[k].request, targets[k].length,
                                     targets[k].tls ? "https" : "http", cfg.authority, &err);
            if (!t) {
                fprintf(stderr, "target %"PRIu64" cannot be sent over HTTP/2: %s\n", k + 1, err);
                exit(1);
            }
            thread->mux_targets[k] = t;   // the cache holds one reference
        }
        set = thread->mux_targets[k];
        s->ts = &thread->tstats[k];
    }
    s->r = &set->r[c->mux_next++ % set->n];
    s->req = set;
    set->refs++;
    return s;
}

static int mux_timer(aeEventLoop *loop, long long id, void *data) {
    connection *c = data;
    if (c->mux_timer_id == id) c->mux_timer_id = -1;
    if (c->connected && c->mux) mux_settle(c);
    return AE_NOMORE;
}

static void mux_arm(connection *c, uint64_t us) {
    uint64_t at = time_us() + us;
    if (c->mux_timer_id >= 0) {
        if (c->mux_timer_at <= at) return;   // an earlier one is armed
        // Replace the later one: left armed, it would still wake the loop (P24).
        aeDeleteTimeEvent(c->thread->loop, c->mux_timer_id);
    }
    c->mux_timer_at = at;
    c->mux_timer_id = aeCreateTimeEventUs(c->thread->loop, us, mux_timer, c, NULL);
}

// Start requests while streams are free and (-R) due.
static void mux_pump(connection *c) {
    thread *thread = c->thread;
    if (c->goaway || !c->active || stop) return;
    uint64_t limit = mux_limit(c);
    while (c->inflight < limit) {
        if (cfg.no_keepalive && c->mux_sent) return;   // one request per connection
        uint64_t wait = usec_to_next_send(c);
        if (wait) {
            mux_arm(c, wait);
            return;
        }
        if (cfg.delay && !c->delayed) {
            uint64_t msec = script_delay(thread->L);
            if (msec > 0) {
                c->delayed = true;
                mux_arm(c, msec * 1000);
                return;
            }
        }
        c->delayed = false;

        stream *s = c->streams;
        while (s->id >= 0) s++;   // inflight < limit <= cfg.streams: one is free
        if (!mux_take_request(c, s)) {   // a malformed request() result: try again later
            thread->errors.write++;
            mux_arm(c, CONNECT_RETRY_MS * 1000);
            return;
        }
        uint64_t now = time_us();
        s->start    = now;
        s->status   = 0;
        s->reset    = s->interim = false;
        s->body_off = 0;
        s->done_at  = 0;
        s->rejected = false;
        if (cfg.rate) {   // the P16 rule, per stream: see socket_writeable
            uint64_t k = c->complete + c->inflight;
            uint64_t expected = cfg.stages.count ? stage_due(c, k) : c->thread_start + k / c->throughput;
            s->corrected_start = c->idle_since <= expected ? now : expected;
        }
        int64_t id = cfg.http3 ? h3_submit(c, s) : h2_submit(c, s);
        if (id < 0) {
            mux_release(c, s);
            thread->errors.write++;
            mux_arm(c, CONNECT_RETRY_MS * 1000);
            return;
        }
        s->id = id;
        c->inflight++;
        c->mux_sent++;
        c->has_pending  = true;
        c->latest_write = now;
    }
}

// Write what the session has to send; false: the connection failed (and was replaced).
static bool mux_flush(connection *c) {
    thread *thread = c->thread;
    for (;;) {
        if (c->out_off == c->out_len) {
            c->out_off = c->out_len = 0;
            while (c->out_len < MUX_OUT_BATCH) {
                const uint8_t *data;
                ssize_t n = h2_pull(c, &data);
                if (n < 0) goto error;
                if (n == 0) break;
                if (c->out_len + n > c->out_cap) {
                    c->out_cap = MAX(c->out_cap * 2, c->out_len + n);
                    c->out = zrealloc(c->out, c->out_cap);
                }
                memcpy(c->out + c->out_len, data, n);
                c->out_len += n;
            }
            if (!c->out_len) {
                if (aeGetFileEvents(thread->loop, c->fd) & AE_WRITABLE) aeDeleteFileEvent(thread->loop, c->fd, AE_WRITABLE);
                return true;
            }
        }
        size_t n;
        switch (SOCK(c)->write(c, c->out + c->out_off, c->out_len - c->out_off, &n)) {
            case OK:    c->out_off += n; break;
            case ERROR: goto error;
            case RETRY:
                if (!(aeGetFileEvents(thread->loop, c->fd) & AE_WRITABLE)) {
                    aeCreateFileEvent(thread->loop, c->fd, AE_WRITABLE, mux_writeable, c);
                }
                return true;
        }
    }

  error:
    thread->errors.write++;
    reconnect_socket(thread, c);
    return false;
}

static void mux_writeable(aeEventLoop *loop, int fd, void *data, int mask) {
    mux_flush(data);
}

// After the session ran (bytes in, a timer): close, reconnect, or send more.
void mux_settle(connection *c) {
    thread *thread = c->thread;
    if (!c->inflight) {
        if (!c->active) {   // a --stages ramp is closing this connection
            close_connection(thread, c);
            return;
        }
        if (c->goaway || (cfg.http3 ? h3_done(c) : h2_done(c)) || (cfg.no_keepalive && c->mux_sent)) {
            thread->reconnects++;
            reconnect_socket(thread, c);
            return;
        }
    }
    mux_pump(c);
    if (!cfg.http3) mux_flush(c);
    else if (h3_flush(c)) mux_lost(c, c->connected ? MUX_LOST_ERROR : MUX_LOST_CONNECT);
}

// HTTP/3: the QUIC handshake (transport and TLS in one) completed.
void mux_up(connection *c) {
    thread *thread = c->thread;
    uint64_t now = time_us();
    hdr_record_value(thread->connect_histogram, now - c->latest_connect);
    hdr_record_value(thread->tls_histogram, now - c->latest_connect);
    c->connected  = true;
    c->idle_since = now;
}

// HTTP/3: the connection ended outside a stream; replace it.
void mux_lost(connection *c, int how) {
    thread *thread = c->thread;
    if (how == MUX_LOST_CONNECT) {   // as socket_connected: retry after a pause
        thread->errors.connect++;
        if (cfg.bailout) report_errors(thread);
        close_connection(thread, c);
        aeCreateTimeEvent(thread->loop, CONNECT_RETRY_MS, delayed_reconnect, c, NULL);
        return;
    }
    if (how == MUX_LOST_CLOSED && !c->inflight) {
        thread->reconnects++;
    } else {
        thread->errors.read++;
    }
    reconnect_socket(thread, c);
}

static void mux_readable(aeEventLoop *loop, int fd, void *data, int mask) {
    connection *c = data;
    size_t n;

    do {
        switch (SOCK(c)->read(c, &n)) {
            case OK:    break;
            case ERROR: goto error;
            case RETRY: goto settle;
        }
        if (n == 0) {
            // Nothing in flight: the server closed an idle connection (or one it
            // sent GOAWAY on). Reconnect; not an error. Otherwise requests died.
            if (!c->inflight) {
                c->thread->reconnects++;
                reconnect_socket(c->thread, c);
                return;
            }
            goto error;
        }
        c->thread->bytes += n;
        if (h2_recv(c, c->buf, n)) goto error;   // protocol error: the session is dead
    } while (n == RECVBUF && SOCK(c)->readable(c) > 0);

  settle:
    mux_settle(c);
    return;

  error:
    c->thread->errors.read++;
    reconnect_socket(c->thread, c);
}

// From the protocol glue, also while it runs: count, free the slot, never close.
void mux_stream_closed(connection *c, stream *s, int how) {
    thread *thread = c->thread;
    uint64_t now = s->done_at ? s->done_at : time_us();   // HTTP/3: the response ended before its stream closed
    bool full = c->inflight >= mux_limit(c);

    if (how == MUX_DONE) {
        int stage_now;
        bool last;
        if (count_response(c, s->status, mux_want_headers ? &s->headers : NULL, &s->body, s->ts,
                           now, &stage_now, &last)) {
            record_latency(thread, now, cfg.rate ? s->corrected_start : s->start, s->start, stage_now, s->ts);
            if (last) last_response(thread);
        }
    } else if (how == MUX_RESET || how == MUX_ERROR) {
        if (how == MUX_RESET) thread->errors.reset++;
        else                  thread->errors.read++;
        if (s->ts) {
            if (how == MUX_RESET) s->ts->errors.reset++;
            else                  s->ts->errors.read++;
        }
        if (cfg.bailout) report_errors(thread);
    }   // MUX_REFUSED: never processed; its place in the schedule is taken again

    mux_release(c, s);
    c->inflight--;
    c->has_pending = c->inflight > 0;
    if (full) c->idle_since = now;   // a stream became free
}

// GOAWAY: finish the streams the server accepted, then reconnect. An error
// code (not NO_ERROR) means the server failed the connection: a read error.
void mux_goaway(connection *c, bool error) {
    c->goaway = true;
    if (error) c->thread->errors.read++;
}

static uint64_t time_us() {
    // Monotonic: immune to NTP/wall-clock steps during a run.
#ifdef _WIN32
    LARGE_INTEGER count, freq;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&count);
    return ((uint64_t) (count.QuadPart / freq.QuadPart) * 1000000) +
           ((uint64_t) (count.QuadPart % freq.QuadPart) * 1000000 / freq.QuadPart);
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return ((uint64_t) t.tv_sec * 1000000) + (t.tv_nsec / 1000);
#endif
}

static char *copy_url_part(char *url, struct http_parser_url *parts, enum http_parser_url_fields field) {
    char *part = NULL;

    if (parts->field_set & (1 << field)) {
        uint16_t off = parts->field_data[field].off;
        uint16_t len = parts->field_data[field].len;
        part = zcalloc(len + 1 * sizeof(char));
        memcpy(part, &url[off], len);
    }

    return part;
}

static struct option longopts[] = {
    { "connections",    required_argument, NULL, 'c' },
    { "duration",       required_argument, NULL, 'd' },
    { "threads",        required_argument, NULL, 't' },
    { "script",         required_argument, NULL, 's' },
    { "header",         required_argument, NULL, 'H' },
    { "latency",        no_argument,       NULL, 'L' },
    { "u_latency",      no_argument,       NULL, 'U' },
    { "batch_latency",  no_argument,       NULL, 'B' },
    { "timeout",        required_argument, NULL, 'T' },
    { "help",           no_argument,       NULL, 'h' },
    { "version",        no_argument,       NULL, 'v' },
    { "rate",           required_argument, NULL, 'R' },
    { "method",         required_argument, NULL, 'm' },
    { "body",           required_argument, NULL, OPT_BODY },
    { "body-file",      required_argument, NULL, OPT_BODY_FILE },
    { "json",           no_argument,       NULL, OPT_JSON },
    { "pipeline",       required_argument, NULL, 'p' },
    { "requests",       required_argument, NULL, 'n' },
    { "warmup",         required_argument, NULL, OPT_WARMUP },
    { "bailout",        required_argument, NULL, OPT_BAILOUT },
    { "progress",       required_argument, NULL, OPT_PROGRESS },
    { "targets",        required_argument, NULL, OPT_TARGETS },
    { "hist-out",       required_argument, NULL, OPT_HIST_OUT },
    { "expect-status",  required_argument, NULL, OPT_EXPECT_STATUS },
    { "expect-body",    required_argument, NULL, OPT_EXPECT_BODY },
    { "status-codes",   no_argument,       NULL, OPT_STATUS_CODES },
    { "verify",         no_argument,       NULL, OPT_VERIFY },
    { "cacert",         required_argument, NULL, OPT_CACERT },
    { "cert",           required_argument, NULL, OPT_CERT },
    { "key",            required_argument, NULL, OPT_KEY },
    { "sni",            required_argument, NULL, OPT_SNI },
    { "resolve",        required_argument, NULL, OPT_RESOLVE },
    { "unix-socket",    required_argument, NULL, OPT_UNIX },
    { "prometheus",     required_argument, NULL, OPT_PROMETHEUS },
    { "threshold",      required_argument, NULL, OPT_THRESHOLD },
    { "no-keepalive",   no_argument,       NULL, OPT_NO_KEEPALIVE },
    { "stages",         required_argument, NULL, OPT_STAGES },
    { "source-ip",      required_argument, NULL, OPT_SOURCE_IP },
    { "interval-out",   required_argument, NULL, OPT_INTERVAL_OUT },
    { "interval",       required_argument, NULL, OPT_INTERVAL },
    { "http2",          no_argument,       NULL, OPT_HTTP2 },
    { "h2c",            no_argument,       NULL, OPT_H2C },
    { "http3",          no_argument,       NULL, OPT_HTTP3 },
    { "busy-poll",      required_argument, NULL, OPT_BUSY_POLL },
    { NULL,             0,                 NULL,  0  }
};

// --source-ip A,B,...: numeric IPv4/IPv6 addresses (no ports), repeatable.
static int parse_source_ips(struct config *cfg, const char *list) {
    char *copy = strdup(list), *item = copy;
    int rc = 0;
    while (!rc && item) {
        char *comma = strchr(item, ',');
        if (comma) *comma++ = '\0';
        struct addrinfo hints = { .ai_flags = AI_NUMERICHOST, .ai_family = AF_UNSPEC }, *res = NULL;
        if (cfg->source_count == MAX_SOURCE_IPS) {
            fprintf(stderr, "--source-ip: at most %d addresses\n", MAX_SOURCE_IPS);
            rc = -1;
        } else if (!*item || getaddrinfo(item, NULL, &hints, &res) || !res) {
            fprintf(stderr, "--source-ip: '%s' is not a numeric IP address\n", item);
            rc = -1;
        } else {
            memcpy(&cfg->source[cfg->source_count], res->ai_addr, res->ai_addrlen);
            cfg->source_len[cfg->source_count++] = res->ai_addrlen;
        }
        if (res) freeaddrinfo(res);
        item = comma;
    }
    free(copy);
    return rc;
}

static bool have_source_for(int family) {
    for (int i = 0; i < cfg.source_count; i++) {
        if (cfg.source[i].ss_family == family) return true;
    }
    return false;
}

static int parse_args(struct config *cfg, char **url, struct http_parser_url *parts, char **headers, int argc, char **argv) {
    int c;
    bool version = false;
    char **header = headers;

    memset(cfg, 0, sizeof(struct config));
    cfg->threads     = 2;
    cfg->connections = 10;
    cfg->duration    = 10;
    cfg->timeout     = SOCKET_TIMEOUT_MS;
    cfg->rate        = 0;
    cfg->record_all_responses = true;

    while ((c = getopt_long(argc, argv, "t:c:d:s:H:T:R:m:p:n:LUBrv?", longopts, NULL)) != -1) {
        switch (c) {
            case 't':
                if (scan_metric(optarg, &cfg->threads)) return -1;
                break;
            case 'c':
                if (scan_metric(optarg, &cfg->connections)) return -1;
                break;
            case 'd':
                if (scan_time(optarg, &cfg->duration)) return -1;
                cfg->duration_set = true;
                break;
            case 's':
                cfg->script = optarg;
                break;
            case 'H':
                *header++ = optarg;
                break;
            case 'L':
                cfg->latency = true;
                break;
            case 'B':
                cfg->record_all_responses = false;
                break;
            case 'U':
                cfg->latency = true;
                cfg->u_latency = true;
                break;
            case 'T':
                if (scan_time(optarg, &cfg->timeout)) return -1;
                cfg->timeout *= 1000;
                break;
            case 'R':
                if (scan_rate(optarg, &cfg->rate)) {
                    fprintf(stderr, "invalid rate %s (use N or N/<dur>, e.g. 50/1s, 3000/1m; >= 1 req/s)\n", optarg);
                    return -1;
                }
                break;
            case 'p':
                if (scan_metric(optarg, &cfg->pipeline) || !cfg->pipeline) return -1;
                break;
            case 'n':
                if (scan_metric(optarg, &cfg->requests) || !cfg->requests) return -1;
                break;
            case OPT_WARMUP:
                if (scan_time(optarg, &cfg->warmup)) return -1;
                break;
            case OPT_BAILOUT:
                if (scan_metric(optarg, &cfg->bailout) || !cfg->bailout) return -1;
                break;
            case OPT_PROGRESS:
                if (scan_time(optarg, &cfg->progress) || !cfg->progress) return -1;
                break;
            case OPT_TARGETS:
                cfg->targets = optarg;
                break;
            case OPT_HIST_OUT:
                cfg->hist_out = optarg;
                break;
            case OPT_EXPECT_STATUS:
                if (parse_expect_status(optarg, cfg->expect_status)) {
                    fprintf(stderr, "invalid --expect-status %s (use e.g. 200,204 or 2xx)\n", optarg);
                    return -1;
                }
                cfg->expect_status_set = true;
                break;
            case OPT_EXPECT_BODY:
                cfg->expect_body = optarg;
                break;
            case OPT_STATUS_CODES:
                cfg->status_codes = true;
                break;
            case OPT_VERIFY:
                cfg->tls.verify = true;
                break;
            case OPT_CACERT:
                cfg->tls.cacert = optarg;
                cfg->tls.verify = true;
                break;
            case OPT_CERT:
                cfg->tls.cert = optarg;
                break;
            case OPT_KEY:
                cfg->tls.key = optarg;
                break;
            case OPT_SNI:
                cfg->tls.sni = optarg;
                break;
            case OPT_RESOLVE:
                if (cfg->resolve_count == MAX_RESOLVE) {
                    fprintf(stderr, "--resolve: at most %d\n", MAX_RESOLVE);
                    return -1;
                }
                cfg->resolve[cfg->resolve_count++] = optarg;
                break;
            case OPT_UNIX:
                cfg->unix_socket = optarg;
                break;
            case OPT_PROMETHEUS:
                cfg->prometheus = optarg;
                break;
            case OPT_THRESHOLD:
                if (threshold_add(optarg)) return -1;
                break;
            case OPT_NO_KEEPALIVE:
                cfg->no_keepalive = true;
                break;
            case OPT_STAGES:
                if (stages_parse(&cfg->stages, optarg)) return -1;
                break;
            case OPT_SOURCE_IP:
                if (parse_source_ips(cfg, optarg)) return -1;
                break;
            case OPT_INTERVAL_OUT:
                cfg->interval_out = optarg;
                break;
            case OPT_INTERVAL:
                if (iv_scan_interval(optarg, &cfg->interval_us)) {
                    fprintf(stderr, "invalid --interval %s (e.g. 500ms, 1s, 5s; at least 100ms)\n", optarg);
                    return -1;
                }
                break;
            case OPT_HTTP2:
                cfg->mux = true;
                break;
            case OPT_H2C:
                cfg->mux = cfg->h2c = true;
                break;
            case OPT_HTTP3:
                cfg->mux = cfg->http3 = true;
                break;
            case OPT_BUSY_POLL:
                if (scan_time_us(optarg, &cfg->busy_poll_us) || cfg->busy_poll_us > 10000) {
                    fprintf(stderr, "invalid --busy-poll %s (e.g. 20us, 50; at most 10ms)\n", optarg);
                    return -1;
                }
                break;
            case 'm':
                cfg->method = optarg;
                break;
            case OPT_BODY:
                cfg->body     = optarg;
                cfg->body_len = strlen(optarg);
                break;
            case OPT_BODY_FILE:
                if (read_file(optarg, &cfg->body, &cfg->body_len)) {
                    fprintf(stderr, "unable to read body file %s: %s\n", optarg, strerror(errno));
                    return -1;
                }
                break;
            case OPT_JSON:
                cfg->json = true;
                break;
            case 'v':
                printf("wperfk %s [%s]\n", VERSION, aeGetApiName());
#ifdef HAVE_HTTP3
                printf("Protocols: HTTP/1.1, HTTP/2, HTTP/3\n");
#else
                printf("Protocols: HTTP/1.1, HTTP/2 (built without HTTP/3)\n");
#endif
                printf("Based on wrk2 (C) 2014 Gil Tene, Mike Barker and wrk (C) 2012 Will Glozer and Extended/Updated by Sumeet Chhetri 2026\n");
                version = true;
                break;
            case 'h':
            case '?':
            case ':':
            default:
                return -1;
        }
    }

    if (version && optind == argc) exit(0); // plain `wperfk -v`

    char *target_url = argv[optind];
    if (optind == argc && cfg->targets) {
        if (!(target_url = targets_first_url(cfg->targets))) return -1;
    }

    if (!target_url || !cfg->threads || !cfg->duration) return -1;

    if (cfg->stages.count) {
        if (cfg->rate)         { fprintf(stderr, "--stages sets the rate: drop -R (start with a 0s stage)\n"); return -1; }
        if (cfg->duration_set) { fprintf(stderr, "--stages sets the duration: drop -d\n"); return -1; }
        if (cfg->warmup)       { fprintf(stderr, "--stages cannot be combined with --warmup (add a first stage)\n"); return -1; }
        cfg->duration = (cfg->stages.total_us + 999999) / 1000000;
        if (cfg->stages.conns) {          // closed loop; connections up to the peak
            cfg->connections = MAX((uint64_t) cfg->stages.max, cfg->threads);
        } else {                          // open loop; -R paths run at the peak rate
            cfg->rate = (uint64_t) ceil(cfg->stages.max);
        }
    }
    if (threshold_needs_rate() && !cfg->rate) {
        fprintf(stderr, "--threshold on achieved or lag needs -R (or rate --stages)\n");
        return -1;
    }
    if (cfg->no_keepalive && cfg->pipeline > 1) {
        fprintf(stderr, "--no-keepalive cannot be combined with -p\n");
        return -1;
    }
    if (cfg->interval_us && !cfg->interval_out) {
        fprintf(stderr, "--interval needs --interval-out\n");
        return -1;
    }
    if (cfg->interval_out && !cfg->interval_us) cfg->interval_us = 1000000;
    if (cfg->source_count && cfg->unix_socket) {
        fprintf(stderr, "--source-ip does not apply to --unix-socket\n");
        return -1;
    }

    if (!script_parse_url(target_url, parts)) {
        fprintf(stderr, "invalid URL: %s\n", target_url);
        return -1;
    }
    if (cfg->mux) {
        bool https = parts->field_data[UF_SCHEMA].len == 5;   // "https" (vs "http")
        if (cfg->http3 && (cfg->h2c || !https || cfg->unix_socket)) {
            fprintf(stderr, "--http3 needs an https:// URL, and no --h2c or --unix-socket\n");
            return -1;
        }
        if (cfg->h2c == https) {
            fprintf(stderr, cfg->h2c ? "--h2c is cleartext: use --http2 for an https:// URL\n"
                                     : "--http2 needs an https:// URL: use --h2c for cleartext HTTP/2\n");
            return -1;
        }
        cfg->streams = MAX(cfg->pipeline, 1);
    }

    if (!cfg->connections || cfg->connections < cfg->threads) {
        fprintf(stderr, "number of connections must be >= threads\n");
        return -1;
    }

    *url    = target_url;
    *header = NULL;

    return 0;
}

static void print_stats_header() {
    printf("  Thread Stats%6s%11s%8s%12s\n", "Avg", "Stdev", "Max", "+/- Stdev");
}

static void print_units(long double n, char *(*fmt)(long double), int width) {
    char *msg = fmt(n);
    int len = strlen(msg), pad = 2;

    if (isalpha(msg[len-1])) pad--;
    if (isalpha(msg[len-2])) pad--;
    width -= pad;

    printf("%*.*s%.*s", width, width, msg, pad, "  ");

    free(msg);
}

static void print_stats(char *name, stats *stats, char *(*fmt)(long double)) {
    uint64_t max = stats->max;
    long double mean  = stats_summarize(stats);
    long double stdev = stats_stdev(stats, mean);

    printf("    %-10s", name);
    print_units(mean,  fmt, 8);
    print_units(stdev, fmt, 10);
    print_units(max,   fmt, 9);
    printf("%8.2Lf%%\n", stats_within_stdev(stats, mean, stdev, 1));
}

static void print_hdr_latency(struct hdr_histogram* histogram, const char* description) {
    long double percentiles[] = { 50.0, 75.0, 90.0, 99.0, 99.9, 99.99, 99.999, 100.0};
    printf("  Latency Distribution (HdrHistogram - %s)\n", description);
    for (size_t i = 0; i < sizeof(percentiles) / sizeof(long double); i++) {
        long double p = percentiles[i];
        int64_t n = hdr_value_at_percentile(histogram, p);
        printf("%7.3Lf%%", p);
        print_units(n, format_time_us, 10);
        printf("\n");
    }
    printf("\n%s\n", "  Detailed Percentile spectrum:");
    hdr_percentiles_print(histogram, stdout, 5, 1000.0, CLASSIC);
}

static void print_stats_latency(stats *stats) {
    long double percentiles[] = { 50.0, 75.0, 90.0, 99.0, 99.9, 99.99, 99.999, 100.0 };
    printf("  Latency Distribution\n");
    for (size_t i = 0; i < sizeof(percentiles) / sizeof(long double); i++) {
        long double p = percentiles[i];
        uint64_t n = stats_percentile(stats, p);
        printf("%7.3Lf%%", p);
        print_units(n, format_time_us, 10);
        printf("\n");
    }
}

static int scan_rate(char *s, uint64_t *rate) {
    char *slash = strchr(s, '/');
    if (!slash) {
        return scan_metric(s, rate) || *rate == 0 ? -1 : 0;
    }

    uint64_t n;
    *slash = '\0';
    int rc = scan_metric(s, &n);
    *slash = '/';
    if (rc) return -1;

    char *unit = slash + 1, *end;
    double per = isdigit((unsigned char) *unit) ? strtod(unit, &end) : (end = unit, 1.0);
    double scale;
    if      (!strcmp(end, "ms")) scale = 0.001;
    else if (!strcmp(end, "s"))  scale = 1;
    else if (!strcmp(end, "m"))  scale = 60;
    else if (!strcmp(end, "h"))  scale = 3600;
    else return -1;
    if (per <= 0) return -1;

    double r = n / (per * scale);
    if (!(r >= 1 && r <= 1e12)) return -1;   // also rejects NaN; keeps the cast defined
    *rate = (uint64_t) (r + 0.5);
    return 0;
}

static int read_file(const char *path, char **data, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    size_t cap = 4096, n = 0, r;
    char *buf = zmalloc(cap);
    while ((r = fread(buf + n, 1, cap - n, f)) > 0) {
        n += r;
        if (n == cap) buf = zrealloc(buf, cap *= 2);
    }
    int err = ferror(f);
    fclose(f);
    if (err) { zfree(buf); return -1; }
    *data = buf;
    *len  = n;
    return 0;
}

static void json_string(FILE *out, const char *s) {
    fputc('"', out);
    for (; *s; s++) {
        unsigned char ch = (unsigned char) *s;
        if (ch == '"' || ch == '\\') fprintf(out, "\\%c", ch);
        else if (ch < 0x20)          fprintf(out, "\\u%04x", ch);
        else                         fputc(ch, out);
    }
    fputc('"', out);
}

static void json_latency_fields(FILE *out, struct hdr_histogram *h) {
    static const double pct[]   = { 50, 75, 90, 99, 99.9, 99.99, 99.999 };
    static const char  *label[] = { "p50", "p75", "p90", "p99", "p99_9", "p99_99", "p99_999" };
    fprintf(out, "\"min\":%"PRId64",\"max\":%"PRId64",\"mean\":%.2f,\"stdev\":%.2f",
            h->total_count ? hdr_min(h) : 0, hdr_max(h),
            h->total_count ? hdr_mean(h) : 0.0, h->total_count ? hdr_stddev(h) : 0.0);
    for (size_t i = 0; i < sizeof(pct) / sizeof(pct[0]); i++) {
        fprintf(out, ",\"%s\":%"PRId64, label[i], hdr_value_at_percentile(h, pct[i]));
    }
}

static void json_latency(FILE *out, const char *name, struct hdr_histogram *h) {
    fprintf(out, "\"%s\":{", name);
    json_latency_fields(out, h);
    fputc('}', out);
}

static void json_errors(FILE *out, const errors *e) {
    uint64_t total = (uint64_t) e->connect + e->read + e->write + e->timeout + e->status + e->mismatch + e->reset;
    fprintf(out, "\"errors\":{\"total\":%"PRIu64",\"connect\":%u,\"read\":%u,\"write\":%u"
                 ",\"timeout\":%u,\"status\":%u,\"mismatch\":%u,\"reset\":%u}",
            total, e->connect, e->read, e->write, e->timeout, e->status, e->mismatch, e->reset);
}

static void json_status_codes(FILE *out, const uint64_t *status_codes) {
    fprintf(out, "\"status_codes\":{");
    for (int s = 0, first = 1; s < 600; s++) {
        if (!status_codes[s]) continue;
        fprintf(out, "%s\"%d\":%"PRIu64, first ? "" : ",", s, status_codes[s]);
        first = 0;
    }
    fputc('}', out);
}

static void print_json(FILE *out, char *url, uint64_t runtime_us, uint64_t complete,
                       uint64_t bytes, errors *e, struct hdr_histogram *latency,
                       struct hdr_histogram *u_latency, uint64_t *status_codes,
                       const rate_report *rr, const conn_report *cr) {
    double runtime_s = runtime_us / 1000000.0;

    fprintf(out, "{\"tool\":\"wperfk\",\"version\":");
    json_string(out, VERSION);
    fprintf(out, ",\"url\":");
    json_string(out, url);
    fprintf(out, ",\"mode\":\"%s\",\"rate\":%"PRIu64
                 ",\"threads\":%"PRIu64",\"connections\":%"PRIu64",\"duration_s\":%"PRIu64,
            cfg.rate ? "rate" : "closed", cfg.rate, cfg.threads, cfg.connections,
            cfg.duration_set || !cfg.requests ? cfg.duration : 0);
    fprintf(out, ",\"pipeline\":%"PRIu64",\"warmup_s\":%"PRIu64",\"requests_limit\":%"PRIu64
                 ",\"bailout\":%"PRIu64",\"stopped_by\":\"%s\"",
            cfg.pipeline, cfg.warmup, cfg.requests, cfg.bailout, stop_names[stopped_by]);
    fprintf(out, ",\"protocol\":\"%s\"", cfg.http3 ? "h3" : cfg.h2c ? "h2c" : cfg.mux ? "h2" : "http/1.1");
    fprintf(out, ",\"runtime_us\":%"PRIu64",\"requests\":%"PRIu64",\"bytes\":%"PRIu64
                 ",\"requests_per_sec\":%.2f,\"bytes_per_sec\":%.2f",
            runtime_us, complete, bytes,
            runtime_s > 0 ? complete / runtime_s : 0.0, runtime_s > 0 ? bytes / runtime_s : 0.0);
    if (cfg.rate) {
        fprintf(out, ",\"rate_achieved_pct\":%.2f,\"schedule_lag_max_us\":%"PRIu64
                     ",\"rate_limited_by\":", rr->achieved_pct, rr->lag_max_us);
        json_string(out, rr->limited_by);
    } else {
        fprintf(out, ",\"rate_achieved_pct\":null,\"schedule_lag_max_us\":null,\"rate_limited_by\":null");
    }
    fputc(',', out);
    json_errors(out, e);
    fputc(',', out);
    json_status_codes(out, status_codes);
    fprintf(out, ",\"latency_unit\":\"us\",");
    json_latency(out, "latency", latency);
    fputc(',', out);
    json_latency(out, "latency_uncorrected", u_latency);
    fprintf(out, ",\"reconnects\":%"PRIu64",\"connections_opened\":%"PRId64",\"tls_handshakes\":%"PRId64",",
            cr->reconnects, cr->connect->total_count, cr->tls->total_count);
    json_latency(out, "connect", cr->connect);
    fputc(',', out);
    json_latency(out, "tls", cr->tls);
    print_stages(out, true, runtime_us);
    print_targets(out, true);
    thresholds_json(out);
    fprintf(out, "}\n");
}

// Per-stage results: requests completed during the stage, achieved share of the
// requests it scheduled (rate stages), and corrected latency of those responses.
static void print_stages(FILE *out, bool json, uint64_t runtime_us) {
    const stage_plan *p = &cfg.stages;
    if (json) {
        if (!p->count) { fprintf(out, ",\"stages\":null"); return; }
        fprintf(out, ",\"stages\":[");
    } else if (p->count) {
        fprintf(out, "Stages:\n   #  Duration  %-22s  Requests  Achieved       p50       p99\n",
                p->conns ? "Connections" : "Rate (req/s)");
    }
    for (int i = 0; i < p->count; i++) {
        const stage *s = &p->s[i];
        uint64_t end = MIN(s->start_us + s->dur_us, runtime_us);
        double due = end > s->start_us ? stages_scheduled(p, end) - stages_scheduled(p, s->start_us) : 0;
        bool rated = !p->conns && due >= 1;
        double pct = rated ? 100.0 * stage_req_total[i] / due : 0;
        struct hdr_histogram *h = stage_total[i];
        if (json) {
            fprintf(out, "%s{\"duration_s\":%.3f,\"from\":%.2f,\"to\":%.2f,\"unit\":\"%s\","
                         "\"requests\":%"PRIu64",\"achieved_pct\":", i ? "," : "", s->dur_us / 1e6,
                    s->from, s->to, p->conns ? "connections" : "req/s", stage_req_total[i]);
            if (rated) fprintf(out, "%.2f,", pct); else fprintf(out, "null,");
            json_latency(out, "latency", h);
            fputc('}', out);
        } else {
            char range[48], achieved[16];
            snprintf(range, sizeof(range), "%.0f -> %.0f", s->from, s->to);
            snprintf(achieved, sizeof(achieved), rated ? "%.1f%%" : "-", pct);
            fprintf(out, "  %2d  %8s  %-22s  %8"PRIu64"  %8s  %8s  %8s\n", i + 1,
                    format_time_s(s->dur_us / 1000000), range, stage_req_total[i], achieved,
                    h && h->total_count ? format_time_us(hdr_value_at_percentile(h, 50)) : "-",
                    h && h->total_count ? format_time_us(hdr_value_at_percentile(h, 99)) : "-");
        }
    }
    if (json) fputc(']', out);
}

// --targets: copy the targets from thread 0's Lua state and check that each is one request.
// Targets grouped by origin, in order of first appearance. Returns the number of origins.
static uint32_t group_origins(target *t, uint64_t n, target_origin **out) {
    target_origin *o = zcalloc((n ? n : 1) * sizeof(target_origin));
    uint32_t count = 0;
    for (uint64_t k = 0; k < n; k++) {
        uint32_t j = 0;
        while (j < count && strcmp(o[j].name, t[k].origin_name)) j++;
        if (j == count) {
            o[j] = (target_origin) { .name = t[k].origin_name, .host = t[k].host, .port = t[k].port,
                                     .tls = t[k].tls, .primary = t[k].primary,
                                     .list = zmalloc(n * sizeof(uint64_t)) };
            count++;
        }
        t[k].origin = j;
        o[j].list[o[j].count++] = k;
    }
    *out = o;
    return count;
}

// Connections per origin, proportional to its number of targets (largest
// remainder), at least one each. -1: fewer connections than origins.
static int split_connections(const uint64_t *weight, uint32_t n, uint64_t total, uint64_t *out) {
    if (total < n) return -1;
    uint64_t sum = 0, given = 0;
    for (uint32_t o = 0; o < n; o++) sum += weight[o];
    for (uint32_t o = 0; o < n; o++) {
        out[o] = (uint64_t) ((double) total * weight[o] / sum);
        given += out[o];
    }
    while (given < total) {   // the rest to the largest remainders
        uint32_t best = 0;
        double best_r = -1;
        for (uint32_t o = 0; o < n; o++) {
            double r = (double) total * weight[o] / sum - out[o];
            if (r > best_r) { best = o; best_r = r; }
        }
        out[best]++;
        given++;
    }
    for (uint32_t o = 0; o < n; o++) {   // none without a connection: take from the largest
        if (out[o]) continue;
        uint32_t big = 0;
        for (uint32_t j = 1; j < n; j++) if (out[j] > out[big]) big = j;
        out[big]--;
        out[o] = 1;
    }
    return 0;
}

// Connection run_index -> origin, interleaved (smooth weighted round-robin): each
// thread, and each prefix of a --stages connection ramp, gets a proportional mix.
static void interleave_origins(const uint64_t *conns, uint32_t n, uint64_t total, uint32_t *out) {
    int64_t *cur = zcalloc(n * sizeof(int64_t));
    for (uint64_t r = 0; r < total; r++) {
        uint32_t best = 0;
        for (uint32_t o = 0; o < n; o++) {
            cur[o] += (int64_t) conns[o];
            if (cur[o] > cur[best]) best = o;
        }
        cur[best] -= (int64_t) total;
        out[r] = best;
    }
    zfree(cur);
}

// First address of host:service that accepts a connection (as wrk.resolve picks).
static struct addrinfo *resolve_origin(const char *host, const char *service) {
    struct addrinfo hints = { .ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM }, *res, *a, *found = NULL;
    int rc = getaddrinfo(host, service, &hints, &res);
    if (rc) {
        fprintf(stderr, "unable to resolve %s:%s %s\n", host, service, gai_strerror(rc));
        return NULL;
    }
    for (a = res; a && !found; a = a->ai_next) {
        // HTTP/3: probe with UDP, as wrk.connect() does (connect() then only checks the route)
        int fd = cfg.http3 ? wpk_socket(a->ai_family, SOCK_DGRAM, IPPROTO_UDP)
                           : wpk_socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (fd == -1) continue;
        if (wpk_connect(fd, a->ai_addr, a->ai_addrlen) == 0) {
            found = zcalloc(sizeof(*found));
            *found = *a;
            found->ai_next = NULL;
            found->ai_canonname = NULL;
            found->ai_addr = zmalloc(a->ai_addrlen);
            memcpy(found->ai_addr, a->ai_addr, a->ai_addrlen);
        }
        wpk_close(fd);
    }
    freeaddrinfo(res);
    if (!found) fprintf(stderr, "unable to connect to %s:%s\n", host, service);
    return found;
}

// Origins: connections, addresses (with --resolve), TLS.
static void origins_init(thread *t, char *connect_host) {
    origin_count = group_origins(targets, target_count, &origins);
    uint64_t total = cfg.threads * (cfg.connections / cfg.threads);
    uint64_t *weight = zcalloc(origin_count * sizeof(uint64_t)), *conns = zcalloc(origin_count * sizeof(uint64_t));
    for (uint32_t o = 0; o < origin_count; o++) weight[o] = origins[o].count;
    if (cfg.unix_socket && origin_count > 1) {
        fprintf(stderr, "--unix-socket: the targets are on %u origins, it serves one\n", origin_count);
        exit(1);
    }
    if (split_connections(weight, origin_count, total, conns)) {
        fprintf(stderr, "the targets are on %u origins: use at least -c %u (one connection per origin)\n",
                origin_count, origin_count);
        exit(1);
    }
    conn_origin = zmalloc(total * sizeof(uint32_t));
    interleave_origins(conns, origin_count, total, conn_origin);

    for (uint32_t i = 0; i < origin_count; i++) {
        target_origin *o = &origins[i];
        o->connections = conns[i];
        if (o->tls && !cfg.ctx && !(cfg.ctx = ssl_init(&cfg.tls))) {
            fprintf(stderr, "unable to initialize SSL\n");
            ERR_print_errors_fp(stderr);
            exit(1);
        }
        char *chost = o->host, *cservice = o->port;
        if (!o->primary && !cfg.unix_socket) {   // the URL's origin is resolved already (thread->addr)
            for (int r = 0; r < cfg.resolve_count; r++) {
                char *h = NULL, *sv = NULL;
                if (resolve_match(cfg.resolve[r], o->host, o->port, o->tls ? "https" : "http", &h, &sv) > 0) {
                    if (chost == o->host) { chost = h; cservice = sv; }
                    cfg.resolve_used[r] = true;
                }
            }
            if (!(o->addr = resolve_origin(chost, cservice))) exit(1);
        }
        struct addrinfo *a = o->addr ? o->addr : t->addr;
        if (cfg.source_count && !have_source_for(a->ai_family)) {
            fprintf(stderr, "--source-ip: no %s address for %s\n",
                    a->ai_family == AF_INET6 ? "IPv6" : "IPv4", o->addr ? chost : connect_host);
            exit(1);
        }
    }
    for (int r = 0; r < cfg.resolve_count; r++) {
        if (!cfg.resolve_used[r]) fprintf(stderr, "warning: --resolve %s ignored, no target is on that host and port\n", cfg.resolve[r]);
    }
    zfree(weight);
    zfree(conns);
}

static void targets_init(thread *t, uint64_t pipeline, char *connect_host) {
    target_count = script_targets_fetch(t->L, &targets);
    for (uint64_t k = 0; k < target_count; k++) {
        char what[48];
        snprintf(what, sizeof(what), "target %"PRIu64" (%s)", k + 1, targets[k].method);
        size_t n = script_verify_buffer(targets[k].request, targets[k].length, what);
        if (n != 1) {
            fprintf(stderr, "%s: %zu requests, expected 1\n", what, n);
            exit(1);
        }
    }
    cfg.pipeline = cfg.batch = MAX(pipeline, 1);   // -p N: N consecutive targets per batch
    script_targets(NULL);   // the other threads need not parse the file again
    origins_init(t, connect_host);

    // Per-target latency only where it is reported, within a memory budget.
    if (cfg.json || cfg.latency) {
        struct hdr_histogram *h;
        hdr_init(1, MAX_LATENCY, TARGET_SIGFIGS, &h);
        uint64_t per = hdr_get_memory_size(h) * cfg.threads;
        free(h);
        target_hists = MIN(target_count, (uint64_t) TARGET_HIST_BUDGET / per);
        if (target_hists < target_count) {
            fprintf(stderr, "warning: per-target latency kept for the first %"PRIu64" of %"PRIu64
                    " targets (%"PRIu64" MB cap; fewer threads allow more)\n",
                    target_hists, target_count, (uint64_t) (TARGET_HIST_BUDGET >> 20));
        }
    }
}

// Add every thread's per-target stats into thread 0's.
static void targets_merge(thread *threads) {
    for (uint64_t i = 1; i < cfg.threads; i++) {
        for (uint64_t k = 0; k < target_count; k++) {
            target_stats *to = &threads[0].tstats[k], *from = &threads[i].tstats[k];
            to->requests += from->requests;
            to->errors.read     += from->errors.read;
            to->errors.write    += from->errors.write;
            to->errors.timeout  += from->errors.timeout;
            to->errors.status   += from->errors.status;
            to->errors.mismatch += from->errors.mismatch;
            if (to->latency) hdr_add(to->latency, from->latency);
        }
    }
}

// Per-target results (after targets_merge): JSON array, or a table for --latency.
static void print_targets(FILE *out, bool json) {
    target_stats *all = target_count && all_threads ? all_threads[0].tstats : NULL;
    if (json && !all) { fprintf(out, ",\"targets\":null,\"origins\":null"); return; }
    if (!all) return;
    if (json) {
        fprintf(out, ",\"targets\":[");
    } else {
        fprintf(out, "Targets (latency %s):\n     #  %-7s %-44s  Requests    Errors       p50       p99       max\n",
                cfg.rate ? "corrected" : "per response", "Method", "URL");
    }
    for (uint64_t k = 0; k < target_count; k++) {
        target_stats *ts = &all[k];
        errors *e = &ts->errors;
        uint64_t total = (uint64_t) e->read + e->write + e->timeout + e->status + e->mismatch;
        struct hdr_histogram *h = ts->latency;
        if (json) {
            fprintf(out, "%s{\"method\":", k ? "," : "");
            json_string(out, targets[k].method);
            fprintf(out, ",\"url\":");
            json_string(out, targets[k].url);
            fprintf(out, ",\"requests\":%"PRIu64",\"errors\":{\"total\":%"PRIu64",\"read\":%u,\"write\":%u"
                         ",\"timeout\":%u,\"status\":%u,\"mismatch\":%u},",
                    ts->requests, total, e->read, e->write, e->timeout, e->status, e->mismatch);
            if (h) json_latency(out, "latency", h); else fprintf(out, "\"latency\":null");
            fputc('}', out);
        } else if (k < TARGET_TEXT_ROWS) {
            const char *url = targets[k].url;
            size_t len = strlen(url);
            bool cut = len > 44;
            bool have = h && h->total_count;
            fprintf(out, "  %4"PRIu64"  %-7.7s %-*.*s%s  %8"PRIu64"  %8"PRIu64"  %8s  %8s  %8s\n", k + 1,
                    targets[k].method, cut ? 41 : 44, cut ? 41 : 44, url, cut ? "..." : "",
                    ts->requests, total,
                    have ? format_time_us(hdr_value_at_percentile(h, 50)) : "-",
                    have ? format_time_us(hdr_value_at_percentile(h, 99)) : "-",
                    have ? format_time_us(hdr_max(h)) : "-");
        }
    }
    if (json) {
        fprintf(out, "],\"origins\":[");
        for (uint32_t o = 0; o < origin_count; o++) {
            fprintf(out, "%s{\"origin\":", o ? "," : "");
            json_string(out, origins[o].name);
            fprintf(out, ",\"targets\":%"PRIu64",\"connections\":%"PRIu64"}", origins[o].count, origins[o].connections);
        }
        fputc(']', out);
    } else if (target_count > TARGET_TEXT_ROWS) {
        fprintf(out, "  ... %"PRIu64" more targets in --json\n", target_count - TARGET_TEXT_ROWS);
    }
}

static void print_conn_line(const char *name, const char *noun, struct hdr_histogram *h) {
    printf("  %-8s %"PRId64" %s, mean %s, p50 %s, p99 %s, max %s\n", name, h->total_count, noun,
           format_time_us(hdr_mean(h)), format_time_us(hdr_value_at_percentile(h, 50)),
           format_time_us(hdr_value_at_percentile(h, 99)), format_time_us(hdr_max(h)));
}

// Reconnects always (they explain extra connects); timing with --latency or --no-keepalive.
static void print_conn_report(const conn_report *cr, bool timing) {
    if (cr->reconnects) {
        printf("  Reconnects: %"PRIu64" (server closed the connection, or --no-keepalive)\n", cr->reconnects);
    }
    if (!timing) return;
    if (cr->connect->total_count) print_conn_line("Connect:", "opened", cr->connect);
    if (cr->tls->total_count)     print_conn_line("TLS:", "handshakes", cr->tls);
}

// -R: share of the scheduled requests that completed, worst schedule lag, and
// a best guess at the cause when the rate fell short. pipeline 0: cause unknown.
static rate_report make_rate_report(uint64_t rate, uint64_t complete, double scheduled,
                                    uint64_t lag_max, struct hdr_histogram *u_latency,
                                    uint64_t connections, uint64_t pipeline) {
    rate_report rr = { .lag_max_us = lag_max, .limited_by = "none" };
    rr.achieved_pct = scheduled > 0 ? 100.0 * complete / scheduled : 0;
    if (!rate || rr.achieved_pct >= RATE_OK_PCT) return rr;

    rr.limited_by = "unknown";
    double mean = u_latency->total_count ? hdr_mean(u_latency) : 0;
    // One request (or pipeline batch) in flight per connection: at the measured
    // response time the connections cannot carry more than this.
    if (pipeline && mean > 0 && connections * (double) pipeline * 1e6 / mean < rate) {
        rr.limited_by = "connections";
    }
    return rr;
}

// pipeline 0: incomplete run (bailout, signal), report without a warning.
static void print_rate_report(const rate_report *rr, uint64_t rate, struct hdr_histogram *u_latency,
                              uint64_t connections, uint64_t pipeline) {
    printf("Rate: %s %"PRIu64" req/s, achieved %.1f%%, max schedule lag %s\n",
           cfg.stages.count ? "stages up to" : "target", rate, rr->achieved_pct, format_time_us(rr->lag_max_us));
    if (!pipeline || !strcmp(rr->limited_by, "none")) return;

    if (!strcmp(rr->limited_by, "connections")) {
        double mean = hdr_mean(u_latency);
        double cap  = connections * (double) pipeline * 1e6 / mean;
        uint64_t need = (uint64_t) ceil(rate * mean / 1e6 / pipeline * 1.2);
        printf("  warning: target rate not reached. At the measured response time (mean %s),\n"
               "  %"PRIu64" connections can carry at most ~%.0f req/s. Use -c %"PRIu64" or more,\n"
               "  unless the server is already saturated.\n",
               format_time_us(mean), connections, cap, MAX(need, connections + 1));
    } else {
        printf("  warning: target rate not reached. The server, or this client's CPU, could not\n"
               "  keep up. Latency includes the time requests waited behind the schedule.\n");
    }
}

// ---------------------------------------------------------------------------
// P5 helpers: expectations, targets, --resolve, progress, histogram files.

static bool contains(const char *hay, size_t len, const char *needle) {
    size_t n = strlen(needle);
    if (n == 0) return true;
    if (!hay || len < n) return false;
    for (size_t i = 0; i + n <= len; i++) {
        if (hay[i] == needle[0] && !memcmp(hay + i, needle, n)) return true;
    }
    return false;
}

// "200,204", "2xx", "2xx,304"
static int parse_expect_status(char *spec, bool *allowed) {
    char *copy = strdup(spec), *save = NULL;
    int rc = 0;
    for (char *tok = strtok_r(copy, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
        if (strlen(tok) == 3 && isdigit((unsigned char) tok[0]) &&
            tolower((unsigned char) tok[1]) == 'x' && tolower((unsigned char) tok[2]) == 'x') {
            int base = (tok[0] - '0') * 100;
            if (base < 100 || base > 500) { rc = -1; break; }
            for (int s = base; s < base + 100; s++) allowed[s] = true;
        } else {
            char *end;
            long s = strtol(tok, &end, 10);
            if (*end || s < 100 || s > 599) { rc = -1; break; }
            allowed[s] = true;
        }
    }
    free(copy);
    return rc;
}

// HAR: the first "url" string is log.entries[0].request.url.
static char *har_first_url(FILE *f) {
    size_t len = 0, cap = 1 << 16, n;
    char *buf = zmalloc(cap), *found = NULL;
    while ((n = fread(buf + len, 1, cap - len - 1, f)) > 0) {
        len += n;
        if (len + 1 == cap) buf = zrealloc(buf, cap *= 2);
    }
    buf[len] = '\0';
    for (char *p = strstr(buf, "\"url\""); p && !found; p = strstr(p + 5, "\"url\"")) {
        char *q = p + 5;
        while (isspace((unsigned char) *q)) q++;
        if (*q++ != ':') continue;
        while (isspace((unsigned char) *q)) q++;
        if (*q++ != '"') continue;
        char *out = found = zmalloc(strlen(q) + 2);
        for (; *q && *q != '"'; q++) {
            if (*q == '\\' && q[1]) q++;   // "\/" -> "/" (other escapes don't occur in URLs)
            *out++ = *q;
        }
        *out = '\0';
        // Only the origin matters (targets carry their own paths): keep scheme://authority/
        char *auth = strstr(found, "://");
        if (auth) {
            char *end = auth + 3 + strcspn(auth + 3, "/?#");
            end[0] = '/';
            end[1] = '\0';
        }
    }
    zfree(buf);
    return found;
}

// URL of the first target, used when no URL argument is given.
static char *targets_first_url(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "unable to read targets %s: %s\n", path, strerror(errno));
        return NULL;
    }
    int first = fgetc(f);
    while (first != EOF && isspace(first)) first = fgetc(f);
    if (first == '{') {
        char *url = har_first_url(f);
        fclose(f);
        if (!url) fprintf(stderr, "%s: no request URL found in HAR file\n", path);
        return url;
    }
    rewind(f);
    char line[8192], method[32], url[8192 - 32];
    char *found = NULL;
    while (fgets(line, sizeof(line), f)) {
        char *p = line;
        while (isspace((unsigned char) *p)) p++;
        if (!*p || *p == '#') continue;
        if (sscanf(p, "%31s %8159s", method, url) == 2) found = strdup(url);
        break;
    }
    fclose(f);
    if (!found) fprintf(stderr, "%s: no target found (expected 'METHOD URL')\n", path);
    return found;
}

// curl-style HOST:PORT:ADDR, for host and service? -1: malformed, 0: another host or port,
// 1: *chost and *cservice set to ADDR and PORT.
static int resolve_match(char *spec, char *host, char *service, char *schema,
                         char **chost, char **cservice) {
    char *s = strdup(spec);
    char *port = strchr(s, ':');
    char *addr = port ? strchr(port + 1, ':') : NULL;
    if (!port || !addr || !addr[1]) {
        fprintf(stderr, "invalid --resolve %s (expected HOST:PORT:ADDRESS)\n", spec);
        free(s);
        return -1;
    }
    *port++ = '\0';
    *addr++ = '\0';
    size_t alen = strlen(addr);
    if (addr[0] == '[' && addr[alen - 1] == ']') {
        addr[alen - 1] = '\0';
        addr++;
    }
    const char *want = isdigit((unsigned char) service[0]) ? service
                     : (!strncmp(schema, "https", 5) ? "443" : "80");
    if (strcasecmp(s, host) || strcmp(port, want)) {
        free(s);
        return 0;
    }
    *chost    = addr;
    *cservice = port;
    return 1;
}

static void sleep_ms(int ms) {
#ifdef _WIN32
    Sleep(ms);
#else
    struct timespec ts = { ms / 1000, (ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
#endif
}

// Live progress on stderr. Counters are read without locks: approximate by design.
static void progress_loop(thread *threads) {
    uint64_t interval = cfg.progress * 1000000;
    uint64_t last_t = time_us(), next = last_t + interval, last_req = 0;

    while (__sync_add_and_fetch(&threads_running, 0) > 0) {
        sleep_ms(50);
        if (ivs.out) interval_drain(false, 0);   // this loop also runs for --interval-out alone
        if (!cfg.progress) continue;
        uint64_t now = time_us();
        if (now < next) continue;
        next += interval;

        uint64_t req = 0, err = 0;
        for (uint64_t i = 0; i < cfg.threads; i++) {
            errors *e = &threads[i].errors;
            req += threads[i].complete;
            err += (uint64_t) e->connect + e->read + e->write + e->timeout + e->status + e->mismatch + e->reset;
        }
        if (req < last_req) last_req = 0; // counters reset when warmup ended

        bool warming = now < warmup_end;
        double elapsed = warming ? cfg.warmup - (warmup_end - now) / 1e6 : (now - warmup_end) / 1e6;
        fprintf(stderr, "  [%s %7.1fs] %"PRIu64" requests, %.0f req/s, %"PRIu64" errors\n",
                warming ? "warmup" : "run", elapsed, req,
                (req - last_req) / ((now - last_t) / 1e6), err);
        last_req = req;
        last_t   = now;
    }
}

// Histogram file: exact bucket counts plus run totals, mergeable across machines.
static void write_hist_counts(FILE *f, const char *name, struct hdr_histogram *h) {
    fprintf(f, "hist %s %"PRId64" %"PRId64" %"PRId64" %d\n", name,
            h->lowest_trackable_value, h->highest_trackable_value,
            h->significant_figures, h->counts_len);
    for (int i = 0; i < h->counts_len; i++) {
        if (h->counts[i]) fprintf(f, "%d %"PRId64"\n", i, h->counts[i]);
    }
    fprintf(f, "end\n");
}

static int write_hist(const char *path, const char *url, hist_meta *m, uint64_t *codes,
                      struct hdr_histogram *latency, struct hdr_histogram *u_latency,
                      struct hdr_histogram *connect, struct hdr_histogram *tls) {
    FILE *f = fopen(path, "w");
    if (!f) return -1;
    errors *e = &m->errors;
    fprintf(f, "wperfk-hist 1\nurl %s\nrate %"PRIu64"\nthreads %"PRIu64"\nconnections %"PRIu64"\n"
               "runtime_us %"PRIu64"\nrequests %"PRIu64"\nbytes %"PRIu64"\n"
               "errors %u %u %u %u %u %u %u\nschedule_lag_max_us %"PRIu64"\nreconnects %"PRIu64"\n"
               "scheduled %.0f\n",
            url, m->rate, m->threads, m->connections, m->runtime_us, m->requests, m->bytes,
            e->connect, e->read, e->write, e->timeout, e->status, e->mismatch, e->reset, m->lag_max_us,
            m->reconnects, m->scheduled);
    for (int s = 0; s < 600; s++) {
        if (codes[s]) fprintf(f, "status %d %"PRIu64"\n", s, codes[s]);
    }
    write_hist_counts(f, "latency", latency);
    write_hist_counts(f, "u_latency", u_latency);
    write_hist_counts(f, "connect", connect);
    write_hist_counts(f, "tls", tls);
    return fclose(f);
}

static int read_hist_counts(FILE *f, const char *path, char *line, struct hdr_histogram *h) {
    char name[32];
    int64_t lo, hi, sig;
    int len;
    if (sscanf(line, "hist %31s %"SCNd64" %"SCNd64" %"SCNd64" %d", name, &lo, &hi, &sig, &len) != 5 ||
        lo != h->lowest_trackable_value || hi != h->highest_trackable_value ||
        sig != h->significant_figures || len != h->counts_len) {
        fprintf(stderr, "%s: incompatible histogram (%s)\n", path, name);
        return -1;
    }
    char buf[128];
    while (fgets(buf, sizeof(buf), f) && strncmp(buf, "end", 3)) {
        int idx;
        int64_t count;
        // Near 2^50 HdrHistogram's (double) percentile iteration stops advancing
        // and printing never ends. Cap at 2^48 (~2.8e14: a year at 10M req/s).
        if (sscanf(buf, "%d %"SCNd64, &idx, &count) != 2 || idx < 0 || idx >= len || count < 0 ||
            count > HIST_MAX_TOTAL - h->total_count) {
            fprintf(stderr, "%s: bad histogram line: %s", path, buf);
            return -1;
        }
        h->counts[idx]  += count;
        h->total_count  += count;
    }
    return 0;
}

// wperfk merge [--json] <files...>
static int merge_main(int argc, char **argv) {
    bool json = false, intervals = false;
    int first = 1;
    while (first < argc && !strncmp(argv[first], "--", 2)) {
        char *a = argv[first];
        if (!strcmp(a, "--json")) {
            json = true;
            first++;
        } else if (!strncmp(a, "--threshold=", 12)) {
            if (threshold_add(a + 12)) return 1;
            first++;
        } else if (!strcmp(a, "--threshold") && first + 1 < argc) {
            if (threshold_add(argv[first + 1])) return 1;
            first += 2;
        } else if (!strcmp(a, "--intervals")) {
            intervals = true;
            first++;
        } else {
            break;
        }
    }
    if (first >= argc || !strncmp(argv[first], "--", 2) || (intervals && (json || threshold_count()))) {
        fprintf(stderr, "Usage: wperfk merge [--json] [--threshold E]... <hist files from --hist-out...>\n"
                        "       wperfk merge --intervals <files from --interval-out...>\n");
        return 1;
    }
    if (intervals) return merge_intervals(argc - first, argv + first);

    static struct hdr_histogram *latency, *u_latency, *connect, *tls;   // reused: merge may run more than once (tests)
    if (!latency) {
        hdr_init(1, MAX_LATENCY, 3, &latency);
        hdr_init(1, MAX_LATENCY, 3, &u_latency);
        hdr_init(1, MAX_LATENCY, 3, &connect);
        hdr_init(1, MAX_LATENCY, 3, &tls);
    }
    hdr_reset(latency);
    hdr_reset(u_latency);
    hdr_reset(connect);
    hdr_reset(tls);
    hist_meta total = { 0 };
    uint64_t codes[600] = { 0 };
    char url[4096] = "", line[4096];

    for (int i = first; i < argc; i++) {
        FILE *f = fopen(argv[i], "r");
        if (!f) {
            fprintf(stderr, "unable to read %s: %s\n", argv[i], strerror(errno));
            return 1;
        }
        if (!fgets(line, sizeof(line), f) || strncmp(line, "wperfk-hist 1", 13)) {
            fprintf(stderr, "%s: not a wperfk --hist-out file\n", argv[i]);
            fclose(f);
            return 1;
        }
        hist_meta m = { 0 };
        errors *e = &m.errors;
        char u[4096];
        int code, rc = 0;
        uint64_t count;
        while (!rc && fgets(line, sizeof(line), f)) {
            if      (sscanf(line, "url %4095s", u) == 1) {
                if (!url[0]) strcpy(url, u);
                else if (strcmp(url, u)) strcpy(url, "(multiple)");
            }
            else if (sscanf(line, "rate %"SCNu64, &m.rate) == 1) ;
            else if (sscanf(line, "threads %"SCNu64, &m.threads) == 1) ;
            else if (sscanf(line, "connections %"SCNu64, &m.connections) == 1) ;
            else if (sscanf(line, "runtime_us %"SCNu64, &m.runtime_us) == 1) ;
            else if (sscanf(line, "requests %"SCNu64, &m.requests) == 1) ;
            else if (sscanf(line, "bytes %"SCNu64, &m.bytes) == 1) ;
            else if (sscanf(line, "schedule_lag_max_us %"SCNu64, &m.lag_max_us) == 1) ;
            else if (sscanf(line, "reconnects %"SCNu64, &m.reconnects) == 1) ;
            else if (sscanf(line, "scheduled %lf", &m.scheduled) == 1) ;
            else if (sscanf(line, "errors %u %u %u %u %u %u %u", &e->connect, &e->read, &e->write,
                            &e->timeout, &e->status, &e->mismatch, &e->reset) >= 6) ;   // no reset before P22
            else if (sscanf(line, "status %d %"SCNu64, &code, &count) == 2 && code > 0 && code < 600)
                codes[code] += count;
            else if (!strncmp(line, "hist latency ", 13))
                rc = read_hist_counts(f, argv[i], line, latency);
            else if (!strncmp(line, "hist u_latency ", 15))
                rc = read_hist_counts(f, argv[i], line, u_latency);
            else if (!strncmp(line, "hist connect ", 13))
                rc = read_hist_counts(f, argv[i], line, connect);
            else if (!strncmp(line, "hist tls ", 9))
                rc = read_hist_counts(f, argv[i], line, tls);
        }
        fclose(f);
        if (rc) return 1;

        total.rate        += m.rate;
        total.threads     += m.threads;
        total.connections += m.connections;
        total.requests    += m.requests;
        total.bytes       += m.bytes;
        total.runtime_us   = MAX(total.runtime_us, m.runtime_us); // runs are concurrent
        total.lag_max_us   = MAX(total.lag_max_us, m.lag_max_us);
        total.reconnects  += m.reconnects;
        total.scheduled   += m.scheduled;
        total.errors.connect  += e->connect;
        total.errors.read     += e->read;
        total.errors.write    += e->write;
        total.errors.timeout  += e->timeout;
        total.errors.status   += e->status;
        total.errors.mismatch += e->mismatch;
        total.errors.reset    += e->reset;
    }

    // Every node's rate counts only when every node ran with -R.
    double runtime_s = total.runtime_us / 1e6;
    double scheduled = total.scheduled > 0 ? total.scheduled : total.rate * (total.runtime_us / 1e6);
    rate_report rr = make_rate_report(total.rate, total.requests, scheduled, total.lag_max_us,
                                      u_latency, total.connections, 0);
    if (threshold_needs_rate() && !total.rate) {
        fprintf(stderr, "--threshold on achieved or lag needs results recorded with -R\n");
        return 1;
    }
    run_result result = {
        .latency = latency, .requests = total.requests,
        .rps = runtime_s > 0 ? total.requests / runtime_s : 0.0,
        .errors = total.errors, .rate_mode = total.rate > 0,
        .achieved_pct = rr.achieved_pct, .lag_max_us = rr.lag_max_us,
    };
    bool thresholds_ok = thresholds_check(&result);
    conn_report cr = { .reconnects = total.reconnects, .connect = connect, .tls = tls };

    FILE *out = stdout;
    if (json) {
        cfg.rate = total.rate;
        cfg.threads = total.threads;
        cfg.connections = total.connections;
        cfg.duration = total.runtime_us / 1000000;
        cfg.duration_set = true;
        stopped_by = STOP_MERGED;
        print_json(out, url, total.runtime_us, total.requests, total.bytes, &total.errors,
                   latency, u_latency, codes, &rr, &cr);
        return thresholds_ok ? 0 : 4;
    }

    printf("Merged %d results for %s\n", argc - first, url);
    printf("  %"PRIu64" threads and %"PRIu64" connections in total\n", total.threads, total.connections);
    print_hdr_latency(latency, "Recorded Latency");
    printf("----------------------------------------------------------\n");
    printf("  %"PRIu64" requests in %s, %sB read\n", total.requests,
           format_time_us(total.runtime_us), format_binary(total.bytes));
    errors *e = &total.errors;
    if (e->connect || e->read || e->write || e->timeout || e->reset) {
        printf("  Socket errors: connect %u, read %u, write %u, timeout %u",
               e->connect, e->read, e->write, e->timeout);
        if (e->reset) printf(", reset %u", e->reset);
        printf("\n");
    }
    print_conn_report(&cr, true);
    if (e->status)   printf("  Non-2xx or 3xx responses: %u\n", e->status);
    if (e->mismatch) printf("  Unexpected responses (--expect-*): %u\n", e->mismatch);
    printf("Requests/sec: %9.2f\n", runtime_s > 0 ? total.requests / runtime_s : 0.0);
    printf("Transfer/sec: %10sB\n", format_binary(runtime_s > 0 ? total.bytes / runtime_s : 0));
    if (total.rate) print_rate_report(&rr, total.rate, u_latency, total.connections, 0);
    thresholds_print(stdout);
    return thresholds_ok ? 0 : 4;
}

// ---------------------------------------------------------------------------
// P19: --interval-out. Workers own their interval histograms: at a boundary
// (checked against the response's completion time, and by a timer when idle)
// a worker swaps them out with its counter deltas and queues the part. Nothing
// is locked per response; the queue's mutex is taken once per interval.

static void interval_hand_off(thread *t, bool last) {
    iv_part *p = calloc(1, sizeof(*p));
    if (!p) { fprintf(stderr, "out of memory\n"); abort(); }
    iv_record *r = &p->r;
    p->thread   = t->index;
    p->last     = last;
    r->index    = t->iv_index;
    r->stage    = -1;
    r->has_u    = t->iv_u_latency != NULL;
    r->requests = t->complete - t->iv_complete;
    r->bytes    = t->bytes - t->iv_bytes;
    r->errors.connect  = t->errors.connect  - t->iv_errors.connect;
    r->errors.read     = t->errors.read     - t->iv_errors.read;
    r->errors.write    = t->errors.write    - t->iv_errors.write;
    r->errors.timeout  = t->errors.timeout  - t->iv_errors.timeout;
    r->errors.status   = t->errors.status   - t->iv_errors.status;
    r->errors.mismatch = t->errors.mismatch - t->iv_errors.mismatch;
    for (int s = 0; s < 600; s++) r->status[s] = t->status_codes[s] - t->iv_status[s];
    t->iv_complete = t->complete;
    t->iv_bytes    = t->bytes;
    t->iv_errors   = t->errors;
    memcpy(t->iv_status, t->status_codes, sizeof(t->iv_status));
    struct hdr_histogram **h[] = { &t->iv_latency, &t->iv_u_latency }, **to[] = { &r->latency, &r->u_latency };
    for (int i = 0; i < 2; i++) {
        if (!*h[i] || !(*h[i])->total_count) continue;
        *to[i] = *h[i];
        *h[i]  = NULL;
        if (!last) hdr_init(1, MAX_LATENCY, 3, h[i]);
    }

    pthread_mutex_lock(&ivs.mutex);
    if (ivs.tail) ivs.tail->next = p; else ivs.head = p;
    ivs.tail = p;
    pthread_mutex_unlock(&ivs.mutex);
}

static void interval_roll(thread *t, uint64_t now) {
    while (now >= t->iv_next) {
        interval_hand_off(t, false);
        t->iv_index++;
        // No boundary at or past the end: what completes after it joins the last interval.
        uint64_t next = warmup_end + (uint64_t) (t->iv_index + 1) * cfg.interval_us;
        t->iv_next = next < t->stop_at ? next : UINT64_MAX;
    }
}

static int interval_tick(aeEventLoop *loop, long long id, void *data) {
    thread *t = data;
    uint64_t now = time_us();
    if (!t->warming) interval_roll(t, now);
    if (t->iv_next != UINT64_MAX) {   // warmup ending late: look again in 1 ms
        uint64_t wait = t->warming ? 1000 : t->iv_next > now ? t->iv_next - now : 0;
        aeCreateTimeEventUs(loop, wait, interval_tick, t, NULL);
    }
    return AE_NOMORE;
}

// "hist":{...}: the bucket counts, sparse, as in `wperfk-hist 1` files.
static void json_hist(FILE *out, struct hdr_histogram *h) {
    fprintf(out, "\"hist\":{\"lowest\":%"PRId64",\"highest\":%"PRId64",\"sigfigs\":%"PRId64
                 ",\"count\":%"PRId64",\"counts\":[", h->lowest_trackable_value,
            h->highest_trackable_value, h->significant_figures, h->total_count);
    for (int i = 0, first = 1; i < h->counts_len; i++) {
        if (!h->counts[i]) continue;
        fprintf(out, "%s[%d,%"PRId64"]", first ? "" : ",", i, h->counts[i]);
        first = 0;
    }
    fprintf(out, "]}");
}

static void write_interval(FILE *out, iv_record *r) {
    static struct hdr_histogram *empty;
    if (!empty) hdr_init(1, MAX_LATENCY, 3, &empty);
    fprintf(out, "{\"interval\":%"PRId64",\"start_us\":%"PRIu64",\"end_us\":%"PRIu64",\"nodes\":%"PRIu64
                 ",\"stage\":", r->index, r->start_us, r->end_us, r->nodes);
    if (r->stage >= 0) fprintf(out, "%d", r->stage); else fprintf(out, "null");
    fprintf(out, ",\"requests\":%"PRIu64",\"bytes\":%"PRIu64",", r->requests, r->bytes);
    json_errors(out, &r->errors);
    fputc(',', out);
    json_status_codes(out, r->status);
    const char *names[] = { "latency", "latency_uncorrected" };
    struct hdr_histogram *h[] = { r->latency, r->u_latency };
    for (int i = 0; i < 1 + r->has_u; i++) {
        struct hdr_histogram *x = h[i] ? h[i] : empty;
        fprintf(out, ",\"%s\":{", names[i]);
        json_latency_fields(out, x);
        fputc(',', out);
        json_hist(out, x);
        fputc('}', out);
    }
    fprintf(out, "}\n");
}

// Main thread: merge the queued parts; write each interval every thread is past
// (final: after the threads ended, so all of them; the last one ends at runtime_us).
static void interval_drain(bool final, uint64_t runtime_us) {
    pthread_mutex_lock(&ivs.mutex);
    iv_part *p = ivs.head;
    ivs.head = ivs.tail = NULL;
    pthread_mutex_unlock(&ivs.mutex);

    while (p) {
        iv_part *next = p->next;
        // >= 0: a line is written only after every thread handed over a later part
        int64_t k = MAX(p->r.index - ivs.line, 0);
        while (k >= ivs.n) {
            ivs.acc = zrealloc(ivs.acc, (ivs.n + 1) * sizeof(iv_record *));
            ivs.acc[ivs.n] = zcalloc(sizeof(iv_record));
            iv_record_clear(ivs.acc[ivs.n++]);
        }
        iv_record_add(ivs.acc[k], &p->r);   // per-run counts stay far below the 2^48 cap
        ivs.through[p->thread] = p->last ? INT64_MAX : p->r.index;
        iv_record_free(&p->r);
        free(p);
        p = next;
    }

    int64_t ready = INT64_MAX;
    for (uint64_t i = 0; i < cfg.threads && !final; i++) ready = MIN(ready, ivs.through[i]);
    uint64_t now = time_us();
    while (ivs.n && ivs.line <= ready) {
        // A thread that stopped early (signal, -n) is done before its interval ends:
        // that last, partial line waits for the final drain, which knows the run's end.
        if (!final && warmup_end + (uint64_t) (ivs.line + 1) * cfg.interval_us > now) break;
        iv_record *r = ivs.acc[0];
        r->index    = ivs.line;
        r->nodes    = 1;
        r->start_us = (uint64_t) ivs.line * cfg.interval_us;
        r->end_us   = r->start_us + cfg.interval_us;
        if (final && r->end_us > runtime_us) r->end_us = MAX(runtime_us, r->start_us);
        r->stage    = cfg.stages.count ? stages_index_at(&cfg.stages, r->start_us) : -1;
        r->has_u    = cfg.rate > 0;
        write_interval(ivs.out, r);
        fflush(ivs.out);
        iv_record_free(r);
        zfree(r);
        memmove(ivs.acc, ivs.acc + 1, --ivs.n * sizeof(iv_record *));
        ivs.line++;
    }
}

// One line of any length (NULL at the end). A NUL inside ends it early.
static char *read_line(FILE *f, char **buf, size_t *cap) {
    size_t len = 0;
    for (;;) {
        if (*cap - len < 2) {
            *cap = *cap ? *cap * 2 : 4096;
            *buf = zrealloc(*buf, *cap);
        }
        size_t room = MIN(*cap - len, (size_t) INT_MAX);
        if (!fgets(*buf + len, (int) room, f)) return len ? *buf : NULL;
        len += strlen(*buf + len);
        if ((len && (*buf)[len - 1] == '\n') || len + 1 < *cap) return *buf;
    }
}

typedef struct {
    const char *path;
    FILE *f;
    long line;
    bool have;      // r holds this file's next interval
    iv_record r;
} iv_input;

// The next interval of in (skipping blank lines). -1: unreadable or malformed.
static int iv_next_record(iv_input *in, struct hdr_histogram *shape, char **buf, size_t *cap) {
    int64_t prev = in->have ? in->r.index : -1;
    in->have = false;
    char *s;
    while ((s = read_line(in->f, buf, cap))) {
        in->line++;
        if (!s[strspn(s, " \t\r\n")]) continue;
        const char *err = NULL;
        if (iv_parse_line(s, &in->r, shape, &err)) {
            fprintf(stderr, "%s:%ld: %s\n", in->path, in->line, err ? err : "invalid line");
            return -1;
        }
        if (in->r.index < prev) {
            fprintf(stderr, "%s:%ld: intervals out of order (%"PRId64" after %"PRId64")\n",
                    in->path, in->line, in->r.index, prev);
            return -1;
        }
        in->have = true;
        return 0;
    }
    if (ferror(in->f)) {
        fprintf(stderr, "unable to read %s: %s\n", in->path, strerror(errno));
        return -1;
    }
    return 0;
}

// wperfk merge --intervals <files...>: lines with the same index are added up, in
// index order. Each file is read in step with the others, so memory stays flat.
static int merge_intervals(int n, char **paths) {
    struct hdr_histogram *shape;
    hdr_init(1, MAX_LATENCY, 3, &shape);
    iv_input *in = zcalloc(n * sizeof(iv_input));
    iv_record acc = { 0 };
    char *buf = NULL;
    size_t cap = 0;
    int rc = 0;

    for (int i = 0; i < n && !rc; i++) {
        in[i].path = paths[i];
        if (!(in[i].f = fopen(paths[i], "r"))) {
            fprintf(stderr, "unable to read %s: %s\n", paths[i], strerror(errno));
            rc = 1;
        } else if (iv_next_record(&in[i], shape, &buf, &cap)) {
            rc = 1;
        }
    }
    while (!rc) {
        int64_t k = INT64_MAX;
        for (int i = 0; i < n; i++) if (in[i].have) k = MIN(k, in[i].r.index);
        if (k == INT64_MAX) break;
        iv_record_clear(&acc);
        for (int i = 0; i < n && !rc; i++) {
            while (!rc && in[i].have && in[i].r.index == k) {
                if (iv_record_add(&acc, &in[i].r)) {
                    fprintf(stderr, "%s: interval %"PRId64": histogram count too large\n", in[i].path, k);
                    rc = 1;
                } else if (iv_next_record(&in[i], shape, &buf, &cap)) {
                    rc = 1;
                }
            }
        }
        if (rc) break;
        acc.index = k;
        write_interval(stdout, &acc);
    }

    for (int i = 0; i < n; i++) {
        if (in[i].f) fclose(in[i].f);
        iv_record_free(&in[i].r);
    }
    iv_record_free(&acc);
    zfree(in);
    zfree(buf);
    free(shape);
    return rc;
}

// --prometheus: live counters (unlocked reads: approximate while running;
// counters restart when --warmup ends).
static void prom_label(char **out, const char *s) {
    for (; *s; s++) {
        if (*s == '\\' || *s == '"') aprintf(out, "\\%c", *s);
        else if (*s == '\n') aprintf(out, "\\n");
        else aprintf(out, "%c", *s);
    }
}

// hdr_add() iterates until the source's total_count, which a worker thread
// may move past the counts it has already scanned: it can then walk off the
// end of the array. Copy live histograms with a loop bounded by counts_len.
static void hist_add_live(struct hdr_histogram *dst, struct hdr_histogram *src) {
    for (int i = 0; i < dst->counts_len && i < src->counts_len; i++) {
        int64_t n = src->counts[i];
        dst->counts[i]   += n;
        dst->total_count += n;
    }
}

static char *render_metrics(size_t *len) {
    char *out = NULL;
    uint64_t req = 0, bytes = 0, codes[600] = { 0 };
    errors e = { 0 };
    struct hdr_histogram *h;
    hdr_init(1, MAX_LATENCY, 3, &h);

    for (uint64_t i = 0; i < cfg.threads; i++) {
        thread *t = &all_threads[i];
        if (!t->latency_histogram) continue;   // not started yet
        req   += t->complete;
        bytes += t->bytes;
        e.connect  += t->errors.connect;
        e.read     += t->errors.read;
        e.write    += t->errors.write;
        e.timeout  += t->errors.timeout;
        e.status   += t->errors.status;
        e.mismatch += t->errors.mismatch;
        e.reset    += t->errors.reset;
        for (int s = 0; s < 600; s++) codes[s] += t->status_codes[s];
        hist_add_live(h, t->latency_histogram);
    }

    uint64_t now = time_us();
    aprintf(&out, "# HELP wperfk_info Run configuration.\n# TYPE wperfk_info gauge\n");
    aprintf(&out, "wperfk_info{version=\"%s\",mode=\"%s\",url=\"", VERSION, cfg.rate ? "rate" : "closed");
    prom_label(&out, run_url ? run_url : "");
    aprintf(&out, "\"} 1\n");
    aprintf(&out, "# HELP wperfk_running 1 while the load test runs.\n# TYPE wperfk_running gauge\n"
                  "wperfk_running %d\n", __sync_add_and_fetch(&threads_running, 0) > 0);
    aprintf(&out, "# HELP wperfk_elapsed_seconds Measured time so far (0 during warmup).\n"
                  "# TYPE wperfk_elapsed_seconds gauge\nwperfk_elapsed_seconds %.3f\n",
            now > warmup_end ? (now - warmup_end) / 1e6 : 0.0);
    aprintf(&out, "# HELP wperfk_connections Configured connections.\n# TYPE wperfk_connections gauge\n"
                  "wperfk_connections %"PRIu64"\n", cfg.connections);
    aprintf(&out, "# HELP wperfk_target_rate Configured -R rate in requests/s (0: closed loop).\n"
                  "# TYPE wperfk_target_rate gauge\nwperfk_target_rate %"PRIu64"\n", cfg.rate);
    aprintf(&out, "# HELP wperfk_requests_total Completed responses.\n# TYPE wperfk_requests_total counter\n"
                  "wperfk_requests_total %"PRIu64"\n", req);
    aprintf(&out, "# HELP wperfk_bytes_total Bytes read.\n# TYPE wperfk_bytes_total counter\n"
                  "wperfk_bytes_total %"PRIu64"\n", bytes);
    aprintf(&out, "# HELP wperfk_errors_total Errors by type.\n# TYPE wperfk_errors_total counter\n");
    const char *names[] = { "connect", "read", "write", "timeout", "status", "mismatch", "reset" };
    uint32_t vals[] = { e.connect, e.read, e.write, e.timeout, e.status, e.mismatch, e.reset };
    for (int i = 0; i < 7; i++) aprintf(&out, "wperfk_errors_total{type=\"%s\"} %u\n", names[i], vals[i]);
    aprintf(&out, "# HELP wperfk_responses_total Responses by status code.\n# TYPE wperfk_responses_total counter\n");
    for (int s = 0; s < 600; s++) {
        if (codes[s]) aprintf(&out, "wperfk_responses_total{code=\"%d\"} %"PRIu64"\n", s, codes[s]);
    }
    aprintf(&out, "# HELP wperfk_latency_seconds Response latency (coordinated-omission corrected with -R).\n"
                  "# TYPE wperfk_latency_seconds summary\n");
    const double q[] = { 0.5, 0.9, 0.99, 0.999 };
    for (int i = 0; i < 4; i++) {
        double v = h->total_count ? hdr_value_at_percentile(h, q[i] * 100) / 1e6 : 0;
        aprintf(&out, "wperfk_latency_seconds{quantile=\"%g\"} %.6f\n", q[i], v);
    }
    aprintf(&out, "wperfk_latency_seconds_sum %.6f\nwperfk_latency_seconds_count %"PRId64"\n",
            h->total_count ? hdr_mean(h) * h->total_count / 1e6 : 0.0, h->total_count);

    free(h);
    *len = out ? strlen(out) : 0;
    return out;
}
