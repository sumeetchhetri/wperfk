// --interval-out records and the line reader of `wperfk merge --intervals`.
// The reader is a small strict JSON parser: lines come from user files (and are
// fuzzed), keys may come in any order, and unknown keys are skipped, so a line
// re-serialised by another tool, or written by a later wperfk, still merges.

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "intervals.h"

#define MAX_DEPTH 32

int iv_scan_interval(const char *s, uint64_t *us) {
    char *end;
    double v = strtod(s, &end), scale;
    if (end == s || !isfinite(v) || v <= 0) return -1;
    if      (!strcmp(end, "ms"))               scale = 1e3;
    else if (!strcmp(end, "s") || !*end)       scale = 1e6;
    else if (!strcmp(end, "m"))                scale = 60e6;
    else return -1;
    double t = v * scale;
    if (!(t >= IV_MIN_US && t <= IV_MAX_US)) return -1;
    *us = (uint64_t) (t + 0.5);
    return 0;
}

void iv_record_clear(iv_record *r) {
    struct hdr_histogram *h = r->latency, *u = r->u_latency;
    if (h) hdr_reset(h);
    if (u) hdr_reset(u);
    memset(r, 0, sizeof(*r));
    r->stage     = -1;
    r->latency   = h;
    r->u_latency = u;
}

void iv_record_free(iv_record *r) {
    free(r->latency);     // one block each: see hdr_init
    free(r->u_latency);
    r->latency = r->u_latency = NULL;
}

static int hist_add(struct hdr_histogram **dst, struct hdr_histogram **src) {
    struct hdr_histogram *s = *src, *d = *dst;
    if (!s || !s->total_count) return 0;
    if (!d || !d->total_count) {   // nothing to add to: take src's
        *dst = s;
        *src = d;
        if (d) hdr_reset(d);
        return 0;
    }
    if (s->total_count > HIST_MAX_TOTAL - d->total_count) return -1;
    for (int i = 0; i < d->counts_len && i < s->counts_len; i++) d->counts[i] += s->counts[i];
    d->total_count += s->total_count;
    return 0;
}

int iv_record_add(iv_record *dst, iv_record *src) {
    if (hist_add(&dst->latency, &src->latency) || hist_add(&dst->u_latency, &src->u_latency)) return -1;
    if (dst->nodes) {
        dst->start_us = src->start_us < dst->start_us ? src->start_us : dst->start_us;
        dst->end_us   = src->end_us   > dst->end_us   ? src->end_us   : dst->end_us;
    } else {
        dst->start_us = src->start_us;
        dst->end_us   = src->end_us;
    }
    if (dst->stage < 0) dst->stage = src->stage;
    dst->nodes    += src->nodes;
    dst->requests += src->requests;
    dst->bytes    += src->bytes;
    dst->has_u     = dst->has_u || src->has_u;
    dst->errors.connect  += src->errors.connect;
    dst->errors.read     += src->errors.read;
    dst->errors.write    += src->errors.write;
    dst->errors.timeout  += src->errors.timeout;
    dst->errors.status   += src->errors.status;
    dst->errors.mismatch += src->errors.mismatch;
    for (int s = 0; s < 600; s++) dst->status[s] += src->status[s];
    return 0;
}

// ---------------------------------------------------------------------------
// The parser. Every function returns false on a syntax error, with j->err set.

typedef struct {
    const char *p, *err;
    int depth;
} jp;

typedef bool (*field_fn)(jp *, const char *key, void *ctx);

static bool fail(jp *j, const char *why) {
    if (!j->err) j->err = why;
    return false;
}

static void ws(jp *j) {
    while (*j->p == ' ' || *j->p == '\t' || *j->p == '\n' || *j->p == '\r') j->p++;
}

static bool lit(jp *j, char c) {
    ws(j);
    if (*j->p != c) return false;
    j->p++;
    return true;
}

