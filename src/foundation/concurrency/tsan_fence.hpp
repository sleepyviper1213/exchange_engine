#pragma once

#include <atomic>

#if defined(__SANITIZE_THREAD__)
#define EXCHANGE_TSAN_ENABLED 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define EXCHANGE_TSAN_ENABLED 1
#endif
#endif

#ifdef EXCHANGE_TSAN_ENABLED
extern "C" {
	void __tsan_acquire(void *addr);
	void __tsan_release(void *addr);
}
#endif

namespace exchange::foundation::concurrency {

/**
 * @brief Standalone fences that ThreadSanitizer can see.
 *
 * TSan does not model @c std::atomic_thread_fence: it reports races a fence
 * already orders, and GCC rejects the call outright with @c -Wtsan (an error
 * under @c -Werror). Where a fence is the right primitive - a seqlock, or the
 * hazard-pointer publish/validate handshake - these wrappers keep the fence and
 * add @c __tsan_release / @c __tsan_acquire on @p sync, the address both sides
 * of the edge share, so the synchronisation is described to TSan explicitly.
 * Outside TSan they are exactly the fence.
 *
 * The builtin is used rather than @c std::atomic_thread_fence so the
 * diagnostic lands in this file, where it can be silenced, and not inside
 * libstdc++'s @c atomic_base.h.
 */
#if defined(__GNUC__) && !defined(__clang__) && defined(EXCHANGE_TSAN_ENABLED)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wtsan"
#endif

inline void fence_release([[maybe_unused]] const void *sync) noexcept {
#ifdef EXCHANGE_TSAN_ENABLED
	__tsan_release(const_cast<void *>(sync));
#endif
	__atomic_thread_fence(__ATOMIC_RELEASE);
}

inline void fence_acquire([[maybe_unused]] const void *sync) noexcept {
	__atomic_thread_fence(__ATOMIC_ACQUIRE);
#ifdef EXCHANGE_TSAN_ENABLED
	__tsan_acquire(const_cast<void *>(sync));
#endif
}

inline void fence_seq_cst([[maybe_unused]] const void *sync) noexcept {
#ifdef EXCHANGE_TSAN_ENABLED
	__tsan_release(const_cast<void *>(sync));
#endif
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
#ifdef EXCHANGE_TSAN_ENABLED
	__tsan_acquire(const_cast<void *>(sync));
#endif
}

#if defined(__GNUC__) && !defined(__clang__) && defined(EXCHANGE_TSAN_ENABLED)
#pragma GCC diagnostic pop
#endif

} // namespace exchange::foundation::concurrency
