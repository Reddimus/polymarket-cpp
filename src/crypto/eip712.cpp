/// @file eip712.cpp
/// @brief EIP-712 typed data hashing and signing implementation (V1, V2, V3, Poly1271)

#include "polymarket/crypto/eip712.hpp"

#include <array>
#include <cstring>

namespace polymarket::crypto {

namespace {

constexpr std::string_view kOrderV2TypeString =
	"Order(uint256 salt,address maker,address signer,uint256 tokenId,"
	"uint256 makerAmount,uint256 takerAmount,uint8 side,uint8 signatureType,"
	"uint256 timestamp,bytes32 metadata,bytes32 builder)";

constexpr std::string_view kSoladyTypeString =
	"TypedDataSign(Order contents,string name,string version,uint256 chainId,"
	"address verifyingContract,bytes32 salt)"
	"Order(uint256 salt,address maker,address signer,uint256 tokenId,"
	"uint256 makerAmount,uint256 takerAmount,uint8 side,uint8 signatureType,"
	"uint256 timestamp,bytes32 metadata,bytes32 builder)";

constexpr std::string_view kDepositWalletName = "DepositWallet";
constexpr std::string_view kDepositWalletVersion = "1";

void append_bytes32(const std::array<std::uint8_t, 32>& value, std::vector<std::uint8_t>& out) {
	out.insert(out.end(), value.begin(), value.end());
}

void encode_address(const Address& addr, std::vector<std::uint8_t>& out) {
	out.insert(out.end(), 12, 0);
	out.insert(out.end(), addr.bytes.begin(), addr.bytes.end());
}

void encode_uint8(std::uint8_t value, std::vector<std::uint8_t>& out) {
	out.insert(out.end(), 31, 0);
	out.push_back(value);
}

void encode_uint64(std::uint64_t value, std::vector<std::uint8_t>& out) {
	out.insert(out.end(), 24, 0);
	for (int i = 7; i >= 0; --i) {
		out.push_back(static_cast<std::uint8_t>((value >> (i * 8)) & 0xffU));
	}
}

Keccak256Hash eip712_digest(const Keccak256Hash& domain_separator,
							const Keccak256Hash& struct_hash) {
	std::array<std::uint8_t, 66> encoded{};
	encoded[0] = 0x19;
	encoded[1] = 0x01;
	std::memcpy(encoded.data() + 2, domain_separator.data(), 32);
	std::memcpy(encoded.data() + 34, struct_hash.data(), 32);
	return keccak256(encoded);
}

EIP712Domain select_v2_domain(bool neg_risk, std::uint64_t chain_id, bool exchange_v3) {
	if (exchange_v3)
		return EIP712Domain::exchange_v3(chain_id);
	return neg_risk ? EIP712Domain::neg_risk_exchange_v2(chain_id)
					: EIP712Domain::exchange_v2(chain_id);
}

void append_hex(std::string& out, std::span<const std::uint8_t> bytes) {
	constexpr char kHex[] = "0123456789abcdef";
	out.reserve(out.size() + bytes.size() * 2);
	for (const std::uint8_t byte : bytes) {
		out.push_back(kHex[byte >> 4]);
		out.push_back(kHex[byte & 0x0fU]);
	}
}

} // namespace

// =========================================================================
// Contract Config
// =========================================================================

std::optional<ContractConfig> contract_config(std::uint64_t chain_id, bool neg_risk) {
	if (chain_id != chains::POLYGON && chain_id != chains::AMOY)
		return std::nullopt;
	const bool is_amoy = chain_id == chains::AMOY;
	ContractConfig cfg;
	cfg.exchange =
		Address::from_hex(neg_risk ? contracts::NEG_RISK_EXCHANGE
								   : (is_amoy ? contracts::EXCHANGE_AMOY : contracts::EXCHANGE));
	cfg.exchange_v2 =
		Address::from_hex(neg_risk ? contracts::NEG_RISK_EXCHANGE_V2 : contracts::EXCHANGE_V2);
	cfg.exchange_v3 = Address::from_hex(contracts::EXCHANGE_V3);
	cfg.collateral = Address::from_hex(contracts::COLLATERAL_USDC_V2);
	cfg.conditional_tokens = Address::from_hex(is_amoy ? contracts::CTF_AMOY : contracts::CTF);
	if (neg_risk)
		cfg.neg_risk_adapter = Address::from_hex(contracts::NEG_RISK_ADAPTER);
	return cfg;
}

// =========================================================================
// Type Hash Constants
// =========================================================================

namespace type_hashes {

const Keccak256Hash& eip712_domain() {
	static const Keccak256Hash hash = keccak256("EIP712Domain(string name,string version,uint256 "
												"chainId,address verifyingContract)");
	return hash;
}

const Keccak256Hash& clob_auth() {
	static const Keccak256Hash hash = keccak256("ClobAuth(address address,string timestamp,uint256 "
												"nonce,string message)");
	return hash;
}

const Keccak256Hash& order() {
	static const Keccak256Hash hash =
		keccak256("Order(uint256 salt,address maker,address signer,address "
				  "taker,uint256 tokenId,"
				  "uint256 makerAmount,uint256 takerAmount,uint256 "
				  "expiration,uint256 nonce,"
				  "uint256 feeRateBps,uint8 side,uint8 signatureType)");
	return hash;
}

const Keccak256Hash& order_v2() {
	static const Keccak256Hash hash = keccak256(kOrderV2TypeString);
	return hash;
}

const Keccak256Hash& solady_typed_data_sign() {
	static const Keccak256Hash hash = keccak256(kSoladyTypeString);
	return hash;
}

} // namespace type_hashes

// =========================================================================
// EIP712Domain Implementation
// =========================================================================

Keccak256Hash EIP712Domain::separator_hash() const {
	std::vector<std::uint8_t> encoded;
	encoded.reserve(std::size_t{32} * 5);

	append_bytes32(type_hashes::eip712_domain(), encoded);
	append_bytes32(keccak256(name), encoded);
	append_bytes32(keccak256(version), encoded);
	encode_uint64(chain_id, encoded);
	encode_address(verifying_contract, encoded);

	return keccak256(encoded);
}

EIP712Domain EIP712Domain::clob_auth(std::uint64_t chain_id) {
	return EIP712Domain{
		.name = "ClobAuthDomain", .version = "1", .chain_id = chain_id, .verifying_contract = {}};
}

EIP712Domain EIP712Domain::exchange(std::uint64_t chain_id) {
	const std::string_view contract =
		chain_id == chains::AMOY ? contracts::EXCHANGE_AMOY : contracts::EXCHANGE;
	return EIP712Domain{.name = "Polymarket CTF Exchange",
						.version = "1",
						.chain_id = chain_id,
						.verifying_contract = Address::from_hex(contract)};
}

EIP712Domain EIP712Domain::neg_risk_exchange(std::uint64_t chain_id) {
	return EIP712Domain{.name = "Polymarket CTF Exchange",
						.version = "1",
						.chain_id = chain_id,
						.verifying_contract = Address::from_hex(contracts::NEG_RISK_EXCHANGE)};
}

EIP712Domain EIP712Domain::exchange_v2(std::uint64_t chain_id) {
	return EIP712Domain{.name = "Polymarket CTF Exchange",
						.version = "2",
						.chain_id = chain_id,
						.verifying_contract = Address::from_hex(contracts::EXCHANGE_V2)};
}

EIP712Domain EIP712Domain::neg_risk_exchange_v2(std::uint64_t chain_id) {
	return EIP712Domain{.name = "Polymarket CTF Exchange",
						.version = "2",
						.chain_id = chain_id,
						.verifying_contract = Address::from_hex(contracts::NEG_RISK_EXCHANGE_V2)};
}

EIP712Domain EIP712Domain::exchange_v3(std::uint64_t chain_id) {
	return EIP712Domain{.name = "Polymarket CTF Exchange",
						.version = "3",
						.chain_id = chain_id,
						.verifying_contract = Address::from_hex(contracts::EXCHANGE_V3)};
}

// =========================================================================
// ClobAuth Implementation
// =========================================================================

Keccak256Hash ClobAuth::struct_hash() const {
	std::vector<std::uint8_t> encoded;
	encoded.reserve(std::size_t{32} * 5);

	append_bytes32(type_hashes::clob_auth(), encoded);
	encode_address(address, encoded);
	append_bytes32(keccak256(timestamp), encoded);
	encode_uint64(nonce, encoded);
	append_bytes32(keccak256(message), encoded);

	return keccak256(encoded);
}

Keccak256Hash ClobAuth::type_hash(const EIP712Domain& domain) const {
	return eip712_digest(domain.separator_hash(), struct_hash());
}

// =========================================================================
// Order (V1) Implementation
// =========================================================================

Keccak256Hash Order::struct_hash() const {
	std::vector<std::uint8_t> encoded;
	encoded.reserve(std::size_t{32} * 13);

	append_bytes32(type_hashes::order(), encoded);
	append_bytes32(salt.bytes, encoded);
	encode_address(maker, encoded);
	encode_address(signer, encoded);
	encode_address(taker, encoded);
	append_bytes32(token_id.bytes, encoded);
	append_bytes32(maker_amount.bytes, encoded);
	append_bytes32(taker_amount.bytes, encoded);
	append_bytes32(expiration.bytes, encoded);
	append_bytes32(nonce.bytes, encoded);
	append_bytes32(fee_rate_bps.bytes, encoded);
	encode_uint8(side, encoded);
	encode_uint8(signature_type, encoded);

	return keccak256(encoded);
}

Keccak256Hash Order::type_hash(bool neg_risk, std::uint64_t chain_id) const {
	const EIP712Domain domain =
		neg_risk ? EIP712Domain::neg_risk_exchange(chain_id) : EIP712Domain::exchange(chain_id);
	return eip712_digest(domain.separator_hash(), struct_hash());
}

// =========================================================================
// OrderV2 (V2 / V3) Implementation
// =========================================================================

Keccak256Hash OrderV2::struct_hash() const {
	std::vector<std::uint8_t> encoded;
	encoded.reserve(std::size_t{32} * 12);

	append_bytes32(type_hashes::order_v2(), encoded);
	append_bytes32(salt.bytes, encoded);
	encode_address(maker, encoded);
	encode_address(signer, encoded);
	append_bytes32(token_id.bytes, encoded);
	append_bytes32(maker_amount.bytes, encoded);
	append_bytes32(taker_amount.bytes, encoded);
	encode_uint8(side, encoded);
	encode_uint8(signature_type, encoded);
	append_bytes32(timestamp.bytes, encoded);
	append_bytes32(metadata.bytes, encoded);
	append_bytes32(builder.bytes, encoded);

	return keccak256(encoded);
}

Keccak256Hash OrderV2::type_hash(const EIP712Domain& domain) const {
	return eip712_digest(domain.separator_hash(), struct_hash());
}

Keccak256Hash OrderV2::type_hash(bool neg_risk, std::uint64_t chain_id, bool exchange_v3) const {
	return type_hash(select_v2_domain(neg_risk, chain_id, exchange_v3));
}

// =========================================================================
// Signing Functions
// =========================================================================

Result<Signature> sign_clob_auth(const PrivateKey& key, const ClobAuth& auth,
								 std::uint64_t chain_id) {
	const EIP712Domain domain = EIP712Domain::clob_auth(chain_id);
	return key.sign(auth.type_hash(domain));
}

Result<Signature> sign_order(const PrivateKey& key, const Order& order, bool neg_risk,
							 std::uint64_t chain_id) {
	return key.sign(order.type_hash(neg_risk, chain_id));
}

Result<Signature> sign_order_v2(const PrivateKey& key, const OrderV2& order, bool neg_risk,
								std::uint64_t chain_id, bool exchange_v3) {
	return key.sign(order.type_hash(neg_risk, chain_id, exchange_v3));
}

Result<std::string> sign_order_v2_poly1271(const PrivateKey& key, const OrderV2& order,
										   bool neg_risk, std::uint64_t chain_id,
										   bool exchange_v3) {
	const EIP712Domain app_domain = select_v2_domain(neg_risk, chain_id, exchange_v3);
	const Keccak256Hash app_domain_sep = app_domain.separator_hash();
	const Keccak256Hash contents_hash = order.struct_hash();

	std::vector<std::uint8_t> encoded;
	encoded.reserve(std::size_t{32} * 7);
	append_bytes32(type_hashes::solady_typed_data_sign(), encoded);
	append_bytes32(contents_hash, encoded);
	append_bytes32(keccak256(kDepositWalletName), encoded);
	append_bytes32(keccak256(kDepositWalletVersion), encoded);
	encode_uint64(chain_id, encoded);
	encode_address(order.signer, encoded);
	encoded.insert(encoded.end(), 32, 0); // bytes32 salt = 0

	const Keccak256Hash typed_data_sign_hash = keccak256(encoded);
	const Keccak256Hash digest = eip712_digest(app_domain_sep, typed_data_sign_hash);

	const Result<Signature> inner = key.sign(digest);
	if (!inner)
		return std::unexpected(inner.error());

	std::string wrapped = "0x";
	const std::array<std::uint8_t, 65> sig_bytes = inner->to_bytes();
	append_hex(wrapped, sig_bytes);
	append_hex(wrapped, app_domain_sep);
	append_hex(wrapped, contents_hash);
	append_hex(wrapped, std::span<const std::uint8_t>{
							reinterpret_cast<const std::uint8_t*>(kOrderV2TypeString.data()),
							kOrderV2TypeString.size()});
	const std::uint16_t type_len = static_cast<std::uint16_t>(kOrderV2TypeString.size());
	const std::array<std::uint8_t, 2> len_be{static_cast<std::uint8_t>(type_len >> 8),
											 static_cast<std::uint8_t>(type_len & 0xffU)};
	append_hex(wrapped, len_be);
	return wrapped;
}

} // namespace polymarket::crypto
