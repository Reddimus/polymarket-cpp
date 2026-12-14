#pragma once

/// @file version.hpp
/// @brief Polymarket C++ SDK version information

/// Major SDK version number
#define POLYMARKET_VERSION_MAJOR 0
/// Minor SDK version number
#define POLYMARKET_VERSION_MINOR 6
/// Patch SDK version number
#define POLYMARKET_VERSION_PATCH 0
/// Semantic version string
#define POLYMARKET_VERSION_STRING "0.6.0"

namespace polymarket {

/// Get the SDK version string
constexpr const char* version() noexcept {
	return POLYMARKET_VERSION_STRING;
}

/// Get the major version number
constexpr int version_major() noexcept {
	return POLYMARKET_VERSION_MAJOR;
}

/// Get the minor version number
constexpr int version_minor() noexcept {
	return POLYMARKET_VERSION_MINOR;
}

/// Get the patch version number
constexpr int version_patch() noexcept {
	return POLYMARKET_VERSION_PATCH;
}

} // namespace polymarket
