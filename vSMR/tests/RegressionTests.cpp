#include <Windows.h>
#include <objidl.h>

#include "aircraft/GroundState.hpp"
#include "aircraft/Language.hpp"
#include "aircraft/HoldingPoint.hpp"
#include "aircraft/Released.hpp"
#include "aviso/AvisoDocumentModel.hpp"
#include "aviso/AvisoPalettePreference.hpp"
#include "aviso/AvisoRunwayVisibility.hpp"
#include "bootstrap/loader/RuntimeReleaseState.hpp"
#include "config/RuntimeConfig.hpp"
#include "config/RuntimeConfig.Internal.hpp"
#include "config/ProfileNormalization.hpp"
#include "control_center/ControlCenterMessageProtocol.hpp"
#include "control_center/RuntimeResourceFiles.hpp"
#include "control_center/WebMessageValidation.hpp"
#include "integrations/CdmBridgeData.hpp"
#include "integrations/VsidBridgeData.hpp"
#include "integrations/ProxyBridgeSnapshot.hpp"
#include "insets/TimerCountdownState.hpp"
#include "insets/InsetSnapFeedback.hpp"
#include "insets/InsetSnapGeometry.hpp"
#include "insets/ProxyTimerState.hpp"
#include "insets/AvisoViewportCenter.hpp"
#include "datalink/ProxyDatalinkView.hpp"
#include "insets/WeatherInsetLayout.hpp"
#include "radar/RecentAirports.hpp"
#include "radar/RuntimeMenuInputPolicy.hpp"
#include "radar/DisplayModeVisibility.hpp"
#include "radar/RadarScreenTypes.hpp"
#include "radar/RadarGeometry.hpp"
#include "rdf/RdfTransmissionState.hpp"
#include "rdf/ProxyRdfState.hpp"
#include "safety/RimcasLogic.hpp"
#include "safety/RunwayTraffic.hpp"
#include "scene/TargetRoleLogic.hpp"
#include "shared/JsonInputLimits.hpp"
#include "shared/RapidJsonUtils.hpp"
#include "AvisoRasterPipelineTests.hpp"
#include "AvisoOverridesTests.hpp"
#include "AvisoSharedConfigTests.hpp"
#include "FileUpdateTests.hpp"
#include "ControlCenterPreviewTests.hpp"
#include "LayeredConfigTests.hpp"
#include "ConfigurationRegressionTests.hpp"
#include "SharedRenderingTests.hpp"
#include "PerformanceDiagnosticsTests.hpp"
#include "AvisoRasterRendererTests.hpp"
#include "AvisoProjectionTests.hpp"
#include "AuditRegressionTests.hpp"
#include "PluginBridgeTests.hpp"
#include "TagColorRuleTests.hpp"
#include "StandArrivalTests.hpp"
#include "PinedeProtocolTests.hpp"
#include "SmartGroundAlertTests.hpp"
#include "SmartGroundOverlayTests.hpp"
#include "SmartGroundReplayTests.hpp"
#include "SmartGroundOriginTests.hpp"
#include "SmartGroundOfflineReplayTests.hpp"
#include "SmartGroundTests.hpp"
#include "SmartGroundLyonTests.hpp"
#include "SmartGroundRouteEditTests.hpp"
#include "SmartGroundListTests.hpp"
#include "SmartGroundPreviewTests.hpp"
#include "UpdaterUrlPolicyTests.hpp"
#include "updater/GroundLayoutAviso.hpp"
#include "tags/TagDefinitionUtils.hpp"
#include "weather/WeatherStore.hpp"
#include "diagnostics/ZoomDiagnostics.hpp"

#include "rapidjson/document.h"
#include "rapidjson/stringbuffer.h"
#include "rapidjson/writer.h"

