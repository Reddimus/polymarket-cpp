#pragma once

/// @file eip712.hpp
/// @brief EIP-712 Typed Structured Data Hashing and Signing
///
/// Implements the EIP-712 standard for signing structured data required by
/// Polymarket CLOB L1 authentication and Exchange V1, V2, and V3 orders.
///
/// Reference: https://eips.ethereum.org/EIPS/eip-712

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "polymarket/core/error.hpp"
#include "polymarket/core/types.hpp"
#include "polymarket/crypto/keccak.hpp"
#include "polymarket/crypto/secp256k1.hpp"

namespace polymarket::crypto {

/// Chain ID constants for supported EVM networks
namespace chains {
/// Polygon PoS mainnet chain ID
inline constexpr std::uint64_t POLYGON = 137;
/// Polygon Amoy testnet chain ID
inline constexpr std::uint64_t AMOY = 80002;
} // namespace chains

/// Contract addresses for Polymarket V1, V2, and V3 exchanges
namespace contracts {
/// Legacy V1 standard CTF Exchange on Polygon mainnet
inline constexpr std::string_view EXCHANGE = "0x4bFb41d5B3570DeFd03C39a9A4D8dE6Bd8B8982E";
/// Legacy V1 standard CTF Exchange on Polygon Amoy testnet
inline constexpr std::string_view EXCHANGE_AMOY = "0xdFE02Eb6733538f8Ea35D585af8DE5958AD99E40";
/// Legacy V1 NegRisk CTF Exchange on Polygon and Amoy
inline constexpr std::string_view NEG_RISK_EXCHANGE = "0xC5d563A36AE78145C45a50134d48A1215220f80a";
/// Conditional Token Framework on Polygon mainnet
inline constexpr std::string_view CTF = "0x4D97DCd97eC945f40cF65F87097ACe5EA0476045";
/// Conditional Token Framework on Polygon Amoy testnet
inline constexpr std::string_view CTF_AMOY = "0x69308FB512518e39F9b16112fA8d994F4e2Bf8bB";
/// NegRisk Adapter contract on Polygon and Amoy
inline constexpr std::string_view NEG_RISK_ADAPTER = "0xd91E80cF2E7be2e162c6513ceD06f1dD0dA35296";
/// Legacy V1 USDC.e collateral on Polygon
inline constexpr std::string_view USDC = "0x2791Bca1f2de4661ED88A30C99A7a9449Aa84174";
/// CLOB V2 standard CTF Exchange on Polygon and Amoy
inline constexpr std::string_view EXCHANGE_V2 = "0xE111180000d2663C0091e4f400237545B87B996B";
/// CLOB V2 NegRisk CTF Exchange on Polygon and Amoy
inline constexpr std::string_view NEG_RISK_EXCHANGE_V2 =
	"0xe2222d279d744050d28e00520010520000310F59";
/// Exchange V3 verifying contract for position-backed orders on Polygon and Amoy
inline constexpr std::string_view EXCHANGE_V3 = "0xe3333700cA9d93003F00f0F71f8515005F6c00Aa";
/// CLOB V2 collateral USDC contract on Polygon and Amoy
inline constexpr std::string_view COLLATERAL_USDC_V2 = "0xC011a7E12a19f7B1f670d46F03B03f3342E82DFB";
} // namespace contracts

/// Deployed contract addresses for a chain and market risk mode
struct ContractConfig {
	Address exchange;						 ///< V1 exchange contract
	Address exchange_v2;					 ///< V2 exchange contract
	Address exchange_v3;					 ///< V3 position exchange contract
	Address collateral;						 ///< V2 collateral USDC contract
	Address conditional_tokens;				 ///< Conditional Token Framework contract
	std::optional<Address> neg_risk_adapter; ///< NegRisk adapter (set only for neg-risk markets)
};

/// Resolve contract addresses for Polygon (137) or Amoy (80002)
/// @param chain_id EVM chain ID
/// @param neg_risk Whether the market uses the NegRisk adapter
/// @return Contract configuration if chain_id is supported
[[nodiscard]] std::optional<ContractConfig> contract_config(std::uint64_t chain_id,
															bool neg_risk = false);

/// EIP-712 Domain Separator fields
struct EIP712Domain {
	std::string name;			///< Domain name (e.g., "Polymarket CTF Exchange")
	std::string version;		///< Domain version ("1", "2", or "3")
	std::uint64_t chain_id{0};	///< EVM chain ID (137 for Polygon, 80002 for Amoy)
	Address verifying_contract; ///< Verifying contract address (zero for ClobAuth)

