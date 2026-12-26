#include "../src/detail/json.hpp"
#include "polymarket/version.hpp"
/// @file polymarket_us_cli.cpp
/// JSON stdin/stdout wrapper for selected US account/order methods.
/// --credentials supplies a key_id/secret_key JSON file; --api-base-url
/// overrides the authenticated host. --version prints the SDK version.
/// Results are {ok:true,result:...} or {ok:false,error:{code,message}}.
/// See exit_code_for() for error exits; malformed command-line flags return 3.

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <glaze/glaze.hpp>
#include <glaze/json/generic.hpp>
#include <iomanip>
#include <iostream>
#include <limits>
#include <openssl/crypto.h>
#include <polymarket/us/client.hpp>
#include <sstream>
#include <string>
#include <string_view>

namespace pm = polymarket;
using glz_node = glz::generic_u64;

namespace {

constexpr std::string_view kVersion = POLYMARKET_VERSION_STRING;

struct Args {
	std::string credentials_path;
	std::string api_base_url;	 ///< Optional override; empty → kAuthedHost
	std::string public_base_url; ///< Optional override; empty → kPublicHost
	bool show_version = false;
	bool show_help = false;
	bool public_health = false;
	bool public_markets = false;
	int public_limit = 5;
	bool public_book_set = false;
	std::string public_book_slug;
	bool pretty = false;
	std::string parse_error;
};

Args parse_args(int argc, char** argv) {
	Args a;
	for (int i = 1; i < argc; ++i) {
		std::string_view tok{argv[i]};
		if (tok == "--version" || tok == "-v") {
			a.show_version = true;
		} else if (tok == "--help" || tok == "-h") {
			a.show_help = true;
		} else if (tok == "--pretty") {
			a.pretty = true;
		} else if (tok == "--public-health") {
			a.public_health = true;
		} else if (tok == "--public-markets") {
			a.public_markets = true;
			if (i + 1 < argc && argv[i + 1][0] != '-') {
				const std::string_view next{argv[i + 1]};
				int parsed = 0;
				const auto rc = std::from_chars(next.data(), next.data() + next.size(), parsed);
				if (rc.ec == std::errc{} && rc.ptr == next.data() + next.size() && parsed > 0) {
					a.public_limit = parsed;
					++i;
				}
			}
		} else if (tok == "--public-book" && i + 1 < argc) {
			a.public_book_set = true;
			a.public_book_slug = argv[++i];
		} else if (tok == "--credentials" && i + 1 < argc) {
			a.credentials_path = argv[++i];
		} else if (tok == "--api-base-url" && i + 1 < argc) {
			a.api_base_url = argv[++i];
		} else if (tok == "--public-base-url" && i + 1 < argc) {
			a.public_base_url = argv[++i];
		} else {
			a.parse_error = "unrecognized argument: ";
			a.parse_error.append(tok);
			return a;
		}
	}
	return a;
}

void print_help() {
	std::cout
		<< "polymarket-us-cli " << kVersion << " — Polymarket US market explorer & JSON runner\n\n"
		<< "Public read-only exploration (no credentials required):\n"
		<< "  polymarket-us-cli --public-health [--pretty]\n"
		<< "  polymarket-us-cli --public-markets [N] [--pretty]\n"
		<< "  polymarket-us-cli --public-book <market-slug> [--pretty]\n\n"
		<< "Authenticated JSON stdin/stdout protocol:\n"
		<< "  echo '{\"command\":\"get_balance\"}' | polymarket-us-cli --credentials creds.json\n\n"
		<< "Options:\n"
		<< "  --credentials <path>      JSON {key_id,secret_key} or key_id:secret_key file\n"
		<< "  --api-base-url <url>      Override authenticated host (default: api.polymarket.us)\n"
		<< "  --public-base-url <url>   Override public gateway (default: gateway.polymarket.us)\n"
		<< "  --pretty                  Render public output as a readable table\n"
		<< "  -v, --version             Print CLI version\n"
		<< "  -h, --help                Show this help\n";
}

/// Categorize a polymarket::Error so the Python side can decide
/// retry-vs-not without parsing free-text. The classification is
/// best-effort string matching; clearer error categories on the
/// underlying Result type would be a future improvement.
std::string classify_error(const std::string& message,
						   std::optional<pm::ErrorCode> code = std::nullopt) {
	if (code.has_value()) {
		switch (*code) {
			case pm::ErrorCode::AuthError:
				return "auth";
			case pm::ErrorCode::RateLimitError:
			case pm::ErrorCode::NetworkError:
			case pm::ErrorCode::TimeoutError:
			case pm::ErrorCode::ServerError:
				return "transport";
			case pm::ErrorCode::ValidationError:
			case pm::ErrorCode::BadRequestError:
			case pm::ErrorCode::NotFoundError:
				return "bad_request";
			case pm::ErrorCode::None:
			case pm::ErrorCode::ParseError:
			case pm::ErrorCode::CryptoError:
			case pm::ErrorCode::WebSocketError:
			case pm::ErrorCode::InternalError:
				break;
		}
	}
	if (message.find("credentials") != std::string::npos ||
		message.find("HTTP 401") != std::string::npos ||
		message.find("HTTP 403") != std::string::npos) {
		return "auth";
	}
	if (message.find("HTTP 429") != std::string::npos) {
		return "transport";
	}
	if (message.find("HTTP 4") != std::string::npos) {
		return "bad_request";
	}
	if (message.find("HTTP 5") != std::string::npos ||
		message.find("timeout") != std::string::npos ||
		message.find("CURLE_") != std::string::npos) {
		return "transport";
	}
	return "unknown";
}

int exit_code_for(const std::string& category) {
	if (category == "auth")
		return 2;
	if (category == "bad_request")
		return 5;
	if (category == "transport")
		return 4;
	return 1;
}

// ---- glz::generic helpers --------------------------------------------------
//
// Polymarket-US endpoints emit arbitrary JSON shapes (positions,
// account, orderbook all differ). We carry them through this CLI as
// `glz::generic` so the dispatch is shape-free.

const glz_node* find_field(const glz_node& node, std::string_view key) {
	if (!node.is_object())
		return nullptr;
	const glz_node::object_t& obj = node.get_object();
	glz_node::object_t::const_iterator it = obj.find(std::string(key));
	if (it == obj.end())
		return nullptr;
	return &it->second;
}

std::string require_string(const glz_node& node, std::string_view key, std::string& err_out) {
	const glz_node* v = find_field(node, key);
	if (!v || !v->is_string()) {
		err_out = "missing or non-string field: ";
		err_out.append(key);
		return {};
	}
	return v->get<std::string>();
}

std::string string_or_empty(const glz_node& node, std::string_view key) {
	const glz_node* v = find_field(node, key);
	if (!v || !v->is_string())
		return {};
	return v->get<std::string>();
}

std::optional<std::string> opt_string(const glz_node& node, std::string_view key) {
	const glz_node* v = find_field(node, key);
	if (!v || !v->is_string())
		return std::nullopt;
	return v->get<std::string>();
}

std::optional<int> opt_int(const glz_node& node, std::string_view key) {
	const glz_node* v = find_field(node, key);
	if (!v || !v->is_number())
		return std::nullopt;
	int number = 0;
	if (!pm::detail::exact_integer(*v, number))
		return std::nullopt;
	return number;
}

std::optional<bool> opt_bool(const glz_node& node, std::string_view key) {
	const glz_node* v = find_field(node, key);
	if (!v || !v->is_boolean())
		return std::nullopt;
	return v->get<bool>();
}

std::optional<std::int64_t> opt_i64(const glz_node& node, std::string_view key) {
	const glz_node* v = find_field(node, key);
	if (!v || !v->is_number())
		return std::nullopt;
	std::int64_t number = 0;
	if (!pm::detail::exact_integer(*v, number))
		return std::nullopt;
	return number;
}

/// Pull a Decimal from a generic node. Accepts string (preferred —
/// preserves precision) or number (convenience). Throws via `err_out`
/// on a type mismatch so the dispatcher can produce a structured
/// bad_request response.
pm::Decimal pull_decimal(const glz_node& node, std::string_view key, std::string& err_out) try {
	const glz_node* v = find_field(node, key);
	if (!v) {
		err_out = "missing field: ";
		err_out.append(key);
		return pm::Decimal{};
	}
	if (v->is_string())
		return pm::Decimal::from_string(v->get<std::string>());
	if (v->is_number())
		return pm::Decimal::from_double(v->as_number());
	err_out = "field ";
	err_out.append(key);
	err_out.append(" must be string or number");
	return pm::Decimal{};
} catch (const std::exception& error) {
	err_out = error.what();
	return pm::Decimal{};
}

/// Render a glz_node back to a JSON string. Used for both stdout
/// envelopes and pass-through of Polymarket response bodies.
///
/// Note: we build envelopes via `operator[]` and
/// `operator=(const object_t&)` rather than `glz_node{object_t{...}}`.
/// The variant-converting constructor selects the underlying variant
/// alternative but `glz::write_json` then renders it through the
/// generic variant write path, which produces `[index, value]` rather
/// than `{...}`. Initializer-list construction and per-key assignment
/// route through `data.emplace<object_t>()` and serialize as plain
/// JSON. Caught during migration testing 2026-05-11.
std::string dump_json(const glz_node& node) {
	std::string out;
	glz::error_ctx ec = glz::write_json(node, out);
	// Glaze writing a generic node should not fail in practice; if it
	// somehow does, fall back to an explicit error literal so the
	// envelope stays valid JSON.
	if (ec)
		return R"({"error":"glaze write failed"})";
	return out;
}

void emit_ok(const glz_node& result) {
	glz_node envelope;
	envelope["ok"] = true;
	envelope["result"] = result;
	std::cout << dump_json(envelope) << '\n';
}

int emit_err(const std::string& code, const std::string& message) {
	glz_node envelope;
	envelope["ok"] = false;
	glz_node err;
	err["code"] = code;
	err["message"] = message;
	envelope["error"] = err;
	std::cout << dump_json(envelope) << '\n';
	return exit_code_for(code);
}

/// Result<string> from the SDK can hold either a parseable JSON body
/// or an opaque payload (e.g., POST /v1/order/.../cancel returns
/// empty). Wrap in {"raw_response": <body>} when not parseable.
glz_node wrap_body(const std::string& body) {
	glz_node out;
	if (body.empty()) {
		// Force the variant onto object_t via operator=, not via the
		// variant-converting constructor (which would write back as
		// [idx, value]).
		out = glz_node::object_t{};
		return out;
	}
	glz_node parsed{};
	glz::error_ctx ec = glz::read<polymarket::detail::kReadOptions>(parsed, body);
	if (ec) {
		out["raw_response"] = body;
		return out;
	}
	return parsed;
}

std::string load_text_file(const std::string& path, std::string& err_out) {
	std::ifstream in(path);
	if (!in) {
		err_out = "cannot read credentials file: ";
		err_out.append(path);
		return {};
	}
	std::ostringstream buf;
	buf << in.rdbuf();
	std::string s = buf.str();
	auto is_ws = [](char ch) { return ch == '\n' || ch == '\r' || ch == ' ' || ch == '\t'; };
	std::size_t start = 0;
	while (start < s.size() && is_ws(s[start]))
		++start;
	s.erase(0, start);
	while (!s.empty() && is_ws(s.back()))
		s.pop_back();
	return s;
}

bool load_credentials(const std::string& path, pm::us::Credentials& out, std::string& err_out) {
	std::string text = load_text_file(path, err_out);
	struct TextCleanser {
		std::string& ref;
		~TextCleanser() {
			if (!ref.empty())
				OPENSSL_cleanse(ref.data(), ref.size());
		}
	} cleanser{text};
	if (!err_out.empty())
		return false;
	if (text.empty()) {
		err_out = "credentials file is empty";
		return false;
	}
	// Two accepted formats:
	//   1) JSON: {"key_id":"...","secret_key":"..."}
	//   2) Plain "key_id:secret_key" (single line) — convenience for
	//      operator paste-tests; real prod uses the JSON form.
	if (text.front() == '{') {
		glz_node parsed{};
		glz::error_ctx ec = glz::read<polymarket::detail::kReadOptions>(parsed, text);
		if (ec) {
			// Never include glz::format_error(ec, text): it echoes raw file content containing
			// secrets.
			err_out = "failed to parse credentials JSON";
			return false;
		}
		std::string field_err;
		out.key_id = require_string(parsed, "key_id", field_err);
		if (!field_err.empty()) {
			err_out = "credentials JSON: " + field_err;
			return false;
		}
		out.secret_key = require_string(parsed, "secret_key", field_err);
		if (!field_err.empty()) {
			err_out = "credentials JSON: " + field_err;
			return false;
		}
		return true;
	}
	const auto colon = text.find(':');
	if (colon == std::string::npos) {
		err_out = "credentials file must be JSON {key_id, secret_key} or "
				  "'key_id:secret_key' single line";
		return false;
	}
	out.key_id = text.substr(0, colon);
	out.secret_key = text.substr(colon + 1);
	return true;
}

// ----- Command dispatchers ---------------------------------------------------

int cmd_get_account(pm::us::Client& c) {
	pm::Result<std::string> r = c.get_account();
	if (!r.has_value())
		return emit_err(classify_error(r.error().message(), r.error().code()), r.error().message());
	emit_ok(wrap_body(*r));
	return 0;
}

int cmd_get_balance(pm::us::Client& c) {
	pm::Result<std::string> r = c.get_balance();
	if (!r.has_value())
		return emit_err(classify_error(r.error().message(), r.error().code()), r.error().message());
	emit_ok(wrap_body(*r));
	return 0;
}

int cmd_get_positions(pm::us::Client& c) {
	pm::Result<std::string> r = c.get_positions();
	if (!r.has_value())
		return emit_err(classify_error(r.error().message(), r.error().code()), r.error().message());
	emit_ok(wrap_body(*r));
	return 0;
}

int cmd_get_order(pm::us::Client& c, const glz_node& params) {
	std::optional<std::string> order_id = opt_string(params, "order_id");
	if (!order_id)
		return emit_err("bad_request", "get_order requires params.order_id");
	pm::Result<std::string> r = c.get_order_by_id(*order_id);
	if (!r.has_value())
		return emit_err(classify_error(r.error().message(), r.error().code()), r.error().message());
	emit_ok(wrap_body(*r));
	return 0;
}

int cmd_get_orders(pm::us::Client& c, const glz_node& params) {
	pm::us::OrderFilter f;
	if (auto v = opt_string(params, "market_id"); v.has_value())
		f.market_id = *v;
	if (auto v = opt_string(params, "status"); v.has_value())
		f.status = *v;
	if (auto v = opt_int(params, "limit"); v.has_value())
		f.limit = *v;
	if (auto v = opt_string(params, "cursor"); v.has_value())
		f.cursor = *v;
	pm::Result<std::string> r = c.get_orders(f);
	if (!r.has_value())
		return emit_err(classify_error(r.error().message(), r.error().code()), r.error().message());
	emit_ok(wrap_body(*r));
	return 0;
}

int cmd_cancel_order(pm::us::Client& c, const glz_node& params) {
	std::optional<std::string> order_id = opt_string(params, "order_id");
	if (!order_id)
		return emit_err("bad_request", "cancel_order requires params.order_id");
	pm::Result<void> r = c.cancel_order(*order_id);
	if (!r.has_value())
		return emit_err(classify_error(r.error().message(), r.error().code()), r.error().message());
	glz_node empty;
	empty = glz_node::object_t{}; // operator=(const object_t&), NOT variant-ctor
	emit_ok(empty);
	return 0;
}

int cmd_place_order(pm::us::Client& c, const glz_node& params) {
	for (const char* key : {"post_only", "manual_order_indicator"}) {
		const glz_node* field = find_field(params, key);
		if (field && !field->is_null() && !field->is_boolean())
			return emit_err("bad_request", std::string(key) + " must be boolean");
	}
	if (const glz_node* field = find_field(params, "expiration"); field && !field->is_null()) {
		std::int64_t expiration = 0;
		if (!pm::detail::exact_integer(*field, expiration))
			return emit_err("bad_request", "expiration must be a signed 64-bit integer");
	}
	for (const char* key : {"time_in_force", "client_order_id"}) {
		const glz_node* field = find_field(params, key);
		if (field && !field->is_null() && !field->is_string())
			return emit_err("bad_request", std::string(key) + " must be a string");
	}
	pm::us::OrderRequest req;
	std::string field_err;

	req.market_id = require_string(params, "market_id", field_err);
	if (!field_err.empty())
		return emit_err("bad_request", "place_order params: " + field_err);
	req.side = require_string(params, "side", field_err);
	if (!field_err.empty())
		return emit_err("bad_request", "place_order params: " + field_err);
	req.type = require_string(params, "type", field_err);
	if (!field_err.empty())
		return emit_err("bad_request", "place_order params: " + field_err);

	req.price = pull_decimal(params, "price", field_err);
	if (!field_err.empty())
		return emit_err("bad_request", "place_order params: " + field_err);
	req.size = pull_decimal(params, "size", field_err);
	if (!field_err.empty())
		return emit_err("bad_request", "place_order params: " + field_err);

	if (auto v = opt_bool(params, "post_only"); v.has_value())
		req.post_only = *v;
	if (auto v = opt_i64(params, "expiration"); v.has_value())
		req.expiration = *v;
	req.time_in_force = opt_string(params, "time_in_force");
	req.client_order_id = opt_string(params, "client_order_id");
	req.manual_order_indicator = opt_bool(params, "manual_order_indicator");

	pm::Result<std::string> r = c.place_order(req);
	if (!r.has_value())
		return emit_err(classify_error(r.error().message(), r.error().code()), r.error().message());
	emit_ok(wrap_body(*r));
	return 0;
}

int run_public_command(const Args& args) {
	pm::us::Client client(args.api_base_url.empty() ? pm::us::Client::kAuthedHost
													: std::string_view{args.api_base_url},
						  args.public_base_url.empty() ? pm::us::Client::kPublicHost
													   : std::string_view{args.public_base_url});
	if (args.public_health) {
		const pm::Result<pm::us::HealthStatus> r = client.get_health_typed();
		if (!r)
			return emit_err(classify_error(r.error().message(), r.error().code()),
							r.error().message());
		if (args.pretty) {
			std::cout << "Polymarket US Gateway: " << r->status << '\n';
			return 0;
		}
		glz_node out;
		out["status"] = r->status;
		emit_ok(out);
		return 0;
	}
	if (args.public_markets) {
		pm::us::MarketFilter f;
		f.active = true;
		f.closed = false;
		f.limit = args.public_limit;
		if (!args.pretty) {
			const pm::Result<std::string> raw = client.get_markets(f);
			if (!raw)
				return emit_err(classify_error(raw.error().message(), raw.error().code()),
								raw.error().message());
			emit_ok(wrap_body(*raw));
			return 0;
		}
		const pm::Result<std::vector<pm::us::Market>> markets = client.get_markets_typed(f);
		if (!markets)
			return emit_err(classify_error(markets.error().message(), markets.error().code()),
							markets.error().message());
		std::cout << std::left << std::setw(38) << "SLUG" << "  " << std::setw(8) << "TICK"
				  << "  QUESTION\n";
		std::cout << std::string(86, '-') << '\n';
		for (const pm::us::Market& m : *markets) {
			const std::string slug = m.slug.size() > 38 ? m.slug.substr(0, 35) + "..." : m.slug;
			std::cout << std::left << std::setw(38) << slug << "  " << std::setw(8)
					  << m.min_tick_size << "  " << m.question << '\n';
		}
		return 0;
	}
	if (args.public_book_set) {
		if (!args.pretty) {
			const pm::Result<std::string> raw = client.get_orderbook(args.public_book_slug);
			if (!raw)
				return emit_err(classify_error(raw.error().message(), raw.error().code()),
								raw.error().message());
			emit_ok(wrap_body(*raw));
			return 0;
		}
		const pm::Result<pm::us::OrderBook> book =
			client.get_orderbook_typed(args.public_book_slug);
		if (!book)
			return emit_err(classify_error(book.error().message(), book.error().code()),
							book.error().message());
		std::cout << "Orderbook: " << book->market_slug << " (" << book->bids.size() << " bids, "
				  << book->asks.size() << " asks)\n";
		const std::size_t rows =
			std::min<std::size_t>(5, std::max(book->bids.size(), book->asks.size()));
		std::cout << std::left << std::setw(26) << "BID (PRICE x QTY)" << " | "
				  << "ASK (PRICE x QTY)\n";
		std::cout << std::string(56, '-') << '\n';
		for (std::size_t i = 0; i < rows; ++i) {
			const std::string bid =
				i < book->bids.size() ? (book->bids[i].price.value + " x " + book->bids[i].quantity)
									  : "-";
			const std::string ask =
				i < book->asks.size() ? (book->asks[i].price.value + " x " + book->asks[i].quantity)
									  : "-";
			std::cout << std::left << std::setw(26) << bid << " | " << ask << '\n';
		}
		return 0;
	}
	return 0;
}

} // namespace

