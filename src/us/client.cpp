#include "../detail/json.hpp"
/// @file us/client.cpp
/// @brief Polymarket US API client implementation
///
/// Implements the docs.polymarket.us auth scheme verified 2026-05-02:
/// - Headers: X-PM-Access-Key, X-PM-Timestamp (unix ms), X-PM-Signature
/// - Canonical signed string: literal `{timestamp}{method}{path}` (no
///   separators, body NOT signed)
/// - Tolerance ±30s
/// - Secret = base64 of 64 bytes (seed||pub); first 32 = Ed25519 seed
///
/// Two hosts: authed (api.polymarket.us) for orders/positions/etc.,
/// public (gateway.polymarket.us) for discovery/books/settlement/candles.

#include <chrono>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <locale>
#include <openssl/crypto.h>
#include <sstream>

#include "polymarket/crypto/ed25519.hpp"
#include "polymarket/crypto/hmac.hpp" // base64_encode/decode helpers
#include "polymarket/http/client.hpp"
#include "polymarket/us/client.hpp"

namespace polymarket::us {

namespace {

/// Build the canonical signing message verbatim per docs.polymarket.us:
///   f"{timestamp}{method}{path}"  — no separators, body excluded.
std::string canonical_message(std::string_view timestamp_ms, std::string_view method,
							  std::string_view path) {
	std::string msg;
	msg.reserve(timestamp_ms.size() + method.size() + path.size());
	msg.append(timestamp_ms);
	msg.append(method);
	msg.append(path);
	return msg;
}

/// Current unix time in milliseconds as a string.
std::string now_unix_ms() {
	const auto now = std::chrono::system_clock::now().time_since_epoch();
	const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
	return std::to_string(ms);
}

/// Append a query parameter to a URL, handling the ?/& separator.
void append_query(std::string& url, std::string_view key, std::string_view value) {
	url += url.find('?') == std::string::npos ? '?' : '&';
	url += key;
	url += '=';
	url += http::url_encode(value);
}

void append_query(std::string& url, std::string_view key, bool value) {
	// Use string_view literals so the inner call resolves to the
	// string_view overload, not back into this bool overload (which
	// would infinite-recurse — `const char*` ranks higher to bool than
	// to string_view per C++ overload resolution, since the
	// pointer→bool conversion is a standard conversion while
	// pointer→string_view requires a user-defined conversion).
	using namespace std::string_view_literals;
	append_query(url, key, value ? "true"sv : "false"sv);
}

void append_query(std::string& url, std::string_view key, int value) {
	append_query(url, key, std::string_view(std::to_string(value)));
}

std::optional<std::string> order_intent_from_side(const std::string& side) {
	if (side == "buy" || side == "buy_long" || side == "ORDER_INTENT_BUY_LONG") {
		return "ORDER_INTENT_BUY_LONG";
	}
	if (side == "sell" || side == "sell_long" || side == "ORDER_INTENT_SELL_LONG") {
		return "ORDER_INTENT_SELL_LONG";
	}
	if (side == "buy_short" || side == "ORDER_INTENT_BUY_SHORT") {
		return "ORDER_INTENT_BUY_SHORT";
	}
	if (side == "sell_short" || side == "ORDER_INTENT_SELL_SHORT") {
		return "ORDER_INTENT_SELL_SHORT";
	}
	return std::nullopt;
}

std::optional<std::string> time_in_force_from_request(const std::optional<std::string>& tif) {
	if (!tif.has_value() || tif->empty() || *tif == "gtc" || *tif == "good_till_cancel" ||
		*tif == "TIME_IN_FORCE_GOOD_TILL_CANCEL") {
		return "TIME_IN_FORCE_GOOD_TILL_CANCEL";
	}
	if (*tif == "ioc" || *tif == "immediate_or_cancel" ||
		*tif == "TIME_IN_FORCE_IMMEDIATE_OR_CANCEL") {
		return "TIME_IN_FORCE_IMMEDIATE_OR_CANCEL";
	}
	if (*tif == "day" || *tif == "TIME_IN_FORCE_DAY")
		return "TIME_IN_FORCE_DAY";
	if (*tif == "gtd" || *tif == "good_till_date" || *tif == "TIME_IN_FORCE_GOOD_TILL_DATE")
		return "TIME_IN_FORCE_GOOD_TILL_DATE";
	if (*tif == "fok" || *tif == "fill_or_kill" || *tif == "TIME_IN_FORCE_FILL_OR_KILL")
		return "TIME_IN_FORCE_FILL_OR_KILL";
	return std::nullopt;
}

Result<std::string> expiration_text(std::int64_t seconds) {
	if (seconds < 0 || seconds > 253402300799LL)
		return std::unexpected(Error::validation("Expiration must fit years 1970..9999"));
	const std::chrono::sys_seconds time{std::chrono::seconds{seconds}};
	const std::chrono::sys_days date = std::chrono::floor<std::chrono::days>(time);
	const std::chrono::year_month_day calendar{date};
	const std::chrono::hh_mm_ss clock{time - date};
	std::ostringstream text;
	text.imbue(std::locale::classic());
	text << std::setfill('0') << std::setw(4) << static_cast<int>(calendar.year()) << '-'
		 << std::setw(2) << static_cast<unsigned>(calendar.month()) << '-' << std::setw(2)
		 << static_cast<unsigned>(calendar.day()) << 'T' << std::setw(2) << clock.hours().count()
		 << ':' << std::setw(2) << clock.minutes().count() << ':' << std::setw(2)
		 << clock.seconds().count() << 'Z';
	return text.str();
}

} // namespace

struct Client::Impl {
	std::string authed_host;
	std::string public_host;
	std::optional<Credentials> credentials;
	std::optional<crypto::Ed25519PrivateKey> signing_key;
	http::Client http_client;

