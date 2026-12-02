// parse_fixed_point against the obvious scalar parser it is an optimisation of.
//
// The production parser folds digits eight and sixteen at a time - SWAR on a
// 64-bit word, then SSE4.1 where the build has it - and finishes with a scalar
// tail. Every one of those paths has its own idea of where a digit run ends and
// when the accumulator overflows, and they have to agree with each other and
// with the grammar to the last byte. The reference below has exactly one path,
// one digit at a time, and is short enough to be checked by reading it.
//
// Input: one byte choosing the scale, one choosing where the text sits in its
// buffer, the rest is the text. The offset is there because the wide loads are
// unaligned loads, and an exact-size heap buffer is what lets AddressSanitizer
// see one that reads a byte past the field.

#include "fuzz_support.hpp"

#include "core/scaled/fixed_point.hpp"
#include "core/scaled/parse_error.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <limits>
#include <string_view>
#include <vector>

using exchange::core::scaled::parse_error;
using exchange::core::scaled::parse_fixed_point;

namespace {

/// @brief @c value*10 + @p digit, or false if that leaves @c int64_t.
[[nodiscard]] bool reference_push(std::int64_t &value, int digit) noexcept {
	constexpr std::int64_t MAX = std::numeric_limits<std::int64_t>::max();
	if (value > (MAX - digit) / 10) return false;
	value = (value * 10) + digit;
	return true;
}

[[nodiscard]] bool is_reference_digit(char c) noexcept {
	return c >= '0' && c <= '9';
}

/**
 * @brief The grammar, one byte at a time.
 *
 * <code>[+-] digit* [. digit*]</code>, at least one digit somewhere, at most
 * @p scale fractional digits folded and the rest validated and dropped, a short
 * fraction zero-padded. Errors are reported in the order the text reaches them,
 * which is the order a single left-to-right scan meets them - so an overflow
 * in the integer part wins over a stray byte after it.
 */
[[nodiscard]] std::expected<std::int64_t, parse_error>
reference_parse(std::string_view text, int scale) {
	if (scale < 0) return std::unexpected(parse_error::negative_scale);
	if (text.empty()) return std::unexpected(parse_error::empty);

	std::size_t at = 0;
	bool negative  = false;
	if (text[0] == '+' || text[0] == '-') {
		negative = text[0] == '-';
		++at;
	}

	std::int64_t value = 0;
	bool any_digit     = false;
	for (; at < text.size() && is_reference_digit(text[at]); ++at) {
		if (!reference_push(value, text[at] - '0'))
			return std::unexpected(parse_error::overflow);
		any_digit = true;
	}

	int folded = 0;
	if (at < text.size() && text[at] == '.') {
		++at;
		for (; at < text.size() && is_reference_digit(text[at]); ++at) {
			any_digit = true;
			if (folded == scale) continue; // surplus precision: validate, drop
			if (!reference_push(value, text[at] - '0'))
				return std::unexpected(parse_error::overflow);
			++folded;
		}
	}

	if (at != text.size()) return std::unexpected(parse_error::invalid_char);
	if (!any_digit) return std::unexpected(parse_error::no_digits);

	for (; folded < scale; ++folded)
		if (!reference_push(value, 0))
			return std::unexpected(parse_error::overflow);
	return negative ? -value : value;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data,
									  std::size_t size) {
	fuzz_input input(data, size);
	// -2 .. 21: both refusals of a negative scale, every scale a venue uses,
	// and enough past 18 that zero-padding alone overflows.
	const int scale            = input.take_in<int>(-2, 21);
	const std::size_t offset   = input.take_in<std::size_t>(0, 15);
	const std::string_view raw = input.take_rest_as_text();

	std::vector<char> buffer(offset + raw.size());
	if (!raw.empty()) std::memcpy(buffer.data() + offset, raw.data(), raw.size());
	const std::string_view text{buffer.data() + offset, raw.size()};

	const auto actual   = parse_fixed_point(text, scale);
	const auto expected = reference_parse(text, scale);

	FUZZ_CHECK_MSG(actual.has_value() == expected.has_value(),
				   "\"{}\" at scale {}: parser says {}, reference says {}",
				   text,
				   scale,
				   actual ? fmt::format("{}", *actual)
						  : fmt::to_string(actual.error()),
				   expected ? fmt::format("{}", *expected)
							: fmt::to_string(expected.error()));
	if (actual)
		FUZZ_CHECK_MSG(*actual == *expected,
					   "\"{}\" at scale {}: parser {} != reference {}",
					   text,
					   scale,
					   *actual,
					   *expected);
	else
		FUZZ_CHECK_MSG(actual.error() == expected.error(),
					   "\"{}\" at scale {}: parser fails with '{}', reference "
					   "with '{}'",
					   text,
					   scale,
					   actual.error(),
					   expected.error());
	return 0;
}
