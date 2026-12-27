#pragma once

/// @file ws/subscriber.hpp
/// @brief Minimal libwebsockets-based subscriber for the Polymarket US
///        markets channel (wss://api.polymarket.us/v1/ws/markets).
///
/// One shard supports up to 100 slugs for market-data and trade subscriptions.
/// Ed25519 authenticates the handshake. Reconnect and resubscribe explicitly.
/// Private order streams, sequence-gap tracking, and automatic sharding are absent.

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "polymarket/core/error.hpp"

namespace polymarket::us::ws {

/// Connection-time configuration. The Subscriber uses the auth+host
/// values directly — Credentials must already be resolvable at
/// construction time (we don't refresh mid-stream).
struct SubscriberConfig {
	/// API key id from polymarket.us (a UUID-shaped string).
	std::string key_id;
	/// Base64-encoded 64-byte (seed||pub) Ed25519 secret. The Subscriber
	/// validates length and slices [:32] for the seed, same as the REST
	/// `Client::set_credentials` path.
	std::string secret_key;
	/// Override host for testing. Defaults to api.polymarket.us. Path is
	/// fixed at /v1/ws/markets for this MVP.
	std::string host = "api.polymarket.us";
	int port = 443;		 ///< Target TLS/TCP port
	bool use_tls = true; ///< Disable only for a trusted local test server.
	/// Reserved for source compatibility. The
	/// subscriber no longer sends unsolicited application heartbeat frames
	/// because the Polymarket US gateway rejects them as invalid messages.
	std::chrono::seconds heartbeat = std::chrono::seconds{30};
};

/// Callback fired for a complete text message. The borrowed view lasts only
/// through this call. The callback may disconnect or destroy the client.
/// Exceptions are contained. Body is the raw
/// JSON string Polymarket sends — caller is responsible for parsing.
/// Invoked on the libwebsockets service thread, so handlers must be
/// fast (offload to a queue if non-trivial work is needed).
using OnMessage = std::function<void(std::string_view)>;

/// Callback fired when the connection state flips. Useful for the
/// service-side resubscribe-on-reconnect logic.
using OnStateChange = std::function<void(bool connected)>;

/// Polymarket US WebSocket market-data and trade subscriber
///
/// Service callbacks may disconnect or destroy this or another subscriber
/// without waiting for a worker. Destruction cancels pending callbacks.
/// Active callbacks must own their captures through return. Call connect()
/// outside callbacks and externally serialize other operations.
class Subscriber {
public:
	/// Default constructor
	Subscriber();
	/// Destructor (disconnects active worker thread)
	~Subscriber();

	Subscriber(const Subscriber&) = delete;
	Subscriber& operator=(const Subscriber&) = delete;
	/// Move constructor
	Subscriber(Subscriber&&) noexcept;
	/// Move assignment operator
	Subscriber& operator=(Subscriber&&) noexcept;

	/// Validate credentials + remember config for the next connect().
	/// Must be called before connect().
	[[nodiscard]] Result<void> configure(SubscriberConfig cfg);

	/// Open the TLS WebSocket and complete the Ed25519 handshake.
	/// Returns when the upgrade succeeds (or with an error if the
	/// upgrade fails / times out at 10 s).
	[[nodiscard]] Result<void> connect();

	/// Close the connection. Idempotent.
	void disconnect();

	/// Whether the WebSocket handshake is active
	[[nodiscard]] bool is_connected() const noexcept;

	/// Send the SUBSCRIPTION_TYPE_MARKET_DATA subscribe message for the
	/// given slugs. The single-shard cap is 100 (per docs); caller is
	/// expected to slice their universe before calling.
	[[nodiscard]] Result<void> subscribe_market_data(const std::vector<std::string>& market_slugs);

	/// Send the SUBSCRIPTION_TYPE_TRADE subscribe message for the given
	/// slugs. Polymarket multiplexes orderbook deltas and executed
	/// trades on the same connection; subscribe to both after connect()
	/// to receive the full market-data feed. Same 100-slug shard cap as
	/// subscribe_market_data().
	[[nodiscard]] Result<void> subscribe_trades(const std::vector<std::string>& market_slugs);

	/// Register callback for incoming text messages
	void on_message(OnMessage cb);
	/// Register callback for connection state changes
	void on_state_change(OnStateChange cb);

	// Pimpl is exposed publicly because the C-style libwebsockets
	// callback needs to dereference its members. Treat as opaque from
	// user code.
	struct Impl;

private:
	std::shared_ptr<Impl> impl_;
};

} // namespace polymarket::us::ws
