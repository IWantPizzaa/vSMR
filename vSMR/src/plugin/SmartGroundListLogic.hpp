#pragma once

#include "smart_ground/SmartGroundEngine.hpp"
#include <cmath>
#include <map>
#include <string>
#include <string_view>

namespace VsmrSmartGroundList
{
    using VsmrSmartGround::Snapshot;
    enum class Field { Route, Next, Stop, HP, Distance, Eta, Status, Conflict };

    inline std::string_view NextStop(const Snapshot& snapshot)
    {
        return snapshot.stopIds.empty() ? snapshot.progressiveStop : snapshot.stopIds.front();
    }

    inline bool EndsAtHP(std::string_view route, std::string_view hp)
    {
        return !hp.empty() && route.size() >= hp.size() &&
            (route.size() == hp.size() || route[route.size() - hp.size() - 1] == ' ') &&
            route.substr(route.size() - hp.size()) == hp;
    }

    inline std::string FullRoute(const Snapshot& snapshot)
    {
        const auto& hp = snapshot.departureHoldingPoint;
        std::string result = snapshot.taxiwayRoute;
        if (!hp.empty() && !EndsAtHP(result, hp)) {
            if (!result.empty()) result += ' ';
            result += "HP " + hp;
        }
        return result;
    }

    inline std::string Clip(std::string_view text, std::size_t limit = 15)
    {
        if (text.size() <= limit) return std::string(text);
        if (limit < 4) return std::string(text.substr(0, limit));
        const auto separator = text.rfind(' ', limit - 3);
        return std::string(text.substr(0, separator == std::string_view::npos ? limit - 3 : separator)) + "...";
    }

    // The SDK allows only 15 bytes. Reserve space for the next stop and HP
    // before abbreviating a long route. The editor always uses the full route.
    inline std::string CompactRoute(const Snapshot& snapshot)
    {
        const auto& hp = snapshot.departureHoldingPoint;
        std::string_view route = snapshot.taxiwayRoute;
        const auto stop = NextStop(snapshot);
        const bool multiple = snapshot.stopIds.size() > 1;
        bool stopIsHP = false;
        if (EndsAtHP(route, hp)) {
            const auto begin = route.size() - hp.size();
            if (begin >= 5 && route.substr(begin - 5, 5) == "STOP ") {
                stopIsHP = !multiple && stop == hp;
                if (!stopIsHP) route = route.substr(0, begin - 5);
            } else route.remove_suffix(hp.size() + (begin == 0 ? 0 : 1));
        }
        const auto hpSuffix = hp.empty() || stopIsHP ? std::string() : ">" + Clip(hp, 6);
        const auto available = 15 - hpSuffix.size();
        if (stop.empty() || (route.size() <= available && route.find("STOP ") != std::string_view::npos))
            return Clip(route, available) + hpSuffix;
        const auto pos = route.find("STOP ");
        std::string label = stop.substr(0, 7) == "MIDDLE " ? "MID" + std::string(stop.substr(7)) : std::string(stop);
        const auto marker = "!" + Clip(label, available - 1 - multiple) + (multiple ? "+" : "");
        if (pos != std::string_view::npos && route.size() <= available + 5 + stop.size()) {
            std::string compact(route);
            compact.replace(pos, 5 + stop.size(), marker);
            if (compact.size() <= available) return compact + hpSuffix;
        }
        const auto before = route.substr(0, pos);
        const auto space = available - marker.size();
        auto prefix = Clip(before, space);
        if (before.size() > space && space < 4) prefix.assign(space, '.');
        const bool onward = pos != std::string_view::npos && pos + 5 + stop.size() < route.size();
        return prefix + marker + (onward && prefix.size() + 3 <= space ? "..." : "") + hpSuffix;
    }

    inline std::string RouteStatus(const Snapshot& snapshot)
    {
        if (snapshot.stopOverrun) return "STOP PASSED";
        if (snapshot.instructionsNeedReview) return "REVIEW";
        if (snapshot.dataQuality != "TRACKED") return snapshot.dataQuality;
        if (snapshot.offTrackDeviation || snapshot.offTrackAlert) return "OFF TRACK";
        if (!snapshot.routeAvailable) return "NO ROUTE";
        if (snapshot.holdingAtStop) return "HOLDING";
        if (!NextStop(snapshot).empty()) return "TO STOP";
        return snapshot.controllerRoute ? "ASSIGNED" : "AUTO";
    }

