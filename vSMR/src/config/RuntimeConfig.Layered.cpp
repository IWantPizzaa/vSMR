#include "platform/windows/PrecompiledHeader.hpp"
#include "config/RuntimeConfig.hpp"
#include "aviso/AvisoOverrides.hpp"
#include "config/RuntimeConfig.Internal.hpp"
#include "config/LayeredConfig.hpp"
#include "config/ProfileNormalization.hpp"
#include "shared/JsonDocument.hpp"
#include "shared/ProcessSync.hpp"
#include "shared/PortableConfig.hpp"
#include "config/ConfigHistory.hpp"
#include "config/SettingsTransfer.hpp"
#include "plugin/PluginMetadata.hpp"
#include "rapidjson/pointer.h"
#include "updater/UpdaterVerification.hpp"

#include <filesystem>
#include <set>

// Windows maps GetObject to a GDI function, shadowing RapidJSON.
#ifdef GetObject
#undef GetObject
#endif

using namespace VsmrRuntimeConfigInternal;
namespace layers = VsmrLayeredConfig;

namespace
{
	constexpr const char* ProfileIdKey = "_vsmr_profile_id";

	bool ReadObject(const std::string& path, rapidjson::Document& output, std::string& error,
		std::string* revision = nullptr)
	{
		std::string bytes;
		if (!ReadFileContents(path, bytes, &error) || !ValidateJsonInputLimits(bytes, &error)) return false;
		VsmrJson::ParseDocument(output, bytes);
		if (output.HasParseError() || !output.IsObject())
		{
			error = "Configuration must contain a valid JSON object: " + path;
			return false;
		}
		if (revision != nullptr) *revision = ContentRevision(bytes);
		return true;
	}

	bool ValidateLayer(const rapidjson::Value& root, bool defaults, std::string& error)
	{
		if (!root.IsObject() || !ValidateJsonDocumentLimits(root, &error))
		{
			if (error.empty()) error = "Configuration must be a JSON object.";
			return false;
		}
		const auto* schema = layers::Member(root, "schema_version");
		if ((defaults && schema == nullptr) || (schema != nullptr && (!schema->IsInt() || schema->GetInt() != 1)))
		{
			error = "Unsupported configuration schema_version; the file was not changed.";
			return false;
		}
		for (const char* key : { "profiles", "metadata", "hidden_profiles", "_migration" })
		{
			const auto* section = layers::Member(root, key);
			if (section != nullptr && !section->IsObject())
			{
				error = std::string("Configuration '") + key + "' must be an object.";
				return false;
			}
		}
		if (const auto* pdc = layers::Member(root, "pdc"))
		{
			if (!pdc->IsObject())
			{
				error = "Configuration 'pdc' must be an object.";
				return false;
			}
			if (const auto* airports = layers::Member(*pdc, "tsat_prefill_airports"))
			{
				if (!airports->IsArray() || airports->Size() > 64U)
				{
					error = "PDC TSAT prefill airports must be an array of up to 64 ICAOs.";
					return false;
				}
				for (const auto& airport : airports->GetArray())
				{
					if (!airport.IsString() || airport.GetStringLength() != 4U ||
						!std::all_of(airport.GetString(), airport.GetString() + 4,
							[](char value) { return (value >= 'A' && value <= 'Z') ||
								(value >= '0' && value <= '9'); }))
					{
						error = "PDC TSAT prefill airports must contain four-character uppercase ICAOs.";
						return false;
					}
				}
			}
		}
		const auto* profiles = layers::Member(root, "profiles");
		if (defaults && (profiles == nullptr || profiles->ObjectEmpty()))
		{
			error = "default.json contains no profiles.";
			return false;
		}
		if (profiles != nullptr)
		{
			if (profiles->MemberCount() > kMaximumProfiles)
			{
				error = "Configuration exceeds the 256-profile limit.";
				return false;
			}
			for (auto item = profiles->MemberBegin(); item != profiles->MemberEnd(); ++item)
			{
				const std::string id(item->name.GetString(), item->name.GetStringLength());
				if (id.empty() || id.size() > 128 || !item->value.IsObject() ||
					!std::all_of(id.begin(), id.end(), [](unsigned char c) {
						return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
							(c >= '0' && c <= '9') || c == '-' || c == '_';
					}))
				{
					error = "Profiles must be objects keyed by a stable ASCII profile ID.";
					return false;
				}
			}
		}
		if (const auto* hidden = layers::Member(root, "hidden_profiles"))
			for (auto item = hidden->MemberBegin(); item != hidden->MemberEnd(); ++item)
				if (!item->value.IsBool())
				{
					error = "hidden_profiles entries must be booleans.";
					return false;
				}
		return true;
	}

	std::string FindProfileId(const rapidjson::Value* profiles, const std::string& name)
	{
		if (profiles == nullptr || !profiles->IsObject()) return {};
		for (auto item = profiles->MemberBegin(); item != profiles->MemberEnd(); ++item)
			if (EqualsNoCaseAscii(ReadStringMember(item->value, "name"), name)) return item->name.GetString();
		return {};
	}

	const rapidjson::Value* ProfileDefaults(const rapidjson::Value* profiles, const char* id)
	{
		if (profiles == nullptr) return nullptr;
		if (const auto* exact = layers::Member(*profiles, id)) return exact;
		// Custom profiles inherit newly added settings from the common Default
		// profile while retaining every explicitly supplied legacy/custom value.
		if (const auto* common = layers::Member(*profiles, "builtin-default")) return common;
		const std::string commonId = FindProfileId(profiles, "Default");
		return commonId.empty() ? nullptr : layers::Member(*profiles, commonId.c_str());
	}

	// The runtime supplies fields absent from older built-in profiles. Compare
	// against that same normalization without touching explicitly declared
	// defaults, custom profiles, unknown extensions or partial lists.
	void TrimImplicitProfileFields(rapidjson::Document& overrides, const rapidjson::Document& defaults)
	{
		auto* profiles = layers::Member(overrides, "profiles");
		if (!profiles || !profiles->IsObject() || !layers::Member(defaults, "profiles")) return;
		for (auto it = profiles->MemberBegin(); it != profiles->MemberEnd();)
		{
			const auto* original = layers::Member(defaults["profiles"], it->name.GetString());
			if (!original || !it->value.IsObject()) { ++it; continue; }
			rapidjson::Document normalized;
			normalized.CopyFrom(*original, normalized.GetAllocator());
			VsmrProfile::Normalize(normalized, normalized.GetAllocator());
			for (const char* section : { "targets", "labels", "filters" })
			{
				auto* values = layers::Member(it->value, section);
				const auto* declared = layers::Member(*original, section);
				const auto* implicit = layers::Member(normalized, section);
				if (!values || !values->IsObject() || !implicit) continue;
				for (auto field = values->MemberBegin(); field != values->MemberEnd();)
				{
					const char* key = field->name.GetString();
					const auto* fallback = layers::Member(*implicit, key);
					if (fallback && *fallback == field->value && (!declared || !layers::Member(*declared, key)))
						field = values->EraseMember(field);
					else ++field;
				}
				if (values->ObjectEmpty()) it->value.RemoveMember(section);
			}
			if (it->value.ObjectEmpty()) it = profiles->EraseMember(it);
			else ++it;
		}
		if (profiles->ObjectEmpty()) overrides.RemoveMember("profiles");
	}

