#include "smart_ground/SmartGroundInternal.hpp"
#include "aircraft/HoldingPointIdentifiers.hpp"
#include <algorithm>
#include <cctype>
#include <set>

namespace VsmrSmartGround
{
Match Data::Associate(Point point, double heading, double speed, const Path& path, double previousDistance, double expectedAdvance, bool useContinuity, bool afterPush) const
{
    std::vector<Match> candidates;
    for (int index : NearbyEdges(point, 45.0)) {
        const auto& edge = edges[index]; const Point a = nodes[edge.from].p, b = nodes[edge.to].p;
        if (afterPush && edge.kind != 0) continue;
        const double dx = b.x - a.x, dy = b.y - a.y, denominator = dx * dx + dy * dy; if (denominator < 1e-10) continue;
        const double fraction = Clamp(((point.x - a.x) * dx + (point.y - a.y) * dy) / denominator, 0.0, 1.0);
        const Point p{ a.x + fraction * dx, a.y + fraction * dy }; const double distance = Distance(point, p); if (distance > 45.0) continue;
        for (int direction = 0; direction < 2; ++direction) {
            Match match; match.valid = true; match.edge = index; match.from = direction ? edge.to : edge.from; match.to = direction ? edge.from : edge.to; match.progress = direction ? 1.0 - fraction : fraction;
            match.p = p; match.distance = distance; match.heading = std::atan2(direction ? -dy : dy, direction ? -dx : dx);
            if (afterPush && std::abs(Wrap(heading - match.heading)) > Pi / 4.0) continue;
            for (std::size_t i = 0; i < path.edges.size(); ++i) if (path.edges[i] == index) {
                if (path.nodes[i] == match.from && path.nodes[i + 1] == match.to) {
                    if (match.routeIndex < 0 || useContinuity && std::abs(path.cumulative[i] + match.progress * edge.length - previousDistance - expectedAdvance) < std::abs(match.routeDistance - previousDistance - expectedAdvance)) { match.routeIndex = static_cast<int>(i); match.routeDistance = path.cumulative[i] + match.progress * edge.length; }
                } else match.opposite = true;
            }
            if (match.routeIndex >= 0) match.opposite = false;
            const double headingPenalty = std::isfinite(heading) && speed >= 1.5 ? 16.0 * std::abs(Wrap(heading - match.heading)) / Pi : 0.0;
            // Progress is only comparable on the assigned path. An unrelated
            // edge cannot get a lower score merely by lacking a progress value.
            const double continuity = useContinuity && !path.empty()
                ? (match.routeIndex >= 0 ? (std::min)(8.0, std::abs(match.routeDistance - previousDistance - expectedAdvance) * .06) : 8.0)
                : 0.0;
            match.score = distance + headingPenalty + continuity - (match.routeIndex >= 0 ? 1.0 : 0.0); candidates.push_back(match);
        }
    }
    if (candidates.empty()) return Match();
    std::sort(candidates.begin(), candidates.end(), [&](const Match& a, const Match& b) { return a.score != b.score ? a.score < b.score : edges[a.edge].id < edges[b.edge].id; });
    Match best = candidates.front();
    std::unordered_set<int> corridor{ best.edge }; std::vector<int> queue{ best.edge };
    for (std::size_t i = 0; i < queue.size() && i < 128; ++i) {
        const auto& current = edges[queue[i]];
        for (int node : { current.from, current.to }) {
            // A parking spur splitting an otherwise continuous taxiway
            // does not create two competing forward taxi directions.
            if (nodes[node].edges.size() != 2 && (current.kind != 0 ||
                std::count_if(nodes[node].edges.begin(), nodes[node].edges.end(), [&](int e) { return edges[e].kind != 1; }) != 2)) continue;
            for (int candidate : nodes[node].edges) {
                if (corridor.count(candidate) || edges[candidate].kind != current.kind) continue;
                const Point via = nodes[node].p, before = nodes[current.from == node ? current.to : current.from].p, after = nodes[edges[candidate].from == node ? edges[candidate].to : edges[candidate].from].p;
                const double angle = std::abs(Wrap(std::atan2(after.y - via.y, after.x - via.x) - std::atan2(via.y - before.y, via.x - before.x)));
                if (angle <= 35.0 * Pi / 180.0 && Distance(point, via) <= 65.0) { corridor.insert(candidate); queue.push_back(candidate); }
            }
        }
    }
    for (std::size_t i = 1; i < candidates.size(); ++i) {
        const auto& alternative = candidates[i];
        if (alternative.edge == best.edge || corridor.count(alternative.edge)) continue;
        if (afterPush && std::abs(Wrap(alternative.heading - best.heading)) < Pi / 6.0
            && ((alternative.to == best.from && alternative.progress == 1.0 && best.progress > 0.0)
                || (alternative.from == best.to && alternative.progress == 0.0 && best.progress < 1.0))) continue;
        // Continuity favours the assigned line, but cannot resolve a true
        // tie between parallel taxiways or equally plausible push exits.
        const bool sameBearing = std::abs(Wrap(alternative.heading - best.heading)) < Pi / 9.0;
        const double separation = Distance(alternative.p, best.p);
        const bool parallelTie = sameBearing && separation > 8.0 && std::abs(alternative.distance - best.distance) < 3.0 &&
            edges[best.edge].kind == 0 && edges[alternative.edge].kind == 0;
        const bool forkTie = afterPush && !sameBearing && alternative.score - best.score < 2.0;
        if (parallelTie || forkTie || (alternative.score - best.score < 4.0 && separation > 2.0)) {
            best.ambiguous = true; break;
        }
    }
    // At a fork within source positional precision, do not choose a future turn.
    if (speed < 1.5) for (int n : { edges[best.edge].from, edges[best.edge].to }) if (IsJunction(n) && Distance(point, nodes[n].p) < 6.0) best.ambiguous = true;
    return best;
}

namespace
{
bool Contains(const std::vector<std::string>& values, const std::string& value) { return values.empty() || std::find(values.begin(), values.end(), value) != values.end(); }
// Keep a stable intent across providers and unordered runway snapshots.
// An unknown explicit ID must remain explicit (never infer another stand).
Context NormalizeContext(const Data& data, Context context)
{
    using namespace VsmrHoldingPoint;
    if (!context.standId.empty()) {
        const auto key = data.ResolveStand(context.standId);
        if (!key.empty()) context.standId = key;
    }
    const auto runway = NormalizeRunway(context.runway);
    if (!runway.empty()) context.runway = runway;
    const auto hp = NormalizeRoutingPoint(context.holdingPointId);
    if (!hp.empty()) context.holdingPointId = hp;
    context.preferredHoldingPointId = NormalizeRoutingPoint(context.preferredHoldingPointId);
    for (auto* active : { &context.activeArrivalRunways, &context.activeDepartureRunways }) {
        for (auto& id : *active) {
            const auto normalized = NormalizeRunway(id);
            if (!normalized.empty()) id = normalized;
        }
        std::sort(active->begin(), active->end());
        active->erase(std::unique(active->begin(), active->end()), active->end());
    }
    return context;
}

bool SameRouteIntent(const Context& a, const Context& b)
{
    return a.airport == b.airport && a.configuration == b.configuration && a.movement == b.movement && a.standId == b.standId && a.runway == b.runway && a.holdingPointId == b.holdingPointId
        && (!a.holdingPointId.empty() || a.preferredHoldingPointId == b.preferredHoldingPointId)
        && a.profile.typeCode == b.profile.typeCode && a.profile.wingspanMetres == b.profile.wingspanMetres && a.coloredDualAxis == b.coloredDualAxis && a.southwestDeicingOccupied == b.southwestDeicingOccupied
        && a.activeArrivalRunways == b.activeArrivalRunways && a.activeDepartureRunways == b.activeDepartureRunways;
}
std::string AccessName(const std::string& locationId)
{
    const auto separator = locationId.rfind(':');
    return separator == std::string::npos ? locationId : locationId.substr(separator + 1);
}
bool CompatibleAccess(const Access& access, const Context& context)
{
    const bool arrival = context.movement == "arrival";
    return (access.configuration & ConfigurationMask(context.configuration)) &&
        access.role == context.movement && (context.runway.empty() || access.runway == context.runway) &&
        Contains(arrival ? context.activeArrivalRunways : context.activeDepartureRunways, access.runway);
}

std::string AssignedHoldingPoint(const Track& track, double now)
{
    if (track.context.movement != "departure" || track.path.empty() || !track.hasSample || track.pushing
        || (std::max)(0.0, now - track.sample.receivedAt) + track.sample.reportedAgeSeconds > 20.0) return {};
    return AccessName(track.destinationId);
}
void ClearDeviation(Track& track)
{
    track.offTrack = track.suspect = track.disregardEpisode = false;
    track.evidence = track.normalEvidence = track.deviationKind = 0;
    track.recovery = Path();
}
// A departure assignment ends at the selected hold. Require a forward
// crossing of that exact point, including when two reports straddle it.
bool CrossedDepartureHold(const Data& data, const Track& track, double dt)
{
    if (track.context.movement != "departure" || !track.path.progressiveStop.empty() || dt <= 0.0 || dt > 15.0) return false;
    const auto& nodes = track.path.nodes;
    const Point end = data.nodes[nodes.back()].p, before = data.nodes[nodes[nodes.size() - 2]].p;
    const double dx = end.x - before.x, dy = end.y - before.y;
    const auto along = [&](Point p) { return (p.x - end.x) * dx + (p.y - end.y) * dy; };
    const double a = along(track.previousRaw), b = along(track.raw);
    if (a > 0.0 || b < 0.0 || b <= a || Distance(track.previousRaw, end) > 150.0
        || b - a < .5 * Distance(before, end) * Distance(track.raw, track.previousRaw)) return false;
    const double t = -a / (b - a);
    const Point crossing{ track.previousRaw.x + t * (track.raw.x - track.previousRaw.x),
        track.previousRaw.y + t * (track.raw.y - track.previousRaw.y) };
    return Distance(crossing, end) <= 15.0;
}
}

std::string SearchDiagnostics::Describe(const Context& context) const
{
    if (limit) return "Search limit reached. Try a different access or a shorter instruction";
    std::string reason = "No legal route";
    if (!context.profile.typeCode.empty()) reason += " for " + context.profile.typeCode;
    if (!context.runway.empty()) reason += " / " + context.runway;
    if (!context.holdingPointId.empty()) reason += " / " + context.holdingPointId;
    if (context.coloredDualAxis) reason += " (dual axes)";
    if (context.southwestDeicingOccupied) reason += " (SW occupied)";
    // Reasons encountered during exploration, not a claim that one
    // individual blocked edge is the sole cause of a disconnected path.
    std::string blocks;
    const auto add = [&](const char* name) { if (!blocks.empty()) blocks += ", "; blocks += name; };
    if (directions) add("direction or vehicle limits");
    if (turns) add("turns");
    if (flow) add("flow");
    if (parking) add("parking access");
    return reason + (blocks.empty() ? ". Check endpoint connectivity" : ". Blocked during search: " + blocks);
}

const Engine::Impl::StandardResult& Engine::Impl::StandardRoute(int from, int to, const Context& context,
    const std::string& origin, const std::string& destination, const Path* observed)
{
    const auto profile = data.EffectiveProfile(context.profile);
    StandardKey key{from, to, observed ? observed->edges.front() : -1, origin, destination,
        context.configuration, context.movement, context.runway, context.holdingPointId,
        profile.typeCode, profile.wingspanMetres, context.coloredDualAxis, context.southwestDeicingOccupied};
    auto found = standardCache.find(key);
    if (found != standardCache.end()) return found->second;
    if (standardCache.size() >= 256) standardCache.erase(standardCache.begin());
    auto& result = standardCache[std::move(key)];
    result.path = data.Search(from, to, context, origin, destination, false, observed, {}, {}, {}, &result.diagnostics);
    return result;
}

void Engine::Impl::EnsureRoute(Track& track, double now)
{
    BuildStandardRoute(track, now);
    if (track.path.empty()) return;
    if (!track.pendingPlan.empty()) RestoreInstructions(track);
    track.routeRevision = track.previewRevision = nextPreviewRevision++;
}

void Engine::Impl::BuildStandardRoute(Track& track, double now)
{
    if (!data.ready || !track.hasContext || track.context.airport != data.airport->icao || !track.hasSample || now < track.routeRetryAfter) return;
    track.routeRetryAfter = now + 10.0;
    const Context& context = track.context; const bool arrival = context.movement == "arrival";
    if (context.movement != "departure" && !arrival) { track.routeError = std::string("No ") + data.airport->icao + " departure or arrival intent identified"; return; }
    if (ConfigurationMask(context.configuration) == 3) { track.routeError = std::string("No active ") + data.airport->icao + " runway configuration identified"; return; }
    auto stand = data.locations.find(data.ResolveStand(context.standId));
    if (arrival && (stand == data.locations.end() || stand->second.kind != 1)) {
        track.routeError = context.standId.empty() ? "Arrival requires an assigned stand" :
            "Unknown or disconnected arrival stand: " + context.standId;
        return;
    }
    if (!arrival && (track.pushing || track.departureComplete)) return;
    if (!arrival && !track.reanchorRoute && stand == data.locations.end() && context.standId.empty() && track.speed < 1.5) {
        // Only a unique graph stand can anchor a parked departure without Ramp Agent.
        double nearest = 45.0, second = Infinity;
        for (auto candidate = data.locations.begin(); candidate != data.locations.end(); ++candidate) {
            if (candidate->second.kind != 1) continue;
            const double distance = Distance(track.raw, data.nodes[candidate->second.node].p);
            if (distance < nearest || (distance == nearest && stand != data.locations.end() && candidate->first < stand->first)) {
                if (stand != data.locations.end() && stand->second.node != candidate->second.node) second = nearest;
                nearest = distance; stand = candidate;
            } else if (stand == data.locations.end() || stand->second.node != candidate->second.node) second = (std::min)(second, distance);
        }
        if (second - nearest < 6.0) {
            // Adjacent stands can have almost coincident endpoints (Q20/Q21).
            // Only break the tie on an unmistakable named parking lead-in.
            stand = data.locations.end();
            if (track.match.valid && !track.match.ambiguous && track.match.distance <= 3.0) {
                const auto& edge = data.edges[track.match.edge];
                const auto candidate = data.locations.find(data.ResolveStand(edge.name));
                if (edge.kind == 1 && candidate != data.locations.end() && candidate->second.kind == 1
                    && (candidate->second.node == edge.from || candidate->second.node == edge.to)
                    && Distance(track.raw, data.nodes[candidate->second.node].p) < 45.0) stand = candidate;
            }
        }
    }
    if (stand != data.locations.end() && data.ResolveStand(stand->first).empty()) {
        track.routeError = "Stand not connected to the taxiway network: " + stand->first; return;
    }
    if (!arrival && !track.reanchorRoute && !track.taxiStarted && stand == data.locations.end() && track.speed < 1.5) {
        track.routeError = context.standId.empty() ? "Waiting for a unique stand or measured taxi direction" :
            "Unknown or disconnected departure stand: " + context.standId;
        return;
    }
    Path observedPrefix;
    std::string observedOrigin;
    // After vacating, the measured arc is the arrival origin even when the
    // assigned stand first arrives kilometres beyond the runway access.
    const bool awayFromStand = stand == data.locations.end() || Distance(track.raw, data.nodes[stand->second.node].p) > 45.0 || track.speed >= 1.5;
    const bool directedArrival = arrival && (track.movementHeadingMeasured || track.taxiStarted || track.reanchorRoute);
    const bool directedDeparture = !arrival && (stand == data.locations.end() || track.reanchorRoute || (track.taxiStarted && awayFromStand));
    if (directedArrival || directedDeparture) {
        const auto& observed = track.match;
        const bool directionKnown = track.reanchorRoute || track.movementHeadingMeasured || track.taxiStarted;
        if (!directionKnown || !observed.valid || observed.ambiguous || observed.distance > 30.0
            || !data.AllowArc(observed.edge, observed.from, context)) {
            if (track.speed >= 1.5) track.routeRetryAfter = now;
            track.routeError = "Waiting for an unambiguous legal directed position"; return;
        }
        observedPrefix.nodes = { observed.from, observed.to }; observedPrefix.edges = { observed.edge }; data.Rebuild(observedPrefix);
        observedOrigin = "observed:" + data.nodes[observed.from].id;
        if (arrival) {
            const auto& result = StandardRoute(observed.to, stand->second.node, context, observedOrigin, stand->first, &observedPrefix);
            const auto& route = result.path;
            if (route.empty()) { track.routeError = result.diagnostics.Describe(context); return; }
            track.path = route; track.standard = route; track.originId = observedOrigin; track.destinationId = stand->first;
            track.progress = observed.progress * data.edges[observed.edge].length;
            track.match = data.Associate(track.raw, track.movementHeading, track.speed, track.path, track.progress, 0, false);
            track.reanchorRoute = false; track.routeError.clear(); return;
        }
    }
    if (observedPrefix.empty() && (stand == data.locations.end() || stand->second.kind != 1)) { track.routeError = "No connected assigned stand"; return; }
    const Point originPoint = !observedPrefix.empty() ? track.raw : data.nodes[stand->second.node].p;
    std::vector<const Access*> choices;
    const Access* preferred = nullptr;
    for (const auto& access : data.accesses) {
        if (!CompatibleAccess(access, context)) continue;
        // A PPR departure access may only come from an explicit instruction.
        if (access.ppr && (arrival || context.holdingPointId.empty())) continue;
        if (!arrival && !context.holdingPointId.empty()) {
            const auto location = data.locations.find(context.holdingPointId);
            const bool direct = access.locationId == context.holdingPointId || location != data.locations.end() && location->second.node == access.node;
            if (!direct && AccessName(access.locationId) != context.holdingPointId) continue;
        } else if (!arrival && !context.preferredHoldingPointId.empty() && AccessName(access.locationId) == context.preferredHoldingPointId) {
            preferred = &access;
        }
        if (arrival && Distance(track.raw, data.nodes[access.node].p) > 30.0) continue;
        choices.push_back(&access);
    }
    if (choices.empty()) {
        if (!arrival && !context.holdingPointId.empty())
            track.routeError = "HP " + context.holdingPointId + " unavailable for " + context.runway + " / " + context.configuration + " flow";
        else if (arrival)
            track.routeError = "Waiting for a compatible exit or a measured taxi direction after landing";
        else track.routeError = "No compatible departure access for " + context.runway + " / " + context.configuration + " flow";
        return;
    }
    std::sort(choices.begin(), choices.end(), [&](const Access* a, const Access* b) {
        const auto point = arrival ? track.raw : originPoint;
        const double left = Distance(point, data.nodes[a->node].p), right = Distance(point, data.nodes[b->node].p);
        return left == right ? a->locationId < b->locationId : left < right;
    });
    if (preferred) {
        const auto it = std::find(choices.begin(), choices.end(), preferred);
        std::rotate(choices.begin(), it, it + 1);
    }
    Path best; double bestDistance = Infinity;
    SearchDiagnostics failures;
    for (const auto* access : choices) {
        // The chord is a lower bound. Never drop a feasible HP merely
        // because the first eight accesses were blocked.
        if (access != preferred && !observedPrefix.empty() && !best.empty() &&
            observedPrefix.distance + Distance(data.nodes[observedPrefix.nodes.back()].p, data.nodes[access->node].p) > bestDistance + 1.0) continue;
        Context actual = context; actual.runway = access->runway;
        const int from = arrival ? access->node : !observedPrefix.empty() ? observedPrefix.nodes.back() : stand->second.node, to = arrival ? stand->second.node : access->node;
        const std::string origin = arrival ? access->locationId : !observedPrefix.empty() ? observedOrigin : stand->first, destination = arrival ? stand->first : access->locationId;
        const auto& result = StandardRoute(from, to, actual, origin, destination, observedPrefix.empty() ? nullptr : &observedPrefix);
        if (result.path.empty()) {
            failures.directions += result.diagnostics.directions;
            failures.turns += result.diagnostics.turns;
            failures.flow += result.diagnostics.flow;
            failures.parking += result.diagnostics.parking;
            failures.limit |= result.diagnostics.limit;
            continue;
        }
        if (result.path.distance < bestDistance) {
            bestDistance = result.path.distance; best = result.path;
            track.originId = origin; track.destinationId = destination;
        }
        if (access == preferred && !best.empty()) break;
    }
    if (best.empty()) { track.routeError = failures.Describe(context); return; }
    track.path = best; track.standard = best; track.reanchorRoute = false; track.routeError.clear(); track.progress = 0.0;
    ClearDeviation(track);
    if (observedPrefix.empty()) {
        track.match = data.Associate(track.raw, track.movementHeading, track.speed, track.path, 0, 0, false);
    } else {
        // Keep the directed arc that was just validated, not a neighbouring
        // parking spur under the stationary nose after a push.
        track.match.routeIndex = 0;
        track.match.routeDistance = track.match.progress * data.edges[track.match.edge].length;
        track.match.opposite = false;
    }
    if (track.match.routeIndex >= 0) track.progress = track.match.routeDistance;
}

Engine::Engine() : impl_(new Impl()) {}
Engine::~Engine() = default;
Engine& Service() { static Engine engine; return engine; }
bool Engine::Load(const std::string& directory, std::string& error, const std::string& airport)
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->standardCache.clear();
    const Airport* const source = FindAirport(airport);
    if (!source) { impl_->data.ready = false; error = "No Smart Ground data for " + airport; return false; }
    impl_->tracks.clear(); impl_->pairs.clear(); impl_->lastAdvance = -Infinity;
    try { impl_->data.Load(directory, *source); impl_->tracks.clear(); impl_->pairs.clear(); impl_->lastAdvance = -Infinity; error.clear(); return true; }
    catch (const std::exception& exception) { impl_->data.ready = false; error = exception.what(); return false; }
}
bool Engine::IsReady() const { std::lock_guard<std::mutex> lock(impl_->mutex); return impl_->data.ready; }
void Engine::SetContext(const std::string& callsign, const Context& input)
{
    if (callsign.empty()) return;
    std::lock_guard<std::mutex> lock(impl_->mutex); auto& track = impl_->tracks[callsign];
    if (track.hasContext && SameRouteIntent(track.context, input)) {
        track.context.pushback = input.pushback;
        track.context.profile.lengthMetres = input.profile.lengthMetres;
        return;
    }
    const auto context = NormalizeContext(impl_->data, input);
    if (track.hasContext && SameRouteIntent(track.context, context)) {
        // A ground status change must never invalidate a controller route.
        track.context.pushback = context.pushback;
        track.context.profile.lengthMetres = context.profile.lengthMetres;
        return;
    }
    if (track.hasContext) {
        const bool changedMovement = track.context.movement != context.movement;
        if (changedMovement) track.pushing = track.taxiStarted = false;
        const auto origin = impl_->data.locations.find(track.originId);
        const bool stillParked = !track.taxiStarted && track.speed < .5 && origin != impl_->data.locations.end()
            && origin->second.kind == 1 && Distance(track.raw, impl_->data.nodes[origin->second.node].p) < 45.0;
        track.reanchorRoute = !changedMovement && !stillParked && track.hasSample && (!track.path.empty() || track.taxiStarted);
        if (changedMovement || track.context.airport != context.airport || track.departureComplete) {
            track.pendingPlan = {};
        } else if (track.pendingPlan.empty() && track.path.controller) {
            track.pendingPlan = track.Assigned();
            track.pendingProgress = track.progress;
        }
        track.instructionsNeedReview = !track.pendingPlan.empty();
        track.departureComplete = track.approachedStop = track.holdingAtStop = false;
        track.path = {}; track.plan = {}; track.standard = {};
        track.editHistory.clear(); track.redoHistory.clear();
        ClearDeviation(track);
    }
    track.context = context; track.hasContext = true; track.routeRevision = track.previewRevision = impl_->nextPreviewRevision++;
    track.routeRetryAfter = 0.0;
    if (track.path.empty()) impl_->EnsureRoute(track, track.hasSample ? track.sample.receivedAt : 0.0);
}
bool Engine::Observe(const Sample& sample)
{
    if (sample.callsign.empty() || !std::isfinite(sample.receivedAt) || sample.receivedAt < 0 || !std::isfinite(sample.latitude) || !std::isfinite(sample.longitude) || !std::isfinite(sample.groundSpeedKnots) || sample.groundSpeedKnots < 0 || sample.groundSpeedKnots > 100.0 || !std::isfinite(sample.reportedAgeSeconds) || sample.reportedAgeSeconds < 0 || sample.reportedAgeSeconds > 20.0) return false;
    std::unique_lock<std::mutex> lock(impl_->mutex);
    const Point raw = Project(sample.latitude, sample.longitude, *impl_->data.airport);
    if (!sample.surfaceTarget || std::abs(raw.x) > 6500 || std::abs(raw.y) > 4000 || sample.altitudeFeet > 1200.0 || sample.altitudeFeet < -200.0) { lock.unlock(); Forget(sample.callsign); return false; }
    auto& track = impl_->tracks[sample.callsign];
    if (track.hasSample && track.sample.sessionId != sample.sessionId) { const Context context = track.context; const bool hasContext = track.hasContext; track = Track(); track.context = context; track.hasContext = hasContext; for (auto it = impl_->pairs.begin(); it != impl_->pairs.end();) { if (it->second.first == sample.callsign || it->second.second == sample.callsign) it = impl_->pairs.erase(it); else ++it; } }
    if (track.hasSample && (sample.sequence <= track.sample.sequence || sample.receivedAt <= track.sample.receivedAt)) return false;
    const double dt = track.hasSample ? sample.receivedAt - track.sample.receivedAt : 0.0, displacement = track.hasSample ? Distance(track.raw, raw) : 0.0;
    if (track.hasSample && displacement > 45.0 * dt + 48.0) return false;
    const double measured = dt > 0.0 && displacement > 12.0 ? displacement / dt : -1.0;
    const bool bodyValid = std::isfinite(sample.headingTrueDegrees) && sample.headingTrueDegrees >= 0.0 && sample.headingTrueDegrees < 360.0;
    const double body = bodyValid ? (90.0 - sample.headingTrueDegrees) * Pi / 180.0 : track.bodyHeading;
    // Slow taxi and reverse pushes often move less than 12 m per report.
    // Measure the displacement over several fresh samples, never render ticks.
    const Point anchor = measured >= 0.0 ? track.raw : track.motionAnchor;
    const double window = measured >= 0.0 ? dt : sample.receivedAt - track.motionAnchorAt;
    const bool measuredDirection = track.hasSample && window > 0.0 && window <= 15.0 && Distance(raw, anchor) > 12.0;
    const double direction = measuredDirection ? std::atan2(raw.y - anchor.y, raw.x - anchor.x) : bodyValid ? body : std::numeric_limits<double>::quiet_NaN();
    const double rawSpeed = sample.groundSpeedKnots * KnotsToMetres;
    const double observedSpeed = measured >= 0.0 ? .7 * rawSpeed + .3 * measured : rawSpeed;
    const double speed = rawSpeed < .5 && measured < 0.0 ? 0.0 : track.hasSample ? .65 * observedSpeed + .35 * track.speed : observedSpeed;
    const bool continuity = track.hasSample && dt <= 10.0;
    track.previousRaw = track.raw; track.raw = raw; track.speed = speed; track.bodyHeading = body;
    if (!track.hasSample || measuredDirection || window > 15.0 || rawSpeed < .5) {
        track.motionAnchor = raw; track.motionAnchorAt = sample.receivedAt;
    }
    if (measuredDirection && !track.movementHeadingMeasured && track.path.empty()) track.routeRetryAfter = 0.0;
    if (std::isfinite(direction)) track.movementHeading = direction;
    track.movementHeadingMeasured = measuredDirection;
    const double expected = continuity ? track.speed * dt : 0.0;
    track.sample = sample; track.hasSample = true; track.previewRevision = impl_->nextPreviewRevision++;
    if (!impl_->data.ready) return true;
    const auto& data = impl_->data;
    // A stopped aircraft may receive a stand or new destination later. Keep
    // the forward direction on its last matched edge instead of breaking
    // a zero-speed tie using the storage order of that edge.
    const auto previousMatch = track.match;
    track.match = data.Associate(raw, direction, speed, track.path, track.progress, expected, continuity);
    if (track.path.empty() && track.taxiStarted && speed < 1.5 && continuity &&
        previousMatch.valid && !previousMatch.ambiguous && track.match.valid && !track.match.ambiguous &&
        previousMatch.edge == track.match.edge && previousMatch.from != track.match.from && !measuredDirection) {
        std::swap(track.match.from, track.match.to);
        track.match.progress = 1.0 - track.match.progress;
        track.match.heading = previousMatch.heading;
    }
    // With an active push clearance and no nose heading, displacement
    // alone may still be the tug moving backwards.
    const bool forward = measuredDirection && speed >= 1.5 &&
        (bodyValid ? std::cos(direction - body) > .5 : !track.context.pushback);
    if (track.hasContext && track.context.movement == "departure" && !track.taxiStarted && !track.offTrack) {
        const bool reversing = measuredDirection && bodyValid && std::cos(direction - body) < -.5;
        // A tug can exceed 4 m/s or cross the neighbouring stand lead-in.
        // Do not mistake that reverse travel for an off-route taxi. Keep the
        // low-speed heuristic only for unconfirmed pushes away from stands.
        const bool onStand = track.match.valid && data.edges[track.match.edge].kind == 1 &&
            track.match.distance <= 15.0;
        if (!forward && ((track.context.pushback && rawSpeed >= .5) ||
            (reversing && (onStand || rawSpeed < 4.0))))
            track.pushing = true;
        if (track.pushing) {
            ClearDeviation(track);
            track.holdingAtStop = track.approachedStop = false;
            // Reverse motion does not tell us which way the pilot will taxi.
            // Once stopped after a push, the nose identifies the forward arc;
            // otherwise require measured forward movement before replanning.
            const bool stopped = bodyValid && rawSpeed < .5 && displacement < 3.0;
            if (!forward && !stopped) return true;
            // The old gate path must not bias the choice between adjacent
            // taxiways. At rest use the nose. In motion use measured travel.
            const double heading = stopped ? body : direction;
            const auto observed = data.Associate(raw, heading, (std::max)(1.5, speed), Path(), 0, 0, false, true);
            if (!observed.valid || observed.ambiguous || observed.distance > 30.0 ||
                !data.AllowArc(observed.edge, observed.from, track.context)) return true;
            if (track.pendingPlan.empty() && track.path.controller) {
                track.pendingPlan = track.Assigned();
                track.pendingProgress = track.progress;
                track.instructionsNeedReview = true;
            }
            track.match = observed; track.movementHeading = heading;
            track.path = {}; track.plan = {}; track.standard = {}; track.progress = 0.0;
            track.editHistory.clear(); track.redoHistory.clear();
            track.routeRevision = track.previewRevision;
            track.reanchorRoute = true; track.routeRetryAfter = 0.0;
            track.pushing = false;
        }
    }
    if (forward) track.taxiStarted = true;
    if (track.path.empty()) impl_->EnsureRoute(track, sample.receivedAt);
    if (track.path.empty()) return true;
    if (track.instructionsNeedReview) {
        // Keep the revalidation origin current without treating the fallback
        // route as a clearance or consuming the pending instructions.
        if (track.match.valid && !track.match.ambiguous && track.match.routeIndex >= 0)
            track.progress = (std::max)(track.progress, track.match.routeDistance);
        else if (track.taxiStarted) {
            track.path = {}; track.standard = {};
            track.reanchorRoute = true;
        }
        return true;
    }
    if (track.departureComplete || CrossedDepartureHold(data, track, dt)) {
        track.departureComplete = true; track.progress = track.path.distance;
        ClearDeviation(track);
        return true;
    }
    // A gate may be several metres from its graph node, often closer to a
    // neighbouring parking spur. A parked aircraft cannot take a wrong turn.
    if (!track.taxiStarted && !track.offTrack && track.context.movement == "departure" && rawSpeed < .5
        && Distance(raw, data.nodes[track.path.nodes.front()].p) < 60.0) {
        ClearDeviation(track); return true;
    }
    const Match& match = track.match;
    int kind = 0;
    bool crossedAtSpeed = false;
    track.holdingAtStop = false;
    if (!track.path.progressiveStop.empty()) {
        // A report just beyond a junction can already be matched to the
        // next taxiway. Project onto the approach so retreating from the
        // mark is never mistaken for passing it.
        constexpr double tolerance = 15.0;
        const auto end = data.PointAt(track.path, track.path.distance);
        const double ux = std::cos(end.heading), uy = std::sin(end.heading);
        const auto along = [&](Point p) { return (p.x - end.p.x) * ux + (p.y - end.p.y) * uy; };
        const double ahead = along(raw), previous = along(track.previousRaw);
        const double lateral = std::abs((raw.x - end.p.x) * uy - (raw.y - end.p.y) * ux);
        const double distance = Distance(raw, end.p);
        const bool onFinal = match.valid && match.routeIndex == static_cast<int>(track.path.edges.size()) - 1;
        const bool closeAlongRoute = track.path.distance - track.progress <= 100.0 + displacement || onFinal;
        const bool recent = dt > 0.0 && dt <= 15.0 && sample.reportedAgeSeconds <= 10.0;
        if (closeAlongRoute && !track.approachedStop) {
            const double dx = raw.x - track.previousRaw.x, dy = raw.y - track.previousRaw.y;
            const double fraction = displacement > .01 && recent && ahead > previous
                ? Clamp(((end.p.x - track.previousRaw.x) * dx + (end.p.y - track.previousRaw.y) * dy) /
                    (displacement * displacement), 0.0, 1.0) : 1.0;
            const Point closest{track.previousRaw.x + fraction * dx, track.previousRaw.y + fraction * dy};
            track.approachedStop = Distance(closest, end.p) <= tolerance ||
                (onFinal && lateral <= tolerance && match.routeDistance > track.path.distance + tolerance);
        }
        // The reported aircraft centre can be well short of a hold when
        // its nose is at the line. This affects the holding indication only.
        if (closeAlongRoute && rawSpeed <= 1.0 && sample.reportedAgeSeconds <= 10.0) {
            track.holdingAtStop = distance <= tolerance;
            if (!track.holdingAtStop && ahead < 0 && lateral <= tolerance && match.routeIndex >= 0) {
                const double nose = (std::min)(40.0, data.EffectiveProfile(track.context.profile).lengthMetres * .5);
                track.holdingAtStop = ahead >= -nose - 5.0;
            }
        }
        if (track.approachedStop) {
            if (distance <= tolerance) {
                if (onFinal) track.progress = (std::max)(track.progress, (std::min)(track.path.distance, match.routeDistance));
                ClearDeviation(track);
                return true;
            }
            const bool confirmed = track.deviationKind == 4 && track.offTrack;
            // A turn after the mark may leave the approach almost at right
            // angles. Require additional clearance in that case.
            if (confirmed || ahead > tolerance || (ahead >= -3.0 && distance > tolerance + 5.0)) {
                kind = 4;
                track.holdingAtStop = false;
                track.progress = track.path.distance;
                track.recovery = {};
                // Sparse reports can straddle the entire waiting zone.
                // Reserve immediate warnings for a clear forward crossing.
                // Braking, jitter and departures from rest need confirmation.
                crossedAtSpeed = recent && dt <= 10.0 && previous < -tolerance && ahead > 2.0 * tolerance &&
                    forward && rawSpeed >= 3.0 && rawSpeed >= speed * .7;
            } else if (ahead < -tolerance) {
                track.approachedStop = false;
            }
        }
    }
    if (!kind && !match.valid) kind = 3;
    else if (!kind && !match.ambiguous && match.routeIndex < 0) {
        if (!match.opposite || (speed >= 1.5 && measuredDirection)) kind = match.opposite ? 2 : 1;
    }
    if (kind) {
        if (kind == 4 && track.deviationKind != 4) track.offTrack = false;
        if (track.deviationKind != kind || dt > 15.0) { track.evidence = 1; track.evidenceStart = sample.receivedAt; track.lastEvidence = sample.receivedAt; }
        else if (sample.receivedAt - track.lastEvidence >= 3.0) { track.evidence++; track.lastEvidence = sample.receivedAt; }
        track.normalEvidence = 0; track.deviationKind = kind; track.suspect = true;
        if (crossedAtSpeed || (track.evidence >= 2 && sample.receivedAt - track.evidenceStart >= (kind == 4 ? 3.0 : 5.0))) track.offTrack = true;
    } else if (match.valid && !match.ambiguous && match.routeIndex >= 0) {
        track.normalEvidence++; track.suspect = false; track.evidence = 0; track.deviationKind = 0;
        // Jitter cannot restore already travelled standard geometry.
        track.progress = (std::min)(track.path.distance, (std::max)(track.progress, match.routeDistance));
        if (track.normalEvidence >= 2) { track.offTrack = false; track.disregardEpisode = false; track.recovery = Path(); }
    } else { track.evidence = 0; track.suspect = false; track.deviationKind = 0; }
    const bool mayRecover = track.offTrack && kind != 4 && match.valid && !match.ambiguous &&
        match.routeIndex < 0 && sample.reportedAgeSeconds <= 10.0 && match.distance <= 30.0;
    if (!mayRecover || (!track.recovery.empty() && (track.recovery.edges.front() != match.edge ||
        track.recovery.nodes.front() != match.from))) track.recovery = {};
    if (mayRecover && track.recovery.empty() && impl_->data.AllowArc(match.edge, match.from, track.context)) {
        Path prefix; prefix.nodes = { match.from, match.to }; prefix.edges = { match.edge }; impl_->data.Rebuild(prefix);
        std::vector<int> remaining;
        const auto& assigned = track.Assigned();
        for (int waypoint : assigned.waypoints) {
            auto found = std::find(assigned.nodes.begin(), assigned.nodes.end(), waypoint);
            if (found != assigned.nodes.end() && assigned.cumulative[static_cast<std::size_t>(found - assigned.nodes.begin())] > track.progress + 1.0)
                remaining.push_back(waypoint);
        }
        // Actual current directed edge anchors the proposal; no reversal,
        // shortcut or route acceptance is inferred from this advisory.
        std::vector<std::string> remainingTaxiways;
        if (!track.path.requestedTaxiways.empty()) {
            std::size_t consumed = 0;
            const auto at = impl_->data.PointAt(track.path, track.progress);
            if (at.valid) for (std::size_t i = 0; i <= static_cast<std::size_t>(at.routeIndex) && consumed < track.path.requestedTaxiways.size(); ++i)
                if (TaxiwayName(impl_->data.edges[track.path.edges[i]]) == track.path.requestedTaxiways[consumed]) ++consumed;
            remainingTaxiways.assign(track.path.requestedTaxiways.begin() + static_cast<std::ptrdiff_t>(consumed), track.path.requestedTaxiways.end());
        }
        // Never silently discard remaining explicitly entered taxiway names.
        // If those instructions cannot be safely recovered, require a new edit.
        track.recovery = impl_->ControllerPath(track, prefix, remaining, StopIds(assigned), remainingTaxiways);
    }
    return true;
}

