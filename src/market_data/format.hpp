#pragma once
#include "core/scaled/decimal.hpp"

// fmt formatters for the market_data composite value types.

#include "binance/binance_trade.hpp"
#include "binance/depth_parse_error.hpp"
#include "binance/depth_snapshot.hpp"
#include "binance/depth_update.hpp"
#include "binance/depth_update_meta.hpp"
#include "binance/endpoints.hpp"
#include "binance/price_level.hpp"
#include "book_snapshot.hpp"
#include "depth_event.hpp"
#include "depth_sweep.hpp"
#include "feed.hpp"
#include "l2_book.hpp"
#include "orders/units_format.hpp"
#include "sequencer.hpp"
#include "trade_print.hpp"
#include "venue/format.hpp" // IWYU pragma: export - endpoint formatters

#include <fmt/format.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace exchange::market_data {

/**
 * @brief A book plus the precision needed to print its integers in human units.
 *
 * @c l2_book stores prices and sizes as integers scaled by the symbol's tick
 * and step, and deliberately carries no record of what those decimals were -
 * the book is precision-agnostic, which is what lets it compare and sort
 * exactly. The consequence is that formatting a book on its own can only print
 * raw ticks:
 * @c "@7866 x 54233700000".
 *
 * Callers that do know the symbol's precision (the CLI takes it as an option)
 * wrap the book in this to get @c "@78.66 x 542.33700000" instead. Formatting a
 * @c book_ladder is otherwise identical to formatting the book directly.
 */
struct book_ladder {
	const l2_book *book;        ///< Never null.
	int price_decimals     = 0; ///< Tick precision; 0 prints raw ticks.
	int qty_decimals       = 0; ///< Step precision; 0 prints raw units.
	std::size_t max_levels = 0; ///< Levels per side; 0 prints every one.
};

namespace detail {

/// @brief Render @p value scaled by 10^@p decimals, e.g. (7866, 2) -> "78.66".
///        A non-positive @p decimals writes the integer exactly as stored.
///
/// One line, because this used to be a dozen and they were the wrong dozen.
/// @c core::to_decimal is the tree's scaled-integer renderer - exported,
/// tested, and the only one of the three copies that got the sign handling
/// right: the other two negated a @c std::int64_t to take its magnitude, which
/// is undefined behaviour at @c INT64_MIN, while that one negates through
/// @c std::uint64_t. A malformed frame is exactly how a diagnostic printer
/// reaches such a value, so the copy had the bug on the path that would hit it.
inline std::string scaled_text(std::int64_t value, int decimals) {
	return core::scaled::to_decimal(value, decimals);
}

/// @brief One ladder cell, e.g. @c "@78.66 x 542.33700000".
inline std::string level_text(const l2_book::price_level &level,
							  int price_decimals, int qty_decimals) {
	return fmt::format("@{} x {}",
					   scaled_text(scaled_of(level.price), price_decimals),
					   scaled_text(scaled_of(level.qty), qty_decimals));
}

/// Column width for the bid cell. "@78.66 x 542.33700000" is 21 characters, so
/// 28 keeps an 8-decimal size on a 2-decimal tick aligned without wrapping.
inline constexpr int BID_COLUMN = 28;

/**
 * @brief Write a book as a header line plus a bid | ask ladder, best first.
 *
 * Row count is the deeper side's, so an asymmetric book (the usual case when
 * diffs are replayed without a snapshot seed) still shows every level it holds
 * rather than truncating to the shallower side. @p max_levels of 0 prints all
 * of them; anything else prints that many and states how many were withheld,
 * because a silently truncated book reads as a shallow one.
 */
template <typename Out>
Out write_ladder(Out out, const l2_book &book, int price_decimals,
				 int qty_decimals, std::size_t max_levels) {
	const auto &bids = book.bid_levels();
	const auto &asks = book.ask_levels();
	out              = fmt::format_to(out,
									  "l2_book[bids={} asks={}]",
									  bids.size(),
									  asks.size());

	const std::size_t deepest = std::max(bids.size(), asks.size());
	const std::size_t rows =
		max_levels == 0 ? deepest : std::min(deepest, max_levels);
	for (std::size_t i = 0; i < rows; ++i) {
		const std::string bid =
			i < bids.size() ? level_text(bids[i], price_decimals, qty_decimals)
							: std::string();
		const std::string ask =
			i < asks.size() ? level_text(asks[i], price_decimals, qty_decimals)
							: std::string();
		// The empty-ask row omits the trailing separator space rather than
		// emitting invisible trailing whitespace.
		out = ask.empty()
				  ? fmt::format_to(out, "\n{:>{}} |", bid, BID_COLUMN)
				  : fmt::format_to(out, "\n{:>{}} | {}", bid, BID_COLUMN, ask);
	}
	if (rows < deepest)
		out = fmt::format_to(out,
							 "\n{:>{}} | ... {} deeper level(s) not shown",
							 "",
							 BID_COLUMN,
							 deepest - rows);
	return out;
}

} // namespace detail
} // namespace exchange::market_data

