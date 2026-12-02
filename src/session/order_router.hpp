#pragma once
// Where an order stops being an idea and becomes something to send.
//
// `latency_pipe` sits between the gate and the engine and models a network.
// This sits between the gate and that pipe and writes to a real one - or
// rather, writes to an outbox a coroutine empties, because `submit_range` is a
// synchronous call on the producer thread and a socket is not.
//
// --- what it does not do ----------------------------------------------------
//
// Decide. The gate has already screened every command that reaches here, and
// `venue_gateway` answers the three questions that are left - budget, cap,
// breaker - and refuses in its own vocabulary. This is the wiring between them
// and the outbox, and it holds no policy of its own.
//
// It also does not *send*. Nothing here awaits anything, which is what lets the
// whole order path stay on the synchronous side of the session: the strategy
// writes, the gate screens, a request is built and queued, and the frame is
// over. What happens on the socket happens on some later turn of the
// io_context, and cannot make a frame wait for the venue.
//
// --- why a refusal here is not a refusal upstream ---------------------------
//
// The tempting design is to fail `submit_range` when the gateway declines, so
// the gate rolls back and the engine never records an order the venue does not
// have. It is wrong, and the reason is the retry loop above it:
// `live_session::quote` retries a refused batch until it is accepted. A
// rate-limit refusal would clear when the window rolls, so that spins for up to
// a second; an `order_cap_reached` refusal never clears, and the loop is then a
// hang rather than back-pressure.
//
// So the batch goes downstream whole, always, and a refusal is counted and
// reported instead. The consequence is stated rather than hidden: the engine's
// book is this process's record of what it *decided*, and the venue's is a
// record of what it *accepted*. Those can differ, they are meant to be
// comparable rather than identical, and `session::reconcile` is the function
// that compares them.
//
// What a refusal *does* produce is feedback: an outcome queued for the session
// to route back to the gate and the quoter, so neither goes on believing in an
// order the venue never received. Without it a refused placement left the
// quoter amending an order that did not exist, and a refused amendment left it
// believing a price the venue was not showing. @see take_feedback
//
// --- amendments
// ---------------------------------------------------------------
//
// The engine amends in place; Binance spot reprices by cancel-replace, and each
// replacement is a new venue order. `venue_legs` remembers the chain, and a
// replace is serialised per order: while one is in flight a later amendment or
// cancel is *held*, and released by `on_replace_answered` against whichever leg
// the venue confirmed. Sending it at once would name a leg that does not exist
// yet - and does not exist at all if the replace in flight fails.

#include "event/command.hpp"
#include "orders/outcome.hpp"
#include "session/venue_gateway.hpp"
#include "session/venue_legs.hpp"
#include "symbol/symbol_spec.hpp"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace exchange::session {

/// @brief What a router did with the orders that passed through it.
struct router_stats {
	std::uint64_t offered   = 0; ///< PLACE / CANCEL / MODIFY commands seen
	std::uint64_t queued    = 0; ///< requests built and put in the outbox
	std::uint64_t refused   = 0; ///< requests the gateway declined to build
	std::uint64_t discarded = 0; ///< orders dropped for want of outbox room

	/// @brief Amendments and cancels that waited for a replace in flight.
	std::uint64_t held = 0;

	/// @brief Amendments naming an order the venue was never sent - its
	///        placement was refused, and the engine has already been told.
	std::uint64_t unrouted = 0;

	/// @brief Open-orders reads answered, and how many could not be read.
	std::uint64_t reconciliations  = 0;
	std::uint64_t unreadable_reads = 0;

	/// @brief Orders of ours the venue had working that nothing here was
	///        managing - cancelled. Each is a bookkeeping failure caught
	///        mid-run instead of at exit.
	std::uint64_t orphans_cancelled = 0;

	/// @brief Orders believed working that the venue no longer had, retired
	///        here without a report saying why.
	std::uint64_t presumed_gone = 0;

