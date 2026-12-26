#include "platform/windows/PrecompiledHeader.hpp"
#include "shared/JsonDocument.hpp"
#include "shared/PortableConfig.hpp"
#include "control_center/ControlCenterBridge.Internal.hpp"

#include "aviso/AvisoDocumentModel.hpp"
#include "radar/RadarScreen.hpp"
#include "radar/RadarScreen.Registry.hpp"
#include "control_center/ControlCenterDialog.hpp"
#include "control_center/ControlCenterMessageProtocol.hpp"
#include "control_center/RuntimeResourceFiles.hpp"
#include "control_center/ControlCenterSources.hpp"
#include "updater/GroundLayoutAviso.hpp"

#include "rapidjson/document.h"

#include <cstring>

using VsmrControlCenterProtocol::MakeEnvelope;
using namespace VsmrControlCenterBridgeInternal;
namespace
{
	bool AvailableMap(const std::filesystem::path& path)
	{
		std::error_code ec;
		return !path.empty() && std::filesystem::is_regular_file(path, ec) && !ec;
	}

	std::string ManualKind(const std::filesystem::path& path)
	{
		// GitHub loads are immutable downloads as far as the network is concerned.
		// No URL is read from the browser or retained in the preferences.
		const auto stem = LowerAscii(path.stem().u8string());
		return stem.find("_github") != std::string::npos ? "github" : "local";
	}
}

void VsmrControlCenterSources::AddSettings(CSMRRadar* owner, rapidjson::Value& settings,
	rapidjson::Document::AllocatorType& allocator)
{
	if (!owner || !settings.IsObject()) return;
	rapidjson::Value result(rapidjson::kObjectType);
	const auto airport = NormalizeAirportCandidate(owner->getActiveAirport());
	const auto data = std::filesystem::u8path(owner->DataPath);
	const auto cache = vsmr::updater::ground_layout_aviso::ActiveDirectory(data);
	const auto filename = airport + ".geojson";
	const auto manual = std::filesystem::u8path(owner->ManualAvisoSource(airport));
	const auto active = std::filesystem::u8path(owner->ResolveAvisoGeoJsonPathForAirport(airport));
	const auto bundled = data / "AVISO" / filename;
	const auto mode = owner->AvisoSourceMode(airport);
	const bool hasCache = !cache.empty() && AvailableMap(cache / filename);
	const bool hasBundle = AvailableMap(bundled);
	const bool isCache = mode == "auto" &&
		EqualsNoCase(active.parent_path().filename().u8string(), "GeoJSON");
	const bool isBundle = EqualsNoCase(active.u8string(), bundled.u8string());
	AddString(result, "airport", airport, allocator);
	AddString(result, "mode", mode, allocator);
	AddString(result, "origin", !AvailableMap(active) ? "missing" : mode == "manual" ? ManualKind(active)
		: isCache ? "cache" : isBundle ? "bundled" : "local", allocator);
	AddString(result, "activePath", active.u8string(), allocator);
	AddString(result, "manualPath", manual.u8string(), allocator);
	AddString(result, "manualKind", ManualKind(manual), allocator);
	AddString(result, "snapshot", hasCache ? cache.parent_path().filename().u8string().substr(0, 8) : "", allocator);
	result.AddMember("selected", owner->ActiveAirportChosen && !airport.empty(), allocator);
	result.AddMember("hasManual", AvailableMap(manual), allocator);
	result.AddMember("hasCache", hasCache, allocator);
	result.AddMember("hasBundle", hasBundle, allocator);
	rapidjson::Value others(rapidjson::kObjectType);
	for (auto* radar : RadarScreensOpened)
	{
		if (!radar || radar == owner || radar->IsShutdownRequested() || !radar->ActiveAirportChosen) continue;
		const auto other = NormalizeAirportCandidate(radar->getActiveAirport());
		if (other.empty() || other == airport || others.HasMember(other.c_str())) continue;
		AddString(others, other.c_str(), radar->AvisoSourceMode(other), allocator);
	}
	result.AddMember("otherAirports", others, allocator);
	settings.AddMember("avisoSource", result, allocator);
}

