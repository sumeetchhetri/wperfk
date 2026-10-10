// HTTP/1.1 request text -> HTTP/2 / HTTP/3 field lists (see hreq.h).
// llhttp parses the text (the same parser that checks request() output), so
// whatever an HTTP/1.1 run accepts converts the same way.

#include <ctype.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "hreq.h"
#include "llhttp.h"

typedef struct { size_t off, len; } span;   // into the arena: it moves while growing
typedef struct { span name, value; } pair;
typedef struct { span method, url, body; size_t first, npairs; } req;

typedef struct {
    char  *arena;  size_t used, cap;
    pair  *pairs;  size_t npairs, cap_pairs;
    req   *reqs;   size_t nreqs, cap_reqs;
    enum { P_NONE, P_URL, P_FIELD, P_VALUE, P_BODY } last;   // the span the next data extends
    span   url, body;
    size_t first;
    bool   in_message, oom;
} pstate;

static bool grow(void **p, size_t *cap, size_t need, size_t size) {
    if (need <= *cap) return true;
    size_t n = *cap ? *cap : 16;
    while (n < need) n *= 2;
    void *q = realloc(*p, n * size);
    if (!q) return false;
    *p = q;
    *cap = n;
    return true;
}

static span append(pstate *st, const char *at, size_t len) {
    span s = { st->used, 0 };
    if (!grow((void **) &st->arena, &st->cap, st->used + len + 1, 1)) {
        st->oom = true;
        return s;
    }
    memcpy(st->arena + st->used, at, len);
    st->used += len;
    s.len = len;
    return s;
}

// Extend *s when it is the newest span (the callback continued it), else start it.
static int extend(llhttp_t *p, span *s, int kind, const char *at, size_t len) {
    pstate *st = p->data;
    if (st->last == kind) {
        s->len += append(st, at, len).len;
    } else {
        *s = append(st, at, len);
        st->last = kind;
    }
    return st->oom ? -1 : 0;
}

static int on_begin(llhttp_t *p) {
    pstate *st = p->data;
    st->in_message = true;
    st->last  = P_NONE;
    st->url   = (span) { 0, 0 };
    st->body  = (span) { 0, 0 };
    st->first = st->npairs;
    return 0;
}

static int on_url(llhttp_t *p, const char *at, size_t len) {
    return extend(p, &((pstate *) p->data)->url, P_URL, at, len);
}

static int on_field(llhttp_t *p, const char *at, size_t len) {
    pstate *st = p->data;
    if (st->last != P_FIELD) {
        if (!grow((void **) &st->pairs, &st->cap_pairs, st->npairs + 1, sizeof(pair))) return -1;
        st->pairs[st->npairs++] = (pair) { { 0, 0 }, { 0, 0 } };
    }
    return extend(p, &st->pairs[st->npairs - 1].name, P_FIELD, at, len);
}

static int on_value(llhttp_t *p, const char *at, size_t len) {
    pstate *st = p->data;
    return extend(p, &st->pairs[st->npairs - 1].value, P_VALUE, at, len);
}

static int on_body(llhttp_t *p, const char *at, size_t len) {
    return extend(p, &((pstate *) p->data)->body, P_BODY, at, len);
}

static int on_complete(llhttp_t *p) {
    pstate *st = p->data;
    const char *m = llhttp_method_name((llhttp_method_t) llhttp_get_method(p));
    span method = append(st, m, strlen(m));
    if (st->oom || !grow((void **) &st->reqs, &st->cap_reqs, st->nreqs + 1, sizeof(req))) return -1;
    st->reqs[st->nreqs++] = (req) { method, st->url, st->body, st->first, st->npairs - st->first };
    st->in_message = false;
    st->last = P_NONE;
    return 0;
}

static bool is(const char *s, size_t len, const char *lit) {
    return len == strlen(lit) && !strncasecmp(s, lit, len);
}

// Connection-specific fields: not allowed in HTTP/2 and HTTP/3 (RFC 9113 8.2.2).
static bool hop_by_hop(const char *n, size_t len, const char *v, size_t vlen) {
    return is(n, len, "connection") || is(n, len, "keep-alive") || is(n, len, "proxy-connection") ||
           is(n, len, "transfer-encoding") || is(n, len, "upgrade") || is(n, len, "http2-settings") ||
           (is(n, len, "te") && !is(v, vlen, "trailers"));
}

static void set(hreq_field *f, const char *name, const char *value, size_t valuelen) {
    *f = (hreq_field) { name, value, strlen(name), valuelen };
}

