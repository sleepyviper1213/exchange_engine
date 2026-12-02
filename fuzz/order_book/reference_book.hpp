#pragma once
// A second order book, written to be obviously right rather than fast.
//
// engine::order_book is a pool of intrusive nodes, an intrusive tree of levels,
// a flat price map and a flat id index, all kept in step by hand. This is a
// std::map of levels and a vector per level, and finds an order by walking
// every queue. It shares the engine's *vocabulary* - order_state's state
// machine, order_outcome's factories, the record types - and none of its
// structure, so the two agree only if the engine's structure does what the
// header says it does.
//
// Every rule below is taken from order_book.hpp's documentation, not from
// order_book.cpp. Where the two differ the fuzzer reports it, and which one is
// wrong is then a question for a person.

#include "fuzz_support.hpp"

#include "order_book/allocation_policy.hpp"
#include "order_book/queue_position.hpp"
#include "order_book/resting_view.hpp"
#include "order_book/sweep_estimate.hpp"
#include "orders/amendment.hpp"
#include "orders/order.hpp"
#include "orders/order_state.hpp"
#include "orders/outcome.hpp"
#include "orders/trade.hpp"
#include "orders/types.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <vector>

using exchange::at_tick;
using exchange::lots_of;
using exchange::notional_t;
using exchange::opposed;
using exchange::order_id_t;
using exchange::price_t;
using exchange::quantity_t;
using exchange::side_t;
using exchange::ticks_of;
using exchange::trade_id_t;
using exchange::volume_t;
using exchange::engine::allocation_policy;
using exchange::engine::order_outcome;
using exchange::engine::order_state;
using exchange::engine::queue_position;
using exchange::engine::reject_reason;
using exchange::engine::resting_view;
using exchange::engine::sweep_estimate;
using exchange::engine::trade;
using exchange::engine::orders::amendment;
using exchange::engine::orders::order;
using exchange::engine::orders::order_type;
using exchange::engine::orders::time_in_force_instruction;

/// @brief @p lots as a @c volume_t.
[[nodiscard]] inline volume_t reference_volume(std::int64_t lots) noexcept {
	return lots * exchange::units::lot;
}

/// @brief One resting order: who it belongs to and how far through its life.
struct reference_order {
	order_id_t id;
	order_state state;
};

/// @brief One price and its FIFO, oldest first.
struct reference_level {
	price_t price;
	std::vector<reference_order> queue;

	[[nodiscard]] volume_t total() const noexcept {
		volume_t sum{};
		for (const reference_order &o : queue) sum += o.state.remaining();
		return sum;
	}
};

class reference_book {
public:
	explicit reference_book(allocation_policy policy) noexcept
		: policy_(policy) {}

	// --- the mutating calls, one per order_book entry point ---------------

	void place(const order &incoming, std::vector<trade> &trades,
			   std::vector<order_outcome> &outcomes) {
		const bool reported = incoming.id != ANONYMOUS;
		const auto refuse   = [&](reject_reason why) {
            if (reported)
                outcomes.push_back(
                    order_outcome::rejected(incoming.id, why, incoming.qty));
		};

		if (lots_of(incoming.qty) <= 0)
			return refuse(reject_reason::NON_POSITIVE_QUANTITY);
		if (incoming.type == order_type::STOP)
			return refuse(reject_reason::UNSUPPORTED_ORDER_TYPE);
		if (incoming.tif == time_in_force_instruction::ALL_OR_NONE)
			return refuse(reject_reason::UNSUPPORTED_TIME_IN_FORCE);
		if (reported && find(incoming.id))
			return refuse(reject_reason::DUPLICATE_ORDER_ID);
		if (incoming.tif == time_in_force_instruction::FILL_OR_KILL &&
			crossable(incoming.side, incoming.price) < volume_t{incoming.qty})
			return refuse(reject_reason::INSUFFICIENT_LIQUIDITY);

		if (reported)
			outcomes.push_back(order_outcome::accepted(incoming.id, incoming.qty));

		order_state aggressor{incoming.qty};
		cross(incoming, aggressor, trades, outcomes);
		if (lots_of(aggressor.remaining()) > 0)
			rest_remainder(incoming, aggressor, outcomes);
	}

