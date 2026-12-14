#pragma once

/// @file client.hpp
/// @brief Polymarket CLOB REST API client (V1, V2, and Exchange V3)
///
/// Provides public market data reads, authenticated account/order management,
/// builder attribution endpoints, and EIP-712 signing for Exchange V1, V2, and V3.

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>

#include "polymarket/clob/order_builder.hpp"
#include "polymarket/clob/types.hpp"
#include "polymarket/core/error.hpp"
#include "polymarket/core/pagination.hpp"
#include "polymarket/core/rate_limit.hpp"
#include "polymarket/core/retry.hpp"
#include "polymarket/crypto/eip712.hpp"
#include "polymarket/crypto/hmac.hpp"
#include "polymarket/crypto/secp256k1.hpp"

namespace polymarket::clob {

// Forward declarations
class Client;

/// CLOB REST client configuration
struct ClientConfig {
	std::string base_url{"https://clob.polymarket.com"}; ///< CLOB REST API origin
	std::string geoblock_url{"https://polymarket.com"};	 ///< Geoblock endpoint origin
	std::string data_url{}; ///< Optional Data API override for price history
	std::uint64_t chain_id{crypto::chains::POLYGON}; ///< EVM chain ID (137 Polygon, 80002 Amoy)
	std::chrono::seconds timeout{30};				 ///< Request timeout (capped at 1 day)
	bool use_server_time{false};	  ///< Query /time instead of local clock for auth
	RetryPolicy retry_policy{};		  ///< Retry policy for idempotent GET requests
	RateLimiter::Config rate_limit{}; ///< Token-bucket request pacing configuration
};

/// L2 API key credentials
struct ApiKeyCredentials {
	std::string api_key{};		  ///< API key UUID
	std::string api_secret{};	  ///< Base64-encoded HMAC secret
	std::string api_passphrase{}; ///< API passphrase
};

/// Builder credentials for order attribution and builder key endpoints
struct BuilderKeyCredentials {
	std::string api_key;	///< Builder API key
	std::string api_secret; ///< Base64-encoded HMAC secret
	std::string passphrase; ///< Builder passphrase
};

/// CLOB REST client supporting V1 compatibility and CLOB V2 / Exchange V3 trading
///
/// Construct via Client::create() and check the returned Result before use.
/// Externally synchronize concurrent operations on a single Client instance.
class Client {
public:
	/// Create a client with the specified configuration
	static Result<Client> create(ClientConfig config = ClientConfig{});

	// =========================================================================
	// Authentication
	// =========================================================================

	/// Whether L2 API credentials are configured locally
	[[nodiscard]] bool is_authenticated() const noexcept;

	/// Whether builder attribution credentials are configured
	[[nodiscard]] bool is_builder() const noexcept;

	/// Authenticate using a private key (derives L2 API key via L1 EIP-712 auth)
	/// @param signer Private key for L1 signing
	/// @param funder Optional funder / deposit-wallet address
	/// @param sig_type Signature type (EOA, Proxy, GnosisSafe, or Poly1271)
	Result<void> authenticate(const crypto::PrivateKey& signer,
							  std::optional<Address> funder = std::nullopt,
							  SignatureType sig_type = SignatureType::EOA);

	/// Authenticate using existing L2 API credentials
	Result<void> authenticate(const ApiKeyCredentials& credentials, const Address& signer_address,
							  std::optional<Address> funder = std::nullopt,
							  SignatureType sig_type = SignatureType::EOA);

	/// Configure builder credentials for order attribution headers
	Result<void> set_builder_credentials(const BuilderKeyCredentials& credentials);

	/// Clear stored authentication and builder credentials
	void deauthenticate();

	// =========================================================================
	// Public Endpoints (no auth required)
	// =========================================================================

	/// Health check (GET /)
	[[nodiscard]] Result<HealthResponse> ok();

	/// Get server Unix timestamp (GET /time)
	[[nodiscard]] Result<ServerTimeResponse> server_time();

	/// Query the CLOB server protocol version (GET /version)
	[[nodiscard]] Result<std::uint32_t> server_version();

	/// Get quoted price for a single token and side (GET /price)
	[[nodiscard]] Result<PriceResponse> price(const PriceRequest& request);

	/// Batch fetch prices for multiple tokens (POST /prices)
	[[nodiscard]] Result<std::vector<PriceResponse>>
	prices(const std::vector<PriceRequest>& requests);

	/// Get midpoint price for a token (GET /midpoint)
	[[nodiscard]] Result<MidpointResponse> midpoint(const MidpointRequest& request);

	/// Batch fetch midpoints for multiple tokens (POST /midpoints)
	[[nodiscard]] Result<std::vector<MidpointResponse>>
	midpoints(const std::vector<MidpointRequest>& requests);

	/// Get bid-ask spread for a token (GET /spread)
	[[nodiscard]] Result<SpreadResponse> spread(const SpreadRequest& request);

