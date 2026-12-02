// The driver for toolchains with no libFuzzer: run a harness over files.
//
// MinGW GCC ships no fuzzing runtime, and neither does AppleClang, but every
// harness is still worth compiling there - a harness that only builds in the
// fuzz tree rots - and every input a fuzzer has ever saved is still worth
// running. So this takes the arguments libFuzzer would and does the one thing
// that needs no runtime: call LLVMFuzzerTestOneInput once per input.
//
// That makes fuzz/corpus/ a regression suite on every toolchain. A crash a
// libFuzzer run found on MSVC is checked in as a file, and from then on every
// `ctest` on MinGW replays it.

#include <fmt/format.h>
#include <fmt/std.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string_view>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data,
									  std::size_t size);

namespace {

/// @brief Every regular file named by @p arguments, directories expanded one
///        level and sorted so a failure reproduces in the same order.
std::vector<std::filesystem::path> inputs_of(int argc, char **argv) {
	std::vector<std::filesystem::path> inputs;
	for (int i = 1; i < argc; ++i) {
		const std::string_view argument = argv[i];
		// libFuzzer's own flags - "-runs=0", "-dict=..." - so one CTest command
		// line serves both drivers.
		if (argument.starts_with('-')) continue;

		const std::filesystem::path path{argument};
		if (!std::filesystem::is_directory(path)) {
			inputs.push_back(path);
			continue;
		}
		std::vector<std::filesystem::path> files;
		for (const auto &entry : std::filesystem::directory_iterator(path))
			if (entry.is_regular_file()) files.push_back(entry.path());
		std::ranges::sort(files);
		inputs.insert(inputs.end(), files.begin(), files.end());
	}
	return inputs;
}

/// @brief @p path's bytes, exactly sized so AddressSanitizer sees an overread
///        past the end of the input the way it would under libFuzzer.
std::vector<std::uint8_t> read_all(const std::filesystem::path &path) {
	std::ifstream file(path, std::ios::binary);
	if (!file) throw std::runtime_error(fmt::format("cannot open {}", path));
	return {std::istreambuf_iterator<char>(file),
			std::istreambuf_iterator<char>()};
}

} // namespace

int main(int argc, char **argv) try {
	const std::vector<std::filesystem::path> inputs = inputs_of(argc, argv);
	// An empty corpus would pass vacuously, which is how a renamed directory
	// turns a regression suite into a green run that checked nothing.
	if (inputs.empty()) {
		fmt::print(stderr, "no inputs: pass files or corpus directories\n");
		return 1;
	}

	for (const std::filesystem::path &path : inputs) {
		const std::vector<std::uint8_t> bytes = read_all(path);
		fmt::print("{}\n", path);
		(void)LLVMFuzzerTestOneInput(bytes.data(), bytes.size());
	}
	fmt::print("replayed {} inputs\n", inputs.size());
	return 0;
} catch (const std::exception &error) {
	fmt::print(stderr, "replay: {}\n", error.what());
	return 1;
}
