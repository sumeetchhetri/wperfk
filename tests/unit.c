// Unit tests: `make check`. wrk.c is compiled in (main renamed) so its static
// helpers can be tested without exporting them; link with every other object.

#define main wperfk_main
#include "../src/wrk.c"
#undef main

static int failures, checks;

// Results go to stdout; stderr carries the (expected) messages of rejected inputs.
#define CHECK(cond) do { checks++; if (!(cond)) { failures++; \
    printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); fflush(stdout); } } while (0)

static int rate(const char *s, uint64_t *r) {
    char buf[64];
    snprintf(buf, sizeof(buf), "%s", s);   // scan_rate writes into its argument
    return scan_rate(buf, r);
}

static void test_scan_rate(void) {
    uint64_t r = 0;
    CHECK(!rate("2000", &r) && r == 2000);
    CHECK(!rate("1k", &r) && r == 1000);
    CHECK(!rate("50/1s", &r) && r == 50);
    CHECK(!rate("50/s", &r) && r == 50);
    CHECK(!rate("3000/1m", &r) && r == 50);
    CHECK(!rate("5/100ms", &r) && r == 50);
    CHECK(!rate("7200/2h", &r) && r == 1);
    CHECK(!rate("100/1.5s", &r) && r == 67);
    CHECK(rate("0", &r));
    CHECK(rate("1/2s", &r));      // below 1 req/s
    CHECK(rate("10/0s", &r));
    CHECK(rate("10/1d", &r));
    CHECK(rate("x/1s", &r));
    CHECK(rate("", &r));
    CHECK(rate("99999999999999999999/1ms", &r));   // fuzz: double -> uint64 overflow (UB)
    CHECK(rate("1000000000000001", &r) == 0 && r == 1000000000000001ULL);
}

static int scan(int (*fn)(char *, uint64_t *), const char *s, uint64_t *n) {
    char buf[64];
    snprintf(buf, sizeof(buf), "%s", s);
    return fn(buf, n);
}

static void test_scan_units(void) {
    uint64_t n = 0;
    CHECK(!scan(scan_time, "2", &n) && n == 2);
    CHECK(!scan(scan_time, "2s", &n) && n == 2);
    CHECK(!scan(scan_time, "2m", &n) && n == 120);
    CHECK(!scan(scan_time, "1h", &n) && n == 3600);
    CHECK(scan(scan_time, "2x", &n));
    CHECK(scan(scan_time, "s", &n));
    CHECK(!scan(scan_metric, "10", &n) && n == 10);
    CHECK(!scan(scan_metric, "1k", &n) && n == 1000);
    CHECK(!scan(scan_metric, "2M", &n) && n == 2000000);
    CHECK(scan(scan_metric, "1q", &n));
    CHECK(scan(scan_metric, "18446744073709551615k", &n));    // would wrap
    CHECK(scan(scan_time, "307445734561825861h", &n));
    CHECK(!scan(scan_time_us, "20", &n) && n == 20);       // --busy-poll: bare = us
    CHECK(!scan(scan_time_us, "20us", &n) && n == 20);
    CHECK(!scan(scan_time_us, "2ms", &n) && n == 2000);
    CHECK(scan(scan_time_us, "2m", &n));
}

static void test_expect_status(void) {
    bool a[600];
    char spec[64];
#define EXPECT(s) (memset(a, 0, sizeof(a)), snprintf(spec, sizeof(spec), "%s", s), parse_expect_status(spec, a))
    CHECK(!EXPECT("200,204") && a[200] && a[204] && !a[201]);
    CHECK(!EXPECT("2xx,304") && a[200] && a[299] && a[304] && !a[300] && !a[404]);
    CHECK(!EXPECT("5XX") && a[500] && a[599]);
    CHECK(EXPECT("99"));
    CHECK(EXPECT("600"));
    CHECK(EXPECT("6xx"));
    CHECK(EXPECT("0xx"));
    CHECK(EXPECT("20a"));
#undef EXPECT
}

static void test_resolve(void) {
    char *h = NULL, *s = NULL;
    CHECK(resolve_match("api.test:80:10.0.0.1", "api.test", "http", "http", &h, &s) == 1 &&
          h && !strcmp(h, "10.0.0.1") && !strcmp(s, "80"));
    h = s = NULL;
    CHECK(resolve_match("api.test:8443:[::1]", "API.test", "8443", "https", &h, &s) == 1 &&
          h && !strcmp(h, "::1") && !strcmp(s, "8443"));
    h = s = NULL;
    CHECK(resolve_match("other:80:10.0.0.1", "api.test", "http", "http", &h, &s) == 0 && !h);  // another host
    CHECK(resolve_match("api.test:443:10.0.0.1", "api.test", "http", "http", &h, &s) == 0 && !h);
    CHECK(resolve_match("api.test:80", "api.test", "http", "http", &h, &s) < 0);
    CHECK(resolve_match("api.test:80:", "api.test", "http", "http", &h, &s) < 0);
}

static struct hdr_histogram *hist(const int64_t *values, size_t n) {
    struct hdr_histogram *h;
    hdr_init(1, MAX_LATENCY, 3, &h);
    for (size_t i = 0; i < n; i++) hdr_record_value(h, values[i]);
    return h;
}

// Values the histogram cannot hold are refused (false), never an abort: a rate over
// no time (inf or NaN, converted to an integer) once crashed `--warmup` runs under clang.
static void test_hdr_out_of_range(void) {
    struct hdr_histogram *h;
    hdr_init(1, MAX_LATENCY, 3, &h);
    CHECK(hdr_record_value(h, MAX_LATENCY));
    CHECK(!hdr_record_value(h, -1));
    CHECK(!hdr_record_value(h, INT64_MIN));
    CHECK(!hdr_record_value(h, INT64_MAX));
    CHECK(!hdr_record_values(h, INT64_MAX, 3));
    CHECK(h->total_count == 1);
    free(h);
}

