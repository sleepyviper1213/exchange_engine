#pragma once

#include "ladder_model.hpp"
#include "market_watch_model.hpp"
#include "symbol_replay.hpp"

#include <QElapsedTimer>
#include <QList>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QUrl>
#include <qqmlintegration.h>

#include <cstdint>
#include <memory>
#include <vector>

namespace exchange::viewer {

/**
 * @brief Plays one or more depth captures on a shared clock and exposes the
 *        selected symbol, plus the watchlist, to QML.
 *
 * @par Read-only, by construction
 * The only input is @c slurp over two files per symbol and the only state is a
 * private @c depth_reconstructor each. Nothing links the trading engine, nothing
 * opens a socket, and no path writes to disk - so the viewer cannot perturb a
 * venue session, and a bug in it cannot corrupt a journal. It sits above
 * @c market_data and beside everything else, which is the same edge
 * @c exchange_tool replay has.
 *
 * @par Why the reconstructor and not a decode loop
 * It is the sequencer that says whether the ladder is meaningful: a gap, a
 * discarded pre-snapshot frame or a cross changes the book, and a viewer that
 * painted raw diffs would draw a confident picture of the wrong market.
 * @see app/tool/commands/replay.cpp for the argument in full.
 *
 * @par Time
 * One clock for every symbol, started at the earliest event any of them holds
 * and scaled by @c speed, so the watchlist rows describe the same instant and a
 * pause in a recording is a pause on screen. Everything runs on the GUI thread:
 * a frame costs microseconds to decode and apply, far under the 16 ms tick.
 */
class capture_player final : public QObject {
	Q_OBJECT
	QML_NAMED_ELEMENT(CapturePlayer)

	Q_PROPERTY(QObject *bids READ bids CONSTANT)
	Q_PROPERTY(QObject *asks READ asks CONSTANT)
	Q_PROPERTY(QObject *watch READ watch CONSTANT)
	Q_PROPERTY(bool loaded READ is_loaded NOTIFY changed)
	Q_PROPERTY(bool playing READ is_playing NOTIFY changed)
	Q_PROPERTY(bool live READ is_live NOTIFY changed)
	Q_PROPERTY(bool finished READ is_finished NOTIFY changed)
	Q_PROPERTY(qreal speed READ speed WRITE set_speed NOTIFY changed)
	Q_PROPERTY(qreal progress READ progress NOTIFY changed)
	Q_PROPERTY(int symbolCount READ symbol_count NOTIFY changed)
	Q_PROPERTY(int selected READ selected NOTIFY changed)
	Q_PROPERTY(QString selectedName READ selected_name NOTIFY changed)
	Q_PROPERTY(QString error READ error NOTIFY changed)
	Q_PROPERTY(QString bestBid READ best_bid NOTIFY changed)
	Q_PROPERTY(QString bestAsk READ best_ask NOTIFY changed)
	Q_PROPERTY(QString spread READ spread NOTIFY changed)
	Q_PROPERTY(QString mid READ mid NOTIFY changed)
	Q_PROPERTY(QString eventTime READ event_time NOTIFY changed)
	Q_PROPERTY(QString sequence READ sequence NOTIFY changed)
	Q_PROPERTY(qulonglong applied READ applied NOTIFY changed)
	Q_PROPERTY(qulonglong discarded READ discarded NOTIFY changed)
	Q_PROPERTY(qulonglong buffered READ buffered NOTIFY changed)
	Q_PROPERTY(qulonglong gaps READ gaps NOTIFY changed)
	Q_PROPERTY(qulonglong crosses READ crosses NOTIFY changed)
	Q_PROPERTY(qulonglong malformed READ malformed NOTIFY changed)
	Q_PROPERTY(QList<double> candles READ candles NOTIFY changed)
	Q_PROPERTY(int timeframe READ timeframe WRITE set_timeframe NOTIFY changed)
	Q_PROPERTY(qreal bidValue READ bid_value NOTIFY changed)
	Q_PROPERTY(qreal askValue READ ask_value NOTIFY changed)
	Q_PROPERTY(int trend READ trend NOTIFY changed)

public:
	explicit capture_player(QObject *parent = nullptr);
	~capture_player() override;

