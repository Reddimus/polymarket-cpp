/// @file client.cpp
/// @brief Polymarket CLOB REST client (V1 compatibility + CLOB V2 / Exchange V3)

#include "polymarket/clob/client.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <limits>
#include <map>
#include <openssl/crypto.h>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "../detail/clob_parsers.hpp"
#include "../detail/json.hpp"
#include "polymarket/crypto/eip712.hpp"
#include "polymarket/crypto/hmac.hpp"
#include "polymarket/http/client.hpp"

namespace polymarket::clob {

namespace wire {

// =========================================================================
// Typed Glaze Wire Structs (named namespace required for Glaze reflection)
// =========================================================================

struct OrderV1Wire {
	std::string salt;
	std::string maker;
	std::string signer;
	std::string taker;
	std::string tokenId;
	std::string makerAmount;
	std::string takerAmount;
	std::string expiration;
	std::string nonce;
	std::string feeRateBps;
	std::int64_t side{0};
	std::int64_t signatureType{0};
};

struct PostOrderV1Wire {
	OrderV1Wire order;
	std::string owner;
	std::string signature;
	std::string orderType;
	std::optional<bool> postOnly;
};

struct OrderV2Wire {
	std::uint64_t salt{0};
	std::string maker;
	std::string signer;
	std::string tokenId;
	std::string makerAmount;
	std::string takerAmount;
	std::string side;
	std::string expiration;
	std::uint8_t signatureType{0};
	std::string timestamp;
	std::string metadata;
	std::string builder;
	std::string signature;
};

struct PostOrderV2Wire {
	OrderV2Wire order;
	std::string orderType;
	std::string owner;
	std::optional<bool> postOnly;
	std::optional<bool> deferExec;
};

struct BatchTokenWire {
	std::string token_id{};
	std::optional<std::string> side{};
};

struct CancelOrderWire {
	std::string orderID;
};

struct CancelMarketWire {
	std::optional<std::string> market;
	std::optional<std::string> asset_id;
};

struct HeartbeatWire {
	std::optional<std::string> heartbeat_id;
};

struct VersionResponseWire {
	std::uint32_t version{0};
};

struct BanStatusWire {
	std::optional<bool> closed_only;
};

struct OrderScoringWire {
	std::optional<bool> scoring;
};

struct HeartbeatResponseWire {
	std::optional<std::string> heartbeat_id;
	std::optional<std::int64_t> timestamp;
};

struct DropNotificationsWire {
	std::vector<std::string> ids;
};

} // namespace wire

namespace {

using namespace wire;

constexpr std::string_view kDefaultClobUrl = "https://clob.polymarket.com";
constexpr std::string_view kDefaultDataUrl = "https://data-api.polymarket.com";
constexpr std::string_view kTerminalCursor = "LTE=";

void cleanse_string(std::string& value) noexcept {
	if (!value.empty()) {
		OPENSSL_cleanse(value.data(), value.size());
		value.clear();
	}
}

void cleanse_api_creds(std::optional<ApiKeyCredentials>& creds) noexcept {
	if (!creds)
		return;
	cleanse_string(creds->api_secret);
	cleanse_string(creds->api_passphrase);
	creds.reset();
}

void cleanse_builder_creds(std::optional<BuilderKeyCredentials>& creds) noexcept {
	if (!creds)
		return;
	cleanse_string(creds->api_secret);
	cleanse_string(creds->passphrase);
	creds.reset();
}

bool valid_l2_secret(std::string_view secret) {
	Result<std::vector<std::uint8_t>> decoded = crypto::base64url_decode(secret);
	if (!decoded)
		decoded = crypto::base64_decode(secret);
	if (!decoded)
		return false;
	const bool ok = !decoded->empty();
	OPENSSL_cleanse(decoded->data(), decoded->size());
	return ok;
}

PostOrderV1Wire to_wire_v1(const SignedOrder& order) {
	PostOrderV1Wire wire;
	wire.order.salt = order.order.salt.to_decimal_string();
	wire.order.maker = order.order.maker.to_checksum();
	wire.order.signer = order.order.signer.to_checksum();
	wire.order.taker = order.order.taker.to_checksum();
	wire.order.tokenId = order.order.token_id.to_decimal_string();
	wire.order.makerAmount = order.order.maker_amount.to_decimal_string();
	wire.order.takerAmount = order.order.taker_amount.to_decimal_string();
	wire.order.expiration = order.order.expiration.to_decimal_string();
	wire.order.nonce = order.order.nonce.to_decimal_string();
	wire.order.feeRateBps = order.order.fee_rate_bps.to_decimal_string();
	wire.order.side = static_cast<std::int64_t>(order.order.side);
	wire.order.signatureType = static_cast<std::int64_t>(order.order.signature_type);
	wire.owner = order.owner;
	wire.signature = order.signature.to_hex();
	wire.orderType = to_order_type_string(order.order_type);
	wire.postOnly = order.post_only;
	return wire;
}

Result<PostOrderV2Wire> to_wire_v2(const SignedOrderV2& order) {
	for (std::size_t i = 0; i < 24; ++i) {
		if (order.order.salt.bytes[i] != 0)
			return std::unexpected(Error::validation("OrderV2 salt exceeds 53-bit integer limit"));
	}
	const std::uint64_t salt_u64 = order.order.salt.to_uint64();
	constexpr std::uint64_t kIeee754MaxSafe = (std::uint64_t{1} << 53) - 1;
	if (salt_u64 > kIeee754MaxSafe)
		return std::unexpected(Error::validation("OrderV2 salt exceeds 53-bit integer limit"));

	PostOrderV2Wire wire;
	wire.order.salt = salt_u64;
	wire.order.maker = order.order.maker.to_checksum();
	wire.order.signer = order.order.signer.to_checksum();
	wire.order.tokenId = order.order.token_id.to_decimal_string();
	wire.order.makerAmount = order.order.maker_amount.to_decimal_string();
	wire.order.takerAmount = order.order.taker_amount.to_decimal_string();
	wire.order.side = order.order.side == static_cast<std::uint8_t>(Side::Sell) ? "SELL" : "BUY";
	wire.order.expiration = order.order.expiration.to_decimal_string();
	wire.order.signatureType = order.order.signature_type;
	wire.order.timestamp = order.order.timestamp.to_decimal_string();
	wire.order.metadata = order.order.metadata.to_hex();
	wire.order.builder = order.order.builder.to_hex();
	wire.order.signature = order.signature;
	wire.orderType = to_order_type_string(order.order_type);
	wire.owner = order.owner;
	wire.postOnly = order.post_only;
	wire.deferExec = order.defer_exec;
	return wire;
}

std::string extract_path(std::string_view url) {
	const std::size_t scheme = url.find("://");
	if (scheme != std::string_view::npos) {
		const std::size_t slash = url.find('/', scheme + 3);
		if (slash != std::string_view::npos) {
			const std::size_t query = url.find('?', slash);
			const std::size_t end = query == std::string_view::npos ? url.size() : query;
			return std::string(url.substr(slash, end - slash));
		}
	}
	return "/";
}

std::optional<Cursor> parse_next_cursor(const glz::generic_u64& root) {
	const std::optional<std::string> next = detail::opt_string(root, "next_cursor");
	if (!next || next->empty() || *next == kTerminalCursor)
		return std::nullopt;
	return Cursor::from(*next);
}

std::string asset_type_string(AssetType type) {
	return type == AssetType::Conditional ? "CONDITIONAL" : "COLLATERAL";
}

std::string build_balance_query(const BalanceAllowanceRequest& request,
								SignatureType default_sig_type) {
	http::QueryBuilder query;
	query.add("asset_type", asset_type_string(request.asset_type));
	if (request.token_id)
		query.add("token_id", request.token_id->to_decimal_string());
	query.add("signature_type",
			  static_cast<std::int64_t>(request.signature_type.value_or(default_sig_type)));
	return query.build();
}

Result<std::vector<PostOrderResponse>> parse_post_orders_array(const glz::generic_u64& root) {
	if (!root.is_array())
		return std::unexpected(Error::parse("Batch post_orders response must be a JSON array"));
	std::vector<PostOrderResponse> out;
	out.reserve(root.get_array().size());
	for (const glz::generic_u64& entry : root.get_array()) {
		Result<PostOrderResponse> parsed = detail::parse_post_order_node(entry);
		if (!parsed)
			return std::unexpected(parsed.error());
		out.push_back(std::move(*parsed));
	}
	return out;
}

class Transport {
public:
	explicit Transport(const ClientConfig& config)
		: client_({.default_timeout =
					   std::chrono::milliseconds{
						   std::clamp<std::int64_t>(config.timeout.count(), 1, 86400) * 1000}}),
		  retry_(config.retry_policy), limiter_(config.rate_limit) {}

