// Runs the real libcurl transport against a loopback HTTP server.

#include "../../src/detail/json.hpp"
#include "polymarket/clob/client.hpp"
#include "polymarket/core/retry.hpp"
#include "polymarket/crypto/hmac.hpp"
#include "polymarket/http/client.hpp"
#include "polymarket/us/client.hpp"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {

using namespace std::chrono_literals;

#ifdef _WIN32
using Socket = SOCKET;
using AddressLength = int;
constexpr Socket kInvalidSocket = INVALID_SOCKET;
constexpr int kShutdownBoth = SD_BOTH;
void close_socket(Socket socket) {
	(void)::closesocket(socket);
}
void initialize_sockets() {
	struct Winsock {
		Winsock() {
			WSADATA data{};
			if (::WSAStartup(MAKEWORD(2, 2), &data) != 0) {
				throw std::runtime_error("WSAStartup() failed");
			}
		}
		~Winsock() { (void)::WSACleanup(); }
	};
	static const Winsock initialized;
}
#else
using Socket = int;
using AddressLength = socklen_t;
constexpr Socket kInvalidSocket = -1;
constexpr int kShutdownBoth = SHUT_RDWR;
void close_socket(Socket socket) {
	(void)::close(socket);
}
void initialize_sockets() {}
#endif
using SocketIoResult = decltype(::recv(Socket{}, nullptr, 0, 0));

struct RecordedRequest {
	std::string method;
	std::string target;
	std::map<std::string, std::string> headers; // lower-case names
	std::string body;
};

