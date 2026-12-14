#pragma once

/// @file us/types.hpp
/// @brief Typed models for the Polymarket US REST API

#include <cstdint>
#include <string>
#include <vector>

namespace polymarket::us {

/// Monetary amount returned by Polymarket US endpoints
struct MoneyAmount {
	std::string value;	  ///< Decimal amount string (e.g., "0.55")
	std::string currency; ///< ISO currency code (e.g., "USD")
};

/// Individual outcome/instrument side of a Polymarket US market
struct MarketSide {
	std::string id;			 ///< Side ID
	std::string identifier;	 ///< Instrument identifier
	std::string description; ///< Human-readable side label
	std::string price;		 ///< Latest side price string
	bool is_long{false};	 ///< True for long side
};

/// Polymarket US market metadata
struct Market {
	std::string id;						  ///< Numeric string market ID
	std::string question;				  ///< Market question
	std::string slug;					  ///< Market URL/instrument slug
	std::string category;				  ///< Category (e.g., "sports")
	std::string market_type;			  ///< Market type (e.g., "moneyline")
	std::string description;			  ///< Resolution description
	std::string start_date;				  ///< ISO-8601 start date
	std::string end_date;				  ///< ISO-8601 end date
	bool active{false};					  ///< Active flag
	bool closed{false};					  ///< Closed flag
	bool archived{false};				  ///< Archived flag
	double min_tick_size{0.0};			  ///< Minimum price tick size
	std::vector<MarketSide> market_sides; ///< Market sides/instruments
};

/// Polymarket US event metadata
struct Event {
	std::string id;				 ///< Event ID
	std::string slug;			 ///< Event slug
	std::string title;			 ///< Event title
	std::string description;	 ///< Event description
	std::string category;		 ///< Category
	std::string start_date;		 ///< ISO-8601 start date
	std::string end_date;		 ///< ISO-8601 end date
	bool active{false};			 ///< Active flag
	bool closed{false};			 ///< Closed flag
	std::vector<Market> markets; ///< Child markets
};

/// Orderbook price level on Polymarket US
struct OrderBookLevel {
	MoneyAmount price;	  ///< Level price (USD)
	std::string quantity; ///< Level quantity string
};

/// Orderbook snapshot on Polymarket US
struct OrderBook {
	std::string market_slug;		  ///< Market slug
	std::vector<OrderBookLevel> bids; ///< Bid levels
	std::vector<OrderBookLevel> asks; ///< Ask levels
};

/// Account balance entry on Polymarket US
struct Balance {
	std::string currency;  ///< Currency code (e.g., "USD")
	std::string available; ///< Available cash balance
	std::string locked;	   ///< Balance locked in open orders
	std::string total;	   ///< Total balance
};

/// Open portfolio position on Polymarket US
struct Position {
	std::string market_slug;	///< Market slug
	std::string side;			///< Position side/intent
	std::string quantity;		///< Open contract quantity
	std::string avg_price;		///< Average entry price
	std::string current_price;	///< Per-contract mark price
	std::string cash_value;		///< Total position cash value
	std::string unrealized_pnl; ///< Unrealized PnL
};

/// Order summary returned by Polymarket US account order endpoints
struct Order {
	std::string id;				 ///< Order ID
	std::string market_slug;	 ///< Market slug
	std::string intent;			 ///< Order intent enum text
	std::string type;			 ///< Order type enum text
	std::string status;			 ///< Order status
	std::string tif;			 ///< Time-in-force enum text
	std::string quantity;		 ///< Requested quantity
	std::string filled_quantity; ///< Filled quantity
	MoneyAmount price;			 ///< Limit price
	std::string created_at;		 ///< ISO-8601 creation timestamp
};

/// Typed response from placing a Polymarket US order
struct PlaceOrderResponse {
	std::string order_id;	 ///< Assigned order ID
	std::string status;		 ///< Reported order status
	std::string market_slug; ///< Echoed market slug if present
	std::string raw_json;	 ///< Complete raw response JSON
};

/// Health check response from GET /v1/health
struct HealthStatus {
	std::string status; ///< Health status string (e.g., "ok")
};

} // namespace polymarket::us