#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
	int FailureCount = 0;

	void Expect(bool condition, const std::string& name)
	{
		if (condition)
			return;

		++FailureCount;
		std::cerr << "FAILED: " << name << '\n';
	}

	void TestAirportPaletteAndEditorInput()
	{
		// A previously saved Dark choice wins even when the bundled airport
		// default was changed to Real after that ASR was written.
		Expect(VsmrAvisoPalettePreference::InitialPalette("dark", "real") == "dark",
			"saved AVISO palette takes priority over a newer airport default");
		Expect(VsmrAvisoPalettePreference::InitialPalette(nullptr, "real") == "real" &&
			VsmrAvisoPalettePreference::InitialPalette("", "light") == "light",
			"new AVISO views use the configured airport palette");
		Expect(VsmrAvisoPalettePreference::ForAirport("real", nullptr, "light") == "real" &&
			VsmrAvisoPalettePreference::ForAirport("", "real", "light") == "real" &&
			VsmrAvisoPalettePreference::ForAirport("", nullptr, "light") == "light",
			"returning to an airport restores its own palette before using its default");
		Expect(VsmrRuntimeMenuInput::IsRepeatedWindowOpen(1200, 1000, 500) &&
			!VsmrRuntimeMenuInput::IsRepeatedWindowOpen(1600, 1000, 500) &&
			!VsmrRuntimeMenuInput::IsRepeatedWindowOpen(1200, 0, 500),
			"runtime editors open once per double-click interval");
		for (const auto id : { "runtime.airport",
			"runtime.datalink.credentials", "runtime.preset.rename", "runtime.button.control-center" })
		{
			Expect(VsmrRuntimeMenuInput::NeedsHostClickContext(id) &&
				VsmrRuntimeMenuInput::OpensWindow(id),
				std::string("runtime window requires EuroScope's click context: ") + id);
		}
		Expect(VsmrRuntimeMenuInput::NeedsHostClickContext("runtime.cdm.airport.LFPG") &&
			!VsmrRuntimeMenuInput::OpensWindow("runtime.cdm.airport.LFPG") &&
			VsmrRuntimeMenuInput::NeedsHostClickContext("runtime.cdm.capacity"),
			"CDM command actions use EuroScope's screen-object callback and host window context");
		Expect(VsmrRuntimeMenuInput::NeedsHostClickContext("runtime.vsid.sync") &&
			!VsmrRuntimeMenuInput::OpensWindow("runtime.vsid.sync") &&
			!VsmrRuntimeMenuInput::NeedsHostClickContext("runtime.datalink.poll"),
			"host command-line actions use EuroScope's click context without window debouncing");
	}

	std::string ReadTextFile(const std::filesystem::path& path)
	{
		std::ifstream input(path, std::ios::binary);
		std::ostringstream buffer;
		buffer << input.rdbuf();
		return buffer.str();
	}

	void TestRapidJsonUtilities()
	{
		rapidjson::Document source;
		source.Parse<0>("{\"name\":\"source\",\"enabled\":true,\"items\":[1,\"two\"]}");
		const char embeddedNull[] = { 'a', '\0', 'b' };
		rapidjson::Value embeddedValue;
		embeddedValue.SetString(
			embeddedNull,
			static_cast<rapidjson::SizeType>(sizeof(embeddedNull)),
			source.GetAllocator());
		rapidjson::Value embeddedKey;
		embeddedKey.SetString("embedded", source.GetAllocator());
		source.AddMember(embeddedKey, embeddedValue, source.GetAllocator());
		rapidjson::Document destination;
		destination.SetObject();
		rapidjson::Value clone;
		VsmrRapidJson::CloneJsonValue(source, clone, destination.GetAllocator());
		Expect(
			clone.IsObject() && clone["name"].IsString() &&
			std::string(clone["name"].GetString()) == "source" &&
			clone["items"].IsArray() && clone["items"].Size() == 2U &&
			clone["embedded"].IsString() &&
			clone["embedded"].GetStringLength() == sizeof(embeddedNull),
			"shared RapidJSON utility deep-copies objects and arrays");

		VsmrRapidJson::SetStringMember(
			source,
			"name",
			"changed",
			source.GetAllocator());
		Expect(
			std::string(clone["name"].GetString()) == "source",
			"shared RapidJSON clone owns copied strings");

		char borrowedText[] = "borrowed";
		rapidjson::Document borrowedSource;
		borrowedSource.SetObject();
		rapidjson::Value borrowedKey;
		borrowedKey.SetString("value", borrowedSource.GetAllocator());
		rapidjson::Value borrowedValue;
		borrowedValue.SetString(
			borrowedText,
			static_cast<rapidjson::SizeType>(sizeof(borrowedText) - 1U));
		borrowedSource.AddMember(borrowedKey, borrowedValue, borrowedSource.GetAllocator());
		rapidjson::Value borrowedClone;
		VsmrRapidJson::CloneJsonValue(
			borrowedSource,
			borrowedClone,
			destination.GetAllocator());
		borrowedText[0] = 'X';
		Expect(
			std::string(borrowedClone["value"].GetString()) == "borrowed",
			"shared RapidJSON clone does not retain borrowed string storage");

		VsmrRapidJson::SetBoolMember(
			clone,
			"enabled",
			false,
			destination.GetAllocator());
		VsmrRapidJson::AddString(
			clone,
			"status",
			"ok",
			destination.GetAllocator());
		Expect(
			clone["enabled"].IsBool() && !clone["enabled"].GetBool() &&
			clone["status"].IsString() && std::string(clone["status"].GetString()) == "ok",
			"shared RapidJSON utility updates scalar members");
	}

	void TestJsonInputLimitBoundaries()
	{
		std::string error;
		VsmrJsonInputLimits::Limits limits;
		limits.maximumDepth = 2U;
		Expect(
			!VsmrJsonInputLimits::Validate("[[[]]]", limits, error),
			"shared JSON validator enforces nesting depth");

		limits = {};
		limits.maximumStringBytes = 3U;
		Expect(
			!VsmrJsonInputLimits::Validate(R"json({"x":"four"})json", limits, error),
			"shared JSON validator enforces string length");

		limits = {};
		limits.maximumValues = 2U;
		Expect(
			!VsmrJsonInputLimits::Validate("[1,2]", limits, error),
			"shared JSON validator enforces total value count");

		limits = {};
		limits.maximumContainerEntries = 2U;
		Expect(
			!VsmrJsonInputLimits::Validate("[1,2,3]", limits, error),
			"shared JSON validator enforces container size");

		limits = {};
		limits.maximumFeatures = 1U;
		Expect(
			!VsmrJsonInputLimits::Validate(
				R"json({"features":[{},{}]})json",
				limits,
				error),
			"shared JSON validator enforces AVISO feature count");

		limits = {};
		limits.maximumCoordinatePairs = 1U;
		Expect(
			!VsmrJsonInputLimits::Validate(
				R"json({"coordinates":[[1,2],[3,4]]})json",
				limits,
				error),
			"shared JSON validator enforces AVISO coordinate count");

		std::string oversizedConfig(CConfig::MaximumSerializedInputBytes + 1U, ' ');
		Expect(
			!CConfig::validateSerializedInputLimits(oversizedConfig, error),
			"configuration validation rejects oversized input before parsing");
		rapidjson::Document oversizedConfigDocument;
		std::string oversizedConfigParseError;
		Expect(
			!VsmrRuntimeConfigInternal::ParseValidatedArray(
				oversizedConfig,
				oversizedConfigDocument,
				&oversizedConfigParseError) &&
				oversizedConfigParseError.find("16 MB") != std::string::npos,
			"configuration parser bounds arbitrary serialized input");
		oversizedConfig.clear();
		oversizedConfig.shrink_to_fit();

		const std::filesystem::path boundedConfigPath =
			std::filesystem::temp_directory_path() /
			(L"vSMR_bounded_config_" +
				std::to_wstring(::GetCurrentProcessId()) + L"_" +
				std::to_wstring(::GetTickCount64()) + L".json");
		{
			std::ofstream output(boundedConfigPath, std::ios::binary | std::ios::trunc);
			output << "[]";
		}
		std::string boundedContents;
		std::string boundedError;
		rapidjson::Document boundedDocument;
		const bool boundedRead = VsmrRuntimeConfigInternal::ReadFileContents(
			boundedConfigPath.u8string(),
			boundedContents,
			&boundedError);
		Expect(
			boundedRead &&
				VsmrRuntimeConfigInternal::ParseSizeBoundedArray(
					boundedContents,
					boundedDocument,
					&boundedError),
			"configuration file pipeline parses bytes after the reader bounds their size");

		const std::filesystem::path oversizedConfigPath =
			boundedConfigPath.parent_path() /
			(L"vSMR_oversized_config_" +
				std::to_wstring(::GetCurrentProcessId()) + L"_" +
				std::to_wstring(::GetTickCount64()) + L".json");
		{
			std::ofstream output(oversizedConfigPath, std::ios::binary | std::ios::trunc);
			output.seekp(static_cast<std::streamoff>(CConfig::MaximumSerializedInputBytes));
			output.put(' ');
		}
		boundedContents = "stale";
		boundedError.clear();
		Expect(
			!VsmrRuntimeConfigInternal::ReadFileContents(
				oversizedConfigPath.u8string(),
				boundedContents,
				&boundedError) &&
				boundedContents.empty() &&
				boundedError.find("16 MB") != std::string::npos,
			"configuration reader rejects oversized files before allocation and parsing");
		std::error_code cleanupError;
		std::filesystem::remove(boundedConfigPath, cleanupError);
		cleanupError.clear();
		std::filesystem::remove(oversizedConfigPath, cleanupError);

		std::string oversizedAviso(AvisoDocumentModel::MaximumSerializedInputBytes + 1U, ' ');
		Expect(
			!AvisoDocumentModel::ValidateSerializedInputLimits(oversizedAviso, error),
			"AVISO validation rejects oversized input before parsing");
	}

	void TestGroundState()
	{
		struct AssignedData
		{
			int speed = 0;
			std::string scratchpad = "KEEP", status = "PUSH";
			bool reject = false;
			int GetAssignedSpeed() const { return speed; }
			bool SetAssignedSpeed(int value) { if (reject) return false; speed = value; return true; }
			const char* GetScratchPadString() const { return scratchpad.c_str(); }
			bool SetScratchPadString(const char* value)
			{
				if (reject) return false;
				if (std::string(value) == "TAXI") status = value;
				scratchpad = value;
				return true;
			}
		};
		for (const int speed : {0, 10, 19, 250})
		{
			AssignedData data;
			data.speed = speed;
			Expect(VsmrGroundStateSync::SetTaxiForHoldingPoint(data), "HP click applies Taxi");
			Expect(data.status == "TAXI" && data.scratchpad == "KEEP", "HP click preserves scratchpad");
			Expect(data.speed == (VsmrGroundStateSync::IsReservedAssignedSpeed(speed) ? 0 : speed), "HP clears only shared lineup marker, not real speed");
		}
		AssignedData rejected;
		rejected.reject = true;
		Expect(!VsmrGroundStateSync::SetTaxiForHoldingPoint(rejected) && rejected.status == "PUSH" && rejected.scratchpad == "KEEP", "rejected HP Taxi is not reported as successful");
		Expect(VsmrRimcasLogic::RunwayHalfWidth("LFLB", "18", "36") == 22.5f &&
			VsmrRimcasLogic::RunwayHalfWidth("LFLB", "18L", "36R") == 30.0f,
			"LFLB paved and grass runway footprints use their distinct published widths");
		Expect(55.0 > VsmrRimcasLogic::RunwayHalfWidth("LFLB", "18", "36") &&
			VsmrRimcasLogic::RunwayHalfWidth("LFPG", "08L", "26R") == 92.5f,
			"LFLB parallel taxiway is outside occupancy without changing other airport corridors");
		Expect(VsmrTargetRoleLogic::HasUnknownAirportGroundRole(false, true, true, false, false),
			"LFNM-to-LSZH at LFMN is an unknown local role and uses the gray palette");
		Expect(!VsmrTargetRoleLogic::HasUnknownAirportGroundRole(false, true, true, true, false) &&
			!VsmrTargetRoleLogic::HasUnknownAirportGroundRole(false, true, true, false, true) &&
			!VsmrTargetRoleLogic::HasUnknownAirportGroundRole(true, true, true, false, false) &&
			!VsmrTargetRoleLogic::HasUnknownAirportGroundRole(false, false, true, false, false),
			"valid local flights, airborne traffic and uncorrelated targets retain their configured palettes");
		Expect(classifyGroundStateWithSharedState("TAXI", 10, true, 11) == GroundStateCategory::Cross &&
			classifyGroundStateWithSharedState("NSTS", 10, false, 11) == GroundStateCategory::Nsts,
			"Cross is shared through TAXI plus reserved marker and revoked by a foreign status change");
		Expect(VsmrRimcasLogic::IsRunwayEntryAuthorized(GroundStateCategory::Cross) &&
			!VsmrRimcasLogic::IsRunwayEntryAuthorized(GroundStateCategory::Taxi),
			"only an explicit crossing clearance suppresses runway incursion, ordinary taxi does not");
		Expect(VsmrLanguage::Read("PBN/A1 RMK/TCAS /fr") == "/FR" &&
			VsmrLanguage::Read("RMK/EN") == "/EN" && VsmrLanguage::Read("REG/FRENCH /FRA").empty(),
			"language reads only complete markers from shared flight plan remarks");
		Expect(VsmrLanguage::Write("PBN/A1 RMK/TCAS /EN HP/N4", "/FR") == "PBN/A1 RMK/TCAS HP/N4 /FR" &&
			VsmrLanguage::Write("/FR /EN RMK/TCAS", "") == "RMK/TCAS",
			"language replacement and clear preserve PBN, holding point and unrelated remarks");
		Expect(classifyGroundState("ST-UP", 0, false) == GroundStateCategory::Stup, "ground state startup alias");
		Expect(classifyGroundState("P/B", 3, false) == GroundStateCategory::Push, "ground state push alias");
		Expect(classifyGroundState("LINE UP", 0, true) == GroundStateCategory::Lnup, "ground state lineup alias");
		Expect(classifyGroundState("", 0, false) == GroundStateCategory::Gate, "stationary empty state defaults to gate");
		Expect(classifyGroundState("", 2, false) == GroundStateCategory::Unknown, "moving empty state stays unknown");
		Expect(!shouldDisplayTagInTowerMode("STUP", 0, false, 0), "tower mode hides startup");
		Expect(shouldDisplayTagInTowerMode("TAXI", 8, false, 0), "tower mode shows taxi");
	}

	void TestSharedGroundState()
	{
		Expect(VsmrGroundStateSync::CanWriteSharedState(0) &&
			VsmrGroundStateSync::CanWriteSharedState(10) &&
			VsmrGroundStateSync::CanWriteSharedState(19),
			"shared states may use only unassigned speeds or their reserved band");
		for (int speed : { -1, 1, 9, 20, 180, 250 })
			Expect(!VsmrGroundStateSync::CanWriteSharedState(speed),
				"selecting Line Up must not overwrite a real speed assignment");
		Expect(
			VsmrGroundStateSync::AssignedSpeedForCategory(GroundStateCategory::Lnup) ==
				VsmrGroundStateSync::LineupAssignedSpeed,
			"line up maps to the reserved assigned speed");
		Expect(
			VsmrGroundStateSync::AssignedSpeedForCategory(GroundStateCategory::Taxi) == 0,
			"a state EuroScope synchronizes itself shares no assigned speed");
		Expect(
			VsmrGroundStateSync::CategoryForAssignedSpeed(VsmrGroundStateSync::LineupAssignedSpeed) ==
				GroundStateCategory::Lnup,
			"the reserved assigned speed reads back as line up");
		Expect(
			VsmrGroundStateSync::CategoryForAssignedSpeed(250) == GroundStateCategory::Unknown,
			"a real speed assignment carries no ground state");
		Expect(
			VsmrGroundStateSync::IsReservedAssignedSpeed(VsmrGroundStateSync::ReservedFirst) &&
				VsmrGroundStateSync::IsReservedAssignedSpeed(VsmrGroundStateSync::ReservedLast),
			"the reserved band covers both of its bounds");
		Expect(
			!VsmrGroundStateSync::IsReservedAssignedSpeed(0) &&
				!VsmrGroundStateSync::IsReservedAssignedSpeed(VsmrGroundStateSync::ReservedLast + 1),
			"speeds outside the reserved band stay real assignments");

		// Both can be set at once, and the shared value is the one a controller picked
		Expect(
			classifyGroundStateWithSharedState("TAXI", 8, false, VsmrGroundStateSync::LineupAssignedSpeed) ==
				GroundStateCategory::Lnup,
			"a shared line up wins over the taxi status");
		Expect(
			classifyGroundStateWithSharedState("TAXI", 8, false, 0) == GroundStateCategory::Taxi,
			"without a shared state the EuroScope status is used");
		Expect(
			classifyGroundStateWithSharedState("PUSH", 0, false, VsmrGroundStateSync::ReservedLast) ==
				GroundStateCategory::Push,
			"a reserved value this version does not know falls back to the EuroScope status");
		Expect(
			classifyGroundStateWithSharedState("TAXI", 8, false, 250) == GroundStateCategory::Taxi,
			"a real speed assignment leaves the EuroScope status alone");
		// A status a controller picks outside vSMR takes the aircraft off its
		// shared state, so both clients agree again on the default state
		Expect(
			classifyGroundState(VsmrGroundStateSync::LineupEuroScopeStatus, 0, false) ==
				VsmrGroundStateSync::CompanionCategoryForAssignedSpeed(
					VsmrGroundStateSync::LineupAssignedSpeed),
			"the status vSMR writes with line up is the one it expects to read back");
		Expect(
			classifyGroundStateWithSharedState("PUSH", 0, false, VsmrGroundStateSync::LineupAssignedSpeed) ==
				GroundStateCategory::Push,
			"a status changed outside vSMR wins over a shared state");
		Expect(
			classifyGroundStateWithSharedState("DEPA", 20, false, VsmrGroundStateSync::LineupAssignedSpeed) ==
				GroundStateCategory::Depa,
			"a departure status changed outside vSMR wins over a shared state");
		Expect(
			classifyGroundStateWithSharedState("", 0, false, VsmrGroundStateSync::LineupAssignedSpeed) ==
				GroundStateCategory::Gate,
			"a shared state without the status vSMR writes with it is not shown");
		Expect(
			shouldDisplayTagInTowerMode("TAXI", 0, false, VsmrGroundStateSync::LineupAssignedSpeed),
			"tower mode shows a shared line up");
		Expect(
			!shouldDisplayTagInTowerMode("PUSH", 0, false, VsmrGroundStateSync::LineupAssignedSpeed),
			"tower mode follows a status changed outside vSMR");
		Expect(
			!shouldDisplayTagInTowerMode("", 0, false, 0),
			"tower mode still hides an aircraft without any status");

		// The tag turns airborne above this speed, so a value nobody has cleared
		// yet is never shown as a ground state
		Expect(
			classifyGroundStateWithSharedState(
				"TAXI",
				VsmrTargetRoleLogic::DefaultAirborneThresholdKt,
				false,
				VsmrGroundStateSync::LineupAssignedSpeed) == GroundStateCategory::Lnup,
			"a shared ground state survives up to the airborne threshold");
		Expect(
			classifyGroundStateWithSharedState(
				"TAXI",
				VsmrTargetRoleLogic::DefaultAirborneThresholdKt + 1,
				false,
				VsmrGroundStateSync::LineupAssignedSpeed) == GroundStateCategory::Taxi,
			"an airborne target ignores a shared ground state");
		Expect(
			!shouldDisplayTagInTowerMode(
				"",
				VsmrTargetRoleLogic::DefaultAirborneThresholdKt + 1,
				false,
				VsmrGroundStateSync::LineupAssignedSpeed),
			"tower mode ignores a shared ground state once airborne");
	}

	void TestHoldingPointRemarks()
	{
		std::string normalized;
		std::string error;
		Expect(VsmrHoldingPoint::Normalize(" a3 ", normalized, &error) && normalized == "A3", "holding point normalization");
		Expect(!VsmrHoldingPoint::Normalize("TOO-LONG-9", normalized, &error), "holding point length limit");
		Expect(!VsmrHoldingPoint::Normalize("A 3", normalized, &error), "holding point character limit");

		const std::string replaced = VsmrHoldingPoint::Write(
			"RMK VSMRHP/T1 HP T2 HP:T3 OTHER",
			"A3");
		Expect(replaced == "RMK OTHER VSMRHP/A3", "holding point replaces duplicate current and legacy markers");
		Expect(VsmrHoldingPoint::Read(replaced) == "A3", "holding point reads synchronized marker");
		Expect(VsmrHoldingPoint::Write(replaced, "A3") == replaced, "holding point write is idempotent");
		Expect(VsmrHoldingPoint::Write(replaced, "") == "RMK OTHER", "holding point None removes the marker");
	}

	void TestHoldingPointPreferences(const std::filesystem::path& repositoryRoot)
	{
		rapidjson::Document airports;
		airports.Parse(ReadTextFile(repositoryRoot / "vSMR/data/holding_points.json").c_str());
		const bool valid = airports.IsObject() && airports.HasMember("LFPG") && airports["LFPG"].IsObject() &&
			airports["LFPG"].HasMember("26R") && airports["LFPG"]["26R"].IsArray();
		Expect(valid, "LFPG 26R manual holding points are available");
		if (!valid) return;
		VsmrHoldingPoint::RunwayCatalog runway;
		for (const auto& point : airports["LFPG"]["26R"].GetArray())
			if (point.IsString()) runway.points.emplace_back(point.GetString());
		runway.ReadPreferences(airports["LFPG"], "26R");
		Expect(runway.Preferred('M') == "T9" && runway.Preferred('L') == "T9" &&
			runway.Preferred('H') == "T12" && runway.Preferred('J') == "T12",
			"LFPG 26R preferences distinguish light/medium and heavy/super departures");
		Expect(runway.Preferred('\0').empty(), "unknown wake categories retain normal route selection");
		runway.ReadPreferences(airports["LFPG"], "08L");
		Expect(runway.Preferred('M').empty(), "preferences do not leak across runways");
		for (const auto& preferred : { std::make_pair("35L", "A9"), std::make_pair("17R", "A3") })
		{
			VsmrHoldingPoint::RunwayCatalog lyon;
			for (const auto& point : airports["LFLL"][preferred.first].GetArray()) lyon.points.emplace_back(point.GetString());
			lyon.ReadPreferences(airports["LFLL"], preferred.first);
			for (const char category : { 'L', 'M', 'H', 'J' })
				Expect(lyon.Preferred(category) == preferred.second, std::string("LFLL ") + preferred.first + " departures use " + preferred.second + " by default");
		}
		rapidjson::Document custom;
		custom.Parse(R"({"smart_ground_preferences":{"26R":{"m":" t11 ","H":"UNKNOWN","J":4,"X":"T9"}}})");
		runway.ReadPreferences(custom, "26R");
		Expect(runway.Preferred('M') == "T11" && runway.Preferred('H').empty() &&
			runway.Preferred('J').empty() && runway.Preferred('X').empty(),
			"custom preferences only accept a supported wake and an available manual point");

		using namespace VsmrHoldingPoint;
		Expect(NormalizeRunway(" rwy 8 l ") == "08L" && NormalizeRunway("RWY09R") == "09R" &&
			NormalizeRunway("6") == "06" && NormalizeRunway("36C") == "36C",
			"runway aliases use the same zero-padded key for menus and operational accesses");
		Expect(NormalizeRunway("00").empty() && NormalizeRunway("37").empty() &&
			NormalizeRunway("08X").empty() && NormalizeRunway("L").empty() && NormalizeRunway("RWY").empty(),
			"invalid runway aliases do not displace the flight plan runway");
		Expect(NormalizeRoutingPoint(" hp t 09 ") == "T9" && NormalizeRoutingPoint("HP:T09") == "T9" &&
			NormalizeRoutingPoint("hp/T09") == "T9" && NormalizeRoutingPoint("S0") == "S0" &&
			NormalizeRoutingPoint("T09/T10") == "T09/T10", "simple HP aliases do not rewrite composite IDs");
		Expect(NormalizeRoutingPoint("operation:departure:26R:T12") == "operation:departure:26R:T12" &&
			NormalizeRoutingPoint("hold:1234") == "hold:1234", "graph IDs are case-sensitive and stay intact");
		Expect(MatchPoint({"T9", "T09"}, "T009").empty() && MatchPoint({"T9", "T09"}, "T09") == "T09",
			"ambiguous aliases cannot override a literal holding point");
		custom.Parse(R"({"smart_ground_preferences":{"RWY 26r":{"M":"HP T09","J":"T012"}}})");
		runway.ReadPreferences(custom, "26R");
		Expect(runway.Preferred('m') == "T9" && runway.Preferred('J') == "T12",
			"standard preferences resolve runway and HP aliases against the configured catalog");

		const auto options = MenuOptions({"D1", "D3", "D6"}, {"D1", "D3"}, {"D1"}, true, "D03");
		Expect(options.size() == 3 && options[0].ppr && !options[0].selected && options[1].selected &&
			options[2].manualOnly && options[2].point == "D6",
			"HP menu retains PPR and manual-only markers and selects the explicit alias");
		const auto manual = MenuOptions({"T9"}, {"T9"}, {}, true, "CUSTOM");
		Expect(manual.size() == 2 && manual.back().selected && manual.back().manualOnly &&
			manual.back().point == "CUSTOM", "a manually assigned HP stays visible even when the graph omits it");
		const auto fallback = MenuOptions({"Q2", "Q3"}, {}, {}, false, "");
		Expect(fallback.size() == 2 && !fallback[0].manualOnly && !fallback[1].manualOnly &&
			!fallback[0].selected && !fallback[1].selected, "ordinary HP catalogs stay usable without Smart Ground");
		Expect(Read("VSMRHP/T09") == "T09", "alias matching does not change synchronized controller remarks");
	}

	void TestReleasedRemarks()
	{
		Expect(VsmrReleased::IsReleaseTime("0000") && VsmrReleased::IsReleaseTime("2359") &&
			VsmrReleased::IsReleaseTime("1432"), "released time accepts every UTC HHMM");
		Expect(!VsmrReleased::IsReleaseTime("2400") && !VsmrReleased::IsReleaseTime("1260") &&
			!VsmrReleased::IsReleaseTime("143") && !VsmrReleased::IsReleaseTime("14321") &&
			!VsmrReleased::IsReleaseTime("14:3") && !VsmrReleased::IsReleaseTime("") &&
			!VsmrReleased::IsReleaseTime("-123"), "released time rejects out-of-range, short, long and non-digit values");
		std::tm utc{};
		utc.tm_hour = 7; utc.tm_min = 5;
		Expect(VsmrReleased::FormatReleaseTime(utc) == "0705", "released time is zero-padded HHMM");
		utc.tm_hour = 23; utc.tm_min = 59;
		Expect(VsmrReleased::FormatReleaseTime(utc) == "2359", "released time formats the last minute of the day");
		utc.tm_hour = 24;
		Expect(VsmrReleased::FormatReleaseTime(utc).empty(), "released time refuses an invalid clock");

		Expect(VsmrReleased::Read("").empty() && VsmrReleased::Read("PBN/A1 RMK/TCAS VSMRHP/A3").empty(),
			"no VSMRREL/ token means not released, a holding point is not a release");
		Expect(VsmrReleased::Read("PBN/A1 VSMRHP/A3 VSMRREL/1432 RMK/TCAS") == "1432",
			"released reads the token among other remarks");
		Expect(VsmrReleased::Read("vsmrrel/0915") == "0915", "released marker is case-insensitive");
		Expect(VsmrReleased::Read("VSMRREL/2460").empty() && VsmrReleased::Read("VSMRREL/").empty() &&
			VsmrReleased::Read("VSMRREL/14321").empty() && VsmrReleased::Read("VSMRREL/ABCD").empty() &&
			VsmrReleased::Read("XVSMRREL/1432").empty() && VsmrReleased::Read("VSMRREL 1432").empty(),
			"a malformed token does not read as released");
		Expect(VsmrReleased::Read("VSMRREL/1000 VSMRREL/1005") == "1005", "the newest of duplicate tokens wins");

		const std::string released = VsmrReleased::Write("PBN/A1 VSMRREL/0900 VSMRHP/A3 VSMRREL/99 RMK/TCAS", "1432");
		Expect(released == "PBN/A1 VSMRHP/A3 RMK/TCAS VSMRREL/1432",
			"writing replaces every current and malformed token and keeps the holding point and other remarks");
		Expect(VsmrReleased::Read(released) == "1432" && VsmrHoldingPoint::Read(released) == "A3",
			"released and holding point tokens coexist");
		Expect(VsmrReleased::Write(released, "1432") == released, "released write is idempotent");
		Expect(VsmrReleased::Write("", "0001") == "VSMRREL/0001", "released write on empty remarks");
		Expect(VsmrReleased::Write(released, "") == "PBN/A1 VSMRHP/A3 RMK/TCAS", "un-release removes the token");
		Expect(VsmrReleased::Write("RMK/TCAS VSMRREL/ABCD", "") == "RMK/TCAS", "un-release also removes a malformed token");
		Expect(VsmrReleased::Write("RMK/TCAS", "2500") == "RMK/TCAS", "an invalid time is never written");
		Expect(VsmrHoldingPoint::Write(released, "B2") == "PBN/A1 RMK/TCAS VSMRREL/1432 VSMRHP/B2",
			"a holding point change keeps the released token");

		Expect(VsmrReleased::DecideToggle(true, true) == VsmrReleased::ToggleAction::Unrelease &&
			VsmrReleased::DecideToggle(true, false) == VsmrReleased::ToggleAction::Unrelease,
			"un-release never touches the ASRT, with or without one");
		Expect(VsmrReleased::DecideToggle(false, true) == VsmrReleased::ToggleAction::Release,
			"releasing a ready flight only writes the token");
		Expect(VsmrReleased::DecideToggle(false, false) == VsmrReleased::ToggleAction::ReadyThenRelease,
			"releasing a flight without ASRT makes it ready through CDM first");

		VsmrReleased::ClearPending();
		VsmrReleased::RememberPending("afr 123", "1432");
		Expect(VsmrReleased::Resolve("AFR123", "RMK/TCAS") == "1432",
			"a local release stays visible until EuroScope echoes the remarks");
		Expect(VsmrReleased::KnownCallsigns() == std::vector<std::string>({ "AFR123" }),
			"a released callsign is kept for the airborne cleanup");
		Expect(VsmrReleased::Resolve("AFR123", "RMK/TCAS VSMRREL/1432") == "1432" &&
			VsmrReleased::Resolve("AFR123", "RMK/TCAS").empty(),
			"once echoed, the synchronized remarks decide, including another controller's removal");
		Expect(VsmrReleased::KnownCallsigns().empty(), "an un-released callsign leaves the cleanup list");
		VsmrReleased::RememberPending("AFR123", "");
		Expect(VsmrReleased::Resolve("AFR123", "VSMRREL/1432").empty(), "a local un-release stays visible while syncing");
		VsmrReleased::ForgetPending("AFR123");
		Expect(VsmrReleased::Resolve("AFR123", "VSMRREL/1432") == "1432", "a forgotten flight reads its remarks again");
		VsmrReleased::ClearPending();
		Expect(VsmrReleased::KnownCallsigns().empty(), "clearing pending state empties the cleanup list");
	}

	void TestTagTokens()
	{
		const std::vector<std::string> tokens = SplitDefinitionTokens(
			"callsign, clearance(WAIT,GO) | scratchpad");
		Expect(tokens.size() == 3, "tag token list keeps arguments together");
		Expect(tokens.size() >= 2 && tokens[1] == "clearance(WAIT,GO)", "tag clearance token remains intact");

		DefinitionTokenStyleData style = ParseDefinitionTokenStyle("b:callsign(12,34,56)");
		Expect(style.bold && style.hasCustomColor && style.token == "callsign", "tag style parses bold colored token");
		Expect(style.colorR == 12 && style.colorG == 34 && style.colorB == 56, "tag style parses RGB channels");

		std::string pending;
		std::string cleared;
		Expect(TryParseClearanceTokenDisplay("clearance(HOLD,CLEARED)", pending, cleared), "clearance display token parses");
		Expect(pending == "HOLD" && cleared == "CLEARED", "clearance display states are preserved");
		Expect(TryParseClearanceTokenDisplay("clearance()", pending, cleared) && pending.empty() && cleared.empty(), "empty clearance display hides both states");
	}

	void TestRecentAirports()
	{
		std::vector<std::string> history;
		for (const char* airport : { "LFPG", "LFPO", "LFMN", "LFML", "LFBO", "LFLL" })
			VsmrRadar::RememberAirport(history, airport);
		Expect(history == std::vector<std::string>({ "LFLL", "LFBO", "LFML", "LFMN", "LFPO" }),
			"Airport history keeps only the five most recently opened airports");
		VsmrRadar::RememberAirport(history, "lfmn");
		Expect(history == std::vector<std::string>({ "LFMN", "LFLL", "LFBO", "LFML", "LFPO" }),
			"Reopening an airport moves it to the front without duplicates");
		const auto before = history;
		for (const char* airport : { "", "LF", "LF PG", "LF.P" })
			VsmrRadar::RememberAirport(history, airport);
		Expect(history == before, "Invalid airport input cannot displace recent airports");
		history.push_back("EGKK");
		VsmrRadar::RememberAirport(history, "egkk");
		Expect(history == before, "EGKK fallback is removed without displacing other recent airports");
		history.push_back("EGKK");
		VsmrRadar::RememberAirport(history, "LFPG");
		Expect(std::find(history.begin(), history.end(), "EGKK") == history.end() && history.front() == "LFPG",
			"Remembering a real airport also removes stale EGKK history");
	}

	void TestVsidBridgeData()
	{
		using namespace VsmrParis;
		Expect(VsmrVsid::SupportsRegionalCommands(1U, 3U) &&
			!VsmrVsid::SupportsRegionalCommands(1U, 2U), "Regional commands require compatible providers");
		VsmrVsid::CommandAction removed{};
		Expect(!VsmrVsid::TryParseRuntimeActionId("runtime.vsid.paris-auto", removed),
			"Automatic runway control is no longer exposed");
		for (const auto airport : Airports)
		{
			std::map<std::string, bool> rules = {
				{ "paris_auto", true }, { "paris_manual_config", false },
				{ "pgeast", false }, { "opposing", false }, { "unrelated", true }
			};
			Expect(VsmrVsid::CanSubmitParisCommand(true, false, true, airport),
				"Manual controls do not require runway telemetry");
			if (IsRegional(airport))
			{
				for (std::size_t index = 0; index < RegionalRules.size(); ++index)
				{
					const auto rule = RegionalRules[index];
					const auto& action = VsmrVsid::RegionalActions[index];
					VsmrVsid::CommandAction parsed{};
					Expect(VsmrVsid::TryParseRuntimeActionId(action.objectId, parsed) &&
						VsmrVsid::BuildCommand(parsed, airport) == ".vsid paris " + std::string(airport) + " " + std::string(rule),
						"Regional popup builds the selected command");
					Expect(Select(rules, airport, rule), "Manual regional choice is accepted");
					const auto before = rules;
					const auto state = Resolve(rules, airport);
					Expect(RegionalRule(state) == rule && rules == before && rules["unrelated"] &&
						rules["pgeast"] == (rule.front() == 'e'),
						"Manual state is read without mutation, even with obsolete automatic flags enabled");
					for (const auto candidate : RegionalRules)
						Expect(rules[std::string(candidate)] == (candidate == rule), "Regional choices remain exclusive");
					Expect(Parse(Serialize(airport, state)).at(std::string(airport)) == state,
						"Published regional state roundtrips through the bridge");
					Select(rules, airport, rule);
					Expect(rules == before, "Repeating a manual selection does not reprocess unchanged rules");
				}
				const auto before = rules;
				Expect(!Select(rules, airport, "linked") && rules == before,
					"Regional link-only commands cannot infer a runway direction");
				rules["wlpg"] = true;
				rules["eipg"] = true;
				const auto ambiguous = rules;
				Expect(RegionalRule(Resolve(rules, airport)).empty() && rules == ambiguous,
					"Conflicting regional flags are reported unknown without correcting them automatically");
			}
			else
			{
				for (const auto linked : { true, false })
				{
					const auto choice = linked ? "linked" : "unlinked";
					Expect(Select(rules, airport, choice) && rules["linked"] == linked &&
						rules["unlinked"] != linked && rules["opposing"] != linked,
						"PG and PO manual choices update their SID rule explicitly");
					const auto before = rules;
					const auto state = Resolve(rules, airport);
					Expect(state.linked == linked && rules == before &&
						Parse(Serialize(airport, state)).at(std::string(airport)) == state,
						"Link state is published without automatic changes");
				}
				const auto before = rules;
				Expect(!Select(rules, airport, "wlpg") && rules == before, "Regional rules cannot change PG or PO");
			}
			const auto before = rules;
			Expect(!Select(rules, airport, "auto") && rules == before, "Removed automatic command has no effect");
		}
		Expect(IsControlRule("PARIS_AUTO") && IsControlRule("PARIS_MANUAL_CONFIG") &&
			IsControlRule("LINKED") && IsControlRule("UNLINKED") && !IsControlRule("WLPG"),
			"Obsolete mode metadata remains excluded from SID filtering for old configuration files");
		Expect(!VsmrVsid::CanSubmitParisCommand(false, false, true, "LFPG") &&
			!VsmrVsid::CanSubmitParisCommand(true, true, true, "LFPG") &&
			!VsmrVsid::CanSubmitParisCommand(true, false, false, "LFPG") &&
			!VsmrVsid::CanSubmitParisCommand(true, false, true, "LFLL"),
			"Manual controls require an available provider and supported airport");
		for (const auto invalid : { "LFPG=WLA", "LFPG=WXA;", "LFXX=WLA;", "LFPG=WLA;LFPG=EUM;", "LFPG=WLA;garbage" })
			Expect(Parse(invalid).empty(), "Paris bridge rejects malformed or duplicate state records");
		Expect(Parse(std::string(63, 'A')).empty(), "Paris bridge enforces its bounded snapshot size");
		const auto modes = VsmrVsid::ParseAutomaticModes("LFPG=1;LFPO=0;");
		Expect(modes.size() == 2 && modes.at("LFPG") && !modes.at("LFPO"),
			"vSID automatic mode preserves independent authoritative airport states");
		for (const auto invalid : { "LFPG=1", "LFPG=2;", "lfpg=1;", "LFPG=1;LFPG=0;", "LFPG=1;garbage" })
			Expect(VsmrVsid::ParseAutomaticModes(invalid).empty(), "Invalid vSID automatic snapshots become unknown");
		Expect(VsmrVsid::ParseAutomaticModes(std::string(4102, 'A')).empty(),
			"vSID automatic snapshots enforce a fixed size limit");
		Expect(
			VsmrVsid::NormalizeFieldValue("  LAM1X \t") == "LAM1X",
			"vSID bridge values trim protocol whitespace");
		Expect(
			VsmrVsid::NormalizeFieldValue(std::string(VsmrVsid::MaximumFieldBytes + 1U, 'A')).empty(),
			"vSID bridge values enforce the provider field limit");
		const char embeddedNull[] = { 'A', '5', '0', '\0', 'X' };
		Expect(
			VsmrVsid::NormalizeFieldValue(
				std::string_view(embeddedNull, sizeof(embeddedNull))).empty(),
			"vSID bridge values reject embedded nulls");

		VsmrVsid::AircraftData data;
		data.sid = "LAM1X";
		data.runway = "26R";
		data.clearedFlightLevel = "A50";
		Expect(
			VsmrVsid::HasPublishedAircraftData(data),
			"published vSID fields identify an active aircraft");
		Expect(
			!VsmrVsid::HasPublishedAircraftData(VsmrVsid::AircraftData()),
			"empty bridge records do not inflate the active aircraft count");
		std::map<std::string, std::string> tokens;
		VsmrVsid::AddTagTokens(tokens, &data);
		Expect(
			tokens["vsid_sid"] == "LAM1X" &&
			tokens["vsid_rwy"] == "26R" &&
			tokens["vsid_cfl"] == "A50",
			"vSID bridge data populates the three public tag tokens");
		VsmrVsid::AddTagTokens(tokens, nullptr);
		Expect(
			tokens["vsid_sid"].empty() &&
			tokens["vsid_rwy"].empty() &&
			tokens["vsid_cfl"].empty(),
			"missing vSID bridge data leaves stable empty tag tokens");

		Expect(
			VsmrVsid::BuildCommand(
				VsmrVsid::CommandAction::AutomaticModeToggle,
				" lfpg ") == ".vsid auto LFPG",
			"vSID airport actions normalize a valid ICAO");
		Expect(
			VsmrVsid::BuildCommand(
				VsmrVsid::CommandAction::AutomaticModeToggle,
				"LF PG").empty(),
			"vSID airport actions reject embedded whitespace");
		Expect(
			VsmrVsid::BuildCommand(
				VsmrVsid::CommandAction::LfpgGroundCrossing,
				"LFPG&reload").empty(),
			"vSID airport actions reject command metacharacters");
		Expect(
			VsmrVsid::BuildCommand(
				VsmrVsid::CommandAction::Synchronize,
				"") == ".vsid sync",
			"vSID global actions do not require an airport");
		Expect(
			VsmrVsid::BuildCommand(
				VsmrVsid::CommandAction::LfpgMinimumTaxiing,
				"LFPG") == ".vsid area LFPG OFF" &&
			VsmrVsid::BuildCommand(
				VsmrVsid::CommandAction::LfpgGroundCrossing,
				"LFPG") == ".vsid area LFPG OFF" &&
			VsmrVsid::BuildCommand(
				VsmrVsid::CommandAction::LfpgGroundCrossing,
				"LFPO").empty(),
			"LFPG taxi commands use areas, never the opposing rule");
		Expect(
			VsmrVsid::BuildCommandSequence(VsmrVsid::CommandAction::LfpgMinimumTaxiing, "lfpg") ==
				std::vector<std::string>{ ".vsid area LFPG OFF", ".vsid area LFPG NORTH", ".vsid area LFPG SOUTH" } &&
			VsmrVsid::BuildCommandSequence(VsmrVsid::CommandAction::LfpgGroundCrossing, "LFPG") ==
				std::vector<std::string>{ ".vsid area LFPG OFF" } &&
			VsmrVsid::BuildCommandSequence(VsmrVsid::CommandAction::LfpgMinimumTaxiing, "LFPO").empty(),
			"Minimum Taxiing starts from OFF before enabling both geographic areas; Ground Crossing disables areas");
		Expect(
			VsmrVsid::IsLfpgTaxiActionSelected(VsmrVsid::CommandAction::LfpgMinimumTaxiing, VsmrVsid::LfpgTaxiMode::MinimumTaxiing) &&
			!VsmrVsid::IsLfpgTaxiActionSelected(VsmrVsid::CommandAction::LfpgGroundCrossing, VsmrVsid::LfpgTaxiMode::MinimumTaxiing) &&
			VsmrVsid::IsLfpgTaxiActionSelected(VsmrVsid::CommandAction::LfpgGroundCrossing, VsmrVsid::LfpgTaxiMode::GroundCrossing) &&
			!VsmrVsid::IsLfpgTaxiActionSelected(VsmrVsid::CommandAction::LfpgMinimumTaxiing, VsmrVsid::LfpgTaxiMode::GroundCrossing) &&
			!VsmrVsid::IsLfpgTaxiActionSelected(VsmrVsid::CommandAction::LfpgMinimumTaxiing, std::nullopt) &&
			!VsmrVsid::IsLfpgTaxiActionSelected(VsmrVsid::CommandAction::LfpgLinked, VsmrVsid::LfpgTaxiMode::MinimumTaxiing),
			"Taxi row highlights only its own last submitted command, never a link selection");
		Expect(
			VsmrVsid::BuildCommand(
				VsmrVsid::CommandAction::LfpgLinked,
				"LFPG") == ".vsid rule LFPG opposing" &&
			VsmrVsid::BuildCommand(
				VsmrVsid::CommandAction::LfpgUnlinked,
				"LFPG") == ".vsid rule LFPG opposing" &&
			VsmrVsid::BuildCommand(
				VsmrVsid::CommandAction::LfpgLinked,
				"LFPO") == ".vsid paris LFPO linked",
			"LFPG link controls toggle opposing; LFPO keeps its existing companion commands");
		Expect(
			VsmrVsid::BuildCommand(
				VsmrVsid::CommandAction::ReloadConfiguration,
				"") == ".vsid reload",
			"vSID config reload builds only the documented fixed command");

		VsmrVsid::CommandAction action{};
		Expect(
			VsmrVsid::TryParseRuntimeActionId("runtime.vsid.lfpg-ground-crossing", action) &&
			action == VsmrVsid::CommandAction::LfpgGroundCrossing,
			"vSID Runtime Menu actions map to a fixed allowlist");
		Expect(
			VsmrVsid::TryParseRuntimeActionId("runtime.vsid.lfpg-unlinked", action) &&
			action == VsmrVsid::CommandAction::LfpgUnlinked,
			"vSID Runtime Menu maps the LFPG link-state actions");
		Expect(
			!VsmrVsid::TryParseRuntimeActionId("runtime.vsid.reload-ese", action) &&
			!VsmrVsid::TryParseRuntimeActionId("runtime.vsid.lvp", action) &&
			!VsmrVsid::TryParseRuntimeActionId("runtime.vsid.raw-command", action),
			"removed and unknown vSID actions are not exposed");
	}

	void TestCdmBridgeData()
	{
		Expect(
			VsmrCdm::FormatTimeToken(0) == "0000" &&
			VsmrCdm::FormatTimeToken(23 * 60 + 59) == "2359" &&
			VsmrCdm::FormatTimeToken(-1).empty() &&
			VsmrCdm::FormatTimeToken(24 * 60).empty(),
			"CDM bridge times use validated four-digit UTC text");
		Expect(
			VsmrCdm::NormalizeStringField("  REMOTE  ") == "REMOTE",
			"CDM bridge strings trim protocol whitespace");
		const char invalidText[] = { 'A', '\0', 'B' };
		Expect(
			VsmrCdm::NormalizeStringField(
				std::string_view(invalidText, sizeof(invalidText))).empty(),
			"CDM bridge strings reject embedded nulls");

		VsmrCdm::AircraftData data;
		data.tobt = 7 * 60 + 5;
		data.tsat = 7 * 60 + 10;
		data.ttot = 7 * 60 + 20;
		data.ctot = 7 * 60 + 25;
		data.tsac = 7 * 60 + 10;
		data.asrt = 7 * 60 + 2;
		data.asat = 7 * 60 + 11;
		data.deice = "REMOTE";
		data.tobtSetBy = "PILOT";
		data.flowRestriction = "ATFCM";
		data.ecfmpRestriction = "EDYY01";
		data.manualCtot = true;
		Expect(
			VsmrCdm::HasPublishedAircraftData(data),
			"published CDM fields identify an active bridge aircraft");
		Expect(
			VsmrCdm::IsReadyStartup(&data) && !VsmrCdm::IsReadyStartup(nullptr),
			"CDM Ready Start-up follows the published ASRT state");
		Expect(
			std::string(VsmrCdm::PluginName) == "CDM Plugin" &&
			VsmrCdm::ReadyStartupTagItemCode == 12 &&
			VsmrCdm::ToggleReadyStartupFunctionId == 106,
			"Ready Start-up dispatch matches CDM's registered tag function contract");

		std::map<std::string, std::string> tokens;
		VsmrCdm::AddTagTokens(tokens, &data);
		Expect(
			tokens["ready_startup"] == "RLD" &&
			tokens["tobt"] == "0705" &&
			tokens["tsat"] == "0710" &&
			tokens["ttot"] == "0720" &&
			tokens["ctot"] == "0725" &&
			tokens["tsac"] == "0710" &&
			tokens["asrt"] == "0702" &&
			tokens["asat"] == "0711" &&
			tokens.find("cdm_deice") == tokens.end() &&
			tokens.find("cdm_manual_ctot") == tokens.end(),
			"selected CDM bridge fields use concise public tag tokens");
		VsmrCdm::AddTagTokens(tokens, nullptr);
		Expect(
			tokens["ready_startup"] == "RLD" &&
			tokens["tobt"].empty() &&
			tokens.find("cdm_deice") == tokens.end(),
			"missing CDM bridge data keeps the red Ready Start-up indicator visible");
	}

	void TestRimcasRules()
	{
		struct Geo { double m_Latitude, m_Longitude; };
		std::vector<Geo> runway{{49.0, 2.5}, {49.0, 2.54}, {49.0005, 2.54}, {49.0005, 2.5}, {49.0, 2.5}};
		using VsmrRimcasLogic::ContainsRunwayPoint;
		for (const double pixelsPerDegree : {500.0, 10000.0, 1000000.0})
		{
			const auto pixel = [=](double lat) { return std::lround((lat - 49.0) * pixelsPerDegree + 450); };
			Expect((pixel(49.000009) == pixel(48.999991)) == (pixelsPerDegree < 100000),
				"RIMCAS test targets coincide at low zoom and separate at high zoom");
			Expect(ContainsRunwayPoint(runway, 49.000009, 2.52) && !ContainsRunwayPoint(runway, 48.999991, 2.52),
				"RIMCAS distinguishes targets a metre either side of the runway edge");
			Expect(ContainsRunwayPoint(runway, 49.0, 2.52), "RIMCAS includes runway boundary");
			std::reverse(runway.begin(), runway.end());
		}
		Expect(!ContainsRunwayPoint(runway, 49.0, 2.55), "extension of runway edge outside threshold");
		runway = {{49, 179.99}, {49.001, -179.99}, {49.002, -179.99}, {49.001, 179.99}};
		Expect(ContainsRunwayPoint(runway, 49.001, 180) && !ContainsRunwayPoint(runway, 49.001, 0),
			"RIMCAS rotated runway across longitude wrap");
		const VsmrRimcasLogic::RunwayMonitoring departureOnly =
			VsmrRimcasLogic::ResolveSelectedRunwayMonitoring(false, true, false, false);
		Expect(!departureOnly.arrivals && departureOnly.departures,
			"RIMCAS derives departure monitoring from either selected runway end");
		const VsmrRimcasLogic::RunwayMonitoring mixedUse =
			VsmrRimcasLogic::ResolveSelectedRunwayMonitoring(true, false, false, true);
		Expect(mixedUse.arrivals && mixedUse.departures,
			"RIMCAS combines selected arrival and departure runway ends");
		const VsmrRimcasLogic::RunwayMonitoring inactive =
			VsmrRimcasLogic::ResolveSelectedRunwayMonitoring(false, false, false, false);
		Expect(!inactive.arrivals && !inactive.departures,
			"RIMCAS leaves an unselected runway pair inactive");
		Expect(VsmrRimcasLogic::IsRunwayOccupancyMonitored(true, false), "RIMCAS monitors arrival-only runway");
		Expect(VsmrRimcasLogic::IsRunwayOccupancyMonitored(false, true), "RIMCAS monitors departure-only runway");
		Expect(!VsmrRimcasLogic::IsRunwayOccupancyMonitored(false, false), "RIMCAS ignores disabled runway");
		Expect(VsmrRimcasLogic::HasApproachingConflict(1), "RIMCAS detects occupied approach conflict");
		Expect(!VsmrRimcasLogic::HasApproachingConflict(0), "RIMCAS accepts empty runway");
		using VsmrRimcasLogic::ResolveRunwayMovementState;
		Expect(ResolveRunwayMovementState("TAXI", 10, "TAXI", 10, true, 70, true) == GroundStateCategory::Lnup,
			"RIMCAS keeps an on-runway lineup clearance after the tag airborne speed threshold");
		Expect(ResolveRunwayMovementState("TAXI", 10, "TAXI", 10, true, 70, false) == GroundStateCategory::Taxi,
			"RIMCAS does not extend an old lineup marker off the runway");
		Expect(ResolveRunwayMovementState("TAXI", 0, "DEPA", 0, true, 25, true) == GroundStateCategory::Depa,
			"RIMCAS follows the visible departure status during a flight-plan handle mismatch");
		Expect(ResolveRunwayMovementState("DEPA", 0, "TAXI", 0, true, 25, true) == GroundStateCategory::Taxi,
			"RIMCAS does not suppress an incursion when the visible status changes back to taxi");
		Expect(ResolveRunwayMovementState("DEPA", 0, "", 0, true, 25, true) == GroundStateCategory::Depa,
			"RIMCAS retains the correlated departure status if the selected plan has no status");
	}

	void TestTargetRoleThresholds()
	{
		Expect(
			!VsmrTargetRoleLogic::IsAirborneForTagRole(true, 40),
			"arrival at 40 kt uses the arrived tag");
		Expect(
			VsmrTargetRoleLogic::IsAirborneForTagRole(true, 41),
			"arrival above 40 kt keeps the airborne tag");
		Expect(
			!VsmrTargetRoleLogic::IsAirborneForTagRole(false, 50),
			"departure retains the 50 kt ground threshold");
		Expect(
			VsmrTargetRoleLogic::IsAirborneForTagRole(false, 51),
			"departure above 50 kt remains airborne");
	}

	void TestAvisoViewportCenters()
	{
		using VsmrAvisoViewportCenter::HasRestorableCenter;
		using VsmrAvisoViewportCenter::OverlapsAirport;
		Expect(!HasRestorableCenter(true, true, false),
			"saving an unopened inset does not make its zero center initialized");
		Expect(!HasRestorableCenter(false, true, true) &&
			!HasRestorableCenter(true, false, true),
			"partially saved centers are not restored");
		Expect(HasRestorableCenter(true, true, true), "initialized centers remain restorable");
		struct AirportBounds { double latitude, longitude; };
		const AirportBounds airports[] = { {49.01, 2.55}, {43.63, 1.36}, {45.72, 5.08} };
		for (const auto& airport : airports)
		{
			const auto overlaps = [&](double latitude, double longitude, double span) {
				return OverlapsAirport(latitude, longitude, span, span,
					airport.latitude - 0.02, airport.latitude + 0.02,
					airport.longitude - 0.02, airport.longitude + 0.02);
			};
			Expect(overlaps(airport.latitude, airport.longitude, 0.01),
				"the airport's own saved inset center is preserved");
			Expect(!overlaps(0.0, 0.0, 0.01), "legacy uninitialized zero centers are rejected");
			Expect(overlaps(airport.latitude + 0.03, airport.longitude, 0.02),
				"panned views outside the bounds remain valid when the airport is still visible");
			for (const auto& other : airports)
				if (other.latitude != airport.latitude)
					Expect(!overlaps(other.latitude, other.longitude, 0.01),
						"a restored center or linked main view at another ICAO is rejected");
			Expect(!overlaps(std::nan(""), airport.longitude, 0.01), "non-finite centers are rejected");
		}
		Expect(!OverlapsAirport(49.0, 2.5, -1.0, 1.0, 48.0, 50.0, 2.0, 3.0),
			"invalid viewport extents are rejected");
	}

	void TestDisplayModeStatusVisibility()
	{
		using VsmrDisplayModeVisibility::IsVisible;
		using VsmrRadarTypes::DisplayModeStatusVisibility;
		rapidjson::Document legacyProfile;
		legacyProfile.Parse<0>(R"({"filters":{"display_modes":{"active":"Custom","items":[{"name":"Custom","statuses":{"no_status":false,"arrivals":false}},{"name":"Hidden parked","statuses":{"parked":false}}]}}})");
		VsmrProfile::Normalize(legacyProfile, legacyProfile.GetAllocator());
		const auto& migratedModes = legacyProfile["filters"]["display_modes"]["items"];
		Expect(migratedModes[0]["statuses"].HasMember("parked") &&
			migratedModes[0]["statuses"]["parked"].GetBool(),
			"legacy display modes enable Parked by default");
		Expect(!migratedModes[0]["statuses"]["no_status"].GetBool() &&
			!migratedModes[0]["statuses"]["arrivals"].GetBool() &&
			!migratedModes[1]["statuses"]["parked"].GetBool(),
			"normalization preserves explicit Parked and other visibility choices");
		VsmrProfile::Normalize(legacyProfile, legacyProfile.GetAllocator());
		Expect(!legacyProfile["filters"]["display_modes"]["items"][1]["statuses"]["parked"].GetBool(),
			"Parked remains disabled after repeated profile normalization");
		struct AirportRole
		{
			bool arrival;
			bool departure;
			bool hasDestination;
		};
		const AirportRole roles[] = {
			{ false, true, true },
			{ false, false, true }, { false, false, false }
		};
		const char* noStatusStates[] = { nullptr, "", "  ", "NSTS", "unknown", "GATE", "STAND", "STBY" };
		for (const auto& role : roles)
		{
			for (const char* rawState : noStatusStates)
			{
				for (const int gs : { 0, 20, 40 })
				{
					const auto state = classifyGroundStateWithSharedState(rawState, gs, false, 0);
					for (const bool arrivals : { false, true })
					{
						for (const bool noStatus : { false, true })
						{
							DisplayModeStatusVisibility statuses;
							statuses.noStatus = noStatus;
							statuses.arrivals = arrivals;
							statuses.parked = !noStatus;
							Expect(IsVisible(statuses, role.arrival, role.departure,
								role.hasDestination, gs, false, state) == noStatus,
								"non-arrival ground No Status follows its own toggle");
							statuses.onRunway = false;
							Expect(!IsVisible(statuses, role.arrival, role.departure,
								role.hasDestination, gs, true, state),
								"No Status does not bypass the on-runway gate");
						}
					}
				}
			}
		}

		using Toggle = bool DisplayModeStatusVisibility::*;
		const std::pair<GroundStateCategory, Toggle> mappings[] = {
			{ GroundStateCategory::Push, &DisplayModeStatusVisibility::push },
			{ GroundStateCategory::Stup, &DisplayModeStatusVisibility::startup },
			{ GroundStateCategory::Taxi, &DisplayModeStatusVisibility::taxi },
			{ GroundStateCategory::Lnup, &DisplayModeStatusVisibility::lineup },
			{ GroundStateCategory::Depa, &DisplayModeStatusVisibility::departure },
			{ GroundStateCategory::Arr, &DisplayModeStatusVisibility::arrivals }
		};
		for (const auto& mapping : mappings)
		{
			DisplayModeStatusVisibility statuses;
			statuses.noStatus = false;
			Expect(IsVisible(statuses, false, true, true, 20, false, mapping.first),
				"explicit departure ground statuses do not depend on No Status");
			statuses.*mapping.second = false;
			Expect(!IsVisible(statuses, false, true, true, 20, false, mapping.first),
				"explicit departure ground status follows its own toggle");
		}
		for (const auto state : { GroundStateCategory::Arr, GroundStateCategory::Taxi,
			GroundStateCategory::Nsts, GroundStateCategory::Unknown, GroundStateCategory::Gate })
		{
			DisplayModeStatusVisibility statuses;
			statuses.noStatus = false;
			statuses.parked = false;
			Expect(IsVisible(statuses, true, false, true, 20, false, state),
				"all ground arrivals follow Arrivals independently of No Status and Parked");
			statuses.arrivals = false;
			statuses.noStatus = true;
			statuses.parked = true;
			Expect(!IsVisible(statuses, true, false, true, 20, false, state),
				"Arrivals hides ground arrivals regardless of No Status and Parked");
		}
		for (const auto& role : roles)
		{
			for (const char* rawState : { "PARK", "PARKED", "parked", " P_A-R K " })
			{
				const auto state = classifyGroundStateWithSharedState(rawState, 0, false, 0);
				Expect(state == GroundStateCategory::Gate, "parked states classify as Gate");
				Expect(VsmrGroundState::IsExplicitlyParked(rawState), "explicit parked status is recognized");
				for (const bool parked : { false, true })
				{
					for (const bool otherStatuses : { false, true })
					{
						DisplayModeStatusVisibility flags;
						flags.parked = parked;
						flags.noStatus = otherStatuses;
						flags.arrivals = otherStatuses;
						Expect(IsVisible(flags, role.arrival, role.departure,
							role.hasDestination, 0, false, state, VsmrGroundState::IsExplicitlyParked(rawState)) == parked,
							"parked non-arrivals follow Parked independently of other toggles");
						flags.onRunway = false;
						Expect(!IsVisible(flags, role.arrival, role.departure,
							role.hasDestination, 0, true, state, true),
							"Parked does not bypass the on-runway gate");
					}
				}
			}
		}

		for (const bool arrival : { false, true })
		{
			for (const bool parked : { false, true })
			{
				for (const bool noFlightPlan : { false, true })
				{
					DisplayModeStatusVisibility flags;
					flags.noFlightPlan = noFlightPlan;
					flags.parked = !noFlightPlan;
					flags.noStatus = !noFlightPlan;
					flags.arrivals = !noFlightPlan;
					Expect(IsVisible(flags, arrival, !arrival, true, 0, false,
						GroundStateCategory::Gate, parked, false) == noFlightPlan,
						"valid EuroScope placeholders follow No flight plan, not Parked or airport role");
					flags.noFlightPlan = true;
					flags.parked = parked;
					Expect(IsVisible(flags, arrival, !arrival, true, 0, false,
						GroundStateCategory::Gate, true) == parked,
						"explicit parked status follows Parked even for arrivals");
				}
			}
		}
		Expect(!VsmrGroundState::IsExplicitlyParked("") &&
			!VsmrGroundState::IsExplicitlyParked("NSTS") &&
			!VsmrGroundState::IsExplicitlyParked("STAND"),
			"empty and non-PARK statuses never opt into Parked visibility");

		DisplayModeStatusVisibility statuses;
		statuses.noStatus = false;
		Expect(IsVisible(statuses, true, false, true, 41, false, GroundStateCategory::Nsts),
			"airborne arrivals are not reclassified as ground No Status");
		statuses.arrivals = false;
		Expect(!IsVisible(statuses, true, false, true, 41, false, GroundStateCategory::Nsts),
			"airborne arrivals retain the Arrivals gate");
		statuses.arrivals = true;
		statuses.noStatus = true;
		statuses.airborne = false;
		Expect(!IsVisible(statuses, true, false, true, 41, false, GroundStateCategory::Nsts),
			"No Status does not bypass the arrival airborne threshold");
		Expect(IsVisible(statuses, false, true, true, 50, false, GroundStateCategory::Nsts),
			"departure No Status retains the ground speed threshold");
		Expect(!IsVisible(statuses, false, true, true, 51, false, GroundStateCategory::Nsts),
			"No Status does not bypass the departure airborne threshold");
		statuses.airborne = true;
		statuses.lineup = false;
		const auto sharedLineup = classifyGroundStateWithSharedState(
			"TAXI", 0, false, VsmrGroundStateSync::LineupAssignedSpeed);
		Expect(!IsVisible(statuses, false, true, true, 0, false, sharedLineup),
			"shared lineup remains controlled by Lineup rather than No Status");
	}

	void TestRuntimeReleaseLifecycle()
	{
		using VsmrLoaderLifecycle::RuntimeReleaseResult;

		void* module = nullptr;
		void* plugin = nullptr;
		std::function<bool()> shutdown;
		int unloadCalls = 0;
		auto unload = [&unloadCalls](void*)
		{
			++unloadCalls;
			return true;
		};
		Expect(
			VsmrLoaderLifecycle::TryReleasePublishedRuntime(
				module,
				shutdown,
				plugin,
				unload) == RuntimeReleaseResult::Released &&
			unloadCalls == 0,
			"empty loader state is already released");

		int moduleToken = 0;
		int pluginToken = 0;
		module = &moduleToken;
		plugin = &pluginToken;
		int shutdownCalls = 0;
		bool shutdownAllowed = false;
		shutdown = [&shutdownCalls, &shutdownAllowed]()
		{
			++shutdownCalls;
			return shutdownAllowed;
		};
		Expect(
			VsmrLoaderLifecycle::TryReleasePublishedRuntime(
				module,
				shutdown,
				plugin,
				unload) == RuntimeReleaseResult::RuntimeRetained &&
			module == &moduleToken &&
			plugin == &pluginToken &&
			shutdown &&
			shutdownCalls == 1 &&
			unloadCalls == 0,
			"active runtime remains published while shutdown is unsafe");

		shutdownAllowed = true;
		Expect(
			VsmrLoaderLifecycle::TryReleasePublishedRuntime(
				module,
				shutdown,
				plugin,
				unload) == RuntimeReleaseResult::Released &&
			module == nullptr &&
			plugin == nullptr &&
			!shutdown &&
			shutdownCalls == 2 &&
			unloadCalls == 1,
			"retained runtime releases successfully on a later retry");

		module = &moduleToken;
		plugin = &pluginToken;
		shutdown = []() -> bool
		{
			throw std::runtime_error("shutdown failure");
		};
		Expect(
			VsmrLoaderLifecycle::TryReleasePublishedRuntime(
				module,
				shutdown,
				plugin,
				unload) == RuntimeReleaseResult::RuntimeRetained &&
			module == &moduleToken &&
			plugin == &pluginToken,
			"shutdown exceptions retain the published runtime");

		shutdown = []() { return true; };
		auto rejectUnload = [](void*) { return false; };
		Expect(
			VsmrLoaderLifecycle::TryReleasePublishedRuntime(
				module,
				shutdown,
				plugin,
				rejectUnload) == RuntimeReleaseResult::ModuleUnloadFailed &&
			module == &moduleToken &&
			plugin == nullptr &&
			!shutdown,
			"failed module unmap retains only the inert module for another retry");
		Expect(
			VsmrLoaderLifecycle::TryReleasePublishedRuntime(
				module,
				shutdown,
				plugin,
				unload) == RuntimeReleaseResult::Released &&
			module == nullptr &&
			unloadCalls == 2,
			"inert module unload retries without invoking runtime shutdown again");
	}

	void TestGeometry()
	{
		Expect(SMRGeometry::ZoomLevelFromCrossDistance(2000.0) == 14, "zoom boundary 2000 m");
		Expect(SMRGeometry::ZoomLevelFromCrossDistance(2001.0) == 13, "zoom boundary above 2000 m");
		Expect(SMRGeometry::ZoomLevelFromCrossDistance(34001.0) == 0, "zoom outer boundary");

		EuroScopePlugIn::CPosition origin;
		origin.m_Latitude = 48.0;
		origin.m_Longitude = 2.0;
		const EuroScopePlugIn::CPosition projected = SMRGeometry::ProjectPosition(origin, 90.0, 1000.0);
		const double distance = SMRGeometry::DistanceMeters(origin, projected);
		Expect(std::abs(distance - 1000.0) < 10.0, "projected position preserves distance");
		Expect(projected.m_Longitude > origin.m_Longitude, "eastward projection increases longitude");
	}

	void TestWebMessageValidation()
	{
		using VsmrWebMessageValidation::HasValidInboundWebMessageShape;
		using VsmrWebMessageValidation::TryGetInboundWebMessageSelector;

		std::string selector;
		Expect(
			TryGetInboundWebMessageSelector(
				R"json({"version":1,"id":"42","type":"ui.ready","payload":{}})json",
				selector) && selector == "ui.ready",
			"WebView bridge accepts a valid protocol envelope");
		Expect(
			HasValidInboundWebMessageShape(
				R"json({"action":"state.request","payload":null})json"),
			"WebView bridge accepts the legacy action envelope");
		Expect(
			!HasValidInboundWebMessageShape(
				R"json({"version":2,"type":"ui.ready"})json"),
			"WebView bridge rejects unsupported protocol versions");
		Expect(
			!HasValidInboundWebMessageShape(
				R"json({"version":1,"type":"ui.ready","action":"state.request"})json"),
			"WebView bridge rejects ambiguous message selectors");
		Expect(
			!HasValidInboundWebMessageShape(
				R"json({"version":1,"type":"ui.ready","type":"state.request"})json"),
			"WebView bridge rejects duplicate protocol fields");
		Expect(
			!HasValidInboundWebMessageShape(R"json({"version":1,"payload":{}})json"),
			"WebView bridge requires a message selector");
		Expect(
			!HasValidInboundWebMessageShape(R"json(["ui.ready"])json"),
			"WebView bridge rejects non-object roots");

		const std::string longType(129U, 'x');
		Expect(
			!HasValidInboundWebMessageShape(
				std::string("{\"type\":\"") + longType + "\"}"),
			"WebView bridge bounds message-selector length");

		std::string deepMessage = R"json({"type":"ui.ready","payload":)json";
		deepMessage.append(65U, '[');
		deepMessage += '0';
		deepMessage.append(65U, ']');
		deepMessage += '}';
		Expect(
			!HasValidInboundWebMessageShape(deepMessage),
			"WebView bridge bounds JSON depth before queueing");

		const std::string oversizedPayloadString(64U * 1024U + 1U, 'x');
		Expect(
			!HasValidInboundWebMessageShape(
				std::string(R"json({"type":"state.save","payload":{"value":")json") +
				oversizedPayloadString + R"json("}})json"),
			"WebView bridge bounds payload strings before DOM parsing");

		std::string embeddedNull = R"json({"type":"ui.ready"})json";
		embeddedNull.push_back('\0');
		Expect(
			!HasValidInboundWebMessageShape(embeddedNull),
			"WebView bridge rejects embedded NUL bytes");
	}

	void TestControlCenterMessageProtocol()
	{
		using namespace VsmrControlCenterProtocol;
		Expect(RunControlCenterPreviewTests(), "Native rule preview uses the same sample and tag rules as live rendering");
		Expect(ActionFromType("preview.rules") == VsmrBridgeAction::PreviewRules &&
			ActionFromType("config.import") == VsmrBridgeAction::ConfigImport &&
			ActionFromType("config.apply") == VsmrBridgeAction::ConfigApply &&
			ActionFromType("config.export") == VsmrBridgeAction::ConfigExport &&
			ActionFromType("diagnostics.export") == VsmrBridgeAction::DiagnosticsExport &&
			ActionFromType("aviso.source") == VsmrBridgeAction::AvisoSource, "Control Center tools route to typed commands");
		Expect(ActionFromType("audio.test") == VsmrBridgeAction::AudioTest &&
			ActionFromType("config.restore") == VsmrBridgeAction::ConfigRestore &&
			ActionFromType("connection.request") == VsmrBridgeAction::ConnectionRequest,
			"Control Center routes sound checks, backup recovery and lightweight connection updates");
		Expect(
			ActionFromType("  STATE.SAVE ") == VsmrBridgeAction::StateSave,
			"Control Center protocol normalizes action names");
		Expect(
			ActionFromType("browse.aviso") == VsmrBridgeAction::ResourceComputerLoad,
			"Control Center protocol preserves compatibility aliases");
		Expect(
			ActionFromType("not.supported") == VsmrBridgeAction::Unknown,
			"Control Center protocol rejects unknown actions");

		rapidjson::Document valid;
		valid.Parse<0>(R"json({"version":1,"id":"request-1","type":"settings.update","payload":{"enabled":true}})json");
		DecodedEnvelope decoded;
		std::string error;
		Expect(
			DecodeEnvelope(valid, decoded, error) &&
				decoded.id == "request-1" &&
				decoded.action == VsmrBridgeAction::SettingsUpdate &&
				decoded.payload != nullptr && decoded.payload->IsObject(),
			"Control Center protocol decodes a typed payload envelope");

		rapidjson::Document unsupported;
		unsupported.Parse<0>(R"json({"version":2,"type":"ui.ready"})json");
		Expect(
			!DecodeEnvelope(unsupported, decoded, error) && !error.empty(),
			"Control Center protocol rejects unsupported versions");

		rapidjson::Document outgoing;
		MakeEnvelope(outgoing, "state.ack", "request-2");
		Expect(
			outgoing.IsObject() && outgoing["version"].GetInt() == Version &&
				std::string(outgoing["type"].GetString()) == "state.ack" &&
				std::string(outgoing["id"].GetString()) == "request-2",
			"Control Center protocol builds versioned response envelopes");
	}

	void TestControlCenterScriptLayout(const std::filesystem::path& repositoryRoot)
	{
		const std::filesystem::path webRoot =
			repositoryRoot / "vSMR" / "src" / "control_center" / "web";
		const std::array<const char*, 19> sources = {
			"app-model.js",
			"app-workflow.js",
			"app-runtime.js",
			"app-profile-colors.js",
			"app-profile-editor.js",
			"app-aviso-editor.js",
			"app-aviso-clipboard.js",
			"app-settings.js",
			"app-persistence.js",
			"app-editor-actions.js",
			"app-interaction-help.js",
			"app-events.js",
			"app-actions.js",
			"app-preview.js", "app-sources.js", "app-history.js", "app-search.js", "app-tools.js",
			"app.js"
		};
		std::vector<std::string> styleSources;
		std::istringstream styleManifest(
			ReadTextFile(webRoot / "styles" / "sources.txt"));
		for (std::string sourceName; std::getline(styleManifest, sourceName);)
		{
			if (!sourceName.empty() && sourceName.back() == '\r')
				sourceName.pop_back();
			if (!sourceName.empty() && sourceName.front() != '#')
				styleSources.push_back(sourceName);
		}
		Expect(!styleSources.empty(), "Control Center style manifest is not empty");
		for (const char* retiredSource : {
			"visual-corrections.css", "theme-foundations.css", "shared-theme.css" })
		{
			Expect(
				!std::filesystem::exists(webRoot / "styles" / retiredSource),
				std::string("Control Center override layer stays retired: ") + retiredSource);
		}
		const std::string index = ReadTextFile(webRoot / "index.html");
		const std::string bundle = ReadTextFile(webRoot / "app-bundle.js");
		const std::string styleBundle = ReadTextFile(webRoot / "styles.css");
		Expect(
			index.find("<link href=\"styles.css\" rel=\"stylesheet\"/>") != std::string::npos,
			"Control Center index loads one generated stylesheet bundle");
		Expect(
			index.find("<script src=\"data.js\"></script>") != std::string::npos,
			"Control Center index loads its data snapshot");
		Expect(
			index.find("<script src=\"app-bundle.js\"></script>") != std::string::npos,
			"Control Center index loads one private application bundle");
		Expect(
			bundle.rfind("// Generated by vSMR/tools/build_control_center_bundle.ps1.", 0) == 0 &&
				bundle.find("(function () {") != std::string::npos &&
				bundle.rfind("})();") != std::string::npos,
			"Control Center bundle has one explicit private scope");

		std::size_t previousSourcePosition = 0;
		bool foundPreviousSource = false;
		for (const char* sourceName : sources)
		{
			const std::filesystem::path path = webRoot / sourceName;
			Expect(
				std::filesystem::is_regular_file(path),
				std::string("Control Center feature source exists: ") + sourceName);
			const std::string marker = std::string("// source: ") + sourceName;
			const std::size_t position = bundle.find(marker);
			Expect(
				position != std::string::npos,
				std::string("Control Center bundle includes: ") + sourceName);
			if (position != std::string::npos)
			{
				Expect(
					!foundPreviousSource || position > previousSourcePosition,
					std::string("Control Center bundle source order is stable at: ") + sourceName);
				previousSourcePosition = position;
				foundPreviousSource = true;
			}

			Expect(
				index.find(std::string("<script src=\"") + sourceName + "\"></script>") ==
					std::string::npos,
				std::string("Control Center feature source is not globally loaded: ") + sourceName);
			if (!std::filesystem::is_regular_file(path))
				continue;
			const std::string source = ReadTextFile(path);
			Expect(
				source.rfind("\"use strict\";", 0) == 0,
				std::string("Control Center feature source is strict: ") + sourceName);
			const std::size_t lineCount =
				static_cast<std::size_t>(std::count(source.begin(), source.end(), '\n')) + 1U;
			Expect(
				lineCount <= 1000U,
				std::string("Control Center feature source stays reviewable: ") + sourceName);
		}

		Expect(
			styleBundle.rfind(
				"/* Generated by vSMR/tools/build_control_center_styles.ps1.", 0) == 0,
			"Control Center stylesheet is generated from focused sources");
		previousSourcePosition = 0;
		foundPreviousSource = false;
		for (const std::string& sourceName : styleSources)
		{
			const std::filesystem::path path = webRoot / "styles" / sourceName;
			Expect(
				std::filesystem::is_regular_file(path),
				"Control Center style source exists: " + sourceName);
			const std::string marker = "/* source: " + sourceName + " */";
			const std::size_t position = styleBundle.find(marker);
			Expect(
				position != std::string::npos,
				"Control Center stylesheet includes: " + sourceName);
			if (position != std::string::npos)
			{
				Expect(
					!foundPreviousSource || position > previousSourcePosition,
					"Control Center style source order is stable at: " + sourceName);
				previousSourcePosition = position;
				foundPreviousSource = true;
			}

			if (!std::filesystem::is_regular_file(path))
				continue;
			const std::string source = ReadTextFile(path);
			const std::size_t lineCount =
				static_cast<std::size_t>(std::count(source.begin(), source.end(), '\n')) + 1U;
			Expect(
				lineCount <= 1000U,
				"Control Center style source stays reviewable: " + sourceName);
		}
	}

	void TestWeatherParsing()
	{
		VsmrWeather::Snapshot weather;
		Expect(
			VsmrWeather::ParseReport(
				"lfpg",
				"METAR LFPG 051200Z 22012G20KT 180V260 4000 -RA BKN012 OVC030 18/12 Q1009=",
				weather,
				1777982400),
			"METAR parser accepts a complete operational report");
		Expect(
			weather.icao == "LFPG" && weather.hasVisibility &&
			weather.visibilityMeters == 4000 && !weather.visibilityCavok,
			"METAR parser exposes structured visibility");
		Expect(
			weather.hasTemperature && weather.temperatureCelsius == 18 &&
			weather.hasDewPoint && weather.dewPointCelsius == 12,
			"METAR parser exposes temperature and dew point");
		Expect(
			weather.cloudSummary == "BKN012 OVC030",
			"METAR parser exposes a bounded compact cloud summary");

		Expect(
			VsmrWeather::ParseReport(
				"LFMN",
				"LFMN 051230Z VRB03KT CAVOK M02/M05 Q1021",
				weather,
				1777984200) &&
			weather.visibilityCavok && weather.visibilityMeters == 10000 &&
			weather.temperatureCelsius == -2 && weather.dewPointCelsius == -5,
			"METAR parser handles CAVOK and negative temperatures");
	}

	void TestAtisFeed()
	{
		std::vector<VsmrWeather::AtisSnapshot> atis;
		const std::string feed = R"([{"callsign":"LFPG_D_ATIS","atis_code":"B","frequency":"127.455"},{"callsign":"LFPG_ATIS","atis_code":"A","frequency":"125.125"},{"callsign":"LFPG_A_ATIS","atis_code":"B","frequency":"124.250"},{"callsign":"LFLL_ATIS","atis_code":"C","frequency":"126.180"},{"callsign":"BAD_ATIS","atis_code":"D"}])";
		Expect(VsmrWeather::ParseAtisFeed(feed, atis, std::time(nullptr)),
			"official ATIS feed parses without touching METAR snapshots");
		Expect(atis.size() == 2 && atis[0].icao == "LFLL" && atis[0].information == "C" &&
			atis[1].icao == "LFPG" && atis[1].information == "A/B" &&
			atis[1].frequencyMHz == "125.125",
			"ATIS letters are airport-scoped, deduplicated and prefer the airport-wide frequency");
		VsmrWeather::ReplaceAtis(atis);
		VsmrWeather::AtisSnapshot selected;
		Expect(VsmrWeather::TryGetAtis("lfpg", selected) && selected.information == "A/B",
			"Weather can read the currently published airport ATIS");
		Expect(!VsmrWeather::ParseAtisFeed("not JSON", atis),
			"invalid ATIS feed cannot clear valid cached information");
		Expect(VsmrWeather::TryGetAtis("LFPG", selected),
			"previous ATIS remains available after a malformed response");
		Expect(VsmrWeather::ParseAtisFeed("[]", atis) && atis.empty(),
			"a valid empty feed explicitly reports no online ATIS");
		VsmrWeather::ReplaceAtis(atis);
		Expect(!VsmrWeather::TryGetAtis("LFPG", selected),
			"offline ATIS is removed from the Weather panel");
	}



	void TestSharedRenderingProjectIntegration(const std::filesystem::path& repositoryRoot)
	{
		struct SharedSourcePair
		{
			const char* sourcePath;
			const char* headerPath;
			const char* projectSourcePath;
			const char* projectHeaderPath;
			const char* headerInclude;
			const char* implementationMarker;
			const char* declarationMarker;
		};

		const std::array<SharedSourcePair, 3> sharedSources = { {
			{
				"src/aviso/AvisoRasterPipeline.cpp",
				"src/aviso/AvisoRasterPipeline.hpp",
				"src\\aviso\\AvisoRasterPipeline.cpp",
				"src\\aviso\\AvisoRasterPipeline.hpp",
				"#include \"aviso/AvisoRasterPipeline.hpp\"",
				"VsmrAviso::AvisoRasterPipeline::Queue",
				"class AvisoRasterPipeline final"
			},
			{
				"src/rendering/TagRenderer.cpp",
				"src/rendering/TagRenderer.hpp",
				"src\\rendering\\TagRenderer.cpp",
				"src\\rendering\\TagRenderer.hpp",
				"#include \"rendering/TagRenderer.hpp\"",
				"namespace VsmrTagRendering",
				"class FontContext final"
			},
			{
				"src/rendering/TargetSymbolRenderer.cpp",
				"src/rendering/TargetSymbolRenderer.hpp",
				"src\\rendering\\TargetSymbolRenderer.cpp",
				"src\\rendering\\TargetSymbolRenderer.hpp",
				"#include \"rendering/TargetSymbolRenderer.hpp\"",
				"namespace VsmrTargetRendering",
				"class Frame final"
			}
		} };

		const std::filesystem::path projectRoot = repositoryRoot / "vSMR";
		const std::string project = ReadTextFile(projectRoot / "vSMR.vcxproj");
		const std::string filters = ReadTextFile(projectRoot / "vSMR.vcxproj.filters");
		for (const SharedSourcePair& sharedSource : sharedSources)
		{
			const std::filesystem::path sourcePath = projectRoot / sharedSource.sourcePath;
			const std::filesystem::path headerPath = projectRoot / sharedSource.headerPath;
			const std::string componentName = headerPath.stem().string();
			const bool sourceExists = std::filesystem::is_regular_file(sourcePath);
			const bool headerExists = std::filesystem::is_regular_file(headerPath);
			Expect(sourceExists, componentName + " implementation source exists");
			Expect(headerExists, componentName + " declaration header exists");

			if (sourceExists)
			{
				const std::string source = ReadTextFile(sourcePath);
				Expect(
					source.find(sharedSource.headerInclude) != std::string::npos,
					componentName + " implementation includes its declaration header");
				Expect(
					source.find(sharedSource.implementationMarker) != std::string::npos,
					componentName + " implementation exposes its shared boundary");
			}
			if (headerExists)
			{
				const std::string header = ReadTextFile(headerPath);
				Expect(
					header.find(sharedSource.declarationMarker) != std::string::npos,
					componentName + " header declares its shared boundary");
			}

			const std::string compileEntry =
				std::string("<ClCompile Include=\"") + sharedSource.projectSourcePath + "\"";
			const std::string includeEntry =
				std::string("<ClInclude Include=\"") + sharedSource.projectHeaderPath + "\"";
			Expect(
				project.find(compileEntry) != std::string::npos,
				componentName + " implementation is compiled by the main project");
			Expect(
				project.find(includeEntry) != std::string::npos,
				componentName + " header is registered by the main project");
			Expect(
				filters.find(compileEntry + "><Filter>Source</Filter>") != std::string::npos,
				componentName + " implementation uses the Source project filter");
			Expect(
				filters.find(includeEntry + "><Filter>Headers</Filter>") != std::string::npos,
				componentName + " header uses the Headers project filter");
		}
	}


}

