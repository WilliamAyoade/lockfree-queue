# Checking the checker: linearizability and seeded bugs

Measured 2026-11-16 on an Apple M3 Pro (11 cores), Apple clang 15, `-O2`.
Reproduce: `make checker-test`, `make lincheck`, `make mutants RUNS=20`.

## 1. From a search problem to a geometry problem

The original tests treat the queue as a bag: count, sum and XOR of dequeued values. That proves nothing was
lost or duplicated. It says nothing about **order**, or about a dequeue that wrongly answers "empty".

The right notion is **linearizability**: each concurrent run must match some legal sequential FIFO run that
respects real-time order. Checking that is NP-complete in general (an ordering search). But a queue never
looks at its values, and when every value is unique, a history is linearizable exactly when it contains
none of a few small patterns (Henzinger, Sezgin & Vafeiadis, CONCUR 2013). Each pattern is a statement about
time intervals:

| Pattern | Violation |
|---|---|
| fresh | a dequeue returns a value never enqueued, or before its enqueue began |
| repeat | a value is dequeued twice |
| order | enq(a) finished before enq(b) began, yet deq(b) finished before deq(a) began (or a is never dequeued) |
| empty | a dequeue answered "empty" while the queue was certainly non-empty for its whole call |

"order" becomes: sort values by when their enqueue finished, keep a running maximum of when their dequeue
began, and binary-search each value. That's one O(log n) query per operation, O(n log n) overall.

"empty" took two attempts. The first version asked whether **one** value was certainly inside for the whole
empty call. Exhaustive search showed that misses cases where no single value covers the call but **several
together** do. The fix is to give each value the open interval (enq finished, deq began) during which it is
certainly inside, merge those intervals, and check whether their **union** covers the empty call. That is
still O(n log n).

**Validation against exhaustive search** (Wing & Gong style, memoised), on 300,000 random histories of
4-14 operations (one third linearizable by construction, one third perturbed, one third unstructured):

| Empty check | Agree: linearizable | Agree: not | False reports | Missed |
|---|---:|---:|---:|---:|
| single witness | 192,765 | 107,116 | 0 | 119 (all involve an "empty") |
| union of intervals | 192,765 | 107,235 | **0** | **0** |

**Speed:** a recorded history of 4,000,005 operations (8 producers, 4 consumers) is checked in 0.37 s.

## 2. The real queue

Each operation takes a ticket from one global atomic counter before it is called and after it returns, so
`a.res < b.inv` really means *a finished before b started*. Across 60 recorded runs (split
producer/consumer and mixed threads, 2-16 threads, three builds), **168,028,090 operations** were checked,
with **0 violations**. The default build is unchanged: with `MUTANT` unset it compiles to the same assembly
as before this work (checked with `diff`).

## 3. Measuring the tests: eight seeded bugs

Each bug is a compile-time switch (`-DMUTANT=k`). Each cell is 20 fresh processes. `+poison`: freed nodes
are overwritten and kept in a quarantine. `+recycle`: freed addresses go straight back to the next enqueue.
The linearizability runs use the checksum suite's heaviest load (8P/8C, 8P/4C, 250k ops per producer).

| # | Seeded bug | checksum | +poison | +recycle | lincheck | +poison | +recycle | Patterns |
|---|---|---|---|---|---|---|---|---|
| 0 | none (the real queue) | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | |
| 1 | hazard pointer published but never re-validated | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | |
| 2 | retired nodes freed immediately | 2/20 crash | 0/20 | **20/20** crash | 9/20 crash | 0/20 | 10/20 | repeat, order |
| 3 | value read after its hazard is cleared | 19/20 | 19/20 | 20/20 | 15/20 | 14/20 | 9/20 | fresh x26, repeat x12 |
| 4 | "empty" without checking for a lagging tail | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | |
| 5 | node linked with a plain store, not a CAS | 20/20 crash | 20/20 | 20/20 | 20/20 crash | 20/20 | 20/20 | |
| 6 | node published with relaxed ordering | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | |
| 7 | dequeuer does not help a lagging tail | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | |
| 8 | elimination backoff (a stack trick) on a queue | **0/20** | **0/20** | **0/20** | **20/20** | **20/20** | **20/20** | order x60 |

Raw data: `results/mutation_matrix.csv` (1,080 runs).

## 4. What the matrix says

- **Bug 8 is invisible to the original tests and caught every time by the new one.** Elimination backoff
  is a correct speed-up for a stack: a push and a pop that meet can cancel without touching the stack. On a
  queue, the dequeuer gets the newest value while older ones are still waiting. Nothing is lost or
  duplicated, so the checksum passes 60/60. The checker names the pair of values that came out in the wrong
  order, 60/60.
- **The instrument that seemed obvious made things worse.** A quarantine that poisons freed memory (a
  homemade AddressSanitizer, since ASan and TSan from Apple clang 15 crash at startup on this macOS, even on
  an empty program) took bug 2 from 9/20 to 0/20. The reason is in the algorithm: a Michael-Scott dequeuer
  re-checks `head` before using anything it read, so garbage read from freed memory is thrown away.
  Premature free hurts this queue only when an address is **reused** (ABA). The quarantine delays reuse and
  hides the bug. The inverse instrument, handing freed addresses straight back, took the checksum suite's
  detection of bug 2 from 2/20 to 20/20.
- **Load matters more than the instrument.** At a lighter load (100k ops per thread) the checker caught bug 3
  in 0 of 2 runs. At the checksum suite's load, it was caught 15/20 (and 5/5 in a separate check).
- **Bugs 4 and 7 are not safety bugs.** The lagging-tail state exists only between an enqueuer's linking
  CAS and its own tail update. During that window the enqueue has not returned, and no dequeuer can take the
  new node. So an "empty" answered then can be ordered before that enqueue, and every history bug 4 produces
  is still linearizable. Helping the tail along is there for lock-freedom (progress), not correctness. A
  safety checker cannot see it, by definition.
- **Bugs 1 and 6 are real and were never exposed (0/120 each).** Bug 1 needs a reclamation scan to land in a
  window of a few instructions. Bug 6 is a C11 memory-model violation that the M3 hardware did not exhibit in
  these runs. Testing cannot show these are absent. That needs a model checker over the memory model
  (such as GenMC), which is the honest next step.

## 5. Cost

Median wall time per run: checksum suite 2.15 s (it also runs the mutex queue); recorded linearizability
run 0.60 s, including the check.
