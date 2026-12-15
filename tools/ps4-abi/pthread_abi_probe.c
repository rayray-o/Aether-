
#include <pthread.h>
#include <stddef.h>

_Static_assert(sizeof(void *) == 8,
               "Aether requires the PS4 x86-64 ABI");

_Static_assert(sizeof(pthread_mutexattr_t) == sizeof(void *),
               "pthread_mutexattr_t has the wrong PS4 ABI size");

_Static_assert(sizeof(pthread_condattr_t) == sizeof(void *),
               "pthread_condattr_t has the wrong PS4 ABI size");

_Static_assert(sizeof(pthread_barrierattr_t) == sizeof(void *),
               "pthread_barrierattr_t has the wrong PS4 ABI size");

_Static_assert(sizeof(pthread_spinlock_t) == sizeof(void *),
               "pthread_spinlock_t has the wrong PS4 ABI size");

_Static_assert(sizeof(pthread_mutex_t) == 40,
               "pthread_mutex_t must retain the prebuilt libc++ layout");

_Static_assert(sizeof(pthread_cond_t) == 48,
               "pthread_cond_t must retain the prebuilt libc++ layout");

_Static_assert(sizeof(pthread_rwlock_t) == 56,
               "pthread_rwlock_t must retain the prebuilt libc++ layout");

_Static_assert(sizeof(pthread_once_t) == 4,
               "pthread_once_t must retain its measured PS4 layout");

int aether_ps4_pthread_abi_probe_c(void)
{
    return 0;
}
