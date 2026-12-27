#include <iostream>
#include <polymarket/clob/client.hpp>
#include <polymarket/core/types.hpp>
#include <polymarket/crypto/eip712.hpp>
#include <polymarket/crypto/secp256k1.hpp>
#include <polymarket/data/client.hpp>
#include <polymarket/gamma/client.hpp>
#include <polymarket/us/client.hpp>
#include <polymarket/version.hpp>
#include <string_view>

int main(int argc, char**) {
	if (std::string_view(polymarket::version()) != "0.6.1")
		return 1;
	const std::string maximum =
		"115792089237316195423570985008687907853269984665640564039457584007913129639935";
	if (polymarket::uint256_t::from_string(maximum).to_string() != maximum)
		return 2;

	const auto key = polymarket::crypto::PrivateKey::from_hex(std::string(63, '0') + "1");
	if (!key)
		return 5;
	const polymarket::crypto::Keccak256Hash hash{};
	const auto signature = key->sign(hash);
	const auto address = key->address();
	if (!signature || !address)
		return 6;
	const auto recovered = polymarket::crypto::recover_address(hash, *signature);
	if (!recovered || *recovered != *address)
		return 7;

	// Verify CLOB V2/V3 EIP-712 contracts and signing link cleanly.
	polymarket::crypto::OrderV2 order{};
	order.maker = *address;
	order.signer = *address;
	order.token_id = polymarket::uint256_t::from_uint64(1);
	order.maker_amount = polymarket::uint256_t::from_uint64(1'000'000);
	order.taker_amount = polymarket::uint256_t::from_uint64(2'000'000);
	if (!polymarket::crypto::sign_order_v2(*key, order, false, polymarket::crypto::chains::POLYGON,
										   true)) {
		return 8;
	}

	// Verify Gamma, Data, CLOB, and US clients link cleanly offline.
	polymarket::gamma::Client gamma;
	polymarket::data::Client data;
	polymarket::us::Client us_client;
	auto clob_client = polymarket::clob::Client::create();
	if (!clob_client)
		return 9;

	if (argc > 1) {
		polymarket::us::MarketFilter us_filter;
		us_filter.limit = 1;
		const auto us_markets = us_client.get_markets_typed(us_filter);
		if (!us_markets) {
			std::cerr << us_markets.error().message() << '\n';
			return 4;
		}
		polymarket::gamma::MarketFilter gamma_filter;
		gamma_filter.active = true;
		gamma_filter.limit = 1;
		const auto gamma_markets = gamma.markets(gamma_filter);
		if (!gamma_markets) {
			std::cerr << gamma_markets.error().message() << '\n';
			return 10;
		}
		const auto data_health = data.health();
		if (!data_health) {
			std::cerr << data_health.error().message() << '\n';
			return 11;
		}
		const auto clob_ver = clob_client->server_version();
		if (!clob_ver) {
			std::cerr << clob_ver.error().message() << '\n';
			return 12;
		}
		std::cout << "Live read-only probes OK: US markets=" << us_markets->size()
				  << " Gamma markets=" << gamma_markets->size()
				  << " Data lag=" << data_health->lag_seconds << "s"
				  << " CLOB version=" << *clob_ver << '\n';
	}
	return 0;
}
