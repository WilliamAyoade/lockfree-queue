/* Linearizability checker for a FIFO queue with unique values.
 *
 * Checking linearizability is NP-complete in general, but a queue is data-independent, and with unique
 * values a history is linearizable iff it contains no instance of a few violation patterns
 * (Henzinger, Sezgin, Vafeiadis, CONCUR 2013). Each pattern is a statement about time intervals:
 *
 *   ORDER:   exists a, b:  enq(a).res < enq(b).inv  and  deq(b).res < deq(a).inv   (deq(a).inv = +inf if a
 *            is never dequeued)
 *   WITNESS: exists empty d, value v:  enq(v).res < d.inv  and  deq(v).inv > d.res
 *
 * Both have the shape "some x with key1(x) < t has key2(x) > u". Sort by key1, keep a prefix maximum of
 * key2, binary-search t: one O(log n) query per operation.
 *
 * WITNESS has a second, stronger form: the empty dequeue is wrong if its whole interval is covered by the
 * UNION of the intervals (enq(v).res, deq(v).inv) during which some value is certainly inside. The
 * single-witness form only asks whether ONE such interval covers it, and misses cases that need several
 * values to prove (test_checker measures both against exhaustive search). */
#include "lincheck.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define INF UINT64_MAX

int lin_union_witness = 1;

typedef struct {
    uint64_t val;
    uint64_t enq_inv, enq_res;
    uint64_t deq_inv, deq_res; /* INF when never dequeued */
} rec_t;

const char *lin_verdict_name(lin_verdict_t v) {
    switch (v) {
    case LIN_OK: return "ok";
    case LIN_FRESH: return "fresh";
    case LIN_REPEAT: return "repeat";
    case LIN_ORDER: return "order";
    case LIN_WITNESS: return "witness";
    case LIN_BAD_INPUT: return "bad_input";
    }
    return "?";
}

static int cmp_val(const void *a, const void *b) {
    uint64_t x = ((const lin_op_t *)a)->val, y = ((const lin_op_t *)b)->val;
    return (x > y) - (x < y);
}

static int cmp_rec_enq_res(const void *a, const void *b) {
    uint64_t x = ((const rec_t *)a)->enq_res, y = ((const rec_t *)b)->enq_res;
    return (x > y) - (x < y);
}

