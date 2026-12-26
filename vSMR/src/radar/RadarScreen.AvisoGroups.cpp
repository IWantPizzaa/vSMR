#include "platform/windows/PrecompiledHeader.hpp"
#include "aviso/AvisoDocumentModel.hpp"
#include "aviso/AvisoPreferenceSync.hpp"
#include "aviso/AvisoFeatureMetadata.hpp"
#include "aviso/AvisoRunwayVisibility.hpp"
#include "aviso/AvisoSharedConfig.hpp"
#include "aviso/AvisoPaletteGeometry.hpp"
#include "insets/InsetWindow.hpp"
#include "radar/RadarScreen.hpp"
#include "radar/RadarScreen.Registry.hpp"
#include "control_center/ControlCenterDialog.hpp"

#include <cctype>
#include <unordered_map>
#include <unordered_set>

using VsmrAvisoFeatureMetadata::ReadFeatureIdentity;
using VsmrAvisoFeatureMetadata::TrimAirportCode;
using VsmrAvisoFeatureMetadata::TryReadGroupIds;

namespace
{
	bool IsAircraftRestrictionProfile(const std::string& id)
	{
		return id == "wb-a380" || id == "wb-b748" || id == "wb-b744";
	}

}

std::vector<CSMRRadar::AvisoGroup> CSMRRadar::GetAvisoGroups(bool includeOtherPalettes) const
{
	std::lock_guard<std::mutex> guard(AvisoGroupMutex);
	std::vector<AvisoGroup> groups;
	for (const auto& group : AvisoRuntimeGroups)
		if (includeOtherPalettes || VsmrAviso::GeometryVisible(group.geometryPalettes, AvisoColorPalette))
			groups.push_back(group);
	return groups;
}

void CSMRRadar::ReportUnsavedPreference(const char* setting, const std::string& reason)
{
	const std::string message = std::string(setting) + " for " + getActiveAirport() +
		" was applied to this view but could not be saved to your preferences. " + reason;
	Logger::info(message);
	if (auto* plugin = GetPlugIn())
		plugin->DisplayUserMessage("vSMR", "Settings not saved", message.c_str(), true, true, false, false, false);
}

bool CSMRRadar::ReloadProxyConfig(bool reloadProfiles)
{
	if (!CurrentConfig || IsShutdownRequested()) return false;
	const auto airport = getActiveAirport();
	const auto beforePalette = CurrentConfig->airportChoice(airport, "palette");
	const auto beforeProfile = CurrentConfig->airportChoice(airport, "profile");
	const auto groups = GetAvisoGroups(true);
	std::map<std::string, std::map<std::string, std::string>> previous;
	if (reloadProfiles && CurrentConfig->isLayeredConfig())
	{
		for (const auto& [icao, memory] : RunwayVisibilityByAirport)
			for (const auto& [id, value] : memory.savedVisibility)
				previous[icao][id] = CurrentConfig->airportChoice(icao, "groups", id);
		for (const auto& group : groups)
			previous[airport][group.id] = CurrentConfig->airportChoice(airport, "groups", group.id);
	}
	if (reloadProfiles && !ReloadConfig(false)) return false;
	if (!ActiveAirportChosen) return true;

	std::vector<std::pair<std::string, bool>> changes;
	for (const auto& [icao, choices] : previous)
	{
		auto& memory = RunwayVisibilityByAirport[icao];
		for (const auto& [id, old] : choices)
		{
			const auto incoming = CurrentConfig->airportChoice(icao, "groups", id);
			const auto action = VsmrAviso::MergeSavedGroup(memory, id, old, incoming);
			if (icao != airport || action == VsmrAviso::GroupSync::Keep) continue;
			if (action == VsmrAviso::GroupSync::ReloadDefault)
				AvisoGeoJsonLoadAttempted = false;
			else if (std::any_of(groups.begin(), groups.end(), [&](const auto& group) { return group.id == id; }))
				changes.emplace_back(id, action == VsmrAviso::GroupSync::Show);
		}
	}
	if (!changes.empty()) SetAvisoGroupVisibilities(changes, false);

	const auto profile = CurrentConfig->airportChoice(airport, "profile");
	if (!profile.empty() && profile != beforeProfile && UnsavedProfileAirport != airport)
		LoadProfile(profile, false, false);
	const auto global = GetGlobalAvisoPalette();
	if (VsmrAviso::RefreshPalette(UnsavedPaletteAirport == airport, beforePalette,
		CurrentConfig->airportChoice(airport, "palette"), AvisoAppliedPaletteGeneration, global.second))
	{
		AvisoPaletteByAirport.clear();
		RestoreAirportPalette(true);
	}
	AvisoAppliedPaletteGeneration = global.second;
	RequestRefresh();
	if (VsmrControlCenterDialog) VsmrControlCenterDialog->SyncFromRadar("runtime");
	return true;
}

