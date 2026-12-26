#include "SmartGroundOverlayTests.hpp"
#include "radar/SmartGroundOverlayLogic.hpp"

std::vector<std::string> RunSmartGroundOverlayTests()
{
    using namespace VsmrSmartGroundOverlay;
    std::vector<std::string> failures;
    const auto check = [&](bool condition, const char* message) { if (!condition) failures.emplace_back(message); };
    RouteVisibility selection;
    selection.Select("AFR123");
    selection.hidden = true;
    selection.Select("AFR123");
    check(selection.hidden, "A refresh must not restore a dismissed route.");
    selection.ClickAircraft("BAW456");
    check(selection.hidden, "An unrelated hit must not restore a dismissed route.");
    selection.ClickAircraft("AFR123");
    check(!selection.hidden, "Explicitly selecting the same aircraft restores its route.");
    selection.hidden = true;
    selection.Select("BAW456");
    check(!selection.hidden, "A new ASEL selection must have its own visible route.");
    HandleIdentity decoded;
    check(DecodeHandle(EncodeHandle({ "AFR123", "osm:2318941305", 0 }).c_str(), decoded),
        "Smart Ground main route handle must round-trip a real source node.");
    check(decoded.callsign == "AFR123" && decoded.nodeId == "osm:2318941305" && decoded.viewportId == 0,
        "Smart Ground handle must preserve aircraft, graph node and main-view identity.");
    check(DecodeHandle(EncodeHandle({ "BAW456", "intersection:27", 8890 }).c_str(), decoded),
        "Smart Ground inset route handles must retain their own projection identity.");
    check(decoded.viewportId == 8890 && decoded.callsign == "BAW456" && decoded.nodeId == "intersection:27",
        "Smart Ground inset coordinates must not be interpreted through the main radar transform.");
    for (const char* invalid : { "", "north.drag", "AFR123", "sgroute||AFR123|node", "sgroute|-1|AFR123|node",
        "sgroute|8890x|AFR123|node", "sgroute|999999999999999|AFR123|node", "sgroute|0||node",
        "sgroute|0|AFR123|", "sgroute|0|AFR123|node|extra" })
        check(!DecodeHandle(invalid, decoded), "Malformed or unrelated screen objects must never become a Smart Ground route edit.");
    check(!DecodeHandle(nullptr, decoded), "A missing route object must not dereference an SDK pointer.");
    check(EncodeHandle({ "AFR|123", "osm:1", 0 }).empty() && EncodeHandle({ "AFR123", "osm|1", 0 }).empty(),
        "Route handle delimiters must not ambiguously select another aircraft or source node.");
    check(EncodeHandle({ "AFR123", "osm:1", -1 }).empty(), "Invalid viewport IDs must not register draggable objects.");
    const auto stop = EncodeHandle({ "AFR123", "TU1#2", 8890 });
    check(DecodeHandle(stop.c_str(), decoded) && decoded.nodeId == "TU1#2" && decoded.viewportId == 8890,
        "Stop hits must preserve the exact marker even when its visible name is shared.");
    check(StopLabel("AFR123", "TU1#2", 2, true) == "STOP 2 TU1" &&
        StopLabel("AFR123", "MIDDLE 2", 1, false) == "AFR123 MIDDLE 2",
        "Selected stops must be numbered, and background stops must identify the owning aircraft.");
    Gesture drag{ StopObjectType, stop, "BAW456", 123 };
    check(drag.Matches(StopObjectType, stop.c_str(), "BAW456", 123),
        "The clicked stop's aircraft may be different from ASEL.");
    check(!drag.Matches(RoutePointObjectType, stop.c_str(), "BAW456", 123) &&
        !drag.Matches(StopObjectType, stop.c_str(), "AFR123", 123) &&
        !drag.Matches(StopObjectType, stop.c_str(), "BAW456", 124) &&
        !drag.Matches(StopObjectType, EncodeHandle({ "AFR123", "TU1", 8890 }).c_str(), "BAW456", 123) &&
        !drag.Matches(StopObjectType, nullptr, "BAW456", 123),
        "A changed selection, revision, marker or object type must invalidate the original drag.");
    drag.cancelled = true;
    check(!drag.Matches(StopObjectType, stop.c_str(), "BAW456", 123), "A release after Escape must never rearm a drag.");
    StopMenu menu;
    check(menu.Open("AFR123", "TU1#2", "", 4), "A stop must offer actions even without an ASEL aircraft.");
    const int oldAction = menu.Id(StopAction::Remove);
    check(StopMenu::Owns(oldAction) && menu.Contains(oldAction) && !StopMenu::Owns(OffTrackAlertPopupFunction),
        "Stop actions must be distinct from the off-track popup.");
    check(menu.Open("BAW456", "TA1", "BAW456", 5) && !menu.Contains(oldAction) &&
        menu.Contains(menu.Id(StopAction::Close)) && menu.Id(StopAction::Undo) != menu.Id(StopAction::Redo),
        "Stale popup clicks must not change another aircraft's active stop.");
    return failures;
}
