#pragma once
// The last thing that runs before an order leaves this process.
//
// Everything upstream has already decided the order is wanted: the strategy
// asked for it, the risk gate passed it, `venue_bridge` expressed it in the
// venue's terms. What is left are the questions only this layer can answer -
// is there rate-limit budget for it, has this session already sent more orders
// than it was allowed, and is the breaker open - and then producing the signed
// request for transport to move.
//
// --- why the sending is not here -------------------------------------------
//
// This class builds a request and accounts for it; a coroutine elsewhere puts
// it on a socket. That split is what makes the interesting half testable: every
// refusal below, every rate-limit decision and the whole weight-budget
// reconciliation can be driven from a test with no io_context, no network and
// no clock. What is left over is a `co_await transport::rest::send(...)`, which
// has no logic in it to get wrong.
//
// --- and why the breaker is borrowed, not reimplemented ---------------------
//
// `risk::circuit_breaker` already distinguishes NORMAL from CANCEL_ONLY from
// HALTED, already counts breaches, and is already the thing an operator's
// console trips. A second kill switch here would be a second thing to find and
// turn off in an incident. This holds a pointer to the one that exists and asks
// it - and asks it *again* at the gateway rather than trusting the gate's
// earlier answer, because an order can sit in a queue across a trip.

#include "foundation/util/enum_format.hpp"
#include "orders/order.hpp"
#include "orders/types.hpp"
#include "risk_management/hooks/system/circuit_breaker.hpp"
#include "session/client_order_id.hpp"
#include "session/venue_bridge.hpp"
#include "symbol/symbol_spec.hpp"
#include "transport/rest/request.hpp"
#include "transport/rest/response.hpp"
#include "venue/binance/encoder.hpp"
#include "venue/credentials.hpp"
#include "venue/environment.hpp"
#include "venue/order_encoder.hpp"
#include "venue/weight_budget.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace exchange::session {

using foundation::util::format_as;

/**
 * @brief Why the gateway declined to build a request. Prints, and reads
 *        through @c magic_enum::enum_name, as the reason in words.
 *
 * @note Every one of these is a refusal to *send*, decided locally and before
 *       any byte reaches the venue. A refusal the venue itself made arrives as
 *       an @c api_error in a response body and is a different thing entirely.
 */
enum class gateway_refusal : std::uint8_t {
	no_credentials,
	breaker_open,
	order_cap_reached,
	rate_limited,
	order_rate_limited,
	not_expressible,
	below_min_notional,
};

} // namespace exchange::session

// Ahead of GATEWAY_REFUSAL_COUNT below, which reflects the enum: a
// specialisation declared after the first reflection is ill-formed.
template <>
constexpr magic_enum::customize::customize_t magic_enum::customize::enum_name(
	exchange::session::gateway_refusal value) noexcept {
	switch (value) {
		using enum exchange::session::gateway_refusal;
	case no_credentials: return "no API key and secret are configured";
	case breaker_open: return "the circuit breaker is not passing this command";
	case order_cap_reached: return "this session's order allowance is spent";
	case rate_limited:
		return "sending now would exceed the venue's weight budget";
	case order_rate_limited:
		return "sending now would exceed the venue's order-count limit";
	case not_expressible:
		return "the order cannot be stated in the venue's terms";
	case below_min_notional:
		return "the order is worth less than the venue accepts";
	}
	return default_tag;
}

namespace exchange::session {

/// @brief How many reasons there are; reflected from the enum so a new one
///        cannot be added without the per-reason counters growing with it.
inline constexpr std::size_t GATEWAY_REFUSAL_COUNT =
	magic_enum::enum_count<gateway_refusal>();

/// @brief Which of the three requests an @c outbound_request is.
enum class request_kind : std::uint8_t {
	placement,     ///< a new order
	cancel,        ///< a withdrawal
	replacement,   ///< a cancel-replace standing in for an amendment
	open_orders,   ///< a reconciliation read of what the venue has working
	trade_history, ///< a read of our fills, to recover ones a gap lost
};

/// @brief A request and where to send it - everything transport needs.
struct outbound_request {
	/// @brief TLS host, from the environment's host table.
	std::string host{};

	/// @brief The request itself, signed, with the API key in a header.
	transport::rest::request request{};

	/// @brief Rate-limit weight already debited for it. @see weight_budget
	int weight = 0;