	~Impl() {
		if (credentials && !credentials->secret_key.empty()) {
			OPENSSL_cleanse(credentials->secret_key.data(), credentials->secret_key.size());
		}
	}

	/// Sign the canonical message with the loaded Ed25519 key.
	/// Returns base64(signature).
	Result<std::string> sign(std::string_view message) {
		if (!signing_key.has_value()) {
			return std::unexpected(Error::validation("Polymarket US client missing credentials; "
													 "call set_credentials() first"));
		}
		Result<crypto::Ed25519Signature> sig_result = signing_key->sign(message);
		if (!sig_result.has_value()) {
			return std::unexpected(sig_result.error());
		}
		return crypto::base64_encode(
			std::span<const std::uint8_t>{sig_result->data(), sig_result->size()});
	}

	/// Issue a public (unauthenticated) GET against gateway.polymarket.us.
	Result<std::string> public_get(std::string_view path) {
		std::string url = public_host;
		url += path;
		http::Request req;
		req.method = http::Method::GET;
		req.url = url;
		Result<http::Response> resp = http_client.execute(req);
		if (!resp.has_value()) {
			return std::unexpected(resp.error());
		}
		if (!resp->is_success()) {
			std::ostringstream msg;
			msg << "Polymarket US public GET " << path << " returned HTTP " << resp->status_code
				<< ": " << resp->body;
			return std::unexpected(Error::from_http_status(resp->status_code, msg.str()));
		}
		return resp->body;
	}

	/// Issue an authenticated request. `path` must start with `/`.
	/// `body` is empty for GET / DELETE / no-body POSTs.
	Result<std::string> authed_request(http::Method method, std::string_view path,
									   std::string_view body) {
		if (!credentials.has_value()) {
			return std::unexpected(
				Error::validation("Polymarket US authed call requires credentials; "
								  "call set_credentials() first"));
		}
		const std::string ts = now_unix_ms();
		const std::string method_str = std::string(http::method_to_string(method));
		// The docs spec is to sign only the path component, NOT the query
		// string (query inclusion not documented; we match the worked
		// examples).
		const std::string base_path = [path]() {
			const auto qpos = path.find('?');
			return qpos == std::string_view::npos ? std::string(path)
												  : std::string(path.substr(0, qpos));
		}();
		const std::string msg = canonical_message(ts, method_str, base_path);
		Result<std::string> sig_b64 = sign(msg);
		if (!sig_b64.has_value()) {
			return std::unexpected(sig_b64.error());
		}

		if (!credentials.has_value()) {
			return std::unexpected(Error::auth("Polymarket US credentials not configured"));
		}
		std::string url = authed_host;
		url += path;
		http::Request req;
		req.method = method;
		req.url = url;
		req.header("X-PM-Access-Key", credentials->key_id);
		req.header("X-PM-Timestamp", ts);
		req.header("X-PM-Signature", *sig_b64);
		if (!body.empty()) {
			req.json_content();
			req.set_body(body);
		}

		Result<http::Response> resp = http_client.execute(req);
		if (!resp.has_value()) {
			return std::unexpected(resp.error());
		}
		if (!resp->is_success()) {
			std::ostringstream errmsg;
			errmsg << "Polymarket US authed " << method_str << " " << path << " returned HTTP "
				   << resp->status_code << ": " << resp->body;
			return std::unexpected(Error::from_http_status(resp->status_code, errmsg.str()));
		}
		return resp->body;
	}
};

Client::Client(std::string_view authed_host, std::string_view public_host)
	: impl_(std::make_unique<Impl>()) {
	impl_->authed_host = detail::trim_trailing_slash(authed_host);
	impl_->public_host = detail::trim_trailing_slash(public_host);
}

Client::~Client() = default;
Client::Client(Client&&) noexcept = default;
Client& Client::operator=(Client&&) noexcept = default;

Result<void> Client::set_credentials(Credentials creds) {
	struct SecretGuard {
		std::string& value;
		~SecretGuard() {
			if (!value.empty()) {
				OPENSSL_cleanse(value.data(), value.size());
				value.clear();
			}
		}
	} secret_guard{creds.secret_key};
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	// Decode the base64 secret; expect 64 bytes (seed||pub).
	Result<std::vector<std::uint8_t>> decoded = crypto::base64_decode(creds.secret_key);
	if (!decoded.has_value()) {
		return std::unexpected(decoded.error());
	}
	if (decoded->size() != 64) {
		const std::size_t got = decoded->size();
		OPENSSL_cleanse(decoded->data(), decoded->size());
		std::ostringstream msg;
		msg << "Polymarket US secret must decode to 64 bytes (seed||pub); " << "got " << got
			<< " bytes";
		return std::unexpected(Error::validation(msg.str()));
	}
	// First 32 bytes are the Ed25519 seed per docs.polymarket.us.
	std::array<std::uint8_t, 32> seed{};
	std::memcpy(seed.data(), decoded->data(), 32);
	OPENSSL_cleanse(decoded->data(), decoded->size());
	Result<crypto::Ed25519PrivateKey> key = crypto::Ed25519PrivateKey::from_seed(seed);
	OPENSSL_cleanse(seed.data(), seed.size());
	if (!key.has_value()) {
		return std::unexpected(key.error());
	}
	if (!creds.secret_key.empty()) {
		OPENSSL_cleanse(creds.secret_key.data(), creds.secret_key.size());
		creds.secret_key.clear();
	}
	impl_->signing_key.emplace(std::move(*key));
	impl_->credentials = std::move(creds);
	return {};
}

// ----- Public Endpoints (gateway.polymarket.us) -----

Result<std::string> Client::get_events(const EventFilter& filter) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	std::string path = "/v1/events";
	if (filter.active)
		append_query(path, "active", *filter.active);
	if (filter.limit)
		append_query(path, "limit", *filter.limit);
	if (filter.cursor)
		append_query(path, "cursor", *filter.cursor);
	return impl_->public_get(path);
}

