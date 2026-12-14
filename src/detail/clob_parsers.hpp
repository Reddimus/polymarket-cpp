#pragma once

#include <algorithm>
#include <cctype>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "json.hpp"
#include "polymarket/clob/types.hpp"
#include "polymarket/core/pagination.hpp"

namespace polymarket::detail {

inline std::string to_upper_ascii(std::string_view text) {
	std::string out(text);
	for (char& c : out)
		c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
	return out;
}

inline Result<clob::TickSize> parse_tick_size_node(const glz::generic_u64& value) {
	std::string text;
	if (value.is_string()) {
		text = value.get<std::string>();
	} else if (value.is_number()) {
		const double n = value.as_number();
		if (n == 0.1)
			text = "0.1";
		else if (n == 0.01)
			text = "0.01";
		else if (n == 0.001)
			text = "0.001";
		else if (n == 0.0001)
			text = "0.0001";
	}
	if (text == "0.1")
		return clob::TickSize::Tenth;
	if (text == "0.01")
		return clob::TickSize::Hundredth;
	if (text == "0.001")
		return clob::TickSize::Thousandth;
	if (text == "0.0001")
		return clob::TickSize::TenThousandth;
	return std::unexpected(Error::parse("Missing or invalid tick size"));
}

inline clob::Side parse_side_text(std::string_view text) {
	return to_upper_ascii(text) == "SELL" ? clob::Side::Sell : clob::Side::Buy;
}

inline clob::OrderType parse_order_type_text(std::string_view text) {
	const std::string upper = to_upper_ascii(text);
	if (upper == "FOK")
		return clob::OrderType::FOK;
	if (upper == "GTD")
		return clob::OrderType::GTD;
	if (upper == "FAK")
		return clob::OrderType::FAK;
	return clob::OrderType::GTC;
}

inline clob::OrderStatus parse_order_status_text(std::string_view text) {
	const std::string upper = to_upper_ascii(text);
	if (upper == "MATCHED")
		return clob::OrderStatus::Matched;
	if (upper == "CANCELED" || upper == "CANCELLED")
		return clob::OrderStatus::Canceled;
	if (upper == "DELAYED")
		return clob::OrderStatus::Delayed;
	if (upper == "UNMATCHED")
		return clob::OrderStatus::Unmatched;
	return clob::OrderStatus::Live;
}

inline clob::TradeStatus parse_trade_status_text(std::string_view text) {
	const std::string upper = to_upper_ascii(text);
	if (upper == "MINED")
		return clob::TradeStatus::Mined;
	if (upper == "CONFIRMED")
		return clob::TradeStatus::Confirmed;
	if (upper == "RETRYING")
		return clob::TradeStatus::Retrying;
	if (upper == "FAILED")
		return clob::TradeStatus::Failed;
	return clob::TradeStatus::Matched;
}

inline Result<std::vector<clob::OrderBookLevel>> parse_book_levels(const glz::generic_u64& node,
																   std::string_view key) {
	std::vector<clob::OrderBookLevel> out;
	const glz::generic_u64* arr = find_field(node, key);
	if (!arr || arr->is_null())
		return out;
	if (!arr->is_array())
		return std::unexpected(Error::parse("Expected array for " + std::string(key)));
	out.reserve(arr->get_array().size());
	for (const glz::generic_u64& item : arr->get_array()) {
		const Result<Decimal> px = req_decimal(item, "price");
		if (!px)
			return std::unexpected(px.error());
		const Result<Decimal> sz = req_decimal(item, "size");
		if (!sz)
			return std::unexpected(sz.error());
		out.push_back(clob::OrderBookLevel{.price = *px, .size = *sz});
	}
	return out;
}

inline Result<clob::OrderBookResponse> parse_order_book_node(const glz::generic_u64& node,
															 uint256_t fallback_token = {}) {
	if (!node.is_object())
		return std::unexpected(Error::parse("Orderbook response must be a JSON object"));
	clob::OrderBookResponse book;
	book.token_id = fallback_token;
	if (const std::optional<std::string> asset = opt_string(node, "asset_id")) {
		const Result<uint256_t> id = parse_uint256_text(*asset);
		if (!id)
			return std::unexpected(id.error());
		book.token_id = *id;
	}
	Result<std::vector<clob::OrderBookLevel>> bids = parse_book_levels(node, "bids");
	if (!bids)
		return std::unexpected(bids.error());
	Result<std::vector<clob::OrderBookLevel>> asks = parse_book_levels(node, "asks");
	if (!asks)
		return std::unexpected(asks.error());
	book.bids = std::move(*bids);
	book.asks = std::move(*asks);
	book.timestamp = opt_i64(node, "timestamp").value_or(0);
	book.hash = str_or_empty(node, "hash");
	book.market = str_or_empty(node, "market");
	if (const glz::generic_u64* min_sz = find_field(node, "min_order_size");
		min_sz && !min_sz->is_null()) {
		if (const Result<Decimal> v = parse_decimal(*min_sz, "min_order_size"))
			book.min_order_size = *v;
	}
	book.neg_risk = opt_bool(node, "neg_risk");
	if (const glz::generic_u64* ltp = find_field(node, "last_trade_price");
		ltp && !ltp->is_null()) {
		if (const Result<Decimal> v = parse_decimal(*ltp, "last_trade_price"))
			book.last_trade_price = *v;
	}
	return book;
}

inline Result<clob::OrderBookResponse> parse_order_book_json(std::string_view body,
															 uint256_t fallback_token = {}) {
	const Result<glz::generic_u64> root = parse_generic(body);
	if (!root)
		return std::unexpected(root.error());
	return parse_order_book_node(*root, fallback_token);
}

inline Result<clob::PriceHistoryResponse> parse_price_history_json(std::string_view body,
																   uint256_t token_id = {}) {
	const Result<glz::generic_u64> root = parse_generic(body);
	if (!root)
		return std::unexpected(root.error());
	if (!root->is_object())
		return std::unexpected(Error::parse("Price history response must be a JSON object"));
	const glz::generic_u64* arr = find_field(*root, "history");
	if (!arr)
		arr = find_field(*root, "data");
	if (!arr || !arr->is_array())
		return std::unexpected(Error::parse("Missing history/data array in price history"));

	clob::PriceHistoryResponse out;
	out.token_id = token_id;
	out.history.reserve(arr->get_array().size());
	for (const glz::generic_u64& pt : arr->get_array()) {
		const std::optional<std::int64_t> ts =
			opt_i64(pt, "t").or_else([&] { return opt_i64(pt, "timestamp"); });
		const glz::generic_u64* px_node = find_field(pt, "p");
		if (!px_node)
			px_node = find_field(pt, "price");
		if (!ts || !px_node)
			return std::unexpected(Error::parse("Malformed price history point"));
		const Result<Decimal> px = parse_decimal(*px_node, "price");
		if (!px)
			return std::unexpected(px.error());
		out.history.push_back(clob::PriceHistoryPoint{.timestamp = *ts, .price = *px});
	}
	return out;
}

inline Result<clob::OpenOrderResponse> parse_open_order_node(const glz::generic_u64& node) {
	if (!node.is_object())
		return std::unexpected(Error::parse("Order item must be a JSON object"));
	const std::optional<std::string> id = opt_string(node, "id");
	if (!id || id->empty())
		return std::unexpected(Error::parse("Missing order id"));
	clob::OpenOrderResponse out;
	out.id = *id;
	out.owner = str_or_empty(node, "owner");
	out.market = str_or_empty(node, "market");
	if (const std::optional<std::string> asset = opt_string(node, "asset_id")) {
		const Result<uint256_t> tid = parse_uint256_text(*asset);
		if (!tid)
			return std::unexpected(tid.error());
		out.token_id = *tid;
	}
	out.side = parse_side_text(str_or_empty(node, "side"));
	out.price = decimal_or_zero(node, "price");
	out.original_size = decimal_or_zero(node, "original_size");
	out.size_matched = decimal_or_zero(node, "size_matched");
	if (out.original_size.raw() < 0 || out.size_matched.raw() < 0)
		return std::unexpected(Error::parse("Order sizes must be non-negative"));
	out.remaining_size = out.original_size >= out.size_matched
							 ? (out.original_size - out.size_matched)
							 : Decimal::ZERO;
	out.order_type = parse_order_type_text(str_or_empty(node, "order_type"));
	out.status = parse_order_status_text(str_or_empty(node, "status"));
	out.created_at = opt_i64(node, "created_at").value_or(0);
	out.expiration = opt_i64(node, "expiration").value_or(0);
	out.post_only = opt_bool(node, "post_only");
	return out;
}

inline Result<clob::TradeResponse> parse_trade_node(const glz::generic_u64& node) {
	if (!node.is_object())
		return std::unexpected(Error::parse("Trade item must be a JSON object"));
	const std::optional<std::string> id = opt_string(node, "id");
	if (!id || id->empty())
		return std::unexpected(Error::parse("Missing trade id"));
	clob::TradeResponse out;
	out.id = *id;
	out.taker_order_id = str_or_empty(node, "taker_order_id");
	out.market = str_or_empty(node, "market");
	if (const std::optional<std::string> asset = opt_string(node, "asset_id")) {
		const Result<uint256_t> tid = parse_uint256_text(*asset);
		if (!tid)
			return std::unexpected(tid.error());
		out.token_id = *tid;
	}
	out.side = parse_side_text(str_or_empty(node, "side"));
	out.price = decimal_or_zero(node, "price");
	out.size = decimal_or_zero(node, "size");
	out.maker_address = str_or_empty(node, "maker_address");
	out.status = parse_trade_status_text(str_or_empty(node, "status"));
	out.match_time = opt_i64(node, "match_time").value_or(0);
	if (const std::optional<std::string> tx = opt_string(node, "transaction_hash");
		tx && !tx->empty()) {
		out.transaction_hash = *tx;
	}
	return out;
}

inline Result<clob::MarketResponse> parse_market_node(const glz::generic_u64& node) {
	if (!node.is_object())
		return std::unexpected(Error::parse("Market item must be a JSON object"));
	clob::MarketResponse m;
	m.condition_id = str_or_empty(node, "condition_id");
	m.question = str_or_empty(node, "question");
	m.description = str_or_empty(node, "description");
	m.market_slug = str_or_empty(node, "market_slug");
	m.active = opt_bool(node, "active").value_or(false);
	m.closed = opt_bool(node, "closed").value_or(false);
	m.neg_risk = opt_bool(node, "neg_risk").value_or(false);
	if (const glz::generic_u64* ts = find_field(node, "minimum_tick_size")) {
		if (const Result<clob::TickSize> parsed = parse_tick_size_node(*ts))
			m.minimum_tick_size = *parsed;
	}
	m.minimum_order_size = decimal_or_zero(node, "minimum_order_size");
	m.end_date_iso = opt_i64(node, "end_date_iso").value_or(0);
	m.icon = str_or_empty(node, "icon");
	if (const glz::generic_u64* tokens = find_field(node, "tokens");
		tokens && tokens->is_array() && !tokens->get_array().empty()) {
		if (const std::optional<std::string> tid =
				opt_string(tokens->get_array().front(), "token_id")) {
			if (const Result<uint256_t> id = parse_uint256_text(*tid))
				m.token_id = *id;
		}
	}
	return m;
}

inline Result<clob::CancelOrdersResponse> parse_cancel_response_json(std::string_view body) {
	const Result<glz::generic_u64> root = parse_generic(body);
	if (!root)
		return std::unexpected(root.error());
	if (!root->is_object())
		return std::unexpected(Error::parse("Cancel response must be a JSON object"));
	const glz::generic_u64* canceled = find_field(*root, "canceled");
	const glz::generic_u64* not_canceled = find_field(*root, "not_canceled");
	if (!canceled && !not_canceled)
		return std::unexpected(Error::parse("Missing canceled/not_canceled fields"));

	clob::CancelOrdersResponse out;
	if (canceled && canceled->is_array()) {
		for (const glz::generic_u64& el : canceled->get_array()) {
			if (el.is_string())
				out.canceled.push_back(el.get<std::string>());
		}
	}
	if (not_canceled && not_canceled->is_object()) {
		for (const auto& [k, v] : not_canceled->get_object()) {
			out.not_canceled.push_back(k);
			if (v.is_string())
				out.not_canceled_reasons[k] = v.get<std::string>();
		}
	} else if (not_canceled && not_canceled->is_array()) {
		for (const glz::generic_u64& el : not_canceled->get_array()) {
			if (el.is_string())
				out.not_canceled.push_back(el.get<std::string>());
		}
	}
	return out;
}

inline Result<clob::PostOrderResponse> parse_post_order_node(const glz::generic_u64& node) {
	if (!node.is_object())
		return std::unexpected(Error::parse("Post order response must be a JSON object"));
	const std::optional<bool> success = opt_bool(node, "success");
	const std::optional<std::string> order_id = opt_string(node, "orderID");
	const std::optional<std::string> err_msg = opt_string(node, "errorMsg");
	if (!success)
		return std::unexpected(Error::parse("Order response does not confirm acceptance"));
	if (!*success) {
		clob::PostOrderResponse rejected;
		rejected.order_id = order_id.value_or("");
		rejected.success = false;
		rejected.error_msg = err_msg;
		rejected.status = str_or_empty(node, "status");
		return rejected;
	}
	if (!order_id || order_id->empty())
		return std::unexpected(Error::parse("Order response does not confirm acceptance"));
	clob::PostOrderResponse out;
	out.order_id = *order_id;
	out.success = true;
	out.error_msg = err_msg;
	out.status = str_or_empty(node, "status");
	if (const glz::generic_u64* hashes = find_field(node, "transactionsHashes");
		hashes && hashes->is_array()) {
		for (const glz::generic_u64& h : hashes->get_array()) {
			if (h.is_string())
				out.transaction_hashes.push_back(h.get<std::string>());
		}
	}
	if (const std::optional<std::string> single_tx = opt_string(node, "transactionHash");
		single_tx && !single_tx->empty()) {
		out.transaction_hash = *single_tx;
	} else if (!out.transaction_hashes.empty()) {
		out.transaction_hash = out.transaction_hashes.front();
	}
	if (const glz::generic_u64* trades = find_field(node, "tradeIDs");
		trades && trades->is_array()) {
		for (const glz::generic_u64& t : trades->get_array()) {
			if (t.is_string())
				out.trade_ids.push_back(t.get<std::string>());
		}
	}
	return out;
}

} // namespace polymarket::detail