	/// Batch fetch spreads for multiple tokens (POST /spreads)
	[[nodiscard]] Result<std::vector<SpreadResponse>>
	spreads(const std::vector<SpreadRequest>& requests);

	/// Get last trade price for a token (GET /last-trade-price)
	[[nodiscard]] Result<LastTradePriceResponse> last_trade_price(uint256_t token_id);

	/// Get orderbook snapshot for a token (GET /book)
	[[nodiscard]] Result<OrderBookResponse> book(const OrderBookRequest& request);

	/// Alias for book() (GET /book)
	[[nodiscard]] Result<OrderBookResponse> order_book(const OrderBookRequest& request) {
		return book(request);
	}

	/// Batch fetch orderbook snapshots for multiple tokens (POST /books)
	[[nodiscard]] Result<std::vector<OrderBookResponse>>
	books(const std::vector<OrderBookRequest>& requests);

	/// Get minimum tick size for a token (GET /tick-size, cached)
	[[nodiscard]] Result<TickSizeResponse> tick_size(uint256_t token_id);

	/// Get neg-risk flag for a token (GET /neg-risk, cached)
	[[nodiscard]] Result<NegRiskResponse> neg_risk(uint256_t token_id);

	/// Get fee rate in basis points for a token (GET /fee-rate, cached)
	[[nodiscard]] Result<FeeRateResponse> fee_rate_bps(uint256_t token_id);

	/// Get historical prices (routes to Data API v2 /v2/prices-history on default host)
	[[nodiscard]] Result<PriceHistoryResponse> price_history(const PriceHistoryRequest& request);

	/// List CLOB markets with cursor pagination (GET /markets)
	[[nodiscard]] Result<PaginatedResponse<MarketResponse>>
	markets(std::optional<Cursor> cursor = std::nullopt);

	/// Check IP geoblock eligibility (GET /api/geoblock)
	[[nodiscard]] Result<GeoblockResponse> check_geoblock();

	// =========================================================================
	// Cache Management
	// =========================================================================

	/// Pre-populate tick size cache for a token
	void set_tick_size(uint256_t token_id, TickSize tick_size);

	/// Pre-populate neg-risk cache for a token
	void set_neg_risk(uint256_t token_id, bool neg_risk);

	/// Pre-populate fee rate cache for a token
	void set_fee_rate_bps(uint256_t token_id, std::uint32_t fee_rate);

	/// Clear tick size, neg-risk, and fee rate caches
	void invalidate_caches();

	// =========================================================================
	// Authenticated Endpoints (require L2 auth)
	// =========================================================================

	/// List active API keys for the authenticated account (GET /auth/api-keys)
	[[nodiscard]] Result<std::vector<ApiKeyCredentials>> api_keys();

	/// Delete the active API key (DELETE /auth/api-key)
	[[nodiscard]] VoidResult delete_api_key();

	/// Create a limit order builder (fetches market metadata as needed)
	[[nodiscard]] Result<LimitOrderBuilder> limit_order(uint256_t token_id);

	/// Create a market order builder (fetches market metadata as needed)
	[[nodiscard]] Result<MarketOrderBuilder> market_order(uint256_t token_id);

	/// Create a CLOB V2 or Exchange V3 limit order builder without legacy fee-rate lookup
	/// @param asset_id Token ID (V2) or position ID (V3)
	/// @param is_position When true, pre-populates position_id() for Exchange V3
	[[nodiscard]] Result<LimitOrderBuilder> limit_order_v2(uint256_t asset_id,
														   bool is_position = false);

	/// Create a CLOB V2 or Exchange V3 market order builder without legacy fee-rate lookup
	/// @param asset_id Token ID (V2) or position ID (V3)
	/// @param is_position When true, pre-populates position_id() for Exchange V3
	[[nodiscard]] Result<MarketOrderBuilder> market_order_v2(uint256_t asset_id,
															 bool is_position = false);

	/// Sign a legacy V1 order with EIP-712
	[[nodiscard]] Result<SignedOrder> sign_order(const crypto::PrivateKey& key,
												 const SignableOrder& order);

	/// Sign a CLOB V2 or Exchange V3 order (handles ECDSA and Solady Poly1271)
	/// @param key Signer private key
	/// @param order Signable V2/V3 order
	/// @param neg_risk_override Optional neg-risk override (defaults to cached value)
	[[nodiscard]] Result<SignedOrderV2>
	sign_order_v2(const crypto::PrivateKey& key, const SignableOrderV2& order,
				  std::optional<bool> neg_risk_override = std::nullopt);

	/// Post a signed legacy V1 order (POST /order)
	[[nodiscard]] Result<PostOrderResponse> post_order(const SignedOrder& order);

	/// Post a signed CLOB V2 or Exchange V3 order (POST /order)
	[[nodiscard]] Result<PostOrderResponse> post_order(const SignedOrderV2& order);

