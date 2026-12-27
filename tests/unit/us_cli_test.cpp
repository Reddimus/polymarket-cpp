/// @file us_cli_test.cpp
/// @brief Smoke tests for the polymarket-us-cli binary.
///
/// We exec the built binary via popen and assert its JSON envelope
/// shape + exit-code mapping. These are integration-style tests
/// (require the binary to be built first); the unit tests for the
/// underlying pm::us::Client live in us_client_test.cpp.
///
/// Discovery: ctest's working directory is build/tests; the binary
/// is at ../apps/polymarket-us-cli relative to that. We pass the
/// resolved path via cmake's $<TARGET_FILE:polymarket_us_cli> at
/// configure time.

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

// POSIX uses ``popen``/``pclose`` and ``WEXITSTATUS`` from <sys/wait.h>.
// MSVC ships the same primitives renamed to ``_popen``/``_pclose``;
// the integer return from ``_pclose`` is already the exit code (no
// WEXITSTATUS wrapper needed). ``getpid`` lives in <process.h> on
// Windows but ``::getpid`` is also a Windows ``CRT`` alias for
// ``_getpid`` if we include <process.h>. Aliases below normalise both.
#if defined(_WIN32)
#include <process.h>
#define popen _popen
#define pclose _pclose
#define WEXITSTATUS(x) (x)
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <future>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

/// Path injected at compile time via CMake's POLYMARKET_US_CLI_PATH.
/// Falls back to a hard-coded relative path if the macro is not set.
#ifndef POLYMARKET_US_CLI_PATH
#define POLYMARKET_US_CLI_PATH "../apps/polymarket-us-cli"
#endif

constexpr const char* kCliPath = POLYMARKET_US_CLI_PATH;

/// Run `kCliPath args... < stdin_text` and capture stdout + exit code.
struct CliRun {
	int exit_code;
	std::string stdout_text;
};

std::string shell_path(const std::filesystem::path& path) {
#if defined(_WIN32)
	return '"' + path.string() + '"';
#else
	std::string quoted = "'";
	for (const char ch : path.string()) {
		if (ch == '\'')
			quoted += "'\\''";
		else
			quoted += ch;
	}
	return quoted + "'";
#endif
}

CliRun run_cli(const std::string& args, const std::string& stdin_text,
			   bool capture_stderr = false) {
	// Write stdin to a temp file, then redirect via shell.
	const std::filesystem::path tmpdir = std::filesystem::temp_directory_path();
	const std::filesystem::path stdin_path =
		tmpdir / ("us_cli_test_stdin_" + std::to_string(::getpid()));
	{
		std::ofstream f(stdin_path);
		f << stdin_text;
	}
	// POSIX shell uses ``/dev/null``; Windows ``cmd.exe`` uses ``nul``.
	// ``_popen`` on Windows runs the command via cmd, so the right
	// null device differs by platform.
#if defined(_WIN32)
	constexpr const char* kNullDevice = "nul";
#else
	constexpr const char* kNullDevice = "/dev/null";
#endif
	std::string cmd = shell_path(kCliPath) + " " + args + " < " + shell_path(stdin_path) + " 2>" +
					  (capture_stderr ? "&1" : kNullDevice);
#if defined(_WIN32)
	// cmd /c removes the outer pair of quotes before processing redirections.
	cmd = '"' + cmd + '"';
#endif
	FILE* p = ::popen(cmd.c_str(), "r");
	REQUIRE(p != nullptr);
	std::ostringstream out;
	std::array<char, 4096> buf{};
	while (std::fgets(buf.data(), buf.size(), p) != nullptr)
		out << buf.data();
	int rc = ::pclose(p);
	std::filesystem::remove(stdin_path);
	int exit_code = (rc == -1) ? -1 : WEXITSTATUS(rc);
	return {exit_code, out.str()};
}

