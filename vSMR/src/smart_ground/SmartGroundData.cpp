#include "smart_ground/SmartGroundInternal.hpp"
#include "shared/JsonDocument.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <numeric>
#include <stdexcept>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")

namespace VsmrSmartGround
{
namespace
{
using Json = rapidjson::Value;
std::string Text(const Json& v, const char* key, const std::string& fallback = {}) { return v.IsObject() && v.HasMember(key) && v[key].IsString() ? v[key].GetString() : fallback; }
double Number(const Json& v, const char* key, double fallback = 0.0) { return v.IsObject() && v.HasMember(key) && v[key].IsNumber() ? v[key].GetDouble() : fallback; }
bool Boolean(const Json& v, const char* key, bool fallback = false) { return v.IsObject() && v.HasMember(key) && v[key].IsBool() ? v[key].GetBool() : fallback; }
const Json& Array(const Json& v, const char* key) { static const Json empty(rapidjson::kArrayType); if (!v.IsObject()) throw std::runtime_error("Expected Smart Ground object"); if (v.HasMember(key) && !v[key].IsArray()) throw std::runtime_error("Expected Smart Ground array"); return v.HasMember(key) ? v[key] : empty; }
void CheckArrays(const Json& value)
{
    if (value.IsObject()) for (auto member = value.MemberBegin(); member != value.MemberEnd(); ++member) {
        const std::string key = member->name.GetString();
        const bool strings = key == "edgeIds" || key == "standIds" || key == "portalEdgeIds" || key == "originPortalEdgeIds" || key == "destinationPortalEdgeIds" || key == "originZoneIds" || key == "destinationZoneIds" || key == "destinationNodeIds" || key == "runways" || key == "preferredAxisIds" || key == "firstMainAxisIds" || key == "lastMainAxisIds" || key == "sourceIds" || key == "typeCodes" || key == "excludedTypeCodes";
        if (strings) { if (!member->value.IsArray()) throw std::runtime_error("Invalid identifier array"); for (const auto& item : member->value.GetArray()) if (!item.IsString()) throw std::runtime_error("Invalid identifier array value"); }
        if (key == "requiredAxisGroups") { if (!member->value.IsArray()) throw std::runtime_error("Invalid axis groups"); for (const auto& group : member->value.GetArray()) { if (!group.IsArray()) throw std::runtime_error("Invalid axis group"); for (const auto& item : group.GetArray()) if (!item.IsString()) throw std::runtime_error("Invalid axis identifier"); } }
        if (key == "airportFlags" && member->value.IsArray()) for (const auto& item : member->value.GetArray()) if (!item.IsString() && !item.IsObject()) throw std::runtime_error("Invalid airport flag");
        CheckArrays(member->value);
    } else if (value.IsArray()) for (const auto& item : value.GetArray()) CheckArrays(item);
}
std::string GraphDigest(const Json& operations, const Json& corridors, const Json& aircraft)
{
    if (!operations.HasMember("dataSha256") && !corridors.HasMember("dataSha256") && !aircraft.HasMember("dataSha256")) return {};
    std::string expected;
    for (const auto* document : { &operations, &corridors, &aircraft }) {
        if (!document->HasMember("dataSha256") || !(*document)["dataSha256"].IsString() ||
            (*document)["dataSha256"].GetStringLength() != 64) throw std::runtime_error("Missing or invalid Smart Ground dataSha256");
        auto value = Text(*document, "dataSha256");
        for (auto& c : value) if (c >= 'A' && c <= 'F') c = static_cast<char>(c - 'A' + 'a');
        if (value.size() != 64 || value.find_first_not_of("0123456789abcdef") != std::string::npos)
            throw std::runtime_error("Invalid Smart Ground dataSha256");
        if (!expected.empty() && expected != value) throw std::runtime_error("Smart Ground manifests refer to different graphs");
        expected = std::move(value);
    }
    return expected;
}

void VerifyGraph(std::string& bytes, const std::string& expected)
{
    // Hash the same bytes we parse. Normalize only Git's CRLF line endings.
    if (bytes.find('\r') != std::string::npos) {
        std::size_t next = 0;
        for (std::size_t i = 0; i < bytes.size(); ++i)
            if (bytes[i] != '\r' || i + 1 == bytes.size() || bytes[i + 1] != '\n') bytes[next++] = bytes[i];
        bytes.resize(next);
    }
    std::array<unsigned char, 32> digest{};
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, reinterpret_cast<PUCHAR>(bytes.data()), static_cast<ULONG>(bytes.size()),
        digest.data(), static_cast<ULONG>(digest.size())) < 0) throw std::runtime_error("Could not verify Smart Ground graph");
    constexpr char hex[] = "0123456789abcdef";
    for (std::size_t i = 0; i < digest.size(); ++i)
        if (hex[digest[i] >> 4] != expected[i * 2] || hex[digest[i] & 15] != expected[i * 2 + 1])
            throw std::runtime_error("Smart Ground graph does not match the LFPG manifests");
}

