#include "../../detail/callback_slot.hpp"
#include "../../detail/json.hpp"
#include "../../detail/ws_runtime.hpp"
/// @file us/ws/subscriber.cpp
/// @brief Implementation of polymarket::us::ws::Subscriber.
///
#include <atomic>
#include <chrono>
#include <cstring>
#include <deque>
#include <iostream>
#include <libwebsockets.h>
#include <mutex>
#include <openssl/crypto.h>
#include <optional>
#include <sstream>
#include <string>
#include <thread>

#include "polymarket/crypto/ed25519.hpp"
#include "polymarket/crypto/hmac.hpp"
#include "polymarket/us/ws/subscriber.hpp"

namespace polymarket::us::ws {

namespace {

/// Build the canonical signing message — same format as the REST
/// client (literal {timestamp}{method}{path}, no separators).
std::string canonical_message(std::string_view ts, std::string_view method, std::string_view path) {
	std::string m;
	m.reserve(ts.size() + method.size() + path.size());
	m.append(ts);
	m.append(method);
	m.append(path);
	return m;
}

std::string now_unix_ms() {
	const auto now = std::chrono::system_clock::now().time_since_epoch();
	return std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
}

void cleanse_string(std::string& value) noexcept {
	if (!value.empty()) {
		OPENSSL_cleanse(value.data(), value.size());
		value.clear();
	}
}

/// Build a subscribe frame with JSON-escaped fields.
std::string build_subscribe_frame(std::string_view subscription_type,
								  const std::vector<std::string>& slugs,
								  std::string_view request_id) {
	std::string encoded_request_id;
	std::string encoded_subscription_type;
	(void)glz::write_json(request_id, encoded_request_id);
	(void)glz::write_json(subscription_type, encoded_subscription_type);
	std::ostringstream o;
	o << R"({"subscribe":{"requestId":)" << encoded_request_id << R"(,"subscriptionType":)"
	  << encoded_subscription_type << R"(,"marketSlugs":[)";
	for (std::size_t i = 0; i < slugs.size(); ++i) {
		if (i)
			o << ',';
		std::string encoded;
		(void)glz::write_json(slugs[i], encoded);
		o << encoded;
	}
	o << R"(],"responsesDebounced":true}})";
	return o.str();
}

constexpr std::size_t kMaxFrameSize = 1 << 20; // 1 MiB

} // namespace

// Forward declaration so the C-style libwebsockets callback can take
// our struct as user data.
struct Impl;
static int subscriber_callback(struct lws* wsi, enum lws_callback_reasons reason, void* user,
							   void* in, std::size_t len);

struct Subscriber::Impl : detail::WsRuntime {
	SubscriberConfig cfg;
	std::string receive_buffer;
	std::optional<crypto::Ed25519PrivateKey> signing_key;

	// Pre-computed handshake auth headers — the upgrade fires once at
	// connect time and we hand these to libwebsockets.
	std::string auth_ts;
	std::string auth_sig;

	// Connection state.

	// Outbound queue. lws_write must be called from the service thread
	// in response to a writable callback, so subscribe/heartbeat enqueue
	// here and the LWS_CALLBACK_CLIENT_WRITEABLE handler drains.
	std::mutex send_mutex;
	std::deque<std::string> send_queue;

	detail::CallbackSlot<void(std::string_view)> message_cb;
	detail::CallbackSlot<void(bool)> state_cb;

	Impl() = default;
	~Impl() {
		cleanse_send_queue();
		cleanse_string(cfg.secret_key);
		cleanse_string(auth_sig);
		cleanse_string(auth_ts);
	}

	void cleanse_send_queue() noexcept {
		for (std::string& frame : send_queue) {
			cleanse_string(frame);
		}
		send_queue.clear();
	}

	void retire() { WsRuntime::retire(state_cb, message_cb); }

	void enqueue(std::string frame) {
		{
			std::lock_guard<std::mutex> g(send_mutex);
			send_queue.push_back(std::move(frame));
		}
		wake();
	}

