// The lock of malloc.c in a program with threads. It tries for a moment and then
// sleeps until the holder wakes it.
//
// musl's __lock doesn't fit. It does nothing while libc.need_locks is zero. When
// the last other thread ends, the main thread may set that to zero while the
// ending thread still has a stack to free.

#ifndef SLEEPING_LOCK_H
#define SLEEPING_LOCK_H

#include <wasi/libc.h>

enum {
    LOCK_FREE,
    LOCK_HELD,
    // Held, and a thread may sleep until it is free.
    LOCK_AWAITED,
};

// Fewer make threads sleep that allocate only now and then, more slow down those that do little else.
enum { LOCK_TRIES = 300 };

static inline int lock_try(volatile int *lock) {
    int seen = LOCK_FREE;
    return __atomic_compare_exchange_n(lock, &seen, LOCK_HELD, 0,
                                       __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}

__attribute__((__noinline__)) static void lock_wait(volatile int *lock) {
    for (int i = 0; i < LOCK_TRIES; i++) {
        if (__atomic_load_n(lock, __ATOMIC_RELAXED) == LOCK_FREE && lock_try(lock))
            return;
        // Only a pause between two tries, LOCK_TRIES was measured with it.
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
    }
    // It can't know whether others sleep too, so it takes the lock as awaited.
    // A wait may end early, for a signal as well, and then it looks again.
    while (__atomic_exchange_n(lock, LOCK_AWAITED, __ATOMIC_SEQ_CST) != LOCK_FREE)
        __wasilibc_futex_wait(lock, LOCK_AWAITED, 0, NULL, 0);
}

static inline void lock_acquire(volatile int *lock) {
    if (!lock_try(lock))
        lock_wait(lock);
}

static inline void lock_release(volatile int *lock) {
    if (__atomic_exchange_n(lock, LOCK_FREE, __ATOMIC_SEQ_CST) == LOCK_AWAITED)
        __wasilibc_futex_wake(lock, 1, 0);
}

#endif
