#pragma once

#include <cctype>
#include <string>

namespace VsmrHoldingPoint
{
	inline std::string CompactIdentifier(const std::string& value)
	{
		std::string result;
		result.reserve(value.size());
		for (unsigned char ch : value)
			if (!std::isspace(ch)) result.push_back(static_cast<char>(std::toupper(ch)));
		return result;
	}

	// Flight-plan, bridge and catalog runways share the same 01..36 key.
	inline std::string NormalizeRunway(const std::string& value)
	{
		std::string runway = CompactIdentifier(value);
		if (runway.rfind("RWY", 0) == 0) runway.erase(0, 3);
		if (runway.empty()) return {};
		const char suffix = runway.back();
		const bool sided = suffix == 'L' || suffix == 'C' || suffix == 'R';
		const auto digits = runway.size() - (sided ? 1U : 0U);
		if (!digits || digits > 2) return {};
		for (std::size_t i = 0; i < digits; ++i)
			if (runway[i] < '0' || runway[i] > '9') return {};
		if (digits == 1) runway.insert(0, 1, '0');
		const int number = 10 * (runway[0] - '0') + (runway[1] - '0');
		return number >= 1 && number <= 36 ? runway : std::string{};
	}

	// Use a compact alias only for matching against operational access names.
	// Graph IDs, composite names and explicit synchronized values are not rewritten.
	inline std::string NormalizeRoutingPoint(const std::string& value)
	{
		std::string point = CompactIdentifier(value);
		if (point.find(':') != std::string::npos && point.rfind("HP:", 0) != 0) return value;
		if (point.size() > 3 && point.rfind("HP", 0) == 0)
		{
			if (point[2] == ':' || point[2] == '/' || point[2] == '-') point.erase(0, 3);
			else if (point[2] >= 'A' && point[2] <= 'Z') point.erase(0, 2);
		}
		const auto digits = point.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ");
		if (digits != 0 && digits != std::string::npos &&
			point.find_first_not_of("0123456789", digits) == std::string::npos)
		{
			const auto significant = point.find_first_not_of('0', digits);
			point.erase(digits, (significant == std::string::npos ? point.size() - 1 : significant) - digits);
		}
		return point;
	}
}
