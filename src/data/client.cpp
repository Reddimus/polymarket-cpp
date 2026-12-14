/// @file data/client.cpp
/// @brief Polymarket Data API v2 HTTP client and Glaze response decoders

#include "polymarket/data/client.hpp"

#include <string>
#include <utility>
#include <vector>

#include "../detail/json.hpp"
#include "polymarket/http/client.hpp"

namespace polymarket::data {

namespace {

std::string normalize_v2_base(std::string_view url) {
	while (!url.empty() && url.back() == '/')
		url.remove_suffix(1);
	std::string out(url);
	if (!out.ends_with("/v2"))
		out += "/v2";
	return out;
}

const glz::generic_u64* unwrap_array(const glz::generic_u64& root) {
	if (root.is_array())
		return &root;
	const glz::generic_u64* data = detail::find_field(root, "data");
	return (data && data->is_array()) ? data : nullptr;
}

const glz::generic_u64* unwrap_object(const glz::generic_u64& root) {
	if (!root.is_object())
		return nullptr;
	if (const glz::generic_u64* data = detail::find_field(root, "data"))
		return data->is_object() ? data : nullptr;
	return &root;
}

const glz::generic_u64* unwrap_first_object(const glz::generic_u64& root) {
	if (const glz::generic_u64* obj = unwrap_object(root))
		return obj;
	if (const glz::generic_u64* arr = unwrap_array(root);
		arr && !arr->get_array().empty() && arr->get_array().front().is_object()) {
		return &arr->get_array().front();
	}
	return nullptr;
}

Position parse_position_node(const glz::generic_u64& node) {
	Position p;
	p.proxy_wallet = detail::str_or_empty(node, "proxy_wallet");
	if (p.proxy_wallet.empty())
		p.proxy_wallet = detail::str_or_empty(node, "proxyWallet");
	p.token_id = detail::str_or_empty(node, "token_id");
	if (p.token_id.empty())
		p.token_id = detail::str_or_empty(node, "asset");
	p.condition_id = detail::str_or_empty(node, "condition_id");
	if (p.condition_id.empty())
		p.condition_id = detail::str_or_empty(node, "conditionId");
	p.current_size = detail::opt_double(node, "current_size")
						 .or_else([&] { return detail::opt_double(node, "size"); })
						 .value_or(0.0);
	p.total_size = detail::opt_double(node, "total_size").value_or(p.current_size);
	p.avg_price = detail::opt_double(node, "avg_price")
					  .or_else([&] { return detail::opt_double(node, "avgPrice"); })
					  .value_or(0.0);
	p.current_price = detail::opt_double(node, "current_price")
						  .or_else([&] { return detail::opt_double(node, "curPrice"); })
						  .value_or(0.0);
	p.current_value = detail::opt_double(node, "current_value")
						  .or_else([&] { return detail::opt_double(node, "currentValue"); })
						  .value_or(0.0);
	p.entry_cost_usdc = detail::opt_double(node, "entry_cost_usdc")
							.or_else([&] { return detail::opt_double(node, "initialValue"); })
							.value_or(0.0);
	p.realized_pnl = detail::opt_double(node, "realized_pnl")
						 .or_else([&] { return detail::opt_double(node, "realizedPnl"); })
						 .value_or(0.0);
	p.unrealized_pnl = detail::opt_double(node, "unrealized_pnl")
						   .or_else([&] { return detail::opt_double(node, "cashPnl"); })
						   .value_or(0.0);
	p.total_pnl = detail::opt_double(node, "total_pnl").value_or(p.realized_pnl + p.unrealized_pnl);
	p.percent_pnl = detail::opt_double(node, "percent_pnl")
						.or_else([&] { return detail::opt_double(node, "percentPnl"); })
						.value_or(0.0);
	p.title = detail::str_or_empty(node, "title");
	p.slug = detail::str_or_empty(node, "slug");
	p.outcome = detail::str_or_empty(node, "outcome");
	return p;
}

Activity parse_activity_node(const glz::generic_u64& node) {
	Activity a;
	a.proxy_wallet = detail::str_or_empty(node, "proxy_wallet");
	if (a.proxy_wallet.empty())
		a.proxy_wallet = detail::str_or_empty(node, "proxyWallet");
	a.timestamp = detail::opt_i64(node, "timestamp").value_or(0);
	a.condition_id = detail::str_or_empty(node, "condition_id");
	if (a.condition_id.empty())
		a.condition_id = detail::str_or_empty(node, "conditionId");
	a.type = detail::str_or_empty(node, "type");
	a.size = detail::opt_double(node, "size").value_or(0.0);
	a.usdc_size = detail::opt_double(node, "usdc_size")
					  .or_else([&] { return detail::opt_double(node, "usdcSize"); })
					  .value_or(0.0);
	a.price = detail::opt_double(node, "price").value_or(0.0);
	a.token_id = detail::str_or_empty(node, "token_id");
	if (a.token_id.empty())
		a.token_id = detail::str_or_empty(node, "asset");
	a.transaction_hash = detail::str_or_empty(node, "transaction_hash");
	if (a.transaction_hash.empty())
		a.transaction_hash = detail::str_or_empty(node, "transactionHash");
	a.side = detail::str_or_empty(node, "side");
	a.title = detail::str_or_empty(node, "title");
	a.slug = detail::str_or_empty(node, "slug");
	return a;
}

Trade parse_trade_node(const glz::generic_u64& node) {
	Trade t;
	t.proxy_wallet = detail::str_or_empty(node, "proxy_wallet");
	if (t.proxy_wallet.empty())
		t.proxy_wallet = detail::str_or_empty(node, "proxyWallet");
	t.side = detail::str_or_empty(node, "side");
	t.token_id = detail::str_or_empty(node, "token_id");
	if (t.token_id.empty())
		t.token_id = detail::str_or_empty(node, "asset");
	t.condition_id = detail::str_or_empty(node, "condition_id");
	if (t.condition_id.empty())
		t.condition_id = detail::str_or_empty(node, "conditionId");
	t.size = detail::opt_double(node, "size").value_or(0.0);
	t.price = detail::opt_double(node, "price").value_or(0.0);
	t.timestamp = detail::opt_i64(node, "timestamp").value_or(0);
	t.title = detail::str_or_empty(node, "title");
	t.slug = detail::str_or_empty(node, "slug");
	t.outcome = detail::str_or_empty(node, "outcome");
	t.transaction_hash = detail::str_or_empty(node, "transaction_hash");
	if (t.transaction_hash.empty())
		t.transaction_hash = detail::str_or_empty(node, "transactionHash");
	return t;
}

TokenHolders parse_token_holders_node(const glz::generic_u64& node) {
	TokenHolders th;
	th.token_id = detail::str_or_empty(node, "token_id");
	if (th.token_id.empty())
		th.token_id = detail::str_or_empty(node, "token");
	if (const glz::generic_u64* arr = detail::find_field(node, "holders"); arr && arr->is_array()) {
		th.holders.reserve(arr->get_array().size());
		for (const glz::generic_u64& item : arr->get_array()) {
			if (!item.is_object())
				continue;
			Holder h;
			h.proxy_wallet = detail::str_or_empty(item, "proxy_wallet");
			if (h.proxy_wallet.empty())
				h.proxy_wallet = detail::str_or_empty(item, "proxyWallet");
			h.token_id = detail::str_or_empty(item, "token_id");
			h.name = detail::str_or_empty(item, "name");
			h.pseudonym = detail::str_or_empty(item, "pseudonym");
			h.amount = detail::opt_double(item, "amount").value_or(0.0);
			h.outcome_index = detail::opt_i64(item, "outcome_index").value_or(0);
			h.verified = detail::opt_bool(item, "verified").value_or(false);
			th.holders.push_back(std::move(h));
		}
	}
	return th;
}

LeaderboardEntry parse_leaderboard_node(const glz::generic_u64& node) {
	LeaderboardEntry e;
	e.rank = detail::opt_i64(node, "rank").value_or(0);
	e.user_id = detail::str_or_empty(node, "user_id");
	if (e.user_id.empty())
		e.user_id = detail::str_or_empty(node, "proxyWallet");
	e.user_name = detail::str_or_empty(node, "user_name");
	if (e.user_name.empty())
		e.user_name = detail::str_or_empty(node, "userName");
	e.x_username = detail::str_or_empty(node, "x_username");
	e.profile_image = detail::str_or_empty(node, "profile_image");
	e.pnl = detail::opt_double(node, "pnl").value_or(0.0);
	e.volume = detail::opt_double(node, "volume")
				   .or_else([&] { return detail::opt_double(node, "vol"); })
				   .value_or(0.0);
	e.verified = detail::opt_bool(node, "verified").value_or(false);
	return e;
}

} // namespace

struct Client::Impl {
	std::string base_url;
	http::Client http_client;

