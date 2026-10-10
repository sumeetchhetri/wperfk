// --threshold: pass/fail criteria evaluated on the final results (exit code 4).
//
//   EXPR := METRIC OP VALUE[UNIT]      several may be joined with ','
//   METRIC   p<N> (p99, p99.9, p99_9), mean, min, max, stdev   latency: us, ms (default), s
//            lag                                                -R only, same units
//            rps, requests                                      optional k / M suffix
//            errors                                             count, or N% of requests
//            achieved                                           -R only, % of target rate
//   OP       <  <=  >  >=

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "thresholds.h"

#define MAX_THRESHOLDS 64

enum metric { M_PCT, M_MEAN, M_MIN, M_MAX, M_STDEV, M_LAG, M_RPS, M_REQUESTS, M_ERRORS, M_ACHIEVED };
enum op     { OP_LT, OP_LE, OP_GT, OP_GE };
enum kind   { K_TIME, K_COUNT, K_PCT };   // how actual/limit values are printed

typedef struct {
    char  *expr;
    enum metric metric;
    enum op op;
    enum kind kind;
    double pct;       // M_PCT
    double limit;     // us for K_TIME
    double actual;    // NAN: no data
    bool   pass;
} threshold;

static threshold list[MAX_THRESHOLDS];
static int count;

static int invalid(char *expr, const char *why, bool owned) {
    fprintf(stderr, "invalid --threshold '%s': %s\n", expr, why);
    if (owned) free(expr);
    return -1;
}

static int parse_one(char *expr) {
    while (isspace((unsigned char) *expr)) expr++;
    char *end = expr + strlen(expr);
    while (end > expr && isspace((unsigned char) end[-1])) *--end = '\0';
    if (!*expr) return invalid(expr, "empty expression", false);
    if (count == MAX_THRESHOLDS) return invalid(expr, "too many thresholds", false);

    threshold t = { .expr = strdup(expr), .actual = NAN };
    char *p = expr;
    size_t n = strcspn(p, "<>");
    if (!p[n]) return invalid(t.expr, "expected <, <=, > or >=", true);

    char name[32];
    if (n == 0 || n >= sizeof(name)) return invalid(t.expr, "unknown metric", true);
    memcpy(name, p, n);
    name[n] = '\0';
    while (n > 0 && isspace((unsigned char) name[n - 1])) name[--n] = '\0';

    if (name[0] == 'p' && (isdigit((unsigned char) name[1]))) {
        for (char *q = name; *q; q++) if (*q == '_') *q = '.';
        char *e;
        t.pct = strtod(name + 1, &e);
        if (*e || t.pct <= 0 || t.pct > 100) return invalid(t.expr, "percentile must be p0 < N <= p100", true);
        t.metric = M_PCT;
    }
    else if (!strcmp(name, "mean"))     t.metric = M_MEAN;
    else if (!strcmp(name, "min"))      t.metric = M_MIN;
    else if (!strcmp(name, "max"))      t.metric = M_MAX;
    else if (!strcmp(name, "stdev"))    t.metric = M_STDEV;
    else if (!strcmp(name, "lag"))      t.metric = M_LAG;
    else if (!strcmp(name, "rps"))      t.metric = M_RPS;
    else if (!strcmp(name, "requests")) t.metric = M_REQUESTS;
    else if (!strcmp(name, "errors"))   t.metric = M_ERRORS;
    else if (!strcmp(name, "achieved")) t.metric = M_ACHIEVED;
    else return invalid(t.expr, "unknown metric (p<N>, mean, min, max, stdev, lag, rps, requests, errors, achieved)", true);

    p += strcspn(p, "<>");
    if      (!strncmp(p, "<=", 2)) { t.op = OP_LE; p += 2; }
    else if (!strncmp(p, ">=", 2)) { t.op = OP_GE; p += 2; }
    else if (*p == '<')            { t.op = OP_LT; p += 1; }
    else                           { t.op = OP_GT; p += 1; }
    while (isspace((unsigned char) *p)) p++;

    char *unit;
    double v = strtod(p, &unit);
    if (unit == p || !isfinite(v) || v < 0) return invalid(t.expr, "expected a non-negative number", true);
    while (isspace((unsigned char) *unit)) unit++;

    switch (t.metric) {
        case M_PCT: case M_MEAN: case M_MIN: case M_MAX: case M_STDEV: case M_LAG:
            t.kind = K_TIME;
            if      (!*unit || !strcmp(unit, "ms")) v *= 1000;
            else if (!strcmp(unit, "s"))            v *= 1000000;
            else if (strcmp(unit, "us"))            return invalid(t.expr, "time unit must be us, ms or s", true);
            break;
        case M_RPS: case M_REQUESTS:
            t.kind = K_COUNT;
            if      (!strcmp(unit, "k")) v *= 1e3;
            else if (!strcmp(unit, "M")) v *= 1e6;
            else if (*unit)              return invalid(t.expr, "unit must be k or M", true);
            break;
        case M_ERRORS:
            t.kind = !strcmp(unit, "%") ? K_PCT : K_COUNT;
            if (*unit && t.kind != K_PCT) return invalid(t.expr, "use a count or a percentage", true);
            break;
        case M_ACHIEVED:
            t.kind = K_PCT;
            if (*unit && strcmp(unit, "%")) return invalid(t.expr, "use a percentage of the -R rate", true);
            break;
    }
    t.limit = v;
    list[count++] = t;
    return 0;
}

