#pragma once

#include "elapsed_timer.hpp"

#include <fmt/format.h>

#include <chrono>

/**
 * @brief Prints an elapsed timer as the seconds it has measured, as a double.
 *
 * Seconds, not the clock's own tick count: a timer on @c tick_clock counts
 * nanoseconds and one on a coarser clock does not, so printing the raw count
 * made two timers in one log line mean different things. Format specs are
 * those of @c double, so @c "{:.3f}" works.
 */
template <exchange::foundation::chrono::monotonic_clock C>
struct fmt::formatter<exchange::foundation::chrono::basic_elapsed_timer<C>>
	: fmt::formatter<double> {
	auto format(const exchange::foundation::chrono::basic_elapsed_timer<C> &timer,
				format_context &ctx) const -> format_context::iterator {
		return formatter<double>::format(
			std::chrono::duration<double>(timer.duration_elapsed()).count(),
			ctx);
	}
};
