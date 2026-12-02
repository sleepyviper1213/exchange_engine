#pragma once

#include "market_data/l2_book.hpp"

#include <QAbstractListModel>
#include <QByteArray>
#include <QHash>
#include <QString>
#include <QVariant>
#include <QVector>

#include <cstddef>
#include <cstdint>
#include <span>

namespace exchange::viewer {

/**
 * @brief One side of the published depth, as a fixed-height list for QML.
 *
 * The row count never changes - rows past the book's depth are blank rather
 * than removed - so a refresh is a @c dataChanged over the whole range and the
 * view never has to insert or delete a delegate. A ladder repaints on nearly
 * every frame of a live capture; structural model changes there would cost more
 * than the data does.
 *
 * Holds copies of the levels, never a span into the @c l2_book: the book belongs
 * to the reconstructor, and the viewer observes it without keeping a reference
 * to storage another object is free to rewrite.
 */
class ladder_model final : public QAbstractListModel {
	Q_OBJECT

public:
	enum role : int {
		PriceRole = Qt::UserRole + 1,
		QtyRole,
		CumulativeRole,
		ShareRole,
		FilledRole,
	};

	explicit ladder_model(int rows, QObject *parent = nullptr);

	[[nodiscard]] int rowCount(const QModelIndex &parent) const override;
	[[nodiscard]] QVariant data(const QModelIndex &index,
								int role_id) const override;
	[[nodiscard]] QHash<int, QByteArray> roleNames() const override;

	void assign(std::span<const market_data::l2_book::price_level> levels,
				int price_decimals, int qty_decimals);
	void clear();

private:
	struct row {
		QString price;
		QString qty;
		QString cumulative;
		double share = 0.0;
		bool is_filled = false;
	};

	QVector<row> rows_;
};

} // namespace exchange::viewer
