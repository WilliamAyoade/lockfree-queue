#include "../src/queue.h"
#include "../src/lockfree_queue.h"

#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STRESS_OPS_PER_THREAD 250000

typedef struct {
    const queue_ops_t *ops;
    queue_t *queue;
    int producer_id;
    int num_producers;
    int num_consumers;
    uint64_t base_value;
    _Atomic int producers_done;
} stress_ctx_t;

typedef struct {
    uint64_t xor_checksum;
    uint64_t sum;
    uint64_t count;
} consumer_result_t;

static uint64_t value_for(int producer_id, int num_producers, uint64_t seq) {
    return ((uint64_t)producer_id << 48) | (seq * (uint64_t)num_producers + (uint64_t)producer_id);
}

typedef struct {
    stress_ctx_t *ctx;
    int producer_id;
} producer_arg_t;

static void *producer_fn(void *arg) {
    producer_arg_t *parg = arg;
    stress_ctx_t *ctx = parg->ctx;
    lockfree_queue_thread_init();

    for (uint64_t i = 0; i < STRESS_OPS_PER_THREAD; i++) {
        uint64_t v = value_for(parg->producer_id, ctx->num_producers, i);
        ctx->ops->enqueue(ctx->queue, v);
    }

    atomic_fetch_add_explicit(&ctx->producers_done, 1, memory_order_release);
    return NULL;
}

static void *consumer_fn(void *arg) {
    stress_ctx_t *ctx = arg;
    consumer_result_t *result = calloc(1, sizeof(consumer_result_t));
    if (!result) {
        abort();
    }

    lockfree_queue_thread_init();

    for (;;) {
        uint64_t value;
        if (ctx->ops->dequeue(ctx->queue, &value)) {
            result->xor_checksum ^= value;
            result->sum += value;
            result->count++;
            continue;
        }

        if (atomic_load_explicit(&ctx->producers_done, memory_order_acquire) >= ctx->num_producers) {
            if (!ctx->ops->dequeue(ctx->queue, &value)) {
                break;
            }
            result->xor_checksum ^= value;
            result->sum += value;
            result->count++;
        }
    }

    return result;
}

static int run_mpmc_stress(const queue_ops_t *ops, int num_producers, int num_consumers) {
    queue_t *queue = ops->create();
    if (!queue) {
        fprintf(stderr, "failed to create queue\n");
        return 1;
    }

    stress_ctx_t ctx = {
        .ops = ops,
        .queue = queue,
        .num_producers = num_producers,
        .num_consumers = num_consumers,
        .producers_done = 0,
    };

    pthread_t producers[num_producers];
    pthread_t consumers[num_consumers];
    producer_arg_t producer_args[num_producers];

    for (int i = 0; i < num_producers; i++) {
        producer_args[i].ctx = &ctx;
        producer_args[i].producer_id = i;
        if (pthread_create(&producers[i], NULL, producer_fn, &producer_args[i]) != 0) {
            fprintf(stderr, "pthread_create producer failed\n");
            ops->destroy(queue);
            return 1;
        }
    }

    for (int i = 0; i < num_consumers; i++) {
        if (pthread_create(&consumers[i], NULL, consumer_fn, &ctx) != 0) {
            fprintf(stderr, "pthread_create consumer failed\n");
            ops->destroy(queue);
            return 1;
        }
    }

    for (int i = 0; i < num_producers; i++) {
        pthread_join(producers[i], NULL);
    }

    consumer_result_t *results[num_consumers];
    uint64_t expected_xor = 0;
    uint64_t expected_sum = 0;
    uint64_t expected_count = (uint64_t)num_producers * STRESS_OPS_PER_THREAD;

    for (int p = 0; p < num_producers; p++) {
        for (uint64_t i = 0; i < STRESS_OPS_PER_THREAD; i++) {
            uint64_t v = value_for(p, num_producers, i);
            expected_xor ^= v;
            expected_sum += v;
        }
    }

    uint64_t total_xor = 0;
    uint64_t total_sum = 0;
    uint64_t total_count = 0;

    for (int i = 0; i < num_consumers; i++) {
        pthread_join(consumers[i], (void **)&results[i]);
        total_xor ^= results[i]->xor_checksum;
        total_sum += results[i]->sum;
        total_count += results[i]->count;
        free(results[i]);
    }

    ops->destroy(queue);

    if (total_count != expected_count) {
        fprintf(stderr, "[%s] MPMC(%dP/%dC): count mismatch got=%llu expected=%llu\n",
                ops->name, num_producers, num_consumers,
                (unsigned long long)total_count, (unsigned long long)expected_count);
        return 1;
    }

    if (total_xor != expected_xor) {
        fprintf(stderr, "[%s] MPMC(%dP/%dC): xor checksum mismatch\n",
                ops->name, num_producers, num_consumers);
        return 1;
    }

    if (total_sum != expected_sum) {
        fprintf(stderr, "[%s] MPMC(%dP/%dC): sum mismatch got=%llu expected=%llu\n",
                ops->name, num_producers, num_consumers,
                (unsigned long long)total_sum, (unsigned long long)expected_sum);
        return 1;
    }

    printf("PASS [%s] MPMC stress %dP/%dC (%llu ops)\n",
           ops->name, num_producers, num_consumers,
           (unsigned long long)expected_count);
    return 0;
}

