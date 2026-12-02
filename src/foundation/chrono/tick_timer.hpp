#pragma once

#include "elapsed_timer.hpp"
#include "tick_clock.hpp"

namespace exchange::foundation::chrono {

/// For spans timed on the hot path, such as once per message: on macOS,
/// @c steady_clock costs about a tenth of a pipelined request; see
/// @c tick_clock.
using tick_timer = basic_elapsed_timer<tick_clock>;

} // namespace exchange::foundation::chrono
