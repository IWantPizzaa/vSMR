#include "SmartGroundOriginTests.hpp"
#include "smart_ground/SmartGroundInternal.hpp"
#include "shared/JsonDocument.hpp"
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iterator>

namespace
{
using namespace VsmrSmartGround;

std::unordered_map<std::string, Point> GateLabels(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    rapidjson::Document json;
    VsmrJson::ParseDocument(json, bytes);
    std::unordered_map<std::string, Point> labels;
    if (json.HasParseError() || !json.IsObject() || !json.HasMember("features") || !json["features"].IsArray()) return labels;
    for (const auto& feature : json["features"].GetArray()) {
        const auto& props = feature["properties"];
        if (!props.HasMember("style_id") || props["style_id"] != "label.gates") continue;
        const auto& coordinates = feature["geometry"]["coordinates"];
        labels.emplace(props["text-field"].GetString(), Project(coordinates[1].GetDouble(), coordinates[0].GetDouble()));
    }
    return labels;
}

void CheckParkingFiles(std::vector<std::string>& failures)
{
    const auto temp = std::filesystem::temp_directory_path() /
        ("vsmr-stand-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    if (!std::filesystem::create_directory(temp)) { failures.emplace_back("Could not create parking test folder"); return; }
    const std::string graph = R"({"nodes":[{"id":"A","x":0,"y":0},{"id":"B","x":60,"y":0}],"edges":[{"id":"AB","from":"A","to":"B","kind":"parking_position","name":"Stand lead-in","length":60}],"locations":[{"id":"stand:M01","kind":"stand","nodeId":"A"},{"id":"stand:R 1","kind":"stand","nodeId":"A"},{"id":"stand:R1","kind":"stand","nodeId":"B"}],"labels":[{"name":"I50","kind":"stand","x":0,"y":0}]})";
    const std::string digest = "085bef6c502b507050df96c945aac62b060300529c5541a327054077888f7cae"; // graph + LF
    const std::string binding = R"({"label":"I50","nodeId":"A","spur":"Stand lead-in","junction":false})";
    const auto manifest = [&](const char* name, const std::string& hash, const std::string& bindings = {}) {
        auto file = std::ofstream(temp / name, std::ios::binary);
        file << R"({"airport":"LFPG")";
        if (!hash.empty()) file << R"(,"dataSha256":")" << hash << '"';
        file << R"(,"standBindings":[)" << bindings << "]}";
    };
    std::ofstream(temp / "lfpg.json", std::ios::binary) << graph << "\r\n";
    manifest("lfpg_operations.json", digest, binding);
    manifest("lfpg_corridors.json", digest);
    manifest("lfpg_aircraft_restrictions.json", digest);
    Data data;
    data.Load(temp.u8string());
    if (!data.ready || data.ResolveStand("M1") != "stand:M01" || !data.ResolveStand("I50").empty() ||
        !data.ResolveStand("R01").empty() || !data.ResolveStand("R1").empty())
        failures.emplace_back("Stand matching must reject duplicate spellings and occupied endpoints on a valid CRLF graph");
    Engine engine;
    std::string error;
    const auto rejects = [&](const std::string& reason) {
        if (engine.Load(temp.u8string(), error) || engine.IsReady() || error.find(reason) == std::string::npos)
            failures.push_back("Expected rejection for " + reason + ", got " + error);
    };
    manifest("lfpg_operations.json", digest, binding + "," + binding);
    rejects("duplicate Smart Ground stand binding");
    manifest("lfpg_operations.json", digest);
    manifest("lfpg_corridors.json", {});
    rejects("dataSha256");
    manifest("lfpg_corridors.json", std::string(64, '0'));
    rejects("different graphs");
    manifest("lfpg_corridors.json", digest);
    std::ofstream(temp / "lfpg.json", std::ios::binary) << graph << " \n";
    rejects("does not match");
    manifest("lfpg_operations.json", {});
    manifest("lfpg_corridors.json", {});
    manifest("lfpg_aircraft_restrictions.json", {});
    std::ofstream(temp / "lfpg.json") << R"({"metadata":{"airport":"LFPG","schemaVersion":1}})";
    rejects("dataSha256");
    std::ofstream(temp / "lfpg.json") << graph;
    const auto badCondition = [&](const std::string& value) {
        std::ofstream(temp / "lfpg_aircraft_restrictions.json")
            << R"({"airport":"LFPG","edgeRules":[{"edgeIds":["AB"],"condition":)" << value << "}]}";
    };
    badCondition(R"({"airportFlags":[{"id":"invalid"}]})");
    rejects("conditional flag");
    badCondition(R"({"wingspanMetres":{"gt":"36"}})");
    rejects("wingspan limit");
    std::filesystem::remove_all(temp);
}
}

