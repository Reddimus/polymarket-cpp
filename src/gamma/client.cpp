/// @file gamma/client.cpp
/// @brief Gamma API HTTP client and Glaze response decoders

#include "polymarket/gamma/client.hpp"

#include <string>
#include <utility>
#include <vector>

#include "../detail/json.hpp"
#include "polymarket/http/client.hpp"

namespace polymarket::gamma {

namespace {

std::string trim_trailing_slash(std::string_view url) {
	while (!url.empty() && url.back() == '/')
		url.remove_suffix(1);
	return std::string(url);
}

std::vector<std::string> parse_string_list(const glz::generic_u64& node, std::string_view key) {
	std::vector<std::string> out;
	const glz::generic_u64* field = detail::find_field(node, key);
	if (!field || field->is_null())
		return out;
	if (field->is_array()) {
		for (const glz::generic_u64& item : field->get_array()) {
			if (item.is_string())
				out.push_back(item.get<std::string>());
		}
		return out;
	}
	if (field->is_string()) {
		const Result<glz::generic_u64> nested = detail::parse_generic(field->get<std::string>());
		if (nested && nested->is_array()) {
			for (const glz::generic_u64& item : nested->get_array()) {
				if (item.is_string())
					out.push_back(item.get<std::string>());
			}
		}
	}
	return out;
}

Tag parse_tag_node(const glz::generic_u64& node) {
	Tag t;
	t.id = detail::str_or_empty(node, "id");
	if (t.id.empty()) {
		if (const std::optional<std::int64_t> num = detail::opt_i64(node, "id"))
			t.id = std::to_string(*num);
	}
	t.label = detail::str_or_empty(node, "label");
	t.slug = detail::str_or_empty(node, "slug");
	t.force_show = detail::opt_bool(node, "forceShow").value_or(false);
	return t;
}

Result<Market> parse_market_node(const glz::generic_u64& node) {
	if (!node.is_object())
		return std::unexpected(Error::parse("Gamma market must be a JSON object"));
	Market m;
	m.id = detail::str_or_empty(node, "id");
	if (m.id.empty()) {
		if (const std::optional<std::int64_t> num = detail::opt_i64(node, "id"))
			m.id = std::to_string(*num);
	}
	m.question = detail::str_or_empty(node, "question");
	m.condition_id = detail::str_or_empty(node, "conditionId");
	m.slug = detail::str_or_empty(node, "slug");
	m.description = detail::str_or_empty(node, "description");
	m.start_date = detail::str_or_empty(node, "startDate");
	m.end_date = detail::str_or_empty(node, "endDate");
	m.image = detail::str_or_empty(node, "image");
	m.icon = detail::str_or_empty(node, "icon");
	m.active = detail::opt_bool(node, "active").value_or(false);
	m.closed = detail::opt_bool(node, "closed").value_or(false);
	m.archived = detail::opt_bool(node, "archived").value_or(false);
	m.neg_risk = detail::opt_bool(node, "negRisk").value_or(false);
	m.enable_order_book = detail::opt_bool(node, "enableOrderBook").value_or(false);
	m.volume = detail::opt_double(node, "volumeNum")
				   .or_else([&] { return detail::opt_double(node, "volume"); })
				   .value_or(0.0);
	m.liquidity = detail::opt_double(node, "liquidityNum")
					  .or_else([&] { return detail::opt_double(node, "liquidity"); })
					  .value_or(0.0);
	m.outcomes = parse_string_list(node, "outcomes");
	m.outcome_prices = parse_string_list(node, "outcomePrices");
	m.clob_token_ids = parse_string_list(node, "clobTokenIds");
	return m;
}

Result<Event> parse_event_node(const glz::generic_u64& node) {
	if (!node.is_object())
		return std::unexpected(Error::parse("Gamma event must be a JSON object"));
	Event e;
	e.id = detail::str_or_empty(node, "id");
	e.ticker = detail::str_or_empty(node, "ticker");
	e.slug = detail::str_or_empty(node, "slug");
	e.title = detail::str_or_empty(node, "title");
	e.description = detail::str_or_empty(node, "description");
	e.start_date = detail::str_or_empty(node, "startDate");
	e.end_date = detail::str_or_empty(node, "endDate");
	e.image = detail::str_or_empty(node, "image");
	e.active = detail::opt_bool(node, "active").value_or(false);
	e.closed = detail::opt_bool(node, "closed").value_or(false);
	e.archived = detail::opt_bool(node, "archived").value_or(false);
	e.neg_risk = detail::opt_bool(node, "negRisk").value_or(false);
	e.volume = detail::opt_double(node, "volume").value_or(0.0);
	e.liquidity = detail::opt_double(node, "liquidity").value_or(0.0);
	if (const glz::generic_u64* mkts = detail::find_field(node, "markets");
		mkts && mkts->is_array()) {
		e.markets.reserve(mkts->get_array().size());
		for (const glz::generic_u64& item : mkts->get_array()) {
			Result<Market> parsed = parse_market_node(item);
			if (!parsed)
				return std::unexpected(parsed.error());
			e.markets.push_back(std::move(*parsed));
		}
	}
	if (const glz::generic_u64* tags = detail::find_field(node, "tags"); tags && tags->is_array()) {
		e.tags.reserve(tags->get_array().size());
		for (const glz::generic_u64& item : tags->get_array()) {
			if (item.is_object())
				e.tags.push_back(parse_tag_node(item));
		}
	}
	return e;
}

Result<Series> parse_series_node(const glz::generic_u64& node) {
	if (!node.is_object())
		return std::unexpected(Error::parse("Gamma series must be a JSON object"));
	Series s;
	s.id = detail::str_or_empty(node, "id");
	s.ticker = detail::str_or_empty(node, "ticker");
	s.slug = detail::str_or_empty(node, "slug");
	s.title = detail::str_or_empty(node, "title");
	s.series_type = detail::str_or_empty(node, "seriesType");
	s.recurrence = detail::str_or_empty(node, "recurrence");
	s.active = detail::opt_bool(node, "active").value_or(false);
	s.closed = detail::opt_bool(node, "closed").value_or(false);
	s.volume = detail::opt_double(node, "volume").value_or(0.0);
	s.liquidity = detail::opt_double(node, "liquidity").value_or(0.0);
	return s;
}

Result<Sport> parse_sport_node(const glz::generic_u64& node) {
	if (!node.is_object())
		return std::unexpected(Error::parse("Gamma sport must be a JSON object"));
	Sport sp;
	sp.id = detail::opt_i64(node, "id").value_or(0);
	sp.sport = detail::str_or_empty(node, "sport");
	sp.name = detail::str_or_empty(node, "name");
	sp.image = detail::str_or_empty(node, "image");
	sp.resolution = detail::str_or_empty(node, "resolution");
	sp.ordering = detail::str_or_empty(node, "ordering");
	sp.tags = detail::str_or_empty(node, "tags");
	sp.primary_tag_id = detail::opt_i64(node, "primaryTagId").value_or(0);
	sp.series = detail::str_or_empty(node, "series");
	return sp;
}

} // namespace

struct Client::Impl {
	std::string base_url;
	http::Client http_client;

