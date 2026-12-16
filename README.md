# Lock-Free Concurrent Queue

A queue in C that many threads can use at once without locks, plus a checker that proves its runs were correct.

**C11 · atomics · hazard pointers · pthreads**

- **168M operations checked, 0 correctness violations**
- **The checker matches exhaustive search** on 300,000 random test histories
- **Caught an ordering bug in 60 of 60 runs** that checksum tests missed in all 60
- **About 35% faster than a mutex queue at 2 threads**, slower at 8 or more

![Throughput vs threads](results/throughput_vs_threads.png)

## Run it

```bash
make test           # stress tests, up to 8 producers and 8 consumers
make checker-test   # checker vs exhaustive search
make lincheck       # record real runs and check them
```

More: `make mutants RUNS=20 && python3 bench/plot_mutants.py` (seeded bugs and their chart), `make bench && make plot` (benchmarks and charts).

---

## How it works

![Queue structure with hazard pointers](results/diagram_queue.png)

- **Queue:** the Michael-Scott algorithm ([1996](https://www.cs.rochester.edu/~scott/papers/1996_PODC_queues.pdf)). A linked list whose `head` and `tail` move by compare-and-swap (CAS). A thread that finds `tail` lagging moves it forward, so no thread waits on another.
- **Memory safety:** hazard pointers. A thread marks the node it is reading, and a node is freed only when no thread has it marked. This also prevents ABA (a freed address being reused and mistaken for the old node).
- **Contention:** failed CAS loops back off exponentially (`src/backoff.h`).

<details>
<summary>Why hazard pointers, and the memory ordering of each operation</summary>

| Alternative | Why not used |
|---|---|
| Tagged pointers | Needs a double-width CAS, which C11 does not guarantee on every target |
| Epoch-based reclamation | Workable, but hazard pointers give per-node protection with simpler rules |

| Operation | Ordering | Why |
|---|---|---|
| Read `head` / `tail` / `next` | acquire | See the node's fields before using the pointer |
| Successful CAS | release | Publish the change before others see the new pointer |
| Failed CAS | relaxed | Nothing is published |
| Write node `value` before enqueue | relaxed | Node is unreachable until the `next` CAS succeeds |
| Read node `value` after the `head` CAS | relaxed | The dequeuer owns the node |
| Publish a hazard slot | release | Visible before any thread scans for hazards |
| Read hazard slots during a scan | acquire | See every hazard before deciding to free |

</details>

## How it is checked

| Test | What it catches | What it misses |
|---|---|---|
| Stress suite (`test/`) | Lost or duplicated values (count, sum, XOR) | Wrong order, false "empty" |
| Linearizability checker (`verify/lincheck.c`) | Any run that no correct one-at-a-time queue could produce | Bugs a run never triggers |

**The checker in one line:** with unique values, a queue run is correct exactly when it has none of four patterns (a value from nowhere, a value twice, two values out of order, a false "empty"; Henzinger et al., 2013). Each is a question about time intervals, so the check is a sort and a sweep: O(n log n), 0.37 s for 4M operations.

**Seeded bugs:** 8 deliberate bugs (`-DMUTANT=1..8`), 20 runs each under six test setups. "Poison" overwrites freed memory; "recycle" reuses freed addresses at once.

![Seeded bugs caught by each test](results/seeded_bugs.png)

Four bugs were never caught. Two only affect progress, not correctness, so no correctness checker can see them. The other two are real bugs these runs did not trigger; ruling them out needs a memory-model checker such as GenMC. Full write-up: [results/VERIFY.md](results/VERIFY.md).

## Benchmarks

Millions of operations per second, equal producers and consumers, 8-core Mac, 5 runs each:

| Threads | 1 | 2 | 4 | 8 | 16 |
|---|---:|---:|---:|---:|---:|
| Mutex | **17.8** | 14.2 | 13.6 | **11.4** | **11.1** |
| Lock-free | 17.4 | **19.2** | **16.6** | 10.0 | 7.6 |

Lock-free wins at 2–4 threads because threads don't queue on one lock. At 8+ threads, CAS retries on the shared pointers cost more than the lock does. 
## Limitations

- Freeing retired nodes takes a mutex. Enqueue and dequeue themselves are lock-free.
- Unbounded: memory grows with the backlog.
- Slower than a mutex queue at high thread counts on this machine.
- ThreadSanitizer and AddressSanitizer crashed at startup with Apple clang 15, so use-after-free was tested with the poison and recycle modes in `verify/` instead.

## Layout

```
src/       lock-free queue, mutex baseline, hazard pointers, backoff
test/      stress tests
verify/    linearizability checker, recorder, seeded-bug matrix
bench/     benchmarks and plots
results/   charts, CSVs, verification write-up
```

MIT License.
