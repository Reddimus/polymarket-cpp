/// @file order_placement.cpp
/// @brief Example: Building and preparing a CLOB V2 / Exchange V3 order (offline build demo)
///
/// Demonstrates configuring credentials and constructing a CLOB V2 SignableOrderV2
/// without posting live orders. For regulated US trading, see `examples/us_smoke.cpp`.

#include <cstdlib>
#include <iostream>
#include <polymarket/clob/client.hpp>
#include <polymarket/crypto/secp256k1.hpp>

int main() {
	using namespace polymarket;
	using namespace polymarket::clob;
	using namespace polymarket::crypto;

	const char* api_key = std::getenv("POLYMARKET_API_KEY");
	const char* api_secret = std::getenv("POLYMARKET_API_SECRET");
	const char* api_passphrase = std::getenv("POLYMARKET_PASSPHRASE");
	const char* signer_address = std::getenv("POLYMARKET_ADDRESS");

	if (!api_key || !api_secret || !api_passphrase || !signer_address) {
		std::cerr << "Set environment variables: POLYMARKET_API_KEY, "
					 "POLYMARKET_API_SECRET, "
				  << "POLYMARKET_PASSPHRASE, POLYMARKET_ADDRESS\n";
		return 1;
	}

	Result<Client> client_result = Client::create();
	if (!client_result) {
		std::cerr << "Failed to create client\n";
		return 1;
	}
	Client& client = *client_result;

	ApiKeyCredentials creds{
		.api_key = api_key, .api_secret = api_secret, .api_passphrase = api_passphrase};
	const Address signer = Address::from_hex(signer_address);
	const Result<void> auth = client.authenticate(creds, signer);
	if (!auth) {
		std::cerr << "Authentication failed: " << auth.error().message() << "\n";
		return 1;
	}

	const uint256_t token_id =
		uint256_t::from_hex("0x123456789abcdef123456789abcdef123456789abcdef123456789abcdef1234");
	client.set_tick_size(token_id, TickSize::Hundredth);
	client.set_neg_risk(token_id, false);

	Result<LimitOrderBuilder> builder_result = client.limit_order_v2(token_id);
	if (!builder_result) {
		std::cerr << "Failed to create order builder: " << builder_result.error().message() << "\n";
		return 1;
	}

	LimitOrderBuilder& builder = *builder_result;
	builder.side(Side::Buy).defer_exec(true);
	builder.price(Decimal("0.50")).size(Decimal("10"));

	const Result<SignableOrderV2> order = builder.build_v2();
	if (!order) {
		std::cerr << "Failed to build order: " << order.error().message() << "\n";
		return 1;
	}

	std::cout << "CLOB V2 order prepared (protocol v" << static_cast<int>(order->protocol_version)
			  << "); pass a PrivateKey to client.sign_order_v2() before posting.\n";
	return 0;
}