void CSMRRadar::ResetAirportPreferenceCache()
{
	RunwayVisibilityByAirport.clear();
	AvisoPaletteByAirport.clear();
	UnsavedPaletteAirport.clear();
	UnsavedProfileAirport.clear();
	// Restore is explicit. Bypass the polling interval before reading the
	// global palette and generation, even if the backup predates Apply to all.
	GetAvisoOverridesRevision(true);
	if (!CurrentConfig || !ActiveAirportChosen) return;
	const auto airport = getActiveAirport();
	const auto profile = CurrentConfig->airportChoice(airport, "profile");
	if (!profile.empty())
	{
		LoadProfile(profile, false, false);
		SaveActiveProfileToAsr();
	}
	const auto choice = CurrentConfig->airportChoice(airport, "palette");
	const auto global = GetGlobalAvisoPalette();
	AvisoAppliedPaletteGeneration = global.second;
	const auto palette = choice.empty() ? global.first : choice;
	if (!SetAvisoColorPalette(palette, false)) SetAvisoColorPalette("light", false);
	AvisoGeoJsonLoadAttempted = false;
}

void CSMRRadar::SaveAvisoGroupChoices()
{
	const auto airport = getActiveAirport();
	auto* plugin = GetPlugIn();
	if (!plugin || airport.size() != 4 || !ActiveAirportChosen) return;
	std::map<std::string, bool> changed;
	auto& choices = RunwayVisibilityByAirport[airport];
	VsmrAviso::SaveGroupSettings(choices, [&](const std::string& id, bool visible) {
		changed.emplace(id, visible);
	});
	if (changed.empty()) return;
	std::string error;
	if (CurrentConfig && CurrentConfig->isLayeredConfig())
	{
		if (!CurrentConfig->saveAirportChoices(airport, {}, false, changed, error))
		{
			for (const auto& entry : changed) choices.savedVisibility.erase(entry.first);
			ReportUnsavedPreference("AVISO groups", error);
			return;
		}
	}
	else
	{
		for (const auto& [id, visible] : changed)
			plugin->SaveDataToSettings(VsmrAviso::GroupSettingKey(airport, id).c_str(),
				("AVISO " + airport + " " + id).c_str(), visible ? "1" : "0");
	}
	// The file save advances every CConfig, but each radar has its own
	// visibility cache. Propagate only manual choices in the same scope.
	for (auto* radar : RadarScreensOpened)
	{
		if (!radar || radar == this || radar->IsShutdownRequested() || !radar->CurrentConfig ||
			!CurrentConfig || !radar->CurrentConfig->sharesConfigFileWith(*CurrentConfig)) continue;
		auto& other = radar->RunwayVisibilityByAirport[airport];
		const bool active = radar->getActiveAirport() == airport;
		const auto groups = active ? radar->GetAvisoGroups(true) : std::vector<AvisoGroup>{};
		std::vector<std::pair<std::string, bool>> visibleNow;
		for (const auto& [id, visible] : changed)
		{
			if (other.inputs.count(id)) continue;
			other.savedVisibility[id] = other.manualVisibility[id] = visible;
			if (std::any_of(groups.begin(), groups.end(), [&](const auto& group) { return group.id == id; }))
				visibleNow.emplace_back(id, visible);
		}
		if (!visibleNow.empty() && radar->SetAvisoGroupVisibilities(visibleNow, false) &&
			radar->VsmrControlCenterDialog)
			radar->VsmrControlCenterDialog->SyncFromRadar("group");
	}
}