Result<std::string> Client::get_event(std::string_view event_id) {
	if (event_id.empty() || event_id == "." || event_id == "..")
		return std::unexpected(Error::validation("Invalid path identifier"));
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	std::string path = "/v1/events/";
	path.append(http::url_encode(event_id));
	return impl_->public_get(path);
}

Result<std::string> Client::get_markets(const MarketFilter& filter) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	std::string path = "/v1/markets";
	if (filter.event_id)
		append_query(path, "eventId", *filter.event_id);
	if (filter.active)
		append_query(path, "active", *filter.active);
	if (filter.closed)
		append_query(path, "closed", *filter.closed);
	if (filter.tag_id)
		append_query(path, "tagIds", *filter.tag_id);
	if (filter.end_date_min)
		append_query(path, "endDateMin", *filter.end_date_min);
	if (filter.end_date_max)
		append_query(path, "endDateMax", *filter.end_date_max);
	if (filter.limit)
		append_query(path, "limit", *filter.limit);
	if (filter.offset)
		append_query(path, "offset", *filter.offset);
	if (filter.cursor)
		append_query(path, "cursor", *filter.cursor);
	return impl_->public_get(path);
}

Result<std::string> Client::get_market(std::string_view market_id) {
	if (market_id.empty() || market_id == "." || market_id == "..")
		return std::unexpected(Error::validation("Invalid path identifier"));
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	std::string path = "/v1/markets/";
	path.append(http::url_encode(market_id));
	return impl_->public_get(path);
}

Result<std::string> Client::get_orderbook(std::string_view market_id) {
	if (market_id.empty() || market_id == "." || market_id == "..")
		return std::unexpected(Error::validation("Invalid path identifier"));
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	std::string path = "/v1/markets/";
	path.append(http::url_encode(market_id));
	path.append("/book");
	return impl_->public_get(path);
}

Result<std::string> Client::get_series() {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	return impl_->public_get("/v1/series");
}

Result<std::string> Client::get_series_by_ticker(std::string_view ticker) {
	if (ticker.empty() || ticker == "." || ticker == "..")
		return std::unexpected(Error::validation("Invalid path identifier"));
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	std::string path = "/v1/series/";
	path.append(http::url_encode(ticker));
	return impl_->public_get(path);
}

Result<std::string> Client::get_sports() {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	return impl_->public_get("/v1/sports");
}

Result<std::string> Client::get_sport(std::string_view sport_id) {
	if (sport_id.empty() || sport_id == "." || sport_id == "..")
		return std::unexpected(Error::validation("Invalid path identifier"));
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	std::string path = "/v1/sports/";
	path.append(http::url_encode(sport_id));
	return impl_->public_get(path);
}

