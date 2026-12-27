/// @file gamma_data_us_test.cpp
/// @brief Loopback HTTP tests for Gamma, Data API v2, and Polymarket US typed clients

#include "polymarket/data/client.hpp"
#include "polymarket/gamma/client.hpp"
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
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {

#ifdef _WIN32
using Socket = SOCKET;
using AddressLength = int;
constexpr Socket kInvalidSocket = INVALID_SOCKET;
constexpr int kShutdownBoth = SD_BOTH;
void close_socket(Socket s) {
	(void)::closesocket(s);
}
void init_sockets() {
	struct Wsa {
		Wsa() {
			WSADATA d{};
			(void)::WSAStartup(MAKEWORD(2, 2), &d);
		}
		~Wsa() { (void)::WSACleanup(); }
	};
	static const Wsa w;
}
#else
using Socket = int;
using AddressLength = socklen_t;
constexpr Socket kInvalidSocket = -1;
constexpr int kShutdownBoth = SHUT_RDWR;
void close_socket(Socket s) {
	(void)::close(s);
}
void init_sockets() {}
#endif

class RouterServer {
public:
	using Handler =
		std::function<std::pair<int, std::string>(const std::string&, const std::string&)>;

	explicit RouterServer(Handler handler) : handler_(std::move(handler)) {
		init_sockets();
		listener_ = ::socket(AF_INET, SOCK_STREAM, 0);
		sockaddr_in addr{};
		addr.sin_family = AF_INET;
		addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		addr.sin_port = 0;
		if (listener_ == kInvalidSocket ||
			::bind(listener_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
			::listen(listener_, 8) != 0) {
			return;
		}
		AddressLength len = sizeof(addr);
		::getsockname(listener_, reinterpret_cast<sockaddr*>(&addr), &len);
		port_ = ntohs(addr.sin_port);
		thread_ = std::thread([this] { serve(); });
	}

	~RouterServer() {
		stopping_ = true;
		if (listener_ != kInvalidSocket) {
			::shutdown(listener_, kShutdownBoth);
			close_socket(listener_);
		}
		if (thread_.joinable())
			thread_.join();
	}

	[[nodiscard]] std::string origin() const { return "http://127.0.0.1:" + std::to_string(port_); }

	[[nodiscard]] std::vector<std::string> targets() const {
		const std::scoped_lock lock(mutex_);
		return targets_;
	}

private:
	void serve() {
		while (!stopping_) {
			const Socket conn = ::accept(listener_, nullptr, nullptr);
			if (conn == kInvalidSocket)
				return;
			handle(conn);
			close_socket(conn);
		}
	}

	void handle(Socket conn) {
		std::string data;
		std::array<char, 4096> buf{};
		std::size_t header_end = std::string::npos;
		while ((header_end = data.find("\r\n\r\n")) == std::string::npos) {
			const auto n = ::recv(conn, buf.data(), static_cast<int>(buf.size()), 0);
			if (n <= 0)
				return;
			data.append(buf.data(), static_cast<std::size_t>(n));
		}
		const std::string line = data.substr(0, data.find("\r\n"));
		const std::size_t sp1 = line.find(' ');
		const std::size_t sp2 = line.rfind(' ');
		const std::string method = line.substr(0, sp1);
		const std::string target = line.substr(sp1 + 1, sp2 - sp1 - 1);
		{
			const std::scoped_lock lock(mutex_);
			targets_.push_back(target);
		}
		const auto [status, body] = handler_(method, target);
		const std::string resp = "HTTP/1.1 " + std::to_string(status) +
								 " OK\r\nContent-Type: application/json\r\nContent-Length: " +
								 std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" +
								 body;
		(void)::send(conn, resp.data(), static_cast<int>(resp.size()), 0);
	}

	Handler handler_;
	Socket listener_{kInvalidSocket};
	std::uint16_t port_{0};
	std::atomic<bool> stopping_{false};
	std::thread thread_;
	mutable std::mutex mutex_;
	std::vector<std::string> targets_;
};

polymarket::us::Credentials fixture_us_creds() {
	std::string encoded(86, 'A');
	encoded.append(2, '=');
	return {"fixture-key", std::move(encoded)};
}

} // namespace

TEST_CASE("Gamma API client decodes typed events, markets, series, tags, sports, and search",
		  "[http][gamma]") {
	RouterServer server([](const std::string&,
						   const std::string& target) -> std::pair<int, std::string> {
		if (target.starts_with("/events/slug/")) {
			return {
				200,
				R"({"id":"2890","ticker":"nba-mavs","slug":"nba-mavs","title":"Mavs vs Grizzlies","active":true,"closed":false,"volume":12500.5,"markets":[{"id":"559651","question":"Mavs win?","conditionId":"0xabc","slug":"mavs-win","active":true,"outcomes":"[\"Yes\",\"No\"]","outcomePrices":"[\"0.6\",\"0.4\"]","clobTokenIds":"[\"101\",\"102\"]","volume":"5000.25"}]})"};
		}
		if (target.starts_with("/events/2890")) {
			return {200,
					R"({"id":"2890","slug":"nba-mavs","title":"Mavs vs Grizzlies","active":true})"};
		}
		if (target.starts_with("/events")) {
			return {
				200,
				R"([{"id":"2890","slug":"nba-mavs","title":"Mavs vs Grizzlies","active":true,"tags":[{"id":"1","label":"NBA","slug":"nba"}]}])"};
		}
		if (target.starts_with("/markets/slug/") || target.starts_with("/markets/559651")) {
			return {
				200,
				R"({"id":"559651","question":"Xi out?","conditionId":"0xa467","slug":"xi-out","active":true,"outcomes":"[\"Yes\",\"No\"]","outcomePrices":"[\"0.01\",\"0.99\"]","clobTokenIds":"[\"323\",\"256\"]","liquidity":"1000.5"})"};
		}
		if (target.starts_with("/markets")) {
			return {
				200,
				R"([{"id":"559651","question":"Xi out?","conditionId":"0xa467","slug":"xi-out","active":true,"outcomes":["Yes","No"],"outcomePrices":["0.01","0.99"],"clobTokenIds":["323","256"]}])"};
		}
		if (target.starts_with("/series")) {
			return {
				200,
				R"([{"id":"1","ticker":"nfl","slug":"nfl","title":"NFL","seriesType":"single","recurrence":"daily","active":true,"closed":false}])"};
		}
		if (target.starts_with("/tags")) {
			return {200, R"([{"id":"10","label":"Politics","slug":"politics","forceShow":true}])"};
		}
		if (target == "/sports") {
			return {
				200,
				R"([{"id":630,"sport":"ufl","name":"UFL","primaryTagId":105925,"series":"12553"}])"};
		}
		if (target.starts_with("/public-search")) {
			return {
				200,
				R"({"events":[{"id":"1","slug":"btc","title":"Bitcoin"}],"tags":[{"id":"2","label":"Crypto","slug":"crypto"}],"pagination":{"hasMore":true,"totalResults":42}})"};
		}
		return {404, R"({"error":"not found"})"};
	});

	polymarket::gamma::Client client(server.origin());

	polymarket::gamma::EventFilter event_filter;
	event_filter.active = true;
	event_filter.limit = 1;
	const auto evs = client.events(event_filter);
	REQUIRE(evs);
	REQUIRE(evs->size() == 1);
	REQUIRE(evs->front().id == "2890");
	REQUIRE(evs->front().tags.size() == 1);

	const auto ev_id = client.event_by_id("2890");
	REQUIRE(ev_id);
	REQUIRE(ev_id->slug == "nba-mavs");

	const auto ev_slug = client.event_by_slug("nba-mavs");
	REQUIRE(ev_slug);
	REQUIRE(ev_slug->markets.size() == 1);
	REQUIRE(ev_slug->markets.front().outcomes == std::vector<std::string>{"Yes", "No"});
	REQUIRE(ev_slug->markets.front().clob_token_ids == std::vector<std::string>{"101", "102"});

	polymarket::gamma::MarketFilter market_filter;
	market_filter.active = true;
	market_filter.limit = 1;
	const auto mkts = client.markets(market_filter);
	REQUIRE(mkts);
	REQUIRE(mkts->size() == 1);
	REQUIRE(mkts->front().condition_id == "0xa467");

	const auto m_id = client.market_by_id("559651");
	REQUIRE(m_id);
	REQUIRE(m_id->liquidity == 1000.5);

	const auto m_slug = client.market_by_slug("xi-out");
	REQUIRE(m_slug);
	REQUIRE(m_slug->clob_token_ids.size() == 2);

	polymarket::gamma::SeriesFilter series_filter;
	series_filter.limit = 1;
	const auto ser = client.series(series_filter);
	REQUIRE(ser);
	REQUIRE(ser->front().ticker == "nfl");

	const auto ser_t = client.series_by_ticker("nfl");
	REQUIRE(ser_t);
	REQUIRE(ser_t->title == "NFL");

	polymarket::gamma::TagFilter tag_filter;
	tag_filter.limit = 1;
	const auto tgs = client.tags(tag_filter);
	REQUIRE(tgs);
	REQUIRE(tgs->front().force_show);

	const auto sps = client.sports();
	REQUIRE(sps);
	REQUIRE(sps->front().sport == "ufl");
	REQUIRE(sps->front().primary_tag_id == 105925);

	const auto search = client.search_typed("bitcoin");
	REQUIRE(search);
	REQUIRE(search->events.size() == 1);
	REQUIRE(search->tags.size() == 1);
	REQUIRE(search->pagination.has_more);
	REQUIRE(search->pagination.total_results == 42);

	// Reject path traversal identifiers before network.
	REQUIRE_FALSE(client.event_by_id(".."));
	REQUIRE_FALSE(client.market_by_slug(""));
	REQUIRE_FALSE(client.search_typed(""));
}