std::shared_ptr<const std::unordered_map<std::string, bool>> CSMRRadar::GetAvisoGroupVisibilitySnapshot(
	unsigned long long* outGeneration) const
{
	std::lock_guard<std::mutex> guard(AvisoGroupMutex);
	if (outGeneration != nullptr)
		*outGeneration = AvisoGroupGeneration.load(std::memory_order_relaxed);
	return AvisoGroupVisibilitySnapshot;
}

bool CSMRRadar::GetAvisoRenderSnapshots(
	std::shared_ptr<const std::vector<AvisoFeature>>& outFeatures,
	std::shared_ptr<const std::vector<AvisoLabel>>& outLabels,
	std::shared_ptr<const std::unordered_map<std::string, bool>>& outGroupVisibility,
	unsigned long long& outGeneration,
	std::shared_ptr<const VsmrAviso::AvisoRenderScene>* outScene) const
{
	std::lock_guard<std::mutex> guard(AvisoGroupMutex);
	outFeatures = AvisoGeoJsonFeatureSnapshot;
	outLabels = AvisoGeoJsonLabelSnapshot;
	if (outScene != nullptr)
		*outScene = AvisoRenderSceneSnapshot;
	outGroupVisibility = AvisoGroupVisibilitySnapshot;
	outGeneration = AvisoGroupGeneration.load(std::memory_order_relaxed);
	return outFeatures != nullptr && outLabels != nullptr &&
		outGroupVisibility != nullptr;
}


