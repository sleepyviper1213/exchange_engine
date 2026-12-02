#include "recover.hpp"

#include "foundation/chrono/wall.hpp"
#include "foundation/logging.hpp"
#include "foundation/persistence/event_store.hpp"
#include "foundation/persistence/format.hpp" // IWYU pragma: keep - fmt::formatter<manifest>
#include "foundation/persistence/replay.hpp"
#include "event/journal_record.hpp"
#include "event/lifecycle/lifecycle.hpp"
#include "execution.hpp"
#include "format.hpp" // IWYU pragma: keep - fmt::formatter<order_book>, <startup>, <shutdown>, <recovery>
#include "symbol.hpp"

#include <fmt/std.h> // IWYU pragma: keep - fmt::formatter<std::filesystem::path>
#include <spdlog/spdlog.h>

#include <cstdint>
#include <cstdlib>
#include <expected>
#include <optional>
#include <vector>

using namespace exchange::engine;
using namespace exchange::engine::orders;

namespace exchange::app {
namespace {

namespace lifecycle   = event::lifecycle;
namespace persistence = foundation::persistence;

using journalled_store = persistence::event_store<event::journal_record>;

/**
 * @brief The two listings this command carries. Fixed rather than
 * 		  configurable: the subject is the store, and a second listing
 *		  is here only to prove a snapshot spans them.
 */
constexpr symbol_id_t LEFT  = 1;
constexpr symbol_id_t RIGHT = 2;

/// @brief Drain until nothing is queued, so the ring has room again.
std::uint64_t drain_fully(execution::engine_partition<1024> &partition) {
	std::uint64_t applied = 0;
	for (;;) {
		const std::size_t n = partition.drain();
		if (!partition.flush()) {
			spdlog::error("the journal could not be made durable; nothing from "
						  "this batch was published");
			return applied;
		}
		if (n == 0) return applied;
		applied += n;
	}
}

/**
 * @brief Orders that rest and stay rested, so state survives to the next run.
 *
 * Deliberately not the self-cancelling flow `demo` uses. That one is built so
 * the book returns to empty, which is right for a throughput figure and useless
 * here - a store whose recovered book is always empty demonstrates nothing.
 * These sit far from the touch on both sides and never cross.
 *
 * @param first_id Where to start numbering. Taken from the journal's length by
 * the caller, because a recovered session continues the previous one's id space
 *        and reusing an id is the duplicate the book rejects.
 */
std::vector<event::command> resting_flow(order_id_t first_id,
										 std::uint64_t count) {
	std::vector<event::command> flow;
	flow.reserve(count);
	for (std::uint64_t i = 0; i < count; ++i) {
		const order_id_t id = first_id + i;
		const bool is_bid   = (i % 2) == 0;
		const auto symbol   = (i % 4) < 2 ? LEFT : RIGHT;
		// Bids well below asks, and stepping away from the touch, so nothing
		// crosses however many runs accumulate.
		const price_t price = at_tick(
			static_cast<price_t::rep>(is_bid ? 1000 - (i % 8) : 2000 + (i % 8)));
		flow.push_back(event::command::place(
			order{.id        = id,
				  .symbol_id = symbol,
				  .side      = is_bid ? side_t::bid : side_t::ask,
				  .price     = price,
				  .qty = static_cast<quantity_t::rep>(1 + (i % 5)) * units::lot}));
	}
	return flow;
}

/**
 * @brief Load the snapshot the manifest names, if it names one.
 * @return Orders restored, or nothing on failure (already logged).
 */
std::optional<std::uint64_t>
restore_books(journalled_store &store,
			  execution::engine_partition<1024> &partition) {
	const persistence::manifest &at = store.checkpoint();
	if (at.snapshot_id == 0) return 0l;

	const auto loaded =
		execution::load_snapshot_reporting(partition.books(),
										   store.snapshot_path(at.snapshot_id));
	if (!loaded) {
		spdlog::error("snapshot load failed: {}", loaded.error());
		return std::nullopt;
	}
	// Skipped records mean the snapshot and this command's listings disagree -
	// the same class of fault `misrouted` reports on the command path.
	if (loaded->skipped != 0)
		spdlog::warn("{} snapshot records named a listing this partition does "
					 "not carry; they were not restored",
					 loaded->skipped);
	return loaded->restored;
}

/**
 * @brief Replay every journal record the checkpoint does not already cover.
 * @return Records applied, or nothing on failure (already logged).
 */
std::expected<std::uint64_t, std::string>
replay_tail(journalled_store &store,
			execution::engine_partition<1024> &partition) {
	std::uint64_t next     = store.checkpoint().sequence;
	const std::uint64_t at = next;

	for (;;) {
		// submit refuses when the ring is full, which during a replay is the
		// normal case rather than an error - the disk is faster than the
		// consumer. `step->next` is where to carry on from; re-reading from
		// `at` would apply the accepted prefix twice, and a second PLACE of a
		// live id is DUPLICATE_ORDER_ID.
		const auto step =
			persistence::replay(store.journal(),
								next,
								[&](const event::journal_record &record) {
									// Decoded here rather than inside the log,
									// because a record that is not a command is
									// a different failure from a record that
									// could not be read: the framing was intact
									// and the checksum matched, so the bytes
									// are what was written - they just are not
									// something this build can apply. Refusing
									// stops the replay at a known offset, which
									// is the same shape a full queue produces.
									const auto cmd = event::decode(record);
									if (!cmd) return false;
									return partition.submit(*cmd);
								});
		// A refusal is the queue and is handled by draining; an error is the
		// journal, and no amount of draining makes the next read succeed. They
		// arrive separately for exactly that reason - treating a failed read as
		// a refusal is how this loop would spin forever.
		if (!step) return std::unexpected(step.error());
		next = step->next;
		(void)drain_fully(partition);
		if (partition.is_journal_faulted())
			return std::unexpected(
				"the replay could not be journalled durably; the partition has "
				"stopped");
		if (step->complete) break;
	}
	return next - at;
}

} // namespace

int cmd_recover(const recover_settings &settings) {
	auto store = journalled_store::open(settings.store);
	if (!store) {
		spdlog::error("cannot open store: {}", store.error());
		return EXIT_FAILURE;
	}

	const persistence::manifest opening = store->checkpoint();
	spdlog::info("store {} - journal {} records, {}",
				 store->root(),
				 store->journal().count(),
				 opening);

	execution::engine_partition<1024> partition(nullptr);
	partition.listing(LEFT);
	partition.listing(RIGHT);

	// --- recovery, in the order docs/recovery.md sets out -------------------
	// Listings first (done), then the snapshot, then the journal tail. The
	// journal is deliberately not attached until all of that is finished:
	// re-journalling a replay would append the whole history to itself on every
	// restart.
	const auto restored = restore_books(*store, partition);
	if (!restored) return EXIT_FAILURE;
	const auto replayed = replay_tail(*store, partition);
	if (!replayed) {
		spdlog::error("recovery stopped: {}", replayed.error());
		return EXIT_FAILURE;
	}

	const bool inherited = *restored != 0 || *replayed != 0;
	const auto opened_at = foundation::chrono::wall_now();
	const lifecycle::startup opened{
		.session   = lifecycle::session_of(opened_at),
		.timestamp = opened_at,
		.mode      = inherited ? lifecycle::start_mode::RECOVERED
							   : lifecycle::start_mode::COLD};
	spdlog::info("{}", opened);

	if (inherited) {
		// Which sources actually contributed, rather than which were available:
		// a bare JOURNAL is the case worth alerting on, because it means the
		// venue replayed from nothing and has lost its checkpoints.
		lifecycle::recovery_modes source;
		if (*restored != 0)
			source.set(
				lifecycle::recovery_modes{lifecycle::recovery_mode::SNAPSHOT});
		if (*replayed != 0)
			source.set(
				lifecycle::recovery_modes{lifecycle::recovery_mode::JOURNAL});
		const lifecycle::recovery rebuilt{.session        = opened.session,
										  .recovered_from = opening.session,
										  .timestamp = foundation::chrono::wall_now(),
										  .source    = source,
										  .entries_replayed = *replayed,
										  .orders_restored  = *restored};
		spdlog::info("{}", rebuilt);
		if (!is_well_formed(rebuilt))
			spdlog::warn(
				"the recovery record is not well formed - the previous "
				"session left no id to continue from");
	}

	// --- steady state -------------------------------------------------------
	std::uint64_t applied = *replayed;
	if (!settings.recover_only && settings.orders != 0) {
		partition.attach_journal(&store->journal());
		// Numbering continues past everything the journal already holds,
		// because a recovered session inherits the previous one's live ids.
		const auto first =
			static_cast<order_id_t>(store->journal().count() + 1);
		const auto flow = resting_flow(first, settings.orders);
		// The retry is bounded by the fault, not just by the queue. A partition
		// that has lost its journal stops draining on purpose - which is what
		// back-pressures the producer - so a loop that only ever waited for
		// room would wait for room that is never coming.
		for (const event::command &cmd : flow) {
			while (!partition.submit(cmd)) {
				applied += drain_fully(partition);
				if (partition.is_journal_faulted()) break;
			}
			if (partition.is_journal_faulted()) break;
		}
		applied += drain_fully(partition);
		if (partition.is_journal_faulted()) {
			spdlog::error("{} journal failures; the partition stopped and this "
						  "run's output was withheld rather than published "
						  "undurably",
						  partition.journal_failures());
			return EXIT_FAILURE;
		}
		spdlog::info("added {} resting orders from id {}",
					 settings.orders,
					 first);
	}

	// --- checkpoint ---------------------------------------------------------
	if (settings.checkpoint) {
		// Count, write, sync, then commit - and commit refuses an id with no
		// file behind it, so a crash between the two leaves the previous
		// checkpoint current and this snapshot orphaned rather than
		// half-adopted.
		//
		// The count is read *before* the snapshot, and that ordering is the
		// whole contract: it is the point in the log the books being written
		// out correspond to. Reading it afterwards would claim any record
		// journalled in between as already covered, and recovery would skip
		// exactly the commands the snapshot does not contain.
		const std::uint64_t id      = store->next_snapshot_id();
		const std::uint64_t covered = store->journal().count();
		const auto written = execution::save_snapshot(partition.books(),
													  store->snapshot_path(id));
		if (!written) {
			spdlog::error("snapshot write failed: {}", written.error());
			return EXIT_FAILURE;
		}
		if (const auto committed = store->commit(id, covered, opened.session);
			!committed) {
			spdlog::error("checkpoint commit failed: {}", committed.error());
			return EXIT_FAILURE;
		}
		spdlog::info("checkpoint {} covers {} journal records ({} orders)",
					 id,
					 store->checkpoint().sequence,
					 *written);
	}

	spdlog::info("{}",
				 lifecycle::shutdown{.session   = opened.session,
									 .timestamp = foundation::chrono::wall_now(),
									 .reason    = lifecycle::stop_reason::CLEAN,
									 .commands_applied = applied,
									 .events_published = 0});

	// The result, on stdout: the books as they will be found next run.
	fmt::println(
		"listing {}: {}\nlisting {}: {}\njournal {} records, checkpoint at {}",
		LEFT,
		*partition.book(LEFT),
		RIGHT,
		*partition.book(RIGHT),
		store->journal().count(),
		store->checkpoint().sequence);
	return EXIT_SUCCESS;
}

} // namespace exchange::app