hreq_set *hreq_parse(const char *buf, size_t len, const char *scheme,
                     const char *authority, const char **err) {
    llhttp_settings_t settings;
    llhttp_t parser;
    pstate st = { 0 };
    hreq_set *set_out = NULL;

    llhttp_settings_init(&settings);
    settings.on_message_begin    = on_begin;
    settings.on_url              = on_url;
    settings.on_header_field     = on_field;
    settings.on_header_value     = on_value;
    settings.on_body             = on_body;
    settings.on_message_complete = on_complete;
    llhttp_init(&parser, HTTP_REQUEST, &settings);
    llhttp_set_lenient_keep_alive(&parser, 1);   // "Connection: close" is dropped: parse on
    parser.data = &st;

    *err = NULL;
    llhttp_errno_t rc = llhttp_execute(&parser, buf, len);
    if (st.oom)                          *err = "out of memory";
    else if (rc == HPE_PAUSED_UPGRADE)   *err = "upgrade and CONNECT requests are not supported";
    else if (rc != HPE_OK)               *err = llhttp_get_error_reason(&parser);
    else if (st.in_message || !st.nreqs) *err = "incomplete request";
    if (*err) goto done;

    size_t alen = strlen(authority);
    span def_auth = append(&st, authority, alen);
    if (st.oom) { *err = "out of memory"; goto done; }

    // Lowercase names and trim trailing whitespace off values, in place.
    for (size_t i = 0; i < st.npairs; i++) {
        char *n = st.arena + st.pairs[i].name.off;
        for (size_t k = 0; k < st.pairs[i].name.len; k++) n[k] = (char) tolower((unsigned char) n[k]);
        span *v = &st.pairs[i].value;
        while (v->len && (st.arena[v->off + v->len - 1] == ' ' || st.arena[v->off + v->len - 1] == '\t')) v->len--;
    }

    size_t nfields = 0;
    for (size_t i = 0; i < st.nreqs; i++) nfields += 4 + st.reqs[i].npairs;
    size_t head = sizeof(hreq_set) + st.nreqs * sizeof(hreq);
    head = (head + sizeof(void *) - 1) / sizeof(void *) * sizeof(void *);
    set_out = malloc(head + nfields * sizeof(hreq_field) + st.used);
    if (!set_out) { *err = "out of memory"; goto done; }
    hreq_field *f = (hreq_field *) ((char *) set_out + head);
    char *a = (char *) f + nfields * sizeof(hreq_field);
    memcpy(a, st.arena, st.used);
    set_out->refs = 1;
    set_out->n    = st.nreqs;

    for (size_t i = 0; i < st.nreqs; i++) {
        req *r = &st.reqs[i];
        hreq *h = &set_out->r[i];
        const char *url = a + r->url.off, *auth = NULL;
        size_t ulen = r->url.len, auth_len = 0;

        // absolute-form target: scheme://authority/path
        const char *sep = ulen > 3 ? memchr(url, ':', ulen) : NULL;
        if (sep && sep + 3 <= url + ulen && !memcmp(sep, "://", 3)) {
            const char *as = sep + 3, *end = url + ulen, *pe = as;
            while (pe < end && *pe != '/' && *pe != '?') pe++;
            auth = as;
            auth_len = (size_t) (pe - as);
            url  = pe < end ? pe : "/";
            ulen = pe < end ? (size_t) (end - pe) : 1;
            if (*url == '?') { url = "/"; ulen = 1; }   // keep it simple: "/?q" is rare
        }

        h->fields = f;
        set(f++, ":method", a + r->method.off, r->method.len);
        set(f++, ":scheme", scheme, strlen(scheme));
        hreq_field *af = f++;
        set(f++, ":path", ulen ? url : "/", ulen ? ulen : 1);
        for (size_t k = 0; k < r->npairs; k++) {
            pair *p = &st.pairs[r->first + k];
            const char *n = a + p->name.off, *v = a + p->value.off;
            if (is(n, p->name.len, "host")) {
                if (!auth) { auth = v; auth_len = p->value.len; }
                continue;
            }
            if (hop_by_hop(n, p->name.len, v, p->value.len)) continue;
            *f++ = (hreq_field) { n, v, p->name.len, p->value.len };
        }
        if (!auth) { auth = a + def_auth.off; auth_len = alen; }
        set(af, ":authority", auth, auth_len);
        h->nfields  = (size_t) (f - h->fields);
        h->body     = r->body.len ? a + r->body.off : NULL;
        h->body_len = r->body.len;
    }

  done:
    free(st.arena);
    free(st.pairs);
    free(st.reqs);
    return *err ? NULL : set_out;
}

void hreq_unref(hreq_set *s) {
    if (s && --s->refs == 0) free(s);
}
