#pragma once

#include "symbol_replay.hpp"

#include <QAbstractListModel>
#include <QByteArray>
#include <QHash>
#include <QString>
#include <QVariant>
#include <QVector>

#include <memory>
#include <span>

namespace exchange::viewer {

/**
 * @brief The watchlist: one row per replayed symbol, quote-board style.
 *
 * Rows are rebuilt from the replays on every @c refresh and nothing is cached
 * beyond the strings, so the board cannot disagree with the ladder - both read
 * the same @c symbol_replay on the same tick. Insertions are the only
 * structural change, and they happen when the user adds a symbol, not while a
 * capture plays.
 */
class market_watch_model final : public QAbstractListModel {
	Q_OBJECT

public:
	enum role : int {
		SymbolRole = Qt::UserRole + 1,
		BidRole,
		AskRole,
		SpreadRole,
		ChangeRole,
		TrendRole,
		DirectionRole,
		LiveRole,
		SelectedRole,
	};

	explicit market_watch_model(QObject *parent = nullptr);

	[[nodiscard]] int rowCount(const QModelIndex &parent) const override;
	[[nodiscard]] QVariant data(const QModelIndex &index,
								int role_id) const override;
	[[nodiscard]] QHash<int, QByteArray> roleNames() const override;

	void refresh(std::span<const std::unique_ptr<symbol_replay>> symbols,
				 int selected);

private:
	struct row {
		QString symbol;
		QString bid;
		QString ask;
		QString spread;
		QString change;
		int trend      = 0;
		int direction  = 0;
		bool is_live   = false;
		bool is_chosen = false;
	};

	QVector<row> rows_;
};

} // namespace exchange::viewer