	void cancel(order_id_t id, std::vector<order_outcome> &outcomes) {
		const auto found = find(id);
		if (!found) {
			outcomes.push_back(order_outcome::cancel_rejected(
				id,
				reject_reason::UNKNOWN_ORDER));
			return;
		}
		reference_order withdrawn = take(*found);
		withdrawn.state.cancel();
		outcomes.push_back(order_outcome::cancelled(id, withdrawn.state));
	}

	void modify(const amendment &request, std::vector<trade> &trades,
				std::vector<order_outcome> &outcomes) {
		if (request.id == ANONYMOUS) return;
		if (lots_of(request.quantity) <= 0) {
			outcomes.push_back(order_outcome::modify_rejected(
				request.id,
				reject_reason::NON_POSITIVE_QUANTITY));
			return;
		}
		const auto found = find(request.id);
		if (!found) {
			outcomes.push_back(order_outcome::modify_rejected(
				request.id,
				reject_reason::UNKNOWN_ORDER));
			return;
		}

		reference_level &level = found->level->second;
		reference_order &node  = level.queue[found->index];

		// At or below what has executed: a withdrawal, reported as one.
		if (request.quantity <= node.state.traded()) {
			cancel(request.id, outcomes);
			return;
		}

		if (request.price == level.price) {
			// Up loses priority, down or unchanged keeps it.
			const bool grows = request.quantity > node.state.quantity();
			node.state.modify(request.quantity);
			outcomes.push_back(order_outcome::modified(request.id, node.state));
			if (grows) {
				const reference_order moved = node;
				level.queue.erase(level.queue.begin() +
								  static_cast<std::ptrdiff_t>(found->index));
				level.queue.push_back(moved);
			}
			return;
		}

		// A new price: leave, announce, then cross and rest as a GTC limit.
		const side_t side         = found->side;
		reference_order amended   = take(*found);
		amended.state.modify(request.quantity);
		outcomes.push_back(order_outcome::modified(request.id, amended.state));

		const order repriced{.id        = request.id,
							 .side      = side,
							 .price     = request.price,
							 .qty       = amended.state.quantity(),
							 .timestamp = request.timestamp};
		cross(repriced, amended.state, trades, outcomes);
		if (lots_of(amended.state.remaining()) > 0)
			rest_remainder(repriced, amended.state, outcomes);
	}

	void add(side_t side, price_t price, quantity_t volume) {
		if (lots_of(volume) <= 0) return;
		level_at(side, price).queue.push_back({ANONYMOUS, order_state{volume}});
	}

	/// @brief @c delete_order: drain anonymous depth only, oldest first.
	void reduce(side_t side, price_t price, volume_t volume) {
		auto &levels      = side_of(side);
		const auto level  = levels.find(key(side, price));
		if (level == levels.end()) return;

		auto &queue = level->second.queue;
		for (std::size_t i = 0; i < queue.size() && lots_of(volume) > 0;) {
			if (queue[i].id != ANONYMOUS) {
				++i;
				continue;
			}
			const quantity_t take = static_cast<std::int32_t>(std::min(
										lots_of(volume),
										std::int64_t{lots_of(queue[i].state.remaining())})) *
									exchange::units::lot;
			queue[i].state.apply_fill(take);
			volume -= volume_t{take};
			if (lots_of(queue[i].state.remaining()) == 0)
				queue.erase(queue.begin() + static_cast<std::ptrdiff_t>(i));
			else ++i;
		}
		if (queue.empty()) levels.erase(level);
	}

	void clear() noexcept {
		sides_[0].clear();
		sides_[1].clear();
		last_trade_id_ = 0;
	}

	/// @brief Adopt @p last as the tape position, as restore_trade_id does.
	void restore_trade_id(trade_id_t last) noexcept { last_trade_id_ = last; }

	// --- what the engine is compared on -----------------------------------

	/// @brief Every resting order in for_each_resting's documented order:
	///        bids then asks, best price first, oldest first.
	[[nodiscard]] std::vector<resting_view> resting() const {
		std::vector<resting_view> out;
		for (const side_t side : {side_t::bid, side_t::ask})
			for (const auto &[_, level] : side_of(side))
				for (const reference_order &o : level.queue)
					out.push_back({.id    = o.id,
								   .state = o.state,
								   .price = level.price,
								   .side  = side});
		return out;
	}

