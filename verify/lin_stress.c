/* Record a real multi-threaded run of a queue and check it for linearizability.
 *
 *   lin_stress [mode] [threads_a] [threads_b] [ops] [queue] [seed]
 *     mode  split : threads_a producers, threads_b consumers (consumers record "empty" results too)
 *           mixed : threads_a threads that randomly enqueue or dequeue (threads_b ignored)
 *     queue lockfree | mutex
 *
 * Every operation takes a ticket from one global counter before the call and after it returns, so
 * a.res < b.inv is a real-time "a finished before b started". The counter is one extra contended atomic,
 * which perturbs scheduling a little; it never makes the checker report a violation that did not happen.
 * Prints one JSON line. Exit 0 = linearizable, 1 = violation found, 2 = setup error. */
#include "lincheck.h"
#include "lockfree_queue.h"
#include "queue.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static _Atomic uint64_t g_clock = 1;
static inline uint64_t tick(void) { return atomic_fetch_add_explicit(&g_clock, 1, memory_order_seq_cst); }

typedef struct {
    const queue_ops_t *ops;
    queue_t *q;
    int mixed;
    int producers;
    uint64_t ops_per_thread;
    _Atomic int producers_done;
    _Atomic uint64_t enq_total, deq_total;
} ctx_t;

typedef struct {
    ctx_t *ctx;
    uint32_t id;
    int role; /* 0 producer, 1 consumer, 2 mixed */
    uint64_t seed;
    lin_op_t *log;
    size_t n, cap;
} worker_t;

static inline uint64_t xs(uint64_t *s) {
    *s ^= *s << 13; *s ^= *s >> 7; *s ^= *s << 17;
    return *s;
}

static inline void rec(worker_t *w, uint64_t inv, uint64_t res, uint64_t val, uint32_t kind) {
    if (w->n < w->cap) w->log[w->n++] = (lin_op_t){inv, res, val, kind, w->id};
}

static inline uint64_t value_of(uint32_t id, uint64_t i) { return ((uint64_t)(id + 1) << 40) | (i + 1); }

static void *worker(void *arg) {
    worker_t *w = arg;
    ctx_t *c = w->ctx;
    lockfree_queue_thread_init();
    uint64_t v;

    if (w->role == 0) {
        for (uint64_t i = 0; i < c->ops_per_thread; i++) {
            uint64_t val = value_of(w->id, i);
            uint64_t a = tick();
            c->ops->enqueue(c->q, val);
            uint64_t b = tick();
            rec(w, a, b, val, OP_ENQ);
        }
        atomic_fetch_add(&c->producers_done, 1);
    } else if (w->role == 1) {
        uint64_t empties = 0;
        for (;;) {
            int done = atomic_load(&c->producers_done) >= c->producers;
            uint64_t a = tick();
            int ok = c->ops->dequeue(c->q, &v);
            uint64_t b = tick();
            if (ok) {
                rec(w, a, b, v, OP_DEQ);
            } else {
                if (empties++ < c->ops_per_thread) rec(w, a, b, 0, OP_DEQ_EMPTY);
                if (done) break; /* empty after every producer finished: drained */
            }
        }
    } else {
        uint64_t mine = 0, i = 0;
        while (i < c->ops_per_thread) {
            if (xs(&w->seed) % 2 == 0) {
                uint64_t val = value_of(w->id, mine++);
                uint64_t a = tick();
                c->ops->enqueue(c->q, val);
                uint64_t b = tick();
                rec(w, a, b, val, OP_ENQ);
            } else {
                uint64_t a = tick();
                int ok = c->ops->dequeue(c->q, &v);
                uint64_t b = tick();
                rec(w, a, b, ok ? v : 0, ok ? OP_DEQ : OP_DEQ_EMPTY);
            }
            i++;
        }
    }
    lockfree_queue_thread_shutdown();
    return NULL;
}

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