	/**
	 * @brief The engine order this is about.
	 *
	 * Carried so a *refusal* can be attributed. The venue's account stream
	 * names an order in every report it sends, but it sends none at all for an
	 * order it refused outright - a rejected placement never existed, so there
	 * is nothing for it to report. Without this the engine would go on
	 * believing an order is working that the venue declined at the door, and
	 * the only thing that could ever correct it is a reconciliation read.
	 *
	 * @note Not needed on the success path, where the account stream is the
	 *       authority and carries the id itself.
	 */
	order_id_t order_id = 0;

	/// @brief What kind of request this is, which decides what its refusal
	///        means. A refused *cancel* names an order that may have filled,
	///        and reporting it as rejected would retire a live position from
	///        the ledger; a refused *replacement* may have left either leg
	///        working. @see venue::binance::replace_failure
	request_kind kind = request_kind::placement;

	/// @brief Position in the order this router queued requests, from one.
	///        Requests go out one at a time and in this order, so a read's
	///        answer reflects every request with a smaller number and none
	///        with a larger one. @see order_router::on_open_orders
	std::uint64_t sequence = 0;

	[[nodiscard]] bool is_placement() const noexcept {
		return kind == request_kind::placement;
	}
};

/// @brief Bounds a single run may not exceed, whatever the strategy asks for.
struct gateway_limits {
	/**
	 * @brief Orders this session may send in total. Zero means unlimited.
	 *
	 * The blunt instrument, and the point of it is bluntness: a strategy bug
	 * that quotes in a loop is bounded by a number an operator chose, not by
	 * whether the risk gate happened to model that failure. It counts
	 * placements only - a cancel reduces exposure and must never be refused
	 * for want of allowance.
	 */
	std::uint32_t max_orders = 0;

	/**
	 * @brief Weight to leave unspent, as a floor under the venue's budget.
	 *
	 * Order entry competes with market data for one IP allowance, and running
	 * the budget to zero means the next depth resync cannot be fetched. The
	 * reserve is what keeps the feed alive when the order path is busy.
	 */
	int weight_reserve = 0;

	/**
	 * @brief The venue's @c NOTIONAL floor, scaled by price *and* quantity.
	 *
	 * Zero disables the check, which is the honest default: a listing may have
	 * no such filter, and a floor guessed at would refuse orders the venue
	 * would have taken.
	 *
	 * @par Why this scale
	 * An order's value is @c price_scaled multiplied by @c qty_scaled, and a
	 * product of two scaled integers carries the *sum* of their scales. So the
	 * floor has to be read at that same combined scale for the comparison to be
	 * exact integer arithmetic rather than a conversion through a double.
	 * @see venue::binance::symbol_filters::min_notional
	 */
	std::int64_t min_notional_scaled = 0;

	/**
	 * @brief The venue's order-count limits: orders per ten seconds, and per
	 *        day. Zero disables either.
	 *
	 * Per account, and separate from the IP weight budget: an account can spend
	 * all of this while its weight is barely touched. Every placement and every
	 * cancel-replace counts; a cancel does not. Crossing it earns @c -1015
	 * "Too many new orders" from the venue, and continuing to cross it is how
	 * an account is restricted - so it is refused here, before the request
	 * exists.
	 * @see venue::binance::ORDERS_PER_10S
	 */
	int orders_per_10s = venue::binance::ORDERS_PER_10S;
	int orders_per_day = venue::binance::ORDERS_PER_DAY;
};

/// @brief What a gateway has done, for a report at the end of a run.
struct gateway_stats {
	std::uint64_t placed       = 0; ///< placement requests built
	std::uint64_t cancelled    = 0; ///< cancellation requests built
	std::uint64_t replaced     = 0; ///< cancel-replace requests built
	std::uint64_t reads        = 0; ///< open-orders and trade-history reads
	std::uint64_t refused      = 0; ///< requests declined before sending
	std::uint64_t weight_spent = 0; ///< weight debited across the run

	/// @brief @c refused, by reason. A testnet run whose summary said only
	///        "2 refused by the gateway" placed nothing and gave no hint that
	///        the reason was the venue's minimum order value.
	std::array<std::uint64_t, GATEWAY_REFUSAL_COUNT> refused_by{};
};

/**
 * @brief Builds signed venue requests, and refuses to build the ones that
 *        should not be sent.
 *
 * @tparam Encoder The venue's wire format. Everything this class decides -
 *         credentials, the breaker, the order caps, the minimum notional, the
 *         weight budget - is the same at every venue; only the encoding and
 *         the names of the rate-limit headers differ, and those are the
 *         encoder's. @see venue::order_encoder
 *
 * @note Single-threaded by construction, like everything else on the producer
 *       side of @c live_session. It holds a @c weight_budget, which is
 *       deliberately not thread-safe: one budget lives with the coroutine that
 *       owns the connection. @see weight_budget
 */
template <venue::order_encoder Encoder>
class basic_venue_gateway {
public:
	using clock      = venue::weight_budget::clock;
	using time_point = clock::time_point;

