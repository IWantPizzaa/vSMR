#include "platform/windows/PrecompiledHeader.hpp"
#include "plugin/Plugin.hpp"
#include "plugin/Plugin.RuntimeState.hpp"

#include "aircraft/GroundState.hpp"
#include "aircraft/HoldingPoint.hpp"
#include "aircraft/Released.hpp"
#include "crash/CrashReporter.hpp"
#include "crash/CrashRuntime.hpp"
#include "integrations/PluginBridgeClient.hpp"
#include "integrations/SmartGroundIntegration.hpp"
#include "plugin/PluginCommandHandler.hpp"
#include "radar/RadarScreen.Registry.hpp"
#include "radar/InsetHostPolicy.hpp"
#include "rdf/RdfOverlay.hpp"
#include "shared/TextUtils.hpp"

#include <atomic>
#include <memory>
#include <string>

void CSMRPlugin::OnRadarTargetPositionUpdate(CRadarTarget target)
{
	VsmrCrashRuntime::RecordEuroScopeCallback("CSMRPlugin::OnRadarTargetPositionUpdate");
	if (PluginShutdownRequested.load(std::memory_order_relaxed)) return;
	// Gate-arrival detection remains independent of the optional Smart Ground
	// observer. Both consume fresh SDK reports without moving displayed targets.
	if (ResetStatusAtStand && target.IsValid())
	{
		try
		{
			const char* rawCallsign = target.GetCallsign();
			const auto callsign = VsmrPluginBridge::NormalizeCallsign(rawCallsign ? rawCallsign : "");
			if (!callsign.empty()) StandPositionReports[callsign] = ++StandReportSerial;
		}
		catch (...) { Logger::info("Stand position report could not be recorded"); }
	}
	if (!VsmrSmartGroundBridge::IsEnabled()) return;
	VsmrSmartGroundBridge::Observe(target);
	FlightDataRefreshPending.store(true, std::memory_order_release);
}

bool CSMRPlugin::OnCompileCommand(const char * sCommandLine) {
	VsmrCrashRuntime::RecordEuroScopeCallback("CSMRPlugin::OnCompileCommand");
	AFX_MANAGE_STATE(AfxGetStaticModuleState());
	if (PluginShutdownRequested.load(std::memory_order_relaxed))
		return false;
	return VsmrPluginCommandHandler::Handle(
		*this,
		sCommandLine,
		RadarScreensOpened);
}


void CSMRPlugin::OnFunctionCall(
	int FunctionId,
	const char* sItemString,
	POINT Pt,
	RECT Area)
{
	VsmrCrashRuntime::RecordEuroScopeCallback("CSMRPlugin::OnFunctionCall");
	if (Logger::is_verbose_mode())
		Logger::info(std::string(__FUNCSIG__));
	if (PluginShutdownRequested.load(std::memory_order_relaxed))
		return;

	if (FunctionId == TAG_FUNC_RDF_RESET)
	{
		const CFlightPlan flightPlan = FlightPlanSelectASEL();
		if (flightPlan.IsValid())
		{
			VsmrRdf::ResetCall(flightPlan.GetCallsign());
			FlightDataRefreshPending.store(true, std::memory_order_release);
		}
		return;
	}
	if (HandleLanguageFunctionCall(FunctionId, sItemString, Area)) return;
	if (HandleReleasedFunctionCall(FunctionId, Pt, Area)) return;
	if (HandleHoldingPointFunctionCall(FunctionId, sItemString, Area))
		return;
	if (VsmrSmartGroundList::Actions::Owns(FunctionId)) {
		for (auto* radar : RadarScreensOpened)
			if (radar && !radar->IsShutdownRequested() && radar->HandleSmartGroundFunction(FunctionId, sItemString, Pt, Area)) break;
		return;
	}
	HandleDatalinkFunctionCall(FunctionId, sItemString, Area);
}

void CSMRPlugin::OnFlightPlanDisconnect(CFlightPlan FlightPlan)
{
	VsmrCrashRuntime::RecordEuroScopeCallback("CSMRPlugin::OnFlightPlanDisconnect");
	Logger::info(std::string(__FUNCSIG__));
	if (PluginShutdownRequested.load(std::memory_order_relaxed))
		return;

	if (!FlightPlan.IsValid())
		return;

	const char* callsign = FlightPlan.GetCallsign();
	if (callsign == nullptr || callsign[0] == '\0')
		return;
	const std::string normalizedCallsign = ToUpperAsciiCopy(TrimAsciiWhitespaceCopy(callsign));
	if (normalizedCallsign.empty())
		return;
	VsmrGroundState::ForgetAircraft(normalizedCallsign.c_str());
	StandArrivals.Forget(normalizedCallsign);
	StandPositionReports.erase(normalizedCallsign);
	VsmrRdf::ForgetAircraft(normalizedCallsign.c_str());
	VsmrHoldingPoint::ForgetPending(normalizedCallsign);
	VsmrReleased::ForgetPending(normalizedCallsign);
	VsmrPluginBridge::ForgetAircraft(normalizedCallsign);
	VsmrSmartGroundBridge::Forget(normalizedCallsign);
	for (auto* radar : RadarScreensOpened)
		if (radar && !radar->IsShutdownRequested()) radar->ForgetSmartGroundMenu(normalizedCallsign);

	ForgetDatalinkFlightPlan(normalizedCallsign);
}

