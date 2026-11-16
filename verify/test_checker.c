/* Tests for the fast checker: hand-built histories for each pattern, then random small histories
 * cross-checked against exhaustive search. Disagreements are counted, never hidden:
 *   unsound   = fast checker reports a violation the exhaustive search says is linearizable (a bug)
 *   missed    = fast checker says ok but the history is not linearizable (the single-witness gap) */
#include "lincheck.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;

#define E(i, r, v) {(i), (r), (v), OP_ENQ, 0}
#define D(i, r, v) {(i), (r), (v), OP_DEQ, 1}
#define Z(i, r) {(i), (r), 0, OP_DEQ_EMPTY, 2}

static void expect(const char *name, const lin_op_t *ops, size_t n, lin_verdict_t want) {
    lin_report_t rep;
    lin_verdict_t got = lin_check(ops, n, &rep);
    int brute = lin_brute(ops, n);
    int ok = got == want && brute == (want == LIN_OK);
    printf("%s %-46s fast=%-8s brute=%s%s%s\n", ok ? "PASS" : "FAIL", name, lin_verdict_name(got),
           brute ? "linearizable" : "not-linearizable", rep.witness[0] ? "  | " : "", rep.witness);
    if (!ok) failures++;
}

static void unit_tests(void) {
    /* sequential FIFO */
    lin_op_t a[] = {E(1, 2, 10), E(3, 4, 20), D(5, 6, 10), D(7, 8, 20), Z(9, 10)};
    expect("sequential FIFO", a, 5, LIN_OK);

    /* overlapping enqueues may be dequeued in either order */
    lin_op_t b[] = {E(1, 4, 10), E(2, 3, 20), D(5, 6, 20), D(7, 8, 10)};
    expect("overlapping enqueues, either order", b, 4, LIN_OK);

    /* empty dequeue overlapping the enqueue may linearize first */
    lin_op_t c[] = {E(1, 4, 10), Z(2, 3), D(5, 6, 10)};
    expect("empty overlapping an enqueue", c, 3, LIN_OK);

    lin_op_t d[] = {E(1, 2, 10), E(3, 4, 20), D(5, 6, 20), D(7, 8, 10)};
    expect("ORDER: strictly ordered enqueues, swapped", d, 4, LIN_ORDER);

    lin_op_t e[] = {E(1, 2, 10), E(3, 4, 20), D(5, 6, 20)};
    expect("ORDER: older value never dequeued", e, 3, LIN_ORDER);

    lin_op_t f[] = {E(1, 2, 10), D(3, 4, 10), D(5, 6, 10)};
    expect("REPEAT: value dequeued twice", f, 3, LIN_REPEAT);

    lin_op_t g[] = {D(1, 2, 10), E(3, 4, 10)};
    expect("FRESH: dequeued before its enqueue began", g, 2, LIN_FRESH);

    lin_op_t h[] = {E(1, 2, 10), D(3, 4, 99)};
    expect("FRESH: value never enqueued", h, 2, LIN_FRESH);

    lin_op_t i[] = {E(1, 2, 10), Z(3, 4), D(5, 6, 10)};
    expect("WITNESS: empty while 10 was inside", i, 3, LIN_WITNESS);

    lin_op_t j[] = {E(1, 2, 10), D(3, 6, 10), Z(4, 5)};
    expect("empty inside the dequeue of the only value", j, 3, LIN_OK);
}

/* --- random histories --- */

static uint64_t rng = 88172645463325252ULL;
static uint64_t rnd(void) {
    rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
    return rng;
}

/* Build a linearizable history: run a sequential queue, give op k the linearization point 100k, then
 * widen each op into a random interval around its point. Endpoints are made distinct. */
static size_t gen_history(lin_op_t *ops, size_t n, unsigned width) {
    uint64_t q[64];
    size_t qh = 0, qt = 0;
    uint64_t next_val = 1;
    for (size_t k = 0; k < n; k++) {
        uint64_t p = 1000 * (k + 1);
        uint64_t lo = (rnd() % (width + 1)) * 10 + 1 + k % 7;
        uint64_t hi = (rnd() % (width + 1)) * 10 + 1 + (k * 3) % 7;
        ops[k].inv = p - lo * 10 - (rnd() % 5);
        ops[k].res = p + hi * 10 + (rnd() % 5);
        ops[k].thread = (uint32_t)k;
        int r = (int)(rnd() % 10);
        if (r < 5 || qh == qt) {
            if (r >= 8 && qh == qt) {
                ops[k].kind = OP_DEQ_EMPTY;
                ops[k].val = 0;
            } else {
                ops[k].kind = OP_ENQ;
                ops[k].val = next_val;
                q[qt++] = next_val++;
            }
        } else {
            ops[k].kind = OP_DEQ;
            ops[k].val = q[qh++];
        }
    }
    /* make all endpoints distinct */
    for (size_t k = 0; k < n; k++) {
        ops[k].inv = ops[k].inv * 64 + 2 * k;
        ops[k].res = ops[k].res * 64 + 2 * k + 1;
    }
    return n;
}

