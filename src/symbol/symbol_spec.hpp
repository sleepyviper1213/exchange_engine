#pragma once

#include "foundation/util/attributes.hpp"
#include "fwd.hpp"
#include "orders/reject_reason.hpp"
#include "orders/types.hpp"
#include "symbol_export.hpp" // SYMBOL_EXPORT (generated)

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

namespace exchange::engine {

/**
 * @brief One listing's trading conventions: the decimal grid a client quotes
 *        on, and the integer grid the engine matches on.
 *
 * Analogous to order_book-core's `Coresymbol_specification` and to the
 * `tickSize / sizeIncrement / referencePrice` triple on Emporia's
 * `ListingDetails`. Its job is to be the *only* place decimals turn into
 * integers, and to refuse rather than round when they do not line up.
 *
 * @par Three number systems, and why they are all here
 * - **Decimal text** - what a client sends: @c "153.45". Has a scale (how many
 *   fractional digits the venue publishes) but no notion of a tick.
 * - **Scaled integer** - the text times 10^scale: @c 15345 at scale 2. This is
 *   what @c market_data stores, and what @c parse_fixed_point produces.
 * - **Ticks and lots** - the scaled value divided by the increment. This is
 *   what @c price_t and @c quantity_t mean inside the book. Prices compare and
 *   sort as plain integers here, and the tick grid is what makes an array-
 *   indexed book possible at all.
 *
 * A tick size of 0.05 at scale 2 is @c tick_scaled == 5, so @c "153.45" is 3069
 * ticks and @c "153.47" is not on the grid and is refused. Emporia spells the
 * same rule `value.divide(increment, 0, RoundingMode.UNNECESSARY)` - the
 * division that throws instead of rounding. That is the single best idea in
 * their tree and it is the whole point of this class.
 *
 * @par Rejecting is the feature
 * A venue that rounds a misaligned price has silently changed a client's order
 * to a different one, and the client finds out from a fill at a price it never
 * asked for. Every conversion here returns @c std::expected and names the
 * reason it failed, so the failure reaches the client as a REJECTED outcome
 * with `PRICE_NOT_ON_TICK` rather than as a surprise execution.
 *
 * @note Immutable after construction, and cheap to copy - a book manager holds
 *       one per listing and hands out const references. Reference data changes
 *       between sessions, not between orders.
 */
class symbol_spec {
public:
	/// @brief Basis points: 1/100th of a percent, the unit venues state price
	///        bands in. 2000 bps is ±20%.
	static constexpr std::int64_t BPS_DENOMINATOR = 10000;

	/// @brief A @c collar_bps meaning "no price band" - every price on the tick
	///        grid is admissible, and @c collar_span() is not meaningful.
	static constexpr std::int64_t NO_COLLAR = 0;

	/**
	 * @brief Build a listing's spec from the venue's published conventions.
	 *
	 * @param id Dense symbol identifier.
	 * @param symbol Display name, e.g. @c "BTCUSDT". Copied.
	 * @param price_scale Fractional digits in the venue's price strings.
	 * @param qty_scale Fractional digits in the venue's quantity strings.
	 * @param tick_scaled Tick size in 10^-price_scale units. Must be positive:
	 *        a tick of 0.01 at @p price_scale 2 is 1, at scale 8 it is
	 * 1'000'000.
	 * @param lot_scaled Lot size in 10^-qty_scale units. Must be positive.
	 * @param reference_scaled Reference price in 10^-price_scale units - the
	 *        previous close or a session anchor, which the collar is measured
	 *        around. Must be positive and on the tick grid.
	 * @param collar_bps Half-width of the price band in basis points, or
	 *        @c NO_COLLAR. A band of 2000 admits [0.8x, 1.2x] of the reference.
	 *
	 * @warning Preconditions are assertions, not rejections. Reference data
	 *          arrives from an operator or a static-data service, not from a
	 *          client, so a malformed listing is a deployment bug that should
	 *          fail loudly at startup rather than reject orders all session.
	 */
	SYMBOL_EXPORT symbol_spec(symbol_id_t id, std::string_view symbol,
							  int price_scale, int qty_scale,
							  scaled_price_delta_t tick_scaled,
							  scaled_qty_t lot_scaled,
							  scaled_price_t reference_scaled,
							  std::int64_t collar_bps = NO_COLLAR);

	[[nodiscard]] SYMBOL_EXPORT symbol_id_t id() const noexcept;

	[[nodiscard]] SYMBOL_EXPORT std::string_view
	symbol() const noexcept EXCHANGE_LIFETIMEBOUND;