Result<std::string> Client::search(std::string_view query) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	std::string path = "/v1/search?q=";
	path.append(http::url_encode(query));
	return impl_->public_get(path);
}

// ----- Tags / Settlement / Candles / Health -----

Result<std::string> Client::get_tag_by_slug(std::string_view slug) {
	if (slug.empty() || slug == "." || slug == "..")
		return std::unexpected(Error::validation("Invalid path identifier"));
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	std::string path = "/v2/tags/slug/";
	path.append(http::url_encode(slug));
	return impl_->public_get(path);
}

Result<std::string> Client::get_tags() {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	return impl_->public_get("/v2/tags");
}

Result<std::string> Client::get_settlement(std::string_view market_slug) {
	if (market_slug.empty() || market_slug == "." || market_slug == "..")
		return std::unexpected(Error::validation("Invalid path identifier"));
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	std::string path = "/v1/markets/";
	path.append(http::url_encode(market_slug));
	path.append("/settlement");
	return impl_->public_get(path);
}

Result<std::string> Client::get_candles(const CandleRequest& req) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	// POST /v1beta1/report/trades/stats — verified 2026-05-02 to live
	// on api.polymarket.us (the AUTHED host) and require Ed25519
	// headers, NOT the public gateway. Calling on gateway returns
	// 404; calling on api with no auth returns 401 with "missing
	// required API key headers" in the gRPC body. So this endpoint
	// routes through authed_request — caller must have already
	// invoked set_credentials().
	//
	// Field naming: docs and worked examples both use camelCase
	// (startTimeMs / endTimeMs). Earlier snake_case attempts produced
	// 404; the gateway/api routing was the actual issue, but we
	// standardized on camelCase to match the documented schema.
	glz::generic_u64 body;
	body["symbol"] = req.symbol;
	body["startTimeMs"] = req.start_time_ms;
	body["endTimeMs"] = req.end_time_ms;
	body["interval"] = req.interval;
	std::string serialized;
	if (glz::write_json(body, serialized))
		return std::unexpected(Error::parse("Cannot serialize candles request"));
	return impl_->authed_request(http::Method::POST, "/v1beta1/report/trades/stats", serialized);
}

Result<std::string> Client::get_health() {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	return impl_->public_get("/v1/health");
}

// ----- Authenticated Endpoints (api.polymarket.us) -----

Result<std::string> Client::place_order(const OrderRequest& request) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	// Map caller-side aliases to the docs intent enum. Explicit short
	// intents are required for NO-side market exposure; reject typos so
	// a bad signal cannot silently degrade to a long order.
	const std::optional<std::string> intent = order_intent_from_side(request.side);
	if (!intent.has_value()) {
		return std::unexpected(
			Error::validation("OrderRequest.side must be one of 'buy', 'sell', 'buy_long', "
							  "'sell_long', 'buy_short', 'sell_short', or a supported "
							  "ORDER_INTENT_* value (got: " +
							  request.side + ")"));
	}

	// Map caller-side `type` ("limit"/"market") to the docs enum.
	std::string type_str;
	if (request.type == "limit") {
		type_str = "ORDER_TYPE_LIMIT";
	} else if (request.type == "market") {
		type_str = "ORDER_TYPE_MARKET";
	} else {
		return std::unexpected(Error::validation(
			"OrderRequest.type must be 'limit' or 'market' (got: " + request.type + ")"));
	}

	const std::optional<std::string> time_in_force =
		time_in_force_from_request(request.time_in_force);
	if (!time_in_force.has_value()) {
		return std::unexpected(Error::validation("Unsupported OrderRequest.time_in_force"));
	}

	if (request.market_id.empty() || request.size.raw() <= 0)
		return std::unexpected(
			Error::validation("Order market and positive quantity are required"));
	if ((request.type == "limit" || request.price.raw() != 0) &&
		(request.price.raw() <= 0 || request.price >= Decimal("1")))
		return std::unexpected(
			Error::validation("Order price must be greater than zero and less than one"));
	if (request.client_order_id && !request.client_order_id->empty())
		return std::unexpected(
			Error::validation("client_order_id is unsupported by the current US REST schema"));
	std::string tif = *time_in_force;
	if (request.expiration && (!request.time_in_force || request.time_in_force->empty()))
		tif = "TIME_IN_FORCE_GOOD_TILL_DATE";
	if (request.expiration.has_value() != (tif == "TIME_IN_FORCE_GOOD_TILL_DATE"))
		return std::unexpected(Error::validation(
			"Expiration and good-till-date time_in_force must be supplied together"));
	glz::generic_u64 body;
	body["marketSlug"] = request.market_id;
	body["intent"] = *intent;
	body["type"] = type_str;
	body["tif"] = tif;
	body["quantity"] = request.size.to_double();
	if (request.type == "limit" || request.price.raw() != 0) {
		glz::generic_u64 amount;
		amount["value"] = request.price.to_string();
		amount["currency"] = "USD";
		body["price"] = std::move(amount);
	}
	if (request.post_only)
		body["participateDontInitiate"] = *request.post_only;
	if (request.manual_order_indicator)
		body["manualOrderIndicator"] = *request.manual_order_indicator
										   ? "MANUAL_ORDER_INDICATOR_MANUAL"
										   : "MANUAL_ORDER_INDICATOR_AUTOMATIC";
	if (request.expiration) {
		const Result<std::string> expiration = expiration_text(*request.expiration);
		if (!expiration)
			return std::unexpected(expiration.error());
		body["goodTillTime"] = *expiration;
	}
	std::string serialized;
	if (glz::write_json(body, serialized))
		return std::unexpected(Error::parse("Cannot serialize order request"));
	return impl_->authed_request(http::Method::POST, "/v1/orders", serialized);
}

