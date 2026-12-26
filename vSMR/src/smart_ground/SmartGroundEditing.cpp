#include "smart_ground/SmartGroundInternal.hpp"
#include <algorithm>
#include <cctype>
#include <sstream>

namespace VsmrSmartGround
{
void Data::AddStop(const std::string& name, Point label, Point position, int node)
{
    // MIDDLE labels are deliberately offset from their respective axes.
    static const char* const axes[] = { "N", "F", "B", "Q" };
    const bool middle = name.size() == 8 && name.compare(0, 7, "MIDDLE ") == 0 && name[7] >= '1' && name[7] <= '4';
    if (name.empty() || !std::isfinite(position.x) || !std::isfinite(position.y)) return;
    Stop best{ -1, 0, {}, label };
    double nearest = middle ? 150.0 : 60.0;
    const auto candidates = node >= 0 ? nodes[node].edges : NearbyEdges(position, nearest);
    for (int i : candidates) {
        const auto& edge = edges[i];
        if (edge.kind != 0 || edge.excluded || (middle && edge.name != axes[name[7] - '1'])) continue;
        const Point a = nodes[edge.from].p, b = nodes[edge.to].p;
        const double dx = b.x - a.x, dy = b.y - a.y, length2 = dx * dx + dy * dy;
        if (length2 < 1e-8) continue;
        const double fraction = Clamp(((position.x - a.x) * dx + (position.y - a.y) * dy) / length2, 0.0, 1.0);
        const Point location{ a.x + dx * fraction, a.y + dy * fraction };
        const double distance = Distance(position, location) + (edge.name == name ? 0.0 : 6.0);
        if (distance > nearest || (distance == nearest && best.edge >= 0 && best.edge < i)) continue;
        nearest = distance;
        best = { i, fraction, Geographic(location), label };
    }
    if (best.edge < 0) return;
    best.point.nodeId = name;
    // Repeated labels (e.g. TU1) must select the clicked location.
    int occurrence = 1;
    for (const auto& stop : stops) if (stop.point.nodeId == best.point.nodeId)
        best.point.nodeId = name + "#" + std::to_string(++occurrence);
    stops.push_back(std::move(best));
}

std::string Engine::NearestStop(double latitude, double longitude, double radius) const
{
    if (!std::isfinite(radius) || radius <= 0 || !std::isfinite(latitude) || !std::isfinite(longitude)) return {};
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (!impl_->data.ready) return {};
    const Point click = Project(latitude, longitude);
    std::string result;
    for (const auto& stop : impl_->data.stops) {
        const double distance = (std::min)(Distance(click, stop.label),
            Distance(click, Project(stop.point.latitude, stop.point.longitude)));
        if (distance < radius) { radius = distance; result = stop.point.nodeId; }
    }
    return result;
}

std::vector<RoutePoint> Engine::ProgressiveStops() const
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    std::vector<RoutePoint> result;
    for (const auto& stop : impl_->data.stops) result.push_back(stop.point);
    return result;
}

const Data::Stop* Data::FindStop(const std::string& id) const
{
    const auto found = std::find_if(stops.begin(), stops.end(),
        [&](const Stop& marker) { return marker.point.nodeId == id; });
    return found == stops.end() ? nullptr : &*found;
}

double Data::StopFraction(const Stop& stop, int index, int from) const
{
    const Edge& edge = edges[index];
    const Edge& marked = edges[stop.edge];
    if (stop.fraction <= 1e-8 || stop.fraction >= 1.0 - 1e-8) {
        const int node = stop.fraction < .5 ? marked.from : marked.to;
        return node == (edge.from == from ? edge.to : edge.from) ? 1.0 : -1.0;
    }
    if (index != stop.edge) return -1.0;
    return edge.from == from ? stop.fraction : 1.0 - stop.fraction;
}

