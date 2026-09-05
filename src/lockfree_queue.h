#ifndef LOCKFREE_QUEUE_H
#define LOCKFREE_QUEUE_H

#include "queue.h"

void lockfree_queue_thread_init(void);
void lockfree_queue_thread_shutdown(void);

#endif /* LOCKFREE_QUEUE_H */