rapidjson::Document Read(const std::filesystem::path& directory, const char* name, const std::string& expected = {})
{
    std::ifstream input(directory / name, std::ios::binary); if (!input) throw std::runtime_error(std::string("Missing Smart Ground data: ") + name);
    input.seekg(0, std::ios::end); const std::streamoff length = input.tellg();
    if (length < 0 || length > 64 * 1024 * 1024) throw std::runtime_error("Smart Ground JSON exceeds input limit");
    input.seekg(0); std::string bytes(static_cast<std::size_t>(length), '\0'); input.read(bytes.data(), length);
    if (!input && length) throw std::runtime_error("Could not read complete Smart Ground JSON");
    if (!expected.empty()) VerifyGraph(bytes, expected);
    rapidjson::Document document; VsmrJson::ParseDocument(document, bytes);
    if (document.HasParseError() || !document.IsObject()) throw std::runtime_error(std::string("Invalid Smart Ground JSON: ") + name);
    CheckArrays(document);
    return document;
}
template<class Map> int Lookup(const Map& map, const std::string& id) { const auto found = map.find(id); if (found == map.end()) throw std::runtime_error("Unknown Smart Ground geometry reference: " + id); return found->second; }
std::uint64_t Cell(int x, int y) { return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32) | static_cast<std::uint32_t>(y); }
std::uint32_t ZoneMask(const Json& values, const std::unordered_map<std::string, int>& ids) { std::uint32_t result = 0; for (const auto& value : values.GetArray()) result |= std::uint32_t(1) << Lookup(ids, value.GetString()); return result; }
std::uint64_t AxisMask(const Json& values, const std::unordered_map<std::string, int>& ids) { std::uint64_t result = 0; for (const auto& value : values.GetArray()) result |= std::uint64_t(1) << Lookup(ids, value.GetString()); return result; }

std::string StandCode(std::string name)
{
    name.erase(std::remove_if(name.begin(), name.end(), [](char c) { return c == ' ' || c == '\t'; }), name.end());
    for (auto& c : name) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    if (name.compare(0, 6, "STAND:") == 0) name.erase(0, 6);
    return name;
}

// Only toggle padding on one-digit stand numbers. Never drop a suffix
// or split a combined stand (e.g. S06B and U01/U02).
std::string AlternateStandCode(std::string code)
{
    const auto at = code.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ");
    if (!at || at == std::string::npos) return {};
    const auto number = at + (code[at] == '0' ? 1 : 0);
    if (number >= code.size() || code[number] < '1' || code[number] > '9') return {};
    if (code.size() > number + 1 && (code.size() != number + 2 || code.back() < 'A' || code.back() > 'Z')) return {};
    if (number == at) code.insert(at, 1, '0');
    else code.erase(at, 1);
    return code;
}

using StandLabels = std::unordered_map<std::string, Point>;
constexpr double StandLabelRadius = 20.0;

void BindParkingNodes(Data& data, const StandLabels& labels, const Json& operations)
{
    // At R the imported endpoints are coarse apron junctions (R5 and R6
    // even share one). At I, five spur names repeat on separate branches
    // and one lead-in is unnamed. Only use these reviewed graph vertices
    // while the label, spur and ownership still agree. Never draw a link.
    std::unordered_set<std::string> seenLabels, seenNodes;
    for (const auto& binding : Array(operations, "standBindings").GetArray()) {
        const auto code = Text(binding, "label"), nodeId = Text(binding, "nodeId"), spur = Text(binding, "spur");
        if (code.empty() || code != StandCode(code) || nodeId.empty() || spur.empty() ||
            !binding.HasMember("junction") || !binding["junction"].IsBool() ||
            !seenLabels.insert(code).second || !seenNodes.insert(nodeId).second)
            throw std::runtime_error("Invalid or duplicate Smart Ground stand binding");
        const bool junction = Boolean(binding, "junction");
        const auto label = labels.find(code);
        const auto node = data.nodeById.find(nodeId);
        const auto labelId = "stand:" + code;
        if (label == labels.end() || node == data.nodeById.end() || data.locations.count(labelId)) continue;
        const auto& vertex = data.nodes[node->second];
        if (Distance(vertex.p, label->second) > StandLabelRadius || vertex.edges.size() != (junction ? 2U : 1U)) continue;
        if (std::any_of(vertex.edges.begin(), vertex.edges.end(), [&](int index) {
            return data.edges[index].kind != 1 || data.edges[index].name != spur;
        })) continue;
        if (std::any_of(data.locations.begin(), data.locations.end(), [&](const auto& item) {
            return item.second.node == node->second;
        })) continue;
        const auto owner = data.locations.find("stand:" + spur);
        if (junction) {
            if (StandCode(spur) != code && StandCode(spur) != AlternateStandCode(code)) continue;
            if (owner == data.locations.end() || owner->second.kind != 1) continue;
            const auto& old = data.nodes[owner->second.node];
            if (old.parkingComponent != vertex.parkingComponent || Distance(old.p, label->second) <= StandLabelRadius) continue;
            owner->second.node = node->second;
        } else {
            if (std::any_of(labels.begin(), labels.end(), [&](const auto& item) {
                return item.first != code && Distance(item.second, vertex.p) <= StandLabelRadius;
            })) continue;
            if (spur != "Stand lead-in" && (owner == data.locations.end() ||
                owner->second.kind != 1 || data.nodes[owner->second.node].parkingComponent == vertex.parkingComponent)) continue;
            data.locations.emplace(labelId, Location{ labelId, code, node->second, 1 });
        }
    }
}