	Result<std::string> get_raw(std::string_view path_and_query) {
		const Result<http::Response> resp = http_client.get(base_url + std::string(path_and_query));
		if (!resp)
			return std::unexpected(resp.error());
		if (!resp->is_success())
			return std::unexpected(Error::from_http_status(resp->status_code, resp->body));
		return resp->body;
	}

	Result<glz::generic_u64> get_json(std::string_view path_and_query) {
		const Result<std::string> raw = get_raw(path_and_query);
		if (!raw)
			return std::unexpected(raw.error());
		return detail::parse_generic(*raw);
	}
};

Client::Client(std::string_view base_url) : impl_(std::make_unique<Impl>()) {
	impl_->base_url = trim_trailing_slash(base_url);
}

Client::~Client() = default;
Client::Client(Client&&) noexcept = default;
Client& Client::operator=(Client&&) noexcept = default;

// =========================================================================
// Raw JSON Methods
// =========================================================================

Result<std::string> Client::get_events(const EventFilter& filter) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	http::QueryBuilder query;
	if (filter.slug)
		query.add("slug", *filter.slug);
	if (filter.active)
		query.add("active", *filter.active ? "true" : "false");
	if (filter.closed)
		query.add("closed", *filter.closed ? "true" : "false");
	if (filter.tag)
		query.add("tag_slug", *filter.tag);
	if (filter.limit)
		query.add("limit", static_cast<std::int64_t>(*filter.limit));
	if (filter.offset)
		query.add("offset", static_cast<std::int64_t>(*filter.offset));
	if (filter.cursor)
		query.add("cursor", *filter.cursor);
	if (filter.order)
		query.add("order", *filter.order);
	if (filter.ascending)
		query.add("ascending", *filter.ascending ? "true" : "false");
	return impl_->get_raw("/events" + query.build());
}