/// @brief An aggregated level as @c "@15000 x 100" (price, absolute size).
template <>
struct fmt::formatter<exchange::market_data::l2_book::price_level>
	: fmt::nested_formatter<std::string_view> {
	auto format(const exchange::market_data::l2_book::price_level &level,
				format_context &ctx) const -> format_context::iterator {
		return write_padded(ctx, [&](auto out) {
			return fmt::format_to(out, "@{} x {}", level.price, level.qty);
		});
	}
};

// No separate formatter for binance::PriceLevel: it is an alias for
// l2_book::price_level, so the specialisation above already covers it.
// Declaring both would be a redefinition of the same specialisation, which is
// how the alias makes "a diff level drops straight into the book" true of the
// printing too.

/**
 * @brief A reconstructed book. @c "{}" prints every level as a bid | ask
 * ladder:
 *
 * @code
 * l2_book[bids=2 asks=1]
 *                 @15000 x 7 | @15001 x 4
 *                 @14999 x 3 |
 * @endcode
 *
 * Printing a book means wanting to see the book, so full depth is the default.
 * Two specs narrow it:
 *
 * - @c "{:s}" - the one-line summary
 *   @c "l2_book[bids=2 asks=1 best @15000 x 7 / @15001 x 4]", which is what a
 * log line wants. Sides with no levels read @c "none".
 * - @c "{:.N}" - the ladder capped at N levels per side, stating how many were
 *   withheld. Worth reaching for: a snapshot seeded at Binance's maximum depth
 * is 5000 levels a side, and printing that unguarded is 5000 lines.
 *
 * Prices and sizes appear as the scaled integers the book stores, because an
 * @c l2_book carries no record of the symbol's precision. Wrap it in a
 * @c book_ladder to print human units.
 */
template <>
struct fmt::formatter<exchange::market_data::l2_book> {
	bool summary           = false;
	std::size_t max_levels = 0;

	constexpr auto parse(format_parse_context &ctx)
		-> format_parse_context::iterator {
		const auto *it        = ctx.begin();
		const auto *const end = ctx.end();
		if (it != end && *it == '.') {
			++it;
			std::size_t levels = 0;
			for (; it != end && *it >= '0' && *it <= '9'; ++it)
				levels = levels * 10 + static_cast<std::size_t>(*it - '0');
			max_levels = levels;
		}
		if (it != end && *it == 's') {
			summary = true;
			++it;
		}
		// Anything left before '}' is not ours; returning here lets fmt raise
		// its own "invalid format specifier" rather than us inventing a
		// message.
		return it;
	}

	auto format(const exchange::market_data::l2_book &book,
				format_context &ctx) const -> format_context::iterator {
		using exchange::side_t;
		if (!summary)
			return exchange::market_data::detail::write_ladder(ctx.out(),
															   book,
															   0,
															   0,
															   max_levels);

		const auto &bids = book.bid_levels();
		const auto &asks = book.ask_levels();
		auto out         = fmt::format_to(ctx.out(),
										  "l2_book[bids={} asks={} best ",
										  bids.size(),
										  asks.size());
		if (bids.empty()) out = fmt::format_to(out, "none");
		else out = fmt::format_to(out, "{}", bids.front());
		out = fmt::format_to(out, " / ");
		if (asks.empty()) out = fmt::format_to(out, "none");
		else out = fmt::format_to(out, "{}", asks.front());
		return fmt::format_to(out, "]");
	}
};

