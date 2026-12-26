#pragma once

#include "shared/JsonDocument.hpp"
#include "shared/PortableConfig.hpp"
#include "shared/ProcessSync.hpp"
#include "updater/UpdaterVerification.hpp"

#include <algorithm>
#include <fstream>
#include <map>
#include <regex>
#include <vector>

namespace VsmrLegacyBackups
{
    namespace fs = std::filesystem;
    using VsmrPortableConfig::IsPlain;
    using vsmr::updater::verification::Sha256File;

    // The old AppData shadow cache is shared across installations. Only
    // retire generated copies after the owning process has gone away.
    inline void PruneShadows(const fs::path& legacy)
    {
        const auto runtime = legacy / L"Runtime";
        if (!legacy.is_absolute() || !IsPlain(legacy, true) || !IsPlain(runtime, true)) return;
        static const std::wregex version(LR"(^[0-9]{1,6}\.[0-9]{1,6}\.[0-9]{1,6}(-beta\.[0-9]{1,6})?$)");
        static const std::wregex shadow(LR"(^vSMR\.Runtime\.([0-9]{1,10})\.[0-9]{1,10}\.[0-9]{1,20}\.(dll|tmp)$)");
        for (const auto& folder : fs::directory_iterator(runtime))
        {
            if (!IsPlain(folder.path(), true) || !std::regex_match(folder.path().filename().wstring(), version)) continue;
            for (const auto& entry : fs::directory_iterator(folder))
            {
                std::wsmatch match;
                const auto name = entry.path().filename().wstring();
                if (!IsPlain(entry.path(), false) || !std::regex_match(name, match, shadow)) continue;
                const auto pid = std::stoull(match[1].str());
                if (pid == 0 || pid > MAXDWORD) continue;
                const HANDLE process = ::OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
                if (process) { ::CloseHandle(process); continue; }
                if (::GetLastError() == ERROR_INVALID_PARAMETER) ::DeleteFileW(entry.path().c_str());
            }
            ::RemoveDirectoryW(folder.path().c_str());
        }
        ::RemoveDirectoryW(runtime.c_str());
    }

    inline bool Read(const fs::path& path, rapidjson::Document& doc)
    {
        if (!IsPlain(path, false)) return false;
        const auto size = fs::file_size(path);
        if (!size || size > 65536) return false;
        std::string bytes(static_cast<size_t>(size), '\0');
        std::ifstream input(path, std::ios::binary);
        return input.read(bytes.data(), static_cast<std::streamsize>(size)) &&
            VsmrJson::ParseDocument(doc, bytes).IsObject() &&
            doc.HasMember("schema_version") && doc["schema_version"].IsInt() && doc["schema_version"].GetInt() == 1;
    }

    inline std::string Text(const rapidjson::Value& object, const char* key)
    {
        if (!object.IsObject() || !object.HasMember(key) || !object[key].IsString()) return {};
        return {object[key].GetString(), object[key].GetStringLength()};
    }

    inline bool PointsTo(const rapidjson::Value& record, const char* key, const fs::path& path)
    {
        const auto value = Text(record, key);
        return !value.empty() && value.find('\0') == std::string::npos &&
            _wcsicmp(fs::u8path(value).lexically_normal().c_str(), path.c_str()) == 0;
    }

    inline bool Matches(const fs::path& path, const std::string& expected)
    {
        std::string actual;
        return expected.size() == 64 && IsPlain(path, false) && Sha256File(path, actual) && actual == expected;
    }

    struct Backup { fs::path path; std::string created; };

    inline bool Inspect(const fs::path& root, const fs::path& path, Backup& item)
    {
        static const std::regex pattern(R"(^vSMR-before-\d+\.\d+\.\d+(?:-beta\.\d+)?-\d{8}_\d{6}-[a-f0-9]{8}$)");
        if (!std::regex_match(path.filename().u8string(), pattern) || !IsPlain(path, true)) return false;
        const auto data = path / L"vSMR_Data";
        rapidjson::Document meta, outcome, release;
        if (!Read(path / L"BACKUP-METADATA.json", meta) || !Read(path / L"TRANSACTION-OUTCOME.json", outcome) ||
            Text(meta, "kind") != "vSMR complete pre-install backup" || !PointsTo(meta, "destination", root) ||
            !meta.HasMember("had_data") || !meta["had_data"].IsTrue() ||
            !meta.HasMember("had_dll") || !meta["had_dll"].IsTrue() ||
            Text(outcome, "kind") != "vSMR install transaction outcome" || Text(outcome, "status") != "committed" ||
            !PointsTo(outcome, "destination", root) || !PointsTo(outcome, "rollback_backup", path) ||
            !IsPlain(data, true) || !IsPlain(data / L"Runtime", true) ||
            !Read(VsmrPortableConfig::Technical(data, L"release_metadata.json", L"RELEASE-METADATA.json"), release) || Text(release, "product") != "vSMR" ||
            !release.HasMember("runtime") || !release.HasMember("loader")) return false;
        const auto id = Text(outcome, "transaction_id");
        const auto created = Text(meta, "created_utc");
        static const std::regex utc(R"(^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z$)");
        if (id.size() != 32 || id.find_first_not_of("0123456789abcdef") != std::string::npos ||
            !std::regex_match(created, utc) || !IsPlain(VsmrPortableConfig::Technical(data, L"sha256sums.txt", L"SHA256SUMS.txt"), false) ||
            !Matches(path / L"vSMR.dll", Text(release["loader"], "sha256")) ||
            !Matches(data / L"Runtime/vSMR.Runtime.dll", Text(release["runtime"], "sha256"))) return false;
        for (const auto& entry : fs::recursive_directory_iterator(path))
            if (!IsPlain(entry.path(), entry.is_directory())) return false;
        item = {path, created};
        return true;
    }