	/// @brief Orders still on the venue's open list just after their end was
	///        reported - its list lags its stream. Cancelled all the same,
	///        which costs a weight, but not a sign of drift.
	std::uint64_t stale_listings = 0;

	/// @brief Requests waiting to be sent, right now. A gauge, not a total -
	///        a number that stays high is the socket failing to keep up with
	///        the strategy, which no cumulative counter can say.
	std::size_t queued_now = 0;
};

/// @brief Something the venue path decided that the engine has to be told.
///
/// @c REJECTED for a placement that never reached the venue, @c MODIFY_REJECTED
/// for an amendment that did not take effect there, and @c CANCELLED for an
/// order a replace found already gone. @see live_session::route_feedback
struct venue_feedback {
	order_id_t id            = 0;
	engine::OutcomeType type = engine::OutcomeType::REJECTED;
};

/**
 * @brief Copies this process's own orders out to a venue, and passes everything
 *        through to the engine.
 *
 * @tparam Sink What is downstream - @c latency_pipe on the live chain, and
 *         through it the fill model and the partition.
 *
 * @par Only our own orders are offered
 * PLACE and CANCEL are ours; ADD and REDUCE are the venue's published depth
 * being mirrored into our book by @c depth_feed_bridge. Sending mirrored depth
 * back to the venue it came from would be absurd, and the line between the two
 * is drawn here exactly as @c latency_pipe draws it - by inspecting the tag,
 * where the traffic converges, rather than by trusting which function called.
 *
 * @par Classified per command, not per batch
 * The opposite of @c latency_pipe, and deliberately: it must classify per batch
 * because it either delays the whole batch or none of it, and splitting one
 * would deliver half while reporting a refusal for all. Nothing is refused
 * here, so there is no all-or-nothing to preserve, and a mixed batch can have
 * its two orders picked out of the depth around them.
 *
 * @par Ordering
 * The outbox is a queue and the shipper drains it in order over one connection,
 * so a CANCEL written after a PLACE reaches the venue after it. That is not a
 * nicety: a cancel that overtook its own placement would be answered with
 * "unknown order" and the order it was meant to withdraw would stay working.
 *
 * @note Producer thread only, like every other link in this chain. It holds no
 *       atomics and the coroutine that empties the outbox runs on the same
 *       thread, which is what makes an ordinary @c std::vector the right
 *       hand-off here rather than one of @c foundation/concurrency's queues.
 *
 * @tparam Gateway What builds and signs the requests - a
 *         @c basic_venue_gateway over some venue's encoder. Defaulted to the
 *         one venue this tree trades, so naming a router names no venue.
 */
template <class Sink, class Gateway = venue_gateway>
class order_router {
public:
	using command = engine::event::command;

	/**
	 * @brief Requests that may wait to be sent before orders start being
	 *        dropped.
	 *
	 * A bound rather than an unbounded queue, because the two ends run at
	 * genuinely different speeds: a quoter requotes off every frame, ten a
	 * second, and a round trip to the venue is tens of milliseconds. A backlog
	 * that grows without limit turns a slow network into a memory leak and then
	 * into a flood of orders whose prices are minutes old - which is worse than
	 * dropping them, because a stale quote sent late is a real order at a price
	 * nobody meant.
	 *
	 * Sized for a few seconds of a busy quoter, so an ordinary hiccup is
	 * absorbed and a sustained one is reported.
	 */
	static constexpr std::size_t DEFAULT_OUTBOX_CAPACITY = 256;

	/**
	 * @brief A router in front of @p sink that sends nothing.
	 *
	 * The default state, and the one every command in this tree has run in so
	 * far: commands pass through untouched and no request is ever built.
	 * @ref attach is what makes it send.
	 *
	 * @param sink The far side. Must outlive the router.
	 * @param spec The listing, for turning ticks and lots back into the venue's
	 *        scaled decimals. Must outlive the router.
	 * @param venue_symbol The listing as the venue spells it. Copied - it is a
	 *        handful of bytes and a dangling one would be signed into a
	 * request.
	 * @param outbox_capacity @see DEFAULT_OUTBOX_CAPACITY
	 */
	order_router(Sink &sink, const engine::symbol_spec &spec,
				 std::string venue_symbol,
				 std::size_t outbox_capacity = DEFAULT_OUTBOX_CAPACITY)
		: sink_(&sink),
		  spec_(&spec),
		  venue_symbol_(std::move(venue_symbol)),
		  capacity_(outbox_capacity) {
		outbox_.reserve(outbox_capacity);
	}

