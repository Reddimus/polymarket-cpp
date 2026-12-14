#pragma once

/// @file types.hpp
/// @brief CLOB API types and models
///
/// Defines request and response types for the Polymarket CLOB V1/V2/V3 REST API.

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "polymarket/core/types.hpp"
#include "polymarket/crypto/eip712.hpp"

namespace polymarket::clob {

// Re-export common types
using polymarket::Address;
using polymarket::Bytes32;
using polymarket::Decimal;
using polymarket::Timestamp;
using polymarket::uint256_t;
using polymarket::crypto::Order;
using polymarket::crypto::OrderType;
using polymarket::crypto::OrderV2;
using polymarket::crypto::Side;
using polymarket::crypto::Signature;
using polymarket::crypto::SignatureType;

/// Tick size for price precision
enum class TickSize {
	Tenth,		  ///< 0.1
	Hundredth,	  ///< 0.01
	Thousandth,	  ///< 0.001
	TenThousandth ///< 0.0001
};

/// Convert TickSize to decimal value
[[nodiscard]] inline Decimal to_decimal(TickSize tick) {
	switch (tick) {
		case TickSize::Tenth:
			return Decimal::from_double(0.1);
		case TickSize::Hundredth:
			return Decimal::from_double(0.01);
		case TickSize::Thousandth:
			return Decimal::from_double(0.001);
		case TickSize::TenThousandth:
			return Decimal::from_double(0.0001);
	}
	return Decimal::from_double(0.01);
}

/// Order lifecycle status
enum class OrderStatus {
	Live,	   ///< Active on the book
	Matched,   ///< Fully matched
	Canceled,  ///< Canceled
	Delayed,   ///< Pending matching delay
	Unmatched, ///< Unmatched
};

/// Trade settlement status
enum class TradeStatus {
	Matched,   ///< Matched off-chain
	Mined,	   ///< Mined on-chain
	Confirmed, ///< Confirmed on-chain
	Retrying,  ///< Retrying settlement
	Failed,	   ///< Settlement failed
};

/// Asset type for balance and allowance queries
enum class AssetType {
	Collateral,	 ///< USDC collateral
	Conditional, ///< Conditional outcome tokens
};

/// Price interval for historical price queries
enum class Interval {
	OneMinute, ///< 1m
	OneHour,   ///< 1h
	SixHours,  ///< 6h
	OneDay,	   ///< 1d
	OneWeek,   ///< 1w
	Max,	   ///< max
};

/// Convert Interval to API string
[[nodiscard]] inline std::string_view to_string(Interval interval) {
	switch (interval) {
		case Interval::OneMinute:
			return "1m";
		case Interval::OneHour:
			return "1h";
		case Interval::SixHours:
			return "6h";
		case Interval::OneDay:
			return "1d";
		case Interval::OneWeek:
			return "1w";
		case Interval::Max:
			return "max";
	}
	return "1d";
}

/// Alias for interval string
[[nodiscard]] inline std::string to_interval_string(Interval interval) {
	return std::string(to_string(interval));
}

/// Convert OrderType to API string
[[nodiscard]] inline std::string to_order_type_string(OrderType type) {
	return std::string(crypto::to_string(type));
}

// =====================================================================
// Request Types
// =====================================================================

/// Request for a single token price
struct PriceRequest {
	uint256_t token_id;	  ///< Outcome token ID
	Side side{Side::Buy}; ///< BUY or SELL side
};

/// Request for a token midpoint price
struct MidpointRequest {
	uint256_t token_id; ///< Outcome token ID
};

/// Request for a token bid-ask spread
struct SpreadRequest {
	uint256_t token_id;		  ///< Outcome token ID
	std::optional<Side> side; ///< Optional side filter
};

/// Request for a token orderbook snapshot
struct OrderBookRequest {
	uint256_t token_id;		  ///< Outcome token ID
	std::optional<Side> side; ///< Optional side filter
};

/// Request for historical prices
struct PriceHistoryRequest {
	uint256_t token_id;					   ///< Outcome token ID
	std::optional<Interval> interval;	   ///< Predefined interval (1m..max)
	std::optional<Timestamp> start_ts;	   ///< Start Unix timestamp (seconds)
	std::optional<Timestamp> end_ts;	   ///< End Unix timestamp (seconds)
	std::optional<std::uint32_t> fidelity; ///< Sampling resolution in minutes
};

/// Request filter for open orders
struct OrdersRequest {
	std::optional<std::string> order_id; ///< Specific order ID
	std::optional<Bytes32> market;		 ///< Market condition ID
	std::optional<uint256_t> asset_id;	 ///< Outcome token ID (requires market)
};

/// Request filter for authenticated trade history
struct TradesRequest {
	std::optional<std::string> id;		  ///< Trade ID
	std::optional<Address> taker_address; ///< Taker wallet address
	std::optional<Address> maker_address; ///< Maker wallet address
	std::optional<Bytes32> market;		  ///< Market condition ID
	std::optional<uint256_t> asset_id;	  ///< Outcome token ID
	std::optional<Timestamp> before;	  ///< Upper timestamp bound
	std::optional<Timestamp> after;		  ///< Lower timestamp bound
};

/// Request for balance and exchange allowance
struct BalanceAllowanceRequest {
	AssetType asset_type{AssetType::Collateral}; ///< Collateral or conditional token
	std::optional<uint256_t> token_id;			 ///< Token ID for conditional queries
	std::optional<SignatureType> signature_type; ///< Signature type override
};

// =====================================================================
// Response Types
// =====================================================================

/// Server time response
struct ServerTimeResponse {
	Timestamp timestamp{0}; ///< Server Unix timestamp in seconds
};

/// Health check response
struct HealthResponse {
	std::string status; ///< Health status text (e.g., "OK")
};

/// Price response
struct PriceResponse {
	Decimal price;		  ///< Quoted price
	uint256_t token_id;	  ///< Token ID
	Side side{Side::Buy}; ///< Requested side
};

/// Midpoint response
struct MidpointResponse {
	Decimal mid;		///< Midpoint price
	uint256_t token_id; ///< Token ID
};

/// Spread response
struct SpreadResponse {
	Decimal spread;		///< Bid-ask spread
	uint256_t token_id; ///< Token ID
};

/// Last trade price response
struct LastTradePriceResponse {
	Decimal price;			///< Most recent trade price
	uint256_t token_id;		///< Token ID
	Timestamp timestamp{0}; ///< Trade timestamp when reported by the service
	std::string side;		///< BUY, SELL, or empty when no trades exist
};

/// Orderbook price level
struct OrderBookLevel {
	Decimal price; ///< Level price
	Decimal size;  ///< Aggregate size at this level
};

/// Orderbook snapshot response
struct OrderBookResponse {
	uint256_t token_id;						 ///< Outcome token ID
	std::vector<OrderBookLevel> bids;		 ///< Bid levels
	std::vector<OrderBookLevel> asks;		 ///< Ask levels
	Timestamp timestamp{0};					 ///< Snapshot timestamp (milliseconds)
	std::string hash;						 ///< Orderbook content hash
	std::string market;						 ///< Market condition ID
	std::optional<Decimal> min_order_size;	 ///< Minimum order size if returned
	std::optional<bool> neg_risk;			 ///< NegRisk flag if returned
	std::optional<Decimal> last_trade_price; ///< Last trade price if returned
};

/// Tick size response
struct TickSizeResponse {
	uint256_t token_id;								 ///< Token ID
	TickSize minimum_tick_size{TickSize::Hundredth}; ///< Minimum price increment
};

/// Neg-risk response
struct NegRiskResponse {
	uint256_t token_id;	  ///< Token ID
	bool neg_risk{false}; ///< True for negative-risk markets
};

/// Fee rate response
struct FeeRateResponse {
	uint256_t token_id;			///< Token ID
	std::uint32_t base_fee{0};	///< Base fee in basis points
	std::uint32_t maker_fee{0}; ///< Maker fee in basis points
	std::uint32_t taker_fee{0}; ///< Taker fee in basis points
};

/// Geoblock check response
struct GeoblockResponse {
	bool blocked{false};	  ///< Whether the caller IP is restricted
	std::string country_code; ///< ISO country code
};

/// CLOB market metadata response
struct MarketResponse {
	std::string condition_id;						 ///< Market condition ID
	uint256_t token_id;								 ///< Primary token ID (if available)
	std::string question;							 ///< Market question
	std::string description;						 ///< Resolution rules/description
	std::string market_slug;						 ///< URL slug
	bool active{false};								 ///< Whether market is active
	bool closed{false};								 ///< Whether market is closed
	bool neg_risk{false};							 ///< Whether market is negative-risk
	TickSize minimum_tick_size{TickSize::Hundredth}; ///< Minimum tick size
	Decimal minimum_order_size;						 ///< Minimum order size
	Timestamp end_date_iso{0};						 ///< End timestamp (when numeric)
	std::string icon;								 ///< Market icon URL
};

/// API credentials for CLOB L2 authentication
struct Credentials {
	std::string api_key;	///< API key identifier
	std::string api_secret; ///< Base64-encoded HMAC secret
	std::string passphrase; ///< API key passphrase

