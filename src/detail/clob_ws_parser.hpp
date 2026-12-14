#pragma once

#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "clob_parsers.hpp"
#include "json.hpp"
#include "polymarket/clob/websocket.hpp"

namespace polymarket::detail {

inline std::optional<clob::WsMessage> parse_clob_ws_message(const glz::generic_u64& j) {
	const std::string ev = str_or_empty(j, "event_type");

	if (ev == "book") {
		const Result<clob::OrderBookResponse> parsed = parse_order_book_node(j);
		if (!parsed)
			throw std::invalid_argument(parsed.error().message());
		if (!find_field(j, "asset_id") || !find_field(j, "asset_id")->is_string())
			throw std::invalid_argument("Invalid token ID field: asset_id");
		clob::BookSnapshot s;
		s.asset_id = parsed->token_id;
		s.timestamp = parsed->timestamp;
		s.hash = parsed->hash;
		s.bids = parsed->bids;
		s.asks = parsed->asks;
		return s;
	}
	if (ev == "tick_size_change") {
		const std::optional<std::string> asset = opt_string(j, "asset_id");
		if (!asset)
			throw std::invalid_argument("Invalid token ID field: asset_id");
		const Result<uint256_t> tid = parse_uint256_text(*asset);
		if (!tid)
			throw std::invalid_argument(tid.error().message());
		const std::string nts = str_or_empty(j, "new_tick_size");
		clob::TickSizeChange t;
		t.asset_id = *tid;
		t.timestamp = opt_i64(j, "timestamp").value_or(0);
		if (nts == "0.1") {
			t.new_tick_size = clob::TickSize::Tenth;
		} else if (nts == "0.01") {
			t.new_tick_size = clob::TickSize::Hundredth;
		} else if (nts == "0.001") {
			t.new_tick_size = clob::TickSize::Thousandth;
		} else if (nts == "0.0001") {
			t.new_tick_size = clob::TickSize::TenThousandth;
		} else {
			throw std::invalid_argument("Unsupported WebSocket tick size: " + nts);
		}
		return t;
	}
	if (ev == "last_trade_price") {
		const std::optional<std::string> asset = opt_string(j, "asset_id");
		if (!asset)
			throw std::invalid_argument("Invalid token ID field: asset_id");
		const Result<uint256_t> tid = parse_uint256_text(*asset);
		if (!tid)
			throw std::invalid_argument(tid.error().message());
		const Result<Decimal> px = req_decimal(j, "price");
		if (!px)
			throw std::invalid_argument(px.error().message());
		clob::LastTradePriceMessage m;
		m.asset_id = *tid;
		m.price = *px;
		m.timestamp = opt_i64(j, "timestamp").value_or(0);
		return m;
	}
	if (ev == "order" || ev == "trade") {
		std::string payload;
		(void)glz::write_json(j, payload);
		return clob::UserEvent{ev, std::move(payload)};
	}
	if (!ev.empty()) {
		std::string payload;
		(void)glz::write_json(j, payload);
		return clob::MarketEvent{ev, std::move(payload)};
	}
	return std::nullopt;
}

} // namespace polymarket::detail
