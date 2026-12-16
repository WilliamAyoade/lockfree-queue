# Lock-Free Concurrent Queue

A C queue that many threads use concurrently without locks, and a checker that tests each recorded run for correctness.

**C11 · atomics · hazard pointers · pthreads**

- **168M operations checked, 0 correctness errors**
- **Checker agrees with brute-force search** on 300,000 random test cases
- **Ordering bug caught in 60 of 60 runs;** checksum tests caught it in 0
- **35% faster than a lock-based queue at 2 threads,** slower at 8+

![Throughput vs threads](results/throughput_vs_threads.png)

## Run it

```bash
make test           # stress tests, up to 8 producers and 8 consumers
make checker-test   # checker vs brute-force search
make lincheck       # record runs and check them
```

Also: `make mutants RUNS=20 && python3 bench/plot_mutants.py` (seeded bugs, chart); `make bench && make plot` (benchmarks, charts).

---

## How it works

![Queue structure with hazard pointers](results/diagram_queue.png)

- **Queue:** Michael-Scott algorithm ([1996](https://www.cs.rochester.edu/~scott/papers/1996_PODC_queues.pdf)). A linked list; `head` and `tail` advance by compare-and-swap (CAS). A thread that finds `tail` behind advances it, so no thread waits on another.
- **Memory safety:** hazard pointers. A thread marks the node it reads; a node is freed only when no thread marks it. This also prevents ABA (a freed address reused and mistaken for the old node).
- **Contention:** failed CAS attempts back off exponentially (`src/backoff.h`).

<details>
<summary>Why hazard pointers; memory ordering per operation</summary>

| Alternative | Reason not used |
|---|---|
| Tagged pointers | Needs double-width CAS, which C11 does not guarantee on all targets |
| Epoch-based reclamation | Hazard pointers give per-node protection with simpler rules |

| Operation | Ordering | Reason |
|---|---|---|
| Read `head` / `tail` / `next` | acquire | Node fields are visible before the pointer is used |
| Successful CAS | release | Change is visible before the new pointer |
| Failed CAS | relaxed | Nothing is published |
| Write node `value` before enqueue | relaxed | Node is unreachable until the `next` CAS succeeds |
| Read node `value` after the `head` CAS | relaxed | The dequeuer owns the node |
| Publish a hazard slot | release | Visible before any hazard scan |
| Read hazard slots during a scan | acquire | All hazards are visible before a free |

</details>

## How it is checked

| Test | Detects | Misses |
|---|---|---|
| Stress suite (`test/`) | Lost or duplicated values (count, sum, XOR) | Wrong order, false "empty" |
| Linearizability checker (`verify/lincheck.c`) | Any run no sequential queue could produce | Bugs a run does not trigger |

**Checker:** with unique values, a queue run is correct if and only if it contains none of four patterns: a value from nowhere, a value returned twice, two values out of order, a false "empty" (Henzinger et al., 2013). Each pattern is a condition on time intervals, so the check is a sort and a sweep: O(n log n), 0.37 s for 4M operations.

**Seeded bugs:** 8 bugs (`-DMUTANT=1..8`), 20 runs each under six setups. "Poison" overwrites freed memory; "recycle" reuses freed addresses immediately.

![Seeded bugs caught by each test](results/seeded_bugs.png)

Four bugs were not caught. Two cause only stalls, which no correctness checker detects. Two are correctness bugs these runs did not trigger; excluding them requires a memory-model checker such as GenMC. Details: [results/VERIFY.md](results/VERIFY.md).

## Benchmarks

Million operations per second; equal producers and consumers; 8-core Mac; 5 runs each:

| Threads | 1 | 2 | 4 | 8 | 16 |
|---|---:|---:|---:|---:|---:|
| Mutex | **17.8** | 14.2 | 13.6 | **11.4** | **11.1** |
| Lock-free | 17.4 | **19.2** | **16.6** | 10.0 | 7.6 |

At 2–4 threads lock-free is faster because threads do not wait on one lock. At 8+ threads, CAS retries on the shared pointers cost more than the lock.

## Limitations

- Freeing retired nodes takes a mutex; enqueue and dequeue are lock-free.
- Unbounded: memory grows with the backlog.
- Slower than the mutex queue at 8+ threads on this machine.
- ThreadSanitizer and AddressSanitizer crash at startup with Apple clang 15; use-after-free was tested with the poison and recycle modes in `verify/`.

## Layout

```
src/       lock-free queue, mutex baseline, hazard pointers, backoff
test/      stress tests
verify/    linearizability checker, recorder, seeded-bug matrix
bench/     benchmarks and plots
results/   charts, CSVs, verification write-up
```

MIT License.