	/**
	 * @param creds The API credential. An incomplete one is not an error here -
	 *        it makes every placement refuse, which is what a run configured
	 *        without one should do.
	 * @param env Which deployment. @see venue::host_for
	 * @param limits This run's own bounds.
	 * @param breaker The kill switch, borrowed. Must outlive this gateway.
	 */
	basic_venue_gateway(venue::credentials creds, venue::environment env,
						gateway_limits limits,
						risk::hooks::system::circuit_breaker *breaker) noexcept
		: creds_(std::move(creds)),
		  env_(env),
		  limits_(limits),
		  breaker_(breaker),
		  orders_10s_(limits.orders_per_10s, std::chrono::seconds{10}),
		  orders_1d_(limits.orders_per_day, std::chrono::hours{24}) {}

	/**
	 * @brief Build a signed placement for @p order, debiting what it costs.
	 *
	 * @param order The engine's order, in ticks and lots.
	 * @param spec The listing those are on.
	 * @param venue_symbol The listing as the venue spells it.
	 * @param timestamp_ms Wall-clock milliseconds, for the venue's replay
	 *        window. @see venue::binance::RECV_WINDOW_MS
	 * @param now Steady-clock reading, for the rate-limit window.
	 * @return The request, or why it was declined.
	 *
	 * @note The budget is debited *here*, before sending, rather than on the
	 *       response. A request in flight has already cost its weight, and a
	 *       gateway that only counted answered requests would sail past the
	 *       limit exactly when the venue was slowest to answer.
	 */
	[[nodiscard]] std::expected<outbound_request, gateway_refusal>
	place(const engine::orders::order &order, const engine::symbol_spec &spec,
		  std::string_view venue_symbol, std::int64_t timestamp_ms,
		  time_point now) {
		if (!creds_.is_complete())
			return decline(gateway_refusal::no_credentials);
		// Asked again here, not trusted from the gate: an order can sit in the
		// partition's queue across a trip, and this is the last look.
		if (breaker_ != nullptr && !breaker_->passes_new_orders())
			return decline(gateway_refusal::breaker_open);
		if (is_order_cap_reached())
			return decline(gateway_refusal::order_cap_reached);

		const auto outbound = to_outbound_order(order, spec, venue_symbol);
		if (!outbound) return decline(gateway_refusal::not_expressible);
		if (is_below_notional(*outbound))
			return decline(gateway_refusal::below_min_notional);

		return build(
			Encoder::encode_place(*outbound, creds_, timestamp_ms, env_),
			Encoder::ORDER_WEIGHT,
			transport::rest::method::post,
			now,
			stats_.placed,
			order.id,
			request_kind::placement,
			true);
	}

	/**
	 * @brief Build a signed cancel-replace that moves leg @p from of
	 *        @p replacement's order to leg @p to.
	 *
	 * @param replacement The order as it should now rest: its id, side and
	 *        time in force unchanged, its price the amendment's, and its size
	 *        what should rest *now* - the venue counts the new leg's
	 *        executions from zero. @see order_router
	 * @param from The leg being withdrawn.
	 * @param to The leg the replacement is placed as.
	 *
	 * @note Screened as a placement - the breaker, the order cap, the minimum
	 *       notional - because that is what the venue sees: a new order at a
	 *       new price. Under a cancel-only breaker this refuses, and the
	 *       engine is told so and withdraws the old leg rather than leaving it
	 *       priced where the engine no longer believes it is.
	 */
	[[nodiscard]] std::expected<outbound_request, gateway_refusal>
	replace(const engine::orders::order &replacement, venue_leg_t from,
			venue_leg_t to, const engine::symbol_spec &spec,
			std::string_view venue_symbol, std::int64_t timestamp_ms,
			time_point now) {
		if (!creds_.is_complete())
			return decline(gateway_refusal::no_credentials);
		if (breaker_ != nullptr && !breaker_->passes_new_orders())
			return decline(gateway_refusal::breaker_open);
		if (is_order_cap_reached())
			return decline(gateway_refusal::order_cap_reached);

		auto outbound = to_outbound_order(replacement, spec, venue_symbol);
		if (!outbound) return decline(gateway_refusal::not_expressible);
		if (is_below_notional(*outbound))
			return decline(gateway_refusal::below_min_notional);
		outbound->client_order_id = client_order_id(replacement.id, to);

		return build(Encoder::encode_replace(
						 venue::outbound_replace{
							 .replacement = std::move(*outbound),
							 .cancel_client_order_id =
								 client_order_id(replacement.id, from)},
						 creds_,
						 timestamp_ms,
						 env_),
					 Encoder::ORDER_WEIGHT,
					 transport::rest::method::post,
					 now,
					 stats_.replaced,
					 replacement.id,
					 request_kind::replacement,
					 true);
	}

