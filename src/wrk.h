#ifndef WRK_H
#define WRK_H

#include "config.h"
#include <pthread.h>
#include <inttypes.h>
#include <sys/types.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>

#include "compat.h"

#include <openssl/ssl.h>
#include <openssl/err.h>
#include <lua.h>

#include "stages.h"
#include "stats.h"
#include "ae.h"
#include "llhttp.h"
#include "url.h"
#include "hdr_histogram.h"
#include "intervals.h"
#include "hreq.h"

#ifndef VERSION
#define VERSION  "0.1.0-dev"
#endif
#define RECVBUF  8192
#define SAMPLES  100000000

#define SOCKET_TIMEOUT_MS   2000
#define CALIBRATE_DELAY_MS  10000
#define TIMEOUT_INTERVAL_MS 2000
#define CONNECT_RETRY_MS    10     // pause after a failed connect
#define RECORD_INTERVAL_MS  100

/* long-only options */
#define OPT_BODY      256
#define OPT_BODY_FILE 257
#define OPT_JSON      258
#define OPT_WARMUP    259
#define OPT_BAILOUT   260
#define OPT_PROGRESS  261
#define OPT_TARGETS   262
#define OPT_HIST_OUT  263
#define OPT_EXPECT_STATUS 264
#define OPT_EXPECT_BODY   265
#define OPT_STATUS_CODES  266
#define OPT_VERIFY    267
#define OPT_CACERT    268
#define OPT_CERT      269
#define OPT_KEY       270
#define OPT_SNI       271
#define OPT_RESOLVE   272
#define OPT_UNIX      273
#define OPT_PROMETHEUS 274
#define OPT_THRESHOLD  275
#define OPT_NO_KEEPALIVE 276
#define OPT_SOURCE_IP  277
#define OPT_STAGES     278
#define OPT_INTERVAL_OUT 279
#define OPT_INTERVAL   280
#define OPT_HTTP2      281
#define OPT_H2C        282
#define OPT_HTTP3      283
#define OPT_BUSY_POLL  284
#define STAGE_TICK_MS  20     // --stages with connections: ramp step
#define MAX_SOURCE_IPS 64
#define MAX_RESOLVE    16
#define LIMITS_INTERVAL_MS 100
#define SEND_WINDOW_US 100     // -R: sends due this soon go out now (see usec_to_next_send)
#define RATE_OK_PCT   95.0   // -R: below this share of the target rate, warn
#define TARGET_SIGFIGS 2       // per-target histograms: 1% resolution, ~31 KB each
#define TARGET_HIST_BUDGET (INT64_C(256) << 20)   // per-target histograms, all threads
#define TARGET_TEXT_ROWS 50    // --latency: per-target rows in the text report

// --targets: one request each, served by C round-robin.
typedef struct {
    char    *request;
    size_t   length;
    char    *method;
    char    *url;
    char    *origin_name;   // scheme://host:port (normalised)
    char    *host;          // without brackets
    char    *port;
    bool     tls;
    bool     primary;       // on the URL's origin
    uint32_t origin;        // index into the origins
} target;

// --targets: the targets on one scheme, host and port, and the connections serving them.
typedef struct {
    char     *name;
    char     *host;
    char     *port;
    bool      tls;
    bool      primary;
    uint64_t *list;          // its targets, in file order
    uint64_t  count;
    uint64_t  connections;
    struct addrinfo *addr;   // NULL: the URL's origin (thread->addr)
} target_origin;

// Per thread and target; merged after the run.
typedef struct {
    uint64_t requests;
    errors   errors;                  // connect stays 0: a connect has no target yet
    struct hdr_histogram *latency;    // corrected, TARGET_SIGFIGS; NULL above TARGET_HIST_BUDGET
} target_stats;

