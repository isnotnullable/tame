/* Measuring what programs cost: processor cycles, wakeups, memory and graphics
 * card use, for whole processes and for each of their threads.
 *
 * Processor use is counted in cycles, which Windows adds up at every switch
 * between threads. Processor times are only as fine as its clock tick on some
 * versions, so many short wakeups can go uncounted in them. Both are given.
 *
 * Link with -lpdh. */
#ifndef MEASURE_H
#define MEASURE_H

#ifndef UNICODE
#  define UNICODE
#endif
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { MEASURE_PIDS = 64, MEASURE_THREADS = 12, MEASURE_OTHERS = 4 };

typedef struct {
    char   name[64];            /* its own name if it has one, and the module it began in */
    double core;                /* percent of one core */
    double wakeups;             /* times a second that it was switched to */
} MeasureThread;

typedef struct {
    char   name[64];
    double core;                /* percent of one core, above the baseline */
} MeasureOther;

typedef struct {
    double seconds;
    int    processes;           /* at the end */
    int    came, went;          /* processes that started or ended while measuring */
    double core;                /* percent of one core, from cycles; below 0: not known */
    double core_by_time;        /* the same from processor times */
    double wakeups;             /* a second, all threads */
    double private_mb, working_mb;
    int    handles, gdi, user;  /* objects it holds: Windows' own, for drawing, and windows */
    double gpu, gpu_dedicated_mb, gpu_shared_mb;    /* below 0: not known */
    int           thread_count; /* the busiest, first */
    MeasureThread threads[MEASURE_THREADS];
    int           other_count;  /* programs outside that did more than in the baseline */
    MeasureOther  others[MEASURE_OTHERS];
} Measure;

/* Finds how many cycles one core makes in a millisecond. Takes half a second. Call it first. */
int measure_init(void);

/* Remembers what every program on the PC does when nothing is being tested. */
void measure_baseline(DWORD ms);

/* Measures these processes for `ms`. The list may be made again at the end, so
 * that new children count: `list` fills in at most MEASURE_PIDS and returns how
 * many. Threads other than the caller's go on, so it can be called from any. */
typedef int (*MeasureList)(void *user, DWORD *pids);
void measure_run(MeasureList list, void *user, DWORD ms, Measure *out);

double measure_now_ms(void);

#ifdef __cplusplus
}
#endif

#endif
