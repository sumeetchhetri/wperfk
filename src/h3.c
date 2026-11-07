// HTTP/3 client glue: ngtcp2 for QUIC (TLS by OpenSSL >= 3.5 through
// ngtcp2_crypto_ossl) and nghttp3 for HTTP/3, driven from the ae loop: a
// connected UDP socket per connection, QUIC timers as ae microsecond timers.
// Callbacks only count and free streams (mux_stream_closed); connections are
// closed or replaced from the event handlers, never inside the libraries.

#include <string.h>

#include "h3.h"

#ifndef HAVE_HTTP3

int      h3_init(SSL_CTX *ctx, bool verify)          { (void) ctx; (void) verify; return -1; }
int      h3_open(connection *c, const char *host)    { (void) c; (void) host; return -1; }
void     h3_free(connection *c)                      { (void) c; }
int64_t  h3_submit(connection *c, stream *s)         { (void) c; (void) s; return -1; }
int      h3_flush(connection *c)                     { (void) c; return -1; }
uint64_t h3_max_streams(connection *c)               { (void) c; return 0; }
int      h3_done(connection *c)                      { (void) c; return 1; }

#else

#include <ngtcp2/ngtcp2.h>
#include <ngtcp2/ngtcp2_crypto.h>
#include <ngtcp2/ngtcp2_crypto_ossl.h>
#include <nghttp3/nghttp3.h>
#include <openssl/rand.h>
#include <openssl/x509v3.h>
#include <time.h>

#include "mux.h"
#include "script.h"
#include "zmalloc.h"

#define H3_PKT_SIZE          1452                   // QUIC packet (UDP payload) size; no PMTU discovery
#define H3_HANDSHAKE_TIMEOUT (10 * NGTCP2_SECONDS)
#define H3_IDLE_TIMEOUT      (30 * NGTCP2_SECONDS)
#define H3_STREAM_WINDOW     (1 << 24)             // flow control must not throttle a load test
#define H3_CONN_WINDOW       (1 << 30)
#define H3_READ_BATCH        64                     // datagrams per readable event

typedef struct {
    connection *c;
    ngtcp2_crypto_conn_ref ref;
    ngtcp2_crypto_ossl_ctx *octx;
    SSL          *ssl;
    ngtcp2_conn  *q;
    nghttp3_conn *h;            // after the handshake
    bool          handshake;    // completed
    struct sockaddr_storage local, remote;
    socklen_t     local_len, remote_len;
    long long     timer_id;     // the earliest timer armed (-1: none), due at timer_at (us)
    uint64_t      timer_at;
    size_t        pending;      // pkt holds a packet the socket could not take yet
    uint8_t       pkt[H3_PKT_SIZE];
} h3conn;

static SSL_CTX *h3_ctx;
static bool     h3_verify;

static uint64_t now_ns(void) {   // the clock of wrk.c's time_us()
#ifdef _WIN32
    LARGE_INTEGER count, freq;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&count);
    return (uint64_t) (count.QuadPart / freq.QuadPart) * 1000000000 +
           (uint64_t) (count.QuadPart % freq.QuadPart) * 1000000000 / freq.QuadPart;
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t) t.tv_sec * 1000000000 + (uint64_t) t.tv_nsec;
#endif
}

// --- nghttp3: HTTP/3 on the QUIC streams --------------------------------

static void consumed(h3conn *h, int64_t id, size_t n) {
    ngtcp2_conn_extend_max_stream_offset(h->q, id, n);
    ngtcp2_conn_extend_max_offset(h->q, n);
}

static int h_header(nghttp3_conn *hc, int64_t id, int32_t token, nghttp3_rcbuf *name,
                    nghttp3_rcbuf *value, uint8_t flags, void *user, void *su) {
    (void) hc; (void) id; (void) flags; (void) user;
    stream *s = su;
    if (!s) return 0;
    nghttp3_vec n = nghttp3_rcbuf_get_buf(name), v = nghttp3_rcbuf_get_buf(value);
    if (token == NGHTTP3_QPACK_TOKEN__STATUS) {
        int status = 0;
        for (size_t i = 0; i < v.len && i < 3; i++) status = status * 10 + (v.base[i] - '0');
        s->interim = status < 200;           // 1xx: a final response follows
        if (!s->interim) s->status = status;
        return 0;
    }
    if (s->interim || !mux_want_headers || (n.len && n.base[0] == ':')) return 0;
    buffer_append(&s->headers, (const char *) n.base, n.len);
    buffer_append(&s->headers, "", 1);
    buffer_append(&s->headers, (const char *) v.base, v.len);
    buffer_append(&s->headers, "", 1);
    return 0;
}