typedef struct {
    pthread_t thread;
    aeEventLoop *loop;
    struct addrinfo *addr;
    uint64_t connections;
    int interval;
    uint64_t stop_at;
    uint64_t complete;
    uint64_t requests;
    uint64_t bytes;
    uint64_t start;
    double throughput;
    uint64_t mean;
    struct hdr_histogram *latency_histogram;
    struct hdr_histogram *u_latency_histogram;
    struct hdr_histogram *connect_histogram;   // TCP connect (us)
    struct hdr_histogram *tls_histogram;       // TLS handshake after connect (us)
    uint64_t reconnects;  // new connections without an error: server close, idle close, --no-keepalive
    uint64_t index;       // 0..threads-1
    struct hdr_histogram *stage_histogram[MAX_STAGES];   // --stages: latency per stage
    uint64_t stage_requests[MAX_STAGES];
    uint64_t source_next;
    tinymt64_t rand;
    lua_State *L;
    errors errors;
    uint64_t status_codes[600];
    uint64_t errors_reported;
    uint64_t lag_max;    // -R: worst delay of a send behind its schedule (us)
    bool warming;
    hreq_set *mux_static;  // HTTP/2: the static request, converted once
    hreq_set **mux_targets;  // HTTP/2 --targets: each target converted on first use
    struct connection *cs;
    // --interval-out: this interval's responses, and the counters when it began
    struct hdr_histogram *iv_latency, *iv_u_latency;
    int64_t  iv_index;
    uint64_t iv_next;    // time_us() when the interval ends; UINT64_MAX: the last one
    uint64_t iv_complete, iv_bytes, iv_status[600];
    errors   iv_errors;
    target_stats *tstats;   // --targets: one per target
    uint64_t *tnext;        // --targets: next position in each origin's round-robin
} thread;

typedef struct {
    char  *buffer;
    size_t length;
    char  *cursor;
} buffer;

// HTTP/2 (and HTTP/3) request in flight: one per stream slot (-p of them).
typedef struct {
    int64_t   id;              // stream id; -1: slot free
    uint64_t  start;           // sent
    uint64_t  corrected_start; // -R: corrected latency starts here
    int       status;          // final :status (0: none yet)
    bool      interim;         // headers of a 1xx response are being received
    bool      reset;           // the server reset the stream
    hreq_set *req;             // holds the request (and body) while it is sent
    const hreq *r;
    size_t    body_off;
    uint64_t  done_at;         // HTTP/3: when the response ended (0: at close)
    bool      rejected;        // HTTP/3: reset with H3_REQUEST_REJECTED (not processed)
    hreq_set *retired;         // HTTP/3: a finished request whose QUIC stream is still open
    int64_t   retired_id;
    buffer    headers;         // response(): name\0value\0..., trailers included
    buffer    body;
    target_stats *ts;      // --targets: the target this stream carries
} stream;

typedef struct connection {
    thread *thread;
    llhttp_t parser;
    bool in_response;    // a response has started and not completed
    bool connected;      // TCP (and TLS) established; requests may be written
    bool active;         // false: a --stages connection ramp has this one closed
    uint64_t run_index;  // 0..connections-1, interleaved across threads
    bool tcp_done;       // this connect attempt has completed TCP
    uint64_t tcp_at;     // when it did
    enum {
        FIELD, VALUE
    } state;
    int fd;
    SSL *ssl;
    double throughput;
    double catch_up_throughput;
    uint64_t complete;
    uint64_t complete_at_last_batch_start;
    uint64_t catch_up_start_time;
    uint64_t complete_at_catch_up_start;
    uint64_t thread_start;
    uint64_t start;
    char *request;
    size_t length;
    size_t written;
    uint64_t pending;
    buffer headers;
    buffer body;
    char buf[RECVBUF];
    uint64_t actual_latency_start;
    uint64_t corrected_start; // -R: where corrected latency starts for this batch
    uint64_t idle_since;      // -R: when the connection last became free to send
    uint64_t tfirst;          // --targets: round-robin position of the batch in flight
    uint32_t origin;          // --targets: the origin this connection serves
    struct addrinfo *addr;    // its address (NULL: thread->addr)
    char *sni;                // its TLS server name (NULL: cfg.host)
    char *tbuf;               // --targets with -p: the batch
    size_t tcap;
    // HTTP/2 and HTTP/3: one session per connection, -p stream slots
    void    *mux;             // nghttp2_session or h3conn (NULL: HTTP/1.1)
    stream  *streams;
    uint64_t inflight;        // slots in use
    uint64_t mux_sent;        // requests started on this connection
    bool     goaway;          // the server sent GOAWAY: no new streams, reconnect when drained
    long long mux_timer_id;   // the earliest send timer armed (-1: none), due at mux_timer_at
    uint64_t mux_timer_at;
    hreq_set *mux_reqs;       // dynamic request(): the requests not yet sent
    size_t   mux_next;
    char    *out;             // bytes for the socket, out_off..out_len still to write
    size_t   out_off, out_len, out_cap;
    bool has_pending;
    bool send_next;     // a response completed: socket_readable writes the next request
    bool delayed;
    bool caught_up;
    // Internal tracking numbers (used purely for debugging):
    uint64_t latest_should_send_time;
    uint64_t latest_expected_start;
    uint64_t latest_connect;
    uint64_t latest_write;
} connection;

#endif /* WRK_H */
