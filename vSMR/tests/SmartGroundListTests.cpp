#include "SmartGroundListTests.hpp"
#include "plugin/SmartGroundTaxiText.hpp"
#include "smart_ground/SmartGroundActivation.hpp"
#include "radar/RadarUiSupport.hpp"

std::vector<std::string> RunSmartGroundListTests()
{
    using namespace VsmrSmartGroundList;
    std::vector<std::string> failures;
    const auto check = [&](bool condition, const char* message) { if (!condition) failures.emplace_back(message); };
    using namespace VsmrSmartGround;
    Activation activation;
    check(!activation.IsEnabled(), "Smart Ground is disabled in every new runtime session.");
    check(activation.SetEnabled(true) && activation.IsEnabled() && !activation.SetEnabled(true),
        "Explicit activation enables a session and repeated on commands do not reset it.");
    check(activation.SetEnabled(false) && !activation.IsEnabled(), "Smart Ground can be turned off again.");
    Activation restarted;
    check(!restarted.IsEnabled(), "Activation is not inherited by a new session.");
    check(ParseActivationCommand(".smr sg") == ActivationCommand::Toggle &&
        ParseActivationCommand(".smr smart ground") == ActivationCommand::Toggle,
        "Both normalized command aliases toggle Smart Ground.");
    check(ParseActivationCommand(".smr sg on") == ActivationCommand::Enable &&
        ParseActivationCommand(".smr smart ground off") == ActivationCommand::Disable &&
        ParseActivationCommand(".smr sg status") == ActivationCommand::Status,
        "Explicit on, off and status commands are supported.");
    check(ParseActivationCommand(".smr sgfoo") == ActivationCommand::Unrecognized &&
        ParseActivationCommand(".smr smart groundwork") == ActivationCommand::Unrecognized &&
        ParseActivationCommand(".smr sg on extra") == ActivationCommand::Unrecognized &&
        ParseActivationCommand(".smr reload") == ActivationCommand::Unrecognized,
        "Only exact Smart Ground commands can change activation.");
    OperatingConditions conditions;
    check(!conditions.dual && !conditions.occupied &&
        conditions.Apply(ParseConditionCommand(".smr sg axes dual")) &&
        conditions.Apply(ParseConditionCommand(".smr smart ground sw occupied")) &&
        conditions.dual && conditions.occupied, "Session conditions can be independently activated");
    check(!conditions.Apply(ParseConditionCommand(".smr sg sw invalid")) && conditions.occupied &&
        !conditions.Apply(ParseConditionCommand(".smr sg axes dual")), "Malformed or duplicate commands do not recalculate");
    check(conditions.Apply(ParseConditionCommand(".smr sg axes single")) && !conditions.dual && conditions.occupied &&
        conditions.Apply(ParseConditionCommand(".smr sg sw free")) && !conditions.occupied, "Restore single axes and free SW bays");
    check(StopInput("M1") == "MIDDLE 1" && StopInput("M4") == "MIDDLE 4" &&
        StopInput("M10") == "M10" && StopInput("TA1") == "TA1", "Only M1 through M4 abbreviate MIDDLE stops.");
    Snapshot route;
    route.taxiwayRoute = "N B3 D C";
    check(CompactRoute(route) == "N B3 D C", "Keep short routes intact.");
    check(TAG_ITEM_ROUTE != TAG_ITEM_LANGUAGE, "Route and Language retain distinct item identifiers.");
    route.dataQuality = "TRACKED";
    route.routeAvailable = true;
    route.taxiRunway = "26R";
    check(TaxiDraft(route, ".thp", "Taxi holding point runway $deprwy via $1.") ==
        "Taxi holding point runway 26R via N B3 D C.", "Fill runway and route without sending.");
    route.taxiStand = "F25";
    check(TaxiDraft(route, ".ttsf", "Roulez poste $1 via $2.") == "Roulez poste F25 via N B3 D C.",
        "Stand and route remain separate arguments.");
    const auto basic = AircraftMenu(route, false);
    check(basic.size() == 3 && basic.front().action == Action::Handoff &&
        basic[1].action == Action::Stop && basic[2].action == Action::TaxiText,
        "An arrival only needs handoff, stop and taxi text by default.");
    route.departureHoldingPoint = "T9";
    route.stopIds = { "MIDDLE 2" };
    route.taxiwayRoute = "A N STOP MIDDLE 2 F G D";
    std::istringstream aliases(".tv Taxi via $1.\r\n.tvf Roulez via $1.\n.tts Taxi to stand $1 via $2.\n.thp Taxi $deprwy $1\n");
    const auto choices = TaxiAliases(aliases, route);
    check(choices.size() == 2 && choices.count(".tv") && choices.count(".tvf") &&
        TaxiDraft(route, ".tv", choices.at(".tv")) == "Taxi via A N, hold short of MIDDLE 2." &&
        TaxiDraft(route, ".tvf", choices.at(".tvf")) == "Roulez via A N, maintenez avant MIDDLE 2.",
        "Stop limits exclude downstream taxiways and destination aliases.");
    route.dataQuality = "STALE";
    check(TaxiDraft(route, ".tv", "Taxi via $1").empty(), "No drafts for stale routes.");
    route.dataQuality = "TRACKED";
    const auto cell = CompactRoute(route);
    check(cell.size() <= 15 && cell.find("!MID2") != std::string::npos && cell.find(">T9") != std::string::npos,
        "The read-only Route column reserves space for the stop and holding point.");
    route.canUndo = true;
    const auto assigned = AircraftMenu(route, true);
    check(assigned.size() == 7 && assigned[1].action == Action::HoldingPoint &&
        assigned[2].action == Action::Release && assigned[2].label == "Release MIDDLE 2" &&
        assigned[3].label == "Change stop..." && assigned[4].action == Action::TaxiText && assigned[5].action == Action::Undo &&
        assigned.back().action == Action::Reset, "Only relevant assignment actions should appear.");
    route.offTrackAlert = true;
    check(AircraftMenu(route, true).back().action == Action::IgnoreAlways, "Disregard belongs in the aircraft menu.");
    route.stopOverrun = true;
    check(RouteStatus(route) == "STOP PASSED" && AircraftMenu(route, true).size() + 1 == assigned.size(),
        "A stop overrun cannot be suppressed by the off-track action.");
    route.routeAvailable = false;
    route.routeMessage = "Blocked";
    check(AircraftMenu(route, false)[1].action == Action::Details, "Unavailable routes retain a diagnostic.");
    Actions actions; PendingAction result;
    const int stop = actions.Add("TEST", Action::Release, "TU1#2", 7);
    check(actions.Take(stop, result) && result.value == "TU1#2" && result.callsign == "TEST" && result.revision == 7,
        "Removal refers to the exact stop, aircraft and route revision captured when the menu opened.");
    route.callsign = "TEST";
    route.routeRevision = 7;
    check(result.IsCurrent(route), "The originating route can consume its menu command.");
    ++route.routeRevision;
    check(!result.IsCurrent(route), "A stale menu must not edit a newer assignment.");
    const int first = actions.Add("AFR123", Action::Stop);
    const int second = actions.Add("BAW456", Action::Reset);
    check(actions.Take(first, result) && result.callsign == "AFR123" && result.action == Action::Stop,
        "Opening a menu for another selected aircraft does not retarget the first menu callback.");
    check(!actions.Take(first, result), "A route menu callback cannot be applied twice.");
    check(!actions.Take(second, result), "Selecting an item invalidates sibling callbacks.");
    Actions otherRadar;
    const int handoff = otherRadar.Add("BAW456", Action::Handoff);
    check(!actions.Take(handoff, result) && otherRadar.Take(handoff, result) && result.callsign == "BAW456",
        "Only the originating radar can open the captured handoff.");
    const int commit = actions.Add("AFR123", Action::StopCommit);
    const int other = actions.Add("BAW456", Action::StopCommit);
    actions.Forget("AFR123");
    check(!actions.Take(commit, result), "Disconnect invalidates a pending route edit before callsign reuse.");
    check(actions.Take(other, result) && result.callsign == "BAW456", "Invalidating one aircraft leaves another route edit intact.");
    const int expired = actions.Add("AFR123", Action::Stop);
    for (int i = 0; i < 130; ++i) actions.Add("BAW456", Action::Reset);
    check(!actions.Take(expired, result), "Expired popup callbacks cannot modify a newer selected aircraft.");
    check(actions.Add("", Action::StopCommit) == 0, "A popup action cannot bind an empty aircraft identity.");
    const int beforeDisable = actions.Add("AFR123", Action::StopCommit);
    actions.Clear();
    const int afterEnable = actions.Add("AFR123", Action::StopCommit);
    check(!actions.Take(beforeDisable, result) && afterEnable != beforeDisable && actions.Take(afterEnable, result),
        "Disabling invalidates pending edits and reactivation never reuses their callback IDs.");
    return failures;
}
