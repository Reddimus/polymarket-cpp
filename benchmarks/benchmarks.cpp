/// @file benchmarks.cpp
/// @brief Google Benchmark suite for JSON decoding, EIP-712 hashing, and fixed-point math

#include <benchmark/benchmark.h>
#include <cstdio>
#include <string>

#include "detail/clob_parsers.hpp"
#include "detail/clob_ws_parser.hpp"
#include "detail/wide.hpp"
#include "polymarket/core/types.hpp"
#include "polymarket/crypto/eip712.hpp"

namespace {

std::string make_book_payload(int levels_per_side) {
	std::string json;
	json.reserve(static_cast<std::size_t>(levels_per_side) * 80);
	json += R"({"event_type":"book",)";
	json +=
		R"("asset_id":"32338220190071351435772801779725302244575775216413325951443816017994629993401",)";
	json += R"("timestamp":"1797228987266",)";
	json += R"("hash":"0xdeadbeef0123456789abcdef0123456789abcdef0123456789abcdef01234567",)";
	json += R"("bids":[)";
	for (int i = 0; i < levels_per_side; ++i) {
		char buf[96];
		std::snprintf(buf, sizeof(buf), R"({"price":"0.%04d","size":"%d.%02d"})", 5000 - i * 2,
					  100 + i, (i * 7) % 100);
		if (i != 0)
			json += ',';
		json += buf;
	}
	json += R"(],"asks":[)";
	for (int i = 0; i < levels_per_side; ++i) {
		char buf[96];
		std::snprintf(buf, sizeof(buf), R"({"price":"0.%04d","size":"%d.%02d"})", 5001 + i * 2,
					  100 + i, (i * 11) % 100);
		if (i != 0)
			json += ',';
		json += buf;
	}
	json += "]}";
	return json;
}

void BM_ClobOrderBookParse(benchmark::State& state) {
	const std::string payload = make_book_payload(static_cast<int>(state.range(0)));
	for (auto _ : state) {
		polymarket::Result<polymarket::clob::OrderBookResponse> book =
			polymarket::detail::parse_order_book_json(payload);
		benchmark::DoNotOptimize(book);
	}
	state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
							static_cast<std::int64_t>(payload.size()));
}

void BM_ClobWsBookDecode(benchmark::State& state) {
	const std::string payload = make_book_payload(50);
	for (auto _ : state) {
		const polymarket::Result<glz::generic_u64> root =
			polymarket::detail::parse_generic(payload);
		std::optional<polymarket::clob::WsMessage> msg =
			polymarket::detail::parse_clob_ws_message(*root);
		benchmark::DoNotOptimize(msg);
	}
	state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
							static_cast<std::int64_t>(payload.size()));
}

void BM_Eip712OrderV2Digest(benchmark::State& state) {
	polymarket::crypto::OrderV2 order;
	order.salt = polymarket::uint256_t::from_uint64(42);
	order.maker = polymarket::Address::from_hex("0xf39Fd6e51aad88F6F4ce6aB8827279cffFb92266");
	order.signer = order.maker;
	order.token_id = polymarket::uint256_t::from_string(
		"32338220190071351435772801779725302244575775216413325951443816017994629993401");
	order.maker_amount = polymarket::uint256_t::from_uint64(50'000'000);
	order.taker_amount = polymarket::uint256_t::from_uint64(100'000'000);
	order.timestamp = polymarket::uint256_t::from_uint64(1'700'000'000'000ULL);
	const polymarket::crypto::EIP712Domain domain =
		polymarket::crypto::EIP712Domain::exchange_v2(polymarket::crypto::chains::POLYGON);

	for (auto _ : state) {
		polymarket::crypto::Keccak256Hash digest = order.type_hash(domain);
		benchmark::DoNotOptimize(digest);
	}
}

void BM_WideMathOrderAmounts(benchmark::State& state) {
	const polymarket::Decimal price("0.5375");
	const polymarket::Decimal size("1250.25");
	for (auto _ : state) {
		const std::uint64_t shares = size.to_uint64_scaled(6);
		const std::uint64_t px = price.to_uint64_scaled(6);
		std::uint64_t usdc = polymarket::detail::mul_div(shares, px, 1'000'000ULL);
		benchmark::DoNotOptimize(usdc);
	}
}

void BM_Uint256DecimalRoundTrip(benchmark::State& state) {
	constexpr std::string_view kToken =
		"32338220190071351435772801779725302244575775216413325951443816017994629993401";
	for (auto _ : state) {
		const polymarket::uint256_t id = polymarket::uint256_t::from_string(kToken);
		std::string text = id.to_string();
		benchmark::DoNotOptimize(text);
	}
}

BENCHMARK(BM_ClobOrderBookParse)->Arg(20)->Arg(200);
BENCHMARK(BM_ClobWsBookDecode);
BENCHMARK(BM_Eip712OrderV2Digest);
BENCHMARK(BM_WideMathOrderAmounts);
BENCHMARK(BM_Uint256DecimalRoundTrip);

} // namespace
