/// @file property_test.cpp
/// @brief Deterministic SplitMix64 property-based tests for wide math and EIP-712 hashing

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>

#include "../../src/detail/wide.hpp"
#include "polymarket/core/types.hpp"
#include "polymarket/crypto/eip712.hpp"
#include "polymarket/crypto/secp256k1.hpp"

namespace {

struct SplitMix64 {
	std::uint64_t state{0x9e3779b97f4a7c15ULL};

	std::uint64_t next() noexcept {
		std::uint64_t z = (state += 0x9e3779b97f4a7c15ULL);
		z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
		z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
		return z ^ (z >> 31);
	}

	void fill(std::span<std::uint8_t> out) noexcept {
		for (std::size_t i = 0; i < out.size(); ++i)
			out[i] = static_cast<std::uint8_t>(next() >> 56);
	}
};

polymarket::crypto::OrderV2 random_order_v2(SplitMix64& rng) {
	polymarket::crypto::OrderV2 o;
	rng.fill(o.salt.bytes);
	rng.fill(o.maker.bytes);
	rng.fill(o.signer.bytes);
	rng.fill(o.token_id.bytes);
	rng.fill(o.maker_amount.bytes);
	rng.fill(o.taker_amount.bytes);
	o.side = static_cast<std::uint8_t>(rng.next() & 1U);
	o.signature_type = static_cast<std::uint8_t>(rng.next() & 3U);
	rng.fill(o.timestamp.bytes);
	rng.fill(o.metadata.bytes);
	rng.fill(o.builder.bytes);
	rng.fill(o.expiration.bytes);
	return o;
}

} // namespace

TEST_CASE("SplitMix64 PBT: wide-math mul_div precision, rounding, and overflow",
		  "[pbt][math][wide]") {
	SplitMix64 rng{0x123456789abcdef0ULL};

	// Division by zero always throws domain_error.
	for (int i = 0; i < 64; ++i) {
		REQUIRE_THROWS_AS(polymarket::detail::mul_div(rng.next(), rng.next(), 0),
						  std::domain_error);
	}

	// Exact floor(a * b / d) invariants for non-overflowing inputs.
	for (int i = 0; i < 1000; ++i) {
		const std::uint64_t a = rng.next() & 0xffffffffULL;
		const std::uint64_t b = rng.next() & 0xffffffffULL;
		const std::uint64_t d = (rng.next() & 0xffffffffULL) + 1ULL;
		const std::uint64_t q = polymarket::detail::mul_div(a, b, d);
		const std::uint64_t product = a * b;
		REQUIRE(q == product / d);
		// Commutativity: mul_div(a, b, d) == mul_div(b, a, d).
		REQUIRE(polymarket::detail::mul_div(b, a, d) == q);
		// Monotonicity: adding 1 to numerator never decreases floor quotient.
		if (a < std::numeric_limits<std::uint64_t>::max()) {
			REQUIRE(polymarket::detail::mul_div(a + 1, b, d) >= q);
		}
	}

	// Tight limit check throws overflow_error whenever exact quotient exceeds limit.
	for (int i = 0; i < 200; ++i) {
		const std::uint64_t a = (rng.next() % 1'000'000ULL) + 100ULL;
		const std::uint64_t b = (rng.next() % 1'000'000ULL) + 100ULL;
		const std::uint64_t d = (rng.next() % 100ULL) + 1ULL;
		const std::uint64_t exact = (a * b) / d;
		REQUIRE(polymarket::detail::mul_div(a, b, d, exact) == exact);
		if (exact > 0) {
			REQUIRE_THROWS_AS(polymarket::detail::mul_div(a, b, d, exact - 1), std::overflow_error);
		}
	}

	// Full-width 128-bit intermediate product path where a * b > UINT64_MAX.
	for (int i = 0; i < 500; ++i) {
		const std::uint64_t a = (rng.next() >> 1) | (1ULL << 40);
		const std::uint64_t b = (rng.next() >> 1) | (1ULL << 40);
		REQUIRE(polymarket::detail::mul_div(a, b, a) == b);
		REQUIRE(polymarket::detail::mul_div(a, b, b) == a);
	}
}

TEST_CASE("SplitMix64 PBT: Decimal round-trip, algebra, and scaling invariants",
		  "[pbt][math][decimal]") {
	SplitMix64 rng{0xfedcba9876543210ULL};

	for (int i = 0; i < 1000; ++i) {
		const std::int64_t raw =
			static_cast<std::int64_t>(rng.next() >> 20) - static_cast<std::int64_t>(1ULL << 43);
		const polymarket::Decimal d(raw);
		const std::string text = d.to_string();
		REQUIRE(polymarket::Decimal::from_string(text) == d);

		if (raw >= 0) {
			REQUIRE(d.to_uint64_scaled(6) == static_cast<std::uint64_t>(raw));
			REQUIRE(d.to_uint64_scaled(0) == static_cast<std::uint64_t>(raw / 1'000'000));
		} else {
			REQUIRE(d.to_uint64_scaled(6) == 0);
		}

		// Additive round-trip within safe half-range.
		const std::int64_t raw2 =
			static_cast<std::int64_t>(rng.next() >> 22) - static_cast<std::int64_t>(1ULL << 41);
		const polymarket::Decimal e(raw2);
		REQUIRE((d + e) - e == d);
		REQUIRE(d + e == e + d);
	}
}