namespace
{
constexpr std::size_t MaximumStops = 16;

bool ResolveStops(const Data& data, const std::vector<std::string>& ids, std::vector<const Data::Stop*>& markers)
{
    if (ids.size() > MaximumStops) return false;
    for (const auto& id : ids) {
        const auto* marker = data.FindStop(id);
        if (!marker || std::find(markers.begin(), markers.end(), marker) != markers.end()) return false;
        markers.push_back(marker);
    }
    return true;
}

// Place cuts on the directed polyline, including multiple stops on a single
// edge. Never manufacture a detour to revisit an already passed point.
bool PlaceStops(const Data& data, Path& path, const std::vector<const Data::Stop*>& markers, double progress)
{
    path.stops.clear();
    path.progressiveStop.clear();
    double previous = progress;
    for (const auto* marker : markers) {
        bool found = false;
        for (std::size_t i = 0; i < path.edges.size(); ++i) {
            const double fraction = data.StopFraction(*marker, path.edges[i], path.nodes[i]);
            if (fraction < 0.0) continue;
            const double at = path.cumulative[i] + fraction * data.edges[path.edges[i]].length;
            if (at <= previous + .1) continue;
            path.stops.push_back({marker->point.nodeId, i, at});
            previous = at;
            found = true;
            break;
        }
        if (!found) return false;
    }
    return true;
}

std::vector<std::string> FutureTaxiways(const Data& data, const Path& path, double progress)
{
    const auto& names = path.requestedTaxiways;
    std::size_t first = 0;
    for (std::size_t i = 0; first < names.size() && i < path.edges.size() && path.cumulative[i + 1] <= progress; ++i)
        if (TaxiwayName(data.edges[path.edges[i]]) == names[first]) ++first;
    return { names.begin() + static_cast<std::ptrdiff_t>(first), names.end() };
}

std::vector<int> FutureWaypoints(const Path& path, double progress)
{
    std::vector<int> result;
    for (int node : path.waypoints) {
        const auto at = std::find(path.nodes.begin(), path.nodes.end(), node);
        if (at != path.nodes.end() && path.cumulative[static_cast<std::size_t>(at - path.nodes.begin())] > progress + .1)
            result.push_back(node);
    }
    return result;
}

// A controller's "N STOP ... B3" places the stop after entering N and
// before entering B3. Reject contradictions instead of moving a STOP to
// another part of the route while normalizing the list.
bool CheckStopOrder(const Data& data, const Path& path, double progress,
    const std::vector<std::string>& names, const std::vector<std::size_t>& after, std::string& error)
{
    if (after.empty() || names.empty()) return true;
    std::size_t name = 0, stop = 0;
    for (std::size_t i = 0; i < path.edges.size(); ++i) {
        if (name < names.size() && (path.cumulative[i+1] > progress || i + 1 == path.edges.size()) &&
            TaxiwayName(data.edges[path.edges[i]]) == names[name]) ++name;
        while (stop < path.stops.size() && path.stops[stop].edgeIndex == i) {
            if (stop >= after.size() || name != after[stop]) {
                error = "STOP " + path.stops[stop].id + " is not between the specified taxiways";
                return false;
            }
            ++stop;
        }
    }
    return true;
}

// A recalculation while stopped may place the observed centre a few
// metres beyond the line. This grace applies only to the same active stop.
double StopSearchStart(const Track& track, double measured, const std::vector<std::string>& ids)
{
    if (ids.empty()) return measured;
    if (track.approachedStop && track.path.progressiveStop == ids.front()) return measured - .2;
    if (!track.pendingPlan.stops.empty()) {
        const auto& first = track.pendingPlan.stops.front();
        if (first.id == ids.front() && first.distance - track.pendingProgress <= 15.0)
            return measured - 15.1;
    }
    return measured;
}

bool Fresh(const Track& track, double now)
{
    return track.hasSample && (std::max)(0.0, now - track.sample.receivedAt) + track.sample.reportedAgeSeconds <= 20.0;
}
}