TEST_CASE("Data API v2 client decodes health, positions, activity, trades, holders, value, OI, "
		  "volume, leaderboard",
		  "[http][data]") {
	RouterServer server([](const std::string&,
						   const std::string& target) -> std::pair<int, std::string> {
		if (target == "/v2/status") {
			return {
				200,
				R"({"data":{"computed_at":"2026-12-14T07:00:00Z","age_seconds":5,"serving":{"lag_seconds":2,"worst":"pnl"}}})"};
		}
		if (target.starts_with("/v2/positions") &&
			target.find("status=closed") != std::string::npos) {
			return {
				200,
				R"({"data":[{"proxy_wallet":"0x1","token_id":"99","condition_id":"0xc1","current_size":0.0,"avg_price":0.5,"realized_pnl":12.5}]})"};
		}
		if (target.starts_with("/v2/positions")) {
			return {
				200,
				R"({"data":[{"proxy_wallet":"0x1","token_id":"42","condition_id":"0xc1","current_size":10.0,"avg_price":0.4,"current_price":0.6,"unrealized_pnl":2.0}]})"};
		}
		if (target.starts_with("/v2/activity")) {
			return {
				200,
				R"({"data":[{"proxy_wallet":"0x1","timestamp":1731664609,"condition_id":"0xc1","type":"REDEEM","size":100.0,"usdc_size":100.0,"transaction_hash":"0xtx"}]})"};
		}
		if (target.starts_with("/v2/trades")) {
			return {
				200,
				R"({"data":[{"proxy_wallet":"0x2","side":"BUY","token_id":"42","condition_id":"0xc1","size":5.5,"price":0.33,"timestamp":1797234073,"title":"Match"}]})"};
		}
		if (target.starts_with("/v2/holders")) {
			return {
				200,
				R"({"data":[{"token_id":"42","holders":[{"proxy_wallet":"0x3","amount":500.0,"name":"alice","verified":true}]}]})"};
		}
		if (target.starts_with("/v2/value")) {
			return {200, R"({"data":{"proxy_wallet":"0x1","value":1234.56}})"};
		}
		if (target.starts_with("/v2/oi")) {
			return {200, R"({"data":[{"condition_id":"0xc1","value":4821010.5}]})"};
		}
		if (target.starts_with("/v2/live-volume")) {
			return {
				200,
				R"({"data":{"taker_volume_total":9876.5,"conditions":[{"condition_id":"0xc1","volume":9876.5}]}})"};
		}
		if (target.starts_with("/v2/leaderboard")) {
			return {
				200,
				R"({"data":[{"rank":1,"user_id":"0x8a","pnl":624120.5,"volume":1067122.0,"user_name":"trader1","verified":true}]})"};
		}
		return {404, R"({"error":"not found"})"};
	});

	polymarket::data::Client client(server.origin());

	const auto h = client.health();
	REQUIRE(h);
	REQUIRE(h->age_seconds == 5);
	REQUIRE(h->lag_seconds == 2);
	REQUIRE(h->worst_mechanism == "pnl");

	polymarket::data::PositionsRequest positions;
	positions.user = "0x1";
	positions.limit = 5;
	const auto pos = client.positions(positions);
	REQUIRE(pos);
	REQUIRE(pos->size() == 1);
	REQUIRE(pos->front().current_size == 10.0);

	polymarket::data::ClosedPositionsRequest closed_positions;
	closed_positions.user = "0x1";
	closed_positions.limit = 5;
	const auto closed = client.closed_positions(closed_positions);
	REQUIRE(closed);
	REQUIRE(closed->size() == 1);
	REQUIRE(closed->front().realized_pnl == 12.5);

	polymarket::data::ActivityRequest activity;
	activity.user = "0x1";
	const auto act = client.activity(activity);
	REQUIRE(act);
	REQUIRE(act->front().type == "REDEEM");

	polymarket::data::TradesRequest trades;
	trades.limit = 1;
	const auto tr = client.trades(trades);
	REQUIRE(tr);
	REQUIRE(tr->front().side == "BUY");

	const auto hold = client.holders({.condition = "0xc1", .limit = 1});
	REQUIRE(hold);
	REQUIRE(hold->front().holders.front().name == "alice");

	polymarket::data::ValueRequest value;
	value.user = "0x1";
	const auto val = client.value(value);
	REQUIRE(val);
	REQUIRE(val->value == 1234.56);

	const auto oi = client.open_interest({.condition = "0xc1"});
	REQUIRE(oi);
	REQUIRE(oi->front().value == 4821010.5);

	const auto lv = client.live_volume({.event_id = 2890});
	REQUIRE(lv);
	REQUIRE(lv->total == 9876.5);
	REQUIRE(lv->conditions.size() == 1);

	polymarket::data::LeaderboardRequest leaderboard;
	leaderboard.limit = 1;
	const auto lb = client.leaderboard(leaderboard);
	REQUIRE(lb);
	REQUIRE(lb->front().rank == 1);
	REQUIRE(lb->front().user_name == "trader1");

	// Array-wrapped {"data":[...]} response unwrapping on value().
	RouterServer array_server(
		[](const std::string&, const std::string& target) -> std::pair<int, std::string> {
			if (target.starts_with("/v2/value"))
				return {200, R"({"data":[{"proxy_wallet":"0x1","value":123.45}]})"};
			return {200, "{}"};
		});
	polymarket::data::Client array_client(array_server.origin());
	const auto arr_val = array_client.value(value);
	REQUIRE(arr_val);
	REQUIRE(arr_val->value == 123.45);
	REQUIRE_FALSE(array_client.health());
	REQUIRE_FALSE(array_client.live_volume({.event_id = 1}));

	// Compatibility raw methods also route to /v2/*.
	REQUIRE(client.get_positions("0x1"));
	REQUIRE(client.get_activity("0x1"));
	REQUIRE(client.get_trades());
	REQUIRE(client.get_leaderboard());
}

