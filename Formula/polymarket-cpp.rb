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

  resource "secp256k1" do
    url "https://github.com/bitcoin-core/secp256k1/archive/refs/tags/v0.8.0.tar.gz"
    sha256 "eb52b0e9239dff7dc26be5f9623567141b8720ec47da29eb3c1e0a660d17c8bb"
  end

  resource "glaze" do
    url "https://github.com/stephenberry/glaze/archive/refs/tags/v9.1.0.tar.gz"
    sha256 "55f8a675397c505f9bee6c160e1c26b0085868f185d04d7a7727531fdbff4bd4"
  end

  def install
    (buildpath/"vendor/secp256k1").install resource("secp256k1")
    (buildpath/"vendor/glaze").install resource("glaze")

    system "cmake", "-S", ".", "-B", "build",
           "-DFETCHCONTENT_SOURCE_DIR_SECP256K1=#{buildpath}/vendor/secp256k1",
           "-DFETCHCONTENT_SOURCE_DIR_GLAZE=#{buildpath}/vendor/glaze",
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
