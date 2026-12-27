/// @file hmac.cpp
/// @brief HMAC-SHA256 and base64 encoding for L2 authentication

#include "polymarket/crypto/hmac.hpp"

#include <array>
#include <cstring>
#include <limits>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>

namespace polymarket::crypto {

namespace {

// Base64 encoding table (standard)
constexpr char BASE64_TABLE[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

// URL-safe base64 encoding table
constexpr char BASE64URL_TABLE[] =
	"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

std::string base64_encode_impl(std::span<const std::uint8_t> data, const char* table, bool pad) {
	std::string result;
	result.reserve((data.size() + 2) / 3 * 4);

	size_t i = 0;
	while (i + 2 < data.size()) {
		std::uint32_t n = (static_cast<std::uint32_t>(data[i]) << 16) |
						  (static_cast<std::uint32_t>(data[i + 1]) << 8) |
						  static_cast<std::uint32_t>(data[i + 2]);
		result += table[(n >> 18) & 0x3f];
		result += table[(n >> 12) & 0x3f];
		result += table[(n >> 6) & 0x3f];
		result += table[n & 0x3f];
		i += 3;
	}

	if (i + 1 == data.size()) {
		std::uint32_t n = static_cast<std::uint32_t>(data[i]) << 16;
		result += table[(n >> 18) & 0x3f];
		result += table[(n >> 12) & 0x3f];
		if (pad) {
			result += "==";
		}
	} else if (i + 2 == data.size()) {
		std::uint32_t n = (static_cast<std::uint32_t>(data[i]) << 16) |
						  (static_cast<std::uint32_t>(data[i + 1]) << 8);
		result += table[(n >> 18) & 0x3f];
		result += table[(n >> 12) & 0x3f];
		result += table[(n >> 6) & 0x3f];
		if (pad) {
			result += '=';
		}
	}

	return result;
}

Result<std::vector<std::uint8_t>> base64_decode_impl(std::string_view encoded, bool url_safe) {
	// Build decode table
	std::array<int, 256> decode_table{};
	decode_table.fill(-1);

	const char* table = url_safe ? BASE64URL_TABLE : BASE64_TABLE;
	for (int i = 0; i < 64; ++i) {
		decode_table[static_cast<unsigned char>(table[i])] = i;
	}

	std::vector<std::uint8_t> result;
	result.reserve(encoded.size() * 3 / 4);

	std::uint32_t buffer = 0;
	int bits = 0;
	std::size_t digits = 0;
	std::size_t padding = 0;

	for (const char c : encoded) {
		if (c == ' ' || c == '\n' || c == '\r' || c == '\t') {
			continue;
		}
		if (c == '=') {
			++padding;
			if (padding > 2) {
				if (!result.empty()) {
					OPENSSL_cleanse(result.data(), result.size());
				}
				return std::unexpected(Error::parse("Invalid base64 padding"));
			}
			continue;
		}
		if (padding > 0) {
			if (!result.empty()) {
				OPENSSL_cleanse(result.data(), result.size());
			}
			return std::unexpected(Error::parse("Invalid base64 padding"));
		}

		const int value = decode_table[static_cast<unsigned char>(c)];
		if (value < 0) {
			if (!result.empty()) {
				OPENSSL_cleanse(result.data(), result.size());
			}
			return std::unexpected(Error::parse("Invalid base64 character"));
		}

		buffer = (buffer << 6) | static_cast<std::uint32_t>(value);
		bits += 6;
		++digits;

		if (bits >= 8) {
			bits -= 8;
			result.push_back(static_cast<std::uint8_t>((buffer >> bits) & 0xffU));
		}
	}

	if (digits % 4 == 1 || (padding > 0 && (digits + padding) % 4 != 0)) {
		if (!result.empty()) {
			OPENSSL_cleanse(result.data(), result.size());
		}
		return std::unexpected(Error::parse("Invalid base64 length"));
	}

	return result;
}

Result<std::vector<std::uint8_t>> decode_l2_secret(std::string_view api_secret) {
	Result<std::vector<std::uint8_t>> decoded = base64url_decode(api_secret);
	if (!decoded) {
		decoded = base64_decode(api_secret);
	}
	if (!decoded) {
		return std::unexpected(decoded.error());
	}
	if (decoded->empty()) {
		return std::unexpected(Error::validation("API secret must not be empty"));
	}
	return decoded;
}

} // anonymous namespace

Result<HmacSha256Hash> hmac_sha256(std::span<const std::uint8_t> key,
								   std::span<const std::uint8_t> message) {
	if (key.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
		return std::unexpected(Error::validation("HMAC key too large"));
	}
	HmacSha256Hash result{};
	unsigned int len = 0;

	unsigned char* hmac = HMAC(EVP_sha256(), key.data(), static_cast<int>(key.size()),
							   message.data(), message.size(), result.data(), &len);

	if (!hmac || len != 32) {
		return std::unexpected(Error::crypto("HMAC-SHA256 failed"));
	}

	return result;
}

std::string base64url_encode(std::span<const std::uint8_t> data) {
	return base64_encode_impl(data, BASE64URL_TABLE, false);
}

Result<std::vector<std::uint8_t>> base64url_decode(std::string_view encoded) {
	return base64_decode_impl(encoded, true);
}

std::string base64_encode(std::span<const std::uint8_t> data) {
	return base64_encode_impl(data, BASE64_TABLE, true);
}

Result<std::vector<std::uint8_t>> base64_decode(std::string_view encoded) {
	return base64_decode_impl(encoded, false);
}

Result<std::string> generate_l2_signature(std::string_view api_secret, std::string_view timestamp,
										  std::string_view method, std::string_view path,
										  std::string_view body) {
	// Decode the URL-safe or standard base64 secret
	Result<std::vector<std::uint8_t>> secret_bytes = decode_l2_secret(api_secret);
	if (!secret_bytes) {
		return std::unexpected(secret_bytes.error());
	}

	// Build the message: timestamp + method + path + body
	std::string message;
	message.reserve(timestamp.size() + method.size() + path.size() + body.size());
	message += timestamp;
	message += method;
	message += path;
	message += body;

	// Compute HMAC and zeroize the decoded secret immediately
	const Result<HmacSha256Hash> hmac =
		hmac_sha256(*secret_bytes, std::span{reinterpret_cast<const std::uint8_t*>(message.data()),
											 message.size()});
	OPENSSL_cleanse(secret_bytes->data(), secret_bytes->size());
	if (!hmac) {
		return std::unexpected(hmac.error());
	}

	// Polymarket CLOB L2 expects padded URL-safe base64 (44 chars with trailing '=').
	return base64_encode_impl(*hmac, BASE64URL_TABLE, true);
}

} // namespace polymarket::crypto