/// Accepts connections on 127.0.0.1, records each request, and replies with a
/// fixed response, or never replies when `response` is empty.
class LoopbackServer {
public:
	explicit LoopbackServer(std::string response) : response_(std::move(response)) {
		initialize_sockets();
		listener_ = ::socket(AF_INET, SOCK_STREAM, 0);
		sockaddr_in address{};
		address.sin_family = AF_INET;
		address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		address.sin_port = 0;
		if (listener_ == kInvalidSocket ||
			::bind(listener_, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 ||
			::listen(listener_, 8) != 0) {
			return;
		}
		AddressLength length = sizeof(address);
		::getsockname(listener_, reinterpret_cast<sockaddr*>(&address), &length);
		port_ = ntohs(address.sin_port);
		thread_ = std::thread([this] { serve(); });
	}

	~LoopbackServer() {
		stopping_ = true;
		if (listener_ != kInvalidSocket) {
			::shutdown(listener_, kShutdownBoth);
			close_socket(listener_);
		}
		if (thread_.joinable()) {
			thread_.join();
		}
	}

	LoopbackServer(const LoopbackServer&) = delete;
	LoopbackServer& operator=(const LoopbackServer&) = delete;

	[[nodiscard]] std::string origin() const { return "http://127.0.0.1:" + std::to_string(port_); }

	[[nodiscard]] std::string base_url() const {
		return "http://127.0.0.1:" + std::to_string(port_) + "/trade-api/v2";
	}

	[[nodiscard]] RecordedRequest last() const {
		const std::scoped_lock lock(mutex_);
		return requests_.empty() ? RecordedRequest{} : requests_.back();
	}

	[[nodiscard]] std::size_t count() const {
		const std::scoped_lock lock(mutex_);
		return requests_.size();
	}

private:
	void serve() {
		while (!stopping_) {
			const Socket connection = ::accept(listener_, nullptr, nullptr);
			if (connection == kInvalidSocket) {
				return;
			}
			handle(connection);
			close_socket(connection);
		}
	}

	void handle(Socket connection) {
		std::string data;
		std::array<char, 4096> buffer{};
		std::size_t header_end = std::string::npos;
		while ((header_end = data.find("\r\n\r\n")) == std::string::npos) {
			const SocketIoResult received =
				::recv(connection, buffer.data(), static_cast<int>(buffer.size()), 0);
			if (received <= 0) {
				return;
			}
			data.append(buffer.data(), static_cast<std::size_t>(received));
		}

		RecordedRequest request;
		const std::string head = data.substr(0, header_end);
		const std::size_t line_end = head.find("\r\n");
		const std::string request_line = head.substr(0, line_end);
		request.method = request_line.substr(0, request_line.find(' '));
		const std::size_t target_start = request.method.size() + 1;
		request.target = request_line.substr(target_start, request_line.rfind(' ') - target_start);
		std::size_t position = line_end == std::string::npos ? head.size() : line_end + 2;
		while (position < head.size()) {
			const std::size_t next = std::min(head.find("\r\n", position), head.size());
			const std::string line = head.substr(position, next - position);
			const std::size_t colon = line.find(':');
			if (colon != std::string::npos) {
				std::string name = line.substr(0, colon);
				std::transform(name.begin(), name.end(), name.begin(),
							   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
				request.headers[name] = line.substr(line.find_first_not_of(' ', colon + 1));
			}
			position = next + 2;
		}

		const std::size_t length = request.headers.contains("content-length")
									   ? std::stoul(request.headers["content-length"])
									   : 0;
		request.body = data.substr(header_end + 4);
		while (request.body.size() < length) {
			const SocketIoResult received =
				::recv(connection, buffer.data(), static_cast<int>(buffer.size()), 0);
			if (received <= 0) {
				break;
			}
			request.body.append(buffer.data(), static_cast<std::size_t>(received));
		}
		{
			const std::scoped_lock lock(mutex_);
			requests_.push_back(request);
		}

		if (response_.empty()) {
			while (!stopping_) {
				std::this_thread::sleep_for(10ms);
			}
			return;
		}
#ifdef SO_NOSIGPIPE
		const int no_sigpipe = 1;
		(void)::setsockopt(connection, SOL_SOCKET, SO_NOSIGPIPE, &no_sigpipe, sizeof(no_sigpipe));
#endif
#ifdef MSG_NOSIGNAL
		constexpr int kSendFlags = MSG_NOSIGNAL;
#else
		constexpr int kSendFlags = 0;
#endif
		std::size_t sent = 0;
		while (sent < response_.size()) {
			const int chunk =
				static_cast<int>(std::min(response_.size() - sent, std::size_t{65536}));
			const SocketIoResult written =
				::send(connection, response_.data() + sent, chunk, kSendFlags);
			if (written <= 0) {
				return;
			}
			sent += static_cast<std::size_t>(written);
		}
	}

	std::string response_;
	Socket listener_{kInvalidSocket};
	std::uint16_t port_{0};
	std::atomic<bool> stopping_{false};
	std::thread thread_;
	mutable std::mutex mutex_;
	std::vector<RecordedRequest> requests_;
};

std::string http_response(int status, std::string_view body, std::string_view extra = {}) {
	return "HTTP/1.1 " + std::to_string(status) +
		   " Status\r\nContent-Length: " + std::to_string(body.size()) +
		   "\r\nConnection: close\r\n" + std::string(extra) + "\r\n" + std::string(body);
}

TEST_CASE("HTTP transport preserves body and empty headers", "[http]") {
	LoopbackServer server(
		"HTTP/1.1 200 Report: Ready\r\nContent-Length: 5\r\nX-Empty: \r\n\r\nhello");
	polymarket::http::Client client;
	const polymarket::Result<polymarket::http::Response> result =
		client.get(server.base_url() + "/weather");
	REQUIRE(result);
	REQUIRE(result->body == "hello");
	REQUIRE(result->headers.size() == 2);
	REQUIRE(result->headers.at("x-empty").empty());
}
TEST_CASE("HTTP transport bounds decoded responses", "[http]") {
	LoopbackServer server(http_response(200, "12345"));
	polymarket::http::Client client({.max_response_bytes = 4});
	REQUIRE_FALSE(client.get(server.base_url()));
	polymarket::http::Client unlimited({.max_response_bytes = 0});
	REQUIRE(unlimited.get(server.base_url()));
}
TEST_CASE("HTTP transport rejects invalid input and moved clients", "[http]") {
	polymarket::http::Client first;
	polymarket::http::Client second(std::move(first));
	REQUIRE_FALSE(first.get("http://127.0.0.1"));
	REQUIRE_FALSE(second.get("file:///etc/hosts"));
	second.set_default_header("X-Key", "a\r\nb");
	REQUIRE_FALSE(second.get("http://127.0.0.1"));
}
TEST_CASE("HTTP global compatibility calls cannot invalidate active clients", "[http]") {
	LoopbackServer server(http_response(200, "{}"));
	polymarket::http::Client client;
	polymarket::http::Client::global_cleanup();
	REQUIRE(client.get(server.base_url()));
}
TEST_CASE("HTTP custom headers suppress credential forwarding redirects", "[http]") {
	LoopbackServer server(http_response(302, "", "Location: /other\r\n"));
	polymarket::http::Client client;
	client.set_default_header("Authorization", "fixture");
	const polymarket::Result<polymarket::http::Response> result = client.get(server.base_url());
	REQUIRE(result);
	REQUIRE(result->status_code == 302);
	REQUIRE(server.count() == 1);
}
TEST_CASE("HTTP POST redirects follow native verb and body rules", "[http][redirect]") {
	for (const int status : {301, 302, 303, 307, 308}) {
		LoopbackServer destination(http_response(200, "ok"));
		LoopbackServer redirect(
			http_response(status, "", "Location: " + destination.base_url() + "\r\n"));
		polymarket::http::Client client;
		polymarket::http::Request request;
		request.method = polymarket::http::Method::POST;
		request.url = redirect.base_url();
		request.body = "payload";
		REQUIRE(client.execute(request));
		const bool preserve = status == 307 || status == 308;
		REQUIRE(destination.last().method == (preserve ? "POST" : "GET"));
		REQUIRE(destination.last().body == (preserve ? "payload" : ""));
	}
}
TEST_CASE("HTTP uses configured timeout", "[http]") {
	LoopbackServer server("");
	polymarket::http::Client client({.default_timeout = 50ms});
	const polymarket::Result<polymarket::http::Response> result = client.get(server.base_url());
	REQUIRE_FALSE(result);
	REQUIRE(result.error().code() == polymarket::ErrorCode::TimeoutError);
}
TEST_CASE("URL components preserve byte values and query precision", "[http]") {
	const std::string bytes("a &/%\0z", 8);
	REQUIRE(polymarket::http::url_decode(polymarket::http::url_encode(bytes)) == bytes);
	REQUIRE(polymarket::http::url_decode("%xx%") == "%xx%");
	polymarket::http::QueryBuilder query;
	query.add("n", 1.2345678901234567);
	REQUIRE(query.build() == "?n=1.2345678901234567");
	REQUIRE_THROWS_AS(query.add("n", std::numeric_limits<double>::infinity()),
					  std::invalid_argument);
}

polymarket::us::Credentials dummy_credentials() {
	std::string encoded(86, 'A');
	encoded.append(2, '=');
	return {"fixture", std::move(encoded)};
}
TEST_CASE("US order body matches current amount and time-in-force schema", "[http][us][contract]") {
	LoopbackServer server(http_response(200, "{}"));
	polymarket::us::Client client(server.origin(), server.origin());
	REQUIRE(client.set_credentials(dummy_credentials()));
	polymarket::us::OrderRequest request;
	request.market_id = "quoted\"\\\nmarket";
	request.side = "buy_short";
	request.type = "limit";
	request.price = polymarket::Decimal("0.5");
	request.size = polymarket::Decimal("2.5");
	request.time_in_force = "ioc";
	request.post_only = true;
	request.manual_order_indicator = false;
	REQUIRE(client.place_order(request));
	const RecordedRequest sent = server.last();
	REQUIRE(sent.method == "POST");
	REQUIRE(sent.target == "/v1/orders");
	glz::generic_u64 body;
	REQUIRE_FALSE(glz::read_json(body, sent.body));
	const auto& fields = body.get_object();
	REQUIRE(fields.at("marketSlug").get<std::string>() == request.market_id);
	REQUIRE(fields.at("quantity").is_number());
	REQUIRE(fields.at("quantity").as_number() == 2.5);
	REQUIRE(fields.at("price").is_object());
	REQUIRE(fields.at("price").get_object().at("value").get<std::string>() == "0.5");
	REQUIRE(fields.at("price").get_object().at("currency").get<std::string>() == "USD");
	REQUIRE(fields.at("tif").get<std::string>() == "TIME_IN_FORCE_IMMEDIATE_OR_CANCEL");
	REQUIRE(fields.at("manualOrderIndicator").get<std::string>() ==
			"MANUAL_ORDER_INDICATOR_AUTOMATIC");
	REQUIRE_FALSE(fields.contains("timeInForce"));
}
TEST_CASE("US expiration is serialized and unsupported IDs fail before HTTP",
		  "[http][us][contract]") {
	LoopbackServer server(http_response(200, "{}"));
	polymarket::us::Client client(server.origin(), server.origin());
	REQUIRE(client.set_credentials(dummy_credentials()));
	polymarket::us::OrderRequest request;
	request.market_id = "fixture";
	request.side = "buy";
	request.type = "limit";
	request.price = polymarket::Decimal("0.5");
	request.size = polymarket::Decimal("1");
	request.expiration = 1700000000;
	REQUIRE(client.place_order(request));
	const RecordedRequest sent = server.last();
	glz::generic_u64 body;
	REQUIRE_FALSE(glz::read_json(body, sent.body));
	REQUIRE(body.get_object().at("goodTillTime").get<std::string>() == "2023-11-14T22:13:20Z");
	REQUIRE(body.get_object().at("tif").get<std::string>() == "TIME_IN_FORCE_GOOD_TILL_DATE");
	request.client_order_id = "unsupported";
	REQUIRE_FALSE(client.place_order(request));
	REQUIRE(server.count() == 1);
}
TEST_CASE("US URL values cannot become extra query parameters or paths", "[http][us]") {
	LoopbackServer server(http_response(200, "{}"));
	polymarket::us::Client client(server.origin(), server.origin());
	REQUIRE(client.search("x&limit=100"));
	REQUIRE(server.last().target == "/v1/search?q=x%26limit%3D100");
	REQUIRE(client.get_event("a/b?x=1"));
	REQUIRE(server.last().target == "/v1/events/a%2Fb%3Fx%3D1");
	REQUIRE_FALSE(client.get_event(".."));
	polymarket::us::Client moved(std::move(client));
	REQUIRE_FALSE(client.get_health());
	REQUIRE(moved.get_health());
}
TEST_CASE("CLOB typed metadata accepts numeric fee rates and preserves token IDs", "[http][clob]") {
	LoopbackServer server(
		http_response(200, R"({"fee_rate_bps":12,"minimum_tick_size":0.001,"neg_risk":true})"));
	auto client = polymarket::clob::Client::create({.base_url = server.origin()});
	REQUIRE(client);
	const auto token = polymarket::uint256_t::from_string("18446744073709551616");
	const auto fee = client->fee_rate_bps(token);
	REQUIRE(fee);
	REQUIRE(fee->base_fee == 12);
	REQUIRE(server.last().target == "/fee-rate?token_id=18446744073709551616");
	const auto tick = client->tick_size(token);
	REQUIRE(tick);
	REQUIRE(tick->minimum_tick_size == polymarket::clob::TickSize::Thousandth);
	const auto risk = client->neg_risk(token);
	REQUIRE(risk);
	REQUIRE(risk->neg_risk);
}
TEST_CASE("CLOB price fields fail explicitly on malformed data", "[http][clob]") {
	for (const std::string& body :
		 {std::string("{}"),
		  std::string(R"({"price":"invalid","mid":"invalid","spread":"invalid"})"),
		  std::string(R"({"price":"0.5","mid":"0.5","spread":"0.1"} trailing)")}) {
		LoopbackServer server(http_response(200, body));
		auto client = polymarket::clob::Client::create({.base_url = server.origin()});
		REQUIRE(client);
		REQUIRE_FALSE(client->price({}));
		REQUIRE_FALSE(client->midpoint({}));
		REQUIRE_FALSE(client->spread({}));
		REQUIRE_FALSE(client->last_trade_price({}));
	}
	LoopbackServer server(
		http_response(200, R"({"price":"0.5","mid":"0.5","spread":"0.1","side":"SELL"})"));
	auto client = polymarket::clob::Client::create({.base_url = server.origin()});
	REQUIRE(client);
	const auto price = client->price({});
	REQUIRE(price);
	REQUIRE(price->price == polymarket::Decimal("0.5"));
	REQUIRE(client->midpoint({}));
	REQUIRE(client->spread({}));
	const auto trade = client->last_trade_price({});
	REQUIRE(trade);
	REQUIRE(trade->side == "SELL");
	REQUIRE(trade->timestamp == 0);
}
TEST_CASE("CLOB key derivation uses its read-only endpoint", "[http][clob][auth]") {
	LoopbackServer server(
		http_response(200, R"({"apiKey":"fixture","secret":"AA==","passphrase":"fixture"})"));
	auto client = polymarket::clob::Client::create({.base_url = server.origin()});
	REQUIRE(client);
	const auto key = polymarket::crypto::PrivateKey::from_hex(std::string(63, '0') + "1");
	REQUIRE(key);
	REQUIRE(client->authenticate(*key));
	REQUIRE(server.last().target == "/auth/derive-api-key");
	REQUIRE(server.last().method == "GET");
	REQUIRE(server.last().headers.at("poly_signature").size() == 132);
}
TEST_CASE("CLOB pacing accounts for every retry", "[http][clob][retry]") {
	LoopbackServer server(http_response(503, "busy"));
	polymarket::clob::ClientConfig config;
	config.base_url = server.origin();
	config.retry_policy.initial_delay = std::chrono::milliseconds{0};
	config.rate_limit.max_tokens = 1;
	config.rate_limit.initial_tokens = 1;
	config.rate_limit.refill_interval = std::chrono::hours{1};
	config.rate_limit.max_wait = std::chrono::milliseconds{0};
	auto client = polymarket::clob::Client::create(config);
	REQUIRE(client);
	const auto result = client->ok();
	REQUIRE_FALSE(result);
	REQUIRE(result.error().code() == polymarket::ErrorCode::RateLimitError);
	REQUIRE(server.count() == 1);
}
TEST_CASE("HTTP transport reuses TCP keep-alive connections across requests", "[http][keepalive]") {
	initialize_sockets();
	Socket listener = ::socket(AF_INET, SOCK_STREAM, 0);
	REQUIRE(listener != kInvalidSocket);
	sockaddr_in addr{};
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	addr.sin_port = 0;
	REQUIRE(::bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
	REQUIRE(::listen(listener, 4) == 0);
	AddressLength len = sizeof(addr);
	::getsockname(listener, reinterpret_cast<sockaddr*>(&addr), &len);
	const std::uint16_t port = ntohs(addr.sin_port);

	std::atomic<int> accepts{0};
	std::thread server([&] {
		const Socket conn = ::accept(listener, nullptr, nullptr);
		if (conn == kInvalidSocket)
			return;
		accepts.fetch_add(1);
		const std::string reply =
			"HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: keep-alive\r\n\r\nok";
		std::array<char, 2048> buf{};
		for (int i = 0; i < 2; ++i) {
			std::string req;
			while (req.find("\r\n\r\n") == std::string::npos) {
				const SocketIoResult n = ::recv(conn, buf.data(), static_cast<int>(buf.size()), 0);
				if (n <= 0)
					break;
				req.append(buf.data(), static_cast<std::size_t>(n));
			}
			(void)::send(conn, reply.data(), static_cast<int>(reply.size()), 0);
		}
		close_socket(conn);
		close_socket(listener);
	});
	struct ListenerGuard {
		Socket& sock;
		std::thread& thread;
		~ListenerGuard() {
			close_socket(sock);
			if (thread.joinable())
				thread.join();
		}
	} guard{listener, server};

	polymarket::http::Client client;
	const std::string url = "http://127.0.0.1:" + std::to_string(port) + "/ping";
	REQUIRE(client.get(url));
	REQUIRE(client.get(url));
	server.join();
	REQUIRE(accepts.load() == 1);
	REQUIRE(client.stats().request_count == 2);
	REQUIRE(client.stats().reused_connections >= 1);
}

TEST_CASE("Unauthenticated CLOB account methods fail with AuthError before network",
		  "[http][clob][auth]") {
	LoopbackServer server(http_response(200, "{}"));
	auto client = polymarket::clob::Client::create({.base_url = server.origin()});
	REQUIRE(client);
	REQUIRE(client->api_keys().error().code() == polymarket::ErrorCode::AuthError);
	REQUIRE(client->delete_api_key().error().code() == polymarket::ErrorCode::AuthError);
	REQUIRE(client->order("ord-1").error().code() == polymarket::ErrorCode::AuthError);
	REQUIRE(client->orders({}).error().code() == polymarket::ErrorCode::AuthError);
	REQUIRE(client->cancel_order("ord-1").error().code() == polymarket::ErrorCode::AuthError);
	REQUIRE(client->cancel_orders({"ord-1"}).error().code() == polymarket::ErrorCode::AuthError);
	REQUIRE(client->cancel_all().error().code() == polymarket::ErrorCode::AuthError);
	REQUIRE(client->cancel_market_orders(polymarket::Bytes32{}).error().code() ==
			polymarket::ErrorCode::AuthError);
	REQUIRE(client->trades({}).error().code() == polymarket::ErrorCode::AuthError);
	REQUIRE(client->balance_allowance({}).error().code() == polymarket::ErrorCode::AuthError);
	REQUIRE(client->update_balance_allowance({}).error().code() ==
			polymarket::ErrorCode::AuthError);
	REQUIRE(client->notifications().error().code() == polymarket::ErrorCode::AuthError);
	REQUIRE(client->delete_notifications({"1"}).error().code() == polymarket::ErrorCode::AuthError);
	REQUIRE(client->is_order_scoring("ord-1").error().code() == polymarket::ErrorCode::AuthError);
	REQUIRE(client->are_orders_scoring({"ord-1"}).error().code() ==
			polymarket::ErrorCode::AuthError);
	REQUIRE(client->closed_only_mode().error().code() == polymarket::ErrorCode::AuthError);
	REQUIRE(client->post_heartbeat().error().code() == polymarket::ErrorCode::AuthError);
	REQUIRE(client->builder_api_keys().error().code() == polymarket::ErrorCode::AuthError);
	REQUIRE(client->revoke_builder_api_key().error().code() == polymarket::ErrorCode::AuthError);
	REQUIRE(server.count() == 0);
}

TEST_CASE("CLOB V2 REST endpoints serialize Glaze payloads and decode responses",
		  "[http][clob][v2]") {
	const auto tok = polymarket::uint256_t::from_uint64(42);
	const auto key = polymarket::crypto::PrivateKey::from_hex(
		"0xac0974bec39a17e36ba4a6b4d238ff944bacb478cbed5efcae784d7bf4f2ff80");
	REQUIRE(key);
	const auto signer = key->address();
	REQUIRE(signer);

	SECTION("Public batch, book, history, markets, and version endpoints") {
		{
			LoopbackServer srv(http_response(200, R"({"version":2})"));
			auto c = polymarket::clob::Client::create({.base_url = srv.origin()});
			REQUIRE(c);
			const auto ver = c->server_version();
			REQUIRE(ver);
			REQUIRE(*ver == 2);
		}
		{
			LoopbackServer srv(http_response(
				200,
				R"({"market":"0x1234","asset_id":"42","timestamp":"1700000000","hash":"abc","bids":[{"price":"0.45","size":"10"}],"asks":[{"price":"0.55","size":"20"}],"neg_risk":true})"));
			auto c = polymarket::clob::Client::create({.base_url = srv.origin()});
			const auto b = c->order_book({.token_id = tok, .side = {}});
			REQUIRE(b);
			REQUIRE(b->bids.size() == 1);
			REQUIRE(b->asks.size() == 1);
			REQUIRE(b->neg_risk == true);
		}
		{
			LoopbackServer srv(http_response(200, R"({"42":{"BUY":"0.48"}})"));
			auto c = polymarket::clob::Client::create({.base_url = srv.origin()});
			const auto p = c->prices({{.token_id = tok, .side = polymarket::clob::Side::Buy}});
			REQUIRE(p);
			REQUIRE(p->size() == 1);
			REQUIRE(p->front().price == polymarket::Decimal("0.48"));
		}
		{
			LoopbackServer srv(http_response(200, R"({"42":"0.50"})"));
			auto c = polymarket::clob::Client::create({.base_url = srv.origin()});
			const auto m = c->midpoints({{.token_id = tok}});
			REQUIRE(m);
			REQUIRE(m->front().mid == polymarket::Decimal("0.50"));
			const auto s = c->spreads({{.token_id = tok, .side = {}}});
			REQUIRE(s);
			REQUIRE(s->front().spread == polymarket::Decimal("0.50"));
		}
		{
			LoopbackServer srv(http_response(
				200, R"({"history":[{"t":1700000000,"p":"0.45"},{"t":1700000060,"p":"0.47"}]})"));
			auto c = polymarket::clob::Client::create({.base_url = srv.origin()});
			polymarket::clob::PriceHistoryRequest request;
			request.token_id = tok;
			request.interval = polymarket::clob::Interval::OneDay;
			const auto h = c->price_history(request);
			REQUIRE(h);
			REQUIRE(h->history.size() == 2);
		}
		{
			LoopbackServer srv(http_response(
				200,
				R"({"data":[{"condition_id":"0xaa","question":"Q?","market_slug":"q","active":true,"closed":false,"minimum_tick_size":0.01,"minimum_order_size":"5","tokens":[{"token_id":"42"}]}],"next_cursor":"LTE="})"));
			auto c = polymarket::clob::Client::create({.base_url = srv.origin()});
			const auto mkts = c->markets();
			REQUIRE(mkts);
			REQUIRE(mkts->items.size() == 1);
			REQUIRE_FALSE(mkts->has_more());
		}
	}

	SECTION("V2 signed order post attaches builder headers and folds signature into order") {
		LoopbackServer srv(http_response(
			200, R"({"success":true,"orderID":"ord-v2-1","status":"live","tradeIDs":["t1"]})"));
		auto c = polymarket::clob::Client::create({.base_url = srv.origin()});
		REQUIRE(c);
		REQUIRE(c->authenticate({"api-key", "AA==", "pass"}, *signer));
		REQUIRE(c->set_builder_credentials({"b-key", "AA==", "b-pass"}));
		c->set_tick_size(tok, polymarket::clob::TickSize::Hundredth);
		c->set_neg_risk(tok, false);

		auto b = c->limit_order_v2(tok);
		REQUIRE(b);
		b->side(polymarket::clob::Side::Buy)
			.defer_exec(true)
			.timestamp(1'700'000'000'000LL)
			.salt(99);
		b->price(polymarket::Decimal("0.50")).size(polymarket::Decimal("10"));
		const auto signable = b->build_v2();
		REQUIRE(signable);
		const auto signed_v2 = c->sign_order_v2(*key, *signable);
		REQUIRE(signed_v2);

		const auto posted = c->post_order(*signed_v2);
		REQUIRE(posted);
		REQUIRE(posted->order_id == "ord-v2-1");
		REQUIRE(posted->trade_ids.size() == 1);

		const RecordedRequest sent = srv.last();
		REQUIRE(sent.method == "POST");
		REQUIRE(sent.target == "/order");
		REQUIRE(sent.headers.at("poly_address") == signer->to_checksum());
		REQUIRE(sent.headers.at("poly_builder_api_key") == "b-key");
		glz::generic_u64 body;
		REQUIRE_FALSE(glz::read_json(body, sent.body));
		const auto& order_obj = body.get_object().at("order").get_object();
		REQUIRE(order_obj.at("side").get<std::string>() == "BUY");
		REQUIRE(order_obj.at("signature").get<std::string>().starts_with("0x"));
		REQUIRE(body.get_object().at("deferExec").get<bool>() == true);

		// Builder credentials reject non-base64 secrets.
		REQUIRE_FALSE(c->set_builder_credentials({"b-key", "!not-base64!", "b-pass"}));
	}

	SECTION("Authenticated cancel, orders, trades, balance, notifications, scoring, heartbeat, "
			"builder") {
		{
			LoopbackServer srv(http_response(
				200, R"({"canceled":["o1"],"not_canceled":{"o2":"already_matched"}})"));
			auto c = polymarket::clob::Client::create({.base_url = srv.origin()});
			REQUIRE(c->authenticate({"k", "AA==", "p"}, *signer));
			const auto r1 = c->cancel_order("o1");
			REQUIRE(r1);
			REQUIRE(r1->canceled == std::vector<std::string>{"o1"});
			REQUIRE(r1->not_canceled_reasons.at("o2") == "already_matched");
			REQUIRE(c->cancel_orders({"o1"}));
			REQUIRE(c->cancel_all());
			REQUIRE(c->cancel_market_orders(polymarket::Bytes32{}, tok));
		}
		{
			LoopbackServer srv(http_response(
				200,
				R"({"data":[{"id":"o1","owner":"k","asset_id":"42","market":"0x1","side":"BUY","price":"0.5","original_size":"10","size_matched":"2","order_type":"GTC","status":"LIVE","created_at":1700000000,"expiration":0}],"next_cursor":"next1"})"));
			auto c = polymarket::clob::Client::create({.base_url = srv.origin()});
			REQUIRE(c->authenticate({"k", "AA==", "p"}, *signer));
			const auto list = c->orders({});
			REQUIRE(list);
			REQUIRE(list->items.size() == 1);
			REQUIRE(list->items.front().remaining_size == polymarket::Decimal("8"));
			REQUIRE(list->has_more());
		}
		{
			LoopbackServer srv(http_response(
				200,
				R"({"data":[{"id":"t1","taker_order_id":"o1","market":"0x1","asset_id":"42","side":"SELL","price":"0.6","size":"5","maker_address":"0x2","status":"CONFIRMED","match_time":1700000000,"transaction_hash":"0xtx"}]})"));
			auto c = polymarket::clob::Client::create({.base_url = srv.origin()});
			REQUIRE(c->authenticate({"k", "AA==", "p"}, *signer));
			const auto tr = c->trades({});
			REQUIRE(tr);
			REQUIRE(tr->items.size() == 1);
			REQUIRE(tr->items.front().status == polymarket::clob::TradeStatus::Confirmed);
		}
		{
			LoopbackServer srv(http_response(
				200,
				R"({"balance":"250.5","allowances":{"0xE111180000d2663C0091e4f400237545B87B996B":"1000.0"}})"));
			auto c = polymarket::clob::Client::create({.base_url = srv.origin() + "/"});
			REQUIRE(c->authenticate({"k", "AA==", "p"}, *signer));
			const auto ba =
				c->balance_allowance({.asset_type = polymarket::clob::AssetType::Conditional,
									  .token_id = tok,
									  .signature_type = {}});
			REQUIRE(ba);
			REQUIRE(ba->balance == polymarket::Decimal("250.5"));
			REQUIRE(ba->allowance == polymarket::Decimal("1000"));
			const RecordedRequest bal_req = srv.last();
			REQUIRE(bal_req.target.starts_with("/balance-allowance?"));
			REQUIRE(bal_req.headers.at("poly_address") == signer->to_checksum());
			const auto expected_sig = polymarket::crypto::generate_l2_signature(
				"AA==", bal_req.headers.at("poly_timestamp"), "GET", "/balance-allowance", "");
			REQUIRE(expected_sig);
			REQUIRE(bal_req.headers.at("poly_signature") == *expected_sig);
			REQUIRE(c->update_balance_allowance({}));
		}
		{
			LoopbackServer srv(http_response(
				200,
				R"([{"id":"n1","type":"fill","message":"filled","created_at":1,"read":false}])"));
			auto c = polymarket::clob::Client::create({.base_url = srv.origin()});
			REQUIRE(c->authenticate({"k", "AA==", "p"}, *signer));
			const auto n = c->notifications();
			REQUIRE(n);
			REQUIRE(n->size() == 1);
			REQUIRE_FALSE(c->delete_notifications({}));
			REQUIRE(c->delete_notifications({"n1"}));
			const RecordedRequest del_req = srv.last();
			REQUIRE(del_req.method == "DELETE");
			REQUIRE(del_req.target == "/notifications");
			REQUIRE(del_req.body == R"({"ids":["n1"]})");
		}
		{
			LoopbackServer srv(
				http_response(200, R"({"success":false,"errorMsg":"INVALID_ORDER_MIN_SIZE"})"));
			auto c = polymarket::clob::Client::create({.base_url = srv.origin()});
			REQUIRE(c->authenticate({"k", "AA==", "p"}, *signer));
			polymarket::clob::SignedOrder ord{};
			ord.signature.v = 27;
			const auto rej = c->post_order(ord);
			REQUIRE_FALSE(rej);
			REQUIRE(rej.error().message().find("INVALID_ORDER_MIN_SIZE") != std::string::npos);
		}
		{
			LoopbackServer srv(http_response(
				200,
				R"([{"success":true,"orderID":"ok-1","status":"live"},{"success":false,"errorMsg":"INSUFFICIENT_BALANCE","orderID":""}])"));
			auto c = polymarket::clob::Client::create({.base_url = srv.origin()});
			REQUIRE(c->authenticate({"k", "AA==", "p"}, *signer));
			polymarket::clob::SignedOrder ord{};
			ord.signature.v = 27;
			const auto batch = c->post_orders({ord, ord});
			REQUIRE(batch);
			REQUIRE(batch->size() == 2);
			REQUIRE(batch->at(0).success);
			REQUIRE(batch->at(0).order_id == "ok-1");
			REQUIRE_FALSE(batch->at(1).success);
			REQUIRE(batch->at(1).error_msg == "INSUFFICIENT_BALANCE");
		}
		{
			LoopbackServer srv(http_response(200, R"({"scoring":true})"));
			auto c = polymarket::clob::Client::create({.base_url = srv.origin()});
			REQUIRE(c->authenticate({"k", "AA==", "p"}, *signer));
			const auto sc = c->is_order_scoring("o1");
			REQUIRE(sc);
			REQUIRE(sc->scoring);
		}
		{
			LoopbackServer srv(http_response(200, R"({"o1":true,"o2":false})"));
			auto c = polymarket::clob::Client::create({.base_url = srv.origin()});
			REQUIRE(c->authenticate({"k", "AA==", "p"}, *signer));
			const auto sc = c->are_orders_scoring({"o1", "o2"});
			REQUIRE(sc);
			REQUIRE(sc->size() == 2);
			REQUIRE(sc->at(0).scoring);
			REQUIRE_FALSE(sc->at(1).scoring);
		}
		{
			LoopbackServer srv(http_response(200, R"({"closed_only":true})"));
			auto c = polymarket::clob::Client::create({.base_url = srv.origin()});
			REQUIRE(c->authenticate({"k", "AA==", "p"}, *signer));
			const auto co = c->closed_only_mode();
			REQUIRE(co);
			REQUIRE(*co);
		}
		{
			LoopbackServer srv(
				http_response(200, R"({"heartbeat_id":"hb-1","timestamp":1700000000})"));
			auto c = polymarket::clob::Client::create({.base_url = srv.origin()});
			REQUIRE(c->authenticate({"k", "AA==", "p"}, *signer));
			const auto hb = c->post_heartbeat("hb-1");
			REQUIRE(hb);
			REQUIRE(hb->heartbeat_id == "hb-1");
		}
		{
			LoopbackServer srv(http_response(200, R"([{"key":"bk-1"}])"));
			auto c = polymarket::clob::Client::create({.base_url = srv.origin()});
			REQUIRE(c->authenticate({"k", "AA==", "p"}, *signer));
			const auto bk = c->builder_api_keys();
			REQUIRE(bk);
			REQUIRE(bk->front().api_key == "bk-1");
			REQUIRE(c->revoke_builder_api_key());
		}
		{
			LoopbackServer srv(http_response(200, R"({"apiKeys":["k1","k2"]})"));
			auto c = polymarket::clob::Client::create({.base_url = srv.origin()});
			REQUIRE(c->authenticate({"k", "AA==", "p"}, *signer));
			const auto ks = c->api_keys();
			REQUIRE(ks);
			REQUIRE(ks->size() == 2);
			REQUIRE(c->delete_api_key());
		}
	}
}
TEST_CASE("Legacy order writes use one attempt and require confirmation", "[http][clob]") {
	LoopbackServer server(http_response(503, "busy"));
	auto client = polymarket::clob::Client::create({.base_url = server.origin()});
	REQUIRE(client);
	REQUIRE(
		client->authenticate({"fixture", "AA==", "fixture"}, polymarket::Address::from_hex("1")));
	polymarket::clob::SignedOrder order{};
	order.signature.v = 27;
	REQUIRE_FALSE(client->post_order(order));
	REQUIRE(server.count() == 1);
	REQUIRE(server.last().method == "POST");
	glz::generic_u64 body;
	REQUIRE_FALSE(glz::read_json(body, server.last().body));
	const std::string signature = body.get_object().at("signature").get<std::string>();
	REQUIRE(signature.starts_with("0x"));
	REQUIRE_FALSE(signature.starts_with("0x0x"));
	REQUIRE(signature.size() == 132);
}

TEST_CASE("CLOB server clocks and geoblock results cannot fabricate defaults", "[http][clob]") {
	LoopbackServer clock(http_response(200, "1700000000"));
	auto client = polymarket::clob::Client::create({.base_url = clock.origin()});
	REQUIRE(client);
	const auto time = client->server_time();
	REQUIRE(time);
	REQUIRE(time->timestamp == 1700000000);
	REQUIRE(clock.last().target == "/time");
	LoopbackServer denied(http_response(200, R"({"blocked":true,"country":"US"})"));
	auto restricted = polymarket::clob::Client::create({.geoblock_url = denied.origin()});
	REQUIRE(restricted);
	const auto result = restricted->check_geoblock();
	REQUIRE(result);
	REQUIRE(result->blocked);
	LoopbackServer invalid(http_response(200, "{}"));
	auto unknown = polymarket::clob::Client::create({.geoblock_url = invalid.origin()});
	REQUIRE(unknown);
	REQUIRE_FALSE(unknown->check_geoblock());
}
TEST_CASE("CLOB configured server time is used for request authentication", "[http][clob]") {
	LoopbackServer server(http_response(200, "1700000000"));
	auto client =
		polymarket::clob::Client::create({.base_url = server.origin(), .use_server_time = true});
	REQUIRE(client);
	REQUIRE(
		client->authenticate({"fixture", "AA==", "fixture"}, polymarket::Address::from_hex("1")));
	polymarket::clob::SignedOrder order{};
	order.signature.v = 27;
	REQUIRE_FALSE(client->post_order(order));
	REQUIRE(server.last().headers.at("poly_timestamp") == "1700000000");
	REQUIRE(server.count() == 2);
}

TEST_CASE("HTTP default header updates case-insensitively and omits form type on empty DELETE",
		  "[http][regression]") {
	LoopbackServer server(http_response(200, "ok"));
	polymarket::http::Client client;
	client.set_default_header("x-token", "old");
	client.set_default_header("X-Token", "new");
	REQUIRE(client.del(server.base_url() + "/item"));
	const RecordedRequest sent = server.last();
	REQUIRE(sent.method == "DELETE");
	REQUIRE(sent.headers.at("x-token") == "new");
	REQUIRE_FALSE(sent.headers.contains("content-type"));

	polymarket::http::Client bad_proxy(
		{.proxy_url = "http://127.0.0.1:8080", .proxy_password = "bad\r\npass"});
	const polymarket::Result<polymarket::http::Response> proxy_res =
		bad_proxy.get(server.base_url());
	REQUIRE_FALSE(proxy_res);
	REQUIRE(proxy_res.error().code() == polymarket::ErrorCode::ValidationError);
}

TEST_CASE("CLOB accepts URL-safe L2 secrets and pre-populates limit_order token_id",
		  "[http][clob][regression]") {
	LoopbackServer server(http_response(200, R"({"apiKeys":[]})"));
	polymarket::Result<polymarket::clob::Client> client =
		polymarket::clob::Client::create({.base_url = server.origin()});
	REQUIRE(client);
	const polymarket::Address signer = polymarket::Address::from_hex("1");
	const std::string url_secret = "-__-7_v__u_7__7v-__-7_v__u_7__7v-__-7_v__u8=";
	REQUIRE(client->authenticate({"api-key", url_secret, "pass"}, signer));
	REQUIRE(client->set_builder_credentials({"b-key", url_secret, "b-pass"}));
	REQUIRE(client->api_keys());
	const RecordedRequest req = server.last();
	REQUIRE(req.headers.at("poly_signature").size() == 44);
	REQUIRE(req.headers.at("poly_signature").ends_with('='));

	const polymarket::uint256_t tok = polymarket::uint256_t::from_uint64(77);
	client->set_tick_size(tok, polymarket::clob::TickSize::Hundredth);
	client->set_neg_risk(tok, false);
	client->set_fee_rate_bps(tok, 0);
	polymarket::Result<polymarket::clob::LimitOrderBuilder> builder = client->limit_order(tok);
	REQUIRE(builder);
	builder->side(polymarket::clob::Side::Buy);
	builder->price(polymarket::Decimal("0.50")).size(polymarket::Decimal("10"));
	const polymarket::Result<polymarket::clob::SignableOrder> built = builder->build();
	REQUIRE(built);
	REQUIRE(built->order.token_id == tok);
}

TEST_CASE("US HTTP client preserves status codes and ErrorCode categories",
		  "[http][us][regression]") {
	for (const int status : {409, 422}) {
		CAPTURE(status);
		LoopbackServer srv(http_response(status, R"({"error":"invalid request"})"));
		polymarket::us::Client c(srv.origin(), srv.origin());
		const polymarket::Result<std::string> res = c.get_health();
		REQUIRE_FALSE(res);
		REQUIRE(res.error().http_status() == status);
		REQUIRE(res.error().code() == polymarket::ErrorCode::BadRequestError);
		REQUIRE_FALSE(polymarket::should_retry(res.error(), {}));
	}
	{
		LoopbackServer srv(http_response(429, R"({"error":"slow down"})"));
		polymarket::us::Client c(srv.origin(), srv.origin());
		const polymarket::Result<std::string> res = c.get_health();
		REQUIRE_FALSE(res);
		REQUIRE(res.error().code() == polymarket::ErrorCode::RateLimitError);
		REQUIRE(res.error().http_status() == 429);
	}
	{
		LoopbackServer srv(http_response(401, R"({"error":"unauthorized"})"));
		polymarket::us::Client c(srv.origin(), srv.origin());
		REQUIRE(c.set_credentials(dummy_credentials()));
		const polymarket::Result<std::string> res = c.get_balance();
		REQUIRE_FALSE(res);
		REQUIRE(res.error().code() == polymarket::ErrorCode::AuthError);
		REQUIRE(res.error().http_status() == 401);
	}
	{
		LoopbackServer srv(http_response(404, R"({"error":"missing"})"));
		polymarket::us::Client c(srv.origin(), srv.origin());
		const polymarket::Result<std::string> res = c.get_market("missing");
		REQUIRE_FALSE(res);
		REQUIRE(res.error().code() == polymarket::ErrorCode::NotFoundError);
		REQUIRE(res.error().http_status() == 404);
	}
}
} // namespace