Path Engine::Impl::ControllerPath(const Track& track, const Path& prefix,
    const std::vector<int>& waypoints, const std::vector<std::string>& ids, const std::vector<std::string>& names) const
{
    const Path& destination = track.standard.empty() ? track.Assigned() : track.standard;
    if (destination.empty() || prefix.nodes.empty()) return {};
    std::vector<const Data::Stop*> markers;
    if (!ResolveStops(data, ids, markers)) return {};
    const double measured = track.offTrack && !prefix.edges.empty()
        ? track.match.progress * data.edges[prefix.edges.front()].length : track.progress;
    // The part of the current edge between the aircraft and its exit is
    // fixed by the observation. Consume stops on it before expanding A*.
    auto required = markers;
    if (!prefix.edges.empty()) {
        double previous = StopSearchStart(track, measured, ids);
        for (const auto* marker : markers) {
            const double fraction = data.StopFraction(*marker, prefix.edges.back(), prefix.nodes[prefix.nodes.size()-2]);
            if (fraction < 0.0) break;
            const double at = prefix.cumulative[prefix.edges.size()-1] + fraction * data.edges[prefix.edges.back()].length;
            if (at <= previous + .1) return {};
            required.erase(required.begin());
            previous = at;
        }
    }
    auto route = data.Search(prefix.nodes.back(), destination.nodes.back(), track.context, track.originId,
        track.destinationId, true, &prefix, waypoints, names, required);
    if (route.empty() || !PlaceStops(data, route, markers, StopSearchStart(track, measured, ids))) return {};
    return route;
}

bool Engine::Impl::ChangeStops(Track& track, const std::vector<std::string>& ids, std::string& error,
    const std::vector<std::string>& names, const std::vector<std::size_t>& after)
{
    if (track.path.empty() || !Fresh(track, lastAdvance) || track.departureComplete || track.pushing) {
        error = "A current active route is required"; return false;
    }
    std::vector<const Data::Stop*> markers;
    if (!ResolveStops(data, ids, markers)) { error = "Unknown or duplicate stop, or more than 16 stops"; return false; }
    if (track.instructionsNeedReview) { error = "Review or reset the route before changing stops"; return false; }
    const auto& existing = track.Assigned();
    if (ids == StopIds(existing)) {
        error.clear();
        return CheckStopOrder(data, existing, track.progress, names, after, error);
    }
    Path candidate = existing;
    const bool retainFirst = !ids.empty() && track.path.progressiveStop == ids.front();
    const double measured = track.progress - (retainFirst && track.approachedStop ? .2 : 0.0);
    // Adding or clearing a limit on the existing path must preserve the exact
    // controller geometry, including the part beyond the first limit.
    if (!PlaceStops(data, candidate, markers, measured)) {
        // A stop already on this path but behind the aircraft or out of
        // sequence is a selection error, not a request to loop back.
        double previous = measured;
        for (const auto* marker : markers) {
            for (std::size_t i = 0; i < existing.edges.size(); ++i) {
                const double fraction = data.StopFraction(*marker, existing.edges[i], existing.nodes[i]);
                if (fraction < 0.0) continue;
                const double at = existing.cumulative[i] + fraction * data.edges[existing.edges[i]].length;
                if (at <= previous + .1) { error = "Stop already passed or out of order"; return false; }
                previous = at; break;
            }
        }
        Path prefix;
        if (!CurrentPrefix(track, prefix, error)) return false;
        candidate = ControllerPath(track, prefix, FutureWaypoints(existing, track.progress), ids,
            FutureTaxiways(data, existing, track.progress));
        if (candidate.empty()) { error = "No legal forward route through these stops to the destination"; return false; }
    }
    if (!CheckStopOrder(data, candidate, track.progress, names, after, error)) return false;
    const bool controller = candidate.controller;
    CommitRoute(track, std::move(candidate), controller);
    error.clear(); return true;
}

bool Engine::SetProgressiveStop(const std::string& callsign, const std::string& stop, std::string& error)
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto found = impl_->tracks.find(callsign);
    if (found == impl_->tracks.end()) { error = "No route for this aircraft"; return false; }
    auto ids = StopIds(found->second.Assigned());
    if (stop.empty()) {
        if (ids.empty()) { error = "No active stop"; return false; }
        ids.erase(ids.begin());
    } else if (ids.empty()) ids.push_back(stop);
    else ids.front() = stop;
    return impl_->ChangeStops(found->second, ids, error);
}

bool Engine::AppendStop(const std::string& callsign, const std::string& id, std::string& error)
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto found = impl_->tracks.find(callsign);
    if (found == impl_->tracks.end()) { error = "No route for this aircraft"; return false; }
    auto ids = StopIds(found->second.Assigned());
    ids.push_back(id);
    return impl_->ChangeStops(found->second, ids, error);
}

