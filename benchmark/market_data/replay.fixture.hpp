#pragma once

#include "foundation/util/slurp.hpp"
#include "market_data/binance/depth_snapshot.hpp"
#include "market_data/binance/depth_update.hpp"
#include "market_data/binance/parse_depth.hpp"
#include "market_data/binance/parse_scaled.hpp"
#include "market_data/binance/price_level.hpp"
#include "market_data/l2_book.hpp"

#include <fmt/format.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Offline replay input shared by the feed benchmarks: a seed book plus a
// diff-depth feed, materialized once outside the timed region so the benchmark
// measures reconstruction, not network or JSON cost.
//
// It sits at the module root rather than beside one group because two trees
// consume it - market_data/feed/reconstructor.bench.cpp and the cross-module
// app/market_replay.bench.cpp - and it names nothing above market_data: the
// order_book side of the A/B lives in the app benchmark that needs it, so this
// fixture does not point an edge at the trading engine.
//
// Point OB_REPLAY at a JSONL capture of depthUpdate frames (one per line, e.g.
// from ws_capture_tool); otherwise a representative stream is synthesized.
// Point OB_SNAPSHOT at a saved REST depth JSON for the seed book; otherwise a
// SOLUSDT- shaped book is synthesized. OB_PRICE_DECIMALS / OB_QTY_DECIMALS
// override the tick/step precision used to parse both files (default 2,
// matching SOLUSDT).
namespace replay {

using exchange::at_scaled;
using exchange::scaled_price_delta_t;
using exchange::scaled_price_t;
using exchange::scaled_qty_t;
using exchange::side_t;
using exchange::market_data::l2_book;
namespace binance = exchange::market_data::binance;
using exchange::foundation::util::slurp;

/**
 * @brief Report which OB_* input could not be used, then abort.
 *
 * @c slurp returns an empty string for a file that does not exist, so a
 * mistyped path reaches the parser as empty input and fails there rather than
 * at the open. Both arrive here, because the alternative is a process that
 * prints its benchmark header and stops - which reads as a suite with no cases
 * rather than as a bad input.
 */
[[noreturn]] inline void bad_replay_input(const char *var, const char *path,
										  std::string_view why) {
	fmt::print(stderr, "{}=\"{}\": {}\n", var, path, why);
	std::abort();
}

// SOLUSDT-shaped synthetic defaults: mid ~150.00, 0.01 tick, 2 decimals.
// Everything synthesized here is on the *feed's* grid - it is what a venue
// frame would carry - so it is scaled, not ticks.
constexpr int DEFAULT_DECIMAL      = 2;
constexpr scaled_price_t SYNTH_MID = at_scaled(15000); // 150.00 scaled by 10^2
/// One scaled unit of price - one tick of the synthetic 0.01 grid.
constexpr scaled_price_delta_t SYNTH_UNIT = 1 * exchange::units::scaled_price;
constexpr std::size_t SYNTH_DEPTH  = 1000; // levels per side_t in the seed book
constexpr std::size_t SYNTH_EVENTS = 5000; // diff events in the synthetic feed
constexpr std::size_t SYNTH_TOUCH_PER_SIDE =
	12;  // levels touched per side_t per event
constexpr std::size_t SYNTH_WINDOW =
	200; // ticks around top-of-book a diff hits

/**
 * @brief The offline replay input, materialized once outside the timed region.
 */
struct ReplayData {
	binance::depth_snapshot snap;            ///< seed book
	std::vector<binance::depth_update> feed; ///< diff events to replay
	std::size_t levels = 0;                  ///< total touched levels (items)
};

/**
 * @brief Read an integer environment variable, falling back on absence.
 * @param name Environment variable name.
 * @param fallback Value returned when @p name is unset.
 * @return The parsed integer, or @p fallback if the variable is not set.
 */
inline int env_int(const char *name, int fallback) {
	if (const char *raw = std::getenv(name)) return std::atoi(raw);
	return fallback;
}

/**
 * @brief Obtain the seed order book snapshot.
 * @param price_decimals Tick precision used to parse an OB_SNAPSHOT file.
 * @param qty_decimals Step precision used to parse an OB_SNAPSHOT file.
 * @return The snapshot parsed from OB_SNAPSHOT, or a synthesized
 *         SOLUSDT-shaped book when the variable is unset.
 * @note Aborts if an OB_SNAPSHOT file is set but fails to parse.
 */
inline binance::depth_snapshot snapshot(int price_decimals, int qty_decimals) {
	if (const char *path = std::getenv("OB_SNAPSHOT")) {
		const std::string raw = slurp(path);
		if (raw.empty())
			bad_replay_input("OB_SNAPSHOT",
							 path,
							 "no such file, or it is empty");
		auto parsed =
			binance::parse_binance_depth(raw, price_decimals, qty_decimals);
		if (!parsed)
			bad_replay_input("OB_SNAPSHOT",
							 path,
							 "not a Binance REST depth JSON, or the "
							 "OB_*_DECIMALS do not match the symbol");
		return *parsed;
	}
	binance::depth_snapshot s;
	s.bids.reserve(SYNTH_DEPTH);
	s.asks.reserve(SYNTH_DEPTH);
	constexpr scaled_qty_t size = 100 * exchange::units::scaled_size;
	for (std::size_t i = 0; i < SYNTH_DEPTH; ++i) {
		const scaled_price_delta_t tick =
			static_cast<std::int64_t>(i) * exchange::units::scaled_price;
		s.bids.emplace_back(SYNTH_MID - tick, size);
		s.asks.emplace_back(SYNTH_MID + SYNTH_UNIT + tick, size);
	}
	return s;
}

/**
 * @brief Synthesize a representative diff-depth stream from a seed book.
 *
 * Each event re-sizes a small window of near-touch levels, occasionally to 0
 * (a cancel/removal), mirroring how a live @c \@depth feed churns the top of
 * book. Deterministic: a fixed RNG seed keeps the timed region reproducible.
 * @param seed The book the stream perturbs (top of book anchors the window).
 * @return The synthesized diff events.
 */
inline std::vector<binance::depth_update>
synth_updates(const binance::depth_snapshot &seed) {
	const scaled_price_t best_bid =
		seed.bids.empty() ? SYNTH_MID : seed.bids.front().price;
	const scaled_price_t best_ask =
		seed.asks.empty() ? SYNTH_MID + SYNTH_UNIT : seed.asks.front().price;

	// The distributions draw the integer types they always drew - a price's
	// and a quantity's old representations - so the corpus is the same stream
	// it was before the feed's numbers were typed.
	std::mt19937_64 rng(1'234'567);
	std::uniform_int_distribution<std::uint32_t> off(0, SYNTH_WINDOW);
	std::uniform_int_distribution<std::int32_t> qty(0, 200); // 0 ~ removal
	std::uniform_int_distribution<int> drift(-2, 2);
	const auto offset = [&] {
		return std::int64_t{off(rng)} * exchange::units::scaled_price;
	};
	const auto size = [&] {
		return scaled_qty_t{std::int64_t{qty(rng)} *
							exchange::units::scaled_size};
	};

	std::vector<binance::depth_update> updates;
	updates.reserve(SYNTH_EVENTS);
	scaled_price_t bid_ref = best_bid;
	scaled_price_t ask_ref = best_ask;
	// How far each side's resting levels currently reach. The feed quotes
	// relative to bid_ref/ask_ref, but what crosses is where the levels *are*,
	// and the seed laid one down on every tick - so the reference prices alone
	// cannot tell whether the next quote lands on top of the other side.
	scaled_price_t bid_ceiling = best_bid;
	scaled_price_t ask_floor   = best_ask;
	std::uint64_t update_id    = 1;
	for (std::size_t e = 0; e < SYNTH_EVENTS; ++e) {
		binance::depth_update u;
		u.firstUpdateId = update_id;

		scaled_price_t top_bid{};
		scaled_price_t low_ask{};
		bool any_bid = false;
		bool any_ask = false;
		for (std::size_t k = 0; k < SYNTH_TOUCH_PER_SIDE; ++k) {
			const scaled_price_t bid_price = bid_ref - offset();
			const scaled_qty_t bid_qty     = size();
			u.bids.emplace_back(bid_price, bid_qty);
			// A zero is a removal, so it rests nothing and cannot cross.
			if (mp_units::is_gt_zero(bid_qty) &&
				(!any_bid || bid_price > top_bid)) {
				top_bid = bid_price;
				any_bid = true;
			}
			const scaled_price_t ask_price = ask_ref + offset();
			const scaled_qty_t ask_qty     = size();
			u.asks.emplace_back(ask_price, ask_qty);
			if (mp_units::is_gt_zero(ask_qty) &&
				(!any_ask || ask_price < low_ask)) {
				low_ask = ask_price;
				any_ask = true;
			}
		}
		if (any_bid) bid_ceiling = std::max(bid_ceiling, top_bid);
		if (any_ask) ask_floor = std::min(ask_floor, low_ask);

		// trade through what the bid reached. A live venue that quotes a bid at
		// a price where asks are resting also removes those asks - they filled,
		// and the depth diff says so in the same message. Without this the
		// reference price random-walks *up through* the seed's standing asks
		// (they sit on every tick), and by event 22 the corpus is describing a
		// book with bid 15005 over ask 15001. A reconstructor is right to tear
		// its replica down for that (resync_on_cross), which left this
		// benchmark measuring resync-and-buffer instead of the steady-state
		// apply path it is named for.
		if (bid_ceiling >= ask_floor) {
			for (scaled_price_t price = ask_floor; price <= bid_ceiling;
				 price += SYNTH_UNIT)
				u.asks.emplace_back(price, scaled_qty_t::zero());
			ask_floor = bid_ceiling + SYNTH_UNIT;
			ask_ref   = std::max(ask_ref, ask_floor);
		}

		update_id += u.bids.size() + u.asks.size();
		u.finalUpdateId = update_id - 1;
		updates.push_back(std::move(u));

		// Wander the reference prices a little so the touched window moves,
		// keeping them ordered: they are independent walks starting one tick
		// apart, so their difference is itself a walk and would otherwise
		// invert, quoting the two sides' windows the wrong way round.
		bid_ref += std::int64_t{drift(rng)} * exchange::units::scaled_price;
		ask_ref += std::int64_t{drift(rng)} * exchange::units::scaled_price;
		if (ask_ref <= bid_ref) ask_ref = bid_ref + SYNTH_UNIT;
	}
	return updates;
}

/**
 * @brief Obtain the diff-depth feed to replay.
 * @param seed Seed book used when synthesizing (ignored for OB_REPLAY files).
 * @param price_decimals Tick precision used to parse an OB_REPLAY file.
 * @param qty_decimals Step precision used to parse an OB_REPLAY file.
 * @return The events parsed from OB_REPLAY, or a synthesized stream when the
 *         variable is unset.
 * @note Aborts if an OB_REPLAY file is set but fails to parse.
 */
inline std::vector<binance::depth_update>
updates(const binance::depth_snapshot &seed, int price_decimals,
		int qty_decimals) {
	if (const char *path = std::getenv("OB_REPLAY")) {
		const std::string raw = slurp(path);
		if (raw.empty())
			bad_replay_input("OB_REPLAY", path, "no such file, or it is empty");
		auto parsed = binance::parse_binance_depth_updates(raw,
														   price_decimals,
														   qty_decimals);

		if (!parsed)
			bad_replay_input("OB_REPLAY",
							 path,
							 "not a JSONL of depthUpdate frames, or the "
							 "OB_*_DECIMALS do not match the symbol");
		return *parsed;
	}
	return synth_updates(seed);
}

/// @brief Seed a cache-optimised l2_book from a snapshot, level by level - the
///        market_data half of the A/B replay benchmarks.
inline void seed_l2(l2_book &book, const binance::depth_snapshot &snap) {
	for (const auto &[price, qty] : snap.bids)
		book.set_level(side_t::bid, price, qty);
	for (const auto &[price, qty] : snap.asks)
		book.set_level(side_t::ask, price, qty);
}

/// @brief Apply one diff event's absolute levels to an l2_book - the same work
///        binance::apply_depth_update does, spelled out here so the two sides
///        of the A/B run identical code around the book under test.
inline void apply_l2(l2_book &book, const binance::depth_update &update) {
	for (const auto &[price, qty] : update.bids)
		book.set_level(side_t::bid, price, qty);
	for (const auto &[price, qty] : update.asks)
		book.set_level(side_t::ask, price, qty);
}

/**
 * @brief Load the seed book and diff feed and count the feed's total levels.
 * @return A ReplayData with snapshot, feed, and touched-level count populated.
 */
inline ReplayData load() {
	const int pd = env_int("OB_PRICE_DECIMALS", DEFAULT_DECIMAL);
	const int qd = env_int("OB_QTY_DECIMALS", DEFAULT_DECIMAL);
	ReplayData data{snapshot(pd, qd), updates(data.snap, pd, qd)};
	for (const auto &u : data.feed)
		data.levels += u.bids.size() + u.asks.size();
	return data;
}

// --- raw-JSON replay: reconstruct the wire bytes for the parse benchmarks ----
//
// The feed above is pre-parsed structs; to benchmark the *parser* we need the
// original depthUpdate JSON back. Each event is serialized to compact Binance
// wire form into ONE contiguous buffer with a string_view per frame - no
// std::string on what the parser reads. Serializing with the same decimals the
// parser uses is an exact round-trip, so the reparsed book matches the struct
// feed level-for-level.

/// @brief A contiguous buffer of depthUpdate JSON frames plus a view per frame.
struct RawFeed {
	std::vector<char> bytes;              ///< every frame's JSON, back to back
	std::vector<std::string_view> frames; ///< one view per frame, into bytes
};

/// @brief The raw-JSON replay input: seed book, wire frames, level count, and
///        the decimals the frames must be parsed with.
struct ReplayRaw {
	binance::depth_snapshot snap;
	RawFeed feed;
	std::size_t levels = 0;
	int price_decimals = DEFAULT_DECIMAL;
	int qty_decimals   = DEFAULT_DECIMAL;
};

/// @brief Append @p v to @p out as base-10 ASCII digits.
inline void append_uint(std::vector<char> &out, std::uint64_t v) {
	char tmp[20];
	int n = 0;
	if (v == 0) tmp[n++] = '0';
	else
		while (v) {
			tmp[n++] = static_cast<char>('0' + v % 10);
			v /= 10;
		}
	for (int i = n - 1; i >= 0; --i) out.push_back(tmp[i]);
}

/// @brief Append @p scaled as a fixed-point decimal with @p decimals fraction
///        digits - the inverse of parse_scaled, so it re-parses to @p scaled.
inline void append_decimal(std::vector<char> &out, std::int64_t scaled,
						   int decimals) {
	if (scaled < 0) {
		out.push_back('-');
		scaled = -scaled;
	}
	std::int64_t scale = 1;
	for (int i = 0; i < decimals; ++i) scale *= 10;
	append_uint(
		out,
		static_cast<std::uint64_t>(decimals > 0 ? scaled / scale : scaled));
	if (decimals > 0) {
		out.push_back('.');
		std::int64_t frac = scaled % scale;
		char fb[20];
		for (int i = decimals - 1; i >= 0; --i) {
			fb[i] = static_cast<char>('0' + frac % 10);
			frac /= 10;
		}
		out.insert(out.end(), fb, fb + decimals);
	}
}

/// @brief Serialize one depth_update to compact Binance depthUpdate JSON.
inline void serialize_update(std::vector<char> &out,
							 const binance::depth_update &u, int price_decimals,
							 int qty_decimals) {
	const auto raw    = [&](std::string_view s) { out.append_range(s); };
	const auto levels = [&](const std::vector<binance::PriceLevel> &ls) {
		out.push_back('[');
		for (std::size_t i = 0; i < ls.size(); ++i) {
			if (i) out.push_back(',');
			raw(R"([")");
			append_decimal(out,
						   exchange::scaled_of(ls[i].price),
						   price_decimals);
			raw(R"(",")");
			append_decimal(out, exchange::scaled_of(ls[i].qty), qty_decimals);
			raw(R"("])");
		}
		out.push_back(']');
	};
	raw(R"({"E":)");
	append_uint(out, u.eventTime);
	raw(R"(,"U":)");
	append_uint(out, u.firstUpdateId);
	raw(R"(,"u":)");
	append_uint(out, u.finalUpdateId);
	raw(R"(,"b":)");
	levels(u.bids);
	raw(R"(,"a":)");
	levels(u.asks);
	out.push_back('}');
}