	/// Check whether all credential fields are populated
	[[nodiscard]] bool valid() const noexcept {
		return !api_key.empty() && !api_secret.empty() && !passphrase.empty();
	}
};

/// Open order response
struct OpenOrderResponse {
	std::string id;						   ///< Order ID
	std::string owner;					   ///< Owner API key
	uint256_t token_id;					   ///< Outcome token ID
	std::string market;					   ///< Market condition ID
	Side side{Side::Buy};				   ///< Order side
	Decimal price;						   ///< Limit price
	Decimal original_size;				   ///< Original order size
	Decimal size_matched;				   ///< Matched size
	Decimal remaining_size;				   ///< Remaining unfilled size
	OrderType order_type{OrderType::GTC};  ///< Order time-in-force
	OrderStatus status{OrderStatus::Live}; ///< Current status
	Timestamp created_at{0};			   ///< Creation timestamp
	Timestamp expiration{0};			   ///< Expiration timestamp
	std::optional<bool> post_only;		   ///< Post-only flag if present
};

/// Authenticated trade response
struct TradeResponse {
	std::string id;								 ///< Trade ID
	std::string taker_order_id;					 ///< Taker order ID
	std::string market;							 ///< Market condition ID
	uint256_t token_id;							 ///< Outcome token ID
	Side side{Side::Buy};						 ///< Trade side
	Decimal price;								 ///< Execution price
	Decimal size;								 ///< Executed size
	std::string maker_address;					 ///< Maker wallet address
	TradeStatus status{TradeStatus::Matched};	 ///< Settlement status
	Timestamp match_time{0};					 ///< Match timestamp
	std::optional<std::string> transaction_hash; ///< On-chain settlement tx hash
};

/// Order placement response
struct PostOrderResponse {
	std::string order_id;						 ///< Exchange-assigned order ID
	bool success{false};						 ///< Whether the order was accepted
	std::optional<std::string> error_msg;		 ///< Error details on rejection
	std::string status;							 ///< Order status text
	std::optional<std::string> transaction_hash; ///< First settlement transaction hash if matched
	std::vector<std::string> transaction_hashes; ///< All settlement transaction hashes
	std::vector<std::string> trade_ids;			 ///< Trade IDs for immediate fills
};

/// Cancel orders response
struct CancelOrdersResponse {
	std::vector<std::string> canceled;						 ///< Canceled order IDs
	std::vector<std::string> not_canceled;					 ///< IDs that could not be canceled
	std::map<std::string, std::string> not_canceled_reasons; ///< Per-order failure reasons
};

/// Balance and allowance response
struct BalanceAllowanceResponse {
	Decimal balance;							   ///< Account balance
	Decimal allowance;							   ///< Primary allowance (or max across contracts)
	std::map<std::string, std::string> allowances; ///< Per-contract allowance map
};

/// User notification response
struct NotificationResponse {
	std::string id;			 ///< Notification ID
	std::string type;		 ///< Notification type
	std::string message;	 ///< Notification payload or summary
	Timestamp created_at{0}; ///< Creation timestamp
	bool read{false};		 ///< Read status
};

/// Order reward scoring status
struct OrderScoringResponse {
	std::string order_id; ///< Order ID
	bool scoring{false};  ///< True if eligible for liquidity rewards
};

/// Heartbeat response
struct HeartbeatResponse {
	std::string heartbeat_id; ///< Assigned or echoed heartbeat ID
	Timestamp timestamp{0};	  ///< Server timestamp if reported
};

/// Single price history point
struct PriceHistoryPoint {
	Timestamp timestamp{0}; ///< Unix timestamp in seconds
	Decimal price;			///< Price at timestamp
};

/// Historical price series response
struct PriceHistoryResponse {
	uint256_t token_id;						///< Outcome token ID
	std::vector<PriceHistoryPoint> history; ///< Chronological price samples
};

// =====================================================================
// Signed Order Types (V1 and V2/V3)
// =====================================================================

/// Legacy V1 signable order (before signing)
struct SignableOrder {
	Order order;						  ///< V1 EIP-712 order fields
	OrderType order_type{OrderType::GTC}; ///< Time-in-force
	std::optional<bool> post_only;		  ///< Post-only flag
};

/// Legacy V1 signed order (ready for submission)
struct SignedOrder {
	Order order;						  ///< V1 EIP-712 order fields
	Signature signature;				  ///< 65-byte recoverable ECDSA signature
	OrderType order_type{OrderType::GTC}; ///< Time-in-force
	std::string owner;					  ///< Owner API key
	std::optional<bool> post_only;		  ///< Post-only flag
};

/// CLOB V2 / Exchange V3 signable order (before signing)
struct SignableOrderV2 {
	OrderV2 order;						  ///< V2/V3 order fields
	std::uint8_t protocol_version{2};	  ///< 2 for token orders, 3 for position orders
	OrderType order_type{OrderType::GTC}; ///< Time-in-force
	std::optional<bool> post_only;		  ///< Post-only flag
	std::optional<bool> defer_exec;		  ///< Deferred execution flag
};

/// CLOB V2 / Exchange V3 signed order (ready for submission)
struct SignedOrderV2 {
	OrderV2 order;						  ///< V2/V3 order fields
	std::string signature;				  ///< 0x-prefixed ECDSA or wrapped Poly1271 signature
	std::uint8_t protocol_version{2};	  ///< 2 for token orders, 3 for position orders
	OrderType order_type{OrderType::GTC}; ///< Time-in-force
	std::string owner;					  ///< Owner API key
	std::optional<bool> post_only;		  ///< Post-only flag
	std::optional<bool> defer_exec;		  ///< Deferred execution flag
};

} // namespace polymarket::clob