bool Engine::ReplaceStop(const std::string& callsign, const std::string& oldId, const std::string& newId, std::string& error)
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto found = impl_->tracks.find(callsign);
    if (found == impl_->tracks.end()) { error = "No route for this aircraft"; return false; }
    auto ids = StopIds(found->second.Assigned());
    const auto at = std::find(ids.begin(), ids.end(), oldId);
    if (at == ids.end()) { error = "That stop is no longer assigned"; return false; }
    if (newId.empty()) ids.erase(at);
    else *at = newId;
    return impl_->ChangeStops(found->second, ids, error);
}

void MarkControllerSegments(Path& candidate, const Path& standard)
{
    // Hunt-Szymanski alignment of directed source-edge occurrences. This is
    // the longest common subsequence without a quadratic route-size matrix;
    // an early detour touching an official edge cannot consume a later rejoin.
    candidate.controllerSegments.assign(candidate.edges.size(), candidate.controller);
    if (candidate.controller) {
        const auto key = [](int edge, int from) { return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(edge)) << 32) | static_cast<std::uint32_t>(from); };
        std::unordered_map<std::uint64_t, std::vector<std::size_t>> positions;
        for (std::size_t i = 0; i < standard.edges.size(); ++i) positions[key(standard.edges[i], standard.nodes[i])].push_back(i);
        struct Link { std::size_t candidate = 0; int parent = -1; };
        std::vector<Link> links; std::vector<std::size_t> tails; std::vector<int> tailLinks;
        for (std::size_t i = 0; i < candidate.edges.size(); ++i) {
            const auto found = positions.find(key(candidate.edges[i], candidate.nodes[i]));
            if (found == positions.end()) continue;
            for (auto occurrence = found->second.rbegin(); occurrence != found->second.rend(); ++occurrence) {
                const auto at = static_cast<std::size_t>(std::lower_bound(tails.begin(), tails.end(), *occurrence) - tails.begin());
                const int link = static_cast<int>(links.size()); links.push_back({ i, at ? tailLinks[at - 1] : -1 });
                if (at == tails.size()) { tails.push_back(*occurrence); tailLinks.push_back(link); }
                else { tails[at] = *occurrence; tailLinks[at] = link; }
            }
        }
        if (!tailLinks.empty()) for (int link = tailLinks.back(); link >= 0; link = links[link].parent) candidate.controllerSegments[links[link].candidate] = false;
    }
}

bool Engine::Impl::CurrentPrefix(const Track& track, Path& prefix, std::string& error) const
{
    if (!track.hasSample || track.path.empty()) { error = "No assigned connected route"; return false; }
    if (track.offTrack) {
        if (!track.match.valid || track.match.ambiguous || !data.AllowArc(track.match.edge, track.match.from, track.context)) { error = "No legal directed continuation from the observed position"; return false; }
        prefix.nodes = { track.match.from, track.match.to }; prefix.edges = { track.match.edge };
    } else {
        const auto current = data.PointAt(track.path, track.progress);
        if (!current.valid) { error = "The current position is not established"; return false; }
        const std::size_t count = static_cast<std::size_t>(current.routeIndex) + (current.progress <= 1e-10 ? 1U : 2U);
        prefix.nodes.assign(track.path.nodes.begin(), track.path.nodes.begin() + static_cast<std::ptrdiff_t>(count));
        prefix.edges.assign(track.path.edges.begin(), track.path.edges.begin() + static_cast<std::ptrdiff_t>(count - 1));
    }
    data.Rebuild(prefix); return true;
}

