/// @file crypto_test.cpp
/// @brief Unit tests for cryptographic primitives

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <cstdint>

#include "polymarket/crypto/ed25519.hpp"
#include "polymarket/crypto/hmac.hpp"
#include "polymarket/crypto/keccak.hpp"
#include "polymarket/crypto/secp256k1.hpp"

using namespace polymarket;
using namespace polymarket::crypto;

TEST_CASE("Keccak-256 test vectors", "[crypto][keccak]") {
	SECTION("Empty string") {
		auto hash = keccak256("");
		// Expected:
		// c5d2460186f7233c927e7db2dcc703c0e500b653ca82273b7bfad8045d85a470
		REQUIRE(hash[0] == 0xc5);
		REQUIRE(hash[1] == 0xd2);
		REQUIRE(hash[31] == 0x70);
	}

	SECTION("Hello World") {
		auto hash = keccak256("Hello World");
		// We can verify the output format
		REQUIRE(hash.size() == 32);
	}

	SECTION("Known Ethereum test vector") {
		// "abc" ->
		// 0x4e03657aea45a94fc7d47ba826c8d667c0d1e6e33a64a036ec44f58fa12d6c45
		auto hash = keccak256("abc");
		REQUIRE(hash[0] == 0x4e);
		REQUIRE(hash[1] == 0x03);
		REQUIRE(hash[2] == 0x65);
	}

	SECTION("Binary data") {
		std::array<uint8_t, 4> data = {0x01, 0x02, 0x03, 0x04};
		auto hash = keccak256(data);
		REQUIRE(hash.size() == 32);
	}
}

TEST_CASE("Address from public key", "[crypto][keccak]") {
	// Test vector from Ethereum
	// Public key (uncompressed, without 04 prefix) that corresponds to a known
	// address

	// We'll test that address_from_pubkey produces the expected 20 bytes
	std::array<uint8_t, 64> pubkey;
	std::fill(pubkey.begin(), pubkey.end(), 0x01); // Dummy pubkey for format test

	auto addr = address_from_pubkey(pubkey);
	REQUIRE(addr.size() == 20);
}

TEST_CASE("EIP-55 checksum addresses", "[crypto][keccak]") {
	SECTION("All lowercase") {
		Address addr = Address::from_hex("0x5aaeb6053f3e94c9b9a09f33669435e7ef1beaed");
		REQUIRE(addr.to_checksum() == "0x5aAeb6053F3E94C9b9A09f33669435E7Ef1BeAed");
	}

	SECTION("Mixed case input") {
		// Should normalize to proper checksum
		Address addr = Address::from_hex("0x5AAEB6053f3E94C9b9a09f33669435e7ef1beaed");
		REQUIRE(addr.to_checksum() == "0x5aAeb6053F3E94C9b9A09f33669435E7Ef1BeAed");
	}

	SECTION("Zero address") {
		Address addr{};
		REQUIRE(addr.to_checksum() == "0x0000000000000000000000000000000000000000");
	}
}

