#include "platform/windows/PrecompiledHeader.hpp"
#include "plugin/Plugin.hpp"
#include "plugin/Plugin.RuntimeState.hpp"
#include "plugin/PluginDatalink.Internal.hpp"
#include "plugin/PluginRuntimeAudio.hpp"

#include "aircraft/GroundState.hpp"
#include "aircraft/HoldingPoint.hpp"
#include "aircraft/Released.hpp"
#include "bootstrap/RuntimeContext.hpp"
#include "crash/CrashReporter.hpp"
#include "crash/CrashRuntime.hpp"
#include "integrations/CdmBridgeClient.hpp"
#include "integrations/DmanBridgeClient.hpp"
#include "integrations/DatalinkBridgeProvider.hpp"
#include "integrations/NeoChatClient.hpp"
#include "integrations/PluginBridgeClient.hpp"
#include "integrations/SmartGroundIntegration.hpp"
#include "integrations/RampAgentBridgeClient.hpp"
#include "integrations/VsidBridgeClient.hpp"
#include "radar/RadarScreen.Registry.hpp"
#include "rdf/RdfOverlay.hpp"
#include "weather/WeatherStore.hpp"

#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <vector>

namespace
{
	bool ParseRuntimeMenuCoordinate(const char* text, LONG& value)
	{
		if (text == nullptr || text[0] == '\0')
			return false;
		char* end = nullptr;
		const long parsed = std::strtol(text, &end, 10);
		if (end == text || *end != '\0' || parsed < -100000 || parsed > 100000)
			return false;
		value = static_cast<LONG>(parsed);
		return true;
	}
}

bool CSMRPlugin::TryGetSharedRuntimeMenuPosition(POINT& position)
{
	if (!SharedRuntimeMenuPositionLoaded)
	{
		SharedRuntimeMenuPositionLoaded = true;
		LONG x = 0;
		LONG y = 0;
		if (ParseRuntimeMenuCoordinate(GetDataFromSettings("RuntimeMenuX"), x) &&
			ParseRuntimeMenuCoordinate(GetDataFromSettings("RuntimeMenuY"), y))
		{
			SharedRuntimeMenuPosition = { x, y };
			SharedRuntimeMenuPositionKnown = true;
		}
	}
	if (!SharedRuntimeMenuPositionKnown)
		return false;
	position = SharedRuntimeMenuPosition;
	return true;
}

void CSMRPlugin::SetSharedRuntimeMenuPosition(POINT position, bool persist)
{
	SharedRuntimeMenuPositionLoaded = true;
	SharedRuntimeMenuPositionKnown = true;
	SharedRuntimeMenuPosition = position;
	if (!persist)
		return;
	const std::string x = std::to_string(position.x);
	const std::string y = std::to_string(position.y);
	const char* savedX = GetDataFromSettings("RuntimeMenuX");
	if (savedX == nullptr || x != savedX)
		SaveDataToSettings("RuntimeMenuX", "vSMR menu X position", x.c_str());
	const char* savedY = GetDataFromSettings("RuntimeMenuY");
	if (savedY == nullptr || y != savedY)
		SaveDataToSettings("RuntimeMenuY", "vSMR menu Y position", y.c_str());
}

