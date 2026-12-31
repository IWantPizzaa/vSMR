#include "platform/windows/PrecompiledHeader.hpp"
#include "integrations/SmartGroundIntegration.hpp"
#include "aircraft/HoldingPointIdentifiers.hpp"
#include "aircraft/HoldingPoint.hpp"
#include "smart_ground/SmartGroundAirports.hpp"
#include "smart_ground/SmartGroundEngine.hpp"
#include "smart_ground/SmartGroundActivation.hpp"
#include "bootstrap/RuntimeContext.hpp"
#include "integrations/RampAgentBridgeClient.hpp"
#include "integrations/VsidBridgeClient.hpp"
#include "scene/RadarScene.hpp"
#include "safety/Rimcas.hpp"
#include "shared/TextUtils.hpp"
#include "shared/logging/Logger.hpp"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

namespace
{
    struct SourceState {
        std::uint64_t generation = 0; std::uint64_t sequence = 0; double lastReceipt = 0.0;
        VsmrSmartGround::Context context; bool hasContext = false;
    };
    std::mutex StateMutex;
    std::unordered_map<std::string, SourceState> Sources;
    std::uint64_t NextGeneration = 1;
    VsmrSmartGround::Activation Activation;
    // The engine holds one airport. Another screen takes it over only once
    // no screen shows the active airport any more, so two screens never fight.
    constexpr double TakeoverSeconds = 10.0;
    const VsmrSmartGround::Airport* Active = nullptr;
    double ActiveSeen = 0.0;
    bool Ready = false;
    double Now() { return static_cast<double>(::GetTickCount64()) / 1000.0; }
    using VsmrHoldingPoint::NormalizeRunway;
    VsmrSmartGround::OperatingConditions Conditions;
    std::string LoadError;
    std::string Configuration(const VsmrScene::RadarScene& scene, const VsmrSmartGround::Airport& airport)
    {
        bool first = false, second = false;
        for (const auto& item : scene.airport.runwayStatuses) {
            if (item.second == CRimcas::CLSD) continue;
            const auto direction = airport.ConfigurationOf(NormalizeRunway(item.first));
            first = first || direction == airport.configurations[0];
            second = second || direction == airport.configurations[1];
        }
        if (first != second) return airport.configurations[first ? 0 : 1];
        if (airport.icao != std::string("LFPG")) return {};
        const auto provider = VsmrVsid::GetInterfaceState("LFPG");
        if (provider.paris && provider.paris->pg == VsmrParis::Flow::East) return "east";
        if (provider.paris && provider.paris->pg == VsmrParis::Flow::West) return "west";
        return {};
    }
}

bool VsmrSmartGroundBridge::IsEnabled()
{
    return Activation.IsEnabled();
}

void VsmrSmartGroundBridge::SetEnabled(bool enabled)
{
    if (!Activation.SetEnabled(enabled)) return;
    if (!enabled) Shutdown();
}

bool VsmrSmartGroundBridge::Supports(const std::string& airport)
{
    return VsmrSmartGround::FindAirport(airport) != nullptr;
}

bool VsmrSmartGroundBridge::IsActive(const std::string& airport)
{
    std::lock_guard<std::mutex> lock(StateMutex);
    return Ready && Active != nullptr && airport == Active->icao;
}

namespace
{
// Loads the airport of the scene on first use. False while another one is on screen.
bool Activate(const VsmrSmartGround::Airport& airport)
{
    std::lock_guard<std::mutex> lock(StateMutex);
    const double now = Now();
    if (Active == &airport) { ActiveSeen = now; return Ready; }
    if (Active != nullptr && now - ActiveSeen < TakeoverSeconds) return false;
    Active = &airport; ActiveSeen = now;
    Sources.clear();
    auto root = VsmrRuntimeContext::IsConfigured() ? VsmrRuntimeContext::DataRoot()
        : std::filesystem::u8path(Logger::DLL_PATH) / "vSMR_Data";
    std::string error;
    Ready = VsmrSmartGround::Service().Load((root / "SmartGround").u8string(), error, airport.icao);
    LoadError = error;
    if (!Ready) Logger::info("Smart Ground unavailable: " + error);
    return Ready;
}
}

std::string VsmrSmartGroundBridge::Status()
{
    std::lock_guard<std::mutex> lock(StateMutex);
    if (!IsEnabled()) return "Smart Ground disabled. Use .smr sg on.";
    if (!Ready) return "Smart Ground unavailable: " + LoadError;
    return "Smart Ground enabled. " + Conditions.Summary();
}