	/// Compute the EIP-712 domain separator hash
	[[nodiscard]] Keccak256Hash separator_hash() const;

	/// Polymarket CLOB Auth domain (for L1 authentication)
	static EIP712Domain clob_auth(std::uint64_t chain_id = chains::POLYGON);

	/// Polymarket V1 Exchange domain (legacy order signing)
	static EIP712Domain exchange(std::uint64_t chain_id = chains::POLYGON);

	/// Polymarket V1 NegRisk Exchange domain (legacy neg-risk orders)
	static EIP712Domain neg_risk_exchange(std::uint64_t chain_id = chains::POLYGON);

	/// Polymarket V2 Exchange domain (domain version "2")
	static EIP712Domain exchange_v2(std::uint64_t chain_id = chains::POLYGON);

	/// Polymarket V2 NegRisk Exchange domain (domain version "2")
	static EIP712Domain neg_risk_exchange_v2(std::uint64_t chain_id = chains::POLYGON);

	/// Polymarket V3 Exchange domain for position-backed orders (domain version "3")
	static EIP712Domain exchange_v3(std::uint64_t chain_id = chains::POLYGON);
};

/// ClobAuth struct for L1 authentication
struct ClobAuth {
	Address address;		///< Wallet address
	std::string timestamp;	///< Unix seconds text
	std::uint64_t nonce{0}; ///< Replay nonce
	std::string message{
		"This message attests that I control the given wallet"}; ///< Attestation text

	/// Compute the struct hash
	[[nodiscard]] Keccak256Hash struct_hash() const;

	/// Compute the full EIP-712 digest (domain separator + struct hash)
	[[nodiscard]] Keccak256Hash type_hash(const EIP712Domain& domain) const;
};

/// Legacy V1 Order struct for CLOB order signing
struct Order {
	uint256_t salt;					///< Unique order salt
	Address maker;					///< Maker/funder address
	Address signer;					///< Signing EOA address
	Address taker;					///< Restricted taker address (zero for public)
	uint256_t token_id;				///< Conditional token ID
	uint256_t maker_amount;			///< Maker asset amount (6 decimals)
	uint256_t taker_amount;			///< Taker asset amount (6 decimals)
	uint256_t expiration;			///< Expiration timestamp in Unix seconds
	uint256_t nonce;				///< On-chain cancel nonce
	uint256_t fee_rate_bps;			///< Fee rate in basis points
	std::uint8_t side{0};			///< 0 = BUY, 1 = SELL
	std::uint8_t signature_type{0}; ///< 0 = EOA, 1 = Proxy, 2 = GnosisSafe

	/// Compute the V1 struct hash
	[[nodiscard]] Keccak256Hash struct_hash() const;

	/// Compute the full V1 EIP-712 digest for signing
	/// @param neg_risk If true, uses V1 NegRisk Exchange domain
	/// @param chain_id EVM chain ID (default: Polygon 137)
	[[nodiscard]] Keccak256Hash type_hash(bool neg_risk,
										  std::uint64_t chain_id = chains::POLYGON) const;
};

/// CLOB V2 / Exchange V3 Order struct for EIP-712 signing
///
/// Matches Polymarket CTF Exchange V2 and Exchange V3 on-chain EIP-712 struct
/// definitions. Note that `expiration` is NOT part of the EIP-712 `struct_hash`;
/// it travels on the wire JSON order object alongside the signed fields.
struct OrderV2 {
	uint256_t salt;					///< Unique order salt (<= 2^53 - 1 for JSON safety)
	Address maker;					///< Maker/funder address
	Address signer;					///< Signer address (equals maker for Poly1271)
	uint256_t token_id;				///< Token ID (V2) or position ID (V3)
	uint256_t maker_amount;			///< Maker asset amount (6 decimals)
	uint256_t taker_amount;			///< Taker asset amount (6 decimals)
	std::uint8_t side{0};			///< 0 = BUY, 1 = SELL
	std::uint8_t signature_type{0}; ///< 0 = EOA, 1 = Proxy, 2 = GnosisSafe, 3 = Poly1271
	uint256_t timestamp;			///< Creation timestamp in Unix milliseconds
	Bytes32 metadata;				///< 32-byte order metadata (default zero)
	Bytes32 builder;				///< 32-byte builder attribution code (default zero)
	uint256_t expiration;			///< Out-of-struct expiration (Unix seconds; 0 = none)

