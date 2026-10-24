#ifndef H3_H
#define H3_H

// HTTP/3 over ngtcp2 (QUIC, OpenSSL >= 3.5 TLS) and nghttp3: one QUIC
// connection per connection, on its own connected UDP socket. Built only with
// HAVE_HTTP3; otherwise h3_init() fails and nothing else is called.

#include <stdint.h>
#include <openssl/ssl.h>
#include "wrk.h"

int      h3_init(SSL_CTX *, bool verify);          // 0: ok; -1: not built with HTTP/3
int      h3_open(connection *, const char *host);  // c->fd: a connected UDP socket
void     h3_free(connection *);                    // sends CONNECTION_CLOSE; no callbacks
int64_t  h3_submit(connection *, stream *);        // stream id, < 0: error
int      h3_flush(connection *);                   // write packets, arm the timer; < 0: failed
uint64_t h3_max_streams(connection *);             // in flight + more the server allows now
int      h3_done(connection *);                    // closing or draining

#endif /* H3_H */
