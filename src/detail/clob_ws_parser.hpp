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
		Result<clob::OrderBookResponse> parsed = parse_order_book_node(j);
		if (!parsed)
			throw std::invalid_argument(parsed.error().message());
		if (!find_field(j, "asset_id") || !find_field(j, "asset_id")->is_string())
			throw std::invalid_argument("Invalid token ID field: asset_id");
		clob::BookSnapshot s;
		s.asset_id = parsed->token_id;
		s.timestamp = parsed->timestamp;
		s.hash = std::move(parsed->hash);
		s.bids = std::move(parsed->bids);
		s.asks = std::move(parsed->asks);
		return s;
	}
	if (ev == "tick_size_change") {
		const std::optional<std::string> asset = opt_string(j, "asset_id");
		if (!asset)
			throw std::invalid_argument("Invalid token ID field: asset_id");
		const Result<uint256_t> tid = parse_uint256_text(*asset);
		if (!tid)
			throw std::invalid_argument(tid.error().message());
		const glz::generic_u64* nts = find_field(j, "new_tick_size");
		const Result<clob::TickSize> tick =
			nts ? parse_tick_size_node(*nts) : std::unexpected(Error::parse("Missing tick"));
		if (!tick)
			throw std::invalid_argument("Unsupported WebSocket tick size: " +
										str_or_empty(j, "new_tick_size"));
		clob::TickSizeChange t;
		t.asset_id = *tid;
		t.timestamp = opt_i64(j, "timestamp").value_or(0);
		t.new_tick_size = *tick;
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
