/// @file us/client.hpp
/// @brief Polymarket US API client for USA event trading

#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "polymarket/core/error.hpp"
#include "polymarket/core/types.hpp"
#include "polymarket/us/types.hpp"

namespace polymarket::us {

/// Credentials for Polymarket US API (Ed25519)
struct Credentials {
	std::string key_id;		///< API key ID
	std::string secret_key; ///< Base64-encoded secret key
};

/// Filter for events
struct EventFilter {
	std::optional<bool> active;		   ///< Filter active events
	std::optional<int> limit;		   ///< Maximum events to return
	std::optional<std::string> cursor; ///< Pagination cursor
};

/// Filter for markets
struct MarketFilter {
	std::optional<std::string> event_id;	 ///< Parent event ID filter
	std::optional<bool> active;				 ///< Filter active markets
	std::optional<bool> closed;				 ///< Filter closed markets
	std::optional<int> tag_id;				 ///< Numeric tag id from /v2/tags
	std::optional<std::string> end_date_min; ///< Minimum end date (ISO-8601)
	std::optional<std::string> end_date_max; ///< Maximum end date (ISO-8601)
	std::optional<int> limit;				 ///< Maximum markets to return
	std::optional<int> offset;				 ///< Pagination offset
	std::optional<std::string> cursor;		 ///< Pagination cursor
};

/// Candlestick request — POST /v1beta1/report/trades/stats
struct CandleRequest {
	std::string symbol;				///< Instrument symbol (not slug)
	std::int64_t start_time_ms = 0; ///< Window start in Unix milliseconds
	std::int64_t end_time_ms = 0;	///< Window end in Unix milliseconds
	std::string interval = "5m";	///< Bar interval: 1m | 5m | 15m | 1h | 4h | 1d
};

/// Filter for orders
struct OrderFilter {
	std::optional<std::string> market_id; ///< Filter by market slug
	std::optional<std::string> status;	  ///< Filter by order status
	std::optional<int> limit;			  ///< Maximum orders to return
	std::optional<std::string> cursor;	  ///< Pagination cursor
};

/// Order request for Polymarket US
struct OrderRequest {
	std::string market_id; ///< Market slug
	/// "buy"/"buy_long", "sell"/"sell_long", "buy_short", or "sell_short"
	std::string side;
	std::string type;			   ///< "limit" or "market"
	Decimal price;				   ///< Price (for limit orders)
	Decimal size;				   ///< Size in shares
	std::optional<bool> post_only; ///< Participate-dont-initiate flag
	std::optional<int64_t>
		expiration; ///< Unix seconds; selects GTD unless time_in_force is explicit.
	/// day/gtc/gtd/ioc/fok or corresponding TIME_IN_FORCE_* enum; GTC defaults.
	std::optional<std::string> time_in_force;
	std::optional<std::string> client_order_id; ///< Reserved; nonempty values fail explicitly.
	std::optional<bool> manual_order_indicator; ///< True for manual, false for automatic
};

/// Selected Polymarket US REST methods; see README for coverage.
/// Public reads use gateway.polymarket.us; account methods and candles use
/// api.polymarket.us. Authentication signs timestamp + method + path (no query
/// or body) using the first 32 bytes of the base64-decoded 64-byte secret.
/// Responses are returned as JSON text. Externally serialize client operations.
class Client {
public:
	/// Default authed host
	static constexpr std::string_view kAuthedHost = "https://api.polymarket.us";
	/// Default public host
	static constexpr std::string_view kPublicHost = "https://gateway.polymarket.us";

	/// Create a new Polymarket US client
	/// @param authed_host Authed REST host (default: api.polymarket.us)
	/// @param public_host Public REST host (default: gateway.polymarket.us)
	explicit Client(std::string_view authed_host = kAuthedHost,
					std::string_view public_host = kPublicHost);
	/// Destructor
	~Client();

	Client(const Client&) = delete;
	Client& operator=(const Client&) = delete;
	/// Move constructor
	Client(Client&&) noexcept;
	/// Move assignment operator
	Client& operator=(Client&&) noexcept;

	/// Set API credentials for authenticated endpoints
	Result<void> set_credentials(Credentials creds);

	// ----- Public Endpoints -----

	/// List events
	[[nodiscard]] Result<std::string> get_events(const EventFilter& filter = {});

	/// Get event by ID
	[[nodiscard]] Result<std::string> get_event(std::string_view event_id);

