#pragma once

/// @file fuzz_targets.hpp
/// @brief Shared entry points for libFuzzer executables and CTest corpus replay

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <span>
#include <string_view>

#include "../../src/detail/clob_parsers.hpp"
#include "../../src/detail/clob_ws_parser.hpp"
#include "../../src/detail/json.hpp"
#include "../../src/detail/wide.hpp"
#include "polymarket/core/types.hpp"
#include "polymarket/crypto/eip712.hpp"
#include "polymarket/crypto/hmac.hpp"
#include "polymarket/crypto/secp256k1.hpp"

namespace polymarket::fuzz {

inline void fuzz_clob_json(std::span<const std::uint8_t> bytes) {
	const std::string_view input(reinterpret_cast<const char*>(bytes.data()), bytes.size());
	(void)detail::parse_order_book_json(input);
	(void)detail::parse_price_history_json(input);
	(void)detail::parse_cancel_response_json(input);

	const Result<glz::generic_u64> parsed = detail::parse_generic(input);
	if (!parsed)
		return;
	auto exercise_node = [](const glz::generic_u64& node) {
		try {
			(void)detail::parse_clob_ws_message(node);
		} catch (const std::exception&) {
		}
		(void)detail::parse_open_order_node(node);
		(void)detail::parse_trade_node(node);
		(void)detail::parse_market_node(node);
		(void)detail::parse_post_order_node(node);
	};
	if (parsed->is_array()) {
		for (const glz::generic_u64& el : parsed->get_array())
			exercise_node(el);
	} else {
		exercise_node(*parsed);
	}
}

inline void fuzz_eip712_hex(std::span<const std::uint8_t> bytes) {
	const std::string_view text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
	try {
		const uint256_t v = uint256_t::from_hex(text);
		(void)v.to_string();
	} catch (const std::exception&) {
	}
	try {
		const uint256_t v = uint256_t::from_string(text);
		(void)v.to_hex();
	} catch (const std::exception&) {
	}
	try {
		const Address a = Address::from_hex(text);
		(void)a.to_checksum();
	} catch (const std::exception&) {
	}
	try {
		const Bytes32 b = Bytes32::from_hex(text);
		(void)b.to_hex();
	} catch (const std::exception&) {
	}
	(void)crypto::Signature::from_hex(text);
	(void)crypto::hash_from_hex(text);
	(void)crypto::base64_decode(text);
	(void)crypto::base64url_decode(text);

	if (bytes.size() >= 136) {
		crypto::OrderV2 order;
		std::memcpy(order.salt.bytes.data(), bytes.data(), 32);
		std::memcpy(order.maker.bytes.data(), bytes.data() + 32, 20);
		std::memcpy(order.signer.bytes.data(), bytes.data() + 52, 20);
		std::memcpy(order.metadata.bytes.data(), bytes.data() + 72, 32);
		std::memcpy(order.builder.bytes.data(), bytes.data() + 104, 32);
		order.token_id = uint256_t::from_uint64(bytes[5]);
		order.maker_amount = uint256_t::from_uint64(bytes[6] + 1U);
		order.taker_amount = uint256_t::from_uint64(bytes[7] + 1U);
		order.timestamp = uint256_t::from_uint64(1'700'000'000'000ULL + bytes[8]);
		order.side = bytes[0] & 1U;
		order.signature_type = bytes[1] & 3U;
		const bool neg_risk = (bytes[2] & 1U) != 0;
		const bool v3 = (bytes[3] & 1U) != 0;
		const std::uint64_t chain =
			(bytes[4] & 1U) ? crypto::chains::AMOY : crypto::chains::POLYGON;
		(void)order.struct_hash();
		(void)order.type_hash(neg_risk, chain, v3);

		static const Result<crypto::PrivateKey> fixed_key = crypto::PrivateKey::from_hex(
			"0xac0974bec39a17e36ba4a6b4d238ff944bacb478cbed5efcae784d7bf4f2ff80");
		if (fixed_key && !order.maker.is_zero()) {
			order.signer = order.maker;
			order.signature_type = static_cast<std::uint8_t>(crypto::SignatureType::Poly1271);
			(void)crypto::sign_order_v2_poly1271(*fixed_key, order, neg_risk, chain, v3);
		}
	}
}

inline void fuzz_wide_math(std::span<const std::uint8_t> bytes) {
	const std::string_view text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
	try {
		const Decimal parsed = Decimal::from_string(text);
		(void)parsed.to_string();
		(void)parsed.to_uint64_scaled(6);
	} catch (const std::exception&) {
	}

	if (bytes.size() >= 24) {
		std::uint64_t a = 0;
		std::uint64_t b = 0;
		std::uint64_t d = 0;
		std::memcpy(&a, bytes.data(), 8);
		std::memcpy(&b, bytes.data() + 8, 8);
		std::memcpy(&d, bytes.data() + 16, 8);
		try {
			(void)detail::mul_div(a, b, d);
		} catch (const std::exception&) {
		}
		const Decimal lhs(static_cast<std::int64_t>(a));
		const Decimal rhs(static_cast<std::int64_t>(b));
		try {
			(void)(lhs + rhs);
		} catch (const std::exception&) {
		}
		try {
			(void)(lhs - rhs);
		} catch (const std::exception&) {
		}
		try {
			(void)(lhs * rhs);
		} catch (const std::exception&) {
		}
		try {
			(void)(lhs / rhs);
		} catch (const std::exception&) {
		}
		const int scale = static_cast<int>(bytes[0] % 24) - 2;
		try {
			(void)lhs.to_uint64_scaled(scale);
		} catch (const std::exception&) {
		}
	}
}

} // namespace polymarket::fuzz
