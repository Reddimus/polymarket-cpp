/// @file gamma/client.hpp
/// @brief Gamma API client for Polymarket event, market, series, tag, and sport metadata

#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "polymarket/core/error.hpp"
#include "polymarket/gamma/types.hpp"

namespace polymarket::gamma {

/// Gamma API client for market discovery and metadata
///
/// Connects to `https://gamma-api.polymarket.com` by default and provides both
/// strongly typed Glaze-decoded methods and raw JSON string overloads.
/// Externally synchronize concurrent calls on a single Client instance.
class Client {
public:
	/// Create a new Gamma API client
	/// @param base_url Base URL (default: https://gamma-api.polymarket.com)
	explicit Client(std::string_view base_url = "https://gamma-api.polymarket.com");
	/// Destructor
	~Client();

	Client(const Client&) = delete;
	Client& operator=(const Client&) = delete;
	/// Move constructor
	Client(Client&&) noexcept;
	/// Move assignment operator
	Client& operator=(Client&&) noexcept;

	// ----- Typed API -----

	/// List events with optional filters (GET /events)
	[[nodiscard]] Result<std::vector<Event>> events(const EventFilter& filter = {});

	/// Fetch a single event by numeric ID (GET /events/{id})
	[[nodiscard]] Result<Event> event_by_id(std::string_view event_id);

	/// Fetch a single event by URL slug (GET /events/slug/{slug})
	[[nodiscard]] Result<Event> event_by_slug(std::string_view slug);

	/// List markets with optional filters (GET /markets)
	[[nodiscard]] Result<std::vector<Market>> markets(const MarketFilter& filter = {});

	/// Fetch a single market by ID (GET /markets/{id})
	[[nodiscard]] Result<Market> market_by_id(std::string_view market_id);

	/// Fetch a single market by URL slug (GET /markets/slug/{slug})
	[[nodiscard]] Result<Market> market_by_slug(std::string_view slug);

	/// List series with optional filters (GET /series)
	[[nodiscard]] Result<std::vector<Series>> series(const SeriesFilter& filter = {});

	/// Fetch a series matching a ticker (GET /series?ticker={ticker})
	[[nodiscard]] Result<Series> series_by_ticker(std::string_view ticker);

	/// List tags with optional pagination (GET /tags)
	[[nodiscard]] Result<std::vector<Tag>> tags(const TagFilter& filter = {});

	/// List supported sports leagues (GET /sports)
	[[nodiscard]] Result<std::vector<Sport>> sports();

	/// Search events and tags (GET /public-search)
	[[nodiscard]] Result<SearchResults> search_typed(const SearchRequest& request);

	/// Convenience search overload taking a query string
	[[nodiscard]] Result<SearchResults> search_typed(std::string_view query) {
		return search_typed(SearchRequest{.query = std::string(query)});
	}

	// ----- Raw JSON String API (Compatibility) -----

	/// List events as raw JSON text
	[[nodiscard]] Result<std::string> get_events(const EventFilter& filter = {});

	/// Get event by ID as raw JSON text
	[[nodiscard]] Result<std::string> get_event(std::string_view event_id);

	/// Get event by slug as raw JSON text
	[[nodiscard]] Result<std::string> get_event_by_slug(std::string_view slug);

	/// List markets as raw JSON text
	[[nodiscard]] Result<std::string> get_markets(const MarketFilter& filter = {});

	/// Get market by ID as raw JSON text
	[[nodiscard]] Result<std::string> get_market(std::string_view market_id);

	/// Get market by slug as raw JSON text
	[[nodiscard]] Result<std::string> get_market_by_slug(std::string_view slug);

	/// List all series as raw JSON text
	[[nodiscard]] Result<std::string> get_series(const SeriesFilter& filter = {});

	/// Get series by ticker as raw JSON text
	[[nodiscard]] Result<std::string> get_series_by_ticker(std::string_view ticker);

	/// List tags as raw JSON text
	[[nodiscard]] Result<std::string> get_tags(const TagFilter& filter = {});

	/// List sports as raw JSON text
	[[nodiscard]] Result<std::string> get_sports();

	/// Search events and markets as raw JSON text
	[[nodiscard]] Result<std::string> search(std::string_view query);

private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
};

} // namespace polymarket::gamma
