#pragma once

#include <atomic>
#include <charconv>
#include <cstdint>
#include <string>
#include <system_error>

namespace VsmrSmartGroundOverlay
{
inline constexpr int RoutePointObjectType = 8896;
inline constexpr int OffTrackAlertObjectType = 8897;
inline constexpr int OffTrackAlertPopupFunction = 8898;
inline constexpr int StopObjectType = 8899;

inline bool IsControl(int objectType)
{
    return objectType == RoutePointObjectType || objectType == StopObjectType;
}

inline std::string StopLabel(const std::string& callsign, const std::string& stopId, std::size_t ordinal, bool selected)
{
    const auto name = stopId.substr(0, stopId.find('#'));
    return selected ? "STOP " + std::to_string(ordinal) + " " + name : callsign + " " + name;
}

enum class StopAction { Remove, Undo, Redo, Close };

// Each menu belongs to one route revision and one aircraft. Never dispatch
// the item string or an earlier popup against a more recent selection.
struct StopMenu
{
    static constexpr int First = 710000000;
    static constexpr int Limit = 711000000;
    static constexpr int Count = 4;
    int base = 0;
    std::string callsign, stopId, selection;
    std::uint64_t revision = 0;

    static bool Owns(int id) { return id >= First && id < Limit; }

    bool Open(const std::string& aircraft, const std::string& stop, const std::string& selected, std::uint64_t routeRevision)
    {
        static std::atomic<int> next{ First };
        const int id = next.fetch_add(Count, std::memory_order_relaxed);
        if (!Owns(id)) return false;
        *this = { id, aircraft, stop, selected, routeRevision };
        return true;
    }

    int Id(StopAction action) const { return base + static_cast<int>(action); }

    bool Contains(int id) const { return base && id >= base && id < base + Count; }
};

struct RouteVisibility
{
    std::string callsign;
    bool hidden = false;

    void Select(const std::string& selected)
    {
        if (callsign != selected) {
            callsign = selected;
            hidden = false;
        }
    }

    void ClickAircraft(const std::string& selected)
    {
        if (callsign == selected) hidden = false;
    }
};

struct HandleIdentity
{
    std::string callsign;
    std::string nodeId;
    int viewportId = 0;
};

// EuroScope can deliver several more move events, including the release,
// after Escape. Only a new physical press may re-arm an aborted drag.
struct Gesture
{
    int type = 0;
    std::string id, selection;
    std::uint64_t revision = 0;
    bool moving = false;
    bool cancelled = false;
    bool right = false;
    bool shift = false;

    bool Matches(int objectType, const char* objectId, const std::string& selected, std::uint64_t routeRevision) const
    {
        return !cancelled && IsControl(type) && type == objectType && objectId && id == objectId &&
            selection == selected && revision == routeRevision;
    }
};

inline std::string EncodeHandle(const HandleIdentity& identity)
{
    if (identity.callsign.empty() || identity.nodeId.empty() || identity.viewportId < 0 ||
        identity.callsign.find('|') != std::string::npos || identity.nodeId.find('|') != std::string::npos)
        return {};
    return "sgroute|" + std::to_string(identity.viewportId) + "|" + identity.callsign + "|" + identity.nodeId;
}

inline bool DecodeHandle(const char* objectId, HandleIdentity& identity)
{
    if (objectId == nullptr) return false;
    const std::string text(objectId);
    if (text.size() > 512 || text.compare(0, 8, "sgroute|") != 0) return false;
    const auto first = text.find('|', 8), second = first == std::string::npos ? first : text.find('|', first + 1);
    if (first == std::string::npos || second == std::string::npos || first == 8 ||
        second == first + 1 || second + 1 >= text.size() || text.find('|', second + 1) != std::string::npos)
        return false;
    int viewport = 0;
    const char* begin = text.data() + 8;
    const char* end = text.data() + first;
    const auto parsed = std::from_chars(begin, end, viewport);
    if (parsed.ec != std::errc{} || parsed.ptr != end || viewport < 0) return false;
    identity = { text.substr(first + 1, second - first - 1), text.substr(second + 1), viewport };
    return true;
}
}