	Result<std::string> get_raw(std::string_view endpoint_and_query) {
		const Result<http::Response> resp =
			http_client.get(base_url + std::string(endpoint_and_query));
		if (!resp)
			return std::unexpected(resp.error());
		if (!resp->is_success())
			return std::unexpected(Error::from_http_status(resp->status_code, resp->body));
		return resp->body;
	}

	Result<glz::generic_u64> get_json(std::string_view endpoint_and_query) {
		const Result<std::string> raw = get_raw(endpoint_and_query);
		if (!raw)
			return std::unexpected(raw.error());
		return detail::parse_generic(*raw);
	}
};

Client::Client(std::string_view base_url) : impl_(std::make_unique<Impl>()) {
	impl_->base_url = normalize_v2_base(base_url);
}

Client::~Client() = default;
Client::Client(Client&&) noexcept = default;
Client& Client::operator=(Client&&) noexcept = default;

// =========================================================================
// Typed Data API v2 Methods
// =========================================================================

Result<HealthStatus> Client::health() {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	const Result<glz::generic_u64> root = impl_->get_json("/status");
	if (!root)
		return std::unexpected(root.error());
	const glz::generic_u64* data = unwrap_object(*root);
	if (!data)
		return std::unexpected(Error::parse("Data status response must be a JSON object"));
	const std::optional<std::string> computed_at = detail::opt_string(*data, "computed_at");
	if (!computed_at || computed_at->empty())
		return std::unexpected(Error::parse("Missing computed_at in status response"));

	HealthStatus status;
	status.computed_at = *computed_at;
	status.age_seconds = detail::opt_i64(*data, "age_seconds").value_or(0);
	if (const glz::generic_u64* serving = detail::find_field(*data, "serving");
		serving && serving->is_object()) {
		status.lag_seconds = detail::opt_i64(*serving, "lag_seconds").value_or(0);
		status.worst_mechanism = detail::str_or_empty(*serving, "worst");
	}
	return status;
}

Result<std::vector<Position>> Client::positions(const PositionsRequest& request) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (request.user.empty())
		return std::unexpected(Error::validation("User address is required"));
	http::QueryBuilder query;
	query.add("user", request.user);
	if (request.condition)
		query.add("condition", *request.condition);
	if (request.limit)
		query.add("limit", static_cast<std::int64_t>(*request.limit));
	if (request.offset)
		query.add("offset", static_cast<std::int64_t>(*request.offset));
	if (request.cursor)
		query.add("cursor", *request.cursor);

