#pragma once

/// @file websocket.hpp
/// @brief WebSocket client for real-time CLOB market data and user events
///
/// Provides subscription-based streaming for:
/// - Market channel: orderbook updates, price changes, trades
/// - User channel: order/trade events as UserEvent JSON (authenticated)

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "polymarket/clob/types.hpp"
#include "polymarket/core/error.hpp"

namespace polymarket::clob {

// =========================================================================
// WebSocket Message Types
// =========================================================================

/// Orderbook snapshot message
struct BookSnapshot {
	uint256_t asset_id;				  ///< Outcome token ID
	std::vector<OrderBookLevel> bids; ///< Bid price levels
	std::vector<OrderBookLevel> asks; ///< Ask price levels
	Timestamp timestamp;			  ///< Event timestamp
	std::string hash;				  ///< Orderbook state hash
};

/// Legacy single-level wrapper; current price_change arrays use MarketEvent.
struct BookDelta {
	uint256_t asset_id;	 ///< Outcome token ID
	Decimal price;		 ///< Price level
	Decimal size;		 ///< New size at price level (0 = level removed)
	Side side;			 ///< Order side
	Timestamp timestamp; ///< Event timestamp
};

/// Legacy single-price wrapper; current price_change arrays use MarketEvent.
struct PriceChange {
	uint256_t asset_id;	 ///< Outcome token ID
	Decimal price;		 ///< Updated price
	Side side;			 ///< Order side
	Timestamp timestamp; ///< Event timestamp
};

/// Last trade price message
struct LastTradePriceMessage {
	uint256_t asset_id;	 ///< Outcome token ID
	Decimal price;		 ///< Last traded price
	Timestamp timestamp; ///< Event timestamp
};

/// Tick size change message
struct TickSizeChange {
	uint256_t asset_id;		///< Outcome token ID
	TickSize new_tick_size; ///< Updated minimum tick size
	Timestamp timestamp;	///< Event timestamp
};

/// Legacy best-bid/ask wrapper; current events use MarketEvent.
struct BestBidAsk {
	uint256_t asset_id;				 ///< Outcome token ID
	std::optional<Decimal> best_bid; ///< Best bid price
	std::optional<Decimal> best_ask; ///< Best ask price
	Timestamp timestamp;			 ///< Event timestamp
};

/// Legacy new-market wrapper; current events use MarketEvent.
struct NewMarket {
	std::vector<uint256_t> asset_ids; ///< Associated outcome token IDs
	std::string condition_id;		  ///< Market condition ID
	Timestamp timestamp;			  ///< Event timestamp
};

/// Legacy resolution wrapper; current events use MarketEvent.
struct MarketResolved {
	std::vector<uint256_t> asset_ids; ///< Associated outcome token IDs
	std::string condition_id;		  ///< Market condition ID
	std::string winner;				  ///< Winning outcome label
	Timestamp timestamp;			  ///< Event timestamp
};

/// Legacy fill wrapper; current order/trade events use UserEvent.
struct OrderFill {
	std::string order_id;						 ///< Order ID
	uint256_t asset_id;							 ///< Outcome token ID
	Decimal price;								 ///< Fill price
	Decimal size;								 ///< Filled size
	Side side;									 ///< Order side
	bool is_taker;								 ///< True when filled as taker
	Timestamp timestamp;						 ///< Event timestamp
	std::optional<std::string> transaction_hash; ///< On-chain settlement tx hash
};

/// Legacy cancellation wrapper; current order events use UserEvent.
struct OrderCancel {
	std::string order_id; ///< Canceled order ID
	uint256_t asset_id;	  ///< Outcome token ID
	std::string reason;	  ///< Cancellation reason
	Timestamp timestamp;  ///< Event timestamp
};

/// Legacy confirmation wrapper; current trade events use UserEvent.
struct TradeConfirm {
	std::string trade_id; ///< Trade ID
	std::string order_id; ///< Order ID
	uint256_t asset_id;	  ///< Outcome token ID
	Decimal price;		  ///< Execution price
	Decimal size;		  ///< Executed size
	TradeStatus status;	  ///< Settlement status
	Timestamp timestamp;  ///< Event timestamp
};

/// Market events without a typed decoder, including price_change arrays.
struct MarketEvent {
	std::string event_type; ///< Wire event_type string
	std::string json;		///< Complete raw JSON payload
};

/// Current user order/trade event; preserves all service fields as JSON.
struct UserEvent {
	std::string event_type; ///< Wire event_type string ("order" or "trade")
	std::string json;		///< Complete raw JSON payload
};

/// Union of selected typed market messages and raw user events
using WsMessage = std::variant<BookSnapshot, BookDelta, PriceChange, LastTradePriceMessage,
							   TickSizeChange, BestBidAsk, NewMarket, MarketResolved, OrderFill,
							   OrderCancel, TradeConfirm, UserEvent, MarketEvent>;

/// WebSocket error
struct WsError {
	int code{0};		 ///< Error code
	std::string message; ///< Diagnostic description
};

// =========================================================================
// Callback Types
// =========================================================================

/// Callback for WebSocket messages
using WsMessageCallback = std::function<void(const WsMessage&)>;

/// Callback for WebSocket errors
using WsErrorCallback = std::function<void(const WsError&)>;

/// Callback for connection state changes
using WsStateCallback = std::function<void(bool connected)>;

// =========================================================================
// WebSocket Configuration
// =========================================================================

/// WebSocket client configuration
struct WsConfig {
	std::string url{"wss://ws-subscriptions-clob.polymarket.com/ws/market"}; ///< Endpoint URL
	std::chrono::seconds reconnect_delay{5};  ///< Reserved compatibility reconnect delay
	std::uint16_t max_reconnect_attempts{10}; ///< Reserved compatibility retry cap
	bool auto_reconnect{false};				  ///< Reserved; reconnect explicitly via connect()
	std::chrono::seconds ping_interval{10};	  ///< Clamped to 1..10 seconds on connect
	bool enable_custom_features{false};		  ///< Enable extended market event notifications
};

/// Subscription ID for tracking active subscriptions
struct SubscriptionId {
	std::uint64_t id{0}; ///< Monotonic local registration ID

