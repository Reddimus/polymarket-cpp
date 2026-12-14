/// @file http/client.hpp
/// @brief HTTP client wrapper using libcurl

#pragma once

#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "polymarket/core/error.hpp"

namespace polymarket::http {

/// HTTP method; DEL avoids the Windows DELETE macro.
enum class Method {
	GET,   ///< HTTP GET
	POST,  ///< HTTP POST
	PUT,   ///< HTTP PUT
	DEL,   ///< HTTP DELETE
	PATCH, ///< HTTP PATCH
};

/// Convert method to string
constexpr std::string_view method_to_string(Method method) {
	switch (method) {
		case Method::GET:
			return "GET";
		case Method::POST:
			return "POST";
		case Method::PUT:
			return "PUT";
		case Method::DEL:
			return "DELETE";
		case Method::PATCH:
			return "PATCH";
	}
	return "GET";
}

/// HTTP response
struct Response {
	int status_code{0};							///< HTTP status code
	std::map<std::string, std::string> headers; ///< Lowercase response headers
	std::string body;							///< Response body bytes

	/// Check if response indicates success (2xx)
	[[nodiscard]] bool is_success() const { return status_code >= 200 && status_code < 300; }

	/// Check if response indicates client error (4xx)
	[[nodiscard]] bool is_client_error() const { return status_code >= 400 && status_code < 500; }

	/// Check if response indicates server error (5xx)
	[[nodiscard]] bool is_server_error() const { return status_code >= 500 && status_code < 600; }

	/// Check if response indicates rate limiting (429)
	[[nodiscard]] bool is_rate_limited() const { return status_code == 429; }
};

/// HTTP request configuration
struct Request {
	Method method{Method::GET};					///< HTTP verb
	std::string url;							///< Target URL
	std::map<std::string, std::string> headers; ///< Custom request headers
	std::string body;							///< Request body payload
	/// Zero inherits ClientConfig::default_timeout.
	std::chrono::milliseconds timeout{0};

	/// Add a header
	Request& header(std::string_view name, std::string_view value) {
		headers[std::string(name)] = std::string(value);
		return *this;
	}

	/// Set JSON content type
	Request& json_content() {
		headers["Content-Type"] = "application/json";
		return *this;
	}

	/// Set the request body
	Request& set_body(std::string_view data) {
		body = std::string(data);
		return *this;
	}
};

/// URL query string builder
class QueryBuilder {
public:
	///@{ Append a query parameter
	QueryBuilder& add(std::string_view key, std::string_view value);
	QueryBuilder& add(std::string_view key, int64_t value);
	QueryBuilder& add(std::string_view key, double value);
	QueryBuilder& add_if(bool condition, std::string_view key, std::string_view value);
	///@}

	/// Build the query string (including leading '?')
	[[nodiscard]] std::string build() const;

	/// Check if empty
	[[nodiscard]] bool empty() const { return params_.empty(); }

private:
	std::vector<std::pair<std::string, std::string>> params_;
};

/// HTTP client configuration
struct ClientConfig {
	std::chrono::milliseconds default_timeout{30000}; ///< Default total request timeout
	std::chrono::milliseconds connect_timeout{10000}; ///< TCP/TLS connection timeout
	bool tcp_nodelay{true};							  ///< Enable TCP_NODELAY
	bool tcp_keepalive{true};						  ///< Enable TCP keep-alive probes
	std::chrono::seconds keepalive_interval{60};	  ///< Keep-alive idle and probe interval
	bool follow_redirects{true};					///< Follow 3xx redirects when no custom headers
	int max_redirects{5};							///< Maximum redirect hops
	std::optional<std::string> proxy_url{};			///< Optional proxy URL
	std::optional<std::string> proxy_username{};	///< Optional proxy username
	std::optional<std::string> proxy_password{};	///< Optional proxy password
	std::string user_agent{"polymarket-cpp/0.6.0"}; ///< HTTP User-Agent header value
	/// Decompressed body limit; zero disables it.
	std::size_t max_response_bytes{std::size_t{64} * 1024 * 1024};
};

/// Libcurl client. Externally synchronize concurrent use.
class Client {
public:
	/// Optional eager initialization; clients initialize automatically.
	static void global_init();

	/// Compatibility no-op; the runtime outlives all clients.
	static void global_cleanup();

	/// Create a new HTTP client
	explicit Client(ClientConfig config = {});
	/// Destructor
	~Client();

	Client(const Client&) = delete;
	Client& operator=(const Client&) = delete;
	/// Move constructor
	Client(Client&&) noexcept;
	/// Move assignment operator
	Client& operator=(Client&&) noexcept;

	/// Execute an HTTP request
	[[nodiscard]] Result<Response> execute(const Request& request);

	///@{ Convenience HTTP verb methods
	[[nodiscard]] Result<Response> get(std::string_view url);
	[[nodiscard]] Result<Response> post(std::string_view url, std::string_view body);
	[[nodiscard]] Result<Response> del(std::string_view url);
	///@}

	/// Get the underlying config
	[[nodiscard]] const ClientConfig& config() const { return config_; }

	/// Set a default header that will be sent with every request
	void set_default_header(std::string_view name, std::string_view value);

	/// Request and connection reuse statistics
	struct Stats {
		std::uint64_t request_count{0};		 ///< Completed requests
		std::uint64_t reused_connections{0}; ///< Requests served over a reused TCP/TLS connection
		std::uint64_t bytes_sent{0};		 ///< Total request body bytes sent
		std::uint64_t bytes_received{0};	 ///< Total response body bytes received
		std::chrono::nanoseconds total_time{0}; ///< Cumulative transfer duration
	};

	/// Get cumulative request and connection reuse statistics
	[[nodiscard]] const Stats& stats() const { return stats_; }

private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
	ClientConfig config_;
	std::map<std::string, std::string> default_headers_;
	Stats stats_;
};

/// URL encode a string
[[nodiscard]] std::string url_encode(std::string_view input);

/// URL decode a string
[[nodiscard]] std::string url_decode(std::string_view input);

} // namespace polymarket::http
