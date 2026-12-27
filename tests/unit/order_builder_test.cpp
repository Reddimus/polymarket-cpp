/// @file order_builder_test.cpp
/// @brief Unit tests for order builders

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "polymarket/clob/order_builder.hpp"

using namespace polymarket;
using namespace polymarket::clob;

TEST_CASE("LimitOrderBuilder", "[clob][order]") {
	Address signer = Address::from_hex("0xf39Fd6e51aad88F6F4ce6aB8827279cffFb92266");
	Address maker = signer;
	auto token_id = uint256_t::from_uint64(12345);

	SECTION("Valid buy order") {
		auto builder = LimitOrderBuilder::create(signer, maker, SignatureType::EOA,
												 TickSize::Hundredth, 0, false);
		builder.token_id(token_id);
		builder.side(Side::Buy);
		builder.price(Decimal("0.5"));
		builder.size(Decimal("10"));

		auto result = builder.build();
		REQUIRE(result.has_value());
		REQUIRE(result->order.side == 0); // BUY
		REQUIRE(result->order.maker == maker);
		REQUIRE(result->order.signer == signer);
	}

	SECTION("Valid sell order") {
		auto builder = LimitOrderBuilder::create(signer, maker, SignatureType::EOA,
												 TickSize::Hundredth, 0, false);
		builder.token_id(token_id);
		builder.side(Side::Sell);
		builder.price(Decimal("0.6"));
		builder.size(Decimal("5"));

		auto result = builder.build();
		REQUIRE(result.has_value());
		REQUIRE(result->order.side == 1); // SELL
	}

	SECTION("Missing token_id") {
		auto builder = LimitOrderBuilder::create(signer, maker, SignatureType::EOA,
												 TickSize::Hundredth, 0, false);
		builder.side(Side::Buy);
		builder.price(Decimal("0.5"));
		builder.size(Decimal("10"));

		auto result = builder.build();
		REQUIRE(!result.has_value());
		REQUIRE(result.error().code() == ErrorCode::ValidationError);
	}

	SECTION("Missing price") {
		auto builder = LimitOrderBuilder::create(signer, maker, SignatureType::EOA,
												 TickSize::Hundredth, 0, false);
		builder.token_id(token_id);
		builder.side(Side::Buy);
		builder.size(Decimal("10"));

		auto result = builder.build();
		REQUIRE(!result.has_value());
		REQUIRE(result.error().code() == ErrorCode::ValidationError);
	}

	SECTION("Missing size") {
		auto builder = LimitOrderBuilder::create(signer, maker, SignatureType::EOA,
												 TickSize::Hundredth, 0, false);
		builder.token_id(token_id);
		builder.side(Side::Buy);
		builder.price(Decimal("0.5"));

		auto result = builder.build();
		REQUIRE(!result.has_value());
		REQUIRE(result.error().code() == ErrorCode::ValidationError);
	}

	SECTION("Missing side") {
		auto builder = LimitOrderBuilder::create(signer, maker, SignatureType::EOA,
												 TickSize::Hundredth, 0, false);
		builder.token_id(token_id);
		builder.price(Decimal("0.5"));
		builder.size(Decimal("10"));

		auto result = builder.build();
		REQUIRE(!result.has_value());
		REQUIRE(result.error().code() == ErrorCode::ValidationError);
	}

	SECTION("Price too low") {
		auto builder = LimitOrderBuilder::create(signer, maker, SignatureType::EOA,
												 TickSize::Hundredth, 0, false);
		builder.token_id(token_id);
		builder.side(Side::Buy);
		builder.price(Decimal("0.0001")); // Below 0.001
		builder.size(Decimal("10"));

		auto result = builder.build();
		REQUIRE(!result.has_value());
		REQUIRE(result.error().code() == ErrorCode::ValidationError);
	}

	SECTION("Price too high") {
		auto builder = LimitOrderBuilder::create(signer, maker, SignatureType::EOA,
												 TickSize::Hundredth, 0, false);
		builder.token_id(token_id);
		builder.side(Side::Buy);
		builder.price(Decimal("0.9999")); // Above 0.999
		builder.size(Decimal("10"));

		auto result = builder.build();
		REQUIRE(!result.has_value());
		REQUIRE(result.error().code() == ErrorCode::ValidationError);
	}
}