/* number of records with enq_res < t (records sorted by enq_res) */
static size_t prefix_before(const rec_t *r, size_t n, uint64_t t) {
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (r[mid].enq_res < t) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

lin_verdict_t lin_check(const lin_op_t *ops, size_t n, lin_report_t *rep) {
    lin_report_t local;
    if (!rep) rep = &local;
    memset(rep, 0, sizeof(*rep));

    size_t ne = 0, nd = 0, nz = 0;
    for (size_t i = 0; i < n; i++) {
        if (ops[i].kind == OP_ENQ) ne++;
        else if (ops[i].kind == OP_DEQ) nd++;
        else nz++;
    }
    rep->n_enq = ne; rep->n_deq = nd; rep->n_empty = nz;

    lin_op_t *enq = malloc((ne + 1) * sizeof(lin_op_t));
    lin_op_t *deq = malloc((nd + 1) * sizeof(lin_op_t));
    lin_op_t *emp = malloc((nz + 1) * sizeof(lin_op_t));
    rec_t *rec = malloc((ne + 1) * sizeof(rec_t));
    uint64_t *pmax = malloc((ne + 1) * sizeof(uint64_t));
    size_t *parg = malloc((ne + 1) * sizeof(size_t));
    if (!enq || !deq || !emp || !rec || !pmax || !parg) abort();

    size_t a = 0, b = 0, c = 0;
    for (size_t i = 0; i < n; i++) {
        if (ops[i].kind == OP_ENQ) enq[a++] = ops[i];
        else if (ops[i].kind == OP_DEQ) deq[b++] = ops[i];
        else emp[c++] = ops[i];
    }
    qsort(enq, ne, sizeof(lin_op_t), cmp_val);
    qsort(deq, nd, sizeof(lin_op_t), cmp_val);

    lin_verdict_t v = LIN_OK;

    for (size_t i = 1; i < ne && v == LIN_OK; i++) {
        if (enq[i].val == enq[i - 1].val) {
            v = LIN_BAD_INPUT;
            snprintf(rep->witness, sizeof rep->witness, "value %" PRIu64 " enqueued twice", enq[i].val);
        }
    }

    /* REPEAT */
    for (size_t i = 1; i < nd && v == LIN_OK; i++) {
        if (deq[i].val == deq[i - 1].val) {
            v = LIN_REPEAT;
            snprintf(rep->witness, sizeof rep->witness,
                     "value %#" PRIx64 " dequeued twice (threads %u and %u)", deq[i].val, deq[i - 1].thread,
                     deq[i].thread);
        }
    }

    /* FRESH, and join enq/deq per value (merge of two sorted lists) */
    size_t j = 0;
    for (size_t i = 0; i < ne; i++) {
        rec[i].val = enq[i].val;
        rec[i].enq_inv = enq[i].inv;
        rec[i].enq_res = enq[i].res;
        rec[i].deq_inv = INF;
        rec[i].deq_res = INF;
    }
    for (size_t i = 0; i < nd && v == LIN_OK; i++) {
        while (j < ne && enq[j].val < deq[i].val) j++;
        if (j == ne || enq[j].val != deq[i].val) {
            v = LIN_FRESH;
            snprintf(rep->witness, sizeof rep->witness,
                     "thread %u dequeued %#" PRIx64 ", which was never enqueued", deq[i].thread, deq[i].val);
        } else if (enq[j].inv > deq[i].res) {
            v = LIN_FRESH;
            snprintf(rep->witness, sizeof rep->witness,
                     "value %#" PRIx64 " dequeued at [%" PRIu64 ",%" PRIu64 "] before its enqueue began at %" PRIu64,
                     deq[i].val, deq[i].inv, deq[i].res, enq[j].inv);
        } else {
            rec[j].deq_inv = deq[i].inv;
            rec[j].deq_res = deq[i].res;
        }
    }

    if (v == LIN_OK && ne > 0) {
        qsort(rec, ne, sizeof(rec_t), cmp_rec_enq_res);
        for (size_t i = 0; i < ne; i++) {
            if (i == 0 || rec[i].deq_inv > pmax[i - 1]) {
                pmax[i] = rec[i].deq_inv;
                parg[i] = i;
            } else {
                pmax[i] = pmax[i - 1];
                parg[i] = parg[i - 1];
            }
        }

        /* ORDER: for each dequeued b, the latest-starting dequeue among values whose enqueue finished
         * before enq(b) began must not start after deq(b) finished. */
        for (size_t i = 0; i < ne && v == LIN_OK; i++) {
            if (rec[i].deq_res == INF) continue;
            size_t k = prefix_before(rec, ne, rec[i].enq_inv);
            if (k > 0 && pmax[k - 1] > rec[i].deq_res) {
                const rec_t *x = &rec[parg[k - 1]];
                v = LIN_ORDER;
                if (x->deq_inv == INF)
                    snprintf(rep->witness, sizeof rep->witness,
                             "%#" PRIx64 " was enqueued before %#" PRIx64 " but never dequeued, while %#" PRIx64
                             " was", x->val, rec[i].val, rec[i].val);
                else
                    snprintf(rep->witness, sizeof rep->witness,
                             "enq(%#" PRIx64 ") finished before enq(%#" PRIx64 ") began, but deq(%#" PRIx64
                             ") finished at %" PRIu64 " before deq(%#" PRIx64 ") began at %" PRIu64,
                             x->val, rec[i].val, rec[i].val, rec[i].deq_res, x->val, x->deq_inv);
            }
        }

        /* WITNESS: an empty dequeue d is wrong if some value's enqueue finished before d began and its
         * dequeue (if any) began after d finished. */
        for (size_t i = 0; i < nz && v == LIN_OK; i++) {
            size_t k = prefix_before(rec, ne, emp[i].inv);
            if (k > 0 && pmax[k - 1] > emp[i].res) {
                const rec_t *x = &rec[parg[k - 1]];
                v = LIN_WITNESS;
                snprintf(rep->witness, sizeof rep->witness,
                         "thread %u got empty at [%" PRIu64 ",%" PRIu64 "] while %#" PRIx64
                         " was in the queue (enqueued by %" PRIu64 ", dequeue began %s)",
                         emp[i].thread, emp[i].inv, emp[i].res, x->val, x->enq_res,
                         x->deq_inv == INF ? "never" : "later");
            }
        }

        /* WITNESS, union form: value v is certainly inside the queue during the open interval
         * (enq(v).res, deq(v).inv). An empty dequeue needs some instant of (d.inv, d.res) where the queue
         * can be empty, i.e. outside the union of those intervals. Merge them (already sorted by start),
         * then one binary search per empty dequeue. Tickets are distinct, so open intervals that touch
         * cannot share an endpoint. */
        if (lin_union_witness && v == LIN_OK && nz > 0) {
            uint64_t *ms = malloc(ne * sizeof(uint64_t)), *me = malloc(ne * sizeof(uint64_t));
            if (!ms || !me) abort();
            size_t m = 0;
            for (size_t i = 0; i < ne; i++) {
                uint64_t s = rec[i].enq_res, e = rec[i].deq_inv;
                if (e <= s) continue; /* dequeue began before the enqueue finished: never certainly inside */
                if (m > 0 && s < me[m - 1]) {
                    if (e > me[m - 1]) me[m - 1] = e;
                } else {
                    ms[m] = s;
                    me[m] = e;
                    m++;
                }
            }
            for (size_t i = 0; i < nz && v == LIN_OK; i++) {
                /* last merged interval starting before d.inv */
                size_t lo = 0, hi = m;
                while (lo < hi) {
                    size_t mid = lo + (hi - lo) / 2;
                    if (ms[mid] < emp[i].inv) lo = mid + 1;
                    else hi = mid;
                }
                if (lo > 0 && me[lo - 1] > emp[i].res) {
                    v = LIN_WITNESS;
                    snprintf(rep->witness, sizeof rep->witness,
                             "thread %u got empty at [%" PRIu64 ",%" PRIu64 "], but values were certainly in the "
                             "queue for all of (%" PRIu64 ",%s) (several values together)",
                             emp[i].thread, emp[i].inv, emp[i].res, ms[lo - 1],
                             me[lo - 1] == INF ? "end" : "later");
                }
            }
            free(ms);
            free(me);
        }
    }

    rep->verdict = v;
    free(enq); free(deq); free(emp); free(rec); free(pmax); free(parg);
    return v;
}

/* ---------- exhaustive search, for validating the fast checker on small histories ---------- */

#define BR_MAX 20
#define BR_TABLE (1u << 20)

typedef struct {
    const lin_op_t *ops;
    size_t n;
    uint64_t q[BR_MAX];
    size_t qh, qt;
    uint64_t *seen; /* hash set of visited (done-mask, queue contents) states */
} brute_t;

static uint64_t mix(uint64_t h, uint64_t x) {
    h ^= x + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    h *= 0xff51afd7ed558ccdULL;
    return h ^ (h >> 33);
}

static int seen_insert(brute_t *s, uint64_t key) {
    if (key == 0) key = 1;
    size_t i = key & (BR_TABLE - 1);
    while (s->seen[i]) {
        if (s->seen[i] == key) return 0;
        i = (i + 1) & (BR_TABLE - 1);
    }
    s->seen[i] = key;
    return 1;
}

static int brute_rec(brute_t *s, uint32_t done) {
    if (done == (1u << s->n) - 1) return 1;

    uint64_t key = mix(done, 0x51);
    for (size_t i = s->qh; i < s->qt; i++) key = mix(key, s->q[i]);
    key = mix(key, s->qt - s->qh);
    if (!seen_insert(s, key)) return 0;

    /* an op may go next only if no other pending op returned before it was called */
    uint64_t min_res = UINT64_MAX;
    for (size_t i = 0; i < s->n; i++)
        if (!(done >> i & 1) && s->ops[i].res < min_res) min_res = s->ops[i].res;

    for (size_t i = 0; i < s->n; i++) {
        if (done >> i & 1) continue;
        const lin_op_t *o = &s->ops[i];
        if (o->inv > min_res) continue;
        if (o->kind == OP_ENQ) {
            s->q[s->qt++] = o->val;
            if (brute_rec(s, done | 1u << i)) return 1;
            s->qt--;
        } else if (o->kind == OP_DEQ) {
            if (s->qh == s->qt || s->q[s->qh] != o->val) continue;
            s->qh++;
            if (brute_rec(s, done | 1u << i)) return 1;
            s->qh--;
        } else {
            if (s->qh != s->qt) continue;
            if (brute_rec(s, done | 1u << i)) return 1;
        }
    }
    return 0;
}

int lin_brute(const lin_op_t *ops, size_t n) {
    if (n > BR_MAX) abort();
    brute_t s = {.ops = ops, .n = n, .qh = 0, .qt = 0};
    s.seen = calloc(BR_TABLE, sizeof(uint64_t));
    if (!s.seen) abort();
    int ok = brute_rec(&s, 0);
    free(s.seen);
    return ok;
}
