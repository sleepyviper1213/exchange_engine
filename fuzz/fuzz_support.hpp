#pragma once
// What every harness under fuzz/ shares: a check that survives NDEBUG, and a
// reader that turns the fuzzer's bytes into structured choices.
//
// Header-only and namespace-free for the reason test fixtures are: each harness
// is its own private executable, so there is no library boundary to protect and
// nothing downstream to collide with.

#include <fmt/format.h>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>

/**
 * @brief Report a broken property and abort.
 *
 * @c abort rather than a return code because a crash is the one signal both
 * drivers treat as a finding: libFuzzer saves the input that caused it, and
 * the replay driver's CTest test fails.
 *
 * @note The MSVC CRT's default abort writes a dialog-sized message and raises
 *       Windows Error Reporting, which stalls an unattended run until someone
 *       dismisses it. Both are turned off here, on the way out, rather than in
 *       a static initialiser every harness would have to remember to include.
 */
[[noreturn]] inline void fuzz_fail(std::string_view what, const char *file,
								   int line) {
	fmt::print(stderr, "{}:{}: fuzz check failed: {}\n", file, line, what);
	std::fflush(stderr);
#if defined(_MSC_VER)
	_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
	std::abort();
}

/**
 * @brief @c assert for a harness: checked in every configuration.
 *
 * A harness's checks are the oracle - the only thing that turns "the fuzzer
 * ran" into "the property held" - so compiling them out under @c NDEBUG would
 * leave a fuzzer that can only ever find crashes. @c assert inside the engine
 * is a separate matter: the libFuzzer tree strips @c NDEBUG for that, and a
 * replay in Release runs without them. @see cmake/Fuzzing.cmake
 */
