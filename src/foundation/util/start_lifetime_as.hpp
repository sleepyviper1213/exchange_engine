#pragma once

#include <type_traits>

#ifdef __cpp_lib_start_lifetime_as
#include <memory>
#else
#include <cstddef>
#include <cstring>
#include <new>
#endif

namespace exchange::foundation::util {
#ifdef __cpp_lib_start_lifetime_as
using std::start_lifetime_as;
using std::start_lifetime_as_array;
#else
// std::is_implicit_lifetime arrives with GCC 16 and libc++ 20; before that,
// scalars, arrays, aggregates and classes with a trivial destructor and a
// trivial eligible constructor are approximated from what is available.
template <class T>
inline constexpr bool is_implicit_lifetime_v =
#ifdef __cpp_lib_is_implicit_lifetime
	std::is_implicit_lifetime_v<T>;
#else
	std::is_scalar_v<T> || std::is_array_v<T> || std::is_aggregate_v<T> ||
	(std::is_trivially_destructible_v<T> &&
	 (std::is_trivially_default_constructible_v<T> ||
	  std::is_trivially_copy_constructible_v<T> ||
	  std::is_trivially_move_constructible_v<T>));
#endif

// Source - https://stackoverflow.com/a/76794371
// Posted by Jan Schultke, modified by community. See post 'Timeline' for change
// history Retrieved 2026-08-19, License - CC BY-SA 4.0
template <class T>
	requires (std::is_trivially_copyable_v<T> && is_implicit_lifetime_v<T>)
[[nodiscard]] T *start_lifetime_as(void *p) noexcept {
	return std::launder(static_cast<T *>(std::memmove(p, p, sizeof(T))));
}

// Posted by user17732522, modified by community. See post 'Timeline' for change
// history Retrieved 2026-07-07, License - CC BY-SA 4.0
template <class T>
	requires (std::is_trivially_copyable_v<T>)
[[nodiscard]]
T *start_lifetime_as_array(void *p, std::size_t n) noexcept {
	if (n == 0) return static_cast<T *>(p);

	return std::launder(static_cast<T *>(std::memmove(p, p, sizeof(T) * n)));
}
#endif
} // namespace exchange::foundation::util