bool CSMRRadar::ApplyAvisoGroupMembershipSnapshot(
	const rapidjson::Value& aviso,
	std::string* outError)
{
	auto fail = [&](const std::string& message) -> bool
	{
		if (outError != nullptr)
			*outError = message;
		return false;
	};
	if (outError != nullptr)
		outError->clear();

	if (!aviso.IsObject() ||
		!aviso.HasMember("features") ||
		!aviso["features"].IsArray())
	{
		return fail("Staged AVISO state must contain a features array.");
	}

	std::shared_ptr<const std::vector<AvisoFeature>> baseFeatures;
	std::shared_ptr<const std::vector<AvisoLabel>> baseLabels;
	size_t sourceFeatureCount = 0;
	unsigned long long baseGeneration = 0;
	{
		std::lock_guard<std::mutex> guard(AvisoGroupMutex);
		baseFeatures = AvisoGeoJsonFeatureSnapshot;
		baseLabels = AvisoGeoJsonLabelSnapshot;
		sourceFeatureCount = AvisoGeoJsonSourceFeatureCount;
		baseGeneration = AvisoGroupGeneration.load(std::memory_order_relaxed);
	}
	if (baseFeatures == nullptr || baseLabels == nullptr)
		return fail("No loaded AVISO renderer snapshot is available.");

	const rapidjson::Value& stagedFeatures = aviso["features"];
	const size_t stagedFeatureCount = static_cast<size_t>(stagedFeatures.Size());
	std::vector<std::vector<std::string>> memberships(stagedFeatureCount);
	std::vector<std::string> featureIds(stagedFeatureCount);
	std::unordered_map<std::string, size_t> stagedIndexById;
	stagedIndexById.reserve(stagedFeatureCount);
	for (rapidjson::SizeType index = 0; index < stagedFeatures.Size(); ++index)
	{
		const rapidjson::Value& feature = stagedFeatures[index];
		if (!feature.IsObject() ||
			!feature.HasMember("properties") ||
			!feature["properties"].IsObject())
		{
			return fail(
				"Staged AVISO feature " + std::to_string(index + 1) +
				" must contain a properties object.");
		}

		if (!TryReadGroupIds(
			&feature["properties"],
			memberships[static_cast<size_t>(index)]))
		{
			return fail(
				"Staged AVISO feature " + std::to_string(index + 1) +
				" has an invalid group membership value.");
		}
		const size_t featureIndex = static_cast<size_t>(index);
		featureIds[featureIndex] = ReadFeatureIdentity(feature);
		if (!featureIds[featureIndex].empty() &&
			!stagedIndexById.emplace(featureIds[featureIndex], featureIndex).second)
		{
			return fail(
				"Staged AVISO feature ids must be unique when applying group membership.");
		}
	}

	auto featureSnapshot = std::make_shared<std::vector<AvisoFeature>>(*baseFeatures);
	auto labelSnapshot = std::make_shared<std::vector<AvisoLabel>>(*baseLabels);
	auto applyMembership = [&](auto& item) -> bool
	{
		if (item.sourceFeatureIndex < 0 ||
			static_cast<size_t>(item.sourceFeatureIndex) >= sourceFeatureCount)
		{
			return false;
		}

		size_t stagedIndex = 0;
		bool matched = false;
		if (!item.sourceFeatureId.empty())
		{
			const auto found = stagedIndexById.find(item.sourceFeatureId);
			if (found != stagedIndexById.end())
			{
				stagedIndex = found->second;
				matched = true;
			}
		}
		else
		{
			const size_t sourceIndex = static_cast<size_t>(item.sourceFeatureIndex);
			if (sourceIndex < stagedFeatureCount &&
				featureIds[sourceIndex].empty())
			{
				stagedIndex = sourceIndex;
				matched = true;
			}
		}

		// Geometry additions/deletions remain staged until Save. Leave any
		// loaded item without a safe staged identity match unchanged.
		if (matched)
			item.groupIds = memberships[stagedIndex];
		return true;
	};
	for (AvisoFeature& feature : *featureSnapshot)
	{
		if (!applyMembership(feature))
			return fail("Staged AVISO feature identities do not match the loaded renderer.");
	}
	for (AvisoLabel& label : *labelSnapshot)
	{
		if (!applyMembership(label))
			return fail("Staged AVISO feature identities do not match the loaded renderer.");
	}

	{
		std::lock_guard<std::mutex> guard(AvisoGroupMutex);
		if (AvisoGroupGeneration.load(std::memory_order_relaxed) != baseGeneration ||
			AvisoGeoJsonFeatureSnapshot != baseFeatures ||
			AvisoGeoJsonLabelSnapshot != baseLabels ||
			AvisoGeoJsonSourceFeatureCount != sourceFeatureCount)
		{
			return fail("AVISO renderer state changed while applying staged membership.");
		}

		AvisoGeoJsonFeatureSnapshot = featureSnapshot;
		AvisoGeoJsonLabelSnapshot = labelSnapshot;
		AvisoGroupGeneration.fetch_add(1, std::memory_order_relaxed);
	}

	InvalidateAvisoGroupRendering();
	return true;
}

void CSMRRadar::InvalidateAvisoGroupRendering()
{
	// Changed groups rebuild the exact native view on the next frame.
	ClearAvisoGeoJsonRasterCache();

	for (auto& appWindow : appWindows)
	{
		if (appWindow.second != nullptr && appWindow.second->IsAvisoViewport())
			appWindow.second->InvalidateAvisoViewportRendering();
	}

	try
	{
		RequestRefresh();
	}
	catch (...)
	{
	}
}

std::string CSMRRadar::GetAvisoColorPalette() const
{
	return AvisoColorPalette;
}

