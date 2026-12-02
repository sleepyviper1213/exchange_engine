#include "foundation/chrono/tick_clock.hpp"

#include "foundation/chrono/clock.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <concepts>
#include <thread>

// tick_clock is steady_clock everywhere but macOS, where it is a cheaper
// counter. What every platform must agree on is below; the macOS counter itself
// needs a macOS runner.

using exchange::foundation::chrono::monotonic_clock;
using exchange::foundation::chrono::tick_clock;
using namespace std::chrono_literals;

static_assert(monotonic_clock<tick_clock>);
static_assert(tick_clock::is_steady);
static_assert(std::same_as<tick_clock::duration, std::chrono::nanoseconds>);

TEST(TickClock, NeverRunsBackwards) {
	auto previous = tick_clock::now();
	for (int i = 0; i < 10'000; ++i) {
		const auto now = tick_clock::now();
		ASSERT_GE(now, previous);
		previous = now;
	}
}

TEST(TickClock, MeasuresASleep) {
	const auto begin = tick_clock::now();
	std::this_thread::sleep_for(30ms);
	const auto span = tick_clock::now() - begin;

	EXPECT_GE(span, 25ms);
	// Generous: this checks the scale, nanoseconds and not ticks, not precision.
	EXPECT_LT(span, 5s);
}

TEST(TickClock, AgreesWithSteadyClockOnTheScaleOfASpan) {
	const auto tick_begin   = tick_clock::now();
	const auto steady_begin = std::chrono::steady_clock::now();
	std::this_thread::sleep_for(50ms);
	const auto tick_span   = tick_clock::now() - tick_begin;
	const auto steady_span = std::chrono::steady_clock::now() - steady_begin;

	const auto skew = tick_span > steady_span ? tick_span - steady_span
											  : steady_span - tick_span;
	EXPECT_LT(skew, 25ms);
}
