// Copyright 2026 Ayush Sheta (https://github.com/Ayushsheta2005)
// SPDX-License-Identifier: MIT

#pragma once

// Platform knobs used by the latency-sensitive paths:
//   - destructive-interference size (false-sharing padding)
//   - CPU spin hint
//   - thread placement (hard affinity on Linux, QoS hint on macOS)
//   - hot-memory allocation (huge pages on Linux, pre-faulted pages everywhere)

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>

#if defined(__linux__)
#include <pthread.h>
#include <sched.h>
#include <sys/mman.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <pthread.h>
#include <pthread/qos.h>
#include <sys/mman.h>
#else
#include <cstdlib>
#endif

namespace tickwire::perf {

// Apple Silicon's cache line is 128 bytes; on x86 the adjacent-line
// prefetcher pulls 64-byte lines in pairs, so 128 bytes is the safe padding
// for producer/consumer counters on both.
inline constexpr std::size_t kCacheLine = 128;

inline void cpu_relax() noexcept {
#if defined(__x86_64__) || defined(_M_X64)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    asm volatile("yield" ::: "memory");
#endif
}

// CPU id from an environment variable (TICKWIRE_FEED_CPU, ...), so pinning
// can follow the host's isolcpus layout without recompiling.
inline int env_cpu(const char* name, int fallback) {
    const char* v = std::getenv(name);
    return v && *v ? std::atoi(v) : fallback;
}

// Pin the calling thread to `cpu`. Returns a human-readable description of
// what was actually applied, because macOS offers no hard affinity.
inline std::string pin_current_thread(int cpu) {
#if defined(__linux__)
    if (cpu < 0) {
        return "unpinned";
    }
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(cpu, &set);
    if (pthread_setaffinity_np(pthread_self(), sizeof(set), &set) == 0) {
        return "pinned to cpu " + std::to_string(cpu);
    }
    return "pin to cpu " + std::to_string(cpu) + " failed";
#elif defined(__APPLE__)
    (void)cpu;
    // Highest QoS keeps the thread on performance cores in practice.
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    return "QoS user-interactive (macOS has no hard affinity)";
#else
    (void)cpu;
    return "unpinned";
#endif
}

// Ask the scheduler to treat the calling thread as real-time.
//   macOS: Mach time-constraint policy (what audio threads use; no root). The
//          kernel demotes a thread that overruns `computation` per `period`,
//          so it suits threads that block between bursts.
//   Linux: SCHED_FIFO priority 50 (needs CAP_SYS_NICE or root).
inline std::string make_realtime(double period_us, double computation_us, double constraint_us) {
#if defined(__APPLE__)
    mach_timebase_info_data_t tb{};
    mach_timebase_info(&tb);
    auto abs = [&](double us) {
        return static_cast<std::uint32_t>(us * 1000.0 * tb.denom / tb.numer);
    };
    thread_time_constraint_policy_data_t policy{};
    policy.period = abs(period_us);
    policy.computation = abs(computation_us);
    policy.constraint = abs(constraint_us);
    policy.preemptible = TRUE;
    const kern_return_t kr = thread_policy_set(pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY,
                                               reinterpret_cast<thread_policy_t>(&policy),
                                               THREAD_TIME_CONSTRAINT_POLICY_COUNT);
    return kr == KERN_SUCCESS ? "mach time-constraint (real-time)" : "time-constraint policy refused";
#elif defined(__linux__)
    (void)period_us;
    (void)computation_us;
    (void)constraint_us;
    sched_param sp{};
    sp.sched_priority = 50;
    return pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) == 0 ? "SCHED_FIFO 50"
                                                                         : "SCHED_FIFO refused (needs CAP_SYS_NICE)";
#else
    (void)period_us;
    (void)computation_us;
    (void)constraint_us;
    return "unsupported";
#endif
}

struct HotMemory {
    void* data = nullptr;
    std::size_t bytes = 0;
    bool huge_pages = false;
};

// Anonymous mapping for hot data structures. On Linux, requests transparent
// huge pages so the hash table and order pool need far fewer TLB entries.
// Every page is written once so no first-touch page fault lands in a timed
// region.
inline HotMemory allocate_hot(std::size_t bytes, bool want_huge = true) {
    HotMemory mem;
    mem.bytes = bytes;
#if defined(__linux__) || defined(__APPLE__)
    void* p = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) {
        throw std::bad_alloc();
    }
#if defined(__linux__) && defined(MADV_HUGEPAGE)
    // TICKWIRE_NO_HUGEPAGES=1 gives the 4 KiB-page baseline for comparison.
    if (want_huge && !std::getenv("TICKWIRE_NO_HUGEPAGES") && madvise(p, bytes, MADV_HUGEPAGE) == 0) {
        mem.huge_pages = true;
    }
#else
    (void)want_huge;
#endif
    mem.data = p;
#else
    (void)want_huge;
    mem.data = std::aligned_alloc(4096, (bytes + 4095) & ~std::size_t{4095});
    if (!mem.data) {
        throw std::bad_alloc();
    }
#endif
    std::memset(mem.data, 0, bytes);
    return mem;
}

inline void free_hot(HotMemory& mem) noexcept {
    if (!mem.data) {
        return;
    }
#if defined(__linux__) || defined(__APPLE__)
    munmap(mem.data, mem.bytes);
#else
    std::free(mem.data);
#endif
    mem = {};
}

}  // namespace tickwire::perf
