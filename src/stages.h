#ifndef STAGES_H
#define STAGES_H

#include <stdbool.h>
#include <stdint.h>

// --stages DUR:TARGET[,DUR:TARGET...]: each stage ramps linearly from the previous
// target (0 before the first) to its own over DUR; a 0s stage is an instant step.
// Targets are req/s (open loop), or connections with a 'c' suffix (closed loop).
#define MAX_STAGES 32
#define STAGES_NEVER (UINT64_C(1) << 62)   // stages_time_of past the plan

typedef struct {
    uint64_t start_us, dur_us;   // from the run's start
    double   from, to;           // req/s, or connections
    double   n0;                 // rate stages: requests scheduled before this stage
} stage;

typedef struct {
    stage    s[MAX_STAGES];
    int      count;
    bool     conns;              // targets are connections
    uint64_t total_us;
    double   max;                // highest target
} stage_plan;

int      stages_parse(stage_plan *p, const char *spec);   // 0 ok; -1 (reason on stderr)
double   stages_value_at(const stage_plan *p, uint64_t t_us);       // rate or connections at t
double   stages_scheduled(const stage_plan *p, uint64_t t_us);      // requests due in [0, t]
uint64_t stages_time_of(const stage_plan *p, double n);             // when request n (from 0) is due
int      stages_index_at(const stage_plan *p, uint64_t t_us);       // stage running at t

#endif /* STAGES_H */
