#include "ladder_model.hpp"

#include "core/scaled/decimal.hpp"
#include "orders/types.hpp"

#include <QModelIndex>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace exchange::viewer {

ladder_model::ladder_model(int rows, QObject *parent)
	: QAbstractListModel(parent), rows_(rows) {}

int ladder_model::rowCount(const QModelIndex &parent) const {
	return parent.isValid() ? 0 : static_cast<int>(rows_.size());
}

QVariant ladder_model::data(const QModelIndex &index, int role_id) const {
	if (!index.isValid() || index.row() < 0 || index.row() >= rows_.size())
		return {};
	const row &r = rows_[index.row()];
	switch (role_id) {
	case PriceRole: return r.price;
	case QtyRole: return r.qty;
	case CumulativeRole: return r.cumulative;
	case ShareRole: return r.share;
	case FilledRole: return r.is_filled;
	default: return {};
	}
}

QHash<int, QByteArray> ladder_model::roleNames() const {
	return {
		{PriceRole, "price"},
		{QtyRole, "qty"},
		{CumulativeRole, "cumulative"},
		{ShareRole, "share"},
		{FilledRole, "filled"},
	};
}

void ladder_model::assign(
	std::span<const market_data::l2_book::price_level> levels,
	int price_decimals, int qty_decimals) {
	const auto visible = std::min(levels.size(), static_cast<std::size_t>(rows_.size()));
	std::int64_t deepest = 1;
	for (std::size_t i = 0; i < visible; ++i)
		deepest = std::max(deepest, scaled_of(levels[i].qty));

	std::int64_t running = 0;
	for (std::size_t i = 0; i < static_cast<std::size_t>(rows_.size()); ++i) {
		row &r = rows_[static_cast<qsizetype>(i)];
		if (i >= visible) {
			r = row{};
			continue;
		}
		const std::int64_t qty = scaled_of(levels[i].qty);
		running += qty;
		r.price      = QString::fromStdString(
            core::scaled::to_decimal(scaled_of(levels[i].price),
									 price_decimals));
		r.qty        = QString::fromStdString(
            core::scaled::to_decimal(qty, qty_decimals));
		r.cumulative = QString::fromStdString(
			core::scaled::to_decimal(running, qty_decimals));
		r.share     = static_cast<double>(qty) / static_cast<double>(deepest);
		r.is_filled = true;
	}
	if (!rows_.isEmpty())
		emit dataChanged(index(0), index(static_cast<int>(rows_.size()) - 1));
}

void ladder_model::clear() {
	assign({}, 0, 0);
}

} // namespace exchange::viewer