	/// Whether this subscription handle is non-zero
	[[nodiscard]] bool valid() const noexcept { return id != 0; }
};

/// Channel type
enum class ChannelType {
	Market, ///< Public market data
	User,	///< Authenticated user events
};

// =========================================================================
// WebSocket Client
// =========================================================================

/// WebSocket streaming client for real-time CLOB data
///
/// One /ws/market or /ws/user connection per client; use two clients for both.
/// Reconnect explicitly and register subscriptions again after a close.
/// Service callbacks can disconnect or destroy either client without waiting for
/// a worker. Destruction cancels pending callbacks. An active callback must own
/// its captures through return. Call connect() outside callbacks and externally
/// serialize other operations. Callback exceptions are contained.
class WebSocketClient {
public:
	/// Create a WebSocket client for public market data
	explicit WebSocketClient(WsConfig config = {});

	/// With credentials; the default URL becomes /ws/user. A custom URL selects the channel.
	WebSocketClient(WsConfig config, Credentials credentials);

	/// Destructor (disconnects active worker thread)
	~WebSocketClient();

	// Non-copyable but moveable
	WebSocketClient(const WebSocketClient&) = delete;
	WebSocketClient& operator=(const WebSocketClient&) = delete;
	/// Move constructor
	WebSocketClient(WebSocketClient&&) noexcept;
	/// Move assignment operator
	WebSocketClient& operator=(WebSocketClient&&) noexcept;

	// =========================================================================
	// Connection Management
	// =========================================================================

	/// Connect to the WebSocket server
	[[nodiscard]] VoidResult connect();

	/// Disconnect from the server
	void disconnect();

	/// Check if connected
	[[nodiscard]] bool is_connected() const noexcept;

	// =========================================================================
	// Market Channel (Public)
	// =========================================================================

	/// Subscribe to market data for specific assets
	/// @param asset_ids Token IDs to subscribe to
	/// @return Registration ID; unsubscribe by asset IDs.
	[[nodiscard]] Result<SubscriptionId> subscribe_market(const std::vector<uint256_t>& asset_ids);

	/// Subscribe to market data with custom features enabled
	[[nodiscard]] Result<SubscriptionId>
	subscribe_market_with_options(const std::vector<uint256_t>& asset_ids,
								  bool custom_features = false);

	/// Unsubscribe from market data
	[[nodiscard]] VoidResult unsubscribe_market(const std::vector<uint256_t>& asset_ids);

	// =========================================================================
	// User Channel (Authenticated)
	// =========================================================================

	/// Subscribe to user events for specific markets
	/// @param markets Condition IDs to subscribe to (empty = all markets)
	[[nodiscard]] Result<SubscriptionId> subscribe_user(const std::vector<Bytes32>& markets = {});

	/// Unsubscribe from user events
	[[nodiscard]] VoidResult unsubscribe_user(const std::vector<Bytes32>& markets);

	// =========================================================================
	// Callbacks
	// =========================================================================

	/// Set callback for incoming messages
	void on_message(WsMessageCallback callback);

	/// Set callback for errors
	void on_error(WsErrorCallback callback);

	/// Set callback for connection state changes
	void on_state_change(WsStateCallback callback);

	// =========================================================================
	// Accessors
	// =========================================================================

	/// Get the configuration
	[[nodiscard]] const WsConfig& config() const noexcept;

	/// Get the number of active subscriptions
	[[nodiscard]] std::size_t subscription_count() const noexcept;

	/// Check if authenticated (can use user channel)
	[[nodiscard]] bool is_authenticated() const noexcept;

	/// Opaque pimpl handle. Forward-declared here (publicly) so the
	/// libwebsockets C-style callback in websocket.cpp can take a
	/// pointer to it; same pattern as ``polymarket::us::ws::Subscriber``.
	struct Impl;

private:
	std::shared_ptr<Impl> impl_;
};

} // namespace polymarket::clob
