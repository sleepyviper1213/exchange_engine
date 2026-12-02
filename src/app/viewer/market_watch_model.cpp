#include "market_watch_model.hpp"

#include "decimal_text.hpp"
#include "orders/types.hpp"

#include <QModelIndex>

#include <cstddef>
#include <cstdint>

namespace exchange::viewer {

market_watch_model::market_watch_model(QObject *parent)
	: QAbstractListModel(parent) {}

int market_watch_model::rowCount(const QModelIndex &parent) const {
	return parent.isValid() ? 0 : static_cast<int>(rows_.size());
}

QVariant market_watch_model::data(const QModelIndex &index, int role_id) const {
	if (!index.isValid() || index.row() < 0 || index.row() >= rows_.size())
		return {};
	const row &r = rows_[index.row()];
	switch (role_id) {
	case SymbolRole: return r.symbol;
	case BidRole: return r.bid;
	case AskRole: return r.ask;
	case SpreadRole: return r.spread;
	case ChangeRole: return r.change;
	case TrendRole: return r.trend;
	case DirectionRole: return r.direction;
	case LiveRole: return r.is_live;
	case SelectedRole: return r.is_chosen;
	default: return {};
	}
}

QHash<int, QByteArray> market_watch_model::roleNames() const {
	return {
		{SymbolRole, "symbol"},
		{BidRole, "bid"},
		{AskRole, "ask"},
		{SpreadRole, "spread"},
		{ChangeRole, "change"},
		{TrendRole, "trend"},
		{DirectionRole, "direction"},
		{LiveRole, "live"},
		{SelectedRole, "chosen"},
	};
}

void market_watch_model::refresh(
	std::span<const std::unique_ptr<symbol_replay>> symbols, int selected) {
	const auto count = static_cast<int>(symbols.size());
	if (count != rows_.size()) {
		beginResetModel();
		rows_.resize(count);
		endResetModel();
	}

	for (int i = 0; i < count; ++i) {
		const symbol_replay &s = *symbols[static_cast<std::size_t>(i)];
		row &r                 = rows_[i];
		const auto bid         = s.book().best_bid();
		const auto ask         = s.book().best_ask();
		const int places       = s.price_decimals();

		r.symbol = QString::fromStdString(s.name());
		r.bid    = bid ? decimal_text(scaled_of(*bid), places)
					   : QStringLiteral("-");
		r.ask    = ask ? decimal_text(scaled_of(*ask), places)
					   : QStringLiteral("-");
		r.spread = bid && ask
					   ? decimal_text(scaled_of(*ask) - scaled_of(*bid), places)
					   : QStringLiteral("-");

		const auto change = s.change_percent();
		r.change = change ? QString::asprintf("%+.2f%%", *change)
						  : QStringLiteral("-");
		r.direction = !change ? 0 : (*change > 0 ? 1 : (*change < 0 ? -1 : 0));
		r.trend     = s.trend();
		r.is_live   = s.is_live();
		r.is_chosen = i == selected;
	}
	if (count > 0) emit dataChanged(index(0), index(count - 1));
}

} // namespace exchange::viewer
