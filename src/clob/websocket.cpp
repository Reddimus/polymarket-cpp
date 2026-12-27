#include "../detail/callback_slot.hpp"
#include "../detail/clob_ws_parser.hpp"
#include "../detail/json.hpp"
#include "../detail/ws_runtime.hpp"
/// @file websocket.cpp
/// @brief CLOB market/user WebSockets sharing the private lifecycle runtime.
#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstring>
#include <deque>
#include <glaze/glaze.hpp>
#include <glaze/json/generic.hpp>
#include <iostream>
#include <libwebsockets.h>
#include <mutex>
#include <openssl/crypto.h>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

#include "polymarket/clob/websocket.hpp"
#include "polymarket/core/error.hpp"

namespace polymarket::clob {

namespace {

using glz_node = glz::generic_u64;

constexpr std::size_t kMaxFrameSize = 1 << 20; // 1 MiB
constexpr const char* kClobProtocolName = "polymarket-clob-ws";

void cleanse_string(std::string& value) noexcept {
	if (!value.empty()) {
		OPENSSL_cleanse(value.data(), value.size());
		value.clear();
	}
}

/// Tokenize the ``wss://host[:port]/path`` form into its three pieces.
struct ParsedUrl {
	std::string host;
	int port = 443;
	std::string path = "/ws/market";
	bool ssl = true;
};

ParsedUrl parse_url(std::string_view url) {
	ParsedUrl result;
	if (url.find_first_of(std::string_view{" \t\r\n\0#", 6}) != url.npos)
		return result;
	if (url.starts_with("wss://"))
		url.remove_prefix(6);
	else if (url.starts_with("ws://")) {
		url.remove_prefix(5);
		result.ssl = false;
		result.port = 80;
	} else
		return result;
	const std::size_t slash = url.find_first_of("/?");
	const std::string_view authority = url.substr(0, slash);
	if (authority.empty() || authority.find('@') != authority.npos)
		return result;
	if (slash != url.npos)
		result.path = (url[slash] == '?' ? "/" : "") + std::string(url.substr(slash));
	std::string_view host = authority, port;
	if (authority.starts_with('[')) {
		const std::size_t bracket = authority.find(']');
		if (bracket == authority.npos)
			return result;
		host = authority.substr(1, bracket - 1);
		if (bracket + 1 < authority.size()) {
			if (authority[bracket + 1] != ':')
				return result;
			port = authority.substr(bracket + 2);
		}
	} else {
		const std::size_t colon = authority.find(':');
		if (colon != authority.npos) {
			host = authority.substr(0, colon);
			port = authority.substr(colon + 1);
		}
	}
	if (!port.empty()) {
		const std::from_chars_result parsed =
			std::from_chars(port.data(), port.data() + port.size(), result.port);
		if (parsed.ec != std::errc{} || parsed.ptr != port.data() + port.size() ||
			result.port < 1 || result.port > 65535)
			return result;
	} else if (authority.ends_with(':'))
		return result;
	result.host = host;
	return result;
}

} // namespace

// ─── Impl ──────────────────────────────────────────────────────────

static int clob_ws_callback(struct lws* wsi, enum lws_callback_reasons reason, void* user, void* in,
							std::size_t len);

struct WebSocketClient::Impl : detail::WsRuntime {
	WsConfig config;
	std::optional<Credentials> credentials;
	ParsedUrl url;

	// Connection.

	// Application-level keepalive (libwebsockets has built-in PING but
	// Polymarket's gateway expects an application-level frame every
	// ``ping_interval``).
	std::chrono::steady_clock::time_point last_ping{};

	// Outbound queue. lws_write must be called from the service thread
	// in response to a CLIENT_WRITEABLE callback.
	std::mutex send_mutex;
	std::deque<std::string> send_queue;

	// Reassembly buffer for fragmented frames.
	std::string fragment_buf;

	// Subscriptions tracked for subscription_count().
	mutable std::mutex sub_mutex;
	std::vector<SubscriptionId> active_subs;
	std::atomic<std::uint64_t> next_sub_id{1};

	// Callbacks.
	detail::CallbackSlot<void(const WsMessage&)> message_cb;
	detail::CallbackSlot<void(const WsError&)> error_cb;
	detail::CallbackSlot<void(bool)> state_cb;

	bool initial_subscription{false};

