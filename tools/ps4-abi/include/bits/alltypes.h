
/*
 * Aether PS4 pthread ABI compatibility overlay.
 *
 * The PS4 libkernel pthread implementation uses pointer-sized opaque
 * attribute objects. The stock OpenOrbis musl declarations are only
 * four bytes on x86-64, allowing libkernel to overwrite adjacent memory.
 *
 * Keep pthread_mutex_t, pthread_cond_t, pthread_rwlock_t and
 * pthread_once_t unchanged. The prebuilt libc++ runtime depends on
 * their existing layouts.
 *
 * This file intentionally has no include guard because musl's
 * bits/alltypes.h is included repeatedly with different __NEED_* macros.
 */

#if defined(__NEED_pthread_mutexattr_t) && !defined(__DEFINED_pthread_mutexattr_t)
typedef struct { void *__opaque; } pthread_mutexattr_t;
#define __DEFINED_pthread_mutexattr_t
#endif

#if defined(__NEED_pthread_condattr_t) && !defined(__DEFINED_pthread_condattr_t)
typedef struct { void *__opaque; } pthread_condattr_t;
#define __DEFINED_pthread_condattr_t
#endif

#if defined(__NEED_pthread_barrierattr_t) && !defined(__DEFINED_pthread_barrierattr_t)
typedef struct { void *__opaque; } pthread_barrierattr_t;
#define __DEFINED_pthread_barrierattr_t
#endif

#if defined(__NEED_pthread_spinlock_t) && !defined(__DEFINED_pthread_spinlock_t)
typedef void *pthread_spinlock_t;
#define __DEFINED_pthread_spinlock_t
#endif

#include_next <bits/alltypes.h>