bool VsmrControlCenterSources::Select(CSMRRadar* owner, const rapidjson::Value* payload, std::string& error)
{
	if (!owner || owner->IsShutdownRequested() || !owner->CurrentConfig || !owner->ActiveAirportChosen ||
		!payload || !payload->IsObject())
	{ error = "Select an airport in the Runtime Menu first."; return false; }
	const auto airport = NormalizeAirportCandidate(owner->getActiveAirport());
	if (airport.empty() || ReadString(*payload, "airport") != airport ||
		ReadString(*payload, "configRevision") != owner->CurrentConfig->getConfigRevision())
	{ error = "The active airport or settings changed. Reopen AVISO sources."; return false; }
	const auto mode = ReadString(*payload, "mode");
	if ((mode != "auto" && mode != "bundled" && mode != "manual") || payload->HasMember("path"))
	{ error = "Unsupported AVISO selection."; return false; }
	const auto previous = owner->AvisoGeoJsonSourceModes.find(airport);
	const auto oldMode = previous == owner->AvisoGeoJsonSourceModes.end() ? std::string() : previous->second;
	const auto selected = owner->AvisoGeoJsonOverridePaths.find(airport);
	const auto remembered = selected == owner->AvisoGeoJsonOverridePaths.end() ? std::string() : selected->second;
	if (mode == "manual" && owner->ManualAvisoSource(airport).empty())
	{ error = "Choose a personal AVISO file first."; return false; }

	// Stage only on this radar. Keep the ASR and other screens untouched
	// unless ICAO, geometry and the effective style overrides all validate.
	const auto setMode = [&](const std::string& value) {
		if (value.empty() || value == "manual") owner->AvisoGeoJsonSourceModes.erase(airport);
		else owner->AvisoGeoJsonSourceModes[airport] = value;
		owner->AvisoGeoJsonResolvedAirport.clear();
		owner->AvisoGeoJsonLastStatTick = 0;
	};
	const auto oldAirport = owner->AvisoGeoJsonResolvedAirport;
	const auto oldPath = owner->AvisoGeoJsonResolvedPath;
	const auto oldRoot = owner->AvisoGeoJsonResolvedDllPath;
	bool loaded = false;
	try
	{
		setMode(mode);
		const auto path = owner->ResolveAvisoGeoJsonPathForAirport(airport);
		AvisoDocumentModel candidate;
		if (path.empty() || !candidate.LoadFromFile(path, error))
		{
			if (error.empty()) error = "The selected AVISO is unavailable.";
		}
		else
		{
			// A downloaded LFPG.geojson may have no metadata. Re-check the
			// original basename without the suffix added by RuntimeResourceFiles.
			auto hint = std::filesystem::u8path(path).filename().u8string();
			const auto suffix = LowerAscii(hint).find("_github");
			if (mode == "manual" && suffix != std::string::npos) hint = hint.substr(0, suffix) + ".geojson";
			if (DetectAvisoAirport(candidate.GetDocument(), hint) != airport)
				error = "The selected AVISO does not match " + airport + ".";
			else loaded = owner->ForceReloadAvisoGeoJson();
		}
		if (!loaded && mode == "auto" &&
			EqualsNoCase(std::filesystem::u8path(path).parent_path().filename().u8string(), "GeoJSON"))
		{
			const auto fallback = std::filesystem::u8path(owner->DataPath) / "AVISO" / (airport + ".geojson");
			AvisoDocumentModel bundled;
			std::string ignored;
			if (bundled.LoadFromFile(fallback.u8string(), ignored) &&
				DetectAvisoAirport(bundled.GetDocument(), fallback.u8string()) == airport)
			{
				setMode("bundled");
				loaded = owner->ForceReloadAvisoGeoJson();
				if (loaded) error.clear();
			}
		}
	}
	catch (...) { error = "Could not read the selected AVISO."; }
	if (!loaded)
	{
		setMode(oldMode);
		owner->AvisoGeoJsonResolvedAirport = oldAirport;
		owner->AvisoGeoJsonResolvedPath = oldPath;
		owner->AvisoGeoJsonResolvedDllPath = oldRoot;
		if (error.empty()) error = "The selected AVISO failed validation. Your previous map was kept.";
		return false;
	}
	const bool fallback = mode == "auto" && owner->AvisoSourceMode(airport) == "bundled";
	owner->SetAvisoGeoJsonOverrideForAirport(airport, remembered, mode == "manual" ? "" : mode);
	const auto pinFallback = [&](CSMRRadar* radar) {
		if (!fallback || radar->getActiveAirport() != airport) return;
		radar->AvisoGeoJsonResolvedAirport = airport;
		radar->AvisoGeoJsonResolvedDllPath = radar->DllPath + "|" + radar->DataPath;
		radar->AvisoGeoJsonResolvedPath = owner->AvisoGeoJsonLoadedPath;
	};
	pinFallback(owner);
	owner->EnsureAvisoColorPaletteAvailable(false);
	for (auto* radar : RadarScreensOpened)
	{
		if (!radar || radar == owner || radar->IsShutdownRequested()) continue;
		pinFallback(radar);
		if (radar->getActiveAirport() == airport) radar->EnsureAvisoColorPaletteAvailable(false);
		if (radar->VsmrControlCenterDialog) radar->VsmrControlCenterDialog->SyncFromRadar("resource-source");
	}
	return true;
}