/// Synthesize a Polymarket-shape credential JSON file (key_id +
/// base64 of 64-byte seed||pub). Lets the binary boot past
/// set_credentials() without reaching the network.
std::filesystem::path make_synthetic_creds_file() {
	const std::filesystem::path path = std::filesystem::temp_directory_path() /
									   ("us_cli_test_creds_" + std::to_string(::getpid()));
	// base64 of 64 bytes filled with 0x42 (= 'B'). The pm::us::Client
	// secret must decode to exactly 64 bytes (seed||pub); the seed
	// half just needs to round-trip through Ed25519PrivateKey
	// successfully — we don't sign anything in these tests.
	const std::string secret_b64 =
		"QkJCQkJCQkJCQkJCQkJCQkJCQkJCQkJCQkJCQkJCQkJCQkJCQkJCQkJCQkJCQkJC"
		"QkJCQkJCQkJCQkJCQkJCQg==";
	std::ofstream f(path);
	f << R"({"key_id":"test-key","secret_key":")" << secret_b64 << R"("})";
	return path;
}

} // namespace

TEST_CASE("polymarket-us-cli --version emits version and exits 0", "[us_cli][version]") {
	CliRun r = run_cli("--version", "");
	REQUIRE(r.exit_code == 0);
	REQUIRE_THAT(r.stdout_text, Catch::Matchers::ContainsSubstring("polymarket-us-cli"));
}

TEST_CASE("polymarket-us-cli --help prints usage without credentials", "[us_cli][help]") {
	CliRun r = run_cli("--help", "");
	REQUIRE(r.exit_code == 0);
	REQUIRE_THAT(r.stdout_text, Catch::Matchers::ContainsSubstring("--public-markets"));
	REQUIRE_THAT(r.stdout_text, Catch::Matchers::ContainsSubstring("--credentials"));
}

TEST_CASE("polymarket-us-cli requires --credentials", "[us_cli][args]") {
	CliRun r = run_cli("", R"({"command":"get_account"})");
	REQUIRE(r.exit_code == 3);
	REQUIRE_THAT(r.stdout_text, Catch::Matchers::ContainsSubstring("\"ok\":false"));
	REQUIRE_THAT(r.stdout_text, Catch::Matchers::ContainsSubstring("--credentials"));
}

TEST_CASE("polymarket-us-cli rejects nonexistent credentials path", "[us_cli][creds]") {
	CliRun r = run_cli("--credentials /this/path/does/not/exist", R"({"command":"get_account"})");
	REQUIRE(r.exit_code == 2);
	REQUIRE_THAT(r.stdout_text, Catch::Matchers::ContainsSubstring("\"code\":\"auth\""));
}

TEST_CASE("polymarket-us-cli rejects empty stdin", "[us_cli][protocol]") {
	const std::filesystem::path creds = make_synthetic_creds_file();
	CliRun r = run_cli("--credentials " + shell_path(creds), "");
	std::filesystem::remove(creds);
	// 5 because empty-stdin classifies as bad_request → exit 5.
	REQUIRE((r.exit_code == 3 || r.exit_code == 5));
	REQUIRE_THAT(r.stdout_text, Catch::Matchers::ContainsSubstring("stdin is empty"));
}

TEST_CASE("polymarket-us-cli rejects malformed stdin JSON", "[us_cli][protocol]") {
	const std::filesystem::path creds = make_synthetic_creds_file();
	CliRun r = run_cli("--credentials " + shell_path(creds), "{not json}");
	std::filesystem::remove(creds);
	REQUIRE(r.exit_code == 5); // bad_request mapped to 5
	REQUIRE_THAT(r.stdout_text, Catch::Matchers::ContainsSubstring("stdin JSON parse"));
}

TEST_CASE("polymarket-us-cli rejects unknown command", "[us_cli][protocol]") {
	const std::filesystem::path creds = make_synthetic_creds_file();
	CliRun r = run_cli("--credentials " + shell_path(creds),
					   R"({"command":"this_command_does_not_exist"})");
	std::filesystem::remove(creds);
	REQUIRE(r.exit_code == 5);
	REQUIRE_THAT(r.stdout_text, Catch::Matchers::ContainsSubstring("unknown command"));
}