	void RuntimeToKeyed(const rapidjson::Value& runtime, const rapidjson::Value* referenceProfiles,
		const std::vector<CConfig::ProfileSaveIdentity>& identities, rapidjson::Document& output)
	{
		output.SetObject();
		auto& allocator = output.GetAllocator();
		EnsureObjectMember(output, "profiles", allocator);
		std::set<std::string> used;
		if (!runtime.IsArray()) return;
		for (const auto& entry : runtime.GetArray())
		{
			if (IsMetadataEntry(entry))
			{
				layers::Put(output, "metadata", entry["_vsmr"], allocator);
				continue;
			}
			if (!IsProfileEntry(entry)) continue;
			const std::string name = ReadStringMember(entry, "name");
			std::string id = ReadStringMember(entry, ProfileIdKey);
			bool explicitlyNew = false;
			// Browser save acknowledgements intentionally do not echo profiles.
			// A newly cloned profile may therefore still carry its source's old
			// runtime ID until reload. Persisted identity wins over that stale ID.
			for (const auto& identity : identities)
				if (EqualsNoCaseAscii(identity.currentName, name))
				{
					explicitlyNew = identity.persistedName.empty();
					id = explicitlyNew ? std::string() : FindProfileId(referenceProfiles, identity.persistedName);
					break;
				}
			if (!id.empty() && used.count(id) != 0) id.clear();
			if (id.empty() && !explicitlyNew) id = FindProfileId(referenceProfiles, name);
			if (id.empty() || used.count(id) != 0)
			{
				const std::string stem = "user-" + ContentRevision(name);
				id = stem;
				unsigned int suffix = 1;
				while (used.count(id) != 0 || (referenceProfiles != nullptr && referenceProfiles->HasMember(id.c_str())))
					id = stem + "-" + std::to_string(suffix++);
			}
			used.insert(id);
			rapidjson::Value copy;
			copy.CopyFrom(entry, allocator);
			copy.RemoveMember(ProfileIdKey);
			layers::Put(output["profiles"], id.c_str(), copy, allocator);
		}
	}

	bool Compose(const rapidjson::Document& defaults, const rapidjson::Document& overrides,
		rapidjson::Document& effective, rapidjson::Document& runtime, std::string& error)
	{
		if (!ValidateLayer(defaults, true, error) || !ValidateLayer(overrides, false, error)) return false;
		effective.CopyFrom(defaults, effective.GetAllocator());
		layers::Merge(effective, overrides, effective.GetAllocator());
		if (!ValidateLayer(effective, true, error)) return false;
		const auto* officialProfiles = layers::Member(defaults, "profiles");
		for (auto profile = effective["profiles"].MemberBegin(); profile != effective["profiles"].MemberEnd(); ++profile)
		{
			if (officialProfiles->HasMember(profile->name)) continue;
			if (const auto* common = ProfileDefaults(officialProfiles, profile->name.GetString()))
			{
				rapidjson::Value inherited;
				inherited.CopyFrom(*common, effective.GetAllocator());
				layers::Merge(inherited, profile->value, effective.GetAllocator());
				if (!profile->value.HasMember("name"))
				{
					// Retain orphan edits if an upstream profile was retired. Do not
					// give it Default's name (which would invalidate all profiles).
					const std::string fallbackName = "Recovered " + std::string(profile->name.GetString());
					SetStringMember(inherited, "name", fallbackName, effective.GetAllocator());
				}
				profile->value.Swap(inherited);
			}
		}
		runtime.SetArray();
		auto& allocator = runtime.GetAllocator();
		const auto* hidden = layers::Member(effective, "hidden_profiles");
		for (auto profile = effective["profiles"].MemberBegin(); profile != effective["profiles"].MemberEnd(); ++profile)
		{
			const auto* disabled = hidden ? layers::Member(*hidden, profile->name.GetString()) : nullptr;
			if (disabled != nullptr && disabled->IsTrue()) continue;
			rapidjson::Value copy;
			copy.CopyFrom(profile->value, allocator);
			SetStringMember(copy, ProfileIdKey, profile->name.GetString(), allocator);
			runtime.PushBack(copy, allocator);
		}
		if (const auto* metadata = layers::Member(effective, "metadata"))
		{
			rapidjson::Value wrapper(rapidjson::kObjectType);
			layers::Put(wrapper, "_vsmr", *metadata, allocator);
			runtime.PushBack(wrapper, allocator);
		}
		bool migrated = false;
		return CConfig::validateAndMigrateProfilesDocument(runtime, error, migrated);
	}