bool VsmrControlCenterBridge::ValidateLoadedResource(
	const std::string& resource,
	const std::string& jsonText,
	std::string& error) const
{
	error.clear();
	if (jsonText.empty())
	{
		error = "The selected resource is empty.";
		return false;
	}

	const std::string normalizedResource = LowerAscii(resource);
	if (normalizedResource == "profiles")
	{
		if (!CConfig::validateSerializedInputLimits(jsonText, error))
			return false;
	}
	else if (normalizedResource == "aviso")
	{
		if (!AvisoDocumentModel::ValidateSerializedInputLimits(jsonText, error))
			return false;
	}
	else
	{
		error = "Unknown resource type.";
		return false;
	}

	rapidjson::Document parsed;
	VsmrJson::ParseDocument(parsed, jsonText);
	if (parsed.HasParseError())
	{
		error = "The selected resource contains invalid JSON.";
		return false;
	}

	if (normalizedResource == "profiles")
		return ValidateProfileArray(parsed, error);
	if (normalizedResource == "aviso")
	{
		if (!parsed.IsObject() ||
			!parsed.HasMember("type") ||
			!parsed["type"].IsString() ||
			std::strcmp(parsed["type"].GetString(), "FeatureCollection") != 0 ||
			!parsed.HasMember("features") ||
			!parsed["features"].IsArray())
		{
			error = "The selected AVISO file is not a GeoJSON FeatureCollection.";
			return false;
		}
		if (parsed.HasMember("metadata") && !parsed["metadata"].IsObject())
		{
			error = "AVISO metadata must be an object.";
			return false;
		}
		if (parsed.HasMember("metadata") && parsed["metadata"].IsObject() &&
			parsed["metadata"].HasMember("schema_version"))
		{
			const rapidjson::Value& schemaVersion = parsed["metadata"]["schema_version"];
			if (!schemaVersion.IsInt() || schemaVersion.GetInt() < 1)
			{
				error = "AVISO metadata.schema_version must be a positive integer.";
				return false;
			}
			if (schemaVersion.GetInt() > 2)
			{
				error = "The AVISO file uses a future schema version that this build does not support.";
				return false;
			}
		}

		AvisoDocumentModel validationModel;
		CloneJsonValue(
			parsed,
			validationModel.MutableDocument(),
			validationModel.MutableDocument().GetAllocator());
		validationModel.MarkIndexesDirty();
		const AvisoValidationResult result =
			validationModel.ValidateAndRecalculate();
		if (!result.ok)
		{
			error = result.errorText.empty()
				? "The selected AVISO file failed validation."
				: result.errorText;
			return false;
		}
		return true;
	}

	return false;
}

