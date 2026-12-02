#pragma once

#include "date_time.hpp"

#include <chrono>

namespace exchange::foundation::chrono {

/**
 * @brief The wall clock as a @c std::chrono clock, in milliseconds.
 *
 * Its time points are @c std::chrono::sys_time in milliseconds: POSIX time, the
 * same 64-bit count as @c date_time, which is what files and venues exchange.
 * Standard code reads them directly and @c clock_cast converts them.
 *
 * @note Distinct from @c wall_time and @c wall_now() in @c chrono/wall.hpp,
 *       which are the engine's *nanosecond* reading of the same clock. Use that
 *       for event stamps; use this where a deadline has to be a Unix time and
 *       would otherwise be converted at every comparison.
 *
 * Not monotonic: it follows the system time when it is set.
 */
struct wall_clock {
	using duration   = std::chrono::milliseconds;
	using rep        = duration::rep;
	using period     = duration::period;
	using time_point = std::chrono::sys_time<duration>;

	static constexpr bool is_steady = false;

	[[nodiscard]] static time_point now() noexcept {
		return date_time::current().to_std_sys_milliseconds();
	}
};

} // namespace exchange::foundation::chrono
