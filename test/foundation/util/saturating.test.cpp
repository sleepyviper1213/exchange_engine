#include "foundation/util/saturating.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <limits>

// Saturating arithmetic clamps to the range instead of wrapping or invoking
// undefined behaviour. The edges are where the implementations differ: the most
// negative value over -1, the product of two minima, and the unsigned
// underflow that must stop at zero.

using exchange::foundation::util::saturating_add;
using exchange::foundation::util::saturating_cast;
using exchange::foundation::util::saturating_div;
using exchange::foundation::util::saturating_mul;
using exchange::foundation::util::saturating_sub;

namespace {
constexpr std::int64_t SATURATING_MAX  = std::numeric_limits<std::int64_t>::max();
constexpr std::int64_t SATURATING_MIN  = std::numeric_limits<std::int64_t>::min();
constexpr std::uint32_t SATURATING_UMAX =
	std::numeric_limits<std::uint32_t>::max();
} // namespace

// Usable in constant expressions, as the standard functions are.
static_assert(saturating_add<std::int64_t>(SATURATING_MAX, 1) == SATURATING_MAX);
static_assert(saturating_mul<std::int64_t>(SATURATING_MIN, -1) == SATURATING_MAX);
static_assert(saturating_sub<std::int64_t>(SATURATING_MIN, 1) == SATURATING_MIN);
static_assert(saturating_cast<std::uint8_t>(300) == 255);

TEST(Saturating, SignedAdditionClampsAtEitherEnd) {
	EXPECT_EQ(saturating_add<std::int64_t>(SATURATING_MAX, 1), SATURATING_MAX);
	EXPECT_EQ(saturating_add<std::int64_t>(SATURATING_MIN, -1), SATURATING_MIN);
	EXPECT_EQ(saturating_add<std::int64_t>(40, 2), 42);
	EXPECT_EQ(saturating_add<std::int64_t>(SATURATING_MAX, SATURATING_MIN), -1);
}

TEST(Saturating, SignedSubtractionClampsAtEitherEnd) {
	EXPECT_EQ(saturating_sub<std::int64_t>(SATURATING_MIN, 1), SATURATING_MIN);
	EXPECT_EQ(saturating_sub<std::int64_t>(SATURATING_MAX, -1), SATURATING_MAX);
	EXPECT_EQ(saturating_sub<std::int64_t>(SATURATING_MIN + 1, 1), SATURATING_MIN);
}

TEST(Saturating, SignedMultiplicationClampsAtEitherEnd) {
	EXPECT_EQ(saturating_mul<std::int64_t>(SATURATING_MAX, 2), SATURATING_MAX);
	EXPECT_EQ(saturating_mul<std::int64_t>(SATURATING_MAX, -2), SATURATING_MIN);
	EXPECT_EQ(saturating_mul<std::int64_t>(SATURATING_MIN, -1), SATURATING_MAX);
	EXPECT_EQ(saturating_mul<std::int64_t>(SATURATING_MIN, SATURATING_MIN),
			  SATURATING_MAX);
	EXPECT_EQ(saturating_mul<std::int64_t>(-3, 7), -21);
	EXPECT_EQ(saturating_mul<std::int64_t>(SATURATING_MIN, 1), SATURATING_MIN);
}

TEST(Saturating, ZeroTimesAnythingIsZero) {
	EXPECT_EQ(saturating_mul<std::int64_t>(0, SATURATING_MIN), 0);
	EXPECT_EQ(saturating_mul<std::int64_t>(SATURATING_MAX, 0), 0);
	EXPECT_EQ(saturating_mul<std::uint32_t>(0, SATURATING_UMAX), 0U);
}

TEST(Saturating, TheMostNegativeOverMinusOneIsTheMaximum) {
	EXPECT_EQ(saturating_div<std::int64_t>(SATURATING_MIN, -1), SATURATING_MAX);
	EXPECT_EQ(saturating_div<std::int64_t>(SATURATING_MIN, 2),
			  SATURATING_MIN / 2);
	EXPECT_EQ(saturating_div<std::int64_t>(-7, 2), -3);
}

TEST(Saturating, UnsignedResultsClampAtZeroAndTheMaximum) {
	EXPECT_EQ(saturating_add<std::uint32_t>(SATURATING_UMAX, 1), SATURATING_UMAX);
	EXPECT_EQ(saturating_sub<std::uint32_t>(0, 1), 0U);
	EXPECT_EQ(saturating_mul<std::uint32_t>(SATURATING_UMAX, 2), SATURATING_UMAX);
	EXPECT_EQ(saturating_add<std::uint32_t>(40, 2), 42U);
}

TEST(Saturating, NarrowTypesClampAtTheirOwnRange) {
	EXPECT_EQ(saturating_add<std::int8_t>(100, 100), 127);
	EXPECT_EQ(saturating_add<std::int8_t>(-100, -100), -128);
	EXPECT_EQ(saturating_mul<std::int8_t>(-128, -1), 127);
	EXPECT_EQ(saturating_mul<std::int8_t>(64, 2), 127);
	EXPECT_EQ(saturating_mul<std::int8_t>(-64, 2), -128);
	EXPECT_EQ(saturating_mul<std::uint8_t>(16, 16), 255);
	EXPECT_EQ(saturating_mul<std::uint16_t>(65535, 65535), 65535);
}

TEST(Saturating, CastClampsToTheTargetRange) {
	EXPECT_EQ(saturating_cast<std::uint8_t>(300), 255);
	EXPECT_EQ(saturating_cast<std::uint8_t>(-5), 0);
	EXPECT_EQ(saturating_cast<std::int8_t>(-300), -128);
	EXPECT_EQ(saturating_cast<std::int32_t>(SATURATING_MAX),
			  std::numeric_limits<std::int32_t>::max());
	EXPECT_EQ(saturating_cast<std::int64_t>(std::uint64_t{1} << 63),
			  SATURATING_MAX);
	EXPECT_EQ(saturating_cast<std::uint32_t>(std::int64_t{42}), 42U);
}