static bool thresholds_pass(const char *spec, const run_result *r) {
    threshold_reset();
    if (threshold_add(spec)) return false;
    return thresholds_check(r);
}

static void test_thresholds(void) {
    int64_t v[100];
    for (int i = 0; i < 100; i++) v[i] = (i + 1) * 1000;   // 1..100 ms
    run_result r = { .latency = hist(v, 100), .requests = 100, .rps = 50,
                     .errors = { .status = 1 } };

    CHECK(thresholds_pass("p50<=50.1ms", &r));   // HdrHistogram: top of the 50 ms bucket
    CHECK(!thresholds_pass("p50<49ms", &r));
    CHECK(thresholds_pass("p99<101ms,max<=100.1ms", &r));
    CHECK(thresholds_pass("p99.9 < 0.2s", &r));
    CHECK(thresholds_pass("p99_9<200000us", &r));
    CHECK(thresholds_pass("mean>50,min>=1", &r));          // bare numbers are ms
    CHECK(thresholds_pass("rps>=50,requests>99", &r));
    CHECK(!thresholds_pass("rps>1k", &r));
    CHECK(thresholds_pass("errors<=1", &r));
    CHECK(thresholds_pass("errors<1.01%", &r));            // 1 of 100
    CHECK(!thresholds_pass("errors<1%", &r));
    CHECK(thresholds_pass("stdev<30ms", &r));

    // achieved / lag without -R data: n/a, which fails
    CHECK(!thresholds_pass("achieved>=0%", &r));
    r.rate_mode = true; r.achieved_pct = 97.5; r.lag_max_us = 1500;
    CHECK(thresholds_pass("achieved>=95%,lag<2ms", &r));
    CHECK(!thresholds_pass("achieved>98", &r));

    // no responses: latency thresholds fail, errors % is 100
    run_result none = { .latency = hist(NULL, 0), .errors = { .connect = 3 } };
    CHECK(!thresholds_pass("p99<1s", &none));
    CHECK(thresholds_pass("errors>=100%", &none));
    CHECK(thresholds_pass("requests<1", &none));

    // invalid expressions
    const char *bad[] = { "", "p99", "p99<", "p99<<1", "p0<1", "p101<1", "foo<1", "p99<1min",
                          "rps<1x", "errors<1ms", "achieved>9s", "p99<-1", "p99<nan", "p99<1,", NULL };
    for (const char **b = bad; *b; b++) {
        threshold_reset();
        int rc = threshold_add(*b);
        if (!rc) printf("accepted bad threshold '%s'\n", *b);
        CHECK(rc);
    }
    threshold_reset();
    CHECK(!threshold_add("p99<1s") && !threshold_needs_rate());
    CHECK(!threshold_add("lag<1s") && threshold_needs_rate());
    threshold_reset();
}

static void test_rate_report(void) {
    int64_t fast[] = { 1000, 1000, 1000 }, slow[] = { 50000, 50000, 50000 };
    struct hdr_histogram *f = hist(fast, 3), *s = hist(slow, 3);
    rate_report rr = make_rate_report(100, 200, 200, 10, f, 4, 1);
    CHECK(rr.achieved_pct > 99.9 && rr.achieved_pct < 100.1 && !strcmp(rr.limited_by, "none"));
    rr = make_rate_report(200, 80, 400, 10, s, 2, 1);    // 2 x 50 ms carry 40 req/s
    CHECK(rr.achieved_pct > 19.9 && rr.achieved_pct < 20.1 && !strcmp(rr.limited_by, "connections"));
    rr = make_rate_report(200, 80, 400, 10, s, 2, 8);    // pipelining lifts the cap to 320
    CHECK(!strcmp(rr.limited_by, "unknown"));
    rr = make_rate_report(200, 80, 400, 10, f, 2, 1);    // connections could carry 2000
    CHECK(!strcmp(rr.limited_by, "unknown"));
    rr = make_rate_report(200, 80, 400, 10, s, 2, 0);    // merged results: cause unknown
    CHECK(!strcmp(rr.limited_by, "unknown"));
    rr = make_rate_report(0, 80, 0, 10, s, 2, 1);      // closed loop
    CHECK(!strcmp(rr.limited_by, "none"));
}

static FILE *open_hist_section(const char *path, char *line, size_t len, const char *section) {
    FILE *f = fopen(path, "r");
    while (f && fgets(line, (int) len, f)) {
        if (!strncmp(line, section, strlen(section))) return f;
    }
    if (f) fclose(f);
    return NULL;
}

static void write_file(const char *path, const char *data) {
    FILE *f = fopen(path, "w");
    fputs(data, f);
    fclose(f);
}

