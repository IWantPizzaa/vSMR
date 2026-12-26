#include "platform/windows/PrecompiledHeader.hpp"
#include "control_center/ControlCenterBridge.Internal.hpp"

#include "config/SettingsTransfer.hpp"
#include "control_center/ControlCenterUpdater.hpp"
#include "plugin/PluginMetadata.hpp"
#include "radar/RadarScreen.hpp"
#include "radar/RadarScreen.Registry.hpp"
#include <algorithm>
#include <filesystem>

// Windows maps GetObject to a GDI function, shadowing RapidJSON.
#ifdef GetObject
#undef GetObject
#endif

using namespace VsmrControlCenterBridgeInternal;
using VsmrControlCenterProtocol::MakeEnvelope;

namespace
{
	bool IsExportDestination(const std::filesystem::path& output, const std::filesystem::path& data,
		const std::filesystem::path& current)
	{
		namespace fs = std::filesystem;
		std::error_code ec;
		const auto target = fs::weakly_canonical(output, ec);
		if (ec || target.empty() || !target.is_absolute()) return false;
		const auto original = fs::weakly_canonical(current, ec);
		if (ec || !_wcsicmp(target.c_str(), original.c_str())) return false;
		const auto directory = fs::weakly_canonical(data, ec);
		if (ec || directory.empty()) return false;
		for (const auto* name : {L"config.json", L"default.json", L"updater.json", L"version.json"})
			if (!_wcsicmp(target.filename().c_str(), name)) return false;
		auto parent = target.parent_path();
		while (!parent.empty() && parent != parent.root_path())
		{
			for (const auto* name : {L"vSMR_Data", L"UserData", L"Backups", L".update", L"Cache"})
				if (!_wcsicmp(parent.c_str(), (directory.parent_path() / name).c_str())) return false;
			parent = parent.parent_path();
		}
		return true;
	}
}

