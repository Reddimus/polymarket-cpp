/// @file eip712_test.cpp
/// @brief Unit tests for EIP-712 typed data hashing

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "polymarket/crypto/eip712.hpp"
#include "polymarket/crypto/secp256k1.hpp"

using namespace polymarket;
using namespace polymarket::crypto;

TEST_CASE("EIP-712 Domain Separator", "[crypto][eip712]") {
	SECTION("CLOB Auth Domain") {
		auto domain = EIP712Domain::clob_auth(137); // Polygon mainnet
		REQUIRE(domain.name == "ClobAuthDomain");
		REQUIRE(domain.version == "1");
		REQUIRE(domain.chain_id == 137);
		REQUIRE(domain.verifying_contract == Address{}); // Zero address

		auto hash = domain.separator_hash();
		REQUIRE(hash.size() == 32);
	}

	SECTION("Exchange Domain") {
		auto domain = EIP712Domain::exchange(137);
		REQUIRE(domain.name == "Polymarket CTF Exchange");
		REQUIRE(domain.verifying_contract.to_checksum() ==
				"0x4bFb41d5B3570DeFd03C39a9A4D8dE6Bd8B8982E");

		auto hash = domain.separator_hash();
		REQUIRE(hash.size() == 32);
	}

	SECTION("NegRisk Exchange Domain") {
		auto domain = EIP712Domain::neg_risk_exchange(137);
		REQUIRE(domain.verifying_contract.to_checksum() ==
				"0xC5d563A36AE78145C45a50134d48A1215220f80a");
	}

	SECTION("Different chain IDs produce different separators") {
		auto polygon = EIP712Domain::exchange(137);
		auto mumbai = EIP712Domain::exchange(80001);

		auto hash1 = polygon.separator_hash();
		auto hash2 = mumbai.separator_hash();

		REQUIRE(hash1 != hash2);
	}
}

TEST_CASE("ClobAuth struct hashing", "[crypto][eip712]") {
	SECTION("Struct hash") {
		ClobAuth auth{.address = Address::from_hex("0xf39Fd6e51aad88F6F4ce6aB8827279cffFb92266"),
					  .timestamp = "1234567890",
					  .nonce = 0,
					  .message = "This message attests that I control the given wallet"};

		auto hash = auth.struct_hash();
		REQUIRE(hash.size() == 32);
	}

	SECTION("Type hash includes domain") {
		ClobAuth auth{.address = Address::from_hex("0xf39Fd6e51aad88F6F4ce6aB8827279cffFb92266"),
					  .timestamp = "1234567890",
					  .nonce = 0,
					  .message = "This message attests that I control the given wallet"};

		auto domain = EIP712Domain::clob_auth(137);
		auto type_hash = auth.type_hash(domain);

		// Type hash should be different from struct hash
		auto struct_hash = auth.struct_hash();
		REQUIRE(type_hash != struct_hash);
	}

	SECTION("Different timestamps produce different hashes") {
		ClobAuth auth1{.address = Address::from_hex("0xf39Fd6e51aad88F6F4ce6aB8827279cffFb92266"),
					   .timestamp = "1234567890",
					   .nonce = 0,
					   .message = "This message attests that I control the given wallet"};

		ClobAuth auth2 = auth1;
		auth2.timestamp = "1234567891";

		REQUIRE(auth1.struct_hash() != auth2.struct_hash());
	}
}

TEST_CASE("Order struct hashing", "[crypto][eip712]") {
	SECTION("Basic order hash") {
		Order order{
			.salt = uint256_t::from_uint64(12345),
			.maker = Address::from_hex("0xf39Fd6e51aad88F6F4ce6aB8827279cffFb92266"),
			.signer = Address::from_hex("0xf39Fd6e51aad88F6F4ce6aB8827279cffFb92266"),
			.taker = Address{}, // Zero address = any taker
			.token_id = uint256_t::from_uint64(1),
			.maker_amount = uint256_t::from_uint64(1000000), // 1 USDC
			.taker_amount = uint256_t::from_uint64(1000000), // 1 share
			.expiration = uint256_t::from_uint64(1735689600),
			.nonce = uint256_t::from_uint64(0),
			.fee_rate_bps = uint256_t::from_uint64(0),
			.side = 0,			// BUY
			.signature_type = 0 // EOA
		};

		auto hash = order.struct_hash();
		REQUIRE(hash.size() == 32);
	}

	SECTION("Order type hash with neg_risk flag") {
		Order order{.salt = uint256_t::from_uint64(12345),
					.maker = Address::from_hex("0xf39Fd6e51aad88F6F4ce6aB8827279cffFb92266"),
					.signer = Address::from_hex("0xf39Fd6e51aad88F6F4ce6aB8827279cffFb92266"),
					.taker = Address{},
					.token_id = uint256_t::from_uint64(1),
					.maker_amount = uint256_t::from_uint64(1000000),
					.taker_amount = uint256_t::from_uint64(1000000),
					.expiration = uint256_t::from_uint64(1735689600),
					.nonce = uint256_t::from_uint64(0),
					.fee_rate_bps = uint256_t::from_uint64(0),
					.side = 0,
					.signature_type = 0};

		// Standard vs NegRisk should produce different type hashes
		auto hash_standard = order.type_hash(false, 137);
		auto hash_neg_risk = order.type_hash(true, 137);

		REQUIRE(hash_standard != hash_neg_risk);
	}
}

