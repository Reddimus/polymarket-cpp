#pragma once

/// @file order_builder.hpp
/// @brief Type-safe order builders for CLOB V1, V2, and Exchange V3 limit and market orders
///
/// Provides fluent builders that validate order parameters at build time.

#include <chrono>
#include <cstdint>
#include <optional>
#include <random>

#include "polymarket/clob/types.hpp"
#include "polymarket/core/error.hpp"

namespace polymarket::clob {

// Forward declaration
class Client;

/// Constants for order validation and scaling
namespace constants {
/// Decimal places for USDC collateral
constexpr std::uint32_t USDC_DECIMALS = 6;
/// Maximum decimal places for share size
constexpr std::uint32_t LOT_SIZE_SCALE = 2;
/// Maximum safe JSON integer (2^53 - 1)
constexpr std::uint64_t IEEE754_MAX_SAFE = (1ULL << 53) - 1;
} // namespace constants

/// Generate a random salt masked to the IEEE 754 safe integer range (<= 2^53 - 1)
[[nodiscard]] inline std::uint64_t generate_salt() {
	static thread_local std::mt19937_64 rng{std::random_device{}()};
	return rng() & constants::IEEE754_MAX_SAFE;
}

/// Marker type for limit order builders
struct Limit {};

/// Marker type for market order builders
struct Market {};

/// Type-safe order builder supporting both legacy V1 and CLOB V2 / Exchange V3 orders
///
/// @tparam OrderKind Either Limit, Market, or void (shared base)
template <typename OrderKind>
class OrderBuilder {
public:
	/// Set the conditional token ID (required for V1 and V2 token orders)
	OrderBuilder& token_id(uint256_t id) {
		token_id_ = id;
		return *this;
	}

	/// Set the Exchange V3 position ID (mutually exclusive with token_id in build_v2)
	OrderBuilder& position_id(uint256_t id) {
		position_id_ = id;
		return *this;
	}

	/// Set the order side (required)
	OrderBuilder& side(Side s) {
		side_ = s;
		return *this;
	}

	/// Set the on-chain cancellation nonce (V1 only, defaults to 0)
	OrderBuilder& nonce(std::uint64_t n) {
		nonce_ = n;
		return *this;
	}

	/// Set expiration timestamp in Unix seconds (used for GTD orders)
	OrderBuilder& expiration(Timestamp exp) {
		expiration_ = exp;
		return *this;
	}

	/// Set taker address (V1 only, defaults to zero address)
	OrderBuilder& taker(Address addr) {
		taker_ = addr;
		return *this;
	}

	/// Set order type (defaults to GTC for limit, FOK for market)
	OrderBuilder& order_type(OrderType type) {
		order_type_ = type;
		return *this;
	}

	/// Set post-only flag (only valid for GTC/GTD limit orders)
	OrderBuilder& post_only(bool po) {
		post_only_ = po;
		return *this;
	}

	/// Set 32-byte order metadata (V2/V3 only, defaults to zero)
	OrderBuilder& metadata(Bytes32 meta) {
		metadata_ = meta;
		return *this;
	}

	/// Set 32-byte builder attribution code (V2/V3 only, defaults to zero)
	OrderBuilder& builder_code(Bytes32 code) {
		builder_code_ = code;
		return *this;
	}

	/// Set deferred execution flag (V2/V3 only)
	OrderBuilder& defer_exec(bool defer) {
		defer_exec_ = defer;
		return *this;
	}

	/// Override the V2/V3 creation timestamp in Unix milliseconds (defaults to now_ms())
	OrderBuilder& timestamp(Timestamp ts_ms) {
		timestamp_ms_ = ts_ms;
		return *this;
	}

	/// Override the random order salt (primarily for deterministic signing tests)
	OrderBuilder& salt(std::uint64_t value) {
		salt_ = value;
		return *this;
	}

protected:
	friend class Client;

	/// Construct builder with account and market metadata
	OrderBuilder(Address signer, Address maker, SignatureType sig_type, TickSize tick_size,
				 std::uint32_t fee_rate, bool neg_risk)
		: signer_(signer), maker_(maker), signature_type_(sig_type), tick_size_(tick_size),
		  fee_rate_(fee_rate), neg_risk_(neg_risk) {}

