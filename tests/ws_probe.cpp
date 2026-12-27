#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <polymarket/clob/websocket.hpp>
#include <polymarket/crypto/ed25519.hpp>
#include <polymarket/us/ws/subscriber.hpp>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>

using namespace std::chrono_literals;

struct TlsExitState {
	std::mutex mu;
	std::condition_variable cv;
	bool ready{false};
	std::atomic<bool> started{false};
};

// Native pthread workers can lack the thread-exit promise state used by libc++.
// Signal directly from TLS cleanup, after the service loop has returned.
template <class ClientPtr>
struct DestroyAndSignal {
	std::promise<void> exited;
	ClientPtr other;
	~DestroyAndSignal() noexcept {
		other.reset();
		exited.set_value();
	}
};

template <class Factory>
int exercise(Factory factory, std::string_view mode) {
	std::promise<void> complete;
	std::future<void> completed = complete.get_future();
	std::atomic<int> messages = 0;
	auto client = factory();
	if (mode == "move") {
		if (!client->connect())
			return 10;
		auto second = factory();
		if (!second->connect())
			return 11;
		*client = std::move(*second);
		if (!client->is_connected() || second->is_connected())
			return 12;
		client->disconnect();
	} else if (mode == "reconnect") {
		for (int i = 0; i < 3; ++i) {
			if (!client->connect())
				return 13;
			client->disconnect();
		}
	} else if (mode == "subscribe") {
		client->on_message([&](const auto& message) {
			if constexpr (std::is_same_v<typename decltype(client)::element_type,
										 polymarket::us::ws::Subscriber>) {
				if (message == R"({"event_type":"subscribed"})")
					complete.set_value();
			} else if (const polymarket::clob::MarketEvent* event =
						   std::get_if<polymarket::clob::MarketEvent>(&message);
					   event && event->event_type == "unsubscribed") {
				complete.set_value();
			}
		});
		if (!client->connect())
			return 14;
		if constexpr (std::is_same_v<typename decltype(client)::element_type,
									 polymarket::us::ws::Subscriber>) {
			if (!client->subscribe_market_data({"quoted\"\\\nslug"}))
				return 15;
		} else {
			if (!client->subscribe_market_with_options({polymarket::uint256_t::from_u64(1)},
													   true) ||
				!client->subscribe_market({polymarket::uint256_t::from_u64(2)}) ||
				!client->unsubscribe_market({polymarket::uint256_t::from_u64(1)}) ||
				client->subscribe_user())
				return 18;
		}
		if (completed.wait_for(3s) != std::future_status::ready)
			return 26;
		client->disconnect();
	} else if (mode == "tls_exit") {
		using ClientPtr = decltype(client);
		ClientPtr backup = factory();
		if (!backup->connect())
			return 23;
		const std::shared_ptr<TlsExitState> state = std::make_shared<TlsExitState>();
		client->on_message([state, &client, &backup, &complete](const auto&) {
			if (state->started.exchange(true, std::memory_order_acq_rel))
				return;
			ClientPtr to_destroy;
			ClientPtr to_retire;
			{
				std::unique_lock lock(state->mu);
				state->cv.wait(lock, [&] { return state->ready; });
				to_destroy = std::move(client);
				to_retire = std::move(backup);
			}
			thread_local DestroyAndSignal<ClientPtr> cleanup{std::move(complete),
															 std::move(to_retire)};
			(void)cleanup;
			to_destroy.reset();
		});
		const bool connected = client->connect().has_value();
		{
			const std::lock_guard lock(state->mu);
			state->ready = true;
		}
		state->cv.notify_all();
		if (!connected)
			return 25;
		if (completed.wait_for(5s) != std::future_status::ready)
			return 24;
		{
			const std::lock_guard lock(state->mu);
			if (client)
				client->disconnect();
			if (backup)
				backup->disconnect();
		}
	} else {
		std::weak_ptr<int> pending;
		if (mode == "destroy") {
			const std::shared_ptr<int> capture = std::make_shared<int>(0);
			pending = capture;
			client->on_state_change([capture](bool) {});
		}
		client->on_message([&](const auto& message) {
			if constexpr (std::is_same_v<typename decltype(client)::element_type,
										 polymarket::us::ws::Subscriber>) {
				if (!message.starts_with('{') || !message.ends_with('}'))
					return;
			} else {
				const polymarket::clob::LastTradePriceMessage* trade =
					std::get_if<polymarket::clob::LastTradePriceMessage>(&message);
				if (!trade || trade->asset_id.to_string() != "18446744073709551616")
					return;
			}
			++messages;
			if (mode == "destroy") {
				thread_local DestroyAndSignal<decltype(client)> cleanup{std::move(complete), {}};
				(void)cleanup;
				client.reset();
			} else {
				complete.set_value();
			}
			if (mode == "throw")
				throw std::runtime_error("fixture callback exception");
		});
		(void)
			client->connect(); // Callback destruction can stop the connection during its handshake.
		if (completed.wait_for(3s) != std::future_status::ready)
			return 16;
		if (client)
			client->disconnect();
		if (messages != 1 || !pending.expired())
			return 16;
	}
	const auto key =
		polymarket::crypto::Ed25519PrivateKey::from_seed(std::array<std::uint8_t, 32>{});
	return key && key->sign(std::array<std::uint8_t, 1>{42}) ? 0 : 17;
}
int main(int argc, char** argv) {
	if (argc != 4)
		return 2;
	const int port = std::stoi(argv[2]);
	const std::string mode = argv[3];
	if (std::string_view(argv[1]) == "us") {
		return exercise(
			[&] {
				auto client = std::make_unique<polymarket::us::ws::Subscriber>();
				polymarket::us::ws::SubscriberConfig config;
				config.key_id = "fixture-key";
				config.secret_key = std::string(86, 'A') + "==";
				config.host = "127.0.0.1";
				config.port = port;
				config.use_tls = false;
				if (!client->configure(std::move(config)))
					throw std::runtime_error("fixture configure failed");
				return client;
			},
			mode);
	}
	if (mode == "user" || mode == "tick") {
		polymarket::clob::WsConfig config;
		config.url =
			"ws://127.0.0.1:" + std::to_string(port) + (mode == "user" ? "/ws/user" : "/ws/market");
		std::promise<void> complete;
		std::atomic<int> events = 0, errors = 0, ticks = 0, raw = 0;
		polymarket::clob::WebSocketClient client(config, {"quoted\"key", "AA==", "pass\\phrase"});
		client.on_error([&](const auto& error) {
			errors += error.message.find("Unsupported WebSocket tick size") != std::string::npos
						  ? 1
						  : 1000;
		});
		client.on_message([&](const auto& message) {
			if (const polymarket::clob::UserEvent* user =
					std::get_if<polymarket::clob::UserEvent>(&message)) {
				if ((user->event_type == "order" || user->event_type == "trade") &&
					user->json.find("PLACEMENT") != std::string::npos)
					++events;
			}
			if (const polymarket::clob::MarketEvent* market =
					std::get_if<polymarket::clob::MarketEvent>(&message)) {
				if (market->event_type == "price_change" &&
					market->json.find("price_changes") != std::string::npos)
					++raw;
				if (mode == "user" && market->event_type == "unsubscribed")
					complete.set_value();
			}
			// The fragmented trade follows the price, PONG and invalid tick frames.
			if (mode == "tick" && std::get_if<polymarket::clob::LastTradePriceMessage>(&message))
				complete.set_value();
			if (std::get_if<polymarket::clob::TickSizeChange>(&message))
				++ticks;
		});
		if (!client.connect())
			return 19;
		if (mode == "user" && (!client.subscribe_user() ||
							   !client.subscribe_user({polymarket::Bytes32::from_hex("1")}) ||
							   !client.unsubscribe_user({polymarket::Bytes32::from_hex("1")}) ||
							   client.subscribe_market({polymarket::uint256_t::from_u64(1)})))
			return 20;
		if (complete.get_future().wait_for(3s) != std::future_status::ready)
			return 27;
		client.disconnect();
		return mode == "user" ? (events == 2 && errors == 0 ? 0 : 21)
							  : (errors == 1 && ticks == 0 && raw == 1 ? 0 : 22);
	}
	return exercise(
		[&] {
			polymarket::clob::WsConfig config;
			config.url = "ws://127.0.0.1:" + std::to_string(port) + "/ws/market";
			return std::make_unique<polymarket::clob::WebSocketClient>(config);
		},
		mode);
}
