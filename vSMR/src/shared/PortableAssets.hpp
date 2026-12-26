#pragma once

#include <cwchar>
#include <filesystem>
#include <string>

namespace VsmrPortableAssets
{
    namespace fs = std::filesystem;

    // Older, flat installations already put the DLL and the data in one directory.
    inline fs::path PluginRoot(fs::path dataRoot)
    {
        dataRoot = dataRoot.lexically_normal();
        if (!dataRoot.has_filename() && dataRoot.has_relative_path()) dataRoot = dataRoot.parent_path();
        return _wcsicmp(dataRoot.filename().c_str(), L"vSMR_Data") == 0 ? dataRoot.parent_path() : dataRoot;
    }

    inline fs::path UserDirectory(const fs::path& dataRoot)
    {
        return PluginRoot(dataRoot) / L"UserData";
    }

    inline fs::path CacheDirectory(const fs::path& dataRoot)
    {
        return PluginRoot(dataRoot) / L"Cache" / L"AVISO";
    }

    inline fs::path LegacyCacheDirectory(const fs::path& dataRoot)
    {
        return dataRoot / L"UserData" / L"France-Ground-Layouts";
    }

    inline bool IsRelativeSelection(const fs::path& path)
    {
        return !path.empty() && !path.has_root_path() &&
            _wcsicmp(path.begin()->c_str(), L"UserData") == 0;
    }

    inline std::string StoredUserPath(const fs::path& dataRoot, const std::string& path)
    {
        if (path.empty() || dataRoot.empty()) return path;
        try
        {
            const auto relative = fs::u8path(path).lexically_normal().lexically_relative(PluginRoot(dataRoot));
            if (IsRelativeSelection(relative)) return relative.generic_u8string();
        }
        catch (...) {}
        return path;
    }

    // Relative custom_file records used to be rooted at vSMR_Data. Keep the
    // spelling stable in config.json, and also recognize absolute ASR paths.
    // Never redirect an existing manual selection or an unrelated external file.
    inline fs::path ResolveUserPath(const fs::path& dataRoot, const fs::path& stored)
    {
        if (stored.empty() || dataRoot.empty()) return stored;
        const auto path = (stored.is_absolute() ? stored : dataRoot / stored).lexically_normal();
        const auto relativeData = path.lexically_relative(dataRoot.lexically_normal());
        std::error_code ec;
        if (!relativeData.empty())
        {
            const auto directory = *relativeData.begin();
            if ((_wcsicmp(directory.c_str(), L"AVISO_Updates") == 0 ||
                _wcsicmp(directory.c_str(), L"Data_Updates") == 0 ||
                _wcsicmp(directory.c_str(), L"vSMR_Backups") == 0 ||
                _wcsicmp(directory.c_str(), L"profile_templates.json") == 0) &&
                !fs::exists(path, ec) && !ec)
            {
                const auto archived = PluginRoot(dataRoot) / L"Backups" / L"Legacy" / relativeData;
                if (fs::is_regular_file(archived, ec)) return archived;
            }
        }
        const auto oldRoot = (dataRoot / L"UserData").lexically_normal();
        const auto& text = path.native();
        const auto& prefix = oldRoot.native();
        if (text.size() <= prefix.size() || text[prefix.size()] != fs::path::preferred_separator ||
            _wcsnicmp(text.c_str(), prefix.c_str(), prefix.size()) != 0) return path;
        if (fs::exists(path, ec) || ec) return path;
        const fs::path relative(text.substr(prefix.size() + 1));
        if (relative.empty() || relative.has_root_path()) return path;
        const auto layout = *relative.begin();
        if (_wcsicmp(layout.c_str(), L"France-Ground-Layouts") == 0)
            return CacheDirectory(dataRoot) / relative.lexically_relative(layout);
        return UserDirectory(dataRoot) / relative;
    }
}
