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

#if MUTANT == 8
/* One exchange slot. An enqueuer whose CAS failed parks its value here briefly; a dequeuer whose CAS
 * failed may take it. No value is lost or duplicated (every hand-off is a CAS), so a checksum cannot see
 * anything wrong; but the dequeuer receives the NEWEST value while older ones wait in the list. */
static _Atomic uint64_t elim_slot = 0; /* 0 = empty; a parked value is stored as value ^ ELIM_TAG */
#define ELIM_TAG 0x8000000000000000ULL   /* so that a real value of 0 is not mistaken for "empty" */

static bool elim_offer(uint64_t value) {
    uint64_t empty = 0, mine = value ^ ELIM_TAG;
    if (!atomic_compare_exchange_strong(&elim_slot, &empty, mine)) return false;
    for (int i = 0; i < 128; i++) {
        if (atomic_load_explicit(&elim_slot, memory_order_acquire) != mine) return true; /* taken */
    }
    return !atomic_compare_exchange_strong(&elim_slot, &mine, 0); /* withdraw; fails if taken */
}

static bool elim_take(uint64_t *value) {
    uint64_t v = atomic_load_explicit(&elim_slot, memory_order_acquire);
    if (v == 0) return false;
    if (!atomic_compare_exchange_strong(&elim_slot, &v, 0)) return false;
    *value = v ^ ELIM_TAG;
    return true;
}
#endif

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
#if MUTANT == 1 /* publish the hazard but never re-validate it */
        return ptr;
#endif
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
    ms_node_t *node = hp_alloc_node(sizeof(ms_node_t));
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
#if MUTANT == 5 /* link with a plain store instead of a CAS */
                atomic_store_explicit(&tail->next, node, memory_order_release);
                atomic_compare_exchange_strong_explicit(
                    &q->tail, &tail, node, memory_order_release, memory_order_relaxed);
                hp_clear(rec, HP_TAIL);
                return;
#endif
#if MUTANT == 6 /* publish the node with relaxed ordering */
                if (atomic_compare_exchange_weak_explicit(
                        &tail->next, &next, node, memory_order_relaxed, memory_order_relaxed)) {
#else
                if (atomic_compare_exchange_weak_explicit(
                        &tail->next, &next, node, memory_order_release, memory_order_relaxed)) {
#endif
                    atomic_compare_exchange_strong_explicit(
                        &q->tail, &tail, node, memory_order_release, memory_order_relaxed);
                    hp_clear(rec, HP_TAIL);
                    return;
                }
#if MUTANT == 8 /* elimination backoff: correct for a stack, applied to a queue */
                if (elim_offer(value)) {
                    free(node);
                    hp_clear(rec, HP_TAIL);
                    return;
                }
#endif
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
#if MUTANT == 4 /* report empty without checking for a lagging tail */
                hp_clear(rec, HP_HEAD);
                hp_clear(rec, HP_NEXT);
                return false;
#endif
                if (next == NULL) {
                    hp_clear(rec, HP_HEAD);
                    hp_clear(rec, HP_NEXT);
                    return false;
                }
#if MUTANT == 7 /* do not help a lagging tail; wait for the enqueuer to fix it */
                backoff_pause(&attempt);
#else
                atomic_compare_exchange_strong_explicit(
                    &q->tail, &tail, next, memory_order_release, memory_order_relaxed);
                backoff_reset(&attempt);
#endif
                continue;
            }

#if MUTANT != 3
            *value = atomic_load_explicit(&next->value, memory_order_relaxed);
#endif

            if (atomic_compare_exchange_weak_explicit(
                    &q->head, &head, next, memory_order_release, memory_order_relaxed)) {
                hp_clear(rec, HP_HEAD);
                hp_clear(rec, HP_NEXT);
#if MUTANT == 3 /* read the value after giving up the hazard on its node */
                *value = atomic_load_explicit(&next->value, memory_order_relaxed);
#endif
                hp_retire(q->hp, head);
                return true;
            }
#if MUTANT == 8
            if (elim_take(value)) {
                hp_clear(rec, HP_HEAD);
                hp_clear(rec, HP_NEXT);
                return true;
            }
#endif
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