	[[nodiscard]] std::optional<price_t> best(side_t side) const {
		const auto &levels = side_of(side);
		if (levels.empty()) return std::nullopt;
		return levels.begin()->second.price;
	}

	[[nodiscard]] volume_t volume_at(price_t price, side_t side) const {
		const auto &levels = side_of(side);
		const auto level   = levels.find(key(side, price));
		return level == levels.end() ? volume_t{} : level->second.total();
	}

	[[nodiscard]] trade_id_t last_trade_id() const noexcept {
		return last_trade_id_;
	}

	[[nodiscard]] bool is_crossed() const {
		const auto bid = best(side_t::bid);
		const auto ask = best(side_t::ask);
		return bid && ask && *bid >= *ask;
	}

	/// @brief Every id resting, so the harness can query each one.
	[[nodiscard]] std::vector<order_id_t> ids() const {
		std::vector<order_id_t> out;
		for (const auto &levels : sides_)
			for (const auto &[_, level] : levels)
				for (const reference_order &o : level.queue)
					if (o.id != ANONYMOUS) out.push_back(o.id);
		return out;
	}

	[[nodiscard]] std::optional<price_t> price_of(order_id_t id) const {
		const auto found = find(id);
		if (!found) return std::nullopt;
		return found->level->second.price;
	}

	[[nodiscard]] std::optional<queue_position>
	position_of(order_id_t id) const {
		const auto found = find(id);
		if (!found) return std::nullopt;
		const reference_level &level = found->level->second;

		volume_t ahead{};
		for (std::size_t i = 0; i < found->index; ++i)
			ahead += level.queue[i].state.remaining();
		const quantity_t mine = level.queue[found->index].state.remaining();
		return queue_position{.price        = level.price,
							  .side         = found->side,
							  .remaining    = mine,
							  .lots_ahead   = ahead,
							  .lots_behind  = level.total() - ahead - volume_t{mine},
							  .orders_ahead = found->index,
							  .policy       = policy_};
	}

	/**
	 * @brief What @p id would receive from @p incoming lots priced through its
	 *        level - the arithmetic order_book::projected_fill documents.
	 * @return The lots, or empty where the exact answer needs more than 64
	 *         bits on the way to it - a case the model reports rather than
	 *         rounds, so the harness can decide what it means.
	 */
	[[nodiscard]] std::optional<quantity_t>
	projected_fill(order_id_t id, volume_t incoming) const {
		const auto found = find(id);
		if (!found || lots_of(incoming) <= 0) return quantity_t{};

		std::int64_t reaching = lots_of(incoming);
		for (const auto &[k, level] : side_of(found->side)) {
			if (k == found->level->first) break;
			reaching -= lots_of(level.total());
			if (reaching <= 0) return quantity_t{};
		}

		const reference_level &level = found->level->second;
		const std::int64_t total     = lots_of(level.total());
		const std::int64_t mine =
			lots_of(level.queue[found->index].state.remaining());
		if (reaching >= total) return mine * exchange::units::lot;

		if (policy_ == allocation_policy::PRICE_TIME) {
			std::int64_t ahead = 0;
			for (std::size_t i = 0; i < found->index; ++i)
				ahead += lots_of(level.queue[i].state.remaining());
			return static_cast<std::int32_t>(
					   std::clamp<std::int64_t>(reaching - ahead, 0, mine)) *
				   exchange::units::lot;
		}

		const auto shares = pro_rata_shares(level, reaching);
		if (!shares) return std::nullopt;
		return static_cast<std::int32_t>((*shares)[found->index]) *
			   exchange::units::lot;
	}

