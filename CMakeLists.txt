cmake_minimum_required(VERSION 3.31)
project(polymarket-cpp VERSION 0.6.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
if(PROJECT_IS_TOP_LEVEL)
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
endif()

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

# Options
option(POLYMARKET_BUILD_TESTS "Build tests" ${PROJECT_IS_TOP_LEVEL})
option(POLYMARKET_BUILD_EXAMPLES "Build examples" ${PROJECT_IS_TOP_LEVEL})
option(POLYMARKET_BUILD_APPS "Build production CLI binaries (apps/)" ${PROJECT_IS_TOP_LEVEL})
option(POLYMARKET_BUILD_BENCHMARKS "Build Google Benchmark suite (never installed)" OFF)
option(POLYMARKET_BUILD_FUZZERS "Build libFuzzer targets (requires Clang with libFuzzer)" OFF)
option(POLYMARKET_ENABLE_LTO "Enable Link Time Optimization" ${PROJECT_IS_TOP_LEVEL})
option(POLYMARKET_NATIVE_ARCH "Use -march=native for CPU-specific tuning" OFF)
option(POLYMARKET_USE_CPP26 "Enable C++26 features (experimental)" OFF)
option(POLYMARKET_ENABLE_SANITIZERS "Enable ASan and UBSan" OFF)
option(POLYMARKET_ENABLE_THREAD_SANITIZER "Enable ThreadSanitizer" OFF)
option(POLYMARKET_ENABLE_CLANG_TIDY "Run clang-tidy while compiling library targets" OFF)
option(POLYMARKET_WARNINGS_AS_ERRORS "Treat compiler warnings on project targets as errors" OFF)

# C++26 support (experimental)
if(POLYMARKET_USE_CPP26)
    set(CMAKE_CXX_STANDARD 26)
    add_compile_definitions(POLYMARKET_HAS_REFLECTION)
    message(STATUS "C++26 mode enabled (experimental)")
endif()

if(POLYMARKET_ENABLE_CLANG_TIDY)
    find_program(POLYMARKET_CLANG_TIDY_EXECUTABLE NAMES clang-tidy REQUIRED)
endif()

function(polymarket_set_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 $<$<BOOL:${POLYMARKET_WARNINGS_AS_ERRORS}>:/WX>)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic
            $<$<BOOL:${POLYMARKET_WARNINGS_AS_ERRORS}>:-Werror>)
    endif()
endfunction()

function(polymarket_configure_target target)
    polymarket_set_warnings(${target})
    if(POLYMARKET_ENABLE_CLANG_TIDY)
        set_property(TARGET ${target} PROPERTY CXX_CLANG_TIDY
            "${POLYMARKET_CLANG_TIDY_EXECUTABLE};--warnings-as-errors=*")
    endif()
endfunction()

# Enable LTO if requested and supported
if(POLYMARKET_ENABLE_LTO)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT LTO_SUPPORTED OUTPUT LTO_ERROR)
    if(LTO_SUPPORTED)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
        message(STATUS "LTO enabled for Release builds")
    else()
        message(WARNING "LTO not supported: ${LTO_ERROR}")
    endif()
endif()

if(POLYMARKET_NATIVE_ARCH AND NOT MSVC)
    add_compile_options($<$<CONFIG:Release>:-march=native>)
endif()

if(POLYMARKET_ENABLE_SANITIZERS AND POLYMARKET_ENABLE_THREAD_SANITIZER)
    message(FATAL_ERROR "POLYMARKET_ENABLE_SANITIZERS and POLYMARKET_ENABLE_THREAD_SANITIZER need separate builds")
endif()
if((POLYMARKET_ENABLE_SANITIZERS OR POLYMARKET_ENABLE_THREAD_SANITIZER) AND MSVC)
    message(FATAL_ERROR "Sanitizer options support GCC and Clang only")
endif()

if(POLYMARKET_BUILD_FUZZERS)
    if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR MSVC)
        message(FATAL_ERROR "POLYMARKET_BUILD_FUZZERS requires LLVM Clang with libFuzzer")
    endif()
    if(POLYMARKET_ENABLE_THREAD_SANITIZER)
        message(FATAL_ERROR "POLYMARKET_BUILD_FUZZERS cannot be combined with ThreadSanitizer")
    endif()
    include(CheckCXXSourceCompiles)
    include(CMakePushCheckState)
    cmake_push_check_state(RESET)
    set(CMAKE_REQUIRED_FLAGS "-fsanitize=fuzzer-no-link,address,undefined")
    set(CMAKE_REQUIRED_LINK_OPTIONS "-fsanitize=fuzzer,address,undefined")
    unset(POLYMARKET_HAS_LIBFUZZER CACHE)
    check_cxx_source_compiles(
        "#include <cstddef>\n#include <cstdint>\nextern \"C\" int LLVMFuzzerTestOneInput(const std::uint8_t*, std::size_t) { return 0; }"
        POLYMARKET_HAS_LIBFUZZER
    )
    cmake_pop_check_state()
    if(NOT POLYMARKET_HAS_LIBFUZZER)
        message(FATAL_ERROR
            "Selected Clang compiler lacks libFuzzer runtime; use LLVM Clang (e.g. clang++-19 or Homebrew LLVM)")
    endif()
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-fsanitize=fuzzer-no-link,address,undefined>
                        -fno-omit-frame-pointer -fno-sanitize-recover=all)
    add_link_options(-fsanitize=address,undefined)
elseif(POLYMARKET_ENABLE_SANITIZERS)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all)
    add_link_options(-fsanitize=address,undefined)
endif()

if(POLYMARKET_ENABLE_THREAD_SANITIZER)
    add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
    add_link_options(-fsanitize=thread)
endif()

