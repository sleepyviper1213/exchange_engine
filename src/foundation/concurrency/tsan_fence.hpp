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
 * Under TSan the builtin is used rather than @c std::atomic_thread_fence so the
 * diagnostic lands in this file, where it can be silenced, and not inside
 * libstdc++'s @c atomic_base.h; MSVC has no such builtin and never runs TSan.
 */
namespace detail {

#if defined(__GNUC__) && !defined(__clang__) && defined(EXCHANGE_TSAN_ENABLED)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wtsan"
#endif

inline void hardware_fence(std::memory_order order) noexcept {
#ifdef EXCHANGE_TSAN_ENABLED
	// The values of std::memory_order are the __ATOMIC_* constants on both
	// libstdc++ and libc++; MSVC never reaches this branch.
	__atomic_thread_fence(static_cast<int>(order));
#else
	std::atomic_thread_fence(order);
#endif
}

#if defined(__GNUC__) && !defined(__clang__) && defined(EXCHANGE_TSAN_ENABLED)
#pragma GCC diagnostic pop
#endif

} // namespace detail

inline void fence_release([[maybe_unused]] const void *sync) noexcept {
#ifdef EXCHANGE_TSAN_ENABLED
	__tsan_release(const_cast<void *>(sync));
#endif
	detail::hardware_fence(std::memory_order_release);
}

inline void fence_acquire([[maybe_unused]] const void *sync) noexcept {
	detail::hardware_fence(std::memory_order_acquire);
#ifdef EXCHANGE_TSAN_ENABLED
	__tsan_acquire(const_cast<void *>(sync));
#endif
}

inline void fence_seq_cst([[maybe_unused]] const void *sync) noexcept {
#ifdef EXCHANGE_TSAN_ENABLED
	__tsan_release(const_cast<void *>(sync));
#endif
	detail::hardware_fence(std::memory_order_seq_cst);
#ifdef EXCHANGE_TSAN_ENABLED
	__tsan_acquire(const_cast<void *>(sync));
#endif
}

} // namespace exchange::foundation::concurrency