TEST_CASE("SplitMix64 PBT: uint256_t decimal and hex round-trip", "[pbt][uint256]") {
	SplitMix64 rng{0x0102030405060708ULL};
	for (int i = 0; i < 256; ++i) {
		polymarket::uint256_t value;
		rng.fill(value.bytes);
		REQUIRE(polymarket::uint256_t::from_string(value.to_string()) == value);
		REQUIRE(polymarket::uint256_t::from_hex(value.to_hex()) == value);
	}
}

TEST_CASE("SplitMix64 PBT: canonical EIP-712 hashing, domain separation, and sensitivity",
		  "[pbt][eip712]") {
	SplitMix64 rng{0xa1b2c3d4e5f60718ULL};

	const polymarket::Result<polymarket::crypto::PrivateKey> key =
		polymarket::crypto::PrivateKey::from_hex(
			"0xac0974bec39a17e36ba4a6b4d238ff944bacb478cbed5efcae784d7bf4f2ff80");
	REQUIRE(key);
	const polymarket::Result<polymarket::Address> expected_addr = key->address();
	REQUIRE(expected_addr);

	for (int i = 0; i < 100; ++i) {
		const polymarket::crypto::OrderV2 order = random_order_v2(rng);
		const polymarket::crypto::Keccak256Hash sh1 = order.struct_hash();
		const polymarket::crypto::Keccak256Hash sh2 = order.struct_hash();
		REQUIRE(sh1 == sh2);

		// Mutating out-of-struct expiration must NOT alter V2 struct_hash or digest.
		polymarket::crypto::OrderV2 exp_mutated = order;
		exp_mutated.expiration.bytes[31] ^= 0xffU;
		REQUIRE(exp_mutated.struct_hash() == sh1);
		REQUIRE(exp_mutated.type_hash(false, polymarket::crypto::chains::POLYGON, false) ==
				order.type_hash(false, polymarket::crypto::chains::POLYGON, false));

		// Domain separation: Polygon V2, Polygon V2 NegRisk, Polygon V3, Amoy V2 all differ.
		const auto d_v2_poly = order.type_hash(false, polymarket::crypto::chains::POLYGON, false);
		const auto d_v2_nr = order.type_hash(true, polymarket::crypto::chains::POLYGON, false);
		const auto d_v3_poly = order.type_hash(false, polymarket::crypto::chains::POLYGON, true);
		const auto d_v2_amoy = order.type_hash(false, polymarket::crypto::chains::AMOY, false);
		REQUIRE(d_v2_poly != d_v2_nr);
		REQUIRE(d_v2_poly != d_v3_poly);
		REQUIRE(d_v2_nr != d_v3_poly);
		REQUIRE(d_v2_poly != d_v2_amoy);

		// Flipping a bit in any signed field must change struct_hash.
		auto check_flip = [&](auto mutate) {
			polymarket::crypto::OrderV2 copy = order;
			mutate(copy);
			REQUIRE(copy.struct_hash() != sh1);
		};
		check_flip([](auto& o) { o.salt.bytes[15] ^= 1U; });
		check_flip([](auto& o) { o.maker.bytes[10] ^= 1U; });
		check_flip([](auto& o) { o.signer.bytes[10] ^= 1U; });
		check_flip([](auto& o) { o.token_id.bytes[31] ^= 1U; });
		check_flip([](auto& o) { o.maker_amount.bytes[31] ^= 1U; });
		check_flip([](auto& o) { o.taker_amount.bytes[31] ^= 1U; });
		check_flip([](auto& o) { o.side ^= 1U; });
		check_flip([](auto& o) { o.signature_type ^= 1U; });
		check_flip([](auto& o) { o.timestamp.bytes[31] ^= 1U; });
		check_flip([](auto& o) { o.metadata.bytes[0] ^= 1U; });
		check_flip([](auto& o) { o.builder.bytes[31] ^= 1U; });

		// Sign + recover round-trip on every 5th iteration (keeps runtime fast under sanitizers).
		if (i % 5 == 0) {
			const auto sig = polymarket::crypto::sign_order_v2(
				*key, order, false, polymarket::crypto::chains::POLYGON, (i % 10 == 0));
			REQUIRE(sig);
			const auto digest =
				order.type_hash(false, polymarket::crypto::chains::POLYGON, (i % 10 == 0));
			const auto recovered = polymarket::crypto::recover_address(digest, *sig);
			REQUIRE(recovered);
			REQUIRE(*recovered == *expected_addr);
		}
	}
}