bool VsmrControlCenterBridge::HandleLoadedResource(
	const std::string& resource,
	const std::string& source,
	const std::string& requestId,
	const std::string& jsonText,
	const std::string& effectivePath)
{
	std::string validationError;
	const std::string normalizedResource = LowerAscii(resource);
	const std::filesystem::path selectedPath = std::filesystem::u8path(effectivePath);
	const std::string selectedName = LowerAscii(selectedPath.filename().u8string());
	std::error_code sourceError;
	const bool layeredFile = normalizedResource == "profiles" && !effectivePath.empty() &&
		(selectedName == "config.json" || selectedName == "default.json") &&
		std::filesystem::is_regular_file(VsmrPortableConfig::DefaultsFor(selectedPath), sourceError) && !sourceError;
	// A sparse local file cannot be validated as a standalone profile array.
	// Its paired defaults and effective model are validated by CConfig during
	// SetProfilesConfigPath below. Remote/pasted objects never take this path.
	if (jsonText.size() > (normalizedResource == "profiles" ? CConfig::MaximumSerializedInputBytes : AvisoDocumentModel::MaximumSerializedInputBytes) ||
		(!layeredFile && !ValidateLoadedResource(resource, jsonText, validationError)))
	{
		State->SendError(requestId, validationError.empty() ? "The selected resource is too large." : validationError);
		return false;
	}

	rapidjson::Document parsed;
	VsmrJson::ParseDocument(parsed, jsonText);
	if (parsed.HasParseError())
	{
		State->SendError(requestId, "The selected resource contains invalid JSON.");
		return false;
	}
	if (normalizedResource == "profiles" && !layeredFile)
	{
		bool migrated = false;
		std::string migrationError;
		if (!CConfig::validateAndMigrateProfilesDocument(parsed, migrationError, migrated))
		{
			State->SendError(requestId, migrationError);
			return false;
		}
	}
	std::string normalizedEffectivePath;
	std::string activatedAvisoRevision;
	if (!effectivePath.empty())
	{
		std::string pathError;
		if (!VsmrResourceFiles::NormalizeExistingFilePath(
			effectivePath,
			normalizedEffectivePath,
			pathError))
		{
			State->SendError(
				requestId,
				pathError.empty() ? "The selected resource path is unavailable." : pathError);
			return false;
		}

		// The file picker/download result is validated before this method runs.
		// Reject a source that changed between that read and activation instead of
		// pairing stale JSON with a newer revision token.
		std::string activationJson;
		const size_t maximumResourceBytes = normalizedResource == "profiles"
			? CConfig::MaximumSerializedInputBytes
			: AvisoDocumentModel::MaximumSerializedInputBytes;
		if (!ReadFileText(
				normalizedEffectivePath,
				activationJson,
				maximumResourceBytes) ||
			State->ContentRevision(activationJson) !=
				State->ContentRevision(jsonText))
		{
			State->SendError(
				requestId,
				"The selected resource changed while it was loading. Select it again.");
			return false;
		}

		if (State->Owner == nullptr)
		{
			State->SendError(requestId, "vSMR radar state is not available.");
			return false;
		}

		std::string activationError;
		if (normalizedResource == "profiles")
		{
			if (!State->Owner->SetProfilesConfigPath(
				normalizedEffectivePath,
				&activationError,
				true))
			{
				State->SendError(
					requestId,
					activationError.empty()
						? "Unable to activate the selected profiles file."
						: activationError);
				return false;
			}
			// Return exactly what the native runtime activated, not the earlier
			// picker buffer. Its revision now describes this same document.
			CloneJsonValue(
				State->Owner->CurrentConfig->document,
				parsed,
				parsed.GetAllocator());
			normalizedEffectivePath = State->Owner->CurrentConfig->getConfigPath();
		}
		else if (normalizedResource == "aviso")
		{
			const std::string activeAirport = NormalizeAirportCandidate(
				State->Owner->getActiveAirport());
			if (activeAirport.empty())
			{
				State->SendError(requestId, "Select an active airport before loading AVISO GeoJSON.");
				return false;
			}

			const std::string detectedAirport = DetectAvisoAirport(parsed, source);
			if (detectedAirport.empty())
			{
				State->SendError(
					requestId,
					"Could not determine the AVISO airport. Add metadata.icao or use a filename such as LFPO.geojson, LFPO_AVISO.geojson, or AVISO_LFPO.geojson.");
				return false;
			}
			if (detectedAirport != activeAirport)
			{
				State->SendError(
					requestId,
					"This AVISO file is for " + detectedAirport +
					". Select that airport before loading it; the active airport is " +
					activeAirport + ".");
				return false;
			}

			const auto previousModeIt = State->Owner->AvisoGeoJsonSourceModes.find(activeAirport);
			const std::string previousMode = previousModeIt == State->Owner->AvisoGeoJsonSourceModes.end()
				? "" : previousModeIt->second;
			const auto previousOverride =
				State->Owner->AvisoGeoJsonOverridePaths.find(activeAirport);
			const bool hadPreviousOverride =
				previousOverride != State->Owner->AvisoGeoJsonOverridePaths.end();
			const std::string previousOverridePath = hadPreviousOverride
				? previousOverride->second
				: std::string();
			const auto restore = [&]() {
				if (hadPreviousOverride) State->Owner->AvisoGeoJsonOverridePaths[activeAirport] = previousOverridePath;
				else State->Owner->AvisoGeoJsonOverridePaths.erase(activeAirport);
				if (!previousMode.empty()) State->Owner->AvisoGeoJsonSourceModes[activeAirport] = previousMode;
				State->Owner->AvisoGeoJsonResolvedAirport.clear();
				State->Owner->ForceReloadAvisoGeoJson();
			};
			State->Owner->AvisoGeoJsonSourceModes.erase(activeAirport);
			State->Owner->AvisoGeoJsonOverridePaths[activeAirport] = normalizedEffectivePath;
			const std::string activatedPath =
				State->Owner->ResolveAvisoGeoJsonPathForAirport(activeAirport);
			if (!EqualsNoCase(activatedPath, normalizedEffectivePath) ||
				!State->Owner->ForceReloadAvisoGeoJson())
			{
				restore();
				State->SendError(requestId, "Unable to activate the selected AVISO GeoJSON file.");
				return false;
			}

			std::string activatedJson;
			std::string activatedValidationError;
			if (!ReadFileText(
					normalizedEffectivePath,
					activatedJson,
					AvisoDocumentModel::MaximumSerializedInputBytes) ||
				!ValidateLoadedResource(
					"aviso",
					activatedJson,
					activatedValidationError) ||
				State->ContentRevision(activatedJson) !=
					State->FileRevision(normalizedEffectivePath))
			{
				restore();
				State->SendError(
					requestId,
					"The selected AVISO file changed during activation. Select it again.");
				return false;
			}
			activatedAvisoRevision = State->AvisoRevision(normalizedEffectivePath);
			VsmrJson::ParseDocument(parsed, activatedJson);
			if (parsed.HasParseError() ||
				DetectAvisoAirport(parsed, source) != activeAirport)
			{
				restore();
				State->SendError(
					requestId,
					"The activated AVISO no longer matches the active airport.");
				return false;
			}
			const std::string defaultSource = State->Owner->GetAvisoDefaultSource(normalizedEffectivePath, activationError);
			bool baseLoaded = !defaultSource.empty();
			if (baseLoaded && defaultSource != normalizedEffectivePath)
			{
				std::string baseJson;
				baseLoaded = ReadFileText(defaultSource, baseJson, AvisoDocumentModel::MaximumSerializedInputBytes) &&
					!VsmrJson::ParseDocument(parsed, baseJson).HasParseError();
			}
			if (!baseLoaded || !State->Owner->ApplyAvisoUserOverrides(normalizedEffectivePath, parsed, activationError))
			{
				restore();
				State->SendError(requestId, activationError);
				return false;
			}

			State->Owner->SetAvisoGeoJsonOverrideForAirport(activeAirport, normalizedEffectivePath);
			State->Owner->EnsureAvisoColorPaletteAvailable(false);
			// The override is process-wide across radar screens. Do not publish it
			// to other Control Centers until validation and renderer activation have
			// both succeeded, otherwise a failed load briefly exposes the path that
			// is about to be rolled back.
			for (CSMRRadar* radar : RadarScreensOpened)
			{
				if (!radar || radar == State->Owner || radar->IsShutdownRequested()) continue;
				if (radar->getActiveAirport() == activeAirport) radar->EnsureAvisoColorPaletteAvailable(false);
				if (radar->VsmrControlCenterDialog) radar->VsmrControlCenterDialog->SyncFromRadar("resource-source");
			}
		}
	}

	rapidjson::Document message;
	MakeEnvelope(message, "resource.loaded", requestId);
	Allocator& allocator = message.GetAllocator();
	rapidjson::Value payload(rapidjson::kObjectType);
	AddString(payload, "resource", normalizedResource, allocator);
	AddString(payload, "source", source, allocator);
	if (State->Owner != nullptr && State->Owner->CurrentConfig != nullptr)
	{
		AddString(
			payload,
			"configRevision",
			State->Owner->CurrentConfig->getConfigRevision(),
			allocator);
		AddString(
			payload,
			"avisoRevision",
			activatedAvisoRevision.empty()
				? State->AvisoRevision(State->Owner->GetAvisoGeoJsonEditorPathForAirport(State->Owner->getActiveAirport()))
				: activatedAvisoRevision,
			allocator);
		rapidjson::Value settings;
		State->BuildSettings(settings, allocator);
		payload.AddMember("settings", settings, allocator);
	}
	if (!normalizedEffectivePath.empty())
		AddString(payload, "path", normalizedEffectivePath, allocator);
	rapidjson::Value data;
	CloneJsonValue(parsed, data, allocator);
	payload.AddMember("data", data, allocator);
	message.AddMember("payload", payload, allocator);
	State->Send(message);
	return true;
}
