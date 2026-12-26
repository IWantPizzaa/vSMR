#include <Windows.h>
#include <objidl.h>
#include "AvisoOverridesTests.hpp"
#include "aviso/AvisoOverrides.hpp"
#include "aviso/AvisoPaletteGeometry.hpp"
#include "aviso/AvisoDocumentModel.hpp"
#include "aviso/AvisoSharedConfig.hpp"
#include "config/LayeredConfig.hpp"
#include "config/RuntimeConfig.hpp"
#include "shared/JsonDocument.hpp"
#include "shared/WindowsPathEncoding.hpp"
#include "shared/LegacyBackups.hpp"
#include "updater/UpdaterVerification.hpp"
#include "rapidjson/stringbuffer.h"
#include "rapidjson/writer.h"

#include <fstream>
#include <sstream>

namespace
{
    using rapidjson::Document;
    using rapidjson::Value;

    Document Map()
    {
        Document value;
        VsmrJson::ParseDocument(value, R"({"type":"FeatureCollection","metadata":{"icao":"LFXX"},"styles":{"a":{"paint":{"color":[1,2,3],"width":1}}},"vsmr_groups":[{"id":"g","name":"Original"}],"features":[{"type":"Feature","id":"f1","properties":{"name":"One","visible":true},"geometry":{"type":"Point","coordinates":[1,2]}},{"type":"Feature","id":"f2","properties":{"name":"Two"},"geometry":{"type":"Point","coordinates":[3,4]}}]})");
        return value;
    }

    void Write(const std::filesystem::path& path, const Value& value)
    {
        std::filesystem::create_directories(path.parent_path());
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
        value.Accept(writer);
        std::ofstream output(path, std::ios::binary);
        output.write(buffer.GetString(), buffer.GetSize());
        if (!output) throw std::runtime_error("AVISO test fixture write failed");
    }

    std::string Read(const std::filesystem::path& path)
    {
        std::ifstream input(path, std::ios::binary);
        std::ostringstream buffer;
        buffer << input.rdbuf();
        return buffer.str();
    }
}

