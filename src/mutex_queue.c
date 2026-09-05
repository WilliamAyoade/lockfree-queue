#include "mutex_queue.h"

#include <pthread.h>
#include <stdlib.h>

typedef struct node {
    uint64_t value;
    struct node *next;
} node_t;

struct queue {
    node_t *head;
    node_t *tail;
    pthread_mutex_t lock;
};

static queue_t *mutex_queue_create(void) {
    queue_t *q = malloc(sizeof(queue_t));
    if (!q) {
        return NULL;
    }

    node_t *sentinel = malloc(sizeof(node_t));
    if (!sentinel) {
        free(q);
        return NULL;
    }

    sentinel->value = 0;
    sentinel->next = NULL;
    q->head = sentinel;
    q->tail = sentinel;

    if (pthread_mutex_init(&q->lock, NULL) != 0) {
        free(sentinel);
        free(q);
        return NULL;
    }

    return q;
}

static void mutex_queue_destroy(queue_t *q) {
    if (!q) {
        return;
    }

    pthread_mutex_lock(&q->lock);
    node_t *cur = q->head;
    while (cur) {
        node_t *next = cur->next;
        free(cur);
        cur = next;
    }
    pthread_mutex_unlock(&q->lock);
    pthread_mutex_destroy(&q->lock);
    free(q);
}

static void mutex_queue_enqueue(queue_t *q, uint64_t value) {
    node_t *node = malloc(sizeof(node_t));
    if (!node) {
        abort();
    }

    node->value = value;
    node->next = NULL;

    pthread_mutex_lock(&q->lock);
    q->tail->next = node;
    q->tail = node;
    pthread_mutex_unlock(&q->lock);
}

static bool mutex_queue_dequeue(queue_t *q, uint64_t *value) {
    pthread_mutex_lock(&q->lock);

    node_t *first = q->head;
    node_t *next = first->next;
    if (!next) {
        pthread_mutex_unlock(&q->lock);
        return false;
    }

    *value = next->value;
    q->head = next;
    pthread_mutex_unlock(&q->lock);

    free(first);
    return true;
}

const queue_ops_t mutex_queue_ops = {
    .create = mutex_queue_create,
    .destroy = mutex_queue_destroy,
    .enqueue = mutex_queue_enqueue,
    .dequeue = mutex_queue_dequeue,
    .name = "mutex",
};