static void test_hist_files(const char *dir) {
    char path[512], line[4096];
    snprintf(path, sizeof(path), "%s/a.hist", dir);

    int64_t v[] = { 1, 999, 1000, 123456, 5000000, MAX_LATENCY };
    struct hdr_histogram *h = hist(v, 6), *u = hist(v, 3);
    uint64_t codes[600] = { 0 };
    codes[200] = 5; codes[503] = 1;
    hist_meta m = { .runtime_us = 2000000, .requests = 6, .bytes = 600, .rate = 3,
                    .threads = 1, .connections = 2, .lag_max_us = 777, .reconnects = 4,
                    .errors = { .read = 2 } };
    int64_t cv[] = { 150, 250 };
    struct hdr_histogram *conn = hist(cv, 2), *tls = hist(NULL, 0);
    CHECK(!write_hist(path, "http://x/", &m, codes, h, u, conn, tls));

    struct hdr_histogram *back;
    hdr_init(1, MAX_LATENCY, 3, &back);
    FILE *f = open_hist_section(path, line, sizeof(line), "hist latency ");
    CHECK(f && !read_hist_counts(f, path, line, back));
    if (f) fclose(f);
    CHECK(back->total_count == 6);
    CHECK(hdr_max(back) == hdr_max(h) && hdr_min(back) == hdr_min(h));
    CHECK(hdr_value_at_percentile(back, 50) == hdr_value_at_percentile(h, 50));
    struct hdr_histogram *cback;
    hdr_init(1, MAX_LATENCY, 3, &cback);
    f = open_hist_section(path, line, sizeof(line), "hist connect ");
    CHECK(f && !read_hist_counts(f, path, line, cback) && cback->total_count == 2 && hdr_max(cback) == 250);
    if (f) fclose(f);
    f = open_hist_section(path, line, sizeof(line), "reconnects 4");
    CHECK(f != NULL);
    if (f) fclose(f);

    // corrupt sections are rejected, never written out of bounds
    const char *bad[] = {
        "hist latency 1 1 3 %d\n-1 5\nend\n",                    // wrong range
        "hist latency 1 86400000000 3 %d\n-1 5\nend\n",           // negative index
        "hist latency 1 86400000000 3 %d\n999999999 5\nend\n",    // index past the end
        "hist latency 1 86400000000 3 %d\n3 -5\nend\n",           // negative count
        "hist latency 1 86400000000 3 %d\n3 9223372036854775807\n3 1\nend\n", // overflow
        "hist latency 1 86400000000 3 %d\n3 281474976710656\n4 1\nend\n",      // fuzz: past 2^48 printing hangs
        "hist latency 1 86400000000 3 %d\nnot numbers\nend\n",
        NULL };
    for (const char **b = bad; *b; b++) {
        char data[512];
        snprintf(data, sizeof(data), *b, back->counts_len);
        snprintf(path, sizeof(path), "%s/bad.hist", dir);
        write_file(path, data);
        struct hdr_histogram *t;
        hdr_init(1, MAX_LATENCY, 3, &t);
        f = open_hist_section(path, line, sizeof(line), "hist latency ");
        int rc = f ? read_hist_counts(f, path, line, t) : -1;
        if (!rc) printf("accepted bad histogram: %s", data);
        CHECK(rc);
        if (f) fclose(f);
        free(t);   // one block: see hdr_init
    }
}

// Lua side: targets and HAR parsing. wrk.fail() exits the process, so make it raise.
static int load_targets(const char *dir, const char *name, const char *data, int *count,
                        char *first, size_t first_len) {
    char path[512], *headers[] = { "X-Default: d", NULL };
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    write_file(path, data);
    lua_State *L = script_create(NULL, "http://api.test:8080/", headers);
    (void) luaL_dostring(L, "wrk.fail = function(m) error(m, 0) end");
    lua_getglobal(L, "wrk");
    lua_getfield(L, -1, "load_targets");
    lua_pushstring(L, path);
    int rc = lua_pcall(L, 1, 1, 0);
    if (!rc) {
        *count = (int) lua_objlen(L, -1);
        lua_rawgeti(L, -1, 1);
        snprintf(first, first_len, "%s", lua_isstring(L, -1) ? lua_tostring(L, -1) : "");
    }
    lua_close(L);
    return rc;
}

static void test_targets(const char *dir) {
    int n = 0;
    char first[1024];
    CHECK(!load_targets(dir, "t1", "# comment\nGET http://api.test:8080/a?x=1\nX-A: 1\n\n"
                        "POST http://API.test:8080/b\r\nContent-Type: text/plain\r\n\r\n", &n, first, sizeof(first)));
    CHECK(n == 2 && !strncmp(first, "GET /a?x=1 HTTP/1.1\r\n", 21) && strstr(first, "X-A: 1") &&
          strstr(first, "X-Default: d"));
    CHECK(!load_targets(dir, "t2", "GET http://api.test:8080\n", &n, first, sizeof(first)) &&
          n == 1 && !strncmp(first, "GET / HTTP/1.1", 14));
    CHECK(!load_targets(dir, "t3", "GET http://other:8080/\n", &n, first, sizeof(first)) &&     // another origin:
          n == 1 && strstr(first, "Host: other:8080\r\n"));                                         // its own Host
    CHECK(load_targets(dir, "t4", "get http://api.test:8080/\n", &n, first, sizeof(first)));   // method
    CHECK(load_targets(dir, "t5", "GET ftp://api.test:8080/\n", &n, first, sizeof(first)));
    CHECK(load_targets(dir, "t6", "# only comments\n\n", &n, first, sizeof(first)));
    CHECK(load_targets(dir, "t7", "GET http://api.test:8080/\nno colon here\n", &n, first, sizeof(first)));
    CHECK(load_targets(dir, "t8", "GET http://api.test:8080/\n@/nonexistent/body\n", &n, first, sizeof(first)));

    const char *har =
        "{\"log\":{\"version\":\"1.2\",\"entries\":["
        "{\"request\":{\"method\":\"POST\",\"url\":\"http://api.test:8080/p\\u00e9?q=1#frag\","
        " \"headers\":[{\"name\":\":authority\",\"value\":\"x\"},{\"name\":\"Content-Length\",\"value\":\"9\"},"
        "             {\"name\":\"X-H\",\"value\":\"v\"}],"
        " \"postData\":{\"mimeType\":\"text/plain\",\"text\":\"body\"}}},"
        "{\"request\":{\"method\":\"GET\",\"url\":\"https://cdn.test/app.js\"}},"
        "{\"request\":{\"method\":\"GET\",\"url\":\"wss://cdn.test/skip\"}}]}}";
    CHECK(!load_targets(dir, "h1.har", har, &n, first, sizeof(first)));
    CHECK(n == 2 && !strncmp(first, "POST /p%C3%A9?q=1 HTTP/1.1\r\n", 28) && strstr(first, "X-H: v") &&
          strstr(first, "Content-Length: 4") && !strstr(first, ":authority") && strstr(first, "\r\n\r\nbody"));
    CHECK(load_targets(dir, "h2.har", "{\"log\":{}}", &n, first, sizeof(first)));
    CHECK(load_targets(dir, "h3.har", "{\"log\":{\"entries\":[", &n, first, sizeof(first)));
    CHECK(load_targets(dir, "h4.har", "{\"log\":{\"entries\":[]}}", &n, first, sizeof(first)));   // no targets
    CHECK(load_targets(dir, "h5.har", "{\"a\":\"\\ud800\"}", &n, first, sizeof(first)));
}