void Engine::Impl::ApplyRoute(Track& track, Path candidate, bool controller) const
{
    candidate.controller = controller; candidate.revision = track.path.revision + 1;
    MarkControllerSegments(candidate, track.standard);
    const bool wasOffTrack = track.offTrack; const double previousProgress = track.progress;
    const auto oldPoint = data.PointAt(track.path, previousProgress);
    const auto entered = oldPoint.valid ? static_cast<std::size_t>(oldPoint.routeIndex) + 1 : 0;
    const bool keepPrefix = !wasOffTrack && entered && candidate.edges.size() >= entered &&
        candidate.nodes.front() == track.path.nodes.front() && std::equal(track.path.edges.begin(), track.path.edges.begin() + static_cast<std::ptrdiff_t>(entered), candidate.edges.begin());
    const bool sameStop = !candidate.stops.empty() && candidate.stops.front().id == track.path.progressiveStop;
    track.pendingPlan = {};
    track.instructionsNeedReview = false;
    track.plan = {};
    if (!candidate.stops.empty()) {
        // Keep the entire last edge for measuring crossings. The distance,
        // not the graph node at its end, limits movement prediction.
        track.plan = candidate;
        const auto& limit = track.plan.stops.front();
        candidate.edges.resize(limit.edgeIndex + 1);
        candidate.nodes.resize(limit.edgeIndex + 2);
        candidate.cumulative.resize(limit.edgeIndex + 2);
        candidate.controllerSegments.resize(limit.edgeIndex + 1);
        candidate.distance = limit.distance;
        candidate.progressiveStop = limit.id;
        candidate.stops.clear();
        candidate.controller = true;
    }
    const bool sameLeg = sameStop && track.path.edges == candidate.edges && track.path.nodes == candidate.nodes;
    track.path = std::move(candidate);
    track.recovery = {};
    track.routeError.clear();
    // An edit beyond a stop cannot clear an existing stop violation.
    if (sameLeg) return;
    if (!sameStop) {
        const bool atStop = !track.path.progressiveStop.empty() &&
            Distance(track.raw, data.PointAt(track.path, track.path.distance).p) <= 15.0;
        track.approachedStop = atStop;
        track.holdingAtStop = atStop && track.sample.groundSpeedKnots * KnotsToMetres <= 1.0;
    }
    track.match = data.Associate(track.raw, track.speed >= 1.5 ? track.movementHeading : std::numeric_limits<double>::quiet_NaN(), track.speed, track.path, keepPrefix ? previousProgress : 0.0, 0, keepPrefix);
    const double observed = track.match.routeIndex >= 0 ? track.match.routeDistance : 0.0;
    track.progress = (std::min)(track.path.distance, keepPrefix ? (std::max)(previousProgress, observed) : observed);
    if (sameStop && track.deviationKind == 4) return;
    if (wasOffTrack && track.deviationKind != 4 &&
        (!track.match.valid || track.match.ambiguous || track.match.routeIndex < 0)) {
        // Changing a limit on the original route does not put a deviating
        // aircraft back on that route. Keep the last verified progress.
        track.progress = (std::min)(track.path.distance, previousProgress);
        return;
    }
    track.offTrack = track.suspect = track.disregardEpisode = false;
    track.evidence = track.normalEvidence = track.deviationKind = 0;
}

void Engine::Impl::CommitRoute(Track& track, Path candidate, bool controller)
{
    // A provisional fallback under REVIEW was never an accepted route.
    if (!track.instructionsNeedReview) track.editHistory.push_back(track.Assigned());
    if (track.editHistory.size() > 32) track.editHistory.erase(track.editHistory.begin());
    track.redoHistory.clear();
    ApplyRoute(track, std::move(candidate), controller);
    track.routeRevision = track.previewRevision = nextPreviewRevision++;
}

void Engine::Impl::RestoreInstructions(Track& track)
{
    const Path& old = track.pendingPlan;
    const auto ids = StopIds(old);
    std::vector<const Data::Stop*> markers;
    Path restored;
    if (!old.controller && ResolveStops(data, ids, markers)) {
        restored = track.path;
        if (!PlaceStops(data, restored, markers, StopSearchStart(track, track.progress, ids))) restored = {};
    }
    if (restored.empty()) {
        Path prefix;
        std::string error;
        if (CurrentPrefix(track, prefix, error))
            restored = ControllerPath(track, prefix, FutureWaypoints(old, track.pendingProgress),
                ids, FutureTaxiways(data, old, track.pendingProgress));
    }
    if (restored.empty()) {
        // Keep the instructions for a later context correction. A fresh
        // standard route must not be interpreted as permission to proceed.
        track.routeError = "Review instructions: cannot reach the new destination as assigned";
        return;
    }
    const bool controller = restored.controller;
    ApplyRoute(track, std::move(restored), controller);
}

