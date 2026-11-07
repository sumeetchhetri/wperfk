/* A simple event-driven programming library. Originally I wrote this code
 * for the Jim's event-loop (Jim is a Tcl interpreter) but later translated
 * it in form of a library for easy reuse.
 *
 * Copyright (c) 2006-2010, Salvatore Sanfilippo <antirez at gmail dot com>
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are met:
 *
 *   * Redistributions of source code must retain the above copyright notice,
 *     this list of conditions and the following disclaimer.
 *   * Redistributions in binary form must reproduce the above copyright
 *     notice, this list of conditions and the following disclaimer in the
 *     documentation and/or other materials provided with the distribution.
 *   * Neither the name of Redis nor the names of its contributors may be used
 *     to endorse or promote products derived from this software without
 *     specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
 * LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 */

#include <stdio.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>
#include <stdlib.h>
#include <poll.h>
#include <string.h>
#include <time.h>
#include <errno.h>
#ifdef _WIN32
#include <windows.h>
#endif

#include "ae.h"
#include "zmalloc.h"
#include "config.h"

/* Include the best multiplexing layer supported by this system.
 * The following should be ordered by performances, descending. */
#ifdef HAVE_WEPOLL
#include "ae_wepoll.c"
#elif defined(HAVE_EVPORT)
#include "ae_evport.c"
#else
    #ifdef HAVE_EPOLL
    #include "ae_epoll.c"
    #else
        #ifdef HAVE_KQUEUE
        #include "ae_kqueue.c"
        #else
        #include "ae_select.c"
        #endif
    #endif
#endif

aeEventLoop *aeCreateEventLoop(int setsize) {
    aeEventLoop *eventLoop;
    int i;

    if ((eventLoop = zmalloc(sizeof(*eventLoop))) == NULL) goto err;
    eventLoop->events = zmalloc(sizeof(aeFileEvent)*setsize);
    eventLoop->fired = zmalloc(sizeof(aeFiredEvent)*setsize);
    if (eventLoop->events == NULL || eventLoop->fired == NULL) goto err;
    eventLoop->setsize = setsize;
    eventLoop->lastTime = time(NULL);
    eventLoop->timers = NULL;
    eventLoop->timers_len = eventLoop->timers_cap = 0;
    eventLoop->timeEventNextId = 0;
    eventLoop->stop = 0;
    eventLoop->maxfd = -1;
    eventLoop->beforesleep = NULL;
    eventLoop->spin_us = 0;
    if (aeApiCreate(eventLoop) == -1) goto err;
    /* Events with mask == AE_NONE are not set. So let's initialize the
     * vector with it. */
    for (i = 0; i < setsize; i++)
        eventLoop->events[i].mask = AE_NONE;
    return eventLoop;

err:
    if (eventLoop) {
        zfree(eventLoop->events);
        zfree(eventLoop->fired);
        zfree(eventLoop);
    }
    return NULL;
}

void aeDeleteEventLoop(aeEventLoop *eventLoop) {
    for (int i = 0; i < eventLoop->timers_len; i++) zfree(eventLoop->timers[i]);
    zfree(eventLoop->timers);
    aeApiFree(eventLoop);
    zfree(eventLoop->events);
    zfree(eventLoop->fired);
    zfree(eventLoop);
}

void aeStop(aeEventLoop *eventLoop) {
    eventLoop->stop = 1;
}

int aeCreateFileEvent(aeEventLoop *eventLoop, int fd, int mask,
        aeFileProc *proc, void *clientData)
{
    if (fd >= eventLoop->setsize) {
        errno = ERANGE;
        return AE_ERR;
    }
    aeFileEvent *fe = &eventLoop->events[fd];

    /* Already watched for these: only the handler changes, no syscall. */
    if ((fe->mask & mask) != mask && aeApiAddEvent(eventLoop, fd, mask) == -1)
        return AE_ERR;
    fe->mask |= mask;
    if (mask & AE_READABLE) fe->rfileProc = proc;
    if (mask & AE_WRITABLE) fe->wfileProc = proc;
    fe->clientData = clientData;
    if (fd > eventLoop->maxfd)
        eventLoop->maxfd = fd;
    return AE_OK;
}