Result<void> Client::cancel_order(std::string_view order_id) {
	if (order_id.empty() || order_id == "." || order_id == "..")
		return std::unexpected(Error::validation("Invalid path identifier"));
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	std::string path = "/v1/order/";
	path.append(http::url_encode(order_id));
	path.append("/cancel");
	Result<std::string> r = impl_->authed_request(http::Method::POST, path, "");
	if (!r.has_value())
		return std::unexpected(r.error());
	return {};
}

Result<std::string> Client::get_orders(const OrderFilter& filter) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	std::string path = "/v1/orders/open";
	if (filter.market_id)
		append_query(path, "marketSlug", *filter.market_id);
	if (filter.status)
		append_query(path, "status", *filter.status);
	if (filter.limit)
		append_query(path, "limit", *filter.limit);
	if (filter.cursor)
		append_query(path, "cursor", *filter.cursor);
	return impl_->authed_request(http::Method::GET, path, "");
}

Result<std::string> Client::get_order_by_id(std::string_view order_id) {
	if (order_id.empty() || order_id == "." || order_id == "..")
		return std::unexpected(Error::validation("Invalid path identifier"));
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	std::string path = "/v1/order/";
	path.append(http::url_encode(order_id));
	return impl_->authed_request(http::Method::GET, path, "");
}

Result<std::string> Client::get_positions() {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	return impl_->authed_request(http::Method::GET, "/v1/portfolio/positions", "");
}

Result<std::string> Client::get_balance() {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	return impl_->authed_request(http::Method::GET, "/v1/account/balances", "");
}

Result<std::string> Client::get_account() {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	return impl_->authed_request(http::Method::GET, "/v1/account", "");
}

// ----- Typed Response Parsers & Methods -----

