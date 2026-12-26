#pragma once

#include "aircraft/HoldingPointIdentifiers.hpp"
#include "rapidjson/document.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace VsmrHoldingPoint
{
	// EuroScope rewrites ':' in flight-plan remarks, which turned HP:A3 into
	// separate "HP A3" tokens. A slash follows the normal ICAO remarks shape
	// and survives synchronization as one token.
	inline constexpr const char* Marker = "VSMRHP/";
	inline constexpr const char* LegacyMarker = "HP:";
	inline constexpr std::size_t MaximumValueLength = 8;
	inline constexpr auto PendingValueLifetime = std::chrono::seconds(15);

	// Routing preferences are local suggestions. They never enter pending edits,
	// flight plan remarks or the list of assignments to clean up after takeoff.
	std::string SmartGroundPreference(const std::string& airport, const std::string& runway, char wake);

	// Keeping local edits visible while EuroScope synchronizes the remarks
	struct PendingValue
	{
		std::string value;
		std::chrono::steady_clock::time_point submittedAt;
	};

	inline std::mutex PendingValuesMutex;
	inline std::unordered_map<std::string, PendingValue> PendingValues;
	// Callsigns retained for airborne remark cleanup
	inline std::unordered_set<std::string> CallsignsWithHoldingPoint;

	inline std::string Trim(const std::string& value)
	{
		const auto first = std::find_if_not(
			value.begin(), value.end(),
			[](unsigned char character) { return std::isspace(character) != 0; });
		if (first == value.end())
			return "";

		const auto last = std::find_if_not(
			value.rbegin(), value.rend(),
			[](unsigned char character) { return std::isspace(character) != 0; }).base();
		return std::string(first, last);
	}

	inline bool StartsWithAsciiCaseInsensitive(const std::string& value, const char* prefix)
	{
		const std::size_t length = std::char_traits<char>::length(prefix);
		if (value.size() < length)
			return false;
		for (std::size_t index = 0; index < length; ++index)
		{
			if (std::toupper(static_cast<unsigned char>(value[index])) !=
				std::toupper(static_cast<unsigned char>(prefix[index])))
			{
				return false;
			}
		}
		return true;
	}

	inline std::size_t MarkerValueOffset(const std::string& token)
	{
		if (StartsWithAsciiCaseInsensitive(token, Marker))
			return std::char_traits<char>::length(Marker);
		if (StartsWithAsciiCaseInsensitive(token, LegacyMarker))
			return std::char_traits<char>::length(LegacyMarker);
		return std::string::npos;
	}

	inline bool IsBareLegacyMarker(const std::string& token)
	{
		return token.size() == 2 &&
			std::toupper(static_cast<unsigned char>(token[0])) == 'H' &&
			std::toupper(static_cast<unsigned char>(token[1])) == 'P';
	}

	inline std::string NormalizeCallsign(const std::string& callsign)
	{
		return CompactIdentifier(callsign);
	}

	inline bool Normalize(const std::string& input, std::string& normalized, std::string* error = nullptr)
	{
		normalized = Trim(input);
		std::transform(
			normalized.begin(), normalized.end(), normalized.begin(),
			[](unsigned char character) { return static_cast<char>(std::toupper(character)); });

		if (normalized.empty())
			return true;
		if (normalized.size() > MaximumValueLength)
		{
			if (error != nullptr)
				*error = "Holding points can contain at most 8 characters.";
			return false;
		}

		const bool valid = std::all_of(
			normalized.begin(), normalized.end(),
			[](unsigned char character)
			{
				return std::isalnum(character) != 0 || character == '-' || character == '/';
			});
		if (!valid)
		{
			if (error != nullptr)
				*error = "Use only letters, numbers, '-' or '/' in a holding point.";
			return false;
		}

		return true;
	}

	// Match a known value exactly first. Only use aliases if the catalog
	// identifies a single point (two differently padded names can coexist).
	inline std::string MatchPoint(const std::vector<std::string>& points, const std::string& value)
	{
		const auto key = NormalizeRoutingPoint(value);
		if (key.empty()) return {};
		const auto literal = CompactIdentifier(value);
		std::string match;
		bool ambiguous = false;
		for (const auto& point : points)
		{
			if (point == literal) return point;
			if (NormalizeRoutingPoint(point) != key) continue;
			if (!match.empty() && match != point) ambiguous = true;
			match = point;
		}
		return ambiguous ? std::string{} : match;
	}

	struct RunwayCatalog
	{
		std::vector<std::string> points;
		std::unordered_map<char, std::string> preferences;

		void ReadPreferences(const rapidjson::Value& airport, const std::string& runway)
		{
			preferences.clear();
			if (!airport.IsObject())
				return;
			const auto rules = airport.FindMember("smart_ground_preferences");
			if (rules == airport.MemberEnd() || !rules->value.IsObject())
				return;
			const auto key = NormalizeRunway(runway);
			if (key.empty()) return;
			auto entry = rules->value.FindMember(key.c_str());
			if (entry == rules->value.MemberEnd())
				entry = std::find_if(rules->value.MemberBegin(), rules->value.MemberEnd(), [&](const auto& rule) {
					return NormalizeRunway(rule.name.GetString()) == key;
				});
			if (entry == rules->value.MemberEnd() || !entry->value.IsObject())
				return;
			for (auto it = entry->value.MemberBegin(); it != entry->value.MemberEnd(); ++it)
			{
				if (it->name.GetStringLength() != 1 || !it->value.IsString())
					continue;
				const char wake = static_cast<char>(std::toupper(static_cast<unsigned char>(it->name.GetString()[0])));
				if (wake != 'L' && wake != 'M' && wake != 'H' && wake != 'J')
					continue;
				auto point = MatchPoint(points, std::string(it->value.GetString(), it->value.GetStringLength()));
				if (!point.empty())
					preferences[wake] = std::move(point);
			}
		}

		std::string Preferred(char wake) const
		{
			const auto found = preferences.find(static_cast<char>(std::toupper(static_cast<unsigned char>(wake))));
			return found != preferences.end() ? found->second : std::string();
		}
	};

	struct MenuOption
	{
		std::string point;
		bool manualOnly = false;
		bool ppr = false;
		bool selected = false;
	};

	// Operational access is determined by the live engine. Catalog entries
	// without a graph route are still valid explicit EuroScope assignments.
	inline std::vector<MenuOption> MenuOptions(const std::vector<std::string>& catalog,
		const std::vector<std::string>& compatible, const std::vector<std::string>& ppr,
		bool hasContext, const std::string& explicitPoint)
	{
		std::vector<MenuOption> options;
		if (!hasContext)
		{
			for (const auto& point : catalog)
				options.push_back({point, false, false, point == explicitPoint});
			return options;
		}
		std::vector<std::string> manual;
		for (const auto& point : catalog)
			if (MatchPoint(compatible, point).empty()) manual.push_back(point);
		const auto assigned = MatchPoint(compatible, explicitPoint);
		for (const auto& point : compatible)
			options.push_back({point, false, !MatchPoint(ppr, point).empty(), point == assigned});
		const auto selectedManual = assigned.empty() ? MatchPoint(manual, explicitPoint) : std::string{};
		if (selectedManual.empty() && assigned.empty() && !explicitPoint.empty())
			manual.push_back(explicitPoint);
		for (const auto& point : manual)
			options.push_back({point, true, false, point == selectedManual || point == explicitPoint});
		return options;
	}

	inline std::vector<std::string> SplitRemarks(const std::string& remarks)
	{
		std::istringstream stream(remarks);
		std::vector<std::string> tokens;
		std::string token;
		while (stream >> token)
			tokens.push_back(std::move(token));
		return tokens;
	}

	inline std::string JoinRemarks(const std::vector<std::string>& tokens)
	{
		std::string result;
		for (const std::string& token : tokens)
		{
			if (!result.empty())
				result.push_back(' ');
			result += token;
		}
		return result;
	}

	inline std::string Read(const std::string& remarks)
	{
		const std::vector<std::string> tokens = SplitRemarks(remarks);
		std::string latestValue;
		for (std::size_t index = 0; index < tokens.size(); ++index)
		{
			const std::size_t offset = MarkerValueOffset(tokens[index]);
			if (offset != std::string::npos)
			{
				std::string value;
				if (Normalize(tokens[index].substr(offset), value) && !value.empty())
					latestValue = value;
				continue;
			}

			// Compatibility with remarks already rewritten by EuroScope from
			// "HP:value" to "HP value". The last marker is the newest one.
			if (IsBareLegacyMarker(tokens[index]) && index + 1 < tokens.size())
			{
				std::string value;
				if (Normalize(tokens[index + 1], value) && !value.empty() && value != "/")
				{
					latestValue = value;
					++index;
				}
			}
		}
		return latestValue;
	}

	inline std::string WithoutHoldingPoint(const std::string& text)
	{
		std::vector<std::string> retained;
		for (const std::string& token : SplitRemarks(text))
		{
			if (MarkerValueOffset(token) == std::string::npos)
				retained.push_back(token);
		}
		return JoinRemarks(retained);
	}

	inline std::string Write(const std::string& remarks, const std::string& normalizedValue)
	{
		const std::vector<std::string> existingTokens = SplitRemarks(remarks);
		std::vector<std::string> tokens;
		// Replacing every current and legacy marker while preserving other remarks
		for (std::size_t index = 0; index < existingTokens.size(); ++index)
		{
			const std::string& token = existingTokens[index];
			if (MarkerValueOffset(token) != std::string::npos)
				continue;

			if (IsBareLegacyMarker(token) && index + 1 < existingTokens.size())
			{
				std::string legacyValue;
				const bool rewrittenMarker =
					(Normalize(existingTokens[index + 1], legacyValue) && !legacyValue.empty()) ||
					existingTokens[index + 1] == "/";
				if (rewrittenMarker)
				{
					++index;
					continue;
				}
			}

			tokens.push_back(token);
		}
		if (!normalizedValue.empty())
			tokens.emplace_back(std::string(Marker) + normalizedValue);
		return JoinRemarks(tokens);
	}

	inline void RememberPending(const std::string& callsign, const std::string& normalizedValue)
	{
		const std::string key = NormalizeCallsign(callsign);
		if (key.empty())
			return;

		std::lock_guard<std::mutex> guard(PendingValuesMutex);
		PendingValues[key] = { normalizedValue, std::chrono::steady_clock::now() };
		if (normalizedValue.empty())
			CallsignsWithHoldingPoint.erase(key);
		else
			CallsignsWithHoldingPoint.insert(key);
	}

	inline void ForgetPending(const std::string& callsign)
	{
		const std::string key = NormalizeCallsign(callsign);
		if (key.empty())
			return;

		std::lock_guard<std::mutex> guard(PendingValuesMutex);
		PendingValues.erase(key);
		CallsignsWithHoldingPoint.erase(key);
	}

	inline void ClearPending()
	{
		std::lock_guard<std::mutex> guard(PendingValuesMutex);
		PendingValues.clear();
		CallsignsWithHoldingPoint.clear();
	}

	inline std::vector<std::string> KnownCallsigns()
	{
		std::lock_guard<std::mutex> guard(PendingValuesMutex);
		return std::vector<std::string>(CallsignsWithHoldingPoint.begin(), CallsignsWithHoldingPoint.end());
	}

	inline std::string Resolve(const std::string& callsign, const std::string& remarks)
	{
		const std::string synchronizedValue = Read(remarks);
		const std::string key = NormalizeCallsign(callsign);
		if (key.empty())
			return synchronizedValue;

		std::lock_guard<std::mutex> guard(PendingValuesMutex);
		const auto pending = PendingValues.find(key);
		if (pending == PendingValues.end())
		{
			if (synchronizedValue.empty())
				CallsignsWithHoldingPoint.erase(key);
			else
				CallsignsWithHoldingPoint.insert(key);
			return synchronizedValue;
		}

		if (pending->second.value == synchronizedValue)
		{
			PendingValues.erase(pending);
			if (synchronizedValue.empty())
				CallsignsWithHoldingPoint.erase(key);
			else
				CallsignsWithHoldingPoint.insert(key);
			return synchronizedValue;
		}

		// Keeping the optimistic value until EuroScope echoes it or the edit times out
		if (std::chrono::steady_clock::now() - pending->second.submittedAt <= PendingValueLifetime)
			return pending->second.value;

		PendingValues.erase(pending);
		if (synchronizedValue.empty())
			CallsignsWithHoldingPoint.erase(key);
		else
			CallsignsWithHoldingPoint.insert(key);
		return synchronizedValue;
	}
}