	/// List markets
	[[nodiscard]] Result<std::string> get_markets(const MarketFilter& filter = {});

	/// Get market by ID
	[[nodiscard]] Result<std::string> get_market(std::string_view market_id);

	/// Get orderbook for a market
	[[nodiscard]] Result<std::string> get_orderbook(std::string_view market_id);

	// ----- Series -----

	/// List all series
	[[nodiscard]] Result<std::string> get_series();

	/// Get series by ticker
	[[nodiscard]] Result<std::string> get_series_by_ticker(std::string_view ticker);

	// ----- Sports -----

	/// List all sports
	[[nodiscard]] Result<std::string> get_sports();

	/// Get sport by ID
	[[nodiscard]] Result<std::string> get_sport(std::string_view sport_id);

	// ----- Search -----

	/// Search events/markets
	[[nodiscard]] Result<std::string> search(std::string_view query);

	// ----- Tags (gateway.polymarket.us /v2/tags) -----

	/// Resolve a tag's numeric id from its slug. The id is what
	/// /v1/markets's tagIds[] filter expects.
	[[nodiscard]] Result<std::string> get_tag_by_slug(std::string_view slug);

	/// List all tags.
	[[nodiscard]] Result<std::string> get_tags();

	// ----- Settlement and Candles -----

	/// Settlement lookup for a market that has resolved.
	[[nodiscard]] Result<std::string> get_settlement(std::string_view market_slug);

	/// Historical OHLCV via POST /v1beta1/report/trades/stats.
	/// Uses the authenticated host with startTimeMs/endTimeMs.
	[[nodiscard]] Result<std::string> get_candles(const CandleRequest& req);

	/// Health probe — GET /v1/health on the public host.
	[[nodiscard]] Result<std::string> get_health();

	// ----- Authenticated Endpoints -----

	/// Place an order
	[[nodiscard]] Result<std::string> place_order(const OrderRequest& request);

	/// Cancel an order
	[[nodiscard]] Result<void> cancel_order(std::string_view order_id);

	/// List orders
	[[nodiscard]] Result<std::string> get_orders(const OrderFilter& filter = {});

	/// Get one order as JSON: GET /v1/order/{order_id}.
	[[nodiscard]] Result<std::string> get_order_by_id(std::string_view order_id);

	/// Get positions
	[[nodiscard]] Result<std::string> get_positions();

	/// Get balance
	[[nodiscard]] Result<std::string> get_balance();

	/// Compatibility alias for get_balance(). Returns the raw account balances JSON.
	[[nodiscard]] Result<std::string> get_account();

	// ----- Typed Endpoints (Glaze-decoded) -----

	/// Health probe returning a typed status struct (GET /v1/health)
	[[nodiscard]] Result<HealthStatus> get_health_typed();

	/// List markets as typed models (GET /v1/markets)
	[[nodiscard]] Result<std::vector<Market>> get_markets_typed(const MarketFilter& filter = {});

	/// Fetch a single market as a typed model (GET /v1/markets/{id})
	[[nodiscard]] Result<Market> get_market_typed(std::string_view market_id);

	/// List events as typed models (GET /v1/events)
	[[nodiscard]] Result<std::vector<Event>> get_events_typed(const EventFilter& filter = {});

	/// Fetch a single event as a typed model (GET /v1/events/{id})
	[[nodiscard]] Result<Event> get_event_typed(std::string_view event_id);

	/// Fetch a market orderbook as a typed snapshot (GET /v1/markets/{id}/book)
	[[nodiscard]] Result<OrderBook> get_orderbook_typed(std::string_view market_id);

	/// Fetch account balances as typed models (GET /v1/account/balances)
	[[nodiscard]] Result<std::vector<Balance>> get_balance_typed();

	/// Fetch portfolio positions as typed models (GET /v1/portfolio/positions)
	[[nodiscard]] Result<std::vector<Position>> get_positions_typed();

	/// List open orders as typed models (GET /v1/orders/open)
	[[nodiscard]] Result<std::vector<Order>> get_orders_typed(const OrderFilter& filter = {});

	/// Fetch a single order as a typed model (GET /v1/order/{id})
	[[nodiscard]] Result<Order> get_order_by_id_typed(std::string_view order_id);

	/// Place an order and decode a typed response (POST /v1/orders)
	[[nodiscard]] Result<PlaceOrderResponse> place_order_typed(const OrderRequest& request);

private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
};

} // namespace polymarket::us