void TestZoomDiagnostics()
{
	using namespace VsmrPerformance;
	ZoomTimingWindow window;
	FrameSample frame;
	frame.timestampMilliseconds = 100;
	frame.frameMilliseconds = 5;
	Expect(!window.RecordFrame(frame, true), "Zoom logging waits for its bounded window");
	window.RecordWheel(true, 120, 17);
	window.RecordWheel(false, -120, 3);
	frame.timestampMilliseconds = 120;
	frame.frameMilliseconds = 84;
	frame.avisoMilliseconds = 71;
	Expect(!window.RecordFrame(frame, true), "Zoom logging retains intervening spikes without per-frame output");
	frame.timestampMilliseconds = 2100;
	frame.frameMilliseconds = 6;
	frame.avisoMilliseconds = 2;
	const auto report = window.RecordFrame(frame, true);
	Expect(report.has_value(), "Zoom logging emits at two seconds");
	if (report) {
		Expect(report->frames == 3 && report->frameMaxMs == 84 && report->mainMaxMs == 71,
			"Zoom logging captures maxima not just the last frame");
		Expect(report->gapMaxMs == 1980 && report->gapTotalMs == 2000 && report->gaps == 2,
			"Zoom logging separates frame spacing from drawing time");
		Expect(report->wheelClaimed == 1 && report->wheelPassed == 1 && report->wheelUp == 1 &&
			report->wheelDown == 1 && report->wheelMessageAgeMaxMs == 17, "Zoom logging counts routed input");
		Snapshot snapshot;
		snapshot.mainAviso.rasterBuildsCancelled = 7;
		snapshot.insetAviso.queue.inFlight = 1;
		snapshot.insetAviso.rasterRebuildMilliseconds.maximum = 42.5;
		const auto text = FormatZoomDiagnostics(*report, snapshot);
		Expect(text.find("ZoomPerf ") == 0 && text.find("cancelled_total=7") != std::string::npos &&
			text.find("build_max_ms_2s=42.5") != std::string::npos && text.find("in_flight=1") != std::string::npos,
			"Zoom summaries distinguish lifetime counters and two-second worker timings");
	}
	frame.timestampMilliseconds = 4100;
	const auto next = window.RecordFrame(frame, true);
	Expect(next && next->frames == 1 && next->wheelClaimed == 0 && next->frameMaxMs == 6 &&
		next->gapMaxMs == 2000, "Zoom summary resets counters but keeps the boundary frame gap");
	window.RecordWheel(true, 120, 2);
	Expect(!window.RecordFrame(frame, false), "Disabled zoom diagnostics produce no report");
	frame.timestampMilliseconds = 10000;
	Expect(!window.RecordFrame(frame, true), "Re-enabled diagnostics start a fresh window");
	frame.timestampMilliseconds = 12000;
	const auto restarted = window.RecordFrame(frame, true);
	Expect(restarted && restarted->wheelClaimed == 0 && restarted->gapMaxMs == 2000,
		"Disabled time and input do not leak into a new capture");
}