	~Impl() {
		cleanse_send_queue();
		if (credentials) {
			cleanse_string(credentials->api_secret);
			cleanse_string(credentials->passphrase);
		}
	}

	void cleanse_send_queue() noexcept {
		for (std::string& frame : send_queue) {
			cleanse_string(frame);
		}
		send_queue.clear();
	}

	void retire() { WsRuntime::retire(state_cb, message_cb, error_cb); }

	void enqueue(std::string frame) {
		{
			std::lock_guard<std::mutex> g(send_mutex);
			send_queue.push_back(std::move(frame));
		}
		wake();
	}

	void emit_error(int code, const std::string& msg) const {
		if (!should_stop.load(std::memory_order_acquire) && error_cb) {
			error_cb(WsError{code, msg});
		}
	}
};

// ─── lws callback ──────────────────────────────────────────────────

static int clob_ws_callback(struct lws* wsi, enum lws_callback_reasons reason, void* user, void* in,
							std::size_t len) {
	try {
		(void)user;
		auto* impl = static_cast<WebSocketClient::Impl*>(lws_context_user(lws_get_context(wsi)));

		switch (reason) {
			case LWS_CALLBACK_CLIENT_ESTABLISHED: {
				if (impl->should_stop.load(std::memory_order_acquire))
					return -1;
				impl->connected.store(true, std::memory_order_release);
				impl->last_ping = std::chrono::steady_clock::now();
				if (impl->state_cb) {
					impl->state_cb(true);
				}
				return 0;
			}

			case LWS_CALLBACK_CLIENT_RECEIVE: {
				if (impl->should_stop.load(std::memory_order_acquire))
					return -1;
				if (!in || !len) {
					return 0;
				}
				if (len > kMaxFrameSize - impl->fragment_buf.size())
					return -1;
				impl->fragment_buf.append(static_cast<const char*>(in), len);
				if (!lws_is_final_fragment(wsi) || lws_remaining_packet_payload(wsi)) {
					return 0;
				}
				std::string payload = std::move(impl->fragment_buf);
				impl->fragment_buf.clear();

				if (payload == "PONG")
					return 0;
				glz_node parsed{};
				glz::error_ctx ec = glz::read<polymarket::detail::kReadOptions>(parsed, payload);
				if (ec) {
					impl->emit_error(0, std::string{"invalid JSON: "} +
											glz::format_error(ec, payload));
					return 0;
				}

				auto dispatch_one = [&](const glz_node& j) {
					try {
						const std::optional<WsMessage> msg = detail::parse_clob_ws_message(j);
						if (msg && impl->message_cb)
							impl->message_cb(*msg);
					} catch (const std::exception& error) {
						impl->emit_error(0, error.what());
					}
				};
				if (parsed.is_array()) {
					for (const glz_node& el : parsed.get_array()) {
						if (impl->should_stop.load(std::memory_order_acquire))
							break;
						dispatch_one(el);
					}
				} else {
					dispatch_one(parsed);
				}
				return 0;
			}

			case LWS_CALLBACK_CLIENT_WRITEABLE: {
				if (impl->should_stop.load(std::memory_order_acquire))
					return -1;
				std::string frame;
				struct FrameGuard {
					std::string& value;
					~FrameGuard() noexcept { cleanse_string(value); }
				} frame_guard{frame};
				{
					std::lock_guard<std::mutex> g(impl->send_mutex);
					if (impl->send_queue.empty()) {
						return 0;
					}
					frame = std::move(impl->send_queue.front());
					impl->send_queue.pop_front();
				}
				std::vector<unsigned char> buf(LWS_PRE + frame.size());
				struct BufferGuard {
					std::vector<unsigned char>& bytes;
					~BufferGuard() noexcept {
						if (!bytes.empty())
							OPENSSL_cleanse(bytes.data(), bytes.size());
					}
				} buf_guard{buf};
				std::memcpy(buf.data() + LWS_PRE, frame.data(), frame.size());
				int written = lws_write(wsi, buf.data() + LWS_PRE, frame.size(), LWS_WRITE_TEXT);
				if (written < 0 || static_cast<std::size_t>(written) != frame.size()) {
					impl->emit_error(0, "lws_write failed");
					return -1;
				}
				{
					std::lock_guard<std::mutex> g(impl->send_mutex);
					if (!impl->send_queue.empty()) {
						lws_callback_on_writable(wsi);
					}
				}
				return 0;
			}

			case LWS_CALLBACK_CLIENT_CONNECTION_ERROR: {
				const std::string err = in ? std::string(static_cast<const char*>(in), len)
										   : std::string{"(no detail)"};
				impl->emit_error(0, "connection error: " + err);
				impl->connected.store(false, std::memory_order_release);
				impl->should_stop.store(true, std::memory_order_release);
				if (impl->state_cb) {
					impl->state_cb(false);
				}
				return -1;
			}

			case LWS_CALLBACK_CLIENT_CLOSED: {
				impl->connected.store(false, std::memory_order_release);
				impl->should_stop.store(true, std::memory_order_release);
				if (impl->state_cb) {
					impl->state_cb(false);
				}
				return 0;
			}

			default:
				return 0;
		}
	} catch (...) {
		return -1;
	}
}

static const struct lws_protocols kProtocols[] = {
	{kClobProtocolName, clob_ws_callback, 0, kMaxFrameSize, 0, nullptr, 0},
	{nullptr, nullptr, 0, 0, 0, nullptr, 0}};

// ─── WebSocketClient public surface ────────────────────────────────

WebSocketClient::WebSocketClient(WsConfig config) : impl_(std::make_shared<Impl>()) {
	impl_->config = std::move(config);
	impl_->url = parse_url(impl_->config.url);
}

WebSocketClient::WebSocketClient(WsConfig config, Credentials credentials)
	: impl_(std::make_shared<Impl>()) {
	if (config.url == WsConfig{}.url)
		config.url = "wss://ws-subscriptions-clob.polymarket.com/ws/user";
	impl_->config = std::move(config);
	impl_->url = parse_url(impl_->config.url);
	impl_->credentials = std::move(credentials);
}

WebSocketClient::~WebSocketClient() {
	if (impl_)
		impl_->retire();
}

WebSocketClient::WebSocketClient(WebSocketClient&&) noexcept = default;
WebSocketClient& WebSocketClient::operator=(WebSocketClient&& other) noexcept {
	if (this != &other) {
		std::shared_ptr<Impl> incoming = std::move(other.impl_);
		if (impl_)
			impl_->retire();
		impl_ = std::move(incoming);
	}
	return *this;
}

VoidResult WebSocketClient::connect() {
	const std::shared_ptr<Impl> state = impl_;
	if (!state)
		return std::unexpected(Error::validation("Client moved-from"));
	if (state && (state->url.host.empty() || state->url.port < 1 || state->url.port > 65535))
		return std::unexpected(Error::validation("Invalid WebSocket URL"));

	const bool user_channel = state->url.path == "/ws/user";
	if (!user_channel && state->url.path != "/ws/market")
		return std::unexpected(Error::validation("Expected /ws/market or /ws/user endpoint"));
	const std::optional<Credentials>& creds = state->credentials;
	if (user_channel && (!creds.has_value() || creds->api_key.empty() ||
						 creds->api_secret.empty() || creds->passphrase.empty()))
		return std::unexpected(Error::validation("User channel requires API credentials"));
	if (!state->can_connect())
		return std::unexpected(
			Error::network("Cannot connect during teardown or from a stream callback"));
	state->stop();
	if (!state->can_connect() || state->worker_running.load(std::memory_order_acquire))
		return std::unexpected(Error::network("Previous worker is stopping"));
	if (!detail::keep_tls_initialized())
		return std::unexpected(Error::network("TLS initialization failed"));
	state->should_stop.store(false, std::memory_order_release);
	{
		const std::lock_guard lock(state->send_mutex);
		state->cleanse_send_queue();
	}
	state->fragment_buf.clear();
	state->initial_subscription = false;
	state->config.ping_interval =
		std::clamp(state->config.ping_interval, std::chrono::seconds{1}, std::chrono::seconds{10});
	{
		const std::lock_guard lock(state->sub_mutex);
		state->active_subs.clear();
	}

	struct lws_context_creation_info ctx_info {};
	std::memset(&ctx_info, 0, sizeof(ctx_info));
	ctx_info.port = CONTEXT_PORT_NO_LISTEN;
	ctx_info.protocols = kProtocols;
	ctx_info.user = state.get();
	ctx_info.options = state->url.ssl ? LWS_SERVER_OPTION_DO_SSL_GLOBAL_INIT : 0;

	state->context = lws_create_context(&ctx_info);
	if (!state->context) {
		return std::unexpected(Error::network("lws_create_context failed"));
	}

	struct lws_client_connect_info ci {};
	std::memset(&ci, 0, sizeof(ci));
	ci.context = state->context;
	ci.address = state->url.host.c_str();
	ci.port = state->url.port;
	ci.path = state->url.path.c_str();
	ci.host = state->url.host.c_str();
	ci.origin = state->url.host.c_str();
	ci.protocol = nullptr;
	ci.local_protocol_name = kProtocols[0].name;
	ci.ssl_connection = state->url.ssl ? LCCSCF_USE_SSL : 0;

	state->wsi = lws_client_connect_via_info(&ci);
	if (!state->wsi) {
		state->release_context();
		return std::unexpected(Error::network("lws_client_connect_via_info failed"));
	}

	if (state->should_stop.load(std::memory_order_acquire)) {
		state->release_context();
		return std::unexpected(Error::network("Disconnected while connecting"));
	}
	try {
		state->start(state, [](Impl& impl) {
			if (impl.connected.load(std::memory_order_acquire)) {
				const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
				if (now - impl.last_ping >= impl.config.ping_interval) {
					impl.enqueue("PING");
					impl.last_ping = now;
				}
			}
			const std::lock_guard lock(impl.send_mutex);
			if (!impl.send_queue.empty() && impl.wsi)
				lws_callback_on_writable(impl.wsi);
		});

	} catch (const std::exception& error) {
		state->release_context();
		return std::unexpected(Error::network(error.what()));
	}

	// Wait up to 10s for the upgrade — same shape as
	// us/ws/subscriber.cpp.
	const auto start = std::chrono::steady_clock::now();
	while (!state->connected.load(std::memory_order_acquire) &&
		   !state->should_stop.load(std::memory_order_acquire)) {
		if (std::chrono::steady_clock::now() - start > std::chrono::seconds(10)) {
			state->stop();
			return std::unexpected(Error::network("WS upgrade timed out after 10s"));
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
	}
	if (!state->connected.load(std::memory_order_acquire)) {
		state->stop();
		return std::unexpected(Error::network("WebSocket closed during handshake"));
	}
	return {};
}

void WebSocketClient::disconnect() {
	const std::shared_ptr<Impl> state = impl_;
	if (state) {
		state->stop();
		const std::lock_guard lock(state->sub_mutex);
		state->active_subs.clear();
	}
}

bool WebSocketClient::is_connected() const noexcept {
	if (!impl_) {
		return false;
	}
	return impl_->connected.load(std::memory_order_acquire);
}

namespace {

std::string asset_ids_array_json(const std::vector<uint256_t>& asset_ids) {
	std::ostringstream o;
	o << '[';
	for (std::size_t i = 0; i < asset_ids.size(); ++i) {
		if (i) {
			o << ',';
		}
		o << '"' << asset_ids[i].to_string() << '"';
	}
	o << ']';
	return o.str();
}

std::string bytes32_array_json(const std::vector<Bytes32>& v) {
	std::ostringstream o;
	o << '[';
	for (std::size_t i = 0; i < v.size(); ++i) {
		if (i) {
			o << ',';
		}
		o << '"' << v[i].to_hex() << '"';
	}
	o << ']';
	return o.str();
}

} // namespace

Result<SubscriptionId> WebSocketClient::subscribe_market(const std::vector<uint256_t>& asset_ids) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	return subscribe_market_with_options(asset_ids, impl_->config.enable_custom_features);
}

Result<SubscriptionId>
WebSocketClient::subscribe_market_with_options(const std::vector<uint256_t>& asset_ids,
											   bool custom_features) {
	if (!impl_ || impl_->url.path != "/ws/market")
		return std::unexpected(Error::validation("Requires /ws/market endpoint"));
	if (!is_connected()) {
		return std::unexpected(Error::network("not connected"));
	}
	if (asset_ids.empty()) {
		return std::unexpected(
			Error::validation("subscribe_market requires at least one asset_id"));
	}
	std::ostringstream o;
	o << (impl_->initial_subscription ? R"({"operation":"subscribe","assets_ids":)"
									  : R"({"type":"market","assets_ids":)")
	  << asset_ids_array_json(asset_ids);
	if (custom_features) {
		o << R"(,"custom_feature_enabled":true)";
	}
	o << '}';
	impl_->enqueue(o.str());
	impl_->initial_subscription = true;

	SubscriptionId sub{impl_->next_sub_id.fetch_add(1, std::memory_order_relaxed)};
	std::lock_guard<std::mutex> g(impl_->sub_mutex);
	impl_->active_subs.push_back(sub);
	return sub;
}

VoidResult WebSocketClient::unsubscribe_market(const std::vector<uint256_t>& asset_ids) {
	if (!impl_ || impl_->url.path != "/ws/market")
		return std::unexpected(Error::validation("Requires /ws/market endpoint"));
	if (!is_connected()) {
		return std::unexpected(Error::network("not connected"));
	}
	std::ostringstream o;
	o << R"({"operation":"unsubscribe","assets_ids":)" << asset_ids_array_json(asset_ids) << '}';
	impl_->enqueue(o.str());
	return {};
}

Result<SubscriptionId> WebSocketClient::subscribe_user(const std::vector<Bytes32>& markets) {
	if (!impl_ || impl_->url.path != "/ws/user")
		return std::unexpected(Error::validation("Requires /ws/user endpoint"));
	if (!is_connected()) {
		return std::unexpected(Error::network("not connected"));
	}
	const std::optional<Credentials>& creds = impl_->credentials;
	if (!creds.has_value()) {
		return std::unexpected(Error::validation("subscribe_user requires Credentials"));
	}
	struct StringGuard {
		std::string& value;
		~StringGuard() noexcept { cleanse_string(value); }
	};
	std::string frame;
	StringGuard frame_guard{frame};
	if (impl_->initial_subscription) {
		frame = R"({"operation":"subscribe","markets":)";
		frame += bytes32_array_json(markets);
		frame += '}';
	} else {
		glz_node auth;
		auth["apiKey"] = creds->api_key;
		auth["secret"] = creds->api_secret;
		auth["passphrase"] = creds->passphrase;
		std::string encoded;
		StringGuard encoded_guard{encoded};
		(void)glz::write_json(auth, encoded);
		if (auth.is_object()) {
			glz_node::object_t& obj = auth.get_object();
			for (const char* key : {"apiKey", "secret", "passphrase"}) {
				if (const auto it = obj.find(key); it != obj.end() && it->second.is_string()) {
					cleanse_string(it->second.get<std::string>());
				}
			}
		}
		frame.reserve(encoded.size() + 48 + markets.size() * 69);
		frame = R"({"type":"user","auth":)";
		frame += encoded;
		frame += R"(,"markets":)";
		frame += bytes32_array_json(markets);
		frame += '}';
	}
	impl_->enqueue(std::move(frame));
	impl_->initial_subscription = true;
	SubscriptionId sub{impl_->next_sub_id.fetch_add(1, std::memory_order_relaxed)};
	std::lock_guard<std::mutex> g(impl_->sub_mutex);
	impl_->active_subs.push_back(sub);
	return sub;
}

VoidResult WebSocketClient::unsubscribe_user(const std::vector<Bytes32>& markets) {
	if (!impl_ || impl_->url.path != "/ws/user")
		return std::unexpected(Error::validation("Requires /ws/user endpoint"));
	if (!is_connected()) {
		return std::unexpected(Error::network("not connected"));
	}
	std::ostringstream o;
	o << R"({"operation":"unsubscribe","markets":)" << bytes32_array_json(markets) << '}';
	impl_->enqueue(o.str());
	return {};
}

void WebSocketClient::on_message(WsMessageCallback callback) {
	if (impl_)
		impl_->message_cb = std::move(callback);
}

void WebSocketClient::on_error(WsErrorCallback callback) {
	if (impl_)
		impl_->error_cb = std::move(callback);
}

void WebSocketClient::on_state_change(WsStateCallback callback) {
	if (impl_)
		impl_->state_cb = std::move(callback);
}

const WsConfig& empty_ws_config() noexcept {
	static const WsConfig empty{.url = {}};
	return empty;
}

const WsConfig& WebSocketClient::config() const noexcept {
	// Moved-from accessors expose a stable empty default.
	return impl_ ? impl_->config : empty_ws_config();
}

std::size_t WebSocketClient::subscription_count() const noexcept {
	if (!impl_) {
		return 0;
	}
	std::lock_guard<std::mutex> g(impl_->sub_mutex);
	return impl_->active_subs.size();
}

bool WebSocketClient::is_authenticated() const noexcept {
	if (!impl_) {
		return false;
	}
	return impl_->credentials.has_value();
}

} // namespace polymarket::clob