void IndexParking(Data& data, const Json& graph, const Json& operations)
{
    std::vector<int> parent(data.nodes.size());
    std::iota(parent.begin(), parent.end(), 0);
    const auto root = [&](int n) {
        while (parent[n] != n) { parent[n] = parent[parent[n]]; n = parent[n]; }
        return n;
    };
    for (const auto& edge : data.edges) if (edge.kind == 1) parent[root(edge.from)] = root(edge.to);
    for (const auto& edge : data.edges) if (edge.kind == 1)
        data.nodes[edge.from].parkingComponent = data.nodes[edge.to].parkingComponent = root(edge.from);

    StandLabels labels;
    for (const auto& label : Array(graph, "labels").GetArray()) {
        if (Text(label, "kind") != "stand") continue;
        const auto inserted = labels.emplace(StandCode(Text(label, "name")), Point{ Number(label, "x", Infinity), Number(label, "y", Infinity) });
        if (!inserted.second) inserted.first->second = { Infinity, Infinity };
    }
    BindParkingNodes(data, labels, operations);

    // Exclude isolated parking islands from routing. Retain the locations
    // for position matching so an aircraft there isn't put on a nearby spur.
    for (const auto& edge : data.edges) if (edge.kind == 0) parent[root(edge.from)] = root(edge.to);
    std::unordered_set<int> reachable;
    for (const auto& access : data.accesses) reachable.insert(root(access.node));
    for (const auto& [id, location] : data.locations) {
        if (location.kind != 1) continue;
        const auto code = StandCode(id);
        const auto label = labels.find(code);
        const bool valid = (reachable.empty() || reachable.count(root(location.node))) &&
            (id == "stand:" + code || label == labels.end() || Distance(label->second, data.nodes[location.node].p) <= StandLabelRadius);
        if (!data.standAliases.emplace(code, valid ? id : "").second) data.standAliases[code].clear();
    }
    for (const auto& [id, location] : data.locations) {
        if (location.kind != 1) continue;
        const auto code = StandCode(id);
        const auto alternate = AlternateStandCode(code);
        if (alternate.empty() || data.standAliases.count(alternate) || data.standAliases.at(code) != id) continue;
        const auto label = labels.find(alternate);
        if (label != labels.end() && Distance(label->second, data.nodes[location.node].p) > StandLabelRadius) continue;
        data.standAliases.emplace(alternate, id);
    }
}
}

std::string Data::ResolveStand(const std::string& id) const
{
    if (id.empty()) return {};
    const auto found = standAliases.find(StandCode(id));
    return found == standAliases.end() ? std::string() : found->second;
}

