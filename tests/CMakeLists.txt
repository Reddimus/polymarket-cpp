enable_testing()

include(FetchContent)
set(CATCH_INSTALL_DOCS OFF CACHE BOOL "" FORCE)
set(CATCH_INSTALL_EXTRAS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(Catch2
    URL      https://github.com/catchorg/Catch2/archive/refs/tags/v3.16.1.tar.gz
    URL_HASH SHA256=d16bd1b8b2364918bd472cb216394acb93bde6784890df0d91bccfb3f28d777d
    EXCLUDE_FROM_ALL
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
block()
    set(BUILD_SHARED_LIBS OFF)
    FetchContent_MakeAvailable(Catch2)
endblock()
FetchContent_GetProperties(Catch2)
list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
set_target_properties(Catch2 Catch2WithMain PROPERTIES EXCLUDE_FROM_ALL TRUE)

# Unit tests
add_executable(polymarket_tests
    unit/crypto_test.cpp
    unit/eip712_test.cpp
    unit/types_test.cpp
    unit/order_builder_test.cpp
    unit/us_client_test.cpp
    unit/ws_subscriber_test.cpp
    unit/clob_websocket_test.cpp
    unit/glaze_test.cpp
    unit/http_test.cpp
    unit/rate_retry_test.cpp
    unit/gamma_data_us_test.cpp
    unit/fuzz_corpus_replay_test.cpp
    unit/property_test.cpp
)
polymarket_set_warnings(polymarket_tests)

target_link_libraries(polymarket_tests PRIVATE
    polymarket_core
    polymarket_crypto
    polymarket_clob
    polymarket_us
    polymarket_http
    polymarket_gamma
    polymarket_data
    glaze::glaze
    Catch2::Catch2WithMain
)

target_compile_features(polymarket_tests PRIVATE cxx_std_23)
target_compile_definitions(polymarket_tests PRIVATE
    POLYMARKET_FUZZ_CORPUS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus")
if(WIN32)
    target_compile_definitions(polymarket_tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_link_libraries(polymarket_tests PRIVATE ws2_32)
endif()


# us_cli_test exec's the polymarket-us-cli binary via popen; pass its
# resolved path so the test doesn't depend on cwd. Only wired when
# apps/ is being built (the default).
if(POLYMARKET_BUILD_APPS)
    target_sources(polymarket_tests PRIVATE unit/us_cli_test.cpp)
    target_compile_definitions(polymarket_tests PRIVATE
        POLYMARKET_US_CLI_PATH="$<TARGET_FILE:polymarket_us_cli>")
    add_dependencies(polymarket_tests polymarket_us_cli)
endif()

# Register tests with CTest
include(CTest)
include(Catch)
catch_discover_tests(polymarket_tests PROPERTIES TIMEOUT 30)

# Semantic benchmark; timing is enforced only for optimized, unsanitized builds.
add_executable(polymarket_parse_benchmark parse_benchmark.cpp)
polymarket_set_warnings(polymarket_parse_benchmark)
target_link_libraries(polymarket_parse_benchmark PRIVATE
    polymarket_core
    polymarket_crypto
    glaze::glaze
)
target_compile_features(polymarket_parse_benchmark PRIVATE cxx_std_23)
add_test(NAME polymarket_parse_benchmark
         COMMAND polymarket_parse_benchmark
                 $<$<OR:$<NOT:$<CONFIG:Release>>,$<BOOL:${POLYMARKET_ENABLE_SANITIZERS}>,$<BOOL:${POLYMARKET_ENABLE_THREAD_SANITIZER}>,$<BOOL:${POLYMARKET_BUILD_FUZZERS}>>:--no-timing>)
# Keep parallel tests from competing with the Release timing guard for CPU.
set_tests_properties(polymarket_parse_benchmark PROPERTIES TIMEOUT 30 RUN_SERIAL TRUE)

add_executable(polymarket_wide_math_tests unit/wide_math_test.cpp)
polymarket_set_warnings(polymarket_wide_math_tests)
target_link_libraries(polymarket_wide_math_tests PRIVATE Catch2::Catch2WithMain)
target_compile_features(polymarket_wide_math_tests PRIVATE cxx_std_23)
target_compile_definitions(polymarket_wide_math_tests PRIVATE
    POLYMARKET_WIDE_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/wide-math.tsv")
catch_discover_tests(polymarket_wide_math_tests PROPERTIES TIMEOUT 30)

find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_executable(polymarket_ws_probe ws_probe.cpp)
polymarket_set_warnings(polymarket_ws_probe)
target_link_libraries(polymarket_ws_probe PRIVATE polymarket::polymarket)
add_test(NAME polymarket_ws_loopback
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test_ws_loopback.py"
        $<TARGET_FILE:polymarket_ws_probe>)
set_tests_properties(polymarket_ws_loopback PROPERTIES TIMEOUT 90)

# Manual public-read check; never registered as a network-dependent test.
add_executable(polymarket_public_probe consumer/main.cpp)
polymarket_set_warnings(polymarket_public_probe)
target_link_libraries(polymarket_public_probe PRIVATE polymarket::polymarket)

if(UNIX)
    add_test(NAME polymarket_install_hooks
        COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tools/test_install_hooks.py")
    set_tests_properties(polymarket_install_hooks PROPERTIES TIMEOUT 30)
endif()