Result<std::string> Client::get_event(std::string_view event_id) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (!detail::valid_path_segment(event_id))
		return std::unexpected(Error::validation("Invalid event ID"));
	return impl_->get_raw("/events/" + http::url_encode(event_id));
}

Result<std::string> Client::get_event_by_slug(std::string_view slug) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (!detail::valid_path_segment(slug))
		return std::unexpected(Error::validation("Invalid event slug"));
	return impl_->get_raw("/events/slug/" + http::url_encode(slug));
}

Result<std::string> Client::get_markets(const MarketFilter& filter) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	http::QueryBuilder query;
	if (filter.event_id)
		query.add("event_id", *filter.event_id);
	if (filter.active)
		query.add("active", *filter.active ? "true" : "false");
	if (filter.closed)
		query.add("closed", *filter.closed ? "true" : "false");
	if (filter.slug)
		query.add("slug", *filter.slug);
	if (filter.condition_id)
		query.add("condition_ids", *filter.condition_id);
	if (filter.limit)
		query.add("limit", static_cast<std::int64_t>(*filter.limit));
	if (filter.offset)
		query.add("offset", static_cast<std::int64_t>(*filter.offset));
	if (filter.cursor)
		query.add("cursor", *filter.cursor);
	return impl_->get_raw("/markets" + query.build());
}

Result<std::string> Client::get_market(std::string_view market_id) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (!detail::valid_path_segment(market_id))
		return std::unexpected(Error::validation("Invalid market ID"));
	return impl_->get_raw("/markets/" + http::url_encode(market_id));
}

Result<std::string> Client::get_market_by_slug(std::string_view slug) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (!detail::valid_path_segment(slug))
		return std::unexpected(Error::validation("Invalid market slug"));
	return impl_->get_raw("/markets/slug/" + http::url_encode(slug));
}

Result<std::string> Client::get_series(const SeriesFilter& filter) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	http::QueryBuilder query;
	if (filter.ticker)
		query.add("ticker", *filter.ticker);
	if (filter.limit)
		query.add("limit", static_cast<std::int64_t>(*filter.limit));
	if (filter.offset)
		query.add("offset", static_cast<std::int64_t>(*filter.offset));
	return impl_->get_raw("/series" + query.build());
}

Result<std::string> Client::get_series_by_ticker(std::string_view ticker) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (ticker.empty())
		return std::unexpected(Error::validation("Series ticker is required"));
	http::QueryBuilder query;
	query.add("ticker", ticker);
	return impl_->get_raw("/series" + query.build());
}

Result<std::string> Client::get_tags(const TagFilter& filter) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	http::QueryBuilder query;
	if (filter.limit)
		query.add("limit", static_cast<std::int64_t>(*filter.limit));
	if (filter.offset)
		query.add("offset", static_cast<std::int64_t>(*filter.offset));
	return impl_->get_raw("/tags" + query.build());
}

Result<std::string> Client::get_sports() {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	return impl_->get_raw("/sports");
}