void Data::Load(const std::string& directory, const Airport& source)
{
    *this = Data();
    airport = &source;
    const std::string files = source.files;
    const auto path = std::filesystem::u8path(directory);
    const auto operations = Read(path, (files + "_operations.json").c_str()), corridors = Read(path, (files + "_corridors.json").c_str()), aircraft = Read(path, (files + "_aircraft_restrictions.json").c_str());
    const auto digest = GraphDigest(operations, corridors, aircraft);
    const auto graph = Read(path, (files + ".json").c_str(), digest);
    // Standalone, unversioned graphs have no manifest contract. A packaged
    // cycle must always pin all three rule sets to the same LFPG graph.
    if (graph.HasMember("metadata")) {
        const auto& meta = graph["metadata"];
        if (Text(meta, "airport") != source.icao || Number(meta, "schemaVersion") != 1)
            throw std::runtime_error("Invalid Smart Ground graph metadata");
        if (digest.empty()) throw std::runtime_error("Missing Smart Ground dataSha256");
        for (const auto* manifest : { &operations, &corridors, &aircraft })
            if (Number(*manifest, "version") != 1 || Array(*manifest, "edgeRules").Empty())
                throw std::runtime_error("Unsupported or incomplete Smart Ground rules");
    }
    // Replays and early reports sometimes carry only the type designator.
    // Use the same dimensions as the radar before applying the unknown-type fallback.
    for (const char* file : { "ICAO_Aircraft.json", "aircraft_types.json" }) {
        std::error_code error;
        if (!std::filesystem::is_regular_file(path.parent_path() / file, error)) continue;
        try {
            const auto catalogue = Read(path.parent_path(), file);
            for (auto item = catalogue.MemberBegin(); item != catalogue.MemberEnd(); ++item) {
                const double span = Number(item->value, "wingspan"), length = Number(item->value, "length");
                if (span > 0 && span <= 120 && length > 0 && length <= 120)
                    aircraftDimensions.emplace(item->name.GetString(), Profile{ item->name.GetString(), span, length });
            }
        } catch (const std::runtime_error&) { continue; } // Optional user catalogue.
        if (!aircraftDimensions.empty()) break;
    }
    for (const auto* document : { &operations, &corridors, &aircraft }) if (Text(*document, "airport") != airport->icao) throw std::runtime_error("Smart Ground airport manifest mismatch");
    for (const auto& value : Array(graph, "nodes").GetArray()) {
        Node node; node.id = Text(value, "id"); node.p = { Number(value, "x"), Number(value, "y") }; node.latitude = Number(value, "lat"); node.longitude = Number(value, "lon");
        if (node.id.empty() || nodeById.count(node.id) || !std::isfinite(node.p.x) || !std::isfinite(node.p.y)) throw std::runtime_error("Invalid Smart Ground node");
        nodeById[node.id] = static_cast<int>(nodes.size()); nodes.push_back(std::move(node));
    }
    // The outer T1 ring is digitised counterclockwise, the inner A3 chain
    // clockwise. Their two-way feeder shares the name A, so match the chains.
    Rule terminalOne; terminalOne.direction = 1;
    const int terminalOneRule = static_cast<int>(rules.size()); rules.push_back(terminalOne);
    for (const auto& value : Array(graph, "edges").GetArray()) {
        Edge edge; edge.id = Text(value, "id"); edge.name = Text(value, "name"); edge.from = Lookup(nodeById, Text(value, "from")); edge.to = Lookup(nodeById, Text(value, "to")); edge.length = Number(value, "length"); edge.sourceSegment = Text(value, "sourceSegmentId");
        const std::string kind = Text(value, "kind"); edge.kind = kind == "runway" ? 2 : kind == "parking_position" ? 1 : 0;
        // The eastbound P1 -> TA3 tangent lies inside the broad 2C apron polygon.
        // It is the junction connector, not an intermediate visit to terminal 2C.
        const auto way = Number(value, "sourceWayId");
        if (way == 179316367) edge.connector = true;
        if (way == 112636526 || way == 112642878 || way == 157180716 || way == 172859840) edge.rules.push_back(terminalOneRule);
        if (edge.id.empty() || edgeById.count(edge.id) || !std::isfinite(edge.length) || edge.length <= 0.0) throw std::runtime_error("Invalid Smart Ground edge");
        const int index = static_cast<int>(edges.size()); edgeById[edge.id] = index; nodes[edge.from].edges.push_back(index); nodes[edge.to].edges.push_back(index); edges.push_back(std::move(edge));
    }
    if (nodes.empty() || edges.empty()) throw std::runtime_error("Empty Smart Ground graph");
    auto locationsFrom = [&](const Json& document, const char* key) {
        for (const auto& value : Array(document, key).GetArray()) {
            Location location; location.id = Text(value, "id"); location.name = Text(value, "name");
            if (!value.HasMember("nodeId") || !value["nodeId"].IsString()) continue;
            location.node = Lookup(nodeById, value["nodeId"].GetString()); location.kind = Text(value, "kind") == "stand" ? 1 : 0;
            locations.emplace(location.id, std::move(location));
        }
    };
    locationsFrom(graph, "locations"); locationsFrom(operations, "operationalLocations");
    for (const auto* document : { &operations, &corridors }) if (document->HasMember("edgeNameOverrides") && (*document)["edgeNameOverrides"].IsObject())
        for (auto member = (*document)["edgeNameOverrides"].MemberBegin(); member != (*document)["edgeNameOverrides"].MemberEnd(); ++member) {
            const auto found = edgeById.find(member->name.GetString()); if (found != edgeById.end() && member->value.IsString()) edges[found->second].name = member->value.GetString();
        }
    for (const auto& value : Array(corridors, "axes").GetArray()) {
        const int index = static_cast<int>(axisIds.size()); if (index >= 63) throw std::runtime_error("Too many Smart Ground axes");
        const auto axisId = Text(value, "id");
        if (axisId.empty() || !axisIds.emplace(axisId, index).second) throw std::runtime_error("Invalid or duplicate Smart Ground axis");
        axisEdges.emplace_back();
        const std::string role = Text(value, "role");
        for (const auto& id : Array(value, "edgeIds").GetArray()) {
            const int e = Lookup(edgeById, id.GetString()); axisEdges.back().insert(e);
            if (role == "main") edges[e].mainAxes |= std::uint64_t(1) << index;
            if (role == "connector") edges[e].connector = true;
            if (role == "apron") edges[e].apron = true;
            // Above 1, the axis is only chosen when it saves that much distance.
            edges[e].weight = (std::max)(edges[e].weight, Number(value, "weight", 1.0));
        }
    }
    for (const auto& value : Array(corridors, "zones").GetArray()) {
        const int index = static_cast<int>(zoneIds.size()); if (index >= 31) throw std::runtime_error("Too many Smart Ground zones");
        const auto zoneId = Text(value, "id");
        if (zoneId.empty() || !zoneIds.emplace(zoneId, index).second) throw std::runtime_error("Invalid or duplicate Smart Ground zone");
        zonePortals.emplace_back();
        for (const auto& id : Array(value, "edgeIds").GetArray()) edges[Lookup(edgeById, id.GetString())].zones |= std::uint32_t(1) << index;
        for (const auto& id : Array(value, "portalEdgeIds").GetArray()) zonePortals.back().insert(Lookup(edgeById, id.GetString()));
    }
    for (const auto& value : Array(corridors, "specialAreas").GetArray()) for (const auto& id : Array(value, "edgeIds").GetArray()) {
        auto& edge = edges[Lookup(edgeById, id.GetString())];
        // SE4 is barred to through traffic. Its final southbound leg also
        // connects R directly to T12, after the last upstream exit at RT11.
        edge.t12Access = !edge.excluded && Text(value, "id") == "deicing:SE4" && Text(value, "restriction") == "no-normal-transit" && edge.name == "RT15";
        edge.excluded = true;
    }
    auto readRule = [&](const Json& value, bool conditional) {
        Rule rule; rule.configuration = ConfigurationMask(Text(value, "configuration", "both")); rule.movement = MovementMask(Text(value, "movement", "both"));
        const auto direction = Text(value, "direction"); rule.direction = direction == "forward" ? 1 : direction == "reverse" ? -1 : 0; rule.conditional = conditional;
        if (conditional && value.HasMember("condition")) {
            const auto& condition = value["condition"];
            if (!condition.IsObject()) throw std::runtime_error("Invalid Smart Ground condition");
            for (auto member = condition.MemberBegin(); member != condition.MemberEnd(); ++member) {
                const std::string key = member->name.GetString();
                if (key != "typeCodes" && key != "excludedTypeCodes" && key != "wingspanMetres" && key != "airportFlags")
                    throw std::runtime_error("Unsupported Smart Ground condition: " + key);
            }
            for (const auto& type : Array(condition, "typeCodes").GetArray()) rule.condition.types.emplace_back(type.GetString());
            for (const auto& type : Array(condition, "excludedTypeCodes").GetArray()) rule.condition.excludedTypes.emplace_back(type.GetString());
            if (condition.HasMember("wingspanMetres")) {
                const auto& bounds = condition["wingspanMetres"];
                if (!bounds.IsObject()) throw std::runtime_error("Invalid Smart Ground wingspan limits");
                for (auto bound = bounds.MemberBegin(); bound != bounds.MemberEnd(); ++bound) {
                    const std::string key = bound->name.GetString();
                    if (!bound->value.IsNumber() || (key != "gt" && key != "gte" && key != "lt" && key != "lte"))
                        throw std::runtime_error("Invalid Smart Ground wingspan limit");
                }
                rule.condition.gt = Number(bounds, "gt", -Infinity); rule.condition.gte = Number(bounds, "gte", -Infinity); rule.condition.lt = Number(bounds, "lt", Infinity); rule.condition.lte = Number(bounds, "lte", Infinity);
            }
            for (const auto& flag : Array(condition, "airportFlags").GetArray()) {
                if (!flag.IsString()) throw std::runtime_error("Invalid Smart Ground conditional flag");
                const std::string name = flag.GetString();
                if (name == "colored-dual-axis") rule.condition.flags |= 1;
                else if (name == "southwest-deicing-occupied") rule.condition.flags |= 2;
                else throw std::runtime_error("Unsupported Smart Ground conditional flag");
            }
        }
        return rule;
    };
    for (const auto* document : { &operations, &corridors, &aircraft }) for (const auto& value : Array(*document, "edgeRules").GetArray()) {
        // AVISO contains local directions as well as advisory arrows that can
        // conflict with the main flows. Use the former only on these connectors.
        const bool localDirection = document == &operations && !Boolean(value, "authoritative", true);
        if (localDirection && Text(value, "id").rfind("arrow:", 0) != 0) continue;
        const int index = static_cast<int>(rules.size());
        for (const auto& id : Array(value, "edgeIds").GetArray()) {
            auto& edge = edges[Lookup(edgeById, id.GetString())];
            if (localDirection && edge.name != "P2" && edge.name != "E5" && edge.name != "E6") continue;
            if (rules.size() == static_cast<std::size_t>(index)) rules.push_back(readRule(value, document == &aircraft));
            edge.rules.push_back(index);
        }
    }
    for (const auto* document : { &operations, &aircraft }) for (const auto& value : Array(*document, "turnRules").GetArray()) {
        Turn turn; turn.incoming = Lookup(edgeById, Text(value, "fromEdgeId")); turn.outgoing = Lookup(edgeById, Text(value, "toEdgeId")); turn.rule = readRule(value, document == &aircraft);
        turns[Lookup(nodeById, Text(value, "viaNodeId"))].push_back(std::move(turn));
    }
    for (const auto& value : Array(operations, "clearanceRules").GetArray()) {
        Checkpoint checkpoint; const auto incoming = Text(value, "fromEdgeId"), outgoing = Text(value, "toEdgeId");
        if (!incoming.empty()) checkpoint.incoming = Lookup(edgeById, incoming); if (!outgoing.empty()) checkpoint.outgoing = Lookup(edgeById, outgoing);
        checkpoint.rule = readRule(value, false); checkpoints[Lookup(nodeById, Text(value, "nodeId"))].push_back(checkpoint);
    }
    for (const auto& value : Array(operations, "runwayAccess").GetArray()) {
        Access access; access.locationId = Text(value, "locationId"); access.runway = Text(value, "runway"); access.role = Text(value, "role"); access.ppr = Boolean(value, "pprRequired");
        const auto location = locations.find(access.locationId); if (location == locations.end()) throw std::runtime_error("Unknown Smart Ground runway access"); access.node = location->second.node;
        access.configuration = ConfigurationMask(airport->ConfigurationOf(access.runway)); accesses.push_back(std::move(access));
    }
    for (const auto& value : Array(corridors, "flowPolicies").GetArray()) {
        Policy policy; policy.id = Text(value, "id"); policy.configuration = ConfigurationMask(Text(value, "configuration", "both")); policy.movement = MovementMask(Text(value, "movement")); policy.priority = static_cast<int>(Number(value, "priority"));
        policy.originZones = ZoneMask(Array(value, "originZoneIds"), zoneIds); policy.destinationZones = ZoneMask(Array(value, "destinationZoneIds"), zoneIds);
        for (const auto& runway : Array(value, "runways").GetArray()) policy.runways.insert(runway.GetString());
        for (const auto& id : Array(value, "destinationNodeIds").GetArray()) policy.destinationNodes.insert(Lookup(nodeById, id.GetString()));
        for (const auto& id : Array(value, "originPortalEdgeIds").GetArray()) policy.originPortals.insert(Lookup(edgeById, id.GetString()));
        for (const auto& id : Array(value, "destinationPortalEdgeIds").GetArray()) policy.destinationPortals.insert(Lookup(edgeById, id.GetString()));
        for (const auto& group : Array(value, "requiredAxisGroups").GetArray()) policy.requiredAxes.push_back(AxisMask(group, axisIds));
        policy.preferred = AxisMask(Array(value, "preferredAxisIds"), axisIds); policy.first = AxisMask(Array(value, "firstMainAxisIds"), axisIds); policy.last = AxisMask(Array(value, "lastMainAxisIds"), axisIds);
        policy.mainRequired = Boolean(value, "requireMainAxis"); policy.differentZones = Boolean(value, "differentZonesOnly"); policies.push_back(std::move(policy));
    }
    std::sort(policies.begin(), policies.end(), [](const Policy& a, const Policy& b) { return a.priority != b.priority ? a.priority > b.priority : a.id < b.id; });
    IndexParking(*this, graph, operations);
    for (const auto& zone : Array(corridors, "zones").GetArray()) {
        const auto index = Lookup(zoneIds, Text(zone, "id"));
        for (const auto& id : Array(zone, "standIds").GetArray()) {
            const auto found = locations.find(ResolveStand(id.GetString()));
            if (found != locations.end()) found->second.zones |= std::uint32_t(1) << index;
        }
    }
    for (std::size_t i = 0; i < edges.size(); ++i) {
        const auto& edge = edges[i]; const auto a = nodes[edge.from].p, b = nodes[edge.to].p;
        for (int x = static_cast<int>(std::floor((std::min)(a.x, b.x) / 100.0)); x <= static_cast<int>(std::floor((std::max)(a.x, b.x) / 100.0)); ++x)
            for (int y = static_cast<int>(std::floor((std::min)(a.y, b.y) / 100.0)); y <= static_cast<int>(std::floor((std::max)(a.y, b.y) / 100.0)); ++y) cells[Cell(x, y)].push_back(static_cast<int>(i));
    }
    // Both the painted label and the physical hold are click targets. Prefer
    // surveyed graph nodes; some apron holds only have an AVISO label.
    const auto xy = [](const Json& value) {
        return Point{ Number(value, "x", Infinity), Number(value, "y", Infinity) };
    };
    std::unordered_map<std::string, std::vector<Point>> connectorLabels;
    for (const auto& label : Array(graph, "labels").GetArray()) {
        const auto name = Text(label, "name");
        if (Text(label, "kind") == "taxiway" && !name.empty())
            connectorLabels[name].push_back(xy(label));
    }
    // CAT I and CAT III can share a connector name. Give the painted
    // connector to the operational node, retaining each actual hold as
    // a separate physical target. AVISO labels can be offset by almost 90 m.
    std::unordered_set<int> operationalHolds;
    for (const auto& location : Array(operations, "operationalLocations").GetArray()) {
        if (Text(location, "kind") != "holding_point") continue;
        const auto found = nodeById.find(Text(location, "nodeId"));
        const auto name = Text(location, "connector");
        if (found == nodeById.end() || name.empty() || operationalHolds.count(found->second)) continue;
        const Point hold = nodes[found->second].p;
        Point label = hold;
        double nearest = 100.0;
        const auto labels = connectorLabels.find(name);
        if (labels != connectorLabels.end()) {
            for (auto point : labels->second) {
                const double distance = Distance(hold, point);
                if (distance < nearest) { label = point; nearest = distance; }
            }
        }
        const auto before = stops.size();
        AddStop(name, label, hold, found->second);
        if (stops.size() != before) operationalHolds.insert(found->second);
    }
    std::unordered_set<std::string> usedHolds;
    for (const auto& label : Array(graph, "labels").GetArray()) {
        const auto name = Text(label, "name");
        const auto point = xy(label);
        if (name.size() == 8 && name.compare(0, 7, "MIDDLE ") == 0 && name.back() >= '1' && name.back() <= '4') {
            AddStop(name, point, point);
            continue;
        }
        if (Text(label, "kind") != "taxiway") continue;
        const bool apron = name.size() == 3 && name[0] == 'T' && name[1] >= 'A' && name[1] <= 'Z'
            && name[2] >= '0' && name[2] <= '9';
        if (!apron && name != "CARGO 1" && name != "CARGO 2") continue;
        const Json* match = nullptr;
        double nearest = 65.0;
        for (const auto& hold : Array(graph, "locations").GetArray()) {
            if (Text(hold, "kind") != "holding_point") continue;
            const auto key = Text(hold, "name");
            if (key != name && key.rfind("HP ", 0) != 0) continue;
            const double distance = Distance(point, xy(hold));
            if (distance >= nearest) continue;
            const auto node = nodeById.find(Text(hold, "nodeId"));
            if (node != nodeById.end() && operationalHolds.count(node->second)) continue;
            nearest = distance; match = &hold;
        }
        if (match) usedHolds.insert(Text(*match, "id"));
        const auto found = match ? nodeById.find(Text(*match, "nodeId")) : nodeById.end();
        AddStop(name, point, match ? xy(*match) : point, found == nodeById.end() ? -1 : found->second);
    }
    for (const auto& hold : Array(graph, "locations").GetArray()) {
        if (Text(hold, "kind") != "holding_point" || usedHolds.count(Text(hold, "id"))) continue;
        const auto found = nodeById.find(Text(hold, "nodeId"));
        if (found == nodeById.end() || operationalHolds.count(found->second)) continue;
        const auto& node = nodes[found->second];
        std::string name = Text(hold, "name");
        if (name.rfind("HP ", 0) == 0 || name.rfind("CAT ", 0) == 0) {
            for (int index : node.edges) {
                const auto axis = TaxiwayName(edges[index]);
                if (!axis.empty()) { name = axis; break; }
            }
        }
        AddStop(name, node.p, node.p, found->second);
    }
    ready = true;
}

