#pragma once

/// @file data/types.hpp
/// @brief Typed models and request filters for the Polymarket Data API v2

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace polymarket::data {

/// Filter for listing trades (compatibility struct)
struct TradeFilter {
	std::optional<std::string> market;	///< Condition ID filter
	std::optional<std::string> maker;	///< Maker/user wallet address
	std::optional<std::string> taker;	///< Taker wallet address
	std::optional<std::int64_t> before; ///< Upper timestamp bound
	std::optional<std::int64_t> after;	///< Lower timestamp bound
	std::optional<int> limit;			///< Page size
	std::optional<std::string> cursor;	///< Pagination cursor
};

/// Request for open user positions (GET /v2/positions)
struct PositionsRequest {
	std::string user;					  ///< Wallet address (0x hex)
	std::optional<std::string> condition; ///< Optional condition ID filter
	std::optional<int> limit;			  ///< Maximum items per page
	std::optional<int> offset;			  ///< Offset pagination
	std::optional<std::string> cursor;	  ///< Cursor pagination
};

/// Request for closed user positions (GET /v2/positions?status=closed)
struct ClosedPositionsRequest {
	std::string user;					  ///< Wallet address (0x hex)
	std::optional<std::string> condition; ///< Optional condition ID filter
	std::optional<int> limit;			  ///< Maximum items per page
	std::optional<int> offset;			  ///< Offset pagination
	std::optional<std::string> cursor;	  ///< Cursor pagination
};

/// Request for on-chain user activity (GET /v2/activity)
struct ActivityRequest {
	std::string user;					  ///< Wallet address (0x hex)
	std::optional<std::string> condition; ///< Optional condition ID filter
	std::optional<std::string> type;	  ///< Optional activity type (TRADE, REDEEM, SPLIT, MERGE)
	std::optional<int> limit;			  ///< Maximum items per page
	std::optional<std::string> cursor;	  ///< Cursor pagination
};

/// Request for public trade history (GET /v2/trades)
struct TradesRequest {
	std::optional<std::string> user;	  ///< Filter by wallet address
	std::optional<std::string> condition; ///< Filter by condition ID
	std::optional<std::string> side;	  ///< BUY or SELL
	std::optional<int> limit;			  ///< Maximum items per page
	std::optional<std::string> cursor;	  ///< Cursor pagination
};

/// Request for top token holders (GET /v2/holders)
struct HoldersRequest {
	std::string condition;	  ///< Condition ID (0x hex)
	std::optional<int> limit; ///< Maximum holders per token
};

/// Request for total portfolio value (GET /v2/value)
struct ValueRequest {
	std::string user;					  ///< Wallet address (0x hex)
	std::optional<std::string> condition; ///< Optional condition ID filter
};

/// Request for open interest (GET /v2/oi)
struct OpenInterestRequest {
	std::optional<std::string> condition; ///< Optional condition ID filter
};

/// Request for live event volume (GET /v2/live-volume)
struct LiveVolumeRequest {
	std::int64_t event_id{0}; ///< Gamma event numeric ID
};

/// Request for trader leaderboard (GET /v2/leaderboard)
struct LeaderboardRequest {
	std::optional<std::string> category;	///< Leaderboard category (e.g., "overall", "politics")
	std::optional<std::string> time_period; ///< Time window (e.g., "day", "week", "month", "all")
	std::optional<std::string> order_by;	///< Sort metric (e.g., "PNL", "VOL")
	std::optional<int> limit;				///< Maximum entries to return
	std::optional<int> offset;				///< Pagination offset
};

/// Data API v2 service health and freshness status (GET /v2/status)
struct HealthStatus {
	std::string computed_at;	 ///< ISO-8601 status calculation time
	std::int64_t age_seconds{0}; ///< Status snapshot age in seconds
	std::int64_t lag_seconds{0}; ///< Worst serving lag in seconds
	std::string worst_mechanism; ///< Subsystem with highest lag
};

/// Open or closed user position
struct Position {
	std::string proxy_wallet;	 ///< User proxy wallet address
	std::string token_id;		 ///< Outcome token ID
	std::string condition_id;	 ///< Market condition ID
	double current_size{0.0};	 ///< Current open share size
	double total_size{0.0};		 ///< Total historical size
	double avg_price{0.0};		 ///< Average entry price
	double current_price{0.0};	 ///< Latest mark price
	double current_value{0.0};	 ///< Current USD value
	double entry_cost_usdc{0.0}; ///< Entry cost in USDC
	double realized_pnl{0.0};	 ///< Realized profit/loss (USDC)
	double unrealized_pnl{0.0};	 ///< Unrealized profit/loss (USDC)
	double total_pnl{0.0};		 ///< Combined PnL (USDC)
	double percent_pnl{0.0};	 ///< Return percentage
	std::string title;			 ///< Market title if included
	std::string slug;			 ///< Market slug if included
	std::string outcome;		 ///< Outcome label if included
};

/// Closed position alias (Data API v2 serves closed positions via /v2/positions?status=closed)
using ClosedPosition = Position;

/// On-chain account activity record
struct Activity {
	std::string proxy_wallet;	  ///< User wallet address
	std::int64_t timestamp{0};	  ///< Unix timestamp (seconds)
	std::string condition_id;	  ///< Market condition ID
	std::string type;			  ///< Activity kind (TRADE, REDEEM, SPLIT, MERGE, etc.)
	double size{0.0};			  ///< Share size
	double usdc_size{0.0};		  ///< USDC notional value
	double price{0.0};			  ///< Execution price
	std::string token_id;		  ///< Outcome token ID
	std::string transaction_hash; ///< On-chain transaction hash
	std::string side;			  ///< BUY or SELL when applicable
	std::string title;			  ///< Market title
	std::string slug;			  ///< Market slug
};

/// Executed trade record
struct Trade {
	std::string proxy_wallet;	  ///< Trader proxy wallet
	std::string side;			  ///< BUY or SELL
	std::string token_id;		  ///< Outcome token ID
	std::string condition_id;	  ///< Market condition ID
	double size{0.0};			  ///< Executed shares
	double price{0.0};			  ///< Execution price
	std::int64_t timestamp{0};	  ///< Unix timestamp (seconds)
	std::string title;			  ///< Market title
	std::string slug;			  ///< Market slug
	std::string outcome;		  ///< Outcome label
	std::string transaction_hash; ///< Settlement tx hash
};

/// Single holder balance entry
struct Holder {
	std::string proxy_wallet;	   ///< Holder wallet address
	std::string token_id;		   ///< Token ID
	std::string name;			   ///< Display name
	std::string pseudonym;		   ///< Pseudonym
	double amount{0.0};			   ///< Held token quantity
	std::int64_t outcome_index{0}; ///< Outcome index
	bool verified{false};		   ///< Verified profile flag
};

/// Holders grouped by outcome token
struct TokenHolders {
	std::string token_id;		 ///< Outcome token ID
	std::vector<Holder> holders; ///< Top holders for this token
};

/// Total portfolio value for a user
struct UserValue {
	std::string proxy_wallet; ///< Wallet address
	double value{0.0};		  ///< Aggregate position value in USDC
};

/// Open interest for a market condition
struct OpenInterest {
	std::string condition_id; ///< Market condition ID
	double value{0.0};		  ///< Open interest in USDC
};

/// Per-condition volume breakdown inside a LiveVolume response
struct LiveVolumeCondition {
	std::string condition_id; ///< Market condition ID
	double volume{0.0};		  ///< Taker volume in USDC
};

/// Live volume for a Gamma event
struct LiveVolume {
	double total{0.0};							 ///< Aggregate taker volume in USDC
	std::vector<LiveVolumeCondition> conditions; ///< Per-condition volume breakdown
};

/// Trader leaderboard ranking row
struct LeaderboardEntry {
	std::int64_t rank{0};	   ///< Rank position (1-indexed)
	std::string user_id;	   ///< Wallet address
	std::string user_name;	   ///< Display username
	std::string x_username;	   ///< X/Twitter handle if linked
	std::string profile_image; ///< Profile image URL
	double pnl{0.0};		   ///< Profit/loss in USDC
	double volume{0.0};		   ///< Traded volume in USDC
	bool verified{false};	   ///< Verified badge flag
};

} // namespace polymarket::data
