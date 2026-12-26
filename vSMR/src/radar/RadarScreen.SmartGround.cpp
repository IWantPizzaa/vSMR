#include "platform/windows/PrecompiledHeader.hpp"
#include "radar/RadarScreen.hpp"
#include "radar/SmartGroundOverlayLogic.hpp"
#include "insets/InsetWindow.hpp"
#include "smart_ground/SmartGroundEngine.hpp"
#include "integrations/SmartGroundIntegration.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace
{
    double SmartGroundNow() { return static_cast<double>(::GetTickCount64()) / 1000.0; }

    class SavedSmartGroundGraphics
    {
    public:
        explicit SavedSmartGroundGraphics(Gdiplus::Graphics& graphics) : graphics_(graphics), state_(graphics.Save()) {}
        ~SavedSmartGroundGraphics() { graphics_.Restore(state_); }
    private:
        Gdiplus::Graphics& graphics_;
        Gdiplus::GraphicsState state_;
    };

    std::string SelectedSmartGroundCallsign(CSMRRadar& radar, const VsmrScene::RadarScene* scene)
    {
        // ASEL changes also originate in EuroScope lists, not only our painted
        // symbol. Query its current value rather than retaining a click cache.
        const auto selected = radar.GetPlugIn()->RadarTargetSelectASEL();
        if (selected.IsValid())
        {
            const char* callsign = selected.GetCallsign();
            if (callsign != nullptr && callsign[0] != '\0') return callsign;
        }
        const auto selectedPlan = radar.GetPlugIn()->FlightPlanSelectASEL();
        if (selectedPlan.IsValid())
        {
            const char* callsign = selectedPlan.GetCallsign();
            if (callsign != nullptr && callsign[0] != '\0') return callsign;
        }
        (void)scene; // A stale scene selection must not survive live deselection.
        return {};
    }

    CPosition RoutePosition(const VsmrSmartGround::RoutePoint& point)
    {
        CPosition result;
        result.m_Latitude = point.latitude;
        result.m_Longitude = point.longitude;
        return result;
    }

    bool HasStop(const VsmrSmartGround::Snapshot& snapshot, const std::string& id)
    {
        return std::find(snapshot.stopIds.begin(), snapshot.stopIds.end(), id) != snapshot.stopIds.end();
    }

    void DrawRemainingRoute(Gdiplus::Graphics& graphics, const VsmrSmartGround::Snapshot& snapshot,
        const std::function<POINT(const CPosition&)>& project, bool preview)
    {
        const auto& route = snapshot.remainingRoute;
        if (route.size() < 2) return;
        std::vector<Gdiplus::PointF> points;
        points.reserve(route.size());
        for (const auto& point : route)
        {
            const auto pixel = project(RoutePosition(point));
            points.emplace_back(static_cast<float>(pixel.x), static_cast<float>(pixel.y));
        }
        std::size_t next = 1;
        while (next < route.size() && !route[next].beyondStop) ++next;
        if (!preview)
        {
            Gdiplus::Pen standard(Gdiplus::Color(55, 196, 238, 123), 5.0f), assigned(Gdiplus::Color(55, 118, 200, 255), 5.0f);
            for (std::size_t i = 1; i < next; ++i)
                graphics.DrawLine(route[i].controllerSegment ? &assigned : &standard, points[i - 1], points[i]);
        }
        Gdiplus::Pen standard(Gdiplus::Color(preview ? 75 : 225, 196, 238, 123), 2.0f);
        Gdiplus::Pen assigned(Gdiplus::Color(preview ? 90 : 225, 118, 200, 255), 2.0f);
        for (std::size_t i = 1; i < next; ++i)
            graphics.DrawLine(route[i].controllerSegment ? &assigned : &standard, points[i - 1], points[i]);
        if (next < route.size())
        {
            // Draw the whole continuation in one stroke so short edges don't
            // restart the dash pattern at every bend.
            Gdiplus::Pen future(Gdiplus::Color(preview ? 95 : 215, 169, 178, 186), 2.0f);
            future.SetDashStyle(Gdiplus::DashStyleDash);
            graphics.DrawLines(&future, points.data() + next - 1, static_cast<int>(points.size() - next + 1));
        }
    }
}