	/**
	 * @brief Start sending, through @p gateway.
	 *
	 * @param gateway Builds and signs the requests. Borrowed; must outlive the
	 *        router.
	 *
	 * @par Why this is not a constructor argument
	 * Because a gateway asks a @c circuit_breaker whether an order may go, and
	 * in the live composition that breaker is a *member of the session this
	 * router is inside*. Neither object can therefore be built before the
	 * other, and something has to be late-bound. It is this direction rather
	 * than the breaker's because the two half-built states are not equally
	 * safe: a router with no gateway yet is exactly the default, and sends
	 * nothing, while a gateway with no breaker yet is a gateway that passes
	 * every order without asking - which is the failure worth making
	 * unreachable.
	 *
	 * @pre Called once, before anything is submitted. Attaching mid-run would
	 *      leave the orders already resting in the engine's book with no
	 *      counterpart at the venue and nothing to say so.
	 */
	void attach(Gateway &gateway) noexcept {
		assert(gateway_ == nullptr && "a router sends to one venue");
		assert(!venue_symbol_.empty() &&
			   "a gateway needs the listing's name at the venue");
		gateway_ = &gateway;
	}

	// --- the sink side, which is all the gate knows about -------------------

	/**
	 * @brief Hand @p batch downstream, and queue whatever of it is ours.
	 * @return Whatever the sink said. A refusal is the sink's - this layer
	 *         never manufactures one. @see the file header.
	 *
	 * @par Downstream first, and this is the whole correctness of the class
	 * A refused batch is *retried*, identically, by whoever wrote it - that is
	 * what @c risk_gate::submit_range being idempotent under back-pressure is
	 * for, and what @c live_session::quote does in a loop. A router that queued
	 * its requests before asking the sink would queue them again on every
	 * retry, and a run that stalled once would place the same order twice at
	 * the venue. Nothing downstream could detect that: the engine sees one
	 * command, and the second order is real, resting, and unaccounted for.
	 *
	 * So the sink decides first and nothing is queued unless it accepted. This
	 * layer is then idempotent under refusal for the same reason the gate is,
	 * which is the contract every link in this chain owes the one above it.
	 */
	[[nodiscard]] bool submit_range(std::span<const command> batch) {
		if (!sink_->submit_range(batch)) return false;
		if (gateway_ != nullptr)
			for (const command &cmd : batch) offer(cmd);
		return true;
	}

	// --- the shipper's side -------------------------------------------------

	/// @brief Whether anything is waiting to go out.
	[[nodiscard]] bool has_outbound() const noexcept {
		return !outbox_.empty();
	}

	/**
	 * @brief Take everything waiting, leaving the outbox empty.
	 *
	 * Moved out rather than borrowed, so the caller can @c co_await on it while
	 * the frame path keeps writing into a fresh one. A borrowed span would
	 * dangle the moment the next frame queued an order.
	 */
	[[nodiscard]] std::vector<outbound_request> take_outbound() {
		std::vector<outbound_request> taken;
		taken.reserve(capacity_);
		taken.swap(outbox_);
		outbox_.reserve(capacity_);
		return taken;
	}

	// --- what a report reads ------------------------------------------------

	/// @brief Whether this run can send at all. False is the default posture:
	///        the chain is spliced either way, so a report can say "nothing was
	///        sent" rather than being silent about it. @see order_router()
	[[nodiscard]] bool is_sending() const noexcept {
		return gateway_ != nullptr;
	}

	[[nodiscard]] router_stats stats() const noexcept {
		router_stats copy = stats_;
		copy.queued_now   = outbox_.size();
		return copy;
	}