bool VsmrSmartGroundBridge::SetConditions(VsmrSmartGround::ConditionCommand command)
{
    std::vector<std::pair<std::string, VsmrSmartGround::Context>> updates;
    {
        std::lock_guard<std::mutex> lock(StateMutex);
        if (!IsEnabled() || !Ready || !Conditions.Apply(command)) return false;
        for (auto& item : Sources) {
            if (!item.second.hasContext) continue;
            auto& context = item.second.context;
            context.coloredDualAxis = Conditions.dual;
            context.southwestDeicingOccupied = Conditions.occupied;
            updates.emplace_back(item.first, context);
        }
    }
    // A change of operating conditions is not a new radar report.
    for (const auto& update : updates) VsmrSmartGround::Service().SetContext(update.first, update.second);
    return true;
}

void VsmrSmartGroundBridge::Observe(EuroScopePlugIn::CRadarTarget target, bool onlyIfMissing)
{
    if (!IsEnabled() || !target.IsValid()) return;
    const VsmrSmartGround::Airport* airport = nullptr;
    { std::lock_guard<std::mutex> lock(StateMutex); if (Ready) airport = Active; }
    if (airport == nullptr) return;
    const auto position = target.GetPosition();
    const char* raw = target.GetCallsign();
    if (!position.IsValid() || raw == nullptr || *raw == '\0') return;
    const auto callsign = ToUpperAsciiCopy(TrimAsciiWhitespaceCopy(raw));
    if (onlyIfMissing) {
        std::lock_guard<std::mutex> lock(StateMutex);
        if (Sources.count(callsign)) return;
    }
    const auto geo = position.GetPosition();
    const double speed = static_cast<double>(position.GetReportedGS() == 0 ? target.GetGS() : position.GetReportedGS());
    const double altitude = static_cast<double>(position.GetPressureAltitude());
    const bool surface = std::isfinite(geo.m_Latitude) && std::isfinite(geo.m_Longitude)
        && airport->Contains(geo.m_Latitude, geo.m_Longitude, altitude) && speed >= 0.0 && speed <= 80.0;
    if (!surface) { Forget(callsign); return; }
    const double now = Now();
    VsmrSmartGround::Sample sample;
    sample.callsign = callsign;
    {
        std::lock_guard<std::mutex> lock(StateMutex);
        if (onlyIfMissing && Sources.count(callsign)) return;
        auto& source = Sources[callsign];
        if (source.generation == 0 || now - source.lastReceipt > 120.0) {
            source.generation = NextGeneration++; source.sequence = 0;
        }
        source.lastReceipt = now;
        sample.sessionId = std::to_string(source.generation);
        sample.sequence = ++source.sequence;
    }
    sample.receivedAt = now;
    sample.reportedAgeSeconds = static_cast<double>((std::max)(0, position.GetReceivedTime()));
    sample.latitude = geo.m_Latitude; sample.longitude = geo.m_Longitude;
    sample.groundSpeedKnots = speed; sample.altitudeFeet = altitude; sample.surfaceTarget = surface;
    const double heading = static_cast<double>(position.GetReportedHeadingTrueNorth());
    sample.headingTrueDegrees = std::isfinite(heading) && heading >= 0.0 && heading < 360.0 ? heading : -1.0;
    VsmrSmartGround::Service().Observe(sample);
}

void VsmrSmartGroundBridge::Forget(const std::string& callsign)
{
    { std::lock_guard<std::mutex> lock(StateMutex); Sources.erase(callsign); }
    VsmrSmartGround::Service().Forget(callsign);
}

void VsmrSmartGroundBridge::UpdateHoldingPoint(const std::string& callsign, const std::string& holdingPoint)
{
    if (!IsEnabled()) return;
    const auto key = ToUpperAsciiCopy(TrimAsciiWhitespaceCopy(callsign));
    VsmrSmartGround::Context context;
    {
        std::lock_guard<std::mutex> lock(StateMutex);
        const auto source = Sources.find(key);
        if (source == Sources.end() || !source->second.hasContext || source->second.context.movement != "departure") return;
        if (source->second.context.holdingPointId == holdingPoint) return;
        source->second.context.holdingPointId = holdingPoint;
        context = source->second.context;
    }
    // Changing controller intent is independent of receiving another position.
    // SetContext preserves report age and rebuilds from the observed position.
    VsmrSmartGround::Service().SetContext(key, context);
}

bool VsmrSmartGroundBridge::Advance()
{
    if (!IsEnabled() || !Ready) return false;
    const double now = Now();
    {
        std::lock_guard<std::mutex> lock(StateMutex);
        for (auto it = Sources.begin(); it != Sources.end();) {
            if (now - it->second.lastReceipt > 120.0) { VsmrSmartGround::Service().Forget(it->first); it = Sources.erase(it); }
            else ++it;
        }
        if (Sources.empty()) return false;
    }
    VsmrSmartGround::Service().Advance(now);
    return true;
}