struct RunwaySourceFixture
{
	struct Record { std::string airport; std::string ends[2]; VsmrAviso::RunwayActivity activity[2]; };
	std::vector<Record> active, screen;
	bool activeSelected = false;
	std::string borrowed;
	int* restoredScreen = nullptr;
	struct Element {
		RunwaySourceFixture* source;
		size_t index;
		const Record& record() const { return (source->activeSelected ? source->active : source->screen)[index]; }
		bool IsValid() const { return index < (source->activeSelected ? source->active : source->screen).size(); }
		const char* GetAirportName() { source->borrowed = record().airport; return source->borrowed.c_str(); }
		const char* GetRunwayName(int end) { source->borrowed = record().ends[end]; return source->borrowed.c_str(); }
		bool IsElementActive(bool departure, int end) {
			source->borrowed = "reused SDK buffer";
			return departure ? record().activity[end].departure : record().activity[end].arrival;
		}
	};
	void SelectActiveSectorfile() { activeSelected = true; }
	void SelectScreenSectorfile(int* selected) { activeSelected = false; restoredScreen = selected; }
	Element SectorFileElementSelectFirst(int) { return { this, 0 }; }
	Element SectorFileElementSelectNext(Element previous, int) { return { this, previous.index + 1 }; }
};

void TestRunwayVisibilityRules(const std::filesystem::path& repositoryRoot)
{
	using namespace VsmrAviso;
	struct Group { std::string id; bool visible; };
	std::vector<Group> groups{ { "ground-layout-east", true }, { "ground-layout-west", true }, { "custom", true } };
	std::ifstream input(repositoryRoot / "vSMR/data/default.json");
	std::stringstream bytes; bytes << input.rdbuf();
	rapidjson::Document defaults;
	defaults.Parse(bytes.str().c_str());
	const auto* root = RuleMember(defaults, "runway_group_visibility");
	const auto* rules = root ? RuleMember(*root, "LFPG") : nullptr;
	Expect(rules != nullptr, "Generated defaults contain configurable LFPG arrow rules");
	if (!rules) return;
	std::string error;
	AirportRunwayActivity activity;
	RunwaySourceFixture source;
	source.active = {
		{ " lfpg \r\n", { "09R", " 27l " }, { { false, false }, { false, true } } },
		{ "LFPG ", { "08R", "26L" }, { { false, false }, { true, false } } },
		{ "LFPG", { "08R", "26L" }, { { false, false }, { false, false } } },
		{ "LFPO", { "06", "24" }, { { false, true }, { false, false } } }
	};
	source.screen = { { "LFPG", { "08R", "26L" }, { { true, true }, { false, false } } } };
	int screenToken = 0;
	activity = ReadActiveRunwayActivity(source, &screenToken, 4);
	Expect(!source.activeSelected && source.restoredScreen == &screenToken, "Operational scan restores the screen sector source");
	std::string diagnostic;
	ApplyRunwayVisibilityRules(rules, activity, groups, error, &diagnostic);
	Expect(!groups[0].visible && groups[1].visible, "Active-sector West selection wins over stale screen East selection with padded airport names and borrowed SDK strings");
	Expect(diagnostic.find("26L:ARR") != std::string::npos && diagnostic.find("27L:DEP") != std::string::npos,
		"Visibility diagnostics expose normalized runway selections without duplicate inactive entries erasing activity");
	Expect(activity.find("LFPO") != activity.end(), "Operational scan retains other airports for cross-airport rules");
	Expect(NormalizeAirport(" lfpg \t") == "LFPG" && NormalizeAirport("LFPG extra").empty(), "Airport normalization trims padding but rejects invalid ICAOs");
	activity.clear(); groups[0].visible = true; groups[1].visible = true;
	activity["LFPG"]["26R"] = { false, true };
	activity["LFPG"]["27L"] = { true, false };
	Expect(ApplyRunwayVisibilityRules(rules, activity, groups, error) && !groups[0].visible && groups[1].visible && groups[2].visible,
		"JSON defaults select West and leave unrelated custom groups alone");
	Expect(!ApplyRunwayVisibilityRules(rules, activity, groups, error), "Unchanged visibility does not invalidate render caches");
	activity["LFPG"].clear(); activity["LFPG"]["8l"] = { true, false };
	ApplyRunwayVisibilityRules(rules, activity, groups, error);
	Expect(groups[0].visible && !groups[1].visible, "Runway normalization and East default work");
	activity["LFPG"]["27R"] = { false, true };
	ApplyRunwayVisibilityRules(rules, activity, groups, error);
	Expect(!groups[0].visible && !groups[1].visible, "Excluded opposite runways hide both default groups");
	activity.clear(); ApplyRunwayVisibilityRules(rules, activity, groups, error);
	Expect(!groups[0].visible && !groups[1].visible, "No active runways hides both default groups");
	rapidjson::Document custom;
	custom.Parse(R"({"custom":{"airport":"lfpo","operation":"departure","runways":["06","07"],"match":"any"}})");
	activity["LFPG"]["06"] = { false, true };
	activity["LFPO"]["06"] = { true, false };
	ApplyRunwayVisibilityRules(&custom, activity, groups, error);
	Expect(!groups[2].visible, "Rules use the requested airport and departure activity, not local or ARR activity");
	activity["LFPO"]["06"].departure = true;
	ApplyRunwayVisibilityRules(&custom, activity, groups, error);
	Expect(groups[2].visible, "An LFPG group can follow departures at LFPO");
	RunwayVisibilityRule rule;
	Expect(ParseRunwayVisibilityRule(custom["custom"], rule), "Cross-airport rule parses");
	rule.all = true;
	Expect(!RunwayRuleMatches(rule, activity), "All matching requires every configured runway");
	activity["LFPO"]["07"] = { true, true };
	Expect(RunwayRuleMatches(rule, activity), "BOTH activity satisfies departure matches");
	rule.operation = "arrival";
	Expect(RunwayRuleMatches(rule, activity), "Arrival-only matching includes BOTH activity");
	rule.runways = { "06L" }; rule.all = false;
	Expect(!RunwayRuleMatches(rule, activity), "A suffix-specific rule does not match another end");
	custom.Parse(R"({"custom":{"airport":"LFPO","runways":["06"],"visible_when_matched":false,"visible_when_unmatched":true}})");
	ApplyRunwayVisibilityRules(&custom, activity, groups, error);
	Expect(!groups[2].visible, "Visibility can be inverted");
	custom.Parse(R"({"custom":{"enabled":false}})"); groups[2].visible = true;
	Expect(!ApplyRunwayVisibilityRules(&custom, activity, groups, error) && groups[2].visible && error.empty(),
		"Disabled rules preserve manual visibility");
	for (const char* invalid : { R"({"airport":"LFPO","runways":[]})", R"({"airport":"LFPO","runways":["026"]})",
		R"({"airport":"LFPO","runways":["06"],"operation":"typo"})", R"({"enabled":"false"})",
		R"({"airport":"LFPO","runways":["06"],"match":"typo"})", R"({"airport":"LFPO","runways":["06"],"airpot":"LFPG"})" })
	{
		rapidjson::Document bad; bad.Parse(invalid);
		Expect(!ParseRunwayVisibilityRule(bad, rule), "Malformed rules are rejected rather than partially applied");
	}
	Expect(NormalizeRunway(" 9r ") == "09R" && NormalizeRunway("37").empty() && NormalizeRunway("09X").empty(),
		"Runway names are normalized and validated");

	RunwayVisibilityMemory memory;
	activity.clear(); activity["LFPG"]["26L"] = { true, false };
	ApplyRunwayVisibilityRules(rules, activity, groups, error, nullptr, &memory);
	Expect(!groups[0].visible && groups[1].visible, "Initial automatic application selects West");
	groups[0].visible = true; groups[1].visible = false;
	for (int poll = 0; poll < 3; ++poll)
		Expect(!ApplyRunwayVisibilityRules(rules, activity, groups, error, &diagnostic, &memory) &&
			groups[0].visible && !groups[1].visible, "Repeated polls preserve both manual show and manual hide");
	Expect(diagnostic.find("manual override") != std::string::npos, "Diagnostics distinguish manual choices from automatic decisions");
	auto reloadedGroups = groups;
	reloadedGroups[0].visible = false; reloadedGroups[1].visible = true;
	RestoreRunwayVisibilityChoices(reloadedGroups, memory);
	Expect(reloadedGroups[0].visible && !reloadedGroups[1].visible,
		"Reloaded map groups restore remembered manual choices rather than their file defaults");
	RunwayVisibilityMemory ordinaryGroupMemory;
	{
		std::map<std::string, std::string> settings;
		RunwayVisibilityMemory original = memory;
		original.manualVisibility["custom"] = false;
		original.manualVisibility[groups[0].id] = true;
		auto write = [&](const std::string& id, bool visible) {
			settings[GroupSettingKey("LFPG", id)] = visible ? "1" : "0";
		};
		SaveGroupSettings(original, write);
		Expect(settings.size() == 1, "automatic runway choices never become saved defaults");
		auto restart = [&](std::string airport, bool initial) {
			RunwayVisibilityMemory restored;
			auto updated = groups;
			updated[2].visible = initial;
			std::reverse(updated.begin(), updated.end());
			ReadGroupSettings(updated, restored, [&](const std::string& id) {
				const auto it = settings.find(GroupSettingKey(airport, id));
				return it == settings.end() ? std::string() : it->second;
			});
			RestoreRunwayVisibilityChoices(updated, restored);
			return updated[updated.size() - 3].visible;
		};
		Expect(!restart("LFPG", true) && restart("LFMN", true), "manual hide survives restart and reordered geometry only at its airport");
		original.manualVisibility["custom"] = true;
		SaveGroupSettings(original, write);
		Expect(restart("LFPG", false), "manual show survives changed GeoJSON defaults");
	}
	ordinaryGroupMemory.manualVisibility["custom"] = false;
	auto ordinaryReload = groups;
	RestoreRunwayVisibilityChoices(ordinaryReload, ordinaryGroupMemory);
	Expect(!ordinaryReload[2].visible,
		"Control Center reload restores a manually hidden group without a runway rule");
	ApplyRunwayVisibilityRules(nullptr, activity, ordinaryReload, error, nullptr, &ordinaryGroupMemory);
	ordinaryReload[2].visible = true;
	RestoreRunwayVisibilityChoices(ordinaryReload, ordinaryGroupMemory);
	Expect(!ordinaryReload[2].visible,
		"Airports without runway rules keep ordinary manual group choices across reloads");
	std::map<std::string, RunwayVisibilityMemory> airportMemories;
	airportMemories["LFPG"] = memory;
	ApplyRunwayVisibilityRules(nullptr, activity, reloadedGroups, error, nullptr, &airportMemories["LFBO"]);
	RestoreRunwayVisibilityChoices(reloadedGroups, airportMemories["LFPG"]);
	Expect(reloadedGroups[0].visible && !reloadedGroups[1].visible,
		"A different airport without rules cannot erase LFPG manual choices");
	activity["LFPO"]["06"] = { true, true };
	activity["LFPG"]["09R"] = { false, false };
	Expect(!ApplyRunwayVisibilityRules(rules, activity, groups, error, nullptr, &memory) && groups[0].visible && !groups[1].visible,
		"Unrelated airports and inactive runway entries do not cancel manual overrides");
	activity["LFPG"].clear(); activity["LFPG"]["27R"] = { true, false };
	Expect(ApplyRunwayVisibilityRules(rules, activity, groups, error, nullptr, &memory) && !groups[0].visible && groups[1].visible,
		"A changed runway within the same West direction reapplies both rules");
	groups[1].visible = false; activity["LFPG"]["27R"].departure = true;
	Expect(!ApplyRunwayVisibilityRules(rules, activity, groups, error, nullptr, &memory) && !groups[1].visible,
		"Either-rule ARR/DEP churn preserves manual visibility when active runways did not change");
	groups[0].visible = true; groups[1].visible = false;
	activity["LFPG"].clear(); activity["LFPG"]["08R"] = { false, true };
	ApplyRunwayVisibilityRules(rules, activity, groups, error, nullptr, &memory);
	groups[0].visible = false;
	Expect(!ApplyRunwayVisibilityRules(rules, activity, groups, error, nullptr, &memory) && !groups[0].visible,
		"New runway state is remembered even when automatic visibility already matched the manual choice");
	activity["LFPG"].clear();
	ApplyRunwayVisibilityRules(rules, activity, groups, error, nullptr, &memory);
	groups[0].visible = true;
	Expect(!ApplyRunwayVisibilityRules(rules, activity, groups, error, nullptr, &memory) && groups[0].visible,
		"Manual visibility is allowed with no active runways too");
	custom.Parse(R"({"custom":{"airport":"LFPO","runways":["06"]}})");
	memory.inputs.clear();
	ApplyRunwayVisibilityRules(&custom, activity, groups, error, nullptr, &memory);
	groups[2].visible = false;
	activity["LFPG"]["26R"] = { false, true };
	Expect(!ApplyRunwayVisibilityRules(&custom, activity, groups, error, nullptr, &memory) && !groups[2].visible,
		"Cross-airport group ignores changes at the displayed airport");
	activity["LFPO"]["07"] = { false, true };
	Expect(ApplyRunwayVisibilityRules(&custom, activity, groups, error, nullptr, &memory) && groups[2].visible,
		"Cross-airport group reapplies when its source selection changes");
	custom["custom"].AddMember("visible_when_matched", false, custom.GetAllocator());
	Expect(ApplyRunwayVisibilityRules(&custom, activity, groups, error, nullptr, &memory) && !groups[2].visible,
		"Editing a rule reapplies it without needing a runway change");
	custom["custom"].AddMember("enabled", false, custom.GetAllocator());
	groups[2].visible = true;
	ApplyRunwayVisibilityRules(&custom, activity, groups, error, nullptr, &memory);
	Expect(groups[2].visible && memory.inputs.empty(), "Disabling a rule releases manual control and clears its remembered inputs");
	custom["custom"]["enabled"].SetBool(true);
	Expect(ApplyRunwayVisibilityRules(&custom, activity, groups, error, nullptr, &memory) && !groups[2].visible,
		"Re-enabling a rule reapplies the automatic state");
}