	/// @brief The gateway, for its own counters and its weight budget. Null on
	///        a run that sends nothing.
	[[nodiscard]] Gateway *gateway() const noexcept { return gateway_; }

	// --- what the session feeds back ----------------------------------------

	/**
	 * @brief The venue answered the replace in flight for @p id.
	 *
	 * Moves the chain to the leg the venue confirmed, queues what the engine
	 * has to hear about it, and releases whatever was held behind it - a cancel
	 * before an amendment, because a cancel that arrived while the replace was
	 * in flight is the later of the two decisions.
	 */
	void on_replace_answered(order_id_t id, replace_answer answer) {
		venue_leg_chain *chain = legs_.find(id);
		if (chain == nullptr) return;
		const bool is_cancel_held = std::exchange(chain->is_cancel_held, false);
		const std::optional<engine::orders::amendment> held =
			std::exchange(chain->held_amendment, std::nullopt);
		legs_.resolve(id, answer);

		switch (answer) {
		case replace_answer::unchanged:
			// The engine applied an amendment the venue did not. Telling it so
			// is what makes the quoter withdraw the order rather than go on
			// believing a price the venue is not showing.
			feedback_.push_back(
				{.id = id, .type = engine::OutcomeType::MODIFY_REJECTED});
			if (is_cancel_held) offer_cancel(id);
			return;
		case replace_answer::order_gone:
		case replace_answer::withdrawn:
			feedback_.push_back(
				{.id = id, .type = engine::OutcomeType::CANCELLED});
			return;
		case replace_answer::replaced:
		case replace_answer::unanswered:
			if (is_cancel_held) offer_cancel(id);
			else if (held.has_value()) offer_amendment(*held);
			return;
		}
	}

	/**
	 * @brief Book a report about leg @p leg of @p id.
	 * @return The order's traded quantity across every leg, or nothing for an
	 *         order this router is not tracking. @see venue_legs::on_report
	 */
	std::optional<quantity_t> on_report(order_id_t id, venue_leg_t leg,
										quantity_t cumulative,
										bool is_terminal) {
		return legs_.on_report(id, leg, cumulative, is_terminal);
	}

	/// @brief The venue refused a placement outright; stop tracking it.
	void on_placement_refused(order_id_t id) noexcept { legs_.forget(id); }

	/// @brief Whether @p id still has a leg this router believes is working.
	[[nodiscard]] bool is_tracking(order_id_t id) const noexcept {
		return legs_.find(id) != nullptr;
	}

	/**
	 * @brief Hand @p batch to the engine without offering any of it to the
	 *        venue.
	 *
	 * For the one command that must not be sent: withdrawing from the engine's
	 * own book an order the venue has already finished. Sent to the venue as
	 * well it would be a cancel of an order that is gone - an "unknown order"
	 * at best, and at worst a cancel naming a leg that has since been reused.
	 * @see live_session::withdraw_finished
	 */
	[[nodiscard]] bool submit_unrouted(std::span<const command> batch) {
		return sink_->submit_range(batch);
	}

	/// @brief Whether anything is waiting to be told to the engine.
	[[nodiscard]] bool has_feedback() const noexcept {
		return !feedback_.empty();
	}

	/// @brief Take every feedback record waiting, leaving none.
	[[nodiscard]] std::vector<venue_feedback> take_feedback() {
		return std::exchange(feedback_, {});
	}

	/// @brief The client ids of the first orphans cancelled, for a report.
	[[nodiscard]] const std::vector<std::string> &orphan_ids() const noexcept {
		return orphan_ids_;
	}

	/// @brief The leg chains, for a test or a report.
	[[nodiscard]] const venue_legs &legs() const noexcept { return legs_; }

	// --- reconciliation ---------------------------------------------------