void aeDeleteFileEvent(aeEventLoop *eventLoop, int fd, int mask)
{
    if (fd >= eventLoop->setsize) return;
    aeFileEvent *fe = &eventLoop->events[fd];

    if (!(fe->mask & mask)) return;   /* not watched for these: no syscall */
    fe->mask = fe->mask & (~mask);
    if (fd == eventLoop->maxfd && fe->mask == AE_NONE) {
        /* Update the max fd */
        int j;

        for (j = eventLoop->maxfd-1; j >= 0; j--)
            if (eventLoop->events[j].mask != AE_NONE) break;
        eventLoop->maxfd = j;
    }
    aeApiDelEvent(eventLoop, fd, mask);
}

int aeGetFileEvents(aeEventLoop *eventLoop, int fd) {
    if (fd >= eventLoop->setsize) return 0;
    aeFileEvent *fe = &eventLoop->events[fd];

    return fe->mask;
}

/* Timers keep microsecond deadlines on a monotonic clock (wperfk: -R schedules
 * sends with sub-millisecond precision, and clock steps must not move them). */
long long aeNowUs(void) {
#ifdef _WIN32
    static LARGE_INTEGER freq;
    LARGE_INTEGER count;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&count);
    return (long long) (count.QuadPart / freq.QuadPart) * 1000000 +
           (long long) (count.QuadPart % freq.QuadPart) * 1000000 / freq.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long) ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
#endif
}

/* Timers live in a binary min-heap ordered by (deadline, id): O(log n) to add
 * or fire, O(1) to find the next. (The list this replaces was searched in full
 * per loop pass, and rescanned from its head after every timer that fired:
 * with a timer per connection in -R mode that grew with the connections.) */
static int te_before(const aeTimeEvent *a, const aeTimeEvent *b) {
    return a->when_us != b->when_us ? a->when_us < b->when_us : a->id < b->id;
}

static void te_up(aeEventLoop *el, int i) {
    aeTimeEvent *te = el->timers[i];
    while (i > 0) {
        int parent = (i - 1) / 2;
        if (!te_before(te, el->timers[parent])) break;
        el->timers[i] = el->timers[parent];
        i = parent;
    }
    el->timers[i] = te;
}

static void te_down(aeEventLoop *el, int i) {
    aeTimeEvent *te = el->timers[i];
    for (;;) {
        int child = 2 * i + 1;
        if (child >= el->timers_len) break;
        if (child + 1 < el->timers_len && te_before(el->timers[child + 1], el->timers[child])) child++;
        if (!te_before(el->timers[child], te)) break;
        el->timers[i] = el->timers[child];
        i = child;
    }
    el->timers[i] = te;
}

static int te_push(aeEventLoop *el, aeTimeEvent *te) {
    if (el->timers_len == el->timers_cap) {
        int cap = el->timers_cap ? el->timers_cap * 2 : 64;
        aeTimeEvent **t = zrealloc(el->timers, sizeof(*t) * (size_t) cap);
        if (t == NULL) return AE_ERR;
        el->timers = t;
        el->timers_cap = cap;
    }
    el->timers[el->timers_len++] = te;
    te_up(el, el->timers_len - 1);
    return AE_OK;
}

static aeTimeEvent *te_remove(aeEventLoop *el, int i) {   /* i: heap index */
    aeTimeEvent *te = el->timers[i];
    if (--el->timers_len > i) {
        el->timers[i] = el->timers[el->timers_len];
        te_up(el, i);
        te_down(el, i);
    }
    return te;
}

long long aeCreateTimeEventUs(aeEventLoop *eventLoop, long long microseconds,
        aeTimeProc *proc, void *clientData,
        aeEventFinalizerProc *finalizerProc)
{
    long long id = eventLoop->timeEventNextId++;
    aeTimeEvent *te;

    te = zmalloc(sizeof(*te));
    if (te == NULL) return AE_ERR;
    te->id = id;
    te->when_us = aeNowUs() + microseconds;
    te->timeProc = proc;
    te->finalizerProc = finalizerProc;
    te->clientData = clientData;
    if (te_push(eventLoop, te) != AE_OK) {
        zfree(te);
        return AE_ERR;
    }
    return id;
}