    inline std::string Progress(const Snapshot& snapshot, bool eta)
    {
        if (!snapshot.routeAvailable || snapshot.dataQuality != "TRACKED" || snapshot.instructionsNeedReview ||
            snapshot.stopOverrun || snapshot.recoveryProposed || snapshot.offTrackDeviation ||
            snapshot.offTrackAlert || snapshot.suspectedOffTrack) return {};
        const auto metres = NextStop(snapshot).empty() ? snapshot.distanceRemainingMetres : snapshot.distanceToStopMetres;
        if (!std::isfinite(metres) || metres < 0 || metres > 100000) return {};
        if (!eta) return std::to_string(std::lround(metres)) + "m";
        const auto speed = snapshot.speedMetresPerSecond;
        if (!std::isfinite(speed) || speed < 1 || speed > 30 || snapshot.holdingAtStop || metres < 1) return {};
        const auto seconds = std::lround(metres / speed);
        if (seconds < 1 || seconds >= 3600) return {};
        return "~" + std::to_string(seconds / 60) + (seconds % 60 < 10 ? ":0" : ":") + std::to_string(seconds % 60);
    }

    inline std::string Cell(const Snapshot& snapshot, Field field, bool enabled = true)
    {
        if (!enabled) return "No Data";
        std::string result;
        switch (field) {
        case Field::Route: result = CompactRoute(snapshot); break;
        case Field::Next: result = snapshot.nextTaxiway; break;
        case Field::Stop: result = NextStop(snapshot); break;
        case Field::HP: result = snapshot.departureHoldingPoint; break;
        case Field::Distance: result = Progress(snapshot, false); break;
        case Field::Eta: result = Progress(snapshot, true); break;
        case Field::Status: result = RouteStatus(snapshot); break;
        case Field::Conflict: if (snapshot.collisionAlert) result = snapshot.collisionWith; break;
        }
        return result.empty() ? " " : Clip(result); // Empty EuroScope cells remain clickable.
    }

    template<class Tokens>
    inline void AddTokens(Tokens& tokens, const Snapshot& snapshot)
    {
        tokens["sg_route"] = FullRoute(snapshot);
        tokens["sg_next"] = snapshot.nextTaxiway;
        tokens["sg_stop"] = NextStop(snapshot);
        tokens["sg_hp"] = snapshot.departureHoldingPoint;
        tokens["sg_distance"] = Progress(snapshot, false);
        tokens["sg_eta"] = Progress(snapshot, true);
        tokens["sg_status"] = RouteStatus(snapshot);
        tokens["sg_conflict"] = snapshot.collisionAlert ? snapshot.collisionWith : "";
    }

    template<class Tokens>
    inline void AddSampleTokens(Tokens& tokens)
    {
        Snapshot sample;
        sample.routeAvailable = sample.collisionAlert = true;
        sample.taxiwayRoute = "N STOP MIDDLE 2 F";
        sample.nextTaxiway = "F";
        sample.progressiveStop = "MIDDLE 2";
        sample.departureHoldingPoint = "T9";
        sample.dataQuality = "TRACKED";
        sample.speedMetresPerSecond = 5;
        sample.distanceToStopMetres = 450;
        sample.collisionWith = "BAW123";
        AddTokens(tokens, sample);
    }

    enum class Action { Edit, Commit, Reset, Stop, Remove, Append, AppendCommit, Undo, Redo, Close };
    struct PendingAction {
        std::string callsign;
        Action action = Action::Close;
        std::string value;
        std::uint64_t revision = 0;
        bool IsCurrent(const Snapshot& snapshot) const
        {
            return !callsign.empty() && callsign == snapshot.callsign && revision == snapshot.routeRevision;
        }
    };

    // Callback IDs are never reused in a plugin instance. A cancelled/expired
    // popup cannot accidentally target a later selected aircraft.
    class Actions
    {
    public:
        int Add(const std::string& callsign, Action action, const std::string& value = {}, std::uint64_t revision = 0)
        {
            if (callsign.empty() || next_ >= 700000000) return 0;
            const int id = next_++;
            pending_.emplace(id, PendingAction{ callsign, action, value, revision });
            while (pending_.size() > 128) pending_.erase(pending_.begin());
            return id;
        }
        bool Take(int id, PendingAction& result)
        {
            const auto found = pending_.find(id);
            if (found == pending_.end()) return false;
            result = found->second; pending_.erase(found); return true;
        }
        void Forget(const std::string& callsign)
        {
            for (auto item = pending_.begin(); item != pending_.end();)
                if (item->second.callsign == callsign) item = pending_.erase(item);
                else ++item;
        }
        void Clear() { pending_.clear(); }
    private:
        int next_ = 700000;
        std::map<int, PendingAction> pending_;
    };
}