void CSMRPlugin::OnFlightPlanControllerAssignedDataUpdate(CFlightPlan FlightPlan, int DataType)
{
	VsmrCrashRuntime::RecordEuroScopeCallback("CSMRPlugin::OnFlightPlanControllerAssignedDataUpdate");
	// The ground states EuroScope has no status for travel in the assigned speed,
	// so a speed update has to repaint the tags just like a scratchpad update, and
	// a status another controller changes decides whether that value still holds.
	if ((DataType != CTR_DATA_TYPE_SCRATCH_PAD_STRING &&
		DataType != CTR_DATA_TYPE_SPEED &&
		DataType != CTR_DATA_TYPE_GROUND_STATE) ||
		PluginShutdownRequested.load(std::memory_order_relaxed))
	{
		return;
	}
	// Recording the callsign here covers aircraft no radar screen is showing, so
	// the cleanup in OnTimer still reaches them.
	if (DataType == CTR_DATA_TYPE_SPEED &&
		FlightPlan.IsValid() &&
		VsmrGroundStateSync::IsReservedAssignedSpeed(FlightPlan.GetControllerAssignedData().GetAssignedSpeed()))
	{
		VsmrGroundState::ObserveSharedState(FlightPlan.GetCallsign());
	}
	// EuroScope may dispatch synchronized scratchpad updates in bursts and may
	// invoke this callback while it still owns internal flight-plan state. Never
	// enter radar rendering from here. The normal UI timer consumes this flag and
	// coalesces any number of updates into one refresh for each open screen.
	FlightDataRefreshPending.store(true, std::memory_order_release);
}

void CSMRPlugin::OnFlightPlanFlightPlanDataUpdate(CFlightPlan FlightPlan)
{
	VsmrCrashRuntime::RecordEuroScopeCallback("CSMRPlugin::OnFlightPlanFlightPlanDataUpdate");
	if (PluginShutdownRequested.load(std::memory_order_relaxed))
		return;

	if (FlightPlan.IsValid())
	{
		const char* callsign = FlightPlan.GetCallsign();
		VsmrPluginBridge::ObserveAircraft(callsign != nullptr ? callsign : "");
		const char* remarks = FlightPlan.GetFlightPlanData().GetRemarks();
        const auto holdingPoint = VsmrHoldingPoint::Resolve(
			callsign != nullptr ? callsign : "",
			remarks != nullptr ? remarks : "");
        VsmrSmartGroundBridge::UpdateHoldingPoint(callsign != nullptr ? callsign : "", holdingPoint);
		(void)VsmrReleased::Resolve(
			callsign != nullptr ? callsign : "",
			remarks != nullptr ? remarks : "");
	}

	// Flight-plan amendments are synchronized between controllers. Defer the
	// visual refresh to the timer so a burst of server updates never re-enters
	// radar rendering from inside EuroScope's flight-plan callback.
	FlightDataRefreshPending.store(true, std::memory_order_release);
}

CRadarScreen * CSMRPlugin::OnRadarScreenCreated(const char * sDisplayName, bool NeedRadarContent, bool GeoReferenced, bool CanBeSaved, bool CanBeCreated)
{
	VsmrCrashRuntime::RecordEuroScopeCallback("CSMRPlugin::OnRadarScreenCreated");
	(void)CanBeSaved;
	(void)CanBeCreated;
	Logger::info(std::string(__FUNCSIG__));
	if (PluginShutdownRequested.load(std::memory_order_relaxed))
		return NULL;

	const auto screenRole = VsmrRadar::ResolveScreenRole(sDisplayName, GeoReferenced);
	Logger::info("Radar screen requested display=" + std::string(sDisplayName != nullptr ? sDisplayName : "<null>") +
		" native_radar=" + std::to_string(NeedRadarContent) + " geo=" + std::to_string(GeoReferenced) +
		" role=" + std::to_string(static_cast<int>(screenRole)));
	if (screenRole != VsmrRadar::ScreenRole::Unsupported)
	{
		try
		{
			// Keep ownership local until the screen is published in the registry.
			// This also tears down a partially registered screen if allocation fails.
			std::unique_ptr<CSMRRadar> radar = std::make_unique<CSMRRadar>(
				screenRole == VsmrRadar::ScreenRole::CoFranceInsets, NeedRadarContent);
			RadarScreensOpened.push_back(radar.get());
			return radar.release();
		}
		catch (...)
		{
			// Never let construction or registry allocation unwind into EuroScope.
			VsmrCrashReporter::RecordState("radar creation", "failed");
			return NULL;
		}
	}

	return NULL;
}