Snapshot Engine::Impl::SnapshotFor(const std::string& callsign, const Track& track, double now, bool geometry) const
{
    // Keep tag reads independent of route clipping and recovery proposals.
    Snapshot result; result.callsign = callsign; result.previewRevision = track.previewRevision;
    result.routeRevision = track.routeRevision;
    result.instructionsNeedReview = track.instructionsNeedReview;
    result.departureHoldingPoint = AssignedHoldingPoint(track, now);
    if (!track.hasSample) { result.dataQuality = "NO DATA"; result.routeMessage = track.routeError; return result; }
    const double age = (std::max)(0.0, now - track.sample.receivedAt) + track.sample.reportedAgeSeconds;
    result.reportAgeSeconds = age; result.dataQuality = age > 20.0 ? "LOST" : age > 10.0 ? "STALE" : track.match.ambiguous ? "AMBIGUOUS" : "TRACKED";
    result.uncertaintyMetres = (std::min)(75.0, 6.0 + age * (.55 + .15 * track.speed));
    if (age <= MaxConflictAgeSeconds && track.collision) {
        const auto pair = pairs.find(callsign < track.collisionWith
            ? callsign + "|" + track.collisionWith : track.collisionWith + "|" + callsign);
        const auto other = tracks.find(track.collisionWith);
        if (pair != pairs.end() && pair->second.active && other != tracks.end() && other->second.hasSample &&
            (std::max)(0.0, now - other->second.sample.receivedAt) + other->second.sample.reportedAgeSeconds <= MaxConflictAgeSeconds) {
            result.collisionAlert = true; result.collisionCritical = track.critical;
            result.collisionWith = track.collisionWith; result.collisionMessage = track.collisionMessage;
        }
    }
    result.offTrackDeviation = age <= 20.0 && track.offTrack;
    result.offTrackAlert = result.offTrackDeviation && track.deviationKind != 4 && !track.disregardEpisode && !track.disregardPermanent;
    result.suspectedOffTrack = !result.offTrackDeviation && track.suspect && track.deviationKind != 4;
    result.stopOverrun = result.offTrackDeviation && track.deviationKind == 4;
    if (result.offTrackAlert || result.stopOverrun) result.offTrackMessage = track.deviationKind == 4 ? "Passed STOP " + StopName(track.path.progressiveStop)
        : track.deviationKind == 2 ? "Opposite movement to assigned route" : track.deviationKind == 3 ? "Position outside matched taxiway network" : "Observed taxiway differs from assigned route";
    result.controllerRoute = track.path.controller || track.instructionsNeedReview;
    result.provisionalRoute = !result.controllerRoute;
    result.routeMessage = track.routeError;
    if (age > 20.0) { result.routeMessage = "Waiting for a current position report"; return result; }
    if (track.pushing) {
        result.routeMessage = "Pushback: waiting for a confirmed taxi direction";
        result.dataQuality = "PUSHBACK";
        return result;
    }
    if (result.routeMessage.empty() && track.match.ambiguous)
        result.routeMessage = "Position ambiguous. Waiting for a unique taxiway and direction";
    if (result.routeMessage.empty() && track.offTrack && !result.stopOverrun)
        result.routeMessage = track.recovery.empty() ? "No confirmed rejoin preserving the assigned instructions" :
            "Map shows a proposed rejoin. The assigned route is unchanged";
    result.speedMetresPerSecond = track.speed;
    result.holdingAtStop = track.holdingAtStop && age <= 10.0;
    result.canUndo = !track.editHistory.empty() && !track.offTrack && !track.departureComplete;
    result.canRedo = !track.redoHistory.empty() && !track.offTrack && !track.departureComplete;
    // Lists always show the assignment. A recovery is a proposal until
    // expressly accepted and is drawn only on the map.
    const auto& assigned = track.instructionsNeedReview ? track.pendingPlan : track.Assigned();
    if (assigned.empty()) return result;
    const double measured = track.instructionsNeedReview ? track.pendingProgress : track.progress;
    result.stopIds = StopIds(assigned);
    if (!result.stopIds.empty()) {
        result.progressiveStop = StopName(result.stopIds.front());
        if (!track.instructionsNeedReview)
            result.distanceToStopMetres = (std::max)(0.0, assigned.stops.front().distance - measured);
    }
    const auto append = [&](const std::string& value) {
        if (!result.taxiwayRoute.empty()) result.taxiwayRoute += ' ';
        result.taxiwayRoute += value;
    };
    std::string lastTaxiway;
    std::size_t next = 0;
    for (std::size_t i = 0; i < assigned.edges.size(); ++i) {
        if (assigned.cumulative[i+1] > measured || i + 1 == assigned.edges.size()) {
            const auto name = TaxiwayName(data.edges[assigned.edges[i]]);
            if (!name.empty() && name != lastTaxiway) {
                if (!lastTaxiway.empty() && result.nextTaxiway.empty()) result.nextTaxiway = name;
                append(name);
                lastTaxiway = name;
            }
        }
        while (next < assigned.stops.size() && assigned.stops[next].edgeIndex == i)
            append("STOP " + assigned.stops[next++].id);
    }
    if (track.instructionsNeedReview || track.path.empty()) return result;
    result.routeAvailable = true;
    if (track.context.movement == "departure") result.taxiRunway = track.context.runway;
    if (track.context.movement == "arrival") result.taxiStand = track.context.standId;
    result.distanceRemainingMetres = (std::max)(0.0, assigned.distance - measured);
    result.recoveryProposed = age <= 10.0 && track.offTrack && !track.match.ambiguous && !track.recovery.empty();
    if (!geometry) return result;

    const auto& display = result.recoveryProposed ? track.recovery : assigned;
    const double progress = result.recoveryProposed ? track.match.progress * data.edges[display.edges.front()].length : measured;
    const auto current = data.PointAt(display, progress);
    if (!current.valid) return result;
    result.remainingRoute.reserve(display.nodes.size() + display.stops.size());
    result.remainingRoute.push_back(Geographic(current.p, *data.airport));
    next = 0;
    for (std::size_t i = 0; i < display.edges.size(); ++i) {
        const bool changed = !result.recoveryProposed && i < display.controllerSegments.size() && display.controllerSegments[i];
        double drawn = progress;
        while (next < display.stops.size() && display.stops[next].edgeIndex == i) {
            const auto& stop = display.stops[next];
            if (stop.distance > drawn + .00001) {
                auto p = Geographic(data.PointAt(display, stop.distance).p, *data.airport);
                p.controllerSegment = changed;
                p.beyondStop = next > 0;
                result.remainingRoute.push_back(std::move(p));
            }
            auto& marker = result.remainingRoute.back();
            marker.nodeId = marker.stopId = stop.id;
            drawn = stop.distance;
            ++next;
        }
        if (display.cumulative[i+1] <= drawn + .01) continue;
        const auto& node = data.nodes[display.nodes[i+1]];
        RoutePoint point;
        point.latitude = node.latitude; point.longitude = node.longitude; point.nodeId = node.id;
        point.editable = i + 1 < display.edges.size() && data.IsJunction(display.nodes[i+1]);
        point.controllerSegment = changed;
        point.beyondStop = next > 0;
        result.remainingRoute.push_back(std::move(point));
    }
    return result;
}