	/**
	 * @brief Build a signed cancellation of @p id.
	 *
	 * @note Refused only for want of a credential or budget - never for the
	 *       order cap, and only by a @b halted breaker rather than a
	 *       cancel-only one. A cancel reduces exposure, and a gateway that
	 *       refused one because a *placement* allowance was spent would leave
	 *       the position it was trying to close.
	 */
	[[nodiscard]] std::expected<outbound_request, gateway_refusal>
	cancel(order_id_t id, venue_leg_t leg, std::string_view venue_symbol,
		   std::int64_t timestamp_ms, time_point now) {
		if (!creds_.is_complete())
			return decline(gateway_refusal::no_credentials);
		if (breaker_ != nullptr && !breaker_->passes_cancels())
			return decline(gateway_refusal::breaker_open);

		return build(
			Encoder::encode_cancel(to_outbound_cancel(id, leg, venue_symbol),
								   creds_,
								   timestamp_ms,
								   env_),
			Encoder::ORDER_WEIGHT,
			transport::rest::method::del,
			now,
			stats_.cancelled,
			id,
			request_kind::cancel);
	}

	/**
	 * @brief Build a signed read of every order working on @p venue_symbol.
	 *
	 * @note Refused only for want of a credential or budget. Never by the
	 *       breaker: an open breaker is when knowing what is working matters
	 *       most.
	 */
	[[nodiscard]] std::expected<outbound_request, gateway_refusal>
	open_orders(std::string_view venue_symbol, std::int64_t timestamp_ms,
				time_point now) {
		if (!creds_.is_complete())
			return decline(gateway_refusal::no_credentials);
		return build(Encoder::encode_open_orders(venue_symbol,
												 creds_,
												 timestamp_ms,
												 env_),
					 Encoder::OPEN_ORDERS_WEIGHT,
					 transport::rest::method::get,
					 now,
					 stats_.reads,
					 0,
					 request_kind::open_orders);
	}

	/**
	 * @brief Build a signed read of our trades from trade id @p from_id - or,
	 *        when that is negative, from @p start_ms.
	 * @note Never refused by the breaker, like @c open_orders: knowing what
	 *       filled is most needed after the gap that opened it.
	 */
	[[nodiscard]] std::expected<outbound_request, gateway_refusal>
	trade_history(std::string_view venue_symbol, std::int64_t from_id,
				  std::int64_t start_ms, std::int64_t timestamp_ms,
				  time_point now) {
		if (!creds_.is_complete())
			return decline(gateway_refusal::no_credentials);
		return build(Encoder::encode_trade_history(venue_symbol,
												   from_id,
												   creds_,
												   timestamp_ms,
												   env_,
												   start_ms),
					 Encoder::TRADE_HISTORY_WEIGHT,
					 transport::rest::method::get,
					 now,
					 stats_.reads,
					 0,
					 request_kind::trade_history);
	}

	/**
	 * @brief Adopt the venue's own rate-limit count from a response.
	 *
	 * @param headers The response's headers, success or failure - both carry
	 *        it, and a 429 carries it when it matters most.
	 * @param now When the response arrived.
	 *
	 * @note Silently does nothing when the header is absent or unreadable. That
	 *       is deliberate: the local estimate is what stands, and it errs
	 *       towards having spent more rather than less.
	 *       @see venue::order_encoder
	 */
	void observe(std::span<const transport::rest::header> headers,
				 time_point now) {
		adopt(headers, Encoder::USED_WEIGHT_HEADER, budget_, now);
		// The order counts, on the same terms: the venue's number wins, and an
		// absent or unreadable header leaves the estimate standing. Only a
		// placement's answer carries them.
		adopt(headers, Encoder::USED_ORDER_COUNT_HEADER, orders_10s_, now);
		adopt(headers, Encoder::USED_ORDER_COUNT_1D_HEADER, orders_1d_, now);
	}

	/// @brief Orders still admissible in the current ten seconds at @p now.
	[[nodiscard]] int spare_orders_10s(time_point now) {
		return orders_10s_.remaining(now);
	}