void CSMRRadar::ResetSmartGroundInteraction()
{
    ClearSmartGroundDrag();
    PendingSmartGroundAlertCallsign.clear();
    PendingSmartGroundStop = {};
    SmartGroundGesture = {};
    SmartGroundSelectionRevision = 0;
    SmartGroundSelection = {};
    SmartGroundStopClick = {}; SmartGroundStopFailure = {};
    SmartGroundControls.clear();
    SmartGroundUnproject.clear();
    SmartGroundViewAreas.clear();
}

bool CSMRRadar::CancelSmartGroundGesture(HWND foreground)
{
    const bool pressed = SmartGroundGesture.type && !SmartGroundGesture.cancelled &&
        (::GetKeyState(SmartGroundGesture.right ? VK_RBUTTON : VK_LBUTTON) & 0x8000) != 0;
    if (!pressed && !SmartGroundDragging && SmartGroundStopClick.viewport < 0) return false;
    const HWND host = AvisoRefreshHostWindow.load(std::memory_order_acquire);
    if (!host || !foreground || ::GetAncestor(host, GA_ROOT) != ::GetAncestor(foreground, GA_ROOT)) return false;
    SmartGroundGesture.cancelled = true;
    SmartGroundStopClick = {};
    ClearSmartGroundDrag();
    ::InvalidateRect(host, nullptr, FALSE);
    return true;
}

void CSMRRadar::BeginSmartGroundGesture(int objectType, const char* objectId, POINT point, int button)
{
    ClearSmartGroundDrag();
    SmartGroundGesture = {};
    SmartGroundStopClick = {};
    PendingSmartGroundStop = {};
    VsmrSmartGroundOverlay::HandleIdentity handle;
    if (!VsmrSmartGroundBridge::IsEnabled() || getActiveAirport() != "LFPG" ||
        (button != BUTTON_LEFT && button != BUTTON_RIGHT) ||
        !VsmrSmartGroundOverlay::DecodeHandle(objectId, handle) || !SmartGroundOwnsPoint(handle.viewportId, point)) return;
    const auto selected = SelectedSmartGroundCallsign(*this, GetCurrentRadarScene());
    if (selected != SmartGroundSelection.callsign) return;
    const auto snapshot = VsmrSmartGround::Service().GetListSnapshot(handle.callsign, SmartGroundNow());
    if (!snapshot.routeAvailable) return;
    if (objectType == VsmrSmartGroundOverlay::StopObjectType)
    {
        if (!HasStop(snapshot, handle.nodeId)) return;
    }
    else if (SmartGroundSelection.hidden || handle.callsign != selected ||
        snapshot.routeRevision != SmartGroundSelectionRevision) return;
    SmartGroundGesture = { objectType, objectId, selected, snapshot.routeRevision };
    SmartGroundGesture.right = button == BUTTON_RIGHT;
    SmartGroundGesture.shift = (::GetKeyState(VK_SHIFT) & 0x8000) != 0;
    SmartGroundGestureStart = point;
}

void CSMRRadar::ClearSmartGroundDrag()
{
    SmartGroundDragging = false;
    SmartGroundDragTarget.clear();
    SmartGroundDragPreview = {};
    SmartGroundDragPreviewRevision = 0;
    SmartGroundDragPreviewComputed = false;
    SmartGroundDragPreviewError.clear();
}