long long aeCreateTimeEvent(aeEventLoop *eventLoop, long long milliseconds,
        aeTimeProc *proc, void *clientData,
        aeEventFinalizerProc *finalizerProc)
{
    return aeCreateTimeEventUs(eventLoop, milliseconds * 1000, proc, clientData, finalizerProc);
}

int aeDeleteTimeEvent(aeEventLoop *eventLoop, long long id)
{
    for (int i = 0; i < eventLoop->timers_len; i++) {   /* rare: a linear find */
        if (eventLoop->timers[i]->id == id) {
            aeTimeEvent *te = te_remove(eventLoop, i);
            if (te->finalizerProc)
                te->finalizerProc(eventLoop, te->clientData);
            zfree(te);
            return AE_OK;
        }
    }
    return AE_ERR; /* NO event with the specified ID found */
}

/* The first timer to fire, or NULL if there are none. */
static aeTimeEvent *aeSearchNearestTimer(aeEventLoop *eventLoop)
{
    return eventLoop->timers_len ? eventLoop->timers[0] : NULL;
}

/* Process time events: every timer due within AE_TIMER_WINDOW_US, in deadline
 * order. Timers added or re-armed by the callbacks wait for the next pass (as in
 * the list version, which skipped ids above the pass's first one), so a 0 ms
 * re-arm cannot loop forever. */
static int processTimeEvents(aeEventLoop *eventLoop) {
    int processed = 0;
    long long maxId = eventLoop->timeEventNextId - 1;
    aeTimeEvent *later = NULL;   /* held back for the next pass, linked by next */
    /* The clock is monotonic: read it once per pass, and again only after a
     * callback ran. */
    long long now = aeNowUs();

    while (eventLoop->timers_len && now + AE_TIMER_WINDOW_US >= eventLoop->timers[0]->when_us) {
        aeTimeEvent *te = te_remove(eventLoop, 0);
        if (te->id > maxId) {   /* created during this pass */
            te->next = later;
            later = te;
            continue;
        }
        int retval = te->timeProc(eventLoop, te->id, te->clientData);
        processed++;
        now = aeNowUs();
        if (retval != AE_NOMORE) {
            te->when_us = now + (long long) retval * 1000;
            te->next = later;
            later = te;
        } else {
            if (te->finalizerProc)
                te->finalizerProc(eventLoop, te->clientData);
            zfree(te);
        }
    }
    while (later) {
        aeTimeEvent *te = later;
        later = te->next;
        if (te_push(eventLoop, te) != AE_OK) zfree(te);   /* out of memory: drop it */
    }
    return processed;
}

/* Process every pending time event, then every pending file event
 * (that may be registered by time event callbacks just processed).
 * Without special flags the function sleeps until some file event
 * fires, or when the next time event occurrs (if any).
 *
 * If flags is 0, the function does nothing and returns.
 * if flags has AE_ALL_EVENTS set, all the kind of events are processed.
 * if flags has AE_FILE_EVENTS set, file events are processed.
 * if flags has AE_TIME_EVENTS set, time events are processed.
 * if flags has AE_DONT_WAIT set the function returns ASAP until all
 * the events that's possible to process without to wait are processed.
 *
 * The function returns the number of events processed. */