Profile Data::EffectiveProfile(const Profile& input) const
{
    Profile profile = input; if (profile.typeCode == "A380") profile.typeCode = "A388";
    const auto known = aircraftDimensions.find(profile.typeCode);
    const double span = profile.typeCode == "A320" ? 35.8 : profile.typeCode == "A388" ? 79.75 : profile.typeCode == "B744" ? 64.92 : profile.typeCode == "B748" ? 68.4 : known != aircraftDimensions.end() ? known->second.wingspanMetres : 80.0;
    const double length = profile.typeCode == "A320" ? 37.57 : profile.typeCode == "A388" ? 72.73 : profile.typeCode == "B744" ? 70.67 : profile.typeCode == "B748" ? 76.25 : known != aircraftDimensions.end() ? known->second.lengthMetres : 0.0;
    if (!std::isfinite(profile.wingspanMetres) || profile.wingspanMetres <= 0.0) profile.wingspanMetres = span;
    const double minimumSpan = profile.typeCode == "A320" ? 34.1 : profile.typeCode == "A388" ? 79.75 : profile.typeCode == "B744" ? 64.44 : profile.typeCode == "B748" ? 68.4 : 0.0;
    profile.wingspanMetres = (std::max)(profile.wingspanMetres, minimumSpan);
    if (!std::isfinite(profile.lengthMetres) || profile.lengthMetres <= 0.0) profile.lengthMetres = length > 0.0 ? length : (std::max)(20.0, profile.wingspanMetres * 1.5);
    if (length > 0.0) profile.lengthMetres = (std::max)(profile.lengthMetres, length);
    return profile;
}

