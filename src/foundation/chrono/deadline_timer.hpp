#pragma once

#include "clock.hpp"
#include "date_time.hpp"
#include "foundation/util/saturating.hpp"
#include "tick_clock.hpp"
#include "wall_clock.hpp"

#include <chrono>
#include <compare>
#include <concepts>
#include <cstdint>
#include <ratio>
#include <type_traits>

namespace exchange::foundation::chrono {

namespace detail {

/// @p d in the duration @p To, clamped to the range of @p To instead of
/// overflowing. Integral counts only: a floating-point count could be NaN.
template <class To, class Rep, class Period>
[[nodiscard]] constexpr To
saturating_duration_cast(std::chrono::duration<Rep, Period> d) noexcept {
	static_assert(std::is_integral_v<Rep> &&
					  std::is_integral_v<typename To::rep>,
				  "a floating-point duration cannot be converted safely");
	using to_rep = typename To::rep;
	using ratio  = std::ratio_divide<Period, typename To::period>;
	if constexpr (ratio::den == 1) {
		// To is as fine or finer: scale up, which is where overflow lives.
		return To(foundation::util::saturating_mul(
			foundation::util::saturating_cast<to_rep>(d.count()),
			static_cast<to_rep>(ratio::num)));
	} else {
		static_assert(ratio::num == 1, "periods must divide one another");
		// To is coarser: dividing cannot overflow.
		return std::chrono::floor<To>(d);
	}
}

} // namespace detail

/**
 * @brief A deadline on the clock @p C: when something must be done *by*, as
 *        @c basic_elapsed_timer is how long something has run.
 *
 * Shaped after @c QDeadlineTimer, with the clock a template parameter.
 *
 * Every construction saturates: a deadline too far ahead is @c forever(), one
 * too far behind is the earliest instant - never a wrapped value, which would
 * turn "never" into "already" and the reverse.
 *
 * @tparam C Any standard clock. @c steady_clock by default; @c wall_clock for
 *         deadlines that are Unix times (@c deadline_timer); @c tick_clock on the
 *         hot path.
 */
template <standard_clock C = std::chrono::steady_clock>
class basic_deadline_timer {
public:
	using clock      = C;
	using duration   = typename C::duration;
	using time_point = typename C::time_point;

	/// A deadline at @p deadline.
	[[nodiscard]] static basic_deadline_timer at(time_point deadline) noexcept {
		return basic_deadline_timer(deadline);
	}

	/// A deadline @p from_now after now, saturating. Negative is in the past.
	template <class Rep, class Period>
	[[nodiscard]] static basic_deadline_timer
	after(std::chrono::duration<Rep, Period> from_now) noexcept {
		const auto now = C::now().time_since_epoch().count();
		const auto by =
			detail::saturating_duration_cast<duration>(from_now).count();
		return basic_deadline_timer(
			time_point(duration(foundation::util::saturating_add(now, by))));
	}

	/// A deadline that never passes.
	[[nodiscard]] static basic_deadline_timer forever() noexcept {
		return basic_deadline_timer(time_point::max());
	}

	[[nodiscard]] time_point deadline() const noexcept { return deadline_; }

	[[nodiscard]] bool is_forever() const noexcept {
		return deadline_ == time_point::max();
	}

	[[nodiscard]] bool has_expired() const noexcept {
		return C::now() >= deadline_;
	}

	/// Time left, clamped to zero once the deadline has passed.
	[[nodiscard]] duration remaining_time() const noexcept {
		const auto left =
			foundation::util::saturating_sub(deadline_.time_since_epoch().count(),
											 C::now().time_since_epoch().count());
		return left > 0 ? duration(left) : duration::zero();
	}

	// Unix times, which mean something only on the wall clock: key expiry,
	// snapshot and journal deadlines.

	/// A deadline at @p deadline.
	[[nodiscard]] static basic_deadline_timer at(date_time deadline) noexcept
		requires std::same_as<C, wall_clock>
	{
		return at(deadline.to_std_sys_milliseconds());
	}

	/// A deadline at an absolute Unix time, in seconds; saturating.
	[[nodiscard]] static basic_deadline_timer
	at_s(std::int64_t unix_secs) noexcept
		requires std::same_as<C, wall_clock>
	{
		return at(date_time::from_secs_since_epoch(unix_secs));
	}

	/// A deadline at an absolute Unix time, in milliseconds.
	[[nodiscard]] static basic_deadline_timer at_ms(std::int64_t unix_ms) noexcept
		requires std::same_as<C, wall_clock>
	{
		return at(date_time::from_msecs_since_epoch(unix_ms));
	}

	/// A deadline @p secs after now; saturating.
	[[nodiscard]] static basic_deadline_timer after_s(std::int64_t secs) noexcept
		requires std::same_as<C, wall_clock>
	{
		return after(std::chrono::seconds(secs));
	}

	/// A deadline @p millis after now; saturating.
	[[nodiscard]] static basic_deadline_timer
	after_ms(std::int64_t millis) noexcept
		requires std::same_as<C, wall_clock>
	{
		return after(std::chrono::milliseconds(millis));
	}

	/// The deadline as milliseconds since the Unix epoch, for the wire and the
	/// files, which exchange POSIX times.
	[[nodiscard]] std::int64_t millis_since_epoch() const noexcept
		requires std::same_as<C, wall_clock>
	{
		return deadline_.time_since_epoch().count();
	}

	/// The deadline as a @c date_time: exact, both being Unix milliseconds.
	[[nodiscard]] date_time to_date_time() const noexcept
		requires std::same_as<C, wall_clock>
	{
		return date_time::from_msecs_since_epoch(millis_since_epoch());
	}

	friend auto operator<=>(const basic_deadline_timer &,
							const basic_deadline_timer &) = default;

private:
	explicit basic_deadline_timer(time_point deadline) noexcept
		: deadline_(deadline) {}

	time_point deadline_;
};

/// Deadlines that are Unix times, on the wall clock.
using deadline_timer = basic_deadline_timer<wall_clock>;

/// Timeouts checked on the hot path, where @c steady_clock is costly on macOS.
using tick_deadline_timer = basic_deadline_timer<tick_clock>;

} // namespace exchange::foundation::chrono
