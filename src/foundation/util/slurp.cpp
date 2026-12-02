#include "slurp.hpp"

#include <fstream>
#include <sstream>

namespace exchange::foundation::util {
std::string slurp(const std::filesystem::path &path) {
	std::ifstream in(path, std::ios::binary);
	std::ostringstream ss;
	ss << in.rdbuf();
	return ss.str();
}
} // namespace exchange::foundation::util