static bool is_digit(char c) { return c >= '0' && c <= '9'; }
static bool is_hex(char c)   { return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

// A string; up to n-1 bytes go to buf (escapes as '?': no key of ours has one).
// A longer string leaves buf empty, so it matches no key.
static bool str(jp *j, char *buf, size_t n) {
    size_t k = 0;
    bool fits = true;
    ws(j);
    if (*j->p != '"') return fail(j, "expected a string");
    j->p++;
    for (;;) {
        unsigned char c = (unsigned char) *j->p;
        if (!c)       return fail(j, "unterminated string");
        if (c < 0x20) return fail(j, "control character in a string");
        j->p++;
        if (c == '"') break;
        if (c == '\\') {
            char e = *j->p;
            if (e == 'u') {
                for (int i = 1; i <= 4; i++) if (!is_hex(j->p[i])) return fail(j, "bad \\u escape");
                j->p += 5;
            } else if (e && strchr("\"\\/bfnrt", e)) {
                j->p++;
            } else {
                return fail(j, "bad escape");
            }
            c = '?';
        }
        if (k + 1 < n) buf[k++] = (char) c;
        else fits = false;
    }
    if (n) buf[fits ? k : 0] = '\0';
    return true;
}

// A number. *v: its value when it is a whole number that fits int64, else -1.
static bool num(jp *j, int64_t *v) {
    ws(j);
    const char *s = j->p;
    bool neg = *s == '-', whole = true;
    uint64_t n = 0;
    if (neg) s++;
    if (!is_digit(*s)) return fail(j, "expected a value");
    if (*s == '0') {
        s++;
    } else {
        for (; is_digit(*s); s++) {
            unsigned d = (unsigned) (*s - '0');
            if (n > ((uint64_t) INT64_MAX - d) / 10) whole = false;
            else n = n * 10 + d;
        }
    }
    if (*s == '.') {
        if (!is_digit(*++s)) return fail(j, "bad number");
        while (is_digit(*s)) s++;
        whole = false;
    }
    if (*s == 'e' || *s == 'E') {
        s++;
        if (*s == '+' || *s == '-') s++;
        if (!is_digit(*s)) return fail(j, "bad number");
        while (is_digit(*s)) s++;
        whole = false;
    }
    j->p = s;
    *v = whole && !neg ? (int64_t) n : -1;
    return true;
}

static bool u64(jp *j, uint64_t *out) {
    int64_t v;
    if (!num(j, &v)) return false;
    if (v < 0) return fail(j, "expected a whole number >= 0");
    *out = (uint64_t) v;
    return true;
}

static bool null(jp *j) {
    ws(j);
    if (strncmp(j->p, "null", 4)) return false;
    j->p += 4;
    return true;
}

static bool skip(jp *j);

static bool object(jp *j, field_fn f, void *ctx) {
    if (!lit(j, '{')) return fail(j, "expected an object");
    if (++j->depth > MAX_DEPTH) return fail(j, "nested too deeply");
    if (!lit(j, '}')) {
        do {
            char key[32];
            if (!str(j, key, sizeof(key))) return false;
            if (!lit(j, ':')) return fail(j, "expected ':'");
            if (!f(j, key, ctx)) return false;
        } while (lit(j, ','));
        if (!lit(j, '}')) return fail(j, "expected ',' or '}'");
    }
    j->depth--;
    return true;
}

static bool skip_field(jp *j, const char *key, void *ctx) {
    return skip(j);
}

static bool skip(jp *j) {
    ws(j);
    const char *p = j->p;
    if (*p == '{') return object(j, skip_field, NULL);
    if (*p == '[') {
        j->p++;
        if (++j->depth > MAX_DEPTH) return fail(j, "nested too deeply");
        if (!lit(j, ']')) {
            do { if (!skip(j)) return false; } while (lit(j, ','));
            if (!lit(j, ']')) return fail(j, "expected ',' or ']'");
        }
        j->depth--;
        return true;
    }
    if (*p == '"') return str(j, NULL, 0);
    if (!strncmp(p, "true", 4))  { j->p += 4; return true; }
    if (!strncmp(p, "false", 5)) { j->p += 5; return true; }
    if (null(j)) return true;
    int64_t v;
    return num(j, &v);
}

static bool errors_field(jp *j, const char *key, void *ctx) {
    errors *e = ctx;
    static const char *names[] = { "connect", "read", "write", "timeout", "status", "mismatch" };
    uint32_t *slot[] = { &e->connect, &e->read, &e->write, &e->timeout, &e->status, &e->mismatch };
    for (int i = 0; i < 6; i++) {
        if (strcmp(key, names[i])) continue;
        uint64_t v;
        if (!u64(j, &v)) return false;
        if (v > UINT32_MAX) return fail(j, "error count out of range");
        *slot[i] = (uint32_t) v;
        return true;
    }
    return skip(j);   // "total" is recomputed
}

static bool status_field(jp *j, const char *key, void *ctx) {
    uint64_t *status = ctx, v;
    int code = 0;
    for (const char *k = key; *k; k++) {
        if (!is_digit(*k) || code > 599) return fail(j, "bad status code");
        code = code * 10 + (*k - '0');
    }
    if (code < 1 || code > 599) return fail(j, "bad status code");
    if (!u64(j, &v)) return false;
    status[code] += v;
    return true;
}

typedef struct {
    struct hdr_histogram **h;
    const struct hdr_histogram *shape;
    int64_t lowest, highest, sigfigs;
} hist_ctx;

static bool hist_counts(jp *j, hist_ctx *c) {
    if (!lit(j, '[')) return fail(j, "counts: expected an array");
    if (lit(j, ']')) return true;
    do {
        uint64_t idx, n;
        if (!lit(j, '[') || !u64(j, &idx) || !lit(j, ',') || !u64(j, &n) || !lit(j, ']')) {
            return fail(j, "counts: expected [index, count] pairs");
        }
        if (idx >= (uint64_t) c->shape->counts_len) return fail(j, "histogram index out of range");
        if (!*c->h) {
            hdr_init(c->shape->lowest_trackable_value, c->shape->highest_trackable_value,
                     (int) c->shape->significant_figures, c->h);
            if (!*c->h) return fail(j, "out of memory");
        }
        struct hdr_histogram *h = *c->h;
        // The cap of `wperfk-hist 1` files: HdrHistogram's percentile maths breaks near 2^50.
        if (n > (uint64_t) (HIST_MAX_TOTAL - h->total_count)) return fail(j, "histogram count too large");
        h->counts[idx] += (int64_t) n;
        h->total_count += (int64_t) n;
    } while (lit(j, ','));
    if (!lit(j, ']')) return fail(j, "counts: expected ',' or ']'");
    return true;
}

static bool hist_field(jp *j, const char *key, void *ctx) {
    hist_ctx *c = ctx;
    int64_t *slot = !strcmp(key, "lowest") ? &c->lowest : !strcmp(key, "highest") ? &c->highest
                  : !strcmp(key, "sigfigs") ? &c->sigfigs : NULL;
    if (slot) {
        if (!num(j, slot)) return false;
        if (*slot < 0) return fail(j, "bad histogram parameter");
        return true;
    }
    if (!strcmp(key, "counts")) return hist_counts(j, c);
    return skip(j);   // "count" and anything newer
}

static bool latency_field(jp *j, const char *key, void *ctx) {
    hist_ctx *c = ctx;
    if (strcmp(key, "hist")) return skip(j);   // the summary is recomputed
    c->lowest = c->highest = c->sigfigs = -1;
    if (!object(j, hist_field, c)) return false;
    const struct hdr_histogram *s = c->shape;
    if (c->lowest != s->lowest_trackable_value || c->highest != s->highest_trackable_value ||
        c->sigfigs != s->significant_figures) {
        return fail(j, "incompatible histogram (lowest, highest or sigfigs)");
    }
    return true;
}

typedef struct {
    iv_record *r;
    const struct hdr_histogram *shape;
    bool have_index;
} line_ctx;

static bool line_field(jp *j, const char *key, void *ctx) {
    line_ctx *c = ctx;
    iv_record *r = c->r;
    if (!strcmp(key, "interval")) {
        uint64_t v;
        if (!u64(j, &v)) return false;
        r->index = (int64_t) v;
        c->have_index = true;
        return true;
    }
    if (!strcmp(key, "start_us")) return u64(j, &r->start_us);
    if (!strcmp(key, "end_us"))   return u64(j, &r->end_us);
    if (!strcmp(key, "nodes"))    return u64(j, &r->nodes);
    if (!strcmp(key, "requests")) return u64(j, &r->requests);
    if (!strcmp(key, "bytes"))    return u64(j, &r->bytes);
    if (!strcmp(key, "errors"))   return object(j, errors_field, &r->errors);
    if (!strcmp(key, "status_codes")) return object(j, status_field, r->status);
    if (!strcmp(key, "stage")) {
        if (null(j)) { r->stage = -1; return true; }
        uint64_t v;
        if (!u64(j, &v)) return false;
        if (v > 1000000) return fail(j, "bad stage");
        r->stage = (int) v;
        return true;
    }
    bool u = !strcmp(key, "latency_uncorrected");
    if (u || !strcmp(key, "latency")) {
        if (null(j)) return true;
        hist_ctx h = { .h = u ? &r->u_latency : &r->latency, .shape = c->shape };
        if (u) r->has_u = true;
        return object(j, latency_field, &h);
    }
    return skip(j);
}

int iv_parse_line(const char *line, iv_record *r, const struct hdr_histogram *shape, const char **err) {
    iv_record_clear(r);
    r->nodes = 1;   // lines without "nodes" are one node's
    jp j = { .p = line };
    line_ctx c = { .r = r, .shape = shape };
    bool ok = object(&j, line_field, &c);
    if (ok) {
        ws(&j);
        if (*j.p) ok = fail(&j, "data after the object");
        else if (!c.have_index) ok = fail(&j, "no \"interval\"");
    }
    *err = j.err;
    return ok ? 0 : -1;
}
