#pragma once

#include "foundation/config.hpp"

#include <atomic>

#if EXCHANGE_TSAN
extern "C" {
void __tsan_acquire(void *addr);
void __tsan_release(void *addr);
}
#endif

namespace exchange::foundation::concurrency {

namespace detail {

#if EXCHANGE_TSAN && EXCHANGE_GCC
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wtsan"
#endif

template <std::memory_order Order>
inline void hardware_fence() noexcept {
#if EXCHANGE_TSAN
	// The order is a template argument, not a parameter: at -O0 GCC cannot see
	// through a runtime order and would emit seq_cst for all three. The enum
	// values are the __ATOMIC_* constants on libstdc++ and libc++; MSVC has no
	// TSan and never reaches this branch.
	__atomic_thread_fence(static_cast<int>(Order));
#else
	std::atomic_thread_fence(Order);
#endif
}

#if EXCHANGE_TSAN && EXCHANGE_GCC
#pragma GCC diagnostic pop
#endif

} // namespace detail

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
 * The edge is deliberately coarse: callers pass one address per structure
 * (the bucket, the domain), so every thread that fences on it synchronises with
 * every other, which makes TSan quieter than the real orders would. It never
 * makes the program wrong, only TSan blind to a reader that skips its fence.
 *
 * Under TSan the builtin is used rather than @c std::atomic_thread_fence so the
 * diagnostic lands in this file, where it can be silenced, and not inside
 * libstdc++'s @c atomic_base.h.
 */
inline void fence_release([[maybe_unused]] const void *sync) noexcept {
#if EXCHANGE_TSAN
	__tsan_release(const_cast<void *>(sync));
#endif
	detail::hardware_fence<std::memory_order_release>();
}

inline void fence_acquire([[maybe_unused]] const void *sync) noexcept {
	detail::hardware_fence<std::memory_order_acquire>();
#if EXCHANGE_TSAN
	__tsan_acquire(const_cast<void *>(sync));
#endif
}

inline void fence_seq_cst([[maybe_unused]] const void *sync) noexcept {
#if EXCHANGE_TSAN
	__tsan_release(const_cast<void *>(sync));
#endif
	detail::hardware_fence<std::memory_order_seq_cst>();
#if EXCHANGE_TSAN
	__tsan_acquire(const_cast<void *>(sync));
#endif
}

} // namespace exchange::foundation::concurrency
