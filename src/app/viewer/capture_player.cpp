#include "capture_player.hpp"

#include "decimal_text.hpp"
#include "orders/types.hpp"

#include <QDateTime>
#include <QTimeZone>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <utility>

namespace exchange::viewer {
namespace {

constexpr double NS_PER_MS          = 1.0e6;
constexpr std::int64_t NS_PER_SECOND = 1'000'000'000;

} // namespace

capture_player::capture_player(QObject *parent) : QObject(parent) {
	timer_.setTimerType(Qt::PreciseTimer);
	timer_.setInterval(TICK_MS);
	connect(&timer_, &QTimer::timeout, this, &capture_player::tick);
}

capture_player::~capture_player() = default;

const symbol_replay *capture_player::current() const noexcept {
	if (selected_ < 0 || selected_ >= symbol_count()) return nullptr;
	return symbols_[static_cast<std::size_t>(selected_)].get();
}

bool capture_player::is_live() const noexcept {
	const symbol_replay *s = current();
	return s != nullptr && s->is_live();
}

qreal capture_player::progress() const noexcept {
	const symbol_replay *s = current();
	return s != nullptr ? s->progress() : 0.0;
}

QString capture_player::selected_name() const {
	const symbol_replay *s = current();
	return s != nullptr ? QString::fromStdString(s->name()) : QString();
}

QString capture_player::event_time() const {
	const symbol_replay *s = current();
	if (s == nullptr || s->last_event_ns() == 0) return QStringLiteral("-");
	return QDateTime::fromMSecsSinceEpoch(
			   static_cast<qint64>(static_cast<double>(s->last_event_ns()) /
								   NS_PER_MS),
			   QTimeZone::utc())
		.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"));
}

QString capture_player::sequence() const {
	const symbol_replay *s = current();
	if (s == nullptr || !s->is_live()) return QStringLiteral("-");
	return QString::number(
		static_cast<qlonglong>(s->reconstructor().last_sequence()));
}

qulonglong capture_player::applied() const noexcept {
	const symbol_replay *s = current();
	return s != nullptr ? s->reconstructor().stats().applied : 0;
}

qulonglong capture_player::discarded() const noexcept {
	const symbol_replay *s = current();
	return s != nullptr ? s->reconstructor().stats().discarded : 0;
}

qulonglong capture_player::buffered() const noexcept {
	const symbol_replay *s = current();
	return s != nullptr ? s->reconstructor().stats().buffered : 0;
}

qulonglong capture_player::gaps() const noexcept {
	const symbol_replay *s = current();
	return s != nullptr ? s->reconstructor().stats().gaps : 0;
}

qulonglong capture_player::crosses() const noexcept {
	const symbol_replay *s = current();
	return s != nullptr ? s->reconstructor().crosses() : 0;
}

qulonglong capture_player::malformed() const noexcept {
	const symbol_replay *s = current();
	return s != nullptr ? s->malformed() : 0;
}

int capture_player::trend() const noexcept {
	const symbol_replay *s = current();
	return s != nullptr ? s->trend() : 0;
}

void capture_player::set_timeframe(int seconds) {
	timeframe_s_ = std::max(1, seconds);
	for (auto &s : symbols_)
		s->set_timeframe(static_cast<std::int64_t>(timeframe_s_) *
						 NS_PER_SECOND);
	refresh();
}

void capture_player::set_speed(qreal speed) {
	speed_ = std::clamp(speed, 0.0625, 256.0);
	emit changed();
}

void capture_player::fail(QString message) {
	error_ = std::move(message);
	emit changed();
}

bool capture_player::addSymbol(const QString &name, const QUrl &capture,
							   const QUrl &snapshot, int price_decimals,
							   int qty_decimals) {
	error_.clear();
	if (!capture.isLocalFile() || !snapshot.isLocalFile()) {
		fail(QStringLiteral("choose a capture file and a snapshot file"));
		return false;
	}

	auto opened = open_symbol(name.toStdString(),
							  capture.toLocalFile().toStdWString(),
							  snapshot.toLocalFile().toStdWString(),
							  price_decimals,
							  qty_decimals);
	if (!opened) {
		fail(QString::fromStdString(opened.error()));
		return false;
	}

	// A new symbol starts at the beginning, so the others must too or the
	// shared clock would be asking it for events it has not been shown yet.
	(*opened)->set_timeframe(static_cast<std::int64_t>(timeframe_s_) *
							 NS_PER_SECOND);
	symbols_.push_back(std::move(*opened));
	if (selected_ < 0) selected_ = 0;
	restart_all();
	return true;
}

void capture_player::clear() {
	timer_.stop();
	symbols_.clear();
	selected_    = -1;
	has_clock_   = false;
	is_finished_ = false;
	error_.clear();
	refresh();
}

void capture_player::select(int index) {
	if (index < 0 || index >= symbol_count()) return;
	selected_ = index;
	refresh();
}

void capture_player::restart_all() {
	timer_.stop();
	for (auto &s : symbols_) s->restart();
	has_clock_   = false;
	clock_ns_    = 0;
	is_finished_ = false;
	refresh();
}

void capture_player::play() {
	if (symbols_.empty()) return;
	if (is_finished_) restart_all();
	wall_.restart();
	timer_.start();
	emit changed();
}

void capture_player::pause() {
	timer_.stop();
	emit changed();
}

void capture_player::rewind() {
	if (!symbols_.empty()) restart_all();
}

void capture_player::tick() {
	const qint64 elapsed = wall_.nsecsElapsed();
	wall_.restart();

	if (!has_clock_) {
		// Earliest event across every symbol, so none of them starts late.
		std::optional<std::int64_t> first;
		for (auto &s : symbols_)
			if (const auto at = s->next_time())
				first = first ? std::min(*first, *at) : *at;
		if (first) {
			clock_ns_  = *first;
			has_clock_ = true;
		}
	} else {
		clock_ns_ += static_cast<std::int64_t>(static_cast<double>(elapsed) *
											   speed_);
	}

	bool is_any_left = false;
	if (has_clock_)
		for (auto &s : symbols_) {
			s->advance_to(clock_ns_);
			is_any_left = is_any_left || s->next_time().has_value();
		}

	if (!is_any_left) {
		is_finished_ = true;
		timer_.stop();
	}
	refresh();
}

void capture_player::step() {
	if (symbols_.empty()) return;
	timer_.stop();

	// One event, from whichever symbol is due next, so stepping preserves the
	// order the shared clock would have applied them in.
	symbol_replay *due = nullptr;
	std::int64_t due_at = std::numeric_limits<std::int64_t>::max();
	for (auto &s : symbols_)
		if (const auto at = s->next_time(); at && *at < due_at) {
			due    = s.get();
			due_at = *at;
		}

	if (due == nullptr) {
		is_finished_ = true;
	} else {
		clock_ns_  = due_at;
		has_clock_ = true;
		(void)due->step();
	}
	refresh();
}

void capture_player::refresh() {
	watch_.refresh(symbols_, selected_);

	const symbol_replay *s = current();
	if (s == nullptr) {
		bids_.clear();
		asks_.clear();
		best_bid_ = best_ask_ = spread_ = mid_ = QStringLiteral("-");
		bid_value_ = ask_value_ = 0.0;
		candles_.clear();
		emit changed();
		return;
	}

	const market_data::l2_book &book = s->book();
	const int places                 = s->price_decimals();
	bids_.assign(book.bid_levels(), places, s->qty_decimals());
	asks_.assign(book.ask_levels(), places, s->qty_decimals());

	const auto bid = book.best_bid();
	const auto ask = book.best_ask();
	best_bid_      = bid ? decimal_text(scaled_of(*bid), places)
						 : QStringLiteral("-");
	best_ask_      = ask ? decimal_text(scaled_of(*ask), places)
						 : QStringLiteral("-");
	if (bid && ask) {
		const std::int64_t b = scaled_of(*bid);
		const std::int64_t a = scaled_of(*ask);
		spread_              = decimal_text(a - b, places);
		// (b + a) / 2 kept exact by moving one decimal into the integer part.
		mid_ = decimal_text((b + a) * 5, places + 1);
	} else {
		spread_ = QStringLiteral("-");
		mid_    = QStringLiteral("-");
	}

	const double scale = std::pow(10.0, static_cast<double>(places));
	bid_value_         = bid ? static_cast<double>(scaled_of(*bid)) / scale : 0.0;
	ask_value_         = ask ? static_cast<double>(scaled_of(*ask)) / scale : 0.0;

	const std::vector<candle> &bars = s->candles();
	const std::size_t first =
		bars.size() > CANDLE_SHOWN ? bars.size() - CANDLE_SHOWN : 0;
	candles_.clear();
	candles_.reserve(static_cast<qsizetype>((bars.size() - first) * 5));
	for (std::size_t i = first; i < bars.size(); ++i) {
		candles_.push_back(static_cast<double>(bars[i].bucket_ns) / 1.0e9);
		candles_.push_back(bars[i].open);
		candles_.push_back(bars[i].high);
		candles_.push_back(bars[i].low);
		candles_.push_back(bars[i].close);
	}
	emit changed();
}

} // namespace exchange::viewer
