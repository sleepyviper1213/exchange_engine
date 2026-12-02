#include "foundation/chrono/elapsed_timer.hpp"

#include "foundation/chrono/format.hpp"
#include "foundation/chrono/tick_timer.hpp"

#include <fmt/format.h>
#include <gtest/gtest.h>

#include <chrono>
#include <concepts>
#include <string>
#include <thread>

// An elapsed time is measured on a steady clock, so it cannot go backwards and
// a wall-clock step cannot turn it negative. The tests wait only in the
// direction sleep_for guarantees - it never returns early.

using namespace exchange::foundation::chrono;
using namespace std::chrono_literals;

static_assert(std::same_as<elapsed_timer,
						   basic_elapsed_timer<std::chrono::steady_clock>>);
static_assert(std::same_as<tick_timer, basic_elapsed_timer<tick_clock>>);

TEST(ElapsedTimer, StartsAtAboutZero) {
	const elapsed_timer timer;
	EXPECT_GE(timer.nsecs_elapsed(), 0);
	EXPECT_LT(timer.elapsed(), 1s);
}

TEST(ElapsedTimer, NeverRunsBackwards) {
	const elapsed_timer timer;
	auto previous = timer.nsecs_elapsed();
	for (int i = 0; i < 1000; ++i) {
		const auto now = timer.nsecs_elapsed();
		ASSERT_GE(now, previous);
		previous = now;
	}
}

TEST(ElapsedTimer, MeasuresASleep) {
	const elapsed_timer timer;
	std::this_thread::sleep_for(30ms);
	EXPECT_GE(timer.elapsed(), 25ms);
	EXPECT_GE(timer.duration_elapsed(), 25ms);
}

TEST(ElapsedTimer, RestartReturnsTheSpanAndStartsAgain) {
	elapsed_timer timer;
	std::this_thread::sleep_for(30ms);

	const auto span = timer.restart();
	EXPECT_GE(span, 25ms);
	EXPECT_LT(timer.elapsed(), span);
}

TEST(ElapsedTimer, StartResetsTheOrigin) {
	elapsed_timer timer;
	std::this_thread::sleep_for(30ms);
	const auto before = timer.started();

	timer.start();
	EXPECT_GE(timer.started(), before);
	EXPECT_LT(timer.elapsed(), 25ms);
}

TEST(ElapsedTimer, ExpiresOnceTheTimeoutHasPassed) {
	const elapsed_timer timer;
	EXPECT_FALSE(timer.has_expired(1h));
	EXPECT_TRUE(timer.has_expired(0s));

	std::this_thread::sleep_for(30ms);
	EXPECT_TRUE(timer.has_expired(20ms));
}

TEST(ElapsedTimer, WorksOnTheTickClockToo) {
	const tick_timer timer;
	std::this_thread::sleep_for(30ms);
	EXPECT_GE(timer.elapsed(), 25ms);
	EXPECT_GE(timer.nsecs_elapsed(), 25'000'000);
}

TEST(ElapsedTimer, PrintsSecondsWhateverTheClockCounts) {
	const elapsed_timer steady;
	const tick_timer tick;
	std::this_thread::sleep_for(30ms);

	// Both counted in nanoseconds underneath; both must print as seconds.
	EXPECT_GE(std::stod(fmt::format("{}", steady)), 0.025);
	EXPECT_LT(std::stod(fmt::format("{}", steady)), 30.0);
	EXPECT_GE(std::stod(fmt::format("{}", tick)), 0.025);
	EXPECT_EQ(fmt::format("{:.0f}", steady), "0");
}
