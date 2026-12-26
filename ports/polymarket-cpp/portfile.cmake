vcpkg_check_linkage(ONLY_STATIC_LIBRARY)

vcpkg_from_github(
    OUT_SOURCE_PATH source_path
    REPO Reddimus/polymarket-cpp
    REF "v${VERSION}"
    SHA512 00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000
)

vcpkg_from_github(
    OUT_SOURCE_PATH glaze_path
    REPO stephenberry/glaze
    REF v9.1.0
    SHA512 220c4648ffe06959f3a524df632f972c92c5cf419edf5e71b17201b49bda339730cb3c33b8d07b042c4e7917c1d221d212e7ca640dc1f666acf8b4138a6e3f7d
)

vcpkg_from_github(
    OUT_SOURCE_PATH secp256k1_path
    REPO bitcoin-core/secp256k1
    REF v0.8.0
    SHA512 c265698f7d854b8dd8dbd0af52f72ffec5f5efa6feac9bd95557307c15cd63538c848e940d8359d8b0ca3bce8a6b7fa7fa4c7b00b32bee642cba27b6bb38de44
)

vcpkg_cmake_configure(
    SOURCE_PATH "${source_path}"
    OPTIONS
        "-DFETCHCONTENT_SOURCE_DIR_GLAZE=${glaze_path}"
        "-DFETCHCONTENT_SOURCE_DIR_SECP256K1=${secp256k1_path}"
        -DPOLYMARKET_BUILD_TESTS=OFF
        -DPOLYMARKET_BUILD_EXAMPLES=OFF
        -DPOLYMARKET_BUILD_APPS=OFF
        -DPOLYMARKET_BUILD_BENCHMARKS=OFF
        -DPOLYMARKET_BUILD_FUZZERS=OFF
        -DPOLYMARKET_ENABLE_LTO=OFF
)

vcpkg_cmake_install()
vcpkg_cmake_config_fixup(PACKAGE_NAME polymarket CONFIG_PATH lib/cmake/polymarket)
file(INSTALL "${CMAKE_CURRENT_LIST_DIR}/usage" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")

set(licenses "${CURRENT_PACKAGES_DIR}/share/licenses/polymarket")
vcpkg_install_copyright(
    FILE_LIST
        "${licenses}/LICENSE"
        "${licenses}/glaze-LICENSE"
        "${licenses}/secp256k1/COPYING"
)
file(REMOVE_RECURSE
    "${CURRENT_PACKAGES_DIR}/debug/include"
    "${CURRENT_PACKAGES_DIR}/debug/share"
    "${CURRENT_PACKAGES_DIR}/share/licenses"
)
