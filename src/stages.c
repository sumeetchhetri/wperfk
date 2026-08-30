// Load shapes for --stages. Pure functions: the scheduler in wrk.c asks when the
// n-th request of the run is due (the inverse of the integrated rate curve), and
// the closed-loop ramp asks how many connections should be open now.

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "stages.h"
#include "units.h"

static int stage_invalid(const char *item, const char *why) {
    fprintf(stderr, "invalid --stages item '%s': %s\n", item, why);
    return -1;
}

static int parse_item(stage_plan *p, char *item, double *prev, int *kind) {
    char *colon = strchr(item, ':');
    if (!colon) return stage_invalid(item, "expected DURATION:TARGET, e.g. 30s:1000");
    *colon = '\0';
    char *target = colon + 1;

    uint64_t secs;
    if (!*item || scan_time(item, &secs)) return stage_invalid(item, "bad duration (e.g. 0s, 30s, 2m)");

    char *end;
    double v = strtod(target, &end);
    if (end == target || !isfinite(v) || v < 0) return stage_invalid(target, "bad target");
    if (*end == 'k') { v *= 1e3; end++; }
    else if (*end == 'M') { v *= 1e6; end++; }
    int k = 0;                                   // 1: rate, 2: connections
    if (*end == 'c') { k = 2; end++; } else k = 1;
    if (*end) return stage_invalid(target, "target is a number, with an optional k/M and a 'c' for connections");
    if (*kind && *kind != k) return stage_invalid(target, "mix of rate and connection targets");
    *kind = k;
    if (k == 2 && v != floor(v)) return stage_invalid(target, "connections must be whole");

    if (p->count == MAX_STAGES) return stage_invalid(target, "too many stages");
    stage *s = &p->s[p->count++];
    s->start_us = p->total_us;
    s->dur_us   = secs * 1000000;
    s->from     = *prev;
    s->to       = v;
    p->total_us += s->dur_us;
    if (v > p->max) p->max = v;
    *prev = v;
    return 0;
}

int stages_parse(stage_plan *p, const char *spec) {
    memset(p, 0, sizeof(*p));
    char *copy = strdup(spec), *item = copy;
    double prev = 0;
    int kind = 0, rc = 0;
    while (!rc && item) {
        char *comma = strchr(item, ',');
        if (comma) *comma++ = '\0';
        rc = parse_item(p, item, &prev, &kind);
        item = comma;
    }
    free(copy);
    if (rc) return rc;
    p->conns = kind == 2;
    if (!p->total_us) return stage_invalid(spec, "total duration is 0");
    if (!p->max)      return stage_invalid(spec, "every target is 0");

    double n = 0;
    for (int i = 0; i < p->count; i++) {
        stage *s = &p->s[i];
        s->n0 = n;
        n += (s->from + s->to) / 2 * (s->dur_us / 1e6);   // area under the ramp
    }
    return 0;
}

int stages_index_at(const stage_plan *p, uint64_t t) {
    for (int i = 0; i < p->count; i++) {
        if (t < p->s[i].start_us + p->s[i].dur_us) return i;
    }
    return p->count - 1;
}

double stages_value_at(const stage_plan *p, uint64_t t) {
    const stage *s = &p->s[stages_index_at(p, t)];
    if (!s->dur_us) return s->to;
    double x = (double) (t - s->start_us) / s->dur_us;
    if (x > 1) x = 1;
    return s->from + (s->to - s->from) * x;
}

double stages_scheduled(const stage_plan *p, uint64_t t) {
    if (t >= p->total_us) {
        const stage *s = &p->s[p->count - 1];
        return s->n0 + (s->from + s->to) / 2 * (s->dur_us / 1e6);
    }
    const stage *s = &p->s[stages_index_at(p, t)];
    double x = (t - s->start_us) / 1e6, d = s->dur_us / 1e6;
    if (d == 0) return s->n0;
    return s->n0 + s->from * x + (s->to - s->from) * x * x / (2 * d);
}

uint64_t stages_time_of(const stage_plan *p, double n) {
    for (int i = 0; i < p->count; i++) {
        const stage *s = &p->s[i];
        double d = s->dur_us / 1e6;
        double area = (s->from + s->to) / 2 * d;
        if (d == 0 || area <= 0 || n >= s->n0 + area) continue;
        // from*x + (to-from)/(2d)*x^2 = m  ->  x
        // Stable for rising, falling and from-zero ramps: x = 2m / (b + sqrt(b^2 + 4am)).
        double m = n - s->n0, a = (s->to - s->from) / (2 * d), b = s->from;
        double disc = b * b + 4 * a * m, den = b + sqrt(disc > 0 ? disc : 0);
        double x = den > 0 ? 2 * m / den : 0;
        if (x < 0) x = 0;
        if (x > d) x = d;
        return s->start_us + (uint64_t) (x * 1e6);
    }
    return STAGES_NEVER;            // past the plan: never due
}