static int h_data(nghttp3_conn *hc, int64_t id, const uint8_t *data, size_t len, void *user, void *su) {
    (void) hc;
    stream *s = su;
    if (s && mux_want_body) buffer_append(&s->body, (const char *) data, len);
    consumed(user, id, len);
    return 0;
}

static int h_deferred(nghttp3_conn *hc, int64_t id, size_t n, void *user, void *su) {
    (void) hc; (void) su;
    consumed(user, id, n);
    return 0;
}

// The response is complete: its latency ends here. The QUIC stream closes only
// once the server has acknowledged the request too, which can take a while
// (its ACK delay): free the slot now, and keep the request (nghttp3 may still
// retransmit its body) in s->retired until the stream closes.
static int h_end_stream(nghttp3_conn *hc, int64_t id, void *user, void *su) {
    h3conn *h = user;
    stream *s = su;
    if (!s) return 0;
    s->done_at = now_ns() / 1000;
    if (s->retired || s->body_off != s->r->body_len) return 0;   // then at h_stream_close
    s->retired    = s->req;
    s->retired_id = id;
    s->req->refs++;
    nghttp3_conn_set_stream_user_data(hc, id, NULL);
    ngtcp2_conn_set_stream_user_data(h->q, id, NULL);
    mux_stream_closed(h->c, s, s->status ? MUX_DONE : MUX_ERROR);
    return 0;
}

static void retire(connection *c, int64_t id) {
    for (uint64_t i = 0; i < mux_slots; i++) {
        stream *s = &c->streams[i];
        if (s->retired && (id < 0 || s->retired_id == id)) {
            hreq_unref(s->retired);
            s->retired = NULL;
        }
    }
}

static int h_stream_close(nghttp3_conn *hc, int64_t id, uint64_t code, void *user, void *su) {
    (void) hc;
    h3conn *h = user;
    stream *s = su;
    if (!s) return 0;
    int how;
    if (code == NGHTTP3_H3_NO_ERROR && s->status && s->done_at) how = MUX_DONE;
    else if (s->rejected && h->c->goaway)                       how = MUX_REFUSED;   // GOAWAY: sent again
    else if (s->reset)                                          how = MUX_RESET;
    else                                                        how = MUX_ERROR;
    ngtcp2_conn_set_stream_user_data(h->q, id, NULL);
    mux_stream_closed(h->c, s, how);
    return 0;
}

static int h_reset_stream(nghttp3_conn *hc, int64_t id, uint64_t code, void *user, void *su) {
    (void) hc; (void) su;
    h3conn *h = user;
    return ngtcp2_conn_shutdown_stream_write(h->q, 0, id, code) ? NGHTTP3_ERR_CALLBACK_FAILURE : 0;
}

static int h_stop_sending(nghttp3_conn *hc, int64_t id, uint64_t code, void *user, void *su) {
    (void) hc; (void) su;
    h3conn *h = user;
    return ngtcp2_conn_shutdown_stream_read(h->q, 0, id, code) ? NGHTTP3_ERR_CALLBACK_FAILURE : 0;
}

// GOAWAY: requests from stream id on will not be processed. Cancel them (not
// errors: they are sent again), finish the rest, then reconnect.
static int h_shutdown(nghttp3_conn *hc, int64_t id, void *user) {
    h3conn *h = user;
    connection *c = h->c;
    mux_goaway(c, false);
    for (uint64_t i = 0; i < mux_slots; i++) {
        stream *s = &c->streams[i];
        if (s->id < 0 || s->id < id) continue;
        nghttp3_conn_set_stream_user_data(hc, s->id, NULL);
        ngtcp2_conn_set_stream_user_data(h->q, s->id, NULL);
        ngtcp2_conn_shutdown_stream(h->q, 0, s->id, NGHTTP3_H3_REQUEST_CANCELLED);
        mux_stream_closed(c, s, MUX_REFUSED);
    }
    return 0;
}