	/// @brief What estimate_sweep documents for taking @p lots out of @p side,
	///        or empty if its notional leaves @c int64_t.
	[[nodiscard]] std::optional<sweep_estimate> estimate(side_t side,
														 volume_t lots) const {
		sweep_estimate out{.side      = side,
						   .requested = lots,
						   .filled    = {},
						   .notional  = {},
						   .touch     = exchange::NO_PRICE,
						   .last      = exchange::NO_PRICE,
						   .levels    = 0};
		const auto &levels = side_of(side);
		if (lots_of(lots) <= 0 || levels.empty()) return out;

		out.touch               = levels.begin()->second.price;
		out.last                = out.touch;
		std::int64_t left       = lots_of(lots);
		std::int64_t filled     = 0;
		std::int64_t notional   = 0;
		for (const auto &[_, level] : levels) {
			if (left <= 0) break;
			const std::int64_t taken = std::min(left, lots_of(level.total()));
			const auto cost = fuzz_mul_div(std::int64_t{ticks_of(level.price)}, taken, 1);
			if (!cost || notional > std::numeric_limits<std::int64_t>::max() - *cost)
				return std::nullopt;
			left -= taken;
			filled += taken;
			notional += *cost;
			out.last = level.price;
			++out.levels;
		}
		out.filled   = reference_volume(filled);
		out.notional = notional * (exchange::units::tick * exchange::units::lot);
		return out;
	}

private:
	static constexpr order_id_t ANONYMOUS = 0;

	using ladder = std::map<std::uint32_t, reference_level>;

	/// @brief Where one identified order rests.
	struct location {
		side_t side;
		ladder::iterator level;
		std::size_t index;
	};

	struct const_location {
		side_t side;
		ladder::const_iterator level;
		std::size_t index;
	};

	/// @brief A ladder key that sorts best-first on both sides, so one map
	///        type serves both and @c begin() is always the touch.
	[[nodiscard]] static std::uint32_t key(side_t side, price_t price) noexcept {
		return side == side_t::bid
				   ? std::numeric_limits<std::uint32_t>::max() - ticks_of(price)
				   : ticks_of(price);
	}

	[[nodiscard]] static bool crosses(side_t side, price_t price,
									  price_t resting) noexcept {
		return side == side_t::bid ? price >= resting : price <= resting;
	}

	[[nodiscard]] ladder &side_of(side_t side) noexcept {
		return sides_[side == side_t::bid ? 0 : 1];
	}
	[[nodiscard]] const ladder &side_of(side_t side) const noexcept {
		return sides_[side == side_t::bid ? 0 : 1];
	}

	reference_level &level_at(side_t side, price_t price) {
		auto [at, _] = side_of(side).try_emplace(key(side, price),
												 reference_level{price, {}});
		return at->second;
	}

	[[nodiscard]] std::optional<location> find(order_id_t id) {
		if (id == ANONYMOUS) return std::nullopt;
		for (const side_t side : {side_t::bid, side_t::ask}) {
			auto &levels = side_of(side);
			for (auto level = levels.begin(); level != levels.end(); ++level)
				for (std::size_t i = 0; i < level->second.queue.size(); ++i)
					if (level->second.queue[i].id == id)
						return location{side, level, i};
		}
		return std::nullopt;
	}

	[[nodiscard]] std::optional<const_location> find(order_id_t id) const {
		if (id == ANONYMOUS) return std::nullopt;
		for (const side_t side : {side_t::bid, side_t::ask}) {
			const auto &levels = side_of(side);
			for (auto level = levels.begin(); level != levels.end(); ++level)
				for (std::size_t i = 0; i < level->second.queue.size(); ++i)
					if (level->second.queue[i].id == id)
						return const_location{side, level, i};
		}
		return std::nullopt;
	}

	/// @brief Unlink the order at @p at, dropping its level if it empties.
	reference_order take(const location &at) {
		auto &queue = at.level->second.queue;
		const reference_order out = queue[at.index];
		queue.erase(queue.begin() + static_cast<std::ptrdiff_t>(at.index));
		if (queue.empty()) side_of(at.side).erase(at.level);
		return out;
	}

	/// @brief Lots a @p side order at @p price could take right now.
	[[nodiscard]] volume_t crossable(side_t side, price_t price) const {
		volume_t available{};
		for (const auto &[_, level] : side_of(opposed(side))) {
			if (!crosses(side, price, level.price)) break;
			available += level.total();
		}
		return available;
	}