	/// @brief Weight still admissible at @p now, above the reserve.
	[[nodiscard]] int spare_weight(time_point now) {
		return budget_.remaining(now) - limits_.weight_reserve;
	}

	[[nodiscard]] const gateway_stats &stats() const noexcept { return stats_; }

	/// @brief The budget, for a caller that needs to debit a request this
	///        gateway did not build - a depth resync, say.
	[[nodiscard]] venue::weight_budget &budget() noexcept { return budget_; }

private:
	/// Whether this session has placed as many orders as it may. A replacement
	/// counts: the venue sees a new order, and a quoter repricing in a loop is
	/// exactly what the cap is for.
	[[nodiscard]] bool is_order_cap_reached() const noexcept {
		return limits_.max_orders != 0 &&
			   stats_.placed + stats_.replaced >= limits_.max_orders;
	}

	/**
	 * Is @p order worth less than the venue will accept?
	 *
	 * The refusal that saves the most for the least: a size can sit exactly on
	 * the tick grid and exactly on the lot grid and still be refused with
	 * @c -1013, because those filters constrain the *increments* and this one
	 * constrains the product. One step of BTCUSDT is under a dollar. Answering
	 * it here costs a multiply; letting the venue answer it costs a round trip,
	 * a rate-limit weight, and an order the engine believes is working.
	 *
	 * A market order is never refused on this ground - it carries no price, so
	 * there is no product to take, and the venue checks it against the book we
	 * do not have. That is the venue's answer to give.
	 */
	[[nodiscard]] bool
	is_below_notional(const venue::outbound_order &order) const noexcept {
		if (limits_.min_notional_scaled <= 0) return false;
		if (order.price_scaled <= 0) return false;
		return order.price_scaled * order.qty_scaled <
			   limits_.min_notional_scaled;
	}

	/// Count the refusal and report it. Every decline goes through here so the
	/// counter cannot drift from the answers actually given.
	[[nodiscard]] std::unexpected<gateway_refusal>
	decline(gateway_refusal why) noexcept {
		++stats_.refused;
		++stats_.refused_by[static_cast<std::size_t>(why)];
		return std::unexpected(why);
	}

	/// Adopt the count in @p name, if the response carried a readable one.
	static void adopt(std::span<const transport::rest::header> headers,
					  std::string_view name, venue::weight_budget &into,
					  time_point now) {
		const auto raw = transport::rest::find_header(headers, name);
		if (!raw) return;
		if (const auto used = Encoder::parse_used(*raw))
			into.reconcile(*used, now);
	}

	/// Turn an encoded venue request into a transport one, having first
	/// checked there is budget for it - weight always, and the order counts
	/// when @p is_new_order.
	template <typename Encoded>
	[[nodiscard]] std::expected<outbound_request, gateway_refusal>
	build(Encoded &&encoded, int weight, transport::rest::method verb,
		  time_point now, std::uint64_t &counter, order_id_t id,
		  request_kind kind, bool is_new_order = false) {
		if (!encoded) return decline(gateway_refusal::not_expressible);
		if (budget_.remaining(now) - limits_.weight_reserve < weight)
			return decline(gateway_refusal::rate_limited);
		if (is_new_order &&
			(!orders_10s_.can_spend(1, now) || !orders_1d_.can_spend(1, now)))
			return decline(gateway_refusal::order_rate_limited);

		if (is_new_order) {
			orders_10s_.spend(1, now);
			orders_1d_.spend(1, now);
		}
		budget_.spend(weight, now);
		stats_.weight_spent += static_cast<std::uint64_t>(weight);
		++counter;

		return outbound_request{
			.host = encoded->endpoint.host,
			.request =
				transport::rest::request{
					.verb    = verb,
					.target  = encoded->endpoint.target,
					.headers = {transport::rest::header{
						.name  = std::string{Encoder::API_KEY_HEADER},
						.value = encoded->api_key}}},
			.weight   = weight,
			.order_id = id,
			.kind     = kind};
	}

	venue::credentials creds_;
	venue::environment env_;
	gateway_limits limits_;
	risk::hooks::system::circuit_breaker *breaker_;
	venue::weight_budget budget_{};

	/// @brief The venue's per-account order counts. @see gateway_limits
	venue::weight_budget orders_10s_;
	venue::weight_budget orders_1d_;

	gateway_stats stats_{};
};

/// @brief The gateway this tree sends through: Binance spot.
using venue_gateway = basic_venue_gateway<venue::binance::encoder>;

} // namespace exchange::session