	Result<http::Response> execute(const http::Request& request) {
		const unsigned attempts =
			request.method == http::Method::GET ? std::max<unsigned>(retry_.max_attempts, 1) : 1;
		for (unsigned attempt = 1;; ++attempt) {
			if (!limiter_.acquire())
				return std::unexpected(Error::rate_limit("Rate limiter wait exceeded"));
			Result<http::Response> result = client_.execute(request);
			const bool retryable =
				result ? should_retry(HttpResponse{.status_code = result->status_code}, retry_)
					   : should_retry(result.error(), retry_);
			if (!retryable || attempt >= attempts)
				return result;
			std::this_thread::sleep_for(
				calculate_retry_delay(static_cast<std::uint8_t>(attempt), retry_));
		}
	}

private:
	http::Client client_;
	RetryPolicy retry_;
	RateLimiter limiter_;
};

} // namespace

struct Client::Impl {
	Transport http;
	ClientConfig config;

	bool authenticated{false};
	bool is_builder_mode{false};
	SignatureType signature_type{SignatureType::EOA};
	std::optional<Address> signer_addr;
	std::optional<Address> funder_addr;
	std::optional<ApiKeyCredentials> api_creds;
	std::optional<BuilderKeyCredentials> builder_creds;

	std::map<std::string, TickSize> tick_size_cache;
	std::map<std::string, bool> neg_risk_cache;
	std::map<std::string, std::uint32_t> fee_rate_cache;

	explicit Impl(ClientConfig cfg) : http(cfg), config(std::move(cfg)) {
		config.base_url = detail::trim_trailing_slash(config.base_url);
		config.data_url = detail::trim_trailing_slash(config.data_url);
		config.geoblock_url = detail::trim_trailing_slash(config.geoblock_url);
	}

	~Impl() {
		cleanse_api_creds(api_creds);
		cleanse_builder_creds(builder_creds);
	}

	Result<std::string> get_timestamp(bool force_server = false) {
		if (!force_server && !config.use_server_time) {
			const auto now = std::chrono::system_clock::now().time_since_epoch();
			return std::to_string(std::chrono::duration_cast<std::chrono::seconds>(now).count());
		}
		http::Request req;
		req.url = config.base_url + "/time";
		const Result<http::Response> response = http.execute(req);
		if (!response)
			return std::unexpected(response.error());
		if (!response->is_success())
			return std::unexpected(Error::from_http_status(response->status_code, response->body));
		const Result<glz::generic_u64> value = detail::parse_generic(response->body);
		if (!value)
			return std::unexpected(Error::parse("Invalid server time"));
		const std::optional<std::int64_t> seconds = detail::parse_i64(*value);
		if (!seconds)
			return std::unexpected(Error::parse("Invalid server time"));
		if (*seconds < 0)
			return std::unexpected(Error::parse("Negative server time"));
		return std::to_string(*seconds);
	}

	Result<void> add_l2_auth(http::Request& req, bool attach_builder = false) {
		if (!authenticated || !api_creds.has_value() || !signer_addr.has_value())
			return std::unexpected(Error::auth("API credentials not available"));
		const ApiKeyCredentials& creds = *api_creds;
		const Result<std::string> clock = get_timestamp();
		if (!clock)
			return std::unexpected(clock.error());
		const std::string& timestamp = *clock;
		const std::string method = std::string(http::method_to_string(req.method));
		const std::string path = extract_path(req.url);

		const Result<std::string> sig =
			crypto::generate_l2_signature(creds.api_secret, timestamp, method, path, req.body);
		if (!sig)
			return std::unexpected(sig.error());

		req.header("POLY_ADDRESS", signer_addr->to_checksum());
		req.header("POLY_API_KEY", creds.api_key);
		req.header("POLY_SIGNATURE", *sig);
		req.header("POLY_TIMESTAMP", timestamp);
		req.header("POLY_PASSPHRASE", creds.api_passphrase);

		if (attach_builder && is_builder_mode && builder_creds) {
			const Result<std::string> bsig = crypto::generate_builder_signature(
				builder_creds->api_secret, timestamp, method, path, req.body);
			if (!bsig)
				return std::unexpected(bsig.error());
			req.header("POLY_BUILDER_API_KEY", builder_creds->api_key);
			req.header("POLY_BUILDER_SIGNATURE", *bsig);
			req.header("POLY_BUILDER_TIMESTAMP", timestamp);
			req.header("POLY_BUILDER_PASSPHRASE", builder_creds->passphrase);
		}
		return {};
	}

	Result<http::Response> send(http::Method method, std::string url, std::string body = {},
								bool authed = false, bool attach_builder = false) {
		http::Request req;
		req.method = method;
		req.url = std::move(url);
		if (!body.empty()) {
			req.body = std::move(body);
			req.json_content();
		}
		struct AuthHeaderGuard {
			std::map<std::string, std::string>& headers;
			bool active;
			~AuthHeaderGuard() noexcept {
				if (!active) {
					return;
				}
				for (auto& [key, val] : headers) {
					(void)key;
					if (!val.empty()) {
						OPENSSL_cleanse(val.data(), val.size());
						val.clear();
					}
				}
			}
		} auth_guard{req.headers, authed};
		if (authed) {
			const Result<void> auth = add_l2_auth(req, attach_builder);
			if (!auth)
				return std::unexpected(auth.error());
		}
		Result<http::Response> resp = http.execute(req);
		if (!resp)
			return std::unexpected(resp.error());
		if (!resp->is_success())
			return std::unexpected(Error::from_http_status(resp->status_code, resp->body));
		return resp;
	}

	Result<glz::generic_u64> send_json(http::Method method, std::string url, std::string body = {},
									   bool authed = false, bool attach_builder = false) {
		const Result<http::Response> resp =
			send(method, std::move(url), std::move(body), authed, attach_builder);
		if (!resp)
			return std::unexpected(resp.error());
		return detail::parse_generic(resp->body);
	}