int main(int argc, char** argv) {
	Args args = parse_args(argc, argv);
	if (!args.parse_error.empty()) {
		emit_err("bad_request", args.parse_error);
		return 3;
	}
	if (args.show_help) {
		print_help();
		return 0;
	}
	if (args.show_version) {
		std::cout << "polymarket-us-cli " << kVersion << '\n';
		return 0;
	}
	if (args.public_health || args.public_markets || args.public_book_set) {
		return run_public_command(args);
	}
	if (args.credentials_path.empty()) {
		emit_err("bad_request", "--credentials <path> is required");
		return 3;
	}

	pm::us::Credentials creds;
	{
		std::string err;
		if (!load_credentials(args.credentials_path, creds, err))
			return emit_err("auth", err);
	}

	pm::us::Client client(args.api_base_url.empty() ? pm::us::Client::kAuthedHost
													: std::string_view{args.api_base_url});
	const pm::Result<void> cred_rc = client.set_credentials(std::move(creds));
	if (!creds.secret_key.empty()) {
		OPENSSL_cleanse(creds.secret_key.data(), creds.secret_key.size());
		creds.secret_key.clear();
	}
	if (!cred_rc.has_value())
		return emit_err("auth", cred_rc.error().message());

	std::ostringstream buf;
	buf << std::cin.rdbuf();
	const std::string stdin_text = buf.str();
	if (stdin_text.empty())
		return emit_err("bad_request", "stdin is empty; expected JSON request");

	glz_node req{};
	glz::error_ctx ec = glz::read<polymarket::detail::kReadOptions>(req, stdin_text);
	if (ec)
		return emit_err("bad_request",
						std::string("stdin JSON parse: ") + glz::format_error(ec, stdin_text));

	std::string cmd_err;
	const std::string cmd = require_string(req, "command", cmd_err);
	if (!cmd_err.empty())
		return emit_err("bad_request", "missing string field: command");

	// params is optional; default to an empty object if missing.
	// Build the empty default via operator=(const object_t&) so the
	// type is object_t (the variant-converting constructor would store
	// the same value but downstream is_object()/operator[] checks would
	// still work — the bug only bites on write, but using the explicit
	// assignment path keeps the construction style consistent).
	const glz_node* params_ptr = find_field(req, "params");
	static const glz_node kEmptyParams = []() {
		glz_node n;
		n = glz_node::object_t{};
		return n;
	}();
	const glz_node& params = (params_ptr && params_ptr->is_object()) ? *params_ptr : kEmptyParams;

	if (cmd == "get_account")
		return cmd_get_account(client);
	if (cmd == "get_balance")
		return cmd_get_balance(client);
	if (cmd == "get_positions")
		return cmd_get_positions(client);
	if (cmd == "get_order")
		return cmd_get_order(client, params);
	if (cmd == "get_orders")
		return cmd_get_orders(client, params);
	if (cmd == "cancel_order")
		return cmd_cancel_order(client, params);
	if (cmd == "place_order")
		return cmd_place_order(client, params);

	return emit_err("bad_request", std::string("unknown command: ") + cmd);
}
