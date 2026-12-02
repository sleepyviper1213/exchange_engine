#include "symbol_replay.hpp"

#include "foundation/util/slurp.hpp"
#include "market_data/binance/normalise.hpp"
#include "market_data/binance/parse_depth.hpp"
#include "orders/types.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <variant>

namespace exchange::viewer {
namespace {

namespace md      = exchange::market_data;
namespace binance = md::binance;

} // namespace

symbol_replay::symbol_replay(std::string name, std::string jsonl,
							 md::book_snapshot seed, int price_decimals,
							 int qty_decimals)
	: name_(std::move(name)),
	  jsonl_(std::move(jsonl)),
	  seed_(std::move(seed)),
	  price_decimals_(price_decimals),
	  qty_decimals_(qty_decimals),
	  total_lines_(
		  static_cast<std::uint64_t>(std::ranges::count(jsonl_, '\n')) + 1) {
	restart();
}

void symbol_replay::restart() {
	feed_.reset();
	pending_.reset();
	replica_.emplace();
	feed_.emplace(seed_, jsonl_, price_decimals_, qty_decimals_);
	last_event_ns_ = 0;
	open_sum_      = 0;
	last_sum_      = 0;
	trend_         = 0;
	samples_.clear();
	candles_.clear();
}

double symbol_replay::progress() const noexcept {
	if (total_lines_ == 0) return 0.0;
	return std::min(1.0,
					static_cast<double>(feed_->line()) /
						static_cast<double>(total_lines_));
}

std::optional<double> symbol_replay::change_percent() const noexcept {
	if (open_sum_ == 0) return std::nullopt;
	return static_cast<double>(last_sum_ - open_sum_) /
		   static_cast<double>(open_sum_) * 100.0;
}

bool symbol_replay::pull() {
	for (;;) {
		md::feed_pull pulled = feed_->next();
		if (pulled) {
			pending_ = std::move(*pulled);
			return true;
		}
		// Resumable by contract: the skipped frame is a gap, and the sequencer
		// is the one that reports it.
		if (pulled.error().reason == md::feed_stop::malformed) continue;
		return false;
	}
}

std::optional<std::int64_t> symbol_replay::next_time() {
	for (;;) {
		if (!pending_ && !pull()) return std::nullopt;
		if (const auto *event = std::get_if<md::depth_event>(&*pending_))
			return event->event_time.count();
		apply_pending();
	}
}

void symbol_replay::apply_pending() {
	if (!pending_) return;
	md::feed_message message = std::move(*pending_);
	pending_.reset();
	if (auto *event = std::get_if<md::depth_event>(&message)) {
		last_event_ns_ = event->event_time.count();
		(void)replica_->on_event(std::move(*event));
	} else {
		(void)replica_->on_snapshot(std::get<md::book_snapshot>(message));
	}
	note_mid();
}

void symbol_replay::note_mid() {
	const auto bid = replica_->book().best_bid();
	const auto ask = replica_->book().best_ask();
	if (!bid || !ask) return;

	const std::int64_t sum = scaled_of(*bid) + scaled_of(*ask);
	if (sum == last_sum_) return;
	if (open_sum_ == 0) open_sum_ = sum;
	trend_    = sum > last_sum_ ? 1 : -1;
	last_sum_ = sum;

	// The seed snapshot lands before any event and has no time of its own.
	if (last_event_ns_ == 0) return;

	const double mid = static_cast<double>(sum) / 2.0 /
					   std::pow(10.0, static_cast<double>(price_decimals_));
	samples_.push_back({last_event_ns_, mid});
	if (samples_.size() > SAMPLE_LIMIT)
		samples_.erase(samples_.begin(),
					   samples_.begin() + static_cast<std::ptrdiff_t>(
											  samples_.size() - SAMPLE_LIMIT));
	fold(last_event_ns_, mid);
}

void symbol_replay::fold(std::int64_t at_ns, double mid) {
	const std::int64_t bucket = at_ns - at_ns % frame_ns_;
	if (candles_.empty() || candles_.back().bucket_ns != bucket) {
		candles_.push_back({.bucket_ns = bucket,
							.open      = mid,
							.high      = mid,
							.low       = mid,
							.close     = mid});
		if (candles_.size() > CANDLE_LIMIT) candles_.erase(candles_.begin());
		return;
	}
	candle &c = candles_.back();
	c.high    = std::max(c.high, mid);
	c.low     = std::min(c.low, mid);
	c.close   = mid;
}

void symbol_replay::set_timeframe(std::int64_t bucket_ns) {
	frame_ns_ = std::max<std::int64_t>(bucket_ns, 1);
	candles_.clear();
	for (const sample &s : samples_) fold(s.at_ns, s.mid);
}

void symbol_replay::advance_to(std::int64_t clock_ns) {
	for (std::uint64_t n = 0; n < MAX_BATCH; ++n) {
		const auto at = next_time();
		if (!at || *at > clock_ns) return;
		apply_pending();
	}
}

bool symbol_replay::step() {
	if (!next_time()) return false;
	apply_pending();
	return true;
}

std::expected<std::unique_ptr<symbol_replay>, std::string>
open_symbol(std::string name, const std::filesystem::path &capture,
			const std::filesystem::path &snapshot, int price_decimals,
			int qty_decimals) {
	std::string jsonl = foundation::util::slurp(capture);
	if (jsonl.empty())
		return std::unexpected("cannot read the capture (missing or empty)");

	const std::string json = foundation::util::slurp(snapshot);
	auto parsed =
		binance::parse_binance_depth(json, price_decimals, qty_decimals);
	if (!parsed)
		return std::unexpected("the snapshot is not a REST depth payload "
							   "(lastUpdateId with bids and asks)");

	return std::make_unique<symbol_replay>(
		std::move(name),
		std::move(jsonl),
		binance::normalise(std::move(*parsed)),
		price_decimals,
		qty_decimals);
}

} // namespace exchange::viewer
