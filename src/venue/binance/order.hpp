#pragma once
// Binance's spelling of an order, and of withdrawing one.
//
// The Adapter proper: our vocabulary in, the venue's query string out, signed.
// Nothing here opens a socket - it produces the {endpoint, request} pair that
// `session/` hands to transport, which is the same contract every other
// endpoint builder in the tree follows.
//
// @see
// https://developers.binance.com/docs/binance-spot-api-docs/rest-api/trading-endpoints

#include "venue/binance/api_error.hpp"
#include "venue/credentials.hpp"
#include "venue/environment.hpp"
#include "venue/execution_report.hpp"
#include "venue/http_endpoint.hpp"
#include "venue/outbound_cancel.hpp"
#include "venue/outbound_order.hpp"
#include "venue/outbound_replace.hpp"
#include "foundation/config.hpp"

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace exchange::venue::binance {

/// @brief Rate-limit weight of one order placement or cancellation.
inline constexpr int ORDER_WEIGHT = 1;

/// @brief Rate-limit weight of one open-orders query for a single symbol.
inline constexpr int OPEN_ORDERS_WEIGHT = 6;

/// @brief Rate-limit weight of one account read.
inline constexpr int ACCOUNT_WEIGHT = 20;

/// @brief Rate-limit weight of one trade-history read.
inline constexpr int MY_TRADES_WEIGHT = 20;

/// @brief Rate-limit weight of one order lookup.
inline constexpr int QUERY_ORDER_WEIGHT = 4;

/**
 * @brief How long after @c timestamp the venue will still accept a request.
 *
 * Binance refuses anything whose @c timestamp is more than @c recvWindow
 * milliseconds old, which is the replay defence: a signed request captured off
 * the wire stops being usable almost immediately. 5000 is the venue's own
 * default and its documented maximum is 60000; larger is not safer.
 */
inline constexpr std::int64_t RECV_WINDOW_MS = 5000;

/// @brief A request that is ready to send: where it goes, and what it says.
///
/// @note @c signed_request::request carries the API key in a header and the
///       signature in the target's query string. Do not log either whole - the
///       @c http_endpoint formatter prints the target verbatim and is for
///       unsigned endpoints only.
struct signed_request {
	http_endpoint endpoint{};

	/// @brief The @c X-MBX-APIKEY header value. Held separately from the
	///        endpoint so a caller assembles the transport request itself and
	///        this module keeps no transport edge.
	std::string api_key{};

	/// @brief Rate-limit weight to debit before sending. @see weight_budget
	int weight = 0;
};

/**
 * @brief Why an order could not be turned into a request.
 *
 * Encoding failures, not venue refusals - a venue refusal arrives as an
 * @c api_error in a response body. These are the ones caught before anything
 * is sent, which is where they are cheapest.
 */
enum class encode_error : std::uint8_t {
	no_credentials,   ///< key or secret missing @see credentials::is_complete
	no_symbol,        ///< the listing was not named
	no_client_id,     ///< nothing to reconcile the order back to
	bad_quantity,     ///< non-positive size
	bad_price,        ///< a limit order with a non-positive price
	unsupported_type, ///< STOP - nothing here watches a trigger
	unsupported_tif,  ///< ALL_OR_NONE has no venue equivalent
};

/// @brief One line naming @p why, for a log or a reject reason.
[[nodiscard]] EXCHANGE_EXPORT std::string_view describe(encode_error why) noexcept;

/**
 * @brief Encode @p order as a signed @c POST @c /api/v3/order.
 *
 * @param order What to send. Prices and sizes are already scaled.
 * @param creds The API credential; both halves must be present.
 * @param timestamp_ms Wall-clock milliseconds since the Unix epoch. Passed in
 *        rather than read here so the encoding is a pure function and its
 *        signature is reproducible in a test.
 * @param env Which deployment. @see host_for
 * @return The request, or why it could not be built.
 *
 * @note The parameters are appended in a fixed order and the signature is
 *       computed over the finished query, because what is signed and what is
 *       sent have to be identical byte for byte. Do not reorder them.
 */
[[nodiscard]] EXCHANGE_EXPORT std::expected<signed_request, encode_error>
place_order(const outbound_order &order, const credentials &creds,
			std::int64_t timestamp_ms, environment env = environment::testnet);

/**
 * @brief Encode @p cancel as a signed @c DELETE @c /api/v3/order.
 * @see place_order for the parameters and the ordering rule.
 */
[[nodiscard]] EXCHANGE_EXPORT std::expected<signed_request, encode_error>
cancel_order(const outbound_cancel &cancel, const credentials &creds,
			 std::int64_t timestamp_ms, environment env = environment::testnet);

/**
 * @brief Encode @p replace as a signed @c POST @c /api/v3/order/cancelReplace.
 *
 * Sent with @c cancelReplaceMode=STOP_ON_FAILURE, and that choice is the safety
 * of the whole amendment path: if the withdrawal fails the replacement is never
 * attempted, so a reprice can never leave two of our orders working where one
 * was. The other mode places the new order regardless, which against an order
 * that has just filled is a second position nobody asked for.
 *
 * @see place_order for the parameters and the ordering rule, and
 *      classify_replace_failure for reading a refusal.
 */
[[nodiscard]] EXCHANGE_EXPORT std::expected<signed_request, encode_error>
cancel_replace_order(const outbound_replace &replace, const credentials &creds,
					 std::int64_t timestamp_ms,
					 environment env = environment::testnet);

/**
 * @brief What a refused cancel-replace left behind.
 *
 * Unlike every other refusal, this one is not "nothing happened": the request
 * is two operations and either can be the one that failed. Measured against
 * testnet, the three answers are:
 */
enum class replace_failure : std::uint8_t {
	/// A plain error envelope, or @c -2022 with the cancel refused for any
	/// reason but an unknown order. Both venue orders are as they were - the
	/// venue checks the new order's filters *before* cancelling, so a
	/// @c PERCENT_PRICE refusal arrives here with the old order still working.
	unchanged,

	/// @c -2022 whose cancel was answered @c -2011: the order being replaced
	/// was not working - it filled or was withdrawn before the request landed.
	order_gone,

	/// @c -2021: the old order was withdrawn and the new one refused. Nothing
	/// of this engine order is working at the venue any more.
	withdrawn,
};

/// @brief Read @p body - a refused cancel-replace's - as a @c replace_failure.
/// @note Anything unreadable is @c unchanged, the reading that keeps the old
///       order's cancel addressed to an order that may still be working.
[[nodiscard]] EXCHANGE_EXPORT replace_failure
classify_replace_failure(std::string_view body) noexcept;

/// @brief The cancel-replace's own error codes. @see replace_failure
inline constexpr int REPLACE_PARTIALLY_FAILED = -2021;
inline constexpr int REPLACE_FAILED           = -2022;

/**
 * @brief Encode a signed @c GET @c /api/v3/openOrders for one listing.
 *
 * The reconciliation read: what the venue believes is working, which is the
 * only way to find out what an unanswered placement actually did. @see
 * may_resend, which is why that question has to be askable.
 */
[[nodiscard]] EXCHANGE_EXPORT std::expected<signed_request, encode_error>
open_orders(std::string_view symbol, const credentials &creds,
			std::int64_t timestamp_ms, environment env = environment::testnet);

/**
 * @brief The client order ids in an @c openOrders response.
 *
 * @return The ids, possibly none - or nothing at all if @p json is not an
 *         array of orders. The two must stay distinct: a reconciliation that
 *         read an unreadable body as "no orders open" would conclude every
 *         order it believes working is gone.
 */
[[nodiscard]] EXCHANGE_EXPORT std::optional<std::vector<std::string>>
parse_open_order_ids(std::string_view json);

/**
 * @brief Encode a signed @c GET @c /api/v3/account, non-zero balances only.
 *
 * What the account can actually pay for. Read once at startup by @c serve, so
 * a run on an account with none of the base asset says so before it spends
 * its order allowance on sells the venue refuses with @c -2010.
 */
[[nodiscard]] EXCHANGE_EXPORT std::expected<signed_request, encode_error>
account_info(const credentials &creds, std::int64_t timestamp_ms,
			 environment env = environment::testnet);

/// @brief One asset's balance, as the venue spells it.
struct asset_balance {
	std::string asset{}; ///< e.g. @c SOL
	std::string free{};  ///< available, as decimal text, e.g. @c "0.04990000"
};

/// @brief The balances in an @c /api/v3/account response, or nothing if it is
///        not one. An asset absent from the list holds nothing.
[[nodiscard]] EXCHANGE_EXPORT std::optional<std::vector<asset_balance>>
parse_free_balances(std::string_view json);

/// @brief The price in a @c /api/v3/ticker/price response, as decimal text.
[[nodiscard]] EXCHANGE_EXPORT std::optional<std::string>
parse_ticker_price(std::string_view json);

/**
 * @brief Encode a signed @c GET @c /api/v3/myTrades of @p symbol's trades with
 *        an id of at least @p from_id.
 *
 * How `serve` finds the fills its account stream never delivered: the ones
 * that land between the exit withdrawal and the venue applying it, after the
 * stream has stopped, and the ones that land while the stream is down.
 *
 * @param from_id The first trade id wanted; negative asks by @p start_ms
 *        instead, for a session that has not yet booked a trade to count from.
 * @see app/commands/serve.cpp, live_session::on_trade_history
 */
[[nodiscard]] EXCHANGE_EXPORT std::expected<signed_request, encode_error>
my_trades(std::string_view symbol, std::int64_t from_id,
		  const credentials &creds, std::int64_t timestamp_ms,
		  environment env = environment::testnet, std::int64_t start_ms = 0);

/// @brief One of our executions, as the trade history spells it.
struct venue_trade {
	std::int64_t id       = 0; ///< the venue's trade id, as reports carry it
	std::int64_t order_id = 0; ///< the venue's order id
	bool is_buyer         = false;
	bool is_maker         = false;
	std::string price{};       ///< decimal text
	std::string qty{};         ///< decimal text
	std::string commission{};  ///< decimal text
	std::string commission_asset{}; ///< e.g. @c SOL
	std::int64_t time_ms = 0;       ///< when it executed
};

/// @brief The trades in a @c /api/v3/myTrades response, or nothing if it is
///        not one.
[[nodiscard]] EXCHANGE_EXPORT std::optional<std::vector<venue_trade>>
parse_my_trades(std::string_view json);

/**
 * @brief @p trade as the venue-neutral report the account stream would have
 *        delivered for it.
 *
 * The adapter half of fill recovery: a session books a recovered trade exactly
 * as it books a reported fill, and only this function knows the history is
 * Binance's. Decimal text is read at the listing's scales; a field that does
 * not parse reads as zero, which @c execution_report::has_fill then refuses.
 */
[[nodiscard]] EXCHANGE_EXPORT execution_report
to_execution_report(const venue_trade &trade, int price_scale, int qty_scale);

/// @brief Encode a signed @c GET @c /api/v3/order looking @p order_id up.
[[nodiscard]] EXCHANGE_EXPORT std::expected<signed_request, encode_error>
query_order(std::string_view symbol, std::int64_t order_id,
			const credentials &creds, std::int64_t timestamp_ms,
			environment env = environment::testnet);

/// @brief The client order id in a @c /api/v3/order response, or nothing.
[[nodiscard]] EXCHANGE_EXPORT std::optional<std::string>
parse_order_client_id(std::string_view json);

} // namespace exchange::venue::binance