	[[nodiscard]] SYMBOL_EXPORT int price_scale() const noexcept;

	[[nodiscard]] SYMBOL_EXPORT int qty_scale() const noexcept;

	[[nodiscard]] SYMBOL_EXPORT scaled_price_delta_t
	tick_scaled() const noexcept;

	[[nodiscard]] SYMBOL_EXPORT scaled_qty_t lot_scaled() const noexcept;

	// --- decimal in -------------------------------------------------------

	/**
	 * @brief Convert a scaled price to ticks, refusing anything off the grid.
	 * @param price Price in 10^-price_scale units.
	 * @return The tick count, or @c PRICE_NOT_ON_TICK when @p price is not an
	 *         exact multiple of the tick, or @c MALFORMED_DECIMAL when it is
	 *         not positive.
	 */
	[[nodiscard]] SYMBOL_EXPORT std::expected<price_t, reject_reason>
	price_from_scaled(scaled_price_t price) const noexcept;

	/// @brief The same for quantities, in lots. @c QUANTITY_NOT_ON_LOT off
	/// grid.
	[[nodiscard]] SYMBOL_EXPORT std::expected<quantity_t, reject_reason>
	quantity_from_scaled(scaled_qty_t qty) const noexcept;

	/**
	 * @brief A scaled *aggregate* in whole lots, rounded down.
	 *
	 * The truncating sibling of @c quantity_from_scaled, for a venue size used
	 * as a bound rather than as an order: a level's depth, or the print volume
	 * that backs a fill. A partial lot there is evidence for less than a lot,
	 * so it shrinks to the largest whole number of lots rather than refusing
	 * the level, and a sum across prints can exceed one order's range, which
	 * is why this is a @c volume_t.
	 *
	 * @return Zero for a non-positive @p qty.
	 */
	[[nodiscard]] SYMBOL_EXPORT volume_t
	volume_from_scaled(scaled_qty_t qty) const noexcept;

	/**
	 * @brief Parse decimal text and convert it to ticks in one step.
	 *
	 * The client-facing entry point: @c "153.45" becomes a tick count or a
	 * reason. Rejects text carrying more fractional digits than
	 * @c price_scale rather than truncating it - see @c parse_exact_decimal,
	 * which is where this differs from the market_data parser.
	 */
	[[nodiscard]] SYMBOL_EXPORT std::expected<price_t, reject_reason>
	price_from_text(std::string_view text) const noexcept;

	/// @brief The same for quantity text, in lots.
	[[nodiscard]] SYMBOL_EXPORT std::expected<quantity_t, reject_reason>
	quantity_from_text(std::string_view text) const noexcept;

	// --- decimal out ------------------------------------------------------

	/// @brief Ticks back to a scaled integer, for a report or a market_data
	///        frame. Exact by construction - every tick count has a decimal.
	[[nodiscard]] SYMBOL_EXPORT scaled_price_t
	price_to_scaled(price_t ticks) const noexcept;

	/// @brief Lots back to a scaled integer. @see price_to_scaled
	[[nodiscard]] SYMBOL_EXPORT scaled_qty_t
	quantity_to_scaled(quantity_t lots) const noexcept;

	// --- money --------------------------------------------------------------

	/**
	 * @brief Whether one tick-lot of this listing is a whole number of
	 *        10^-8 USDT, which is what makes @c usdt_from exact.
	 *
	 * True whenever @c price_scale + @c qty_scale is at most @c USDT_SCALE,
	 * which covers every Binance spot filter - SOLUSDT's tick-lot is 1000 of
	 * them, BTCUSDT's is 10 - and for a finer listing whose increments happen
	 * to multiply out onto the grid anyway. A listing that does not convert
	 * exactly has no money value at all, rather than a rounded one.
	 *
	 * @note The spec does not know its quote currency; @c usdt_t assumes USDT.
	 *       Checking the venue's @c quoteAsset is the composition root's job,
	 *       where the reference data arrives. @see venue::binance::symbol_filters
	 */
	[[nodiscard]] SYMBOL_EXPORT bool has_usdt_grid() const noexcept;

	/**
	 * @brief What @p notional tick-lots are worth, exactly.
	 * @return Nothing when the listing has no USDT grid, or when the amount
	 *         would not fit a @c usdt_t.
	 */
	[[nodiscard]] SYMBOL_EXPORT std::optional<usdt_t>
	usdt_from(notional_t notional) const noexcept;

