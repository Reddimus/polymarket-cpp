/// @file data/client.hpp
/// @brief Polymarket Data API v2 client for positions, trades, activity, holders, OI, and
/// leaderboards

#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "polymarket/core/error.hpp"
#include "polymarket/data/types.hpp"

namespace polymarket::data {

/// Data API v2 client for on-chain portfolio and market analytics
///
/// Connects to `https://data-api.polymarket.com/v2/` by default (Data API v1
/// was retired upstream). Provides strongly typed Glaze-decoded methods as well
/// as raw JSON string compatibility methods. Externally synchronize concurrent
/// calls on a single Client instance.
class Client {
public:
	/// Create a new Data API client
	/// @param base_url Base URL (default: https://data-api.polymarket.com)
	explicit Client(std::string_view base_url = "https://data-api.polymarket.com");
	/// Destructor
	~Client();

	Client(const Client&) = delete;
	Client& operator=(const Client&) = delete;
	/// Move constructor
	Client(Client&&) noexcept;
	/// Move assignment operator
	Client& operator=(Client&&) noexcept;

	// ----- Typed API (Data API v2) -----

	/// Check Data API v2 health and ingestion lag (GET /v2/status)
	[[nodiscard]] Result<HealthStatus> health();

	/// Fetch open positions for a user (GET /v2/positions)
	[[nodiscard]] Result<std::vector<Position>> positions(const PositionsRequest& request);

	/// Fetch on-chain activity for a user (GET /v2/activity)
	[[nodiscard]] Result<std::vector<Activity>> activity(const ActivityRequest& request);

	/// Fetch public trades with optional filters (GET /v2/trades)
	[[nodiscard]] Result<std::vector<Trade>> trades(const TradesRequest& request = {});

	/// Fetch closed positions for a user (GET /v2/positions?status=closed)
	[[nodiscard]] Result<std::vector<ClosedPosition>>
	closed_positions(const ClosedPositionsRequest& request);

	/// Fetch top token holders for a condition (GET /v2/holders)
	[[nodiscard]] Result<std::vector<TokenHolders>> holders(const HoldersRequest& request);

	/// Fetch total position value for a user (GET /v2/value)
	[[nodiscard]] Result<UserValue> value(const ValueRequest& request);

	/// Fetch open interest (GET /v2/oi)
	[[nodiscard]] Result<std::vector<OpenInterest>>
	open_interest(const OpenInterestRequest& request = {});

	/// Fetch live event volume (GET /v2/live-volume)
	[[nodiscard]] Result<LiveVolume> live_volume(const LiveVolumeRequest& request);

	/// Fetch trader leaderboard rankings (GET /v2/leaderboard)
	[[nodiscard]] Result<std::vector<LeaderboardEntry>>
	leaderboard(const LeaderboardRequest& request = {});

	// ----- Raw JSON String API (Compatibility) -----

	/// Get positions for an address as raw JSON text
	[[nodiscard]] Result<std::string> get_positions(std::string_view address);

	/// Get activity for an address as raw JSON text
	[[nodiscard]] Result<std::string> get_activity(std::string_view address);

	/// Get trades with optional filters as raw JSON text
	[[nodiscard]] Result<std::string> get_trades(const TradeFilter& filter = {});

	/// Get leaderboard data as raw JSON text
	[[nodiscard]] Result<std::string> get_leaderboard();

private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
};

} // namespace polymarket::data