void TestWeatherInsetLayout()
{
	using namespace VsmrWeatherInset;
	std::set<std::string> otherStations;
	std::vector<std::string> candidates;
	SwitchFirStation(otherStations, "EGKK", false, "LFPG");
	SwitchFirStation(otherStations, "LFPG", true, "lfpo");
	AppendFirStations(candidates, otherStations, "LFPO", true);
	Expect(NormalizeStations(candidates) == std::vector<std::string>({"LFPG", "LFPO"}),
		"FIR groups Weather selections without an AVISO screen or the startup sentinel");
	AppendFirStations(candidates, {}, "LFBO", true);
	candidates.push_back("LFPG");
	Expect(NormalizeStations(candidates) == std::vector<std::string>({"LFBO", "LFPG", "LFPO"}),
		"FIR and AVISO screens share weather stations without duplicates");
	SwitchFirStation(otherStations, "LFPO", true, "LFPG");
	candidates.clear();
	AppendFirStations(candidates, otherStations, "LFPG", false);
	Expect(candidates == std::vector<std::string>({"LFPO"}), "closing FIR Weather removes just the current station");
	SwitchFirStation(otherStations, "LFPG", false, "LFPO");
	Expect(otherStations.empty(), "closed FIR selections stay closed after switching");
	Expect(NormalizeStations({"lfpg", "LFPO", "LFPG", "", "LFPN"}) == std::vector<std::string>({"LFPG", "LFPN", "LFPO"}), "open AVISO weather stations are normalized, sorted and deduplicated");
	Expect(ResolveLayout(306, 175, 1).detail == Detail::Full, "single station automatically retains wind rose when it fits");
	Expect(ResolveLayout(240, 175, 1).detail == Detail::Compact, "narrow weather window automatically removes only rose");
	Expect(ResolveLayout(306, 175, 2).detail == Detail::Compact, "multiple airports reduce detail before overcrowding");
	Expect(ResolveLayout(306, 175, 3).detail == Detail::Mini, "three airports use readable mini list in small window");
	Expect(ResolveLayout(918, 175, 3).detail == Detail::Full, "full returns automatically when all airports fit");
	const auto paged = ResolveLayout(240, 24, 7);
	Expect(paged.capacity == 1 && paged.pageCount == 7 && paged.detail == Detail::Mini, "minimum window pages all airports without shrinking text");
	for (int count = 1; count <= 40; ++count)
		for (const int width : {240, 306, 900})
			for (const int height : {24, 175, 450})
			{
				const auto plan = ResolveLayout(width, height, count);
				Expect(plan.capacity > 0 && plan.rows > 0 && plan.columns > 0 && plan.capacity * plan.pageCount >= count,
					"responsive METAR pagination leaves every station accessible");
			}
	VsmrWeather::Snapshot weather;
	Expect(VsmrWeather::ParseReport("LFPG", "LFPG 041200Z 03009KT CAVOK 18/09 Q1027", weather), "parse compact METAR fixture");
	Expect(CompactText("LFPG", weather) == "LFPG 03009KT Q1027", "compact METAR contains only ICAO, wind and QNH");
	Expect(CompactText("LFPG", weather, "A") == "LFPG ATIS A 03009KT Q1027", "compact Weather shows the ATIS information letter");
	weather.windVariable = true;
	weather.hasWindGust = true;
	weather.windGustKnots = 22;
	Expect(CompactText("LFPG", weather) == "LFPG VRB09G22KT Q1027", "compact METAR preserves variable winds and gusts");
	weather.windCalm = true;
	weather.hasWindGust = false;
	Expect(CompactText("LFPG", weather) == "LFPG 00000KT Q1027", "compact METAR formats calm wind");
	Expect(CompactText("", {}) == "---- --- --KT Q----", "compact METAR never invents missing weather values");
	enum class Layout { Floating, SplitLeft, SplitRight, SplitTop, SplitBottom,
		CornerTopLeft, CornerTopRight, CornerBottomLeft, CornerBottomRight };
	const RECT bounds{10, 20, 1210, 820};
	for (const auto layout : {Layout::Floating, Layout::SplitLeft, Layout::SplitRight, Layout::SplitTop, Layout::SplitBottom,
		Layout::CornerTopLeft, Layout::CornerTopRight, Layout::CornerBottomLeft, Layout::CornerBottomRight})
	{
		for (const LONG height : {24L, 175L, 300L})
		{
			const RECT content{200, 200, 500, 200 + height};
			const auto snapped = AnchorContent(layout, content, bounds, 15);
			Expect(snapped.right - snapped.left == 300 && snapped.bottom - snapped.top == height,
				"weather keeps its chosen size at every snap edge/corner");
			const auto reapplied = AnchorContent(layout, snapped, bounds, 15);
			Expect(::EqualRect(&snapped, &reapplied) != FALSE, "weather anchor is stable across redraw and saved-layout restore");
			const auto floated = AnchorContent(Layout::Floating, snapped, bounds, 15);
			Expect(::EqualRect(&snapped, &floated) != FALSE, "detaching weather preserves content and title geometry");
		}
	}
	const auto minimum = AnchorContent(Layout::Floating, RECT{200, 200, 201, 201}, bounds, 15);
	Expect(minimum.right - minimum.left == MinimumWidth && minimum.bottom - minimum.top == MinimumContentHeight,
		"weather minimum is a single-line strip instead of AVISO's square minimum");
	const auto corner = AnchorContent(Layout::CornerBottomRight, minimum, bounds, 15);
	Expect(corner.right == bounds.right && corner.bottom == bounds.bottom, "weather bottom-right snap anchors both edges");
	const auto top = AnchorContent(Layout::SplitTop, minimum, bounds, 15);
	Expect(top.top == bounds.top + 15 && top.left == minimum.left, "weather top snap includes title bar and preserves horizontal placement");
	const RECT tinyBounds{0, 0, 100, 30};
	const auto clipped = AnchorContent(Layout::CornerBottomRight, minimum, tinyBounds, 15);
	Expect(clipped.left == 0 && clipped.top == 15 && clipped.right == 100 && clipped.bottom == 30,
		"weather stays inside a host smaller than its preferred minimum");
}

