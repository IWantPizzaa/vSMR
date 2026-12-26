#include "platform/windows/PrecompiledHeader.hpp"
#include "plugin/Plugin.hpp"
#include "plugin/Plugin.RuntimeState.hpp"
#include "plugin/SmartGroundListLogic.hpp"
#include "radar/RadarScreen.Registry.hpp"
#include "smart_ground/SmartGroundEngine.hpp"
#include "integrations/SmartGroundIntegration.hpp"
#include "shared/TextUtils.hpp"

namespace
{
    double RouteNow() { return static_cast<double>(::GetTickCount64()) / 1000.0; }
}

void CSMRPlugin::ForgetSmartGroundRouteMenus(const std::string& callsign)
{
    std::lock_guard<std::mutex> guard(SmartGroundRouteActionsMutex);
    SmartGroundRouteActions.Forget(callsign);
}

bool CSMRPlugin::HandleSmartGroundRouteFunctionCall(int functionId, const char* itemString, RECT area)
{
    using namespace VsmrSmartGroundList;
    const auto refresh = [&]() {
        FlightDataRefreshPending.store(true, std::memory_order_release);
        for (CSMRRadar* radar : RadarScreensOpened)
            if (radar != nullptr && !radar->IsShutdownRequested()) radar->RequestRefresh();
    };
    auto& engine = VsmrSmartGround::Service();
    const auto add = [this](const Snapshot& snapshot, Action action, const std::string& value = {}) {
        std::lock_guard<std::mutex> guard(SmartGroundRouteActionsMutex);
        return SmartGroundRouteActions.Add(snapshot.callsign, action, value, snapshot.routeRevision);
    };
    if (functionId == TAG_FUNC_ROUTE_MENU)
    {
        if (!VsmrSmartGroundBridge::IsEnabled()) return true;
        const auto flightPlan = FlightPlanSelectASEL();
        if (!flightPlan.IsValid()) return true;
        const char* raw = flightPlan.GetCallsign();
        const std::string callsign = raw ? ToUpperAsciiCopy(TrimAsciiWhitespaceCopy(raw)) : "";
        if (callsign.empty()) return true;
        const auto snapshot = engine.GetListSnapshot(callsign, RouteNow());
        if (snapshot.callsign.empty()) {
            DisplayUserMessage("vSMR", "Route", "No Smart Ground data for this aircraft.", true, true, false, false, false);
            return true;
        }
        const auto status = RouteStatus(snapshot);
        const std::string title = "Route " + callsign + (status.empty() ? "" : " - " + status);
        OpenPopupList(area, title.c_str(), 1);
        const auto describe = [this](std::string text) {
            while (!text.empty()) {
                auto length = text.size() > 38 ? text.rfind(' ', 38) : text.size();
                if (length == std::string::npos || length == 0) length = 38;
                AddPopupListElement(text.substr(0, length).c_str(), "", 0, false, EuroScopePlugIn::POPUP_ELEMENT_NO_CHECKBOX, true);
                text.erase(0, length);
                if (!text.empty() && text.front() == ' ') text.erase(0, 1);
            }
        };
        describe(FullRoute(snapshot));
        if (snapshot.instructionsNeedReview || !snapshot.routeAvailable) describe(snapshot.routeMessage);
        if (snapshot.instructionsNeedReview)
            AddPopupListElement("Review route...", "", add(snapshot, Action::Edit), false);
        if (snapshot.routeAvailable) {
            for (const auto& id : snapshot.stopIds) {
                const auto label = (id == snapshot.stopIds.front() ? "Resume past " : "Remove stop ") + id;
                AddPopupListElement(label.c_str(), "", add(snapshot, Action::Remove, id), false);
            }
            AddPopupListElement("Edit manually...", "", add(snapshot, Action::Edit), false);
            AddPopupListElement("Append stop by name...", "", add(snapshot, Action::Append), false);
            for (const auto& stop : engine.ProgressiveStops()) {
                if (stop.nodeId.rfind("MIDDLE ", 0) != 0) continue;
                const auto label = (snapshot.stopIds.empty() ? "STOP " : "Replace next with ") + stop.nodeId;
                AddPopupListElement(label.c_str(), "", add(snapshot, Action::Stop, stop.nodeId), NextStop(snapshot) == stop.nodeId);
            }
        }
        if (snapshot.canUndo) AddPopupListElement("Undo route change", "", add(snapshot, Action::Undo), false);
        if (snapshot.canRedo) AddPopupListElement("Redo route change", "", add(snapshot, Action::Redo), false);
        if (snapshot.routeAvailable || snapshot.instructionsNeedReview)
            AddPopupListElement("Reset route", "", add(snapshot, Action::Reset), false);
        AddPopupListElement("Close", "", add(snapshot, Action::Close), false);
        return true;
    }
    PendingAction pending;
    {
        std::lock_guard<std::mutex> guard(SmartGroundRouteActionsMutex);
        if (!SmartGroundRouteActions.Take(functionId, pending)) return false;
    }
    if (!VsmrSmartGroundBridge::IsEnabled() || pending.action == Action::Close) return true;
    // The initial click captured this aircraft and assignment. Reject an old
    // callback after another edit, even when ASEL still points to this flight.
    const auto flightPlan = FlightPlanSelect(pending.callsign.c_str());
    if (!flightPlan.IsValid()) return true;
    const auto snapshot = engine.GetListSnapshot(pending.callsign, RouteNow());
    if (!pending.IsCurrent(snapshot)) {
        DisplayUserMessage("vSMR", "Route", "Route changed. Reopen the menu before editing.", true, true, false, false, false);
        return true;
    }
    std::string error;
    bool success = false;
    switch (pending.action) {
    case Action::Edit:
        OpenPopupEdit(area, add(snapshot, Action::Commit, snapshot.taxiwayRoute), snapshot.taxiwayRoute.c_str());
        return true;
    case Action::Append:
        OpenPopupEdit(area, add(snapshot, Action::AppendCommit), "");
        return true;
    case Action::Commit:
    case Action::AppendCommit: {
        if (!itemString) return true;
        const auto value = ToUpperAsciiCopy(TrimAsciiWhitespaceCopy(itemString));
        if (value.empty() || (value == pending.value && !snapshot.instructionsNeedReview)) return true;
        success = pending.action == Action::Commit
            ? engine.SetTaxiwayRoute(pending.callsign, value, error)
            : engine.AppendStop(pending.callsign, value, error);
        break;
    }
    case Action::Stop: success = engine.SetProgressiveStop(pending.callsign, pending.value, error); break;
    case Action::Remove: success = engine.ReplaceStop(pending.callsign, pending.value, "", error); break;
    case Action::Reset: success = engine.ResetRoute(pending.callsign, error); break;
    case Action::Undo: success = engine.UndoRoute(pending.callsign, error); break;
    case Action::Redo: success = engine.RedoRoute(pending.callsign, error); break;
    default: return true;
    }
    if (!success)
        DisplayUserMessage("vSMR", "Route", error.empty() ? "No legal taxi route is available." : error.c_str(), true, true, false, false, false);
    else refresh();
    return true;
}