    // Older installations have no fingerprint for the complete backup. Keep
    // the archive's user data, profiles, edited maps, sounds and unknown files.
    // Only trim identifiable, byte-for-byte original package assets. Never
    // construct filesystem paths from an entry in the checksum manifest.
    inline void TrimArchive(const fs::path& archive)
    {
        const auto sums = VsmrPortableConfig::Technical(archive / L"vSMR_Data", L"sha256sums.txt", L"SHA256SUMS.txt");
        if (!IsPlain(sums, false) || fs::file_size(sums) > 1024 * 1024) return;
        std::ifstream input(sums);
        std::map<std::string, std::string> hashes;
        std::string line;
        while (std::getline(input, line))
        {
            if (line.size() <= 66 || line.substr(64, 2) != "  ") continue;
            if (!hashes.emplace(line.substr(66), line.substr(0, 64)).second) return;
        }
        std::vector<fs::path> directories;
        for (const auto& entry : fs::recursive_directory_iterator(archive))
        {
            const auto& file = entry.path();
            if (!IsPlain(file, entry.is_directory())) return;
            auto relative = file.lexically_relative(archive).generic_u8string();
            if (entry.is_directory()) relative += '/';
            if (relative != "vSMR.dll" && relative != "vSMR_Data/Runtime/vSMR.Runtime.dll" &&
                relative.rfind("vSMR_Data/aircraft_icons/", 0) != 0 &&
                relative.rfind("vSMR_Data/AVISO/", 0) != 0 &&
                relative.rfind("vSMR_Data/Audio/", 0) != 0 &&
                relative.rfind("vSMR_Data/Tools/", 0) != 0 &&
                relative.rfind("vSMR_Data/CrashReporter/", 0) != 0 &&
                relative.rfind("vSMR_Data/vSMR_webUI/", 0) != 0) continue;
            if (entry.is_directory()) { directories.push_back(file); continue; }
            const auto expected = hashes.find(relative);
            if (expected != hashes.end() && Matches(file, expected->second)) ::DeleteFileW(file.c_str());
        }
        for (auto it = directories.rbegin(); it != directories.rend(); ++it)
            ::RemoveDirectoryW(it->c_str()); // empty directories only
    }

    inline void Migrate(const fs::path& pluginRoot) noexcept
    {
        try
        {
            auto root = pluginRoot.lexically_normal();
            if (!root.has_filename()) root = root.parent_path();
            const auto old = root / L"vSMR_Backups";
            if (!root.is_absolute() || !root.has_relative_path() || !IsPlain(root, true) || !IsPlain(old, true)) return;
            VsmrProcessSync::Mutex lock;
            if (!lock.Open(L"BackupMigration", VsmrProcessSync::PathIdentity(root)) || !lock.Lock(0)) return;
            rapidjson::Document installed;
            const auto data = root / L"vSMR_Data";
            if (!IsPlain(data, true) || !Read(VsmrPortableConfig::Technical(data, L"installation.json", L"INSTALLATION.json"), installed) ||
                Text(installed, "product") != "vSMR" || Text(installed, "rollback_backup").empty()) return;
            std::vector<Backup> snapshots;
            for (const auto& entry : fs::directory_iterator(old))
            {
                Backup item;
                if (Inspect(root, entry.path(), item)) snapshots.push_back(item);
            }
            std::sort(snapshots.begin(), snapshots.end(), [](const auto& a, const auto& b) {
                return a.created != b.created ? a.created > b.created : a.path > b.path;
            });
            const auto backups = root / L"Backups";
            const auto history = backups / L"Legacy";
            for (size_t i = 0; i < snapshots.size(); ++i)
            {
                const auto& path = snapshots[i].path;
                if (PointsTo(installed, "rollback_backup", path)) continue;
                if (!VsmrPortableConfig::EnsureDirectory(backups)) return;
                if (i >= 2 && !VsmrPortableConfig::EnsureDirectory(history)) return;
                const auto target = (i < 2 ? backups : history) / path.filename();
                if (::MoveFileExW(path.c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH) && i >= 2)
                    TrimArchive(target);
            }
            ::RemoveDirectoryW(old.c_str());
        }
        catch (...) {} // never block the plugin on an inaccessible legacy backup
    }
}