TEST_CASE("secp256k1 signing", "[crypto][secp256k1]") {
	// Test with a known private key
	std::string_view test_key =
		"0xac0974bec39a17e36ba4a6b4d238ff944bacb478cbed5efcae784d7bf4f2ff80";

	auto key = PrivateKey::from_hex(test_key);
	REQUIRE(key.has_value());

	SECTION("Derive public key") {
		auto pubkey = key->public_key();
		REQUIRE(pubkey.has_value());
		REQUIRE(pubkey->size() == 65); // Uncompressed: 0x04 + 64 bytes
	}

	SECTION("Derive address") {
		auto addr = key->address();
		REQUIRE(addr.has_value());
		// This is the first Hardhat test account
		REQUIRE(addr->to_checksum() == "0xf39Fd6e51aad88F6F4ce6aB8827279cffFb92266");
	}

	SECTION("Sign message") {
		Keccak256Hash hash;
		std::fill(hash.begin(), hash.end(), 0x42); // Test message hash

		auto sig = key->sign(hash);
		REQUIRE(sig.has_value());
		REQUIRE((sig->v == 27 || sig->v == 28));
		REQUIRE(sig->r.size() == 32);
		REQUIRE(sig->s.size() == 32);
	}

	SECTION("Signature hex encoding") {
		Keccak256Hash hash;
		std::fill(hash.begin(), hash.end(), 0x00);

		auto sig = key->sign(hash);
		REQUIRE(sig.has_value());

		std::string hex = sig->to_hex();
		REQUIRE(hex.size() == 132); // "0x" + 65 bytes = 2 + 130 hex chars
	}

	SECTION("ecrecover round-trip recovers signing address") {
		// Round-trip property test: for any message hash, recovering the
		// address from the produced (r, s, v) must equal the signer's
		// own address. Run across multiple hashes to catch the prior
		// y-parity heuristic regression (which was wrong ~50% of the
		// time and silent — sign returned a v that ecrecover wouldn't
		// reverse).
		auto signer_addr = key->address();
		REQUIRE(signer_addr.has_value());

		constexpr std::array<std::uint8_t, 7> fills{0x00, 0x01, 0x42, 0x7f, 0x80, 0xfe, 0xff};
		for (const std::uint8_t fill : fills) {
			Keccak256Hash hash;
			std::fill(hash.begin(), hash.end(), fill);

			auto sig = key->sign(hash);
			REQUIRE(sig.has_value());
			REQUIRE((sig->v == 27 || sig->v == 28));

			auto recovered = recover_address(hash, *sig);
			REQUIRE(recovered.has_value());
			REQUIRE(*recovered == *signer_addr);

			auto verified = verify_signature(hash, *sig, *signer_addr);
			REQUIRE(verified.has_value());
			REQUIRE(*verified);
		}
	}

	SECTION("ecrecover rejects tampered signature") {
		Keccak256Hash hash;
		std::fill(hash.begin(), hash.end(), 0xaa);

		auto sig = key->sign(hash);
		REQUIRE(sig.has_value());

		auto signer_addr = key->address();
		REQUIRE(signer_addr.has_value());

		// Flip one byte of the signature; the recovered address should no
		// longer match the signer.
		Signature tampered = *sig;
		tampered.r[0] ^= 0x01;

		auto verified = verify_signature(hash, tampered, *signer_addr);
		// Either recovery succeeds with the wrong address, or it fails
		// outright; both are acceptable as long as we don't claim the
		// signature was valid.
		if (verified.has_value()) {
			REQUIRE_FALSE(*verified);
		}
	}
}

TEST_CASE("HMAC-SHA256", "[crypto][hmac]") {
	SECTION("Test vector") {
		// RFC 4231 test vector
		std::vector<uint8_t> key(20, 0x0b);
		std::string_view data = "Hi There";

		auto result =
			hmac_sha256(key, std::span{reinterpret_cast<const uint8_t*>(data.data()), data.size()});

		REQUIRE(result.has_value());
		REQUIRE(result->size() == 32);
	}

	SECTION("L2 signature generation") {
		std::string secret = "dGVzdHNlY3JldA=="; // "testsecret" in base64
		std::string timestamp = "1234567890";
		std::string method = "POST";
		std::string path = "/order";
		std::string body = R"({"test": "data"})";

		auto sig = generate_l2_signature(secret, timestamp, method, path, body);
		REQUIRE(sig.has_value());
		REQUIRE(!sig->empty());
	}
}

TEST_CASE("Base64 encoding", "[crypto][base64]") {
	SECTION("Encode") {
		std::vector<uint8_t> data = {'H', 'e', 'l', 'l', 'o'};
		std::string encoded = base64_encode(data);
		REQUIRE(encoded == "SGVsbG8=");
	}

	SECTION("Decode") {
		auto decoded = base64_decode("SGVsbG8=");
		REQUIRE(decoded.has_value());
		REQUIRE(decoded->size() == 5);
		REQUIRE((*decoded)[0] == 'H');
	}

	SECTION("URL-safe encode") {
		std::vector<uint8_t> data = {0xFF, 0xFE, 0xFD};
		std::string encoded = base64url_encode(data);
		// Should not contain + or /
		REQUIRE(encoded.find('+') == std::string::npos);
		REQUIRE(encoded.find('/') == std::string::npos);
	}

	SECTION("Roundtrip") {
		std::vector<uint8_t> original = {0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF};
		std::string encoded = base64_encode(original);
		auto decoded = base64_decode(encoded);
		REQUIRE(decoded.has_value());
		REQUIRE(*decoded == original);
	}
}