Snapshot Engine::GetListSnapshot(const std::string& callsign, double now) const
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto found = impl_->tracks.find(callsign);
    return found == impl_->tracks.end() ? Snapshot() : impl_->SnapshotFor(callsign, found->second, now, false);
}

bool Engine::CompatibleHoldingPoints(const std::string& callsign, const std::string& runway,
    std::vector<std::string>& out, std::vector<std::string>* ppr) const
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    out.clear();
    if (ppr) ppr->clear();
    const auto it = impl_->tracks.find(callsign);
    if (!impl_->data.ready || it == impl_->tracks.end() || !it->second.hasContext) return false;
    auto context = it->second.context;
    if (context.airport != impl_->data.airport->icao || context.movement != "departure" ||
        ConfigurationMask(context.configuration) == 3) return false;
    if (!runway.empty()) context.runway = VsmrHoldingPoint::NormalizeRunway(runway);
    if (context.runway.empty()) return false;
    for (const auto& access : impl_->data.accesses) {
        if (!CompatibleAccess(access, context)) continue;
        const auto id = AccessName(access.locationId);
        out.push_back(id);
        if (ppr && access.ppr) ppr->push_back(id);
    }
    return true;
}

std::string Engine::DepartureHoldingPoint(const std::string& callsign, double now) const
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto found = impl_->tracks.find(callsign);
    return found == impl_->tracks.end() ? std::string() : AssignedHoldingPoint(found->second, now);
}
Snapshot Engine::GetSnapshot(const std::string& callsign, double now) const { std::lock_guard<std::mutex> lock(impl_->mutex); const auto found = impl_->tracks.find(callsign); return found == impl_->tracks.end() ? Snapshot() : impl_->SnapshotFor(callsign, found->second, now); }
std::vector<Snapshot> Engine::GetSnapshots(double now) const { std::lock_guard<std::mutex> lock(impl_->mutex); std::vector<Snapshot> results; results.reserve(impl_->tracks.size()); for (const auto& track : impl_->tracks) results.push_back(impl_->SnapshotFor(track.first, track.second, now)); return results; }
void Engine::Forget(const std::string& callsign) { std::lock_guard<std::mutex> lock(impl_->mutex); impl_->tracks.erase(callsign); for (auto it = impl_->pairs.begin(); it != impl_->pairs.end();) { if (it->second.first == callsign || it->second.second == callsign) it = impl_->pairs.erase(it); else ++it; } }
void Engine::Clear() { std::lock_guard<std::mutex> lock(impl_->mutex); impl_->tracks.clear(); impl_->pairs.clear(); impl_->lastAdvance = -Infinity; }
RoutePoint Engine::FindIntersection(double latitude, double longitude, double maximum) const
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    RoutePoint result;
    if (!std::isfinite(latitude) || !std::isfinite(longitude) || !std::isfinite(maximum) || maximum <= 0) return result;
    const Point p = Project(latitude, longitude, *impl_->data.airport);
    for (std::size_t i = 0; i < impl_->data.nodes.size(); ++i) if (impl_->data.IsJunction(static_cast<int>(i))) {
        const auto& node = impl_->data.nodes[i]; const double distance = Distance(p, node.p);
        if (distance < maximum || distance == maximum && !result.nodeId.empty() && node.id < result.nodeId) {
            maximum = distance; result.latitude = node.latitude; result.longitude = node.longitude; result.nodeId = node.id; result.editable = true;
        }
    }
    return result;
}
std::string Engine::NearestIntersection(double latitude, double longitude, double maximum) const
{
    return FindIntersection(latitude, longitude, maximum).nodeId;
}

