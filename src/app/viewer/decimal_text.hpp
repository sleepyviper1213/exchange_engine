#pragma once

#include "core/scaled/decimal.hpp"

#include <QString>

#include <cstdint>

namespace exchange::viewer {

[[nodiscard]] inline QString decimal_text(std::int64_t scaled, int decimals) {
	return QString::fromStdString(core::scaled::to_decimal(scaled, decimals));
}

} // namespace exchange::viewer