namespace {

std::string stringify_scalar(const glz::generic_u64& node, std::string_view key) {
	const glz::generic_u64* v = detail::find_field(node, key);
	if (!v || v->is_null())
		return {};
	if (v->is_string())
		return v->get<std::string>();
	if (v->is_number()) {
		std::string rendered;
		(void)glz::write_json(*v, rendered);
		return rendered;
	}
	return {};
}

MoneyAmount parse_money_node(const glz::generic_u64& node, std::string_view key) {
	MoneyAmount out;
	const glz::generic_u64* field = detail::find_field(node, key);
	if (!field || field->is_null())
		return out;
	if (field->is_object()) {
		out.value = stringify_scalar(*field, "value");
		out.currency = detail::str_or_empty(*field, "currency");
	} else {
		out.value = stringify_scalar(node, key);
		out.currency = "USD";
	}
	return out;
}

Market parse_us_market_node(const glz::generic_u64& node) {
	Market m;
	m.id = stringify_scalar(node, "id");
	m.question = detail::str_or_empty(node, "question");
	m.slug = detail::str_or_empty(node, "slug");
	m.category = detail::str_or_empty(node, "category");
	m.market_type = detail::str_or_empty(node, "marketType");
	m.description = detail::str_or_empty(node, "description");
	m.start_date = detail::str_or_empty(node, "startDate");
	m.end_date = detail::str_or_empty(node, "endDate");
	m.active = detail::opt_bool(node, "active").value_or(false);
	m.closed = detail::opt_bool(node, "closed").value_or(false);
	m.archived = detail::opt_bool(node, "archived").value_or(false);
	m.min_tick_size = detail::opt_double(node, "orderPriceMinTickSize").value_or(0.0);
	if (const glz::generic_u64* sides = detail::find_field(node, "marketSides");
		sides && sides->is_array()) {
		m.market_sides.reserve(sides->get_array().size());
		for (const glz::generic_u64& item : sides->get_array()) {
			if (!item.is_object())
				continue;
			MarketSide s;
			s.id = stringify_scalar(item, "id");
			s.identifier = detail::str_or_empty(item, "identifier");
			s.description = detail::str_or_empty(item, "description");
			s.price = stringify_scalar(item, "price");
			s.is_long = detail::opt_bool(item, "long").value_or(false);
			m.market_sides.push_back(std::move(s));
		}
	}
	return m;
}

Event parse_us_event_node(const glz::generic_u64& node) {
	Event e;
	e.id = stringify_scalar(node, "id");
	e.slug = detail::str_or_empty(node, "slug");
	e.title = detail::str_or_empty(node, "title");
	e.description = detail::str_or_empty(node, "description");
	e.category = detail::str_or_empty(node, "category");
	e.start_date = detail::str_or_empty(node, "startDate");
	e.end_date = detail::str_or_empty(node, "endDate");
	e.active = detail::opt_bool(node, "active").value_or(false);
	e.closed = detail::opt_bool(node, "closed").value_or(false);
	if (const glz::generic_u64* mkts = detail::find_field(node, "markets");
		mkts && mkts->is_array()) {
		e.markets.reserve(mkts->get_array().size());
		for (const glz::generic_u64& item : mkts->get_array()) {
			if (item.is_object())
				e.markets.push_back(parse_us_market_node(item));
		}
	}
	return e;
}

std::vector<OrderBookLevel> parse_us_levels(const glz::generic_u64& node, std::string_view key) {
	std::vector<OrderBookLevel> out;
	const glz::generic_u64* arr = detail::find_field(node, key);
	if (!arr || !arr->is_array())
		return out;
	out.reserve(arr->get_array().size());
	for (const glz::generic_u64& item : arr->get_array()) {
		if (!item.is_object())
			continue;
		OrderBookLevel lvl;
		lvl.price = parse_money_node(item, "px");
		if (lvl.price.value.empty())
			lvl.price = parse_money_node(item, "price");
		lvl.quantity = stringify_scalar(item, "qty");
		if (lvl.quantity.empty())
			lvl.quantity = stringify_scalar(item, "quantity");
		out.push_back(std::move(lvl));
	}
	return out;
}

Order parse_us_order_node(const glz::generic_u64& node) {
	Order o;
	o.id = stringify_scalar(node, "id");
	if (o.id.empty())
		o.id = stringify_scalar(node, "orderId");
	o.market_slug = detail::str_or_empty(node, "marketSlug");
	o.intent = detail::str_or_empty(node, "intent");
	o.type = detail::str_or_empty(node, "type");
	o.status = detail::str_or_empty(node, "status");
	if (o.status.empty())
		o.status = detail::str_or_empty(node, "state");
	o.tif = detail::str_or_empty(node, "tif");
	o.quantity = stringify_scalar(node, "quantity");
	o.filled_quantity = stringify_scalar(node, "filledQuantity");
	if (o.filled_quantity.empty())
		o.filled_quantity = stringify_scalar(node, "cumQuantity");
	o.price = parse_money_node(node, "price");
	o.created_at = detail::str_or_empty(node, "createdAt");
	if (o.created_at.empty())
		o.created_at = detail::str_or_empty(node, "createTime");
	return o;
}

Position parse_us_position_node(const glz::generic_u64& item, std::string_view fallback_slug = {}) {
	Position p;
	p.market_slug = detail::str_or_empty(item, "marketSlug");
	if (p.market_slug.empty())
		p.market_slug = std::string(fallback_slug);
	p.side = detail::str_or_empty(item, "side");
	if (p.side.empty()) {
		if (const glz::generic_u64* meta = detail::find_field(item, "marketMetadata");
			meta && meta->is_object()) {
			p.side = detail::str_or_empty(*meta, "outcome");
		}
	}
	if (p.side.empty()) {
		const std::string pos_id = detail::str_or_empty(item, "positionId");
		if (pos_id.find(":LONG:") != std::string::npos)
			p.side = "LONG";
		else if (pos_id.find(":SHORT:") != std::string::npos)
			p.side = "SHORT";
	}
	p.quantity = stringify_scalar(item, "netPosition");
	if (p.quantity.empty())
		p.quantity = stringify_scalar(item, "quantity");
	p.avg_price = parse_money_node(item, "avgPrice").value;
	if (p.avg_price.empty())
		p.avg_price = parse_money_node(item, "avgPx").value;
	p.current_price = parse_money_node(item, "currentPrice").value;
	p.cash_value = parse_money_node(item, "cashValue").value;
	p.unrealized_pnl = parse_money_node(item, "unrealizedPnl").value;
	return p;
}

const glz::generic_u64* find_array_field(const glz::generic_u64& root,
										 std::initializer_list<std::string_view> keys) {
	if (root.is_array())
		return &root;
	if (!root.is_object())
		return nullptr;
	for (const std::string_view key : keys) {
		if (const glz::generic_u64* arr = detail::find_field(root, key); arr && arr->is_array())
			return arr;
	}
	return nullptr;
}

} // namespace