int aeProcessEvents(aeEventLoop *eventLoop, int flags)
{
    int processed = 0, numevents;

    /* Nothing to do? return ASAP */
    if (!(flags & AE_TIME_EVENTS) && !(flags & AE_FILE_EVENTS)) return 0;

    /* Note that we want call select() even if there are no
     * file events to process as long as we want to process time
     * events, in order to sleep until the next time event is ready
     * to fire. */
    if (eventLoop->maxfd != -1 ||
        ((flags & AE_TIME_EVENTS) && !(flags & AE_DONT_WAIT))) {
        int j;
        aeTimeEvent *shortest = NULL;
        struct timeval tv, *tvp;

        if (flags & AE_TIME_EVENTS && !(flags & AE_DONT_WAIT))
            shortest = aeSearchNearestTimer(eventLoop);
        if (shortest) {
            /* Time missing for the nearest timer to fire, in microseconds:
             * the backends wait at the best precision they have. */
            long long left = shortest->when_us - aeNowUs();
            if (left < 0) left = 0;
            tvp = &tv;
            tvp->tv_sec = left / 1000000;
            tvp->tv_usec = left % 1000000;
        } else {
            /* If we have to check for events but need to return
             * ASAP because of AE_DONT_WAIT we need to se the timeout
             * to zero */
            if (flags & AE_DONT_WAIT) {
                tv.tv_sec = tv.tv_usec = 0;
                tvp = &tv;
            } else {
                /* Otherwise we can block */
                tvp = NULL; /* wait forever */
            }
        }

        numevents = 0;
        if (eventLoop->spin_us > 0 && (!tvp || tvp->tv_sec || tvp->tv_usec)) {
            /* Spin before sleeping: an idle wait would make whoever writes to
             * us next pay for a cross-CPU wakeup (see --busy-poll). */
            struct timeval zero = { 0, 0 };
            long long now = aeNowUs(), end = now + eventLoop->spin_us;
            if (shortest && shortest->when_us < end) end = shortest->when_us;
            while ((numevents = aeApiPoll(eventLoop, &zero)) == 0 &&
                   (now = aeNowUs()) < end && !eventLoop->stop)
                ;
            if (numevents == 0 && shortest) {
                long long left = shortest->when_us - now;
                if (left < 0) left = 0;
                tv.tv_sec = left / 1000000;
                tv.tv_usec = left % 1000000;
            }
        }
        if (numevents == 0) numevents = aeApiPoll(eventLoop, tvp);
        for (j = 0; j < numevents; j++) {
            aeFileEvent *fe = &eventLoop->events[eventLoop->fired[j].fd];
            int mask = eventLoop->fired[j].mask;
            int fd = eventLoop->fired[j].fd;
            int rfired = 0;

	    /* note the fe->mask & mask & ... code: maybe an already processed
             * event removed an element that fired and we still didn't
             * processed, so we check if the event is still valid. */
            if (fe->mask & mask & AE_READABLE) {
                rfired = 1;
                fe->rfileProc(eventLoop,fd,fe->clientData,mask);
            }
            if (fe->mask & mask & AE_WRITABLE) {
                if (!rfired || fe->wfileProc != fe->rfileProc)
                    fe->wfileProc(eventLoop,fd,fe->clientData,mask);
            }
            processed++;
        }
    }
    /* Check time events */
    if (flags & AE_TIME_EVENTS)
        processed += processTimeEvents(eventLoop);

    return processed; /* return the number of processed file/time events */
}

/* Wait for millseconds until the given file descriptor becomes
 * writable/readable/exception */
int aeWait(int fd, int mask, long long milliseconds) {
    struct pollfd pfd;
    int retmask = 0, retval;

    memset(&pfd, 0, sizeof(pfd));
    pfd.fd = fd;
    if (mask & AE_READABLE) pfd.events |= POLLIN;
    if (mask & AE_WRITABLE) pfd.events |= POLLOUT;

    if ((retval = poll(&pfd, 1, milliseconds))== 1) {
        if (pfd.revents & POLLIN) retmask |= AE_READABLE;
        if (pfd.revents & POLLOUT) retmask |= AE_WRITABLE;
	if (pfd.revents & POLLERR) retmask |= AE_WRITABLE;
        if (pfd.revents & POLLHUP) retmask |= AE_WRITABLE;
        return retmask;
    } else {
        return retval;
    }
}

void aeMain(aeEventLoop *eventLoop) {
    eventLoop->stop = 0;
    while (!eventLoop->stop) {
        if (eventLoop->beforesleep != NULL)
            eventLoop->beforesleep(eventLoop);
        aeProcessEvents(eventLoop, AE_ALL_EVENTS);
    }
}

char *aeGetApiName(void) {
    return aeApiName();
}

void aeSetBeforeSleepProc(aeEventLoop *eventLoop, aeBeforeSleepProc *beforesleep) {
    eventLoop->beforesleep = beforesleep;
}