	[[nodiscard]] QObject *bids() noexcept { return &bids_; }
	[[nodiscard]] QObject *asks() noexcept { return &asks_; }
	[[nodiscard]] QObject *watch() noexcept { return &watch_; }
	[[nodiscard]] bool is_loaded() const noexcept { return !symbols_.empty(); }
	[[nodiscard]] bool is_playing() const noexcept { return timer_.isActive(); }
	[[nodiscard]] bool is_live() const noexcept;
	[[nodiscard]] bool is_finished() const noexcept { return is_finished_; }
	[[nodiscard]] qreal speed() const noexcept { return speed_; }
	[[nodiscard]] qreal progress() const noexcept;
	[[nodiscard]] int symbol_count() const noexcept {
		return static_cast<int>(symbols_.size());
	}
	[[nodiscard]] int selected() const noexcept { return selected_; }
	[[nodiscard]] QString selected_name() const;
	[[nodiscard]] QString error() const { return error_; }
	[[nodiscard]] QString best_bid() const { return best_bid_; }
	[[nodiscard]] QString best_ask() const { return best_ask_; }
	[[nodiscard]] QString spread() const { return spread_; }
	[[nodiscard]] QString mid() const { return mid_; }
	[[nodiscard]] QString event_time() const;
	[[nodiscard]] QString sequence() const;
	[[nodiscard]] qulonglong applied() const noexcept;
	[[nodiscard]] qulonglong discarded() const noexcept;
	[[nodiscard]] qulonglong buffered() const noexcept;
	[[nodiscard]] qulonglong gaps() const noexcept;
	[[nodiscard]] qulonglong crosses() const noexcept;
	[[nodiscard]] qulonglong malformed() const noexcept;
	/// Five numbers per bar - bucket start in epoch seconds, then OHLC.
	[[nodiscard]] QList<double> candles() const { return candles_; }
	[[nodiscard]] int timeframe() const noexcept { return timeframe_s_; }
	[[nodiscard]] qreal bid_value() const noexcept { return bid_value_; }
	[[nodiscard]] qreal ask_value() const noexcept { return ask_value_; }
	[[nodiscard]] int trend() const noexcept;

	void set_speed(qreal speed);
	void set_timeframe(int seconds);

	Q_INVOKABLE bool addSymbol(const QString &name, const QUrl &capture,
							   const QUrl &snapshot, int price_decimals,
							   int qty_decimals);
	Q_INVOKABLE void clear();
	Q_INVOKABLE void select(int index);
	Q_INVOKABLE void play();
	Q_INVOKABLE void pause();
	Q_INVOKABLE void step();
	Q_INVOKABLE void rewind();

signals:
	void changed();

private:
	void tick();
	void restart_all();
	[[nodiscard]] const symbol_replay *current() const noexcept;
	void refresh();
	void fail(QString message);

	static constexpr int LADDER_ROWS = 14;
	static constexpr int TICK_MS     = 16;
	static constexpr std::size_t CANDLE_SHOWN = 240;

	ladder_model bids_{LADDER_ROWS};
	ladder_model asks_{LADDER_ROWS};
	market_watch_model watch_;
	QTimer timer_;
	QElapsedTimer wall_;

	std::vector<std::unique_ptr<symbol_replay>> symbols_;
	int selected_ = -1;

	std::int64_t clock_ns_ = 0;
	bool has_clock_        = false;
	bool is_finished_      = false;
	qreal speed_           = 1.0;

	QString best_bid_ = QStringLiteral("-");
	QString best_ask_ = QStringLiteral("-");
	QString spread_   = QStringLiteral("-");
	QString mid_      = QStringLiteral("-");
	QString error_;
	QList<double> candles_;
	int timeframe_s_  = 5;
	qreal bid_value_  = 0.0;
	qreal ask_value_  = 0.0;
};

} // namespace exchange::viewer