void CSMRRadar::UpdateSmartGroundDragPreview(const VsmrSmartGround::Snapshot& snapshot)
{
    const auto inverse = SmartGroundUnproject.find(SmartGroundDragViewport);
    const auto area = SmartGroundViewAreas.find(SmartGroundDragViewport);
    if (!SmartGroundDragging || !snapshot.routeAvailable || snapshot.routeRevision != SmartGroundGesture.revision ||
        inverse == SmartGroundUnproject.end() || area == SmartGroundViewAreas.end())
    {
        ClearSmartGroundDrag(); return;
    }
    SmartGroundDragPosition = inverse->second(SmartGroundDragMousePoint);
    if (SmartGroundGesture.type == VsmrSmartGroundOverlay::StopObjectType)
    {
        if (!HasStop(snapshot, SmartGroundDragAnchor)) { ClearSmartGroundDrag(); return; }
        const auto target = area->second.PtInRect(SmartGroundDragMousePoint)
            ? StopNear(SmartGroundDragViewport, SmartGroundDragMousePoint) : std::string{};
        if (target != SmartGroundDragTarget && !target.empty())
            for (const auto& stop : VsmrSmartGround::Service().ProgressiveStops())
                if (stop.nodeId == target) { SmartGroundDragSnap = RoutePosition(stop); break; }
        SmartGroundDragTarget = target;
        if (!target.empty()) SmartGroundDragPosition = SmartGroundDragSnap;
        return;
    }
    const auto anchor = std::find_if(snapshot.remainingRoute.begin(), snapshot.remainingRoute.end(),
        [this](const auto& value) { return value.editable && value.nodeId == SmartGroundDragAnchor; });
    if (anchor == snapshot.remainingRoute.end()) { ClearSmartGroundDrag(); return; }
    VsmrSmartGround::RoutePoint target;
    if (area->second.PtInRect(SmartGroundDragMousePoint))
        target = VsmrSmartGround::Service().FindIntersection(SmartGroundDragPosition.m_Latitude, SmartGroundDragPosition.m_Longitude, 60.0);
    if (!target.nodeId.empty()) SmartGroundDragPosition = RoutePosition(target);
    if (SmartGroundDragPreviewComputed && SmartGroundDragTarget == target.nodeId && SmartGroundDragPreviewRevision == snapshot.previewRevision) return;
    SmartGroundDragTarget = target.nodeId;
    SmartGroundDragPreviewRevision = snapshot.previewRevision;
    SmartGroundDragPreviewComputed = true;
    SmartGroundDragPreview = {};
    SmartGroundDragPreviewError.clear();
    if (!target.nodeId.empty() && target.nodeId != SmartGroundDragAnchor)
        VsmrSmartGround::Service().PreviewEditRoute(SmartGroundDragCallsign, SmartGroundDragAnchor,
            target.nodeId, SmartGroundDragPreview, SmartGroundDragPreviewError);
}

std::string CSMRRadar::StopNear(int viewport, POINT point) const
{
    const auto inverse = SmartGroundUnproject.find(viewport);
    if (inverse == SmartGroundUnproject.end()) return {};
    const auto position = inverse->second(point);
    const auto east = inverse->second({ point.x + 16, point.y });
    const double dx = (east.m_Longitude - position.m_Longitude) * 73020.0;
    const double dy = (east.m_Latitude - position.m_Latitude) * 111320.0;
    return VsmrSmartGround::Service().NearestStop(position.m_Latitude, position.m_Longitude,
        (std::min)(60.0, std::hypot(dx, dy)));
}

bool CSMRRadar::AssignStopNear(const StopClick& click)
{
    const auto stop = StopNear(click.viewport, click.start);
    if (stop.empty()) return false;
    auto& engine = VsmrSmartGround::Service();
    SmartGroundStopFailure = {};
    SmartGroundStopMessage.clear();
    if (click.append ? engine.AppendStop(click.callsign, stop, SmartGroundStopMessage)
        : engine.SetProgressiveStop(click.callsign, stop, SmartGroundStopMessage)) return true;
    SmartGroundStopFailure = click;
    if (SmartGroundStopMessage.empty()) SmartGroundStopMessage = "No route to this stop";
    return false;
}

void CSMRRadar::RenderSmartGroundRoute(
    Gdiplus::Graphics& graphics,
    const VsmrScene::RadarScene* scene,
    const RECT& radarArea)
{
    RenderSmartGroundRouteProjected(graphics, scene, radarArea, 0,
        [this](const CPosition& position) { return ConvertCoordFromPositionToPixel(position); },
        [this](POINT point) { return ConvertCoordFromPixelToPosition(point); });
}

