#include "SmartGroundListTests.hpp"
#include "plugin/SmartGroundListLogic.hpp"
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
    Snapshot route;
    route.taxiwayRoute = "N B3 D C";
    check(Cell({}, Field::Route, false) == "No Data" && Cell(route, Field::Route, false) == "No Data",
        "Disabled Route cells show No Data even when an old route is available.");
    check(TAG_ITEM_ROUTE != TAG_ITEM_LANGUAGE && TAG_FUNC_ROUTE_MENU != TAG_FUNC_LANGUAGE_EDIT &&
        TAG_FUNC_ROUTE_MENU != TAG_FUNC_LANGUAGE_SELECT, "Route and Language retain distinct SDK item and function identifiers.");
    check(Cell({}, Field::Route) == " ", "An empty Route cell remains clickable.");
    check(Cell(route, Field::Route) == "N B3 D C", "Short route sequence retains full taxiway names.");
    route.taxiwayRoute = "N B3 D C Q E1 E2 E3";
    check(Cell(route, Field::Route) == "N B3 D C Q...", "Long list route shows an explicit truncation indicator at a taxiway boundary.");
    route.taxiwayRoute = "VERYLONGTAXIWAYNAME";
    check(Cell(route, Field::Route).size() == 15, "Every Route item fits the SDK's fifteen-character payload.");
    route.departureHoldingPoint = "T9";
    route.taxiwayRoute = "N F T9";
    check(Cell(route, Field::Route) == "N F>T9" && FullRoute(route) == "N F T9",
        "A departure HP already at the end of the sequence appears only once.");
    route.taxiwayRoute = "N F STOP T9";
    route.stopIds = { "T9" };
    check(Cell(route, Field::Route) == "N F STOP T9", "An explicit STOP at the departure HP stays visible.");
    route.stopIds.clear();
    route.taxiwayRoute = "N F";
    check(Cell(route, Field::Route) == "N F>T9" && FullRoute(route) == "N F HP T9",
        "The departure HP is visible even without an intermediate STOP.");
    route.dataQuality = "TRACKED";
    route.routeAvailable = true;
    route.distanceRemainingMetres = 1300;
    route.speedMetresPerSecond = 5;
    check(Cell(route, Field::Distance) == "1300m" && Cell(route, Field::Eta) == "~4:20", "Without stops, use distance to destination.");
    route.stopIds = { "MIDDLE 2" };
    route.taxiwayRoute = "A N STOP MIDDLE 2 F";
    route.nextTaxiway = "N";
    route.distanceToStopMetres = 307;
    check(Cell(route, Field::Route) == "A N !MID2 F>T9" && Cell(route, Field::Stop) == "MIDDLE 2",
        "Keep route, stop, continuation and HP visible in a narrow cell.");
    check(Cell(route, Field::Distance) == "307m" && Cell(route, Field::Eta) == "~1:01",
        "Distance and estimated time are measured to the next stop when assigned.");
    route.stopIds.push_back("TU1#2");
    route.taxiwayRoute = "A N STOP MIDDLE 2 F G STOP TU1#2 D";
    const auto compact = Cell(route, Field::Route);
    check(compact.size() <= 15 && compact.find("!MID2+") != std::string::npos && compact.find(">T9") != std::string::npos,
        "Long routes retain the next stop, subsequent-stop indicator and HP.");
    std::map<std::string, std::string> tokens;
    route.collisionAlert = true;
    route.collisionWith = "BAW456";
    AddTokens(tokens, route);
    check(tokens["sg_route"] == "A N STOP MIDDLE 2 F G STOP TU1#2 D HP T9" && tokens["sg_next"] == "N" &&
        tokens["sg_stop"] == "MIDDLE 2" && tokens["sg_hp"] == "T9" && tokens["sg_status"] == "TO STOP" &&
        tokens["sg_distance"] == "307m" && tokens["sg_eta"] == "~1:01" && tokens["sg_conflict"] == "BAW456",
        "Tag tokens expose the full route and the same current information as list cells.");
    route.collisionAlert = false;
    route.holdingAtStop = true;
    AddTokens(tokens, route);
    check(tokens["sg_conflict"].empty() && tokens["sg_eta"].empty() && tokens["sg_status"] == "HOLDING",
        "A cleared conflict and an ETA at a stop do not retain stale values.");
    route.holdingAtStop = false;
    route.stopOverrun = true;
    check(Cell(route, Field::Status) == "STOP PASSED" && Cell(route, Field::Eta) == " ",
        "STOP PASSED remains visible independently of off-track alert suppression.");
    route.stopOverrun = false;
    route.instructionsNeedReview = true;
    check(Cell(route, Field::Status) == "REVIEW" && Cell(route, Field::Distance) == " ",
        "A route needing review cannot display a misleading remaining distance.");
    route.instructionsNeedReview = false;
    route.dataQuality = "STALE";
    check(Cell(route, Field::Status) == "STALE" && Cell(route, Field::Eta) == " ", "Stale tracks have no ETA.");
    route.dataQuality = "TRACKED";
    route.speedMetresPerSecond = 0;
    check(Cell(route, Field::Eta) == " ", "Stationary aircraft have no ETA.");
    Actions actions; PendingAction result;
    const int stop = actions.Add("TEST", Action::Remove, "TU1#2", 7);
    check(actions.Take(stop, result) && result.value == "TU1#2" && result.callsign == "TEST" && result.revision == 7,
        "Removal refers to the exact stop, aircraft and route revision captured when the menu opened.");
    route.callsign = "TEST";
    route.routeRevision = 7;
    check(result.IsCurrent(route), "The originating route can consume its menu command.");
    ++route.routeRevision;
    check(!result.IsCurrent(route), "A stale menu must not edit a newer assignment.");
    const int first = actions.Add("AFR123", Action::Edit);
    const int second = actions.Add("BAW456", Action::Reset);
    check(actions.Take(first, result) && result.callsign == "AFR123" && result.action == Action::Edit,
        "Opening a menu for another selected aircraft does not retarget the first menu callback.");
    check(!actions.Take(first, result), "A route menu callback cannot be applied twice.");
    check(actions.Take(second, result) && result.callsign == "BAW456" && result.action == Action::Reset,
        "A reset remains bound to its original aircraft.");
    const int commit = actions.Add("AFR123", Action::Commit);
    const int other = actions.Add("BAW456", Action::Commit);
    actions.Forget("AFR123");
    check(!actions.Take(commit, result), "Disconnect invalidates a pending route edit before callsign reuse.");
    check(actions.Take(other, result) && result.callsign == "BAW456", "Invalidating one aircraft leaves another route edit intact.");
    const int expired = actions.Add("AFR123", Action::Edit);
    for (int i = 0; i < 130; ++i) actions.Add("BAW456", Action::Close);
    check(!actions.Take(expired, result), "Expired popup callbacks cannot modify a newer selected aircraft.");
    check(actions.Add("", Action::Commit) == 0, "A popup action cannot bind an empty aircraft identity.");
    const int beforeDisable = actions.Add("AFR123", Action::Commit);
    actions.Clear();
    const int afterEnable = actions.Add("AFR123", Action::Commit);
    check(!actions.Take(beforeDisable, result) && afterEnable != beforeDisable && actions.Take(afterEnable, result),
        "Disabling invalidates pending edits and reactivation never reuses their callback IDs.");
    return failures;
}