TEST_CASE("polymarket-us-cli place_order requires market_id, side, type, "
		  "price, size",
		  "[us_cli][place_order][validation]") {
	const std::filesystem::path creds = make_synthetic_creds_file();
	// Missing every required param except command.
	CliRun r =
		run_cli("--credentials " + shell_path(creds), R"({"command":"place_order","params":{}})");
	std::filesystem::remove(creds);
	REQUIRE(r.exit_code == 5);
	REQUIRE_THAT(r.stdout_text, Catch::Matchers::ContainsSubstring("place_order params"));
}

TEST_CASE("polymarket-us-cli cancel_order requires order_id",
		  "[us_cli][cancel_order][validation]") {
	const std::filesystem::path creds = make_synthetic_creds_file();
	CliRun r =
		run_cli("--credentials " + shell_path(creds), R"({"command":"cancel_order","params":{}})");
	std::filesystem::remove(creds);
	REQUIRE(r.exit_code == 5);
	REQUIRE_THAT(r.stdout_text, Catch::Matchers::ContainsSubstring("order_id"));
}

TEST_CASE("polymarket-us-cli get_order requires order_id", "[us_cli][get_order][validation]") {
	const std::filesystem::path creds = make_synthetic_creds_file();
	CliRun r =
		run_cli("--credentials " + shell_path(creds), R"({"command":"get_order","params":{}})");
	std::filesystem::remove(creds);
	REQUIRE(r.exit_code == 5);
	REQUIRE_THAT(r.stdout_text, Catch::Matchers::ContainsSubstring("order_id"));
}

#ifdef POLYMARKET_US_CLI_PATH
TEST_CASE("CLI invalid optional order values fail before network", "[us_cli][validation]") {
	const std::filesystem::path credentials = make_synthetic_creds_file();
	for (const std::string& invalid : {R"("post_only":"true")", R"("expiration":1e30)",
									   R"("expiration":1.5)", R"("manual_order_indicator":123)"}) {
		const std::string input =
			R"({"command":"place_order","params":{"market_id":"fixture","side":"buy","type":"limit","price":"0.5","size":"1",)" +
			invalid + "}}";
		const CliRun result = run_cli("--credentials " + shell_path(credentials) +
										  " --api-base-url http://127.0.0.1:1",
									  input);
		REQUIRE(result.exit_code == 5);
		REQUIRE_THAT(result.stdout_text, Catch::Matchers::ContainsSubstring("bad_request"));
	}
	std::filesystem::remove(credentials);
}
#endif

TEST_CASE("polymarket-us-cli accepts line credentials with editor endings", "[us_cli][creds]") {
	const std::string secret = std::string(86, 'A') + "==";
	for (const std::string ending : {"\n", "\r\n", "\t\r\n"}) {
		const std::filesystem::path path = make_synthetic_creds_file();
		{
			std::ofstream output(path, std::ios::binary | std::ios::trunc);
			output << "fixture:" << secret << ending;
		}
		const CliRun result =
			run_cli("--credentials " + shell_path(path), R"({"command":"unknown"})");
		std::filesystem::remove(path);
		REQUIRE(result.exit_code == 5);
		REQUIRE_THAT(result.stdout_text, Catch::Matchers::ContainsSubstring("unknown command"));
	}
}

TEST_CASE("polymarket-us-cli trims leading whitespace and classifies validation errors",
		  "[us_cli][creds][validation]") {
	// Leading whitespace + newlines around JSON credentials.
	const std::filesystem::path path = make_synthetic_creds_file();
	{
		std::ifstream in(path);
		std::ostringstream existing;
		existing << in.rdbuf();
		std::ofstream out(path, std::ios::binary | std::ios::trunc);
		out << "  \n\t " << existing.str() << "\n";
	}
	CliRun padded = run_cli("--credentials " + shell_path(path), R"({"command":"unknown"})");
	std::filesystem::remove(path);
	REQUIRE(padded.exit_code == 5);
	REQUIRE_THAT(padded.stdout_text, Catch::Matchers::ContainsSubstring("unknown command"));

	// --public-book with empty slug or path traversal classifies as bad_request (exit 5).
	CliRun empty_book = run_cli("--public-book \"\"", "");
	REQUIRE(empty_book.exit_code == 5);
	REQUIRE_THAT(empty_book.stdout_text, Catch::Matchers::ContainsSubstring("bad_request"));

	CliRun traversal = run_cli("--public-book ..", "");
	REQUIRE(traversal.exit_code == 5);
	REQUIRE_THAT(traversal.stdout_text, Catch::Matchers::ContainsSubstring("bad_request"));
}

