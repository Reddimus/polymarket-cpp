#pragma once

#include <cstdlib>
#include <memory>
#include <optional>
#include <string>

namespace examples {

inline std::optional<std::string> read_environment(const char* name) {
#ifdef _MSC_VER
	char* value = nullptr;
	if (::_dupenv_s(&value, nullptr, name) != 0 || !value)
		return std::nullopt;
	const std::unique_ptr<char, decltype(&std::free)> owned(value, &std::free);
	return std::string(owned.get());
#else
	if (const char* value = std::getenv(name))
		return std::string(value);
	return std::nullopt;
#endif
}

} // namespace examples