	std::optional<uint256_t> token_id_;		///< CTF token ID
	std::optional<uint256_t> position_id_;	///< V3 position ID
	std::optional<Side> side_;				///< Order side
	std::optional<Decimal> price_;			///< Order price
	std::optional<Decimal> size_;			///< Order size in shares
	std::optional<std::uint64_t> nonce_;	///< V1 cancel nonce
	std::optional<Timestamp> expiration_;	///< Expiration Unix seconds
	std::optional<Address> taker_;			///< V1 taker restriction
	std::optional<OrderType> order_type_;	///< Order time-in-force
	std::optional<bool> post_only_;			///< Post-only flag
	std::optional<Bytes32> metadata_;		///< V2/V3 metadata
	std::optional<Bytes32> builder_code_;	///< V2/V3 builder attribution code
	std::optional<bool> defer_exec_;		///< V2/V3 deferExec flag
	std::optional<Timestamp> timestamp_ms_; ///< Optional explicit V2/V3 timestamp (ms)
	std::optional<std::uint64_t> salt_;		///< Optional explicit salt

	Address signer_;			   ///< Signer address
	Address maker_;				   ///< Maker/funder address
	SignatureType signature_type_; ///< Signature type
	TickSize tick_size_;		   ///< Market minimum tick size
	std::uint32_t fee_rate_;	   ///< Market fee rate in bps (V1)
	bool neg_risk_;				   ///< Market neg-risk flag
};

/// Limit order builder
template <>
class OrderBuilder<Limit> : public OrderBuilder<void> {
public:
	/// Create a new limit order builder
	static OrderBuilder<Limit> create(Address signer, Address maker, SignatureType sig_type,
									  TickSize tick_size, std::uint32_t fee_rate, bool neg_risk) {
		return OrderBuilder<Limit>(signer, maker, sig_type, tick_size, fee_rate, neg_risk);
	}

	/// Set the limit price (required for limit orders)
	OrderBuilder& price(Decimal p) {
		price_ = p;
		return *this;
	}

	/// Set the size in shares (required for limit orders)
	OrderBuilder& size(Decimal s) {
		size_ = s;
		return *this;
	}

	/// Build and validate a legacy V1 order
	[[nodiscard]] Result<SignableOrder> build() const;

	/// Build and validate a CLOB V2 (token_id) or Exchange V3 (position_id) order
	[[nodiscard]] Result<SignableOrderV2> build_v2() const;

private:
	friend class Client;
	using OrderBuilder<void>::OrderBuilder;
};

/// Market order builder
template <>
class OrderBuilder<Market> : public OrderBuilder<void> {
public:
	/// Create a new market order builder
	static OrderBuilder<Market> create(Address signer, Address maker, SignatureType sig_type,
									   TickSize tick_size, std::uint32_t fee_rate, bool neg_risk) {
		return OrderBuilder<Market>(signer, maker, sig_type, tick_size, fee_rate, neg_risk);
	}

	/// Set the amount in USDC (for buy orders)
	OrderBuilder& amount_usdc(Decimal amount) {
		amount_ = amount;
		is_usdc_ = true;
		return *this;
	}

	/// Set the amount in shares (for buy or sell orders)
	OrderBuilder& amount_shares(Decimal amount) {
		amount_ = amount;
		is_usdc_ = false;
		return *this;
	}

	/// Set price hint (optional, defaults to worst price bound when omitted)
	OrderBuilder& price(Decimal p) {
		price_ = p;
		return *this;
	}

	/// Build and validate a legacy V1 market order
	[[nodiscard]] Result<SignableOrder> build() const;

	/// Build and validate a CLOB V2 (token_id) or Exchange V3 (position_id) market order
	[[nodiscard]] Result<SignableOrderV2> build_v2() const;

private:
	friend class Client;
	using OrderBuilder<void>::OrderBuilder;
	std::optional<Decimal> amount_;
	bool is_usdc_{false};
};

/// Alias for limit order builder
using LimitOrderBuilder = OrderBuilder<Limit>;
/// Alias for market order builder
using MarketOrderBuilder = OrderBuilder<Market>;

} // namespace polymarket::clob
