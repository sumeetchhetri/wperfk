// libFuzzer targets for the parsers that read user input: `make fuzz`, then
// tests/fuzz.sh. One target per build, chosen with -DFUZZ_TARGET=FUZZ_<name>:
//   threshold  --threshold expressions
//   args       -R rates, -d/-c units, --expect-status, --resolve, --stages, --interval
//   hist       --hist-out files read by `wperfk merge`
//   targets    --targets files: vegeta format and HAR (the Lua parsers)
//   intervals  --interval-out files read by `wperfk merge --intervals`
//   hreq       HTTP/1.1 request text converted for HTTP/2 (request(), targets)

#define FUZZ_threshold 1
#define FUZZ_args      2
#define FUZZ_hist      3
#define FUZZ_targets   4
#define FUZZ_intervals 5
#define FUZZ_hreq      6

#define main wperfk_main
#include "../src/wrk.c"
#undef main
#include "../src/thresholds.c"
#include "../src/units.c"
#include "../src/stages.c"
#include "../src/intervals.c"
#include "../src/hreq.c"

static char *cstr(const uint8_t *data, size_t size) {
    char *s = malloc(size + 1);
    memcpy(s, data, size);
    s[size] = '\0';
    return s;
}

#if FUZZ_TARGET == FUZZ_hist || FUZZ_TARGET == FUZZ_targets || FUZZ_TARGET == FUZZ_intervals
static char path[64];

int LLVMFuzzerInitialize(int *argc, char ***argv) {
    (void) argc; (void) argv;
    snprintf(path, sizeof(path), "/tmp/wperfk-fuzz-%d", (int) getpid());
    return 0;
}

static void write_input(const uint8_t *data, size_t size) {
    FILE *f = fopen(path, "wb");
    fwrite(data, 1, size, f);
    fclose(f);
}
#endif

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
#if FUZZ_TARGET == FUZZ_threshold
    char *s = cstr(data, size);
    threshold_reset();
    if (!threshold_add(s)) {
        int64_t v[] = { 1, 1000, 250000 };
        struct hdr_histogram *h;
        hdr_init(1, MAX_LATENCY, 3, &h);
        for (int i = 0; i < 3; i++) hdr_record_value(h, v[i]);
        run_result r = { .latency = h, .requests = 3, .rps = 1.5, .rate_mode = true,
                         .achieved_pct = 99, .lag_max_us = 10, .errors = { .read = 1 } };
        thresholds_check(&r);
        free(h);
    }
    threshold_reset();
    free(s);

#elif FUZZ_TARGET == FUZZ_args
    // The input is split on newlines into: rate, time, metric, status, resolve, stages, interval.
    char *s = cstr(data, size), *part[7] = { 0 }, *p = s;
    for (int i = 0; i < 7; i++) {
        part[i] = p;
        char *nl = p ? strchr(p, '\n') : NULL;
        if (nl) *nl++ = '\0';
        p = nl;
        if (!p) break;
    }
    uint64_t n;
    bool allowed[600] = { 0 };
    char *h = NULL, *svc = NULL;
    if (part[0]) scan_rate(part[0], &n);
    if (part[1]) scan_time(part[1], &n);
    if (part[2]) scan_metric(part[2], &n);
    if (part[3]) parse_expect_status(part[3], allowed);
    if (part[4]) resolve_match(part[4], "api.test", "8080", "http", &h, &svc);
    stage_plan plan;
    if (part[5] && !stages_parse(&plan, part[5])) {   // and the schedule maths on what parsed
        double total = stages_scheduled(&plan, plan.total_us);
        for (double n = 0; n < total && n < 64; n += total / 8 + 0.5) {
            uint64_t t = stages_time_of(&plan, n);
            if (t != STAGES_NEVER) (void) stages_value_at(&plan, t);
        }
    }
    if (part[6]) iv_scan_interval(part[6], &n);
    free(s);

#elif FUZZ_TARGET == FUZZ_hist
    write_input(data, size);
    char *argv[] = { "merge", path, NULL };
    merge_main(2, argv);   // its histograms are not freed: it runs once per process

#elif FUZZ_TARGET == FUZZ_targets
    write_input(data, size);
    char *headers[] = { NULL };
    lua_State *L = script_create(NULL, "http://api.test:8080/", headers);
    (void) luaL_dostring(L, "wrk.fail = function(m) error(m, 0) end io.stderr = io.open('/dev/null', 'w')");
    lua_getglobal(L, "wrk");
    lua_getfield(L, -1, "load_targets");
    lua_pushstring(L, path);
    (void) lua_pcall(L, 1, 1, 0);   // Lua errors are expected; crashes and hangs are not
    lua_close(L);
#elif FUZZ_TARGET == FUZZ_intervals
    write_input(data, size);   // as two nodes' files: the merge reads them in step
    char *argv[] = { "merge", "--intervals", path, path, NULL };
    merge_main(4, argv);
#elif FUZZ_TARGET == FUZZ_hreq
    const char *err;
    hreq_set *set = hreq_parse((const char *) data, size, "https", "fuzz.test", &err);
    if (set) {   // every field and body inside the allocation; HTTP/2 rules hold
        if (!set->n) __builtin_trap();
        for (size_t i = 0; i < set->n; i++) {
            hreq *r = &set->r[i];
            if (r->nfields < 4 || strncmp(r->fields[0].name, ":method", 7) || strncmp(r->fields[3].name, ":path", 5) ||
                !r->fields[3].valuelen || (r->body_len && !r->body)) __builtin_trap();
            volatile char sink = 0;
            for (size_t k = 0; k < r->nfields; k++) {
                const hreq_field *f = &r->fields[k];
                for (size_t b = 0; b < f->namelen; b++) {
                    sink ^= f->name[b];
                    if (k >= 4 && (f->name[b] == ':' || isupper((unsigned char) f->name[b]))) __builtin_trap();
                }
                for (size_t b = 0; b < f->valuelen; b++) sink ^= f->value[b];
                if (k >= 4 && hop_by_hop(f->name, f->namelen, f->value, f->valuelen)) __builtin_trap();
            }
            for (size_t b = 0; b < r->body_len; b++) sink ^= r->body[b];
        }
        hreq_unref(set);
    } else if (!err) {
        __builtin_trap();
    }
#else
#error "set -DFUZZ_TARGET=FUZZ_<threshold|args|hist|targets|intervals|hreq>"
#endif
    return 0;
}