void TestInsetSnapFeedback()
{
	using namespace VsmrInsetSnap;
	Feedback cue;
	constexpr std::uint64_t start = 1000;
	cue.SetTarget(true, 1, start);
	Expect(cue.CanSnap(start) && cue.Opacity(start) == 0.0f && cue.NeedsTimer(start),
		"new edge arms snap while its blue cue begins transparent");
	Expect(cue.Opacity(start + FadeMilliseconds / 2) > 0.0f &&
		cue.Opacity(start + FadeMilliseconds / 2) < 1.0f &&
		cue.Opacity(start + FadeMilliseconds) == 1.0f,
		"snap cue eases into its full rectangle");
	cue.SetTarget(true, 1, start + HoldMilliseconds - 1);
	Expect(cue.CanSnap(start + HoldMilliseconds - 1),
		"repeated drag callbacks at the same edge do not restart its dwell time");
	Expect(!cue.CanSnap(start + HoldMilliseconds) && cue.Opacity(start + HoldMilliseconds) == 1.0f &&
		cue.Opacity(start + HoldMilliseconds + FadeMilliseconds / 2) < 1.0f &&
		cue.Opacity(start + HoldMilliseconds + FadeMilliseconds) == 0.0f,
		"holding at an edge dismisses both snap and the cue with a reverse fade");
	cue.SetTarget(true, 1, start + HoldMilliseconds + FadeMilliseconds + 1);
	Expect(!cue.CanSnap(start + HoldMilliseconds + FadeMilliseconds + 1),
		"remaining on the edge cannot rearm an expired snap");
	cue.SetTarget(false, 0, start + HoldMilliseconds + FadeMilliseconds + 2);
	cue.SetTarget(true, 1, start + HoldMilliseconds + FadeMilliseconds + 3);
	Expect(cue.CanSnap(start + HoldMilliseconds + FadeMilliseconds + 3),
		"leaving and reentering the edge permits a fresh snap");
	cue.SetTarget(false, 0, start + HoldMilliseconds + FadeMilliseconds + 3 + FadeMilliseconds / 2);
	Expect(!cue.CanSnap(start + HoldMilliseconds + FadeMilliseconds + 3 + FadeMilliseconds / 2) &&
		cue.Opacity(start + HoldMilliseconds + FadeMilliseconds + 3 + FadeMilliseconds / 2) > 0.0f &&
		cue.Opacity(start + HoldMilliseconds + FadeMilliseconds + 3 + FadeMilliseconds * 3 / 2) == 0.0f,
		"leaving an edge fades out the current cue instead of snapping");
	cue.SetTarget(true, 2, start + 2000);
	Expect(cue.CanSnap(start + 2000), "another edge starts a new snap opportunity");
	cue.Reset();
	Expect(!cue.CanSnap(start + 2000) && !cue.NeedsTimer(start + 2000),
		"ending the drag clears the cue and its refresh timer");
}

