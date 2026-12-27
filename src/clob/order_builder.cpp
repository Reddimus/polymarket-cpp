/// @file order_builder.cpp
/// @brief Type-safe V1, V2, and Exchange V3 order builder implementation

#include "polymarket/clob/order_builder.hpp"

#include <chrono>
#include <cstdint>

#include "../detail/wide.hpp"
#include "polymarket/crypto/eip712.hpp"

namespace polymarket::clob {

namespace {

constexpr std::uint64_t kScale = 1'000'000;

struct Amounts {
	uint256_t maker;
	uint256_t taker;
};

struct AssetSelection {
	uint256_t id;
	std::uint8_t protocol_version{2};
};

Result<Amounts> assign_amounts(Side side, std::uint64_t usdc, std::uint64_t shares) {
	if (usdc == 0 || shares == 0)
		return std::unexpected(Error::validation("Order maker and taker amounts must be positive"));
	if (side == Side::Buy)
		return Amounts{uint256_t::from_uint64(usdc), uint256_t::from_uint64(shares)};
	return Amounts{uint256_t::from_uint64(shares), uint256_t::from_uint64(usdc)};
}

Result<Amounts> compute_limit_amounts(const std::optional<Side>& side,
									  const std::optional<Decimal>& price,
									  const std::optional<Decimal>& size, TickSize tick_size) {
	if (!side)
		return std::unexpected(Error::validation("side is required"));
	if (!price)
		return std::unexpected(Error::validation("price is required for limit orders"));
	if (!size)
		return std::unexpected(Error::validation("size is required for limit orders"));
	if (size->raw() <= 0)
		return std::unexpected(Error::validation("size must be positive"));
	const Decimal min_tick = to_decimal(tick_size);
	const Decimal max_price = Decimal::ONE - min_tick;
	if (*price < min_tick || *price > max_price)
		return std::unexpected(Error::validation("price is outside allowed tick range"));
	if (price->raw() % min_tick.raw() != 0)
		return std::unexpected(Error::validation("price must be a multiple of tick size"));

	const std::uint64_t shares = size->to_uint64_scaled(6);
	const std::uint64_t price_scaled = price->to_uint64_scaled(6);
	const std::uint64_t usdc = detail::mul_div(shares, price_scaled, kScale);
	return assign_amounts(*side, usdc, shares);
}

Result<Amounts> compute_market_amounts(const std::optional<Side>& side,
									   const std::optional<Decimal>& amount, bool is_usdc,
									   const std::optional<Decimal>& price, TickSize tick_size) {
	if (!side)
		return std::unexpected(Error::validation("side is required"));
	if (!amount)
		return std::unexpected(Error::validation("amount is required for market orders"));

	const Decimal min_tick = to_decimal(tick_size);
	const Decimal max_price = Decimal::ONE - min_tick;
	const Decimal effective_price = price.value_or((*side == Side::Buy) ? max_price : min_tick);
	if (amount->raw() <= 0 || effective_price < min_tick || effective_price > max_price) {
		return std::unexpected(
			Error::validation("Market amount must be positive and price within tick bounds"));
	}
	if (effective_price.raw() % min_tick.raw() != 0)
		return std::unexpected(Error::validation("price must be a multiple of tick size"));

	const std::uint64_t amount_scaled = amount->to_uint64_scaled(6);
	const std::uint64_t price_scaled = effective_price.to_uint64_scaled(6);
	if (is_usdc) {
		const std::uint64_t shares = detail::mul_div(amount_scaled, kScale, price_scaled);
		return assign_amounts(*side, amount_scaled, shares);
	}
	const std::uint64_t usdc = detail::mul_div(amount_scaled, price_scaled, kScale);
	return assign_amounts(*side, usdc, amount_scaled);
}

Result<void> validate_order_flags(OrderType order_type, std::optional<bool> post_only) {
	if (post_only.value_or(false) &&
		(order_type == OrderType::FOK || order_type == OrderType::FAK)) {
		return std::unexpected(
			Error::validation("post_only is only supported on GTC and GTD orders"));
	}
	return {};
}

uint256_t default_v1_expiration() {
	const auto future = std::chrono::system_clock::now() + std::chrono::hours(24);
	const std::int64_t ts =
		std::chrono::duration_cast<std::chrono::seconds>(future.time_since_epoch()).count();
	return uint256_t::from_uint64(static_cast<std::uint64_t>(ts));
}

Result<AssetSelection> select_v2_asset(const std::optional<uint256_t>& token_id,
									   const std::optional<uint256_t>& position_id) {
	if (token_id && position_id) {
		return std::unexpected(Error::validation(
			"Unable to build Order: provide exactly one of token ID or position ID"));
	}
	if (position_id)
		return AssetSelection{.id = *position_id, .protocol_version = 3};
	if (token_id)
		return AssetSelection{.id = *token_id, .protocol_version = 2};
	return std::unexpected(
		Error::validation("Unable to build Order: provide one of token ID or position ID"));
}

Result<SignableOrder> assemble_v1(const std::optional<uint256_t>& token_id, Side side,
								  const Amounts& amounts, const Address& maker,
								  const Address& signer, const std::optional<Address>& taker,
								  SignatureType sig_type, std::uint32_t fee_rate,
								  const std::optional<std::uint64_t>& nonce,
								  const std::optional<Timestamp>& expiration,
								  const std::optional<std::uint64_t>& salt_override,
								  OrderType order_type, std::optional<bool> post_only) {
	if (!token_id)
		return std::unexpected(Error::validation("token_id is required"));
	if (sig_type == SignatureType::Poly1271) {
		return std::unexpected(
			Error::validation("signature type POLY_1271 is not supported for V1 orders"));
	}
	if (const Result<void> valid = validate_order_flags(order_type, post_only); !valid)
		return std::unexpected(valid.error());
	const std::uint64_t salt = salt_override.value_or(generate_salt());
	SignableOrder signable;
	signable.order.salt = uint256_t::from_uint64(salt);
	signable.order.maker = maker;
	signable.order.signer = signer;
	signable.order.taker = taker.value_or(Address{});
	signable.order.token_id = *token_id;
	signable.order.maker_amount = amounts.maker;
	signable.order.taker_amount = amounts.taker;
	signable.order.expiration =
		(expiration.has_value() && *expiration > 0)
			? uint256_t::from_uint64(static_cast<std::uint64_t>(*expiration))
			: default_v1_expiration();
	signable.order.nonce = uint256_t::from_uint64(nonce.value_or(0));
	signable.order.fee_rate_bps = uint256_t::from_uint64(fee_rate);
	signable.order.side = static_cast<std::uint8_t>(side);
	signable.order.signature_type = static_cast<std::uint8_t>(sig_type);
	signable.order_type = order_type;
	signable.post_only = post_only;
	return signable;
}

Result<SignableOrderV2>
assemble_v2(const std::optional<uint256_t>& token_id, const std::optional<uint256_t>& position_id,
			Side side, const Amounts& amounts, const Address& maker, const Address& signer,
			SignatureType sig_type, const std::optional<Timestamp>& expiration,
			const std::optional<Bytes32>& metadata, const std::optional<Bytes32>& builder_code,
			const std::optional<Timestamp>& timestamp_ms,
			const std::optional<std::uint64_t>& salt_override, OrderType order_type,
			std::optional<bool> post_only, std::optional<bool> defer_exec) {
	const Result<AssetSelection> asset = select_v2_asset(token_id, position_id);
	if (!asset)
		return std::unexpected(asset.error());
	if (sig_type == SignatureType::Poly1271 && maker.is_zero()) {
		return std::unexpected(Error::validation(
			"A non-zero deposit wallet funder address is required with Poly1271 signature type"));
	}
	if (expiration && *expiration < 0)
		return std::unexpected(Error::validation("expiration must be non-negative"));
	if (order_type == OrderType::GTD && (!expiration.has_value() || *expiration <= 0))
		return std::unexpected(Error::validation("GTD orders require a positive expiration"));
	if (const Result<void> valid = validate_order_flags(order_type, post_only); !valid)
		return std::unexpected(valid.error());
	const Timestamp ts = timestamp_ms.value_or(now_ms());
	if (ts < 0)
		return std::unexpected(Error::validation("timestamp must be non-negative"));

	const std::uint64_t salt = salt_override.value_or(generate_salt());
	const Address effective_signer = sig_type == SignatureType::Poly1271 ? maker : signer;

	SignableOrderV2 signable;
	signable.protocol_version = asset->protocol_version;
	signable.order.salt = uint256_t::from_uint64(salt);
	signable.order.maker = maker;
	signable.order.signer = effective_signer;
	signable.order.token_id = asset->id;
	signable.order.maker_amount = amounts.maker;
	signable.order.taker_amount = amounts.taker;
	signable.order.side = static_cast<std::uint8_t>(side);
	signable.order.signature_type = static_cast<std::uint8_t>(sig_type);
	signable.order.timestamp = uint256_t::from_uint64(static_cast<std::uint64_t>(ts));
	signable.order.metadata = metadata.value_or(Bytes32{});
	signable.order.builder = builder_code.value_or(Bytes32{});
	signable.order.expiration =
		uint256_t::from_uint64(static_cast<std::uint64_t>(expiration.value_or(0)));
	signable.order_type = order_type;
	signable.post_only = post_only;
	signable.defer_exec = defer_exec;
	return signable;
}

} // namespace

// =========================================================================
// LimitOrderBuilder Implementation
// =========================================================================

Result<SignableOrder> OrderBuilder<Limit>::build() const try {
	if (!side_.has_value())
		return std::unexpected(Error::validation("Order side is required"));
	const Result<Amounts> amounts = compute_limit_amounts(side_, price_, size_, tick_size_);
	if (!amounts)
		return std::unexpected(amounts.error());
	return assemble_v1(token_id_, *side_, *amounts, maker_, signer_, taker_, signature_type_,
					   fee_rate_, nonce_, expiration_, salt_, order_type_.value_or(OrderType::GTC),
					   post_only_);
} catch (const std::exception& error) {
	return std::unexpected(Error::validation(error.what()));
}

Result<SignableOrderV2> OrderBuilder<Limit>::build_v2() const try {
	if (!side_.has_value())
		return std::unexpected(Error::validation("Order side is required"));
	const Result<Amounts> amounts = compute_limit_amounts(side_, price_, size_, tick_size_);
	if (!amounts)
		return std::unexpected(amounts.error());
	return assemble_v2(token_id_, position_id_, *side_, *amounts, maker_, signer_, signature_type_,
					   expiration_, metadata_, builder_code_, timestamp_ms_, salt_,
					   order_type_.value_or(OrderType::GTC), post_only_, defer_exec_);
} catch (const std::exception& error) {
	return std::unexpected(Error::validation(error.what()));
}

// =========================================================================
// MarketOrderBuilder Implementation
// =========================================================================

Result<SignableOrder> OrderBuilder<Market>::build() const try {
	if (!side_.has_value())
		return std::unexpected(Error::validation("Order side is required"));
	if (post_only_.value_or(false))
		return std::unexpected(Error::validation("Market orders cannot be post_only"));
	const Result<Amounts> amounts =
		compute_market_amounts(side_, amount_, is_usdc_, price_, tick_size_);
	if (!amounts)
		return std::unexpected(amounts.error());
	return assemble_v1(token_id_, *side_, *amounts, maker_, signer_, taker_, signature_type_,
					   fee_rate_, nonce_, std::nullopt, salt_, order_type_.value_or(OrderType::FOK),
					   post_only_);
} catch (const std::exception& error) {
	return std::unexpected(Error::validation(error.what()));
}

Result<SignableOrderV2> OrderBuilder<Market>::build_v2() const try {
	if (!side_.has_value())
		return std::unexpected(Error::validation("Order side is required"));
	if (post_only_.value_or(false))
		return std::unexpected(Error::validation("Market orders cannot be post_only"));
	const Result<Amounts> amounts =
		compute_market_amounts(side_, amount_, is_usdc_, price_, tick_size_);
	if (!amounts)
		return std::unexpected(amounts.error());
	return assemble_v2(token_id_, position_id_, *side_, *amounts, maker_, signer_, signature_type_,
					   expiration_, metadata_, builder_code_, timestamp_ms_, salt_,
					   order_type_.value_or(OrderType::FOK), post_only_, defer_exec_);
} catch (const std::exception& error) {
	return std::unexpected(Error::validation(error.what()));
}

} // namespace polymarket::clob