	bool PersistObject(const std::string& destination, const rapidjson::Document& candidate, std::string& error,
		std::string* revision = nullptr)
	{
		rapidjson::StringBuffer buffer;
		rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(buffer);
		candidate.Accept(writer);
		const std::string bytes(buffer.GetString(), buffer.GetSize());
		if (!ValidateJsonInputLimits(bytes, &error)) return false;
		std::string temporary;
		if (!WriteTemporaryFile(destination, bytes, temporary))
		{
			error = "Unable to create a temporary configuration file.";
			return false;
		}
		std::string verified;
		const bool success = ReadFileContents(temporary, verified) && verified == bytes &&
			::MoveFileExW(std::filesystem::u8path(temporary).c_str(), std::filesystem::u8path(destination).c_str(),
				MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
		if (!success)
		{
			::DeleteFileW(std::filesystem::u8path(temporary).c_str());
			error = "Unable to atomically save config.json; the previous file was retained.";
		}
		else if (revision != nullptr) *revision = ContentRevision(bytes);
		return success;
	}

	// Keep migration bookkeeping out of the editable overrides. A portable
	// settings file is valid on its own, including an empty object.
	bool ReadSettings(const std::string& path, const std::string& defaultsPath,
		rapidjson::Document& settings, std::string& error, std::string* revision = nullptr)
	{
		if (!ReadObject(path, settings, error, revision)) return false;
		const auto data = std::filesystem::u8path(defaultsPath).parent_path();
		if (!VsmrPortableConfig::Installed(data)) return true;
		const auto state = VsmrPortableConfig::StateFile(data);
		std::error_code ec;
		if (!std::filesystem::exists(state, ec))
		{
			if (ec) error = "Cannot check migration state.";
			return !ec;
		}
		rapidjson::Document saved;
		if (!ReadObject(state.u8string(), saved, error) || !ValidateLayer(saved, false, error)) return false;
		for (const char* key : { "schema_version", "_migration" })
			if (!settings.HasMember(key) && saved.HasMember(key))
				layers::Put(settings, key, saved[key], settings.GetAllocator());
		return true;
	}

	bool WriteSettings(const std::string& path, const std::string& defaultsPath,
		const rapidjson::Document& candidate, std::string& error, std::string* revision)
	{
		const auto data = std::filesystem::u8path(defaultsPath).parent_path();
		if (!VsmrPortableConfig::Installed(data)) return PersistObject(path, candidate, error, revision);
		const auto statePath = VsmrPortableConfig::StateFile(data);
		if (!VsmrPortableConfig::EnsureDirectory(statePath.parent_path()))
		{ error = "Cannot prepare migration state directory."; return false; }
		rapidjson::Document settings(rapidjson::kObjectType), state(rapidjson::kObjectType), previous;
		for (auto it = candidate.MemberBegin(); it != candidate.MemberEnd(); ++it)
		{
			const std::string key = it->name.GetString();
			auto& output = key == "_migration" || key == "schema_version" ? state : settings;
			layers::Put(output, key.c_str(), it->value, output.GetAllocator());
		}
		const bool exists = HasFile(statePath.u8string());
		if (exists && !ReadObject(statePath.u8string(), previous, error)) return false;
		// Commit user data first. On interruption the previous flags cause
		// the importers to retry without overwriting existing airport edits.
		if (!PersistObject(path, settings, error, revision)) return false;
		return (exists && previous == state) || PersistObject(statePath.u8string(), state, error);
	}

	bool ReadVerifiedLegacyBaseline(const std::filesystem::path& directory, rapidjson::Document& baseline)
	{
		std::string error;
		rapidjson::Document index;
		const auto root = directory / "UpdateBaselines";
		if (!ReadObject((root / "BASELINE-HASHES.json").u8string(), index, error)) return false;
		const auto* files = layers::Member(index, "files");
		const auto* expected = files ? layers::Member(*files, "vSMR_Profiles.json") : nullptr;
		const auto baselinePath = root / "vSMR_Profiles.json";
		std::string hash;
		if (expected == nullptr || !expected->IsString() ||
			!vsmr::updater::verification::Sha256File(baselinePath, hash) ||
			!EqualsNoCaseAscii(expected->GetString(), hash)) return false;
		std::string bytes;
		bool migrated = false;
		return ReadFileContents(baselinePath.u8string(), bytes) &&
			ParseValidatedArray(bytes, baseline) && CConfig::validateAndMigrateProfilesDocument(baseline, error, migrated);
	}
}

void CConfig::configureLayeredPaths(const std::string& requestedPath)
{
	const auto path = std::filesystem::u8path(requestedPath);
	const std::string filename = path.filename().u8string();
	const auto defaults = VsmrPortableConfig::DefaultsFor(path);
	// An arbitrary external JSON file remains an independent user-owned legacy
	// source. Only canonical filenames opt into the managed layer contract.
	if ((EqualsNoCaseAscii(filename, "config.json") || EqualsNoCaseAscii(filename, "default.json") ||
		EqualsNoCaseAscii(filename, "vSMR_Profiles.json")) && HasFile(defaults.u8string()))
	{
		layered_config = true;
		defaults_path = defaults.u8string();
		config_path = VsmrPortableConfig::UserFile(defaults.parent_path()).u8string();
		legacy_config_path = (defaults.parent_path() / "vSMR_Profiles.json").u8string();
	}
}

bool CConfig::loadLayeredConfig()
{
	VsmrProcessSync::Mutex processLock;
	if (!processLock.Open(L"Config", VsmrProcessSync::PathIdentity(std::filesystem::u8path(config_path))) ||
		!processLock.Lock(1000))
	{ last_load_message = "Configuration is busy in another EuroScope instance."; return false; }
	std::lock_guard<std::mutex> lock(ConfigSaveMutex());
	config_healthy = false;
	config_revision = FileRevision(config_path);
	last_load_message.clear();
	std::string error;
	rapidjson::Document defaults;
	rapidjson::Document overrides;
	rapidjson::Document effective;
	rapidjson::Document runtime;
	std::string loadedDefaultsRevision;
	std::string loadedUserRevision = config_revision;
	if (!ReadObject(defaults_path, defaults, error, &loadedDefaultsRevision) || !ValidateLayer(defaults, true, error))
	{
		last_load_message = error;
		return false;
	}
	// Valid official defaults remain available to the explicit recovery/reset
	// flow even when the user JSON is malformed. Ordinary saves stay disabled.
	layered_defaults.CopyFrom(defaults, layered_defaults.GetAllocator());
	defaults_revision = loadedDefaultsRevision;
	const auto directory = std::filesystem::u8path(defaults_path).parent_path();
	const bool portable = VsmrPortableConfig::Installed(directory);
	std::string sourcePath = config_path;
	std::string sourceRevision;
	VsmrProcessSync::Mutex legacyLock;
	bool initialImport = !HasFile(config_path);
	if (portable)
	{
		// A read failure is not a fresh installation. Never replace a locked or
		// malformed user file with defaults, even when a backup is available.
		const auto rootFile = std::filesystem::u8path(config_path);
		if (!VsmrPortableConfig::EnsureDirectory(rootFile.parent_path()))
		{ last_load_message = "Cannot prepare UserData. Original settings were preserved."; return false; }
		std::error_code ec;
		const bool exists = std::filesystem::exists(rootFile, ec);
		if (ec || (exists && !VsmrPortableConfig::IsPlain(rootFile, false)))
		{ last_load_message = "Cannot safely open portable settings."; return false; }
		if (exists && (!ReadSettings(config_path, defaults_path, overrides, error, &sourceRevision) ||
			sourceRevision != config_revision))
		{ last_load_message = "Cannot read stable portable settings. " + error; return false; }
		const bool empty = !exists || overrides.MemberCount() ==
			static_cast<unsigned>(overrides.HasMember("_migration")) + static_cast<unsigned>(overrides.HasMember("schema_version"));
		if (empty)
		{
			// A verified snapshot is newer than the residual 2.0.8 config.
			const auto backup = VsmrConfigHistory::Latest(directory.parent_path());
			const auto old = VsmrPortableConfig::OldFile(directory);
			if ((old.parent_path() == directory || exists) && !backup.empty() && (!exists || sourceRevision != FileRevision(backup.u8string())))
			{
				sourcePath = backup.u8string();
				last_load_message = "Restored missing or empty settings from " + sourcePath;
			}
			else if (!overrides.IsObject() || !overrides.HasMember("_migration"))
			{
				if (std::filesystem::exists(old, ec))
				{
					if (!VsmrPortableConfig::IsPlain(old, false) ||
						!legacyLock.Open(L"Config", VsmrProcessSync::PathIdentity(old)) || !legacyLock.Lock(1000))
					{ last_load_message = "Legacy configuration unavailable. Migration postponed."; return false; }
					sourcePath = old.u8string();
				}
				else if (ec)
				{ last_load_message = "Cannot check legacy configuration. Migration postponed."; return false; }
			}
			if (sourcePath != config_path && !ReadSettings(sourcePath, defaults_path, overrides, error, &sourceRevision))
			{ last_load_message = "Cannot import existing settings. " + error; return false; }
			// An empty pack file must not suppress legacy profile import.
			initialImport = overrides.IsNull() || overrides.ObjectEmpty();
		}
	}
	bool needsInitialMarker = initialImport;
	std::string legacyImportRevision;
	if (!initialImport)
	{
		if ((!portable && !ReadObject(sourcePath, overrides, error, &loadedUserRevision)) ||
			!ValidateLayer(overrides, false, error))
		{
			last_load_message = error + " Existing user configuration was preserved; saving is disabled.";
			config_revision = FileRevision(config_path);
			return false;
		}
		const auto* migration = layers::Member(overrides, "_migration");
		const auto* imported = migration ? layers::Member(*migration, "legacy_profiles") : nullptr;
		needsInitialMarker = imported == nullptr || !imported->IsTrue();
	}
	else
	{
		overrides.SetObject();
		if (HasFile(legacy_config_path))
		{
			std::string bytes;
			rapidjson::Document legacy;
			bool migrated = false;
			if (!ReadFileContents(legacy_config_path, bytes, &error) || !ParseValidatedArray(bytes, legacy, &error) ||
				!validateAndMigrateProfilesDocument(legacy, error, migrated))
			{
				last_load_message = "Legacy profile import failed: " + error + " The original file was not changed.";
				return false;
			}
			legacyImportRevision = ContentRevision(bytes);
			const auto* assetHashes = layers::Member(defaults, "asset_hashes");
			const auto* officialHash = assetHashes ? layers::Member(*assetHashes, "vSMR_Profiles.json") : nullptr;
			std::string installedHash;
			const bool cleanOfficialLegacy = officialHash != nullptr && officialHash->IsString() &&
				officialHash->GetStringLength() == 64 &&
				vsmr::updater::verification::Sha256File(std::filesystem::u8path(legacy_config_path), installedHash) &&
				EqualsNoCaseAscii(officialHash->GetString(), installedHash);
			if (!cleanOfficialLegacy)
			{
			rapidjson::Document oldBaseline;
			rapidjson::Document keyedBaseline;
			rapidjson::Document keyedLegacy;
			const bool hasBaseline = ReadVerifiedLegacyBaseline(directory, oldBaseline);
			const auto* reference = layers::Member(defaults, "profiles");
			if (hasBaseline)
			{
				RuntimeToKeyed(oldBaseline, reference, {}, keyedBaseline);
				reference = layers::Member(keyedBaseline, "profiles");
			}
			RuntimeToKeyed(legacy, reference, {}, keyedLegacy);
			if (hasBaseline) layers::Difference(&keyedBaseline, keyedLegacy, overrides, overrides.GetAllocator());
			else overrides.CopyFrom(keyedLegacy, overrides.GetAllocator());
			// Respect deletions of known built-ins. Without a baseline, preserve
			// visible legacy choices conservatively instead of guessing intent.
			auto& hidden = EnsureObjectMember(overrides, "hidden_profiles", overrides.GetAllocator());
			if (reference != nullptr)
				for (auto item = reference->MemberBegin(); item != reference->MemberEnd(); ++item)
					if (!keyedLegacy["profiles"].HasMember(item->name))
					{
						rapidjson::Value disabled(true);
						layers::Put(hidden, item->name.GetString(), disabled, overrides.GetAllocator());
					}
			if (hidden.ObjectEmpty()) overrides.RemoveMember("hidden_profiles");
			last_load_message = hasBaseline ? "Legacy profiles imported as sparse overrides; original file retained."
				: "Legacy profiles preserved conservatively without a verified baseline; original file retained.";
			}
			else last_load_message = "Official legacy profiles detected; current defaults are inherited without pinned overrides.";
		}
	}
	if (needsInitialMarker)
	{
		SetIntegerMember(overrides, "schema_version", 1, overrides.GetAllocator());
		auto& migration = EnsureObjectMember(overrides, "_migration", overrides.GetAllocator());
		rapidjson::Value imported(true);
		layers::Put(migration, "legacy_profiles", imported, overrides.GetAllocator());
	}
	if (portable && sourcePath != config_path) TrimImplicitProfileFields(overrides, defaults);
	if (portable && sourcePath != config_path && overrides.HasMember("aviso"))
	{
		auto& airports = overrides["aviso"];
		VsmrAvisoOverrides::RemoveEditorDefaults(airports, directory);
		if (airports.IsObject() && airports.ObjectEmpty()) overrides.RemoveMember("aviso");
	}
	if (!Compose(defaults, overrides, effective, runtime, error))
	{
		last_load_message = error + " Configuration was not changed.";
		return false;
	}
	const bool importing = needsInitialMarker || sourcePath != config_path;
	if (importing &&
		(FileRevision(config_path) != loadedUserRevision || FileRevision(defaults_path) != loadedDefaultsRevision ||
			(sourcePath != config_path && FileRevision(sourcePath) != sourceRevision) ||
			(!legacyImportRevision.empty() && FileRevision(legacy_config_path) != legacyImportRevision)))
	{
		last_load_message = "Configuration changed during migration; reload before continuing. No files were written.";
		return false;
	}
	if (importing && !WriteSettings(config_path, defaults_path, overrides, error, &loadedUserRevision))
	{
		last_load_message = error;
		return false;
	}
	layered_defaults.CopyFrom(defaults, layered_defaults.GetAllocator());
	layered_overrides.CopyFrom(overrides, layered_overrides.GetAllocator());
	layered_effective.CopyFrom(effective, layered_effective.GetAllocator());
	const std::string active = getActiveProfileName();
	if (!replaceInMemoryConfig(runtime, active, error))
	{
		last_load_message = error;
		return false;
	}
	layered_runtime_snapshot.CopyFrom(document, layered_runtime_snapshot.GetAllocator());
	defaults_revision = loadedDefaultsRevision;
	config_revision = loadedUserRevision;
	preferenceOnlyRevisions.clear();
	config_healthy = true;
	if (portable && importing) VsmrConfigHistory::Snapshot(std::filesystem::u8path(config_path));
	return true;
}

std::string CConfig::airportChoice(const std::string& airport, const char* field, const std::string& group) const
{
	const auto* airports = getUserConfigSection("airports");
	const auto* record = airports ? layers::Member(*airports, airport.c_str()) : nullptr;
	const auto* value = record ? layers::Member(*record, field) : nullptr;
	if (!value) return {};
	if (!group.empty())
	{
		const auto* visible = layers::Member(*value, group.c_str());
		return visible && visible->IsBool() ? (visible->GetBool() ? "1" : "0") : "";
	}
	if (!value->IsString()) return {};
	if (std::strcmp(field, "profile") == 0)
	{
		if (!document.IsArray()) return {};
		for (const auto& entry : document.GetArray())
			if (ReadStringMember(entry, ProfileIdKey) == value->GetString())
				return ReadStringMember(entry, "name");
		return {};
	}
	return value->GetString();
}

bool CConfig::saveAirportChoices(const std::string& airport, const std::string& palette,
	bool rememberProfile, const std::map<std::string, bool>& groups, std::string& error)
{
	if (!layered_config || !config_healthy || airport.size() != 4 ||
		airport.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") != std::string::npos ||
		(!palette.empty() && palette != "light" && palette != "dark" && palette != "real"))
	{ error = "No writable airport configuration."; return false; }
	VsmrProcessSync::PathMutex lock(config_path);
	if (!lock) { error = "Configuration is busy."; return false; }
	std::lock_guard<std::mutex> guard(ConfigSaveMutex());
	rapidjson::Document candidate;
	std::string previous;
	if (!ReadSettings(config_path, defaults_path, candidate, error, &previous) || previous != config_revision ||
		FileRevision(defaults_path) != defaults_revision)
	{ error = "Settings changed in another instance. Reload before saving."; return false; }
	auto& allocator = candidate.GetAllocator();
	auto* existing = layers::Member(candidate, "airports");
	auto* selected = existing ? layers::Member(*existing, airport.c_str()) : nullptr;
	auto* visibility = selected ? layers::Member(*selected, "groups") : nullptr;
	if ((existing && !existing->IsObject()) || (selected && !selected->IsObject()) ||
		(visibility && !visibility->IsObject()))
	{ error = "Unrecognized airport preferences preserved."; return false; }
	auto& airports = EnsureObjectMember(candidate, "airports", allocator);
	auto& record = EnsureObjectMember(airports, airport.c_str(), allocator);
	if (rememberProfile)
	{
		const auto id = ReadStringMember(getActiveProfile(), ProfileIdKey);
		if (!id.empty()) SetStringMember(record, "profile", id, allocator);
	}
	if (!palette.empty()) SetStringMember(record, "palette", palette, allocator);
	if (!groups.empty())
	{
		auto& values = EnsureObjectMember(record, "groups", allocator);
		for (const auto& [id, visible] : groups)
			layers::Put(values, id.c_str(), rapidjson::Value(visible), allocator);
	}
	if (candidate == layered_overrides) return true;
	if (!ValidateLayer(candidate, false, error)) return false;
	const bool portable = VsmrPortableConfig::Installed(std::filesystem::u8path(defaults_path).parent_path());
	if (portable && !VsmrConfigHistory::Snapshot(std::filesystem::u8path(config_path)))
	{ error = "Could not back up airport preferences."; return false; }
	std::string written;
	if (!WriteSettings(config_path, defaults_path, candidate, error, &written)) return false;
	if (portable) VsmrConfigHistory::Snapshot(std::filesystem::u8path(config_path));
	// A menu click must not reparse profiles or invalidate a pending Control
	// Center edit. Advance only windows still based on this exact revision.
	for (auto* live : LiveConfigs())
	{
		if (!live || !live->config_healthy || live->config_revision != previous || !sharesConfigFileWith(*live)) continue;
		if (live->preferenceOnlyRevisions.size() >= 128) live->preferenceOnlyRevisions.clear();
		live->preferenceOnlyRevisions.insert(previous);
		live->config_revision = written;
		// Swap complete documents to release the previous RapidJSON pools.
		// A legacy AVISO override can occupy several MB per menu click.
		rapidjson::Document updated, effective;
		updated.CopyFrom(candidate, updated.GetAllocator());
		effective.CopyFrom(live->layered_effective, effective.GetAllocator());
		layers::Put(effective, "airports", airports, effective.GetAllocator());
		live->layered_overrides.Swap(updated);
		live->layered_effective.Swap(effective);
	}
	return true;
}

bool CConfig::finishPortableMigration(std::string& error)
{
	const auto data = std::filesystem::u8path(defaults_path).parent_path();
	if (!layered_config || !VsmrPortableConfig::Installed(data)) return true;
	VsmrProcessSync::PathMutex lock(config_path);
	const auto* migration = getUserConfigSection("_migration");
	if (!lock || !config_healthy || !migration || !migration->IsObject() ||
		FileRevision(config_path) != config_revision || FileRevision(defaults_path) != defaults_revision)
	{ error = "Portable migration deferred until settings are stable."; return false; }
	for (const auto* key : { "legacy_profiles", "legacy_aviso" })
		if (!migration->HasMember(key) || !(*migration)[key].IsTrue())
		{ error = "Profile or AVISO migration remains incomplete."; return false; }
	if (!migration->HasMember("portable") || !(*migration)["portable"].IsTrue())
	{
		rapidjson::Document marker;
		marker.CopyFrom(*migration, marker.GetAllocator());
		layers::Put(marker, "portable", rapidjson::Value(true), marker.GetAllocator());
		if (!saveUserConfigSection("_migration", &marker, config_revision, error)) return false;
	}
	std::error_code ec;
	if (std::filesystem::exists(data / L".update" / L"journal.json", ec) || ec) return true;
	if (!VsmrConfigHistory::Snapshot(std::filesystem::u8path(config_path)))
	{ error = "Could not verify a portable settings backup. Cleanup postponed."; return false; }
	VsmrConfigHistory::ArchiveLegacy(data);
	return true;
}

bool CConfig::commitLayeredOverrides(rapidjson::Document& candidate, const std::string& expectedRevision,
	std::string& error, bool allowRecoveryReplacement)
{
	VsmrProcessSync::Mutex processLock;
	if (!processLock.Open(L"Config", VsmrProcessSync::PathIdentity(std::filesystem::u8path(config_path))) ||
		!processLock.Lock(1000))
	{ error = "Configuration is being saved by another EuroScope instance. Try again."; return false; }
	if (!config_healthy && !allowRecoveryReplacement)
	{
		error = "User configuration is invalid or unavailable. No settings were written.";
		return false;
	}
	if (FileRevision(config_path) != (expectedRevision.empty() ? config_revision : expectedRevision) ||
		FileRevision(defaults_path) != defaults_revision)
	{
		error = "Configuration or defaults changed in another window; reload before saving.";
		return false;
	}
	rapidjson::Document effective;
	rapidjson::Document runtime;
	std::string writtenRevision;
	if (!Compose(layered_defaults, candidate, effective, runtime, error)) return false;
	const bool portable = VsmrPortableConfig::Installed(std::filesystem::u8path(defaults_path).parent_path());
	if (portable && config_healthy && !VsmrConfigHistory::Snapshot(std::filesystem::u8path(config_path)))
	{ error = "Cannot back up the current settings. No changes were written."; return false; }
	if (!WriteSettings(config_path, defaults_path, candidate, error, &writtenRevision)) return false;
	if (portable) VsmrConfigHistory::Snapshot(std::filesystem::u8path(config_path));
	const std::string active = getActiveProfileName();
	layered_overrides.CopyFrom(candidate, layered_overrides.GetAllocator());
	layered_effective.CopyFrom(effective, layered_effective.GetAllocator());
	if (!replaceInMemoryConfig(runtime, active, error)) return false;
	layered_runtime_snapshot.CopyFrom(document, layered_runtime_snapshot.GetAllocator());
	config_revision = writtenRevision;
	preferenceOnlyRevisions.clear();
	config_healthy = true;
	return true;
}

bool CConfig::saveLayeredConfig(const std::vector<ProfileSaveIdentity>& identities,
	const std::string& expectedRevision, std::string& error, bool recovery,
	const rapidjson::Value* userSections, bool resetProfiles)
{
	error.clear();
	if (!document.IsArray()) { error = "Profiles state must be an array."; return false; }
	rapidjson::Document edited;
	rapidjson::Document previous;
	rapidjson::Document candidate;
	candidate.CopyFrom(layered_overrides, candidate.GetAllocator());
	if (!candidate.IsObject()) candidate.SetObject();
	const auto* defaults = layers::Member(layered_defaults, "profiles");
	RuntimeToKeyed(layered_runtime_snapshot, defaults, {}, previous);
	RuntimeToKeyed(document, resetProfiles ? defaults : layers::Member(previous, "profiles"),
		resetProfiles ? std::vector<ProfileSaveIdentity>{} : identities, edited);
	if (resetProfiles)
	{
		candidate.RemoveMember("profiles");
		candidate.RemoveMember("hidden_profiles");
		candidate.RemoveMember("metadata");
		previous.CopyFrom(layered_defaults, previous.GetAllocator());
	}
	auto& allocator = candidate.GetAllocator();
	// A profile deletion is explicit domain state, not JSON null, so null keeps
	// its ordinary override meaning everywhere in configuration.
	EnsureObjectMember(candidate, "profiles", allocator);
	EnsureObjectMember(candidate, "hidden_profiles", allocator);
	auto& profileOverrides = candidate["profiles"];
	auto& hidden = candidate["hidden_profiles"];
	const auto* beforeProfiles = layers::Member(previous, "profiles");
	if (beforeProfiles != nullptr)
		for (auto item = beforeProfiles->MemberBegin(); item != beforeProfiles->MemberEnd(); ++item)
			if (!edited["profiles"].HasMember(item->name))
			{
				profileOverrides.RemoveMember(item->name);
				if (defaults != nullptr && defaults->HasMember(item->name))
				{
					rapidjson::Value disabled(true);
					layers::Put(hidden, item->name.GetString(), disabled, allocator);
				}
				else hidden.RemoveMember(item->name);
			}
	for (auto item = edited["profiles"].MemberBegin(); item != edited["profiles"].MemberEnd(); ++item)
	{
		const char* id = item->name.GetString();
		hidden.RemoveMember(id);
		const auto* base = ProfileDefaults(defaults, id);
		const auto* before = beforeProfiles ? layers::Member(*beforeProfiles, id) : nullptr;
		rapidjson::Value patch;
		if (const auto* existing = layers::Member(profileOverrides, id)) patch.CopyFrom(*existing, allocator);
		else patch.SetObject();
		layers::ApplyEdits(base, before, item->value, patch, allocator);
		if (patch.IsObject() && patch.ObjectEmpty() && defaults != nullptr && defaults->HasMember(id)) profileOverrides.RemoveMember(id);
		else layers::Put(profileOverrides, id, patch, allocator);
	}
	const bool emptyProfiles = profileOverrides.ObjectEmpty();
	const bool emptyHidden = hidden.ObjectEmpty();
	if (emptyProfiles) candidate.RemoveMember("profiles");
	if (emptyHidden) candidate.RemoveMember("hidden_profiles");
	if (const auto* metadata = layers::Member(edited, "metadata"))
	{
		rapidjson::Value patch;
		if (const auto* saved = layers::Member(candidate, "metadata")) patch.CopyFrom(*saved, allocator);
		else patch.SetObject();
		layers::ApplyEdits(layers::Member(layered_defaults, "metadata"), layers::Member(previous, "metadata"), *metadata, patch, allocator);
		if (patch.IsObject() && patch.ObjectEmpty()) candidate.RemoveMember("metadata");
		else layers::Put(candidate, "metadata", patch, allocator);
	}
	if (userSections != nullptr)
	{
		if (!userSections->IsObject()) { error = "User configuration sections must be an object."; return false; }
		for (auto section = userSections->MemberBegin(); section != userSections->MemberEnd(); ++section)
		{
			const std::string key = section->name.GetString();
			if (key == "profiles" || key == "metadata" || key == "hidden_profiles" || key == "schema_version")
			{ error = "Profile-owned roots cannot be submitted as independent sections."; return false; }
			if (section->value.IsNull()) candidate.RemoveMember(section->name);
			else layers::Put(candidate, key.c_str(), section->value, allocator);
		}
	}
	TrimImplicitProfileFields(candidate, layered_defaults);
	return commitLayeredOverrides(candidate, preferenceOnlyRevisions.count(expectedRevision) ? config_revision : expectedRevision, error, recovery);
}

const rapidjson::Value* CConfig::getUserConfigSection(const char* key) const
{
	return layered_config && key != nullptr ? layers::Member(layered_overrides, key) : nullptr;
}

const rapidjson::Value* CConfig::getEffectiveConfigSection(const char* key) const
{
	return layered_config && key != nullptr ? layers::Member(layered_effective, key) : nullptr;
}

const rapidjson::Value* CConfig::getDefaultConfigSection(const char* key) const
{
	return layered_config && key != nullptr ? layers::Member(layered_defaults, key) : nullptr;
}

bool CConfig::saveUserConfigSection(const char* key, const rapidjson::Value* value,
	const std::string& expectedRevision, std::string& error)
{
	VsmrProcessSync::PathMutex processLock(config_path);
	if (!processLock) { error = "Configuration is busy in another EuroScope instance."; return false; }
	std::lock_guard<std::mutex> lock(ConfigSaveMutex());
	if (!layered_config || key == nullptr || *key == '\0') { error = "Layered configuration is unavailable."; return false; }
	rapidjson::Document candidate;
	candidate.CopyFrom(layered_overrides, candidate.GetAllocator());
	if (value != nullptr) layers::Put(candidate, key, *value, candidate.GetAllocator());
	else candidate.RemoveMember(key);
	return commitLayeredOverrides(candidate, expectedRevision, error);
}

// Atomic non-profile writes must not manufacture a new active-profile choice.
bool CConfig::saveUserConfigSections(const rapidjson::Value& sections,
	const std::string& expectedRevision, std::string& error)
{
	VsmrProcessSync::PathMutex processLock(config_path);
	if (!processLock) { error = "Configuration is busy in another EuroScope instance."; return false; }
	std::lock_guard<std::mutex> lock(ConfigSaveMutex());
	if (!layered_config || !sections.IsObject()) { error = "Layered configuration sections are unavailable."; return false; }
	rapidjson::Document candidate;
	candidate.CopyFrom(layered_overrides, candidate.GetAllocator());
	for (auto it = sections.MemberBegin(); it != sections.MemberEnd(); ++it)
	{
		const std::string key = it->name.GetString();
		if (key.empty() || key == "profiles" || key == "metadata" || key == "hidden_profiles" || key == "schema_version")
		{ error = "Global appearance cannot replace profile-owned roots."; return false; }
		if (it->value.IsNull()) candidate.RemoveMember(key.c_str());
		else layers::Put(candidate, key.c_str(), it->value, candidate.GetAllocator());
	}
	return commitLayeredOverrides(candidate, expectedRevision, error);
}

namespace VsmrSettingsTransfer
{
	namespace
	{
		constexpr const char* Sections[] = {"profiles", "hidden_profiles", "metadata", "airports", "aviso",
			"aviso_display_defaults", "aviso_airport_palette_defaults", "runway_group_visibility", "pdc"};