TEST_CASE("MarketOrderBuilder", "[clob][order]") {
	Address signer = Address::from_hex("0xf39Fd6e51aad88F6F4ce6aB8827279cffFb92266");
	Address maker = signer;
	auto token_id = uint256_t::from_uint64(12345);

	SECTION("Valid buy order with USDC amount") {
		auto builder = MarketOrderBuilder::create(signer, maker, SignatureType::EOA,
												  TickSize::Hundredth, 0, false);
		builder.token_id(token_id);
		builder.side(Side::Buy);
		builder.amount_usdc(Decimal("10"));

		auto result = builder.build();
		REQUIRE(result.has_value());
		REQUIRE(result->order.side == 0); // BUY
	}

	SECTION("Valid sell order with shares amount") {
		auto builder = MarketOrderBuilder::create(signer, maker, SignatureType::EOA,
												  TickSize::Hundredth, 0, false);
		builder.token_id(token_id);
		builder.side(Side::Sell);
		builder.amount_shares(Decimal("100"));

		auto result = builder.build();
		REQUIRE(result.has_value());
		REQUIRE(result->order.side == 1); // SELL
	}

	SECTION("Buy with shares amount") {
		auto builder = MarketOrderBuilder::create(signer, maker, SignatureType::EOA,
												  TickSize::Hundredth, 0, false);
		builder.token_id(token_id);
		builder.side(Side::Buy);
		builder.amount_shares(Decimal("10"));

		auto result = builder.build();
		REQUIRE(result.has_value());
	}

	SECTION("Missing amount") {
		auto builder = MarketOrderBuilder::create(signer, maker, SignatureType::EOA,
												  TickSize::Hundredth, 0, false);
		builder.token_id(token_id);
		builder.side(Side::Buy);

		auto result = builder.build();
		REQUIRE(!result.has_value());
		REQUIRE(result.error().code() == ErrorCode::ValidationError);
	}
}

TEST_CASE("Salt generation", "[clob][order]") {
	// Salt should be <= 2^53 - 1 for IEEE 754 JSON safety
	constexpr std::uint64_t IEEE754_MAX_SAFE = (1ULL << 53) - 1;

	for (int i = 0; i < 100; ++i) {
		auto salt = generate_salt();
		REQUIRE(salt <= IEEE754_MAX_SAFE);
	}
}

TEST_CASE("Market orders reject zero amounts, invalid prices and overflow",
		  "[clob][order][regression]") {
	const Address signer = Address::from_hex("01");
	for (const char* amount : {"0", "-1", "9223372036854.775807"}) {
		auto builder = MarketOrderBuilder::create(signer, signer, SignatureType::EOA,
												  TickSize::Hundredth, 0, false);
		builder.token_id(uint256_t::from_uint64(1)).side(Side::Buy);
		builder.amount_usdc(Decimal(amount)).price(Decimal("0.001"));
		REQUIRE_FALSE(builder.build());
	}
	auto builder = MarketOrderBuilder::create(signer, signer, SignatureType::EOA,
											  TickSize::Hundredth, 0, false);
	builder.token_id(uint256_t::from_uint64(1)).side(Side::Buy);
	builder.amount_usdc(Decimal("1")).price(Decimal("0"));
	REQUIRE_FALSE(builder.build());
}