/* perturb so the history is often (not always) non-linearizable */
static void perturb(lin_op_t *ops, size_t n) {
    size_t i = rnd() % n, j = rnd() % n;
    switch (rnd() % 4) {
    case 0: /* swap two dequeued values */
        if (ops[i].kind == OP_DEQ && ops[j].kind == OP_DEQ) {
            uint64_t t = ops[i].val; ops[i].val = ops[j].val; ops[j].val = t;
        }
        break;
    case 1: /* a dequeue claims empty */
        if (ops[i].kind == OP_DEQ) { ops[i].kind = OP_DEQ_EMPTY; ops[i].val = 0; }
        break;
    case 2: /* shift an operation in time */
        { uint64_t d = (rnd() % 3000) * 64; ops[i].inv += d; ops[i].res += d; }
        break;
    case 3: /* an empty claims a later value */
        if (ops[i].kind == OP_DEQ_EMPTY && ops[j].kind == OP_ENQ) { ops[i].kind = OP_DEQ; ops[i].val = ops[j].val; }
        break;
    }
}

static int random_suite(int trials, uint64_t seed);

int main(int argc, char **argv) {
    int trials = argc > 1 ? atoi(argv[1]) : 20000;
    unit_tests();
    printf("\n== empty-dequeue check: single witness ==");
    lin_union_witness = 0;
    int single_missed = random_suite(trials, 88172645463325252ULL);
    printf("\n== empty-dequeue check: union of intervals ==");
    lin_union_witness = 1;
    int union_missed = random_suite(trials, 88172645463325252ULL);
    printf("\nSUMMARY single_missed=%d union_missed=%d trials=%d\n", single_missed, union_missed, trials);
    printf("RESULT %s\n", failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}

static int random_suite(int trials, uint64_t seed) {
    rng = seed;

    long both_ok = 0, both_bad = 0, unsound = 0, missed = 0;
    long missed_by_kind[6] = {0};
    lin_op_t ops[16], keep_missed[16];
    size_t keep_n = 0;
    for (int t = 0; t < trials; t++) {
        size_t n = 4 + rnd() % 11; /* 4..14 ops */
        int cls = t % 3; /* 0 linearizable by construction, 1 perturbed, 2 unstructured */
        int perturbed = cls != 0;
        if (cls < 2) {
            gen_history(ops, n, 1 + (unsigned)(rnd() % 6));
            if (cls == 1) perturb(ops, n);
        } else {
            /* unstructured: random intervals, ~half enqueues of unique values, dequeues of any of
             * them (each at most once) or empty */
            uint64_t vals[16]; size_t nv = 0, used = 0;
            for (size_t k = 0; k < n; k++) {
                uint64_t s = rnd() % 400, len = 1 + rnd() % 120;
                ops[k].inv = s * 64 + 2 * k;
                ops[k].res = (s + len) * 64 + 2 * k + 1;
                ops[k].thread = (uint32_t)k;
                if (k < n / 2) { ops[k].kind = OP_ENQ; ops[k].val = k + 1; vals[nv++] = k + 1; }
                else if (used < nv && rnd() % 3) { ops[k].kind = OP_DEQ; ops[k].val = vals[used++]; }
                else { ops[k].kind = OP_DEQ_EMPTY; ops[k].val = 0; }
            }
            /* shuffle which values the dequeues get */
            for (size_t k = n / 2; k < n; k++) {
                size_t m = n / 2 + rnd() % (n - n / 2);
                if (ops[k].kind == OP_DEQ && ops[m].kind == OP_DEQ) {
                    uint64_t tv = ops[k].val; ops[k].val = ops[m].val; ops[m].val = tv;
                }
            }
        }

        /* skip histories with duplicate dequeues of the same value only if both agree; keep all */
        lin_report_t rep;
        lin_verdict_t fast = lin_check(ops, n, &rep);
        int brute = lin_brute(ops, n);
        if (!perturbed && (!brute || fast != LIN_OK)) {
            printf("FAIL generator produced a history judged non-linearizable (fast=%s brute=%d)\n",
                   lin_verdict_name(fast), brute);
            failures++;
        }
        if (fast == LIN_OK && brute) both_ok++;
        else if (fast != LIN_OK && !brute) both_bad++;
        else if (fast != LIN_OK && brute) { unsound++; failures++; }
        else {
            missed++;
            if (!keep_n) { memcpy(keep_missed, ops, n * sizeof(lin_op_t)); keep_n = n; }
            size_t e = 0;
            for (size_t k = 0; k < n; k++) e += ops[k].kind == OP_DEQ_EMPTY;
            missed_by_kind[e > 0 ? 1 : 0]++;
        }
    }

    printf("\nrandom histories: %d (4-14 ops; thirds: by construction, perturbed, unstructured)\n", trials);
    printf("  agree linearizable:     %ld\n", both_ok);
    printf("  agree NOT linearizable: %ld\n", both_bad);
    printf("  unsound (fast wrong):   %ld\n", unsound);
    printf("  missed by fast checker: %ld (%ld involve an empty dequeue)\n", missed, missed_by_kind[1]);
    if (keep_n) {
        printf("  first missed history (inv,res,kind,val):\n");
        for (size_t k = 0; k < keep_n; k++)
            printf("    [%llu,%llu] %s %llu\n", (unsigned long long)keep_missed[k].inv,
                   (unsigned long long)keep_missed[k].res,
                   keep_missed[k].kind == OP_ENQ ? "enq" : keep_missed[k].kind == OP_DEQ ? "deq" : "empty",
                   (unsigned long long)keep_missed[k].val);
    }
    return (int)missed;
}
