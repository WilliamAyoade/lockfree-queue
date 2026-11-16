#ifndef LINCHECK_H
#define LINCHECK_H

#include <stddef.h>
#include <stdint.h>

/* One completed queue operation. inv/res are tickets from a single global counter, so
 * a.res < b.inv means a returned before b was called (real-time order). */
typedef enum { OP_ENQ = 0, OP_DEQ = 1, OP_DEQ_EMPTY = 2 } op_kind_t;

typedef struct {
    uint64_t inv;
    uint64_t res;
    uint64_t val; /* enqueued value, or dequeued value; unused for OP_DEQ_EMPTY */
    uint32_t kind;
    uint32_t thread;
} lin_op_t;

typedef enum {
    LIN_OK = 0,
    LIN_FRESH = 1,   /* dequeued a value never enqueued, or before its enqueue began */
    LIN_REPEAT = 2,  /* a value dequeued twice */
    LIN_ORDER = 3,   /* enq(a) before enq(b), but deq(b) before deq(a) (or a never dequeued) */
    LIN_WITNESS = 4, /* "empty" while some value was certainly in the queue */
    LIN_BAD_INPUT = 5 /* duplicate enqueued values: the pattern theorem needs unique values */
} lin_verdict_t;

typedef struct {
    lin_verdict_t verdict;
    size_t n_enq, n_deq, n_empty;
    char witness[320];
} lin_report_t;

/* O(n log n). Sound: every reported violation is a real one. */
lin_verdict_t lin_check(const lin_op_t *ops, size_t n, lin_report_t *rep);

/* Exhaustive search (Wing & Gong, memoised). Ground truth; only for small n (<= 20). */
int lin_brute(const lin_op_t *ops, size_t n);

/* 1 (default): empty-dequeue check uses the union of "certainly inside" intervals;
 * 0: single-witness form only. */
extern int lin_union_witness;

const char *lin_verdict_name(lin_verdict_t v);

#endif