bool Engine::Impl::BuildRouteEdit(const Track& track, const std::string& anchorId, const std::string& targetId, Path& candidate, std::string& error) const
{
    if (!Fresh(track, lastAdvance) || track.departureComplete || track.instructionsNeedReview || track.pushing) {
        error = "Review the assignment and current report before dragging the route"; return false;
    }
    const auto target = data.nodeById.find(targetId);
    if (target == data.nodeById.end() || !data.IsJunction(target->second)) { error = "Drop the point near a real taxiway intersection"; return false; }
    const auto age = (std::max)(0.0, lastAdvance - track.sample.receivedAt) + track.sample.reportedAgeSeconds;
    const bool recovering = track.offTrack && !track.recovery.empty() && age <= 10.0 && !track.match.ambiguous;
    if (track.offTrack && !recovering) { error = "Waiting for a confirmed rejoin before moving route points"; return false; }
    const Path& display = recovering ? track.recovery : track.Assigned();
    const double measured = recovering ? track.match.progress * data.edges[display.edges.front()].length : track.progress;
    auto anchor = display.nodes.end();
    for (std::size_t i = 1; i + 1 < display.nodes.size(); ++i) if (display.cumulative[i] > measured + 1.0 && data.nodes[display.nodes[i]].id == anchorId) { anchor = display.nodes.begin() + static_cast<std::ptrdiff_t>(i); break; }
    if (anchor == display.nodes.end()) { error = "The displayed route has changed; select a future point"; return false; }
    const auto anchorIndex = static_cast<std::size_t>(anchor - display.nodes.begin());
    if (anchorIndex == 0 || anchorIndex + 1 >= display.nodes.size() || display.cumulative[anchorIndex] <= measured + 1.0) { error = "Travelled route and destination cannot be moved"; return false; }
    if (*anchor == target->second) { error = "The intersection is unchanged"; return false; }
    Path prefix; if (!CurrentPrefix(track, prefix, error)) return false;
    if (std::find(prefix.nodes.begin(), prefix.nodes.end(), target->second) != prefix.nodes.end()) { error = "The intersection is already travelled or currently entered"; return false; }
    std::vector<int> waypoints;
    for (int waypoint : track.Assigned().waypoints) {
        const auto position = std::find(display.nodes.begin(), display.nodes.end(), waypoint);
        if (position != display.nodes.end() && display.cumulative[static_cast<std::size_t>(position - display.nodes.begin())] > measured + 1.0) waypoints.push_back(waypoint);
    }
    const auto replacing = std::find(waypoints.begin(), waypoints.end(), *anchor);
    if (std::find(waypoints.begin(), waypoints.end(), target->second) != waypoints.end()) { error = "This intersection is already assigned"; return false; }
    if (replacing != waypoints.end()) *replacing = target->second;
    else {
        const auto insertion = std::find_if(waypoints.begin(), waypoints.end(), [&](int node) { return std::find(display.nodes.begin(), display.nodes.end(), node) > anchor; });
        waypoints.insert(insertion, target->second);
    }
    candidate = ControllerPath(track, prefix, waypoints, StopIds(track.Assigned()), FutureTaxiways(data, track.Assigned(), track.progress));
    if (candidate.empty()) { error = "No legal path through this intersection (direction, turn or aircraft restriction)"; return false; }
    error.clear(); return true;
}

bool Engine::EditRoute(const std::string& callsign, const std::string& anchorId, const std::string& targetId, std::string& error)
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto found = impl_->tracks.find(callsign);
    if (found == impl_->tracks.end() || found->second.path.empty() || !found->second.hasSample) { error = "No assigned connected route"; return false; }
    Path candidate;
    if (!impl_->BuildRouteEdit(found->second, anchorId, targetId, candidate, error)) return false;
    impl_->CommitRoute(found->second, std::move(candidate), true); error.clear(); return true;
}

bool Engine::PreviewEditRoute(const std::string& callsign, const std::string& anchorId, const std::string& targetId, Snapshot& preview, std::string& error) const
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    preview = Snapshot();
    const auto found = impl_->tracks.find(callsign);
    if (found == impl_->tracks.end() || found->second.path.empty() || !found->second.hasSample) { error = "No assigned connected route"; return false; }
    Path candidate;
    if (!impl_->BuildRouteEdit(found->second, anchorId, targetId, candidate, error)) return false;
    Track proposed = found->second;
    impl_->ApplyRoute(proposed, std::move(candidate), true);
    preview = impl_->SnapshotFor(callsign, proposed, (std::max)(proposed.sample.receivedAt, impl_->lastAdvance));
    if (!preview.routeAvailable) { error = "The latest position report is too old for a route preview"; return false; }
    error.clear(); return true;
}