// fuzz: merge used to allocate two histograms per call; it must also survive repeated runs
static void test_merge_repeat(const char *dir) {
    char path[512], *argv[] = { "merge", path, NULL };
    snprintf(path, sizeof(path), "%s/a.hist", dir);
#ifdef _WIN32
    const char *null_dev = "NUL";
#else
    const char *null_dev = "/dev/null";
#endif
    fflush(stdout);
    int saved = dup(STDOUT_FILENO), null_fd = open(null_dev, O_WRONLY);
    dup2(null_fd, STDOUT_FILENO);
    int rc = 0;
    for (int i = 0; i < 50; i++) rc |= merge_main(2, argv);
    fflush(stdout);
    dup2(saved, STDOUT_FILENO);
    close(saved);
    close(null_fd);
    CHECK(rc == 0);
    snprintf(path, sizeof(path), "%s/bad.hist", dir);
    write_file(path, "not a histogram\n");
    CHECK(merge_main(2, argv) == 1);
}

// P19: interval lines are written and read back exactly, bad lines are rejected,
// and `merge --intervals` adds lines with the same index across files.
static void iv_sample(iv_record *r, int64_t index, int64_t base, int n, bool u) {
    memset(r, 0, sizeof(*r));
    r->index = index; r->start_us = index * 1000000; r->end_us = r->start_us + 1000000;
    r->nodes = 1; r->stage = (int) index; r->has_u = u;
    r->requests = n; r->bytes = 100 * n; r->errors.read = 1; r->errors.status = 2;
    r->status[200] = n - 2; r->status[503] = 2;
    hdr_init(1, MAX_LATENCY, 3, &r->latency);
    for (int i = 0; i < n; i++) hdr_record_value(r->latency, base + i * 37);
    hdr_record_value(r->latency, MAX_LATENCY);
    if (u) {
        hdr_init(1, MAX_LATENCY, 3, &r->u_latency);
        hdr_record_value(r->u_latency, base);
    }
}

static int write_lines(const char *path, iv_record *rs, int n, const char *eol) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    for (int i = 0; i < n; i++) {
        write_interval(f, &rs[i]);
        fseek(f, -1, SEEK_CUR);   // replace its \n
        fputs(eol, f);
    }
    return fclose(f);
}

static bool same_hist(struct hdr_histogram *a, struct hdr_histogram *b) {
    if (!a || !b) return (!a || !a->total_count) && (!b || !b->total_count);
    return a->total_count == b->total_count && !memcmp(a->counts, b->counts, a->counts_len * sizeof(int64_t));
}