void CSMRRadar::RenderSmartGroundRouteProjected(
    Gdiplus::Graphics& graphics,
    const VsmrScene::RadarScene* scene,
    const RECT& radarArea,
    int viewportId,
    const std::function<POINT(const CPosition&)>& project,
    const std::function<CPosition(POINT)>& unproject)
{
    if (!VsmrSmartGroundBridge::IsEnabled() || !project || !unproject || getActiveAirport() != "LFPG") {
        if (!SmartGroundViewAreas.empty() || !SmartGroundSelection.callsign.empty() || SmartGroundDragging)
            ResetSmartGroundInteraction();
        return;
    }
    const std::string callsign = SelectedSmartGroundCallsign(*this, scene);
    if (SmartGroundSelection.callsign != callsign) {
        ResetSmartGroundInteraction();
        SmartGroundSelection.Select(callsign);
    }

    CRect clip(radarArea); clip.NormalizeRect();
    if (clip.IsRectEmpty()) return;
    SmartGroundUnproject[viewportId] = unproject;
    SmartGroundViewAreas[viewportId] = clip;
    auto& controls = SmartGroundControls[viewportId];
    controls.clear();
    auto& engine = VsmrSmartGround::Service();
    const auto now = SmartGroundNow();
    auto snapshot = callsign.empty() || SmartGroundSelection.hidden
        ? VsmrSmartGround::Snapshot{} : engine.GetSnapshot(callsign, now);
    if (SmartGroundStopClick.released && SmartGroundStopClick.viewport == viewportId)
    {
        const auto click = SmartGroundStopClick;
        SmartGroundStopClick = {};
        if (click.callsign == callsign && snapshot.routeAvailable && click.revision == snapshot.routeRevision &&
            ::GetTickCount64() - click.time < 1500 && SmartGroundOwnsPoint(viewportId, click.start) && AssignStopNear(click))
            snapshot = engine.GetSnapshot(callsign, now);
    }
    SmartGroundSelectionRevision = snapshot.routeRevision;
    if (SmartGroundDragging && SmartGroundDragViewport == viewportId)
    {
        if (SmartGroundDragCallsign == callsign && snapshot.routeAvailable)
            UpdateSmartGroundDragPreview(snapshot);
        else
            UpdateSmartGroundDragPreview(engine.GetListSnapshot(SmartGroundDragCallsign, now));
    }
    auto activeStops = engine.ActiveStops(now);
    if (snapshot.remainingRoute.empty() && activeStops.empty() && !SmartGroundDragging &&
        SmartGroundStopFailure.viewport != viewportId) return;
    const SavedSmartGroundGraphics saved(graphics);
    graphics.SetClip(Gdiplus::Rect(clip.left, clip.top, clip.Width(), clip.Height()), Gdiplus::CombineModeIntersect);
    const auto previousSmoothing = graphics.GetSmoothingMode();
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

    DrawRemainingRoute(graphics, snapshot, project, false);
    if (SmartGroundDragging && SmartGroundDragViewport == viewportId && SmartGroundDragPreview.routeAvailable)
        DrawRemainingRoute(graphics, SmartGroundDragPreview, project, true);
    const Gdiplus::Color standardColor(225, 196, 238, 123), assignedColor(225, 118, 200, 255);
    const auto overlapsStops = [&](const CRect& box, std::size_t count) {
        CRect overlap;
        for (std::size_t i = 0; i < count; ++i) if (overlap.IntersectRect(box, controls[i])) return true;
        return false;
    };
    if (!snapshot.stopIds.empty() || !activeStops.empty())
    {
        Gdiplus::Font font(L"Segoe UI", 12.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::SolidBrush white(Gdiplus::Color(255, 255, 255, 255));
        const auto drawStop = [&](const std::string& aircraft, const VsmrSmartGround::RoutePoint& stop,
                                  std::size_t ordinal, bool selected) {
            const auto pixel = project(RoutePosition(stop));
            if (!clip.PtInRect(pixel)) return;
            const auto id = VsmrSmartGroundOverlay::EncodeHandle({ aircraft, stop.stopId, viewportId });
            if (id.empty()) return;
            const std::string title = VsmrSmartGroundOverlay::StopLabel(aircraft, stop.stopId, ordinal, selected);
            const std::string tip = (selected ? aircraft + " " : "") + title +
                " - Click for actions, right-click to remove, drag to move";
            const auto registerStop = [&](const CRect& box) {
                controls.push_back(box);
                AddScreenObject(VsmrSmartGroundOverlay::StopObjectType, id.c_str(), box, true, tip.c_str());
            };
            const int x = pixel.x, y = pixel.y;
            const int radius = selected ? 7 : 5;
            Gdiplus::SolidBrush marker(selected && ordinal == 1 ? Gdiplus::Color(255, 205, 24, 44)
                : Gdiplus::Color(225, 147, 37, 49));
            CRect dot;
            dot.IntersectRect(CRect(x - radius, y - radius, x + radius + 1, y + radius + 1), clip);
            if (!overlapsStops(dot, controls.size()))
            {
                graphics.FillEllipse(&white, x - radius, y - radius, radius * 2, radius * 2);
                graphics.FillEllipse(&marker, x - radius + 1, y - radius + 1, radius * 2 - 2, radius * 2 - 2);
                registerStop(dot);
            }
            const std::wstring label(title.begin(), title.end());
            Gdiplus::RectF bounds;
            graphics.MeasureString(label.c_str(), -1, &font, Gdiplus::PointF(), &bounds);
            const int width = static_cast<int>(std::ceil(bounds.Width)) + 6;
            // Coincident holds are common. Only the first dot owns the hit,
            // with a separate non-overlapping label for each other aircraft.
            const POINT candidates[] = {{x + 10, y - 10}, {x - width - 10, y - 10},
                {x - width / 2, y - 31}, {x - width / 2, y + 11}};
            for (const auto& pos : candidates)
            {
                const CRect box(pos.x, pos.y, pos.x + width, pos.y + 20);
                if (box.left < clip.left || box.top < clip.top || box.right > clip.right ||
                    box.bottom > clip.bottom || overlapsStops(box, controls.size())) continue;
                graphics.FillRectangle(&marker, static_cast<int>(pos.x), static_cast<int>(pos.y), width, 20);
                graphics.DrawString(label.c_str(), -1, &font,
                    Gdiplus::PointF(static_cast<float>(pos.x + 3), static_cast<float>(pos.y + 1)), &white);
                registerStop(box);
                break;
            }
        };
        for (const auto& point : snapshot.remainingRoute)
        {
            if (point.stopId.empty()) continue;
            const auto it = std::find(snapshot.stopIds.begin(), snapshot.stopIds.end(), point.stopId);
            if (it != snapshot.stopIds.end()) drawStop(callsign, point, (it - snapshot.stopIds.begin()) + 1, true);
        }
        // Keep shared stop label placement stable when other tracks appear.
        std::sort(activeStops.begin(), activeStops.end(),
            [](const auto& a, const auto& b) { return a.first < b.first; });
        for (const auto& stop : activeStops)
            if (stop.first != callsign || !HasStop(snapshot, stop.second.stopId))
                drawStop(stop.first, stop.second, 1, false);
    }

    const auto stopControlCount = controls.size();
    Gdiplus::Pen handlePen(standardColor, 1.3f);
    Gdiplus::SolidBrush handleFill(Gdiplus::Color(235, 20, 35, 44));
    POINT previousHandle{}; bool hasPreviousHandle = false;
    for (std::size_t i = 1; i + 1 < snapshot.remainingRoute.size(); ++i)
    {
        const auto& point = snapshot.remainingRoute[i];
        if (!point.editable || point.nodeId.empty()) continue;
        const auto pixel = project(RoutePosition(point));
        if (!clip.PtInRect(pixel)) continue;
        if (hasPreviousHandle && std::hypot(static_cast<double>(pixel.x - previousHandle.x),
            static_cast<double>(pixel.y - previousHandle.y)) < 18.0) continue;
        const auto objectId = VsmrSmartGroundOverlay::EncodeHandle({ callsign, point.nodeId, viewportId });
        if (objectId.empty()) continue;
        CRect hit(pixel.x - 5, pixel.y - 5, pixel.x + 6, pixel.y + 6), clipped;
        clipped.IntersectRect(hit, clip);
        if (overlapsStops(clipped, stopControlCount)) continue;
        handlePen.SetColor(point.beyondStop ? Gdiplus::Color(215, 169, 178, 186)
            : point.controllerSegment ? assignedColor : standardColor);
        graphics.FillEllipse(&handleFill, static_cast<Gdiplus::REAL>(pixel.x - 3), static_cast<Gdiplus::REAL>(pixel.y - 3), 6.0f, 6.0f);
        graphics.DrawEllipse(&handlePen, static_cast<Gdiplus::REAL>(pixel.x - 3), static_cast<Gdiplus::REAL>(pixel.y - 3), 6.0f, 6.0f);
        controls.push_back(clipped);
        AddScreenObject(VsmrSmartGroundOverlay::RoutePointObjectType, objectId.c_str(), clipped, true,
            "Drag to another intersection, right-click to undo, Shift + right-click to redo");
        previousHandle = pixel; hasPreviousHandle = true;
    }
    if (SmartGroundDragging && SmartGroundDragViewport == viewportId)
    {
        const auto ghost = project(SmartGroundDragPosition);
        const auto marker = SmartGroundDragTarget.empty() ? Gdiplus::Color(170, 160, 160, 160)
            : SmartGroundGesture.type == VsmrSmartGroundOverlay::StopObjectType ? Gdiplus::Color(255, 255, 90, 90)
            : SmartGroundDragPreviewError.empty() ? assignedColor : Gdiplus::Color(220, 240, 120, 100);
        Gdiplus::Pen snapPen(marker, 1.7f);
        Gdiplus::SolidBrush snapFill(Gdiplus::Color(40, marker.GetR(), marker.GetG(), marker.GetB()));
        graphics.FillEllipse(&snapFill, static_cast<float>(ghost.x - 6), static_cast<float>(ghost.y - 6), 12.0f, 12.0f);
        graphics.DrawEllipse(&snapPen, static_cast<float>(ghost.x - 6), static_cast<float>(ghost.y - 6), 12.0f, 12.0f);
    }
    if (SmartGroundStopFailure.viewport == viewportId && ::GetTickCount64() - SmartGroundStopFailure.time < 3000)
    {
        const auto pt = SmartGroundStopFailure.start;
        const std::wstring message(SmartGroundStopMessage.begin(), SmartGroundStopMessage.end());
        Gdiplus::Font font(L"Segoe UI", 12.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::SolidBrush background(Gdiplus::Color(245, 70, 24, 30)), text(Gdiplus::Color(255, 255, 255, 255));
        Gdiplus::RectF bounds;
        graphics.MeasureString(message.c_str(), -1, &font, Gdiplus::PointF(), &bounds);
        const int width = static_cast<int>(std::ceil(bounds.Width)) + 6;
        const int x = (std::max)(clip.left, (std::min)(pt.x, clip.right - width));
        const int y = (std::max)(clip.top, pt.y - 23);
        graphics.FillRectangle(&background, x, y, width, 20);
        graphics.DrawString(message.c_str(), -1, &font, Gdiplus::PointF(static_cast<float>(x + 3), static_cast<float>(y + 1)), &text);
    }
    graphics.SetSmoothingMode(previousSmoothing);
}

bool CSMRRadar::HandleSmartGroundMove(int objectType, const char* objectId, POINT point, RECT area, bool released)
{
    (void)area;
    if (!VsmrSmartGroundOverlay::IsControl(objectType)) return false;
    if (SmartGroundGesture.right || SmartGroundGesture.cancelled) return true;
    if (!SmartGroundGesture.moving && std::abs(point.x - SmartGroundGestureStart.x) <= 3 &&
        std::abs(point.y - SmartGroundGestureStart.y) <= 3) return true;
    if (!VsmrSmartGroundBridge::IsEnabled() || getActiveAirport() != "LFPG") { ClearSmartGroundDrag(); return true; }
    VsmrSmartGroundOverlay::HandleIdentity handle;
    if (!VsmrSmartGroundOverlay::DecodeHandle(objectId, handle)) { ClearSmartGroundDrag(); return true; }
    const bool stop = objectType == VsmrSmartGroundOverlay::StopObjectType;
    const auto selected = SelectedSmartGroundCallsign(*this, GetCurrentRadarScene());
    auto& engine = VsmrSmartGround::Service();
    const auto snapshot = stop ? engine.GetListSnapshot(handle.callsign, SmartGroundNow())
        : engine.GetSnapshot(handle.callsign, SmartGroundNow());
    const auto inverse = SmartGroundUnproject.find(handle.viewportId);
    const auto viewArea = SmartGroundViewAreas.find(handle.viewportId);
    if (inverse == SmartGroundUnproject.end() || viewArea == SmartGroundViewAreas.end() ||
        !snapshot.routeAvailable || !SmartGroundGesture.Matches(objectType, objectId, selected, snapshot.routeRevision) ||
        (!stop && (SmartGroundSelection.hidden || selected != handle.callsign)))
    {
        SmartGroundGesture.cancelled = true;
        ClearSmartGroundDrag(); return true;
    }
    if (handle.viewportId != 0)
    {
        const auto window = appWindows.find(handle.viewportId - APPWINDOW_BASE);
        const auto visible = appWindowDisplays.find(handle.viewportId - APPWINDOW_BASE);
        if (window == appWindows.end() || !window->second || visible == appWindowDisplays.end() || !visible->second)
        {
            ClearSmartGroundDrag(); return true;
        }
    }
    if (!SmartGroundDragging || SmartGroundDragCallsign != handle.callsign ||
        SmartGroundDragAnchor != handle.nodeId || SmartGroundDragViewport != handle.viewportId) ClearSmartGroundDrag();
    SmartGroundGesture.moving = true;
    SmartGroundDragCallsign = handle.callsign; SmartGroundDragAnchor = handle.nodeId;
    SmartGroundDragViewport = handle.viewportId;
    SmartGroundDragMousePoint = point;
    SmartGroundDragging = true;
    UpdateSmartGroundDragPreview(snapshot);
    if (released) SmartGroundGesture.cancelled = true;
    if (!SmartGroundDragging) { RequestRefresh(); return true; }
    if (released && SmartGroundOwnsPoint(handle.viewportId, point))
    {
        // Revalidate the snapped intersection against the live track. A preview
        // must never become an assignment by copying its cached geometry.
        const std::string target = SmartGroundDragTarget;
        std::string error;
        if (target.empty()) error = stop ? "Drop the stop near a holding point."
            : "Drop the route point near an existing taxiway intersection.";
        else if (target != handle.nodeId)
        {
            const bool ok = stop ? engine.ReplaceStop(handle.callsign, handle.nodeId, target, error)
                : engine.EditRoute(handle.callsign, handle.nodeId, target, error);
            if (!ok && error.empty()) error = stop ? "Cannot move this stop." : "No authorized route through that intersection.";
        }
        if (!error.empty()) GetPlugIn()->DisplayUserMessage("vSMR", "Smart Ground", error.c_str(), true, true, false, false, false);
    }
    if (released) ClearSmartGroundDrag();
    RequestRefresh();
    return true;
}

bool CSMRRadar::HandleSmartGroundClick(int objectType, const char* objectId, POINT point, RECT area, int button)
{
    if (objectType == VsmrSmartGroundOverlay::OffTrackAlertObjectType)
    {
        if (!VsmrSmartGroundBridge::IsEnabled() || getActiveAirport() != "LFPG" || objectId == nullptr || *objectId == '\0') return true;
        const auto snapshot = VsmrSmartGround::Service().GetSnapshot(objectId, SmartGroundNow());
        if (!snapshot.offTrackAlert || snapshot.stopOverrun) return true;
        PendingSmartGroundAlertCallsign = objectId;
        const std::string title = "OFF TRACK - " + PendingSmartGroundAlertCallsign;
        GetPlugIn()->OpenPopupList(area, title.c_str(), 1);
        GetPlugIn()->AddPopupListElement("Disregard", "", VsmrSmartGroundOverlay::OffTrackAlertPopupFunction);
        GetPlugIn()->AddPopupListElement("Disregard permanently", "", VsmrSmartGroundOverlay::OffTrackAlertPopupFunction);
        GetPlugIn()->AddPopupListElement("Close", "", VsmrSmartGroundOverlay::OffTrackAlertPopupFunction, false, 2, false, true);
        return true;
    }
    using namespace VsmrSmartGroundOverlay;
    if (!IsControl(objectType)) return false;
    HandleIdentity handle;
    if (!VsmrSmartGroundBridge::IsEnabled() || getActiveAirport() != "LFPG" ||
        !DecodeHandle(objectId, handle) || !SmartGroundOwnsPoint(handle.viewportId, point) ||
        SmartGroundGesture.moving || (button != BUTTON_RIGHT && button != BUTTON_LEFT) ||
        (button == BUTTON_RIGHT) != SmartGroundGesture.right) return true;
    const auto selected = SelectedSmartGroundCallsign(*this, GetCurrentRadarScene());
    auto& engine = VsmrSmartGround::Service();
    const auto snapshot = engine.GetListSnapshot(handle.callsign, SmartGroundNow());
    if (!snapshot.routeAvailable || !SmartGroundGesture.Matches(objectType, objectId, selected, snapshot.routeRevision)) return true;
    SmartGroundGesture.cancelled = true;
    std::string error;
    if (objectType == RoutePointObjectType)
    {
        if (button != BUTTON_RIGHT || SmartGroundSelection.hidden || selected != handle.callsign) return true;
        if (SmartGroundGesture.shift) engine.RedoRoute(handle.callsign, error);
        else engine.UndoRoute(handle.callsign, error);
    }
    else if (!HasStop(snapshot, handle.nodeId)) return true;
    else if (button == BUTTON_RIGHT) engine.ReplaceStop(handle.callsign, handle.nodeId, "", error);
    else
    {
        auto& menu = PendingSmartGroundStop;
        if (!menu.Open(handle.callsign, handle.nodeId, selected, snapshot.routeRevision)) return true;
        const std::string title = StopLabel(handle.callsign, handle.nodeId, 1, false);
        GetPlugIn()->OpenPopupList(area, title.c_str(), 1);
        GetPlugIn()->AddPopupListElement(snapshot.stopIds.front() == handle.nodeId ? "Release stop" : "Remove stop",
            "", menu.Id(StopAction::Remove));
        GetPlugIn()->AddPopupListElement("Undo", "", menu.Id(StopAction::Undo), false, POPUP_ELEMENT_NO_CHECKBOX, !snapshot.canUndo);
        GetPlugIn()->AddPopupListElement("Redo", "", menu.Id(StopAction::Redo), false, POPUP_ELEMENT_NO_CHECKBOX, !snapshot.canRedo);
        GetPlugIn()->AddPopupListElement("Close", "", menu.Id(StopAction::Close), false, POPUP_ELEMENT_NO_CHECKBOX, false, true);
        return true;
    }
    if (!error.empty()) GetPlugIn()->DisplayUserMessage("vSMR", "Smart Ground", error.c_str(), true, true, false, false, false);
    RequestRefresh();
    return true;
}

bool CSMRRadar::HandleSmartGroundFunction(int functionId, const char* itemString)
{
    using namespace VsmrSmartGroundOverlay;
    if (StopMenu::Owns(functionId))
    {
        if (!PendingSmartGroundStop.Contains(functionId)) return true;
        const auto menu = std::exchange(PendingSmartGroundStop, StopMenu{});
        if (functionId == menu.Id(StopAction::Close) || !VsmrSmartGroundBridge::IsEnabled() ||
            getActiveAirport() != "LFPG" || menu.selection != SelectedSmartGroundCallsign(*this, GetCurrentRadarScene()))
            return true;
        auto& engine = VsmrSmartGround::Service();
        const auto snapshot = engine.GetListSnapshot(menu.callsign, SmartGroundNow());
        if (!snapshot.routeAvailable || menu.revision != snapshot.routeRevision || !HasStop(snapshot, menu.stopId)) return true;
        std::string error;
        if (functionId == menu.Id(StopAction::Remove)) engine.ReplaceStop(menu.callsign, menu.stopId, "", error);
        else if (functionId == menu.Id(StopAction::Undo)) engine.UndoRoute(menu.callsign, error);
        else if (functionId == menu.Id(StopAction::Redo)) engine.RedoRoute(menu.callsign, error);
        if (!error.empty()) GetPlugIn()->DisplayUserMessage("vSMR", "Smart Ground", error.c_str(), true, true, false, false, false);
        RequestRefresh();
        return true;
    }
    if (functionId != VsmrSmartGroundOverlay::OffTrackAlertPopupFunction) return false;
    // Bind to the clicked aircraft, not whichever target is ASEL when the
    // controller finally chooses an item. Close consumes the same context.
    const std::string callsign = std::move(PendingSmartGroundAlertCallsign);
    PendingSmartGroundAlertCallsign.clear();
    if (!VsmrSmartGroundBridge::IsEnabled() || getActiveAirport() != "LFPG" || callsign.empty() || itemString == nullptr) return true;
    const auto live = VsmrSmartGround::Service().GetListSnapshot(callsign, SmartGroundNow());
    if (!live.offTrackAlert || live.stopOverrun) return true;
    if (strcmp(itemString, "Disregard") == 0)
        VsmrSmartGround::Service().DisregardOffTrack(callsign, false);
    else if (strcmp(itemString, "Disregard permanently") == 0)
        VsmrSmartGround::Service().DisregardOffTrack(callsign, true);
    RequestRefresh();
    return true;
}
