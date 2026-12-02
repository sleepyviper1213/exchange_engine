#pragma once

#include "foundation/util/saturating.hpp"

#include <chrono>
#include <compare>
#include <cstdint>
#include <limits>
#include <ratio>
#include <type_traits>

namespace exchange::foundation::chrono {

/**
 * @brief A point on the wall clock: milliseconds since the Unix epoch.
 *
 * Millisecond resolution on purpose. It is what a venue and a file exchange -
 * expiry stamps, snapshot deadlines - where @c wall_time is the engine's
 * nanosecond reading of the same clock. Not monotonic: to measure an interval
 * use @c elapsed_timer.
 *
 * Unlike @c std::chrono::time_point it never converts implicitly to a finer
 * unit, which is what made a maximal millisecond time point overflow once it
 * was read as nanoseconds.
 *
 * @par No undefined behaviour inside
 * Every operation saturates, so no member has any for any argument. The only
 * way to reach it is through the standard library after the value has left this
 * class: see @c to_std_sys_milliseconds. @c from_std_time_point rejects at
 * compile time the one input type that would be unsafe.
 */
class date_time {
public:
	/// The Unix epoch.
	constexpr date_time() noexcept = default;

	/// The current time, from @c std::chrono::system_clock.
	[[nodiscard]] static date_time current() noexcept {
		return from_std_time_point(std::chrono::system_clock::now());
	}

	[[nodiscard]] static constexpr date_time
	from_msecs_since_epoch(std::int64_t ms) noexcept {
		return date_time(ms);
	}

	/// Seconds saturate on overflow.
	[[nodiscard]] static constexpr date_time
	from_secs_since_epoch(std::int64_t secs) noexcept {
		return date_time(foundation::util::saturating_mul(secs, MS_PER_S));
	}

	/**
	 * @brief From a system-clock time point of any integral resolution, rounded
	 *        down to a whole millisecond. Values beyond the range saturate to
	 *        @c distant_past / @c distant_future.
	 *
	 * @warning Undefined behaviour is avoided by construction, not by checking:
	 *          @p Duration must have an integral rep. Converting a floating-point
	 *          count that is NaN, infinite or out of the int64 range would be
	 *          undefined, so such a time point does not compile.
	 */
	template <typename Duration>
	[[nodiscard]] static constexpr date_time
	from_std_time_point(std::chrono::sys_time<Duration> tp) noexcept {
		static_assert(std::is_integral_v<typename Duration::rep>,
					  "a floating-point time point cannot be converted safely");
		using period = typename Duration::period;
		if constexpr (std::ratio_greater_equal_v<period, std::milli>) {
			// A whole number of milliseconds per tick: scale with saturation,
			// since the standard's own conversion would overflow near the
			// limits.
			using factor = std::ratio_divide<period, std::milli>;
			static_assert(factor::den == 1);
			return from_msecs_since_epoch(foundation::util::saturating_mul(
				static_cast<std::int64_t>(tp.time_since_epoch().count()),
				static_cast<std::int64_t>(factor::num)));
		} else {
			return from_msecs_since_epoch(
				std::chrono::floor<std::chrono::milliseconds>(tp)
					.time_since_epoch()
					.count());
		}
	}

	/// The instants before and after every other one. A @c date_time is never
	/// null or invalid: arithmetic that would leave the range lands here.
	[[nodiscard]] static constexpr date_time distant_past() noexcept {
		return date_time(std::numeric_limits<std::int64_t>::min());
	}
	[[nodiscard]] static constexpr date_time distant_future() noexcept {
		return date_time(std::numeric_limits<std::int64_t>::max());
	}

	[[nodiscard]] constexpr std::int64_t to_msecs_since_epoch() const noexcept {
		return ms_;
	}

	/// Whole seconds, rounded down - also before the epoch.
	[[nodiscard]] constexpr std::int64_t to_secs_since_epoch() const noexcept {
		const std::int64_t secs = ms_ / MS_PER_S;
		return ms_ % MS_PER_S < 0 ? secs - 1 : secs;
	}

	/**
	 * @brief This instant as a standard system-clock time point. The conversion
	 *        itself is exact and never overflows.
	 *
	 * @warning Undefined behaviour, in the standard library and not here: near
	 *          the extremes (@c distant_past, @c distant_future, and anything
	 *          within about 292 years of them when counted in nanoseconds) the
	 *          result must not be converted to a finer unit such as
	 *          @c system_clock::time_point, nor formatted as a calendar date.
	 *          Those signed conversions overflow. Compare with the distant
	 *          instants first, or stay in milliseconds.
	 */
	[[nodiscard]] constexpr std::chrono::sys_time<std::chrono::milliseconds>
	to_std_sys_milliseconds() const noexcept {
		return std::chrono::sys_time<std::chrono::milliseconds>(
			std::chrono::milliseconds(ms_));
	}

	/// This instant moved by @p ms, saturating.
	[[nodiscard]] constexpr date_time add_msecs(std::int64_t ms) const noexcept {
		return date_time(foundation::util::saturating_add(ms_, ms));
	}

	/// This instant moved by @p secs, saturating.
	[[nodiscard]] constexpr date_time
	add_secs(std::int64_t secs) const noexcept {
		return add_msecs(foundation::util::saturating_mul(secs, MS_PER_S));
	}

	/// Milliseconds from this instant to @p other, negative if @p other is
	/// earlier; saturating.
	[[nodiscard]] constexpr std::int64_t
	msecs_to(date_time other) const noexcept {
		return foundation::util::saturating_sub(other.ms_, ms_);
	}

	friend constexpr std::strong_ordering operator<=>(date_time,
													  date_time) noexcept =
		default;

private:
	static constexpr std::int64_t MS_PER_S = 1000;

	explicit constexpr date_time(std::int64_t ms) noexcept : ms_(ms) {}

	std::int64_t ms_ = 0;
};

} // namespace exchange::foundation::chrono