static void test_intervals(const char *dir) {
    uint64_t us = 0;
    CHECK(!iv_scan_interval("1s", &us) && us == 1000000);
    CHECK(!iv_scan_interval("500ms", &us) && us == 500000);
    CHECK(!iv_scan_interval("5", &us) && us == 5000000);
    CHECK(!iv_scan_interval("1.5s", &us) && us == 1500000);
    CHECK(!iv_scan_interval("2m", &us) && us == 120000000);
    CHECK(!iv_scan_interval("100ms", &us) && us == 100000);
    const char *bad_iv[] = { "99ms", "0", "-1s", "", "s", "1h", "2x", "nan", "inf", "61m", NULL };
    for (const char **b = bad_iv; *b; b++) CHECK(iv_scan_interval(*b, &us));

    // round trip, with and without uncorrected latency
    struct hdr_histogram *shape;
    hdr_init(1, MAX_LATENCY, 3, &shape);
    char path[512], path2[512], out[512];
    snprintf(path, sizeof(path), "%s/a.jsonl", dir);
    snprintf(path2, sizeof(path2), "%s/b.jsonl", dir);
    snprintf(out, sizeof(out), "%s/m.jsonl", dir);
    iv_record a[3], b[3], back = { 0 };
    iv_sample(&a[0], 0, 100, 50, true);
    iv_sample(&a[1], 1, 5000, 7, false);
    iv_sample(&a[2], 2, 1, 3, true);
    a[2].stage = -1;
    hdr_reset(a[2].latency);     // an interval without samples
    for (int i = 0; i < 3; i++) {
        char buf[1 << 16];
        FILE *m = fopen(path, "w");
        write_interval(m, &a[i]);
        fclose(m);
        m = fopen(path, "r");
        size_t n = fread(buf, 1, sizeof(buf) - 1, m);
        fclose(m);
        buf[n] = '\0';
        const char *err = NULL;
        CHECK(!iv_parse_line(buf, &back, shape, &err));
        if (err) printf("parse: %s\n", err);
        CHECK(back.index == a[i].index && back.start_us == a[i].start_us && back.end_us == a[i].end_us);
        CHECK(back.requests == a[i].requests && back.bytes == a[i].bytes && back.nodes == 1);
        CHECK(back.stage == a[i].stage && back.has_u == a[i].has_u);
        CHECK(back.errors.read == 1 && back.errors.status == 2 && back.errors.connect == 0);
        CHECK(!memcmp(back.status, a[i].status, sizeof(back.status)));
        CHECK(same_hist(back.latency, a[i].latency) && same_hist(back.u_latency, a[i].u_latency));
    }

    // keys in any order, unknown keys and whitespace are fine; "nodes" defaults to 1
    const char *good = " {\"x\":[1,{\"y\":null}],\"latency\":{\"hist\":{\"counts\":[[3,2],[10,1]],"
                       "\"sigfigs\":3,\"highest\":86400000000,\"lowest\":1},\"p50\":1.5e2},"
                       "\"interval\":7,\"status_codes\":{},\"new\":\"\\u00e9\\\"\"}\r\n";
    const char *err = NULL;
    CHECK(!iv_parse_line(good, &back, shape, &err) && back.index == 7 && back.nodes == 1 &&
          back.latency && back.latency->total_count == 3 && back.latency->counts[3] == 2 && back.stage == -1);

    const char *bad[] = {
        "", "[]", "{}", "{\"interval\":-1}", "{\"interval\":1.5}", "{\"interval\":1} x", "{\"interval\":1",
        "{\"interval\":99999999999999999999}", "{\"interval\":1,}", "{\"interval\":1,\"requests\":\"5\"}",
        "{\"interval\":1,\"errors\":{\"read\":4294967296}}",
        "{\"interval\":1,\"status_codes\":{\"600\":1}}", "{\"interval\":1,\"status_codes\":{\"2x\":1}}",
        "{\"interval\":1,\"latency\":{\"hist\":{\"lowest\":1,\"highest\":1000,\"sigfigs\":3,\"counts\":[]}}}",
        "{\"interval\":1,\"latency\":{\"hist\":{\"counts\":[[1,1]]}}}",    // no parameters
        "{\"interval\":1,\"latency\":{\"hist\":{\"lowest\":1,\"highest\":86400000000,\"sigfigs\":3,\"counts\":[[999999,1]]}}}",
        "{\"interval\":1,\"latency\":{\"hist\":{\"lowest\":1,\"highest\":86400000000,\"sigfigs\":3,\"counts\":[[1,-1]]}}}",
        "{\"interval\":1,\"latency\":{\"hist\":{\"lowest\":1,\"highest\":86400000000,\"sigfigs\":3,\"counts\":[[1,281474976710656],[2,1]]}}}",
        "{\"interval\":1,\"latency\":{\"hist\":{\"lowest\":1,\"highest\":86400000000,\"sigfigs\":3,\"counts\":[[1]]}}}",
        "{\"interval\":1,\"x\":\"a\tb\"}", "{\"interval\":1,\"x\":\"\\q\"}", "{\"interval\":1,\"x\":\"\\u12\"}",
        "{\"interval\":1,\"x\":[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[1]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]}",
        "{\"interval\":1,\"x\":tru}", "{\"interval\":1,\"x\":01}", "{\"interval\":1,\"x\":1.}", "{\"interval\":1,\"x\":-}",
        NULL };
    for (const char **l = bad; *l; l++) {
        err = NULL;
        int rc = iv_parse_line(*l, &back, shape, &err);
        if (!rc) printf("accepted bad interval line: %s\n", *l);
        CHECK(rc && err);
    }

    // merge: a has 0,1,2; b has 0,1,3 (CRLF, a blank line). Same-index lines add up.
    iv_sample(&b[0], 0, 200, 30, true);
    iv_sample(&b[1], 1, 7000, 3, false);
    iv_sample(&b[2], 3, 9, 4, true);
    CHECK(!write_lines(path, a, 3, "\n") && !write_lines(path2, b, 3, "\r\n\r\n"));
    fflush(stdout);
    int saved = dup(STDOUT_FILENO), fd = open(out, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    dup2(fd, STDOUT_FILENO);
    char *argv[] = { "merge", "--intervals", path, path2, NULL };
    int rc = merge_main(4, argv);
    fflush(stdout);
    dup2(saved, STDOUT_FILENO);
    close(saved);
    close(fd);
    CHECK(rc == 0);
    FILE *m = fopen(out, "r");
    char *buf = NULL;
    size_t cap = 0;
    int64_t want_index[] = { 0, 1, 2, 3 };
    int lines = 0;
    for (char *l; m && (l = read_line(m, &buf, &cap)); lines++) {
        CHECK(lines < 4 && !iv_parse_line(l, &back, shape, &err));
        if (lines >= 4) break;
        CHECK(back.index == want_index[lines]);
        iv_record want = { 0 };
        iv_record_clear(&want);
        iv_record *src[2] = { NULL, NULL };
        if (lines < 2)  { src[0] = &a[lines]; src[1] = &b[lines]; }
        if (lines == 2) src[0] = &a[2];
        if (lines == 3) src[0] = &b[2];
        uint64_t req = 0, nodes = 0;
        for (int i = 0; i < 2; i++) {
            if (!src[i]) continue;
            req += src[i]->requests;
            nodes++;
            iv_record copy = *src[i];   // add consumes histograms: add copies of them
            copy.latency = copy.u_latency = NULL;
            hdr_init(1, MAX_LATENCY, 3, &copy.latency);
            hdr_add(copy.latency, src[i]->latency);
            if (src[i]->u_latency) {
                hdr_init(1, MAX_LATENCY, 3, &copy.u_latency);
                hdr_add(copy.u_latency, src[i]->u_latency);
            }
            CHECK(!iv_record_add(&want, &copy));
            iv_record_free(&copy);
        }
        CHECK(back.requests == req && back.nodes == nodes && back.bytes == 100 * req);
        CHECK(back.errors.read == nodes && back.status[503] == 2 * nodes && back.status[200] == req - 2 * nodes);
        CHECK(same_hist(back.latency, want.latency) && same_hist(back.u_latency, want.u_latency));
        CHECK(back.has_u == (lines != 1) && back.stage == (lines == 2 ? -1 : (int) want_index[lines]));
        iv_record_free(&want);
    }
    CHECK(lines == 4);
    if (m) fclose(m);

    // rejected: lines out of order, a bad line, --json with --intervals, a missing file
    write_lines(path, (iv_record[]) { a[1], a[0] }, 2, "\n");
    CHECK(merge_main(3, (char *[]) { "merge", "--intervals", path, NULL }) == 1);
    write_file(path, "{\"interval\":0}\nnot json\n");
    CHECK(merge_main(3, (char *[]) { "merge", "--intervals", path, NULL }) == 1);
    CHECK(merge_main(4, (char *[]) { "merge", "--intervals", "--json", path2, NULL }) == 1);
    CHECK(merge_main(3, (char *[]) { "merge", "--intervals", "/nonexistent/x.jsonl", NULL }) == 1);
    for (int i = 0; i < 3; i++) { iv_record_free(&a[i]); iv_record_free(&b[i]); }
    iv_record_free(&back);
    zfree(buf);   // read_line grows it with zrealloc
    free(shape);
}

// P16: a 300 us timer must fire close to its deadline. Median lateness over
// 200 shots: precise backends (epoll_pwait2, kqueue) well under 0.2 ms;
// millisecond-only ones (wepoll, old kernels) within aeTimeoutMs' 1 ms rounding.
static long long shot_due, lateness[200];
static int shots;
static int timer_shot(aeEventLoop *loop, long long id, void *data) {
    lateness[shots++] = aeNowUs() - shot_due;
    if (shots == 200) { aeStop(loop); return AE_NOMORE; }
    shot_due = aeNowUs() + 300;
    aeCreateTimeEventUs(loop, 300, timer_shot, NULL, NULL);
    return AE_NOMORE;
}
static int cmp_ll(const void *a, const void *b) {
    return (*(const long long *) a > *(const long long *) b) - (*(const long long *) a < *(const long long *) b);
}
static void test_timer_precision(void) {
    aeEventLoop *loop = aeCreateEventLoop(16);
    shots = 0;
    shot_due = aeNowUs() + 300;
    aeCreateTimeEventUs(loop, 300, timer_shot, NULL, NULL);
    aeMain(loop);
    aeDeleteEventLoop(loop);
    qsort(lateness, 200, sizeof(lateness[0]), cmp_ll);
    long long median = lateness[100];
#if defined(_WIN32)
    long long limit = 2500;
#elif !defined(__linux__)
    long long limit = 1000;   // kqueue is precise, but macOS coalesces timers
#else
    long long limit = getenv("WPERFK_NO_EPOLL_PWAIT2") ? 1500 : 200;
#endif
    printf("timer: 300 us shots, median lateness %lld us (limit %lld), min %lld\n", median, limit, lateness[0]);
    CHECK(lateness[0] >= 0);          // never early
    CHECK(median <= limit);
}

// P24: the timer heap. 500 timers with scrambled deadlines fire in deadline
// order; a deleted one never fires; a timer created by a callback waits for the
// next pass; a 0 ms re-arm runs once per pass, not forever.
static long long heap_last, heap_order_bad;
static int heap_fired, heap_rearms, heap_child_pass, heap_pass;
static long long heap_victim;
static int heap_t(aeEventLoop *l, long long id, void *d) {
    long long due = (long long) (intptr_t) d;
    if (due < heap_last) heap_order_bad++;
    heap_last = due;
    if (id == heap_victim) heap_order_bad += 1000;   // deleted: must not fire
    if (++heap_fired == 499) aeStop(l);
    return AE_NOMORE;
}
static int heap_child(aeEventLoop *l, long long id, void *d) { heap_child_pass = heap_pass; return AE_NOMORE; }
static int heap_parent(aeEventLoop *l, long long id, void *d) {
    aeCreateTimeEventUs(l, 0, heap_child, NULL, NULL);   // due now: still the next pass
    return AE_NOMORE;
}
static int heap_rearm(aeEventLoop *l, long long id, void *d) { return ++heap_rearms < 3 ? 0 : AE_NOMORE; }
static void test_timer_heap(void) {
    aeEventLoop *loop = aeCreateEventLoop(16);
    long long base = 2000;
    for (int i = 0; i < 500; i++) {
        long long us = base + (long long) ((i * 7919) % 500) * 400;   // a permutation, 400 us apart
        long long id = aeCreateTimeEventUs(loop, us, heap_t, (void *) (intptr_t) us, NULL);
        if (i == 250) heap_victim = id;
    }
    CHECK(aeDeleteTimeEvent(loop, heap_victim) == AE_OK);
    CHECK(aeDeleteTimeEvent(loop, heap_victim) == AE_ERR);
    heap_last = 0; heap_order_bad = 0; heap_fired = 0;
    aeMain(loop);
    CHECK(heap_fired == 499 && heap_order_bad == 0);
    CHECK(loop->timers_len == 0);

    heap_child_pass = -1; heap_rearms = 0;
    aeCreateTimeEventUs(loop, 0, heap_parent, NULL, NULL);
    aeCreateTimeEventUs(loop, 0, heap_rearm, NULL, NULL);
    for (heap_pass = 1; heap_pass <= 4; heap_pass++) aeProcessEvents(loop, AE_TIME_EVENTS | AE_DONT_WAIT);
    CHECK(heap_child_pass == 2);   // created in pass 1, ran in pass 2
    CHECK(heap_rearms == 3);       // passes 1, 2, 3
    CHECK(loop->timers_len == 0);
    aeDeleteEventLoop(loop);
}

static bool close_to(double a, double b, double tol) { return fabs(a - b) <= tol; }

static void test_stages(void) {
    stage_plan p;
    // ramp 0 -> 100 req/s over 10 s, hold 100 for 10 s, step to 300 for 5 s, down to 0 over 5 s
    CHECK(!stages_parse(&p, "10s:100,10s:100,0s:300,5s:300,5s:0"));
    CHECK(p.count == 5 && !p.conns && p.total_us == 30000000 && p.max == 300);
    CHECK(close_to(stages_value_at(&p, 5000000), 50, 1e-9));
    CHECK(close_to(stages_value_at(&p, 15000000), 100, 1e-9));
    CHECK(close_to(stages_value_at(&p, 21000000), 300, 1e-9));
    CHECK(close_to(stages_value_at(&p, 27500000), 150, 1e-9));
    // scheduled requests: areas 500 + 1000 + 0 + 1500 + 750
    CHECK(close_to(stages_scheduled(&p, 10000000), 500, 1e-6));
    CHECK(close_to(stages_scheduled(&p, 20000000), 1500, 1e-6));
    CHECK(close_to(stages_scheduled(&p, 30000000), 3750, 1e-6));
    CHECK(close_to(stages_scheduled(&p, 5000000), 125, 1e-6));          // 0.5 * 5 s * 50 req/s
    // time_of inverts scheduled, on rising, flat, step and falling stages
    double ns[] = { 0.5, 125, 499.9, 500, 1000, 1499, 1500, 2000, 2999, 3000, 3500, 3749 };
    for (int i = 0; i < (int) (sizeof(ns) / sizeof(ns[0])); i++) {
        uint64_t t = stages_time_of(&p, ns[i]);
        if (!close_to(stages_scheduled(&p, t), ns[i], 0.01)) printf("time_of(%.1f) = %"PRIu64" us\n", ns[i], t);
        CHECK(close_to(stages_scheduled(&p, t), ns[i], 0.01));
    }
    CHECK(stages_time_of(&p, 3750) == STAGES_NEVER);                 // past the plan: never due
    CHECK(stages_index_at(&p, 0) == 0 && stages_index_at(&p, 19999999) == 1 && stages_index_at(&p, 20000000) == 3);

    CHECK(!stages_parse(&p, "30s:200c,1m:200c,10s:0c"));
    CHECK(p.conns && p.max == 200 && close_to(stages_value_at(&p, 15000000), 100, 1e-9));
    const char *bad[] = { "", "30s", "30s:", ":100", "30x:100", "30s:-1", "30s:100,10s:5c", "30s:1.5c",
                          "0s:100", "30s:0", "30s:100q", "1k:5", NULL };
    for (const char **b = bad; *b; b++) {
        int rc = stages_parse(&p, *b);
        if (!rc) printf("accepted bad stages '%s'\n", *b);
        CHECK(rc);
    }
}

// --targets: batches of consecutive targets, and which target each response belongs to.
static void test_target_batches(void) {
    target t[3] = { { "A", 1, "GET", "u1" }, { "BB", 2, "GET", "u2" }, { "CCC", 3, "POST", "u3" } };
    for (int i = 0; i < 3; i++) t[i].origin_name = "http://a:80";
    target_stats ts[3];
    thread th;
    connection c;
    uint64_t tnext = 0;
    memset(ts, 0, sizeof(ts));
    memset(&th, 0, sizeof(th));
    memset(&c, 0, sizeof(c));
    th.tstats = ts;
    th.tnext  = &tnext;
    c.thread  = &th;
    targets = t;
    target_count = 3;
    CHECK(group_origins(t, 3, &origins) == 1 && origins[0].count == 3);

    cfg.batch = cfg.pipeline = 1;
    next_targets(&th, &c);
    CHECK(c.request == t[0].request && c.length == 1 && tnext == 1);
    c.has_pending = true;
    c.pending = 1;
    CHECK(target_in_flight(&c) == &ts[0]);
    next_targets(&th, &c);
    next_targets(&th, &c);
    CHECK(c.request == t[2].request && tnext == 0);

    cfg.batch = cfg.pipeline = 4;   // wraps: C A B C
    tnext = 2;
    next_targets(&th, &c);
    CHECK(c.length == 9 && !memcmp(c.request, "CCCABBCCC", 9) && tnext == 0);
    c.pending = 4;
    CHECK(target_in_flight(&c) == &ts[2]);
    c.pending = 3;
    CHECK(target_in_flight(&c) == &ts[0]);
    c.pending = 1;
    CHECK(target_in_flight(&c) == &ts[2]);
    c.has_pending = false;
    CHECK(target_in_flight(&c) == NULL);   // nothing in flight: not attributable
    zfree(c.tbuf);

    // two origins: a connection cycles through its own origin's targets only
    t[1].origin_name = "https://b:443";
    CHECK(group_origins(t, 3, &origins) == 2 && origins[0].count == 2 && origins[1].count == 1 &&
          origins[0].list[1] == 2 && t[2].origin == 0 && t[1].origin == 1);
    cfg.batch = cfg.pipeline = 1;
    uint64_t next2[2] = { 0, 0 };
    th.tnext = next2;
    c.origin = 0;
    next_targets(&th, &c);
    CHECK(c.request == t[0].request);
    next_targets(&th, &c);
    CHECK(c.request == t[2].request);
    c.pending = 1;
    c.has_pending = true;
    CHECK(target_in_flight(&c) == &ts[2]);
    c.origin = 1;
    next_targets(&th, &c);
    CHECK(c.request == t[1].request && target_in_flight(&c) == &ts[1] && next2[0] == 0 && next2[1] == 0);
    c.origin = 0;
    origins = NULL;
    targets = NULL;
    target_count = 0;
    cfg.batch = cfg.pipeline = 0;
}

// Connections per origin: proportional to targets, at least one each, interleaved.
static void test_origin_split(void) {
    uint64_t out[4];
    uint64_t w1[] = { 10, 1 };
    CHECK(!split_connections(w1, 2, 11, out) && out[0] == 10 && out[1] == 1);
    CHECK(!split_connections(w1, 2, 2, out) && out[0] == 1 && out[1] == 1);
    CHECK(!split_connections(w1, 2, 4, out) && out[0] == 3 && out[1] == 1);
    CHECK(split_connections(w1, 2, 1, out) < 0);
    uint64_t w2[] = { 1, 1, 1 };
    CHECK(!split_connections(w2, 3, 10, out) && out[0] + out[1] + out[2] == 10 &&
          out[0] >= 3 && out[1] >= 3 && out[2] >= 3);
    uint64_t w3[] = { 100, 1, 1, 1 };
    CHECK(!split_connections(w3, 4, 5, out) && out[0] == 2 && out[1] == 1 && out[2] == 1 && out[3] == 1);

    uint64_t conns[] = { 4, 2 };
    uint32_t seq[6], n[2] = { 0, 0 };
    interleave_origins(conns, 2, 6, seq);
    for (int i = 0; i < 6; i++) n[seq[i]]++;
    CHECK(n[0] == 4 && n[1] == 2);
    CHECK(seq[0] != seq[1] || seq[1] != seq[2]);   // interleaved, not blocks
    // with 2 threads (run_index = i*2 + t) each thread gets both origins
    CHECK((seq[0] | seq[2] | seq[4]) == 1 && !(seq[0] & seq[2] & seq[4]));
    CHECK((seq[1] | seq[3] | seq[5]) == 1 && !(seq[1] & seq[3] & seq[5]));
}

// P22: HTTP/1.1 request text -> HTTP/2 fields.
static const hreq_field *field(const hreq *r, const char *name) {
    for (size_t i = 0; i < r->nfields; i++) {
        if (r->fields[i].namelen == strlen(name) && !memcmp(r->fields[i].name, name, r->fields[i].namelen)) return &r->fields[i];
    }
    return NULL;
}

static bool field_is(const hreq *r, const char *name, const char *value) {
    const hreq_field *f = field(r, name);
    return f && f->valuelen == strlen(value) && !memcmp(f->value, value, f->valuelen);
}

static hreq_set *h2req(const char *text, const char **err) {
    return hreq_parse(text, strlen(text), "https", "def.test:8443", err);
}

static void test_hreq(void) {
    const char *err;
    hreq_set *s = h2req("GET /a?b=1 HTTP/1.1\r\nHost: api.test\r\nX-Up: V  \r\nConnection: keep-alive\r\n"
                        "Keep-Alive: 5\r\nUpgrade: h2c\r\nTE: gzip\r\nProxy-Connection: x\r\n\r\n", &err);
    CHECK(s && s->n == 1 && !err);
    if (s) {
        hreq *r = &s->r[0];
        CHECK(r->nfields == 5);   // 4 pseudo-headers + x-up
        CHECK(r->fields[0].name[0] == ':' && r->fields[3].name[0] == ':');   // pseudo-headers first
        CHECK(field_is(r, ":method", "GET") && field_is(r, ":scheme", "https"));
        CHECK(field_is(r, ":authority", "api.test") && field_is(r, ":path", "/a?b=1"));
        CHECK(field_is(r, "x-up", "V"));   // lowercased name, trailing space trimmed
        CHECK(!field(r, "host") && !field(r, "connection") && !field(r, "keep-alive") &&
              !field(r, "upgrade") && !field(r, "te") && !field(r, "proxy-connection"));
        CHECK(!r->body && !r->body_len);
        hreq_unref(s);
    }
    // body, pipelined requests, te: trailers (gRPC) kept, default authority
    s = h2req("POST /p HTTP/1.1\r\nContent-Length: 5\r\nTE: trailers\r\n\r\nhello"
              "PUT /q HTTP/1.1\r\nHost: h\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nabc\r\n2\r\nde\r\n0\r\n\r\n", &err);
    CHECK(s && s->n == 2);
    if (s) {
        CHECK(field_is(&s->r[0], ":authority", "def.test:8443") && field_is(&s->r[0], "te", "trailers"));
        CHECK(field_is(&s->r[0], "content-length", "5"));
        CHECK(s->r[0].body_len == 5 && !memcmp(s->r[0].body, "hello", 5));
        CHECK(field_is(&s->r[1], ":method", "PUT") && !field(&s->r[1], "transfer-encoding"));
        CHECK(s->r[1].body_len == 5 && !memcmp(s->r[1].body, "abcde", 5));   // de-chunked
        hreq_unref(s);
    }
    // absolute-form target: authority and path from the URL; Connection: close is dropped
    s = h2req("GET http://abs.test:81/x/y HTTP/1.1\r\nHost: other\r\nConnection: close\r\n\r\n"
              "GET http://abs.test HTTP/1.1\r\n\r\n", &err);
    CHECK(s && s->n == 2);
    if (s) {
        CHECK(field_is(&s->r[0], ":authority", "abs.test:81") && field_is(&s->r[0], ":path", "/x/y"));
        CHECK(field_is(&s->r[1], ":authority", "abs.test") && field_is(&s->r[1], ":path", "/"));
        hreq_unref(s);
    }
    // wrk.format() output, as request() and the static request produce it
    char *headers[] = { "X-A: 1", NULL };
    script_request_defaults("POST", "body", 4, 1);
    lua_State *L = script_create(NULL, "http://fmt.test:8080/path", headers);
    (void) luaL_dostring(L, "wrk.init({}) return wrk.format()");
    size_t len;
    const char *text = lua_tolstring(L, -1, &len);
    s = hreq_parse(text, len, "http", "x", &err);
    CHECK(s && s->n == 1);
    if (s) {
        CHECK(field_is(&s->r[0], ":authority", "fmt.test:8080") && field_is(&s->r[0], ":path", "/path"));
        CHECK(field_is(&s->r[0], "x-a", "1") && s->r[0].body_len == 4);
        hreq_unref(s);
    }
    lua_close(L);
    script_request_defaults(NULL, NULL, 0, 0);
    // malformed
    const char *bad[] = { "", "GET / HTTP/1.1\r\nHost: a\r\n", "GET / HTTP/1.1\r\nContent-Length: 9\r\n\r\nabc",
                          "BREW / HTTP/1.1\r\n\r\n", "GET / HTTP/1.1\r\nBad Header: x\r\n\r\n",
                          "GET / HTTP/1.1\r\nConnection: upgrade\r\nUpgrade: websocket\r\n\r\n",
                          "CONNECT a:443 HTTP/1.1\r\n\r\n", NULL };
    for (const char **b = bad; *b; b++) {
        s = h2req(*b, &err);
        if (s) printf("accepted bad request '%s'\n", *b);
        CHECK(!s && err);
    }
}

int main(int argc, char **argv) {
    const char *dir = argc > 1 ? argv[1] : ".";
    test_hdr_out_of_range();
    test_scan_rate();
    test_scan_units();
    test_expect_status();
    test_resolve();
    test_thresholds();
    test_rate_report();
    test_stages();
    test_hreq();
    test_hist_files(dir);
    test_merge_repeat(dir);
    test_intervals(dir);
#ifdef _WIN32
    wpk_net_init();   // timeBeginPeriod(1), as wperfk's main does
#endif
    test_timer_precision();
    test_timer_heap();
    test_targets(dir);
    test_target_batches();
    test_origin_split();
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