/// @brief A book rendered in human units, e.g. @c "@78.66 x 542.33700000".
///        Same layout as @c "{}" on an @c l2_book; see @c book_ladder for why
///        the precision has to be supplied from outside.
template <>
struct fmt::formatter<exchange::market_data::book_ladder> {
	constexpr auto parse(format_parse_context &ctx)
		-> format_parse_context::iterator {
		return ctx.begin();
	}

	auto format(const exchange::market_data::book_ladder &ladder,
				format_context &ctx) const -> format_context::iterator {
		return exchange::market_data::detail::write_ladder(
			ctx.out(),
			*ladder.book,
			ladder.price_decimals,
			ladder.qty_decimals,
			ladder.max_levels);
	}
};

/// @brief A depth-parse failure as @c "[line L: ][context: ]category" - the
///        same text @c binance::message() returns, which is now defined in
///        terms of this so the two cannot drift.
template <>
struct fmt::formatter<exchange::market_data::binance::depth_parse_error>
	: fmt::nested_formatter<std::string_view> {
	auto format(const exchange::market_data::binance::depth_parse_error &error,
				format_context &ctx) const -> format_context::iterator {
		return write_padded(ctx, [&](auto out) {
			if (error.line) out = fmt::format_to(out, "line {}: ", error.line);
			if (!error.context.empty())
				out = fmt::format_to(out, "{}: ", error.context);
			// error.code goes through its format_as -> category message.
			return fmt::format_to(out, "{}", error.code);
		});
	}
};

/// @brief A trade-parse failure, rendered exactly as its depth counterpart is -
///        @c "[line L: ][context: ]category". One shape for both, because a
///        caller reading a log should not have to know which feed failed to
///        know how to read the line.
template <>
struct fmt::formatter<exchange::market_data::binance::trade_parse_error>
	: fmt::nested_formatter<std::string_view> {
	auto format(const exchange::market_data::binance::trade_parse_error &error,
				format_context &ctx) const -> format_context::iterator {
		return write_padded(ctx, [&](auto out) {
			if (error.line) out = fmt::format_to(out, "line {}: ", error.line);
			if (!error.context.empty())
				out = fmt::format_to(out, "{}: ", error.context);
			// error.code goes through its format_as -> category message.
			return fmt::format_to(out, "{}", error.code);
		});
	}
};

/// @brief A decoded venue print as @c "trade[t=12 p=7866 q=500 maker=buyer]",
///        naming @c t the way Binance's own field letter does.
template <>
struct fmt::formatter<exchange::market_data::binance::trade_message>
	: fmt::nested_formatter<std::string_view> {
	auto format(const exchange::market_data::binance::trade_message &trade,
				format_context &ctx) const -> format_context::iterator {
		return write_padded(ctx, [&](auto out) {
			return fmt::format_to(out,
								  "trade[t={} p={} q={} maker={}]",
								  trade.trade_id,
								  trade.price,
								  trade.qty,
								  trade.buyer_is_maker ? "buyer" : "seller");
		});
	}
};

/// @brief A neutral print as @c "trade_print[id=12 ask 7866 x 500]".
///
/// Prices and sizes come out as the scaled integers they are stored as, for the
/// reason @ref book_ladder exists: a print carries no record of the decimals it
/// was scaled by, and inventing one here would print a different number from
/// the one the code is working with. The aggressor prints as a side rather than
/// as the venue's maker flag - by this point the flag is gone, which is the
/// whole point of normalising it.
template <>
struct fmt::formatter<exchange::market_data::trade_print>
	: fmt::nested_formatter<std::string_view> {
	auto format(const exchange::market_data::trade_print &print,
				format_context &ctx) const -> format_context::iterator {
		return write_padded(ctx, [&](auto out) {
			return fmt::format_to(out,
								  "trade_print[id={} {} {} x {}]",
								  print.id,
								  print.aggressor,
								  print.price,
								  print.qty);
		});
	}
};