static nghttp3_ssize h_read_body(nghttp3_conn *hc, int64_t id, nghttp3_vec *vec, size_t veccnt,
                                 uint32_t *flags, void *user, void *su) {
    (void) hc; (void) id; (void) veccnt; (void) user;
    stream *s = su;   // the body lives in s->req until the stream closes
    vec[0].base = (uint8_t *) s->r->body + s->body_off;
    vec[0].len  = s->r->body_len - s->body_off;
    s->body_off = s->r->body_len;
    *flags |= NGHTTP3_DATA_FLAG_EOF;
    return 1;
}

static const nghttp3_callbacks h3_callbacks = {
    .stream_close     = h_stream_close,
    .recv_data        = h_data,
    .deferred_consume = h_deferred,
    .recv_header      = h_header,
    .recv_trailer     = h_header,   // trailers join the headers (gRPC's grpc-status)
    .stop_sending     = h_stop_sending,
    .end_stream       = h_end_stream,
    .reset_stream     = h_reset_stream,
    .shutdown         = h_shutdown,
};

// --- ngtcp2: QUIC ---------------------------------------------------------

static void q_rand(uint8_t *dest, size_t len, const ngtcp2_rand_ctx *ctx) {
    (void) ctx;
    if (RAND_bytes(dest, (int) len) != 1) memset(dest, 0, len);
}

static int q_new_cid(ngtcp2_conn *q, ngtcp2_cid *cid, ngtcp2_stateless_reset_token *token,
                     size_t cidlen, void *user) {
    (void) q; (void) user;
    if (RAND_bytes(cid->data, (int) cidlen) != 1 ||
        RAND_bytes(token->data, (int) sizeof(token->data)) != 1) return NGTCP2_ERR_CALLBACK_FAILURE;
    cid->datalen = cidlen;
    return 0;
}

static int q_handshake(ngtcp2_conn *q, void *user) {
    h3conn *h = user;
    nghttp3_settings settings;
    int64_t ctrl, enc, dec;
    nghttp3_settings_default(&settings);
    if (nghttp3_conn_client_new(&h->h, &h3_callbacks, &settings, NULL, h) ||
        ngtcp2_conn_open_uni_stream(q, &ctrl, NULL) || nghttp3_conn_bind_control_stream(h->h, ctrl) ||
        ngtcp2_conn_open_uni_stream(q, &enc, NULL) || ngtcp2_conn_open_uni_stream(q, &dec, NULL) ||
        nghttp3_conn_bind_qpack_streams(h->h, enc, dec)) return NGTCP2_ERR_CALLBACK_FAILURE;
    h->handshake = true;
    mux_up(h->c);
    return 0;
}

static int q_stream_data(ngtcp2_conn *q, uint32_t flags, int64_t id, uint64_t offset,
                         const uint8_t *data, size_t len, void *user, void *su) {
    (void) offset; (void) su;
    h3conn *h = user;
    if (!h->h) return NGTCP2_ERR_CALLBACK_FAILURE;
    nghttp3_ssize n = nghttp3_conn_read_stream2(h->h, id, data, len,
                                                flags & NGTCP2_STREAM_DATA_FLAG_FIN, now_ns());
    if (n < 0) return NGTCP2_ERR_CALLBACK_FAILURE;
    ngtcp2_conn_extend_max_stream_offset(q, id, (uint64_t) n);
    ngtcp2_conn_extend_max_offset(q, (uint64_t) n);
    return 0;
}

static int q_acked(ngtcp2_conn *q, int64_t id, uint64_t offset, uint64_t len, void *user, void *su) {
    (void) q; (void) offset; (void) su;
    h3conn *h = user;
    return h->h && nghttp3_conn_add_ack_offset(h->h, id, len) ? NGTCP2_ERR_CALLBACK_FAILURE : 0;
}

