// What the pre-trade gate costs, split along the boundaries a latency budget is
// actually stated in.
//
// Three families, because "the risk check" is three different questions:
//
//   Limits*    the branchless arithmetic alone - every limit rule, no state
//              touched. This is the number a "limit validation" budget means.
//   Position*  a fill applied and a position read, which is the shared,
//              cross-thread half and the only place atomics appear.
//   Gate*      the whole inline path: screen, reserve in the ledger, hand to
//   the
//              sink, commit. This is what an order actually pays.
//
// The Gate family is reported both per batch and per command, and the gap
// between them is the point: the clock read, the breaker load and the position
// loads are hoisted once per batch, so a gate fed one command at a time pays
// for them on every order and a gate fed a strategy host's batch does not.

#include "risk.fixture.hpp"

// The observer under test is the composition root's, not a stand-in: what
// this prices is the logger a `serve` gate actually carries.
#include "event/command.hpp"
#include "orders/trade.hpp"
#include "orders/order.hpp"
#include "orders/types.hpp"
#include "risk_management.hpp"
#include "session/gate_logger.hpp"

#include <benchmark/benchmark.h>

#include <cstddef>
#include <cstdint>
#include <vector>


using exchange::at_tick;
using exchange::ticks_of;
using exchange::foundation::chrono::steady_nanos;
namespace units = exchange::units;

using exchange::order_id_t;
using exchange::side_t;
using exchange::bench::risk::armed;
using exchange::bench::risk::free_clock;
using exchange::bench::risk::limit_order;
using exchange::bench::risk::MARK;
using exchange::bench::risk::null_sink;
using exchange::bench::risk::SYMBOL;
using exchange::engine::trade;
using exchange::engine::event::command;
using exchange::engine::orders::order;
using exchange::risk::risk_gate;
using exchange::risk::risk_limits;
using exchange::risk::hooks::pre_trade::position_book;
using exchange::risk::hooks::pre_trade::rate_limiter;
using exchange::risk::hooks::pre_trade::working_ledger;
using exchange::risk::hooks::system::circuit_breaker;