	/// Compute the V2/V3 EIP-712 struct hash (excludes out-of-struct expiration)
	[[nodiscard]] Keccak256Hash struct_hash() const;

	/// Compute the full EIP-712 signing digest for an explicit domain
	[[nodiscard]] Keccak256Hash type_hash(const EIP712Domain& domain) const;

	/// Compute the full EIP-712 signing digest for V2 or V3 exchange domains
	/// @param neg_risk If true (and not exchange_v3), uses V2 NegRisk Exchange
	/// @param chain_id EVM chain ID (137 Polygon, 80002 Amoy)
	/// @param exchange_v3 If true, uses Exchange V3 domain (version "3")
	[[nodiscard]] Keccak256Hash type_hash(bool neg_risk = false,
										  std::uint64_t chain_id = chains::POLYGON,
										  bool exchange_v3 = false) const;
};

/// Order side enum
enum class Side : std::uint8_t {
	Buy = 0,  ///< Buy outcome tokens
	Sell = 1, ///< Sell outcome tokens
};

/// Signature type enum
enum class SignatureType : std::uint8_t {
	EOA = 0,		///< Direct EOA wallet signature
	Proxy = 1,		///< Magic Link / Proxy wallet
	GnosisSafe = 2, ///< Gnosis Safe multisig wallet
	Poly1271 = 3,	///< EIP-1271 deposit wallet smart-contract signature (V2/V3 only)
};

/// Order time-in-force type enum
enum class OrderType {
	GTC, ///< Good 'til Cancelled
	FOK, ///< Fill or Kill
	GTD, ///< Good 'til Date
	FAK, ///< Fill and Kill
};

/// Convert OrderType to API string
[[nodiscard]] inline std::string_view to_string(OrderType type) {
	switch (type) {
		case OrderType::GTC:
			return "GTC";
		case OrderType::FOK:
			return "FOK";
		case OrderType::GTD:
			return "GTD";
		case OrderType::FAK:
			return "FAK";
	}
	return "GTC";
}

/// Sign a ClobAuth struct for L1 authentication
[[nodiscard]] Result<Signature> sign_clob_auth(const PrivateKey& key, const ClobAuth& auth,
											   std::uint64_t chain_id = chains::POLYGON);

/// Sign a legacy V1 Order struct
[[nodiscard]] Result<Signature> sign_order(const PrivateKey& key, const Order& order, bool neg_risk,
										   std::uint64_t chain_id = chains::POLYGON);

/// Sign a V2/V3 OrderV2 struct with an ECDSA private key (EOA, Proxy, or GnosisSafe)
[[nodiscard]] Result<Signature> sign_order_v2(const PrivateKey& key, const OrderV2& order,
											  bool neg_risk = false,
											  std::uint64_t chain_id = chains::POLYGON,
											  bool exchange_v3 = false);

/// Sign a V2/V3 OrderV2 struct using the Solady EIP-1271 deposit wallet envelope
/// @return 0x-prefixed wrapped hex signature for SignatureType::Poly1271 orders
[[nodiscard]] Result<std::string>
sign_order_v2_poly1271(const PrivateKey& key, const OrderV2& order, bool neg_risk = false,
					   std::uint64_t chain_id = chains::POLYGON, bool exchange_v3 = false);

/// Precomputed EIP-712 type hash constants
namespace type_hashes {
/// keccak256("EIP712Domain(string name,string version,uint256 chainId,address verifyingContract)")
[[nodiscard]] const Keccak256Hash& eip712_domain();

/// keccak256("ClobAuth(address address,string timestamp,uint256 nonce,string message)")
[[nodiscard]] const Keccak256Hash& clob_auth();

/// V1 Order typeHash (12 fields including taker, expiration, nonce, feeRateBps)
[[nodiscard]] const Keccak256Hash& order();

/// V2/V3 Order typeHash (11 fields including timestamp, metadata, builder)
[[nodiscard]] const Keccak256Hash& order_v2();

/// Solady TypedDataSign typeHash for Poly1271 deposit-wallet signatures
[[nodiscard]] const Keccak256Hash& solady_typed_data_sign();
} // namespace type_hashes

} // namespace polymarket::crypto