TEST_CASE("Polymarket US get_markets encodes every filter without recursing",
		  "[http][us][regression]") {
	RouterServer server(
		[](const std::string&, const std::string&) { return std::pair{200, R"({"markets":[]})"}; });
	polymarket::us::Client client(server.origin(), server.origin());

	// Both boolean values used to recurse through the bool overload of append_query.
	polymarket::us::MarketFilter f;
	f.event_id = "evt-1";
	f.active = true;
	f.closed = false;
	f.tag_id = 38;
	f.end_date_min = "2026-05-01T00:00:00Z";
	f.end_date_max = "2026-12-31T00:00:00Z";
	f.limit = 200;
	f.offset = 0;
	f.cursor = "abc";

	const polymarket::Result<std::string> result = client.get_markets(f);
	REQUIRE(result);
	REQUIRE(*result == R"({"markets":[]})");
	REQUIRE(server.targets() ==
			std::vector<std::string>{
				"/v1/markets?eventId=evt-1&active=true&closed=false&tagIds=38"
				"&endDateMin=2026-05-01T00%3A00%3A00Z&endDateMax=2026-12-31T00%3A00%3A00Z"
				"&limit=200&offset=0&cursor=abc"});
}

TEST_CASE("Polymarket US client decodes typed markets, events, orderbook, account, and orders",
		  "[http][us][typed]") {
	RouterServer server([](const std::string& method,
						   const std::string& target) -> std::pair<int, std::string> {
		if (target == "/v1/health")
			return {200, R"({"status":"ok"})"};
		if (target.starts_with("/v1/markets/slug-1/book")) {
			return {
				200,
				R"({"marketData":{"marketSlug":"slug-1","bids":[{"px":{"value":"0.52","currency":"USD"},"qty":"100"}],"asks":[{"px":{"value":"0.54","currency":"USD"},"qty":"50"}]}})"};
		}
		if (target.starts_with("/v1/markets")) {
			return {
				200,
				R"({"markets":[{"id":"1","question":"MLS Champ","slug":"slug-1","category":"sports","active":true,"closed":false,"orderPriceMinTickSize":0.001,"marketSides":[{"id":"1","identifier":"slug-1","description":"Yes","price":"0.52","long":true}]}]})"};
		}
		if (target.starts_with("/v1/events")) {
			return {
				200,
				R"({"events":[{"id":"10","slug":"mls","title":"MLS Cup","active":true,"closed":false}]})"};
		}
		if (target == "/v1/account/balances") {
			return {
				200,
				R"({"balances":[{"currency":"USD","buyingPower":"1000.00","locked":"50.00","currentBalance":"1050.00"}]})"};
		}
		if (target == "/v1/portfolio/positions") {
			return {
				200,
				R"({"positions":[{"marketSlug":"slug-1","side":"LONG","netPosition":"25","avgPrice":{"value":"0.45","currency":"USD"}}]})"};
		}
		if (method == "POST" && target == "/v1/orders") {
			return {200, R"({"order":{"id":"ord-99","status":"OPEN","marketSlug":"slug-1"}})"};
		}
		if (target.starts_with("/v1/orders/open")) {
			return {
				200,
				R"({"orders":[{"id":"ord-99","marketSlug":"slug-1","intent":"ORDER_INTENT_BUY_LONG","type":"ORDER_TYPE_LIMIT","status":"OPEN","tif":"TIME_IN_FORCE_GOOD_TILL_CANCEL","quantity":10,"price":{"value":"0.50","currency":"USD"}}]})"};
		}
		if (target == "/v1/order/ord-99") {
			return {200, R"({"order":{"id":"ord-99","marketSlug":"slug-1","status":"OPEN"}})"};
		}
		return {404, R"({"error":"not found"})"};
	});

	polymarket::us::Client client(server.origin(), server.origin());
	REQUIRE(client.set_credentials(fixture_us_creds()));

	const auto health = client.get_health_typed();
	REQUIRE(health);
	REQUIRE(health->status == "ok");

	polymarket::us::MarketFilter market_filter;
	market_filter.limit = 1;
	const auto markets = client.get_markets_typed(market_filter);
	REQUIRE(markets);
	REQUIRE(markets->size() == 1);
	REQUIRE(markets->front().slug == "slug-1");
	REQUIRE(markets->front().market_sides.size() == 1);

	polymarket::us::EventFilter event_filter;
	event_filter.limit = 1;
	const auto events = client.get_events_typed(event_filter);
	REQUIRE(events);
	REQUIRE(events->front().title == "MLS Cup");

	const auto book = client.get_orderbook_typed("slug-1");
	REQUIRE(book);
	REQUIRE(book->bids.size() == 1);
	REQUIRE(book->bids.front().price.value == "0.52");
	REQUIRE(book->asks.front().quantity == "50");

	const auto account = client.get_account();
	REQUIRE(account);
	REQUIRE(account->contains("\"balances\""));

	const auto bal = client.get_balance_typed();
	REQUIRE(bal);
	REQUIRE(bal->front().available == "1000.00");

	const auto pos = client.get_positions_typed();
	REQUIRE(pos);
	REQUIRE(pos->front().market_slug == "slug-1");
	REQUIRE(pos->front().quantity == "25");

	polymarket::us::OrderRequest req;
	req.market_id = "slug-1";
	req.side = "buy";
	req.type = "limit";
	req.price = polymarket::Decimal("0.50");
	req.size = polymarket::Decimal("10");
	const auto placed = client.place_order_typed(req);
	REQUIRE(placed);
	REQUIRE(placed->order_id == "ord-99");
	REQUIRE(placed->status == "OPEN");

	const auto orders = client.get_orders_typed();
	REQUIRE(orders);
	REQUIRE(orders->front().id == "ord-99");

	const auto one = client.get_order_by_id_typed("ord-99");
	REQUIRE(one);
	REQUIRE(one->status == "OPEN");
}