		bool ValidNames(const rapidjson::Value& value)
		{
			if (value.IsArray())
				for (const auto& item : value.GetArray()) if (!ValidNames(item)) return false;
			if (value.IsObject())
			{
				std::unordered_set<std::string> seen;
				for (const auto& field : value.GetObject())
				{
					const std::string name(field.name.GetString(), field.name.GetStringLength());
					if (name.find('\0') != std::string::npos || name == "__proto__" || name == "prototype" ||
						name == "constructor" || !seen.insert(name).second || !ValidNames(field.value)) return false;
				}
			}
			return !value.IsString() || std::strlen(value.GetString()) == value.GetStringLength();
		}

		bool ValidPatch(const rapidjson::Value& patch)
		{
			for (const auto& field : patch.GetObject())
			{
				const std::string key = field.name.GetString();
				// Earlier versions stored individual visual values alongside
				// the keyed collections. Preserve these opaque legacy values.
				if (key != "groups" && key != "features" && key != "document") continue;
				if (!field.value.IsObject()) return false;
				if (key == "document")
				{
					for (const auto* name : {"metadata", "styles"})
						if (field.value.HasMember(name) && !field.value[name].IsObject()) return false;
					continue;
				}
				for (const auto& entry : field.value.GetObject())
					if (entry.name.GetStringLength() == 0 || !entry.value.IsObject()) return false;
			}
			return true;
		}