int threshold_add(const char *spec) {
    char *copy = strdup(spec), *item = copy;   // no strsep: MinGW lacks it
    int rc = 0;
    while (!rc && item) {
        char *comma = strchr(item, ',');
        if (comma) *comma++ = '\0';
        rc = parse_one(item);
        item = comma;
    }
    free(copy);
    return rc;
}

int threshold_count(void) {
    return count;
}

void threshold_reset(void) {
    for (int i = 0; i < count; i++) free(list[i].expr);
    count = 0;
}

bool threshold_needs_rate(void) {
    for (int i = 0; i < count; i++) {
        if (list[i].metric == M_LAG || list[i].metric == M_ACHIEVED) return true;
    }
    return false;
}

static double actual_value(const threshold *t, const run_result *r) {
    struct hdr_histogram *h = r->latency;
    bool lat = h && h->total_count > 0;
    const errors *e = &r->errors;
    double errs = (double) e->connect + e->read + e->write + e->timeout + e->status + e->mismatch + e->reset;
    switch (t->metric) {
        case M_PCT:      return lat ? (double) hdr_value_at_percentile(h, t->pct) : NAN;
        case M_MEAN:     return lat ? hdr_mean(h) : NAN;
        case M_MIN:      return lat ? (double) hdr_min(h) : NAN;
        case M_MAX:      return lat ? (double) hdr_max(h) : NAN;
        case M_STDEV:    return lat ? hdr_stddev(h) : NAN;
        case M_LAG:      return r->rate_mode ? (double) r->lag_max_us : NAN;
        case M_RPS:      return r->rps;
        case M_REQUESTS: return (double) r->requests;
        case M_ACHIEVED: return r->rate_mode ? r->achieved_pct : NAN;
        case M_ERRORS:
            if (t->kind == K_COUNT) return errs;
            // percentage of attempts: responses plus socket-level failures
            double attempts = (double) r->requests + e->connect + e->read + e->write + e->timeout;
            return attempts > 0 ? 100.0 * errs / attempts : 0;
    }
    return NAN;
}

bool thresholds_check(const run_result *r) {
    bool all = true;
    for (int i = 0; i < count; i++) {
        threshold *t = &list[i];
        double a = t->actual = actual_value(t, r);
        switch (t->op) {
            case OP_LT: t->pass = a <  t->limit; break;   // NAN compares false: no data fails
            case OP_LE: t->pass = a <= t->limit; break;
            case OP_GT: t->pass = a >  t->limit; break;
            case OP_GE: t->pass = a >= t->limit; break;
        }
        all = all && t->pass;
    }
    return all;
}

static void format_value(char *buf, size_t len, enum kind kind, double v) {
    if (isnan(v))               snprintf(buf, len, "n/a");
    else if (kind == K_PCT)     snprintf(buf, len, "%.2f%%", v);
    else if (kind == K_COUNT)   snprintf(buf, len, v == floor(v) && v < 1e15 ? "%.0f" : "%.2f", v);
    else if (v < 1000)          snprintf(buf, len, "%.0fus", v);
    else if (v < 1000000)       snprintf(buf, len, "%.2fms", v / 1000);
    else                        snprintf(buf, len, "%.2fs", v / 1000000);
}

void thresholds_print(FILE *out) {
    if (!count) return;
    int passed = 0;
    for (int i = 0; i < count; i++) passed += list[i].pass;
    fprintf(out, "Thresholds: %d passed, %d failed\n", passed, count - passed);
    for (int i = 0; i < count; i++) {
        char actual[32];
        format_value(actual, sizeof(actual), list[i].kind, list[i].actual);
        fprintf(out, "  %s  %-24s %s\n", list[i].pass ? "PASS" : "FAIL", list[i].expr, actual);
    }
}

static void json_str(FILE *out, const char *s) {
    fputc('"', out);
    for (; *s; s++) {
        unsigned char ch = (unsigned char) *s;
        if (ch == '"' || ch == '\\') fprintf(out, "\\%c", ch);
        else if (ch < 0x20)          fprintf(out, "\\u%04x", ch);
        else                         fputc(ch, out);
    }
    fputc('"', out);
}

void thresholds_json(FILE *out) {
    bool all = true;
    for (int i = 0; i < count; i++) all = all && list[i].pass;
    fprintf(out, ",\"thresholds\":{\"passed\":%s,\"results\":[", all ? "true" : "false");
    for (int i = 0; i < count; i++) {
        threshold *t = &list[i];
        fprintf(out, "%s{\"expr\":", i ? "," : "");
        json_str(out, t->expr);
        fprintf(out, ",\"pass\":%s,\"actual\":", t->pass ? "true" : "false");
        if (isnan(t->actual)) fprintf(out, "null");
        else                  fprintf(out, "%.2f", t->actual);
        fprintf(out, ",\"limit\":%.2f}", t->limit);
    }
    fprintf(out, "]}");
}