TEST_CASE("Polymarket US client decodes live gateway offers, position maps, and state fields",
		  "[http][us][typed][live-schema]") {
	RouterServer server([](const std::string& method,
						   const std::string& target) -> std::pair<int, std::string> {
		if (target.starts_with("/v1/markets/slug-live/book")) {
			return {
				200,
				R"({"marketData":{"marketSlug":"slug-live","bids":[{"px":{"value":"0.97","currency":"USD"},"qty":"12"}],"offers":[{"px":{"value":"0.99","currency":"USD"},"qty":"8"}]}})"};
		}
		if (target == "/v1/portfolio/positions") {
			return {
				200,
				R"({"positions":{"slug-live":{"netPosition":"1","avgPx":{"value":"0.9900","currency":"USD"},"currentPrice":{"value":"0.9900","currency":"USD"},"cashValue":{"value":"0.9900","currency":"USD"},"unrealizedPnl":{"value":"0.0000","currency":"USD"},"marketMetadata":{"outcome":"AleVol"}},"slug-id-only":{"positionId":"acct:SHORT:slug-id-only","netPosition":"2","avgPx":{"value":"0.4000","currency":"USD"},"cashValue":{"value":"0.8000","currency":"USD"}}}})"};
		}
		if (method == "POST" && target == "/v1/orders") {
			return {
				200,
				R"({"order":{"orderId":"EAJ260P016TC","state":"ORDER_STATE_FILLED","marketSlug":"slug-live"}})"};
		}
		if (target == "/v1/order/EAJ260P016TC") {
			return {
				200,
				R"({"order":{"id":"EAJ260P016TC","marketSlug":"slug-live","state":"ORDER_STATE_FILLED","quantity":"1","cumQuantity":"1","price":{"value":"0.9900","currency":"USD"},"createTime":"2026-12-14T08:00:00Z"}})"};
		}
		return {404, R"({"error":"not found"})"};
	});

	polymarket::us::Client client(server.origin(), server.origin());
	REQUIRE(client.set_credentials(fixture_us_creds()));

	const auto book = client.get_orderbook_typed("slug-live");
	REQUIRE(book);
	REQUIRE(book->bids.size() == 1);
	REQUIRE(book->asks.size() == 1);
	REQUIRE(book->asks.front().price.value == "0.99");
	REQUIRE(book->asks.front().quantity == "8");

	const auto pos = client.get_positions_typed();
	REQUIRE(pos);
	REQUIRE(pos->size() == 2);
	const polymarket::us::Position* first = nullptr;
	const polymarket::us::Position* second = nullptr;
	for (const polymarket::us::Position& entry : *pos) {
		if (entry.market_slug == "slug-live")
			first = &entry;
		else if (entry.market_slug == "slug-id-only")
			second = &entry;
	}
	REQUIRE(first != nullptr);
	REQUIRE(first->side == "AleVol");
	REQUIRE(first->avg_price == "0.9900");
	REQUIRE(first->current_price == "0.9900");
	REQUIRE(first->cash_value == "0.9900");
	REQUIRE(first->unrealized_pnl == "0.0000");

	REQUIRE(second != nullptr);
	REQUIRE(second->side == "SHORT");
	REQUIRE(second->avg_price == "0.4000");
	REQUIRE(second->current_price.empty());
	REQUIRE(second->cash_value == "0.8000");

	// Empty object balance response must be rejected rather than fabricating empty strings.
	RouterServer empty_bal(
		[](const std::string&, const std::string&) -> std::pair<int, std::string> {
			return {200, "{}"};
		});
	polymarket::us::Client empty_client(empty_bal.origin(), empty_bal.origin());
	REQUIRE(empty_client.set_credentials(fixture_us_creds()));
	REQUIRE_FALSE(empty_client.get_balance_typed());

	polymarket::us::OrderRequest req;
	req.market_id = "slug-live";
	req.side = "buy";
	req.type = "limit";
	req.price = polymarket::Decimal("0.99");
	req.size = polymarket::Decimal("1");
	const auto placed = client.place_order_typed(req);
	REQUIRE(placed);
	REQUIRE(placed->order_id == "EAJ260P016TC");
	REQUIRE(placed->status == "ORDER_STATE_FILLED");

	const auto one = client.get_order_by_id_typed("EAJ260P016TC");
	REQUIRE(one);
	REQUIRE(one->status == "ORDER_STATE_FILLED");
	REQUIRE(one->filled_quantity == "1");
	REQUIRE(one->created_at == "2026-12-14T08:00:00Z");
}
