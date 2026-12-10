#pragma once
#include "foundation/config.hpp"

#include <chrono>

#if EXCHANGE_APPLE
#include <mach/mach_time.h>
#endif

namespace exchange::foundation::chrono {

/**
 * @brief A monotonic clock cheap enough to read twice per message.
 *
 * For timing short spans on the hot path. On macOS @c std::chrono::steady_clock
 * goes through @c clock_gettime and @c mach_continuous_time, which also counts
 * time asleep and costs several times a plain counter read; this reads
 * @c mach_absolute_time instead. Elsewhere it is @c steady_clock, which is
 * already cheap (the vDSO on Linux, QueryPerformanceCounter on Windows).
 *
 * Do not use it for deadlines or anything that must keep counting while the
 * machine sleeps: on macOS it stops then.
 *
 * @par Header-only
 * @c now() is inline so that a call from another module is not a call across a
 * shared-library boundary, which would cost more than the read it wraps.
 *
 * @note The macOS path is not exercised by the Windows and Linux presets; run
 *       the @c TickClock suite on a macOS runner before trusting it.
 */
struct tick_clock {
	using duration   = std::chrono::nanoseconds;
	using rep        = duration::rep;
	using period     = duration::period;
	using time_point = std::chrono::time_point<tick_clock>;

	static constexpr bool is_steady = true;

	[[nodiscard]] static time_point now() noexcept;
};

#if EXCHANGE_APPLE

namespace detail {

// Ticks to nanoseconds: 1/1 on Intel, 125/3 on Apple silicon. Read once rather
// than on every call, as clock_gettime does.
[[nodiscard]] inline const mach_timebase_info_data_t &mach_timebase() noexcept {
	static const mach_timebase_info_data_t info = [] {
		mach_timebase_info_data_t value{};
		mach_timebase_info(&value);
		return value;
	}();
	return info;
}

} // namespace detail

inline tick_clock::time_point tick_clock::now() noexcept {
	// No overflow for about a century of uptime at 24 MHz ticks.
	const auto ticks = static_cast<rep>(mach_absolute_time());
	const auto &base = detail::mach_timebase();
	return time_point(duration(ticks * base.numer / base.denom));
}

#else

inline tick_clock::time_point tick_clock::now() noexcept {
	return time_point(std::chrono::duration_cast<duration>(
		std::chrono::steady_clock::now().time_since_epoch()));
}

#endif

} // namespace exchange::foundation::chrono