// The endpoint formatters live with their types in venue/format.hpp,
// exported above: a formatter belongs to the module that owns the type.

/// @brief A REST snapshot as @c "depth_snapshot[lastUpdateId=1 bids=100
///        asks=100]" - its sequencing id and shape, not its levels.
template <>
struct fmt::formatter<exchange::market_data::binance::depth_snapshot>
	: fmt::nested_formatter<std::string_view> {
	auto format(const exchange::market_data::binance::depth_snapshot &snapshot,
				format_context &ctx) const -> format_context::iterator {
		return write_padded(ctx, [&](auto out) {
			return fmt::format_to(out,
								  "depth_snapshot[lastUpdateId={} bids={} "
								  "asks={}]",
								  snapshot.lastUpdateId,
								  snapshot.bids.size(),
								  snapshot.asks.size());
		});
	}
};

/// @brief A diff event as @c "depthUpdate[U=1 u=5 bids=3 asks=2]", naming the
///        update-id bounds the way Binance's own field letters do - those are
///        what you compare against lastUpdateId to sequence the local book.
template <>
struct fmt::formatter<exchange::market_data::binance::depth_update>
	: fmt::nested_formatter<std::string_view> {
	auto format(const exchange::market_data::binance::depth_update &update,
				format_context &ctx) const -> format_context::iterator {
		return write_padded(ctx, [&](auto out) {
			return fmt::format_to(out,
								  "depthUpdate[U={} u={} bids={} asks={}]",
								  update.firstUpdateId,
								  update.finalUpdateId,
								  update.bids.size(),
								  update.asks.size());
		});
	}
};

/// @brief The bookkeeping half of a diff event, as @c "depthUpdate[U=1 u=5]".
template <>
struct fmt::formatter<exchange::market_data::binance::depth_update_meta>
	: fmt::nested_formatter<std::string_view> {
	auto format(const exchange::market_data::binance::depth_update_meta &meta,
				format_context &ctx) const -> format_context::iterator {
		return write_padded(ctx, [&](auto out) {
			return fmt::format_to(out,
								  "depthUpdate[U={} u={}]",
								  meta.firstUpdateId,
								  meta.finalUpdateId);
		});
	}
};

/// @brief A sequence span as @c "1..5", or just @c "5" when it covers a single
///        number - the range notation reads the same for every venue, which is
///        the point of normalising away @c U / @c u.
template <typename T>
struct fmt::formatter<exchange::foundation::util::inclusive_range<T>>
	: fmt::nested_formatter<std::string_view> {
	auto format(const exchange::foundation::util::inclusive_range<T> &sequence,
				format_context &ctx) const -> format_context::iterator {
		return write_padded(ctx, [&](auto out) {
			if (sequence.is_identity())
				return fmt::format_to(out, "{}", sequence.first());
			return fmt::format_to(out,
								  "{}..{}",
								  sequence.first(),
								  sequence.last());
		});
	}
};

/// @brief A normalised diff as @c "depth_event[1..5 bids=3 asks=2]".
template <>
struct fmt::formatter<exchange::market_data::depth_event>
	: fmt::nested_formatter<std::string_view> {
	auto format(const exchange::market_data::depth_event &event,
				format_context &ctx) const -> format_context::iterator {
		return write_padded(ctx, [&](auto out) {
			return fmt::format_to(out,
								  "depth_event[{} bids={} asks={}]",
								  event.sequence,
								  event.bids.size(),
								  event.asks.size());
		});
	}
};

/// @brief A normalised snapshot as @c "book_snapshot[seq=42 bids=100
///        asks=100]" - the sequence it seeds from and its shape.
template <>
struct fmt::formatter<exchange::market_data::book_snapshot>
	: fmt::nested_formatter<std::string_view> {
	auto format(const exchange::market_data::book_snapshot &snapshot,
				format_context &ctx) const -> format_context::iterator {
		return write_padded(ctx, [&](auto out) {
			return fmt::format_to(out,
								  "book_snapshot[seq={} bids={} asks={}]",
								  snapshot.sequence,
								  snapshot.bids.size(),
								  snapshot.asks.size());
		});
	}
};