TEST_CASE("CLOB V2 and Exchange V3 OrderBuilder options and validation", "[clob][order][v2][v3]") {
	const Address signer = Address::from_hex("0xf39Fd6e51aad88F6F4ce6aB8827279cffFb92266");
	const Address deposit_wallet = Address::from_hex("0xaDEFf2158d668f64308C62ef227C5CcaCAAf976D");
	const uint256_t token_id = uint256_t::from_uint64(101);
	const uint256_t position_id = uint256_t::from_uint64(999);
	Bytes32 meta;
	meta.bytes.fill(0x11);
	Bytes32 bcode;
	bcode.bytes.fill(0x22);

	SECTION("V2 token limit order carries metadata, builder_code, defer_exec, and zero default "
			"expiration") {
		auto builder = LimitOrderBuilder::create(signer, signer, SignatureType::EOA,
												 TickSize::Hundredth, 0, false);
		builder.token_id(token_id)
			.side(Side::Buy)
			.metadata(meta)
			.builder_code(bcode)
			.defer_exec(true)
			.timestamp(1'700'000'000'000LL)
			.salt(7);
		builder.price(Decimal("0.50")).size(Decimal("100"));

		const auto res = builder.build_v2();
		REQUIRE(res);
		REQUIRE(res->protocol_version == 2);
		REQUIRE(res->order.token_id == token_id);
		REQUIRE(res->order.maker_amount == uint256_t::from_uint64(50'000'000));
		REQUIRE(res->order.taker_amount == uint256_t::from_uint64(100'000'000));
		REQUIRE(res->order.metadata == meta);
		REQUIRE(res->order.builder == bcode);
		REQUIRE(res->order.expiration.is_zero());
		REQUIRE(res->defer_exec == true);
	}

	SECTION("V3 position_id selects Exchange V3 and rejects simultaneous token_id + position_id") {
		auto builder = LimitOrderBuilder::create(signer, signer, SignatureType::EOA,
												 TickSize::Hundredth, 0, false);
		builder.position_id(position_id).side(Side::Sell);
		builder.price(Decimal("0.40")).size(Decimal("50"));
		const auto v3 = builder.build_v2();
		REQUIRE(v3);
		REQUIRE(v3->protocol_version == 3);
		REQUIRE(v3->order.token_id == position_id);

		builder.token_id(token_id);
		const auto both = builder.build_v2();
		REQUIRE_FALSE(both);
		REQUIRE(both.error().code() == ErrorCode::ValidationError);
	}

	SECTION("Poly1271 sets signer to deposit wallet maker on V2 and fails on V1") {
		auto v2_builder = LimitOrderBuilder::create(signer, deposit_wallet, SignatureType::Poly1271,
													TickSize::Hundredth, 0, false);
		v2_builder.token_id(token_id).side(Side::Buy);
		v2_builder.price(Decimal("0.50")).size(Decimal("10"));

		const auto v2_res = v2_builder.build_v2();
		REQUIRE(v2_res);
		REQUIRE(v2_res->order.maker == deposit_wallet);
		REQUIRE(v2_res->order.signer == deposit_wallet);
		REQUIRE(v2_res->order.signature_type == static_cast<std::uint8_t>(SignatureType::Poly1271));

		const auto v1_res = v2_builder.build();
		REQUIRE_FALSE(v1_res);
		REQUIRE(v1_res.error().code() == ErrorCode::ValidationError);
	}

	SECTION("TickSize::TenThousandth bounds, zero-amount truncation, and FOK/FAK post_only") {
		auto fine_builder = LimitOrderBuilder::create(signer, signer, SignatureType::EOA,
													  TickSize::TenThousandth, 0, false);
		fine_builder.token_id(token_id).side(Side::Buy);
		fine_builder.price(Decimal("0.0001")).size(Decimal("100"));
		REQUIRE(fine_builder.build());

		fine_builder.price(Decimal("0.9999")).size(Decimal("10"));
		REQUIRE(fine_builder.build());

		// Zero notional truncation is rejected
		fine_builder.price(Decimal("0.001")).size(Decimal("0.000001"));
		REQUIRE_FALSE(fine_builder.build());

		// post_only rejected for FOK and FAK
		auto fok_post_only = LimitOrderBuilder::create(signer, signer, SignatureType::EOA,
													   TickSize::Hundredth, 0, false);
		fok_post_only.token_id(token_id).side(Side::Buy).order_type(OrderType::FOK).post_only(true);
		fok_post_only.price(Decimal("0.50")).size(Decimal("10"));
		REQUIRE_FALSE(fok_post_only.build_v2());
		fok_post_only.order_type(OrderType::FAK);
		REQUIRE_FALSE(fok_post_only.build());

		// Off-tick limit prices are rejected for both order versions
		LimitOrderBuilder off_tick = LimitOrderBuilder::create(signer, signer, SignatureType::EOA,
															   TickSize::Hundredth, 0, false);
		off_tick.token_id(token_id).side(Side::Buy);
		off_tick.price(Decimal("0.505")).size(Decimal("10"));
		REQUIRE_FALSE(off_tick.build());
		REQUIRE_FALSE(off_tick.build_v2());

		// GTD requires positive expiration in V2/V3
		LimitOrderBuilder gtd = LimitOrderBuilder::create(signer, signer, SignatureType::EOA,
														  TickSize::Hundredth, 0, false);
		gtd.token_id(token_id).side(Side::Buy).order_type(OrderType::GTD);
		gtd.price(Decimal("0.50")).size(Decimal("10"));
		REQUIRE_FALSE(gtd.build_v2());
		gtd.expiration(1'700'003'600LL);
		REQUIRE(gtd.build_v2());
	}

	SECTION("Only GTC and GTD limit orders can be post-only") {
		MarketOrderBuilder market = MarketOrderBuilder::create(signer, signer, SignatureType::EOA,
															   TickSize::Hundredth, 0, false);
		market.token_id(token_id).side(Side::Buy).expiration(1'700'003'600LL);
		market.amount_usdc(Decimal("10"));
		market.post_only(true);
		CHECK_FALSE(market.build());
		CHECK_FALSE(market.build_v2());

		LimitOrderBuilder limit = LimitOrderBuilder::create(signer, signer, SignatureType::EOA,
															TickSize::Hundredth, 0, false);
		limit.token_id(token_id).side(Side::Buy).expiration(1'700'003'600LL).post_only(true);
		limit.price(Decimal("0.50")).size(Decimal("10"));

		for (const OrderType type :
			 {OrderType::FOK, OrderType::FAK, OrderType::GTC, OrderType::GTD}) {
			CAPTURE(type);
			market.order_type(type).post_only(true);
			CHECK_FALSE(market.build());
			CHECK_FALSE(market.build_v2());
			market.post_only(false);
			const Result<SignableOrder> v1 = market.build();
			const Result<SignableOrderV2> v2 = market.build_v2();
			REQUIRE(v1);
			REQUIRE(v2);
			CHECK(v1->post_only == false);
			CHECK(v2->post_only == false);

			limit.order_type(type);
			const bool allowed = type == OrderType::GTC || type == OrderType::GTD;
			CHECK(limit.build().has_value() == allowed);
			CHECK(limit.build_v2().has_value() == allowed);
		}
	}
}
