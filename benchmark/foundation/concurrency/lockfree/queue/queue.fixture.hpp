#pragma once

#include "foundation/concurrency/affinity.hpp"
#include "foundation/util/predicate_ref.hpp"

#include <atomic>
#include <concepts>
#include <thread>
#include <utility>

namespace util {
namespace affinity = exchange::foundation::concurrency::affinity;
namespace util     = exchange::foundation::util;

inline constexpr size_t kQueueCapacity = 1UL << 14UL;

/**
 * topology-driven core placement for the producer and consumer, resolved once.
 * The allocator puts each on its own physical core where the hardware allows,
 * so the two roles do not share one core's L1/L2 yet still pay real cross-core
 * coherency traffic - no hand-picked core numbers or sibling-numbering
 * assumptions. Reserved at normal priority: these benchmarks measure the
 * queue, not the scheduler, and boosting pinned spin-wait threads only
 * distorts that (see priority_compare.cpp, which studies the normal-vs-high
 * effect head-on). Reserving here (function-local static) keeps a single
 * shared assignment across every benchmark in the TU.
 */
[[nodiscard]] inline affinity::core_allocator &bench_cores() {
	static affinity::core_allocator cores = [] {
		affinity::core_allocator c(affinity::discover());
		(void)c.reserve("producer");
		(void)c.reserve("consumer");
		return c;
	}();
	return cores;
}

/**
 * @brief Pin the calling thread to the reserved "consumer" core.
 *
 * The multi-threaded queue benchmarks run their consume loop on the benchmark's
 * own (main) thread, while spawn_single_producer()/spawn_batch_producer() pin
 * the producer to the "producer" core. Both roles must claim their reserved
 * core for the pairing to be honoured - call this at the top of a consumer
 * benchmark body, mirroring the producer's self-pin.
 *
 * Skipping it leaves the consumer floating, so the scheduler is free to place
 * it on the producer's core (or its SMT sibling); the cross-core hand-off then
 * degrades into a same-core ping-pong. That not only distorts the measurement
 * these benchmarks exist to take, it starves the pre-calibrated consume loop:
 * under a fixed @c --benchmark_min_time the iteration count is chosen from a
 * fast calibration run, so a slow timed run overruns the target wall-clock by
 * an order of magnitude.
 *
 * @note Best-effort, matching the producer pin: a failure only costs
 *       measurement stability, so the return value is intentionally discarded.
 */
inline void pin_consumer_thread() {
	(void)bench_cores().pin_this_thread_to("consumer");
}

/**
 * @brief Spawn a core-pinned producer that enqueues an increasing integer
 *        sequence until @p done is observed.
 *
 * @tparam T Element type produced; must be default-constructible and support
 *         @c operator++.
 * @tparam Enqueue Callable modelling @c bool(const T&): the queue's
 * non-blocking push, returning @c true once the element is accepted and @c
 * false when the queue is full. Taken as a callable rather than a @c
 * &Queue::push member pointer because every queue's push is either overloaded
 *         (@c try_enqueue, @c push) or a variadic template (@c write,
 *         @c try_emplace), so its address is ambiguous/unformable; a lambda
 *         resolves the exact overload at the call site.
 * @param done Stop flag observed with acquire ordering.
 * @param enqueue Non-blocking push operation, e.g. `[&](const T& v){ return
 * q.push(v); }`.
 * @return The running producer thread; hand it to stop_producer() to join.
 *
 * @pre @p enqueue must fail fast (never block) when the queue is full, so the
 *      loop can re-check @p done and exit.
 */
template <typename T, std::predicate<const T &> Enqueue>
std::thread spawn_single_producer(std::atomic<bool> &done, Enqueue enqueue) {
	return std::thread{[&done, enqueue = std::move(enqueue)] {
		// Best-effort pin; a failure only costs measurement stability.
		(void)bench_cores().pin_this_thread_to("producer");

		for (T value{};; ++value) {
			if (done.load(std::memory_order_acquire)) return;

			while (!enqueue(value))
				if (done.load(std::memory_order_acquire)) return;
		}
	}};
}

/**
 * @brief Signal the producer to stop, drain any leftover elements, then join.
 *
 * @tparam T Element type used for the throwaway drain sink.
 *
 * @param done Stop flag; released before draining so the producer observes it.
 * @param producer Thread returned by spawn_single_producer().
 * @param dequeue_to Non-blocking pop operation, e.g. `[&](T& out){ return
 * q.pop(out); }`.
 *
 * @post @p producer is joined and the queue is drained empty.
 *
 * @note A borrowed predicate is safe *here*, unlike in @c
 *       spawn_single_producer, for the reason that decides every such choice:
 *       this calls its argument and returns, so the caller's temporary lambda
 *       outlives every call made through the reference.
 */
template <typename T>
void stop_producer(std::atomic<bool> &done, std::thread &producer,
				   util::predicate_ref<T &> dequeue_to) {
	done.store(true, std::memory_order_release);

	for (T sink{}; dequeue_to(sink);) {}

	producer.join();
}
} // namespace util