		// Deletions are stored separately and applied after map overrides.
		// A reintroduced group (or property) must win over an older deletion
		// on this computer, without reviving unrelated deleted properties.
		void ReconcileRemovals(rapidjson::Value& local, const rapidjson::Value& incoming)
		{
			auto* maps = layers::Member(local, "aviso");
			const auto* edits = layers::Member(incoming, "aviso");
			if (!maps || !edits) return;
			for (const auto& map : edits->GetObject())
			{
				const auto* patch = layers::Member(map.value, "patch");
				auto* record = layers::Member(*maps, map.name.GetString());
				auto* removed = record ? layers::Member(*record, "removed") : nullptr;
				if (!patch || !removed || !removed->IsObject()) continue;
				for (auto it = removed->MemberBegin(); it != removed->MemberEnd(); )
				{
					const rapidjson::Pointer path(it->name.GetString(), it->name.GetStringLength());
					if (path.IsValid() && path.Get(*patch)) it = removed->EraseMember(it);
					else ++it;
				}
				if (removed->ObjectEmpty()) record->RemoveMember("removed");
			}
		}

		bool CheckSections(rapidjson::Document& settings, std::string& error)
		{
			if (!settings.IsObject() || !ValidateLayer(settings, false, error) || !ValidNames(settings))
			{ error = "Invalid settings, duplicate names or unsupported types."; return false; }
			for (const auto& field : settings.GetObject())
			{
				const std::string key = field.name.GetString();
				if (std::find(std::begin(Sections), std::end(Sections), key) == std::end(Sections) ||
					!field.value.IsObject())
				{ error = "Unsupported settings section."; return false; }
			}
			if (settings.HasMember("pdc"))
			{
				rapidjson::Value pdc(rapidjson::kObjectType);
				if (const auto* stations = layers::Member(settings["pdc"], "tsat_prefill_airports"))
					layers::Put(pdc, "tsat_prefill_airports", *stations, settings.GetAllocator());
				if (pdc.ObjectEmpty()) settings.RemoveMember("pdc");
				else settings["pdc"].Swap(pdc);
			}
			if (settings.HasMember("aviso_display_defaults") &&
				!VsmrAvisoOverrides::ValidateAppearance(settings["aviso_display_defaults"], error)) return false;
			if (settings.HasMember("aviso_airport_palette_defaults"))
				for (const auto& entry : settings["aviso_airport_palette_defaults"].GetObject())
				{
					const std::string code = entry.name.GetString();
					if (code.size() != 4 || code.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") != std::string::npos ||
						(entry.value != "light" && entry.value != "dark" && entry.value != "real"))
					{ error = "Invalid airport palette default."; return false; }
				}
			for (const char* section : {"airports", "aviso"})
			{
				if (!settings.HasMember(section)) continue;
				auto& airports = settings[section];
				for (auto it = airports.MemberBegin(); it != airports.MemberEnd(); )
				{
					const std::string airport = it->name.GetString();
					auto& record = it->value;
					if (airport.size() != 4 || airport.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") != std::string::npos ||
						!record.IsObject())
					{ error = "Invalid airport preference."; return false; }
					for (const char* key : {"custom_file", "baseline_sha256"}) record.RemoveMember(key);
					if (record.ObjectEmpty()) { it = airports.EraseMember(it); continue; }
					if (record.HasMember("palette"))
					{
						const std::string name = ReadStringMember(record, "palette");
						if (name != "dark" && name != "real" && name != "light")
						{ error = "Invalid airport palette."; return false; }
					}
					if (record.HasMember("profile") && !record["profile"].IsString())
					{ error = "Invalid airport profile."; return false; }
					for (const char* key : {"groups","patch","removed"})
						if (record.HasMember(key) && !record[key].IsObject())
						{ error = "Invalid AVISO settings."; return false; }
					if (record.HasMember("patch") && !ValidPatch(record["patch"]))
					{ error = "Invalid AVISO patch collections."; return false; }
					if (record.HasMember("groups"))
						for (const auto& group : record["groups"].GetObject())
							if (!group.value.IsBool()) { error = "Group visibility must be boolean."; return false; }
					if (record.HasMember("removed"))
						for (const auto& item : record["removed"].GetObject())
						{
							const std::string key = item.name.GetString();
							if (!item.value.IsTrue() || !rapidjson::Pointer(key.c_str(), key.size()).IsValid() ||
								(key.rfind("/features/", 0) && key.rfind("/document/", 0) && key.rfind("/groups/", 0)))
							{ error = "Invalid AVISO removal."; return false; }
						}
					++it;
				}
				if (airports.ObjectEmpty()) settings.RemoveMember(section);
			}
			return true;
		}
	}