typedef struct {
    const queue_ops_t *ops;
    queue_t *queue;
    uint64_t count;
} spsc_ctx_t;

static void *spsc_producer(void *arg) {
    spsc_ctx_t *ctx = arg;
    lockfree_queue_thread_init();
    for (uint64_t i = 1; i <= ctx->count; i++) {
        ctx->ops->enqueue(ctx->queue, i);
    }
    return NULL;
}

static void *spsc_consumer(void *arg) {
    spsc_ctx_t *ctx = arg;
    uint64_t sum = 0;
    lockfree_queue_thread_init();

    for (uint64_t seen = 0; seen < ctx->count; seen++) {
        uint64_t value;
        while (!ctx->ops->dequeue(ctx->queue, &value)) {
            sched_yield();
        }
        sum += value;
    }

    uint64_t *out = malloc(sizeof(uint64_t));
    *out = sum;
    return out;
}

static int run_spsc(const queue_ops_t *ops) {
    const uint64_t count = 100000;
    queue_t *queue = ops->create();
    if (!queue) {
        return 1;
    }

    spsc_ctx_t ctx = {.ops = ops, .queue = queue, .count = count};
    pthread_t prod, cons;

    pthread_create(&prod, NULL, spsc_producer, &ctx);
    pthread_create(&cons, NULL, spsc_consumer, &ctx);
    pthread_join(prod, NULL);

    uint64_t *sum_ptr;
    pthread_join(cons, (void **)&sum_ptr);

    uint64_t expected = count * (count + 1) / 2;
    int rc = (*sum_ptr == expected) ? 0 : 1;
    if (rc != 0) {
        fprintf(stderr, "[%s] SPSC sum mismatch got=%llu expected=%llu\n",
                ops->name, (unsigned long long)*sum_ptr, (unsigned long long)expected);
    } else {
        printf("PASS [%s] SPSC (%llu ops)\n", ops->name, (unsigned long long)count);
    }

    free(sum_ptr);
    ops->destroy(queue);
    return rc;
}

typedef struct {
    const queue_ops_t *ops;
    queue_t *queue;
    _Atomic int empty_results;
} empty_ctx_t;

static void *empty_dequeuer(void *arg) {
    empty_ctx_t *ctx = arg;
    lockfree_queue_thread_init();

    for (int i = 0; i < 100000; i++) {
        uint64_t value;
        if (!ctx->ops->dequeue(ctx->queue, &value)) {
            atomic_fetch_add_explicit(&ctx->empty_results, 1, memory_order_relaxed);
        }
    }
    return NULL;
}

static int run_empty_edge(const queue_ops_t *ops) {
    queue_t *queue = ops->create();
    if (!queue) {
        return 1;
    }

    empty_ctx_t ctx = {.ops = ops, .queue = queue, .empty_results = 0};
    const int num_threads = 8;
    pthread_t threads[num_threads];

    for (int i = 0; i < num_threads; i++) {
        pthread_create(&threads[i], NULL, empty_dequeuer, &ctx);
    }
    for (int i = 0; i < num_threads; i++) {
        pthread_join(threads[i], NULL);
    }

    int empty = atomic_load_explicit(&ctx.empty_results, memory_order_relaxed);
    ops->destroy(queue);

    if (empty <= 0) {
        fprintf(stderr, "[%s] empty dequeue edge case produced no empty results\n", ops->name);
        return 1;
    }

    printf("PASS [%s] empty-queue edge case (%d empty dequeues across %d threads)\n",
           ops->name, empty, num_threads);
    return 0;
}

static int run_all_for_ops(const queue_ops_t *ops) {
    int rc = 0;
    rc |= run_spsc(ops);
    rc |= run_empty_edge(ops);

    const int configs[][2] = {{1, 1}, {2, 2}, {4, 4}, {8, 8}, {4, 8}, {8, 4}};
    for (size_t i = 0; i < sizeof(configs) / sizeof(configs[0]); i++) {
        rc |= run_mpmc_stress(ops, configs[i][0], configs[i][1]);
    }
    return rc;
}

int main(void) {
    int rc = 0;
    rc |= run_all_for_ops(&mutex_queue_ops);
    rc |= run_all_for_ops(&lockfree_queue_ops);
    return rc;
}