	/// Compute fresh handshake-time auth (called on every connect so
	/// the timestamp stays inside Polymarket's ±30 s tolerance window).
	Result<void> refresh_auth() {
		if (!signing_key.has_value()) {
			return std::unexpected(Error::validation("call configure() before connect()"));
		}
		auth_ts = now_unix_ms();
		const std::string msg = canonical_message(auth_ts, "GET", "/v1/ws/markets");
		const Result<crypto::Ed25519Signature> sig = signing_key->sign(msg);
		if (!sig.has_value())
			return std::unexpected(sig.error());
		auth_sig = crypto::base64_encode(std::span<const std::uint8_t>{sig->data(), sig->size()});
		return {};
	}
};

// ─── lws callback ──────────────────────────────────────────────────

static int subscriber_callback(struct lws* wsi, enum lws_callback_reasons reason, void* user,
							   void* in, std::size_t len) {
	try {
		auto* impl = static_cast<Subscriber::Impl*>(lws_context_user(lws_get_context(wsi)));
		(void)user;

		switch (reason) {
			case LWS_CALLBACK_CLIENT_APPEND_HANDSHAKE_HEADER: {
				auto** p = reinterpret_cast<unsigned char**>(in);
				auto* end = (*p) + len;
				auto add = [&](const char* name, const std::string& value) -> bool {
					return lws_add_http_header_by_name(
							   wsi, reinterpret_cast<const unsigned char*>(name),
							   reinterpret_cast<const unsigned char*>(value.c_str()),
							   static_cast<int>(value.size()), p, end) == 0;
				};
				if (!add("X-PM-Access-Key:", impl->cfg.key_id) ||
					!add("X-PM-Timestamp:", impl->auth_ts) ||
					!add("X-PM-Signature:", impl->auth_sig)) {
					std::cerr << "[ws] failed to add auth headers (buffer full)\n";
					return -1;
				}
				return 0;
			}

			case LWS_CALLBACK_CLIENT_ESTABLISHED: {
				if (impl->should_stop.load(std::memory_order_acquire))
					return -1;
				impl->connected.store(true, std::memory_order_release);
				if (impl->state_cb)
					impl->state_cb(true);
				return 0;
			}

			case LWS_CALLBACK_CLIENT_RECEIVE: {
				if (impl->should_stop.load(std::memory_order_acquire))
					return -1;
				if (in && len) {
					if (len > kMaxFrameSize - impl->receive_buffer.size())
						return -1;
					impl->receive_buffer.append(static_cast<const char*>(in), len);
					if (lws_is_final_fragment(wsi) && !lws_remaining_packet_payload(wsi)) {
						const std::string message = std::exchange(impl->receive_buffer, {});
						impl->message_cb(message);
					}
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
					if (impl->send_queue.empty())
						return 0;
					frame = std::move(impl->send_queue.front());
					impl->send_queue.pop_front();
				}
				// libwebsockets requires LWS_PRE bytes of pre-padding for headers.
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
					std::cerr << "[ws] lws_write failed: " << written << '\n';
					return -1;
				}
				// Re-arm if more queued.
				{
					std::lock_guard<std::mutex> g(impl->send_mutex);
					if (!impl->send_queue.empty())
						lws_callback_on_writable(wsi);
				}
				return 0;
			}

			case LWS_CALLBACK_CLIENT_CONNECTION_ERROR: {
				const char* err = in ? static_cast<const char*>(in) : "(no detail)";
				std::cerr << "[ws] connection error: " << std::string(err, len) << '\n';
				impl->connected.store(false, std::memory_order_release);
				impl->should_stop.store(true, std::memory_order_release);
				if (impl->state_cb)
					impl->state_cb(false);
				return -1;
			}

			case LWS_CALLBACK_CLIENT_CLOSED: {
				impl->connected.store(false, std::memory_order_release);
				impl->should_stop.store(true, std::memory_order_release);
				if (impl->state_cb)
					impl->state_cb(false);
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
	{"polymarket-us-ws", subscriber_callback, 0, kMaxFrameSize, 0, nullptr, 0},
	{nullptr, nullptr, 0, 0, 0, nullptr, 0}};

// ─── Subscriber ────────────────────────────────────────────────────

Subscriber::Subscriber() : impl_(std::make_shared<Impl>()) {}
Subscriber::~Subscriber() {
	if (impl_)
		impl_->retire();
}
Subscriber::Subscriber(Subscriber&&) noexcept = default;
Subscriber& Subscriber::operator=(Subscriber&& other) noexcept {
	if (this != &other) {
		std::shared_ptr<Impl> incoming = std::move(other.impl_);
		if (impl_)
			impl_->retire();
		impl_ = std::move(incoming);
	}
	return *this;
}

Result<void> Subscriber::configure(SubscriberConfig cfg) {
	struct SecretGuard {
		std::string& value;
		~SecretGuard() {
			if (!value.empty()) {
				OPENSSL_cleanse(value.data(), value.size());
				value.clear();
			}
		}
	} secret_guard{cfg.secret_key};
	if (!impl_ || impl_->worker_running.load(std::memory_order_acquire))
		return std::unexpected(Error::validation("Configure requires an idle client"));
	if (cfg.key_id.empty() || cfg.host.empty() || cfg.port < 1 || cfg.port > 65535 ||
		cfg.key_id.find_first_of(std::string_view{"\r\n\0", 3}) != std::string::npos ||
		cfg.host.find_first_of(std::string_view{" \t\r\n\0", 5}) != std::string::npos)
		return std::unexpected(Error::validation("Invalid WebSocket key, host, or port"));
	// Decode + validate the secret (same path as REST Client).
	Result<std::vector<std::uint8_t>> decoded = crypto::base64_decode(cfg.secret_key);
	if (!decoded.has_value())
		return std::unexpected(decoded.error());
	if (decoded->size() != 64) {
		const std::size_t got = decoded->size();
		OPENSSL_cleanse(decoded->data(), decoded->size());
		std::ostringstream m;
		m << "Polymarket US secret must decode to 64 bytes, got " << got;
		return std::unexpected(Error::validation(m.str()));
	}
	std::array<std::uint8_t, 32> seed{};
	std::memcpy(seed.data(), decoded->data(), 32);
	OPENSSL_cleanse(decoded->data(), decoded->size());
	Result<crypto::Ed25519PrivateKey> key = crypto::Ed25519PrivateKey::from_seed(seed);
	OPENSSL_cleanse(seed.data(), seed.size());
	if (!key.has_value())
		return std::unexpected(key.error());
	if (!cfg.secret_key.empty()) {
		OPENSSL_cleanse(cfg.secret_key.data(), cfg.secret_key.size());
		cfg.secret_key.clear();
	}
	impl_->signing_key.emplace(std::move(*key));
	impl_->cfg = std::move(cfg);
	return {};
}

Result<void> Subscriber::connect() {
	const std::shared_ptr<Impl> state = impl_;
	if (!state)
		return std::unexpected(Error::validation("Client moved-from"));
	if (state->cfg.key_id.empty())
		return std::unexpected(Error::validation("call configure() before connect()"));

	// Idempotent: tear down any prior context + service thread before
	// standing a new one up. Without this, a reconnect after a transient
	// disconnect (e.g. 502 from the upstream) would move-assign a new
	// std::thread over a still-joinable service thread, calling
	// std::terminate() and crashing the process.
	if (!state->can_connect())
		return std::unexpected(
			Error::network("Cannot connect during teardown or from a stream callback"));
	state->stop();
	if (!state->can_connect() || state->worker_running.load(std::memory_order_acquire))
		return std::unexpected(Error::network("Previous worker is stopping"));
	if (!detail::keep_tls_initialized())
		return std::unexpected(Error::network("TLS initialization failed"));
	detail::RetiredThreads::instance().reap();
	state->should_stop.store(false, std::memory_order_release);
	{
		const std::lock_guard lock(state->send_mutex);
		state->cleanse_send_queue();
	}
	state->receive_buffer.clear();

	if (auto rc = state->refresh_auth(); !rc.has_value())
		return std::unexpected(rc.error());

	struct lws_context_creation_info ctx_info {};
	std::memset(&ctx_info, 0, sizeof(ctx_info));
	ctx_info.port = CONTEXT_PORT_NO_LISTEN;
	ctx_info.protocols = kProtocols;
	ctx_info.user = state.get();
	ctx_info.options = LWS_SERVER_OPTION_DO_SSL_GLOBAL_INIT;

	state->context = lws_create_context(&ctx_info);
	if (!state->context)
		return std::unexpected(Error::network("lws_create_context failed"));

	struct lws_client_connect_info ci {};
	std::memset(&ci, 0, sizeof(ci));
	ci.context = state->context;
	ci.address = state->cfg.host.c_str();
	ci.port = state->cfg.port;
	ci.path = "/v1/ws/markets";
	ci.host = state->cfg.host.c_str();
	ci.origin = state->cfg.host.c_str();
	ci.protocol = nullptr;
	ci.local_protocol_name = kProtocols[0].name;
	ci.ssl_connection = state->cfg.use_tls ? LCCSCF_USE_SSL : 0;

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
			const std::lock_guard lock(impl.send_mutex);
			if (!impl.send_queue.empty() && impl.wsi)
				lws_callback_on_writable(impl.wsi);
		});

	} catch (const std::exception& error) {
		state->release_context();
		return std::unexpected(Error::network(error.what()));
	}