	const Result<glz::generic_u64> root = impl_->get_json("/positions" + query.build());
	if (!root)
		return std::unexpected(root.error());
	const glz::generic_u64* arr = unwrap_array(*root);
	if (!arr)
		return std::unexpected(Error::parse("Missing positions data array"));

	std::vector<Position> out;
	out.reserve(arr->get_array().size());
	for (const glz::generic_u64& entry : arr->get_array()) {
		if (entry.is_object())
			out.push_back(parse_position_node(entry));
	}
	return out;
}

Result<std::vector<ClosedPosition>>
Client::closed_positions(const ClosedPositionsRequest& request) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (request.user.empty())
		return std::unexpected(Error::validation("User address is required"));
	http::QueryBuilder query;
	query.add("user", request.user);
	query.add("status", "closed");
	if (request.condition)
		query.add("condition", *request.condition);
	if (request.limit)
		query.add("limit", static_cast<std::int64_t>(*request.limit));
	if (request.offset)
		query.add("offset", static_cast<std::int64_t>(*request.offset));
	if (request.cursor)
		query.add("cursor", *request.cursor);

	const Result<glz::generic_u64> root = impl_->get_json("/positions" + query.build());
	if (!root)
		return std::unexpected(root.error());
	const glz::generic_u64* arr = unwrap_array(*root);
	if (!arr)
		return std::unexpected(Error::parse("Missing closed positions data array"));

	std::vector<ClosedPosition> out;
	out.reserve(arr->get_array().size());
	for (const glz::generic_u64& entry : arr->get_array()) {
		if (entry.is_object())
			out.push_back(parse_position_node(entry));
	}
	return out;
}