	/**
	 * @brief Queue a read of what the venue has working, unless one is
	 *        already on its way.
	 * @return Whether a read is now queued or in flight.
	 */
	bool request_reconciliation() {
		if (pending_read_ != 0) return true;
		if (gateway_ == nullptr || is_outbox_full()) return false;
		const auto [wall, now] = clocks();
		auto built = gateway_->open_orders(venue_symbol_, wall, now);
		if (!built) {
			++stats_.refused;
			return false;
		}
		pending_read_ = enqueue(std::move(*built));
		return true;
	}

	/// @brief Queue a read of our trades from @p from_id (or from @p start_ms
	///        when it is negative), unless one is already on its way.
	/// @return Whether a read is now queued or in flight.
	bool request_trade_history(std::int64_t from_id, std::int64_t start_ms) {
		if (pending_history_) return true;
		if (gateway_ == nullptr || is_outbox_full()) return false;
		const auto [wall, now] = clocks();
		auto built             = gateway_->trade_history(venue_symbol_,
														 from_id,
														 start_ms,
														 wall,
														 now);
		if (!built) {
			++stats_.refused;
			return false;
		}
		(void)enqueue(std::move(*built));
		pending_history_ = true;
		return true;
	}

	/// @brief The trade-history read was answered, however it went.
	void on_trade_history_answered() noexcept { pending_history_ = false; }

	/// @brief Whether a reconciliation read is queued or in flight.
	[[nodiscard]] bool is_reconciling() const noexcept {
		return pending_read_ != 0;
	}

	/**
	 * @brief Compare the venue's open orders with what this router tracks.
	 *
	 * @param open The client ids the venue reported working, or nothing if
	 *        the read failed or could not be decoded - which decides nothing.
	 *
	 * @par Why the answer is a consistent cut
	 * Requests leave one at a time, in the order they were queued, and the
	 * venue answers each before the next is written. So when the read is
	 * answered, everything queued before it has been applied at the venue and
	 * nothing queued after it has been sent. Only orders whose last request
	 * came before the read are judged against it; the rest are too recent.
	 *
	 * @par What it concludes
	 *   * An order of ours the venue has working, on a leg nothing here is
	 *     managing - untracked entirely, or a leg its chain has moved past -
	 *     is an **orphan**, and is cancelled. Nothing wants it, and left alone
	 *     it rests until the exit sweep. An untracked order whose cancel is
	 *     itself still queued gets a second one, which costs a weight.
	 *   * An order tracked here, with nothing in flight, that the venue does
	 *     not have on any leg in **two reads running** is **presumed gone** -
	 *     filled, expired or
	 *     cancelled without a report reaching us, or placed by a request that
	 *     was never answered. The engine is told, so the quoter replaces it
	 *     rather than waiting on an order that is not there. A fill reported
	 *     later is still booked: the account stream books by engine id.
	 *
	 * @note Orders without our client-id prefix are never touched. @see
	 *       CLIENT_ORDER_PREFIX
	 */
	void on_open_orders(const std::optional<std::vector<std::string>> &open) {
		const std::uint64_t cut = std::exchange(pending_read_, 0);
		if (!open.has_value()) {
			++stats_.unreadable_reads;
			return;
		}
		++stats_.reconciliations;

		std::vector<order_id_t> seen;
		for (const std::string &text : *open) {
			const auto id  = engine_order_id(text);
			const auto leg = venue_leg(text);
			if (!id || !leg) continue;
			const venue_leg_chain *chain = legs_.find(*id);
			if (chain != nullptr && chain->is_live(*leg)) {
				seen.push_back(*id);
				continue;
			}
			if (chain == nullptr && legs_.was_recently_forgotten(*id)) {
				// Reported finished a moment ago, still listed: the venue's
				// list lags its stream. Withdrawn anyway - it costs a weight
				// if it is filled, and leaves nothing resting if it is not.
				++stats_.stale_listings;
				withdraw_stale(*id, *leg);
				continue;
			}
			cancel_orphan(*id, *leg);
		}

		// Twice, not once. The read is ordered against our requests but not
		// against the account stream, so an order that has just filled is off
		// the venue's open list before its report arrives here. One read's
		// absence marks it; the next read - a reconcile interval later, long
		// after any report in flight - retires it if it is still tracked.
		std::vector<order_id_t> gone;
		for (const venue_leg_chain &chain : legs_.chains()) {
			venue_leg_chain *mutable_chain = legs_.find(chain.id);
			if (std::ranges::contains(seen, chain.id)) {
				mutable_chain->is_missing_once = false;
				continue;
			}
			if (chain.last_request >= cut || chain.replacing.has_value())
				continue;
			if (chain.is_missing_once) gone.push_back(chain.id);
			else mutable_chain->is_missing_once = true;
		}
		for (const order_id_t id : gone) {
			legs_.forget(id);
			feedback_.push_back(
				{.id = id, .type = engine::OutcomeType::CANCELLED});
			++stats_.presumed_gone;
		}
	}

private:
	/// Build a request for one command, if it is one of ours.
	void offer(const command &cmd) {
		using enum engine::event::command_type;

		switch (cmd.type) {
		case PLACE: ++stats_.offered; return offer_placement(cmd.as_place());
		case CANCEL: ++stats_.offered; return offer_cancel(cmd.as_cancel());
		case MODIFY: ++stats_.offered; return offer_amendment(cmd.as_modify());
		default: return;
		}
	}