bool Data::RuleActive(const Rule& rule, const Context& context) const
{
    if (!(rule.configuration & ConfigurationMask(context.configuration)) || !(rule.movement & MovementMask(context.movement))) return false;
    if (!rule.conditional) return true;
    const auto profile = EffectiveProfile(context.profile); const auto& c = rule.condition;
    const bool unknown = profile.typeCode.empty() || profile.typeCode == "UNKNOWN" || profile.typeCode == "ZZZZ" || profile.typeCode == "CUSTOM";
    auto matchesType = [&](const std::string& type) { return type == profile.typeCode || type == "C5" && profile.typeCode.rfind("C5", 0) == 0; };
    if (!unknown && !c.types.empty() && std::none_of(c.types.begin(), c.types.end(), matchesType)) return false;
    if (!unknown && std::any_of(c.excludedTypes.begin(), c.excludedTypes.end(), matchesType)) return false;
    const double s = profile.wingspanMetres;
    if (s <= c.gt || s < c.gte || s >= c.lt || s > c.lte) return false;
    const unsigned flags = (context.coloredDualAxis ? 1U : 0U) | (context.southwestDeicingOccupied ? 2U : 0U);
    return (flags & c.flags) == c.flags;
}
bool Data::AllowArc(int edgeIndex, int from, const Context& context) const
{
    const auto& edge = edges[edgeIndex]; if (edge.kind == 2) return false;
    if (edge.excluded && !(edge.t12Access && edge.from == from && context.configuration == "west" && context.movement == "departure"
        && (context.runway.empty() || context.runway == "26R") && (context.holdingPointId.empty() || context.holdingPointId == "T12" || context.holdingPointId == "operation:departure:26R:T12"))) return false;
    for (int index : edge.rules) { const auto& rule = rules[index]; if (RuleActive(rule, context) && (rule.direction == 0 || rule.direction == 1 && edge.from != from || rule.direction == -1 && edge.to != from)) return false; }
    return true;
}
bool Data::AllowTurn(int incoming, int node, int outgoing, const Context& context) const
{
    if (incoming < 0) return true;
    if (incoming == outgoing) return false;
    const auto& first = edges[incoming]; const auto& second = edges[outgoing];
    if (first.t12Access && !second.t12Access && second.name != "T12") return false;
    const auto found = turns.find(node); if (found != turns.end()) for (const auto& turn : found->second) if (turn.incoming == incoming && turn.outgoing == outgoing && RuleActive(turn.rule, context)) return false;
    if (first.kind == 0 && second.kind == 0) {
        const auto before = nodes[first.from == node ? first.to : first.from].p, via = nodes[node].p, after = nodes[second.from == node ? second.to : second.from].p;
        const double ux = via.x - before.x, uy = via.y - before.y, vx = after.x - via.x, vy = after.y - via.y, denominator = std::hypot(ux, uy) * std::hypot(vx, vy);
        if (denominator > 1e-10 && (ux * vx + uy * vy) / denominator <= -std::sqrt(3.0) / 2.0 + 1e-10) return false;
    }
    if (nodes[node].id.rfind("intersection:", 0) == 0 && (first.sourceSegment.empty() || first.sourceSegment != second.sourceSegment)) return false;
    return true;
}
int Data::ParkingPhase(int edgeIndex, int phase, int origin, int destination) const
{
    const auto& edge = edges[edgeIndex]; if (edge.kind != 1) return phase == 2 ? -1 : 1;
    const int component = nodes[edge.from].parkingComponent;
    if (phase == 0 && component >= 0 && component == nodes[origin].parkingComponent) return 0;
    if (component >= 0 && component == nodes[destination].parkingComponent) return 2;
    return -1;
}
bool Data::IsJunction(int node) const
{
    int taxi = 0; std::unordered_set<std::string> names;
    for (int e : nodes[node].edges) if (edges[e].kind == 0) { taxi++; if (!edges[e].name.empty()) names.insert(edges[e].name); }
    return taxi >= 3 || taxi == 2 && names.size() >= 2;
}
std::vector<int> Data::NearbyEdges(Point point, double radius) const
{
    std::unordered_set<int> seen;
    for (int x = static_cast<int>(std::floor((point.x - radius) / 100.0)); x <= static_cast<int>(std::floor((point.x + radius) / 100.0)); ++x)
        for (int y = static_cast<int>(std::floor((point.y - radius) / 100.0)); y <= static_cast<int>(std::floor((point.y + radius) / 100.0)); ++y) { const auto found = cells.find(Cell(x, y)); if (found != cells.end()) seen.insert(found->second.begin(), found->second.end()); }
    return { seen.begin(), seen.end() };
}
}
