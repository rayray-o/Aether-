
#include <pthread.h>
#include <cstddef>

static_assert(sizeof(void *) == 8,
              "Aether requires the PS4 x86-64 ABI");

static_assert(sizeof(pthread_mutexattr_t) == sizeof(void *),
              "C++ pthread_mutexattr_t ABI mismatch");

static_assert(sizeof(pthread_condattr_t) == sizeof(void *),
              "C++ pthread_condattr_t ABI mismatch");

static_assert(sizeof(pthread_barrierattr_t) == sizeof(void *),
              "C++ pthread_barrierattr_t ABI mismatch");

static_assert(sizeof(pthread_spinlock_t) == sizeof(void *),
              "C++ pthread_spinlock_t ABI mismatch");

static_assert(sizeof(pthread_mutex_t) == 40,
              "C++ pthread_mutex_t must match prebuilt libc++");

static_assert(sizeof(pthread_cond_t) == 48,
              "C++ pthread_cond_t must match prebuilt libc++");

static_assert(sizeof(pthread_rwlock_t) == 56,
              "C++ pthread_rwlock_t must match prebuilt libc++");

static_assert(sizeof(pthread_once_t) == 4,
              "C++ pthread_once_t must retain its measured layout");

extern "C" int aether_ps4_pthread_abi_probe_cpp() noexcept
{
    return 0;
}
