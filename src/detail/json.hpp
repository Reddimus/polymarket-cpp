#pragma once

#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <glaze/glaze.hpp>
#include <glaze/json/generic.hpp>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>

#include "polymarket/core/error.hpp"
#include "polymarket/core/types.hpp"

namespace polymarket::detail {

struct ReadOptions : glz::opts {
	bool validate_trailing_whitespace = true;
};

struct WriteOptions : glz::opts {
	bool skip_null_members = true;
};

inline constexpr ReadOptions kReadOptions{{.null_terminated = false}};
inline constexpr ReadOptions kLenientReadOptions{
	{.null_terminated = false, .error_on_unknown_keys = false}};
inline constexpr WriteOptions kWriteOptions{{.skip_null_members = true}};

template <class Integer>
bool exact_integer(const glz::generic_u64& value, Integer& out) {
	if (const std::uint64_t* number = value.get_if<std::uint64_t>()) {
		if (*number > static_cast<std::uint64_t>(std::numeric_limits<Integer>::max())) {
			return false;
		}
		out = static_cast<Integer>(*number);
		return true;
	}
	if (const std::int64_t* number = value.get_if<std::int64_t>()) {
		if constexpr (std::is_unsigned_v<Integer>) {
			if (*number < 0 ||
				static_cast<std::uint64_t>(*number) > std::numeric_limits<Integer>::max()) {
				return false;
			}
		} else if (*number < std::numeric_limits<Integer>::min() ||
				   *number > std::numeric_limits<Integer>::max()) {
			return false;
		}
		out = static_cast<Integer>(*number);
		return true;
	}
	if (const double* number = value.get_if<double>()) {
		const double upper = std::ldexp(1.0, std::numeric_limits<Integer>::digits);
		const double lower = std::is_unsigned_v<Integer> ? 0.0 : -upper;
		if (!std::isfinite(*number) || *number < lower || *number >= upper ||
			std::trunc(*number) != *number) {
			return false;
		}
		out = static_cast<Integer>(*number);
		return true;
	}
	return false;
}

inline bool valid_path_segment(std::string_view segment) noexcept {
	return !segment.empty() && segment != "." && segment != "..";
}

inline std::string trim_trailing_slash(std::string_view url) {
	while (!url.empty() && url.back() == '/')
		url.remove_suffix(1);
	return std::string(url);
}

inline Result<glz::generic_u64> parse_generic(std::string_view text) {
	glz::generic_u64 root{};
	const glz::error_ctx ec = glz::read<kReadOptions>(root, text);
	if (ec)
		return std::unexpected(Error::parse(glz::format_error(ec, text)));
	return root;
}

template <class T>
Result<T> read_json_typed(std::string_view text) {
	T value{};
	const glz::error_ctx ec = glz::read<kLenientReadOptions>(value, text);
	if (ec)
		return std::unexpected(Error::parse(glz::format_error(ec, text)));
	return value;
}

template <class T>
Result<std::string> write_json_typed(const T& value) {
	std::string out;
	const glz::error_ctx ec = glz::write<kWriteOptions>(value, out);
	if (ec)
		return std::unexpected(Error::parse("Failed to serialize JSON payload"));
	return out;
}

inline const glz::generic_u64* find_field(const glz::generic_u64& node, std::string_view key) {
	if (!node.is_object())
		return nullptr;
	const glz::generic_u64::object_t& obj = node.get_object();
	const auto it = obj.find(key);
	return it == obj.end() ? nullptr : &it->second;
}

inline std::optional<std::string> opt_string(const glz::generic_u64& node, std::string_view key) {
	const glz::generic_u64* v = find_field(node, key);
	if (!v || !v->is_string())
		return std::nullopt;
	return v->get<std::string>();
}

inline std::string str_or_empty(const glz::generic_u64& node, std::string_view key) {
	return opt_string(node, key).value_or("");
}

inline std::optional<bool> opt_bool(const glz::generic_u64& node, std::string_view key) {
	const glz::generic_u64* v = find_field(node, key);
	if (!v || !v->is_boolean())
		return std::nullopt;
	return v->get<bool>();
}

inline std::optional<std::int64_t> parse_i64(const glz::generic_u64& value) {
	std::int64_t number = 0;
	if (value.is_string()) {
		const std::string& input = value.get<std::string>();
		const std::from_chars_result parsed =
			std::from_chars(input.data(), input.data() + input.size(), number);
		if (parsed.ec != std::errc{} || parsed.ptr != input.data() + input.size())
			return std::nullopt;
		return number;
	}
	if (exact_integer(value, number))
		return number;
	return std::nullopt;
}

inline std::optional<std::int64_t> opt_i64(const glz::generic_u64& node, std::string_view key) {
	const glz::generic_u64* v = find_field(node, key);
	return v ? parse_i64(*v) : std::nullopt;
}

inline std::optional<double> opt_double(const glz::generic_u64& node, std::string_view key) {
	const glz::generic_u64* v = find_field(node, key);
	if (!v)
		return std::nullopt;
	if (v->is_number())
		return v->as_number();
	if (v->is_string()) {
		const std::string& text = v->get<std::string>();
		if (text.empty())
			return std::nullopt;
		if (!std::isspace(static_cast<unsigned char>(text.front())) &&
			!std::isspace(static_cast<unsigned char>(text.back()))) {
			double out = 0.0;
			if (!glz::read<kReadOptions>(out, text) && std::isfinite(out)) {
				return out;
			}
		}
	}
	return std::nullopt;
}

inline Result<Decimal> parse_decimal(const glz::generic_u64& value, std::string_view label) {
	try {
		if (value.is_string())
			return Decimal::from_string(value.get<std::string>());
		if (value.is_number())
			return Decimal::from_double(value.as_number());
	} catch (const std::exception&) {
		return std::unexpected(Error::parse("Invalid decimal field: " + std::string(label)));
	}
	return std::unexpected(Error::parse("Missing or invalid decimal field: " + std::string(label)));
}

inline Result<Decimal> req_decimal(const glz::generic_u64& node, std::string_view key) {
	const glz::generic_u64* v = find_field(node, key);
	if (!v)
		return std::unexpected(Error::parse("Missing decimal field: " + std::string(key)));
	return parse_decimal(*v, key);
}

inline Decimal decimal_or_zero(const glz::generic_u64& node, std::string_view key) {
	const glz::generic_u64* v = find_field(node, key);
	if (!v || v->is_null())
		return Decimal::ZERO;
	const Result<Decimal> parsed = parse_decimal(*v, key);
	return parsed ? *parsed : Decimal::ZERO;
}

inline Result<uint256_t> parse_uint256_text(std::string_view text) {
	try {
		if (text.starts_with("0x") || text.starts_with("0X"))
			return uint256_t::from_hex(text);
		return uint256_t::from_string(text);
	} catch (const std::exception&) {
		return std::unexpected(Error::parse("Invalid uint256 value"));
	}
}

} // namespace polymarket::detail
