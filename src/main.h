#ifndef MAIN_H
#define MAIN_H

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <limits.h>
#include <math.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>
#include <sys/time.h>
#include <sys/uio.h>

#include "ssl.h"
#include "aprintf.h"
#include "stats.h"
#include "units.h"
#include "zmalloc.h"
#ifdef __linux__
#include <sys/prctl.h>
#endif
#include "thresholds.h"
#include "stages.h"

struct config;

static void *thread_main(void *);
static int connect_socket(thread *, connection *);
static int reconnect_socket(thread *, connection *);

static int calibrate(aeEventLoop *, long long, void *);
static int sample_rate(aeEventLoop *, long long, void *);
static int delayed_initial_connect(aeEventLoop *, long long, void *);
static int delayed_reconnect(aeEventLoop *, long long, void *);
static int check_timeouts(aeEventLoop *, long long, void *);

static void socket_connected(aeEventLoop *, int, void *, int);
static void socket_writeable(aeEventLoop *, int, void *, int);
static void socket_readable(aeEventLoop *, int, void *, int);
static void mux_readable(aeEventLoop *, int, void *, int);
static void mux_writeable(aeEventLoop *, int, void *, int);
static void mux_settle(connection *);
static void mux_release(connection *, stream *);

static int response_begin(llhttp_t *);
static int response_complete(llhttp_t *);
static int header_field(llhttp_t *, const char *, size_t);
static int header_value(llhttp_t *, const char *, size_t);
static int response_body(llhttp_t *, const char *, size_t);

static uint64_t time_us();

static int read_file(const char *, char **, size_t *);

typedef struct {
    uint64_t runtime_us, requests, bytes, rate, threads, connections, lag_max_us, reconnects;
    double   scheduled;   // -R: requests the schedule called for (0: unknown, older files)
    errors errors;
} hist_meta;

// Connection lifecycle: reconnects without an error, connect and TLS timing.
typedef struct {
    uint64_t reconnects;
    struct hdr_histogram *connect, *tls;
} conn_report;

// -R only: how close the run came to the target rate.
typedef struct {
    double      achieved_pct;
    uint64_t    lag_max_us;
    const char *limited_by;   // "none", "connections" or "unknown"
} rate_report;

static int merge_main(int, char **);
static bool contains(const char *, size_t, const char *);
static int parse_expect_status(char *, bool *);
static char *targets_first_url(const char *);
static void progress_loop(thread *);
static char *render_metrics(size_t *);
static int write_hist(const char *, const char *, hist_meta *, uint64_t *,
                      struct hdr_histogram *, struct hdr_histogram *,
                      struct hdr_histogram *, struct hdr_histogram *);
static int scan_rate(char *, uint64_t *);
static void report_errors(thread *);
static int check_limits(aeEventLoop *, long long, void *);
static int end_warmup(aeEventLoop *, long long, void *);
static int parse_args(struct config *, char **, struct http_parser_url *, char **, int, char **);
static char *copy_url_part(char *, struct http_parser_url *, enum http_parser_url_fields);
static void print_stats_header();
static void print_stats(char *, stats *, char *(*)(long double));
static void print_stats_latency(stats *);
static void print_hdr_latency(struct hdr_histogram*, const char*);
static void print_json(FILE *, char *, uint64_t, uint64_t, uint64_t, errors *,
                       struct hdr_histogram *, struct hdr_histogram *, uint64_t *,
                       const rate_report *, const conn_report *);
static void print_conn_report(const conn_report *, bool);
static bool have_source_for(int);
static rate_report make_rate_report(uint64_t, uint64_t, double, uint64_t,
                                    struct hdr_histogram *, uint64_t, uint64_t);
static void print_stages(FILE *, bool, uint64_t);
static void interval_hand_off(thread *, bool);
static void interval_roll(thread *, uint64_t);
static int interval_tick(aeEventLoop *, long long, void *);
static void interval_drain(bool, uint64_t);
static void write_interval(FILE *, iv_record *);
static int merge_intervals(int, char **);
static void targets_init(thread *, uint64_t, char *);
static int resolve_match(char *, char *, char *, char *, char **, char **);
static uint32_t group_origins(target *, uint64_t, target_origin **);
static int split_connections(const uint64_t *, uint32_t, uint64_t, uint64_t *);
static void interleave_origins(const uint64_t *, uint32_t, uint64_t, uint32_t *);
static void next_targets(thread *, connection *);
static target_stats *target_in_flight(connection *);
static void targets_merge(thread *);
static void print_targets(FILE *, bool);
static void print_rate_report(const rate_report *, uint64_t, struct hdr_histogram *,
                              uint64_t, uint64_t);

#endif /* MAIN_H */
