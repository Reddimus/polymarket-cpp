/// @file market_data.cpp
/// @brief Example: Fetching public market data from Polymarket CLOB V2, Gamma, and Data API v2

#include <iostream>
#include <polymarket/clob/client.hpp>
#include <polymarket/data/client.hpp>
#include <polymarket/gamma/client.hpp>

int main() {
	using namespace polymarket;
	using namespace polymarket::clob;

	auto client_result = Client::create();
	if (!client_result) {
		std::cerr << "Failed to create client: " << client_result.error().message() << "\n";
		return 1;
	}
	Client& client = *client_result;

	if (const Result<std::uint32_t> ver = client.server_version()) {
		std::cout << "CLOB protocol version: " << *ver << "\n";
	}
	if (const Result<ServerTimeResponse> time = client.server_time()) {
		std::cout << "CLOB server timestamp: " << time->timestamp << "\n";
	}

	gamma::Client gamma;
	gamma::MarketFilter filter;
	filter.active = true;
	filter.limit = 1;
	if (const Result<std::vector<gamma::Market>> mkts = gamma.markets(filter);
		mkts && !mkts->empty()) {
		const gamma::Market& m = mkts->front();
		std::cout << "Top active Gamma market: " << m.question << "\n";
		if (!m.clob_token_ids.empty()) {
			const uint256_t token_id = uint256_t::from_string(m.clob_token_ids.front());
			if (const Result<MidpointResponse> mid = client.midpoint({.token_id = token_id})) {
				std::cout << "  CLOB midpoint: " << mid->mid.to_string() << "\n";
			}
			if (const Result<OrderBookResponse> book =
					client.order_book({.token_id = token_id, .side = {}})) {
				std::cout << "  CLOB book levels: " << book->bids.size() << " bids, "
						  << book->asks.size() << " asks\n";
			}
		}
	}

	data::Client data_client;
	if (const Result<data::HealthStatus> status = data_client.health()) {
		std::cout << "Data API v2 lag: " << status->lag_seconds << "s\n";
	}

	if (const Result<GeoblockResponse> geoblock = client.check_geoblock()) {
		std::cout << "Geoblock status - Blocked: " << (geoblock->blocked ? "yes" : "no")
				  << ", Country: " << geoblock->country_code << "\n";
	}

	std::cout << "Market data example complete.\n";
	return 0;
}
