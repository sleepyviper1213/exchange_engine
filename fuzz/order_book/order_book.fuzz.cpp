// engine::order_book against reference_book, one operation at a time.
//
// The engine is a pool of intrusive nodes, a tree of levels and two hash
// indexes kept in step by hand; reference_book is a std::map and a vector per
// level. They share a vocabulary and no structure, so they agree only if the
// engine's structure does what order_book.hpp says. The input is read as a
// program - a policy, then operations - run on both, and after every operation
// the trades, the outcomes and everything observable about the resting book
// must be identical. The tape and the outcome stream are compared exactly, in
// order, because both are part of the contract.
//
// Prices, ids and sizes are drawn from tiny ranges on purpose: twelve prices
// and twenty-four ids make crossings, duplicate ids, unknown ids, FOK shortfalls
// and pro-rata remainders the common case instead of a lucky one. Zero and
// negative sizes are in range so every NON_POSITIVE_QUANTITY path is reachable.
//
// Not generated: MARKET orders, which order_book.hpp does not document and the
// reference therefore does not model, and anything that would fill the pool -
// BOOK_AT_CAPACITY is an allocation policy, not matching behaviour, and the
// operation count is capped well under the capacity so it cannot arise.
//
// After the program, every resting order is fed to a fresh engine book through
// restore_order, and that book is held to the same comparison: the snapshot
// path has to rebuild exactly what the matching path built.

#include "fuzz_support.hpp"

#include "reference_book.hpp"

#include "order_book/order_book.hpp"
#include "orders/format.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

using exchange::engine::order_book;