Result<std::string> Client::search(std::string_view query_text) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (query_text.empty())
		return std::unexpected(Error::validation("Search query is required"));
	http::QueryBuilder query;
	query.add("q", query_text);
	return impl_->get_raw("/public-search" + query.build());
}

// =========================================================================
// Typed Methods
// =========================================================================

Result<std::vector<Event>> Client::events(const EventFilter& filter) {
	const Result<std::string> raw = get_events(filter);
	if (!raw)
		return std::unexpected(raw.error());
	const Result<glz::generic_u64> root = detail::parse_generic(*raw);
	if (!root)
		return std::unexpected(root.error());
	if (!root->is_array())
		return std::unexpected(Error::parse("Gamma events response must be a JSON array"));
	std::vector<Event> out;
	out.reserve(root->get_array().size());
	for (const glz::generic_u64& entry : root->get_array()) {
		Result<Event> parsed = parse_event_node(entry);
		if (!parsed)
			return std::unexpected(parsed.error());
		out.push_back(std::move(*parsed));
	}
	return out;
}

Result<Event> Client::event_by_id(std::string_view event_id) {
	const Result<std::string> raw = get_event(event_id);
	if (!raw)
		return std::unexpected(raw.error());
	const Result<glz::generic_u64> root = detail::parse_generic(*raw);
	if (!root)
		return std::unexpected(root.error());
	return parse_event_node(*root);
}

Result<Event> Client::event_by_slug(std::string_view slug) {
	const Result<std::string> raw = get_event_by_slug(slug);
	if (!raw)
		return std::unexpected(raw.error());
	const Result<glz::generic_u64> root = detail::parse_generic(*raw);
	if (!root)
		return std::unexpected(root.error());
	return parse_event_node(*root);
}

Result<std::vector<Market>> Client::markets(const MarketFilter& filter) {
	const Result<std::string> raw = get_markets(filter);
	if (!raw)
		return std::unexpected(raw.error());
	const Result<glz::generic_u64> root = detail::parse_generic(*raw);
	if (!root)
		return std::unexpected(root.error());
	if (!root->is_array())
		return std::unexpected(Error::parse("Gamma markets response must be a JSON array"));
	std::vector<Market> out;
	out.reserve(root->get_array().size());
	for (const glz::generic_u64& entry : root->get_array()) {
		Result<Market> parsed = parse_market_node(entry);
		if (!parsed)
			return std::unexpected(parsed.error());
		out.push_back(std::move(*parsed));
	}
	return out;
}

Result<Market> Client::market_by_id(std::string_view market_id) {
	const Result<std::string> raw = get_market(market_id);
	if (!raw)
		return std::unexpected(raw.error());
	const Result<glz::generic_u64> root = detail::parse_generic(*raw);
	if (!root)
		return std::unexpected(root.error());
	return parse_market_node(*root);
}

Result<Market> Client::market_by_slug(std::string_view slug) {
	const Result<std::string> raw = get_market_by_slug(slug);
	if (!raw)
		return std::unexpected(raw.error());
	const Result<glz::generic_u64> root = detail::parse_generic(*raw);
	if (!root)
		return std::unexpected(root.error());
	return parse_market_node(*root);
}

Result<std::vector<Series>> Client::series(const SeriesFilter& filter) {
	const Result<std::string> raw = get_series(filter);
	if (!raw)
		return std::unexpected(raw.error());
	const Result<glz::generic_u64> root = detail::parse_generic(*raw);
	if (!root)
		return std::unexpected(root.error());
	if (!root->is_array())
		return std::unexpected(Error::parse("Gamma series response must be a JSON array"));
	std::vector<Series> out;
	out.reserve(root->get_array().size());
	for (const glz::generic_u64& entry : root->get_array()) {
		Result<Series> parsed = parse_series_node(entry);
		if (!parsed)
			return std::unexpected(parsed.error());
		out.push_back(std::move(*parsed));
	}
	return out;
}

