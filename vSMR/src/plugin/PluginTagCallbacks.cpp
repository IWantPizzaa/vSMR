#include "platform/windows/PrecompiledHeader.hpp"
#include "plugin/Plugin.hpp"
#include "plugin/Plugin.RuntimeState.hpp"

#include "aircraft/HoldingPoint.hpp"
#include "aircraft/Language.hpp"
#include "aircraft/Released.hpp"
#include "crash/CrashRuntime.hpp"
#include "rdf/RdfOverlay.hpp"
#include "smart_ground/SmartGroundEngine.hpp"
#include "plugin/SmartGroundListLogic.hpp"
#include "integrations/SmartGroundIntegration.hpp"
#include "shared/TextUtils.hpp"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <string>
#include <vector>

namespace
{
	bool ContainsCallsign(
		const std::vector<std::string>& collection,
		const std::string& callsign)
	{
		return std::find(collection.begin(), collection.end(), callsign) != collection.end();
	}
}

void CSMRPlugin::OnGetTagItem(
	CFlightPlan FlightPlan,
	CRadarTarget RadarTarget,
	int ItemCode,
	int TagData,
	char sItemString[16],
	int* pColorCode,
	COLORREF* pRGB,
	double* pFontSize)
{
	VsmrCrashRuntime::RecordEuroScopeCallback("CSMRPlugin::OnGetTagItem");
	(void)TagData;
	(void)pFontSize;
	if (sItemString == nullptr)
		return;
	if (Logger::is_verbose_mode())
		Logger::info(std::string(__FUNCSIG__));
	if (PluginShutdownRequested.load(std::memory_order_relaxed))
	{
		strcpy_s(sItemString, 16, "");
		return;
	}

	if (ItemCode == TAG_ITEM_ROUTE || (ItemCode >= TAG_ITEM_SG_ROUTE && ItemCode <= TAG_ITEM_SG_CONFLICT))
	{
		if (pColorCode != nullptr) *pColorCode = TAG_COLOR_DEFAULT;
		if (!VsmrSmartGroundBridge::IsEnabled())
		{
			strcpy_s(sItemString, 16, "No Data");
			return;
		}
		strcpy_s(sItemString, 16, " ");
		if (!FlightPlan.IsValid()) return;
		const char* raw = FlightPlan.GetCallsign();
		if (raw == nullptr || *raw == '\0') return;
		const std::string callsign = ToUpperAsciiCopy(TrimAsciiWhitespaceCopy(raw));
		using VsmrSmartGroundList::Field;
		static_assert(TAG_ITEM_SG_CONFLICT - TAG_ITEM_SG_ROUTE == static_cast<int>(Field::Conflict));
		const auto field = ItemCode == TAG_ITEM_ROUTE ? Field::Route : static_cast<Field>(ItemCode - TAG_ITEM_SG_ROUTE);
		const auto snapshot = VsmrSmartGround::Service().GetListSnapshot(callsign, static_cast<double>(::GetTickCount64()) / 1000.0);
		const auto text = VsmrSmartGroundList::Cell(snapshot, field);
		strcpy_s(sItemString, 16, text.c_str());
		const bool conflict = field == Field::Conflict && snapshot.collisionAlert;
		if (snapshot.stopOverrun || snapshot.offTrackDeviation || snapshot.instructionsNeedReview || conflict)
		{
			if (pColorCode != nullptr) *pColorCode = TAG_COLOR_RGB_DEFINED;
			if (pRGB != nullptr) *pRGB = snapshot.stopOverrun || (conflict && snapshot.collisionCritical) ? RGB(255, 80, 80) : RGB(255, 215, 0);
		}
		return;
	}

	if (ItemCode == TAG_ITEM_RDF)
	{
		if (pColorCode != nullptr)
			*pColorCode = TAG_COLOR_RGB_DEFINED;
		if (pRGB != nullptr)
			*pRGB = BLINK ? RGB(130, 130, 130) : RGB(255, 255, 0);
		strcpy_s(sItemString, 16, " ");
		if (!FlightPlan.IsValid())
			return;
		const char* rawCallsign = FlightPlan.GetCallsign();
		const std::string callsign = rawCallsign ? rawCallsign : "";
		if (!VsmrRdf::IsCallPending(callsign.c_str()))
			return;
		if (!RadarTarget.IsValid())
			RadarTarget = FlightPlan.GetCorrelatedRadarTarget();
		// A proxy may receive the flight plan before its radar position. Missing
		// data in this view must not acknowledge a call in the other process.
		if (!RadarTarget.IsValid() || !RadarTarget.GetPosition().IsValid()) return;
		if (!VsmrRdf::IsGroundTarget(RadarTarget))
		{
			VsmrRdf::ResetCall(callsign.c_str());
			return;
		}
		strcpy_s(sItemString, 16, "TX");
		return;
	}

	if (ItemCode == TAG_ITEM_LANGUAGE)
	{
		if (pColorCode) *pColorCode = TAG_COLOR_DEFAULT;
		std::string language;
		if (FlightPlan.IsValid()) {
			const char* remarks = FlightPlan.GetFlightPlanData().GetRemarks();
			language = VsmrLanguage::Read(remarks ? remarks : "");
		}
		strcpy_s(sItemString, 16, language.empty() ? "LANG" : language.c_str());
		return;
	}

	if (ItemCode == TAG_ITEM_RELEASED)
	{
		// Same green and red as the RDY cell; REL stays visible in both states.
		bool released = false;
		if (FlightPlan.IsValid())
		{
			const char* rawCallsign = FlightPlan.GetCallsign();
			const char* rawRemarks = FlightPlan.GetFlightPlanData().GetRemarks();
			released = !VsmrReleased::Resolve(
				rawCallsign != nullptr ? rawCallsign : "",
				rawRemarks != nullptr ? rawRemarks : "").empty();
		}
		if (pColorCode != nullptr)
			*pColorCode = TAG_COLOR_RGB_DEFINED;
		if (pRGB != nullptr)
			*pRGB = released ? RGB(0, 181, 27) : RGB(255, 0, 0);
		strcpy_s(sItemString, 16, FlightPlan.IsValid() ? "REL" : "");
		return;
	}

	if (ItemCode == TAG_ITEM_HOLDING_POINT)
	{
		if (pColorCode != nullptr)
			*pColorCode = TAG_COLOR_DEFAULT;
		strcpy_s(sItemString, 16, "");
		if (!FlightPlan.IsValid())
			return;

		const char* rawRemarks = FlightPlan.GetFlightPlanData().GetRemarks();
		const std::string remarks = rawRemarks ? rawRemarks : "";
		const char* rawCallsign = FlightPlan.GetCallsign();
		const std::string callsign = rawCallsign ? rawCallsign : "";
		std::string holdingPoint = VsmrHoldingPoint::Resolve(callsign, remarks);
		if (holdingPoint.empty() && VsmrSmartGroundBridge::IsEnabled() && !callsign.empty())
		{
			const auto suggested = VsmrSmartGround::Service().DepartureHoldingPoint(
				VsmrHoldingPoint::NormalizeCallsign(callsign), static_cast<double>(::GetTickCount64()) / 1000.0);
			// Never expose an oversized graph identifier to EuroScope's 16-byte item.
			if (suggested.size() <= VsmrHoldingPoint::MaximumValueLength)
				holdingPoint = suggested;
		}
		// A single space keeps an empty EuroScope list item clickable without
		// displaying the old "HP" placeholder.
		strcpy_s(sItemString, 16, holdingPoint.empty() ? " " : holdingPoint.c_str());
		return;
	}

	if (ItemCode != TAG_ITEM_DATALINK_STS)
		return;

	if (pColorCode != nullptr)
		*pColorCode = TAG_COLOR_RGB_DEFINED;
	if (pRGB != nullptr)
		*pRGB = RGB(130, 130, 130);
	strcpy_s(sItemString, 16, "-");

	if (!FlightPlan.IsValid())
		return;

	const char* fpCallsign = FlightPlan.GetCallsign();
	if (fpCallsign == nullptr || fpCallsign[0] == '\0')
		return;

	const std::string callsign = fpCallsign;
	bool isDemanding = false;
	bool isStandby = false;
	bool hasMessage = false;
	bool isWilco = false;
	bool isMessageSent = false;
	{
		std::lock_guard<std::mutex> guard(DatalinkStateMutex);
		isDemanding = ContainsCallsign(AircraftDemandingClearance, callsign);
		isStandby = ContainsCallsign(AircraftStandby, callsign);
		hasMessage = ContainsCallsign(AircraftMessage, callsign);
		isWilco = ContainsCallsign(AircraftWilco, callsign);
		isMessageSent = ContainsCallsign(AircraftMessageSent, callsign);
	}
	if (GetConnectionType() == CONNECTION_TYPE_VIA_PROXY) {
		const auto flags = ProxyDatalink.Flags(callsign);
		isDemanding = (flags & 1U) != 0; isStandby = (flags & 2U) != 0;
		hasMessage = (flags & 4U) != 0; isWilco = (flags & 8U) != 0; isMessageSent = (flags & 16U) != 0;
	}

	if (isDemanding)
	{
		if (!BLINK && pRGB != nullptr)
			*pRGB = RGB(255, 255, 0);
		strcpy_s(sItemString, 16, isStandby ? "S" : "R");
		return;
	}
	if (hasMessage)
	{
		if (!BLINK && pRGB != nullptr)
			*pRGB = RGB(255, 255, 0);
		strcpy_s(sItemString, 16, "T");
		return;
	}
	if (isWilco)
	{
		if (pRGB != nullptr)
			*pRGB = RGB(0, 176, 0);
		strcpy_s(sItemString, 16, "V");
		return;
	}
	if (isMessageSent)
	{
		if (pRGB != nullptr)
			*pRGB = RGB(255, 255, 0);
		strcpy_s(sItemString, 16, "V");
	}
}
