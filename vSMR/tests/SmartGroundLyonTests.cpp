#include "SmartGroundLyonTests.hpp"
#include "smart_ground/SmartGroundInternal.hpp"
#include "shared/JsonDocument.hpp"
#include <algorithm>
#include <fstream>
#include <iterator>

// LFLL uses the same engine as LFPG with its own data: network, directions,
// wingspan limits, holding points and origin all come from the airport.
std::vector<std::string> RunSmartGroundLyonTests(const std::filesystem::path& root)
{
    using namespace VsmrSmartGround;
    std::vector<std::string> failures;
    const auto expect = [&](bool condition, const std::string& message) { if (!condition) failures.push_back("Smart Ground LFLL: " + message); };
    const auto dataRoot = root / "vSMR" / "data" / "SmartGround";

    const Airport* const lyon = FindAirport("LFLL");
    expect(lyon != nullptr && FindAirport("LFPO") == nullptr && FindAirport("") == nullptr, "only airports with data are supported");
    if (lyon == nullptr) return failures;
    expect(lyon->ConfigurationOf("35L") == "north" && lyon->ConfigurationOf("17R") == "south" && lyon->ConfigurationOf("08L").empty(), "runways give the direction in use");
    expect(FindAirport("LFPG")->ConfigurationOf("26R") == "west" && FindAirport("LFPG")->ConfigurationOf("09L") == "east", "LFPG keeps its directions");
    expect(lyon->Contains(45.7236, 5.0840, 821.0) && !lyon->Contains(49.0097, 2.5479, 390.0) && !lyon->Contains(45.7236, 5.0840, 2500.0), "surface area follows the airport");

    Data data;
    try { data.Load(dataRoot.u8string(), *lyon); } catch (const std::exception& e) { failures.push_back(e.what()); return failures; }
    const auto intent = [](const std::string& movement, const std::string& runway, const std::string& type) {
        Context context; context.airport = "LFLL"; context.configuration = runway[0] == '3' ? "north" : "south";
        context.movement = movement; context.runway = runway; context.profile.typeCode = type;
        return context;
    };
    const auto names = [&](const Path& path) {
        std::string result, last;
        for (const int edge : path.edges) {
            const std::string name = TaxiwayName(data.edges[edge]);
            if (name.empty() || name == last) continue;
            result += (result.empty() ? "" : " ") + name; last = name;
        }
        return result;
    };
    const auto route = [&](const std::string& access, const std::string& stand, const std::string& type) {
        const bool departure = access.rfind("departure", 0) == 0;
        const std::string operation = "operation:" + access, gate = "stand:" + stand;
        const auto context = intent(departure ? "departure" : "arrival", access.substr(access.find(':') + 1, 3), type);
        const int hold = data.locations.at(operation).node, parking = data.locations.at(gate).node;
        const Path path = departure ? data.Search(parking, hold, context, gate, operation) : data.Search(hold, parking, context, operation, gate);
        expect(path.empty() || data.Validate(path, context), access + " " + stand + " breaks no rule");
        return path;
    };

    std::ifstream input(root / "vSMR" / "tests" / "fixtures" / "smart_ground_lfll_routes.json", std::ios::binary);
    const std::string json((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    rapidjson::Document expected; VsmrJson::ParseDocument(expected, json);
    expect(!expected.HasParseError() && expected.IsObject() && expected.HasMember("routes"), "read the expected routes");
    if (expected.HasParseError() || !expected.IsObject() || !expected.HasMember("routes")) return failures;
    std::size_t stands = 0;
    for (const auto& location : data.locations) stands += location.second.kind == 1 ? 1 : 0;
    for (const auto& access : expected["routes"].GetObject()) {
        expect(access.value.MemberCount() == stands, std::string(access.name.GetString()) + " covers every stand");
        for (const auto& stand : access.value.GetObject()) {
            const std::string found = names(route(access.name.GetString(), stand.name.GetString(), "A320"));
            expect(found == stand.value.GetString(), std::string(access.name.GetString()) + " " + stand.name.GetString() + " goes via " + stand.value.GetString() + ", not " + found);
        }
    }

    // Rapid exits lead away from the runway only.
    const auto departure = intent("departure", "35L", "A320"), arrival = intent("arrival", "35R", "A320");
    for (const char* exit : { "V4", "V5", "V6", "V8" }) {
        int count = 0;
        for (std::size_t i = 0; i < data.edges.size(); ++i) {
            const auto& edge = data.edges[i];
            if (TaxiwayName(edge) != exit) continue;
            ++count;
            for (const Context* context : { &departure, &arrival })
                expect(data.AllowArc(static_cast<int>(i), edge.from, *context) != data.AllowArc(static_cast<int>(i), edge.to, *context), std::string(exit) + " is one-way");
        }
        expect(count > 0, std::string(exit) + " is in the network");
    }

    // The aircraft catalogue decides which taxiways are wide enough.
    const auto open = [&](const char* taxiway, const char* type) {
        const auto context = intent("arrival", "35R", type);
        return std::any_of(data.edges.begin(), data.edges.end(), [&](const Edge& edge) {
            const int index = static_cast<int>(&edge - data.edges.data());
            return TaxiwayName(edge) == taxiway && (data.AllowArc(index, edge.from, context) || data.AllowArc(index, edge.to, context));
        });
    };
    expect(open("TN1", "A320") && !open("TN1", "B77W") && open("TD", "B77W") && !open("TD", "A388") && open("TL", "A388") && open("R3", "A388") && !open("R1", "A388"), "wingspan and code F limits");
    expect(names(route("departure:35L:A9", "C42", "B77W")) == "R2 TL T A9", "a wide-body leaves C42 through TL");

    Engine engine; std::string error;
    expect(!engine.Load(dataRoot.u8string(), error, "LFPO") && !engine.IsReady() && error.find("LFPO") != std::string::npos, "an airport without data is refused");
    expect(engine.Load(dataRoot.u8string(), error, "LFLL"), "load LFLL: " + error);
    auto context = intent("departure", "35L", "A320"); context.standId = "C42"; context.holdingPointId = "A9"; context.profile = { "A320", 35.8, 37.57 };
    engine.SetContext("LYON1", context);
    const auto& gate = data.nodes[data.locations.at("stand:C42").node];
    Sample sample; sample.callsign = "LYON1"; sample.sessionId = "session-1"; sample.sequence = 1; sample.receivedAt = 100.0; sample.latitude = gate.latitude; sample.longitude = gate.longitude; sample.altitudeFeet = 821;
    expect(engine.Observe(sample), "accept a report at LFLL");
    const auto parked = engine.GetSnapshot("LYON1", 100.0);
    expect(parked.routeAvailable && parked.departureHoldingPoint == "A9" && parked.remainingRoute.size() > 3, "route from the stand: " + parked.routeMessage);
    if (parked.remainingRoute.size() > 3) {
        const auto& first = parked.remainingRoute.front(), & last = parked.remainingRoute.back();
        expect(Distance(Project(first.latitude, first.longitude, *lyon), gate.p) < 5.0 && Distance(Project(last.latitude, last.longitude, *lyon), data.nodes[data.locations.at("operation:departure:35L:A9").node].p) < 5.0, "the drawn route uses the LFLL origin");
    }
    const Path path = route("departure:35L:A9", "C42", "A320");
    for (int report = 1; report <= 6 && !path.empty(); ++report) {
        const Match position = data.PointAt(path, report * 25.0); const RoutePoint geographic = Geographic(position.p, *lyon);
        sample.sequence = static_cast<std::uint64_t>(report + 1); sample.receivedAt = 100.0 + report * 5.0; sample.latitude = geographic.latitude; sample.longitude = geographic.longitude;
        sample.headingTrueDegrees = std::fmod(450.0 - position.heading * 180.0 / Pi, 360.0); sample.groundSpeedKnots = 10;
        expect(engine.Observe(sample), "accept taxi reports");
    }
    const auto moving = engine.GetSnapshot("LYON1", 130.0);
    expect(moving.routeAvailable && !moving.offTrackAlert && moving.distanceRemainingMetres < parked.distanceRemainingMetres - 100.0, "progress along the route");
    Context elsewhere = context; elsewhere.airport = "LFPG";
    engine.SetContext("PARIS1", elsewhere); sample.callsign = "PARIS1"; sample.sequence = 1; engine.Observe(sample);
    expect(!engine.GetSnapshot("PARIS1", 130.0).routeAvailable, "no route for the intent of another airport");
    expect(engine.Load(dataRoot.u8string(), error) && !engine.GetSnapshot("LYON1", 131.0).routeAvailable, "loading LFPG again drops the LFLL tracks");
    return failures;
}
