#pragma once

#include "integrations/ParisRunwayRules.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace VsmrVsid
{
	inline constexpr std::size_t MaximumFieldBytes = 32U;

	inline constexpr std::size_t MaximumAutomaticModeBytes = 4096U;
	// Optional vSID schema 1.1 global: repeated ICAO=0; / ICAO=1; records.
	// Missing/malformed snapshots mean unknown, never an inferred Off state.
	inline std::map<std::string, bool> ParseAutomaticModes(std::string_view value)
	{
		std::map<std::string, bool> result;
		if (value.size() > MaximumAutomaticModeBytes || value.size() % 7U != 0U)
			return {};
		for (std::size_t offset = 0; offset < value.size(); offset += 7U)
		{
			const auto record = value.substr(offset, 7U);
			if (!std::all_of(record.begin(), record.begin() + 4, [](char c) {
				return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
			}) || record[4] != '=' || (record[5] != '0' && record[5] != '1') || record[6] != ';')
				return {};
			if (!result.emplace(std::string(record.substr(0, 4)), record[5] == '1').second)
				return {};
		}
		return result;
	}

	enum class CommandAction
	{
		AutomaticModeStatus,
		AutomaticModeToggle,
		LfpgMinimumTaxiing,
		LfpgGroundCrossing,
		LfpgLinked,
		LfpgUnlinked,
		ParisWLPG,
		ParisELPG,
		ParisWIPG,
		ParisEIPG,
		BeauvaisWest,
		BeauvaisEast,
		ResumeAutoConfiguration,
		Synchronize,
		ReloadConfiguration
	};

	enum class LfpgTaxiMode { MinimumTaxiing, GroundCrossing };

	// Consuming the text in EuroScope is only transport acknowledgement.
	// A provider with live areas can confirm the requested state separately.
	struct TaxiConfirmation
	{
		enum class Result { Waiting, Applied, TimedOut };
		LfpgTaxiMode requested;
		std::uint64_t started;

		Result Observe(std::optional<LfpgTaxiMode> published, std::uint64_t now) const noexcept
		{
			if (published == requested) return Result::Applied;
			return now - started >= 5000 ? Result::TimedOut : Result::Waiting;
		}
	};

	inline std::optional<LfpgTaxiMode> ParseLfpgTaxiMode(std::string_view value) noexcept
	{
		if (value == "M") return LfpgTaxiMode::MinimumTaxiing;
		if (value == "G") return LfpgTaxiMode::GroundCrossing;
		return std::nullopt;
	}

	inline bool IsLfpgTaxiAction(CommandAction action) noexcept
	{
		return action == CommandAction::LfpgMinimumTaxiing || action == CommandAction::LfpgGroundCrossing;
	}

	inline bool IsLfpgTaxiActionSelected(CommandAction action, std::optional<LfpgTaxiMode> lastSubmitted) noexcept
	{
		return (action == CommandAction::LfpgMinimumTaxiing && lastSubmitted == LfpgTaxiMode::MinimumTaxiing) ||
			(action == CommandAction::LfpgGroundCrossing && lastSubmitted == LfpgTaxiMode::GroundCrossing);
	}

	struct AircraftData
	{
		std::string sid;
		std::string runway;
		std::string clearedFlightLevel;

		bool operator==(const AircraftData& other) const noexcept
		{
			return sid == other.sid &&
				runway == other.runway &&
				clearedFlightLevel == other.clearedFlightLevel;
		}

		bool operator!=(const AircraftData& other) const noexcept
		{
			return !(*this == other);
		}
	};

	inline std::string NormalizeFieldValue(std::string_view value)
	{
		if (value.size() > MaximumFieldBytes ||
			std::find(value.begin(), value.end(), '\0') != value.end())
		{
			return {};
		}

		std::size_t first = 0;
		std::size_t last = value.size();
		while (first < last && std::isspace(static_cast<unsigned char>(value[first])) != 0)
			++first;
		while (last > first && std::isspace(static_cast<unsigned char>(value[last - 1])) != 0)
			--last;

		for (std::size_t index = first; index < last; ++index)
		{
			const unsigned char character = static_cast<unsigned char>(value[index]);
			if (character < 0x20U || character == 0x7fU)
				return {};
		}
		return std::string(value.substr(first, last - first));
	}

	template<class TokenMap>
	inline void AddTagTokens(
		TokenMap& tokens,
		const AircraftData* data)
	{
		tokens["vsid_sid"] = data != nullptr ? data->sid : "";
		tokens["vsid_rwy"] = data != nullptr ? data->runway : "";
		tokens["vsid_cfl"] = data != nullptr ? data->clearedFlightLevel : "";
	}

	inline bool IsRegionalAction(CommandAction action) noexcept
	{
		return action == CommandAction::ParisWLPG || action == CommandAction::ParisELPG ||
			action == CommandAction::ParisWIPG || action == CommandAction::ParisEIPG;
	}

	inline bool SupportsRegionalCommands(std::uint32_t major, std::uint32_t minor) noexcept
	{
		return major == 1U && minor >= 3U;
	}

	inline bool CommandRequiresAirport(CommandAction action) noexcept
	{
		return IsRegionalAction(action) || action == CommandAction::BeauvaisWest || action == CommandAction::BeauvaisEast || action == CommandAction::ResumeAutoConfiguration || action == CommandAction::AutomaticModeToggle ||
			action == CommandAction::LfpgMinimumTaxiing ||
			action == CommandAction::LfpgGroundCrossing ||
			action == CommandAction::LfpgLinked ||
			action == CommandAction::LfpgUnlinked;
	}

	inline bool IsParisAction(CommandAction action) noexcept
	{
		return IsRegionalAction(action) || action == CommandAction::BeauvaisWest || action == CommandAction::BeauvaisEast || action == CommandAction::LfpgLinked || action == CommandAction::LfpgUnlinked ||
			action == CommandAction::LfpgMinimumTaxiing ||
			action == CommandAction::LfpgGroundCrossing;
	}

	// Schema 1.2 introduced the Paris commands. Their availability does not
	// depend on receiving an airport's first runway-state snapshot.
	inline bool SupportsParisCommands(std::uint32_t major, std::uint32_t minor) noexcept
	{
		return major == 1U && minor >= 2U;
	}

	inline bool CanSubmitParisCommand(bool providerReady, bool commandLineBusy,
		bool commandsAvailable, std::string_view airport) noexcept
	{
		return providerReady && !commandLineBusy && commandsAvailable && VsmrParis::Supports(airport);
	}

	inline std::string NormalizeAirport(std::string_view airport)
	{
		std::size_t first = 0U;
		std::size_t last = airport.size();
		while (first < last &&
			std::isspace(static_cast<unsigned char>(airport[first])) != 0)
		{
			++first;
		}
		while (last > first &&
			std::isspace(static_cast<unsigned char>(airport[last - 1U])) != 0)
		{
			--last;
		}

		std::string normalized;
		for (std::size_t index = first; index < last; ++index)
		{
			const unsigned char character =
				static_cast<unsigned char>(airport[index]);
			if (character >= 'a' && character <= 'z')
				normalized.push_back(static_cast<char>(character - 'a' + 'A'));
			else if ((character >= 'A' && character <= 'Z') ||
				(character >= '0' && character <= '9'))
				normalized.push_back(static_cast<char>(character));
			else
				return {};
		}
		return normalized.size() == 4U ? normalized : std::string();
	}

	inline std::string BuildCommand(CommandAction action, std::string_view airport)
	{
		const std::string normalizedAirport = NormalizeAirport(airport);
		if (CommandRequiresAirport(action) && normalizedAirport.empty())
			return {};

		switch (action)
		{
		case CommandAction::AutomaticModeStatus:
			return ".vsid auto status";
		case CommandAction::AutomaticModeToggle:
			return ".vsid auto " + normalizedAirport;
		case CommandAction::ResumeAutoConfiguration:
			return ".vsid autoconfig " + normalizedAirport + " auto";
		case CommandAction::LfpgMinimumTaxiing:
		case CommandAction::LfpgGroundCrossing:
			return normalizedAirport == "LFPG"
				? ".vsid area LFPG OFF"
				: std::string();
		case CommandAction::LfpgLinked:
		case CommandAction::LfpgUnlinked:
			if (normalizedAirport == "LFPG") return ".vsid rule LFPG opposing";
			return normalizedAirport == "LFPO"
				? ".vsid paris " + normalizedAirport + " " + (action == CommandAction::LfpgLinked ? "linked" : "unlinked")
				: std::string();
		case CommandAction::Synchronize:
			return ".vsid sync";
		case CommandAction::ParisWLPG:
		case CommandAction::ParisELPG:
		case CommandAction::ParisWIPG:
		case CommandAction::ParisEIPG:
			return VsmrParis::IsRegional(normalizedAirport)
				? ".vsid paris " + normalizedAirport + " " + (action == CommandAction::ParisWLPG ? "wlpg" :
					action == CommandAction::ParisELPG ? "elpg" : action == CommandAction::ParisWIPG ? "wipg" : "eipg")
				: std::string();
		case CommandAction::ReloadConfiguration:
			return ".vsid reload";
		default:
			return {};
		}
	}

	// Area names are independent geographic toggles, not names of taxi modes.
	// Start from OFF so Minimum Taxiing is repeatable regardless of current state.
	inline std::vector<std::string> BuildCommandSequence(CommandAction action, std::string_view airport)
	{
		const auto first = BuildCommand(action, airport);
		if (first.empty()) return {};
		if (action == CommandAction::LfpgMinimumTaxiing)
			return { first, ".vsid area LFPG NORTH", ".vsid area LFPG SOUTH" };
		return { first };
	}

	struct RuntimeActionDefinition
	{
		CommandAction action;
		const char* objectId;
		const char* label;
		const char* tooltip;
	};

	inline bool HasPublishedAircraftData(const AircraftData& data) noexcept
	{
		return !data.sid.empty() ||
			!data.runway.empty() ||
			!data.clearedFlightLevel.empty();
	}

	inline constexpr std::array<RuntimeActionDefinition, 1> AirportRuntimeActions = { {
		{ CommandAction::AutomaticModeToggle,
			"runtime.vsid.auto", "Toggle auto",
			"Toggle vSID automatic mode for the active airport" }
	} };

	inline constexpr std::array<RuntimeActionDefinition, 2> LfpgModeActions = { {
		{ CommandAction::LfpgMinimumTaxiing,
			"runtime.vsid.lfpg-minimum-taxiing", "Minimum Taxiing",
			"Enable LFPG NORTH and SOUTH areas (Minimum Taxiing). Highlight follows live vSID area state when available." },
		{ CommandAction::LfpgGroundCrossing,
			"runtime.vsid.lfpg-ground-crossing", "Ground Crossing",
			"Disable LFPG areas (Ground Crossing). Highlight follows live vSID area state when available." }
	} };

	inline constexpr std::array<RuntimeActionDefinition, 2> LfpgLinkActions = { {
		{ CommandAction::LfpgLinked,
			"runtime.vsid.lfpg-linked", "Linked",
			"Select Linked manually. Highlight follows the current vSID rules, including Auto changes." },
		{ CommandAction::LfpgUnlinked,
			"runtime.vsid.lfpg-unlinked", "Unlinked",
			"Select Unlinked manually. Highlight follows the current vSID rules, including Auto changes." }
	} };

	inline constexpr std::array<RuntimeActionDefinition, 4> RegionalActions = { {
		{ CommandAction::ParisWLPG, "runtime.vsid.wlpg", "WL", "West Lie (LFPG perspective); manual configuration" },
		{ CommandAction::ParisELPG, "runtime.vsid.elpg", "EL", "East Lie (LFPG perspective); manual configuration" },
		{ CommandAction::ParisWIPG, "runtime.vsid.wipg", "IPGW", "West Inverse (LFPG perspective); manual configuration" },
		{ CommandAction::ParisEIPG, "runtime.vsid.eipg", "IPOW", "East Inverse (LFPG perspective); manual configuration" }
	} };

	inline constexpr std::array<RuntimeActionDefinition, 2> BeauvaisActions = { {
		{ CommandAction::BeauvaisWest, "runtime.vsid.beauvais-west", "CDG West", "Select LFOB rules for CDG west (PGEAST off)" },
		{ CommandAction::BeauvaisEast, "runtime.vsid.beauvais-east", "CDG East", "Select LFOB rules for CDG east (PGEAST on)" }
	} };

	inline constexpr std::array<RuntimeActionDefinition, 3> GeneralRuntimeActions = { {
		{ CommandAction::AutomaticModeStatus,
			"runtime.vsid.auto-status", "Auto status",
			"Show vSID automatic-mode status" },
		{ CommandAction::Synchronize,
			"runtime.vsid.sync", "Synchronize",
			"Synchronize vSID with the network" },
		{ CommandAction::ReloadConfiguration,
			"runtime.vsid.reload", "Reload config",
			"Reload vSID configuration files" }
	} };

	inline constexpr std::array<RuntimeActionDefinition, 1> ConfigurationRuntimeActions = { {
		{ CommandAction::ResumeAutoConfiguration, "runtime.vsid.resume-autoconfig", "Resume auto config",
			"Release this airport's manual configuration override; let vSID select rules from active runways. Does not change SID assignment Auto or EuroScope runways." }
	} };

	inline bool TryParseRuntimeActionId(
		std::string_view objectId,
		CommandAction& outAction) noexcept
	{
		auto findAction = [&](const auto& definitions)
		{
			for (const RuntimeActionDefinition& definition : definitions)
			{
				if (definition.objectId == objectId)
				{
					outAction = definition.action;
					return true;
				}
			}
			return false;
		};
		return findAction(AirportRuntimeActions) ||
			findAction(LfpgModeActions) ||
			findAction(LfpgLinkActions) ||
			findAction(RegionalActions) ||
			findAction(BeauvaisActions) ||
			findAction(ConfigurationRuntimeActions) ||
			findAction(GeneralRuntimeActions);
	}

}