	/**
	 * @brief The tick-lots @p amount is worth, rounded toward zero.
	 *
	 * The way a limit an operator states in money reaches the gate, which
	 * checks tick-lots with a multiply and a compare and no scale factor.
	 * Rounding toward zero means the converted limit is never looser than the
	 * one that was stated: a loss floor trips at the stated loss or a
	 * fraction of a tick-lot before it. @see risk::risk_limits
	 *
	 * @return Nothing when the listing has no USDT grid.
	 */
	[[nodiscard]] SYMBOL_EXPORT std::optional<notional_t>
	notional_within(usdt_t amount) const noexcept;

	// --- the price collar, and the array it sizes -------------------------

	/// @brief Whether this listing has a price band at all.
	[[nodiscard]] SYMBOL_EXPORT bool has_collar() const noexcept;

	/// @brief Lowest admissible price, in ticks. @c 1 when uncollared (a price
	///        of 0 ticks is never a valid order).
	[[nodiscard]] SYMBOL_EXPORT price_t collar_low() const noexcept;

	/// @brief Highest admissible price, in ticks.
	[[nodiscard]] SYMBOL_EXPORT price_t collar_high() const noexcept;

	/// @brief Is @p ticks inside the band?
	[[nodiscard]] SYMBOL_EXPORT bool
	within_collar(price_t ticks) const noexcept;

	/**
	 * @brief How many tick slots the collar spans - the length a price-indexed
	 *        book side would need.
	 *
	 * This is the number that decides whether a flat array book is viable for a
	 * listing, and it is why the collar belongs in the spec rather than in a
	 * risk check bolted on later. A US equity at $50 with a $0.01 tick and a
	 * ±20% band spans 2,000 slots; the same band on a $60,000 instrument with
	 * the same tick spans 2.4 million, which at 40 bytes per level is ~96 MB
	 * per side. One of those is an array and the other is not, and the spec is
	 * what lets you find out before writing the allocator.
	 *
	 * @return Slot count, or 0 when the listing is uncollared and therefore has
	 *         no bounded price domain to index.
	 */
	[[nodiscard]] SYMBOL_EXPORT std::size_t collar_span() const noexcept;

	/// @brief Byte cost of a price-indexed side holding @p level_bytes per
	///        slot - @c collar_span() multiplied out, for the decision above.
	[[nodiscard]] SYMBOL_EXPORT std::size_t
	indexed_side_bytes(std::size_t level_bytes) const noexcept;

	/**
	 * @brief Array index for @p ticks in a side spanning the collar.
	 * @pre @c within_collar(ticks). Callers reach here after validation, which
	 *      is where an out-of-band price is turned into a rejection.
	 */
	[[nodiscard]] SYMBOL_EXPORT std::size_t
	tick_index(price_t ticks) const noexcept;

	/// @brief The inverse of @c tick_index.
	[[nodiscard]] SYMBOL_EXPORT price_t
	price_at_index(std::size_t index) const noexcept;

private:
	symbol_id_t id_;
	std::string symbol_;
	int price_scale_;
	int qty_scale_;
	scaled_price_delta_t tick_scaled_;
	scaled_qty_t lot_scaled_;
	std::int64_t collar_bps_;
	price_t collar_low_;
	price_t collar_high_;
	/// 10^-8 USDT per tick-lot, or 0 when a tick-lot is not a whole number.
	std::int64_t usdt_e8_per_tick_lot_ = 0;
};

/**
 * @brief Parse unsigned decimal text into an integer scaled by 10^@p scale,
 *        refusing any input the scale cannot represent exactly.
 *
 * @par Why this is not core::scaled::parse_fixed_point
 * That one is the per-level hot path of feed decoding: it is SWAR-vectorised,
 * and it **truncates** fractional digits beyond @p scale, because a venue's own
 * frames are already on the venue's grid and the fast path should not pay to
 * re-check that. This one runs once per inbound client order, is scalar, and
 * treats an extra digit as a rejection - a client that sends @c "153.456" to a
 * two-decimal listing must be told, not quietly filled at @c "153.45".
 *
 * Same operation, opposite contracts. Sharing one implementation would mean a
 * mode flag inside the market_data loop, which is the wrong place to put a
 * branch that only the order path needs.
 *
 * @param text Decimal digits with at most one @c '.', optionally @c '+'-signed.
 *             A leading @c '-' is refused: prices and quantities are positive.
 * @param scale Fractional digits to scale by. Must be in [0, 18].
 * @return The scaled integer, or @c MALFORMED_DECIMAL.
 */
[[nodiscard]] SYMBOL_EXPORT std::expected<std::int64_t, reject_reason>
parse_exact_decimal(std::string_view text, int scale) noexcept;

} // namespace exchange::engine
