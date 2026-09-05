#ifndef HAZARD_PTR_H
#define HAZARD_PTR_H

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#define HP_MAX_THREADS 64
#define HP_SLOTS 3

typedef struct hp_node hp_node_t;

typedef struct {
    _Atomic(void *) slots[HP_SLOTS];
} hp_record_t;

typedef struct {
    hp_record_t records[HP_MAX_THREADS];
    _Atomic uint32_t thread_count;
    pthread_mutex_t retire_lock;
    hp_node_t *retire_list;
    size_t retire_count;
    size_t retire_threshold;
} hp_manager_t;

struct hp_node {
    void *data;
    hp_node_t *next;
};

static inline hp_manager_t *hp_manager_create(size_t threshold) {
    hp_manager_t *mgr = calloc(1, sizeof(hp_manager_t));
    if (!mgr) {
        return NULL;
    }
    mgr->retire_threshold = threshold > 0 ? threshold : 64;
    pthread_mutex_init(&mgr->retire_lock, NULL);
    return mgr;
}

static inline uint32_t hp_register(hp_manager_t *mgr) {
    uint32_t id = atomic_fetch_add_explicit(&mgr->thread_count, 1, memory_order_relaxed);
    if (id >= HP_MAX_THREADS) {
        abort();
    }
    return id;
}

static inline void hp_set(hp_record_t *rec, int slot, void *ptr) {
    atomic_store_explicit(&rec->slots[slot], ptr, memory_order_release);
}

static inline void hp_clear(hp_record_t *rec, int slot) {
    atomic_store_explicit(&rec->slots[slot], NULL, memory_order_release);
}

static inline bool hp_is_protected(hp_manager_t *mgr, void *ptr) {
    uint32_t count = atomic_load_explicit(&mgr->thread_count, memory_order_acquire);
    for (uint32_t t = 0; t < count; t++) {
        for (int s = 0; s < HP_SLOTS; s++) {
            void *slot = atomic_load_explicit(&mgr->records[t].slots[s], memory_order_acquire);
            if (slot == ptr) {
                return true;
            }
        }
    }
    return false;
}

static inline void hp_scan(hp_manager_t *mgr) {
    hp_node_t *kept = NULL;
    hp_node_t *cur = mgr->retire_list;

    while (cur) {
        hp_node_t *next = cur->next;
        if (hp_is_protected(mgr, cur->data)) {
            cur->next = kept;
            kept = cur;
        } else {
            free(cur->data);
            free(cur);
        }
        cur = next;
    }

    mgr->retire_list = kept;
    mgr->retire_count = 0;
}

static inline void hp_retire(hp_manager_t *mgr, void *ptr) {
    hp_node_t *node = malloc(sizeof(hp_node_t));
    if (!node) {
        abort();
    }
    node->data = ptr;
    node->next = NULL;

    pthread_mutex_lock(&mgr->retire_lock);
    node->next = mgr->retire_list;
    mgr->retire_list = node;
    mgr->retire_count++;
    if (mgr->retire_count >= mgr->retire_threshold) {
        hp_scan(mgr);
    }
    pthread_mutex_unlock(&mgr->retire_lock);
}

static inline void hp_destroy(hp_manager_t *mgr) {
    if (!mgr) {
        return;
    }

    hp_scan(mgr);
    hp_node_t *cur = mgr->retire_list;
    while (cur) {
        hp_node_t *next = cur->next;
        free(cur->data);
        free(cur);
        cur = next;
    }

    pthread_mutex_destroy(&mgr->retire_lock);
    free(mgr);
}

#endif /* HAZARD_PTR_H */
