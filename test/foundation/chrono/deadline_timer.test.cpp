#include "foundation/chrono/deadline_timer.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <concepts>
#include <cstdint>
#include <limits>
#include <ratio>
#include <thread>

// A deadline saturates on every clock: one too far ahead is forever, one too
// far behind is long past, and neither wraps into the other.

using namespace exchange::foundation::chrono;
using namespace std::chrono_literals;

namespace {

// Whether a timer offers the Unix-time members; only wall_clock should.
template <class Timer>
concept deadline_has_unix_time = requires(Timer timer) {
	Timer::at_ms(std::int64_t{0});
	timer.millis_since_epoch();
};

constexpr auto DEADLINE_BIG = std::numeric_limits<std::int64_t>::max();
constexpr auto DEADLINE_LOW = std::numeric_limits<std::int64_t>::min();

} // namespace

static_assert(standard_clock<wall_clock> && !monotonic_clock<wall_clock>);
static_assert(monotonic_clock<tick_clock>);
static_assert(monotonic_clock<std::chrono::steady_clock>);
static_assert(deadline_has_unix_time<deadline_timer>);
static_assert(
	!deadline_has_unix_time<basic_deadline_timer<std::chrono::steady_clock>>);
static_assert(!deadline_has_unix_time<tick_deadline_timer>);
static_assert(std::same_as<deadline_timer::time_point,
						   std::chrono::sys_time<std::chrono::milliseconds>>);

TEST(DeadlineTimer, AHugeRelativeDeadlineIsForever) {
	EXPECT_TRUE(deadline_timer::after_s(DEADLINE_BIG).is_forever());
	EXPECT_TRUE(deadline_timer::after_ms(DEADLINE_BIG).is_forever());
	EXPECT_FALSE(deadline_timer::after_s(DEADLINE_BIG).has_expired());
}

TEST(DeadlineTimer, AHugeNegativeDeadlineIsLongPastNotWrapped) {
	EXPECT_TRUE(deadline_timer::after_s(DEADLINE_LOW).has_expired());
	EXPECT_TRUE(deadline_timer::at_ms(DEADLINE_LOW).has_expired());
	EXPECT_EQ(deadline_timer::at_s(DEADLINE_LOW).remaining_time(),
			  deadline_timer::duration::zero());
}

TEST(DeadlineTimer, AHugeAbsoluteDeadlineIsForever) {
	EXPECT_TRUE(deadline_timer::at_s(DEADLINE_BIG).is_forever());
	EXPECT_EQ(deadline_timer::at_ms(DEADLINE_BIG), deadline_timer::forever());
}

TEST(DeadlineTimer, OrdinaryDeadlinesAreExact) {
	EXPECT_EQ(deadline_timer::at_s(100).millis_since_epoch(), 100'000);
	EXPECT_EQ(deadline_timer::at_ms(1500).millis_since_epoch(), 1500);
	EXPECT_FALSE(deadline_timer::after_s(60).is_forever());
}

TEST(DeadlineTimer, TheLargestDurationFromNowIsForeverOnEveryClock) {
	// Not hours::max(): MSVC's hours count in int, so its maximum is 245
	// thousand years - still short of forever once scaled to milliseconds.
	constexpr auto huge =
		std::chrono::duration<std::int64_t, std::ratio<3600>>::max();
	EXPECT_TRUE(basic_deadline_timer<std::chrono::steady_clock>::after(huge)
					.is_forever());
	EXPECT_TRUE(tick_deadline_timer::after(huge).is_forever());
	EXPECT_TRUE(deadline_timer::after(huge).is_forever());
}

TEST(DeadlineTimer, TheMostNegativeDurationIsLongPastNotWrapped) {
	using steady = std::chrono::steady_clock;
	const auto past =
		basic_deadline_timer<steady>::after(std::chrono::hours::min());
	EXPECT_TRUE(past.has_expired());
	EXPECT_EQ(past.remaining_time(), steady::duration::zero());
	EXPECT_TRUE(deadline_timer::after(std::chrono::hours::min()).has_expired());
}

TEST(DeadlineTimer, ForeverNeverExpiresAndHasAllTheTimeTheClockHasLeft) {
	using steady       = std::chrono::steady_clock;
	const auto forever = basic_deadline_timer<steady>::forever();
	EXPECT_TRUE(forever.is_forever());
	EXPECT_FALSE(forever.has_expired());

	// max() less now(): exactly max() only on a clock at its epoch. Read now()
	// first, so the timer's own reading is the later one.
	const auto at_most =
		steady::duration::max() - steady::now().time_since_epoch();
	EXPECT_LE(forever.remaining_time(), at_most);
	EXPECT_GT(forever.remaining_time(), at_most - 1h);
}

TEST(DeadlineTimer, KeepsUnixTimesOnTheWallClock) {
	constexpr std::int64_t at_ms = 1'700'000'000'050;
	const auto timer             = deadline_timer::at_ms(at_ms);

	EXPECT_EQ(timer.millis_since_epoch(), at_ms);
	EXPECT_EQ(timer.to_date_time(), date_time::from_msecs_since_epoch(at_ms));
	EXPECT_EQ(deadline_timer::at(timer.to_date_time()), timer);
	EXPECT_EQ(deadline_timer::at_s(100).to_date_time(),
			  date_time::from_secs_since_epoch(100));
	EXPECT_EQ(deadline_timer::forever().to_date_time(),
			  date_time::distant_future());
}

// Waits on the real clock, but only for the direction sleep_for guarantees: it
// never returns early, so the short timer must have expired. The long timer is
// far enough out that a descheduled test cannot reach it.
TEST(DeadlineTimer, ExpiresOnTheRealClock) {
	const auto soon = deadline_timer::after_ms(20);
	const auto late = deadline_timer::after_s(3600);
	EXPECT_LE(soon.remaining_time(), 20ms);

	std::this_thread::sleep_for(60ms);
	EXPECT_TRUE(soon.has_expired());
	EXPECT_EQ(soon.remaining_time(), deadline_timer::duration::zero());
	EXPECT_FALSE(late.has_expired());
}
