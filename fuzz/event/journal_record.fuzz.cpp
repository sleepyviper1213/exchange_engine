// journal_record::decode over arbitrary bytes, and the round trip it promises.
//
// A record log proves its bytes are the bytes that were written; it does not
// prove they were written by encode. decode is the boundary that has to tell
// the difference, and it is noexcept on the recovery path - so the first
// property is simply that no 40 bytes make it misbehave. The second is the
// format: whatever decode accepts, encode must write back to exactly the bytes
// the layout table says that command owns, with zeros everywhere else.
//
// The table is restated here from journal_record.hpp's documentation rather
// than taken from the .cpp's offsets, so a disagreement between the two is
// something this finds rather than something it inherits.

#include "fuzz_support.hpp"

#include "event/command.hpp"
#include "event/command_type.hpp"
#include "event/journal_record.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

using exchange::engine::event::command;
using exchange::engine::event::command_type;
using exchange::engine::event::decode;
using exchange::engine::event::encode;
using exchange::engine::event::journal_record;

namespace {

using byte_mask = std::array<bool, journal_record::SIZE>;

/// @brief Mark [@p offset, @p offset + @p size) as owned.
constexpr void own(byte_mask &mask, std::size_t offset, std::size_t size) {
	for (std::size_t i = offset; i < offset + size; ++i) mask[i] = true;
}

/// @brief The bytes @p type's arm is documented to own - the "Meaningful for"
///        column of journal_record's layout table.
constexpr byte_mask owned_by(command_type type) {
	byte_mask mask{};
	own(mask, 0, 1); // tag
	own(mask, 1, 4); // symbol
	switch (type) {
	case command_type::PLACE: own(mask, 0, journal_record::SIZE); break;
	case command_type::CANCEL: own(mask, 5, 8); break;
	case command_type::ADD:
	case command_type::REDUCE:
		own(mask, 17, 1); // side
		own(mask, 20, 4); // price
		own(mask, 28, 4); // volume
		break;
	case command_type::MODIFY:
		own(mask, 5, 8);  // amended id
		own(mask, 20, 4); // price
		own(mask, 28, 4); // quantity
		own(mask, 32, 8); // timestamp
		break;
	}
	return mask;
}

/// @brief Decode @p record and hold what comes back to the format.
void check_record(const journal_record &record) {
	const auto decoded = decode(record);
	if (!decoded) {
		// A refusal must say why: an operator reading a failed recovery has
		// nothing else to go on.
		FUZZ_CHECK(!decoded.error().empty());
		return;
	}

	const journal_record written = encode(*decoded);
	FUZZ_CHECK_MSG(std::to_integer<std::uint8_t>(written.bytes[0]) ==
					   std::to_integer<std::uint8_t>(record.bytes[0]),
				   "encode changed the tag");

	const byte_mask owned = owned_by(decoded->type);
	for (std::size_t i = 0; i < journal_record::SIZE; ++i) {
		const auto was = std::to_integer<unsigned>(record.bytes[i]);
		const auto now = std::to_integer<unsigned>(written.bytes[i]);
		if (owned[i])
			FUZZ_CHECK_MSG(now == was,
						   "a {} record's byte {} is {:#04x} on the way in and "
						   "{:#04x} on the way out",
						   decoded->type,
						   i,
						   was,
						   now);
		else
			FUZZ_CHECK_MSG(now == 0,
						   "a {} record wrote {:#04x} into byte {}, which its "
						   "arm does not own",
						   decoded->type,
						   now,
						   i);
	}

	// What encode wrote is canonical, so it must decode, and decode to the
	// same command - checked through its bytes, because command has no
	// equality and a union's inactive arm is not something to compare.
	const auto again = decode(written);
	FUZZ_CHECK_MSG(again.has_value(),
				   "encode wrote a record decode refuses: {}",
				   again.error());
	FUZZ_CHECK(encode(*again) == written);
	FUZZ_CHECK(again->symbol == decoded->symbol);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data,
									  std::size_t size) {
	fuzz_input input(data, size);
	// Several records per input, so one mutation can reach every tag at once.
	while (!input.is_empty()) {
		journal_record record{};
		const auto bytes = input.take_bytes(journal_record::SIZE);
		std::memcpy(record.bytes.data(), bytes.data(), bytes.size());
		check_record(record);
	}
	return 0;
}