static int q_stream_close(ngtcp2_conn *q, uint32_t flags, int64_t id, uint64_t code, void *user, void *su) {
    (void) q; (void) su;
    h3conn *h = user;
    if (!(flags & NGTCP2_STREAM_CLOSE_FLAG_APP_ERROR_CODE_SET)) code = NGHTTP3_H3_NO_ERROR;
    retire(h->c, id);
    if (!h->h) return 0;
    int rv = nghttp3_conn_close_stream(h->h, id, code);   // -> h_stream_close
    return rv && rv != NGHTTP3_ERR_STREAM_NOT_FOUND ? NGTCP2_ERR_CALLBACK_FAILURE : 0;
}

static int q_stream_reset(ngtcp2_conn *q, int64_t id, uint64_t final_size, uint64_t code,
                          void *user, void *su) {
    (void) q; (void) final_size;
    h3conn *h = user;
    stream *s = su;
    if (s) {   // the server reset the request (RESET_STREAM)
        s->reset    = true;
        s->rejected = code == NGHTTP3_H3_REQUEST_REJECTED;
    }
    return h->h && nghttp3_conn_shutdown_stream_read(h->h, id) ? NGTCP2_ERR_CALLBACK_FAILURE : 0;
}

static int q_stop_sending(ngtcp2_conn *q, int64_t id, uint64_t code, void *user, void *su) {
    (void) q; (void) code; (void) su;
    h3conn *h = user;
    return h->h && nghttp3_conn_shutdown_stream_read(h->h, id) ? NGTCP2_ERR_CALLBACK_FAILURE : 0;
}

static int q_extend_stream(ngtcp2_conn *q, int64_t id, uint64_t max, void *user, void *su) {
    (void) q; (void) max; (void) su;
    h3conn *h = user;
    return h->h && nghttp3_conn_unblock_stream(h->h, id) ? NGTCP2_ERR_CALLBACK_FAILURE : 0;
}

static ngtcp2_conn *get_conn(ngtcp2_crypto_conn_ref *ref) {
    return ((h3conn *) ref->user_data)->q;
}

static const ngtcp2_callbacks q_callbacks = {
    .client_initial           = ngtcp2_crypto_client_initial_cb,
    .recv_crypto_data         = ngtcp2_crypto_recv_crypto_data_cb,
    .handshake_completed      = q_handshake,
    .encrypt                  = ngtcp2_crypto_encrypt_cb,
    .decrypt                  = ngtcp2_crypto_decrypt_cb,
    .hp_mask                  = ngtcp2_crypto_hp_mask_cb,
    .recv_stream_data         = q_stream_data,
    .acked_stream_data_offset = q_acked,
    .stream_close             = q_stream_close,
    .recv_retry               = ngtcp2_crypto_recv_retry_cb,
    .rand                     = q_rand,
    .update_key               = ngtcp2_crypto_update_key_cb,
    .stream_reset             = q_stream_reset,
    .extend_max_stream_data   = q_extend_stream,
    .delete_crypto_aead_ctx   = ngtcp2_crypto_delete_crypto_aead_ctx_cb,
    .delete_crypto_cipher_ctx = ngtcp2_crypto_delete_crypto_cipher_ctx_cb,
    .stream_stop_sending      = q_stop_sending,
    .version_negotiation      = ngtcp2_crypto_version_negotiation_cb,
    .get_new_connection_id2   = q_new_cid,
    .get_path_challenge_data2 = ngtcp2_crypto_get_path_challenge_data2_cb,
};

// --- the event loop side --------------------------------------------------

static int h3_timer(aeEventLoop *, long long, void *);
static void h3_writable(aeEventLoop *, int, void *, int);

// How a failed ngtcp2 call ends the connection.
static void fail(connection *c, int rv) {
    h3conn *h = c->mux;
    int how = MUX_LOST_ERROR;
    if (rv == NGTCP2_ERR_DRAINING || rv == NGTCP2_ERR_CLOSING) {   // the server closed it
        const ngtcp2_ccerr *e = ngtcp2_conn_get_ccerr(h->q);
        bool clean = e->type == NGTCP2_CCERR_TYPE_APPLICATION ? e->error_code == NGHTTP3_H3_NO_ERROR
                                                              : e->error_code == NGTCP2_NO_ERROR;
        if (clean) how = MUX_LOST_CLOSED;
    } else if (rv == NGTCP2_ERR_IDLE_CLOSE) {
        how = MUX_LOST_CLOSED;
    }
    if (!h->handshake) {
        how = MUX_LOST_CONNECT;
        static volatile int reported = 0;
        long v = h3_verify ? SSL_get_verify_result(h->ssl) : X509_V_OK;
        if (v != X509_V_OK && __sync_bool_compare_and_swap(&reported, 0, 1)) {
            fprintf(stderr, "TLS verification failed: %s\n", X509_verify_cert_error_string(v));
        }
    }
    mux_lost(c, how);
}