	template <class ResponseT>
	Result<ResponseT> send_typed(http::Method method, std::string url, std::string body = {},
								 bool authed = false, bool attach_builder = false) {
		const Result<http::Response> resp =
			send(method, std::move(url), std::move(body), authed, attach_builder);
		if (!resp)
			return std::unexpected(resp.error());
		return detail::read_json_typed<ResponseT>(resp->body);
	}
};

// =========================================================================
// Client Lifecycle & Auth
// =========================================================================

Result<Client> Client::create(ClientConfig config) {
	if (config.timeout <= std::chrono::seconds::zero())
		return std::unexpected(Error::validation("Timeout must be positive"));
	return Client(std::make_unique<Impl>(std::move(config)));
}

Client::Client(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Client::~Client() = default;
Client::Client(Client&&) noexcept = default;
Client& Client::operator=(Client&&) noexcept = default;

bool Client::is_authenticated() const noexcept {
	return impl_ && impl_->authenticated;
}
bool Client::is_builder() const noexcept {
	return impl_ && impl_->is_builder_mode;
}

Result<void> Client::authenticate(const crypto::PrivateKey& signer, std::optional<Address> funder,
								  SignatureType sig_type) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	const Result<Address> addr_result = signer.address();
	if (!addr_result)
		return std::unexpected(addr_result.error());
	if (sig_type == SignatureType::Poly1271 && (!funder || funder->is_zero())) {
		return std::unexpected(Error::validation(
			"A non-zero deposit wallet funder address is required with Poly1271"));
	}

	const Result<std::string> clock = impl_->get_timestamp();
	if (!clock)
		return std::unexpected(clock.error());

	crypto::ClobAuth auth;
	auth.address = *addr_result;
	auth.timestamp = *clock;
	auth.nonce = 0;

	const crypto::EIP712Domain domain = crypto::EIP712Domain::clob_auth(impl_->config.chain_id);
	const Result<Signature> sig = signer.sign(auth.type_hash(domain));
	if (!sig)
		return std::unexpected(sig.error());

	http::Request req;
	req.method = http::Method::GET;
	req.url = impl_->config.base_url + "/auth/derive-api-key";
	req.header("POLY_ADDRESS", addr_result->to_checksum());
	req.header("POLY_SIGNATURE", sig->to_hex());
	req.header("POLY_TIMESTAMP", *clock);
	req.header("POLY_NONCE", "0");

	const Result<http::Response> resp = impl_->http.execute(req);
	if (!resp)
		return std::unexpected(resp.error());
	if (!resp->is_success())
		return std::unexpected(Error::auth("Failed to derive API key: " + resp->body));

	const Result<glz::generic_u64> parsed = detail::parse_generic(resp->body);
	if (!parsed)
		return std::unexpected(parsed.error());
	ApiKeyCredentials credentials{.api_key = detail::str_or_empty(*parsed, "apiKey"),
								  .api_secret = detail::str_or_empty(*parsed, "secret"),
								  .api_passphrase = detail::str_or_empty(*parsed, "passphrase")};
	if (credentials.api_key.empty() || credentials.api_secret.empty() ||
		credentials.api_passphrase.empty() || !valid_l2_secret(credentials.api_secret)) {
		cleanse_string(credentials.api_secret);
		cleanse_string(credentials.api_passphrase);
		return std::unexpected(Error::parse("Incomplete or invalid API credentials"));
	}
	cleanse_api_creds(impl_->api_creds);
	impl_->signer_addr = *addr_result;
	impl_->funder_addr = funder.value_or(*addr_result);
	impl_->signature_type = sig_type;
	impl_->api_creds = std::move(credentials);
	impl_->authenticated = true;
	return {};
}

Result<void> Client::authenticate(const ApiKeyCredentials& credentials,
								  const Address& signer_address, std::optional<Address> funder,
								  SignatureType sig_type) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (credentials.api_key.empty() || credentials.api_secret.empty() ||
		credentials.api_passphrase.empty() || !valid_l2_secret(credentials.api_secret)) {
		return std::unexpected(Error::validation("Invalid API credentials"));
	}
	if (sig_type == SignatureType::Poly1271 && (!funder || funder->is_zero())) {
		return std::unexpected(Error::validation(
			"A non-zero deposit wallet funder address is required with Poly1271"));
	}
	cleanse_api_creds(impl_->api_creds);
	impl_->signature_type = sig_type;
	impl_->api_creds = credentials;
	impl_->signer_addr = signer_address;
	impl_->funder_addr = funder.value_or(signer_address);
	impl_->authenticated = true;
	return {};
}

Result<void> Client::set_builder_credentials(const BuilderKeyCredentials& credentials) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (credentials.api_key.empty() || credentials.api_secret.empty() ||
		credentials.passphrase.empty() || !valid_l2_secret(credentials.api_secret)) {
		return std::unexpected(Error::validation("Invalid builder credentials"));
	}
	cleanse_builder_creds(impl_->builder_creds);
	impl_->builder_creds = credentials;
	impl_->is_builder_mode = true;
	return {};
}

void Client::deauthenticate() {
	if (!impl_)
		return;
	impl_->authenticated = false;
	impl_->is_builder_mode = false;
	cleanse_api_creds(impl_->api_creds);
	cleanse_builder_creds(impl_->builder_creds);
	impl_->signer_addr.reset();
	impl_->funder_addr.reset();
}

// =========================================================================
// Public Endpoints
// =========================================================================

Result<HealthResponse> Client::ok() {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	const Result<http::Response> resp =
		impl_->send(http::Method::GET, impl_->config.base_url + "/");
	if (!resp)
		return std::unexpected(resp.error());
	return HealthResponse{.status = "OK"};
}

Result<ServerTimeResponse> Client::server_time() {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	const Result<std::string> text = impl_->get_timestamp(true);
	if (!text)
		return std::unexpected(text.error());
	std::int64_t timestamp = 0;
	const std::from_chars_result parsed =
		std::from_chars(text->data(), text->data() + text->size(), timestamp);
	if (parsed.ec != std::errc{} || parsed.ptr != text->data() + text->size())
		return std::unexpected(Error::parse("Invalid server timestamp"));
	return ServerTimeResponse{.timestamp = timestamp};
}

Result<std::uint32_t> Client::server_version() {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	const Result<VersionResponseWire> resp = impl_->send_typed<VersionResponseWire>(
		http::Method::GET, impl_->config.base_url + "/version");
	if (!resp)
		return std::unexpected(resp.error());
	if (resp->version == 0)
		return std::unexpected(Error::parse("Missing or zero CLOB version"));
	return resp->version;
}

Result<PriceResponse> Client::price(const PriceRequest& request) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	http::QueryBuilder query;
	query.add("token_id", request.token_id.to_decimal_string());
	query.add("side", request.side == Side::Buy ? "BUY" : "SELL");

	const Result<glz::generic_u64> root =
		impl_->send_json(http::Method::GET, impl_->config.base_url + "/price" + query.build());
	if (!root)
		return std::unexpected(root.error());
	const Result<Decimal> price_value = detail::req_decimal(*root, "price");
	if (!price_value)
		return std::unexpected(price_value.error());
	return PriceResponse{.price = *price_value, .token_id = request.token_id, .side = request.side};
}

Result<std::vector<PriceResponse>> Client::prices(const std::vector<PriceRequest>& requests) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (requests.empty())
		return std::vector<PriceResponse>{};

	std::vector<BatchTokenWire> payload;
	payload.reserve(requests.size());
	for (const PriceRequest& req : requests) {
		payload.push_back(BatchTokenWire{.token_id = req.token_id.to_decimal_string(),
										 .side = req.side == Side::Buy ? std::string("BUY")
																	   : std::string("SELL")});
	}
	const Result<std::string> body = detail::write_json_typed(payload);
	if (!body)
		return std::unexpected(body.error());
	const Result<glz::generic_u64> root =
		impl_->send_json(http::Method::POST, impl_->config.base_url + "/prices", *body);
	if (!root)
		return std::unexpected(root.error());
	if (!root->is_object())
		return std::unexpected(Error::parse("Prices response must be a JSON object"));

	std::vector<PriceResponse> results;
	results.reserve(requests.size());
	for (const PriceRequest& req : requests) {
		const std::string token_key = req.token_id.to_decimal_string();
		const std::string side_key = req.side == Side::Buy ? "BUY" : "SELL";
		const glz::generic_u64* by_token = detail::find_field(*root, token_key);
		if (!by_token)
			continue;
		const Result<Decimal> px = detail::req_decimal(*by_token, side_key);
		if (!px)
			return std::unexpected(px.error());
		results.push_back(PriceResponse{.price = *px, .token_id = req.token_id, .side = req.side});
	}
	return results;
}