/**
 * @brief Load the seed book and the diff feed as raw depthUpdate JSON frames.
 *
 * Reuses the same snapshot/feed sources as load() (synthetic, or OB_* files),
 * then serializes the feed back to wire JSON so the parse benchmarks can drive
 * a real parser. Materialized once, outside the timed region.
 */
inline ReplayRaw load_raw() {
	const int pd = env_int("OB_PRICE_DECIMALS", DEFAULT_DECIMAL);
	const int qd = env_int("OB_QTY_DECIMALS", DEFAULT_DECIMAL);
	ReplayRaw data;
	data.price_decimals = pd;
	data.qty_decimals   = qd;
	data.snap           = snapshot(pd, qd);
	const auto feed     = updates(data.snap, pd, qd);

	// Fill the byte buffer first (recording each frame's span); build the views
	// only once bytes.data() is final, so no view dangles across a
	// reallocation.
	std::vector<std::pair<std::size_t, std::size_t>> spans;
	spans.reserve(feed.size());
	for (const auto &u : feed) {
		const std::size_t off = data.feed.bytes.size();
		serialize_update(data.feed.bytes, u, pd, qd);
		spans.emplace_back(off, data.feed.bytes.size() - off);
		data.levels += u.bids.size() + u.asks.size();
	}
	data.feed.frames.reserve(feed.size());
	for (const auto &[off, len] : spans)
		data.feed.frames.emplace_back(data.feed.bytes.data() + off, len);
	return data;
}
} // namespace replay
