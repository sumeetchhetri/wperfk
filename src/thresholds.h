#ifndef THRESHOLDS_H
#define THRESHOLDS_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "stats.h"
#include "hdr_histogram.h"

// Everything a threshold can be evaluated against.
typedef struct {
    struct hdr_histogram *latency;  // the reported latency (CO-corrected with -R)
    uint64_t requests;
    double   rps;
    errors   errors;
    bool     rate_mode;
    double   achieved_pct;          // -R only: responses / scheduled requests
    uint64_t lag_max_us;            // -R only: worst send delay behind the schedule
} run_result;

int  threshold_add(const char *spec);   // 0 ok; -1 invalid (reason on stderr)
int  threshold_count(void);
void threshold_reset(void);             // forget all (tests)
bool threshold_needs_rate(void);        // an achieved/lag threshold is defined
bool thresholds_check(const run_result *r);   // true when all pass (or none defined)
void thresholds_print(FILE *out);
void thresholds_json(FILE *out);        // writes ,"thresholds":{...}

#endif /* THRESHOLDS_H */