Result<HealthStatus> Client::get_health_typed() {
	const Result<std::string> raw = get_health();
	if (!raw)
		return std::unexpected(raw.error());
	const Result<glz::generic_u64> root = detail::parse_generic(*raw);
	if (!root)
		return std::unexpected(root.error());
	if (!root->is_object())
		return std::unexpected(Error::parse("US health response must be a JSON object"));
	return HealthStatus{.status = detail::str_or_empty(*root, "status")};
}

Result<std::vector<Market>> Client::get_markets_typed(const MarketFilter& filter) {
	const Result<std::string> raw = get_markets(filter);
	if (!raw)
		return std::unexpected(raw.error());
	const Result<glz::generic_u64> root = detail::parse_generic(*raw);
	if (!root)
		return std::unexpected(root.error());
	const glz::generic_u64* arr = find_array_field(*root, {"markets", "data"});
	if (!arr)
		return std::unexpected(Error::parse("Missing markets array in US response"));
	std::vector<Market> out;
	out.reserve(arr->get_array().size());
	for (const glz::generic_u64& item : arr->get_array()) {
		if (item.is_object())
			out.push_back(parse_us_market_node(item));
	}
	return out;
}

Result<Market> Client::get_market_typed(std::string_view market_id) {
	const Result<std::string> raw = get_market(market_id);
	if (!raw)
		return std::unexpected(raw.error());
	const Result<glz::generic_u64> root = detail::parse_generic(*raw);
	if (!root)
		return std::unexpected(root.error());
	if (!root->is_object())
		return std::unexpected(Error::parse("US market response must be a JSON object"));
	const glz::generic_u64* inner = detail::find_field(*root, "market");
	return parse_us_market_node(inner && inner->is_object() ? *inner : *root);
}

Result<std::vector<Event>> Client::get_events_typed(const EventFilter& filter) {
	const Result<std::string> raw = get_events(filter);
	if (!raw)
		return std::unexpected(raw.error());
	const Result<glz::generic_u64> root = detail::parse_generic(*raw);
	if (!root)
		return std::unexpected(root.error());
	const glz::generic_u64* arr = find_array_field(*root, {"events", "data"});
	if (!arr)
		return std::unexpected(Error::parse("Missing events array in US response"));
	std::vector<Event> out;
	out.reserve(arr->get_array().size());
	for (const glz::generic_u64& item : arr->get_array()) {
		if (item.is_object())
			out.push_back(parse_us_event_node(item));
	}
	return out;
}

Result<Event> Client::get_event_typed(std::string_view event_id) {
	const Result<std::string> raw = get_event(event_id);
	if (!raw)
		return std::unexpected(raw.error());
	const Result<glz::generic_u64> root = detail::parse_generic(*raw);
	if (!root)
		return std::unexpected(root.error());
	if (!root->is_object())
		return std::unexpected(Error::parse("US event response must be a JSON object"));
	const glz::generic_u64* inner = detail::find_field(*root, "event");
	return parse_us_event_node(inner && inner->is_object() ? *inner : *root);
}

Result<OrderBook> Client::get_orderbook_typed(std::string_view market_id) {
	const Result<std::string> raw = get_orderbook(market_id);
	if (!raw)
		return std::unexpected(raw.error());
	const Result<glz::generic_u64> root = detail::parse_generic(*raw);
	if (!root)
		return std::unexpected(root.error());
	if (!root->is_object())
		return std::unexpected(Error::parse("US orderbook response must be a JSON object"));
	const glz::generic_u64* data = detail::find_field(*root, "marketData");
	const glz::generic_u64& body = (data && data->is_object()) ? *data : *root;
	OrderBook book;
	book.market_slug = detail::str_or_empty(body, "marketSlug");
	if (book.market_slug.empty())
		book.market_slug = std::string(market_id);
	book.bids = parse_us_levels(body, "bids");
	book.asks = parse_us_levels(body, "offers");
	if (book.asks.empty())
		book.asks = parse_us_levels(body, "asks");
	return book;
}

