#pragma once

#include "market_data/binance/depth_feed.hpp"
#include "market_data/feed.hpp"
#include "market_data/reconstructor.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace exchange::viewer {

/// @brief One bar of the mid price; see @c symbol_replay for what that means.
struct candle {
	std::int64_t bucket_ns = 0; ///< Start of the bucket, venue event time.
	double open  = 0.0;
	double high  = 0.0;
	double low   = 0.0;
	double close = 0.0;
};

/**
 * @brief One symbol's capture, replayed through its own reconstructor.
 *
 * Holds no Qt: the viewer's session owns many of these and drives them from one
 * clock, so the watchlist rows and the ladder all describe the same instant.
 * Each symbol keeps its own sequencer, which is the point - a gap in one
 * capture is that symbol's gap, not the session's.
 *
 * Non-movable because the feed holds a view into @c jsonl_; the factory hands
 * out a @c unique_ptr so the address is fixed before the feed is built.
 *
 * @par Candles
 * Built from the book's mid, because a depth capture carries no trades: a bar
 * is the range the mid travelled, not a traded price range. Every mid change is
 * kept as a sample so a timeframe switch refolds the history instead of
 * rewinding the replay; the sample list is capped, so a very long capture only
 * refolds its recent past.
 *
 * @note "Change" is measured from the first two-sided mid the replay produced,
 *       not from a trading-day open. A capture does not know where the venue's
 *       day began, and a number labelled daily that is not would be worse than
 *       none.
 */
class symbol_replay {
public:
	symbol_replay(std::string name, std::string jsonl,
				  market_data::book_snapshot seed, int price_decimals,
				  int qty_decimals);

	symbol_replay(const symbol_replay &)            = delete;
	symbol_replay &operator=(const symbol_replay &) = delete;
	symbol_replay(symbol_replay &&)                 = delete;
	symbol_replay &operator=(symbol_replay &&)      = delete;
	~symbol_replay()                                = default;

	void restart();

	/// The event time of the next depth event, applying any snapshot ahead of
	/// it; empty once the capture is exhausted.
	[[nodiscard]] std::optional<std::int64_t> next_time();

	/// Apply every event stamped at or before @p clock_ns, bounded per call.
	void advance_to(std::int64_t clock_ns);

	/// Apply exactly one event. False at the end of the capture.
	bool step();

	[[nodiscard]] const std::string &name() const noexcept { return name_; }
	[[nodiscard]] int price_decimals() const noexcept {
		return price_decimals_;
	}
	[[nodiscard]] int qty_decimals() const noexcept { return qty_decimals_; }
	[[nodiscard]] const market_data::l2_book &book() const noexcept {
		return replica_->book();
	}
	[[nodiscard]] const market_data::depth_reconstructor &
	reconstructor() const noexcept {
		return *replica_;
	}
	[[nodiscard]] bool is_live() const noexcept { return replica_->is_alive(); }
	[[nodiscard]] std::int64_t last_event_ns() const noexcept {
		return last_event_ns_;
	}
	[[nodiscard]] std::uint64_t malformed() const noexcept {
		return feed_->malformed();
	}
	[[nodiscard]] double progress() const noexcept;

	/// +1 or -1 for the direction of the last mid change; 0 before any.
	[[nodiscard]] int trend() const noexcept { return trend_; }
	[[nodiscard]] std::optional<double> change_percent() const noexcept;

	/// Bucket width for candles; refolds the retained samples.
	void set_timeframe(std::int64_t bucket_ns);
	[[nodiscard]] const std::vector<candle> &candles() const noexcept {
		return candles_;
	}

private:
	[[nodiscard]] bool pull();
	void apply_pending();
	void note_mid();
	void fold(std::int64_t at_ns, double mid);

	struct sample {
		std::int64_t at_ns;
		double mid;
	};

	static constexpr std::size_t SAMPLE_LIMIT   = 200000;
	static constexpr std::size_t CANDLE_LIMIT   = 500;
	static constexpr std::uint64_t MAX_BATCH    = 20000;
	static constexpr std::int64_t DEFAULT_FRAME = 5'000'000'000;

	std::string name_;
	std::string jsonl_;
	market_data::book_snapshot seed_;
	int price_decimals_;
	int qty_decimals_;
	std::uint64_t total_lines_;

	std::optional<market_data::binance::jsonl_depth_feed> feed_;
	std::optional<market_data::depth_reconstructor> replica_;
	std::optional<market_data::feed_message> pending_;

	std::int64_t last_event_ns_ = 0;
	std::int64_t open_sum_      = 0;
	std::int64_t last_sum_      = 0;
	int trend_                  = 0;
	std::int64_t frame_ns_      = DEFAULT_FRAME;
	std::vector<sample> samples_;
	std::vector<candle> candles_;
};

/// Read both files and build the replay; the string says what was wrong.
[[nodiscard]] std::expected<std::unique_ptr<symbol_replay>, std::string>
open_symbol(std::string name, const std::filesystem::path &capture,
			const std::filesystem::path &snapshot, int price_decimals,
			int qty_decimals);

} // namespace exchange::viewer