Result<MidpointResponse> Client::midpoint(const MidpointRequest& request) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	http::QueryBuilder query;
	query.add("token_id", request.token_id.to_decimal_string());

	const Result<glz::generic_u64> root =
		impl_->send_json(http::Method::GET, impl_->config.base_url + "/midpoint" + query.build());
	if (!root)
		return std::unexpected(root.error());
	const Result<Decimal> mid_value = detail::req_decimal(*root, "mid");
	if (!mid_value)
		return std::unexpected(mid_value.error());
	return MidpointResponse{.mid = *mid_value, .token_id = request.token_id};
}

Result<std::vector<MidpointResponse>>
Client::midpoints(const std::vector<MidpointRequest>& requests) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (requests.empty())
		return std::vector<MidpointResponse>{};

	std::vector<BatchTokenWire> payload;
	payload.reserve(requests.size());
	for (const MidpointRequest& req : requests) {
		payload.push_back(BatchTokenWire{.token_id = req.token_id.to_decimal_string()});
	}
	const Result<std::string> body = detail::write_json_typed(payload);
	if (!body)
		return std::unexpected(body.error());
	const Result<glz::generic_u64> root =
		impl_->send_json(http::Method::POST, impl_->config.base_url + "/midpoints", *body);
	if (!root)
		return std::unexpected(root.error());
	if (!root->is_object())
		return std::unexpected(Error::parse("Midpoints response must be a JSON object"));

	std::vector<MidpointResponse> results;
	results.reserve(requests.size());
	for (const MidpointRequest& req : requests) {
		const std::string key = req.token_id.to_decimal_string();
		const glz::generic_u64* val = detail::find_field(*root, key);
		if (!val)
			continue;
		const Result<Decimal> mid = detail::parse_decimal(*val, key);
		if (!mid)
			return std::unexpected(mid.error());
		results.push_back(MidpointResponse{.mid = *mid, .token_id = req.token_id});
	}
	return results;
}

Result<SpreadResponse> Client::spread(const SpreadRequest& request) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	http::QueryBuilder query;
	query.add("token_id", request.token_id.to_decimal_string());

	const Result<glz::generic_u64> root =
		impl_->send_json(http::Method::GET, impl_->config.base_url + "/spread" + query.build());
	if (!root)
		return std::unexpected(root.error());
	const Result<Decimal> spread_value = detail::req_decimal(*root, "spread");
	if (!spread_value)
		return std::unexpected(spread_value.error());
	return SpreadResponse{.spread = *spread_value, .token_id = request.token_id};
}

Result<std::vector<SpreadResponse>> Client::spreads(const std::vector<SpreadRequest>& requests) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (requests.empty())
		return std::vector<SpreadResponse>{};

	std::vector<BatchTokenWire> payload;
	payload.reserve(requests.size());
	for (const SpreadRequest& req : requests) {
		payload.push_back(BatchTokenWire{.token_id = req.token_id.to_decimal_string()});
	}
	const Result<std::string> body = detail::write_json_typed(payload);
	if (!body)
		return std::unexpected(body.error());
	const Result<glz::generic_u64> root =
		impl_->send_json(http::Method::POST, impl_->config.base_url + "/spreads", *body);
	if (!root)
		return std::unexpected(root.error());
	if (!root->is_object())
		return std::unexpected(Error::parse("Spreads response must be a JSON object"));

	std::vector<SpreadResponse> results;
	results.reserve(requests.size());
	for (const SpreadRequest& req : requests) {
		const std::string key = req.token_id.to_decimal_string();
		const glz::generic_u64* val = detail::find_field(*root, key);
		if (!val)
			continue;
		const Result<Decimal> sp = detail::parse_decimal(*val, key);
		if (!sp)
			return std::unexpected(sp.error());
		results.push_back(SpreadResponse{.spread = *sp, .token_id = req.token_id});
	}
	return results;
}

Result<LastTradePriceResponse> Client::last_trade_price(uint256_t token_id) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	http::QueryBuilder query;
	query.add("token_id", token_id.to_decimal_string());

	const Result<glz::generic_u64> root = impl_->send_json(
		http::Method::GET, impl_->config.base_url + "/last-trade-price" + query.build());
	if (!root)
		return std::unexpected(root.error());

	const Result<Decimal> price_value = detail::req_decimal(*root, "price");
	if (!price_value)
		return std::unexpected(price_value.error());
	const std::optional<std::string> side = detail::opt_string(*root, "side");
	if (!side || (*side != "BUY" && *side != "SELL" && !side->empty()))
		return std::unexpected(Error::parse("Invalid last-trade side"));
	const std::optional<std::int64_t> ts = detail::opt_i64(*root, "timestamp");
	return LastTradePriceResponse{
		.price = *price_value, .token_id = token_id, .timestamp = ts.value_or(0), .side = *side};
}

Result<OrderBookResponse> Client::book(const OrderBookRequest& request) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	http::QueryBuilder query;
	query.add("token_id", request.token_id.to_decimal_string());

	const Result<http::Response> resp =
		impl_->send(http::Method::GET, impl_->config.base_url + "/book" + query.build());
	if (!resp)
		return std::unexpected(resp.error());
	return detail::parse_order_book_json(resp->body, request.token_id);
}

Result<std::vector<OrderBookResponse>>
Client::books(const std::vector<OrderBookRequest>& requests) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (requests.empty())
		return std::vector<OrderBookResponse>{};

	std::vector<BatchTokenWire> payload;
	payload.reserve(requests.size());
	for (const OrderBookRequest& req : requests) {
		std::optional<std::string> side;
		if (req.side)
			side = *req.side == Side::Sell ? "SELL" : "BUY";
		payload.push_back(
			BatchTokenWire{.token_id = req.token_id.to_decimal_string(), .side = side});
	}
	const Result<std::string> body = detail::write_json_typed(payload);
	if (!body)
		return std::unexpected(body.error());
	const Result<glz::generic_u64> root =
		impl_->send_json(http::Method::POST, impl_->config.base_url + "/books", *body);
	if (!root)
		return std::unexpected(root.error());
	if (!root->is_array())
		return std::unexpected(Error::parse("Books response must be a JSON array"));

	std::vector<OrderBookResponse> results;
	results.reserve(root->get_array().size());
	for (const glz::generic_u64& entry : root->get_array()) {
		Result<OrderBookResponse> parsed = detail::parse_order_book_node(entry);
		if (!parsed)
			return std::unexpected(parsed.error());
		results.push_back(std::move(*parsed));
	}
	return results;
}

Result<TickSizeResponse> Client::tick_size(uint256_t token_id) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	const std::string key = token_id.to_decimal_string();
	if (const auto it = impl_->tick_size_cache.find(key); it != impl_->tick_size_cache.end()) {
		return TickSizeResponse{.token_id = token_id, .minimum_tick_size = it->second};
	}

	http::QueryBuilder query;
	query.add("token_id", key);
	const Result<glz::generic_u64> root =
		impl_->send_json(http::Method::GET, impl_->config.base_url + "/tick-size" + query.build());
	if (!root)
		return std::unexpected(root.error());
	const glz::generic_u64* field = detail::find_field(*root, "minimum_tick_size");
	if (!field)
		return std::unexpected(Error::parse("Missing minimum_tick_size"));
	const Result<TickSize> ts = detail::parse_tick_size_node(*field);
	if (!ts)
		return std::unexpected(ts.error());

	impl_->tick_size_cache[key] = *ts;
	return TickSizeResponse{.token_id = token_id, .minimum_tick_size = *ts};
}

