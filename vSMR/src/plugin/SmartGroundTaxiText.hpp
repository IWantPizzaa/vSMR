#pragma once

#include "plugin/SmartGroundListLogic.hpp"
#include <sstream>

namespace VsmrSmartGroundList
{
    inline std::string TaxiDraft(const Snapshot& snapshot, const std::string& alias, std::string text)
    {
        if (!CanDraft(snapshot) || text.empty() || text.size() > 512 ||
            text.find_first_of("\r\n\t") != std::string::npos || text.find('\0') != std::string::npos ||
            text.front() == '.' || text.front() == '/') return {};
        const bool via = alias == ".tv" || alias == ".tvf";
        const bool runway = alias == ".thp" || alias == ".thpf";
        const bool stand = alias == ".tts" || alias == ".ttsf" || alias == ".ttg" || alias == ".ttgf";
        if (!via && !runway && !stand) return {};
        const auto stop = NextStop(snapshot);
        std::string route = snapshot.taxiwayRoute;
        const auto cut = route.find(" STOP ");
        if (route.rfind("STOP ", 0) == 0) return {};
        if (!stop.empty()) {
            if (!via || cut == std::string::npos || route.compare(cut + 6, stop.size(), stop) != 0 ||
                (route.size() > cut + 6 + stop.size() && route[cut + 6 + stop.size()] != ' ')) return {};
            route.resize(cut);
        } else if (cut != std::string::npos) return {};
        const auto valid = [](std::string_view value) {
            return !value.empty() && value.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 -/") == std::string_view::npos;
        };
        if (!valid(route) || (stand && !valid(snapshot.taxiStand)) || (runway && !valid(snapshot.taxiRunway))) return {};
        const auto fill = [&](const std::string& key, const std::string& value) {
            const auto at = text.find(key);
            if (at == std::string::npos) return false;
            const auto end = at + key.size();
            if (end < text.size() && text[end] >= '0' && text[end] <= '9') return false;
            text.replace(at, key.size(), value);
            return true;
        };
        if (!fill("$1", stand ? snapshot.taxiStand : route) || (stand && !fill("$2", route)) ||
            (runway && !fill("$deprwy", snapshot.taxiRunway)) || text.find('$') != std::string::npos) return {};
        if (!stop.empty()) {
            const auto name = stop.substr(0, stop.find('#'));
            if (!valid(name)) return {};
            while (!text.empty() && (text.back() == '.' || text.back() == ' ')) text.pop_back();
            text += alias == ".tvf" ? ", maintenez avant " : ", hold short of ";
            text += std::string(name) + ".";
        }
        return text.size() <= 220 ? text : std::string{};
    }

    inline std::map<std::string, std::string> TaxiAliases(std::istream& input, const Snapshot& snapshot)
    {
        std::map<std::string, std::string> options;
        std::string line;
        while (std::getline(input, line)) {
            if (line.compare(0, 3, "\xEF\xBB\xBF") == 0) line.erase(0, 3);
            const auto space = line.find_first_of(" \t");
            if (space == std::string::npos || line.front() != '.') continue;
            const auto first = line.find_first_not_of(" \t", space);
            if (first == std::string::npos) continue;
            const auto alias = line.substr(0, space);
            line.resize(line.find_last_not_of(" \r\t") + 1);
            if (first >= line.size()) continue;
            const auto value = line.substr(first);
            const auto draft = TaxiDraft(snapshot, alias, value);
            if (!draft.empty()) options.emplace(alias, value);
        }
        return options;
    }
}