TEST_CASE("Keccak accepts a default empty span", "[crypto][keccak]") {
	const std::span<const std::uint8_t> empty;
	REQUIRE(polymarket::crypto::hash_to_hex(polymarket::crypto::keccak256(empty)) ==
			"0xc5d2460186f7233c927e7db2dcc703c0e500b653ca82273b7bfad8045d85a470");
}

TEST_CASE("L2 HMAC accepts URL-safe and standard base64 secrets with padded output",
		  "[crypto][hmac][regression]") {
	// Cross-verified against py-clob-client build_hmac_signature().
	const std::string url_secret = "-__-7_v__u_7__7v-__-7_v__u_7__7v-__-7_v__u8=";
	const std::string std_secret = "+//+7/v//u/7//7v+//+7/v//u/7//7v+//+7/v//u8=";
	const std::string expected = "e9wEt-5D9vNYxAs3eBhvntoIyQLCeCURqAMaEHrXjG8=";

	const Result<std::string> sig_url =
		generate_l2_signature(url_secret, "1700000000", "POST", "/order", R"({"a":1})");
	REQUIRE(sig_url);
	REQUIRE(sig_url->size() == 44);
	REQUIRE(sig_url->ends_with('='));
	REQUIRE(*sig_url == expected);

	const Result<std::string> sig_std =
		generate_l2_signature(std_secret, "1700000000", "POST", "/order", R"({"a":1})");
	REQUIRE(sig_std);
	REQUIRE(*sig_std == expected);

	REQUIRE_FALSE(generate_l2_signature("", "1700000000", "GET", "/orders"));
	REQUIRE_FALSE(generate_l2_signature("====", "1700000000", "GET", "/orders"));
	REQUIRE_FALSE(base64_decode("A"));
	REQUIRE_FALSE(base64_decode("===="));
	REQUIRE_FALSE(base64_decode("SGVsbG8==="));
	REQUIRE_FALSE(base64_decode("AA=A"));
	REQUIRE_FALSE(base64_decode("AA="));
	REQUIRE_FALSE(base64url_decode("A"));
}

TEST_CASE("Ed25519 moved-from safety and US auth helper millisecond contract",
		  "[crypto][ed25519][regression]") {
	std::array<std::uint8_t, 32> seed{};
	for (std::size_t i = 0; i < seed.size(); ++i)
		seed[i] = static_cast<std::uint8_t>(i + 1);

	Result<Ed25519PrivateKey> first = Ed25519PrivateKey::from_seed(seed);
	REQUIRE(first);
	const Result<std::array<std::uint8_t, 32>> expected_pub = first->public_key();
	REQUIRE(expected_pub);

	Ed25519PrivateKey moved(std::move(*first));
	const Result<std::array<std::uint8_t, 32>> moved_pub = first->public_key();
	REQUIRE_FALSE(moved_pub);
	REQUIRE(moved_pub.error().code() == ErrorCode::CryptoError);
	const Result<Ed25519Signature> moved_sig = first->sign("hello");
	REQUIRE_FALSE(moved_sig);
	REQUIRE(moved_sig.error().code() == ErrorCode::CryptoError);
	const Result<std::array<std::uint8_t, 32>> moved_ok = moved.public_key();
	REQUIRE(moved_ok);
	REQUIRE(*moved_ok == *expected_pub);

	std::vector<std::uint8_t> secret64(64, 0);
	std::copy(seed.begin(), seed.end(), secret64.begin());
	std::copy(expected_pub->begin(), expected_pub->end(), secret64.begin() + 32);
	const std::string secret_b64 = base64_encode(secret64);

	const Result<std::pair<std::string, std::string>> headers =
		generate_us_auth_headers("key-id", secret_b64, "GET", "/v1/orders/open?limit=5");
	REQUIRE(headers);
	// Unix milliseconds (>= 13 digits since 2001).
	REQUIRE(headers->first.size() >= 13);
	const Result<std::vector<std::uint8_t>> sig_bytes = base64_decode(headers->second);
	REQUIRE(sig_bytes);
	REQUIRE(sig_bytes->size() == 64);
	Ed25519Signature sig{};
	std::copy_n(sig_bytes->begin(), 64, sig.begin());
	const std::string canonical = headers->first + "GET/v1/orders/open";
	const Result<bool> verified = ed25519_verify(
		std::span{reinterpret_cast<const std::uint8_t*>(canonical.data()), canonical.size()}, sig,
		*expected_pub);
	REQUIRE(verified);
	REQUIRE(*verified);
}
