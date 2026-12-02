#include "counted.hpp"

namespace exchange::foundation::util{
// Single shared definition; the header only declares it (exported) so every
// module links to this one instance.
std::atomic<int> counted::alive{0};

counted::counted() noexcept { alive.fetch_add(1); }

counted::counted(int v) noexcept : value(v) { alive.fetch_add(1); }

counted::counted(const counted &o) noexcept : value(o.value) {
	alive.fetch_add(1);
}

counted::counted(counted &&o) noexcept : value(o.value) { alive.fetch_add(1); }

counted::~counted() { alive.fetch_sub(1); }
} // namespace exchange::util
