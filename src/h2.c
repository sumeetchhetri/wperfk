// HTTP/2 client glue for nghttp2 (non-blocking, memory based: the engine moves
// the bytes with its own socket and TLS layer, so it runs in the ae loop).

#include <string.h>
#include <nghttp2/nghttp2.h>

#include "h2.h"
#include "mux.h"
#include "script.h"

#define H2_STREAM_WINDOW ((1 << 24) - 1)   // 16 MiB: flow control must not throttle a load test
#define H2_CONN_WINDOW   ((1 << 30) - 1)

static nghttp2_session_callbacks *callbacks;
static nghttp2_option *option;

static stream *slot(nghttp2_session *session, int32_t id) {
    return nghttp2_session_get_stream_user_data(session, id);
}

static int on_header(nghttp2_session *session, const nghttp2_frame *frame,
                     const uint8_t *name, size_t namelen, const uint8_t *value,
                     size_t valuelen, uint8_t flags, void *user_data) {
    (void) flags; (void) user_data;
    stream *s = frame->hd.type == NGHTTP2_HEADERS ? slot(session, frame->hd.stream_id) : NULL;
    if (!s) return 0;
    if (namelen == 7 && !memcmp(name, ":status", 7)) {
        int status = 0;
        for (size_t i = 0; i < valuelen && i < 3; i++) status = status * 10 + (value[i] - '0');
        s->interim = status < 200;           // 1xx: a final response follows
        if (!s->interim) s->status = status;
        return 0;
    }
    if (s->interim || !mux_want_headers || name[0] == ':') return 0;
    buffer_append(&s->headers, (const char *) name, namelen);
    buffer_append(&s->headers, "", 1);
    buffer_append(&s->headers, (const char *) value, valuelen);
    buffer_append(&s->headers, "", 1);
    return 0;
}

static int on_data(nghttp2_session *session, uint8_t flags, int32_t id,
                   const uint8_t *data, size_t len, void *user_data) {
    (void) flags; (void) user_data;
    stream *s = mux_want_body ? slot(session, id) : NULL;
    if (s) buffer_append(&s->body, (const char *) data, len);
    return 0;
}

static int on_frame_recv(nghttp2_session *session, const nghttp2_frame *frame, void *user_data) {
    connection *c = user_data;
    if (frame->hd.type == NGHTTP2_RST_STREAM) {
        stream *s = slot(session, frame->hd.stream_id);
        if (s) s->reset = true;
    } else if (frame->hd.type == NGHTTP2_GOAWAY) {
        mux_goaway(c, frame->goaway.error_code != NGHTTP2_NO_ERROR);
    }
    return 0;
}

static int on_stream_close(nghttp2_session *session, int32_t id, uint32_t code, void *user_data) {
    connection *c = user_data;
    stream *s = slot(session, id);
    if (!s) return 0;
    int how;
    if (code == NGHTTP2_NO_ERROR && s->status) how = MUX_DONE;
    else if (s->reset)                         how = MUX_RESET;
    else if (code == NGHTTP2_REFUSED_STREAM)   how = MUX_REFUSED;   // above GOAWAY's last stream id
    else                                       how = MUX_ERROR;
    nghttp2_session_set_stream_user_data(session, id, NULL);
    mux_stream_closed(c, s, how);
    return 0;
}

static nghttp2_ssize read_body(nghttp2_session *session, int32_t id, uint8_t *buf,
                               size_t length, uint32_t *flags, nghttp2_data_source *src,
                               void *user_data) {
    (void) session; (void) id; (void) user_data;
    stream *s = src->ptr;
    size_t n = s->r->body_len - s->body_off;
    if (n > length) n = length;
    memcpy(buf, s->r->body + s->body_off, n);
    s->body_off += n;
    if (s->body_off == s->r->body_len) *flags |= NGHTTP2_DATA_FLAG_EOF;
    return (nghttp2_ssize) n;
}

void h2_init(void) {
    nghttp2_session_callbacks_new(&callbacks);
    nghttp2_session_callbacks_set_on_header_callback(callbacks, on_header);
    nghttp2_session_callbacks_set_on_data_chunk_recv_callback(callbacks, on_data);
    nghttp2_session_callbacks_set_on_frame_recv_callback(callbacks, on_frame_recv);
    nghttp2_session_callbacks_set_on_stream_close_callback(callbacks, on_stream_close);
    // One stream until the server's SETTINGS arrive (they come first): its
    // MAX_CONCURRENT_STREAMS may be below -p, and streams over it are refused.
    nghttp2_option_new(&option);
    nghttp2_option_set_peer_max_concurrent_streams(option, 1);
}

int h2_open(connection *c) {
    nghttp2_session *session;
    if (nghttp2_session_client_new2(&session, callbacks, c, option)) return -1;
    nghttp2_settings_entry iv[] = {
        { NGHTTP2_SETTINGS_ENABLE_PUSH, 0 },
        { NGHTTP2_SETTINGS_INITIAL_WINDOW_SIZE, H2_STREAM_WINDOW },
    };
    if (nghttp2_submit_settings(session, NGHTTP2_FLAG_NONE, iv, 2) ||
        nghttp2_session_set_local_window_size(session, NGHTTP2_FLAG_NONE, 0, H2_CONN_WINDOW)) {
        nghttp2_session_del(session);
        return -1;
    }
    c->mux = session;
    return 0;
}

void h2_free(connection *c) {
    nghttp2_session_del(c->mux);
    c->mux = NULL;
}

int64_t h2_submit(connection *c, stream *s) {
    const hreq *r = s->r;
    nghttp2_nv stack[32] = { { 0 } }, *nv = r->nfields <= 32 ? stack : malloc(r->nfields * sizeof(nghttp2_nv));
    if (!nv) return -1;
    // The strings live in s->req, which the stream holds until it closes.
    for (size_t i = 0; i < r->nfields; i++) {
        nv[i] = (nghttp2_nv) { (uint8_t *) r->fields[i].name, (uint8_t *) r->fields[i].value,
                               r->fields[i].namelen, r->fields[i].valuelen,
                               NGHTTP2_NV_FLAG_NO_COPY_NAME | NGHTTP2_NV_FLAG_NO_COPY_VALUE };
    }
    nghttp2_data_provider2 body = { .source.ptr = s, .read_callback = read_body };
    int32_t id = nghttp2_submit_request2(c->mux, NULL, nv, r->nfields, r->body_len ? &body : NULL, s);
    if (nv != stack) free(nv);
    return id;
}

int h2_recv(connection *c, const char *buf, size_t len) {
    return nghttp2_session_mem_recv2(c->mux, (const uint8_t *) buf, len) < 0 ? -1 : 0;
}

ssize_t h2_pull(connection *c, const uint8_t **data) {
    return (ssize_t) nghttp2_session_mem_send2(c->mux, data);
}

uint64_t h2_max_streams(connection *c) {
    return nghttp2_session_get_remote_settings(c->mux, NGHTTP2_SETTINGS_MAX_CONCURRENT_STREAMS);
}

int h2_done(connection *c) {
    return !nghttp2_session_want_read(c->mux) && !nghttp2_session_want_write(c->mux);
}
