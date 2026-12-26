#pragma once

#include <string>

namespace VsmrAviso
{
    enum class GroupSync { Keep, Show, Hide, ReloadDefault };

    template<class Memory>
    GroupSync MergeSavedGroup(Memory& memory, const std::string& id,
        const std::string& previous, const std::string& incoming)
    {
        if (previous == incoming || memory.inputs.count(id)) return GroupSync::Keep;
        const auto local = memory.manualVisibility.find(id);
        const auto saved = memory.savedVisibility.find(id);
        if (local != memory.manualVisibility.end() &&
            (saved == memory.savedVisibility.end() || saved->second != local->second))
            return GroupSync::Keep;
        if (incoming.empty())
        {
            memory.savedVisibility.erase(id);
            memory.manualVisibility.erase(id);
            memory.visibility.erase(id);
            return GroupSync::ReloadDefault;
        }
        const bool visible = incoming == "1";
        memory.manualVisibility[id] = memory.savedVisibility[id] = visible;
        return visible ? GroupSync::Show : GroupSync::Hide;
    }

    inline bool RefreshPalette(bool unsaved, const std::string& before, const std::string& after,
        const std::string& previousGeneration, const std::string& generation)
    {
        return !unsaved && (before != after || (after.empty() && previousGeneration != generation));
    }
}