CSMRPlugin::CSMRPlugin(void) :CPlugIn(
	EuroScopePlugIn::COMPATIBILITY_CODE,
	VsmrPluginName,
	VsmrPluginVersion,
	VsmrPluginDeveloper,
	VsmrPluginCopyright)
{
	// Resetting process-wide session state
	PluginShutdownRequested.store(false, std::memory_order_relaxed);
	FlightDataRefreshPending.store(false, std::memory_order_relaxed);
	AirportRunwayRefreshPending.store(false, std::memory_order_relaxed);
	VsmrHoldingPoint::ClearPending();
	VsmrReleased::ClearPending();
	VsmrCdm::Shutdown();
	VsmrRampAgent::Shutdown();
	VsmrDman::Shutdown();
	VsmrVsid::Shutdown();
	VsmrDatalinkBridge::Shutdown();
	VsmrPluginBridge::Shutdown();
	NetworkCancellationRequested.store(false, std::memory_order_relaxed);
	ResetDatalinkRuntime();

	Logger::DLL_PATH = "";
	Logger::ENABLED = false;
	Logger::set_mode(Logger::Mode::Normal);

	// Registering the EuroScope display and tag items
	RegisterDisplayType(VsmrPluginAvisoDisplayName, false, true, true, true);

	RegisterTagItemType("Datalink clearance", TAG_ITEM_DATALINK_STS);
	RegisterTagItemFunction("Datalink menu", TAG_FUNC_DATALINK_MENU);
	RegisterTagItemType("Holding Point", TAG_ITEM_HOLDING_POINT);
	RegisterTagItemFunction("Holding Point", TAG_FUNC_HOLDING_POINT_EDIT);
	RegisterTagItemType("Language", TAG_ITEM_LANGUAGE);
	RegisterTagItemFunction("Language", TAG_FUNC_LANGUAGE_EDIT);
	RegisterTagItemType("Released", TAG_ITEM_RELEASED);
	RegisterTagItemFunction("Toggle released", TAG_FUNC_RELEASED_TOGGLE);
	RegisterTagItemType("RDF", TAG_ITEM_RDF);
	RegisterTagItemFunction("RDF reset", TAG_FUNC_RDF_RESET);
	RegisterTagItemType("Route", TAG_ITEM_ROUTE);
	RegisterTagItemType("SG Route", TAG_ITEM_SG_ROUTE);
	RegisterTagItemType("SG Next Taxiway", TAG_ITEM_SG_NEXT);
	RegisterTagItemType("SG Next Stop", TAG_ITEM_SG_STOP);
	RegisterTagItemType("SG Holding Point", TAG_ITEM_SG_HP);
	RegisterTagItemType("SG Distance", TAG_ITEM_SG_DISTANCE);
	RegisterTagItemType("SG ETA", TAG_ITEM_SG_ETA);
	RegisterTagItemType("SG Status", TAG_ITEM_SG_STATUS);
	RegisterTagItemType("SG Conflict", TAG_ITEM_SG_CONFLICT);
	RegisterTagItemFunction("Route", TAG_FUNC_ROUTE_MENU);

	LoadDatalinkSettings();

	std::string DllPath;

	// Resolving runtime data sources
	if (VsmrRuntimeContext::IsConfigured())
	{
		DllPath = VsmrRuntimeContext::InstallRootUtf8();
	}
	else
	{
		std::wstring modulePath(32768, L'\0');
		const DWORD length = ::GetModuleFileNameW(
			HINSTANCE(&__ImageBase),
			modulePath.data(),
			static_cast<DWORD>(modulePath.size()));
		if (length > 0 && length < modulePath.size())
		{
			modulePath.resize(length);
			DllPath = std::filesystem::path(modulePath).parent_path().u8string();
		}
	}
	Logger::DLL_PATH = DllPath;
	VsmrSmartGroundBridge::Initialize();
	{
		const std::filesystem::path installRoot = std::filesystem::u8path(DllPath);
		std::filesystem::path catalogPath = installRoot / "vSMR_Data" / "airports_hp.json";
		std::error_code catalogError;
		if (!std::filesystem::exists(catalogPath, catalogError))
			catalogPath = installRoot / "airports_hp.json";
		LoadHoldingPointCatalog(catalogPath.u8string());
	}
	ResetDatalinkProfileSource();

	bool rdfEnabled = true;
	const char* p_value = nullptr;
	if ((p_value = GetDataFromSettings("HighlightArrivalStand")) != nullptr)
		HighlightArrivalStand = strcmp(p_value, "0") != 0;
	if ((p_value = GetDataFromSettings("ResetStatusAtStand")) != nullptr)
		ResetStatusAtStand = strcmp(p_value, "0") != 0;
	if ((p_value = GetDataFromSettings("rdf_enabled")) != NULL)
		rdfEnabled = atoi(p_value) != 0;
	VsmrRdf::Start(this, rdfEnabled);

	// Publish only after every potentially throwing initialization step has
	// completed. A failed constructor must never leave a freed instance visible
	// to runtime callbacks or shutdown recovery.
	ActivePluginInstance.store(this, std::memory_order_release);
	VsmrVsid::SetUiRefreshCallback([] {
		if (PluginShutdownRequested.load(std::memory_order_relaxed))
			return;
		for (CSMRRadar* radar : RadarScreensOpened)
			if (radar != nullptr && !radar->IsShutdownRequested())
				radar->RequestRefresh();
	});
	VsmrCdm::SetUiRefreshCallback([] {
		if (PluginShutdownRequested.load(std::memory_order_relaxed))
			return;
		for (CSMRRadar* radar : RadarScreensOpened)
			if (radar != nullptr && !radar->IsShutdownRequested())
				radar->RequestRefresh();
	});
}

