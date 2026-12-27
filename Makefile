# Polymarket C++ SDK - Root Makefile
# Wraps CMake for convenient day-to-day workflow

BUILD_DIR ?= build
CMAKE_ARGS ?=
CMAKE := cmake
CLANG_FORMAT ?= clang-format
DOXYGEN ?= doxygen
NPROC := $(shell nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)

.PHONY: all build test lint format pre-commit install-hooks clean configure configure-debug configure-tidy debug release consumers docs tidy bench fuzz help

# Default target
all: build

# Configure CMake (Release by default)
configure:
	@$(CMAKE) -S . -B $(BUILD_DIR) -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON $(CMAKE_ARGS)
configure-debug:
	@$(CMAKE) -S . -B $(BUILD_DIR) -DCMAKE_BUILD_TYPE=Debug -DCMAKE_EXPORT_COMPILE_COMMANDS=ON $(CMAKE_ARGS)

# Build all targets
build: configure
	@$(CMAKE) --build $(BUILD_DIR) -j$(NPROC)

# Debug uses a separate directory.
debug:
	$(MAKE) build BUILD_DIR=build-debug CMAKE_ARGS="-DCMAKE_BUILD_TYPE=Debug $(CMAKE_ARGS)"

# Release build (explicit)
release: configure
	@$(CMAKE) --build $(BUILD_DIR) -j$(NPROC)

# Run tests
test: build
	@ctest --test-dir "$(BUILD_DIR)" --output-on-failure --no-tests=error \
		--parallel "$(or $(CTEST_PARALLEL_LEVEL),$(NPROC))"

SOURCES := $(shell find src include tests examples apps benchmarks 2>/dev/null -type f \( -name '*.cpp' -o -name '*.hpp' \))
lint:
	$(CLANG_FORMAT) --dry-run --Werror $(SOURCES)
format:
	$(CLANG_FORMAT) -i $(SOURCES)

# pre-commit: auto-format, then lint.
pre-commit: format lint

# Install a non-mutating hook without replacing unrelated hooks.
install-hooks:
	@hook="$$(git rev-parse --git-path hooks)/pre-commit"; \
	if [ -f "$$hook" ]; then \
        case "$$(cat "$$hook")" in \
            "$$(printf '#!/bin/sh\nexec make lint')"|"$$(printf '#!/bin/sh\nexec make pre-commit')") ;; \
            *) echo "$$hook already exists; not replacing it"; exit 1 ;; \
        esac; \
    fi; \
	mkdir -p "$$(dirname "$$hook")" && printf '#!/bin/sh\nexec make lint\n' > "$$hook" && \
	chmod +x "$$hook" && echo "Installed $$hook (runs make lint)"

# Build Doxygen API reference (zero warnings enforced)
docs:
	@$(DOXYGEN) docs/Doxyfile

# Share the library compilation database with the parallel clang-tidy runner.
configure-tidy:
	@$(CMAKE) -S . -B build-tidy -DCMAKE_BUILD_TYPE=Debug -DPOLYMARKET_ENABLE_CLANG_TIDY=ON \
		-DPOLYMARKET_BUILD_TESTS=OFF -DPOLYMARKET_BUILD_EXAMPLES=OFF -DPOLYMARKET_BUILD_APPS=OFF \
		-DPOLYMARKET_ENABLE_LTO=OFF $(CMAKE_ARGS)

tidy: configure-tidy
	@$(CMAKE) --build build-tidy -j$(NPROC)

# Build and dry-run Google Benchmark suite
bench:
	@$(CMAKE) -S . -B build-bench -DCMAKE_BUILD_TYPE=Release -DPOLYMARKET_BUILD_BENCHMARKS=ON \
		-DPOLYMARKET_BUILD_TESTS=OFF -DPOLYMARKET_BUILD_EXAMPLES=OFF -DPOLYMARKET_BUILD_APPS=OFF \
		$(CMAKE_ARGS)
	@$(CMAKE) --build build-bench --target polymarket_benchmarks -j$(NPROC)
	@./build-bench/benchmarks/polymarket_benchmarks --benchmark_dry_run=true

# Build libFuzzer targets (requires LLVM Clang via CMAKE_ARGS="-DCMAKE_CXX_COMPILER=...")
fuzz:
	@$(CMAKE) -S . -B build-fuzz -DCMAKE_BUILD_TYPE=Debug -DPOLYMARKET_BUILD_FUZZERS=ON \
		-DPOLYMARKET_BUILD_TESTS=OFF -DPOLYMARKET_BUILD_EXAMPLES=OFF -DPOLYMARKET_BUILD_APPS=OFF \
		-DPOLYMARKET_ENABLE_LTO=OFF $(CMAKE_ARGS)
	@$(CMAKE) --build build-fuzz -j$(NPROC)

# Clean build artifacts
clean:
	@rm -rf $(BUILD_DIR) build-debug build-docs build-fuzz build-bench build-tidy build-asan build-tsan
	@echo "Cleaned build directories"

# Load .env and run example
define run_example
	@if [ -f .env ]; then \
		set -a && . ./.env && set +a && $(1); \
	else \
		$(1); \
	fi
endef

# Example targets match examples/CMakeLists.txt.
run-market_data: build
	$(call run_example,./$(BUILD_DIR)/examples/example_market_data)

run-order_placement: build
	$(call run_example,./$(BUILD_DIR)/examples/example_order_placement)

run-us_smoke: build
	$(call run_example,./$(BUILD_DIR)/examples/example_us_smoke)

# Help
help:
	@echo "Polymarket C++ SDK Build System"
	@echo ""
	@echo "Targets:"
	@echo "  make build          - Configure and build the SDK (Release)"
	@echo "  make debug          - Build in Debug mode"
	@echo "  make release        - Build in Release mode"
	@echo "  make test           - Run tests"
	@echo "  make lint           - Check code formatting"
	@echo "  make format         - Format code in place"
	@echo "  make docs           - Build Doxygen API reference (docs/Doxyfile)"
	@echo "  make tidy           - Run clang-tidy on library targets"
	@echo "  make bench          - Build and dry-run Google Benchmark suite"
	@echo "  make fuzz           - Build libFuzzer targets (requires LLVM Clang)"
	@echo "  make consumers      - Verify installed and FetchContent consumers"
	@echo "  make clean          - Remove build artifacts"
	@echo "  make help           - Show this help"
	@echo ""
	@echo "Examples:"
	@echo "  make run-market_data      - Run market data example"
	@echo "  make run-order_placement  - Run order placement example"
	@echo "  make run-us_smoke         - Smoke-test the US client (auth + 5 endpoints)"

consumers:
	bash tools/test_consumers.sh $(CMAKE_ARGS)
