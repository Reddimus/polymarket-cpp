#pragma once

/// @file pagination.hpp
/// @brief Pagination utilities for list API endpoints
///
/// Provides cursor-based pagination support matching Polymarket's API style.

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "polymarket/core/error.hpp"

namespace polymarket {

/// Cursor for pagination
struct Cursor {
	std::string value; ///< Opaque cursor token

	/// Whether cursor is empty
	[[nodiscard]] bool empty() const noexcept { return value.empty(); }

	/// Create from string
	static Cursor from(std::string s) { return Cursor{std::move(s)}; }
};

/// Pagination parameters for list requests
struct PaginationParams {
	std::optional<std::int32_t> limit; ///< Maximum items per page
	std::optional<Cursor> cursor;	   ///< Continuation cursor
};

/// Paginated response containing items and cursor for next page
template <typename T>
struct PaginatedResponse {
	std::vector<T> items;			   ///< Current page items
	std::optional<Cursor> next_cursor; ///< Next page cursor if more pages exist

	/// Whether another page is available
	[[nodiscard]] bool has_more() const noexcept {
		return next_cursor.has_value() && !next_cursor->empty();
	}
};

/// Page wrapper (simpler alias used by some APIs)
template <typename T>
using Page = PaginatedResponse<T>;

/// Iterator for paginated results
///
/// Automatically fetches next pages as needed.
template <typename T>
class PaginatedIterator {
public:
	/// Callback fetching a single page given pagination parameters
	using FetchFunction = std::function<Result<PaginatedResponse<T>>(const PaginationParams&)>;

	/// Construct a paginated iterator
	PaginatedIterator(FetchFunction fetch, std::int32_t page_size = 100)
		: fetch_(std::move(fetch)), page_size_(page_size) {}

	/// Fetch the next page of results
	[[nodiscard]] Result<std::vector<T>> next_page() {
		PaginationParams params;
		params.limit = page_size_;
		if (current_cursor_) {
			params.cursor = current_cursor_;
		}

		Result<PaginatedResponse<T>> result = fetch_(params);
		if (!result) {
			return std::unexpected(result.error());
		}

		current_cursor_ = result->next_cursor;
		has_more_ = result->has_more();
		return std::move(result->items);
	}

	/// Check if there are more pages
	[[nodiscard]] bool has_more() const noexcept { return has_more_; }

	/// Fetch all remaining results (use with caution for large datasets)
	[[nodiscard]] Result<std::vector<T>> fetch_all() {
		std::vector<T> all_items;

		do {
			Result<std::vector<T>> page = next_page();
			if (!page) {
				return std::unexpected(page.error());
			}
			all_items.insert(all_items.end(), std::make_move_iterator(page->begin()),
							 std::make_move_iterator(page->end()));
		} while (has_more_);

		return all_items;
	}

private:
	FetchFunction fetch_;
	std::int32_t page_size_;
	std::optional<Cursor> current_cursor_;
	bool has_more_{true};
};

namespace detail {
/// Escape cursor bytes outside the RFC 3986 unreserved set for one query parameter.
[[nodiscard]] inline std::string percent_encode_query_value(std::string_view input) {
	constexpr char kHex[] = "0123456789ABCDEF";
	std::string encoded;
	encoded.reserve(input.size());
	for (const unsigned char c : input) {
		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
			c == '-' || c == '_' || c == '.' || c == '~') {
			encoded.push_back(static_cast<char>(c));
		} else {
			encoded.push_back('%');
			encoded.push_back(kHex[c >> 4]);
			encoded.push_back(kHex[c & 0x0fU]);
		}
	}
	return encoded;
}
} // namespace detail

/// Build query string with pagination parameters
[[nodiscard]] inline std::string build_paginated_query(std::string_view base_path,
													   const PaginationParams& params) {
	std::string query{base_path};
	bool has_params = (base_path.find('?') != std::string_view::npos);

	if (params.limit) {
		query += has_params ? "&" : "?";
		query += "limit=" + std::to_string(*params.limit);
		has_params = true;
	}

	if (params.cursor && !params.cursor->empty()) {
		query += has_params ? "&" : "?";
		query += "next_cursor=" + detail::percent_encode_query_value(params.cursor->value);
	}

	return query;
}

} // namespace polymarket
