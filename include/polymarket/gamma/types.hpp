#pragma once

/// @file gamma/types.hpp
/// @brief Typed models and query filters for the Polymarket Gamma API

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace polymarket::gamma {

/// Filter for listing Gamma events
struct EventFilter {
	std::optional<std::string> slug;   ///< Filter by event slug
	std::optional<bool> active;		   ///< Filter active events
	std::optional<bool> closed;		   ///< Filter closed events
	std::optional<std::string> tag;	   ///< Filter by tag slug or ID
	std::optional<int> limit;		   ///< Maximum items to return
	std::optional<std::string> cursor; ///< Pagination cursor
	std::optional<int> offset;		   ///< Pagination offset
	std::optional<std::string> order;  ///< Sort field (e.g., "volume")
	std::optional<bool> ascending;	   ///< Sort direction
};

/// Filter for listing Gamma markets
struct MarketFilter {
	std::optional<std::string> event_id;	 ///< Filter by parent event ID
	std::optional<bool> active;				 ///< Filter active markets
	std::optional<int> limit;				 ///< Maximum items to return
	std::optional<std::string> cursor;		 ///< Pagination cursor
	std::optional<bool> closed;				 ///< Filter closed markets
	std::optional<std::string> slug;		 ///< Filter by market slug
	std::optional<std::string> condition_id; ///< Filter by condition ID
	std::optional<int> offset;				 ///< Pagination offset
};

/// Filter for listing Gamma series
struct SeriesFilter {
	std::optional<std::string> ticker; ///< Filter by series ticker
	std::optional<int> limit;		   ///< Maximum items to return
	std::optional<int> offset;		   ///< Pagination offset
};

/// Filter for listing Gamma tags
struct TagFilter {
	std::optional<int> limit;  ///< Maximum items to return
	std::optional<int> offset; ///< Pagination offset
};

/// Request for Gamma public search
struct SearchRequest {
	std::string query{};					   ///< Free-text search query
	std::optional<int> limit_per_type{};	   ///< Maximum results per entity type
	std::optional<int> page{};				   ///< Page number
	std::optional<bool> keep_closed_markets{}; ///< Include closed markets when true
};

/// Gamma market metadata
struct Market {
	std::string id;							 ///< Numeric string market ID
	std::string question;					 ///< Market question text
	std::string condition_id;				 ///< CTF condition ID (0x hex)
	std::string slug;						 ///< URL-friendly slug
	std::string description;				 ///< Resolution rules and description
	std::string start_date;					 ///< ISO-8601 start timestamp
	std::string end_date;					 ///< ISO-8601 end timestamp
	std::string image;						 ///< Market image URL
	std::string icon;						 ///< Market icon URL
	bool active{false};						 ///< Whether market is active
	bool closed{false};						 ///< Whether market is closed
	bool archived{false};					 ///< Whether market is archived
	bool neg_risk{false};					 ///< Whether market is negative-risk
	bool enable_order_book{false};			 ///< Whether CLOB orderbook is enabled
	double volume{0.0};						 ///< Total volume (USDC)
	double liquidity{0.0};					 ///< Current liquidity (USDC)
	std::vector<std::string> outcomes;		 ///< Outcome labels (e.g., ["Yes", "No"])
	std::vector<std::string> outcome_prices; ///< Outcome prices as decimal strings
	std::vector<std::string> clob_token_ids; ///< Associated CLOB conditional token IDs
};

/// Gamma tag metadata
struct Tag {
	std::string id;			///< Tag identifier
	std::string label;		///< Display label
	std::string slug;		///< URL slug
	bool force_show{false}; ///< Whether tag is pinned in UI
};

/// Gamma event grouping one or more markets
struct Event {
	std::string id;				 ///< Event ID
	std::string ticker;			 ///< Event ticker
	std::string slug;			 ///< Event URL slug
	std::string title;			 ///< Display title
	std::string description;	 ///< Event description
	std::string start_date;		 ///< ISO-8601 start date
	std::string end_date;		 ///< ISO-8601 end date
	std::string image;			 ///< Event image URL
	bool active{false};			 ///< Whether event is active
	bool closed{false};			 ///< Whether event is closed
	bool archived{false};		 ///< Whether event is archived
	bool neg_risk{false};		 ///< Whether event uses NegRisk
	double volume{0.0};			 ///< Aggregate volume
	double liquidity{0.0};		 ///< Aggregate liquidity
	std::vector<Market> markets; ///< Markets belonging to this event
	std::vector<Tag> tags;		 ///< Associated tags
};

/// Gamma recurring series metadata
struct Series {
	std::string id;			 ///< Series ID
	std::string ticker;		 ///< Series ticker (e.g., "nfl")
	std::string slug;		 ///< URL slug
	std::string title;		 ///< Display title
	std::string series_type; ///< Series type (e.g., "single")
	std::string recurrence;	 ///< Recurrence cadence (e.g., "daily")
	bool active{false};		 ///< Active flag
	bool closed{false};		 ///< Closed flag
	double volume{0.0};		 ///< Aggregate volume
	double liquidity{0.0};	 ///< Aggregate liquidity
};

/// Gamma sports league metadata
struct Sport {
	std::int64_t id{0};				///< Sport ID
	std::string sport;				///< Sport code (e.g., "nfl", "nba")
	std::string name;				///< Display name
	std::string image;				///< League icon URL
	std::string resolution;			///< Resolution source URL
	std::string ordering;			///< Display ordering hint
	std::string tags;				///< Comma-separated tag IDs
	std::int64_t primary_tag_id{0}; ///< Primary tag ID
	std::string series;				///< Associated series ID
};

/// Search pagination metadata
struct SearchPagination {
	bool has_more{false};		   ///< Whether additional pages exist
	std::int64_t total_results{0}; ///< Total matching results
};

/// Response from Gamma public search
struct SearchResults {
	std::vector<Event> events;	 ///< Matching events
	std::vector<Tag> tags;		 ///< Matching tags
	SearchPagination pagination; ///< Pagination state
};

} // namespace polymarket::gamma
