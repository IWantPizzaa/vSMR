#include "platform/windows/PrecompiledHeader.hpp"
#include "plugin/Plugin.hpp"
#include "plugin/Plugin.RuntimeState.hpp"
#include "plugin/SmartGroundTaxiText.hpp"
#include "plugin/PluginDatalink.Internal.hpp"
#include "platform/windows/EuroScopeCommandLine.hpp"
#include <fstream>
#include "radar/RadarScreen.Registry.hpp"
#include "smart_ground/SmartGroundEngine.hpp"
#include "integrations/SmartGroundIntegration.hpp"
#include "shared/TextUtils.hpp"

namespace
{
    double RouteNow() { return static_cast<double>(::GetTickCount64()) / 1000.0; }
}

bool CSMRRadar::OpenSmartGroundAircraftMenu(const std::string& callsign, POINT, RECT area)
{
    using namespace VsmrSmartGroundList;
    if (!VsmrSmartGroundBridge::IsEnabled() || getActiveAirport() != "LFPG") return false;
    const auto snapshot = VsmrSmartGround::Service().GetListSnapshot(callsign, RouteNow());
    if (snapshot.callsign.empty()) return false;
    auto* plugin = GetPlugIn();
    const auto flight = plugin->FlightPlanSelect(callsign.c_str());
    if (!flight.IsValid()) return false;
    const auto origin = flight.GetFlightPlanData().GetOrigin();
    const auto items = AircraftMenu(snapshot, origin && strcmp(origin, "LFPG") == 0);
    if (items.size() == 1) return false;

    SmartGroundRouteActions.Clear();
    const auto title = callsign + " - " + RouteStatus(snapshot);
    plugin->OpenPopupList(area, title.c_str(), 1);
    for (const auto& item : items) {
        const int id = SmartGroundRouteActions.Add(callsign, item.action, {}, snapshot.routeRevision);
        plugin->AddPopupListElement(item.label.c_str(), "", id, false, EuroScopePlugIn::POPUP_ELEMENT_NO_CHECKBOX);
    }
    return true;
}

bool CSMRRadar::HandleSmartGroundFunction(int functionId, const char* itemString, POINT pt, RECT area)
{
    using namespace VsmrSmartGroundList;
    PendingAction pending;
    if (!Actions::Owns(functionId) || !SmartGroundRouteActions.Take(functionId, pending)) return false;
    auto* plugin = GetPlugIn();
    const auto flight = plugin->FlightPlanSelect(pending.callsign.c_str());
    if (!flight.IsValid()) return true;
    if (pending.action == Action::Handoff) {
        plugin->SetASELAircraft(flight);
        StartTagFunction(pending.callsign.c_str(), nullptr, EuroScopePlugIn::TAG_ITEM_TYPE_CALLSIGN,
            pending.callsign.c_str(), nullptr, EuroScopePlugIn::TAG_ITEM_FUNCTION_HANDOFF_POPUP_MENU, pt, area);
        return true;
    }
    if (!VsmrSmartGroundBridge::IsEnabled() || getActiveAirport() != "LFPG") return true;
    if (pending.action == Action::HoldingPoint) {
        plugin->SetASELAircraft(flight);
        plugin->OnFunctionCall(TAG_FUNC_HOLDING_POINT_EDIT, "", pt, area);
        return true;
    }
    auto& engine = VsmrSmartGround::Service();
    const auto snapshot = engine.GetListSnapshot(pending.callsign, RouteNow());
    if (!pending.IsCurrent(snapshot)) {
        plugin->DisplayUserMessage("vSMR", "Route", "Route changed. Reopen the menu before editing.", true, true, false, false, false);
        return true;
    }
    std::string error;
    bool success = false;
    switch (pending.action) {
    case Action::Edit:
    case Action::Stop: {
        const bool route = pending.action == Action::Edit;
        const auto value = route ? snapshot.taxiwayRoute : std::string(NextStop(snapshot));
        const int id = SmartGroundRouteActions.Add(pending.callsign, route ? Action::Commit : Action::StopCommit,
            value, pending.revision);
        plugin->OpenPopupEdit(area, id, value.c_str());
        return true;
    }
    case Action::Commit:
    case Action::StopCommit: {
        if (!itemString) return true;
        const auto value = ToUpperAsciiCopy(TrimAsciiWhitespaceCopy(itemString));
        if (value.empty() || (value == pending.value && !snapshot.instructionsNeedReview)) return true;
        success = pending.action == Action::Commit
            ? engine.SetTaxiwayRoute(pending.callsign, value, error)
            : engine.SetProgressiveStop(pending.callsign, value, error);
        break;
    }
    case Action::TaxiText: {
        const auto path = ResolveAliasFilePath(plugin);
        std::error_code ec;
        const auto size = std::filesystem::file_size(path, ec);
        std::ifstream input;
        if (!ec && size <= 1024 * 1024) input.open(path, std::ios::binary);
        const auto aliases = TaxiAliases(input, snapshot);
        if (aliases.empty()) {
            error = "No compatible taxi alias for this route. Check the alias file and STOP.";
            break;
        }
        plugin->OpenPopupList(area, (pending.callsign + " - Taxi text").c_str(), 1);
        for (const auto& entry : aliases) {
            const auto draft = TaxiDraft(snapshot, entry.first, entry.second);
            const auto label = entry.first + "  " + Clip(draft, 48);
            const int id = SmartGroundRouteActions.Add(pending.callsign, Action::Draft,
                entry.first + "\n" + entry.second + "\n" + draft, pending.revision);
            plugin->AddPopupListElement(label.c_str(), "", id, false);
        }
        return true;
    }
    case Action::Draft: {
        const auto first = pending.value.find('\n'), last = pending.value.rfind('\n');
        if (first == last) return true;
        const auto draft = TaxiDraft(snapshot, pending.value.substr(0, first), pending.value.substr(first + 1, last - first - 1));
        if (draft.empty() || draft != pending.value.substr(last + 1)) {
            error = "Taxi route changed. Reopen Taxi text.";
            break;
        }
        plugin->SetASELAircraft(flight);
        if (VsmrEuroScopeCommandLine::Draft(draft)) return true;
        error = "Draft unavailable. Check the command line is visible and empty.";
        break;
    }
    case Action::Details:
        if (!snapshot.routeMessage.empty())
            plugin->DisplayUserMessage("vSMR", pending.callsign.c_str(), snapshot.routeMessage.c_str(), true, true, false, false, false);
        return true;
    case Action::Ignore:
    case Action::IgnoreAlways:
        if (!snapshot.offTrackAlert || snapshot.stopOverrun) return true;
        engine.DisregardOffTrack(pending.callsign, pending.action == Action::IgnoreAlways);
        success = true;
        break;
    case Action::Release: success = engine.SetProgressiveStop(pending.callsign, "", error); break;
    case Action::Reset: success = engine.ResetRoute(pending.callsign, error); break;
    case Action::Undo: success = engine.UndoRoute(pending.callsign, error); break;
    case Action::Redo: success = engine.RedoRoute(pending.callsign, error); break;
    default: return true;
    }
    if (!success)
        plugin->DisplayUserMessage("vSMR", "Route", error.empty() ? "No legal taxi route is available." : error.c_str(), true, true, false, false, false);
    else {
        FlightDataRefreshPending.store(true, std::memory_order_release);
        for (auto* radar : RadarScreensOpened)
            if (radar && !radar->IsShutdownRequested()) radar->RequestRefresh();
    }
    return true;
}