	void offer_placement(const engine::orders::order &order) {
		if (is_outbox_full()) {
			feedback_.push_back(
				{.id = order.id, .type = engine::OutcomeType::REJECTED});
			return;
		}
		const auto [wall, now] = clocks();
		auto built = gateway_->place(order, *spec_, venue_symbol_, wall, now);
		if (!built) {
			refuse(order.id, engine::OutcomeType::REJECTED);
			return;
		}
		legs_.open(order.id, order.side, order.tif);
		stamp(order.id, enqueue(std::move(*built)));
	}

	void offer_cancel(order_id_t id) {
		venue_leg_chain *chain = legs_.find(id);
		if (chain != nullptr && chain->replacing.has_value()) {
			// The leg to name is whichever the venue confirms. A cancel also
			// supersedes any amendment held before it.
			chain->is_cancel_held = true;
			chain->held_amendment.reset();
			++stats_.held;
			return;
		}
		// A dropped cancel tells the engine nothing: it has already withdrawn
		// the order, and the exit sweep is what finds one left at the venue.
		if (is_outbox_full()) return;
		const auto [wall, now] = clocks();
		auto built             = gateway_->cancel(id,
												  legs_.working_leg(id),
												  venue_symbol_,
												  wall,
												  now);
		if (!built) {
			++stats_.refused;
			return;
		}
		stamp(id, enqueue(std::move(*built)));
	}

	/// Cancel leg @p leg of @p id, which nothing here is managing.
	void cancel_orphan(order_id_t id, venue_leg_t leg) {
		// Named, not only counted: an orphan is a bookkeeping gap, and its id
		// is what finds it in a trace and in the venue's order history.
		if (orphan_ids_.size() < MAX_NAMED_ORPHANS)
			orphan_ids_.push_back(client_order_id(id, leg));
		if (is_outbox_full()) return;
		const auto [wall, now] = clocks();
		auto built = gateway_->cancel(id, leg, venue_symbol_, wall, now);
		if (!built) {
			++stats_.refused;
			return;
		}
		enqueue(std::move(*built));
		++stats_.orphans_cancelled;
	}

	/// Cancel leg @p leg of @p id, which this router let go a moment ago.
	void withdraw_stale(order_id_t id, venue_leg_t leg) {
		if (is_outbox_full()) return;
		const auto [wall, now] = clocks();
		if (auto built = gateway_->cancel(id, leg, venue_symbol_, wall, now))
			enqueue(std::move(*built));
		else ++stats_.refused;
	}

	/// Record that @p id's latest request went out as number @p sequence.
	void stamp(order_id_t id, std::uint64_t sequence) noexcept {
		if (venue_leg_chain *chain = legs_.find(id); chain != nullptr)
			chain->last_request = sequence;
	}

