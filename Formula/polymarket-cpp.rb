class PolymarketCpp < Formula
  desc "C++23 SDK and CLI for Polymarket US, CLOB V2/V3, Gamma, and Data API v2"
  homepage "https://github.com/Reddimus/polymarket-cpp"
  url "https://github.com/Reddimus/polymarket-cpp/archive/refs/tags/v0.6.0.tar.gz"
  sha256 "0000000000000000000000000000000000000000000000000000000000000000"
  license "MIT"

  depends_on "cmake" => :build
  depends_on "pkgconf" => :build
  depends_on "curl"
  depends_on "libwebsockets"
  depends_on "openssl@3"

  def install
    system "cmake", "-S", ".", "-B", "build",
           "-DPOLYMARKET_BUILD_TESTS=OFF",
           "-DPOLYMARKET_BUILD_EXAMPLES=OFF",
           "-DPOLYMARKET_BUILD_APPS=ON",
           "-DPOLYMARKET_ENABLE_LTO=OFF",
           *std_cmake_args
    system "cmake", "--build", "build", "--parallel"
    system "cmake", "--install", "build"
  end

  test do
    assert_match "polymarket-us-cli 0.6.0", shell_output("#{bin}/polymarket-us-cli --version")
    assert_match "--public-markets", shell_output("#{bin}/polymarket-us-cli --help")
  end
end