std::pair<std::string, std::string> CSMRRadar::GetGlobalAvisoPalette() const
{
	const auto config = VsmrAvisoSharedConfig::Read(fs::u8path(DataPath));
	const auto* appearance = config.document ? VsmrAviso::RuleMember(*config.document, "aviso_display_defaults") : nullptr;
	const auto* palette = appearance ? VsmrAviso::RuleMember(*appearance, "palette") : nullptr;
	const auto* airportPalettes = config.document ? VsmrAviso::RuleMember(*config.document, "aviso_airport_palette_defaults") : nullptr;
	const auto* airportPalette = airportPalettes && airportPalettes->IsObject()
		? VsmrAviso::RuleMember(*airportPalettes, getActiveAirport().c_str()) : nullptr;
	const auto* generation = appearance ? VsmrAviso::RuleMember(*appearance, "generation") : nullptr;
	// Built-in airport exceptions apply until the user applies a global palette.
	const bool applied = generation && generation->IsString() && generation->GetStringLength() != 0;
	return { !applied && airportPalette && airportPalette->IsString() ? airportPalette->GetString()
		: palette && palette->IsString() ? palette->GetString() : "",
		generation && generation->IsString() ? generation->GetString() : "" };
}

std::vector<std::string> CSMRRadar::GetAvailableAvisoColorPalettes(const std::string& airport) const
{
	const std::string path = ResolveAvisoGeoJsonPathForAirport(airport);
	std::string error;
	const auto source = GetAvisoDefaultSource(path, error);
	if (source.empty()) return {};
	const auto revision = GetAvisoOverridesRevision();
	std::error_code ec;
	const auto stamp = fs::last_write_time(fs::u8path(source), ec);
	// Legacy baselines can change independently of the selected source.
	const bool cacheable = !ec && path == source;
	if (cacheable)
		if (const auto* cached = AvisoPalettes.Find(path, revision, stamp)) return *cached;
	AvisoDocumentModel model;
	if (!model.LoadFromFile(source, error) || !ApplyAvisoUserOverrides(path, model.MutableDocument(), error))
		return {};
	const auto palettes = VsmrAviso::DeclaredPalettes(model.GetDocument());
	if (cacheable) AvisoPalettes.Remember(path, revision, stamp, palettes);
	return palettes;
}

void CSMRRadar::ApplyGlobalAvisoPalette(const std::string& palette)
{
	AvisoPaletteByAirport.clear();
	UnsavedPaletteAirport.clear();
	AvisoAppliedPaletteGeneration = GetGlobalAvisoPalette().second;
	if (!SetAvisoColorPalette(palette, false)) SetAvisoColorPalette("light", false);
	SaveDataToAsr("AvisoColorPalette", "Active airport AVISO color palette", AvisoPreferredColorPalette.c_str());
	SaveDataToAsr("AvisoAppearanceGeneration", "Applied global AVISO appearance", GetGlobalAvisoPalette().second.c_str());
}

bool CSMRRadar::EnsureAvisoColorPaletteAvailable(bool persistToAsr)
{
	return SetAvisoColorPalette(AvisoPreferredColorPalette, persistToAsr);
}

