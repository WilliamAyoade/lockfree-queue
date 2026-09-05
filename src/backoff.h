#ifndef BACKOFF_H
#define BACKOFF_H

#include <sched.h>
#include <stdint.h>

static inline void backoff_pause(uint32_t *attempt) {
    uint32_t n = *attempt;
    if (n < 10) {
        for (uint32_t i = 0; i < (1u << n); i++) {
            sched_yield();
        }
    } else {
        sched_yield();
    }
    if (*attempt < 20) {
        (*attempt)++;
    }
}

static inline void backoff_reset(uint32_t *attempt) {
    *attempt = 0;
}

#endif /* BACKOFF_H */