TEST_CASE("EIP-712 signing flow", "[crypto][eip712]") {
	// Test with a known private key
	auto key =
		PrivateKey::from_hex("0xac0974bec39a17e36ba4a6b4d238ff944bacb478cbed5efcae784d7bf4f2ff80");
	REQUIRE(key.has_value());

	auto address = key->address();
	REQUIRE(address.has_value());

	SECTION("Sign ClobAuth") {
		ClobAuth auth{.address = *address,
					  .timestamp = "1234567890",
					  .nonce = 0,
					  .message = "This message attests that I control the given wallet"};

		auto sig = sign_clob_auth(*key, auth, 137);
		REQUIRE(sig.has_value());
		REQUIRE((sig->v == 27 || sig->v == 28));
	}

	SECTION("Sign Order") {
		Order order{.salt = uint256_t::from_uint64(12345),
					.maker = *address,
					.signer = *address,
					.taker = Address{},
					.token_id = uint256_t::from_uint64(1),
					.maker_amount = uint256_t::from_uint64(1000000),
					.taker_amount = uint256_t::from_uint64(1000000),
					.expiration = uint256_t::from_uint64(1735689600),
					.nonce = uint256_t::from_uint64(0),
					.fee_rate_bps = uint256_t::from_uint64(0),
					.side = 0,
					.signature_type = 0};

		auto sig = sign_order(*key, order, false, 137);
		REQUIRE(sig.has_value());
		REQUIRE((sig->v == 27 || sig->v == 28));

		// Second signature should also be valid
		// Note: ECDSA uses random nonces, so signatures won't be identical
		// unless deterministic (RFC 6979) signing is used
		auto sig2 = sign_order(*key, order, false, 137);
		REQUIRE(sig2.has_value());
		REQUIRE((sig2->v == 27 || sig2->v == 28));
		REQUIRE(sig->r.size() == sig2->r.size());
		REQUIRE(sig->s.size() == sig2->s.size());
	}
}

TEST_CASE("Type hash constants", "[crypto][eip712]") {
	SECTION("EIP712Domain type hash") {
		auto hash = type_hashes::eip712_domain();
		REQUIRE(hash.size() == 32);
		// Should be consistent
		auto hash2 = type_hashes::eip712_domain();
		REQUIRE(hash == hash2);
	}

	SECTION("ClobAuth type hash") {
		auto hash = type_hashes::clob_auth();
		REQUIRE(hash.size() == 32);
	}

	SECTION("Order type hash") {
		auto hash = type_hashes::order();
		REQUIRE(hash.size() == 32);
	}

	SECTION("OrderV2 type hash matches Polymarket/rs-clob-client-v2") {
		REQUIRE(hash_to_hex(type_hashes::order_v2()) ==
				"0xbb86318a2138f5fa8ae32fbe8e659f8fcf13cc6ae4014a707893055433818589");
	}
}

