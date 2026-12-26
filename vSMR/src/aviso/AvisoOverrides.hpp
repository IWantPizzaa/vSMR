#pragma once

#include "rapidjson/document.h"
#include <filesystem>
#include <string>

class CConfig;

// Official maps are immutable. The user document stores sparse edits against
// stable feature/group IDs; complete imported maps remain user-owned files.
namespace VsmrAvisoOverrides
{
    bool ValidateAppearance(const rapidjson::Value& appearance, std::string& error);
    bool BuildAppearanceChanges(const rapidjson::Value& requested, const rapidjson::Value& defaults,
        rapidjson::Document& result, std::string& error);
    void MergeAppearanceChanges(rapidjson::Document& shared, const rapidjson::Value& changes);
    bool ApplyAppearance(rapidjson::Document& source, const rapidjson::Value* appearance, std::string& error,
        const rapidjson::Value* localOverrides = nullptr);
    // Remove only palette selections superseded by an explicit Apply to all.
    void ClearAirportPalettes(rapidjson::Value& airports);
    void ClearAppearanceOverrides(rapidjson::Value& record, const rapidjson::Value& appearance,
        const rapidjson::Value& baseline);
    bool IsManagedSource(const std::filesystem::path& dataRoot,
        const std::filesystem::path& source);
    std::string AirportKey(const std::filesystem::path& source);
    const rapidjson::Value* Find(const CConfig& config, const std::string& airport);
    std::string CustomSource(const CConfig& config, const std::string& airport,
        const std::filesystem::path& dataRoot);
    // During the bridge release, an official file can still contain legacy
    // edits. Use its verified old baseline until that exact source is updated.
    std::string DefaultSource(const CConfig& config, const std::filesystem::path& dataRoot,
        const std::filesystem::path& source, std::string& error);

    // Only rekey unambiguous point-label edits between verified map versions.
    bool ReassociateLabels(const rapidjson::Value& source, const rapidjson::Value* existing,
        const std::filesystem::path& dataRoot, const std::filesystem::path& activePath,
        rapidjson::Document& remapped);
    bool Apply(rapidjson::Document& source, const rapidjson::Value* overrides,
        std::string& error);
    bool Build(const rapidjson::Value& defaults, const rapidjson::Value& previous,
        const rapidjson::Value& edited, const rapidjson::Value* existing,
        rapidjson::Document& result, std::string& error,
        const std::filesystem::path& dataRoot = {}, const std::filesystem::path& activePath = {});

    void RemoveEditorDefaults(rapidjson::Value& airports, const std::filesystem::path& dataRoot);

    // One-time application-owned conversion. Never changes the original maps.
    // Unknown/unrepresentable legacy edits are preserved as custom map copies.
    bool MigrateLegacy(CConfig& config, const std::filesystem::path& dataRoot,
        std::string& error);
}