	/// Batch post legacy V1 signed orders (POST /orders)
	[[nodiscard]] Result<std::vector<PostOrderResponse>>
	post_orders(const std::vector<SignedOrder>& orders);

	/// Batch post CLOB V2 / Exchange V3 signed orders (POST /orders)
	[[nodiscard]] Result<std::vector<PostOrderResponse>>
	post_orders(const std::vector<SignedOrderV2>& orders);

	/// Fetch a single open order by ID (GET /data/order/{id})
	[[nodiscard]] Result<OpenOrderResponse> order(std::string_view order_id);

	/// List open orders with optional filters and cursor (GET /data/orders)
	[[nodiscard]] Result<PaginatedResponse<OpenOrderResponse>>
	orders(const OrdersRequest& request = {}, std::optional<Cursor> cursor = std::nullopt);

	/// Cancel a single open order (DELETE /order)
	[[nodiscard]] Result<CancelOrdersResponse> cancel_order(std::string_view order_id);

	/// Cancel multiple open orders by ID (DELETE /orders)
	[[nodiscard]] Result<CancelOrdersResponse>
	cancel_orders(const std::vector<std::string>& order_ids);

	/// Cancel all open orders for the account (DELETE /cancel-all)
	[[nodiscard]] Result<CancelOrdersResponse> cancel_all_orders();

	/// Alias for cancel_all_orders() (DELETE /cancel-all)
	[[nodiscard]] Result<CancelOrdersResponse> cancel_all() { return cancel_all_orders(); }

	/// Cancel open orders filtered by market and/or asset ID (DELETE /cancel-market-orders)
	[[nodiscard]] Result<CancelOrdersResponse>
	cancel_market_orders(std::optional<Bytes32> market = std::nullopt,
						 std::optional<uint256_t> asset_id = std::nullopt);

	/// List authenticated trades with filters and pagination (GET /data/trades)
	[[nodiscard]] Result<PaginatedResponse<TradeResponse>>
	trades(const TradesRequest& request = {}, std::optional<Cursor> cursor = std::nullopt);

	/// Get collateral or conditional balance and exchange allowances (GET /balance-allowance)
	[[nodiscard]] Result<BalanceAllowanceResponse>
	balance_allowance(const BalanceAllowanceRequest& request = {});

	/// Trigger backend refresh of cached on-chain balance and allowance
	[[nodiscard]] VoidResult update_balance_allowance(const BalanceAllowanceRequest& request);

	/// Fetch user notifications (GET /notifications)
	[[nodiscard]] Result<std::vector<NotificationResponse>> notifications();

	/// Delete notifications by ID (DELETE /notifications)
	[[nodiscard]] VoidResult delete_notifications(const std::vector<std::string>& notification_ids);

	/// Check whether a single order is scoring for liquidity rewards (GET /order-scoring)
	[[nodiscard]] Result<OrderScoringResponse> is_order_scoring(std::string_view order_id);

	/// Check reward scoring status for multiple orders (POST /orders-scoring)
	[[nodiscard]] Result<std::vector<OrderScoringResponse>>
	are_orders_scoring(const std::vector<std::string>& order_ids);

	/// Check whether the account is in closed-only mode (GET /auth/ban-status/closed-only)
	[[nodiscard]] Result<bool> closed_only_mode();

	// =========================================================================
	// Heartbeat & Builder Endpoints
	// =========================================================================

	/// Post a liveness heartbeat (POST /v1/heartbeats)
	[[nodiscard]] Result<HeartbeatResponse>
	post_heartbeat(std::optional<std::string> heartbeat_id = std::nullopt);

	/// List builder API keys issued to the authenticated account (GET /auth/builder-api-key)
	[[nodiscard]] Result<std::vector<BuilderKeyCredentials>> builder_api_keys();

	/// Revoke the active builder API key (DELETE /auth/builder-api-key)
	[[nodiscard]] VoidResult revoke_builder_api_key();

	// =========================================================================
	// Accessors
	// =========================================================================

	/// Get configured CLOB base URL
	[[nodiscard]] const std::string& host() const noexcept;

	/// Get client configuration
	[[nodiscard]] const ClientConfig& config() const noexcept;

	/// Get signer address when authenticated
	[[nodiscard]] std::optional<Address> signer_address() const noexcept;

	/// Get funder address when authenticated
	[[nodiscard]] std::optional<Address> funder_address() const noexcept;

	// Move-only
	Client(const Client&) = delete;
	Client& operator=(const Client&) = delete;
	/// Move constructor
	Client(Client&&) noexcept;
	/// Move assignment operator
	Client& operator=(Client&&) noexcept;
	/// Destructor
	~Client();

private:
	struct Impl;
	std::unique_ptr<Impl> impl_;

	explicit Client(std::unique_ptr<Impl> impl);
};

} // namespace polymarket::clob
