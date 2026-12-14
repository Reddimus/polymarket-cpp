/// @file fuzz_corpus_replay_test.cpp
/// @brief Deterministic CTest replay of all committed fuzz corpus seed files

#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "../fuzz/fuzz_targets.hpp"

namespace {

#ifndef POLYMARKET_FUZZ_CORPUS_DIR
#define POLYMARKET_FUZZ_CORPUS_DIR "fuzz/corpus"
#endif

std::vector<std::uint8_t> read_file_bytes(const std::filesystem::path& path) {
	std::ifstream file(path, std::ios::binary);
	REQUIRE(file.good());
	return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(file),
									 std::istreambuf_iterator<char>());
}

template <class Fn>
std::size_t replay_directory(const std::filesystem::path& dir, Fn&& fn) {
	REQUIRE(std::filesystem::exists(dir));
	std::size_t count = 0;
	for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(dir)) {
		if (!entry.is_regular_file())
			continue;
		const std::vector<std::uint8_t> bytes = read_file_bytes(entry.path());
		fn(bytes);
		++count;
	}
	return count;
}

} // namespace

TEST_CASE("Fuzz seed corpus replays cleanly under sanitizers", "[fuzz][corpus]") {
	const std::filesystem::path root{POLYMARKET_FUZZ_CORPUS_DIR};

	SECTION("CLOB WS and REST JSON corpus") {
		const std::size_t replayed =
			replay_directory(root / "clob_json", polymarket::fuzz::fuzz_clob_json);
		REQUIRE(replayed >= 5);
	}

	SECTION("EIP-712, hex, signature, and base64 corpus") {
		const std::size_t replayed =
			replay_directory(root / "eip712_hex", polymarket::fuzz::fuzz_eip712_hex);
		REQUIRE(replayed >= 5);
	}

	SECTION("Wide-math and Decimal corpus") {
		const std::size_t replayed =
			replay_directory(root / "wide_math", polymarket::fuzz::fuzz_wide_math);
		REQUIRE(replayed >= 5);
	}
}
