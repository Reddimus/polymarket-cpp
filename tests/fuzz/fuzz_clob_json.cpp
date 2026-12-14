#include <cstddef>
#include <cstdint>
#include <span>

#include "fuzz_targets.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
	polymarket::fuzz::fuzz_clob_json(std::span<const std::uint8_t>{data, size});
	return 0;
}