void VsmrSmartGroundBridge::UpdateScene(VsmrScene::RadarScene& scene)
{
    for (auto& target : scene.targets) target.smartGround = {};
    const auto* const airport = VsmrSmartGround::FindAirport(scene.airport.icao);
    if (!IsEnabled() || airport == nullptr || !Activate(*airport)) return;
    const std::string configuration = Configuration(scene, *airport);
    std::vector<std::string> arrivals, departures;
    for (const auto& runway : scene.airport.runwayStatuses) {
        const auto id = NormalizeRunway(runway.first);
        if (id.empty()) continue;
        if (runway.second == CRimcas::DEP || runway.second == CRimcas::BOTH) departures.push_back(id);
        if (runway.second == CRimcas::ARR || runway.second == CRimcas::BOTH) arrivals.push_back(id);
    }
    std::sort(arrivals.begin(), arrivals.end());
    std::sort(departures.begin(), departures.end());
    std::unordered_set<std::string> observed;
    { std::lock_guard<std::mutex> lock(StateMutex); for (const auto& item : Sources) observed.insert(item.first); }
    for (const auto& target : scene.targets) {
        if (observed.count(target.normalizedCallsign) == 0) continue;
        VsmrSmartGround::Context context;
        context.airport = airport->icao; context.configuration = configuration;
        // Presentation roles require correlation. Replay flight plans can still
        // identify an arrival while uncorrelated: never infer a departure from it.
        context.movement = ToUpperAsciiCopy(target.origin) == airport->icao ? "departure"
            : ToUpperAsciiCopy(target.destination) == airport->icao ? "arrival" : "unknown";
        context.profile = { ToUpperAsciiCopy(target.aircraftType), target.style.wingspanMeters, target.style.lengthMeters };
        VsmrRampAgent::AircraftData ramp;
        if (VsmrRampAgent::TryGetAircraftData(target.callsign, ramp)) context.standId = ToUpperAsciiCopy(TrimAsciiWhitespaceCopy(ramp.stand));
        context.runway = NormalizeRunway(context.movement == "arrival" ? target.arrivalRunway : target.departureRunway);
        VsmrVsid::AircraftData vsid;
        if (context.movement == "departure" && VsmrVsid::TryGetAircraftData(target.callsign, vsid) && !NormalizeRunway(vsid.runway).empty()) context.runway = NormalizeRunway(vsid.runway);
        if (context.configuration.empty()) context.configuration = airport->ConfigurationOf(context.runway);
        if (context.movement == "departure") {
            context.holdingPointId = target.holdingPoint;
            context.preferredHoldingPointId = VsmrHoldingPoint::SmartGroundPreference(context.airport, context.runway, target.wakeCategory);
            context.pushback = target.groundState == GroundStateCategory::Push;
        }
        context.activeDepartureRunways = departures;
        context.activeArrivalRunways = arrivals;
        {
            std::lock_guard<std::mutex> lock(StateMutex);
            const auto source = Sources.find(target.normalizedCallsign);
            if (source == Sources.end()) continue;
            context.coloredDualAxis = Conditions.dual;
            context.southwestDeicingOccupied = Conditions.occupied;
            source->second.context = context;
            source->second.hasContext = true;
        }
        VsmrSmartGround::Service().SetContext(target.normalizedCallsign, context);
    }
    VsmrSmartGround::Service().Advance(Now());
    const double now = Now();
    for (auto& target : scene.targets) {
        const auto snapshot = VsmrSmartGround::Service().GetListSnapshot(target.normalizedCallsign, now);
        if (target.holdingPoint.empty() && !snapshot.departureHoldingPoint.empty())
            target.tag.tokens["holdingpoint"] = snapshot.departureHoldingPoint;
        target.smartGround.collision = snapshot.collisionAlert;
        target.smartGround.offTrack = snapshot.offTrackAlert;
        target.smartGround.stopOverrun = snapshot.stopOverrun;
        target.smartGround.critical = snapshot.collisionCritical;
        target.smartGround.conflictingCallsign = snapshot.collisionWith;
        target.smartGround.reason = snapshot.collisionMessage;
        if (!snapshot.offTrackMessage.empty()) {
            if (!target.smartGround.reason.empty()) target.smartGround.reason += " | ";
            target.smartGround.reason += snapshot.offTrackMessage;
        }
    }
}

void VsmrSmartGroundBridge::Shutdown()
{
    Activation.SetEnabled(false);
    { std::lock_guard<std::mutex> lock(StateMutex); Sources.clear(); Ready = false; Active = nullptr; Conditions = {}; LoadError.clear(); }
    VsmrSmartGround::Service().Clear();
}