Result<std::vector<Balance>> Client::get_balance_typed() {
	const Result<std::string> raw = get_balance();
	if (!raw)
		return std::unexpected(raw.error());
	const Result<glz::generic_u64> root = detail::parse_generic(*raw);
	if (!root)
		return std::unexpected(root.error());

	std::vector<Balance> out;
	if (const glz::generic_u64* arr = find_array_field(*root, {"balances", "data"})) {
		for (const glz::generic_u64& item : arr->get_array()) {
			if (!item.is_object())
				continue;
			Balance b;
			b.currency = detail::str_or_empty(item, "currency");
			b.available = stringify_scalar(item, "buyingPower");
			if (b.available.empty())
				b.available = stringify_scalar(item, "available");
			b.locked = stringify_scalar(item, "locked");
			b.total = stringify_scalar(item, "currentBalance");
			if (b.total.empty())
				b.total = stringify_scalar(item, "total");
			out.push_back(std::move(b));
		}
		return out;
	}
	if (root->is_object()) {
		const bool has_any_field =
			detail::find_field(*root, "currency") || detail::find_field(*root, "buyingPower") ||
			detail::find_field(*root, "available") || detail::find_field(*root, "locked") ||
			detail::find_field(*root, "currentBalance") || detail::find_field(*root, "total");
		if (!has_any_field)
			return std::unexpected(
				Error::parse("Balance object missing recognized balance fields"));
		Balance b;
		b.currency = detail::str_or_empty(*root, "currency");
		b.available = stringify_scalar(*root, "buyingPower");
		if (b.available.empty())
			b.available = stringify_scalar(*root, "available");
		b.locked = stringify_scalar(*root, "locked");
		b.total = stringify_scalar(*root, "currentBalance");
		if (b.total.empty())
			b.total = stringify_scalar(*root, "total");
		out.push_back(std::move(b));
		return out;
	}
	return std::unexpected(Error::parse("Unexpected US balance JSON shape"));
}

Result<std::vector<Position>> Client::get_positions_typed() {
	const Result<std::string> raw = get_positions();
	if (!raw)
		return std::unexpected(raw.error());
	const Result<glz::generic_u64> root = detail::parse_generic(*raw);
	if (!root)
		return std::unexpected(root.error());

	std::vector<Position> out;
	if (const glz::generic_u64* arr = find_array_field(*root, {"positions", "data"})) {
		out.reserve(arr->get_array().size());
		for (const glz::generic_u64& item : arr->get_array()) {
			if (item.is_object())
				out.push_back(parse_us_position_node(item));
		}
		return out;
	}
	if (const glz::generic_u64* map_pos = detail::find_field(*root, "positions");
		map_pos && map_pos->is_object()) {
		out.reserve(map_pos->get_object().size());
		for (const auto& [slug, item] : map_pos->get_object()) {
			if (item.is_object())
				out.push_back(parse_us_position_node(item, slug));
		}
		return out;
	}
	return std::unexpected(Error::parse("Missing positions collection in US response"));
}

Result<std::vector<Order>> Client::get_orders_typed(const OrderFilter& filter) {
	const Result<std::string> raw = get_orders(filter);
	if (!raw)
		return std::unexpected(raw.error());
	const Result<glz::generic_u64> root = detail::parse_generic(*raw);
	if (!root)
		return std::unexpected(root.error());
	const glz::generic_u64* arr = find_array_field(*root, {"orders", "data"});
	if (!arr)
		return std::unexpected(Error::parse("Missing orders array in US response"));
	std::vector<Order> out;
	out.reserve(arr->get_array().size());
	for (const glz::generic_u64& item : arr->get_array()) {
		if (item.is_object())
			out.push_back(parse_us_order_node(item));
	}
	return out;
}

Result<Order> Client::get_order_by_id_typed(std::string_view order_id) {
	const Result<std::string> raw = get_order_by_id(order_id);
	if (!raw)
		return std::unexpected(raw.error());
	const Result<glz::generic_u64> root = detail::parse_generic(*raw);
	if (!root)
		return std::unexpected(root.error());
	if (!root->is_object())
		return std::unexpected(Error::parse("US order response must be a JSON object"));
	const glz::generic_u64* inner = detail::find_field(*root, "order");
	return parse_us_order_node(inner && inner->is_object() ? *inner : *root);
}

Result<PlaceOrderResponse> Client::place_order_typed(const OrderRequest& request) {
	const Result<std::string> raw = place_order(request);
	if (!raw)
		return std::unexpected(raw.error());
	const Result<glz::generic_u64> root = detail::parse_generic(*raw);
	if (!root)
		return std::unexpected(root.error());
	if (!root->is_object())
		return std::unexpected(Error::parse("US place_order response must be a JSON object"));
	const glz::generic_u64* inner = detail::find_field(*root, "order");
	const glz::generic_u64& obj = (inner && inner->is_object()) ? *inner : *root;
	PlaceOrderResponse out;
	out.order_id = stringify_scalar(obj, "id");
	if (out.order_id.empty())
		out.order_id = stringify_scalar(obj, "orderId");
	out.status = detail::str_or_empty(obj, "status");
	if (out.status.empty())
		out.status = detail::str_or_empty(obj, "state");
	out.market_slug = detail::str_or_empty(obj, "marketSlug");
	out.raw_json = *raw;
	return out;
}

} // namespace polymarket::us
