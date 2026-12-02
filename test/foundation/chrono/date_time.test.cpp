#include "foundation/chrono/date_time.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <limits>

// date_time is Unix milliseconds in which no operation can overflow: every
// arithmetic step saturates, so "never" cannot wrap into "already".

using exchange::foundation::chrono::date_time;
using namespace std::chrono_literals;

namespace {
constexpr auto DATE_TIME_BIG = std::numeric_limits<std::int64_t>::max();
} // namespace

static_assert(date_time::from_secs_since_epoch(DATE_TIME_BIG) ==
			  date_time::distant_future());
static_assert(date_time::from_msecs_since_epoch(1999).to_secs_since_epoch() == 1);

TEST(DateTime, RoundTripsUnixTimestamps) {
	EXPECT_EQ(date_time::from_msecs_since_epoch(1500).to_msecs_since_epoch(),
			  1500);
	EXPECT_EQ(date_time::from_secs_since_epoch(100).to_msecs_since_epoch(),
			  100'000);
}

TEST(DateTime, RoundsSecondsDownIncludingBeforeTheEpoch) {
	EXPECT_EQ(date_time::from_msecs_since_epoch(1999).to_secs_since_epoch(), 1);
	EXPECT_EQ(date_time::from_msecs_since_epoch(-1).to_secs_since_epoch(), -1);
	EXPECT_EQ(date_time::from_msecs_since_epoch(-1000).to_secs_since_epoch(),
			  -1);
	EXPECT_EQ(date_time::from_msecs_since_epoch(-1001).to_secs_since_epoch(),
			  -2);
}

TEST(DateTime, SecondsThatOverflowSaturate) {
	EXPECT_EQ(date_time::from_secs_since_epoch(DATE_TIME_BIG),
			  date_time::distant_future());
	EXPECT_EQ(date_time::from_secs_since_epoch(-DATE_TIME_BIG),
			  date_time::distant_past());
}

TEST(DateTime, AddingSaturatesInsteadOfWrapping) {
	EXPECT_EQ(date_time::distant_future().add_secs(1),
			  date_time::distant_future());
	EXPECT_EQ(date_time::distant_past().add_msecs(-1),
			  date_time::distant_past());
	EXPECT_EQ(date_time::distant_future().add_secs(DATE_TIME_BIG),
			  date_time::distant_future());
	EXPECT_EQ(date_time::from_msecs_since_epoch(10).add_msecs(5),
			  date_time::from_msecs_since_epoch(15));
}

TEST(DateTime, MeasuringSaturatesInsteadOfWrapping) {
	EXPECT_EQ(date_time::from_msecs_since_epoch(10).msecs_to(
				  date_time::from_msecs_since_epoch(25)),
			  15);
	EXPECT_EQ(date_time::distant_future().msecs_to(date_time::distant_past()),
			  std::numeric_limits<std::int64_t>::min());
}

TEST(DateTime, InstantsOrderChronologically) {
	EXPECT_LT(date_time::from_msecs_since_epoch(1),
			  date_time::from_msecs_since_epoch(2));
	EXPECT_LT(date_time::distant_past(), date_time::current());
	EXPECT_LT(date_time::current(), date_time::distant_future());
}

TEST(DateTime, ConvertsToAndFromStdTimePoints) {
	const auto tp = date_time::from_msecs_since_epoch(1234)
						.to_std_sys_milliseconds();
	EXPECT_EQ(tp.time_since_epoch(), 1234ms);
	EXPECT_EQ(date_time::from_std_time_point(tp),
			  date_time::from_msecs_since_epoch(1234));
}

TEST(DateTime, AFinerTimePointRoundsDownAlsoBeforeTheEpoch) {
	using nanos = std::chrono::sys_time<std::chrono::nanoseconds>;
	EXPECT_EQ(date_time::from_std_time_point(nanos(1'999'999ns)),
			  date_time::from_msecs_since_epoch(1));
	EXPECT_EQ(date_time::from_std_time_point(nanos(-1ns)),
			  date_time::from_msecs_since_epoch(-1));
}

TEST(DateTime, ACoarserTimePointScalesExactlyAndSaturates) {
	using secs = std::chrono::sys_seconds;
	EXPECT_EQ(date_time::from_std_time_point(secs(2s)),
			  date_time::from_msecs_since_epoch(2000));
	EXPECT_EQ(date_time::from_std_time_point(
				  secs(std::chrono::seconds(DATE_TIME_BIG))),
			  date_time::distant_future());
	EXPECT_EQ(date_time::from_std_time_point(secs(std::chrono::seconds(
				  std::numeric_limits<std::int64_t>::min()))),
			  date_time::distant_past());
}
