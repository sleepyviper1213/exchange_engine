# TODO — gaps found by comparing against Emporia

Derived from a read of the [Emporia trading platform](https://github.com/nvxtien/emporia)
(Java/Spring, wraps an LMAX-Disruptor `exchange-core`) against this tree.

The comparison is lopsided by design: Emporia's own matching book
(`fix-market-simulator`) is *worse* than ours — `ArrayList` levels, O(n) linear
insert, cancel-by-id via `stream().filter()` over both sides, `synchronized`
everywhere, `BigDecimal` prices and `double` quantities. Nothing to take there.

What Emporia has and we don't is **everything around the matcher**: a validation
boundary, an order state machine, recovery, and verification. That's what this
list is.

Legend: **[E§n]** = which Emporia lesson the item comes from.

---

## P0 — Correctness gaps that will bite

### 1. Symbol specification + a reject-don't-round validation boundary [E§2] — **done**

*Was: there is no symbol spec anywhere in the tree. No tick size, no lot size,
no price collar, no fee schedule. `place_order` accepts any
`price_t`/`quantity_t` a caller invents.* Both halves have since landed; the fee
schedule has not, and is the one part of the original complaint still open.

Emporia's single best idea is at
`ExchangeCoreExecutionVenueGateway.exactUnits`:

```java
value.divide(increment, 0, RoundingMode.UNNECESSARY).longValueExact();
```

A price that isn't an exact multiple of the tick **throws**. Conversion from
decimal to integer happens exactly once, at the edge, and fails loudly rather
than silently rounding a client's order to a different price.

- [x] [`symbol_spec`](src/symbol/symbol_spec.hpp) — `tick_scaled`,
      `lot_scaled`, `collar_bps` and both scales, owned by `book_manager`
      (see #8). Prices are held in *ticks* and quantities in *lots*, not as
      scaled decimals: `price_from_scaled` / `quantity_from_scaled` are the only
      sanctioned crossing and they range-check rather than truncate.
- [x] [`symbol::validate`](src/symbol/validation.hpp) — the stage between
      parsing and dispatch. Exactly Emporia's `exactUnits` idea with an
      `expected` where they throw: a price off the tick grid is
      `PRICE_NOT_ON_TICK`, a size off the lot grid `QUANTITY_NOT_ON_LOT`, and
      either out of range is its own reason rather than a silent narrowing.
- [ ] **Fee schedule.** Still absent, and `order_book::estimate_sweep` says so
      in its own contract — it charges nothing, so what it reports is the
      price paid and not the cost.
- [x] `docs/architecture.md` lists "Validate — structural checks (positive
      quantity/price, known id)" as matching stage 1. `place_order` has that
      stage (`reject_if_invalid`): positive quantity, a supported order type, a
      supported time-in-force and a free order id, each with its own
      `reject_reason`. Price alignment is checked one layer out, by
      `symbol::validate` against the listing's grid — the book itself holds no
      spec and matches whatever ticks reach it.

### 2. Order state machine and outcome events [E§5] — **built, not verified**

The machine and the event stream are built and tested. The *formal* half is not:
the TLA+ item below is open, so what the cancel/fill race does is pinned by
example rather than proved over every interleaving.

An order's fate used to be unobservable: a FOK that couldn't fill returned
silently, `cancel_order` on an unknown id was a no-op, an IOC remainder was
dropped with no notice, and `trade` was the only output. Emporia models this
explicitly (`OrderStateModel.java`, `OrderLifecycle.tla`) because the
cancel/fill race is the nastiest bug in every exchange.

- [x] [`OrderStatus`](src/orders/order_state.hpp) —
      `NEW, LIVE, PARTIALLY_FILLED, FILLED, CANCELLED, REJECTED` — plus
      `order_state`, which tracks quantity/traded/remaining per order. It lives
      on the pool node ([`resting_order`](src/order_book/detail/resting_order.hpp)),
      so every fill goes through it rather than around it.
- [x] [`order_outcome`](src/orders/outcome.hpp) — ACCEPTED,
      REJECTED(reason), FILL, CANCELLED, CANCEL_REJECTED — batched through
      `MatchingEngine`'s drain alongside trades, with its own sink.
- [x] The KeY invariants. Four of the five are not asserted but
      **unrepresentable**: `order_state` derives `status()` from the quantities
      instead of storing it, so there is no state where they disagree. Only the
      preconditions (overfill, fill-after-terminal, modify-below-traded) need
      assertions, and they carry the JML clause they came from.
- [ ] **TLA+ spec — not done, and previously mis-recorded as done.** This line
      used to be ticked and to link `verification/order-lifecycle/` as though it
      were ours. No such directory has ever existed in this tree, and there is
      no `.tla` file anywhere in it: the path is *Emporia's*, quoted in #15
      below, which correctly still lists the work as outstanding. The two
      entries contradicted each other and this is the one that was wrong.

      What the spec would have to add over Emporia's is a `resting` variable,
      because this book gates cancellation on an index lookup rather than on
      status, and those two disagree for an IOC order. @see #15

Two bugs fell out of doing it:

- A duplicate order id silently overwrote `index_[id]`, orphaning the first
  order's node — still resting, still filling, permanently uncancellable. Now
  rejected with `DUPLICATE_ORDER_ID`.
- A GTC order that partially filled and rested its remainder started a fresh
  lifecycle for the leftover, so a 10-lot order that filled 4 then 6 would have
  reported two completions of different orders. The resting node now continues
  the aggressor's `order_state`.

`modify_order` (#3) has since landed on top of this, using the
`order_state::modify` half that was already written.

### 3. MODIFY / REPLACE command [E§1] — **done**

*Was: `command_type` had `PLACE, CANCEL, ADD, REDUCE` and no modify, while
`docs/architecture.md` claimed `ModifyOrder` existed. It did not.*

Emporia's simulator gets the semantics right even with bad data structures
(`OrderBookImpl.modifyOrder:71-116`), and they are not obvious:

- [x] Same price, quantity **down** → adjust in place, **keep time priority**.
      `price_level::resize`, which is separate from `fill` precisely so a
      downsize does not credit the order with quantity it never traded.
- [x] Same price, quantity **up** → **loses** priority. `price_level::requeue`
      resizes the node and moves it to the back of its own level — an erase and
      a push_back, so the pool cell does not move and no `order_location` is
      invalidated. Emporia gets this one wrong; we do not.
- [x] Price change → removed, re-crossed, re-rested at the new price, losing
      priority. The removal happens *before* the crossing, and that ordering is
      the correctness argument: the remainder rests under the same id and the
      index holds one entry per order, so resting second while the first node
      was still linked would orphan it — the duplicate-id failure #2 fixed,
      arriving by another door.
- [x] Downsize to at or below already-traded quantity → routed to
      `cancel_order` and reported as `CANCELLED`. `order_state::modify` refuses
      the case rather than clamping, which is what forces the decision into the
      book where it can be acted on.
- [x] The per-order `traded` counter this all depends on landed with #2.

What it cost elsewhere, which is the part that was not on the original list:

- `OutcomeType` gained `MODIFIED` and `MODIFY_REJECTED`. Neither echoes the new
  price, for the reason `ACCEPTED` does not echo an order's: the client asked
  for it. What the client could not have known is the quantity, because an
  amendment races the fills already in flight, and that *is* on the record.
- The journal cost nothing. An `amendment` is an order id, a price, a quantity
  and a receipt time, and each already had an offset in `journal_record`'s
  layout — so the stride did not move and journals written before the command
  existed still read back unchanged. `command_type::MODIFY` is appended, never
  inserted, because the enumerator value *is* the on-disk tag.
- `matching_engine::modify` mirrors an applied amendment into the record store.
  It is the one piece of reconciliation that cannot be driven from the outcome
  stream, because the new price is on the command and an `order_outcome` has
  never carried one.
- The risk gate nets: an amendment from 10 lots to 12 reserves two, not twelve.
  An increase is counted at submission and a reduction is not credited until
  the venue confirms it, which is the conservative direction on both sides.
  `working_ledger::amend` is the mutator that makes it possible — the only one
  that can make a working quantity *larger*, because until MODIFY nothing could
  grow one without a new id.

Two known approximations, both stated where they live:

- The gate's ledger holds *working* lots and an amendment carries the *order*
  quantity, so for a partially filled order the reserved increase is overstated
  by what has already executed. An `amendment` carries no traded quantity and
  the gate runs on the producer thread, which must not reach into the book to
  ask — so this is the only direction available, and it is the safe one.
- A rolled-back amendment restores the ledger's quantity but not its price. No
  rule reads an entry's price, and remembering a second field per command to
  undo something nothing tests was not worth it.

The `spread_quoter` requotes by amendment now, which halved
`MAX_COMMANDS_PER_REQUOTE` from four to two. That removed the withdraw-both-
sides-first trick it used to keep out of its own way, so it moves whichever side
is in the way first instead — at most one can be, since `want_bid >= ask_price_`
means the market moved up and `want_ask <= bid_price_` that it moved down, and
`bid_price_ < ask_price_` makes the two mutually exclusive. Still not self-trade
prevention, which is #10.

### 4. `quantity_t` is signed in the matching path — **resolved, and deliberately still signed**

*Was:* `using quantity_t = std::int64_t;` in `core/types.hpp`, commented "the L2
diff feed expresses reductions as negatives" — a market_data concern leaking
into the type the matcher uses.

The leak is gone and the signedness stayed, on purpose.
[`orders/types.hpp`](src/orders/types.hpp) now carries the reasoning and the
`static_assert`s `price_t` had and quantity did not:

- [x] The L2 concern left. A depth command carries a *magnitude* and the
      direction is the tag — `ADD` or `REDUCE` — so nothing downstream reads a
      negative size as a reduction. `depth_feed_bridge` emits a strictly
      positive difference on whichever side of the comparison it lands.
- [x] `quantity_t` is `std::int32_t`, not 64: it is a *per-order* quantity,
      bounded by `symbol_spec::quantity_from_scaled`'s range check, and the
      narrowing is what keeps `resting_order` at 32 bytes. Anything summing
      across orders or levels uses `volume_t` (`std::int64_t`), with a
      `static_assert` that it is at least twice as wide so a level aggregate
      cannot wrap.
- [x] Signed is the deliberate answer, not the leftover one. The validation
      boundary is stated as `qty <= 0` and `order_state` has no representation
      for a non-positive order, so the sign is what the rejection is *written
      in*: `reject_if_invalid` answers `NON_POSITIVE_QUANTITY` and
      `journal_record::decode` refuses a non-positive depth size. Unsigned would
      turn both checks into wraparound.
- [x] A negative quantity order is no longer representable past the boundary —
      it is rejected at `place_order`, refused at journal decode, and dropped by
      `add_order`.

### 5. Separate the L2 reconstruction book from the L3 matching book — **done**

`order_book` was two incompatible objects in one class. `set_level`'s own docs
said it "must not be mixed with place_order()/cancel_order() flow on the same
book" — an invariant enforced by a comment, and a live use-after-free: a
`set_level` over a level holding identified orders freed their nodes without
clearing `index_`, so a later `cancel_order` unlinked a recycled slot.

Emporia keeps these in entirely different services (`market_data-service`
reconstructs; `execution-service` matches) and they never share a type. Note
Emporia's market_data-service never reconstructs a book at all — it consumes
formed quotes (`QuoteAggregator`, `ConflatedQuoteSubscription`) from a provider,
and the only book in the platform is the simulator's, which *emits* market data.
The reconstruction path here is genuinely ours to own.

- [x] Removed `order_book::set_level`, `command_type::SET_LEVEL`, and the
      now-unused `order_list::reset_to_single`. `market_data::l2_book` is the
      only absolute-size book; `order_book` is order-by-order only. The
      benchmark A/B baseline now maps L2 onto L3 through the public
      `add_order`/`delete_order` API (`benchmark/app/market_replay.bench.cpp::set_level_ob`).
- [ ] Still outstanding: the `kAnonymous` sentinel special-casing remains in the
      matching path, kept alive by `add_order`/`delete_order` (seed helpers).
      Retiring those would let `order_id_t` drop the reserved 0.

---

## P1 — Determinism is only worth it if you can recover [E§4]

The architecture is deterministic by construction (single-writer partitions,
sequenced commands). That property is currently unmonetised: kill the process
and everything is gone.

### 6. Command journal + snapshot + replay

Emporia's `ExchangeCoreCheckpointStore` writes a manifest via atomic file
replace, and the gateway checkpoints **after each mutation but before publishing
the resulting fills** — `checkpointFailed` deliberately swallows the order
rather than reporting a reject, because the mutation already reached the venue.
Their docs also admit continuous journal replay past the checkpoint isn't
implemented, which is exactly the hole to avoid.

- [x] Append every accepted `Command` to a journal before it is applied.
      [`core/persistence/record_log.hpp`](src/core/persistence/record_log.hpp) is
      the log — generic over the record type, because the graph runs
      `Event → Execution → Persistence → Util` and naming a command there would
      point an edge back up it. A fixed stride makes the file an array on disk, so
      a crash can only ever leave a *partial final record*, which the size check
      detects exactly: truncated on open-for-append, ignored on open-for-read.
      `engine_partition::attach_journal` wires it in, appending before applying.
- [x] **Persist before you publish** — `flush()` syncs the journal before it
      touches a sink, publishes nothing if the sync fails, and reports it through
      `journal_failures()`. The sync is per batch, not per command: a durability
      barrier is a device round trip, and the batch is exactly the set of commands
      whose results the flush is about to make visible.
- [x] The session boundaries the journal has to be readable against:
      [`event/lifecycle/`](src/event/lifecycle/) — `startup`
      (`COLD` vs `RECOVERED`, which decides what the order ids after it mean),
      `shutdown` (whose value is largely in its *absence* — a log that just stops
      was truncated by a crash) and `recovery`. All trivially copyable, so they
      append the same way `Command` does. `exchange_tool demo` emits the first
      two; `recovery` waits on the snapshot/replay below.
- [x] The atomic manifest half:
      [`core/persistence/manifest.hpp`](src/core/persistence/manifest.hpp) —
      `{snapshot_id, sequence, session}`, written to a temporary beside the target
      and renamed over it, so a reader sees one whole manifest or the other and
      never a mixture. Deliberately `key=value` text while the journal beside it
      is raw bytes: a journal you cannot read costs you one session's tail, and a
      manifest you cannot read costs you everything, so it is the one artefact
      that must survive a compiler, architecture or layout change and an operator
      with nothing but `cat`.
- [x] Periodic **book snapshot** —
      [`book_snapshot`](src/execution/book_snapshot.hpp), over the
      matched `order_book::for_each_resting` / `restore_order` pair that widening
      the book's public surface finally bought. The traversal yields *values* (bids
      then asks, best price first, oldest first) so `detail/` stays out of the ABI;
      the restore appends, so feeding the traversal's output back rebuilds every
      level's FIFO exactly, and it bypasses matching entirely — a snapshot is
      known-uncrossed, and re-placing through `place_order` would both re-cross the
      book and reset each order's cumulative `traded` to zero.
- [x] The store and the driver:
      [`event_store`](src/core/persistence/event_store.hpp) owns the directory —
      journal, manifest and snapshots — and the relationship between them that
      neither `record_log` nor `manifest` can see on its own: that the manifest's
      `sequence` counts records in *that* journal, and that its `snapshot_id`
      names a file `commit` refuses to point at unless it exists.
      [`replay`](src/core/persistence/replay.hpp) streams a journal from a
      resume point into any applier, stopping at the first refusal and reporting
      where — because the applier recovery actually uses is
      `engine_partition::submit`, whose queue is bounded and *will* refuse.
      `EnginePartitionRecovery` drives the whole loop through a 4-slot queue and
      checks the recovered run's trades and outcomes match record-for-record.
- [ ] What is left of recovery is the snapshot half: nothing writes book state,
      so `commit` is only ever exercised against a stand-in file and every
      recovery today replays from record zero. Correct, and unboundedly slow for a
      long session.
      When it lands it must carry two counters as well as the resting orders,
      or the recovered session re-issues identifiers the old one published:
      the book's tape (`order_book::restore_trade_id`) and the partition's
      command sequence (`engine_partition::resume_sequence`). Both already
      exist for it. Replaying a *whole* journal needs neither — the counts come
      out right because every command really is applied again. @see #7
- [ ] `benchmark/order_book/snapshot_load.bench.cpp` exists but there is nothing to load.
- [x] **Framing: a header and a checksum per record.** Both binary files now open
      with a 64-byte header stating a magic, a format version and the record
      stride, and every record carries a CRC32C of its payload (Google's
      `crc32c`, which dispatches to SSE4.2 / ARM CRC at runtime). Each part
      refuses something the others cannot: the magic refuses a file that is not
      one of these logs, the stride refuses a build whose record layout moved —
      the failure that used to read back as plausible nonsense — and the checksum
      catches bit rot, which a fixed stride cannot see by construction.
      `corrupt_record()` names the first bad record, because that is what decides
      whether the damage is in a tail recovery can abandon. `event::command` and
      `resting_record` also pin their `sizeof`, so a layout change is caught by
      whoever makes it rather than by whoever is recovering.
      **Breaking**: a store written before this is refused, not migrated.
- [x] **The journal is portable, and smaller for it.**
      [`journal_record`](src/event/journal_record.hpp) writes a command's fields
      at documented offsets in little-endian instead of copying the object
      representation, so a reader on another architecture gets values rather than
      nonsense. It is *40* bytes where `sizeof(command)` is 48 — the eight the
      compiler spends padding a union — so a framed record costs 44 against the
      48 an unframed raw one used to: portable, checksummed and 8% smaller in one
      change. `decode` returns `expected`, because framing that proves the bytes
      are the ones written proves nothing about their being a command; an unknown
      tag or enumerator is refused rather than manufactured. The `side_t` case is
      the sharp one — a `bool` underlying type means a byte outside {0,1} cast to
      it is undefined behaviour, so the byte is checked before the cast.
- [ ] **The snapshot is still the object representation.** Deliberate: it is
      loaded on the same host, and it is written whole while the consumer thread
      is stopped between drains, which is the worst place to add an encode step.
      The stride check still refuses a build whose `resting_record` moved. Give
      it `journal_record`'s treatment the day a snapshot has to leave the host.
- [ ] **Journal volume, if disk ever becomes the constraint.** A cancel-heavy
      stream of these records compresses ~5x at the group-commit batch boundary,
      which is exactly where a block-compressed log would put its blocks. A
      variable-length schema format (FlatBuffers, Cap'n Proto) manages roughly
      1.2x on the same stream — a CANCEL's framing overhead exceeds its 13-byte
      payload — and gives up the O(1) index `manifest.sequence` depends on. So:
      compress per batch; do not reach for a schema format.

### 7. Sequence numbers and identity on outputs — **done**

*Was: `trade { aggressor, resting, price, volume }` has no trade id, no
timestamp, no aggressor side, no sequence number. Downstream can't build a
tape, dedupe a replay, or order two trades.* All three now exist; the third
bullet below is the one whose answer turned out to be "no".

- [x] **A monotonic engine sequence**, [`engine_sequence_t`](src/orders/types.hpp),
      stamped on every `trade` and every `order_outcome`.
      `engine_partition::drain` counts commands as it applies them and
      `matching_engine::process` takes the number as a *parameter* and stamps
      whatever that command appended. Neither the book nor the engine holds a
      counter, so both stay pure functions of their inputs — which is the
      point: the number is the command's ordinal in the applied stream, and
      therefore its index in that partition's journal, so a replay re-derives
      exactly the numbers the live run stamped. A producer-assigned sequence
      could disagree with the log and a gap would then be indistinguishable
      from a command that never arrived.
      Dense, misroutes and depth commands included: both are journalled, so
      skipping either would put every later command at the wrong index.
      Per partition and meaningless across two — a venue-wide order would be a
      synchronisation point on the one path that has none.
      `resume_sequence` is what a snapshot-based recovery will need; replaying
      a whole journal needs nothing, because the count comes out right.
- [x] **`trade_id`, `timestamp`, `aggressor_side` on `trade`**, which is now 56
      bytes and puts an `engine_event` at exactly one cache line.
      `trade_id` is assigned by `order_book` where the print is created and is
      dense *per listing*, because a tape is per listing and a consumer needs
      to tell a gap from a message it dropped; `(symbol_id, trade_id)` is the
      venue-unique name. `clear()` restarts it (a session numbers its
      executions from 1) and `restore_trade_id` is the recovery case that must
      not.
      `timestamp` is the **aggressor's receipt time**, carried off
      `order::timestamp` rather than read from a clock at match time. A clock
      read is tens of nanoseconds per execution, and it is non-deterministic —
      it would make every replayed trade differ from the one it reproduces.
      So this measures a client's round trip, and matching latency stays
      `partition_metrics::drain_latency_ns`.
- [x] **Per-side execution reports — without a second fill event.** Emporia's
      `publishFills` emits one per side; this does not, and the record is
      complete anyway. The taker is `aggressor` on `aggressor_side`, the maker
      is `resting` on the other, and both executed the same price and volume,
      so a per-side pair would double the hot-path writes to say the same
      thing twice. What actually differs between the sides is each order's own
      remaining quantity, which is not a property of the execution: it is on
      the two `FILL` outcomes the matching loop already emitted, and
      `order_outcome::trade_id` is the join. Trades publish before outcomes in
      the same batch, so it never spans a flush.
- [ ] **The size cost is still unmeasured, and now bounded.** `trade` went
      24 → 56 bytes and `order_outcome` 24 → 40, roughly doubling the bytes
      written per fill and doubling `event_channel`'s inline ring from 256 KB
      to 512 KB. No before/after exists - there was no matching-path baseline
      recorded before the change - so the delta is unknown. The *after* run is
      now recorded in
      [docs/performance.md](docs/performance.md#order-processing--measured-and-over-30x-inside-budget):
      ~210 ns per command against a 10 us budget, over 40x inside, so whatever the
      delta is it cannot matter yet. Getting the real number means building
      HEAD and the working tree separately and running
      `BM_MatchingEngine_MatchThroughput`, `BM_CrossOneLevel` and
      `BM_MatchingEngine_TwoThreadPipeline` on one machine; the pipeline case
      is the one to watch, because it is the ring that outgrew L2.
- [ ] **Nothing carries the sequence *into* the engine.** A client cannot say
      "this is my 4th command"; `command` has no sequence field and the number
      is assigned on the way out. That is deliberate for the reason above, but
      it means a duplicate submission from a reconnecting client is not
      detectable here — that is a gateway-side idempotency key, and it belongs
      with the session rather than with the matcher.
- [ ] **A venue report carries neither.** `session::venue_bridge` and
      `live_session::book_fill` leave `sequence` and `trade_id` at zero, which
      is the documented "not from an engine" value and the honest one. The
      `aggressor_side` of such a print is read off the quoter's live order
      where it still names it, and is not trustworthy otherwise — see the note
      on `book_fill`. A third `side_t` enumerator would fix it and cost a case
      in every switch on the matching path, which is the wrong trade.

---

## P2 — Finish the architecture that's already designed

`docs/architecture.md` describes partitioning in detail. In the tree:

| File | State |
|---|---|
| `execution/engine_partition.hpp` | built |
| `execution/dispatcher.hpp` | built |
| `execution/book_manager.hpp` | built |
| `strategy/iceberg.hpp`, `strategy/stop.hpp` | built |
| `risk_management/` | built — gate, position, rate limit, breaker, post-trade lane |
| `session/live_session.hpp`, `commands/serve.cpp` | built — the live path (#16a) |

The **thread topology** used to be what was missing here, and it no longer is:
`serve` runs the matching engine on its own `std::thread`, pinned through
`core/concurrency/affinity`, with the feed on the producer side and the
partition's published trades and outcomes coming back over `event_channel` to
the strategy and the risk gate
([serve.cpp](src/app/tool/commands/serve.cpp), [live_session.hpp](src/session/live_session.hpp)).
The headline concurrency story is switched on.

What is still missing is **plurality**. One partition on one thread is the
topology that runs; nothing routes across several, each pinned to its own core.
`dispatcher` computes the routing and no composition uses it, so what is left is
the wiring rather than any missing part.

### 8. Build the partition trio

- [x] `BookManager` — owns per-symbol books and their `symbol_spec` (#1).
- [x] `EnginePartition` — SPSC queue + matching engine + book manager + trade
      buffer + sink, one consumer thread, pinned via the existing
      `core/concurrency/affinity`.
- [x] `Dispatcher` — `hash(symbol) % partitions`, power-of-two partition count
      (exchange-core does exactly this).
- [x] The **event return path** — built, in `event/` rather than `execution/`,
      because it is `command`'s mirror image and that module is communication.
      Three pieces:
      [`engine_event`](src/event/engine_event.hpp) (a published
      trade or outcome, stamped with its listing — neither payload names one, and
      a partition carries many),
      [`event_channel`](src/event/event_channel.hpp) (one SPSC ring
      back to the producer thread; a full ring is back-pressure, never eviction,
      so a staged batch is retried rather than dropped) and
      [`event_dispatcher`](src/event/event_dispatcher.hpp) (cuts the
      stream into same-listing, same-kind runs and hands each to a handler as one
      span, honouring `strategy_engine`'s short-return protocol).
      `engine_partition::runs()` is the new piece on the consumer side: the cut
      list saying which listing produced which slice of a drain's output.
- [ ] Wiring the *multi-partition* topology up in `app/`: nothing yet routes
      across several partitions, each on its own pinned consumer thread with a
      strategy host on the producer side. `exchange_tool recover` now runs one
      partition against a durable store, and
      `event_dispatcher/handoff.test.cpp` drives the return path across two
      threads, so what is left is the composition rather than any missing part.
- [ ] Symbol registration must be a **command through the queue**, not a
      side-channel mutation — otherwise replay determinism (#6) breaks. Emporia
      does this in `ensureSymbol`.

### 9. Market orders as protected IOC [E§8]

`order_type` is `LIMIT / MARKET / STOP` and `time_in_force_instruction` is
`GOOD_TILL_CANCELLED / FILL_OR_KILL / IMMEDIATE_OR_CANCEL / ALL_OR_NONE`, so the
two axes the original entry asked for are already separate. What is not built is
the *behaviour* behind three of those enumerators — `STOP` and `ALL_OR_NONE` are
refused at admission, and `MARKET` has no collar.

Emporia never sends a naked market order: it becomes a `DmaProtectedMarketOrder`
with a reference-price collar, and any unfilled remainder is cancelled rather
than resting. Real venues work this way — an unprotected market order can sweep
an empty book to an absurd price.

- [x] Separate `order_type` (LIMIT/MARKET/STOP) from `time_in_force_instruction`.
- [ ] Implement MARKET as IOC with a collar derived from the reference price in
      the `symbol_spec` (#1).
- [ ] **`ALL_OR_NONE` is refused at admission** with
      `UNSUPPORTED_TIME_IN_FORCE`, and this is the entry for undoing that. It
      used to be *accepted*: honoured on arrival, then rested as an ordinary
      order and partially filled by the next aggressor — the one outcome the
      instruction exists to forbid, arrived at silently. Refusing is the same
      answer `STOP` gets and for the same reason.

      Supporting it properly is not a field on `resting_order`, though it needs
      one of those too (and the node is 32 bytes with a `static_assert` and no
      spare). The real cost is that a resting all-or-none breaks what a level's
      aggregate *means*: `can_fully_fill`, `estimate_sweep`, `projected_fill`
      and `cross_pro_rata`'s residual are all written in terms of
      `price_level::total_volume` as "lots an aggressor can take from here", and
      an order refusing a partial fill is resting lots that are not takeable. It
      wants a second aggregate per level and a rewrite of all four.
- [ ] **`STOP` is refused at admission** too — nothing watches a trigger price,
      and a stop that goes live on arrival is not a stop. `strategy/stop.hpp`
      models the trigger on the producer side instead.

### 9b. Allocation policy and queue position — **done**, and what is left

Price priority was absolute and the tie-break within a level was hard-wired to
the FIFO. It is now the book's own
[`allocation_policy`](src/order_book/allocation_policy.hpp), taken at
construction and fixed for the book's life: `PRICE_TIME` (unchanged behaviour,
still the default) or `PRO_RATA`, which splits a partial sweep in proportion to
resting size and settles the flooring residual one lot apiece down the FIFO.
Queue position came with it — `order_book::queue_position_of` reports where a
resting order stands and `projected_fill` reports what a sweep of a given size
would give it, both computed by the arithmetic the matcher itself runs
([`detail/allocation.hpp`](src/order_book/detail/allocation.hpp)).

- [x] `PRO_RATA` allocation, residual by time priority, `PRICE_TIME` default.
- [x] Both policies agree on a full sweep, and the matcher takes the cheap FIFO
      path for it either way.
- [x] An order the division retires mid-queue drops its index entry with its
      node, so a later cancel cannot reach a recycled cell.
- [x] `queue_position_of` / `projected_fill`, and `BM_CrossOneLevel` for what the
      division costs per resting order.
- [ ] **Per-listing policy.** `book_manager` takes one venue-wide default and
      passes it to every book it creates. A matching algorithm is a property of a
      contract, so it belongs on `symbol_spec` (#1) — the `create` overload
      already accepts one per book, which is the whole change on this side.
- [ ] **A snapshot does not carry the policy.** Recovery rebuilds books from
      configuration, so a replay into a differently-configured process would
      restore the right orders and then match them by the wrong rule. Cheap to
      fix once `symbol_spec` is the source (above), and a real gap until then.
      @see [docs/recovery.md](docs/recovery.md)
- [ ] **Top-order allocation and minimum allocations** — CME hands a configured
      percentage to the first order at the price before dividing the rest, and
      some contracts set a minimum allocation above one lot. Both are
      per-contract parameters rather than properties of pro-rata; they want
      `symbol_spec` too, and neither changes the shape of `cross_pro_rata`.
- [ ] **The differential reference book (#13) knows only price-time.** A
      property test that matches pro-rata against a naive proportional
      implementation is where the residual arithmetic would really be pinned;
      the current suite pins it by worked example.

### 10. Self-trade prevention

`Order` has no client/account id, so a participant can cross their own resting
order. Add an account id and an STP policy (cancel-resting / cancel-incoming /
decrement-both).

### 11. Risk gaps the gate knowingly leaves open

`risk/` is built and measured, and these are the boundaries it draws on purpose
rather than oversights. Each is written up where the decision lives.

- [ ] **Anonymous liquidity is unmanaged.** An `ADD` rests under the reserved id
      zero, which the book never reports an outcome for, so nothing could ever
      retire it. The gate applies the size and price rules and deliberately does
      *not* count its exposure — counting it would ratchet the gate closed over a
      session. Fixing this means giving seeded liquidity an identity, which is a
      change to `order_book`, not to `risk/`. @see `risk_gate::screen_add`
- [ ] **Limits are per listing, not per portfolio.** Notionals are in tick-lots,
      and summing those across two instruments needs their tick sizes and a
      common currency. That conversion is reference data and belongs above the
      gate, beside whatever aggregates. @see `risk_limits`
- [ ] **The rate limiter is per producer thread.** Correct for protecting a
      gateway from one strategy; a firm-wide cap needs an atomic variant and
      should live wherever the aggregation already is.
- [ ] **A fixed window admits 2× the limit across a boundary.** Bounded and
      documented, and the reason the default window is ~1 ms. A sliding window
      would need a division on the hot path. @see `rate_limiter`
- [ ] Self-trade prevention is #10 above, and the gate is the natural place for
      it once `order` carries an account id — it already keeps the per-order
      ledger an STP check would need.
- [x] **Post-trade surveillance** used to be missing entirely, and it was the
      whole third lane: `pre_trade/` asks about one command and `system/` asks
      about the clock, so neither could see a failure that is a property of a
      *sequence*. `hooks/post_trade/` is that lane —
      `order_trade_ratio` (messages per execution, the number a venue is
      measuring too), `fill_burst` (executions and volume per window, plus a
      run of same-direction prints), `outcome_silence` (exposure the return path
      has stopped mentioning), composed by `post_trade_monitor` and driven by
      `hooks::feedback_router`, which already saw the whole event stream. Each
      ends in a `circuit_breaker` trip with its own `trip_cause`, so the submit
      path pays nothing and was not changed. Three gaps the lane draws on
      purpose are below.
- [ ] **The staleness rule is an aggregate, not per-order ageing.**
      `outcome_silence` fires on "exposure outstanding and *nothing* coming
      back", which catches the return path dying and misses the single order
      that got lost on its own. The sharper rule needs the age of each resting
      order. The iteration half of that is now done — `working_ledger::snapshot`,
      added for the mass cancel below — but the remaining half is not free, and
      it is the one that was previously being counted as shared: a `ledger_slot`
      is pinned at sixteen bytes by a `static_assert` ("four to a cache line"),
      and a submit timestamp does not fit. So this is a layout decision on the
      gate's own hot path, benchmark included, not a rider on the walk.
- [ ] **No reconciliation against the venue's own view.** The honest version of
      "the gate's ledger and the venue disagree" compares against a drop copy,
      and this process has no drop-copy feed. Silence is as close as it can get.
      @see `hooks/post_trade/outcome_silence.hpp`
- [ ] **The adverse-run rule measures the tape, not our side of it.** An
      `engine::trade` carries no side, so "the market ran through our bids" is
      not available to a lane that does not hold the ledger. Per-order adverse
      fill attribution belongs wherever the ledger is, and needs #10's account
      id to mean anything across strategies. @see
      `hooks/post_trade/fill_burst.hpp`
- [ ] **`rate_limiter` and `circuit_breaker` still inline their own window.**
      `hooks/detail/fixed_window.hpp` is now the canonical epoch-shift counter
      and the post-trade rules use it; adopting it in those two is mechanical
      and behaviour preserving, and was deliberately left out of the change that
      added the lane rather than putting a rewrite of two hot-path classes
      inside a change about surveillance.
- [x] **Feed liveness** used to be missing entirely, and it was the gap no other
      rule could cover: a dead feed breaks no limit and loses no money, it just
      stops, and the fat-finger collar goes on measuring against a mark that is
      minutes old. `hooks::system::heartbeat_monitor` is the watchdog —
      `beat(now)` from whoever reads the venue, `poll(now)` from whatever loop
      already runs, and a trip to `CANCEL_ONLY` with the new
      `trip_cause::STALE_FEED`. It is polled rather than fired, so a run loop
      that never polls it never trips: that is stated in its header rather than
      left to be discovered.
- [x] **The kill switch had no mass-cancel**, so tripping stopped new orders
      without pulling the ones already resting and a human unwound the book.
      `risk_gate::mass_cancel` is the other half: it walks the ledger and emits
      a CANCEL for each order, chunked so a full sink stops it part-way and says
      how much was left rather than losing the rest.

      The obstacle was stated as a choice between moving the slot encoding out
      of `working_ledger.cpp` and keeping a second ordered index, and it was
      neither. `working_ledger::snapshot` copies into a caller's buffer through
      a *non-template* function taking a resume cursor — so the loop and
      `unpack` both stay sealed in the `.cpp`, nothing is indexed twice, and a
      full ledger walks through 64 entries of stack. Two properties are worth
      keeping when this is next touched: it runs in `HALTED` (where a
      *strategy's* cancel is refused, because that refusal is about not trusting
      the ids, and these come from the gate's own ledger), and it does **not**
      retire what it cancels (a CANCEL sent is not a CANCEL honoured; the venue's
      outcome is what retires). @see `hooks/system/global_kill_switch.hpp`

      Wired into `live_session` behind `mass_cancel_policy` — `MANUAL`,
      `ON_HALT` (the default posture worth defending: `CANCEL_ONLY` is the
      automatic trip and still trusts the strategy to manage its own orders,
      `HALTED` is the hand-selected state that does not), `ON_ANY_TRIP`. It
      fires on the *transition*, not the state, or an open breaker re-sends the
      whole ledger every pump. It sits beside `withdraw_all` rather than
      replacing it, and the split is the point: shutdown asks the quoter and
      goes through the gate, an emergency asks the ledger and bypasses it.

### 12. Hot-path cleanup

- [ ] `MatchingEngine::TradeSink` is a `std::move_only_function` — an indirect call and a
      potential allocation on a path budgeted at 1 µs. Template on the sink type
      or use a non-owning function-ref.
- [ ] `can_fully_fill` walks the levels, then the FOK match walks them again.
      One pass is enough.

---

## P3 — Verification [E§5, E§6]

This is where Emporia is furthest ahead and where the effort/payoff ratio is
best. We have 769 lines of order-book tests, all example-based.

### 13. Differential test against a naive reference book [E§6]

The single highest-value item on this list.

Emporia's `ComparisonBook.java` is a deliberately dumb `ArrayList`-and-re-sort
model used to check that the real book's emitted market_data entries reconstruct
to the same state.

- [ ] Write an obviously-correct O(n²) reference book (sorted vector, linear
      scan, no pool, no index).
- [ ] Drive both it and `order_book` with randomized order flow — heavy on
      cancels and modifies, since that's where priority bugs live.
- [ ] Assert the trade streams are identical, and the resulting book states
      match level by level.
- [ ] Wire it into the existing sanitizer presets (`cmake/Sanitizers.cmake`).

This catches time-priority bugs that hand-written cases never will — especially
around `pop_front`/`unlink`/`erase` and the `index_` bookkeeping.

### 14. Invariant assertions and property tests

- [ ] Assert the #2 invariants plus book invariants in debug builds: bids
      strictly descending, asks strictly ascending, no empty levels retained,
      `index_.size()` equals the count of identified resting nodes, bid < ask
      after every `place_order` (the book never stays crossed).
- [ ] Property test: for any random command sequence, total traded quantity on
      the bid side equals total on the ask side.

### 15. Formally specify the order lifecycle [E§5]

**Emporia's** `verification/order-lifecycle/OrderLifecycle.tla` — a path in
*their* repository, not this one — is 120 lines of TLA+ modelling exactly one
thing: `RequestCancel` and `ConfirmCancel` are separate actions, and `ApplyFill`
may win the race between them. Invariants include
`NoExecutionAfterCancellation` and `TerminalStatusNeverChanges`.

- [ ] Write the equivalent for our lifecycle once #2 exists. An afternoon's work,
      and it will find bugs in the cancel-in-flight path before they ship.

### 16a. The live path — **done**, and what it deliberately is not

`exchange_tool serve` is the persistent command: a venue's diff-depth stream
through `depth_feed_bridge`, a strategy through `risk_gate`, a matching engine
on its own thread, and the published events routed back to the gate, the
strategy and the post-trade monitor. Two threads, one clock per concern, the
feed watchdog and the breaker live throughout, metrics on the timer
`metrics-interval-ms` had always named and nothing had read. The topology is
`app/live_session.hpp` so a suite can drive it without a socket
(`test/app/live_session.test.cpp`); `commands/serve.cpp` is the io_context,
signals, consumer thread and report around it.

Verified against Binance SOLUSDT: 70 frames, 369 depth commands seeded, 69 IOC
takes, 438 commands passed the gate, 207 events routed back, 69 executions
counted at the far end of the loop.

The boundaries it draws on purpose:

- [x] **An order gateway, behind `--send-orders`.** By default nothing is still
      sent: the depth is seeded into this process's own book and the strategy
      trades against it there, which is what `depth_feed_bridge` exists for.
      With the flag, `session::order_router` copies every PLACE, CANCEL and
      MODIFY (as a cancel-replace, #23) the gate passed into an outbox that `serve.cpp` drains over one pipelined
      HTTPS connection, and the venue's account stream comes back through
      `live_session::on_report` to be booked by the same gate. It needs
      `--quote` (a taker would fill once here and once at the venue) and an
      explicit `--testnet`/`--demo`/`--live`.

      Reconciled automatically now (#24): a startup sweep, a read every
      `--reconcile-ms` and one after any account-stream gap. A venue-initiated
      cancellation is still not applied from its report; the next read retires
      the order instead.
- [x] **A resting order can fill, under `--simulate-fills`.** Seeded depth is
      still rested with `add_order` and still does not match, so the *production*
      chain is unchanged and `--quote` on its own still honestly reports no
      fills. What was missing was not a seeding path but a resting-order source
      the producer is allowed to read: `crossing_fill_model` took
      `order_manager` concretely, which belongs to the consumer thread. It now
      takes anything satisfying
      [`resting_order_source`](src/strategy/backtest/resting_source.hpp) —
      `order_manager_view` offline, [`ledger_view`](src/session/ledger_view.hpp)
      live, over the gate's `working_ledger`, which already carries side, price
      and working lots and is already maintained from the outcome stream. No
      second state machine, and no change to `order_book`.

      The ledger is not a lesser substitute: `order_manager` is an *oracle* that
      reports a state change the instant the engine makes it, which no strategy
      knows about its own orders. It does not track the book uniformly, though —
      it **leads** for placements (inserted at screen time) and **lags** for
      fills, and both errors fail the same safe way, costing an injected order
      that matches nothing. The leading behaviour is why `inject` runs *before*
      the quoter: after it, the quoter has already requoted inside the new touch
      and an order inside the touch is never traded through, so passive fills
      came out at exactly zero. That cost one wrong ordering and the test that
      caught it.

      Verified against Binance SOLUSDT, 25 s each: queue model on — 184 frames,
      16 quotes, **0 takes**, 4 aggressors inferred, 1 execution, 18,459 lots
      queued ahead; `--front-of-queue` — 212 frames, 6 aggressors, 2 executions,
      0 queued. About 30% more optimistic per frame with the queue ignored,
      which is the conservatism ordering measured rather than asserted. Note the
      queue depth: on a real dense book our improved quote lands at a price the
      venue publishes, so the estimate bites live in a way a synthetic listing
      never shows.
- [x] **The listing grid comes from the venue, not from a flag.** `serve`
      hardcoded `--tick 0.01 --lot 0.01 --qty-decimals 2`, and the lot was wrong
      for every listing tested: SOLUSDT's `stepSize` is 0.001, ETHUSDT's 0.0001,
      BTCUSDT's 0.00001. Wrong *silently*, which is the part that matters —
      `parse_fixed_point` truncates surplus precision rather than refusing it, so
      a step configured coarser than the venue's rounds every level below it to
      zero and still reports "0 malformed". `serve --symbol BTCUSDT` would have
      seen a near-empty book and called the feed healthy.

      Now fetched from `/api/v3/exchangeInfo` before anything is measured against
      it ([`parse_exchange_info`](src/venue/binance/exchange_info.hpp)),
      with `--no-venue-grid` to opt out and a warning when the flags disagree. A
      failed fetch falls back to the flags rather than refusing to start.

      One trap found by running it: Binance right-pads to eight decimals, and
      `parse_exact_decimal` requires exact representability at the scale given —
      so `"0.01000000"` at scale 2 comes back malformed. The increments are
      stored trimmed. Trimming removes only zeros, so nothing is lost.
- [x] **429 and 418 are no longer treated as ordinary errors.**
      `transport::rest` returned `std::string`, which loses the status and
      `Retry-After` and so leaves the retry decision to whoever owns the loop, on
      no information. It now returns [`rest::failure`](src/transport/rest.hpp)
      with `is_rate_limited`, `is_ip_banned` and `is_retryable`.

      The reason it mattered here: `request_snapshot_if_needed` guarded only
      against *concurrent* fetches, so a failing snapshot was retried on the next
      frame — ten a second at the default cadence, at weight 5 each (measured:
      `used-weight-1m` goes 1 → 6 for `depth?limit=100`). That is 3000/min
      against the documented 6000/min IP budget, spent re-learning one refusal,
      and it is Binance's documented route from a 429 to a 418 address ban.
      `live_feed_options::snapshot_retry_delay` is now a floor, and a
      server-supplied `Retry-After` overrides it when longer — never when
      shorter.
- [x] **The venue's error envelope is read.**
      [`parse_api_error`](src/venue/binance/api_error.hpp) decodes
      `{"code":-1121,"msg":"Invalid symbol."}`, so a mistyped symbol reports what
      is wrong instead of `HTTP 400: {json}`. Kept in `market_data/` and taking a
      string rather than a `rest::failure`, so no edge is added from `market_data`
      to `transport`.
- [x] **API conformance has its own test tier.** The existing binance suites all
      run against recorded payloads, which is right — a unit suite that reaches
      the network stops being one. What was missing is the question a fixture
      cannot answer: whether the payload we recorded is still the payload the
      venue sends. `market_data/binance/live_api.test.cpp` asks it, every case
      `DISABLED_` so `ctest` skips them:

      ```sh
      exchange_test --gtest_also_run_disabled_tests --gtest_filter=BinanceLiveApi.*
      ```

      Read-only and unauthenticated — ping, exchangeInfo, one deliberately
      invalid symbol. It asserts the *fixtures* still match the venue, so grid
      drift is found rather than discovered.
- [ ] **`X-MBX-USED-WEIGHT-1m` is still ignored.** The header is the only way to
      know how close a client is to a limit, and reading it would let the snapshot
      loop slow down *before* a 429 rather than after one. Needs the header
      surfaced through `rest::https_get`'s success path, which currently returns a
      bare body.
- [ ] **`data-api.binance.vision` is unused.** Binance's documented
      market_data-only host, which needs no key and is not subject to the same
      limits (confirmed reachable). Everything this project fetches is market
      data, so it is the more correct host for all of it.
- [x] **Latency on the live path** — `--latency-ns` now means the same thing here
      as it does in `backtest`, so the two are comparable on that axis. Nothing
      about the *model* was missing: `wire` was already clock-agnostic. What was
      missing was a driver, because market time moving forward is the offline
      wake-up and wall-clock time passes with nobody looking.
      [`session::latency_pipe`](src/session/latency_pipe.hpp) is the piece —
      spliced between the gate and the fill model, exactly where `wire` sits
      offline — and `serve.cpp`'s `deliver_on_time` arms a steady timer from
      `next_due_ns()`. `on_event` delivers too, so a busy market never waits on
      the timer.

      Three things worth knowing before touching it:

      - **Only our own orders are delayed.** PLACE and CANCEL go on the wire;
        ADD and REDUCE are the venue's published depth being *mirrored* into our
        book, and delaying those would model a market_data delay incoherently -
        the strategy reads the replica, which updates the instant a frame lands,
        so the engine's book would lag a market its own strategy could see. The
        offline harness draws the same line by routing (`submit_direct` bypasses
        gate and wire); live it is drawn by inspection, because a live session
        deliberately screens seeded depth through the gate and a gate has one
        sink. Classified per *batch*, never per command - a batch is
        all-or-nothing.
      - **Zero latency builds no wire at all**, rather than a wire with a zero
        delay. A held command is delivered on a later turn of the io_context, so
        "zero" would otherwise be the chain plus a scheduling hop - and that is
        the one configuration whose behaviour had to stay exactly as measured.
      - **A full wire used to deadlock the producer.** `quote` retries a refused
        flush, which is right for a full partition queue (the consumer drains it)
        and wrong for a full wire: only `deliver_due` frees a slot there, and the
        timer that would call it cannot run while the retry loop holds the
        io_context's thread. The loop now delivers as well as yields, and the
        session asserts `max_in_flight >= spread_quoter::MAX_COMMANDS_PER_REQUOTE`
        - a batch larger than the whole schedule never fits however long anyone
        waits.
- [ ] **Sub-millisecond latency is not faithfully reproducible live**, and the
      floor is the platform's rather than the model's: delivery is driven by a
      steady timer, which resolves to about a millisecond on Windows, so a
      modelled 50 us arrives late and jittered. A backtest has none of that
      because it owns its clock. Closing it means a busy-wait or a
      high-resolution timer on the delivery path, which is a real cost to weigh
      against a research tool's needs - stated here rather than discovered from a
      report.
- [ ] **The market_data delay is still not modelled**, live or offline. @see
      #16b, where the same gap is written up: the two delays enter a result
      through their sum, so one number on the order path is right arithmetically
      and loses the strategy's blindness while its view was in flight.
- [ ] **One listing per process.** A second is a second gate, a second monitor
      and one more slot in the router - the router is already there and already
      indexed by symbol, so this is wiring rather than design.
- [ ] **An interrupt abandons the feed coroutine** rather than unwinding it, so
      the feed's own report is lost on Ctrl-C. The session's counters survive
      (they are the report), and the queue is still drained before the run ends.
      Unwinding it properly needs a cancellation slot threaded through
      `run_live_feed`.
- [ ] **The interrupt path is untested.** `--seconds` is exercised against the
      live venue; the signal handler is not, because sending a console
      CTRL_C_EVENT to a child is not something the suite can do portably.

### 16b. The offline path — queue position and latency, and what they still miss

The two judgements a diff-depth capture forces beyond "did it fill", both now
made explicitly rather than by omission. Full argument in
[docs/backtesting.md](docs/backtesting.md).

- [x] **Queue position** — [`queue_position_book`](src/strategy/backtest/queue_position.hpp),
      composed into the fill model. The join is exact (the size published at our
      price when we arrive *is* the queue ahead of us) and the tightening is a
      deduction (published size is `ahead + behind`, `behind` is never negative,
      so a published size below the recorded queue proves the queue shrank).
      Volume reaching our price pays the queue down before it fills us, and the
      progress persists across events. `report::queue_absorbed_lots` is what the
      front-of-queue assumption was worth; `--front-of-queue` turns it off.

      The condition that makes it work at all is worth knowing before touching
      it: the tightening is applied **only while our price is behind the venue's
      touch**. `l2_book` counts a locked book as crossed and the reconstructor
      tears a crossed replica down, so a replica in sequence never publishes at
      our price and on the far side of it in the same frame — meaning a
      trade-through always arrives on a frame where the level we were queued
      behind has already gone. Tighten unconditionally and the estimate is zeroed
      on exactly the frame it is needed, every time, and the whole thing is
      inert. Removing the condition makes seven tests fail.
- [x] **Latency** — [`delay_queue`](src/strategy/backtest/scheduler.hpp) is the
      discrete-event schedule and [`wire`](src/strategy/backtest/wire.hpp) sits
      between the gate and the fill model, where the network sits in a
      deployment. Nothing wakes it: market time moving forward is the wake-up.
      Ties break on a monotone sequence number after the due time, because time
      alone is not an ordering and a heap is free to return equal elements in
      whatever order the standard library feels like — which would make a
      simultaneous cancel and quote resolve differently on two machines. The
      payload is trivially copyable data, `static_assert`ed, not a
      `std::move_only_function`. `--latency-ns` defaults to zero and reproduces the
      previous harness exactly.
- [ ] **The market_data delay is not modelled separately.** One delay on the
      order path is right arithmetically - the two enter the result through
      their sum - but it loses the strategy's *blindness* during the data delay:
      here it sees every frame, just late in its consequences, where a real one
      would never have seen the frames that arrived while its view was in
      flight. Fixing it means delaying the market and event hooks, which is a
      change to `session::settle` rather than to `wire`.
- [ ] **Queue position is per price, not per order.** Two orders of ours at one
      price share the earlier one's estimate, so a venue order that joined
      between them is treated as behind both. Modelling it exactly needs the
      arrival time of each venue order, which no aggregate feed carries at any
      price. @see `queue_position_book`
- [ ] **Fill and cancel are indistinguishable in the input**, which is the
      ceiling on all of the above. A capture records quotes, not prints, so a
      level shrinking could be either and nothing here may assume which. The
      usual patch - modelling the participants ahead of us cancelling at some
      rate - is deliberately refused: it advances our queue position on an
      assumption and turns the run's answer into a draw from a distribution.
      Going further needs the venue's trade stream captured alongside depth,
      which is a change to `exchange_tool capture` rather than to the harness.
- [ ] **No fees, rebates or borrow**, so P&L is gross and a market-making
      result is missing the maker rebate that usually decides its sign. Needs a
      fee schedule on `symbol_spec` (#1) before it can be more than a constant.

### 16. Concurrency fuzzing at the queue boundary

Emporia runs Fray on its order state. We have `test/concurrency/lockfree/*` unit
tests but no adversarial scheduling. Once #8 lands, the producer/consumer
handoff is the only place a data race can exist — fuzz it under TSan
(`cmake/sanitizers/Thread.cmake` is already wired).

---

## P4 — Quantitative evidence

Not from Emporia. Emporia is a platform comparison and every item above is an
engineering gap; this section is the other complaint, which no amount of
engineering closes: **the tree measures itself and never measures the market.**

A reader can learn from `docs/performance.md` what this engine costs per order
and from `docs/backtesting.md` what the harness does and does not model. Nothing
anywhere says what was *learned* by pointing it at a real venue. Two findings
already exist and live only in a notebook - BTCUSDT's spread is tick-locked so
an improving quoter degenerates to joining the touch, and a 100ms diff cadence
cannot place a trade against the touch it straddles. Both were paid for in
debugging time and neither is written down.

The items here turn the engine into an instrument that reports a result.

### 17. Markout curves - adverse selection after a passive fill — **done**

The question every passive strategy is judged on and this tree cannot currently
answer: *when we get filled, is it because we were early or because we were
wrong?* `report` counts `passive_fills` and `passive_lots`; it says nothing
about whether those fills were good.

A markout is the mid some horizon after a fill, signed by our side, so a curve
that slopes down with the horizon is adverse selection being priced in.

- [x] `markout_report` - flat integral aggregate per horizon, the way `report`
      already is: fills, lots, size-weighted markout, unresolved. Passive and
      aggressive kept apart, because only the passive half answers the question.
- [x] `markout_recorder` - streaming, previous-tick, **no look-ahead**: a
      horizon resolves against the last mid at or before its deadline, never the
      next one after it. Bounded memory - a fill leaves the pending deque once
      its longest horizon has passed.
- [x] Half-ticks as the unit. A midpoint sits off the grid whenever the spread
      is odd, and `mark_to_market` already rounds one down to store it; a
      markout must not, so the mid is carried doubled and the fill price with
      it. Exact, integral, and consistent with `pnl_tick_lots`.
- [x] Fills that never resolve - the capture ran out before the horizon - are
      **counted, not guessed**. A curve whose 5s bucket is mostly unresolved is
      a curve about the first half of the run.
- [x] Wired into `session::absorb` (classification already happened there) and
      `session::observe_mid`, which is split out of `mark_to_market` because
      that one rounds the mid onto the grid and a markout cannot afford to.
- [x] `exchange_tool backtest --markout` and `markout_summary` in
      `backtest/format.hpp`.
- [x] Measured on a real snapshot+capture pair: SOLUSDT, 3724 frames, 419.8s,
      clean run. The curve is negative at every horizon and slopes down -
      -1.5 ticks at 10ms to -2.5 at 5s. Written up in
      [docs/findings.md](docs/findings.md) #3.

### 18. Validate the fill model against the tape [extends #16b] — **done**

`docs/backtesting.md:497` compares the queue-aware model against the
queue-ignoring one and reports the second is ~30% more optimistic per frame.
That is model against model. What is missing is model against *reality*: when
the fill model says we filled at a price, did a trade actually print through it
at that time? The capture carries the tape, so the comparison is available and
is not being made.

- [x] `tape_audit` matches each modelled passive fill against the prints that
      would justify it - same price, aggressing side, inside a window sized to
      the feed's cadence. Print volume is *consumed*, so two fills cannot both
      be justified by one trade; without that the audit would rate the model
      more accurate the more fills it invented.
- [x] Fills the tape's own window never reached are set aside, not counted
      against the model. Otherwise the number measures how well the two
      captures were started rather than anything about the code.
- [x] Measured: **33% of claimed volume supported** at a one-frame window,
      rising to 100% at +/-5s - where the test has lost all power, because the
      tape carries 6.6 prints a second and a window that wide finds something
      regardless. [docs/findings.md](docs/findings.md) #4 has the sweep.
- [ ] The other direction is still open: tape volume at a price we were quoting
      that the model did *not* give us. It needs a record of where our quotes
      stood over time, which nothing currently keeps.

Every candidate shows a backtest. Almost none states how much its backtest lies,
and in which direction. This is that statement.

### 19. `docs/findings.md` — **started**

- [x] Written, with three claims: the one-tick spread turning an improving
      quoter into a joining one, the 0.0013% share of at-our-price volume we
      actually captured, and the markout curve from #17. Each names its
      capture and the command that reproduces it.
- [ ] The depth-cadence result (a 100ms diff feed cannot place a trade against
      the touch it straddles) still only exists as a note.
- [ ] `exchange_tool snapshot` cannot save what it fetches, so the reproduction
      recipe needs `curl`. Give it an `--out`.

### 20. Prove the replay is deterministic

#6 built the journal, the snapshot and the replay. Nothing asserts the property
they exist for.

- [ ] Replay a journal and assert the emitted trade stream is **byte-identical**
      to the original run's, not merely equivalent. One test, and it converts
      the whole of #6 into a claim worth making out loud.

### 21. Does the operator's position track the *venue's* fills? — **yes; closed**

Found by the first authenticated testnet run, and unresolved. The run placed 16
orders, the account stream reported `500 lots filled` - and the periodic line an
operator actually watches held `position 0 lots, pnl 0 tick-lots` for its whole
duration.

Net zero is plausible: the quoter works both sides and they may have filled
evenly. A P&L of exactly zero while quoting a one-tick spread is the part that
does not follow.

**The wiring is correct - checked, not assumed.** The chain is
`book_fill` -> `hooks_.on_trades` -> `feedback_fanout` -> `gate.on_trades` ->
`risk_gate::on_trade`, which applies both sides to the position book, re-marks
the reference price to the execution, and calls `check_loss()`. The fanout feeds
the gate *first*, deliberately, so a quoter never requotes against a position
the gate has not yet moved.

So this is **not** the P0 it looked like: `--max-position` and `--max-loss` are
gating real venue fills, not a simulated position.

- [x] Traced the path from an execution report to the position book.
- [x] It is already covered by a passing test -
      `LiveSessionVenue.AVenueFillMovesThePositionTheGateScreensAgainst` feeds
      one report and asserts the net moves, and its comment makes the same
      argument: nothing in a live session can produce a fill on its own, so a
      number that moved moved because the venue said so.

So the zeros in the run are two fills netting out, not a broken return leg.
Confirming that from a *live* run needs a one-sided quote, and there is no
option for one: `--improve 0` joins the touch on both sides rather than
quoting one. A `--side` option for the reference quoter would make this
directly observable, and is the only thing left here worth building.

### 23. A "CLEAN" exit left quotes working at the venue — **fixed; awaiting a testnet re-run**

Found on testnet, 2026-10-06: `serve --testnet --send-orders --quote --lots 50`
exited `CLEAN` having withdrawn one order, and `account` then showed two of
ours still working. Two causes, both on the order path:

- **Amendments never left the process.** `order_router` sent PLACE and CANCEL
  only; when the quoter moved from cancel-and-replace to MODIFY (`e610ebe`) the
  router was not taught the third command, so every requote moved the engine's
  quote and left the venue's where it was. The run's 13 quotes were 9
  placements and 4 amendments that went nowhere.
- **A declined amendment orphaned the order.** On MODIFY_REJECTED the quoter
  *forgot* the order rather than withdrawing it - its own comment said the
  quote was "still resting where it was" - so nothing would ever cancel it.
  `--max-order-qty 50` made the gate refuse amendments asking for traded + 50.

- [x] MODIFY reaches Binance as `POST /api/v3/order/cancelReplace` with
      `STOP_ON_FAILURE`, under per-leg client ids; `session::venue_legs` keeps
      the chain and the cross-leg traded total. Failure bodies classified from
      what testnet actually returned (`-2022`/`-2011`, plain `-1013`, `-2021`).
- [x] The quoter withdraws on MODIFY_REJECTED.
- [x] Gateway refusals reach the engine as outcomes, and the summary counts
      them by reason - the `--lots 1` run said only "2 refused by the gateway"
      when the reason was the 5 USDT minimum notional.
- [x] `serve`'s exit sweeps the venue's open orders for ours and cancels them,
      warning per order found.
- [x] `reconcile` matches by engine id, so a repriced order is not "gone".
- [x] Re-ran on testnet (MSVC ASan build): 2 reprices taken, 0 refused - and
      the sweep still found `ex-1_1` and `ex-4_1`. A third cause, read off the
      venue's `allOrders`: venue fills are never applied to the engine's own
      book, so a quote filled at the venue went on resting there, and the next
      reprice of the other side crossed it - the engine matched our two orders,
      reported the bid filled, and the quoter forgot a bid still working at the
      venue. Fixed by withdrawing, engine-only, every order the venue finishes
      (fill, expiry, rejection, refused send) at the start of the next frame.
- [x] Re-ran twice on testnet (ASan build, 60 s and 120 s): the sweep found
      nothing both times. The second run hit the exact sequence above - `ex-2`
      filled at 120.29, then the bid repriced 120.28 -> 120.30 as `ex-1_1` -
      and the quoter kept the bid and withdrew it at exit.
- [ ] A cancel-replace that is written and never answered is assumed to have
      landed. If it did not, a later cancel names a leg that does not exist and
      the sweep is what catches the order; a reconciliation read on that path
      would catch it during the run instead.

### 24. Production gaps after #23: P&L mark and mid-run reconciliation — **built; awaiting a build and testnet run**

- [x] **P&L was marked at our own last fill.** `risk_gate` re-marks on every
      print, and a sending run's only prints are its own fills - so two testnet
      runs held -50 lots with a P&L of exactly 0, and `--max-loss` could not
      fire on a market moving against a held position. `live_session` now
      marks to the venue's midpoint every frame (`risk_gate::mark`, which also
      checks the floor), as `backtest::session` already did.
- [x] **Nothing reconciled during a run.** `serve` sweeps our orders at start
      (engine ids restart at one, so a previous run's `ex-1` would collide),
      and every `--reconcile-ms` (5 s) - and after any stream gap - sends an
      open-orders read down the same one-at-a-time connection as the orders.
      The answer is a consistent cut: orders of ours nothing manages are
      cancelled, and orders tracked but absent are retired and re-quoted.
- [x] Built (MSVC ASan, suite passes) and run on testnet for 120 s: startup
      and exit sweeps clean, 24 reconciliations with 0 orphans and 0 presumed
      gone, 3 reprices taken, 200 lots filled, and P&L moving with the market
      (-100, +50, -50 tick-lots) instead of sitting at 0.
- [x] `--demo`, 10 min, real-market depth: sweeps clean, 120 reconciliations
      with nothing to correct, 18 reprices taken, 2650 lots filled. But the
      account held no SOL: 229 sells refused with `-2010`, retried about once
      a second until they spent `--max-orders`, and the last two minutes
      quoted nothing.
- [x] Fixed: the quoter backs a side off after a venue-path refusal (1 s,
      doubling to 64 s, reset by a fill there), and `serve` reads the
      account's balances at startup - warning per side it cannot cover, and
      refusing to start if it can cover neither.
- [x] Re-ran `--demo` funded on both sides, 30 min: 4817 frames, 0 reconnects,
      0 stream gaps; 487 placements, 172 reprices all taken, 0 refused by the
      venue or the gateway; 359 reconciliations with nothing to correct; both
      sweeps clean; 1223 requests (~0.7/s, far under 100 per 10 s).
- [x] Fixed below: commission is parsed (`n`, `N`) and charged against the
      gate's P&L through `risk_gate::on_fee`, which the loss floor checks.
      Quote-asset fees convert exactly; base-asset fees are valued at the
      fill price; both round *up* to a tick-lot. A fee in any other asset
      (BNB discount) is counted and warned about rather than guessed. The
      position is left in whole lots, and the base-asset fee is reported as
      the gap between it and the account.
- [x] Confirmed in Demo Mode (2026-10-06, `--max-loss 1`): the floor tripped
      to CANCEL_ONLY on LOSS_LIMIT after 9.5 minutes at -1.006 USDT; the
      account had lost 1.019 USDT at the same point - a cent apart, where the
      previous run's engine said -0.05 against -3.02. SOL: engine 49 lots,
      account +0.0448, the gap being the base-asset fees reported.
- [ ] After the trip the quoter kept writing into the cancel-only breaker
      and the gate refused ~11/s (8098 in 12 min). That is the documented
      design (`APostTradeTripStopsTheNextTake`, and ON_HALT leaving a
      CANCEL_ONLY strategy's quotes alone), so it was left as is - but it
      floods the refusal counter and spends CPU. A quieter shape would be the
      quoter skipping *new* placements while new orders do not pass, keeping
      the quotes it has. A design decision, not a bug.
- [ ] The run was killed mid-way (session teardown), so no exit sweep ran;
      nothing was left working only because the breaker had already emptied
      the book. Same gap as the kill switch below.
- [ ] ~~**Fees are invisible to the engine.**~~ Engine P&L said -5392 tick-lots
      (-0.05 USDT); the account lost ~3.02 USDT - the difference is the 0.1%
      commission on 24.4 SOL traded. The base-asset fee on buys also leaves
      the engine's position (0.093 SOL) above what the account holds (+0.081
      SOL). So `--max-loss 1` could not have tripped on a 3 USDT loss.
      Binance's executionReport carries the commission (`n`, `N`); parse it,
      book it into the position and P&L, and let the loss floor see it.
- [ ] 204 of 205 cancels came back "unknown order" - nearly every withdrawal
      raced a fill or a finished leg. Harmless (reconciliation found no
      drift) but it is weight and messages spent; trace where they come from.
- [x] Order-count limits tracked: the gateway holds two more rolling budgets
      (100 per 10 s, 200,000 per day, from exchangeInfo's `rateLimits`),
      spends one from each per placement and per cancel-replace - never per
      cancel, measured on testnet as the venue does - adopts the venue's own
      `x-mbx-order-count-10s`/`-1d` from each answer, and refuses with
      `order_rate_limited` before a request that would earn `-1015`. The
      refusal reaches the quoter, whose backoff spaces out the next attempt.
- [x] **Kill switch.** Binance spot has no cancel-on-disconnect (not REST,
      not the WebSocket API, not the FIX Logon - only USD-M futures has a
      countdown auto-cancel), so it is ours: `serve --heartbeat-file F` touches
      F every second from the io_context thread and writes `stopped` only
      after its exit sweep; `exchange_tool watchdog --heartbeat-file F`
      withdraws every order carrying our prefix when a `running` heartbeat
      goes stale (5 s), once per outage, re-arming when it returns. Liveness
      is the file's mtime, so a torn read cannot fake either state.
- [x] Drilled on Demo Mode (2026-10-07): serve quoting with two orders
      resting, killed with TerminateProcess at 14:18:39.0 - no exit path ran.
      The watchdog declared it dead at 14:18:43.9 and cancelled `ex-4_1` (the
      venue's only order of ours) at 14:18:45.2: about 6 s unmanaged, and
      `account` then showed 0 working. The kill switch withdraws orders; it
      does not flatten - the run's -50 lots short stayed open.

### 25. One-hour Demo Mode run (2026-10-08) — position drift found and fixed

Everything on: heartbeat + watchdog, `--reconcile-ms 5000`, order-count
tracking, `--max-loss 10`. 10177 frames, 0 reconnects, 0 stream gaps; 1357
placements and 571 reprices, 0 refused by the gateway (~0.5 new orders/s,
under 100 per 10 s); 719 reconciliations, 0 orphans, 0 presumed gone; both
sweeps clean; the watchdog exited on the clean stop. Engine P&L -8.06 USDT
(7.86 of it fees) against the account's -8.10 at the same price.

- [x] **The position drifted 46 lots.** Venue `myTrades`: net -0.056 SOL over
      1375 trades; engine: -10 lots. 430 quotes were withdrawn while the venue
      was filling them; the engine's CANCEL retired the gate's ledger entry,
      and the fill that followed found nothing to book against - dropped from
      the position (P&L barely moved, since lots and cash dropped together).
      A second fault compounded it: the fill's side was inferred from the
      quoter, which defaulted to `bid` for an order it had let go. Fixed: the
      report's `S` is parsed, and `risk_gate::on_venue_fill` books whatever
      the ledger no longer holds on the venue's side.
- [x] Re-ran twice. Second hour: engine -11 lots vs venue +39 - a 50-lot gap,
      and surveillance counted 1044 executions to the venue's 1043: one of our
      orders was filled *inside the engine*, a fill the venue never made. The
      first hour showed the same 1-execution excess. Third hour, traced
      (`--log-level trace`): engine +8 lots, venue +8 lots, 1012 = 1012
      executions, no engine-printed trade - the venue-fill fix holds, and the
      internal fill is rare (2 of 3 hours) and not yet caught in a trace.
- [x] **The one-order gap, made harmless and self-identifying.** A fourth,
      traced run went 1 h 36 min with the position exact (-100 = -100, 1580 =
      1580 executions) and no engine-printed trade - 2 h 36 min traced in all,
      against one occurrence in each untraced hour. The evidence (one execution
      too many, one order's worth of gap) fits an engine-internal fill *and* a
      fill report delivered twice, and neither has been caught. Both are now
      guarded and counted: a fill whose venue trade id (`t`) was already booked
      is dropped (`venue_duplicate_fills`), and a sending session's gate does
      not book executions the engine prints (`ignored_engine_fills`). The next
      occurrence names its cause in the run summary and moves nothing.
- [x] **Caught (two-hour traced run, 2026-10-13): it was a self-cross.** All
      8 engine-printed executions were our new ask against our own resting bid
      (`ask aggressor=359 hit=358`). Bid 358 filled at the venue while its
      reprice was in flight; the router keeps tracking an order through a
      replace, so the engine-side withdrawal waited for the answer, while the
      quoter - told the bid had filled - repriced its ask straight through the
      bid still resting in the engine. The guard held: position +64 = +64,
      2493 venue trades + 8 ignored = 2501 executions, fees 13.19 USDT against
      the account's ~13.15. Fixed: a leg filled in full withdraws the order
      from the engine at once (if the new leg filled the order is done; if the
      old one did the replace will fail), and a replace answer that ends
      tracking withdraws too. The watchdog ran under WMI, outside serve's
      process tree, and exited on the clean stop.
- [x] Confirmed (traced two hours, 2026-10-13 14:01): no engine-printed
      trade, `ignored_engine_fills` 0, 2421 executions = 2421 booked. Two new
      findings. (1) The venue had 2422 trades and +66 lots against the
      engine's +16: `ex-3292` filled at 16:01:56.1, 0.6 s into the exit
      withdrawal, after the io_context - and with it the account stream - had
      stopped, so its report was never processed. Not an exposure, but the
      final position and P&L an operator reads were one order stale. Now the
      exit asks `myTrades` for anything above the newest trade id the session
      booked, keeps ours (an order lookup per trade), and reports each fill
      and the corrected position. (2) 3 orphans were cancelled, unnamed; the
      router now records their client ids and the summary lists them.
- [x] Traced two hours (2026-10-14 09:05): position exact (engine -42, venue
      -42 over 1725 trades, 85638 lots both sides), no engine-printed trade,
      no fill during the exit (so the exit accounting reported nothing). The
      two named orphans, `ex-503` and `ex-2493`, had both *filled*: their
      reports reached us at .484 and .101, but the venue's open-orders list
      still showed them at the next read - its list lags its stream, the
      mirror of the presumed-gone race. Such an order is now classed as a
      stale listing (withdrawn all the same, not counted as drift): the leg
      tracker remembers the last 64 orders it let go.
- [ ] **Deploy the watchdog apart from serve.** The fourth run died at 17:45:37
      with the session that launched it, and the watchdog - launched by the
      same session - died in the same instant. `ex-2023`, placed at 17:45:37.2,
      rested unmanaged and filled six minutes later. The switch only protects
      if it does not share serve's process tree: run it under its own
      supervisor (a service, a scheduled task, systemd), ideally on another
      host.
- [x] The traced hour's 2 "presumed gone" were fills whose reports landed 3
      and 8 ms after the reconciliation read: the read is ordered against our
      requests, not against the account stream. Now an order must be missing
      from two consecutive reads before it is retired.

### 26. Fault injection on Demo Mode (2026-10-14) — two recovery gaps, fixed

No admin rights for a firewall rule, so serve was *frozen* for 90 s with
`NtSuspendProcess` mid-run (13:56:28.9 - 13:57:58.9). What held: the watchdog
(running from a copied binary under WMI) declared serve hung after 4.3 s and
withdrew our orders, and re-armed on resume; the venue dropped both streams,
which reconnected (1 reconnect, 2 snapshots, 1 invalidation) and resubscribed in
1.3 s; the account-stream gap tripped the breaker to CANCEL_ONLY
(STALE_WORKING), as designed; reconciliation, sweeps and the clean exit all
held. What did not: venue -100 lots over 39 trades, engine -50 over 38. The
missing trade was a 50-lot *taker* sell at 13:57:59.458 - after the resume.

- [x] **Fills lost in a stream gap were never recovered.** Reconciliation
      repairs what is working, not what filled. `on_gap` - called once the
      stream is back - now also queues a `myTrades` read from the newest trade
      id booked; each trade of ours (attributed by the venue order ids our
      reports carried) is booked as a reported fill, once by trade id.
- [x] **The quoter priced off stale frames.** On resume the socket held 90 s
      of market; the quoter repriced off it and crossed. The feed watchdog
      cannot see this - frames are arriving, only old. New
      `--max-feed-lag-ms` (1000 in serve): a frame whose venue time lags the
      wall clock by more is not priced off; resting quotes are left alone.
- [x] Re-ran the 90 s freeze (15:01:12, MSVC ASan build): position exact
      (+4 = +4 over 356 trades, 17696 lots both sides); `stale_frames` 61 -
      the quoter skipped the frozen backlog instead of crossing; 2 stale
      listings and 0 orphans; watchdog withdrew at +4.6 s and re-armed. The
      account stream survived this freeze (0 gaps), so `fills_recovered` did
      not move - the recovery is unit-tested only.
- [x] 180 s freeze (15:36:48 - 15:39:48, account topped up to 0.21 SOL): the
      venue closed the account stream ("closed by peer"), which resubscribed
      in 1.2 s - 1 stream gap, so `on_gap` ran. Position exact (0 = 0 over
      570 trades, 28200 lots both sides). Nothing was lost to recover: the one
      fill in the freeze, 0.4 s in, sat in the socket buffer and was delivered
      on resume; the watchdog had pulled the rest at +5.1 s. The breaker stayed
      NORMAL, correctly - nothing was working at the gap. `stale_frames` 11.
      The trade-history read logged nothing on success, so it could not be
      seen to have run; it now logs one line with what it found.
- [ ] A lost fill recovered live needs the stream to drop *while* we have an
      order filling - not reproducible on demand by freezing (the watchdog
      empties the book first). Unit-tested; the log line will show it when it
      happens.

### 22. Interrupt handling on the live path — **fixed**

A Ctrl+C during `serve --send-orders` withdrew every working order and then
carried on trading for another ninety-five seconds, exiting on its own duration
rather than on the interrupt.

`ioc.stop()` does not cancel queued work, and the `ioc.restart()` that the
withdrawal leg used to get a running context cleared the stopped flag for the
feed, the quote timer and the duration timer as well. The withdrawal now runs on
a genuinely separate `io_context`, so the old handlers can never resume.

- [x] Fixed in `serve.cpp`, and confirmed against testnet: Ctrl+C to shutdown
      is now **202ms** and the record reads `HALTED`, where the same run
      previously quoted on for ninety-five seconds and exited on
      `duration elapsed`.

---

## P5 — Architecture review (2026-10-20)

A SOLID / clean-code pass over the whole tree. The bottom of the graph — `order_book`,
`execution`, the risk hooks — held up: no inheritance, no locks on the matching path,
narrow concepts, one file per rule. What did not hold up was concentrated in the live
path (`session/`, `serve`), which grew fastest, and in the docs, which drifted from it.
Everything below marked done builds and passes `ctest --preset windows-mingw-debug`
(2026-10-21). Not run: any sanitizer preset (none exists for MinGW, and none of this
touched concurrency), the benchmarks, or a testnet `serve`.

### 27. Documentation drift — **done**

- [x] A search-and-replace had left `EXCHANGE` where `order_book` belongs across
      `docs/`, `README.md`, this file and three CMake comments, and as
      `exchange::<member>` in ~20 source comments. All restored. `interview/` is
      untracked and was left alone; its paths predate the flat layout anyway.
- [x] `directory_layout.md` overview and dependency graph rebuilt from the real
      `target_link_libraries`; new `session/` and `simulation/` sections; the
      `app/` section no longer files session headers under it. Stale
      `@see app/live_*.hpp` repointed; CLAUDE.md's `market-data/` /
      `trading-engine/` paths fixed.
- [x] `test/app/` session suites (ten files) moved to `test/session/`.
- [x] Misplaced doc blocks in `live_session.hpp` reattached; reflow-broken comments in
      `gate.hpp`, `engine_partition.hpp`, `pool_growth.hpp`, `order_book/format.hpp`
      repaired; stale REDUCE comment in `matching_engine.cpp` and
      `EventKind::TRADE` fixed.
- [x] `command.hpp` and `engine_event.hpp` claimed their `assert` "survives an
      optimised build under `enable_hardening`". It does not — hardening never
      undefines `NDEBUG`. The comments now say so.
- [x] `test/trading-engine/format/trading_engine_format.test.cpp` was tracked but in no
      CMake source list; deleted (2026-10-21).

### 28. Matching-path hazards

- [ ] **Decision needed.** `order_book` still takes `order_pool`'s
      `pool_growth::CHAINED`, so a pool overrun allocates mid-cross. Making books
      `FIXED` is the invariant's answer, but not a free one: every depth increase the
      bridge seeds is a new anonymous node and a partial REDUCE drains from the front,
      so a level that oscillates accumulates nodes over a long `serve`. Under `FIXED`
      that ends in silently missing venue depth (and an `assert` in Debug). Options:
      (a) `FIXED` plus coalescing an ADD into an anonymous tail node; (b) `FIXED` for
      originated-flow books only, `CHAINED` stated explicitly for mirrored ones;
      (c) leave `CHAINED` and say so in CLAUDE.md's invariant.
- [x] `risk_gate::roll_back` is a `default`-less switch now, so a new command type
      is a `-Wswitch` warning there too.
- [x] `risk_gate` is `template <engine::event::command_sink Sink, ...>`. The concept
      moved from `strategy/concepts.hpp` to `event/command_sink.hpp`, below both
      users, so risk can state it without an edge to strategy.
- [x] `pool_growth` enumerators upper-cased (`CHAINED`, `FIXED`).

### 29. Edges the docs said did not exist — **done**

- [x] `strategy` no longer links `risk_management`. The backtest harness is its own
      `strategy_backtest` target (links strategy + simulation + risk + execution);
      CLAUDE.md lists `strategy ↔ risk_management` as a forbidden edge.
- [x] `trade`, `order_outcome`, `OutcomeType`, `reject_reason`, `OrderStatus` and
      `order_state` moved from `order_book/` to `orders/` (namespace unchanged), and
      their formatters to `orders/format.hpp`. `event` links `orders` + `core` only.
- [x] New `simulation/` module — depth bridge, fill model, queue position, resting
      source, scheduler, wire — in `exchange::simulation`. `session/` links it
      instead of reaching into `strategy/backtest`.

### 30. God objects on the live path — **done, one follow-up**

- [x] `session::venue_fill_book` (+ tests): the trade-id dedup ring, the venue-order
      map and the fill/fee valuation, out of `live_session`. The five
      `while (!submit) { pump(); yield(); }` loops are one `submit_until_taken`.
- [x] `serve.cpp` 2100 → ~700 lines: `serve_config`, `serve_shipper`, `serve_venue`,
      `serve_report` in `app::serve_detail`, declared in `serve_internal.hpp`. Four of
      the five copied timer coroutines are one `periodically()`.
- [x] `risk::hooks::pre_trade::fill_booking` (+ tests): position/ledger booking, fees
      and P&L out of `risk_gate`; the gate keeps the mark and the loss floor and
      forwards its public API unchanged. Header-only so `on_trade` keeps its inlining
      — run `BM_*` gate benchmarks before and after to confirm no regression.
- [x] `gate.hpp`'s 360 → 368-byte figure was stale; `gate_bytes` now reads **472**
      (480 with `gate_logger`), 2026-10-21. `BM_Gate` re-run alone the same day
      (`windows-msvc` Release) and the gate tables updated: the ~1.7x stayed, so it
      was not the combined filter. See #32.

### 31. Binance below the policy layer — **done, one follow-up**

- [x] `venue::order_encoder` concept; `venue::binance::encoder` models it;
      `session::basic_venue_gateway<Encoder>` holds only venue-neutral policy, with
      `venue_gateway` the Binance alias. `order_router<Sink, Gateway = venue_gateway>`.
      A stub-venue suite drives the real policy through a non-Binance encoder.
- [x] `live_session::on_trade_history` takes `venue::execution_report`s;
      `venue::binance::to_execution_report` is the adapter, called in `serve`.
- [x] The feeds: `market_data::depth_venue` (stream and snapshot endpoints, snapshot
      parse, error envelope, frame decoder, cadence) and `venue::account_stream`
      (endpoint, subscribe, event filter, report parse), each with a Binance model
      beside the venue's other wire code. `live_pipeline`, `run_live_feed`,
      `basic_live_feed_options`, `user_data_pipeline` and `run_user_data_feed` take the
      venue as a defaulted template parameter; `live_feed_options` is the Binance
      alias. `feed_venue_seam.test.cpp` instantiates both pipelines over stub venues.
      Behaviour is unchanged by construction but only a testnet `serve` exercises it.
- [ ] `gateway_limits` still defaults its order-count limits from
      `venue::binance::ORDERS_PER_10S` / `ORDERS_PER_DAY`; move them onto the encoder.

### 32. The sampled paths are ~1.7x their first recording

An isolated `windows-msvc` Release run (2026-10-21) put every `latency.fixture.hpp`
figure on the gate and the drain at 1.6-1.9x what
[performance.md](docs/performance.md#pre-trade-risk--measured) first recorded.
Over the same period the throughput benches on the matching path got faster
(`MatchThroughput/32768` 261 → 217 ns).

- [ ] **`risk_gate::inspect` is over budget at p99**: 81.5 ns against 50 (p50 20.8 →
      33.4). The batched submit is still 2.4x inside its 200 ns.
- [ ] **Attribute it.** The working tree is uncommitted, so `HEAD` is the
      pre-refactor build. Run `BM_GateLatency_LimitCheck` from a `HEAD` worktree and
      the working tree back to back to separate the refactor (`fill_booking`, the
      `Sink` template) from the growth before it (mp-units 2026-10-05, fees, modify,
      mass-cancel). If `HEAD` is already slow, bisect `gate.hpp`'s history.
- [ ] `BM_EnginePartitionLatency_Drain*` moved the same factor. It shares
      no code with the gate, so check the harness and the pinned core before
      blaming either path.
- [ ] `BM_MatchingEngine_TwoThreadPipeline/262144` read 315 ns against 262 in a
      combined run; re-run it alone.

### 33. A journalled drain pays ~190 ns per command for `fwrite`

`DrainJournalled` against `DrainNoJournal`, same batch of 64, `flush()` outside the
sample: p50 14.4 µs against 2.0 µs, p99 120 µs against 5.1 µs (2026-10-21). That is
the question `engine_partition_journal.bench.cpp` was written to answer. The
append is clearly measurable. The bench does not say how much of it is the
`FILE*` lock and how much is the copy.

- [ ] One batched append per drain, or `_fwrite_nolock` / `fwrite_unlocked`. The
      log is single-writer by contract. Either fix has to beat this bench.

---

## Housekeeping

- [ ] **`--log-backtrace` fills a ring nothing reads.** `enable_backtrace` puts every
      log call through spdlog's tracer mutex, and `core::logging::dump_backtrace` -
      the ring's only reader - has no caller (found by the 2026-10-21 coverage pass,
      which removed eight genuinely dead functions and kept this one). Either call it
      where a run fails (breaker trip, `serve` error exit) or remove the option, the
      setting and the function together.
- [ ] `README.md:90` — the Build section is `_TODO_`.
- [ ] `docs/architecture.md:137` claims `ModifyOrder` and `MarketDataUpdate` are
      current command types; only the latter half is true (see #3).
- [ ] `docs/performance.md` — none of the three throughput targets is measured
      yet. The benchmarks exist (`benchmark/execution/matching_engine.bench.cpp`,
      `benchmark/order_book/order_book.bench.cpp`); publish numbers against the budget so the
      "current gap" section stops being aspirational.

---

## Deliberately not taking from Emporia

- Its order book data structures (strictly worse than ours).
- Kafka/microservice decomposition — the wrong shape for a single-process
  low-latency engine. Their event-sourcing *discipline* (§6, §7) transfers; the
  transport doesn't.
- `BigDecimal` anywhere near the matching path.