TEST_CASE("polymarket-us-cli does not echo credential secrets on JSON parse error",
		  "[us_cli][creds][security][regression]") {
	const std::string sentinel = "SENTINEL_SECRET_KEY_VALUE_DO_NOT_LEAK_98765";
	const std::filesystem::path path = std::filesystem::temp_directory_path() /
									   ("us_cli_test_bad_creds_" + std::to_string(::getpid()));
	{
		std::ofstream out(path, std::ios::binary | std::ios::trunc);
		out << R"({"key_id":"k","secret_key":")" << sentinel << R"(", broken})";
	}
	const CliRun result = run_cli("--credentials " + shell_path(path), "", true);
	std::filesystem::remove(path);
	REQUIRE(result.exit_code == 2);
	REQUIRE_THAT(result.stdout_text, Catch::Matchers::ContainsSubstring("\"code\":\"auth\""));
	REQUIRE(result.stdout_text.find(sentinel) == std::string::npos);
}

#ifndef _WIN32
TEST_CASE("polymarket-us-cli classifies HTTP errors by status", "[us_cli][regression]") {
	struct HttpCase {
		int status;
		int exit_code;
		const char* category;
	};
	for (const HttpCase& test : {HttpCase{401, 2, "auth"}, HttpCase{403, 2, "auth"},
								 HttpCase{409, 5, "bad_request"}, HttpCase{422, 5, "bad_request"},
								 HttpCase{429, 4, "transport"}, HttpCase{500, 4, "transport"}}) {
		CAPTURE(test.status);
		const int listener = ::socket(AF_INET, SOCK_STREAM, 0);
		REQUIRE(listener >= 0);
		REQUIRE(::fcntl(listener, F_SETFD, FD_CLOEXEC) == 0);
		REQUIRE(::fcntl(listener, F_SETFL, O_NONBLOCK) == 0);
		sockaddr_in addr{};
		addr.sin_family = AF_INET;
		addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		REQUIRE(::bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
		REQUIRE(::listen(listener, 1) == 0);
		socklen_t len = sizeof(addr);
		REQUIRE(::getsockname(listener, reinterpret_cast<sockaddr*>(&addr), &len) == 0);
		const std::uint16_t port = ntohs(addr.sin_port);

		// A CLI startup failure must not leave the server waiting for a connection.
		std::future<void> server = std::async(std::launch::async, [listener, status = test.status] {
			pollfd ready{listener, POLLIN, 0};
			const int conn =
				::poll(&ready, 1, 3000) > 0 ? ::accept(listener, nullptr, nullptr) : -1;
			::close(listener);
			if (conn < 0)
				return;
			ready = {conn, POLLIN, 0};
			std::array<char, 1024> req{};
			if (::poll(&ready, 1, 3000) > 0 &&
				::recv(conn, req.data(), req.size(), MSG_DONTWAIT) > 0) {
				const std::string body = R"({"error":"rate limit exceeded for these credentials"})";
				const std::string reply =
					"HTTP/1.1 " + std::to_string(status) +
					" Error\r\nContent-Length: " + std::to_string(body.size()) +
					"\r\nConnection: close\r\n\r\n" + body;
				(void)::send(conn, reply.data(), reply.size(), MSG_DONTWAIT);
			}
			::close(conn);
		});

		const CliRun r = run_cli(
			"--public-markets 1 --public-base-url http://127.0.0.1:" + std::to_string(port), "");
		server.get();
		REQUIRE(r.exit_code == test.exit_code);
		REQUIRE_THAT(r.stdout_text, Catch::Matchers::ContainsSubstring(std::string("\"code\":\"") +
																	   test.category + "\""));
	}
}
#endif