// 0: sent, 1: the socket is full (retry when writable), -1: error.
static int send_pkt(connection *c, const uint8_t *data, size_t len) {
    if (wpk_send(c->fd, data, len) >= 0) return 0;
    if (!wpk_would_block()) return -1;
    aeCreateFileEvent(c->thread->loop, c->fd, AE_WRITABLE, h3_writable, c);
    return 1;
}

static void arm_timer(connection *c) {
    h3conn *h = c->mux;
    ngtcp2_tstamp expiry = ngtcp2_conn_get_expiry(h->q), now = now_ns();
    if (expiry == UINT64_MAX) return;
    uint64_t us = expiry > now ? (expiry - now + 999) / 1000 : 0;
    uint64_t at = now / 1000 + us;
    if (h->timer_id >= 0) {
        if (h->timer_at == at) return;
        // Replace it: a superseded timer would still wake the loop when due.
        aeDeleteTimeEvent(c->thread->loop, h->timer_id);
    }
    h->timer_at = at;
    h->timer_id = aeCreateTimeEventUs(c->thread->loop, (long long) us, h3_timer, c, NULL);
}

int h3_flush(connection *c) {
    h3conn *h = c->mux;
    if (h->pending) {
        int r = send_pkt(c, h->pkt, h->pending);
        if (r) return r < 0 ? -1 : 0;
        h->pending = 0;
    }
    ngtcp2_path_storage ps;
    ngtcp2_path_storage_zero(&ps);
    ngtcp2_tstamp ts = now_ns();
    for (;;) {
        int64_t id = -1;
        int fin = 0;
        nghttp3_vec vec[16];
        nghttp3_ssize cnt = 0;
        if (h->h && (cnt = nghttp3_conn_writev_stream(h->h, &id, &fin, vec, 16)) < 0) return -1;

        ngtcp2_ssize datalen;
        ngtcp2_pkt_info pi;
        uint32_t flags = NGTCP2_WRITE_STREAM_FLAG_MORE | (fin ? NGTCP2_WRITE_STREAM_FLAG_FIN : 0);
        ngtcp2_ssize n = ngtcp2_conn_writev_stream(h->q, &ps.path, &pi, h->pkt, sizeof(h->pkt), &datalen,
                                                   flags, id, (const ngtcp2_vec *) vec, (size_t) cnt, ts);
        if (n < 0) {
            switch (n) {
                case NGTCP2_ERR_STREAM_DATA_BLOCKED:
                    nghttp3_conn_block_stream(h->h, id);
                    continue;
                case NGTCP2_ERR_STREAM_SHUT_WR:
                    nghttp3_conn_shutdown_stream_write(h->h, id);
                    continue;
                case NGTCP2_ERR_WRITE_MORE:   // room left in the packet: add more streams
                    if (nghttp3_conn_add_write_offset(h->h, id, (size_t) datalen)) return -1;
                    continue;
                default:
                    return -1;
            }
        }
        if (datalen >= 0 && id >= 0 && nghttp3_conn_add_write_offset(h->h, id, (size_t) datalen)) return -1;
        if (n == 0) break;   // nothing more, or congestion / pacing limited
        int r = send_pkt(c, h->pkt, (size_t) n);
        if (r < 0) return -1;
        if (r > 0) {
            h->pending = (size_t) n;
            break;
        }
    }
    ngtcp2_conn_update_pkt_tx_time(h->q, ts);
    arm_timer(c);
    return 0;
}

static void h3_writable(aeEventLoop *loop, int fd, void *data, int mask) {
    connection *c = data;
    (void) mask;
    aeDeleteFileEvent(loop, fd, AE_WRITABLE);
    if (h3_flush(c)) mux_lost(c, c->connected ? MUX_LOST_ERROR : MUX_LOST_CONNECT);
}