std::vector<std::string> RunSmartGroundOriginTests(const std::filesystem::path& root)
{
    using namespace VsmrSmartGround;
    std::vector<std::string> failures;
    const auto expect = [&](bool condition, const std::string& message) { if (!condition) failures.push_back("Smart Ground offline origin: " + message); };
    const auto directory = root / "vSMR" / "data" / "SmartGround";
    Data data; data.Load(directory.u8string());
    Engine engine; std::string error;
    expect(engine.Load(directory.u8string(), error), "catalogues load: " + error);
    Context context; context.configuration = "east"; context.runway = "08L"; context.holdingPointId = "T3"; context.profile = { "A320", 35.8, 37.57 };
    CheckParkingFiles(failures);
    const auto labels = GateLabels(directory.parent_path() / "AVISO" / "LFPG.geojson");
    const auto connected = std::count_if(labels.begin(), labels.end(), [&](const auto& entry) {
        return !data.ResolveStand(entry.first).empty();
    });
    expect(labels.size() == 492 && connected >= 442, "at least 442 of the 492 distinct bundled LFPG AVISO gates are connected");
    expect(data.ResolveStand("  stand:m9 ") == "stand:M09" && data.ResolveStand(" r 11 ") == "stand:R 11" &&
        data.ResolveStand("C04A") == "stand:C4A", "prefix, case, spacing and padding normalize without losing a suffix");
    for (const std::string id : { "N03", "N31", "P80", "P81", "P82", "P83", "P84", "PH1", "PH2", "S08B", "I3A", "V03", "X999" })
        expect(data.ResolveStand(id).empty(), "no route guessed for isolated, ambiguous or unknown " + id);
    Context arrivalContext = context; arrivalContext.movement = "arrival"; arrivalContext.runway = "09L"; arrivalContext.holdingPointId.clear();
    std::unordered_set<int> resolvedNodes;
    for (const std::string id : { "C04A", "N06", "R05", "R06", "R07", "R08", "R09", "R11", "W04", "W05", "X04", "X05",
        "I35", "I36", "I37", "I38", "I39", "I50" }) {
        const auto found = data.locations.find(data.ResolveStand(id));
        if (found == data.locations.end() || !labels.count(id)) { expect(false, id + " has an AVISO label and a graph stand"); continue; }
        const auto& vertex = data.nodes[found->second.node];
        expect(resolvedNodes.insert(found->second.node).second && Distance(vertex.p, labels.at(id)) <= 20,
            id + " has its own connected parking vertex within 20 m of its AVISO label");
        const auto outbound = engine.FindRoute("stand:" + id, "operation:departure:08L:T3", context);
        const auto inbound = engine.FindRoute("operation:arrival:09L:K6", "stand:" + id, arrivalContext);
        expect(outbound.available && !outbound.nodeIds.empty() && outbound.nodeIds.front() == vertex.id &&
            inbound.available && !inbound.nodeIds.empty() && inbound.nodeIds.back() == vertex.id, id + " uses its actual lead-in for arrivals and departures");
    }
    expect(data.locations.at("stand:R5").node != data.locations.at("stand:R6").node, "R05 and R06 no longer share an apron junction");
    expect(data.locations.at("stand:W4").zones != 0 && data.locations.at("stand:N6").zones != 0 &&
        data.locations.at("stand:I35").zones != 0, "corridor zones follow aliases and recovered stand endpoints");
    const auto stand = data.locations.find("stand:M09");
    expect(stand != data.locations.end(), "M09 graph stand exists"); if (stand == data.locations.end()) return failures;
    Sample gate; gate.callsign = "OFFLINEGATE"; gate.sessionId = "offline"; gate.sequence = 1; gate.receivedAt = 100;
    gate.altitudeFeet = 350; gate.latitude = data.nodes[stand->second.node].latitude; gate.longitude = data.nodes[stand->second.node].longitude;
    engine.SetContext(gate.callsign, context); expect(engine.Observe(gate), "stationary report accepted without stand provider");
    const auto initial = engine.GetSnapshot(gate.callsign, 100);
    expect(initial.routeAvailable && initial.remainingRoute.size() > 2, "stationary departure at a real gate has a route without Ramp Agent");
    expect(initial.provisionalRoute && !initial.controllerRoute, "inferred gate origin remains a standard proposal");
    const auto assigned = engine.FindRoute("stand:M09", "operation:departure:08L:T3", context);
    expect(assigned.available && std::abs(initial.distanceRemainingMetres - assigned.distanceMetres) < .01, "gate inference retains exact standard route");
    engine.SetContext(gate.callsign, context);
    const auto unchanged = engine.GetSnapshot(gate.callsign, 101);
    expect(std::abs(unchanged.distanceRemainingMetres - initial.distanceRemainingMetres) < .001 && unchanged.reportAgeSeconds == 1.0, "unchanged empty provider context retains inferred origin and report age");

    Context preferred = context;
    preferred.holdingPointId.clear(); preferred.preferredHoldingPointId = "T3";
    gate.callsign = "AUTOMATICHP"; engine.SetContext(gate.callsign, preferred); engine.Observe(gate);
    expect(engine.DepartureHoldingPoint(gate.callsign, 100) == "T3" && engine.GetSnapshot(gate.callsign, 100).departureHoldingPoint == "T3",
        "the automatic HP and the route destination agree");
    preferred.holdingPointId = "T4"; engine.SetContext(gate.callsign, preferred);
    expect(engine.DepartureHoldingPoint(gate.callsign, 100) == "T4", "a manual HP overrides the profile preference");
    preferred.holdingPointId.clear(); preferred.preferredHoldingPointId = "T1"; engine.SetContext(gate.callsign, preferred);
    std::vector<std::string> supported, ppr;
    expect(engine.CompatibleHoldingPoints(gate.callsign, "RWY 8l", supported, &ppr) &&
        std::find(supported.begin(), supported.end(), "T3") != supported.end() &&
        std::find(ppr.begin(), ppr.end(), "T1") != ppr.end() &&
        std::find(ppr.begin(), ppr.end(), "T3") == ppr.end(),
        "HP catalog uses normalized runway IDs and marks manual PPR choices");
    const auto fallback = engine.DepartureHoldingPoint(gate.callsign, 100);
    expect(!fallback.empty() && fallback != "T1", "a PPR-only preference falls back to a legal access");
    expect(engine.DepartureHoldingPoint(gate.callsign, 121).empty(), "an expired route cannot supply a tag HP");

    Context arrival = context; arrival.movement = "arrival"; arrival.runway = "09L"; arrival.holdingPointId.clear();
    gate.callsign = "OFFLINEARR"; engine.SetContext(gate.callsign, arrival); engine.Observe(gate);
    expect(!engine.GetSnapshot(gate.callsign, 100).routeAvailable, "arrival destination stand is never guessed from current position");
    Context unknown = context; unknown.configuration.clear();
    gate.callsign = "UNKNOWNFLOW"; engine.SetContext(gate.callsign, unknown); engine.Observe(gate);
    expect(!engine.GetSnapshot(gate.callsign, 100).routeAvailable, "unknown flow cannot choose an arbitrary east or west route");

    Path standard;
    for (const auto& id : assigned.nodeIds) standard.nodes.push_back(data.nodeById.at(id));
    for (const auto& id : assigned.edgeIds) standard.edges.push_back(data.edgeById.at(id));
    data.Rebuild(standard);
    Match origin;
    for (double distance = 300; distance < standard.distance - 100; distance += 30) {
        const auto at = data.PointAt(standard, distance);
        if (!at.valid || data.edges[at.edge].kind != 0) continue;
        const auto matched = data.Associate(at.p, at.heading, 5.0, Path(), 0, 0, false);
        if (matched.valid && !matched.ambiguous && matched.edge == at.edge && matched.from == at.from && data.AllowArc(matched.edge, matched.from, context)) {
            const auto next = data.PointAt(standard, distance + 25.0);
            const double heading = std::atan2(next.p.y - at.p.y, next.p.x - at.p.x);
            const auto nextMatch = data.Associate(next.p, heading, 5.0, Path(), 0, 0, false);
            if (Distance(next.p, at.p) > 12 && nextMatch.valid && !nextMatch.ambiguous && nextMatch.edge == next.edge && nextMatch.from == next.from && data.AllowArc(nextMatch.edge, nextMatch.from, context)) { origin = at; break; }
        }
    }
    expect(origin.valid, "real directed taxiway supports cold-start fixture");
    if (origin.valid) {
        Sample taxi; taxi.callsign = "OFFLINETAXI"; taxi.sessionId = "cold"; taxi.sequence = 1; taxi.receivedAt = 200; taxi.altitudeFeet = 350; taxi.groundSpeedKnots = 10;
        const auto point = Geographic(origin.p); taxi.latitude = point.latitude; taxi.longitude = point.longitude;
        taxi.headingTrueDegrees = std::fmod(630.0 - origin.heading * 180.0 / Pi, 360.0);
        engine.SetContext(taxi.callsign, context); expect(engine.Observe(taxi), "cold taxi report accepted");
        expect(!engine.GetSnapshot(taxi.callsign, 200).routeAvailable, "a body heading alone cannot choose cold taxi direction during possible pushback");
        const auto next = data.PointAt(standard, origin.routeDistance + 25.0);
        const auto nextPoint = Geographic(next.p);
        taxi.latitude = nextPoint.latitude; taxi.longitude = nextPoint.longitude; taxi.sequence = 2; taxi.receivedAt = 205;
        // Deliberately keep the old fuselage heading; measured motion wins.
        expect(engine.Observe(taxi), "second independent cold taxi position accepted");
        const auto route = engine.GetSnapshot(taxi.callsign, 205);
        expect(route.routeAvailable, "already-taxiing departure has a legal route without a historical gate");
        if (route.routeAvailable && route.remainingRoute.size() > 1) {
            expect(Distance(Project(route.remainingRoute.front().latitude, route.remainingRoute.front().longitude), next.p) < .01, "cold route starts at measured position without a connector");
            expect(route.remainingRoute[1].nodeId == data.nodes[next.to].id, "cold route retains observed direction through the next intersection");
            expect(route.distanceRemainingMetres < assigned.distanceMetres, "cold route excludes historical gate geometry");
        }
        const auto retained = engine.GetSnapshot(taxi.callsign, 209);
        expect(std::abs(retained.distanceRemainingMetres - route.distanceRemainingMetres) < .001, "cold route does not advance on render frames");
    }
    // Generate independent movements on graph arcs, without a replay or a live provider.
    const auto pointOn = [&](const Edge& edge, double fraction) {
        const auto a = data.nodes[edge.from].p, b = data.nodes[edge.to].p;
        return Point{ a.x + fraction * (b.x - a.x), a.y + fraction * (b.y - a.y) };
    };
    const auto report = [&](const std::string& id, int seq, Point p, double knots, double heading) {
        Sample s; s.callsign = id; s.sessionId = "tracking"; s.altitudeFeet = 350;
        s.sequence = seq; s.receivedAt = 500 + seq * 5; s.headingTrueDegrees = heading; s.groundSpeedKnots = knots;
        const auto geo = Geographic(p); s.latitude = geo.latitude; s.longitude = geo.longitude;
        expect(engine.Observe(s), id + " accepts a fresh report");
        return engine.GetSnapshot(id, s.receivedAt);
    };
    Context west = context; west.configuration = "west"; west.runway = "26R"; west.holdingPointId = "T9";
    const auto& p2 = data.edges.at(data.edgeById.at("osm:179458121:11"));
    engine.SetContext("PUSH", west);
    for (int i = 0; i < 4; ++i) {
        const auto reverse = report("PUSH", i, pointOn(p2, .2 + .12 * i), 4, 85);
        expect(!reverse.routeAvailable && !reverse.offTrackAlert, "sub-12m reverse reports cannot assign a backwards route");
    }
    const auto stopped = report("PUSH", 4, pointOn(p2, .56), 0, 85);
    expect(stopped.routeAvailable && !stopped.offTrackDeviation && stopped.remainingRoute.size() >= 2
        && stopped.remainingRoute[1].nodeId == data.nodes[p2.from].id, "after a measured push the route faces forward at rest");

    Context pushingK = west; pushingK.standId = "K05"; pushingK.pushback = true;
    engine.SetContext("K05PUSH", pushingK);
    const auto& parking = data.edges.at(data.edgeById.at("osm:170956098:0"));
    const auto& adjacent = data.edges.at(data.edgeById.at("osm:170948209:0"));
    report("K05PUSH", 1, pointOn(parking, 1), 0, 265);
    for (int seq = 2; seq <= 6; ++seq) {
        const auto tug = report("K05PUSH", seq, pointOn(adjacent, 1.0 - .2 * (seq - 1)), 9, 265);
        expect(tug.dataQuality == "PUSHBACK" && !tug.offTrackAlert && !tug.offTrackDeviation,
            "K05 reverse push near the K01 lead-in must not raise OFF TRACK");
    }
    pushingK.pushback = false;
    engine.SetContext("K05PUSH", pushingK);
    const auto& e5 = data.edges.at(data.edgeById.at("osm:222951655:5"));
    const auto resumed = report("K05PUSH", 7, pointOn(e5, .25), 7, 355);
    expect(resumed.routeAvailable && !resumed.offTrackAlert && resumed.remainingRoute.size() >= 2 &&
        resumed.remainingRoute[1].nodeId == data.nodes[e5.from].id, "K05 resumes forward monitoring toward TK1 on E5");

    Context vacated = west;
    vacated.movement = "arrival"; vacated.runway = "26L"; vacated.holdingPointId.clear();
    const auto& t6 = data.edges.at(data.edgeById.at("osm:222951680:1"));
    engine.SetContext("T6NORTH", vacated);
    report("T6NORTH", 1, pointOn(t6, .95), 7, 355);
    report("T6NORTH", 2, pointOn(t6, .55), 7, 355);
    report("T6NORTH", 3, pointOn(t6, .5), 0, 355);
    vacated.standId = "K59";
    engine.SetContext("T6NORTH", vacated);
    const auto exitRoute = engine.GetSnapshot("T6NORTH", 515);
    expect(exitRoute.routeAvailable && exitRoute.remainingRoute.size() > 1 &&
        exitRoute.remainingRoute[1].nodeId == data.nodes[t6.from].id &&
        exitRoute.taxiwayRoute.rfind("T6 RT3 R ", 0) == 0, "Stopped T6 arrival to K59 keeps its northbound direction: " + exitRoute.taxiwayRoute + exitRoute.routeMessage);

    Context inbound = west; inbound.movement = "arrival"; inbound.runway = "26L"; inbound.profile = { "A388", 79.75, 72.73 };
    const auto& r = data.edges.at(data.edgeById.at("osm:170606401:19"));
    engine.SetContext("INBOUND", inbound);
    report("INBOUND", 1, pointOn(r, .3), 12, 85);
    expect(!report("INBOUND", 2, pointOn(r, .4), 12, 85).routeAvailable, "an arrival on R still requires an assigned stand");
    for (const std::string id : { "L33", "L39" }) {
        inbound.standId = id; engine.SetContext("INBOUND", inbound);
        const auto taxiIn = engine.GetSnapshot("INBOUND", 510);
        expect(taxiIn.routeAvailable && taxiIn.departureHoldingPoint.empty() && taxiIn.remainingRoute.size() >= 2
            && taxiIn.remainingRoute.back().nodeId == data.nodes[data.locations.at("stand:" + id).node].id
            && Distance(Project(taxiIn.remainingRoute.front().latitude, taxiIn.remainingRoute.front().longitude), pointOn(r, .4)) < .01,
            "a late A388 stand assignment on R starts at the aircraft and terminates at " + id);
    }

    west.runway = "27L"; west.holdingPointId = "Q4";
    const auto& q20 = data.edges.at(data.edgeById.at("osm:180353528:0"));
    engine.SetContext("PARKED", west);
    for (int i = 1; i <= 3; ++i) {
        const auto parked = report("PARKED", i, pointOn(q20, .9), 0, 355);
        expect(parked.routeAvailable && !parked.suspectedOffTrack && !parked.offTrackDeviation,
            "a unique parking lead-in distinguishes adjacent Q20/Q21 endpoints without an off-track alert");
    }

    west.standId = "Q19";
    const auto& q4 = data.edges.at(data.edgeById.at("osm:222948637:3"));
    engine.SetContext("LINEUP", west);
    const auto approach = report("LINEUP", 1, pointOn(q4, .6), 9, 335);
    expect(approach.routeAvailable && approach.distanceRemainingMetres > 5, "the route includes the assigned Q4 hold");
    for (int i = 2; i < 6; ++i) {
        const auto lineUp = report("LINEUP", i, pointOn(q4, 1.5 - i), 10, 335);
        expect(lineUp.distanceRemainingMetres < .01 && !lineUp.suspectedOffTrack && !lineUp.offTrackDeviation,
            "crossing the assigned hold ends taxi monitoring even between reports");
    }
    return failures;
}
