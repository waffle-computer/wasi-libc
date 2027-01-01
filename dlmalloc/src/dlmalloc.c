// This file is a wrapper around malloc.c, which is the upstream source file.
// It sets configuration flags and controls which symbols are exported.

#include <stddef.h>
#include <malloc.h>
#include <wasi/waffle_signal_lock.h>

// Define configuration macros for dlmalloc.

// WebAssembly doesn't have mmap-style memory allocation.
#define HAVE_MMAP 0

// WebAssembly doesn't support shrinking linear memory.
#define MORECORE_CANNOT_TRIM 1

// Disable sanity checks to reduce code size.
#define ABORT __builtin_unreachable()

// If threads are enabled, enable support for threads.
#ifdef __wasm_atomics__
// dlmalloc's own lock never sleeps. This one does.
#define USE_LOCKS 2
#include "sleeping_lock.h"
#define MLOCK_T volatile int
#define INITIAL_LOCK(l) (__atomic_store_n((l), LOCK_FREE, __ATOMIC_SEQ_CST), 0)
#define DESTROY_LOCK(l) (0)
#define ACQUIRE_LOCK(l) (lock_acquire(l), 0)
#define RELEASE_LOCK(l) lock_release(l)
#define TRY_LOCK(l) lock_try(l)
static MLOCK_T malloc_global_mutex = LOCK_FREE;
#elif defined(_REENTRANT)
#define USE_LOCKS 1
#endif

// Make malloc deterministic.
#define LACKS_TIME_H 1

// Disable malloc statistics generation to reduce code size.
#define NO_MALLINFO 1
#define NO_MALLOC_STATS 1

// Align malloc regions to 16, to avoid unaligned SIMD accesses.
#define MALLOC_ALIGNMENT 16

// Declare errno values used by dlmalloc. We define them like this to avoid
// putting specific errno values in the ABI.
extern const int __ENOMEM;
#define ENOMEM __ENOMEM
extern const int __EINVAL;
#define EINVAL __EINVAL

// Define USE_DL_PREFIX so that we leave dlmalloc's names prefixed with 'dl'.
// We define them as "static", and we wrap them with public names below. This
// serves two purposes:
//
// One is to make it easy to control which symbols are exported; dlmalloc
// defines several non-standard functions and we wish to explicitly control
// which functions are part of our public-facing interface.
//
// The other is to protect against compilers optimizing based on the assumption
// that they know what functions with names like "malloc" do. Code in the
// implementation will call functions like "dlmalloc" and assume it can use
// the resulting pointers to access the metadata outside of the nominally
// allocated objects. However, if the function were named "malloc", compilers
// might see code like that and assume it has undefined behavior and can be
// optimized away. By using "dlmalloc" in the implementation, we don't need
// -fno-builtin to avoid this problem.
#define USE_DL_PREFIX 1
#define DLMALLOC_EXPORT static inline

// This isn't declared with DLMALLOC_EXPORT so make it static explicitly.
static size_t dlmalloc_usable_size(void*);

// Include the upstream dlmalloc's malloc.c.
#include "malloc.c"

// Waffle: path discovery, local cwd snapshots, socket messages and exec
// can allocate in a handler. Protect both dlmalloc locks, including lazy
// initialization, without changing the upstream implementation. A replacement
// allocator (including emmalloc) must provide its own reentry protection.

void *malloc(size_t size) {
    __waffle_lock_enter();
    void *result = dlmalloc(size);
    __waffle_lock_leave();
    return result;
}

void free(void *ptr) {
    if (!ptr) return;
    __waffle_lock_enter();
    dlfree(ptr);
    __waffle_lock_leave();
}

void *calloc(size_t nmemb, size_t size) {
    __waffle_lock_enter();
    void *result = dlcalloc(nmemb, size);
    __waffle_lock_leave();
    return result;
}

void *realloc(void *ptr, size_t size) {
    __waffle_lock_enter();
    void *result = dlrealloc(ptr, size);
    __waffle_lock_leave();
    return result;
}

int posix_memalign(void **memptr, size_t alignment, size_t size) {
    __waffle_lock_enter();
    int result = dlposix_memalign(memptr, alignment, size);
    __waffle_lock_leave();
    return result;
}

void* aligned_alloc(size_t alignment, size_t bytes) {
    // dlmalloc rounds up to a power of two, and above the largest one it never stops.
    if (alignment > HALF_MAX_SIZE_T + 1) {
        errno = EINVAL;
        return NULL;
    }
    __waffle_lock_enter();
    void *result = dlmemalign(alignment, bytes);
    __waffle_lock_leave();
    return result;
}

size_t malloc_usable_size(void *ptr) {
    return dlmalloc_usable_size(ptr);
}

// Define these to satisfy musl references.
void *__libc_malloc(size_t) __attribute__((alias("malloc")));
void __libc_free(void *) __attribute__((alias("free")));
void *__libc_calloc(size_t nmemb, size_t size) __attribute__((alias("calloc")));

#ifdef __wasm_atomics__
#if !USE_LOCKS
#error "dlmalloc threaded fork hook requires USE_LOCKS"
#endif
__attribute__((__visibility__("hidden"))) void __malloc_atfork(int who) {
    if (who < 0) {
        ensure_initialization();
        (void)ACQUIRE_LOCK(&gm->mutex);
        ACQUIRE_MALLOC_GLOBAL_LOCK()
    } else if (who == 0) {
        RELEASE_MALLOC_GLOBAL_LOCK()
        RELEASE_LOCK(&gm->mutex);
    } else {
        (void)INITIAL_LOCK(&malloc_global_mutex);
        (void)INITIAL_LOCK(&gm->mutex);
    }
}
#endif