bool Engine::SetTaxiwayRoute(const std::string& callsign, const std::string& text, std::string& error)
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto found = impl_->tracks.find(callsign);
    if (found == impl_->tracks.end() || found->second.path.empty()) { error = "No assigned route or destination"; return false; }
    if (text.empty() || text.size() > 512) { error = "Enter a taxiway sequence, for example N B3 D C"; return false; }
    Track& track = found->second;
    if (!Fresh(track, impl_->lastAdvance) || track.departureComplete || track.pushing) { error = "No current active route"; return false; }
    std::string normalized;
    for (unsigned char c : text) {
        if (std::isalnum(c) || c == '#') normalized.push_back(static_cast<char>(std::toupper(c)));
        else if (std::isspace(c)) normalized.push_back(' ');
        else { error = "Use taxiway names separated by spaces"; return false; }
    }
    std::vector<std::string> words, names, ids;
    std::vector<std::size_t> after;
    std::istringstream input(normalized);
    for (std::string word; input >> word;) words.push_back(word);
    const auto previous = StopIds(track.Assigned());
    for (std::size_t i = 0; i < words.size();) {
        const auto& word = words[i++];
        if (word != "STOP") {
            if (names.empty() || names.back() != word) names.push_back(word);
            if (names.size() > 64) { error = "Too many taxiways"; return false; }
            continue;
        }
        // Match a complete label, including spaced labels like MIDDLE 1
        // and disambiguators like TU1#2. Never guess a duplicate marker.
        std::string label, id;
        std::size_t next = i;
        bool ambiguous = false;
        for (std::size_t j = i; j < words.size() && words[j] != "STOP"; ++j) {
            if (!label.empty()) label += ' ';
            label += words[j];
            bool prefix = false;
            for (const auto& marker : impl_->data.stops) {
                const auto& key = marker.point.nodeId;
                if (key.compare(0, label.size(), label) != 0) continue;
                prefix = true;
                if (key != label && StopName(key) != label) continue;
                ambiguous = next == j + 1;
                id = key;
                next = j + 1;
            }
            if (!prefix) break;
        }
        if (id.empty()) { error = "Enter a known point after STOP"; return false; }
        if (ambiguous) {
            if (ids.size() >= previous.size() || StopName(previous[ids.size()]) != StopName(id)) {
                error = "Multiple stops with this name. Right-click the desired point."; return false;
            }
            id = previous[ids.size()];
        }
        ids.push_back(id);
        after.push_back(names.size());
        i = next;
    }
    if (names.empty() && ids.empty()) { error = "Enter at least one taxiway or stop"; return false; }
    const auto& assigned = track.Assigned();
    std::vector<std::string> current;
    for (std::size_t i = 0; i < assigned.edges.size(); ++i) {
        if (assigned.cumulative[i+1] <= track.progress && i + 1 < assigned.edges.size()) continue;
        const auto name = TaxiwayName(impl_->data.edges[assigned.edges[i]]);
        if (!name.empty() && (current.empty() || current.back() != name)) current.push_back(name);
    }
    if (!track.instructionsNeedReview && (names.empty() || (names == current && (assigned.controller || !ids.empty() || !previous.empty()))))
        return impl_->ChangeStops(track, ids, error, names, after);
    for (const auto& requested : names)
        if (std::none_of(impl_->data.edges.begin(), impl_->data.edges.end(),
            [&](const Edge& edge) { return TaxiwayName(edge) == requested; })) {
            error = "Unknown taxiway: " + requested; return false;
        }
    Path prefix;
    if (!impl_->CurrentPrefix(track, prefix, error)) return false;
    Path candidate = impl_->ControllerPath(track, prefix, {}, ids, names);
    if (candidate.empty()) { error = "No legal forward route through that taxiway and stop sequence"; return false; }
    const double measured = track.offTrack && !prefix.edges.empty()
        ? track.match.progress * impl_->data.edges[prefix.edges.front()].length : track.progress;
    if (!CheckStopOrder(impl_->data, candidate, measured, names, after, error)) return false;
    impl_->CommitRoute(track, std::move(candidate), true); error.clear(); return true;
}