	void offer_amendment(const engine::orders::amendment &change) {
		venue_leg_chain *chain = legs_.find(change.id);
		if (chain == nullptr) {
			++stats_.unrouted;
			return;
		}
		if (chain->replacing.has_value()) {
			chain->held_amendment = change;
			++stats_.held;
			return;
		}

		// The amendment names the order's lifetime quantity; the venue's new
		// leg counts from zero, so what it should rest is the difference. At or
		// below what has traded is a request to withdraw the remainder, which
		// is how the engine's own book reads it too.
		const quantity_t traded = chain->traded();
		if (change.quantity <= traded) {
			offer_cancel(change.id);
			return;
		}
		if (is_outbox_full()) {
			feedback_.emplace_back(change.id,
								   engine::OutcomeType::MODIFY_REJECTED);
			return;
		}

		const engine::orders::order replacement{
			.id        = change.id,
			.symbol_id = spec_->id(),
			.side      = chain->side,
			.type      = engine::orders::order_type::LIMIT,
			.tif       = chain->tif,
			.price     = change.price,
			.qty       = static_cast<quantity_t>(change.quantity - traded),
		};
		const auto [wall, now] = clocks();
		auto built             = gateway_->replace(replacement,
												   chain->working,
												   chain->next_leg,
												   *spec_,
												   venue_symbol_,
												   wall,
												   now);
		if (!built) {
			refuse(change.id, engine::OutcomeType::MODIFY_REJECTED);
			return;
		}
		(void)legs_.begin_replace(change.id);
		stamp(change.id, enqueue(std::move(*built)));
	}

	// Checked before the gateway is asked, not after: building a request
	// debits the venue's weight budget, and spending weight on a request that
	// is then thrown away would have the run rate-limit itself out of the
	// market data it also needs. @see venue_gateway::place
	[[nodiscard]] bool is_outbox_full() noexcept {
		if (outbox_.size() < capacity_) return false;
		++stats_.discarded;
		return true;
	}

	/// Two clocks, and neither is the session's. The venue's replay window is
	/// a statement about *wall* time, so it needs a clock an operator and the
	/// venue agree on; the weight budget measures an interval, so it needs one
	/// that cannot step. `weight_budget` has already fixed its own to
	/// steady_clock, so injecting the other half alone would buy nothing.
	/// @see foundation/chrono/wall.hpp, which makes the same split for the lifecycle
	/// records.
	[[nodiscard]] static std::pair<std::int64_t, typename Gateway::time_point>
	clocks() {
		return {std::chrono::duration_cast<std::chrono::milliseconds>(
					std::chrono::system_clock::now().time_since_epoch())
					.count(),
				Gateway::clock::now()};
	}

	void refuse(order_id_t id, engine::OutcomeType type) {
		++stats_.refused;
		feedback_.emplace_back(id, type);
	}

	/// Queue @p built, numbering it. @return Its sequence number.
	std::uint64_t enqueue(outbound_request &&built) {
		built.sequence = ++sequence_;
		outbox_.push_back(std::move(built));
		++stats_.queued;
		return sequence_;
	}

	Sink *sink_;
	Gateway *gateway_ = nullptr;
	const engine::symbol_spec *spec_;
	std::string venue_symbol_;
	std::size_t capacity_;

	/// Written by the frame path, emptied by the shipper - both on the producer
	/// thread, which is why this is a plain vector. @see the class note.
	std::vector<outbound_request> outbox_;
	venue_legs legs_;
	std::vector<venue_feedback> feedback_;

	/// The last sequence number given out, and the read awaiting its answer
	/// (zero for none).
	std::uint64_t sequence_     = 0;
	std::uint64_t pending_read_ = 0;
	bool pending_history_       = false;

	/// The orphans named in a report; the count beyond is in the stats.
	static constexpr std::size_t MAX_NAMED_ORPHANS = 16;
	std::vector<std::string> orphan_ids_;
	router_stats stats_{};
};

} // namespace exchange::session
