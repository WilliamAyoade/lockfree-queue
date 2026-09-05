#ifndef QUEUE_H
#define QUEUE_H

#include <stdbool.h>
#include <stdint.h>

typedef struct queue queue_t;

typedef struct {
    queue_t *(*create)(void);
    void (*destroy)(queue_t *q);
    void (*enqueue)(queue_t *q, uint64_t value);
    bool (*dequeue)(queue_t *q, uint64_t *value);
    const char *name;
} queue_ops_t;

extern const queue_ops_t mutex_queue_ops;
extern const queue_ops_t lockfree_queue_ops;

#endif /* QUEUE_H */
