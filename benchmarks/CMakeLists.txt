# Built only when POLYMARKET_BUILD_BENCHMARKS=ON. Never installed.
add_executable(polymarket_benchmarks benchmarks.cpp)
polymarket_set_warnings(polymarket_benchmarks)
target_compile_features(polymarket_benchmarks PRIVATE cxx_std_23)
target_link_libraries(polymarket_benchmarks PRIVATE
    polymarket_core
    polymarket_crypto
    polymarket_clob
    glaze::glaze
    benchmark::benchmark
    benchmark::benchmark_main
)
target_include_directories(polymarket_benchmarks PRIVATE
    ${PROJECT_SOURCE_DIR}/src
)