static int h3_timer(aeEventLoop *loop, long long id, void *data) {
    connection *c = data;
    h3conn *h = c->mux;
    (void) loop;
    if (!h || h->timer_id != id) return AE_NOMORE;   // stale: replaced by an earlier one, or another connection
    h->timer_id = -1;
    int rv = ngtcp2_conn_handle_expiry(h->q, now_ns());
    if (rv) {
        fail(c, rv);
        return AE_NOMORE;
    }
    mux_settle(c);
    return AE_NOMORE;
}

static void h3_readable(aeEventLoop *loop, int fd, void *data, int mask) {
    connection *c = data;
    h3conn *h = c->mux;
    (void) loop; (void) mask;
    for (int i = 0; i < H3_READ_BATCH; i++) {
        ssize_t n = wpk_recv(fd, c->buf, sizeof(c->buf));
        if (n < 0) {
            if (wpk_would_block()) break;
            mux_lost(c, h->handshake ? MUX_LOST_ERROR : MUX_LOST_CONNECT);   // e.g. ICMP unreachable
            return;
        }
        if (n == 0) continue;
        c->thread->bytes += (uint64_t) n;
        ngtcp2_path path = {
            .local  = { (struct sockaddr *) &h->local, h->local_len },
            .remote = { (struct sockaddr *) &h->remote, h->remote_len },
        };
        ngtcp2_pkt_info pi = { 0 };
        int rv = ngtcp2_conn_read_pkt(h->q, &path, &pi, (const uint8_t *) c->buf, (size_t) n, now_ns());
        if (rv) {
            fail(c, rv);
            return;
        }
    }
    mux_settle(c);
}

int h3_init(SSL_CTX *ctx, bool verify) {
    if (ngtcp2_crypto_ossl_init()) return -1;
    h3_ctx    = ctx;
    h3_verify = verify;
    return 0;
}

int h3_open(connection *c, const char *host) {
    h3conn *h = zcalloc(sizeof(h3conn));
    h->c        = c;
    h->timer_id = -1;
    h->ref      = (ngtcp2_crypto_conn_ref) { get_conn, h };
    h->local_len  = sizeof(h->local);
    h->remote_len = sizeof(h->remote);
    if (getsockname(wpk_native(c->fd), (struct sockaddr *) &h->local, &h->local_len) ||
        getpeername(wpk_native(c->fd), (struct sockaddr *) &h->remote, &h->remote_len)) goto fail;

    if (!(h->ssl = SSL_new(h3_ctx)) || ngtcp2_crypto_ossl_ctx_new(&h->octx, h->ssl) ||
        ngtcp2_crypto_ossl_configure_client_session(h->ssl)) goto fail;
    SSL_set_app_data(h->ssl, &h->ref);
    SSL_set_connect_state(h->ssl);
    SSL_set_alpn_protos(h->ssl, (const unsigned char *) "\x02h3", 3);
    SSL_set_tlsext_host_name(h->ssl, host);
    if (h3_verify && X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(h->ssl), host) != 1) {
        X509_VERIFY_PARAM_set1_host(SSL_get0_param(h->ssl), host, 0);   // not an IP literal: the DNS name
    }

    ngtcp2_cid dcid, scid;
    dcid.datalen = 18;
    scid.datalen = 8;
    if (RAND_bytes(dcid.data, (int) dcid.datalen) != 1 || RAND_bytes(scid.data, (int) scid.datalen) != 1) goto fail;

    ngtcp2_settings settings;
    ngtcp2_settings_default(&settings);
    settings.initial_ts             = now_ns();
    settings.handshake_timeout      = H3_HANDSHAKE_TIMEOUT;
    settings.max_tx_udp_payload_size = H3_PKT_SIZE;
    settings.no_pmtud               = 1;

    ngtcp2_transport_params params;
    ngtcp2_transport_params_default(&params);
    params.initial_max_streams_uni            = 3;
    params.initial_max_stream_data_bidi_local = H3_STREAM_WINDOW;
    params.initial_max_stream_data_uni        = H3_STREAM_WINDOW;
    params.initial_max_data                   = H3_CONN_WINDOW;
    params.max_idle_timeout                   = H3_IDLE_TIMEOUT;
    params.max_udp_payload_size               = sizeof(c->buf);   // what one recv() takes whole

    ngtcp2_path path = {
        .local  = { (struct sockaddr *) &h->local, h->local_len },
        .remote = { (struct sockaddr *) &h->remote, h->remote_len },
    };
    if (ngtcp2_conn_client_new(&h->q, &dcid, &scid, &path, NGTCP2_PROTO_VER_V1, &q_callbacks,
                               &settings, &params, NULL, h)) goto fail;
    ngtcp2_conn_set_tls_native_handle(h->q, h->octx);

    c->mux = h;
    aeCreateFileEvent(c->thread->loop, c->fd, AE_READABLE, h3_readable, c);
    if (h3_flush(c)) {   // the Initial packet
        h3_free(c);
        return -1;
    }
    return 0;

  fail:
    c->mux = h;
    h3_free(c);
    return -1;
}

