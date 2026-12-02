#pragma once

#include <concepts>
#include <limits>
#include <type_traits>
#include <utility>
#include <version>

#ifdef __cpp_lib_saturation_arithmetic
#include <numeric>
#elif defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#endif

namespace exchange::foundation::util {

/// The types C++26 saturating arithmetic accepts: integers other than bool and
/// the character types, where "clamp to the range" has no useful meaning.
template <typename T>
concept saturating_integer =
	std::integral<T> && !std::same_as<std::remove_cv_t<T>, bool> &&
	!std::same_as<std::remove_cv_t<T>, char> &&
	!std::same_as<std::remove_cv_t<T>, wchar_t> &&
	!std::same_as<std::remove_cv_t<T>, char8_t> &&
	!std::same_as<std::remove_cv_t<T>, char16_t> &&
	!std::same_as<std::remove_cv_t<T>, char32_t>;

template <std::integral T>
[[nodiscard]] constexpr T saturating_sub(T x, T y) noexcept {
#ifdef __cpp_lib_saturation_arithmetic
	return std::saturating_sub(x, y);
#else
	if (std::is_constant_evaluated()) {
		if constexpr (std::is_signed_v<T>) {
			using UT    = std::make_unsigned_t<T>;
			UT ux       = static_cast<UT>(x);
			UT uy       = static_cast<UT>(y);
			UT diff     = ux - uy;
			UT sign_bit = UT(1) << (sizeof(T) * 8 - 1);
			if ((ux ^ uy) & (diff ^ ux) & sign_bit) {
				return (ux & sign_bit) ? std::numeric_limits<T>::min()
									   : std::numeric_limits<T>::max();
			}
			return static_cast<T>(diff);
		} else {
			return (x < y) ? 0 : (x - y);
		}
	}
	// 2. Runtime optimized paths using compiler intrinsics
	else if constexpr (std::is_signed_v<T>) {
#if defined(__GNUC__) || defined(__clang__)
		T res;
		if (__builtin_sub_overflow(x, y, &res)) {
			return (x < 0) ? std::numeric_limits<T>::min()
						   : std::numeric_limits<T>::max();
		}
		return res;
#else
		// MSVC Signed Path: Lacking signed overflow intrinsics, use an
		// optimized branchless stream
		using UT    = std::make_unsigned_t<T>;
		UT ux       = static_cast<UT>(x);
		UT uy       = static_cast<UT>(y);
		UT diff     = ux - uy;
		UT sign_bit = UT(1) << (sizeof(T) * 8 - 1);
		UT overflow = (ux ^ uy) & (diff ^ ux) & sign_bit;
		if (overflow) {
			return (ux & sign_bit) ? std::numeric_limits<T>::min()
								   : std::numeric_limits<T>::max();
		}
		return static_cast<T>(diff);
#endif
	} else { // Unsigned runtime execution
#if defined(_MSC_VER) && !defined(__clang__)
		// MSVC Unsigned Intrinsic Implementation
		if constexpr (sizeof(T) == 8) {
			unsigned __int64 result;
			if (_subborrow_u64(0,
							   static_cast<unsigned __int64>(x),
							   static_cast<unsigned __int64>(y),
							   &result)) {
				return 0;
			}
			return static_cast<T>(result);
		} else {
			// Handles 8-bit, 16-bit, and 32-bit types via 32-bit hardware
			// register borrow
			unsigned int result;
			if (_subborrow_u32(0,
							   static_cast<unsigned int>(x),
							   static_cast<unsigned int>(y),
							   &result)) {
				return 0;
			}
			return static_cast<T>(result);
		}
#elif defined(__GNUC__) || defined(__clang__)
		T res;
		if (__builtin_sub_overflow(x, y, &res)) return 0;
		return res;
#else
		return (x < y) ? 0 : (x - y);
#endif
	}
#endif
}

/// @brief @p a + @p b, clamped to the range of @p T.
///
/// Portable arithmetic rather than @c __builtin_add_overflow: MSVC has no such
/// builtin, and this stays usable in constant expressions on every compiler.
///
/// @note Deliberately does not forward to the C++26 library functions even where
///       they exist. libstdc++ 16 spells them @c std::saturating_add and so on,
///       and another library may not, so a forwarding branch is a guess - and one
///       no C++23 build ever compiles. @c saturating_sub predates this and still
///       forwards, which is verified only against libstdc++ 16.
template <saturating_integer T>
[[nodiscard]] constexpr T saturating_add(T a, T b) noexcept {
	if constexpr (std::is_unsigned_v<T>) {
		const T sum = static_cast<T>(a + b);
		return sum < a ? std::numeric_limits<T>::max() : sum;
	} else {
		if (b > 0)
			return a > std::numeric_limits<T>::max() - b
					   ? std::numeric_limits<T>::max()
					   : static_cast<T>(a + b);
		return a < std::numeric_limits<T>::min() - b
				   ? std::numeric_limits<T>::min()
				   : static_cast<T>(a + b);
	}
}

/// @brief @p a * @p b, clamped to the range of @p T.
///
/// Signed products are checked on magnitudes in the unsigned type, which holds
/// @c |min| = max + 1 where @p T cannot; the sign of the true product is
/// negative exactly when the operands' signs differ.
template <saturating_integer T>
[[nodiscard]] constexpr T saturating_mul(T a, T b) noexcept {
	if (a == T{} || b == T{}) return T{};
	if constexpr (std::is_unsigned_v<T>) {
		return a > std::numeric_limits<T>::max() / b
				   ? std::numeric_limits<T>::max()
				   : static_cast<T>(a * b);
	} else {
		using U = std::make_unsigned_t<T>;
		const bool is_negative = (a < T{}) != (b < T{});
		const U ua = a < T{} ? static_cast<U>(U{} - static_cast<U>(a))
							 : static_cast<U>(a);
		const U ub = b < T{} ? static_cast<U>(U{} - static_cast<U>(b))
							 : static_cast<U>(b);
		const U limit = is_negative
							? static_cast<U>(
								  static_cast<U>(std::numeric_limits<T>::max()) +
								  1)
							: static_cast<U>(std::numeric_limits<T>::max());
		if (ua > limit / ub)
			return is_negative ? std::numeric_limits<T>::min()
							   : std::numeric_limits<T>::max();
		const U product = static_cast<U>(ua * ub);
		return is_negative ? static_cast<T>(U{} - product)
						   : static_cast<T>(product);
	}
}

/// @brief @p a / @p b, clamped to the range of @p T. @pre @p b is not 0.
template <saturating_integer T>
[[nodiscard]] constexpr T saturating_div(T a, T b) noexcept {
	// The one quotient out of range: the most negative value over -1.
	if constexpr (std::is_signed_v<T>)
		if (a == std::numeric_limits<T>::min() && b == T{-1})
			return std::numeric_limits<T>::max();
	return static_cast<T>(a / b);
}

/// @brief @p x converted to @p R, clamped to the range of @p R.
template <saturating_integer R, saturating_integer T>
[[nodiscard]] constexpr R saturating_cast(T x) noexcept {
	if (std::cmp_less(x, std::numeric_limits<R>::min()))
		return std::numeric_limits<R>::min();
	if (std::cmp_greater(x, std::numeric_limits<R>::max()))
		return std::numeric_limits<R>::max();
	return static_cast<R>(x);
}

} // namespace exchange::foundation::util
