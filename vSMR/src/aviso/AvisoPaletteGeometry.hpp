#pragma once
#include "rapidjson/document.h"
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>
#include <vector>
namespace VsmrAviso
{
    inline std::string CanonicalPalette(std::string name)
    {
        std::transform(name.begin(), name.end(), name.begin(),
            [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        if (name == "night") return "dark";
        if (name == "day") return "light";
        return name;
    }

    inline std::vector<std::string> DeclaredPalettes(const rapidjson::Value& document)
    {
        // Old maps use a single dark base paint. An explicit empty list has
        // different semantics and falls back through ResolveColorPalette.
        if (!document.IsObject() || !document.HasMember("metadata") || !document["metadata"].IsObject() ||
            !document["metadata"].HasMember("color_palettes") || !document["metadata"]["color_palettes"].IsArray())
            return { "dark" };
        std::vector<std::string> result;
        for (const auto& value : document["metadata"]["color_palettes"].GetArray())
        {
            if (!value.IsString()) continue;
            const auto palette = CanonicalPalette(value.GetString());
            if ((palette == "light" || palette == "dark" || palette == "real") &&
                std::find(result.begin(), result.end(), palette) == result.end())
                result.push_back(palette);
        }
        return result;
    }

    // Owned by one radar. Keep only the palette names, never the large
    // GeoJSON document. Match the renderer's source and override revision.
    class PaletteCache
    {
        using Stamp = std::filesystem::file_time_type;
        struct Entry
        {
            std::string path, revision;
            Stamp modified;
            std::vector<std::string> palettes;
        };
        std::vector<Entry> entries;
    public:
        const std::vector<std::string>* Find(const std::string& path, const std::string& revision, Stamp modified) const
        {
            for (const auto& entry : entries)
                if (entry.path == path && entry.revision == revision && entry.modified == modified)
                    return &entry.palettes;
            return nullptr;
        }

        void Remember(const std::string& path, const std::string& revision, Stamp modified,
            const std::vector<std::string>& palettes)
        {
            entries.erase(std::remove_if(entries.begin(), entries.end(),
                [&](const Entry& entry) { return entry.path == path; }), entries.end());
            if (entries.size() >= 8) entries.erase(entries.begin());
            entries.push_back({path, revision, modified, palettes});
        }
    };

    inline unsigned GeometryPaletteMask(const rapidjson::Value* properties)
    {
        if (!properties || !properties->HasMember("geometry_palettes")) return 7U;
        const auto& palettes = (*properties)["geometry_palettes"];
        if (!palettes.IsArray()) return 0U;
        unsigned mask = 0;
        for (const auto& p : palettes.GetArray())
        {
            if (!p.IsString()) continue;
            const std::string name = p.GetString();
            if (name == "dark") mask |= 1U;
            if (name == "light") mask |= 2U;
            if (name == "real") mask |= 4U;
        }
        return mask;
    }
    inline bool GeometryVisible(unsigned mask, const std::string& palette)
    {
        return (mask & (palette == "real" ? 4U : palette == "light" ? 2U : 1U)) != 0U;
    }
}
