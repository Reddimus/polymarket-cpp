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

void write_bytes32(std::span<std::uint8_t> out, std::size_t offset,
				   const std::array<std::uint8_t, 32>& value) {
	std::memcpy(out.data() + offset, value.data(), 32);
}

void write_address(std::span<std::uint8_t> out, std::size_t offset, const Address& addr) {
	std::memset(out.data() + offset, 0, 12);
	std::memcpy(out.data() + offset + 12, addr.bytes.data(), 20);
}

void write_uint8(std::span<std::uint8_t> out, std::size_t offset, std::uint8_t value) {
	std::memset(out.data() + offset, 0, 31);
	out[offset + 31] = value;
}

void write_uint64(std::span<std::uint8_t> out, std::size_t offset, std::uint64_t value) {
	std::memset(out.data() + offset, 0, 24);
	for (int i = 0; i < 8; ++i) {
		out[offset + 24 + static_cast<std::size_t>(i)] =
			static_cast<std::uint8_t>((value >> ((7 - i) * 8)) & 0xffU);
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

const Keccak256Hash& eip712_domain_no_contract() {
	static const Keccak256Hash hash =
		keccak256("EIP712Domain(string name,string version,uint256 chainId)");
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
	if (verifying_contract.is_zero()) {
		std::array<std::uint8_t, std::size_t{32} * 4> encoded{};
		write_bytes32(encoded, 0, type_hashes::eip712_domain_no_contract());
		write_bytes32(encoded, 32, keccak256(name));
		write_bytes32(encoded, 64, keccak256(version));
		write_uint64(encoded, 96, chain_id);
		return keccak256(encoded);
	}
	std::array<std::uint8_t, std::size_t{32} * 5> encoded{};
	write_bytes32(encoded, 0, type_hashes::eip712_domain());
	write_bytes32(encoded, 32, keccak256(name));
	write_bytes32(encoded, 64, keccak256(version));
	write_uint64(encoded, 96, chain_id);
	write_address(encoded, 128, verifying_contract);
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
	std::array<std::uint8_t, std::size_t{32} * 5> encoded{};
	write_bytes32(encoded, 0, type_hashes::clob_auth());
	write_address(encoded, 32, address);
	write_bytes32(encoded, 64, keccak256(timestamp));
	write_uint64(encoded, 96, nonce);
	write_bytes32(encoded, 128, keccak256(message));
	return keccak256(encoded);
}

Keccak256Hash ClobAuth::type_hash(const EIP712Domain& domain) const {
	return eip712_digest(domain.separator_hash(), struct_hash());
}

// =========================================================================
// Order (V1) Implementation
// =========================================================================

Keccak256Hash Order::struct_hash() const {
	std::array<std::uint8_t, std::size_t{32} * 13> encoded{};
	write_bytes32(encoded, 0, type_hashes::order());
	write_bytes32(encoded, 32, salt.bytes);
	write_address(encoded, 64, maker);
	write_address(encoded, 96, signer);
	write_address(encoded, 128, taker);
	write_bytes32(encoded, 160, token_id.bytes);
	write_bytes32(encoded, 192, maker_amount.bytes);
	write_bytes32(encoded, 224, taker_amount.bytes);
	write_bytes32(encoded, 256, expiration.bytes);
	write_bytes32(encoded, 288, nonce.bytes);
	write_bytes32(encoded, 320, fee_rate_bps.bytes);
	write_uint8(encoded, 352, side);
	write_uint8(encoded, 384, signature_type);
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
	std::array<std::uint8_t, std::size_t{32} * 12> encoded{};
	write_bytes32(encoded, 0, type_hashes::order_v2());
	write_bytes32(encoded, 32, salt.bytes);
	write_address(encoded, 64, maker);
	write_address(encoded, 96, signer);
	write_bytes32(encoded, 128, token_id.bytes);
	write_bytes32(encoded, 160, maker_amount.bytes);
	write_bytes32(encoded, 192, taker_amount.bytes);
	write_uint8(encoded, 224, side);
	write_uint8(encoded, 256, signature_type);
	write_bytes32(encoded, 288, timestamp.bytes);
	write_bytes32(encoded, 320, metadata.bytes);
	write_bytes32(encoded, 352, builder.bytes);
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
	if (order.signer.is_zero() || order.signer != order.maker) {
		return std::unexpected(
			Error::validation("Poly1271 order requires non-zero signer matching maker"));
	}
	const EIP712Domain app_domain = select_v2_domain(neg_risk, chain_id, exchange_v3);
	const Keccak256Hash app_domain_sep = app_domain.separator_hash();
	const Keccak256Hash contents_hash = order.struct_hash();

	std::array<std::uint8_t, std::size_t{32} * 7> encoded{};
	write_bytes32(encoded, 0, type_hashes::solady_typed_data_sign());
	write_bytes32(encoded, 32, contents_hash);
	write_bytes32(encoded, 64, keccak256(kDepositWalletName));
	write_bytes32(encoded, 96, keccak256(kDepositWalletVersion));
	write_uint64(encoded, 128, chain_id);
	write_address(encoded, 160, order.signer);
	// bytes32 salt at [192..224) stays zeroed.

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
