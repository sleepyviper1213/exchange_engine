#pragma once
#include "foundation/config.hpp"

#include <atomic>

/// @brief Instance-counting element; @c alive is atomic because the producer
/// constructs and the consumer destroys concurrently.
/// @note Copyable as well as movable: @c try_emplace_range copy-constructs from
/// its source range, so a move-only element cannot reach the batch push path.
namespace exchange::foundation::util{
struct counted {
	EXCHANGE_EXPORT static std::atomic<int> alive;
	int value = 0; // NOLINT(misc-non-private-member-variables-in-classes)

	/// Non-explicit, so an array of these can be value-initialised as a
	/// batch buffer; the widening int conversion stays explicit.
	EXCHANGE_EXPORT counted() noexcept;

	EXCHANGE_EXPORT explicit counted(int v) noexcept;

	EXCHANGE_EXPORT counted(const counted &o) noexcept;

	EXCHANGE_EXPORT counted(counted &&o) noexcept;

	counted &operator=(const counted &o) noexcept = default;

	counted &operator=(counted &&o) noexcept = default;

	EXCHANGE_EXPORT ~counted();
};
} // namespace exchange::util