bool CSMRRadar::SetAvisoColorPalette(const std::string& rawPalette, bool persistToAsr)
{
	std::string palette = rawPalette;
	palette.erase(
		palette.begin(),
		std::find_if(
			palette.begin(),
			palette.end(),
			[](unsigned char value) { return !std::isspace(value); }));
	palette.erase(
		std::find_if(
			palette.rbegin(),
			palette.rend(),
			[](unsigned char value) { return !std::isspace(value); }).base(),
		palette.end());
	palette = VsmrAviso::CanonicalPalette(palette);
	// Preserve existing ASR settings while exposing only the canonical names.
	if (palette != "dark" && palette != "light" && palette != "real")
		return false;
	const std::vector<std::string> available = GetAvailableAvisoColorPalettes(getActiveAirport());
	AvisoPreferredColorPalette = palette;
	palette = AvisoDocumentModel::ResolveColorPalette(AvisoPreferredColorPalette, available);

	if (AvisoColorPalette != palette)
	{
		AvisoColorPalette = palette;
		AvisoGroupGeneration.fetch_add(1, std::memory_order_relaxed);
		InvalidateAvisoGroupRendering();
	}

	if (persistToAsr)
	{
		const std::string airport = getActiveAirport();
		if (!airport.empty())
		{
			AvisoPaletteByAirport[airport] = AvisoPreferredColorPalette;
			if (ActiveAirportChosen && CurrentConfig && CurrentConfig->isLayeredConfig())
			{
				std::string error;
				if (!CurrentConfig->saveAirportChoices(airport, AvisoPreferredColorPalette, false, {}, error))
				{
					UnsavedPaletteAirport = airport;
					ReportUnsavedPreference("AVISO palette", error);
				}
				else UnsavedPaletteAirport.clear();
			}
			else if (ActiveAirportChosen && GetPlugIn())
			{
				GetPlugIn()->SaveDataToSettings(("AvisoColorPalette." + airport).c_str(),
					"AVISO airport palette", AvisoPreferredColorPalette.c_str());
				GetPlugIn()->SaveDataToSettings(("AvisoPaletteGeneration." + airport).c_str(),
					"AVISO airport palette generation", GetGlobalAvisoPalette().second.c_str());
			}
			SaveDataToAsr(("AvisoColorPalette." + airport).c_str(),
				"AVISO color palette selected for this airport",
				AvisoPreferredColorPalette.c_str());
		}
		SaveDataToAsr("AvisoAppearanceGeneration", "Applied global AVISO appearance", GetGlobalAvisoPalette().second.c_str());
		SaveDataToAsr(
			"AvisoColorPalette",
			"AVISO dark/light/real color palette",
			AvisoPreferredColorPalette.c_str());
	}
	return true;
}

bool CSMRRadar::ApplyRunwayGroupVisibility(std::vector<AvisoGroup>& groups) const
{
	// Canonical defaults + user overrides are shared even when the controller
	// uses an external legacy profile file. Reads/stat checks are cached.
	const auto config = VsmrAvisoSharedConfig::Read(fs::u8path(DllPath) / "vSMR_Data");
	std::string error = config.error;
	std::string diagnostic;
	bool changed = false;
	if (config.document)
	{
		const auto* airports = VsmrAviso::RuleMember(*config.document, "runway_group_visibility");
		const auto* rules = airports ? VsmrAviso::RuleMember(*airports, getActiveAirport().c_str()) : nullptr;
		changed = VsmrAviso::ApplyRunwayVisibilityRules(rules, AirportRunwayActivity, groups, error, &diagnostic,
			&RunwayVisibilityByAirport[getActiveAirport()]);
	}
	if (!diagnostic.empty()) diagnostic = getActiveAirport() + diagnostic;
	if (!diagnostic.empty() && diagnostic != RunwayVisibilityDiagnostic)
		Logger::info("AVISO runway visibility:" + diagnostic);
	RunwayVisibilityDiagnostic = std::move(diagnostic);
	if (!error.empty() && error != RunwayVisibilityRuleError)
		Logger::info("AVISO runway visibility: " + error);
	RunwayVisibilityRuleError = error;
	return changed;
}

void CSMRRadar::SyncRunwayGroups()
{
	auto groups = GetAvisoGroups(true);
	if (!ApplyRunwayGroupVisibility(groups)) return;
	std::vector<std::pair<std::string, bool>> visibility;
	for (const auto& group : groups) visibility.emplace_back(group.id, group.visible);
	// One generation change for all affected groups, shared by main/inset caches.
	// Runtime only: never rewrite user overrides or EuroScope runway selections.
	SetAvisoGroupVisibilities(visibility, false);
}