std::vector<std::string> RunAvisoOverridesTests(const std::filesystem::path& repositoryRoot)
{
    std::vector<std::string> failures;
    auto expect = [&](bool passed, const char* label) { if (!passed) failures.emplace_back(label); };
    {
        Document source, editor, delta;
        source.Parse(R"({"features":[],"metadata":{},"vsmr_groups":[{"id":"a","accent":"#D4BD39"},{"id":"b"}]})");
        editor.Parse(R"({"features":[],"metadata":{"background_opacities":{"dark":1,"light":1,"real":1}},"vsmr_groups":[{"id":"a","accent":"#d4bd39"},{"id":"b","accent":"#84b7d5"}]})");
        std::string error;
        expect(VsmrAvisoOverrides::Build(source, source, editor, nullptr, delta, error) && delta.ObjectEmpty(),
            "Opening the editor does not manufacture opacity and group color preferences");
        editor["metadata"]["background_opacities"]["real"].SetDouble(0.5);
        editor["vsmr_groups"][0]["accent"].SetString("#123456");
        expect(VsmrAvisoOverrides::Build(source, source, editor, nullptr, delta, error) &&
            delta["patch"]["groups"].MemberCount() == 1 && delta["patch"]["groups"]["a"]["accent"] == "#123456" &&
            delta["patch"]["document"]["metadata"]["background_opacities"].MemberCount() == 1,
            "Edited colors and opacity survive default trimming");
    }
    {
        VsmrAviso::PaletteCache cache;
        Document doc;
        doc.Parse(R"({"metadata":{"color_palettes":["day","NIGHT","dark","Real","unsupported"]}})");
        const auto palettes = VsmrAviso::DeclaredPalettes(doc);
        const auto stamp = std::filesystem::file_time_type::clock::now();
        cache.Remember("LFPG", "rev", stamp, palettes);
        cache.Remember("LFMN", "rev", stamp, {"dark"});
        const auto* cached = cache.Find("LFPG", "rev", stamp);
        expect(cached && *cached == std::vector<std::string>{"light","dark","real"} &&
            !cache.Find("LFPG", "changed", stamp) && !cache.Find("LFPG", "rev", stamp + std::chrono::seconds(1)),
            "palette names survive ICAO switches and expire on map or appearance changes");
    }
    const std::string preferredPalette = "real";
    expect(AvisoDocumentModel::ResolveColorPalette(preferredPalette, { "dark", "light", "real" }) == "real" &&
        AvisoDocumentModel::ResolveColorPalette(preferredPalette, { "dark", "light" }) == "light" &&
        AvisoDocumentModel::ResolveColorPalette(preferredPalette, { "dark", "light", "real" }) == "real" && preferredPalette == "real",
        "LFPG Real to LFPN Light to LFPG Real preserves the requested palette across an unsupported airport");
    {
        Document baseline, requested, changes;
        baseline.Parse(R"({"metadata":{"background_colors":{"dark":"#123456","light":"#abcdef"}},"styles":{"a":{"paint":{"fill":"#112233","stroke":"#222222","palette-overrides":{"light":{"fill":"#334455"}}}}}})");
        requested.Parse(R"({"palette":"light","styles":{"a":{"paint":{"fill-opacity":1,"palette-overrides":{"light":{"fill":"#334455"}}}}},"metadata":{"background_colors":{"light":"#ABCDEF"},"background_opacities":{"light":1}}})");
        std::string error;
        expect(VsmrAvisoOverrides::BuildAppearanceChanges(requested, baseline, changes, error) && changes.MemberCount() == 1,
            "Global appearance omits unchanged colors, case-only differences and implicit opaque defaults");
        requested["styles"]["a"]["paint"]["fill-opacity"].SetDouble(0.4);
        requested["styles"]["a"]["paint"]["palette-overrides"]["light"]["fill"].SetString("#654321");
        expect(VsmrAvisoOverrides::BuildAppearanceChanges(requested, baseline, changes, error) &&
            changes["styles"]["a"]["paint"].MemberCount() == 2 && !changes.HasMember("metadata"),
            "Global appearance stores only edited fields rather than the whole airport theme");
        Document shared;
        shared.Parse(R"({"palette":"light","styles":{"a":{"paint":{"fill-opacity":0.2,"text-size":15,"palette-overrides":{"light":{"fill":"#999999","stroke":"#888888"},"real":{"fill":"#777777"}}}}},"metadata":{"background_opacities":{"light":0.5}}})");
        VsmrAvisoOverrides::MergeAppearanceChanges(shared, changes);
        expect(shared["styles"]["a"]["paint"]["fill-opacity"].GetDouble() == 0.4 &&
            !shared["styles"]["a"]["paint"].HasMember("text-size") && !shared.HasMember("metadata") &&
            !shared["styles"]["a"]["paint"]["palette-overrides"]["light"].HasMember("stroke") &&
            shared["styles"]["a"]["paint"]["palette-overrides"].HasMember("real"),
            "Applying a new sparse preset removes stale same-palette settings while preserving other palettes");
        requested["palette"].SetString("real");
        requested["styles"]["a"]["paint"].AddMember("text-size", 18, requested.GetAllocator());
        expect(VsmrAvisoOverrides::BuildAppearanceChanges(requested, baseline, changes, error) &&
            changes["styles"]["a"]["paint"].HasMember("text-size") && !changes["styles"]["a"]["paint"].HasMember("palette-overrides"),
            "Real global application carries text and geometry edits, never foreign Real colors");
        Document original = Map(), actual = Map();
        expect(VsmrAvisoOverrides::ApplyAppearance(actual, &changes, error) && actual["features"] == original["features"] &&
            actual["styles"]["a"]["paint"]["color"] == original["styles"]["a"]["paint"]["color"] &&
            actual["styles"]["a"]["paint"]["text-size"].GetInt() == 18,
            "Real keeps each airport's geometry and native colors while applying common text edits");
    }
    {
        Document appearance, source, old;
        source.Parse(R"({"type":"FeatureCollection","metadata":{"airport":"LFXX"},"styles":{"a":{"paint":{"fill":"#111111","palette-overrides":{"light":{"fill":"#222222"}}}}},"vsmr_groups":[{"id":"local","visible":false}],"features":[{"type":"Feature","id":"f1","properties":{"style_id":"a"},"geometry":{"type":"Point","coordinates":[1,2]}}]})");
        old.CopyFrom(source, old.GetAllocator());
        appearance.Parse(R"({"palette":"light","metadata":{"background_opacities":{"light":0.4}},"styles":{"a":{"paint":{"palette-overrides":{"light":{"fill":"#ABCDEF"}},"fill-opacity":0.5}},"unmatched":{"paint":{"fill":"#333333"}}}})");
        std::string error;
        expect(VsmrAvisoOverrides::ApplyAppearance(source, &appearance, error), "Global AVISO visual appearance applies");
        expect(source["features"][0]["geometry"] == old["features"][0]["geometry"] && source["vsmr_groups"] == old["vsmr_groups"] &&
            std::string(source["metadata"]["airport"].GetString()) == "LFXX", "Global appearance preserves geometry, groups and airport identity");
        expect(!source["styles"].HasMember("unmatched") && source["features"].Size() == 1, "Global appearance never creates foreign styles or features");
        expect(std::string(source["styles"]["a"]["paint"]["fill"].GetString()) == "#111111" &&
            std::string(source["styles"]["a"]["paint"]["palette-overrides"]["real"]["fill"].GetString()) == "#222222",
            "Applying Light preserves Dark and inherited Real colors");
        expect(std::string(source["features"][0]["properties"]["palette-overrides"]["light"]["fill"].GetString()) == "#ABCDEF",
            "Global appearance reaches feature-level colors rather than being masked by inline paints");
        Document local, customized;
        local.Parse(R"({"patch":{"document":{"metadata":{"background_opacities":{"light":0.8}},"styles":{"a":{"paint":{"palette-overrides":{"light":{"fill":"#987654"}},"fill-opacity":0.3}}}},"features":{"f1":{"properties":{"text-size":18}}}}})");
        customized.CopyFrom(old, customized.GetAllocator());
        expect(VsmrAvisoOverrides::ApplyAppearance(customized, &appearance, error, &local), "Global defaults apply with local appearance overrides");
        expect(customized["metadata"]["background_opacities"]["light"].GetDouble() == 0.8 &&
            customized["styles"]["a"]["paint"]["fill-opacity"].GetDouble() == 0.3 &&
            std::string(customized["styles"]["a"]["paint"]["palette-overrides"]["light"]["fill"].GetString()) == "#987654" &&
            customized["features"][0]["properties"]["text-size"].GetInt() == 18 &&
            !customized["features"][0]["properties"].HasMember("palette-overrides"),
            "Local palette, opacity and font edits remain authoritative without injected inline colors");
        local.Parse(R"({"patch":{"features":{"f1":{"properties":{"fill":"#FEDCBA","fill-opacity":0.2}}}}})");
        customized.CopyFrom(old, customized.GetAllocator());
        expect(VsmrAvisoOverrides::ApplyAppearance(customized, &appearance, error, &local) &&
            std::string(customized["features"][0]["properties"]["fill"].GetString()) == "#FEDCBA" &&
            std::string(customized["features"][0]["properties"]["palette-overrides"]["light"]["fill"].GetString()) == "#ABCDEF" &&
            customized["features"][0]["properties"]["fill-opacity"].GetDouble() == 0.2 &&
            std::string(customized["styles"]["a"]["paint"]["palette-overrides"]["light"]["fill"].GetString()) == "#ABCDEF",
            "Local inline Dark paint survives without blocking a different palette's shared colors");
        local.Parse(R"({"patch":{"document":{"styles":{"a":{"paint":{"palette-overrides":{"light":{"fill":"#999999"}},"fill-opacity":0.3}}}},"features":{"f1":{"properties":{"palette-overrides":{"light":{"fill":"#888888"}},"text-size":18}}}}})");
        VsmrAvisoOverrides::ClearAppearanceOverrides(local, appearance, old);
        customized.CopyFrom(old, customized.GetAllocator());
        expect(VsmrAvisoOverrides::ApplyAppearance(customized, &appearance, error, &local) &&
            std::string(customized["features"][0]["properties"]["palette-overrides"]["light"]["fill"].GetString()) == "#ABCDEF" &&
            customized["styles"]["a"]["paint"]["fill-opacity"].GetDouble() == 0.5 &&
            customized["features"][0]["properties"]["text-size"].GetInt() == 18,
            "A newer global application supersedes matching local colors and opacity, preserving unrelated font edits");
        local.Parse(R"({"patch":{"features":{"f1":{"properties":{"palette-overrides":{"light":{"fill":"#FEDCBA"}}}}}}})");
        customized.CopyFrom(old, customized.GetAllocator());
        expect(VsmrAvisoOverrides::ApplyAppearance(customized, &appearance, error, &local) &&
            std::string(customized["features"][0]["properties"]["palette-overrides"]["light"]["fill"].GetString()) == "#FEDCBA",
            "A later local edit takes precedence over the previously applied shared color");
        appearance.AddMember("generation", "global-one", appearance.GetAllocator());
        customized.CopyFrom(old, customized.GetAllocator());
        customized["metadata"].AddMember("appearance_generation", "global-one", customized.GetAllocator());
        customized["styles"]["a"]["paint"]["palette-overrides"]["light"]["fill"].SetString("#LOCAL");
        expect(VsmrAvisoOverrides::ApplyAppearance(customized, &appearance, error) &&
            std::string(customized["styles"]["a"]["paint"]["palette-overrides"]["light"]["fill"].GetString()) == "#LOCAL",
            "A later custom-file save retains local appearance for the current shared generation");
        appearance["generation"].SetString("global-two");
        expect(VsmrAvisoOverrides::ApplyAppearance(customized, &appearance, error) &&
            std::string(customized["styles"]["a"]["paint"]["palette-overrides"]["light"]["fill"].GetString()) == "#ABCDEF" &&
            customized["features"][0]["geometry"] == old["features"][0]["geometry"],
            "A newer shared application reaches custom-file styles without changing their geometry");
        Document backgroundOnly, backgroundLocal;
        backgroundOnly.Parse(R"({"palette":"light","metadata":{"background_opacities":{"light":0.4}}})");
        backgroundLocal.Parse(R"({"patch":{"document":{"metadata":{"background_opacities":{"light":0.7,"dark":0.2}}}},"removed":{"/document/metadata/background_opacities/light":true}})");
        VsmrAvisoOverrides::ClearAppearanceOverrides(backgroundLocal, backgroundOnly, old);
        expect(!backgroundLocal["patch"]["document"]["metadata"]["background_opacities"].HasMember("light") &&
            backgroundLocal["patch"]["document"]["metadata"]["background_opacities"].HasMember("dark") &&
            !backgroundLocal["removed"].HasMember("/document/metadata/background_opacities/light"),
            "A background-only global application clears matching old overrides and tombstones without touching other palettes");
        Document record;
        record.Parse(R"({"patch":{"document":{"styles":{"a":{"paint":{"palette-overrides":{"light":{"fill":"#999999"}},"fill-opacity":0.3}}}},"features":{"f1":{"properties":{"fill-opacity":0.2,"visible":false},"geometry":{"coordinates":[8,9]}}}},"removed":{"/features/f1/properties/fill-opacity":true,"/features/f2":true}})");
        VsmrAvisoOverrides::ClearAppearanceOverrides(record, appearance, old);
        expect(!record["patch"]["features"]["f1"]["properties"].HasMember("fill-opacity") &&
            !record["removed"].HasMember("/features/f1/properties/fill-opacity"), "Replacing global appearance removes matching local paint patches and tombstones");
        expect(record["patch"]["features"]["f1"]["geometry"]["coordinates"][0].GetInt() == 8 &&
            !record["patch"]["features"]["f1"]["properties"]["visible"].GetBool() && record["removed"].HasMember("/features/f2"),
            "Appearance replacement preserves geometry edits, visibility and deleted features");
        Document unsafe;
        unsafe.Parse(R"({"palette":"light","features":[]})");
        expect(!VsmrAvisoOverrides::ValidateAppearance(unsafe, error), "Global appearance rejects geometry payloads");
    }
    Document defaults = Map(), edited = Map(), patch;
    std::string error;
    edited["features"][0]["properties"]["name"].SetString("Custom", edited.GetAllocator());
    edited["styles"]["a"]["paint"]["color"][0].SetInt(9);
    edited["vsmr_groups"][0]["name"].SetString("My group", edited.GetAllocator());
    expect(VsmrAvisoOverrides::Build(defaults, defaults, edited, nullptr, patch, error), "AVISO sparse patch builds");
    expect(patch.HasMember("patch") && patch["patch"]["features"].HasMember("f1") &&
        !patch["patch"]["features"]["f1"].HasMember("geometry"), "AVISO unchanged geometry is not pinned");

    Document newer = Map();
    newer["features"][0]["geometry"]["coordinates"][0].SetInt(10);
    newer["styles"]["a"]["paint"]["width"].SetInt(2);
    Value feature(newer["features"][1], newer.GetAllocator());
    feature["id"].SetString("f3", newer.GetAllocator());
    newer["features"].PushBack(feature, newer.GetAllocator());
    expect(VsmrAvisoOverrides::Apply(newer, &patch, error), "AVISO sparse patch applies to new geometry");
    expect(newer["features"].Size() == 3 && newer["features"][0]["geometry"]["coordinates"][0].GetInt() == 10 &&
        std::string(newer["features"][0]["properties"]["name"].GetString()) == "Custom",
        "AVISO update retains custom name while adopting new feature and coordinates");
    expect(newer["styles"]["a"]["paint"]["color"][0].GetInt() == 9 &&
        newer["styles"]["a"]["paint"]["width"].GetInt() == 2,
        "AVISO nested style overrides preserve new default properties");
    expect(std::string(newer["vsmr_groups"][0]["name"].GetString()) == "My group", "AVISO groups match stable IDs");

    Document removed = Map(), removalPatch, applied = Map();
    removed["features"].Erase(removed["features"].Begin());
    removed["vsmr_groups"].Clear();
    removed["styles"].RemoveMember("a");
    expect(VsmrAvisoOverrides::Build(defaults, defaults, removed, nullptr, removalPatch, error) &&
        VsmrAvisoOverrides::Apply(applied, &removalPatch, error) && applied == removed,
        "AVISO explicit removals do not abuse null or resurrect defaults");
    Document restoredPatch;
    expect(VsmrAvisoOverrides::Build(defaults, removed, defaults, &removalPatch, restoredPatch, error) &&
        restoredPatch.ObjectEmpty(), "AVISO restoring defaults prunes overrides and removal markers");

    Document customGeometry = Map(), geometryPatch, newerGeometry = Map();
    customGeometry["features"][0]["geometry"]["coordinates"][0].SetInt(8);
    expect(VsmrAvisoOverrides::Build(defaults, defaults, customGeometry, nullptr, geometryPatch, error) &&
        VsmrAvisoOverrides::Apply(newerGeometry, &geometryPatch, error) && newerGeometry == customGeometry,
        "AVISO coordinate arrays replace wholesale");

    Document orphan = Map();
    orphan["features"].Erase(orphan["features"].Begin());
    expect(VsmrAvisoOverrides::Apply(orphan, &patch, error) && orphan["features"].Size() == 1 &&
        patch["patch"]["features"].HasMember("f1"), "AVISO orphan feature edits retained but not resurrected");

    Document duplicate = Map(), invalidPatch;
    duplicate["features"][1]["id"].SetString("f1", duplicate.GetAllocator());
    expect(!VsmrAvisoOverrides::Build(duplicate, duplicate, duplicate, nullptr, invalidPatch, error),
        "AVISO duplicate IDs fail instead of guessing identity");
    Document invalidRemoval;
    VsmrJson::ParseDocument(invalidRemoval, R"({"removed":{"":true}})");
    Document original = Map();
    expect(!VsmrAvisoOverrides::Apply(original, &invalidRemoval, error) && original == defaults,
        "AVISO invalid removal leaves live document untouched");

    Document grouped, removedGroup;
    VsmrJson::ParseDocument(grouped, R"({"type":"FeatureCollection","features":[{"type":"Feature","id":"f","properties":{"vsmr_group_ids":["base-terrain"]},"geometry":{"type":"Point","coordinates":[1,2]}}],"vsmr_groups":[{"id":"base-terrain","name":"Terrain","folder":"Base map"}]})");
    VsmrJson::ParseDocument(removedGroup, R"({"removed":{"/groups/base-terrain":true}})");
    Document ungrouped;
    ungrouped.CopyFrom(grouped, ungrouped.GetAllocator());
    ungrouped["features"][0]["properties"]["vsmr_group_ids"].SetArray();
    expect(VsmrAvisoOverrides::Apply(grouped, &removedGroup, error) &&
        grouped["vsmr_groups"].Size() == 1U &&
        std::string(grouped["vsmr_groups"][0]["folder"].GetString()) == "Base map",
        "An old group removal cannot discard a folder still used by geometry");
    expect(VsmrAvisoOverrides::Apply(ungrouped, &removedGroup, error) &&
        ungrouped["vsmr_groups"].Empty(),
        "Removing a group still works after its feature membership is cleared");
    Document staleFolder, folderSource;
    VsmrJson::ParseDocument(staleFolder, R"({"patch":{"groups":{"base-terrain":{"folder":"","name":"base-terrain"}}}})");
    folderSource.CopyFrom(grouped, folderSource.GetAllocator());
    expect(VsmrAvisoOverrides::Apply(folderSource, &staleFolder, error) &&
        std::string(folderSource["vsmr_groups"][0]["folder"].GetString()) == "Base map" &&
        std::string(folderSource["vsmr_groups"][0]["name"].GetString()) == "Terrain",
        "Stale local group snapshots cannot move bundled base groups to the root");

    Document retiredSource, retiredPatch;
    VsmrJson::ParseDocument(retiredSource, R"({"type":"FeatureCollection","metadata":{"airport":"LFPG"},"vsmr_groups":[{"id":"simple-axis","folder":"Base map"}],"features":[{"type":"Feature","id":"axis","properties":{"vsmr_group_ids":["simple-axis"]},"geometry":{"type":"Point","coordinates":[1,2]}}]})");
    VsmrJson::ParseDocument(retiredPatch, R"({"patch":{"groups":{"simple-axis":{"folder":""},"lvp-critical-east":{"id":"lvp-critical-east","name":"Critical areas east"}},"features":{"critical":{"type":"Feature","id":"critical","properties":{"vsmr_group_ids":["lvp-critical-east"]},"geometry":{"type":"Point","coordinates":[2,3]}}}}})");
    expect(VsmrAvisoOverrides::Apply(retiredSource, &retiredPatch, error) &&
        retiredSource["vsmr_groups"].Size() == 1U && retiredSource["features"].Size() == 1U &&
        std::string(retiredSource["vsmr_groups"][0]["folder"].GetString()) == "Base map",
        "Old LFPG patches cannot restore retired critical areas or move axes out of Base map");

    const auto testRoot = std::filesystem::temp_directory_path() /
        ("vsmr-aviso-overrides-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()));
    try
    {
        if (!std::filesystem::create_directory(testRoot)) throw std::runtime_error("Test directory already exists");
        {
            namespace fs = std::filesystem;
            const auto root = testRoot / "old-backups";
            const auto backup = [&](int day) {
                return root / "vSMR_Backups" / ("vSMR-before-2.0.8-2026120" + std::to_string(day) + "_120000-01234567");
            };
            const auto put = [](Document& doc, const char* key, const std::string& value) {
                Value item(value.c_str(), doc.GetAllocator());
                VsmrLayeredConfig::Put(doc, key, item, doc.GetAllocator());
            };
            Document installed;
            installed.Parse(R"({"schema_version":1,"product":"vSMR"})");
            put(installed, "rollback_backup", backup(1).u8string());
            Write(root / "vSMR_Data/INSTALLATION.json", installed);
            for (int day = 1; day <= 5; ++day)
            {
                const auto path = backup(day);
                Document meta, tx, release;
                meta.Parse(R"({"schema_version":1,"kind":"vSMR complete pre-install backup","had_dll":true,"had_data":true})");
                put(meta, "destination", root.u8string());
                put(meta, "created_utc", "2026-12-0" + std::to_string(day) + "T12:00:00Z");
                Write(path / "BACKUP-METADATA.json", meta);
                tx.Parse(R"({"schema_version":1,"kind":"vSMR install transaction outcome","status":"committed","transaction_id":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"})");
                put(tx, "destination", (day == 5 ? testRoot : root).u8string());
                put(tx, "rollback_backup", path.u8string());
                Write(path / "TRANSACTION-OUTCOME.json", tx);
                Write(path / "vSMR.dll", defaults);
                Write(path / "vSMR_Data/Runtime/vSMR.Runtime.dll", defaults);
                Write(path / "vSMR_Data/config.json", edited);
                Write(path / "vSMR_Data/AVISO/LFXX.geojson", edited);
                std::string digest;
                expect(vsmr::updater::verification::Sha256File(path / "vSMR.dll", digest), "Backup fixture hash");
                release.Parse(R"({"schema_version":1,"product":"vSMR","runtime":{},"loader":{}})");
                release["runtime"].AddMember("sha256", Value(digest.c_str(), release.GetAllocator()), release.GetAllocator());
                release["loader"].AddMember("sha256", Value(digest.c_str(), release.GetAllocator()), release.GetAllocator());
                Write(path / "vSMR_Data/RELEASE-METADATA.json", release);
                std::ofstream(path / "vSMR_Data/SHA256SUMS.txt") << digest << "  vSMR.dll\n"
                    << digest << "  vSMR_Data/AVISO/LFXX.geojson\n";
            }
            const auto custom = Read(backup(2) / "vSMR_Data/config.json");
            VsmrLegacyBackups::Migrate(root);
            VsmrLegacyBackups::Migrate(root);
            const auto archive = root / "Backups/Legacy" / backup(2).filename();
            expect(fs::exists(backup(1) / "vSMR.dll") && fs::exists(backup(5) / "vSMR.dll"),
                "Current rollback and foreign backups remain untouched");
            expect(fs::exists(root / "Backups" / backup(3).filename() / "vSMR.dll") &&
                fs::exists(root / "Backups" / backup(4).filename() / "vSMR.dll"),
                "Latest two verified install snapshots remain complete");
            expect(!fs::exists(archive / "vSMR.dll") && !custom.empty() &&
                Read(archive / "vSMR_Data/config.json") == custom &&
                Read(archive / "vSMR_Data/AVISO/LFXX.geojson") == custom,
                "Old backups retain user configuration and modified AVISOs without unchanged package payloads");
        }
        {
            const auto old = testRoot / "old-appdata";
            const auto folder = old / "Runtime/2.0.8";
            const auto active = folder / ("vSMR.Runtime." + std::to_string(::GetCurrentProcessId()) + ".1.42.dll");
            std::filesystem::create_directories(folder);
            std::ofstream(active) << "active";
            std::ofstream(folder / "vSMR.Runtime.custom.dll") << "custom";
            std::ofstream(folder / "vSMR.Runtime.4294967294.1.42.tmp") << "stale";
            VsmrLegacyBackups::PruneShadows(old);
            expect(Read(active) == "active" && Read(folder / "vSMR.Runtime.custom.dll") == "custom" &&
                !std::filesystem::exists(folder / "vSMR.Runtime.4294967294.1.42.tmp"),
                "Only obsolete shadows from exited processes are removed");
        }
        {
            Document choices;
            choices.Parse(R"({"LFPG":{"palette":"dark","profile":"Paris","groups":{"a":false}},"LFPO":{"palette":"real"},"LFMN":{"other":"kept"}})");
            VsmrAvisoOverrides::ClearAirportPalettes(choices);
            expect(!choices.HasMember("LFPO") && !choices["LFPG"].HasMember("palette") &&
                choices["LFPG"]["profile"] == "Paris" && !choices["LFPG"]["groups"]["a"].GetBool() &&
                choices["LFMN"]["other"] == "kept",
                "Applying all-airport palette also clears closed airports without touching profiles or group settings");
        }
        {
            const auto directory = testRoot / "labels" / "vSMR_Data";
            const auto packaged = directory / "AVISO" / "LFXX.geojson";
            const auto cached = directory.parent_path() / "Cache" / "AVISO" / std::string(40, 'a') / "GeoJSON" / "LFXX.geojson";
            Document initialLabels, incoming, sparse, shifted, rendered, controls, saved;
            initialLabels.Parse(R"({"features":[{"type":"Feature","id":"old","geometry":{"type":"Point","coordinates":[2,49]},"properties":{"name":"A","text-field":"A","style_id":"label.x","geometry_palettes":["real"]}}],"vsmr_groups":[{"id":"runway","visible":true}]})");
            Write(packaged, initialLabels);
            incoming.CopyFrom(initialLabels, incoming.GetAllocator());
            incoming["features"][0]["id"].SetString("new");
            Write(cached, incoming);
            sparse.Parse(R"({"patch":{"features":{"old":{"properties":{"visible":false}}}}})");
            std::string why;
            const bool matched = VsmrAvisoOverrides::ReassociateLabels(incoming, &sparse, directory, cached, shifted);
            rendered.CopyFrom(incoming, rendered.GetAllocator());
            expect(matched && VsmrAvisoOverrides::Apply(rendered, &shifted, why) &&
                !rendered["features"][0]["properties"]["visible"].GetBool() &&
                sparse["patch"]["features"].HasMember("old"), "AIRAC preserves edits for uniquely identical labels, leaving source intact");
            controls.CopyFrom(rendered, controls.GetAllocator());
            controls["vsmr_groups"][0]["visible"].SetBool(false);
            expect(matched && VsmrAvisoOverrides::Build(incoming, rendered, controls, &sparse, saved, why, directory, cached) &&
                saved.HasMember("patch") && !saved["patch"].HasMember("groups") && saved["patch"].HasMember("features") &&
                saved["patch"]["features"].HasMember("new") && !saved["patch"]["features"].HasMember("old"),
                "Only re-key the saved label, never bake runway or manual visibility into the GeoJSON overlay");
            incoming["features"][0]["geometry"]["coordinates"][0].SetInt(3);
            expect(!VsmrAvisoOverrides::ReassociateLabels(incoming, &sparse, directory, cached, shifted),
                "A nearby matching name is insufficient to reassign an AVISO label");
            incoming["features"][0]["geometry"]["coordinates"][0].SetInt(2);
            Value ambiguousPoint(incoming["features"][0], incoming.GetAllocator());
            ambiguousPoint["id"].SetString("ambiguous");
            incoming["features"].PushBack(ambiguousPoint, incoming.GetAllocator());
            expect(!VsmrAvisoOverrides::ReassociateLabels(incoming, &sparse, directory, cached, shifted),
                "Duplicate identical labels keep the original unresolved preference");
        }
        for (int mode = 0; mode < 3; ++mode)
        {
            const auto dataRoot = testRoot / std::to_string(mode) / "vSMR_Data";
            Document bundled;
            VsmrJson::ParseDocument(bundled, Read(repositoryRoot / "vSMR/data/default.json"));
            const auto mapPath = dataRoot / "AVISO/LFXX.geojson";
            Write(mapPath, mode == 0 ? defaults : edited);
            const auto remotePath = dataRoot / "UserData/France-Ground-Layouts" /
                std::string(40, 'a') / "GeoJSON/LFXX.geojson";
            Write(remotePath, defaults);
            expect(VsmrAvisoOverrides::IsManagedSource(dataRoot, remotePath),
                "Cached ground-layout AVISO is protected as an immutable default source");
            const auto portableRoot = dataRoot.parent_path();
            const auto portableMap = portableRoot / "UserData/Maps/LFXX.geojson";
            const auto oldMap = dataRoot / "UserData/Maps/LFXX.geojson";
            if (mode == 0) Write(oldMap, edited);
            if (mode == 1) { Write(oldMap, edited); Write(portableMap, defaults); }
            const auto oldBytes = Read(oldMap);
            const auto portableBytes = Read(portableMap);
            const auto cachePath = portableRoot / "Cache/AVISO" / std::string(40, 'b') / "GeoJSON/LFXX.geojson";
            Write(cachePath, defaults);
            expect(VsmrAvisoOverrides::IsManagedSource(dataRoot, cachePath) &&
                !VsmrAvisoOverrides::IsManagedSource(dataRoot, portableMap),
                "Portable cache remains read-only and manual maps remain independent");
            expect(!VsmrAvisoOverrides::IsManagedSource(dataRoot,
                dataRoot / "UserData/Maps/LFXX.geojson"),
                "Manually selected AVISO remains a custom source");
            std::string cleanHash;
            const auto baselinePath = dataRoot / "UpdateBaselines/AVISO/LFXX.geojson";
            Write(baselinePath, defaults);
            expect(vsmr::updater::verification::Sha256File(baselinePath, cleanHash), "AVISO baseline fixture hashed");
            Value hashes(rapidjson::kObjectType);
            Value hash(cleanHash.c_str(), bundled.GetAllocator());
            VsmrLayeredConfig::Put(hashes, "AVISO/LFXX.geojson", hash, bundled.GetAllocator());
            VsmrLayeredConfig::Put(bundled, "asset_hashes", hashes, bundled.GetAllocator());
            Write(dataRoot / "default.json", bundled);
            if (mode == 1)
            {
                Document index(rapidjson::kObjectType);
                index.AddMember("schema_version", 1, index.GetAllocator());
                VsmrLayeredConfig::Put(index, "files", hashes, index.GetAllocator());
                Write(dataRoot / "UpdateBaselines/BASELINE-HASHES.json", index);
            }
            const std::string originalBytes = Read(mapPath);
            CConfig config((dataRoot / "default.json").u8string(), (dataRoot / "vSMR_Maps.json").u8string());
            expect(config.isLayeredConfig() && config.isConfigHealthy(), "AVISO migration has healthy layered config");
            expect(VsmrAvisoOverrides::MigrateLegacy(config, dataRoot, error), "AVISO one-time migration succeeds");
            if (mode == 0)
            {
                std::filesystem::path resolved;
                expect(!std::filesystem::exists(oldMap) && Read(portableMap) == oldBytes &&
                    VsmrWindowsPath::TryResolveExistingFile(oldMap.u8string(), resolved, dataRoot) && resolved == portableMap,
                    "Legacy absolute ASR paths follow relocated custom maps");
                const auto stored = VsmrPortableAssets::StoredUserPath(dataRoot, portableMap.u8string());
                expect(stored == "UserData/Maps/LFXX.geojson" &&
                    VsmrWindowsPath::TryResolveExistingFile(stored, resolved, dataRoot) && resolved == portableMap &&
                    VsmrPortableAssets::ResolveUserPath(dataRoot, stored) == portableMap,
                    "Portable maps round-trip through ASR and relative legacy config paths");
                expect(VsmrPortableAssets::StoredUserPath(dataRoot, mapPath.u8string()) == mapPath.u8string(),
                    "ASR paths outside UserData remain unchanged");
            }
            if (mode == 1)
                expect(Read(oldMap) == oldBytes && Read(portableMap) == portableBytes &&
                    VsmrPortableAssets::ResolveUserPath(dataRoot, oldMap) == oldMap,
                    "Conflicting manual maps preserve both copies and the original selection");
            expect(Read(mapPath) == originalBytes, "AVISO migration never modifies original map");
            const Value* migration = config.getUserConfigSection("_migration");
            expect(migration != nullptr && migration->HasMember("legacy_aviso") && (*migration)["legacy_aviso"].GetBool(),
                "AVISO readiness marker only follows completed migration");
            const Value* user = VsmrAvisoOverrides::Find(config, "LFXX");
            const auto externalPath = dataRoot / "UserData/Profiles/external.json";
            Document legacyProfiles;
            VsmrJson::ParseDocument(legacyProfiles, Read(repositoryRoot / "vSMR/data/profile_templates.json"));
            Write(externalPath, legacyProfiles);
            CConfig external(externalPath.u8string(), (dataRoot / "vSMR_Maps.json").u8string());
            expect(!external.isLayeredConfig(), "External profile fixture remains user-owned legacy format");
            if (mode == 0) expect(user == nullptr, "Clean new-install maps need no overrides or custom copies");
            if (mode == 0)
            {
                Document profilesBefore;
                profilesBefore.CopyFrom(config.document, profilesBefore.GetAllocator());
                const std::string revision = config.getConfigRevision();
                Document sections;
                sections.Parse(R"({"aviso_display_defaults":{"palette":"light","styles":{}},"test_visual_section":{"unchanged_profiles":true}})");
                expect(config.saveUserConfigSections(sections, revision, error), "Global visual sections save in one transaction");
                expect(config.document == profilesBefore && config.getUserConfigSection("aviso_display_defaults") != nullptr,
                    "Atomic global visual writes preserve profile content and selection metadata");
                expect(!config.saveUserConfigSections(sections, revision, error), "Stale global writes cannot overwrite another configuration change");
                Document protectedSection;
                protectedSection.Parse(R"({"profiles":{}})");
                expect(!config.saveUserConfigSections(protectedSection, config.getConfigRevision(), error), "Global visual writes cannot replace profile-owned sections");
            }
            if (mode == 1) expect(user != nullptr && user->HasMember("patch") && !user->HasMember("custom_file"),
                "Verified legacy baseline produces sparse map overrides");
            if (mode == 1)
            {
                const std::string baseSource = VsmrAvisoOverrides::DefaultSource(config, dataRoot, mapPath, error);
                expect(!baseSource.empty() && Read(std::filesystem::u8path(baseSource)) == Read(baselinePath),
                    "Bridge uses verified clean baseline instead of already-edited source");
                expect(VsmrAvisoOverrides::DefaultSource(external, dataRoot, mapPath, error) == baseSource,
                    "External profiles still resolve canonical legacy map baseline");
                const auto shared = VsmrAvisoSharedConfig::Read(dataRoot, true);
                const auto* airports = shared.document != nullptr ? VsmrLayeredConfig::Member(*shared.document, "aviso") : nullptr;
                const auto* overrides = airports != nullptr ? VsmrLayeredConfig::Member(*airports, "LFXX") : nullptr;
                Document sharedMap = Map();
                expect(shared.error.empty() && overrides != nullptr &&
                    VsmrAvisoOverrides::Apply(sharedMap, overrides, error) && sharedMap == edited,
                    "External profiles retain canonical sparse AVISO edits");
                Value emptyOverrides(rapidjson::kObjectType);
                expect(config.saveUserConfigSection("aviso", &emptyOverrides, config.getConfigRevision(), error),
                    "Reset removes user map overrides");
                expect(VsmrAvisoOverrides::DefaultSource(config, dataRoot, mapPath, error) == baseSource,
                    "Reset keeps clean defaults before first raw update");
                Document updated = Map();
                updated["features"][0]["geometry"]["coordinates"][0].SetInt(25);
                Write(mapPath, updated);
                expect(VsmrAvisoOverrides::DefaultSource(config, dataRoot, mapPath, error) == mapPath.u8string(),
                    "Raw update switches from bridge baseline to new official geometry");
            }
            if (mode == 2)
            {
                const std::string source = VsmrAvisoOverrides::CustomSource(config, "LFXX", dataRoot);
                expect(!source.empty() && Read(std::filesystem::u8path(source)) == originalBytes,
                    "No baseline preserves exact custom map bytes");
                expect(VsmrAvisoOverrides::CustomSource(external, "LFXX", dataRoot) == source,
                    "External profiles still use preserved canonical custom map");
            }
            const auto userPath = std::filesystem::u8path(config.getConfigPath());
            const std::string userBytes = Read(userPath);
            expect(!userBytes.empty() && VsmrAvisoOverrides::MigrateLegacy(config, dataRoot, error) && Read(userPath) == userBytes,
                "AVISO migration is idempotent");
        }
    }
    catch (const std::exception& exception) { failures.push_back(std::string("AVISO migration fixture: ") + exception.what()); }
    std::error_code cleanup;
    std::filesystem::remove_all(testRoot, cleanup);
    return failures;
}
