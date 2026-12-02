#pragma once
// The Binance -> venue-neutral adapter: where `U`, `u`, `lastUpdateId` and
// milliseconds stop being anyone else's problem.
//
// This is the only place that knows how Binance spells the things
// normalised.hpp names generically. Everything downstream - sequencing, gap
// detection, reconstruction - takes the neutral types, so a second venue is a
// second file like this one and no change anywhere else.
// @see
// https://developers.binance.com/docs/binance-spot-api-docs/web-socket-streams

#include "binance_trade.hpp"
#include "foundation/util/inclusive_range.hpp"
#include "depth_parser.hpp"
#include "depth_snapshot.hpp"
#include "depth_update.hpp"
#include "depth_update_meta.hpp"
#include "fwd.hpp"
#include "market_data/book_snapshot.hpp"
#include "market_data/depth_event.hpp"
#include "market_data/trade_print.hpp"
#include "market_data_export.hpp" // MARKET_DATA_EXPORT (generated)
#include "price_level.hpp"

namespace exchange::market_data::binance {

/**
 * @brief The sequence range a diff event covers: Binance's @c U and @c u.
 *
 * The cheap half of normalisation, and the only half the sequencer needs - so
 * a caller decoding straight into a book with @c depth_parser::apply_update can
 * still gap-check the frame from the @c depth_update_meta it gets back, without
 * materialising a @c depth_event.
 * @param meta The bookkeeping fields of a decoded @c depthUpdate.
 * @return The inclusive range @c [U, u].
 */
[[nodiscard]] MARKET_DATA_EXPORT foundation::util::inclusive_range<sequence_t>
sequence_of(const depth_update_meta &meta) noexcept;

/// @copydoc sequence_of(const depth_update_meta &)
[[nodiscard]] MARKET_DATA_EXPORT foundation::util::inclusive_range<sequence_t>
sequence_of(const depth_update &update) noexcept;

/**
 * @brief Normalise a decoded @c depthUpdate into a venue-neutral event.
 *
 * Maps @c U / @c u onto @ref foundation::util::inclusive_range, converts @c E from
 * milliseconds to the neutral nanosecond epoch, and copies the already-scaled
 * levels across.
 * @param update The decoded diff event.
 * @return The neutral event, ready for @c depth_sequencer / @c
 *         depth_reconstructor.
 * @note The level copy is the price of retaining an event across the sequencing
 *       decision, which is unavoidable while a snapshot is outstanding: the
 *       frame's buffer is long gone by the time the event is replayed. On the
 *       steady in-sequence path, prefer @c depth_parser::apply_update with @c
 *       sequence_of - no event is retained there, so none needs building.
 */
[[nodiscard]] MARKET_DATA_EXPORT depth_event
normalise(const depth_update &update);

/**
 * @brief Normalise a decoded @c depthUpdate, taking its levels rather than
 *        copying them.
 *
 * The copy the overload above documents as unavoidable is only unavoidable when
 * the decoded event is still wanted afterwards. A decoder feeding a @ref
 * depth_feed does not want it - the frame exists to become a @c depth_event and
 * nothing else - so its vectors can simply be moved across. That is free rather
 * than merely cheap, and free for a structural reason: @c PriceLevel is an
 * alias of @c book_level, so the two vectors are the same type and there is
 * nothing to convert. @see the note on @c to_levels in normalise.cpp.
 * @param update The decoded diff event; its level vectors are left empty.
 * @return The neutral event.
 */
[[nodiscard]] MARKET_DATA_EXPORT depth_event normalise(depth_update &&update);

/**
 * @brief Normalise a decoded REST depth payload into a neutral snapshot.
 *
 * @c lastUpdateId becomes @c book_snapshot::sequence - the last id the snapshot
 * already includes, so the first diff applied on top must cover it plus one.
 * Binance has no event time on this payload, so @c event_time stays zero.
 * @param snapshot The decoded @c /api/v3/depth payload.
 * @return The neutral snapshot, ready to seed a book.
 */
[[nodiscard]] MARKET_DATA_EXPORT book_snapshot
normalise(const depth_snapshot &snapshot);

/// @brief Normalise a decoded REST depth payload, taking its levels rather than
///        copying them. @see normalise(depth_update &&) for why this is free.
/// @param snapshot The decoded payload; its level vectors are left empty.
/// @return The neutral snapshot.
[[nodiscard]] MARKET_DATA_EXPORT book_snapshot
normalise(depth_snapshot &&snapshot);

/**
 * @brief Normalise a decoded @c trade frame into a venue-neutral print.
 *
 * Three conversions, one of which is the only interesting line in this file.
 * The trade id becomes a @c sequence_t through the same checked narrowing the
 * diff path uses; @c T becomes nanoseconds since the epoch; and the venue's
 * @c m flag becomes an aggressor side.
 *
 * @par The sign convention, stated once
 * Binance publishes "was the buyer the maker?", which is a fact about the
 * *resting* order. @c trade_print::aggressor is a fact about the *taking* one,
 * and the two are opposites. So @c m == true - the maker was a bid - means the
 * taker sold, and the print is @c side_t::ask. Getting this backwards produces
 * a tape whose every print is on the wrong side, which no type checks and no
 * total reveals: order-flow imbalance simply comes out negated. It is
 * converted here, exactly once, so there is one place to be right.
 *
 * @param trade The decoded print.
 * @return The neutral print, with no ingress stamp - whoever received the bytes
 *         owns that and sets it afterwards. @see trade_frame_decoder::decode
 */
[[nodiscard]] MARKET_DATA_EXPORT trade_print
normalise(const trade_message &trade);

} // namespace exchange::market_data::binance