Result<NegRiskResponse> Client::neg_risk(uint256_t token_id) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	const std::string key = token_id.to_decimal_string();
	if (const auto it = impl_->neg_risk_cache.find(key); it != impl_->neg_risk_cache.end()) {
		return NegRiskResponse{.token_id = token_id, .neg_risk = it->second};
	}

	http::QueryBuilder query;
	query.add("token_id", key);
	const Result<glz::generic_u64> root =
		impl_->send_json(http::Method::GET, impl_->config.base_url + "/neg-risk" + query.build());
	if (!root)
		return std::unexpected(root.error());
	const std::optional<bool> nr = detail::opt_bool(*root, "neg_risk");
	if (!nr)
		return std::unexpected(Error::parse("Missing or invalid neg_risk"));
	impl_->neg_risk_cache[key] = *nr;
	return NegRiskResponse{.token_id = token_id, .neg_risk = *nr};
}

Result<FeeRateResponse> Client::fee_rate_bps(uint256_t token_id) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	const std::string key = token_id.to_decimal_string();
	if (const auto it = impl_->fee_rate_cache.find(key); it != impl_->fee_rate_cache.end()) {
		return FeeRateResponse{
			.token_id = token_id, .base_fee = it->second, .maker_fee = 0, .taker_fee = it->second};
	}

	http::QueryBuilder query;
	query.add("token_id", key);
	const Result<glz::generic_u64> root =
		impl_->send_json(http::Method::GET, impl_->config.base_url + "/fee-rate" + query.build());
	if (!root)
		return std::unexpected(root.error());

	std::optional<std::int64_t> fr = detail::opt_i64(*root, "fee_rate_bps");
	if (!fr)
		fr = detail::opt_i64(*root, "base_fee");
	if (!fr || *fr < 0 || *fr > std::numeric_limits<std::uint32_t>::max())
		return std::unexpected(Error::parse("Invalid fee rate"));
	const std::uint32_t fee_rate = static_cast<std::uint32_t>(*fr);
	impl_->fee_rate_cache[key] = fee_rate;
	return FeeRateResponse{
		.token_id = token_id, .base_fee = fee_rate, .maker_fee = 0, .taker_fee = fee_rate};
}

Result<PriceHistoryResponse> Client::price_history(const PriceHistoryRequest& request) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));

	const bool use_data_v2 =
		!impl_->config.data_url.empty() || impl_->config.base_url == kDefaultClobUrl;
	http::QueryBuilder query;
	if (use_data_v2) {
		query.add("token_id", request.token_id.to_decimal_string());
		if (request.interval)
			query.add("interval", to_string(*request.interval));
		if (request.start_ts)
			query.add("start", *request.start_ts);
		if (request.end_ts)
			query.add("end", *request.end_ts);
		if (request.fidelity)
			query.add("bucket_seconds", static_cast<std::int64_t>(*request.fidelity) * 60);
	} else {
		query.add("market", request.token_id.to_decimal_string());
		if (request.interval)
			query.add("interval", to_string(*request.interval));
		if (request.start_ts)
			query.add("startTs", *request.start_ts);
		if (request.end_ts)
			query.add("endTs", *request.end_ts);
		if (request.fidelity)
			query.add("fidelity", static_cast<std::int64_t>(*request.fidelity));
	}

	const std::string origin =
		!impl_->config.data_url.empty()
			? impl_->config.data_url
			: (use_data_v2 ? std::string(kDefaultDataUrl) : impl_->config.base_url);
	const std::string path = use_data_v2 ? "/v2/prices-history" : "/prices-history";

	const Result<http::Response> resp =
		impl_->send(http::Method::GET, origin + path + query.build());
	if (!resp)
		return std::unexpected(resp.error());
	return detail::parse_price_history_json(resp->body, request.token_id);
}

Result<PaginatedResponse<MarketResponse>> Client::markets(std::optional<Cursor> cursor) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	http::QueryBuilder query;
	if (cursor && !cursor->empty())
		query.add("next_cursor", cursor->value);

	const Result<glz::generic_u64> root =
		impl_->send_json(http::Method::GET, impl_->config.base_url + "/markets" + query.build());
	if (!root)
		return std::unexpected(root.error());
	const glz::generic_u64* data = detail::find_field(*root, "data");
	if (!data || !data->is_array())
		return std::unexpected(Error::parse("Missing data array in markets response"));

	PaginatedResponse<MarketResponse> page;
	page.items.reserve(data->get_array().size());
	for (const glz::generic_u64& entry : data->get_array()) {
		Result<MarketResponse> m = detail::parse_market_node(entry);
		if (!m)
			return std::unexpected(m.error());
		page.items.push_back(std::move(*m));
	}
	page.next_cursor = parse_next_cursor(*root);
	return page;
}

Result<GeoblockResponse> Client::check_geoblock() {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	const Result<glz::generic_u64> root =
		impl_->send_json(http::Method::GET, impl_->config.geoblock_url + "/api/geoblock");
	if (!root)
		return std::unexpected(root.error());

	std::optional<bool> blocked = detail::opt_bool(*root, "blocked");
	if (!blocked)
		blocked = detail::opt_bool(*root, "restricted");
	if (!blocked)
		return std::unexpected(Error::parse("Missing or invalid geoblock result"));
	return GeoblockResponse{.blocked = *blocked,
							.country_code = detail::str_or_empty(*root, "country")};
}

// =========================================================================
// Cache Management
// =========================================================================

void Client::set_tick_size(uint256_t token_id, TickSize tick_size) {
	if (impl_)
		impl_->tick_size_cache[token_id.to_decimal_string()] = tick_size;
}

void Client::set_neg_risk(uint256_t token_id, bool neg_risk) {
	if (impl_)
		impl_->neg_risk_cache[token_id.to_decimal_string()] = neg_risk;
}

void Client::set_fee_rate_bps(uint256_t token_id, std::uint32_t fee_rate) {
	if (impl_)
		impl_->fee_rate_cache[token_id.to_decimal_string()] = fee_rate;
}

void Client::invalidate_caches() {
	if (!impl_)
		return;
	impl_->tick_size_cache.clear();
	impl_->neg_risk_cache.clear();
	impl_->fee_rate_cache.clear();
}

// =========================================================================
// Authenticated Endpoints
// =========================================================================

Result<std::vector<ApiKeyCredentials>> Client::api_keys() {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	const Result<glz::generic_u64> root =
		impl_->send_json(http::Method::GET, impl_->config.base_url + "/auth/api-keys", {}, true);
	if (!root)
		return std::unexpected(root.error());
	const glz::generic_u64* keys = detail::find_field(*root, "apiKeys");
	if (!keys || !keys->is_array())
		return std::unexpected(Error::parse("Missing apiKeys array"));

	std::vector<ApiKeyCredentials> out;
	out.reserve(keys->get_array().size());
	for (const glz::generic_u64& entry : keys->get_array()) {
		if (entry.is_string()) {
			out.push_back(ApiKeyCredentials{.api_key = entry.get<std::string>()});
		} else if (entry.is_object()) {
			out.push_back(
				ApiKeyCredentials{.api_key = detail::str_or_empty(entry, "apiKey"),
								  .api_secret = detail::str_or_empty(entry, "secret"),
								  .api_passphrase = detail::str_or_empty(entry, "passphrase")});
		}
	}
	return out;
}

VoidResult Client::delete_api_key() {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	const Result<http::Response> resp =
		impl_->send(http::Method::DEL, impl_->config.base_url + "/auth/api-key", {}, true);
	if (!resp)
		return std::unexpected(resp.error());
	return {};
}

Result<LimitOrderBuilder> Client::limit_order(uint256_t token_id) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	const std::optional<Address>& signer = impl_->signer_addr;
	if (!impl_->authenticated || !signer.has_value())
		return std::unexpected(Error::auth("Not authenticated"));
	const Address signer_addr = *signer;
	const Address funder_addr = impl_->funder_addr.value_or(signer_addr);

	const Result<TickSizeResponse> ts = tick_size(token_id);
	if (!ts)
		return std::unexpected(ts.error());
	const Result<NegRiskResponse> nr = neg_risk(token_id);
	if (!nr)
		return std::unexpected(nr.error());
	const Result<FeeRateResponse> fr = fee_rate_bps(token_id);
	if (!fr)
		return std::unexpected(fr.error());

	LimitOrderBuilder builder(signer_addr, funder_addr, impl_->signature_type,
							  ts->minimum_tick_size, fr->base_fee, nr->neg_risk);
	builder.token_id(token_id);
	return builder;
}

