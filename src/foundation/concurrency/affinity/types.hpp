#pragma once
#include <limits>

namespace exchange::foundation::concurrency::affinity {

/// Logical CPU index in the operating system's own numbering (what
/// sched_setaffinity / SetThreadAffinityMask address). One per hardware thread;
/// SMT siblings are distinct core_ids that share a physical core.
using core_id = unsigned;

/// Sentinel meaning "no specific core" - an unset reservation or a request to
/// leave affinity untouched.
inline constexpr core_id NO_CORE = std::numeric_limits<core_id>::max();
} // namespace exchange::foundation::concurrency::affinity