int main(int argc, char **argv) {
    const char *mode = argc > 1 ? argv[1] : "split";
    int ta = argc > 2 ? atoi(argv[2]) : 4;
    int tb = argc > 3 ? atoi(argv[3]) : 4;
    uint64_t opt = argc > 4 ? strtoull(argv[4], NULL, 10) : 250000;
    const char *qname = argc > 5 ? argv[5] : "lockfree";
    uint64_t seed = argc > 6 ? strtoull(argv[6], NULL, 10) : 1;

    ctx_t c;
    memset(&c, 0, sizeof c);
    c.ops = strcmp(qname, "mutex") == 0 ? &mutex_queue_ops : &lockfree_queue_ops;
    c.mixed = strcmp(mode, "mixed") == 0;
    c.producers = c.mixed ? 0 : ta;
    c.ops_per_thread = opt;
    c.q = c.ops->create();
    if (!c.q) return 2;

    int nt = c.mixed ? ta : ta + tb;
    worker_t *ws = calloc(nt, sizeof(worker_t));
    pthread_t *th = calloc(nt, sizeof(pthread_t));
    for (int i = 0; i < nt; i++) {
        ws[i].ctx = &c;
        ws[i].id = (uint32_t)i;
        ws[i].role = c.mixed ? 2 : (i < ta ? 0 : 1);
        ws[i].seed = seed * 0x9E3779B97F4A7C15ULL + i + 1;
        /* consumers: their dequeues plus up to opt recorded empties */
        ws[i].cap = ws[i].role == 1 ? (size_t)(opt * ta + opt) : (size_t)opt;
        ws[i].log = malloc(ws[i].cap * sizeof(lin_op_t));
        if (!ws[i].log) return 2;
    }

    double t0 = now_s();
    for (int i = 0; i < nt; i++) pthread_create(&th[i], NULL, worker, &ws[i]);
    for (int i = 0; i < nt; i++) pthread_join(th[i], NULL);
    double t1 = now_s();

    /* mixed mode: drain what is left, as a final sequential consumer, so every value is accounted for */
    worker_t drain = {.ctx = &c, .id = (uint32_t)nt, .role = 1, .cap = (size_t)opt * nt + 1};
    drain.log = malloc(drain.cap * sizeof(lin_op_t));
    {
        uint64_t v;
        for (;;) {
            uint64_t a = tick();
            int ok = c.ops->dequeue(c.q, &v);
            uint64_t b = tick();
            rec(&drain, a, b, ok ? v : 0, ok ? OP_DEQ : OP_DEQ_EMPTY);
            if (!ok) break;
        }
    }

    size_t total = drain.n;
    for (int i = 0; i < nt; i++) total += ws[i].n;
    lin_op_t *all = malloc(total * sizeof(lin_op_t));
    size_t k = 0;
    for (int i = 0; i < nt; i++) { memcpy(all + k, ws[i].log, ws[i].n * sizeof(lin_op_t)); k += ws[i].n; }
    memcpy(all + k, drain.log, drain.n * sizeof(lin_op_t));

    lin_report_t rep;
    double t2 = now_s();
    lin_verdict_t v = lin_check(all, total, &rep);
    double t3 = now_s();

    char esc[400];
    size_t e = 0;
    for (const char *p = rep.witness; *p && e < sizeof esc - 2; p++) {
        if (*p == '"' || *p == '\\') esc[e++] = '\\';
        esc[e++] = *p;
    }
    esc[e] = 0;
    printf("{\"queue\":\"%s\",\"mode\":\"%s\",\"threads\":%d,\"ops\":%zu,\"enq\":%zu,\"deq\":%zu,\"empty\":%zu,"
           "\"run_s\":%.3f,\"check_s\":%.3f,\"verdict\":\"%s\",\"witness\":\"%s\"}\n",
           c.ops->name, mode, nt, total, rep.n_enq, rep.n_deq, rep.n_empty, t1 - t0, t3 - t2,
           lin_verdict_name(v), esc);

    c.ops->destroy(c.q);
    return v == LIN_OK ? 0 : 1;
}