Result<MarketOrderBuilder> Client::market_order(uint256_t token_id) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	const std::optional<Address>& signer = impl_->signer_addr;
	if (!impl_->authenticated || !signer.has_value())
		return std::unexpected(Error::auth("Not authenticated"));
	const Address signer_addr = *signer;
	const Address funder_addr = impl_->funder_addr.value_or(signer_addr);

	const Result<TickSizeResponse> ts = tick_size(token_id);
	if (!ts)
		return std::unexpected(ts.error());
	const Result<NegRiskResponse> nr = neg_risk(token_id);
	if (!nr)
		return std::unexpected(nr.error());
	const Result<FeeRateResponse> fr = fee_rate_bps(token_id);
	if (!fr)
		return std::unexpected(fr.error());

	MarketOrderBuilder builder(signer_addr, funder_addr, impl_->signature_type,
							   ts->minimum_tick_size, fr->base_fee, nr->neg_risk);
	builder.token_id(token_id);
	return builder;
}

Result<LimitOrderBuilder> Client::limit_order_v2(uint256_t asset_id, bool is_position) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	const std::optional<Address>& signer = impl_->signer_addr;
	if (!impl_->authenticated || !signer.has_value())
		return std::unexpected(Error::auth("Not authenticated"));
	const Address signer_addr = *signer;
	const Address funder_addr = impl_->funder_addr.value_or(signer_addr);

	const Result<TickSizeResponse> ts = tick_size(asset_id);
	if (!ts)
		return std::unexpected(ts.error());
	bool nr = false;
	if (!is_position) {
		const Result<NegRiskResponse> nr_res = neg_risk(asset_id);
		if (!nr_res)
			return std::unexpected(nr_res.error());
		nr = nr_res->neg_risk;
	}

	LimitOrderBuilder builder(signer_addr, funder_addr, impl_->signature_type,
							  ts->minimum_tick_size, 0, nr);
	if (is_position)
		builder.position_id(asset_id);
	else
		builder.token_id(asset_id);
	return builder;
}

Result<MarketOrderBuilder> Client::market_order_v2(uint256_t asset_id, bool is_position) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	const std::optional<Address>& signer = impl_->signer_addr;
	if (!impl_->authenticated || !signer.has_value())
		return std::unexpected(Error::auth("Not authenticated"));
	const Address signer_addr = *signer;
	const Address funder_addr = impl_->funder_addr.value_or(signer_addr);

	const Result<TickSizeResponse> ts = tick_size(asset_id);
	if (!ts)
		return std::unexpected(ts.error());
	bool nr = false;
	if (!is_position) {
		const Result<NegRiskResponse> nr_res = neg_risk(asset_id);
		if (!nr_res)
			return std::unexpected(nr_res.error());
		nr = nr_res->neg_risk;
	}

	MarketOrderBuilder builder(signer_addr, funder_addr, impl_->signature_type,
							   ts->minimum_tick_size, 0, nr);
	if (is_position)
		builder.position_id(asset_id);
	else
		builder.token_id(asset_id);
	return builder;
}

Result<SignedOrder> Client::sign_order(const crypto::PrivateKey& key, const SignableOrder& order) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	const std::string token_key = order.order.token_id.to_decimal_string();
	const auto it = impl_->neg_risk_cache.find(token_key);
	const bool neg = it != impl_->neg_risk_cache.end() ? it->second : false;

	const Result<Signature> sig = key.sign(order.order.type_hash(neg, impl_->config.chain_id));
	if (!sig)
		return std::unexpected(sig.error());

	const std::optional<ApiKeyCredentials>& api_creds = impl_->api_creds;
	const std::string owner = api_creds.has_value() ? api_creds->api_key : std::string{};
	return SignedOrder{.order = order.order,
					   .signature = *sig,
					   .order_type = order.order_type,
					   .owner = owner,
					   .post_only = order.post_only};
}

Result<SignedOrderV2> Client::sign_order_v2(const crypto::PrivateKey& key,
											const SignableOrderV2& order,
											std::optional<bool> neg_risk_override) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (order.protocol_version != 2 && order.protocol_version != 3)
		return std::unexpected(Error::validation("OrderV2 protocol_version must be 2 or 3"));
	const bool is_v3 = order.protocol_version == 3;
	bool neg = false;
	if (!is_v3) {
		if (neg_risk_override) {
			neg = *neg_risk_override;
		} else {
			const auto it = impl_->neg_risk_cache.find(order.order.token_id.to_decimal_string());
			neg = it != impl_->neg_risk_cache.end() ? it->second : false;
		}
	}

	std::string signature_hex;
	if (order.order.signature_type == static_cast<std::uint8_t>(SignatureType::Poly1271)) {
		const Result<std::string> wrapped =
			crypto::sign_order_v2_poly1271(key, order.order, neg, impl_->config.chain_id, is_v3);
		if (!wrapped)
			return std::unexpected(wrapped.error());
		signature_hex = *wrapped;
	} else {
		const Result<Signature> sig =
			crypto::sign_order_v2(key, order.order, neg, impl_->config.chain_id, is_v3);
		if (!sig)
			return std::unexpected(sig.error());
		signature_hex = sig->to_hex();
	}

	const std::optional<ApiKeyCredentials>& api_creds = impl_->api_creds;
	const std::string owner = api_creds.has_value() ? api_creds->api_key : std::string{};
	return SignedOrderV2{.order = order.order,
						 .signature = std::move(signature_hex),
						 .protocol_version = order.protocol_version,
						 .order_type = order.order_type,
						 .owner = owner,
						 .post_only = order.post_only,
						 .defer_exec = order.defer_exec};
}

Result<PostOrderResponse> Client::post_order(const SignedOrder& order) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	const Result<std::string> body = detail::write_json_typed(to_wire_v1(order));
	if (!body)
		return std::unexpected(body.error());
	const Result<glz::generic_u64> root =
		impl_->send_json(http::Method::POST, impl_->config.base_url + "/order", *body, true, true);
	if (!root)
		return std::unexpected(root.error());
	Result<PostOrderResponse> parsed = detail::parse_post_order_node(*root);
	if (!parsed)
		return parsed;
	if (!parsed->success) {
		return std::unexpected(
			Error::bad_request(parsed->error_msg.value_or("Order rejected by exchange")));
	}
	return parsed;
}

Result<PostOrderResponse> Client::post_order(const SignedOrderV2& order) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	const Result<PostOrderV2Wire> wire = to_wire_v2(order);
	if (!wire)
		return std::unexpected(wire.error());
	const Result<std::string> body = detail::write_json_typed(*wire);
	if (!body)
		return std::unexpected(body.error());
	const Result<glz::generic_u64> root =
		impl_->send_json(http::Method::POST, impl_->config.base_url + "/order", *body, true, true);
	if (!root)
		return std::unexpected(root.error());
	Result<PostOrderResponse> parsed = detail::parse_post_order_node(*root);
	if (!parsed)
		return parsed;
	if (!parsed->success) {
		return std::unexpected(
			Error::bad_request(parsed->error_msg.value_or("Order rejected by exchange")));
	}
	return parsed;
}

Result<std::vector<PostOrderResponse>> Client::post_orders(const std::vector<SignedOrder>& orders) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (orders.empty())
		return std::vector<PostOrderResponse>{};

	std::vector<PostOrderV1Wire> payload;
	payload.reserve(orders.size());
	for (const SignedOrder& o : orders)
		payload.push_back(to_wire_v1(o));
	const Result<std::string> body = detail::write_json_typed(payload);
	if (!body)
		return std::unexpected(body.error());
	const Result<glz::generic_u64> root =
		impl_->send_json(http::Method::POST, impl_->config.base_url + "/orders", *body, true, true);
	if (!root)
		return std::unexpected(root.error());
	return parse_post_orders_array(*root);
}

