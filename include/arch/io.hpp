#pragma once

#include <atomic>

namespace arch {

// IO Write memory barrier
inline void io_wmb() {
#if defined(__x86_64__)
    // x86 orders these accesses in hardware. Keep the compiler from moving them across the doorbell or phase check.
    asm volatile("" ::: "memory");
#elif defined(__aarch64__)
    asm volatile("dmb oshst" ::: "memory");
#elif defined(__arm__)
    asm volatile("dmb osh" ::: "memory");
#else
    #error "unsupported arch"
#endif
}

// IO Read memory barrier
inline void io_rmb() {
#if defined(__x86_64__)
    // x86 orders these accesses in hardware. Keep the compiler from moving them across the doorbell or phase check.
    asm volatile("" ::: "memory");
#elif defined(__aarch64__)
    asm volatile("dmb oshld" ::: "memory");
#elif defined(__arm__)
    asm volatile("dmb osh" ::: "memory");
#else
    #error "unsupported arch"
#endif
}

// Write memory barrier
inline void wmb() {
    std::atomic_thread_fence(std::memory_order_release);
}

// Read memory barrier
inline void rmb() {
    std::atomic_thread_fence(std::memory_order_acquire);
}

}  // namespace arch