Result<Series> Client::series_by_ticker(std::string_view ticker) {
	const Result<std::string> raw = get_series_by_ticker(ticker);
	if (!raw)
		return std::unexpected(raw.error());
	const Result<glz::generic_u64> root = detail::parse_generic(*raw);
	if (!root)
		return std::unexpected(root.error());
	if (root->is_object())
		return parse_series_node(*root);
	if (root->is_array() && !root->get_array().empty()) {
		for (const glz::generic_u64& entry : root->get_array()) {
			if (detail::str_or_empty(entry, "ticker") == ticker)
				return parse_series_node(entry);
		}
		return parse_series_node(root->get_array().front());
	}
	return std::unexpected(Error::not_found("No series found for ticker: " + std::string(ticker)));
}

Result<std::vector<Tag>> Client::tags(const TagFilter& filter) {
	const Result<std::string> raw = get_tags(filter);
	if (!raw)
		return std::unexpected(raw.error());
	const Result<glz::generic_u64> root = detail::parse_generic(*raw);
	if (!root)
		return std::unexpected(root.error());
	if (!root->is_array())
		return std::unexpected(Error::parse("Gamma tags response must be a JSON array"));
	std::vector<Tag> out;
	out.reserve(root->get_array().size());
	for (const glz::generic_u64& entry : root->get_array()) {
		if (!entry.is_object())
			return std::unexpected(Error::parse("Gamma tag item must be a JSON object"));
		out.push_back(parse_tag_node(entry));
	}
	return out;
}

Result<std::vector<Sport>> Client::sports() {
	const Result<std::string> raw = get_sports();
	if (!raw)
		return std::unexpected(raw.error());
	const Result<glz::generic_u64> root = detail::parse_generic(*raw);
	if (!root)
		return std::unexpected(root.error());
	if (!root->is_array())
		return std::unexpected(Error::parse("Gamma sports response must be a JSON array"));
	std::vector<Sport> out;
	out.reserve(root->get_array().size());
	for (const glz::generic_u64& entry : root->get_array()) {
		Result<Sport> parsed = parse_sport_node(entry);
		if (!parsed)
			return std::unexpected(parsed.error());
		out.push_back(std::move(*parsed));
	}
	return out;
}

Result<SearchResults> Client::search_typed(const SearchRequest& request) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (request.query.empty())
		return std::unexpected(Error::validation("Search query is required"));
	http::QueryBuilder query;
	query.add("q", request.query);
	if (request.limit_per_type)
		query.add("limit_per_type", static_cast<std::int64_t>(*request.limit_per_type));
	if (request.page)
		query.add("page", static_cast<std::int64_t>(*request.page));
	if (request.keep_closed_markets)
		query.add("keep_closed_markets", *request.keep_closed_markets ? "true" : "false");

	const Result<glz::generic_u64> root = impl_->get_json("/public-search" + query.build());
	if (!root)
		return std::unexpected(root.error());
	if (!root->is_object())
		return std::unexpected(Error::parse("Gamma search response must be a JSON object"));

	SearchResults results;
	if (const glz::generic_u64* evs = detail::find_field(*root, "events"); evs && evs->is_array()) {
		results.events.reserve(evs->get_array().size());
		for (const glz::generic_u64& entry : evs->get_array()) {
			Result<Event> parsed = parse_event_node(entry);
			if (!parsed)
				return std::unexpected(parsed.error());
			results.events.push_back(std::move(*parsed));
		}
	}
	if (const glz::generic_u64* tgs = detail::find_field(*root, "tags"); tgs && tgs->is_array()) {
		results.tags.reserve(tgs->get_array().size());
		for (const glz::generic_u64& entry : tgs->get_array()) {
			if (entry.is_object())
				results.tags.push_back(parse_tag_node(entry));
		}
	}
	if (const glz::generic_u64* pag = detail::find_field(*root, "pagination");
		pag && pag->is_object()) {
		results.pagination.has_more = detail::opt_bool(*pag, "hasMore").value_or(false);
		results.pagination.total_results = detail::opt_i64(*pag, "totalResults").value_or(0);
	}
	return results;
}

} // namespace polymarket::gamma