# Find dependencies
find_package(OpenSSL 3.0 REQUIRED)
find_package(CURL 7.85 REQUIRED)
find_package(Threads REQUIRED)
if(NOT WIN32)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(WEBSOCKETS REQUIRED IMPORTED_TARGET libwebsockets)
else()
    # Windows: libwebsockets shipped via vcpkg config-mode
    find_package(libwebsockets CONFIG REQUIRED)
endif()

# Bundled secp256k1 provides recoverable ECDSA signatures.
include(FetchContent)
set(SECP256K1_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(SECP256K1_BUILD_BENCHMARK OFF CACHE BOOL "" FORCE)
set(SECP256K1_BUILD_EXHAUSTIVE_TESTS OFF CACHE BOOL "" FORCE)
set(SECP256K1_BUILD_CTIME_TESTS OFF CACHE BOOL "" FORCE)
set(SECP256K1_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SECP256K1_ENABLE_MODULE_RECOVERY ON CACHE BOOL "" FORCE)
# Export only its archive below; upstream headers stay private.
set(SECP256K1_INSTALL OFF CACHE BOOL "" FORCE)
set(SECP256K1_DISABLE_SHARED ON CACHE BOOL "" FORCE)
FetchContent_Declare(secp256k1
    URL      https://github.com/bitcoin-core/secp256k1/archive/refs/tags/v0.8.0.tar.gz
    URL_HASH SHA256=eb52b0e9239dff7dc26be5f9623567141b8720ec47da29eb3c1e0a660d17c8bb
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_MakeAvailable(secp256k1)
set_target_properties(secp256k1 PROPERTIES PUBLIC_HEADER "")

# Private JSON dependency.
FetchContent_Declare(glaze
    URL      https://github.com/stephenberry/glaze/archive/refs/tags/v9.1.0.tar.gz
    URL_HASH SHA256=55f8a675397c505f9bee6c160e1c26b0085868f185d04d7a7727531fdbff4bd4
    EXCLUDE_FROM_ALL
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_MakeAvailable(glaze)

# Include directories
include_directories(${PROJECT_SOURCE_DIR}/include)

# Add subdirectories
add_subdirectory(src)

if(POLYMARKET_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if(POLYMARKET_BUILD_FUZZERS)
    add_subdirectory(tests/fuzz)
endif()

if(POLYMARKET_BUILD_BENCHMARKS)
    set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
    set(BENCHMARK_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
    set(BENCHMARK_ENABLE_GTEST_TESTS OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(benchmark
        URL      https://github.com/google/benchmark/archive/refs/tags/v1.10.0.tar.gz
        URL_HASH SHA256=acc5c7c0fbed855c4aaa2d7c3c36fb82b0c15c28f4e151e3f679c2fc0aa404af
        EXCLUDE_FROM_ALL
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(benchmark)
    add_subdirectory(benchmarks)
endif()

if(POLYMARKET_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()

if(POLYMARKET_BUILD_APPS)
    add_subdirectory(apps)
endif()

# Install targets (skip when built with sanitizers or fuzzer coverage)
add_library(polymarket::polymarket ALIAS polymarket)

if(NOT (POLYMARKET_BUILD_FUZZERS OR POLYMARKET_ENABLE_SANITIZERS OR POLYMARKET_ENABLE_THREAD_SANITIZER))
    set(POLYMARKET_INSTALL_CMAKEDIR "${CMAKE_INSTALL_LIBDIR}/cmake/polymarket")

    install(TARGETS
        polymarket_hash
        polymarket_core
        polymarket_http
        polymarket_crypto
        polymarket_clob
        polymarket_gamma
        polymarket_data
        polymarket_us
        polymarket
        secp256k1
        EXPORT polymarketTargets
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
        INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    )
    install(DIRECTORY include/polymarket DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

    configure_package_config_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/cmake/polymarketConfig.cmake.in
        ${CMAKE_CURRENT_BINARY_DIR}/polymarketConfig.cmake
        INSTALL_DESTINATION ${POLYMARKET_INSTALL_CMAKEDIR}
    )
    write_basic_package_version_file(
        ${CMAKE_CURRENT_BINARY_DIR}/polymarketConfigVersion.cmake
        VERSION ${PROJECT_VERSION}
        COMPATIBILITY SameMajorVersion
    )
    export(EXPORT polymarketTargets
        FILE ${CMAKE_CURRENT_BINARY_DIR}/polymarketTargets.cmake
        NAMESPACE polymarket::
    )
    install(EXPORT polymarketTargets
        FILE polymarketTargets.cmake
        NAMESPACE polymarket::
        DESTINATION ${POLYMARKET_INSTALL_CMAKEDIR}
    )
    install(FILES
        ${CMAKE_CURRENT_BINARY_DIR}/polymarketConfig.cmake
        ${CMAKE_CURRENT_BINARY_DIR}/polymarketConfigVersion.cmake
        DESTINATION ${POLYMARKET_INSTALL_CMAKEDIR}
    )

    install(FILES "${PROJECT_SOURCE_DIR}/LICENSE"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/polymarket")
    install(FILES "${secp256k1_SOURCE_DIR}/COPYING"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/polymarket/secp256k1")
    install(FILES "${glaze_SOURCE_DIR}/LICENSE"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/polymarket"
        RENAME "glaze-LICENSE")
endif()

if((POLYMARKET_ENABLE_SANITIZERS OR POLYMARKET_BUILD_FUZZERS) AND NOT MSVC)
    target_link_options(polymarket_core INTERFACE -fsanitize=address,undefined)
endif()
if(POLYMARKET_ENABLE_THREAD_SANITIZER AND NOT MSVC)
    target_link_options(polymarket_core INTERFACE -fsanitize=thread)
endif()