	bool Export(const CConfig& source, rapidjson::Document& output, std::string& error)
	{
		if (!source.hasManagedSettings() || !source.isConfigHealthy() ||
			source.getPersistedConfigRevision() != source.getConfigRevision())
		{ error = "Reload the managed settings before exporting."; return false; }
		rapidjson::Document settings(rapidjson::kObjectType);
		for (const char* key : Sections)
			if (const auto* value = source.getUserConfigSection(key))
				layers::Put(settings, key, *value, settings.GetAllocator());
		if (!CheckSections(settings, error)) return false;
		output.SetObject();
		auto& allocator = output.GetAllocator();
		output.AddMember("format", "vSMR.settings", allocator);
		output.AddMember("schema_version", 1, allocator);
		SetStringMember(output, "version", VsmrPluginVersion, allocator);
		layers::Put(output, "settings", settings, allocator);
		return true;
	}

	bool Write(const std::string& path, const rapidjson::Document& report, std::string& error)
	{
		return PersistObject(path, report, error);
	}

	bool Read(const std::string& path, rapidjson::Document& settings, std::string& error)
	{
		rapidjson::Document file;
		if (!ReadObject(path, file, error) || !ValidateJsonDocumentLimits(file, &error) || !ValidNames(file))
		{ error = "Select a valid vSMR settings export or a personal config.json."; return false; }
		if (file.HasMember("format"))
		{
			if (ReadStringMember(file, "format") != "vSMR.settings" || !file.HasMember("schema_version") ||
				!file["schema_version"].IsInt() || file["schema_version"].GetInt() != 1 || !file.HasMember("settings"))
			{ error = "Unsupported settings file format or version."; return false; }
			settings.CopyFrom(file["settings"], settings.GetAllocator());
		}
		else settings.Swap(file);
		return CheckSections(settings, error);
	}
}

bool CConfig::transferSettings(const rapidjson::Value& settings, const std::string& expectedRevision,
	bool commit, std::string& error)
{
	error.clear();
	if (!hasManagedSettings() || !config_healthy || expectedRevision.empty())
	{ error = "Select healthy managed settings before importing."; return false; }
	VsmrProcessSync::PathMutex processLock(config_path);
	if (!processLock) { error = "Settings are busy in another EuroScope session."; return false; }
	std::lock_guard<std::mutex> lock(ConfigSaveMutex());
	if (expectedRevision != config_revision || FileRevision(config_path) != expectedRevision ||
		FileRevision(defaults_path) != defaults_revision)
	{ error = "Settings changed. Reload before importing."; return false; }
	rapidjson::Document incoming, candidate;
	incoming.CopyFrom(settings, incoming.GetAllocator());
	if (!VsmrSettingsTransfer::CheckSections(incoming, error)) return false;
	candidate.CopyFrom(layered_overrides, candidate.GetAllocator());
	VsmrSettingsTransfer::ReconcileRemovals(candidate, incoming);
	layers::Merge(candidate, incoming, candidate.GetAllocator());
	if (candidate == layered_overrides) { error = "These settings already match your configuration."; return false; }
	if (!commit)
	{
		rapidjson::Document effective, runtime;
		return Compose(layered_defaults, candidate, effective, runtime, error);
	}
	return commitLayeredOverrides(candidate, expectedRevision, error);
}

bool CConfig::hasManagedSettings() const
{
	const auto data = std::filesystem::u8path(defaults_path).parent_path();
	return layered_config && VsmrPortableConfig::Installed(data) &&
		_wcsicmp(VsmrPortableConfig::UserFile(data).c_str(), std::filesystem::u8path(config_path).c_str()) == 0;
}

std::vector<std::pair<std::string, std::string>> CConfig::configSnapshots() const
{
	std::vector<std::pair<std::string, std::string>> result;
	if (!hasManagedSettings() || !layered_defaults.IsObject() || config_revision == "missing") return result;
	const auto user = std::filesystem::u8path(config_path);
	std::string digest;
	if (!VsmrPortableConfig::IsPlain(user.parent_path(), true) || !VsmrPortableConfig::IsPlain(user, false) ||
		!VsmrConfigHistory::Sha256File(user, digest)) return result;
	std::unordered_set<std::string> seen{digest};
	for (const auto& entry : VsmrConfigHistory::History(user.parent_path().parent_path()))
	{
		if (seen.count(entry.hash) || !VsmrConfigHistory::Verified(entry)) continue;
		seen.insert(entry.hash);
		WIN32_FILE_ATTRIBUTE_DATA attributes{};
		FILETIME local{};
		SYSTEMTIME stamp{};
		char date[32]{};
		if (GetFileAttributesExW(entry.path.c_str(), GetFileExInfoStandard, &attributes) &&
			FileTimeToLocalFileTime(&attributes.ftLastWriteTime, &local) && FileTimeToSystemTime(&local, &stamp))
			sprintf_s(date, "%04d-%02d-%02d %02d:%02d:%02d ", stamp.wYear, stamp.wMonth, stamp.wDay,
				stamp.wHour, stamp.wMinute, stamp.wSecond);
		result.emplace_back(entry.path.stem().string(), date + std::string("#") + std::to_string(entry.sequence));
		if (result.size() == 5) break;
	}
	return result;
}

bool CConfig::restoreConfigSnapshot(const std::string& id, const std::string& expectedRevision, std::string& error)
{
	error.clear();
	if (!hasManagedSettings() || expectedRevision.empty() || id.empty())
	{ error = "Only managed settings can be restored. Reload Settings and try again."; return false; }
	VsmrProcessSync::PathMutex processLock(config_path);
	if (!processLock) { error = "Configuration is busy in another EuroScope instance."; return false; }
	std::lock_guard<std::mutex> lock(ConfigSaveMutex());
	const auto user = std::filesystem::u8path(config_path);
	if (!layered_defaults.IsObject() || expectedRevision == "missing" || config_revision != expectedRevision ||
		!VsmrPortableConfig::IsPlain(user.parent_path(), true) || !VsmrPortableConfig::IsPlain(user, false) ||
		FileRevision(config_path) != expectedRevision || FileRevision(defaults_path) != defaults_revision)
	{ error = "Settings changed or are unavailable. Reload before restoring."; return false; }
	const auto root = user.parent_path().parent_path();
	// The message contains an opaque identifier, never a path. Only read an
	// independently enumerated, integrity-checked backup of this installation.
	for (const auto& entry : VsmrConfigHistory::History(root))
	{
		if (entry.path.stem().string() != id) continue;
		rapidjson::Document candidate;
		if (!VsmrConfigHistory::Verified(entry) || !ReadObject(entry.path.u8string(), candidate, error) ||
			!ValidateLayer(candidate, false, error) || !VsmrConfigHistory::Verified(entry)) break;
		// A restore must never roll back migration flags. The in-memory layer
		// may be stale or missing after a parse error, so read the state file.
		const auto state = VsmrPortableConfig::StateFile(std::filesystem::u8path(defaults_path).parent_path());
		rapidjson::Document flags(rapidjson::kObjectType);
		if (HasFile(state.u8string()) && (!VsmrPortableConfig::IsPlain(state, false) ||
			!ReadObject(state.u8string(), flags, error) || !ValidateLayer(flags, false, error))) break;
		for (const char* key : { "schema_version", "_migration" })
		{
			candidate.RemoveMember(key);
			if (const auto* current = layers::Member(flags, key))
				layers::Put(candidate, key, *current, candidate.GetAllocator());
		}
		if (!config_healthy)
		{
			// Only an explicit recovery may replace unreadable JSON. Preserve its
			// exact bytes separately so automatic recovery never selects it.
			const auto damaged = entry.path.parent_path() / ("damaged-" + expectedRevision + ".json");
			if ((!::CopyFileW(user.c_str(), damaged.c_str(), TRUE) && GetLastError() != ERROR_FILE_EXISTS) ||
				!VsmrPortableConfig::IsPlain(damaged, false) || FileRevision(damaged.u8string()) != expectedRevision)
			{ error = "Cannot preserve the damaged settings. No changes were written."; return false; }
		}
		return commitLayeredOverrides(candidate, expectedRevision, error, !config_healthy);
	}
	error = "The selected backup is missing or invalid. Your settings were not changed.";
	return false;
}

bool CConfig::resetProfileOverrides(const std::string& expectedRevision, std::string& error)
{
	VsmrProcessSync::PathMutex processLock(config_path);
	if (!processLock) { error = "Configuration is busy in another EuroScope instance."; return false; }
	std::lock_guard<std::mutex> lock(ConfigSaveMutex());
	if (!layered_config || !config_healthy) { error = "Layered configuration is unavailable; use explicit recovery."; return false; }
	rapidjson::Document candidate;
	candidate.CopyFrom(layered_overrides, candidate.GetAllocator());
	for (const char* key : { "profiles", "metadata", "hidden_profiles" }) candidate.RemoveMember(key);
	return commitLayeredOverrides(candidate, expectedRevision, error);
}

bool CConfig::resetUserOverride(const std::vector<std::string>& path,
	const std::string& expectedRevision, std::string& error)
{
	VsmrProcessSync::PathMutex processLock(config_path);
	if (!processLock) { error = "Configuration is busy in another EuroScope instance."; return false; }
	std::lock_guard<std::mutex> lock(ConfigSaveMutex());
	if (!layered_config || path.empty() || path.front() == "_migration" || path.front() == "schema_version")
	{ error = "The requested override cannot be reset."; return false; }
	rapidjson::Document candidate;
	candidate.CopyFrom(layered_overrides, candidate.GetAllocator());
	std::function<void(rapidjson::Value&, size_t)> remove = [&](rapidjson::Value& parent, size_t index) {
		if (!parent.IsObject()) return;
		rapidjson::Value* child = layers::Member(parent, path[index].c_str());
		if (child == nullptr) return;
		if (index + 1 == path.size()) parent.RemoveMember(path[index].c_str());
		else
		{
			remove(*child, index + 1);
			if (child->IsObject() && child->ObjectEmpty()) parent.RemoveMember(path[index].c_str());
		}
	};
	remove(candidate, 0);
	return commitLayeredOverrides(candidate, expectedRevision, error);
}

void CConfig::acknowledgeRuntimeNormalization()
{
	if (!layered_config || !document.IsArray()) return;
	// Normalize only the matching profile in the saved comparison snapshot. An
	// unrelated unsaved edit in another profile must never be acknowledged here.
	const auto& active = getActiveProfile();
	const std::string id = ReadStringMember(active, ProfileIdKey);
	if (id.empty() || !layered_runtime_snapshot.IsArray()) return;
	for (auto& profile : layered_runtime_snapshot.GetArray())
		if (ReadStringMember(profile, ProfileIdKey) == id)
		{
			profile.CopyFrom(active, layered_runtime_snapshot.GetAllocator());
			break;
		}
}

bool CConfig::getDefaultProfiles(rapidjson::Document& output, std::string& error) const
{
	if (!layered_config) { error = "Layered configuration is unavailable."; return false; }
	rapidjson::Document empty;
	empty.SetObject();
	rapidjson::Document effective;
	return Compose(layered_defaults, empty, effective, output, error);
}

bool CConfig::readRuntimeConfigForTransaction(rapidjson::Document& output, std::string& revision, std::string& error)
{
	std::string bytes;
	if (!layered_config)
	{
		if (!ReadFileContents(config_path, bytes, &error) || !ParseSizeBoundedArray(bytes, output, &error)) return false;
		revision = ContentRevision(bytes);
		return true;
	}
	if (FileRevision(defaults_path) != defaults_revision)
	{ error = "Defaults changed; reload configuration first."; return false; }
	rapidjson::Document overrides;
	rapidjson::Document effective;
	if (!ReadSettings(config_path, defaults_path, overrides, error, &revision) || !Compose(layered_defaults, overrides, effective, output, error)) return false;
	return true;
}

bool CConfig::persistRuntimeConfigTransaction(const rapidjson::Document& output,
	const std::string& expectedRevision, std::string& error, std::string* writtenRevision)
{
	if (!layered_config)
	{
		const bool saved = PersistConfigDocument(config_path, output);
		if (saved && writtenRevision != nullptr) *writtenRevision = FileRevision(config_path);
		return saved;
	}
	const std::string savedRevision = config_revision;
	rapidjson::Document savedRuntime;
	rapidjson::Document savedSnapshot;
	rapidjson::Document savedOverrides;
	rapidjson::Document latestOverrides;
	rapidjson::Document latestEffective;
	rapidjson::Document latestRuntime;
	if (!ReadSettings(config_path, defaults_path, latestOverrides, error) ||
		!Compose(layered_defaults, latestOverrides, latestEffective, latestRuntime, error) ||
		FileRevision(config_path) != expectedRevision) return false;
	savedRuntime.CopyFrom(document, savedRuntime.GetAllocator());
	savedSnapshot.CopyFrom(layered_runtime_snapshot, savedSnapshot.GetAllocator());
	savedOverrides.CopyFrom(layered_overrides, savedOverrides.GetAllocator());
	layered_overrides.CopyFrom(latestOverrides, layered_overrides.GetAllocator());
	layered_runtime_snapshot.CopyFrom(latestRuntime, layered_runtime_snapshot.GetAllocator());
	document.CopyFrom(output, document.GetAllocator());
	const bool saved = saveLayeredConfig({}, expectedRevision, error, false, nullptr, false);
	if (saved && writtenRevision != nullptr) *writtenRevision = config_revision;
	document.CopyFrom(savedRuntime, document.GetAllocator());
	layered_runtime_snapshot.CopyFrom(savedSnapshot, layered_runtime_snapshot.GetAllocator());
	config_revision = savedRevision;
	if (!saved) layered_overrides.CopyFrom(savedOverrides, layered_overrides.GetAllocator());
	return saved;
}

void CConfig::refreshLayeredSnapshotsAfterPresetTransaction(const rapidjson::Document& authoritative,
	const std::string& revision)
{
	if (!layered_config) return;
	std::string error;
	rapidjson::Document saved;
	std::string actualRevision;
	if (!ReadSettings(config_path, defaults_path, saved, error, &actualRevision) || actualRevision != revision) return;
	layered_overrides.CopyFrom(saved, layered_overrides.GetAllocator());
	layered_effective.CopyFrom(layered_defaults, layered_effective.GetAllocator());
	layers::Merge(layered_effective, saved, layered_effective.GetAllocator());
	MergeLatestAvisoPresetRoots(layered_runtime_snapshot, authoritative, {});
	config_revision = revision;
	preferenceOnlyRevisions.clear();
}
