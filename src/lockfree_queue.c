#include "lockfree_queue.h"

#include "backoff.h"
#include "hazard_ptr.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>

#define HP_HEAD 0
#define HP_TAIL 1
#define HP_NEXT 2

typedef struct ms_node ms_node_t;

struct ms_node {
    _Atomic uint64_t value;
    _Atomic(ms_node_t *) next;
};

struct queue {
    _Atomic(ms_node_t *) head;
    _Atomic(ms_node_t *) tail;
    hp_manager_t *hp;
};

static _Thread_local hp_record_t *tls_hp_record = NULL;
static _Thread_local hp_manager_t *tls_hp_manager = NULL;

void lockfree_queue_thread_init(void) {
    /* Registration happens lazily on first queue operation. */
}

void lockfree_queue_thread_shutdown(void) {
    tls_hp_record = NULL;
    tls_hp_manager = NULL;
}

static hp_record_t *ensure_hp_record(hp_manager_t *mgr) {
    if (!tls_hp_record || tls_hp_manager != mgr) {
        uint32_t id = hp_register(mgr);
        tls_hp_record = &mgr->records[id];
        tls_hp_manager = mgr;
    }
    return tls_hp_record;
}

static ms_node_t *hp_protect(hp_manager_t *mgr, _Atomic(ms_node_t *) *src, int slot) {
    hp_record_t *rec = ensure_hp_record(mgr);
    ms_node_t *ptr;
    ms_node_t *prev;

    for (;;) {
        ptr = atomic_load_explicit(src, memory_order_acquire);
        hp_set(rec, slot, ptr);
        prev = atomic_load_explicit(src, memory_order_acquire);
        if (prev == ptr) {
            return ptr;
        }
    }
}

static queue_t *lockfree_queue_create(void) {
    queue_t *q = malloc(sizeof(queue_t));
    if (!q) {
        return NULL;
    }

    q->hp = hp_manager_create(64);
    if (!q->hp) {
        free(q);
        return NULL;
    }

    ms_node_t *sentinel = calloc(1, sizeof(ms_node_t));
    if (!sentinel) {
        hp_destroy(q->hp);
        free(q);
        return NULL;
    }

    atomic_store_explicit(&sentinel->next, NULL, memory_order_relaxed);
    atomic_store_explicit(&q->head, sentinel, memory_order_relaxed);
    atomic_store_explicit(&q->tail, sentinel, memory_order_relaxed);
    return q;
}

static void lockfree_queue_destroy(queue_t *q) {
    if (!q) {
        return;
    }

    ms_node_t *cur = atomic_load_explicit(&q->head, memory_order_relaxed);
    while (cur) {
        ms_node_t *next = atomic_load_explicit(&cur->next, memory_order_relaxed);
        free(cur);
        cur = next;
    }

    hp_destroy(q->hp);
    free(q);
}

static void lockfree_queue_enqueue(queue_t *q, uint64_t value) {
    ms_node_t *node = calloc(1, sizeof(ms_node_t));
    if (!node) {
        abort();
    }
    atomic_store_explicit(&node->value, value, memory_order_relaxed);
    atomic_store_explicit(&node->next, NULL, memory_order_relaxed);

    hp_record_t *rec = ensure_hp_record(q->hp);
    uint32_t attempt = 0;

    for (;;) {
        ms_node_t *tail = hp_protect(q->hp, &q->tail, HP_TAIL);
        ms_node_t *next = atomic_load_explicit(&tail->next, memory_order_acquire);

        if (tail == atomic_load_explicit(&q->tail, memory_order_acquire)) {
            if (next == NULL) {
                if (atomic_compare_exchange_weak_explicit(
                        &tail->next, &next, node, memory_order_release, memory_order_relaxed)) {
                    atomic_compare_exchange_strong_explicit(
                        &q->tail, &tail, node, memory_order_release, memory_order_relaxed);
                    hp_clear(rec, HP_TAIL);
                    return;
                }
                backoff_pause(&attempt);
            } else {
                atomic_compare_exchange_strong_explicit(
                    &q->tail, &tail, next, memory_order_release, memory_order_relaxed);
                backoff_reset(&attempt);
            }
        }
    }
}

static bool lockfree_queue_dequeue(queue_t *q, uint64_t *value) {
    hp_record_t *rec = ensure_hp_record(q->hp);
    uint32_t attempt = 0;

    for (;;) {
        ms_node_t *head = hp_protect(q->hp, &q->head, HP_HEAD);
        ms_node_t *tail = atomic_load_explicit(&q->tail, memory_order_acquire);
        ms_node_t *next = hp_protect(q->hp, &head->next, HP_NEXT);

        if (head == atomic_load_explicit(&q->head, memory_order_acquire)) {
            if (head == tail) {
                if (next == NULL) {
                    hp_clear(rec, HP_HEAD);
                    hp_clear(rec, HP_NEXT);
                    return false;
                }
                atomic_compare_exchange_strong_explicit(
                    &q->tail, &tail, next, memory_order_release, memory_order_relaxed);
                backoff_reset(&attempt);
                continue;
            }

            *value = atomic_load_explicit(&next->value, memory_order_relaxed);

            if (atomic_compare_exchange_weak_explicit(
                    &q->head, &head, next, memory_order_release, memory_order_relaxed)) {
                hp_clear(rec, HP_HEAD);
                hp_clear(rec, HP_NEXT);
                hp_retire(q->hp, head);
                return true;
            }
            backoff_pause(&attempt);
        }
    }
}

const queue_ops_t lockfree_queue_ops = {
    .create = lockfree_queue_create,
    .destroy = lockfree_queue_destroy,
    .enqueue = lockfree_queue_enqueue,
    .dequeue = lockfree_queue_dequeue,
    .name = "lockfree",
};