bool CSMRRadar::SetAvisoGroupVisibility(const std::string& rawGroupId, bool visible)
{
	const std::string& groupId = rawGroupId;
	if (groupId.empty())
		return false;

	bool changed = false;
	{
		std::lock_guard<std::mutex> guard(AvisoGroupMutex);
		auto found = std::find_if(
			AvisoRuntimeGroups.begin(),
			AvisoRuntimeGroups.end(),
			[&](const AvisoGroup& group) { return group.id == groupId; });
		if (found == AvisoRuntimeGroups.end())
			return false;
		changed = found->visible != visible;
		found->visible = visible;
		auto& memory = RunwayVisibilityByAirport[getActiveAirport()];
		memory.visibility[groupId] = visible;
		memory.manualVisibility[groupId] = visible;
		if (visible && IsAircraftRestrictionProfile(groupId))
			for (AvisoGroup& group : AvisoRuntimeGroups)
				if (group.id != groupId && IsAircraftRestrictionProfile(group.id) && group.visible)
				{
					group.visible = false;
					memory.visibility[group.id] = false;
					memory.manualVisibility[group.id] = false;
					changed = true;
				}
		auto visibility = std::make_shared<std::unordered_map<std::string, bool>>();
		visibility->reserve(AvisoRuntimeGroups.size());
		for (const AvisoGroup& group : AvisoRuntimeGroups)
			(*visibility)[group.id] = group.visible;
		AvisoGroupVisibilitySnapshot = visibility;
		AvisoGroupGeneration.fetch_add(1, std::memory_order_relaxed);
	}

	SaveAvisoGroupChoices();
	if (changed)
		InvalidateAvisoGroupRendering();
	return true;
}
bool CSMRRadar::ToggleAvisoGroupVisibility(const std::string& rawGroupId, bool* outVisible)
{
	const std::string& groupId = rawGroupId;
	if (groupId.empty())
		return false;

	bool nextVisibility = true;
	{
		std::lock_guard<std::mutex> guard(AvisoGroupMutex);
		auto found = std::find_if(
			AvisoRuntimeGroups.begin(),
			AvisoRuntimeGroups.end(),
			[&](const AvisoGroup& group) { return group.id == groupId; });
		if (found == AvisoRuntimeGroups.end())
			return false;

		found->visible = !found->visible;
		auto& memory = RunwayVisibilityByAirport[getActiveAirport()];
		memory.visibility[groupId] = found->visible;
		memory.manualVisibility[groupId] = found->visible;
		nextVisibility = found->visible;
		if (nextVisibility && IsAircraftRestrictionProfile(groupId))
			for (AvisoGroup& group : AvisoRuntimeGroups)
				if (group.id != groupId && IsAircraftRestrictionProfile(group.id) && group.visible)
				{
					group.visible = false;
					memory.visibility[group.id] = false;
					memory.manualVisibility[group.id] = false;
				}
		auto visibility = std::make_shared<std::unordered_map<std::string, bool>>();
		visibility->reserve(AvisoRuntimeGroups.size());
		for (const AvisoGroup& group : AvisoRuntimeGroups)
			(*visibility)[group.id] = group.visible;
		AvisoGroupVisibilitySnapshot = visibility;
		AvisoGroupGeneration.fetch_add(1, std::memory_order_relaxed);
	}

	if (outVisible != nullptr)
		*outVisible = nextVisibility;
	SaveAvisoGroupChoices();
	InvalidateAvisoGroupRendering();
	return true;
}

bool CSMRRadar::SetAvisoGroupVisibilities(
	const std::vector<std::pair<std::string, bool>>& requestedVisibility,
	bool rememberManualChoices)
{
	std::unordered_map<std::string, bool> visibilityById;
	for (const auto& entry : requestedVisibility)
	{
		const std::string& groupId = entry.first;
		if (!groupId.empty())
			visibilityById[groupId] = entry.second;
	}

	if (visibilityById.empty())
		return requestedVisibility.empty();

	bool changed = false;
	{
		std::lock_guard<std::mutex> guard(AvisoGroupMutex);
		for (const auto& requested : visibilityById)
		{
			const auto found = std::find_if(
				AvisoRuntimeGroups.begin(),
				AvisoRuntimeGroups.end(),
				[&](const AvisoGroup& group) { return group.id == requested.first; });
			if (found == AvisoRuntimeGroups.end())
				return false;
		}

		for (AvisoGroup& group : AvisoRuntimeGroups)
		{
			const auto found = visibilityById.find(group.id);
			if (found == visibilityById.end())
				continue;
			if (group.visible != found->second)
			{
				group.visible = found->second;
				changed = true;
			}
			auto& memory = RunwayVisibilityByAirport[getActiveAirport()];
			memory.visibility[group.id] = group.visible;
			if (rememberManualChoices) memory.manualVisibility[group.id] = group.visible;
		}

		if (changed)
		{
			auto visibility = std::make_shared<std::unordered_map<std::string, bool>>();
			visibility->reserve(AvisoRuntimeGroups.size());
			for (const AvisoGroup& group : AvisoRuntimeGroups)
				(*visibility)[group.id] = group.visible;
			AvisoGroupVisibilitySnapshot = visibility;
			AvisoGroupGeneration.fetch_add(1, std::memory_order_relaxed);
		}
	}

	if (rememberManualChoices) SaveAvisoGroupChoices();
	if (changed)
		InvalidateAvisoGroupRendering();
	return true;
}

