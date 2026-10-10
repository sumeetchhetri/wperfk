#ifndef HREQ_H
#define HREQ_H

// HTTP/1.1 request text (wrk.format(), --targets, a static request) converted
// to HTTP/2 and HTTP/3 field lists. Pure: no protocol library needed.

#include <stddef.h>

typedef struct {
    const char *name, *value;   // name lowercased; pseudo-headers first
    size_t namelen, valuelen;
} hreq_field;

typedef struct {
    hreq_field *fields;
    size_t      nfields;
    const char *body;
    size_t      body_len;
} hreq;

// One or more pipelined requests in one allocation. Streams that still send a
// body hold a reference (refs); the last hreq_unref frees it.
typedef struct {
    int    refs;
    size_t n;
    hreq   r[];
} hreq_set;

// scheme: ":scheme" of every request; authority: ":authority" when a request
// has no Host header (and no absolute-form target). NULL on a malformed
// request, with *err set to a static message.
hreq_set *hreq_parse(const char *buf, size_t len, const char *scheme,
                     const char *authority, const char **err);
void hreq_unref(hreq_set *);

#endif /* HREQ_H */
