#include "platform/windows/PrecompiledHeader.hpp"
#include "shared/JsonDocument.hpp"
#include "plugin/Plugin.hpp"
#include "plugin/Plugin.RuntimeState.hpp"

#include "aircraft/GroundState.hpp"
#include "aircraft/HoldingPoint.hpp"
#include "aircraft/Language.hpp"
#include "integrations/SmartGroundIntegration.hpp"
#include "integrations/VsidBridgeClient.hpp"
#include "smart_ground/SmartGroundEngine.hpp"
#include "aircraft/Released.hpp"
#include "integrations/CdmBridgeClient.hpp"
#include "radar/RadarScreen.Registry.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "rapidjson/document.h"

namespace
{
	std::mutex SharedGroundStateMutex;
	std::set<std::string> SharedGroundStateCallsigns;
	// A shared state and the EuroScope status it is written with travel as two
	// separate updates, so the moment between them must not read as a foreign
	// status change on a client that received only one of them.
	constexpr auto SharedStatusMismatchGrace = std::chrono::seconds(5);
	std::map<std::string, std::chrono::steady_clock::time_point> SharedGroundStateMismatches;
	std::mutex HoldingPointEditMutex;
	struct HoldingPointEdit
	{
		std::string callsign, airport, runway, value;
		bool smartGround = false;
	};
	HoldingPointEdit PendingHoldingPoint;
	using HoldingPointRunways = std::map<std::string, VsmrHoldingPoint::RunwayCatalog>;
	std::mutex HoldingPointCatalogMutex;
	std::map<std::string, HoldingPointRunways> HoldingPointCatalog;

