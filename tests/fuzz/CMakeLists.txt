# Built only when POLYMARKET_BUILD_FUZZERS=ON (requires Clang with libFuzzer). Never installed.
foreach(name clob_json eip712_hex wide_math)
    add_executable(polymarket_fuzz_${name} fuzz_${name}.cpp)
    polymarket_set_warnings(polymarket_fuzz_${name})
    target_compile_features(polymarket_fuzz_${name} PRIVATE cxx_std_23)
    target_link_libraries(polymarket_fuzz_${name} PRIVATE
        polymarket_core
        polymarket_crypto
        polymarket_clob
        glaze::glaze
    )
    target_compile_options(polymarket_fuzz_${name} PRIVATE -fsanitize=fuzzer)
    target_link_options(polymarket_fuzz_${name} PRIVATE -fsanitize=fuzzer)
endforeach()
