#pragma once

#include "clock.hpp"

#include <chrono>
#include <cstdint>

namespace exchange::foundation::chrono {

/**
 * @brief Measures time elapsed since a start point.
 *
 * Shaped after @c QElapsedTimer. The counterpart of @c basic_deadline_timer,
 * which is when something must be done *by*, on the same choice of clock.
 *
 * @tparam Clock A steady clock - requiring it is what keeps a wall-clock step
 *         from producing a negative or enormous interval. @c steady_clock by
 *         default; @c tick_clock for short spans on the hot path, where
 *         @c steady_clock is costly on macOS.
 */
template <monotonic_clock Clock = std::chrono::steady_clock>
class basic_elapsed_timer {
public:
	using clock    = Clock;
	using duration = typename Clock::duration;

	/// Starts the timer now.
	basic_elapsed_timer() noexcept : start_(Clock::now()) {}

	/// Restarts the timer from now.
	void start() noexcept { start_ = Clock::now(); }

	/// Restarts the timer and returns the milliseconds elapsed since the
	/// previous start, like @c QElapsedTimer::restart().
	[[nodiscard]] std::chrono::milliseconds restart() noexcept {
		const auto now = Clock::now();
		const auto ms =
			std::chrono::duration_cast<std::chrono::milliseconds>(now - start_);
		start_ = now;
		return ms;
	}

	/// When the timer was last started.
	[[nodiscard]] typename Clock::time_point started() const noexcept {
		return start_;
	}

	[[nodiscard]] duration duration_elapsed() const noexcept {
		return Clock::now() - start_;
	}

	[[nodiscard]] std::chrono::milliseconds elapsed() const noexcept {
		return std::chrono::duration_cast<std::chrono::milliseconds>(
			duration_elapsed());
	}

	[[nodiscard]] std::int64_t nsecs_elapsed() const noexcept {
		return std::chrono::duration_cast<std::chrono::nanoseconds>(
				   duration_elapsed())
			.count();
	}

	/// True once at least @p timeout has elapsed since start or the last
	/// @c restart().
	[[nodiscard]] bool
	has_expired(std::chrono::duration<double> timeout) const noexcept {
		return duration_elapsed() >= timeout;
	}

private:
	typename Clock::time_point start_;
};

using elapsed_timer = basic_elapsed_timer<>;

} // namespace exchange::foundation::chrono