TEST_CASE("CLOB V2 and Exchange V3 contracts, domains, and EIP-712 vectors",
		  "[crypto][eip712][v2][v3]") {
	SECTION("Contract configurations for Polygon 137 and Amoy 80002") {
		const auto poly = contract_config(chains::POLYGON, false);
		REQUIRE(poly);
		REQUIRE(poly->exchange.to_checksum() == contracts::EXCHANGE);
		REQUIRE(poly->exchange_v2.to_checksum() == contracts::EXCHANGE_V2);
		REQUIRE(poly->exchange_v3.to_checksum() == contracts::EXCHANGE_V3);
		REQUIRE(poly->collateral.to_checksum() == contracts::COLLATERAL_USDC_V2);
		REQUIRE_FALSE(poly->neg_risk_adapter.has_value());

		const auto poly_nr = contract_config(chains::POLYGON, true);
		REQUIRE(poly_nr);
		REQUIRE(poly_nr->exchange_v2.to_checksum() == contracts::NEG_RISK_EXCHANGE_V2);
		REQUIRE(poly_nr->neg_risk_adapter.has_value());

		const auto amoy = contract_config(chains::AMOY, false);
		REQUIRE(amoy);
		REQUIRE(amoy->exchange.to_checksum() == contracts::EXCHANGE_AMOY);
		REQUIRE(amoy->exchange_v2.to_checksum() == contracts::EXCHANGE_V2);
		REQUIRE(amoy->exchange_v3.to_checksum() == contracts::EXCHANGE_V3);

		REQUIRE_FALSE(contract_config(1, false).has_value());
	}

	SECTION("Domain separator reference vectors") {
		REQUIRE(hash_to_hex(EIP712Domain::exchange_v2(chains::POLYGON).separator_hash()) ==
				"0x3264e159346253e26a64e00b69032db0e7d32f94628de3e6eecb50304d7af3d2");
		REQUIRE(hash_to_hex(EIP712Domain::neg_risk_exchange_v2(chains::POLYGON).separator_hash()) ==
				"0x9b858f53327b0bd13af8ec14cfb35234fb9eb7b0504d1a4e61f433840d30e81a");
		REQUIRE(hash_to_hex(EIP712Domain::exchange_v3(chains::POLYGON).separator_hash()) ==
				"0x466c63910185bbd55e8679264200c4e0abdcbb0c6264eb3d41d13326022e095b");
		REQUIRE(hash_to_hex(EIP712Domain::exchange_v2(chains::AMOY).separator_hash()) ==
				"0xa440cbd865bc0c6243d7a8df9a8bf48a8827b0a4abbb61c30e96d305423af148");
	}

	SECTION("OrderV2 struct_hash and V2/V3 digest vectors") {
		Bytes32 meta;
		meta.bytes.fill(0xAB);
		Bytes32 bcode;
		bcode.bytes.fill(0xCD);

		OrderV2 order{
			.salt = uint256_t::from_uint64(1),
			.maker = Address::from_hex("0xf39Fd6e51aad88F6F4ce6aB8827279cffFb92266"),
			.signer = Address::from_hex("0xf39Fd6e51aad88F6F4ce6aB8827279cffFb92266"),
			.token_id = uint256_t::from_uint64(100),
			.maker_amount = uint256_t::from_uint64(50'000'000),
			.taker_amount = uint256_t::from_uint64(100'000'000),
			.side = 0,
			.signature_type = 0,
			.timestamp = uint256_t::from_uint64(1'700'000'000'000ULL),
			.metadata = meta,
			.builder = bcode,
			.expiration = uint256_t::from_uint64(1'700'003'600ULL),
		};

		REQUIRE(hash_to_hex(order.struct_hash()) ==
				"0xb7541f22017e02f02bf4d353f73ee8ff0ab2bfccdf2c8a06cae1e8f9b8f9e0ab");
		REQUIRE(hash_to_hex(order.type_hash(false, chains::POLYGON, false)) ==
				"0x7428e18ea37e22208620cfd088cb7affff8a33b5d1a67a2a9670dd94e89f4427");
		REQUIRE(hash_to_hex(order.type_hash(false, chains::POLYGON, true)) ==
				"0x85a30e7ad479f56f231f7d0c27203c57743bc521f1bfb2c0ae0ca5f826c4bf03");

		// Poly1271 Solady EIP-1271 wrapped signature format check
		const auto key = PrivateKey::from_hex(
			"0xac0974bec39a17e36ba4a6b4d238ff944bacb478cbed5efcae784d7bf4f2ff80");
		REQUIRE(key);
		order.signature_type = static_cast<std::uint8_t>(SignatureType::Poly1271);
		const auto wrapped = sign_order_v2_poly1271(*key, order, false, chains::POLYGON, false);
		REQUIRE(wrapped);
		REQUIRE(wrapped->starts_with("0x"));
		// 2 (0x) + 130 (ECDSA) + 64 (domain_sep) + 64 (contents_hash) + 2*len(ORDER_TYPE_STRING) +
		// 4 (u16 len)
		REQUIRE(wrapped->size() == 2 + 130 + 64 + 64 + (186 * 2) + 4);
		REQUIRE(wrapped->ends_with("00ba")); // 186 == 0x00ba
	}
}