void TestInsetSnapGeometry()
{
	using namespace VsmrInsetSnap;
	constexpr Frame bounds{0, 0, 1200, 800};
	constexpr int edge = 28;
	constexpr int corner = 48;
	Expect(EdgeForFrame({300, 200, 700, 500}, bounds, edge, corner) == Edge::None,
		"AVISO stays floating while every frame edge is distant from the viewport");
	Expect(EdgeForFrame({300, 20, 700, 320}, bounds, edge, corner) == Edge::Top &&
		EdgeForFrame({300, 480, 700, 780}, bounds, edge, corner) == Edge::Bottom,
		"AVISO top and bottom frame borders trigger snap independently of the grab point");
	Expect(EdgeForFrame({20, 200, 420, 500}, bounds, edge, corner) == Edge::Left &&
		EdgeForFrame({780, 200, 1180, 500}, bounds, edge, corner) == Edge::Right,
		"AVISO side borders trigger snap independently of the grab point");
	Expect(EdgeForFrame({40, 40, 440, 340}, bounds, edge, corner) == Edge::TopLeft &&
		EdgeForFrame({760, 460, 1160, 760}, bounds, edge, corner) == Edge::BottomRight,
		"AVISO frame corner proximity retains corner snap priority");
	Expect(EdgeForFrame({0, 200, 1200, 500}, bounds, edge, corner) == Edge::Left &&
		EdgeForFrame({15, 200, 1200, 500}, bounds, edge, corner) == Edge::Right,
		"an inset near both sides chooses the closer frame border");
}

void TestSharedTimerCountdowns()
{
	TimerCountdownState session;
	auto& aviso = session;
	auto& cofrance = session;
	constexpr std::uint64_t now = 5000000000ULL;
	Expect(!session.Start(0, now) && !session.Start(5, now) && !session.Reset(-1),
		"Timer ignores invalid duration slots");
	Expect(aviso.Start(1, now) && cofrance.Running(1) && cofrance.RemainingSeconds(1, now) == 60,
		"Timer started from AVISO is visible in CoFrance");
	Expect(!cofrance.Start(1, now + 1000) && aviso.RemainingSeconds(1, now + 1000) == 59,
		"Starting an already running timer from another view does not extend it");
	Expect(cofrance.RemainingSeconds(1, now + 59999) == 1 && !session.Update(now + 59999),
		"Timer rounds up remaining seconds and does not expire early");
	Expect(cofrance.Start(2, now) && cofrance.Reset(1) && !aviso.Running(1) && aviso.Running(2),
		"Reset from CoFrance is shared without affecting the other countdowns");
	Expect(!session.Update(now + 60000), "Cancelled timer does not sound an alarm");
	Expect(session.Update(now + 120000) && aviso.Expired(2) && cofrance.Expired(2) && !session.Running(2),
		"Timer expires once for all views");
	Expect(!session.Update(now + 120001), "Other views cannot consume the same alarm twice");
	Expect(cofrance.Reset(2) && !aviso.Expired(2), "Reset clears the shared expired indication");
	Expect(aviso.Start(1, now) && session.Update(now + 60000) && cofrance.Start(1, now + 60000) && !aviso.Expired(1),
		"Expired countdown can restart from another view");
	Expect(cofrance.Start(2, now) && session.Update(now + 120000) && session.Expired(1) && session.Expired(2) &&
		!session.Update(now + 120000), "Simultaneous expirations produce one alarm");
	{
		auto& temporaryView = session;
		temporaryView.Start(4, now);
	}
	Expect(session.RemainingSeconds(4, now + 1000) == 239 && session.Update(now + 240000),
		"Closing a view does not cancel its countdown or alarm");
	const auto& reopenedView = session;
	Expect(reopenedView.Expired(4), "Reopened view reads the existing session timer state");
	TimerCountdownState nextSession;
	Expect(!nextSession.Running(4) && !nextSession.Expired(4), "New plugin session starts with idle timers");
}

void TestRdfCallAcknowledgements()
{
	VsmrRdf::TransmissionState calls;
	constexpr std::int64_t ground = 121800000;
	constexpr std::int64_t tower = 119250000;
	const std::set<std::int64_t> groundOnly{ ground };
	const std::set<std::int64_t> towerOnly{ tower };
	const std::set<std::int64_t> anotherFrequency{ 123000000 };
	Expect(!calls.End("AFR101", ground), "RDF ignores an unmatched transmission end");
	Expect(calls.Begin("AFR101", ground) && calls.Begin("EZY202", ground) &&
		calls.Begin("BAW303", tower) && calls.PendingCalls().size() == 3 && calls.ActiveCalls().size() == 3,
		"RDF remembers three simultaneous speakers independently across frequencies");
	Expect(calls.End("AFR101", ground) && calls.IsPending("AFR101"),
		"RDF retains even a short call after reception ends before the next UI tick");
	Expect(calls.IsPending("AFR101", groundOnly) && !calls.IsPending("AFR101", towerOnly) &&
		!calls.IsPending("AFR101", anotherFrequency) && calls.PendingCalls(towerOnly).size() == 1 &&
		calls.Transmitting(groundOnly).size() == 1 && calls.Transmitting(towerOnly).size() == 1,
		"RDF displays only calls heard on this EuroScope instance's open receive frequencies");
	Expect(calls.Acknowledge("EZY202") && !calls.IsPending("EZY202") && calls.ActiveCalls().count("EZY202") == 1,
		"RDF reset acknowledges only selected speaker and never hides its live ring");
	Expect(!calls.Begin("EZY202", ground) && calls.Begin("EZY202", tower) && !calls.IsPending("EZY202"),
		"RDF duplicate or second receiver does not relatch an acknowledged ongoing call");
	Expect(calls.Begin("BAW303", ground) && calls.IsPending("BAW303", groundOnly) &&
		calls.IsPending("BAW303", towerOnly),
		"A pending call is attributed to a second receiver without forgetting its first frequency");
	Expect(calls.End("BAW303", ground) && calls.IsPending("BAW303", groundOnly),
		"RDF retains the received frequency after reception ends");
	Expect(calls.End("EZY202", ground) && calls.ActiveCalls().count("EZY202") == 1 &&
		!calls.End("EZY202", ground) && !calls.End("EZY202", 123000000),
		"RDF receiver end and unknown ends do not stop another active receiver");
	Expect(calls.End("EZY202", tower) && calls.Begin("EZY202", ground) && calls.IsPending("EZY202"),
		"RDF a genuine new transmission relatches after reset");
	calls.Forget("BAW303");
	Expect(!calls.IsPending("BAW303") && calls.ActiveCalls().count("BAW303") == 0 && calls.IsPending("AFR101"),
		"RDF flight-plan disconnect forgets only that aircraft");
	calls.ClearActive();
	Expect(calls.ActiveCalls().empty() && calls.IsPending("AFR101") && calls.IsPending("EZY202"),
		"TrackAudio disconnect clears live rings but preserves calls still awaiting acknowledgement");
	calls.ClearPending();
	Expect(calls.Begin("AFR101", ground) && calls.IsPending("AFR101"),
		"RDF list requests are always remembered independently of overlay visibility");
	calls.Clear();
	Expect(calls.ActiveCalls().empty() && calls.PendingCalls().empty() && !calls.Acknowledge("AFR101"),
		"RDF shutdown clears session state and resetting an empty item is harmless");
}