Result<std::vector<Activity>> Client::activity(const ActivityRequest& request) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (request.user.empty())
		return std::unexpected(Error::validation("User address is required"));
	http::QueryBuilder query;
	query.add("user", request.user);
	if (request.condition)
		query.add("condition", *request.condition);
	if (request.type)
		query.add("type", *request.type);
	if (request.limit)
		query.add("limit", static_cast<std::int64_t>(*request.limit));
	if (request.cursor)
		query.add("cursor", *request.cursor);

	const Result<glz::generic_u64> root = impl_->get_json("/activity" + query.build());
	if (!root)
		return std::unexpected(root.error());
	const glz::generic_u64* arr = unwrap_array(*root);
	if (!arr)
		return std::unexpected(Error::parse("Missing activity data array"));

	std::vector<Activity> out;
	out.reserve(arr->get_array().size());
	for (const glz::generic_u64& entry : arr->get_array()) {
		if (entry.is_object())
			out.push_back(parse_activity_node(entry));
	}
	return out;
}

Result<std::vector<Trade>> Client::trades(const TradesRequest& request) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	http::QueryBuilder query;
	if (request.user)
		query.add("user", *request.user);
	if (request.condition)
		query.add("condition", *request.condition);
	if (request.side)
		query.add("side", *request.side);
	if (request.limit)
		query.add("limit", static_cast<std::int64_t>(*request.limit));
	if (request.cursor)
		query.add("cursor", *request.cursor);

	const Result<glz::generic_u64> root = impl_->get_json("/trades" + query.build());
	if (!root)
		return std::unexpected(root.error());
	const glz::generic_u64* arr = unwrap_array(*root);
	if (!arr)
		return std::unexpected(Error::parse("Missing trades data array"));

	std::vector<Trade> out;
	out.reserve(arr->get_array().size());
	for (const glz::generic_u64& entry : arr->get_array()) {
		if (entry.is_object())
			out.push_back(parse_trade_node(entry));
	}
	return out;
}

Result<std::vector<TokenHolders>> Client::holders(const HoldersRequest& request) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (request.condition.empty())
		return std::unexpected(Error::validation("Condition ID is required"));
	http::QueryBuilder query;
	query.add("condition", request.condition);
	if (request.limit)
		query.add("limit", static_cast<std::int64_t>(*request.limit));

	const Result<glz::generic_u64> root = impl_->get_json("/holders" + query.build());
	if (!root)
		return std::unexpected(root.error());
	const glz::generic_u64* arr = unwrap_array(*root);
	if (!arr)
		return std::unexpected(Error::parse("Missing holders data array"));

	std::vector<TokenHolders> out;
	out.reserve(arr->get_array().size());
	for (const glz::generic_u64& entry : arr->get_array()) {
		if (entry.is_object())
			out.push_back(parse_token_holders_node(entry));
	}
	return out;
}

Result<UserValue> Client::value(const ValueRequest& request) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (request.user.empty())
		return std::unexpected(Error::validation("User address is required"));
	http::QueryBuilder query;
	query.add("user", request.user);
	if (request.condition)
		query.add("condition", *request.condition);

	const Result<glz::generic_u64> root = impl_->get_json("/value" + query.build());
	if (!root)
		return std::unexpected(root.error());

	const glz::generic_u64* obj = unwrap_first_object(*root);
	if (!obj)
		return std::unexpected(Error::parse("Missing value data object"));
	const std::optional<double> val = detail::opt_double(*obj, "value");
	if (!val)
		return std::unexpected(Error::parse("Missing value field in response"));

	UserValue out;
	out.proxy_wallet = detail::str_or_empty(*obj, "proxy_wallet");
	if (out.proxy_wallet.empty())
		out.proxy_wallet = detail::str_or_empty(*obj, "user");
	out.value = *val;
	return out;
}

Result<std::vector<OpenInterest>> Client::open_interest(const OpenInterestRequest& request) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	http::QueryBuilder query;
	if (request.condition)
		query.add("condition", *request.condition);

	const Result<glz::generic_u64> root = impl_->get_json("/oi" + query.build());
	if (!root)
		return std::unexpected(root.error());
	const glz::generic_u64* arr = unwrap_array(*root);
	if (!arr)
		return std::unexpected(Error::parse("Missing open interest data array"));

	std::vector<OpenInterest> out;
	out.reserve(arr->get_array().size());
	for (const glz::generic_u64& entry : arr->get_array()) {
		if (!entry.is_object())
			continue;
		OpenInterest oi;
		oi.condition_id = detail::str_or_empty(entry, "condition_id");
		if (oi.condition_id.empty())
			oi.condition_id = detail::str_or_empty(entry, "market");
		oi.value = detail::opt_double(entry, "value").value_or(0.0);
		out.push_back(std::move(oi));
	}
	return out;
}