RouteResult Engine::FindRoute(const std::string& origin, const std::string& destination, const Context& context) const
{
    std::lock_guard<std::mutex> lock(impl_->mutex); RouteResult result;
    const auto& data = impl_->data;
    if (!data.ready) { result.error = "Smart Ground data unavailable"; return result; }
    const auto resolve = [&](const std::string& id) {
        const auto stand = data.ResolveStand(id);
        const auto location = data.locations.find(stand.empty() ? id : stand);
        return stand.empty() && location != data.locations.end() && location->second.kind == 1
            ? data.locations.end() : location;
    };
    const auto from = resolve(origin), to = resolve(destination);
    if (from == data.locations.end()) { result.error = "Unknown or disconnected origin: " + origin; return result; }
    if (to == data.locations.end()) { result.error = "Unknown or disconnected destination: " + destination; return result; }
    const auto intent = NormalizeContext(data, context);
    const auto& standard = impl_->StandardRoute(from->second.node, to->second.node, intent, from->first, to->first);
    const auto& path = standard.path;
    result.available = !path.empty(); result.distanceMetres = path.distance;
    for (int node : path.nodes) result.nodeIds.push_back(impl_->data.nodes[node].id); for (int edge : path.edges) result.edgeIds.push_back(impl_->data.edges[edge].id);
    if (!result.available) result.error = standard.diagnostics.Describe(intent);
    return result;
}
}