Result<std::vector<PostOrderResponse>>
Client::post_orders(const std::vector<SignedOrderV2>& orders) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (orders.empty())
		return std::vector<PostOrderResponse>{};

	std::vector<PostOrderV2Wire> payload;
	payload.reserve(orders.size());
	for (const SignedOrderV2& o : orders) {
		const Result<PostOrderV2Wire> wire = to_wire_v2(o);
		if (!wire)
			return std::unexpected(wire.error());
		payload.push_back(*wire);
	}
	const Result<std::string> body = detail::write_json_typed(payload);
	if (!body)
		return std::unexpected(body.error());
	const Result<glz::generic_u64> root =
		impl_->send_json(http::Method::POST, impl_->config.base_url + "/orders", *body, true, true);
	if (!root)
		return std::unexpected(root.error());
	return parse_post_orders_array(*root);
}

Result<OpenOrderResponse> Client::order(std::string_view order_id) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (!detail::valid_path_segment(order_id))
		return std::unexpected(Error::validation("Invalid order ID"));
	const Result<glz::generic_u64> root = impl_->send_json(
		http::Method::GET, impl_->config.base_url + "/data/order/" + http::url_encode(order_id), {},
		true);
	if (!root)
		return std::unexpected(root.error());
	return detail::parse_open_order_node(*root);
}

Result<PaginatedResponse<OpenOrderResponse>> Client::orders(const OrdersRequest& request,
															std::optional<Cursor> cursor) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (request.asset_id && !request.market)
		return std::unexpected(
			Error::validation("market is required when filtering orders by asset_id"));

	http::QueryBuilder query;
	if (request.order_id)
		query.add("id", *request.order_id);
	if (request.market)
		query.add("market", request.market->to_hex());
	if (request.asset_id)
		query.add("asset_id", request.asset_id->to_decimal_string());
	if (cursor && !cursor->empty())
		query.add("next_cursor", cursor->value);

	const Result<glz::generic_u64> root = impl_->send_json(
		http::Method::GET, impl_->config.base_url + "/data/orders" + query.build(), {}, true);
	if (!root)
		return std::unexpected(root.error());

	const glz::generic_u64* arr = root->is_array() ? &(*root) : detail::find_field(*root, "data");
	if (!arr || !arr->is_array())
		return std::unexpected(Error::parse("Missing data array in orders response"));

	PaginatedResponse<OpenOrderResponse> page;
	page.items.reserve(arr->get_array().size());
	for (const glz::generic_u64& entry : arr->get_array()) {
		Result<OpenOrderResponse> parsed = detail::parse_open_order_node(entry);
		if (!parsed)
			return std::unexpected(parsed.error());
		page.items.push_back(std::move(*parsed));
	}
	if (root->is_object())
		page.next_cursor = parse_next_cursor(*root);
	return page;
}

Result<CancelOrdersResponse> Client::cancel_order(std::string_view order_id) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (order_id.empty())
		return std::unexpected(Error::validation("order_id is required"));
	const Result<std::string> body =
		detail::write_json_typed(CancelOrderWire{.orderID = std::string(order_id)});
	if (!body)
		return std::unexpected(body.error());
	const Result<http::Response> resp =
		impl_->send(http::Method::DEL, impl_->config.base_url + "/order", *body, true);
	if (!resp)
		return std::unexpected(resp.error());
	return detail::parse_cancel_response_json(resp->body);
}

Result<CancelOrdersResponse> Client::cancel_orders(const std::vector<std::string>& order_ids) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (order_ids.empty())
		return std::unexpected(Error::validation("order_ids must not be empty"));
	const Result<std::string> body = detail::write_json_typed(order_ids);
	if (!body)
		return std::unexpected(body.error());
	const Result<http::Response> resp =
		impl_->send(http::Method::DEL, impl_->config.base_url + "/orders", *body, true);
	if (!resp)
		return std::unexpected(resp.error());
	return detail::parse_cancel_response_json(resp->body);
}

Result<CancelOrdersResponse> Client::cancel_all_orders() {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	const Result<http::Response> resp =
		impl_->send(http::Method::DEL, impl_->config.base_url + "/cancel-all", {}, true);
	if (!resp)
		return std::unexpected(resp.error());
	return detail::parse_cancel_response_json(resp->body);
}

Result<CancelOrdersResponse> Client::cancel_market_orders(std::optional<Bytes32> market,
														  std::optional<uint256_t> asset_id) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (!market && !asset_id)
		return std::unexpected(Error::validation("market or asset_id is required"));
	CancelMarketWire wire;
	if (market)
		wire.market = market->to_hex();
	if (asset_id)
		wire.asset_id = asset_id->to_decimal_string();
	const Result<std::string> body = detail::write_json_typed(wire);
	if (!body)
		return std::unexpected(body.error());
	const Result<http::Response> resp = impl_->send(
		http::Method::DEL, impl_->config.base_url + "/cancel-market-orders", *body, true);
	if (!resp)
		return std::unexpected(resp.error());
	return detail::parse_cancel_response_json(resp->body);
}

Result<PaginatedResponse<TradeResponse>> Client::trades(const TradesRequest& request,
														std::optional<Cursor> cursor) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	http::QueryBuilder query;
	if (request.id)
		query.add("id", *request.id);
	if (request.taker_address)
		query.add("taker", request.taker_address->to_checksum());
	if (request.maker_address)
		query.add("maker_address", request.maker_address->to_checksum());
	if (request.market)
		query.add("market", request.market->to_hex());
	if (request.asset_id)
		query.add("asset_id", request.asset_id->to_decimal_string());
	if (request.before)
		query.add("before", *request.before);
	if (request.after)
		query.add("after", *request.after);
	if (cursor && !cursor->empty())
		query.add("next_cursor", cursor->value);

	const Result<glz::generic_u64> root = impl_->send_json(
		http::Method::GET, impl_->config.base_url + "/data/trades" + query.build(), {}, true);
	if (!root)
		return std::unexpected(root.error());

	const glz::generic_u64* arr = root->is_array() ? &(*root) : detail::find_field(*root, "data");
	if (!arr || !arr->is_array())
		return std::unexpected(Error::parse("Missing data array in trades response"));

	PaginatedResponse<TradeResponse> page;
	page.items.reserve(arr->get_array().size());
	for (const glz::generic_u64& entry : arr->get_array()) {
		Result<TradeResponse> parsed = detail::parse_trade_node(entry);
		if (!parsed)
			return std::unexpected(parsed.error());
		page.items.push_back(std::move(*parsed));
	}
	if (root->is_object())
		page.next_cursor = parse_next_cursor(*root);
	return page;
}

Result<BalanceAllowanceResponse> Client::balance_allowance(const BalanceAllowanceRequest& request) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	const std::string qs = build_balance_query(request, impl_->signature_type);
	const Result<glz::generic_u64> root = impl_->send_json(
		http::Method::GET, impl_->config.base_url + "/balance-allowance" + qs, {}, true);
	if (!root)
		return std::unexpected(root.error());

	const Result<Decimal> bal = detail::req_decimal(*root, "balance");
	if (!bal)
		return std::unexpected(bal.error());

	BalanceAllowanceResponse out;
	out.balance = *bal;
	if (const glz::generic_u64* single = detail::find_field(*root, "allowance");
		single && !single->is_null()) {
		const Result<Decimal> a = detail::parse_decimal(*single, "allowance");
		if (!a)
			return std::unexpected(a.error());
		out.allowance = *a;
	}
	if (const glz::generic_u64* map_node = detail::find_field(*root, "allowances");
		map_node && map_node->is_object()) {
		for (const auto& [addr, val] : map_node->get_object()) {
			if (val.is_string()) {
				out.allowances[addr] = val.get<std::string>();
				if (const Result<Decimal> parsed = detail::parse_decimal(val, "allowances");
					parsed && *parsed > out.allowance) {
					out.allowance = *parsed;
				}
			}
		}
	}
	return out;
}