Result<LiveVolume> Client::live_volume(const LiveVolumeRequest& request) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (request.event_id <= 0)
		return std::unexpected(Error::validation("Positive event_id is required"));
	http::QueryBuilder query;
	query.add("id", request.event_id);

	const Result<glz::generic_u64> root = impl_->get_json("/live-volume" + query.build());
	if (!root)
		return std::unexpected(root.error());
	const glz::generic_u64* obj = unwrap_first_object(*root);
	if (!obj)
		return std::unexpected(Error::parse("Missing live-volume data object"));
	const std::optional<double> total = detail::opt_double(*obj, "taker_volume_total").or_else([&] {
		return detail::opt_double(*obj, "total");
	});
	if (!total)
		return std::unexpected(Error::parse("Missing total field in live-volume response"));

	LiveVolume out;
	out.total = *total;
	const glz::generic_u64* conds = detail::find_field(*obj, "conditions");
	if (!conds)
		conds = detail::find_field(*obj, "markets");
	if (conds && conds->is_array()) {
		for (const glz::generic_u64& item : conds->get_array()) {
			if (!item.is_object())
				continue;
			LiveVolumeCondition c;
			c.condition_id = detail::str_or_empty(item, "condition_id");
			if (c.condition_id.empty())
				c.condition_id = detail::str_or_empty(item, "market");
			c.volume = detail::opt_double(item, "volume")
						   .or_else([&] { return detail::opt_double(item, "value"); })
						   .value_or(0.0);
			out.conditions.push_back(std::move(c));
		}
	}
	return out;
}

Result<std::vector<LeaderboardEntry>> Client::leaderboard(const LeaderboardRequest& request) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	http::QueryBuilder query;
	if (request.category)
		query.add("category", *request.category);
	if (request.time_period)
		query.add("timePeriod", *request.time_period);
	if (request.order_by)
		query.add("orderBy", *request.order_by);
	if (request.limit)
		query.add("limit", static_cast<std::int64_t>(*request.limit));
	if (request.offset)
		query.add("offset", static_cast<std::int64_t>(*request.offset));

	const Result<glz::generic_u64> root = impl_->get_json("/leaderboard" + query.build());
	if (!root)
		return std::unexpected(root.error());
	const glz::generic_u64* arr = unwrap_array(*root);
	if (!arr)
		return std::unexpected(Error::parse("Missing leaderboard data array"));

	std::vector<LeaderboardEntry> out;
	out.reserve(arr->get_array().size());
	for (const glz::generic_u64& entry : arr->get_array()) {
		if (entry.is_object())
			out.push_back(parse_leaderboard_node(entry));
	}
	return out;
}

// =========================================================================
// Raw JSON Compatibility Methods
// =========================================================================

Result<std::string> Client::get_positions(std::string_view address) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (address.empty())
		return std::unexpected(Error::validation("Address is required"));
	http::QueryBuilder query;
	query.add("user", address);
	return impl_->get_raw("/positions" + query.build());
}

Result<std::string> Client::get_activity(std::string_view address) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (address.empty())
		return std::unexpected(Error::validation("Address is required"));
	http::QueryBuilder query;
	query.add("user", address);
	return impl_->get_raw("/activity" + query.build());
}

Result<std::string> Client::get_trades(const TradeFilter& filter) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	http::QueryBuilder query;
	if (filter.market)
		query.add("condition", *filter.market);
	if (filter.maker)
		query.add("user", *filter.maker);
	else if (filter.taker)
		query.add("user", *filter.taker);
	if (filter.limit)
		query.add("limit", static_cast<std::int64_t>(*filter.limit));
	if (filter.before)
		query.add("before", *filter.before);
	if (filter.after)
		query.add("after", *filter.after);
	if (filter.cursor)
		query.add("cursor", *filter.cursor);
	return impl_->get_raw("/trades" + query.build());
}

Result<std::string> Client::get_leaderboard() {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	return impl_->get_raw("/leaderboard");
}

} // namespace polymarket::data