namespace {

// --- limit validation ------------------------------------------------------

/**
 * @brief Every arithmetic rule, on an order that passes all of them.
 *
 * The worst case rather than the best: because the mask is built without
 * short-circuiting, an order that breaks the first rule costs exactly as much
 * as one that breaks none. That is the property being measured - there is no
 * fast path to fall into and no branch to mispredict.
 */
void BM_LimitsInspectPass(benchmark::State &state) {
	null_sink sink;
	position_book positions{8};
	circuit_breaker breaker;
	risk_gate<null_sink, free_clock> gate(sink,
										  SYMBOL,
										  armed(),
										  positions,
										  breaker,
										  MARK);
	const command cmd = command::place(limit_order(1, 10 * units::lot));

	for (auto _ : state) benchmark::DoNotOptimize(gate.inspect(cmd).bits());
	state.SetItemsProcessed(state.iterations());
}

BENCHMARK(BM_LimitsInspectPass);

/// @brief The same rules on an order that breaks three of them at once, to show
///        the cost does not depend on the answer.
void BM_LimitsInspectBreach(benchmark::State &state) {
	null_sink sink;
	position_book positions{8};
	circuit_breaker breaker;
	risk_gate<null_sink, free_clock> gate(sink,
										  SYMBOL,
										  armed(),
										  positions,
										  breaker,
										  MARK);
	// Oversize, over-notional and far outside the band.
	const command cmd =
		command::place(order{.id        = 1,
							 .symbol_id = SYMBOL,
							 .side      = side_t::bid,
							 .price     = at_tick(ticks_of(MARK) * 10),
							 .qty       = 900'000 * units::lot});

	for (auto _ : state) benchmark::DoNotOptimize(gate.inspect(cmd).bits());
	state.SetItemsProcessed(state.iterations());
}

BENCHMARK(BM_LimitsInspectBreach);

// --- position calculation --------------------------------------------------

/// @brief One execution applied: three single-writer counters moved, no lock
///        prefix. @see position_book on why this is not @c fetch_add.
void BM_PositionApplyFill(benchmark::State &state) {
	position_book positions{8};
	bool buy = true;
	for (auto _ : state) {
		positions.apply_fill(SYMBOL,
							 buy ? side_t::bid : side_t::ask,
							 MARK,
							 1 * units::lot);
		buy = !buy;
		benchmark::ClobberMemory();
	}
	state.SetItemsProcessed(state.iterations());
}

BENCHMARK(BM_PositionApplyFill);

/// @brief The read the gate does at the start of every batch.
void BM_PositionRead(benchmark::State &state) {
	position_book positions{8};
	positions.apply_fill(SYMBOL, side_t::bid, MARK, 500 * units::lot);
	positions.add_working(SYMBOL, side_t::bid, 200 * units::lot);
	positions.add_working(SYMBOL, side_t::ask, 150 * units::lot);

	for (auto _ : state) {
		benchmark::DoNotOptimize(positions.net_lots(SYMBOL));
		benchmark::DoNotOptimize(positions.working_lots(SYMBOL, side_t::bid));
		benchmark::DoNotOptimize(positions.working_lots(SYMBOL, side_t::ask));
	}
	state.SetItemsProcessed(state.iterations());
}

BENCHMARK(BM_PositionRead);

/// @brief All six counters plus the gross-exposure arithmetic - what a
///        dashboard or a firm-wide aggregator reads.
void BM_PositionSnapshot(benchmark::State &state) {
	position_book positions{8};
	positions.apply_fill(SYMBOL, side_t::bid, MARK, 500 * units::lot);
	positions.add_working(SYMBOL, side_t::ask, 150 * units::lot);

	for (auto _ : state)
		benchmark::DoNotOptimize(positions.snapshot(SYMBOL).gross_lots());
	state.SetItemsProcessed(state.iterations());
}

BENCHMARK(BM_PositionSnapshot);

// --- the supporting structures ---------------------------------------------

/// @brief The fixed-window rate check: a shift, a compare and an AND.
void BM_RateHeadroom(benchmark::State &state) {
	const rate_limiter limiter{1'000'000};
	std::uint64_t now = 0;
	for (auto _ : state) {
		now += 1000;
		benchmark::DoNotOptimize(
			limiter.headroom(exchange::bench::risk::at_ns(now)));
	}
	state.SetItemsProcessed(state.iterations());
}

BENCHMARK(BM_RateHeadroom);

/// @brief One insert and one retire in the working-order ledger - the part of
///        the check that is a hash probe rather than arithmetic.
void BM_LedgerInsertRetire(benchmark::State &state) {
	working_ledger ledger{1U << 14U};
	// Warm to a realistic occupancy; an empty table probes once every time and
	// would flatter the number.
	for (order_id_t id = 1; id <= 8000; ++id)
		benchmark::DoNotOptimize(
			ledger.insert(id, side_t::bid, MARK, 1 * units::lot));

	order_id_t next = 1'000'000;
	for (auto _ : state) {
		benchmark::DoNotOptimize(
			ledger.insert(++next, side_t::bid, MARK, 1 * units::lot));
		benchmark::DoNotOptimize(ledger.retire(next).has_value());
	}
	state.SetItemsProcessed(state.iterations());
}

BENCHMARK(BM_LedgerInsertRetire);

// --- the whole gate --------------------------------------------------------

/**
 * @brief The full inline path, one command at a time, with the clock excluded.
 *
 * Screen, ledger insert, deliver, commit, and - because a real strategy's
 * orders do not accumulate forever - the retirement that a fill would cause,
 * applied through @c on_trade so the ledger and the position both move. One
 * iteration is therefore an order's whole round trip through the gate, not just
 * its entry.
 */
void BM_GateSubmitAndFill(benchmark::State &state) {
	null_sink sink;
	position_book positions{8};
	circuit_breaker breaker;
	risk_gate<null_sink, free_clock> gate(sink,
										  SYMBOL,
										  armed(),
										  positions,
										  breaker,
										  MARK);
	order_id_t next = 0;

	for (auto _ : state) {
		const order o = limit_order(++next, 10 * units::lot);
		benchmark::DoNotOptimize(gate.submit(command::place(o)));
		gate.on_trade(trade{.aggressor = next,
							.resting   = 0,
							.price     = o.price,
							.volume    = o.qty});
	}
	state.SetItemsProcessed(state.iterations());
}

BENCHMARK(BM_GateSubmitAndFill);

/**
 * @brief The gate as a strategy host actually drives it: whole batches, real
 *        clock, nothing paused.
 *
 * @c strategy_engine accumulates @c EVENTS_PER_BATCH events before it flushes,
 * so a batch is the unit that really crosses this boundary. Sweeping the batch
 * size against a *real* @c steady_clock is what makes the amortisation visible:
 * the clock, the breaker load and the three position loads are read once per
 * @c submit_range whatever its length, so the per-item cost should fall steeply
 * from one and then flatten onto the marginal per-command work.
 *
 * @par Why nothing is paused
 * @c PauseTiming / @c ResumeTiming cost around a microsecond per pair - three
 * orders of magnitude above what is being measured, and enough to swamp the
 * whole sweep. So the batch is built once and *reused*: feeding the fills back
 * through @c on_trades retires every id, which returns the ledger and the
 * working totals to where the iteration found them and lets the same commands
 * go round again. One iteration is therefore B orders' complete round trip,
 * timed end to end, which is also what @c BM_GateSubmitAndFill measures at B
 * = 1.
 *
 * The sides alternate by id parity, so the net position oscillates about zero
 * instead of walking into the position limit over a long run.
 */
void BM_GateSubmitBatch(benchmark::State &state) {
	const auto batch_size = static_cast<std::size_t>(state.range(0));
	null_sink sink;
	position_book positions{8};
	circuit_breaker breaker;
	risk_gate gate(sink, SYMBOL, armed(), positions, breaker, MARK);

	std::vector<command> batch;
	std::vector<trade> fills;
	batch.reserve(batch_size);
	fills.reserve(batch_size);
	for (order_id_t id = 1; id <= batch_size; ++id) {
		const order o = limit_order(id, 10 * units::lot);
		batch.push_back(command::place(o));
		fills.push_back(trade{.aggressor = id,
							  .resting   = 0,
							  .price     = o.price,
							  .volume    = o.qty});
	}

	for (auto _ : state) {
		benchmark::DoNotOptimize(gate.submit_range(batch));
		gate.on_trades(fills);
	}
	state.SetItemsProcessed(state.iterations() *
							static_cast<std::int64_t>(batch_size));
}
BENCHMARK(BM_GateSubmitBatch)
->Arg(1)->Arg(4)->Arg(16)->Arg(64)->Arg(256);

// --- what an observer costs on the refusal path ---------------------------

/**
 * @brief A batch every rule refuses, screened by a gate with @p Observer.
 *
 * The pair of instantiations below is the only way to price an observer, and
 * the *refusal* path is the only place it can be priced: @c risk_gate wraps
 * every hook in @c if constexpr, and the accepted path calls none of them, so a
 * passing batch would measure two identical gates and prove nothing.
 *
 * So every command here breaks @c ORDER_QUANTITY - ten lots against a limit of
 * one - which means @c commit calls @c notify_breach once per command. Nothing
 * is refused *by the breaker*, which is left at @c NO_AUTO_TRIP: a trip would
 * change what the second half of the batch is screened against and turn this
 * into a measurement of two different things.
 *
 * @par Why the batch is reused without any repair
 * Because a refused command changes nothing to repair. It never reaches the
 * sink, takes no ledger entry and moves no position - which is what makes this
 * the one gate benchmark that needs no feedback to stay in a steady state.
 *
 * @note @c app::gate_logger is measured with logging left at its default level,
 *       which is what a deployment runs: the hook's level check happens and the
 *       formatting does not. That is the case worth a number - a run at
 *       @c debug is *meant* to cost, and what it costs is spdlog's, not the
 *       gate's.
 */
template <class Observer>
void refuse_batch_with(benchmark::State &state) {
	const auto batch_size = static_cast<std::size_t>(state.range(0));
	null_sink sink;
	position_book positions{8};
	circuit_breaker breaker;

	// One lot admissible, ten submitted: every command breaks exactly one rule,
	// so the mask is the same on every iteration and the branch behaviour does
	// not drift over the run.
	risk_limits refusing   = armed();
	refusing.max_order_qty = 1 * units::lot;

	exchange::risk::risk_gate<null_sink, steady_nanos, Observer> gate(sink,
																	  SYMBOL,
																	  refusing,
																	  positions,
																	  breaker,
																	  MARK);

	std::vector<command> batch;
	batch.reserve(batch_size);
	for (order_id_t id = 1; id <= batch_size; ++id)
		batch.push_back(command::place(limit_order(id, 10 * units::lot)));

	for (auto _ : state) benchmark::DoNotOptimize(gate.submit_range(batch));

	state.SetItemsProcessed(state.iterations() *
							static_cast<std::int64_t>(batch_size));
	state.counters["gate_bytes"] = static_cast<double>(sizeof(gate));
}

void BM_GateRefuseBatch_NoObserver(benchmark::State &state) {
	refuse_batch_with<exchange::risk::hooks::no_observer>(state);
}

void BM_GateRefuseBatch_Logging(benchmark::State &state) {
	refuse_batch_with<exchange::session::gate_logger>(state);
}

BENCHMARK(BM_GateRefuseBatch_NoObserver)
->Arg(1)->Arg(16)->Arg(64);
BENCHMARK(BM_GateRefuseBatch_Logging)
->Arg(1)->Arg(16)->Arg(64);

} // namespace
