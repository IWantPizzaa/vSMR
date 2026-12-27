#pragma once

#include "smart_ground/SmartGroundEngine.hpp"
#include <atomic>
#include <mutex>
#include <vector>
#include <map>
#include <string>
#include <string_view>

namespace VsmrSmartGroundList
{
    using VsmrSmartGround::Snapshot;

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
        bool stopIsHP = false;
        if (EndsAtHP(route, hp)) {
            const auto begin = route.size() - hp.size();
            if (begin >= 5 && route.substr(begin - 5, 5) == "STOP ") {
                stopIsHP = stop == hp;
                if (!stopIsHP) route = route.substr(0, begin - 5);
            } else route.remove_suffix(hp.size() + (begin == 0 ? 0 : 1));
        }
        const auto hpSuffix = hp.empty() || stopIsHP ? std::string() : ">" + Clip(hp, 6);
        const auto available = 15 - hpSuffix.size();
        if (stop.empty() || (route.size() <= available && route.find("STOP ") != std::string_view::npos))
            return Clip(route, available) + hpSuffix;
        const auto pos = route.find("STOP ");
        std::string label = stop.substr(0, 7) == "MIDDLE " ? "MID" + std::string(stop.substr(7)) : std::string(stop);
        const auto marker = "!" + Clip(label, available - 1);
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

    inline bool CanDraft(const Snapshot& s)
    {
        return s.routeAvailable && !s.taxiwayRoute.empty() && s.dataQuality == "TRACKED" &&
            !s.stopOverrun && !s.holdingAtStop && !s.offTrackDeviation && !s.offTrackAlert &&
            !s.instructionsNeedReview && !s.recoveryProposed && !s.suspectedOffTrack;
    }

    inline std::string StopInput(const std::string& value)
    {
        if (value.size() == 2 && value[0] == 'M' && value[1] >= '1' && value[1] <= '4')
            return std::string("MIDDLE ") + value[1];
        return value;
    }

    enum class Action { TaxiText, Draft, Handoff, HoldingPoint, Reset, Stop, StopCommit, Release, Undo, Redo, Details, Ignore, IgnoreAlways };
    struct MenuItem { Action action; std::string label; };

    inline std::vector<MenuItem> AircraftMenu(const Snapshot& snapshot, bool departure)
    {
        std::vector<MenuItem> items{ { Action::Handoff, "Assume / Handoff..." } };
        if (departure) items.push_back({ Action::HoldingPoint, "Holding point..." });
        const std::string stop(NextStop(snapshot));
        if (!snapshot.routeAvailable && !snapshot.routeMessage.empty())
            items.push_back({ Action::Details, "Why no route?" });
        if (snapshot.routeAvailable && !stop.empty()) items.push_back({ Action::Release, "Release " + stop });
        if (snapshot.routeAvailable)
            items.push_back({ Action::Stop, stop.empty() ? "Set stop..." : "Change stop..." });
        if (CanDraft(snapshot)) items.push_back({ Action::TaxiText, "Taxi text..." });
        if (snapshot.canUndo) items.push_back({ Action::Undo, "Undo" });
        if (snapshot.canRedo) items.push_back({ Action::Redo, "Redo" });
        if (snapshot.controllerRoute || snapshot.instructionsNeedReview || !stop.empty())
            items.push_back({ Action::Reset, "Reset route" });
        if (snapshot.offTrackAlert && !snapshot.stopOverrun) {
            items.push_back({ Action::Ignore, "Disregard off track" });
            items.push_back({ Action::IgnoreAlways, "Disregard permanently" });
        }
        return items;
    }

    struct PendingAction {
        std::string callsign;
        Action action = Action::Handoff;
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
        static bool Owns(int id) { return id >= 700000 && id < next_.load(); }
        int Add(const std::string& callsign, Action action, const std::string& value = {}, std::uint64_t revision = 0)
        {
            std::lock_guard<std::mutex> guard(mutex_);
            if (callsign.empty() || next_ >= 700000000) return 0;
            const int id = next_++;
            pending_.emplace(id, PendingAction{ callsign, action, value, revision });
            while (pending_.size() > 128) pending_.erase(pending_.begin());
            return id;
        }
        bool Take(int id, PendingAction& result)
        {
            std::lock_guard<std::mutex> guard(mutex_);
            const auto found = pending_.find(id);
            if (found == pending_.end()) return false;
            result = found->second; pending_.clear(); return true;
        }
        void Forget(const std::string& callsign)
        {
            std::lock_guard<std::mutex> guard(mutex_);
            for (auto item = pending_.begin(); item != pending_.end();)
                if (item->second.callsign == callsign) item = pending_.erase(item);
                else ++item;
        }
        void Clear() { std::lock_guard<std::mutex> guard(mutex_); pending_.clear(); }
    private:
        inline static std::atomic<int> next_{700000};
        std::mutex mutex_;
        std::map<int, PendingAction> pending_;
    };
}