void h3_free(connection *c) {
    h3conn *h = c->mux;
    if (!h) return;
    if (h->q && h->handshake && !ngtcp2_conn_in_closing_period(h->q) && !ngtcp2_conn_in_draining_period(h->q)) {
        ngtcp2_ccerr e;   // tell the server, so it frees the connection now (best effort)
        ngtcp2_path_storage ps;
        ngtcp2_pkt_info pi;
        ngtcp2_ccerr_default(&e);
        ngtcp2_ccerr_set_application_error(&e, NGHTTP3_H3_NO_ERROR, NULL, 0);
        ngtcp2_path_storage_zero(&ps);
        ngtcp2_ssize n = ngtcp2_conn_write_connection_close(h->q, &ps.path, &pi, h->pkt, sizeof(h->pkt), &e, now_ns());
        if (n > 0 && c->fd >= 0) wpk_send(c->fd, h->pkt, (size_t) n);
    }
    nghttp3_conn_del(h->h);
    ngtcp2_conn_del(h->q);
    if (h->ssl) {
        SSL_set_app_data(h->ssl, NULL);
        SSL_free(h->ssl);
    }
    ngtcp2_crypto_ossl_ctx_del(h->octx);
    zfree(h);
    c->mux = NULL;
    retire(c, -1);
}

int64_t h3_submit(connection *c, stream *s) {
    h3conn *h = c->mux;
    const hreq *r = s->r;
    int64_t id;
    if (!h->h || ngtcp2_conn_open_bidi_stream(h->q, &id, s)) return -1;
    nghttp3_nv stack[32] = { { 0 } }, *nv = r->nfields <= 32 ? stack : malloc(r->nfields * sizeof(nghttp3_nv));
    if (!nv) return -1;
    for (size_t i = 0; i < r->nfields; i++) {   // the strings live in s->req until the stream closes
        nv[i] = (nghttp3_nv) { (const uint8_t *) r->fields[i].name, (const uint8_t *) r->fields[i].value,
                               r->fields[i].namelen, r->fields[i].valuelen,
                               NGHTTP3_NV_FLAG_NO_COPY_NAME | NGHTTP3_NV_FLAG_NO_COPY_VALUE };
    }
    nghttp3_data_reader body = { .read_data = h_read_body };
    int rv = nghttp3_conn_submit_request(h->h, id, nv, r->nfields, r->body_len ? &body : NULL, s);
    if (nv != stack) free(nv);
    if (rv) {
        ngtcp2_conn_set_stream_user_data(h->q, id, NULL);
        ngtcp2_conn_shutdown_stream(h->q, 0, id, NGHTTP3_H3_INTERNAL_ERROR);
        return -1;
    }
    return id;
}

uint64_t h3_max_streams(connection *c) {
    h3conn *h = c->mux;
    return h && h->h ? c->inflight + ngtcp2_conn_get_streams_bidi_left(h->q) : 0;
}

int h3_done(connection *c) {
    h3conn *h = c->mux;
    return !h || ngtcp2_conn_in_closing_period(h->q) || ngtcp2_conn_in_draining_period(h->q);
}

#endif /* HAVE_HTTP3 */