bool CSMRRadar::UpdateAvisoGroups(const std::vector<AvisoGroup>& groups)
{
	std::vector<AvisoGroup> normalizedGroups;
	std::unordered_set<std::string> knownIds;
	normalizedGroups.reserve(groups.size());
	for (const AvisoGroup& source : groups)
	{
		AvisoGroup group = source;
		if (group.id.empty() || !knownIds.insert(group.id).second)
			continue;
		group.folder = TrimAirportCode(group.folder);
		group.name = TrimAirportCode(group.name);
		if (group.name.empty())
			group.name = group.id;
		normalizedGroups.push_back(std::move(group));
	}

	bool changed = false;
	{
		std::lock_guard<std::mutex> guard(AvisoGroupMutex);
		// Group editors do not edit palette availability; retain the loaded masks.
		for (auto& group : normalizedGroups)
			for (const auto& existing : AvisoRuntimeGroups)
				if (existing.id == group.id) { group.geometryPalettes = existing.geometryPalettes; break; }
		if (AvisoRuntimeGroups.size() != normalizedGroups.size())
		{
			changed = true;
		}
		else
		{
			for (size_t i = 0; i < normalizedGroups.size(); ++i)
			{
				if (AvisoRuntimeGroups[i].id != normalizedGroups[i].id ||
					AvisoRuntimeGroups[i].name != normalizedGroups[i].name ||
					AvisoRuntimeGroups[i].folder != normalizedGroups[i].folder ||
					AvisoRuntimeGroups[i].visible != normalizedGroups[i].visible)
				{
					changed = true;
					break;
				}
			}
		}

		if (changed)
		{
			auto& memory = RunwayVisibilityByAirport[getActiveAirport()];
			for (const AvisoGroup& group : normalizedGroups)
			{
				const auto previous = std::find_if(AvisoRuntimeGroups.begin(), AvisoRuntimeGroups.end(),
					[&](const AvisoGroup& existing) { return existing.id == group.id; });
				if (previous == AvisoRuntimeGroups.end() || previous->visible != group.visible)
				{
					memory.visibility[group.id] = group.visible;
					memory.manualVisibility[group.id] = group.visible;
				}
			}
			for (const AvisoGroup& previous : AvisoRuntimeGroups)
				if (knownIds.count(previous.id) == 0)
				{
					memory.visibility.erase(previous.id);
					memory.manualVisibility.erase(previous.id);
					memory.inputs.erase(previous.id);
				}
			AvisoRuntimeGroups = std::move(normalizedGroups);
			auto visibility = std::make_shared<std::unordered_map<std::string, bool>>();
			visibility->reserve(AvisoRuntimeGroups.size());
			for (const AvisoGroup& group : AvisoRuntimeGroups)
				(*visibility)[group.id] = group.visible;
			AvisoGroupVisibilitySnapshot = visibility;
			AvisoGroupGeneration.fetch_add(1, std::memory_order_relaxed);
		}
	}

	if (changed)
	{
		SaveAvisoGroupChoices();
		InvalidateAvisoGroupRendering();
	}
	return true;
}