	// Wait briefly for the upgrade to complete.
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

void Subscriber::disconnect() {
	const std::shared_ptr<Impl> state = impl_;
	if (state) {
		state->stop();
	}
}

bool Subscriber::is_connected() const noexcept {
	if (!impl_)
		return false;
	return impl_->connected.load(std::memory_order_acquire);
}

namespace {

Result<void> validate_slugs(const std::vector<std::string>& market_slugs) {
	if (market_slugs.empty())
		return std::unexpected(Error::validation("subscribe requires at least one market slug"));
	if (market_slugs.size() > 100)
		return std::unexpected(Error::validation("Polymarket caps a single subscription at 100 "
												 "markets; shard upstream"));
	return {};
}

} // namespace

Result<void> Subscriber::subscribe_market_data(const std::vector<std::string>& market_slugs) {
	if (!is_connected())
		return std::unexpected(Error::network("not connected"));
	if (auto v = validate_slugs(market_slugs); !v.has_value())
		return std::unexpected(v.error());

	// Use the timestamp as the request id — debugging-friendly and
	// unique-enough for our single-Subscriber-per-shard scope.
	const std::string request_id = "md-" + now_unix_ms();
	impl_->enqueue(
		build_subscribe_frame("SUBSCRIPTION_TYPE_MARKET_DATA", market_slugs, request_id));
	return {};
}

Result<void> Subscriber::subscribe_trades(const std::vector<std::string>& market_slugs) {
	if (!is_connected())
		return std::unexpected(Error::network("not connected"));
	if (auto v = validate_slugs(market_slugs); !v.has_value())
		return std::unexpected(v.error());

	const std::string request_id = "tr-" + now_unix_ms();
	impl_->enqueue(build_subscribe_frame("SUBSCRIPTION_TYPE_TRADE", market_slugs, request_id));
	return {};
}

void Subscriber::on_message(OnMessage cb) {
	if (impl_)
		impl_->message_cb = std::move(cb);
}
void Subscriber::on_state_change(OnStateChange cb) {
	if (impl_)
		impl_->state_cb = std::move(cb);
}

} // namespace polymarket::us::ws
