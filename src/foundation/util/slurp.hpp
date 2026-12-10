#pragma once
#include "foundation/config.hpp"

#include <string>
#include <filesystem>

namespace exchange::foundation::util{
/**
 * @brief Read an entire file into a string.
 * @param path Filesystem path to read.
 * @return The file contents (empty if the file is missing or empty).
 */
EXCHANGE_EXPORT std::string slurp(const std::filesystem::path &path);
}