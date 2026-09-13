#ifndef INTERVALS_H
#define INTERVALS_H

#include <stdbool.h>
#include <stdint.h>

#include "stats.h"
#include "hdr_histogram.h"

// --interval-out: one JSON line per interval of the run. This is the part that
// needs no engine: the record, its histogram maths and the line reader used by
// `wperfk merge --intervals` (the writer lives with the other JSON in wrk.c).
#define IV_MIN_US    100000            // --interval: shortest accepted (100 ms)
#define IV_MAX_US    3600000000ULL     // and longest (1 h)

typedef struct {
    int64_t  index;              // interval number from the run origin (after --warmup)
    uint64_t start_us, end_us;   // since the run origin
    uint64_t nodes;              // lines merged into this one
    uint64_t requests, bytes;
    errors   errors;
    uint64_t status[600];
    int      stage;              // --stages: stage running at start_us; -1: none
    bool     has_u;              // carries uncorrected latency (rate mode)
    struct hdr_histogram *latency, *u_latency;   // NULL: no samples
} iv_record;

int  iv_scan_interval(const char *s, uint64_t *us);   // 500ms, 1s, 2m, bare seconds; 0 ok
void iv_record_clear(iv_record *r);                    // zero, keeping (emptied) histograms
void iv_record_free(iv_record *r);
// dst += src. src is consumed: its histograms may move to dst. -1: count overflow.
int  iv_record_add(iv_record *dst, iv_record *src);
// Parse one line into r (cleared first). Histograms must have shape's parameters.
// Unknown keys are ignored. 0 ok; -1 with *err set.
int  iv_parse_line(const char *line, iv_record *r, const struct hdr_histogram *shape, const char **err);

#endif /* INTERVALS_H */