void VsmrControlCenterBridgeImpl::BuildDiagnostics(rapidjson::Document& report)
{
	// Allowlist aggregates only. Do not copy raw updater errors, logs, resource
	// paths, profile names, flight data or PDC credentials into support reports.
	report.SetObject();
	auto& allocator = report.GetAllocator();
	report.AddMember("format", "vSMR.diagnostics", allocator);
	report.AddMember("schema_version", 1, allocator);
	AddString(report, "version", VsmrPluginVersion, allocator);
	SYSTEMTIME utc{};
	::GetSystemTime(&utc);
	char timestamp[32]{};
	sprintf_s(timestamp, "%04d-%02d-%02dT%02d:%02d:%02dZ", utc.wYear, utc.wMonth, utc.wDay,
		utc.wHour, utc.wMinute, utc.wSecond);
	AddString(report, "utc", timestamp, allocator);
	const auto airport = Owner->getActiveAirport();
	if (airport.size() == 4 && airport.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") == std::string::npos)
		AddString(report, "airport", airport, allocator);
	AddString(report, "connection_status", ConnectionStatus(), allocator);
	AddString(report, "resolution", Owner->GetSmallTargetIconBoostResolutionPreset(), allocator);
	AddString(report, "palette", Owner->GetAvisoColorPalette(), allocator);
	report.AddMember("profiles_healthy", Owner->CurrentConfig->isConfigHealthy(), allocator);
	report.AddMember("managed_settings", Owner->CurrentConfig->hasManagedSettings(), allocator);
	report.AddMember("profiles", static_cast<unsigned>(Owner->CurrentConfig->getProfileCount()), allocator);
	bool healthy = false;
	std::string ignored;
	EvaluateAvisoHealth(Owner->GetAvisoGeoJsonEditorPathForAirport(airport), healthy, ignored);
	report.AddMember("aviso_healthy", healthy, allocator);
	const auto groups = Owner->GetAvisoGroups(true);
	report.AddMember("groups", static_cast<unsigned>(groups.size()), allocator);
	report.AddMember("visible_groups", static_cast<unsigned>(std::count_if(groups.begin(), groups.end(),
		[](const auto& group) { return group.visible; })), allocator);
	rapidjson::Value updater;
	VsmrControlCenterUpdater::BuildStatePayload(updater, allocator);
	report.AddMember("updater_writable", ReadBool(updater, "configWritable", false), allocator);
	if (updater.HasMember("state") && updater["state"].IsObject())
		report.AddMember("restart_required", ReadBool(updater["state"], "restart_required", false), allocator);
	const auto perf = Owner->GetPerformanceSnapshot(120, VsmrPerformance::MaximumFrameSamples);
	report.AddMember("sample_seconds", perf.windowSeconds, allocator);
	report.AddMember("frame_samples", static_cast<unsigned>(perf.frame.sampleCount), allocator);
	report.AddMember("frame_p95_ms", perf.frame.p95, allocator);
	report.AddMember("aviso_fallback_frames", perf.avisoFallbackFrames, allocator);
	report.AddMember("aviso_delayed_frames", perf.avisoDelayedFrames, allocator);
	const auto queues = BuildPerformanceContext().workerQueues;
	report.AddMember("queued_network_requests", static_cast<unsigned>(queues.networkQueued), allocator);
	report.AddMember("queued_weather_requests", static_cast<unsigned>(queues.weatherQueued), allocator);
}

bool VsmrControlCenterBridgeImpl::RefreshAfterRestore(const std::string& requestId,
	const std::string& action, std::string& error)
{
	if (Callbacks.cancelPendingResources) Callbacks.cancelPendingResources();
	bool complete = true;
	const auto refresh = [&](CSMRRadar* radar) {
		if (!radar->ReloadConfig(false)) { complete = false; return false; }
		radar->ResetAirportPreferenceCache();
		const bool refreshed = radar->ForceReloadAvisoGeoJson();
		if (!refreshed && radar->ActiveAirportChosen) complete = false;
		radar->RequestRefresh();
		return refreshed;
	};
	const bool current = refresh(Owner);
	for (auto* radar : RadarScreensOpened)
		if (radar && radar != Owner && !radar->IsShutdownRequested() && radar->CurrentConfig &&
			radar->CurrentConfig->sharesConfigFileWith(*Owner->CurrentConfig)) refresh(radar);
	SendAuthoritativeState("reload", requestId, current);
	if (!complete)
	{ error = "Settings saved on disk. A radar view could not refresh. Reload it before editing."; return false; }
	SendAck(requestId, action, action == "config.apply" ? "Settings imported" : "Settings restored");
	return true;
}

bool VsmrControlCenterBridgeImpl::TransferFile(
	const VsmrControlCenterProtocol::DecodedEnvelope& envelope, std::string& error)
{
	using Action = VsmrBridgeAction;
	if (!Owner || Owner->IsShutdownRequested() || !Owner->CurrentConfig ||
		!envelope.payload || !envelope.payload->IsObject() || envelope.id.empty())
	{ error = "Settings are not available."; return false; }
	const auto revision = ReadString(*envelope.payload, "configRevision");
	if (envelope.action == Action::ConfigApply || envelope.action == Action::ConfigDiscard)
	{
		if (PendingSettingsId.empty() || ReadString(*envelope.payload, "importId") != PendingSettingsId ||
			PendingRevision != revision || !PendingSettings.IsObject())
		{ error = "The selected import is no longer available."; return false; }
		rapidjson::Document selected;
		selected.Swap(PendingSettings);
		PendingSettingsId.clear();
		PendingRevision.clear();
		if (envelope.action == Action::ConfigDiscard) return true;
		if (!Owner->CurrentConfig->transferSettings(selected, revision, true, error)) return false;
		return RefreshAfterRestore(envelope.id, envelope.type, error);
	}
	const bool diagnostics = envelope.action == Action::DiagnosticsExport;
	if (!diagnostics && (!Owner->CurrentConfig->hasManagedSettings() || !Owner->CurrentConfig->isConfigHealthy() ||
		revision.empty() || revision != Owner->CurrentConfig->getConfigRevision()))
	{ error = "Reload managed settings before transferring."; return false; }
	if (!Callbacks.chooseTransferPath) { error = "The file picker is unavailable."; return false; }
	std::string path;
	if (!Callbacks.chooseTransferPath(envelope.type, path, error))
	{
		if (!error.empty()) return false;
		SendAck(envelope.id, envelope.type, "Cancelled");
		return true;
	}
	if (!Owner || Owner->IsShutdownRequested() || !Owner->CurrentConfig ||
		(!diagnostics && revision != Owner->CurrentConfig->getConfigRevision()))
	{ error = "Settings changed during file selection. Try again."; return false; }
	if (envelope.action == Action::ConfigImport)
	{
		rapidjson::Document incoming;
		if (!VsmrSettingsTransfer::Read(path, incoming, error) ||
			!Owner->CurrentConfig->transferSettings(incoming, revision, false, error)) return false;
		rapidjson::Document message;
		MakeEnvelope(message, "config.review", envelope.id);
		auto& allocator = message.GetAllocator();
		rapidjson::Value payload(rapidjson::kObjectType), sections(rapidjson::kArrayType);
		for (const auto& section : incoming.GetObject())
		{
			rapidjson::Value name(section.name, allocator);
			sections.PushBack(name, allocator);
		}
		payload.AddMember("sections", sections, allocator);
		for (const auto* key : {"profiles", "airports", "aviso"})
			payload.AddMember(rapidjson::Value(key, allocator).Move(),
				incoming.HasMember(key) ? incoming[key].MemberCount() : 0U, allocator);
		message.AddMember("payload", payload, allocator);
		// Commit these exact reviewed bytes. Never reopen the selected path.
		PendingSettings.Swap(incoming);
		PendingSettingsId = envelope.id;
		PendingRevision = revision;
		Send(message);
		return true;
	}
	if (!IsExportDestination(std::filesystem::u8path(path), std::filesystem::u8path(Owner->DataPath),
		std::filesystem::u8path(Owner->CurrentConfig->getConfigPath())))
	{ error = "Choose a new JSON file outside managed data folders."; return false; }
	rapidjson::Document output;
	if (diagnostics) BuildDiagnostics(output);
	else if (!VsmrSettingsTransfer::Export(*Owner->CurrentConfig, output, error)) return false;
	if (!VsmrSettingsTransfer::Write(path, output, error)) return false;
	SendAck(envelope.id, envelope.type, diagnostics ? "Diagnostics exported" : "Settings exported");
	return true;
}