CSMRPlugin::~CSMRPlugin()
{
	// Stopping callbacks and workers before releasing shared state
	PluginShutdownRequested.store(true, std::memory_order_relaxed);
	VsmrPluginRuntimeAudio::Stop();
	VsmrGroundState::ForgetAllAircraft();
	VsmrSmartGroundBridge::Shutdown();
	VsmrCdm::Shutdown();
	VsmrRampAgent::Shutdown();
	VsmrDman::Shutdown();
	VsmrVsid::Shutdown();
	VsmrDatalinkBridge::Shutdown();
	VsmrPluginBridge::Shutdown();
	VsmrRdf::Stop();
	VsmrNeoChat::UnregisterCommands();
	PrepareDatalinkRuntimeForExit();
	StopWeatherFetchWorker();
	StopNetworkWorkers();
	FlushDatalinkLogoff(true);
	CSMRPlugin* expectedActivePlugin = this;
	ActivePluginInstance.compare_exchange_strong(
		expectedActivePlugin,
		nullptr,
		std::memory_order_acq_rel);
	VsmrWeather::Clear();

	PersistDatalinkSettings();
}

bool VsmrShutdownPlugin()
{
	VsmrCrashRuntime::RecordEuroScopeCallback("EuroScopePlugInExit");
	CSMRPlugin* const pluginInstance = ActivePluginInstance.load(
		std::memory_order_acquire);
	PluginShutdownRequested.store(true, std::memory_order_relaxed);
	VsmrPluginRuntimeAudio::Stop();
	VsmrGroundState::ForgetAllAircraft();
	VsmrCdm::Shutdown();
	VsmrRampAgent::Shutdown();
	VsmrDman::Shutdown();
	VsmrVsid::Shutdown();
	VsmrDatalinkBridge::Shutdown();
	VsmrPluginBridge::Shutdown();
	if (pluginInstance != nullptr) pluginInstance->PrepareDatalinkRuntimeForExit();
	VsmrRdf::Stop();
	if (pluginInstance != nullptr)
	{
		pluginInstance->StopWeatherFetchWorker();
		pluginInstance->StopNetworkWorkers();
		FlushDatalinkLogoff(true);
	}

	const std::vector<CSMRRadar*> radarScreens = RadarScreensOpened;
	for (auto* var : radarScreens)
	{
		if (var != nullptr)
			var->EuroScopePlugInExitCustom();
	}
	VsmrWeather::Clear();
	if (!RadarScreensOpened.empty())
	{
		// EuroScope normally closes every CRadarScreen before unloading the
		// plug-in. If that ordering is violated, keep both the plug-in object and
		// its DLL alive so a late radar callback cannot dereference freed code or
		// state. The loader treats false as a process-lifetime retained generation.
		return false;
	}
	if (!CSMRRadar::CanUnloadRuntimeCallbacks())
	{
		Logger::info(
			"vSMR runtime unload retained: a Win32 subclass or thread hook is still active");
		return false;
	}

	delete pluginInstance;
	VsmrCrashReporter::Remove();
	return true;
}