VoidResult Client::update_balance_allowance(const BalanceAllowanceRequest& request) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	const std::string qs = build_balance_query(request, impl_->signature_type);
	const Result<http::Response> resp = impl_->send(
		http::Method::GET, impl_->config.base_url + "/balance-allowance/update" + qs, {}, true);
	if (!resp)
		return std::unexpected(resp.error());
	return {};
}

Result<std::vector<NotificationResponse>> Client::notifications() {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	const Result<glz::generic_u64> root =
		impl_->send_json(http::Method::GET, impl_->config.base_url + "/notifications", {}, true);
	if (!root)
		return std::unexpected(root.error());
	if (!root->is_array())
		return std::unexpected(Error::parse("Notifications response must be a JSON array"));

	std::vector<NotificationResponse> out;
	out.reserve(root->get_array().size());
	for (const glz::generic_u64& entry : root->get_array()) {
		if (!entry.is_object())
			continue;
		NotificationResponse n;
		n.id = detail::str_or_empty(entry, "id");
		n.type = detail::str_or_empty(entry, "type");
		if (n.type.empty())
			n.type = detail::str_or_empty(entry, "owner");
		if (const std::optional<std::string> msg = detail::opt_string(entry, "message")) {
			n.message = *msg;
		} else if (const glz::generic_u64* payload = detail::find_field(entry, "payload")) {
			std::string rendered;
			(void)glz::write_json(*payload, rendered);
			n.message = std::move(rendered);
		}
		n.created_at = detail::opt_i64(entry, "created_at").value_or(0);
		n.read = detail::opt_bool(entry, "read").value_or(false);
		out.push_back(std::move(n));
	}
	return out;
}

VoidResult Client::delete_notifications(const std::vector<std::string>& notification_ids) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (notification_ids.empty())
		return std::unexpected(Error::validation("notification_ids must not be empty"));
	const Result<std::string> body =
		detail::write_json_typed(DropNotificationsWire{.ids = notification_ids});
	if (!body)
		return std::unexpected(body.error());
	const Result<http::Response> resp =
		impl_->send(http::Method::DEL, impl_->config.base_url + "/notifications", *body, true);
	if (!resp)
		return std::unexpected(resp.error());
	return {};
}

Result<OrderScoringResponse> Client::is_order_scoring(std::string_view order_id) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (order_id.empty())
		return std::unexpected(Error::validation("order_id is required"));
	http::QueryBuilder query;
	query.add("order_id", order_id);

	const Result<OrderScoringWire> resp = impl_->send_typed<OrderScoringWire>(
		http::Method::GET, impl_->config.base_url + "/order-scoring" + query.build(), {}, true);
	if (!resp)
		return std::unexpected(resp.error());
	const std::optional<bool>& scoring = (*resp).scoring;
	if (!scoring.has_value())
		return std::unexpected(Error::parse("Missing scoring boolean field"));
	return OrderScoringResponse{.order_id = std::string(order_id), .scoring = *scoring};
}

Result<std::vector<OrderScoringResponse>>
Client::are_orders_scoring(const std::vector<std::string>& order_ids) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	if (order_ids.empty())
		return std::vector<OrderScoringResponse>{};
	const Result<std::string> body = detail::write_json_typed(order_ids);
	if (!body)
		return std::unexpected(body.error());
	const Result<glz::generic_u64> root = impl_->send_json(
		http::Method::POST, impl_->config.base_url + "/orders-scoring", *body, true);
	if (!root)
		return std::unexpected(root.error());
	if (!root->is_object())
		return std::unexpected(Error::parse("Orders scoring response must be a JSON object"));

	std::vector<OrderScoringResponse> out;
	out.reserve(order_ids.size());
	for (const std::string& id : order_ids) {
		const std::optional<bool> scoring = detail::opt_bool(*root, id);
		if (scoring)
			out.push_back(OrderScoringResponse{.order_id = id, .scoring = *scoring});
	}
	return out;
}

Result<bool> Client::closed_only_mode() {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	const Result<BanStatusWire> resp = impl_->send_typed<BanStatusWire>(
		http::Method::GET, impl_->config.base_url + "/auth/ban-status/closed-only", {}, true);
	if (!resp)
		return std::unexpected(resp.error());
	const std::optional<bool>& closed_only = (*resp).closed_only;
	if (!closed_only.has_value())
		return std::unexpected(Error::parse("Missing closed_only field"));
	return *closed_only;
}

// =========================================================================
// Heartbeat & Builder Endpoints
// =========================================================================

Result<HeartbeatResponse> Client::post_heartbeat(std::optional<std::string> heartbeat_id) {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	const Result<std::string> body =
		detail::write_json_typed(HeartbeatWire{.heartbeat_id = std::move(heartbeat_id)});
	if (!body)
		return std::unexpected(body.error());
	const Result<HeartbeatResponseWire> resp = impl_->send_typed<HeartbeatResponseWire>(
		http::Method::POST, impl_->config.base_url + "/v1/heartbeats", *body, true);
	if (!resp)
		return std::unexpected(resp.error());
	const std::optional<std::string>& hb_id = (*resp).heartbeat_id;
	if (!hb_id.has_value() || hb_id->empty())
		return std::unexpected(Error::parse("Missing heartbeat_id in response"));
	return HeartbeatResponse{.heartbeat_id = *hb_id, .timestamp = (*resp).timestamp.value_or(0)};
}

Result<std::vector<BuilderKeyCredentials>> Client::builder_api_keys() {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	const Result<glz::generic_u64> root = impl_->send_json(
		http::Method::GET, impl_->config.base_url + "/auth/builder-api-key", {}, true);
	if (!root)
		return std::unexpected(root.error());
	if (!root->is_array())
		return std::unexpected(Error::parse("Builder API keys response must be a JSON array"));

	std::vector<BuilderKeyCredentials> out;
	out.reserve(root->get_array().size());
	for (const glz::generic_u64& entry : root->get_array()) {
		if (!entry.is_object())
			continue;
		std::string key = detail::str_or_empty(entry, "key");
		if (key.empty())
			key = detail::str_or_empty(entry, "apiKey");
		out.push_back(
			BuilderKeyCredentials{.api_key = std::move(key),
								  .api_secret = detail::str_or_empty(entry, "secret"),
								  .passphrase = detail::str_or_empty(entry, "passphrase")});
	}
	return out;
}

VoidResult Client::revoke_builder_api_key() {
	if (!impl_)
		return std::unexpected(Error::validation("Client moved-from"));
	const Result<http::Response> resp =
		impl_->send(http::Method::DEL, impl_->config.base_url + "/auth/builder-api-key", {}, true);
	if (!resp)
		return std::unexpected(resp.error());
	return {};
}

// =========================================================================
// Accessors
// =========================================================================

const ClientConfig& empty_clob_config() noexcept {
	static const ClientConfig empty{.base_url = {}, .geoblock_url = {}, .data_url = {}};
	return empty;
}

const std::string& Client::host() const noexcept {
	return impl_ ? impl_->config.base_url : empty_clob_config().base_url;
}
const ClientConfig& Client::config() const noexcept {
	return impl_ ? impl_->config : empty_clob_config();
}
std::optional<Address> Client::signer_address() const noexcept {
	return impl_ ? impl_->signer_addr : std::nullopt;
}
std::optional<Address> Client::funder_address() const noexcept {
	return impl_ ? impl_->funder_addr : std::nullopt;
}

} // namespace polymarket::clob