bool Engine::ResetRoute(const std::string& callsign, std::string& error)
{
    std::lock_guard<std::mutex> lock(impl_->mutex); const auto found = impl_->tracks.find(callsign);
    if (found == impl_->tracks.end() || found->second.path.empty()) { error = "No assigned route or destination"; return false; }
    Track& track = found->second; Path prefix;
    if (!impl_->CurrentPrefix(track, prefix, error)) return false;
    if (!Fresh(track, impl_->lastAdvance) || track.departureComplete || track.pushing) { error = "No current active route"; return false; }
    if (!track.offTrack && !track.standard.empty() && track.standard.nodes.size() >= prefix.nodes.size() &&
        std::equal(prefix.nodes.begin(), prefix.nodes.end(), track.standard.nodes.begin()) &&
        std::equal(prefix.edges.begin(), prefix.edges.end(), track.standard.edges.begin())) {
        impl_->CommitRoute(track, track.standard, false);
        error.clear(); return true;
    }
    // Reset replans the untravelled future from the actual directed arc. A
    // historical gate/passed controller detour must not constrain the reset.
    const auto observed = track.offTrack ? track.match : impl_->data.PointAt(track.path, track.progress);
    if (!observed.valid) { error = "Current directed position is unavailable"; return false; }
    prefix.nodes = { observed.from, observed.to }; prefix.edges = { observed.edge }; impl_->data.Rebuild(prefix);
    const std::string origin = "observed:" + impl_->data.nodes[prefix.nodes.front()].id;
    const Path& original = track.standard.empty() ? track.path : track.standard;
    Path candidate = impl_->data.Search(prefix.nodes.back(), original.nodes.back(), track.context, origin, track.destinationId, false, &prefix);
    if (candidate.empty()) { error = "No legal standard route from the observed position"; return false; }
    impl_->CommitRoute(track, std::move(candidate), false); track.standard = track.path; error.clear(); return true;
}

void Engine::DisregardOffTrack(const std::string& callsign, bool permanent)
{
    std::lock_guard<std::mutex> lock(impl_->mutex); const auto found = impl_->tracks.find(callsign);
    if (found == impl_->tracks.end()) return;
    if (permanent) found->second.disregardPermanent = true;
    else if (found->second.offTrack) found->second.disregardEpisode = true;
    found->second.previewRevision = impl_->nextPreviewRevision++;
}

bool Engine::Impl::StepHistory(const std::string& callsign, bool redo, std::string& error)
{
    const auto found = tracks.find(callsign);
    if (found == tracks.end()) { error = "No active route"; return false; }
    auto& track = found->second;
    auto& source = redo ? track.redoHistory : track.editHistory;
    auto& destination = redo ? track.editHistory : track.redoHistory;
    if (source.empty()) { error = redo ? "No route edit to redo" : "No route edit to undo"; return false; }
    const Path& candidate = source.back();
    Path prefix;
    if (track.offTrack || track.departureComplete || track.pushing || !Fresh(track, lastAdvance) ||
        !data.Validate(candidate, track.context) || !CurrentPrefix(track, prefix, error)) {
        error = "The saved route is not legal from this observation"; return false;
    }
    if (candidate.nodes.size() < prefix.nodes.size() ||
        !std::equal(prefix.nodes.begin(), prefix.nodes.end(), candidate.nodes.begin()) ||
        !std::equal(prefix.edges.begin(), prefix.edges.end(), candidate.edges.begin()) ||
        (!candidate.stops.empty() && candidate.stops.front().distance + .1 < track.progress)) {
        error = "The aircraft has passed the changed branch or stop. Assign a forward route."; return false;
    }
    destination.push_back(track.Assigned());
    const bool controller = candidate.controller;
    ApplyRoute(track, std::move(source.back()), controller);
    source.pop_back();
    track.routeRevision = track.previewRevision = nextPreviewRevision++;
    error.clear(); return true;
}

bool Engine::UndoRoute(const std::string& callsign, std::string& error)
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->StepHistory(callsign, false, error);
}
bool Engine::RedoRoute(const std::string& callsign, std::string& error)
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->StepHistory(callsign, true, error);
}
}
