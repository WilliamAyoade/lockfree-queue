#include "../src/queue.h"
#include "../src/lockfree_queue.h"

#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define BENCH_OPS 2000000
#define BENCH_RUNS 5

typedef struct {
    const queue_ops_t *ops;
    queue_t *queue;
    int num_producers;
    int num_consumers;
    _Atomic int producers_done;
    _Atomic uint64_t ops_completed;
} bench_shared_t;

typedef struct {
    bench_shared_t *shared;
    int role; /* 0 = producer, 1 = consumer */
    int thread_id;
} bench_worker_arg_t;

typedef struct {
    double throughput;
    double avg_latency_ns;
} bench_result_t;

static double now_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void *bench_worker(void *arg) {
    bench_worker_arg_t *w = arg;
    bench_shared_t *shared = w->shared;
    lockfree_queue_thread_init();

    if (w->role == 0) {
        uint64_t base = (uint64_t)w->thread_id;
        uint64_t stride = (uint64_t)shared->num_producers;
        uint64_t per_producer = BENCH_OPS / (uint64_t)shared->num_producers;

        for (uint64_t i = 0; i < per_producer; i++) {
            shared->ops->enqueue(shared->queue, base + i * stride);
            atomic_fetch_add_explicit(&shared->ops_completed, 1, memory_order_relaxed);
        }
        atomic_fetch_add_explicit(&shared->producers_done, 1, memory_order_release);
    } else {
        uint64_t consumed = 0;
        uint64_t target = BENCH_OPS / (uint64_t)shared->num_consumers;

        while (consumed < target) {
            uint64_t value;
            if (shared->ops->dequeue(shared->queue, &value)) {
                consumed++;
                atomic_fetch_add_explicit(&shared->ops_completed, 1, memory_order_relaxed);
                continue;
            }
            if (atomic_load_explicit(&shared->producers_done, memory_order_acquire) >= shared->num_producers) {
                if (!shared->ops->dequeue(shared->queue, &value)) {
                    break;
                }
                consumed++;
                atomic_fetch_add_explicit(&shared->ops_completed, 1, memory_order_relaxed);
            }
        }
    }

    return NULL;
}

static bench_result_t run_once(const queue_ops_t *ops, int num_producers, int num_consumers) {
    queue_t *queue = ops->create();
    bench_shared_t shared = {
        .ops = ops,
        .queue = queue,
        .num_producers = num_producers,
        .num_consumers = num_consumers,
        .producers_done = 0,
        .ops_completed = 0,
    };

    int total_threads = num_producers + num_consumers;
    pthread_t threads[32];
    bench_worker_arg_t worker_args[32];

    double start = now_seconds();

    for (int i = 0; i < num_producers; i++) {
        worker_args[i].shared = &shared;
        worker_args[i].role = 0;
        worker_args[i].thread_id = i;
        pthread_create(&threads[i], NULL, bench_worker, &worker_args[i]);
    }
    for (int i = 0; i < num_consumers; i++) {
        int idx = num_producers + i;
        worker_args[idx].shared = &shared;
        worker_args[idx].role = 1;
        worker_args[idx].thread_id = i;
        pthread_create(&threads[idx], NULL, bench_worker, &worker_args[idx]);
    }

    for (int i = 0; i < total_threads; i++) {
        pthread_join(threads[i], NULL);
    }

    double elapsed = now_seconds() - start;
    uint64_t total_ops = atomic_load_explicit(&shared.ops_completed, memory_order_relaxed);
    ops->destroy(queue);

    bench_result_t result;
    result.throughput = (double)total_ops / elapsed;
    result.avg_latency_ns = elapsed * 1e9 / (double)total_ops;
    return result;
}

static double stddev(const double *values, int n, double mean) {
    if (n <= 1) {
        return 0.0;
    }
    double sum = 0.0;
    for (int i = 0; i < n; i++) {
        double d = values[i] - mean;
        sum += d * d;
    }
    return sqrt(sum / (double)(n - 1));
}

static void benchmark_impl(const queue_ops_t *ops, int num_producers, int num_consumers, FILE *csv) {
    double tp[BENCH_RUNS];
    double lat[BENCH_RUNS];

    for (int run = 0; run < BENCH_RUNS; run++) {
        bench_result_t r = run_once(ops, num_producers, num_consumers);
        tp[run] = r.throughput;
        lat[run] = r.avg_latency_ns;
    }

    double tp_mean = 0.0;
    double lat_mean = 0.0;
    for (int i = 0; i < BENCH_RUNS; i++) {
        tp_mean += tp[i];
        lat_mean += lat[i];
    }
    tp_mean /= BENCH_RUNS;
    lat_mean /= BENCH_RUNS;

    double tp_sd = stddev(tp, BENCH_RUNS, tp_mean);
    double lat_sd = stddev(lat, BENCH_RUNS, lat_mean);

    fprintf(csv, "%s,%d,%d,%.2f,%.2f,%.2f,%.2f\n",
            ops->name, num_producers, num_consumers,
            tp_mean, tp_sd, lat_mean, lat_sd);

    printf("%s %dP/%dC: throughput=%.0f±%.0f ops/s latency=%.1f±%.1f ns/op\n",
           ops->name, num_producers, num_consumers, tp_mean, tp_sd, lat_mean, lat_sd);
}

int main(int argc, char **argv) {
    const char *output = "results/benchmark_results.csv";
    if (argc > 1) {
        output = argv[1];
    }

    FILE *csv = fopen(output, "w");
    if (!csv) {
        perror("fopen");
        return 1;
    }

    fprintf(csv, "implementation,producers,consumers,throughput_mean,throughput_stddev,latency_ns_mean,latency_ns_stddev\n");

    const int thread_counts[] = {1, 2, 4, 8, 16};
    const queue_ops_t *impls[] = {&mutex_queue_ops, &lockfree_queue_ops};

    for (size_t t = 0; t < sizeof(thread_counts) / sizeof(thread_counts[0]); t++) {
        int n = thread_counts[t];
        for (size_t i = 0; i < sizeof(impls) / sizeof(impls[0]); i++) {
            benchmark_impl(impls[i], n, n, csv);
        }
    }

    for (size_t i = 0; i < sizeof(impls) / sizeof(impls[0]); i++) {
        benchmark_impl(impls[i], 4, 1, csv);
    }

    fclose(csv);
    printf("Wrote %s\n", output);
    return 0;
}