int RunProxyChild(const std::wstring& identity, const std::wstring& mode)
{
	if (mode == L"datalink-read") {
		ProxyDatalinkView view;
		if (!view.Open(identity)) return 60;
		view.Poll();
		return view.remote && view.connected && !view.connecting && view.logon == "LFPG" && view.Flags("TEST123") == 3 ? 0 : 61;
	}
	if (mode == L"bridge-read") {
		ProxyBridgeSnapshot bridge;
		if (!bridge.Open(identity)) return 50;
		const auto* api = bridge.RemoteApi();
		if (!api) return 51;
		ESB_FieldId field = 0; ESB_Aircraft aircraft = 0; std::string text;
		if (api->resolve("vsid/sid", ESB_T_STR, &field) != ESB_OK || api->aircraft("TEST123", &aircraft) != ESB_OK ||
			VsmrPluginBridge::ReadAircraftString(*api, "TEST123", aircraft, field, 32, text) != VsmrPluginBridge::ReadStatus::Value || text != "BUB6B") return 52;
		if (api->resolve("com.viffsys.cdm/tobt", ESB_T_I64, &field) != ESB_OK) return 53;
		std::int64_t time = 0;
		if (VsmrPluginBridge::ReadAircraftInteger(*api, "TEST123", aircraft, field, time) != VsmrPluginBridge::ReadStatus::Value || time != 742) return 54;
		std::uint64_t id = 0; std::string error;
		if (!bridge.channel.Submit(4, "LFPG", id, error)) return 55;
		for (int attempt = 0; attempt < 400; ++attempt) {
			bool success = false;
			if (bridge.channel.Result(id, success, error)) return success && error.empty() ? 0 : 56;
			::Sleep(5);
		}
		return 57;
	}
	if (mode == L"bridge-publish-exit") {
		ProxySessionChannel channel;
		if (!channel.Open(identity) || !channel.Publish("{}")) return 58;
		::ExitProcess(0); // don't clear owner metadata: reader must check liveness
	}
	if (mode == L"rdf-reset" || mode == L"rdf-deny-write") {
		ProxyRdfState rdf;
		if (!rdf.Open(identity)) return 40;
		if (mode == L"rdf-deny-write") return rdf.Event("TEST123", 121700000, true) ? 41 : 0;
		return rdf.Pending("TEST123") && rdf.Reset("TEST123") && rdf.Transmitting().size() == 1 ? 0 : 42;
	}
	if (mode == L"mutex-busy" || mode == L"mutex-abandon") {
		VsmrProcessSync::Mutex mutex;
		if (!mutex.Open(L"Test", identity)) return 20;
		const bool acquired = mutex.Lock(0);
		if (mode == L"mutex-busy") return acquired ? 21 : 0;
		if (!acquired) return 22;
		::ExitProcess(0); // exercise WAIT_ABANDONED, not normal RAII cleanup
	}
	if (mode == L"config-save") {
		CConfig config((std::filesystem::path(identity) / L"default.json").u8string(), "");
		rapidjson::Document value;
		value.SetObject(); value.AddMember("child", true, value.GetAllocator());
		std::string error;
		return config.saveUserConfigSection("proxy_test", &value, config.getConfigRevision(), error) ? 0 : 30;
	}
	ProxyTimerState timers;
	TimerCountdownState snapshot;
	bool alarm = false;
	if (!timers.Join(identity) || !timers.Poll(::GetTickCount64(), snapshot, alarm)) return 1;
	if (mode == L"reset") return snapshot.Running(2) && timers.Change(2, true, ::GetTickCount64(), snapshot) ? 0 : 2;
	if (mode == L"expire") return timers.Poll(::GetTickCount64() + 240000, snapshot, alarm) && alarm ? 0 : 3;
	if (mode == L"hold") {
		HANDLE ready = ::OpenEventW(EVENT_MODIFY_STATE, FALSE, VsmrProcessSync::Name(L"TestReady", identity).c_str());
		HANDLE release = ::OpenEventW(SYNCHRONIZE, FALSE, VsmrProcessSync::Name(L"TestRelease", identity).c_str());
		if (!ready || !release) return 4;
		::SetEvent(ready);
		const bool released = ::WaitForSingleObject(release, 5000) == WAIT_OBJECT_0;
		::CloseHandle(ready); ::CloseHandle(release);
		return released && snapshot.Running(2) ? 0 : 5;
	}
	return 6;
}

void TestProxyProcesses(const std::filesystem::path& repositoryRoot)
{
	wchar_t executable[32768]{};
	::GetModuleFileNameW(nullptr, executable, _countof(executable));
	const std::wstring identity = L"regression-" + std::to_wstring(::GetCurrentProcessId()) + L"-" + std::to_wstring(::GetTickCount64());
	auto spawn = [&](const std::wstring& key, const wchar_t* mode, PROCESS_INFORMATION& process) {
		std::wstring command = L"\"" + std::wstring(executable) + L"\" --proxy-test \"" + key + L"\" " + mode;
		STARTUPINFOW startup{}; startup.cb = sizeof(startup);
		return ::CreateProcessW(executable, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process) != FALSE;
	};
	auto finish = [](PROCESS_INFORMATION& process) {
		if (!process.hProcess) return false;
		const DWORD wait = ::WaitForSingleObject(process.hProcess, 10000);
		DWORD code = 1;
		if (wait == WAIT_OBJECT_0) ::GetExitCodeProcess(process.hProcess, &code);
		else ::TerminateProcess(process.hProcess, 99); // only this test's own child
		::CloseHandle(process.hThread); ::CloseHandle(process.hProcess);
		process = {};
		return wait == WAIT_OBJECT_0 && code == 0;
	};
	ProxyTimerState timers, isolated;
	TimerCountdownState snapshot;
	bool alarm = false;
	Expect(timers.Join(identity) && timers.Change(2, false, ::GetTickCount64(), snapshot), "Proxy timer starts in parent process");
	PROCESS_INFORMATION child{};
	Expect(spawn(identity, L"reset", child) && finish(child), "Proxy child sees and resets parent timer");
	Expect(timers.Poll(::GetTickCount64(), snapshot, alarm) && !snapshot.Running(2), "Proxy reset returns to original process");
	Expect(isolated.Join(identity + L"-other") && isolated.Poll(::GetTickCount64(), snapshot, alarm) && !snapshot.Running(2), "Different proxy sessions remain isolated");
	timers.Change(2, false, ::GetTickCount64(), snapshot);
	HANDLE ready = ::CreateEventW(nullptr, TRUE, FALSE, VsmrProcessSync::Name(L"TestReady", identity).c_str());
	HANDLE release = ::CreateEventW(nullptr, TRUE, FALSE, VsmrProcessSync::Name(L"TestRelease", identity).c_str());
	const bool holding = ready && release && spawn(identity, L"hold", child) && ::WaitForSingleObject(ready, 5000) == WAIT_OBJECT_0;
	Expect(holding, "Proxy child holds the shared timer mapping");
	if (holding) {
		timers.Close();
		Expect(timers.Join(identity) && timers.Poll(::GetTickCount64(), snapshot, alarm) && snapshot.Running(2), "Timer survives closing and reopening one participant while another stays open");
	}
	if (release) ::SetEvent(release);
	if (child.hProcess) Expect(finish(child), "Proxy child exits cleanly after participant restart");
	if (ready) ::CloseHandle(ready); if (release) ::CloseHandle(release);
	Expect(spawn(identity, L"expire", child) && finish(child), "Exactly one proxy process claims the timer alarm");
	Expect(timers.Poll(::GetTickCount64(), snapshot, alarm) && snapshot.Expired(2) && !alarm, "Other instance sees expired timer without replaying the alarm");
	VsmrProcessSync::Mutex mutex;
	Expect(mutex.Open(L"Test", identity) && mutex.Lock(), "Cross-process test mutex locks");
	Expect(spawn(identity, L"mutex-busy", child) && finish(child), "A second process cannot enter a held writer mutex");
	mutex.Unlock();
	ProxyRdfState rdf;
	Expect(rdf.Open(identity) && rdf.BecomePublisher(), "Shared RDF state elects the test publisher");
	rdf.SetConnected(true);
	Expect(rdf.Event("TEST123", 121700000, true) && rdf.Pending("TEST123"), "RDF reception is pending in shared state");
	Expect(rdf.Pending("TEST123", { 121700000 }) && !rdf.Pending("TEST123", { 119250000 }) &&
		rdf.PendingCalls({ 121700000 }).size() == 1 && rdf.PendingCalls({ 119250000 }).empty() &&
		rdf.Transmitting({ 121700000 }).size() == 1 && rdf.Transmitting({ 119250000 }).empty(),
		"Proxy RDF reports TX only on a frequency opened in this EuroScope instance");
	Expect(spawn(identity, L"rdf-reset", child) && finish(child) && !rdf.Pending("TEST123") && rdf.Transmitting().size() == 1,
		"Reset from the second process clears TX everywhere without ending live reception");
	Expect(spawn(identity, L"rdf-deny-write", child) && finish(child), "A follower process cannot duplicate a publisher's audio event");
	Expect(rdf.Event("TEST123", 121700000, false) && rdf.Event("TEST123", 121700000, true) && rdf.Pending("TEST123"),
		"A genuinely new transmission reactivates TX after cross-process reset");
	{
		ProxyRdfState boundedRdf;
		Expect(boundedRdf.Open(identity + L"-rdf-pending-capacity") && boundedRdf.BecomePublisher(),
			"Shared RDF history-capacity test has its own publisher");
		boundedRdf.SetConnected(true);
		constexpr std::int64_t ongoingFrequency = 121700000;
		Expect(boundedRdf.Event("MIX123", ongoingFrequency, true),
			"RDF keeps an original receiver active while other frequencies cycle");
		for (int index = 0; index < 24; ++index) {
			const std::int64_t frequency = 118000000 + static_cast<std::int64_t>(index) * 5000;
			Expect(boundedRdf.Event("MIX123", frequency, true) &&
				boundedRdf.Pending("MIX123", { frequency }) &&
				boundedRdf.Transmitting({ frequency }).size() == 1 &&
				boundedRdf.Event("MIX123", frequency, false) &&
				boundedRdf.Pending("MIX123", { frequency }) &&
				boundedRdf.Transmitting({ frequency }).empty(),
				"RDF bounds pending frequency history while retaining the latest receiver");
		}
		Expect(boundedRdf.Pending("MIX123", { ongoingFrequency }) &&
			boundedRdf.Transmitting({ ongoingFrequency }).size() == 1,
			"RDF never evicts a still-active receiver when pending history fills");
	}
	Expect(spawn(identity, L"mutex-abandon", child) && finish(child) && mutex.Lock(), "An abandoned inter-process lease recovers after owner process exit");
	mutex.Unlock();
	{
		ProxySessionChannel bridge;
		bool success = true;
		std::string proxyError;
		Expect(bridge.Result(1, success, proxyError) && !success && !proxyError.empty(),
			"A lost proxy channel releases pending vSID controls with a warning");
		Expect(bridge.Open(identity) && bridge.Publish(R"({"callsigns":["TEST123"],"providers":{"vsid":{"major":1,"minor":1,"fields":{"sid":{"TEST123":"BUB6B"},"automode":{"":"LFPG=1;"}}},"com.viffsys.cdm":{"major":1,"minor":0,"fields":{"tobt":{"TEST123":742}}}}})"), "Primary publishes companion fields without credentials or SDK pointers");
		Expect(spawn(identity, L"bridge-read", child), "Secondary companion reader process starts");
		ProxySessionChannel::Command request; bool taken = false;
		for (int attempt = 0; child.hProcess && attempt < 400 && !taken; ++attempt) {
			taken = bridge.Take(request);
			if (!taken) ::Sleep(5);
		}
		Expect(taken && request.action == 4 && request.airport == "LFPG", "Secondary vSID action is routed to publisher as typed enum and ICAO");
		if (taken) bridge.Complete(request.id, true, "");
		Expect(finish(child), "Secondary reads primary-only vSID/CDM and receives action acknowledgement");
		Expect(!bridge.Take(request), "Acknowledged actions cannot be executed twice");
		std::string error; std::uint64_t id = 0;
		Expect(!bridge.Submit(100, "LFPG", id, error) && !bridge.Submit(4, "LFPG .quit", id, error), "Proxy relay rejects arbitrary commands and malformed airports");
	}
	{
		ProxyBridgeSnapshot reader;
		Expect(reader.Open(identity) && spawn(identity, L"bridge-publish-exit", child) && finish(child), "Test publisher exits without cleanup");
		Expect(!reader.RemoteApi(), "Dead primary cannot leave apparently live companion data behind");
		ProxySessionChannel replacement;
		Expect(replacement.Open(identity) && replacement.Publish("{}"), "Publisher lease recovers after an unclean process exit");
	}
	{
		ProxyDatalinkView primary;
		Expect(primary.Open(identity), "Primary CPDLC display channel opens");
		primary.Publish(true, false, false, "LFPG", {{"TEST123", 3}});
		Expect(spawn(identity, L"datalink-read", child) && finish(child), "Secondary sees CPDLC demand/standby flags and primary connection state without credentials");
	}
	const auto root = std::filesystem::temp_directory_path() / (L"vSMR-proxy-tests-" + identity);
	try {
		std::filesystem::create_directory(root);
		std::filesystem::copy_file(repositoryRoot / "vSMR/data/default.json", root / "default.json");
		CConfig config((root / "default.json").u8string(), "");
		const std::string oldRevision = config.getConfigRevision();
		Expect(spawn(root.wstring(), L"config-save", child) && finish(child), "Second process commits a real layered configuration change");
		rapidjson::Document value; value.SetObject(); value.AddMember("parent", true, value.GetAllocator());
		std::string error;
		Expect(!config.saveUserConfigSection("proxy_test", &value, oldRevision, error), "Stale original process cannot overwrite a newer process's configuration");
		Expect(config.reload() && config.getUserConfigSection("proxy_test") && (*config.getUserConfigSection("proxy_test"))["child"].GetBool(), "New configuration becomes visible after cross-process reload");
	} catch (const std::exception& error) { Expect(false, std::string("Proxy config fixture: ") + error.what()); }
	std::error_code cleanup;
	if (root.parent_path() == std::filesystem::temp_directory_path() && root.filename().wstring().rfind(L"vSMR-proxy-tests-", 0) == 0)
		std::filesystem::remove_all(root, cleanup);
}

int wmain(int argc, wchar_t** argv)
{
    if (argc == 3 && std::wstring(argv[1]) == L"--smart-ground-offline-replay") return RunSmartGroundOfflineReplayTests(argv[2]);
	if (argc == 4 && std::wstring(argv[1]) == L"--proxy-test") return RunProxyChild(argv[2], argv[3]);
	if (argc == 3 && std::wstring(argv[1]) == L"--smart-ground-replays") return RunSmartGroundReplayTests(argv[2]);
	if (argc == 3 && std::wstring(argv[1]) == L"--ground-layout-live-test")
	{
		std::wstring message;
		const bool success = vsmr::updater::ground_layout_aviso::Sync(argv[2], message);
		std::wcout << message << L'\n';
		const auto active = vsmr::updater::ground_layout_aviso::ActiveDirectory(argv[2]);
		std::wcout << L"active=" << active.wstring() << L'\n';
		return success && !active.empty() ? 0 : 1;
	}
	const std::filesystem::path repositoryRoot = argc > 1
		? std::filesystem::path(argv[1])
		: std::filesystem::current_path();

	TestGroundState();
	TestRdfCallAcknowledgements();
	TestSharedTimerCountdowns();
	TestProxyProcesses(repositoryRoot);
	TestWeatherInsetLayout();
	TestInsetSnapFeedback();
	TestInsetSnapGeometry();
	TestRunwayVisibilityRules(repositoryRoot);
	TestZoomDiagnostics();
	for (const std::string& failure : RunPerformanceDiagnosticsTests())
		Expect(false, failure);
	for (const std::string& failure : RunAvisoRasterRendererTests())
		Expect(false, failure);
	for (const std::string& failure : RunAvisoProjectionTests())
		Expect(false, failure);
	TestSharedGroundState();
	TestRapidJsonUtilities();
	TestJsonInputLimitBoundaries();
	TestHoldingPointRemarks();
	TestHoldingPointPreferences(repositoryRoot);
	TestReleasedRemarks();
	TestTagTokens();
	TestVsidBridgeData();
	TestRecentAirports();
	TestAirportPaletteAndEditorInput();
	TestCdmBridgeData();
	TestRimcasRules();
	TestTargetRoleThresholds();
	TestDisplayModeStatusVisibility();
	TestAvisoViewportCenters();
	for (const std::string& failure : RunPinedeProtocolTests())
		Expect(false, failure);
	TestWeatherParsing();
	TestAtisFeed();
	TestRuntimeReleaseLifecycle();
	for (const std::string& failure : RunAvisoRasterPipelineTests())
		Expect(false, failure);
	for (const std::string& failure : RunAvisoOverridesTests(repositoryRoot))
		Expect(false, failure);
	for (const std::string& failure : RunAvisoSharedConfigTests(repositoryRoot))
		Expect(false, failure);
	for (const std::string& failure : RunFileUpdateTests(repositoryRoot))
		Expect(false, failure);
	for (const std::string& failure : RunLayeredConfigTests(repositoryRoot))
		Expect(false, failure);
	for (const std::string& failure : RunSharedRenderingBehaviorTests())
		Expect(false, failure);
	for (const std::string& failure : RunTagColorRuleTests())
		Expect(false, failure);
	for (const std::string& failure : RunStandArrivalTests())
		Expect(false, failure);
	for (const std::string& failure : RunSmartGroundAlertTests(repositoryRoot))
		Expect(false, failure);
	for (const std::string& failure : RunSmartGroundOverlayTests())
		Expect(false, failure);
	for (const std::string& failure : RunSmartGroundTests(repositoryRoot))
		Expect(false, failure);
	for (const std::string& failure : RunSmartGroundLyonTests(repositoryRoot))
		Expect(false, failure);
    for (const std::string& failure : RunSmartGroundRouteEditTests(repositoryRoot))
        Expect(false, failure);
    for (const std::string& failure : RunSmartGroundListTests())
        Expect(false, failure);
    for (const std::string& failure : RunSmartGroundPreviewTests(repositoryRoot))
        Expect(false, failure);
    for (const std::string& failure : RunSmartGroundOriginTests(repositoryRoot))
        Expect(false, failure);
	for (const std::string& failure : RunUpdaterUrlPolicyTests())
		Expect(false, failure);
	for (const auto& failure : RunAuditRegressionTests())
		Expect(false, failure);
	for (const std::string& failure : RunPluginBridgeTests())
		Expect(false, failure);
	TestGeometry();
	TestWebMessageValidation();
	TestControlCenterMessageProtocol();
	TestControlCenterScriptLayout(repositoryRoot);
	TestSharedRenderingProjectIntegration(repositoryRoot);
	for (const std::string& failure : RunConfigurationRegressionTests(repositoryRoot))
		Expect(false, failure);

	if (FailureCount != 0)
	{
		std::cerr << FailureCount << " regression test(s) failed\n";
		return 1;
	}

	std::cout << "All vSMR regression tests passed\n";
	return 0;
}