/**
 * @brief Why a feed stopped, as @c "malformed frame (line 12: invalid JSON)",
 *        or just @c "end of feed" when there is nothing to add.
 *
 * The position is printed as @c "line N" because every feed that has a position
 * at all is currently line-oriented, and "line 12" is what an operator needs to
 * open the capture at. A feed positioned some other way should carry its own
 * word here rather than let this one lie.
 */
template <>
struct fmt::formatter<exchange::market_data::feed_status>
	: fmt::nested_formatter<std::string_view> {
	auto format(const exchange::market_data::feed_status &status,
				format_context &ctx) const -> format_context::iterator {
		return write_padded(ctx, [&](auto out) {
			// status.reason goes through its format_as -> the category phrase.
			out = fmt::format_to(out, "{}", status.reason);
			if (status.position == 0 && status.detail.empty()) return out;
			out = fmt::format_to(out, " (");
			if (status.position != 0)
				out = fmt::format_to(out,
									 "line {}{}",
									 status.position,
									 status.detail.empty() ? "" : ": ");
			if (!status.detail.empty())
				out = fmt::format_to(out, "{}", status.detail);
			return fmt::format_to(out, ")");
		});
	}
};

/// @brief A completed drive as @c "feed[events=2984 snapshots=1 stopped: end of
///        feed]" - what was replayed, and whether it finished or broke.
template <>
struct fmt::formatter<exchange::market_data::feed_run>
	: fmt::nested_formatter<std::string_view> {
	auto format(const exchange::market_data::feed_run &run,
				format_context &ctx) const -> format_context::iterator {
		return write_padded(ctx, [&](auto out) {
			return fmt::format_to(out,
								  "feed[events={} snapshots={} stopped: {}]",
								  run.events,
								  run.snapshots,
								  run.stop);
		});
	}
};

/// @brief Feed health as @c "seq[applied=5 discarded=1 buffered=2 overlapped=0
///        gaps=1]" - one log line that says whether the replica can be trusted.
template <>
struct fmt::formatter<exchange::market_data::sequencer_stats>
	: fmt::nested_formatter<std::string_view> {
	auto format(const exchange::market_data::sequencer_stats &stats,
				format_context &ctx) const -> format_context::iterator {
		return write_padded(ctx, [&](auto out) {
			return fmt::format_to(out,
								  "seq[applied={} discarded={} buffered={} "
								  "overlapped={} gaps={}]",
								  stats.applied,
								  stats.discarded,
								  stats.buffered,
								  stats.overlapped,
								  stats.gaps);
		});
	}
};

/**
 * @brief A depth sweep as
 *        @c "sweep[ask 500/500 lots, 3 levels, @15000 -> @15004, impact 4]",
 *        or @c "sweep[ask 320/500 lots INCOMPLETE, ...]" when the published
 *        depth could not cover the size.
 *
 * The requested size prints beside the filled one even when they agree, because
 * the interesting reading of this record is usually the ratio and a line that
 * shows only what filled cannot be compared against the line before it.
 * @see depth_sweep on why there is no average price here to print.
 */
template <>
struct fmt::formatter<exchange::market_data::depth_sweep>
	: fmt::nested_formatter<std::string_view> {
	auto format(const exchange::market_data::depth_sweep &sweep,
				format_context &ctx) const -> format_context::iterator {
		return write_padded(ctx, [&](auto out) {
			out = fmt::format_to(out,
								 "sweep[{} {}/{}",
								 sweep.side,
								 sweep.filled,
								 sweep.requested);
			if (!sweep.is_complete()) out = fmt::format_to(out, " INCOMPLETE");
			if (!sweep.has_liquidity())
				return fmt::format_to(out, ", no depth]");
			return fmt::format_to(out,
								  ", {} levels, @{} -> @{}, impact {}]",
								  sweep.levels,
								  sweep.touch,
								  sweep.last,
								  sweep.impact());
		});
	}
};