	/**
	 * @brief Each order's allocation from a partial sweep of @p arriving lots:
	 *        its floored proportional share, plus one leveling lot apiece down
	 *        the FIFO until the floors' residual is spent.
	 * @return Per-order lots in FIFO order, or empty if a product overflowed
	 *         128-bit-safe division's 64-bit result.
	 */
	[[nodiscard]] static std::optional<std::vector<std::int64_t>>
	pro_rata_shares(const reference_level &level, std::int64_t arriving) {
		const std::int64_t total = lots_of(level.total());
		std::vector<std::int64_t> shares;
		std::int64_t residual = arriving;
		for (const reference_order &o : level.queue) {
			const auto share =
				fuzz_mul_div(arriving, lots_of(o.state.remaining()), total);
			if (!share) return std::nullopt;
			shares.push_back(*share);
			residual -= *share;
		}
		for (std::int64_t &share : shares) {
			if (residual <= 0) break;
			++share;
			--residual;
		}
		return shares;
	}

	trade_id_t print(std::vector<trade> &trades, const order &incoming,
					 order_id_t resting, price_t price, quantity_t volume) {
		const trade_id_t id = ++last_trade_id_;
		trades.push_back(trade{.aggressor      = incoming.id,
							   .resting        = resting,
							   .price          = price,
							   .volume         = volume,
							   .id             = id,
							   .sequence       = 0,
							   .timestamp      = incoming.timestamp,
							   .aggressor_side = incoming.side});
		return id;
	}

	/// @brief One execution of @p lots against @p resting, with its two fills.
	void execute(const order &incoming, order_state &aggressor,
				 reference_order &resting, price_t price, std::int64_t lots,
				 std::vector<trade> &trades,
				 std::vector<order_outcome> &outcomes) {
		const quantity_t traded = static_cast<std::int32_t>(lots) * exchange::units::lot;
		const trade_id_t id = print(trades, incoming, resting.id, price, traded);
		aggressor.apply_fill(traded);
		resting.state.apply_fill(traded);
		if (resting.id != ANONYMOUS)
			outcomes.push_back(order_outcome::fill(resting.id, resting.state, id));
		if (incoming.id != ANONYMOUS)
			outcomes.push_back(order_outcome::fill(incoming.id, aggressor, id));
	}

	void cross(const order &incoming, order_state &aggressor,
			   std::vector<trade> &trades, std::vector<order_outcome> &outcomes) {
		auto &opposite = side_of(opposed(incoming.side));
		while (lots_of(aggressor.remaining()) > 0 && !opposite.empty()) {
			reference_level &level = opposite.begin()->second;
			if (!crosses(incoming.side, incoming.price, level.price)) break;

			const std::int64_t arriving = lots_of(aggressor.remaining());
			if (policy_ == allocation_policy::PRO_RATA &&
				arriving < lots_of(level.total())) {
				// In matching the product is one order's lots squared, which
				// fits; a failure here is the model's own bug.
				const auto shares = pro_rata_shares(level, arriving);
				FUZZ_CHECK(shares.has_value());
				for (std::size_t i = 0; i < level.queue.size(); ++i)
					if ((*shares)[i] > 0)
						execute(incoming, aggressor, level.queue[i], level.price,
								(*shares)[i], trades, outcomes);
				std::erase_if(level.queue, [](const reference_order &o) {
					return lots_of(o.state.remaining()) == 0;
				});
			} else {
				while (lots_of(aggressor.remaining()) > 0 && !level.queue.empty()) {
					reference_order &head = level.queue.front();
					const std::int64_t lots =
						std::min(lots_of(aggressor.remaining()),
								 lots_of(head.state.remaining()));
					execute(incoming, aggressor, head, level.price, lots, trades,
							outcomes);
					if (lots_of(head.state.remaining()) == 0)
						level.queue.erase(level.queue.begin());
				}
			}
			if (level.queue.empty()) opposite.erase(opposite.begin());
		}
	}

	void rest_remainder(const order &incoming, const order_state &aggressor,
						std::vector<order_outcome> &outcomes) {
		if (incoming.tif == time_in_force_instruction::GOOD_TILL_CANCELLED) {
			level_at(incoming.side, incoming.price)
				.queue.push_back({incoming.id, aggressor});
			return;
		}
		if (incoming.id == ANONYMOUS) return;
		order_state dropped = aggressor;
		dropped.cancel();
		outcomes.push_back(order_outcome::cancelled(
			incoming.id,
			dropped,
			reject_reason::TIME_IN_FORCE));
	}

	allocation_policy policy_;
	std::array<ladder, 2> sides_; ///< [0] bids, [1] asks; begin() is the touch
	trade_id_t last_trade_id_ = 0;
};