namespace {

constexpr std::size_t BOOK_FUZZ_CAPACITY   = 4096;
constexpr std::size_t BOOK_FUZZ_MAX_OPS    = 256;
constexpr std::uint8_t BOOK_FUZZ_PRICES    = 12;
constexpr std::uint8_t BOOK_FUZZ_IDS      = 24;

constexpr std::array<std::int64_t, 3> BOOK_FUZZ_SIZES{1, 7, 60};

[[nodiscard]] price_t book_fuzz_price(fuzz_input &input) {
	return at_tick(1U + input.take_in<std::uint8_t>(0, BOOK_FUZZ_PRICES - 1));
}

[[nodiscard]] std::int32_t book_fuzz_lots(fuzz_input &input) {
	return input.take_in<std::int8_t>(-1, 12);
}

[[nodiscard]] quantity_t book_fuzz_quantity(fuzz_input &input) {
	return book_fuzz_lots(input) * exchange::units::lot;
}

[[nodiscard]] order_id_t book_fuzz_id(fuzz_input &input) {
	return input.take_in<std::uint8_t>(0, BOOK_FUZZ_IDS);
}

[[nodiscard]] side_t book_fuzz_side(fuzz_input &input) {
	return static_cast<side_t>(input.take_bool());
}

[[nodiscard]] order book_fuzz_order(fuzz_input &input, std::uint64_t stamp) {
	const std::uint8_t kind = input.take<std::uint8_t>() % 16U;
	const std::uint8_t how  = input.take<std::uint8_t>() % 16U;
	const order_id_t id     = book_fuzz_id(input);
	const side_t side       = book_fuzz_side(input);
	const price_t price     = book_fuzz_price(input);
	const quantity_t qty    = book_fuzz_quantity(input);

	time_in_force_instruction tif = time_in_force_instruction::GOOD_TILL_CANCELLED;
	if (how == 0) tif = time_in_force_instruction::ALL_OR_NONE;
	else if (how <= 3) tif = time_in_force_instruction::FILL_OR_KILL;
	else if (how <= 6) tif = time_in_force_instruction::IMMEDIATE_OR_CANCEL;

	return order{.id        = id,
				 .side      = side,
				 .type      = kind == 0 ? order_type::STOP : order_type::LIMIT,
				 .tif       = tif,
				 .price     = price,
				 .qty       = qty,
				 .timestamp = stamp};
}

template <typename T>
void book_fuzz_same(const std::vector<T> &engine, const std::vector<T> &reference,
					std::string_view what, std::size_t step) {
	FUZZ_CHECK_MSG(engine.size() == reference.size(),
				   "step {}: {} count: engine {}, reference {}",
				   step,
				   what,
				   engine.size(),
				   reference.size());
	for (std::size_t i = 0; i < engine.size(); ++i)
		FUZZ_CHECK_MSG(engine[i] == reference[i],
					   "step {}: {} #{}: engine {}, reference {}",
					   step,
					   what,
					   i,
					   engine[i],
					   reference[i]);
}

[[nodiscard]] std::vector<resting_view> book_fuzz_resting(const order_book &book) {
	std::vector<resting_view> out;
	book.for_each_resting([&](const resting_view &view) { out.push_back(view); });
	return out;
}

/// @brief Everything observable about @p book, held to @p reference.
/// @param may_cross True once @c add_order has rested depth without a
///        crossing check, which can legitimately leave bid >= ask; until
///        then a crossed book means matching failed to clear it.
void book_fuzz_compare(const order_book &book, const reference_book &reference,
					   std::size_t step, bool may_cross) {
	const std::vector<resting_view> resting = book_fuzz_resting(book);
	const std::vector<resting_view> expected = reference.resting();
	FUZZ_CHECK_MSG(resting.size() == expected.size(),
				   "step {}: {} orders rest in the engine, {} in the reference",
				   step,
				   resting.size(),
				   expected.size());
	for (std::size_t i = 0; i < resting.size(); ++i)
		FUZZ_CHECK_MSG(resting[i] == expected[i],
					   "step {}: resting order #{} (id {} at tick {}, rem {}) "
					   "differs from the reference (id {} at tick {}, rem {})",
					   step,
					   i,
					   resting[i].id,
					   ticks_of(resting[i].price),
					   lots_of(resting[i].state.remaining()),
					   expected[i].id,
					   ticks_of(expected[i].price),
					   lots_of(expected[i].state.remaining()));

	FUZZ_CHECK_MSG(book.best_bid() == reference.best(side_t::bid),
				   "step {}: best bid differs",
				   step);
	FUZZ_CHECK_MSG(book.best_ask() == reference.best(side_t::ask),
				   "step {}: best ask differs",
				   step);
	FUZZ_CHECK_MSG(may_cross || !reference.is_crossed(),
				   "step {}: the reference is crossed",
				   step);
	FUZZ_CHECK_MSG(book.last_trade_id() == reference.last_trade_id(),
				   "step {}: tape position: engine {}, reference {}",
				   step,
				   book.last_trade_id(),
				   reference.last_trade_id());

	for (std::uint32_t tick = 1; tick <= BOOK_FUZZ_PRICES; ++tick)
		for (const side_t side : {side_t::bid, side_t::ask})
			FUZZ_CHECK_MSG(book.volume_at_price(at_tick(tick), side) ==
							   reference.volume_at(at_tick(tick), side),
						   "step {}: volume at tick {} differs",
						   step,
						   tick);

	for (order_id_t id = 1; id <= order_id_t{BOOK_FUZZ_IDS}; ++id) {
		FUZZ_CHECK_MSG(book.queue_position_of(id) == reference.position_of(id),
					   "step {}: queue position of id {} differs",
					   step,
					   id);
		for (const std::int64_t lots : BOOK_FUZZ_SIZES) {
			const auto projected = reference.projected_fill(id, reference_volume(lots));
			if (!projected) continue;
			FUZZ_CHECK_MSG(book.projected_fill(id, reference_volume(lots)) == *projected,
						   "step {}: projected fill of id {} for {} lots differs",
						   step,
						   id,
						   lots);
		}
	}

	for (const side_t side : {side_t::bid, side_t::ask})
		for (const std::int64_t lots : BOOK_FUZZ_SIZES) {
			const auto estimate = reference.estimate(side, reference_volume(lots));
			if (!estimate) continue;
			const sweep_estimate actual = book.estimate_sweep(side, reference_volume(lots));
			FUZZ_CHECK_MSG(actual.filled == estimate->filled &&
							   actual.notional == estimate->notional &&
							   actual.touch == estimate->touch &&
							   actual.last == estimate->last &&
							   actual.levels == estimate->levels,
						   "step {}: sweep estimate for {} lots differs",
						   step,
						   lots);
		}
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
	fuzz_input input(data, size);
	const allocation_policy policy = input.take_bool() ? allocation_policy::PRO_RATA
													   : allocation_policy::PRICE_TIME;

	order_book book(BOOK_FUZZ_CAPACITY, policy);
	reference_book reference(policy);

	std::vector<trade> engine_trades;
	std::vector<trade> reference_trades;
	std::vector<order_outcome> engine_outcomes;
	std::vector<order_outcome> reference_outcomes;
	bool may_cross = false;

	for (std::size_t step = 0; step < BOOK_FUZZ_MAX_OPS && !input.is_empty(); ++step) {
		engine_trades.clear();
		reference_trades.clear();
		engine_outcomes.clear();
		reference_outcomes.clear();

		switch (input.take<std::uint8_t>() % 16U) {
		case 0: case 1: case 2: case 3: case 4: case 5: case 6: {
			const order incoming = book_fuzz_order(input, step);
			book.place_order(incoming, engine_trades, engine_outcomes);
			reference.place(incoming, reference_trades, reference_outcomes);
			break;
		}
		case 7: case 8: {
			const order_id_t id = book_fuzz_id(input);
			book.cancel_order(id, engine_outcomes);
			reference.cancel(id, reference_outcomes);
			break;
		}
		case 9: case 10: case 11: {
			const amendment request{.id        = book_fuzz_id(input),
									.price     = book_fuzz_price(input),
									.quantity  = book_fuzz_quantity(input),
									.timestamp = step};
			book.modify_order(request, engine_trades, engine_outcomes);
			reference.modify(request, reference_trades, reference_outcomes);
			break;
		}
		case 12: {
			const side_t side       = book_fuzz_side(input);
			const price_t price     = book_fuzz_price(input);
			const quantity_t volume = book_fuzz_quantity(input);
			book.add_order(side, price, volume);
			reference.add(side, price, volume);
			may_cross = true;
			break;
		}
		case 13: {
			const side_t side   = book_fuzz_side(input);
			const price_t price = book_fuzz_price(input);
			const volume_t lots = reference_volume(book_fuzz_lots(input));
			book.delete_order(side, price, lots);
			reference.reduce(side, price, lots);
			break;
		}
		case 15:
			if (input.take<std::uint8_t>() == 0) {
				book.clear();
				reference.clear();
				may_cross = false;
			}
			break;
		default: break;
		}

		book_fuzz_same(engine_trades, reference_trades, "trade", step);
		book_fuzz_same(engine_outcomes, reference_outcomes, "outcome", step);
		book_fuzz_compare(book, reference, step, may_cross);
	}

	order_book restored(BOOK_FUZZ_CAPACITY, policy);
	for (const resting_view &view : book_fuzz_resting(book))
		FUZZ_CHECK_MSG(restored.restore_order(view),
					   "restore_order refused id {} that the engine itself holds",
					   view.id);
	restored.restore_trade_id(book.last_trade_id());
	book_fuzz_compare(restored, reference, BOOK_FUZZ_MAX_OPS, may_cross);
	return 0;
}