	std::string NormalizeSharedStateCallsign(const char* callsign)
	{
		std::string normalized = callsign != nullptr ? callsign : "";
		normalized.erase(
			std::remove_if(normalized.begin(), normalized.end(), [](unsigned char c) { return std::isspace(c) != 0; }),
			normalized.end());
		std::transform(normalized.begin(), normalized.end(), normalized.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
		return normalized;
	}

	std::string RunwayKey(const std::string& value)
	{
		const auto runway = VsmrHoldingPoint::NormalizeRunway(value);
		// Preserve nonstandard identifiers in custom manual catalogs.
		return runway.empty() ? VsmrHoldingPoint::CompactIdentifier(value) : runway;
	}

	HoldingPointEdit CurrentHoldingPoint(const CFlightPlan& flightPlan, const std::string& callsign)
	{
		HoldingPointEdit edit;
		edit.callsign = callsign;
		const auto data = flightPlan.GetFlightPlanData();
		const auto origin = data.GetOrigin();
		edit.airport = VsmrHoldingPoint::CompactIdentifier(origin ? origin : "");
		const auto runway = data.GetDepartureRwy();
		edit.runway = RunwayKey(runway ? runway : "");
		const auto remarks = data.GetRemarks();
		edit.value = VsmrHoldingPoint::Resolve(callsign, remarks ? remarks : "");
		edit.smartGround = VsmrSmartGroundBridge::IsActive(edit.airport) && VsmrSmartGroundBridge::IsEnabled();
		if (edit.smartGround)
		{
			// Follow the same departure-runway precedence as the route planner.
			VsmrVsid::AircraftData vsid;
			if (VsmrVsid::TryGetAircraftData(callsign, vsid))
			{
				const auto overrideRunway = VsmrHoldingPoint::NormalizeRunway(vsid.runway);
				if (!overrideRunway.empty()) edit.runway = overrideRunway;
			}
		}
		return edit;
	}

	void LoadHoldingPointCatalog(const std::filesystem::path& path)
	{
		std::ifstream input(path, std::ios::binary);
		if (!input.is_open())
		{
			Logger::info("Holding-point catalog not found: " + path.u8string());
			return;
		}

		std::stringstream buffer;
		buffer << input.rdbuf();
		const std::string json = buffer.str();
		rapidjson::Document document;
		if (VsmrJson::ParseDocument(document, json).HasParseError() || !document.IsObject())
		{
			Logger::info("Holding-point catalog is invalid: " + path.u8string());
			return;
		}

		std::map<std::string, HoldingPointRunways> loaded;
		for (auto airport = document.MemberBegin(); airport != document.MemberEnd(); ++airport)
		{
			if (!airport->name.IsString() || !airport->value.IsObject())
				continue;
			const std::string airportKey = VsmrHoldingPoint::CompactIdentifier(airport->name.GetString());
			if (airportKey.empty())
				continue;

			HoldingPointRunways runways;
			for (auto runway = airport->value.MemberBegin(); runway != airport->value.MemberEnd(); ++runway)
			{
				if (!runway->name.IsString() || !runway->value.IsArray())
					continue;
				const std::string runwayKey = RunwayKey(runway->name.GetString());
				if (runwayKey.empty())
					continue;

				VsmrHoldingPoint::RunwayCatalog catalog;
				auto& points = catalog.points;
				for (rapidjson::SizeType index = 0; index < runway->value.Size(); ++index)
				{
					const rapidjson::Value& entry = runway->value[index];
					if (!entry.IsString())
						continue;
					std::string point;
					if (VsmrHoldingPoint::Normalize(entry.GetString(), point) &&
						!point.empty() &&
						std::find(points.begin(), points.end(), point) == points.end())
					{
						points.push_back(std::move(point));
					}
				}
				if (!points.empty())
				{
					catalog.ReadPreferences(airport->value, runwayKey);
					runways.emplace(runwayKey, std::move(catalog));
				}
			}
			if (!runways.empty())
				loaded.emplace(airportKey, std::move(runways));
		}

		{
			std::lock_guard<std::mutex> guard(HoldingPointCatalogMutex);
			HoldingPointCatalog = std::move(loaded);
		}
		Logger::info("Loaded holding-point catalog: " + path.u8string());
	}

	std::vector<std::string> CatalogPoints(const std::string& airport, const std::string& runway)
	{
		std::lock_guard<std::mutex> guard(HoldingPointCatalogMutex);
		const auto airportIt = HoldingPointCatalog.find(airport);
		if (airportIt == HoldingPointCatalog.end())
			return {};
		const auto runwayIt = airportIt->second.find(runway);
		return runwayIt != airportIt->second.end() ? runwayIt->second.points : std::vector<std::string>();
	}
}

std::string VsmrHoldingPoint::SmartGroundPreference(const std::string& airport, const std::string& runway, char wake)
{
	const auto airportKey = CompactIdentifier(airport);
	const auto runwayKey = NormalizeRunway(runway);
	if (airportKey.empty() || runwayKey.empty()) return {};
	std::lock_guard<std::mutex> guard(HoldingPointCatalogMutex);
	const auto airportIt = HoldingPointCatalog.find(airportKey);
	if (airportIt == HoldingPointCatalog.end())
		return {};
	const auto runwayIt = airportIt->second.find(runwayKey);
	return runwayIt != airportIt->second.end() ? runwayIt->second.Preferred(wake) : std::string();
}

void VsmrGroundState::ObserveSharedState(const char* callsign)
{
	const std::string normalized = NormalizeSharedStateCallsign(callsign);
	if (normalized.empty())
		return;
	std::lock_guard<std::mutex> guard(SharedGroundStateMutex);
	SharedGroundStateCallsigns.insert(normalized);
}

void VsmrGroundState::ForgetAircraft(const char* callsign)
{
	const std::string normalized = NormalizeSharedStateCallsign(callsign);
	if (normalized.empty())
		return;
	std::lock_guard<std::mutex> guard(SharedGroundStateMutex);
	SharedGroundStateCallsigns.erase(normalized);
	SharedGroundStateMismatches.erase(normalized);
}

void VsmrGroundState::ForgetAllAircraft()
{
	std::lock_guard<std::mutex> guard(SharedGroundStateMutex);
	SharedGroundStateCallsigns.clear();
	SharedGroundStateMismatches.clear();
}

std::vector<std::string> VsmrGroundState::SharedStateCallsigns()
{
	std::lock_guard<std::mutex> guard(SharedGroundStateMutex);
	return std::vector<std::string>(SharedGroundStateCallsigns.begin(), SharedGroundStateCallsigns.end());
}

bool VsmrGroundState::HasSettledStatusMismatch(const char* callsign, bool mismatched)
{
	const std::string normalized = NormalizeSharedStateCallsign(callsign);
	if (normalized.empty())
		return false;

	std::lock_guard<std::mutex> guard(SharedGroundStateMutex);
	if (!mismatched)
	{
		SharedGroundStateMismatches.erase(normalized);
		return false;
	}

	const auto now = std::chrono::steady_clock::now();
	const auto mismatch = SharedGroundStateMismatches.find(normalized);
	if (mismatch == SharedGroundStateMismatches.end())
	{
		SharedGroundStateMismatches.emplace(normalized, now);
		return false;
	}
	return now - mismatch->second >= SharedStatusMismatchGrace;
}


void CSMRPlugin::LoadHoldingPointCatalog(const std::string& path)
{
	::LoadHoldingPointCatalog(std::filesystem::u8path(path));
}

bool CSMRPlugin::HandleHoldingPointFunctionCall(
	int FunctionId,
	const char* sItemString,
	RECT Area)
{
	// ----- Handling holding point actions -----
	auto applyHoldingPoint = [&](const HoldingPointEdit& edit, const std::string& input) -> bool
	{
		const auto& callsign = edit.callsign;
		std::string holdingPoint;
		std::string error;
		if (!VsmrHoldingPoint::Normalize(input, holdingPoint, &error))
		{
			// A spaced alias such as "HP T09" can only be written as a single,
			// unambiguous catalog token. Unknown custom values still need to
			// pass normal flight-plan remarks validation.
			holdingPoint = edit.smartGround
				? VsmrHoldingPoint::MatchPoint(CatalogPoints(edit.airport, edit.runway), input) : std::string{};
			if (holdingPoint.empty())
			{
				DisplayUserMessage("vSMR", "Holding Point", error.c_str(), true, true, false, false, false);
				return false;
			}
		}

		CFlightPlan flightPlan = FlightPlanSelect(callsign.c_str());
		if (!flightPlan.IsValid())
		{
			DisplayUserMessage("vSMR", "Holding Point", "The selected flight plan is no longer available.", true, true, false, false, false);
			return false;
		}
		const auto current = CurrentHoldingPoint(flightPlan, callsign);
		if (current.airport != edit.airport || current.runway != edit.runway || current.value != edit.value)
		{
			DisplayUserMessage("vSMR", "Holding Point", "Departure or holding point changed. Reopen the menu.", true, true, false, false, false);
			return false;
		}

		CFlightPlanData flightPlanData = flightPlan.GetFlightPlanData();
		const char* rawRemarks = flightPlanData.GetRemarks();
		const std::string currentRemarks = rawRemarks != nullptr ? rawRemarks : "";
		const std::string updatedRemarks = VsmrHoldingPoint::Write(currentRemarks, holdingPoint);
		if (updatedRemarks != currentRemarks &&
			(!flightPlanData.SetRemarks(updatedRemarks.c_str()) || !flightPlanData.AmendFlightPlan()))
		{
			DisplayUserMessage(
				"vSMR",
				"Holding Point",
				"EuroScope rejected the flight plan remarks update. Shorten the remarks or check that you can amend this flight plan.",
				true, true, false, false, false);
			return false;
		}
		VsmrHoldingPoint::RememberPending(callsign, holdingPoint);
		VsmrSmartGroundBridge::UpdateHoldingPoint(callsign, holdingPoint);

		for (CSMRRadar* radar : RadarScreensOpened)
		{
			if (radar != nullptr && !radar->IsShutdownRequested())
				radar->RequestRefresh();
		}
		return true;
	};

	if (FunctionId == TAG_FUNC_HOLDING_POINT_EDIT)
	{
		CFlightPlan flightPlan = FlightPlanSelectASEL();
		if (!flightPlan.IsValid())
		{
			DisplayUserMessage("vSMR", "Holding Point", "Select a correlated aircraft first.", true, true, false, false, false);
			return true;
		}

		const char* rawCallsign = flightPlan.GetCallsign();
		const std::string callsign = rawCallsign ? rawCallsign : "";
		if (callsign.empty())
			return true;
		// Apply on the initial HP click, including when the popup is cancelled.
		// Do not turn an already airborne aircraft back into a taxiing departure.
		const auto target = flightPlan.GetCorrelatedRadarTarget();
		const bool airborne = target.IsValid() && target.GetPosition().IsValid() &&
			VsmrTargetRoleLogic::IsAirborneForTagRole(false, target.GetPosition().GetReportedGS());
		if (!airborne)
		{
			auto assignedData = flightPlan.GetControllerAssignedData();
			if (VsmrGroundStateSync::SetTaxiForHoldingPoint(assignedData))
			{
				VsmrGroundState::ForgetAircraft(callsign.c_str());
				for (CSMRRadar* radar : RadarScreensOpened)
					if (radar != nullptr && !radar->IsShutdownRequested()) radar->RequestRefresh();
			}
			else
				DisplayUserMessage("vSMR", "Holding Point", "EuroScope could not apply Taxi or restore the scratchpad. Check aircraft ownership and scratchpad.", true, true, false, false, false);
		}
		const auto edit = CurrentHoldingPoint(flightPlan, callsign);
		{
			std::lock_guard<std::mutex> guard(HoldingPointEditMutex);
			PendingHoldingPoint = edit;
		}
		const auto catalog = CatalogPoints(edit.airport, edit.runway);
		const auto key = VsmrHoldingPoint::NormalizeCallsign(callsign);
		std::vector<std::string> compatible, ppr;
		const bool hasContext = edit.smartGround &&
			VsmrSmartGround::Service().CompatibleHoldingPoints(key, edit.runway, compatible, &ppr);
		const auto options = VsmrHoldingPoint::MenuOptions(catalog, compatible, ppr, hasContext, edit.value);
		std::string automatic;
		if (hasContext && edit.value.empty())
		{
			const auto resolved = VsmrSmartGround::Service().DepartureHoldingPoint(key, ::GetTickCount64() / 1000.0);
			automatic = VsmrHoldingPoint::MatchPoint(compatible, resolved);
			if (!VsmrHoldingPoint::MatchPoint(ppr, automatic).empty()) automatic.clear();
		}
		const std::string title = edit.runway.empty() ? "Holding point" : "Holding point RWY " + edit.runway;
		OpenPopupList(Area, title.c_str(), hasContext ? 2 : 1);
		AddPopupListElement("[...]", "", TAG_FUNC_HOLDING_POINT_MANUAL, false);
		AddPopupListElement(hasContext ? "Auto" : "None", automatic.c_str(), TAG_FUNC_HOLDING_POINT_CLEAR, edit.value.empty());
		for (const auto& option : options)
			AddPopupListElement(option.point.c_str(), option.manualOnly ? "Manual only" : option.ppr ? "PPR" : "",
				TAG_FUNC_HOLDING_POINT_SELECT, option.selected);
		return true;
	}

	if (FunctionId == TAG_FUNC_HOLDING_POINT_MANUAL)
	{
		std::string callsign;
		{
			std::lock_guard<std::mutex> guard(HoldingPointEditMutex);
			callsign = PendingHoldingPoint.callsign;
		}
		if (callsign.empty())
			return true;
		CFlightPlan flightPlan = FlightPlanSelect(callsign.c_str());
		if (!flightPlan.IsValid())
			return true;
		const char* rawRemarks = flightPlan.GetFlightPlanData().GetRemarks();
		const std::string holdingPoint = VsmrHoldingPoint::Resolve(
			callsign,
			rawRemarks != nullptr ? rawRemarks : "");
		OpenPopupEdit(Area, TAG_FUNC_HOLDING_POINT_COMMIT, holdingPoint.c_str());
		return true;
	}

	if (FunctionId == TAG_FUNC_HOLDING_POINT_SELECT ||
		FunctionId == TAG_FUNC_HOLDING_POINT_CLEAR ||
		FunctionId == TAG_FUNC_HOLDING_POINT_COMMIT)
	{
		HoldingPointEdit edit;
		{
			std::lock_guard<std::mutex> guard(HoldingPointEditMutex);
			edit = std::exchange(PendingHoldingPoint, HoldingPointEdit{});
		}
		if (edit.callsign.empty() || (FunctionId != TAG_FUNC_HOLDING_POINT_CLEAR && sItemString == nullptr))
			return true;
		(void)applyHoldingPoint(edit, FunctionId == TAG_FUNC_HOLDING_POINT_CLEAR ? "" : sItemString);
		return true;
	}


	return false;
}

// Both the native list item and the rendered tag dispatch this same menu.
bool CSMRPlugin::HandleLanguageFunctionCall(int functionId, const char* itemString, RECT area)
{
	static std::string pendingCallsign;
	if (functionId == TAG_FUNC_LANGUAGE_EDIT)
	{
		const auto fp = FlightPlanSelectASEL();
		if (!fp.IsValid()) return true;
		pendingCallsign = fp.GetCallsign();
		const char* raw = fp.GetFlightPlanData().GetRemarks();
		const auto language = VsmrLanguage::Read(raw ? raw : "");
		OpenPopupList(area, "Language", 1);
		AddPopupListElement("/FR", "", TAG_FUNC_LANGUAGE_SELECT, language == "/FR");
		AddPopupListElement("/EN", "", TAG_FUNC_LANGUAGE_SELECT, language == "/EN");
		AddPopupListElement("Clear", "", TAG_FUNC_LANGUAGE_SELECT, language.empty());
		return true;
	}
	if (functionId != TAG_FUNC_LANGUAGE_SELECT) return false;
	const std::string choice = itemString ? itemString : "";
	if (choice != "/FR" && choice != "/EN" && choice != "Clear") return true;
	const auto fp = FlightPlanSelect(pendingCallsign.c_str());
	pendingCallsign.clear();
	if (!fp.IsValid()) return true;
	auto data = fp.GetFlightPlanData();
	const char* raw = data.GetRemarks();
	const auto remarks = VsmrLanguage::Write(raw ? raw : "", choice == "Clear" ? "" : choice);
	if (!data.SetRemarks(remarks.c_str()) || !data.AmendFlightPlan())
		DisplayUserMessage("vSMR", "Language", "EuroScope rejected the language update in flight plan remarks.", true, true, true, false, false);
	for (auto* radar : RadarScreensOpened) if (radar && !radar->IsShutdownRequested()) radar->RequestRefresh();
	return true;
}

// Both the native list item and the rendered tag dispatch this same toggle.
bool CSMRPlugin::HandleReleasedFunctionCall(int functionId, POINT point, RECT area)
{
	if (functionId != TAG_FUNC_RELEASED_TOGGLE)
		return false;

	auto showError = [this](const char* message)
	{
		DisplayUserMessage("vSMR", "Released", message, true, true, false, false, false);
	};
	CFlightPlan flightPlan = FlightPlanSelectASEL();
	if (!flightPlan.IsValid())
	{
		showError("Select a correlated aircraft first.");
		return true;
	}
	const char* rawCallsign = flightPlan.GetCallsign();
	const std::string callsign = rawCallsign != nullptr ? rawCallsign : "";
	if (callsign.empty())
		return true;

	const char* rawRemarks = flightPlan.GetFlightPlanData().GetRemarks();
	const bool released = !VsmrReleased::Resolve(callsign, rawRemarks != nullptr ? rawRemarks : "").empty();
	VsmrCdm::AircraftData cdmData;
	const bool hasAsrt = VsmrCdm::TryGetAircraftData(callsign, cdmData) && VsmrCdm::IsReadyStartup(&cdmData);
	const VsmrReleased::ToggleAction action = VsmrReleased::DecideToggle(released, hasAsrt);

	std::string releaseTime;
	if (action != VsmrReleased::ToggleAction::Unrelease)
	{
		const std::time_t now = std::time(nullptr);
		std::tm utc{};
		if (gmtime_s(&utc, &now) == 0)
			releaseTime = VsmrReleased::FormatReleaseTime(utc);
		if (releaseTime.empty())
		{
			showError("The UTC release time is not available.");
			return true;
		}
	}

	if (action == VsmrReleased::ToggleAction::ReadyThenRelease)
	{
		// Same call as the RDY cell: CDM's own toggle keeps its permissions and state authoritative.
		const auto screen = std::find_if(RadarScreensOpened.begin(), RadarScreensOpened.end(),
			[](CSMRRadar* radar) { return radar != nullptr && !radar->IsShutdownRequested(); });
		if (screen == RadarScreensOpened.end())
		{
			showError("Open a vSMR screen so CDM can set the ASRT before the release.");
			return true;
		}
		(*screen)->StartTagFunction(
			callsign.c_str(),
			VsmrCdm::PluginName,
			VsmrCdm::ReadyStartupTagItemCode,
			"RDY",
			VsmrCdm::PluginName,
			VsmrCdm::ToggleReadyStartupFunctionId,
			point,
			area);
	}

	// Read the remarks again: the CDM call may have amended the flight plan.
	flightPlan = FlightPlanSelect(callsign.c_str());
	if (!flightPlan.IsValid())
	{
		showError("The selected flight plan is no longer available.");
		return true;
	}
	CFlightPlanData flightPlanData = flightPlan.GetFlightPlanData();
	rawRemarks = flightPlanData.GetRemarks();
	const std::string currentRemarks = rawRemarks != nullptr ? rawRemarks : "";
	const std::string updatedRemarks = VsmrReleased::Write(currentRemarks, releaseTime);
	if (updatedRemarks != currentRemarks &&
		(!flightPlanData.SetRemarks(updatedRemarks.c_str()) || !flightPlanData.AmendFlightPlan()))
	{
		showError("EuroScope rejected the flight plan remarks update. Shorten the remarks or check that you can amend this flight plan.");
		return true;
	}
	VsmrReleased::RememberPending(callsign, releaseTime);

	for (CSMRRadar* radar : RadarScreensOpened)
	{
		if (radar != nullptr && !radar->IsShutdownRequested())
			radar->RequestRefresh();
	}
	return true;
}