#define FUZZ_CHECK(cond)                                                       \
	do {                                                                       \
		if (!(cond)) fuzz_fail(#cond, __FILE__, __LINE__);                     \
	} while (false)

/// @brief @c FUZZ_CHECK with an fmt-formatted explanation of what disagreed.
#define FUZZ_CHECK_MSG(cond, ...)                                              \
	do {                                                                       \
		if (!(cond))                                                           \
			fuzz_fail(fmt::format("{} - {}", #cond, fmt::format(__VA_ARGS__)), \
					  __FILE__,                                                \
					  __LINE__);                                               \
	} while (false)

/**
 * @brief The fuzzer's bytes, read front to back as typed choices.
 *
 * Every read succeeds: once the input is spent it yields zeros, so a harness
 * never has to guard a read and a truncated input is simply a shorter run.
 * That is the shape libFuzzer's mutators work best against - a byte flipped
 * anywhere changes one choice rather than invalidating the rest of the input.
 */
class fuzz_input {
public:
	explicit fuzz_input(std::span<const std::uint8_t> bytes) noexcept
		: bytes_(bytes) {}

	fuzz_input(const std::uint8_t *data, std::size_t size) noexcept
		: bytes_(data, size) {}

	[[nodiscard]] bool is_empty() const noexcept { return bytes_.empty(); }

	[[nodiscard]] std::size_t remaining() const noexcept {
		return bytes_.size();
	}

	/// @brief The next @c sizeof(T) bytes as a little-endian @p T, zero-padded
	///        past the end of the input.
	template <std::integral T>
	[[nodiscard]] T take() noexcept {
		using raw = std::make_unsigned_t<T>;
		raw value = 0;
		for (std::size_t i = 0; i < sizeof(T) && !bytes_.empty(); ++i) {
			value |= static_cast<raw>(static_cast<raw>(bytes_.front())
									  << (8 * i));
			bytes_ = bytes_.subspan(1);
		}
		return static_cast<T>(value);
	}

	/// @brief A value in [@p lo, @p hi], both inclusive.
	template <std::integral T>
	[[nodiscard]] T take_in(T lo, T hi) noexcept {
		using wide         = std::uint64_t;
		const wide span    = static_cast<wide>(hi) - static_cast<wide>(lo);
		const wide drawn   = static_cast<wide>(take<std::make_unsigned_t<T>>());
		const wide offset  = span == std::numeric_limits<wide>::max()
								 ? drawn
								 : drawn % (span + 1);
		return static_cast<T>(static_cast<wide>(lo) + offset);
	}

	[[nodiscard]] bool take_bool() noexcept { return (take<std::uint8_t>() & 1U) != 0; }

	/// @brief Up to @p count raw bytes - fewer once the input runs out.
	[[nodiscard]] std::span<const std::uint8_t>
	take_bytes(std::size_t count) noexcept {
		const std::size_t n = count < bytes_.size() ? count : bytes_.size();
		const auto taken    = bytes_.first(n);
		bytes_              = bytes_.subspan(n);
		return taken;
	}

	/// @brief Everything left, as text.
	[[nodiscard]] std::string_view take_rest_as_text() noexcept {
		const auto rest = take_bytes(bytes_.size());
		return {reinterpret_cast<const char *>(rest.data()), rest.size()};
	}

private:
	std::span<const std::uint8_t> bytes_;
};

/**
 * @brief @c floor(a * b / c) without overflowing, for non-negative operands.
 *
 * The reference models have to compute exactly what the engine is *meant* to
 * compute, including where the engine's own 64-bit arithmetic would wrap - a
 * model that overflowed in the same place would agree with the bug. So the
 * product is formed in 128 bits by hand: neither @c __int128 nor MSVC's
 * @c _udiv128 exists on every toolchain this tree builds with.
 *
 * @pre @p a, @p b >= 0, @p c > 0.
 * @return The quotient, or empty if it does not fit an @c int64_t.
 */
[[nodiscard]] inline std::optional<std::int64_t>
fuzz_mul_div(std::int64_t a, std::int64_t b, std::int64_t c) noexcept {
	const auto ua = static_cast<std::uint64_t>(a);
	const auto ub = static_cast<std::uint64_t>(b);
	const auto uc = static_cast<std::uint64_t>(c);

	// 64 x 64 -> 128 from four 32 x 32 partial products.
	const std::uint64_t a_lo = ua & 0xFFFF'FFFFU;
	const std::uint64_t a_hi = ua >> 32U;
	const std::uint64_t b_lo = ub & 0xFFFF'FFFFU;
	const std::uint64_t b_hi = ub >> 32U;

	const std::uint64_t lo_lo = a_lo * b_lo;
	const std::uint64_t hi_lo = a_hi * b_lo;
	const std::uint64_t lo_hi = a_lo * b_hi;
	const std::uint64_t hi_hi = a_hi * b_hi;

	const std::uint64_t cross =
		(lo_lo >> 32U) + (hi_lo & 0xFFFF'FFFFU) + (lo_hi & 0xFFFF'FFFFU);
	const std::uint64_t high =
		hi_hi + (hi_lo >> 32U) + (lo_hi >> 32U) + (cross >> 32U);
	const std::uint64_t low = (cross << 32U) | (lo_lo & 0xFFFF'FFFFU);

	// 128 / 64 by restoring long division, one bit at a time. Slow, and the
	// models only call it on books of a handful of orders.
	std::uint64_t q_high = 0;
	std::uint64_t q_low  = 0;
	std::uint64_t rem    = 0;
	for (int bit = 127; bit >= 0; --bit) {
		const bool top = (rem >> 63U) != 0;
		const std::uint64_t next =
			bit >= 64 ? (high >> static_cast<unsigned>(bit - 64)) & 1U
					  : (low >> static_cast<unsigned>(bit)) & 1U;
		rem = (rem << 1U) | next;
		if (top || rem >= uc) {
			rem -= uc;
			if (bit >= 64) q_high |= std::uint64_t{1} << static_cast<unsigned>(bit - 64);
			else q_low |= std::uint64_t{1} << static_cast<unsigned>(bit);
		}
	}
	if (q_high != 0 ||
		q_low > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
		return std::nullopt;
	return static_cast<std::int64_t>(q_low);
}
