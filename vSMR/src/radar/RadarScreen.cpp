#include "platform/windows/PrecompiledHeader.hpp"
#include "platform/windows/ResourceIds.h"
#include "shared/PortableConfig.hpp"
#include "shared/PortableAssets.hpp"
#include "bootstrap/RuntimeContext.hpp"
#include "aviso/AvisoViewportRenderer.hpp"
#include "radar/RadarScreen.hpp"
#include "radar/RadarScreen.AvisoRuntimeState.hpp"
#include "radar/RadarScreen.Registry.hpp"
#include "radar/RadarScreenSupport.hpp"
#include "rendering/DisplayScale.hpp"
#include "rendering/TargetSymbolRenderer.hpp"
#include "insets/InsetWindow.hpp"
#include <cctype>
#include <commctrl.h>
#include "rapidjson/document.h"
#include "tags/TagColorRules.hpp"
#include "tags/TagDefinitionUtils.hpp"
#include "tags/CdmTagHelpers.hpp"
#include "aviso/AvisoDocumentModel.hpp"
#include "aviso/AvisoOverrides.hpp"
#include "plugin/Plugin.hpp"
#include "control_center/ControlCenterDialog.hpp"
#include "rdf/RdfOverlay.hpp"
#include "crash/CrashReporter.hpp"
#include "crash/CrashRuntime.hpp"
#include "shared/RapidJsonUtils.hpp"
#include "shared/WindowsPathEncoding.hpp"

namespace TagColorRules = VsmrTagColorRules;

#pragma comment(lib, "comctl32.lib")

namespace
{
	class RadarConstructionGuard final
	{
	public:
		RadarConstructionGuard(ULONG_PTR& gdiplusToken, std::uintptr_t screenToken) noexcept :
			GdiplusToken(gdiplusToken),
			ScreenToken(screenToken)
		{
		}

		~RadarConstructionGuard() noexcept
		{
			if (ConstructionComplete)
				return;

			VsmrCrashReporter::ClearRadarState(ScreenToken);
			if (GdiplusToken != 0)
			{
				GdiplusShutdown(GdiplusToken);
				GdiplusToken = 0;
			}
		}

		void Complete() noexcept
		{
			ConstructionComplete = true;
		}

	private:
		ULONG_PTR& GdiplusToken;
		std::uintptr_t ScreenToken = 0;
		bool ConstructionComplete = false;
	};
}

CPoint mouseLocation(0, 0);
int LeaderLineDefaultlenght = 50;

// Cursor state shared by radar screen instances (managed on the UI thread).

bool initCursor = true;
HCURSOR smrCursor = NULL;
bool standardCursor; // True when the default arrow cursor is active.
bool customCursor; // True when the plugin-specific cursor theme is enabled.
constexpr UINT_PTR kInsetWindowSubclassId = 0x56534D52u; // "VSMR"
std::map<HWND, std::vector<CSMRRadar*>> gInsetWindowRadarScreens;
std::map<HWND, CSMRRadar*> gInsetWindowActiveRadarScreen;
struct InsetSnapPreviewTimer
{
	UINT_PTR id = 0;
	CSMRRadar* radar = nullptr;
};
std::map<HWND, InsetSnapPreviewTimer> gInsetSnapPreviewTimers;
UINT AvisoWorkerRefreshMessage()
{
	static const UINT message =
		::RegisterWindowMessageA("vSMR.2.AvisoWorkerRefresh");
	return message;
}
void RestoreInsetWindowProcHooks();
void RemoveInsetWindowProcHooksForRadar(CSMRRadar* radarScreen);
HHOOK gThreadMouseHook = nullptr;
DWORD gThreadMouseHookThreadId = 0;
DWORD gLastThreadHookError = 0xFFFFFFFF;
HHOOK gThreadKeyboardHook = nullptr;
DWORD gThreadKeyboardHookThreadId = 0;
DWORD gLastThreadKeyboardHookError = 0xFFFFFFFF;
LRESULT CALLBACK InsetWindowSubclassProc(
	HWND hwnd,
	UINT uMsg,
	WPARAM wParam,
	LPARAM lParam,
	UINT_PTR subclassId,
	DWORD_PTR referenceData);
LRESULT CALLBACK MouseMessageHookProc(int code, WPARAM wParam, LPARAM lParam);
LRESULT CALLBACK KeyboardMessageHookProc(int code, WPARAM wParam, LPARAM lParam);
void UnhookAvisoThreadHooks();
bool TryHandleAvisoWheel(POINT screenPoint, int wheelDelta, HWND sourceHwnd, bool recordInput = false);

std::map<std::string, std::string> CSMRRadar::vStripsStands;

// ReSharper disable CppMsExtAddressOfClassRValue

CSMRRadar::CSMRRadar(bool insetsOnly, bool needRadarContent)
	: InsetsOnly(insetsOnly), HostNeedsRadarContent(needRadarContent)
{

	Logger::info("CSMRRadar::CSMRRadar()");
	LOGFONT runtimeOverlayFont = {};
	runtimeOverlayFont.lfHeight = -11;
	runtimeOverlayFont.lfWeight = FW_BOLD;
	runtimeOverlayFont.lfCharSet = DEFAULT_CHARSET;
	runtimeOverlayFont.lfQuality = CLEARTYPE_QUALITY;
	runtimeOverlayFont.lfPitchAndFamily = DEFAULT_PITCH | FF_SWISS;
	strcpy_s(runtimeOverlayFont.lfFaceName, LF_FACESIZE, "Tahoma");
	RuntimeOverlayFont.CreateFontIndirect(&runtimeOverlayFont);
	LOGFONT runtimeMenuActionFont = runtimeOverlayFont;
	runtimeMenuActionFont.lfHeight = -10;
	runtimeMenuActionFont.lfWeight = FW_NORMAL;
	RuntimeMenuActionFont.CreateFontIndirect(&runtimeMenuActionFont);

	// Initializing randomizer

	// Initialize GDI+
	GdiplusStartupInput gdiplusStartupInput;
	const Gdiplus::Status gdiplusStatus = GdiplusStartup(&m_gdiplusToken, &gdiplusStartupInput, nullptr);
	if (gdiplusStatus != Gdiplus::Ok)
	{
		m_gdiplusToken = 0;
		Logger::info("CSMRRadar::CSMRRadar() GdiplusStartup failed status=" + std::to_string(static_cast<int>(gdiplusStatus)));
	}
	RadarConstructionGuard constructionGuard(
		m_gdiplusToken,
		reinterpret_cast<std::uintptr_t>(this));

	// Getting the DLL file folder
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
			DllPath = fs::path(modulePath).parent_path().u8string();
		}
	}

	DataPath = VsmrRadarSupport::ResolvePluginDataDirectoryPath(DllPath);
	ConfigPath = VsmrRadarSupport::ResolvePluginFilePath(DllPath, "vSMR_Profiles.json");
	{
		const auto defaults = fs::u8path(DataPath) / "default.json";
		std::error_code error;
		if (fs::is_regular_file(defaults, error) && !error)
			ConfigPath = defaults.u8string();
	}
	{
		const std::string sessionProfilesPath =
			CSMRPlugin::GetActiveProfilesConfigPath();
		std::error_code sessionPathError;
		if (!sessionProfilesPath.empty() &&
			fs::is_regular_file(fs::u8path(sessionProfilesPath), sessionPathError) &&
			!sessionPathError)
		{
			ConfigPath = fs::absolute(
				fs::u8path(sessionProfilesPath),
				sessionPathError).lexically_normal().u8string();
			if (sessionPathError)
				ConfigPath = sessionProfilesPath;
		}
	}
	mapsPath = VsmrRadarSupport::ResolvePluginFilePath(DllPath, "vSMR_Maps.json");
	IconsPath = VsmrRadarSupport::ResolvePluginDirectoryPath(DllPath, "aircraft_icons");
	LoadAircraftSpecs();

	Logger::info("Loading callsigns");

	// Creating the RIMCAS instance
	if (Callsigns == nullptr)
		Callsigns = std::make_unique<CCallsignLookup>();

	// We can look in three places for this file:
	// 1. Within the plugin directory
	// 2. In the ICAO folder of a GNG package
	// 3. In the working directory of EuroScope
	std::vector<fs::path> possible_paths;
	possible_paths.push_back(fs::u8path(DllPath) / "ICAO_Airlines.txt");
	possible_paths.push_back(fs::u8path(DllPath).parent_path().parent_path() / "ICAO" / "ICAO_Airlines.txt");
	possible_paths.push_back(fs::u8path(DllPath).parent_path().parent_path().parent_path() / "ICAO" / "ICAO_Airlines.txt");

	for (const auto& p : possible_paths) {
		Logger::info("Trying to read callsigns from: " + p.u8string());
		std::error_code callsignPathError;
		if (fs::is_regular_file(p, callsignPathError) && !callsignPathError) {
			Logger::info("Found callsign file!");
			Callsigns->readFile(p);

			break;
		}
	};

	Logger::info("Loading RIMCAS & Config");
	// Creating the RIMCAS instance
	if (RimcasInstance == nullptr)
		RimcasInstance = std::make_unique<CRimcas>();

	// Loading up the config file
	if (CurrentConfig == nullptr)
		CurrentConfig = std::make_unique<CConfig>(ConfigPath, mapsPath);
	if (CurrentConfig->isLayeredConfig())
		ConfigPath = CurrentConfig->getConfigPath();
	if (auto* plugin = GetPlugIn())
		if (const char* savedPlacement = plugin->GetDataFromSettings("KeepAvisoWindowPlacement"))
			KeepAvisoWindowPlacement = strcmp(savedPlacement, "0") != 0;
	const auto canonicalConfig = fs::absolute(VsmrPortableConfig::UserFile(fs::u8path(DataPath))).lexically_normal();
	const auto selectedConfig = fs::absolute(fs::u8path(CurrentConfig->getConfigPath())).lexically_normal();
	if (CurrentConfig->isLayeredConfig() && _wcsicmp(canonicalConfig.c_str(), selectedConfig.c_str()) == 0)
	{
		std::string migrationError;
		if (!VsmrAvisoOverrides::MigrateLegacy(*CurrentConfig, fs::u8path(DataPath), migrationError) ||
			!CurrentConfig->finishPortableMigration(migrationError))
			Logger::info("Automatic updates remain deferred: " + migrationError);
	}
	else
	{
		// An external profile selection must not postpone the canonical
		// map migration or lose its overrides after official maps are updated.
		const auto defaults = fs::u8path(DataPath) / "default.json";
		std::error_code error;
		if (fs::is_regular_file(defaults, error) && !error)
		{
			CConfig canonical(defaults.u8string(), mapsPath);
			std::string migrationError;
			if (!canonical.isConfigHealthy() ||
				!VsmrAvisoOverrides::MigrateLegacy(canonical, fs::u8path(DataPath), migrationError) ||
				!canonical.finishPortableMigration(migrationError))
				Logger::info("Canonical settings migration remains pending: " + migrationError);
		}
	}

	if (!IsInsetsOnly())
		standardCursor = true;
	ActiveAirport = "EGKK";
	const std::string avisoDefaultAirport = DetectDefaultAirportFromAviso();
	if (!avisoDefaultAirport.empty())
	{
		ActiveAirport = avisoDefaultAirport;
		ActiveAirportChosen = true;
		Logger::info("CSMRRadar::CSMRRadar() default active airport from AVISO file=" + ActiveAirport);
	}
	// Set up the native inset windows.
	const int srwWindowId = APPWINDOW_ONE - APPWINDOW_BASE;
	const int avisoWindowId = APPWINDOW_AVISO - APPWINDOW_BASE;
	const int weatherWindowId = APPWINDOW_WEATHER - APPWINDOW_BASE;
	const int timerWindowId = APPWINDOW_TIMER - APPWINDOW_BASE;
	appWindowDisplays[srwWindowId] = false;
	appWindowDisplays[avisoWindowId] = false;
	appWindowDisplays[weatherWindowId] = false;
	appWindowDisplays[timerWindowId] = false;
	appWindows[srwWindowId] = std::make_unique<CInsetWindow>(APPWINDOW_ONE);
	appWindows[avisoWindowId] = std::make_unique<CInsetWindow>(APPWINDOW_AVISO);
	appWindows[avisoWindowId]->m_Mode = CInsetWindow::Mode::AvisoViewport;
	appWindows[avisoWindowId]->m_Area = { 260, 260, 760, 560 };
	appWindows[weatherWindowId] = std::make_unique<CInsetWindow>(APPWINDOW_WEATHER);
	appWindows[weatherWindowId]->m_Mode = CInsetWindow::Mode::Weather;
	appWindows[weatherWindowId]->m_Area = { 300, 200, 606, 375 };
	appWindows[timerWindowId] = std::make_unique<CInsetWindow>(APPWINDOW_TIMER);
	appWindows[timerWindowId]->m_Mode = CInsetWindow::Mode::Timer;
	appWindows[timerWindowId]->m_Area = { 100, 180, 184, 236 };

	Logger::info("Loading profile");

	this->CSMRRadar::LoadProfile("Default", false);

	PublishCrashRadarState("main");
	constructionGuard.Complete();

}

POINT CSMRRadar::ConvertCoordFromPositionToPixel(CPosition position)
{
	// EuroScope owns the display transform. Using it directly keeps drawing,
	// hit-testing, zooming and native panning in one coordinate system.
	return EuroScopePlugIn::CRadarScreen::ConvertCoordFromPositionToPixel(position);
}

CPosition CSMRRadar::ConvertCoordFromPixelToPosition(POINT point)
{
	return EuroScopePlugIn::CRadarScreen::ConvertCoordFromPixelToPosition(point);
}

CSMRRadar::~CSMRRadar()
{
	RuntimeInlineEditType = RuntimeInlineEditKind::None;
	PublishCrashRadarState("closing", "none");
	Logger::info(std::string(__FUNCSIG__));
	BeginShutdown();
	CloseVsmrControlCenterWindow();
	DestroyVsmrControlCenterWindow();
	RadarScreensOpened.erase(std::remove(RadarScreensOpened.begin(), RadarScreensOpened.end(), this), RadarScreensOpened.end());
	RemoveInsetWindowProcHooksForRadar(this);
	if (RadarScreensOpened.empty())
	{
		RestoreInsetWindowProcHooks();
		UnhookAvisoThreadHooks();
	}
	customFonts.clear();
	appWindows.clear();
	AircraftIcons.clear();
	RealisticIconBitmapCache.clear();
	ClearAvisoGeoJsonRasterCache();

	// Shutting down GDI+
	if (m_gdiplusToken != 0)
	{
		GdiplusShutdown(m_gdiplusToken);
		m_gdiplusToken = 0;
	}
	VsmrCrashReporter::ClearRadarState(
		reinterpret_cast<std::uintptr_t>(this));
}

void CSMRRadar::SamplePerformanceResourcesIfDue(bool force)
{
	const std::uint64_t now = VsmrPerformance::PerformanceDiagnostics::MonotonicMilliseconds();
	if (!force && PerformanceLastResourceSampleMilliseconds != 0 &&
		now - PerformanceLastResourceSampleMilliseconds < 1000)
	{
		return;
	}
	PerformanceLastResourceSampleMilliseconds = now;

	VsmrPerformance::ResourceSample sample;
	sample.timestampMilliseconds = now;
	sample.processGdiObjects = static_cast<std::uint32_t>(
		::GetGuiResources(::GetCurrentProcess(), GR_GDIOBJECTS));
	auto addBitmap = [&](Gdiplus::Bitmap* bitmap, std::size_t& categoryCount)
	{
		if (bitmap == nullptr)
			return;
		++categoryCount;
		++sample.ownedBitmapCount;
		sample.estimatedBitmapBytes += static_cast<std::uint64_t>(bitmap->GetWidth()) *
			static_cast<std::uint64_t>(bitmap->GetHeight()) * 4ULL;
	};
	for (const auto& aircraftIcon : AircraftIcons)
		addBitmap(aircraftIcon.second.get(), sample.aircraftBitmapCount);
	for (const auto& realisticIcon : RealisticIconBitmapCache)
		addBitmap(realisticIcon.second.bitmap.get(), sample.realisticIconBitmapCount);
	if (AvisoNativeViewportRenderer != nullptr && AvisoNativeViewportRenderer->Bitmap() != nullptr)
	{
		++sample.mainAvisoBitmapCount;
		++sample.ownedBitmapCount;
		sample.estimatedBitmapBytes += AvisoNativeViewportRenderer->BitmapBytes();
	}
	if (AvisoNativeViewportRenderer != nullptr)
		sample.estimatedAvisoGpuImageBytes += AvisoNativeViewportRenderer->EstimatedGpuImageBytes();
	for (const auto& appWindow : appWindows)
	{
		if (appWindow.second == nullptr)
			continue;
		std::uint64_t estimatedBytes = 0;
		const std::size_t bitmapCount = appWindow.second->GetAvisoPerformanceBitmapCount(&estimatedBytes);
		sample.insetAvisoBitmapCount += bitmapCount;
		sample.ownedBitmapCount += bitmapCount;
		sample.estimatedBitmapBytes += estimatedBytes;
		sample.estimatedAvisoGpuImageBytes += appWindow.second->GetAvisoPerformanceGpuImageBytes();
	}
	PerformanceDiagnostics.RecordResources(sample);
}

VsmrPerformance::Snapshot CSMRRadar::GetPerformanceSnapshot(
	std::uint32_t windowSeconds,
	std::size_t maximumSeriesPoints)
{
	SamplePerformanceResourcesIfDue();
	const VsmrPerformance::AvisoQueueDepth mainQueue{};
	VsmrPerformance::AvisoQueueDepth insetQueue;
	for (const auto& appWindow : appWindows)
	{
		if (appWindow.second == nullptr)
			continue;
		const VsmrPerformance::AvisoQueueDepth windowQueue =
			appWindow.second->GetAvisoPerformanceQueueDepth();
		insetQueue.pending += windowQueue.pending;
		insetQueue.inFlight += windowQueue.inFlight;
		insetQueue.completed += windowQueue.completed;
		insetQueue.workers += windowQueue.workers;
	}

	std::size_t realisticScaledEntries = 0;
	std::size_t realisticRotatedEntries = 0;
	for (const auto& item : RealisticIconBitmapCache)
	{
		if (item.first.rfind("s|", 0) == 0)
			++realisticScaledEntries;
		else if (item.first.rfind("r|", 0) == 0)
			++realisticRotatedEntries;
	}
	return PerformanceDiagnostics.GetSnapshot(
		windowSeconds,
		maximumSeriesPoints,
		mainQueue,
		insetQueue,
		AircraftIcons.size(),
		realisticScaledEntries,
		realisticRotatedEntries);
}

void CSMRRadar::ResetPerformanceDiagnostics()
{
	PerformanceDiagnostics.Reset();
	PerformanceLastResourceSampleMilliseconds = 0;
	SamplePerformanceResourcesIfDue(true);
}

std::string CSMRRadar::BuildPerformanceReportJson(
	std::uint32_t windowSeconds,
	std::size_t maximumSeriesPoints)
{
	const VsmrPerformance::Snapshot snapshot = GetPerformanceSnapshot(
		windowSeconds,
		maximumSeriesPoints);
	return VsmrPerformance::BuildJsonReport(
		snapshot,
		VsmrPluginVersion,
		getActiveAirport(),
		CurrentConfig != nullptr ? CurrentConfig->getActiveProfileName() : std::string());
}

void CSMRRadar::PublishCrashRadarState(
	const char* radar,
	const char* inset) const noexcept
{
	char visibleInsets[96]{};
	if (inset == nullptr)
	{
		auto appendInset = [&](const char* name)
		{
			if (name == nullptr || name[0] == '\0')
				return;
			if (visibleInsets[0] != '\0')
				strcat_s(visibleInsets, ",");
			strcat_s(visibleInsets, name);
		};

		for (const auto& display : appWindowDisplays)
		{
			if (!display.second)
				continue;
			switch (display.first)
			{
			case APPWINDOW_ONE - APPWINDOW_BASE:
				appendInset("SRW");
				break;
			case APPWINDOW_AVISO - APPWINDOW_BASE:
				appendInset("AVISO");
				break;
			case APPWINDOW_WEATHER - APPWINDOW_BASE:
				appendInset("WEATHER");
				break;
			case APPWINDOW_TIMER - APPWINDOW_BASE:
				appendInset("TIMER");
				break;
			default:
				appendInset("OTHER");
				break;
			}
		}
		if (visibleInsets[0] == '\0')
			strcpy_s(visibleInsets, "none");
		inset = visibleInsets;
	}

	const char* const airportValue = ActiveAirport.c_str();
	const char* const profileValue = CrashActiveProfile;
	const char* const radarValue = radar != nullptr ? radar : "unknown";
	const char* const insetValue = inset != nullptr ? inset : "unknown";
	if (strcmp(CrashLastAirport, airportValue) == 0 &&
		strcmp(CrashLastProfile, profileValue) == 0 &&
		strcmp(CrashLastRadar, radarValue) == 0 &&
		strcmp(CrashLastInset, insetValue) == 0)
	{
		return;
	}

	VsmrCrashReporter::RecordRadarState(
		reinterpret_cast<std::uintptr_t>(this),
		airportValue,
		profileValue,
		radarValue,
		insetValue);
	strncpy_s(CrashLastAirport, sizeof(CrashLastAirport), airportValue, _TRUNCATE);
	strncpy_s(CrashLastProfile, sizeof(CrashLastProfile), profileValue, _TRUNCATE);
	strncpy_s(CrashLastRadar, sizeof(CrashLastRadar), radarValue, _TRUNCATE);
	strncpy_s(CrashLastInset, sizeof(CrashLastInset), insetValue, _TRUNCATE);
}

void CSMRRadar::LoadCustomFont() {
	Logger::info(std::string(__FUNCSIG__));
	// Loading the custom font if there is one in use
	customFonts.clear();

	std::string fontName = GetActiveTagFontName();
	if (fontName.empty())
		fontName = "EuroScope";

	const Value& profile = CurrentConfig->getActiveProfile();
	const Value* sizeConfig = nullptr;
	const Value* weightConfig = nullptr;
	if (profile.IsObject() && profile.HasMember("font") && profile["font"].IsObject())
	{
		const Value& font = profile["font"];
		if (font.HasMember("sizes") && font["sizes"].IsObject())
			sizeConfig = &font["sizes"];
		if (font.HasMember("weight") && font["weight"].IsString())
			weightConfig = &font["weight"];
	}

	auto getFontSize = [&](const char* key, int fallback) -> int
	{
		if (sizeConfig && sizeConfig->HasMember(key) && (*sizeConfig)[key].IsInt())
		{
			int configured = (*sizeConfig)[key].GetInt();
			return VsmrRendering::TagFontPixels(configured);
		}
		return fallback;
	};

	const int sizeOne = getFontSize("one", 10);
	const int sizeTwo = getFontSize("two", 11);
	const int sizeThree = getFontSize("three", 12);
	const int sizeFour = getFontSize("four", 13);
	const int sizeFive = getFontSize("five", 14);

	std::wstring buffer = std::wstring(fontName.begin(), fontName.end());
	Gdiplus::FontStyle fontStyle = Gdiplus::FontStyleRegular;
	if (weightConfig && strcmp(weightConfig->GetString(), "Bold") == 0)
		fontStyle = Gdiplus::FontStyleBold;
	if (weightConfig && strcmp(weightConfig->GetString(), "Italic") == 0)
		fontStyle = Gdiplus::FontStyleItalic;

	auto createFont = [&](int size) -> std::unique_ptr<Gdiplus::Font>
	{
		const Gdiplus::REAL pixelSize = static_cast<Gdiplus::REAL>(VsmrRendering::TagFontPixels(size));
		std::unique_ptr<Gdiplus::Font> font = std::make_unique<Gdiplus::Font>(buffer.c_str(), pixelSize, fontStyle, Gdiplus::UnitPixel);
		if (font->GetLastStatus() != Gdiplus::Ok)
		{
			font = std::make_unique<Gdiplus::Font>(L"Arial", pixelSize, fontStyle, Gdiplus::UnitPixel);
		}
		return font;
	};

	customFonts[1] = createFont(sizeOne);
	customFonts[2] = createFont(sizeTwo);
	customFonts[3] = createFont(sizeThree);
	customFonts[4] = createFont(sizeFour);
	customFonts[5] = createFont(sizeFive);
}

bool CSMRRadar::SetProfilesConfigPath(
	const std::string& path,
	std::string* errorText,
	bool persistToAsr)
{
	if (errorText != nullptr)
		errorText->clear();

	auto normalizeExistingPath = [this](const std::string& value, std::string& result) -> bool
	{
		result.clear();
		fs::path normalized;
		const auto data = fs::u8path(DataPath);
		const bool oldName = _stricmp(value.c_str(), (data.parent_path() / "config.json").u8string().c_str()) == 0 ||
			_stricmp(value.c_str(), (data / "config.json").u8string().c_str()) == 0 ||
			_stricmp(value.c_str(), (data / "vSMR_Profiles.json").u8string().c_str()) == 0;
		if (!VsmrWindowsPath::TryResolveExistingFile(
			oldName && VsmrPortableConfig::Installed(data) ? VsmrPortableConfig::UserFile(data).u8string() : value,
			normalized, data))
			return false;
		result = normalized.u8string();
		return true;
	};

	bool sessionSelectionClaimed = false;
	const std::string sessionPath =
		CSMRPlugin::GetActiveProfilesConfigPath(&sessionSelectionClaimed);
	std::string normalizedSessionPath;
	const bool sessionPathAvailable =
		normalizeExistingPath(sessionPath, normalizedSessionPath);

	// Explicit Control Center selection always replaces the session source.
	// ASR restoration is first-screen-wins: once one valid path has claimed the
	// session, a later screen adopts it instead of switching every existing view
	// back to a stale per-screen value.
	const bool explicitSelection = persistToAsr;
	std::string normalizedRequestedPath;
	const bool requestedPathAvailable =
		normalizeExistingPath(path, normalizedRequestedPath);
	std::string normalizedPath;
	if (!explicitSelection && sessionSelectionClaimed && sessionPathAvailable)
	{
		normalizedPath = normalizedSessionPath;
	}
	else if (requestedPathAvailable)
	{
		normalizedPath = normalizedRequestedPath;
	}
	else
	{
		if (!explicitSelection && sessionPathAvailable)
		{
			normalizedPath = normalizedSessionPath;
		}
		else
		{
			if (errorText != nullptr)
				*errorText = "The selected profiles file is no longer available.";
			return false;
		}
	}
	const bool publishSessionSelection =
		explicitSelection ||
		(requestedPathAvailable &&
			(!sessionSelectionClaimed || !sessionPathAvailable));

	std::vector<CSMRRadar*> targets;
	if (publishSessionSelection)
	{
		for (CSMRRadar* radar : RadarScreensOpened)
		{
			if (radar != nullptr &&
				std::find(targets.begin(), targets.end(), radar) == targets.end())
			{
				targets.push_back(radar);
			}
		}
	}
	if (std::find(targets.begin(), targets.end(), this) == targets.end())
		targets.insert(targets.begin(), this);

	struct Replacement
	{
		CSMRRadar* radar = nullptr;
		std::unique_ptr<CConfig> config;
	};
	std::vector<Replacement> replacements;
	replacements.reserve(targets.size());
	try
	{
		for (CSMRRadar* radar : targets)
		{
			auto config = std::make_unique<CConfig>(normalizedPath, radar->mapsPath);
			if (config->getProfileCount() == 0)
			{
				if (errorText != nullptr)
					*errorText = "The selected profiles file contains no usable profiles.";
				return false;
			}
			replacements.push_back({ radar, std::move(config) });
		}
	}
	catch (const std::exception& error)
	{
		if (errorText != nullptr)
			*errorText = "Unable to load the selected profiles file: " + std::string(error.what());
		return false;
	}
	catch (...)
	{
		if (errorText != nullptr)
			*errorText = "Unable to load the selected profiles file.";
		return false;
	}

	for (Replacement& replacement : replacements)
	{
		CSMRRadar* radar = replacement.radar;
		const std::string activeProfile = radar->GetActiveProfileNameForEditor();
		radar->CurrentConfig = std::move(replacement.config);
		radar->ConfigPath = radar->CurrentConfig->getConfigPath();
		radar->LoadProfile(activeProfile, false);
		// During ASR load its saved choice has not been restored yet.
		if (explicitSelection || radar != this)
			radar->SaveActiveProfileToAsr();
		radar->InvalidateAirportPositionCache();
		radar->InvalidateRunwayGeometryCache();
		radar->RadarViewZoomLevel = -1;
		radar->LastMapRunwayStatuses.clear();
		radar->LastMapActiveAirport.clear();
		if (publishSessionSelection || radar == this)
		{
			radar->SaveDataToAsr(
				"ProfilesFile",
				"Active vSMR profiles file",
				VsmrPortableAssets::StoredUserPath(fs::u8path(radar->DataPath), radar->ConfigPath).c_str());
		}
		radar->RequestRefresh();
	}
	if (publishSessionSelection)
		CSMRPlugin::PublishActiveProfilesConfigPath(CurrentConfig->getConfigPath(), true);
	for (CSMRRadar* radar : targets)
	{
		if (radar != this &&
			radar->VsmrControlCenterDialog != nullptr)
		{
			radar->VsmrControlCenterDialog->SyncFromRadar(
				publishSessionSelection ? "resource-source" : "runtime");
		}
	}
	return true;
}

bool CSMRRadar::ReloadConfig(bool persistNormalization) {
	Logger::info("CSMRRadar::ReloadConfig()");
	std::string activeProfile = CurrentConfig ? CurrentConfig->getActiveProfileName() : "Default";
	bool reloadSucceeded = true;
	if (!CurrentConfig)
	{
		CurrentConfig = std::make_unique<CConfig>(ConfigPath, mapsPath);
		reloadSucceeded = CurrentConfig->getProfileCount() > 0;
	}
	else {
		reloadSucceeded = CurrentConfig->reload();
	}
	if (activeProfile.empty())
		activeProfile = "Default";
	// A reload adopts disk as the authority. Recording the outgoing runtime
	// alerts into the freshly loaded document would give each radar a divergent
	// in-memory copy carrying the new revision token, allowing a later unrelated
	// save to overwrite the authoritative alert state.
	this->LoadProfile(activeProfile, false, persistNormalization);
	// Force map visibility recomputation on next frame even when zoom level is unchanged.
	InvalidateAirportPositionCache();
	InvalidateRunwayGeometryCache();
	RadarViewZoomLevel = -1;
	LastMapRunwayStatuses.clear();
	LastMapActiveAirport.clear();
	AvisoGeoJsonResolvedAirport.clear();
	AvisoGeoJsonResolvedDllPath.clear();
	AvisoGeoJsonResolvedPath.clear();
	AvisoGeoJsonLastStatTick = 0;
	RequestRefresh();
	return reloadSucceeded;
}

void CSMRRadar::LoadProfile(
	std::string profileName,
	bool saveOutgoingState,
	bool persistNormalization) {
	Logger::info(std::string(__FUNCSIG__));
	// Record runtime changes only when switching within the same source. A new
	// source must never inherit state from the file it is replacing.
	if (saveOutgoingState)
		CurrentConfig->setInactiveAlert(RimcasInstance->GetInactiveAlerts());

	// Loading the new profile
	CurrentConfig->setActiveProfile(profileName);
	const std::string effectiveProfileName = CurrentConfig->getActiveProfileName();
	MarkPerformanceRefreshReason(
		VsmrPerformance::FrameRefreshReason::ProfileUpdate);
	strncpy_s(
		CrashActiveProfile,
		sizeof(CrashActiveProfile),
		effectiveProfileName.empty() ? "unavailable" : effectiveProfileName.c_str(),
		_TRUNCATE);
	PublishCrashRadarState("main");
	InvalidateRunwayGeometryCache();
	InvalidateStructuredTagRuleCache();
	EnsureTargetGroundStatusColorEntries(persistNormalization);

	// Loading all the new data
	const Value& activeProfile = CurrentConfig->getActiveProfile();
	const Value* rimcasConfig = nullptr;
	if (activeProfile.IsObject() && activeProfile.HasMember("rimcas") && activeProfile["rimcas"].IsObject())
		rimcasConfig = &activeProfile["rimcas"];

	RimcasInstance->MonitoredRunwayArr.clear();
	RimcasInstance->MonitoredRunwayDep.clear();
	RimcasInstance->ClosedRunway.clear();
	if (rimcasConfig != nullptr)
	{
		if (rimcasConfig->HasMember("visibility") && (*rimcasConfig)["visibility"].IsString())
		{
			std::string visibility = (*rimcasConfig)["visibility"].GetString();
			std::transform(
				visibility.begin(),
				visibility.end(),
				visibility.begin(),
				[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			if (visibility == "lvp" || visibility == "low")
				isLVP = true;
			else if (visibility == "normal")
				isLVP = false;
		}

		if (rimcasConfig->HasMember("runways") &&
			(*rimcasConfig)["runways"].IsArray())
		{
			auto trimRunwayPart = [](const std::string& value) -> std::string
			{
				size_t first = 0;
				while (first < value.size() &&
					std::isspace(static_cast<unsigned char>(value[first])) != 0)
				{
					++first;
				}
				size_t last = value.size();
				while (last > first &&
					std::isspace(static_cast<unsigned char>(value[last - 1])) != 0)
				{
					--last;
				}
				return value.substr(first, last - first);
			};
			auto normalizeRunwayPair = [&](const std::string& rawName) -> std::string
			{
				std::string name = trimRunwayPart(rawName);
				const size_t slash = name.find('/');
				if (slash != std::string::npos)
				{
					const std::string first = trimRunwayPart(name.substr(0, slash));
					const std::string second = trimRunwayPart(name.substr(slash + 1));
					if (!first.empty() && !second.empty())
						name = first + " / " + second;
				}
				std::transform(
					name.begin(),
					name.end(),
					name.begin(),
					[](unsigned char c) { return static_cast<char>(std::toupper(c)); });
				return name;
			};

			const Value& runwayRows = (*rimcasConfig)["runways"];
			for (SizeType index = 0; index < runwayRows.Size(); ++index)
			{
				const Value& runway = runwayRows[index];
				if (!runway.IsObject() ||
					!runway.HasMember("id") ||
					!runway["id"].IsString())
				{
					continue;
				}

				const std::string runwayId = normalizeRunwayPair(runway["id"].GetString());
				if (runwayId.empty())
					continue;
				RimcasInstance->ClosedRunway[runwayId] =
					runway.HasMember("closed") &&
					runway["closed"].IsBool() &&
					runway["closed"].GetBool();
			}
		}
	}

	// Inactive alerts
	std::unordered_set inactiveAlerts = CurrentConfig->getInactiveAlert();
	RimcasInstance->setInactiveAlerts(inactiveAlerts);
	auto readCountdownDefinition = [&](const Value* arrayValue, const std::vector<int>& fallback) -> std::vector<int>
	{
		std::vector<int> values;
		if (arrayValue != nullptr && arrayValue->IsArray())
		{
			for (SizeType i = 0; i < arrayValue->Size(); ++i)
			{
				if ((*arrayValue)[i].IsInt())
					values.push_back((*arrayValue)[i].GetInt());
			}
		}
		if (values.empty())
			values = fallback;
		return values;
	};

	const std::vector<int> defaultRimcasTimer = { 60, 45, 30, 15, 0 };
	const std::vector<int> defaultRimcasTimerLvp = { 120, 90, 60, 30, 0 };
	const Value* rimcasTimer = (rimcasConfig != nullptr && rimcasConfig->HasMember("timer")) ? &(*rimcasConfig)["timer"] : nullptr;
	const Value* rimcasTimerLvp = (rimcasConfig != nullptr && rimcasConfig->HasMember("timer_lvp")) ? &(*rimcasConfig)["timer_lvp"] : nullptr;
	const std::vector<int> RimcasNorm = readCountdownDefinition(rimcasTimer, defaultRimcasTimer);
	const std::vector<int> RimcasLVP = readCountdownDefinition(rimcasTimerLvp, defaultRimcasTimerLvp);
	RimcasInstance->setCountdownDefinition(RimcasNorm, RimcasLVP);

	if (!IsInsetsOnly())
		customCursor = CurrentConfig->isCustomCursorUsed();
	currentFontSize = GetActiveLabelFontSize();

	// Reloading the fonts
	this->LoadCustomFont();

	TagDefinitionEditorType = "departure";
	TagDefinitionEditorDetailed = !GetTagDefinitionDetailedSameAsDefinition();
	TagDefinitionEditorDepartureStatus = "default";
	TagDefinitionEditorSelectedLine = 0;
	RefreshRimcasRunwayMonitoring();

}

bool CSMRRadar::IsAppWindowDisplayed(int appWindowId) const
{
	const auto display = appWindowDisplays.find(appWindowId);
	return display != appWindowDisplays.end() && display->second;
}

void CSMRRadar::InvalidateStructuredTagRuleCache()
{
	CompiledTagDefinitions.Clear();
	TagTextCache.Clear();
	StructuredTagRulesCache.clear();
	StructuredTagRulesCacheValid = false;
}

void UnhookAvisoMouseHook()
{
	if (gThreadMouseHook == nullptr)
		return;

	if (!::UnhookWindowsHookEx(gThreadMouseHook))
	{
		Logger::info("AVISO viewport thread wheel hook removal failed error=" +
			std::to_string(::GetLastError()));
		return;
	}
	gThreadMouseHook = nullptr;
	gThreadMouseHookThreadId = 0;
}

void UnhookAvisoKeyboardHook()
{
	if (gThreadKeyboardHook == nullptr)
		return;

	if (!::UnhookWindowsHookEx(gThreadKeyboardHook))
	{
		Logger::info("AVISO viewport thread keyboard hook removal failed error=" +
			std::to_string(::GetLastError()));
		return;
	}
	gThreadKeyboardHook = nullptr;
	gThreadKeyboardHookThreadId = 0;
}

void UnhookAvisoThreadHooks()
{
	UnhookAvisoMouseHook();
	UnhookAvisoKeyboardHook();
}

void ClearAvisoWheelRoutingState(bool cancelWindowInteractions = false)
{
	for (CSMRRadar* radarScreen : RadarScreensOpened)
	{
		if (radarScreen == nullptr)
			continue;

		radarScreen->AvisoGeoJsonScrollSelected = false;
		if (cancelWindowInteractions)
			radarScreen->CancelInsetWindowInteractions();
		for (auto& appWindow : radarScreen->appWindows)
		{
			CInsetWindow* insetWindow = appWindow.second.get();
			if (insetWindow == nullptr)
				continue;

			if (!cancelWindowInteractions && insetWindow->m_AvisoRightPanning)
				insetWindow->EndAvisoPan();
			if (cancelWindowInteractions)
			{
				insetWindow->m_AvisoScrollSelected = false;
				insetWindow->m_AvisoScreenArea = { 0, 0, 0, 0 };
				insetWindow->m_AvisoScreenAreaValid = false;
				insetWindow->m_AvisoRenderWindow = nullptr;
			}
		}
	}
}

bool IsEuroScopeViewSwitchKey(WPARAM key)
{
	return key >= VK_F1 && key <= VK_F12;
}

bool IsMouseButtonDownMessage(WPARAM message)
{
	switch (message)
	{
	case WM_LBUTTONDOWN:
	case WM_RBUTTONDOWN:
	case WM_MBUTTONDOWN:
	case WM_XBUTTONDOWN:
	case WM_NCLBUTTONDOWN:
	case WM_NCRBUTTONDOWN:
	case WM_NCMBUTTONDOWN:
	case WM_NCXBUTTONDOWN:
		return true;
	default:
		return false;
	}
}

LRESULT CALLBACK InsetWindowSubclassProc(
	HWND hwnd,
	UINT uMsg,
	WPARAM wParam,
	LPARAM lParam,
	UINT_PTR subclassId,
	DWORD_PTR referenceData)
{
	UNREFERENCED_PARAMETER(referenceData);

	if (subclassId != kInsetWindowSubclassId)
		return ::DefSubclassProc(hwnd, uMsg, wParam, lParam);
	if (uMsg == WM_NCDESTROY)
	{
		gInsetSnapPreviewTimers.erase(hwnd);
		::RemoveWindowSubclass(hwnd, InsetWindowSubclassProc, kInsetWindowSubclassId);
		gInsetWindowRadarScreens.erase(hwnd);
		gInsetWindowActiveRadarScreen.erase(hwnd);
		return ::DefSubclassProc(hwnd, uMsg, wParam, lParam);
	}
	if (uMsg == WM_ERASEBKGND)
	{
		const HDC eraseDc = reinterpret_cast<HDC>(wParam);
		const int saved = eraseDc ? ::SaveDC(eraseDc) : 0;
		const auto active = gInsetWindowActiveRadarScreen.find(hwnd);
		if (saved && active != gInsetWindowActiveRadarScreen.end() && active->second != nullptr)
			active->second->ProtectRuntimeMenuDuringHostPaint(hwnd, eraseDc);
		const LRESULT result = ::DefSubclassProc(hwnd, uMsg, wParam, lParam);
		if (saved) ::RestoreDC(eraseDc, saved);
		return result;
	}
	if (uMsg == WM_PAINT)
	{
		const auto beforePaint = gInsetWindowActiveRadarScreen.find(hwnd);
		if (beforePaint != gInsetWindowActiveRadarScreen.end() && beforePaint->second != nullptr)
			beforePaint->second->ProtectRuntimeMenuDuringHostPaint(hwnd);
		// The host and other plugins can paint tags after our last SDK phase.
		const LRESULT result = ::DefSubclassProc(hwnd, uMsg, wParam, lParam);
		// Re-resolve after dispatch: host painting may have destroyed a screen.
		const auto active = gInsetWindowActiveRadarScreen.find(hwnd);
		if (active != gInsetWindowActiveRadarScreen.end() && active->second != nullptr)
			active->second->RepaintRuntimeMenuAfterHost(hwnd);
		return result;
	}

	const UINT workerRefreshMessage = AvisoWorkerRefreshMessage();
	if (workerRefreshMessage != 0 && uMsg == workerRefreshMessage)
	{
		const auto radarIt = gInsetWindowRadarScreens.find(hwnd);
		CSMRRadar* requestedRadar = reinterpret_cast<CSMRRadar*>(wParam);
		const bool registered =
			requestedRadar != nullptr &&
			radarIt != gInsetWindowRadarScreens.end() &&
			std::find(radarIt->second.begin(), radarIt->second.end(), requestedRadar) != radarIt->second.end();
		if (registered && !requestedRadar->IsShutdownRequested())
		{
			try
			{
				requestedRadar->RequestRefresh();
			}
			catch (...)
			{
				Logger::info("AVISO UI refresh request failed");
			}
		}
		return 0;
	}
	if (uMsg == WM_TIMER)
	{
		const auto timer = gInsetSnapPreviewTimers.find(hwnd);
		if (timer != gInsetSnapPreviewTimers.end() && timer->second.id == static_cast<UINT_PTR>(wParam))
		{
			const UINT_PTR timerId = timer->second.id;
			CSMRRadar* owner = timer->second.radar;
			bool keepTimer = false;
			if (owner != nullptr)
			{
				try { keepTimer = owner->TickInsetSnapPreview(); }
				catch (...) { Logger::info("Inset snap preview refresh failed"); }
			}
			if (!keepTimer)
			{
				const auto current = gInsetSnapPreviewTimers.find(hwnd);
				if (current != gInsetSnapPreviewTimers.end() && current->second.id == timerId)
				{
					::KillTimer(hwnd, timerId);
					gInsetSnapPreviewTimers.erase(current);
				}
			}
			return 0;
		}
	}

	switch (uMsg)
	{
	case WM_MOUSEACTIVATE:
	case WM_SETFOCUS:
	{
		// An Alt+Tab return can repaint the host before EuroScope emits another
		// screen-object hover. Rebuild the menu and its hit targets on activation.
		const auto active = gInsetWindowActiveRadarScreen.find(hwnd);
		if (active != gInsetWindowActiveRadarScreen.end() && active->second != nullptr &&
			!active->second->IsShutdownRequested())
			active->second->RequestRefresh();
		break;
	}
	case WM_MOUSEMOVE:
	case WM_MOUSELEAVE:
	case WM_LBUTTONUP:
	case WM_CAPTURECHANGED:
	case WM_KILLFOCUS:
	{
		if (uMsg == WM_MOUSEMOVE)
		{
			TRACKMOUSEEVENT tracking = { sizeof(TRACKMOUSEEVENT), TME_LEAVE, hwnd, 0 };
			::TrackMouseEvent(&tracking);
		}
		const auto radarIt = gInsetWindowRadarScreens.find(hwnd);
		if (radarIt != gInsetWindowRadarScreens.end())
			for (CSMRRadar* radar : radarIt->second)
				if (radar != nullptr && !radar->IsShutdownRequested() &&
					VsmrRadarInteraction::NeedsHoverRefresh(uMsg, radar->HasDetailedTags()))
				{
					if (uMsg == WM_CAPTURECHANGED || uMsg == WM_KILLFOCUS)
						radar->CancelTagDrag();
					radar->MarkPerformanceRefreshReason(VsmrPerformance::FrameRefreshReason::Hover);
					radar->RequestRefresh();
				}
		break;
	}
	case WM_MOUSEWHEEL:
	{
		const int wheelDelta = static_cast<short>(HIWORD(wParam));
		const POINTS wheelPoint = MAKEPOINTS(lParam);
		const POINT screenPoint = {
			static_cast<LONG>(wheelPoint.x),
			static_cast<LONG>(wheelPoint.y) };
		if (TryHandleAvisoWheel(screenPoint, wheelDelta, hwnd))
			return 0;
		break;
	}
	case WM_KEYDOWN:
	case WM_SYSKEYDOWN:
		if (IsEuroScopeViewSwitchKey(wParam))
			ClearAvisoWheelRoutingState(true);
		break;
	case WM_SETCURSOR:
	{
		const auto active = gInsetWindowActiveRadarScreen.find(hwnd);
		if (active != gInsetWindowActiveRadarScreen.end() && active->second != nullptr &&
			active->second->IsInsetsOnly())
		{
			// No native-vSMR cursor fallback on a CoFrance screen, including
			// when an older SMR view shares this same EuroScope child window.
			if (!active->second->IsShutdownRequested() && active->second->HandleInsetSetCursor(hwnd))
				return TRUE;
			return ::DefSubclassProc(hwnd, uMsg, wParam, lParam);
		}
		const auto radarIt = gInsetWindowRadarScreens.find(hwnd);
		if (radarIt != gInsetWindowRadarScreens.end())
		{
			for (CSMRRadar* radarScreen : radarIt->second)
			{
				if (radarScreen != nullptr &&
					!radarScreen->IsShutdownRequested() &&
					radarScreen->HandleInsetSetCursor(hwnd))
				{
					return TRUE;
				}
			}
		}
		// SetCursor(nullptr) explicitly hides the pointer. If cursor setup has not
		// completed (or a custom resource failed), let EuroScope choose its cursor.
		if (smrCursor != nullptr)
		{
			::SetCursor(smrCursor);
			return TRUE;
		}
		break;
	}
	default:
		break;
	}

	return ::DefSubclassProc(hwnd, uMsg, wParam, lParam);
}

void EnsureInsetWindowProcHook(HWND hwnd, CSMRRadar* radarScreen)
{
	if (hwnd == nullptr || !::IsWindow(hwnd) || radarScreen == nullptr)
		return;

	auto existing = gInsetWindowRadarScreens.find(hwnd);
	if (existing == gInsetWindowRadarScreens.end())
	{
		if (!::SetWindowSubclass(hwnd, InsetWindowSubclassProc, kInsetWindowSubclassId, 0))
		{
			Logger::info("Inset window subclass installation failed error=" +
				std::to_string(::GetLastError()));
			return;
		}
		existing = gInsetWindowRadarScreens.emplace(
			hwnd,
			std::vector<CSMRRadar*>{}).first;
	}

	auto& radarScreens = existing->second;
	if (std::find(radarScreens.begin(), radarScreens.end(), radarScreen) == radarScreens.end())
		radarScreens.push_back(radarScreen);
	gInsetWindowActiveRadarScreen[hwnd] = radarScreen;
}

void EnsureInsetSnapPreviewTimer(HWND hwnd, CSMRRadar* radarScreen, bool enabled)
{
	if (hwnd == nullptr || !::IsWindow(hwnd))
		return;
	const auto existing = gInsetSnapPreviewTimers.find(hwnd);
	if (!enabled)
	{
		if (existing != gInsetSnapPreviewTimers.end())
		{
			if (existing->second.radar == radarScreen)
			{
				::KillTimer(hwnd, existing->second.id);
				gInsetSnapPreviewTimers.erase(existing);
			}
		}
		return;
	}
	if (radarScreen == nullptr)
		return;
	const auto active = gInsetWindowActiveRadarScreen.find(hwnd);
	if (active == gInsetWindowActiveRadarScreen.end() || active->second != radarScreen)
		return;
	if (existing != gInsetSnapPreviewTimers.end())
	{
		if (existing->second.radar == radarScreen)
			return;
		::KillTimer(hwnd, existing->second.id);
		gInsetSnapPreviewTimers.erase(existing);
	}
	const UINT_PTR timer = ::SetTimer(hwnd, 0, 33U, nullptr);
	if (timer != 0)
		gInsetSnapPreviewTimers.emplace(hwnd, InsetSnapPreviewTimer{timer, radarScreen});
}

void RemoveInsetWindowProcHooksForRadar(CSMRRadar* radarScreen)
{
	if (radarScreen == nullptr)
		return;
	for (auto it = gInsetSnapPreviewTimers.begin(); it != gInsetSnapPreviewTimers.end();)
	{
		if (it->second.radar == radarScreen)
		{
			if (::IsWindow(it->first)) ::KillTimer(it->first, it->second.id);
			it = gInsetSnapPreviewTimers.erase(it);
		}
		else ++it;
	}
	for (auto it = gInsetWindowActiveRadarScreen.begin(); it != gInsetWindowActiveRadarScreen.end();)
	{
		if (it->second == radarScreen) it = gInsetWindowActiveRadarScreen.erase(it);
		else ++it;
	}

	for (auto it = gInsetWindowRadarScreens.begin(); it != gInsetWindowRadarScreens.end();)
	{
		auto& radarScreens = it->second;
		radarScreens.erase(
			std::remove(radarScreens.begin(), radarScreens.end(), radarScreen),
			radarScreens.end());
		if (!radarScreens.empty())
		{
			++it;
			continue;
		}

		const HWND hwnd = it->first;
		if (hwnd == nullptr || !::IsWindow(hwnd) ||
			::RemoveWindowSubclass(hwnd, InsetWindowSubclassProc, kInsetWindowSubclassId))
		{
			it = gInsetWindowRadarScreens.erase(it);
			continue;
		}

		// Keep the empty registry entry so runtime unload remains blocked while
		// Windows may still call this DLL through a live subclass callback.
		Logger::info("Inset window subclass removal failed error=" +
			std::to_string(::GetLastError()));
		++it;
	}
}

void RestoreInsetWindowProcHooks()
{
	for (const auto& timer : gInsetSnapPreviewTimers)
		if (::IsWindow(timer.first)) ::KillTimer(timer.first, timer.second.id);
	gInsetSnapPreviewTimers.clear();
	gInsetWindowActiveRadarScreen.clear();
	for (auto it = gInsetWindowRadarScreens.begin(); it != gInsetWindowRadarScreens.end();)
	{
		const HWND hwnd = it->first;
		if (hwnd == nullptr || !::IsWindow(hwnd) ||
			::RemoveWindowSubclass(hwnd, InsetWindowSubclassProc, kInsetWindowSubclassId))
		{
			it = gInsetWindowRadarScreens.erase(it);
			continue;
		}

		Logger::info("Inset window subclass removal failed error=" +
			std::to_string(::GetLastError()));
		++it;
	}
}

bool TryHandleAvisoWheel(POINT screenPoint, int wheelDelta, HWND sourceHwnd, bool recordInput)
{
	if (wheelDelta == 0)
		return false;

	// Prefer the most specific active view under the event, not the first
	// radar ever opened. Older ASRs can retain the same frame HWND and bounds.
	HWND target = ::WindowFromPoint(screenPoint);
	if (target == nullptr) target = sourceHwnd;
	for (HWND window = target; window != nullptr && ::IsWindow(window); window = ::GetParent(window))
	{
		const auto active = gInsetWindowActiveRadarScreen.find(window);
		if (active == gInsetWindowActiveRadarScreen.end()) continue;
		CSMRRadar* radar = active->second;
		if (radar == nullptr || radar->IsShutdownRequested()) return false;
		const bool claimed = radar->HandleAvisoMouseWheelAtScreenPoint(screenPoint, wheelDelta, sourceHwnd);
		if (recordInput && Logger::ENABLED.load(std::memory_order_relaxed))
			radar->RecordZoomWheel(claimed, wheelDelta,
				static_cast<DWORD>(::GetTickCount() - static_cast<DWORD>(::GetMessageTime())));
		return claimed;
	}

	for (CSMRRadar* radarScreen : RadarScreensOpened)
	{
		if (radarScreen == nullptr || radarScreen->IsShutdownRequested())
			continue;
		if (radarScreen->HandleAvisoMouseWheelAtScreenPoint(screenPoint, wheelDelta, sourceHwnd))
		{
			if (recordInput && Logger::ENABLED.load(std::memory_order_relaxed))
				radarScreen->RecordZoomWheel(true, wheelDelta,
					static_cast<DWORD>(::GetTickCount() - static_cast<DWORD>(::GetMessageTime())));
			return true;
		}
	}
	return false;
}

bool TryHandleMouseMessageHook(int code, WPARAM wParam, LPARAM lParam)
{
	if (VsmrRadarInteraction::IsActionableMouseHook(code) && IsMouseButtonDownMessage(wParam))
		ClearAvisoWheelRoutingState();

	if (VsmrRadarInteraction::IsActionableMouseHook(code) && lParam != 0 &&
		(wParam == WM_MOUSEMOVE || wParam == WM_LBUTTONDOWN || wParam == WM_LBUTTONUP ||
			wParam == WM_LBUTTONDBLCLK || wParam == WM_RBUTTONDOWN || wParam == WM_RBUTTONUP ||
			wParam == WM_RBUTTONDBLCLK))
	{
		const auto* mouseData = reinterpret_cast<const MOUSEHOOKSTRUCT*>(lParam);
		for (HWND window = mouseData->hwnd; window != nullptr && ::IsWindow(window);
			window = ::GetParent(window))
		{
			const auto active = gInsetWindowActiveRadarScreen.find(window);
			if (active == gInsetWindowActiveRadarScreen.end())
				continue;
			if (active->second != nullptr &&
				active->second->HandleOverlayMouseMessage(mouseData->hwnd, mouseData->pt,
					static_cast<UINT>(wParam)))
				return true;
			break;
		}
	}

	if (VsmrRadarInteraction::IsActionableMouseHook(code) && wParam == WM_MOUSEWHEEL && lParam != 0)
	{
		MOUSEHOOKSTRUCTEX* mouseData = reinterpret_cast<MOUSEHOOKSTRUCTEX*>(lParam);
		const int wheelDelta = static_cast<short>(HIWORD(mouseData->mouseData));
		HWND sourceHwnd = mouseData->hwnd;
		if (sourceHwnd == nullptr || !::IsWindow(sourceHwnd))
			sourceHwnd = ::WindowFromPoint(mouseData->pt);
		// Count the dequeued event only here, not again in the subclass fallback.
		if (TryHandleAvisoWheel(mouseData->pt, wheelDelta, sourceHwnd, true))
			return true;
	}
	return false;
}

LRESULT CALLBACK MouseMessageHookProc(int code, WPARAM wParam, LPARAM lParam)
{
	try
	{
		if (TryHandleMouseMessageHook(code, wParam, lParam))
			return 1;
	}
	catch (...)
	{
		// C++ exceptions must not unwind through the Win32 hook dispatcher.
		VsmrCrashReporter::RecordState("mouse hook", "exception");
	}
	return ::CallNextHookEx(gThreadMouseHook, code, wParam, lParam);
}

LRESULT CALLBACK KeyboardMessageHookProc(int code, WPARAM wParam, LPARAM lParam)
{
	try
	{
		const bool keyReleased = (static_cast<ULONG_PTR>(lParam) & 0x80000000ULL) != 0;
		const bool altHeld = (static_cast<ULONG_PTR>(lParam) & 0x20000000ULL) != 0;
		const bool windowsKeyHeld = (::GetAsyncKeyState(VK_LWIN) & 0x8000) != 0 ||
			(::GetAsyncKeyState(VK_RWIN) & 0x8000) != 0;
		if (code >= 0 && !altHeld && !windowsKeyHeld &&
			wParam != VK_MENU && wParam != VK_LWIN && wParam != VK_RWIN)
		{
			const HWND foreground = ::GetForegroundWindow();
			for (CSMRRadar* radar : RadarScreensOpened)
			{
				if (radar == nullptr || radar->IsShutdownRequested() ||
					radar->RuntimeInlineEditType == CSMRRadar::RuntimeInlineEditKind::None)
					continue;
				const HWND host = radar->RuntimeInlineEditHostWindow();
				if (host == nullptr || !::IsWindow(host) || foreground == nullptr ||
					::GetAncestor(host, GA_ROOT) != ::GetAncestor(foreground, GA_ROOT))
					continue;
				if (!keyReleased)
					radar->HandleRuntimeInlineEditKey(wParam);
				return 1;
			}
			if (!keyReleased && wParam == VK_ESCAPE)
				for (CSMRRadar* radar : RadarScreensOpened)
					if (radar && !radar->IsShutdownRequested() && radar->CancelSmartGroundGesture(foreground))
						return 1;
		}
		if (code >= 0 && !keyReleased && IsEuroScopeViewSwitchKey(wParam))
			ClearAvisoWheelRoutingState(true);
	}
	catch (...)
	{
		VsmrCrashReporter::RecordState("keyboard hook", "exception");
	}

	return ::CallNextHookEx(gThreadKeyboardHook, code, wParam, lParam);
}

void EnsureAvisoWheelHooks(CSMRRadar* radarScreen)
{
	if (radarScreen == nullptr || radarScreen->IsShutdownRequested())
		return;

	const DWORD currentThreadId = ::GetCurrentThreadId();
	if (gThreadMouseHook != nullptr && gThreadMouseHookThreadId != currentThreadId)
		UnhookAvisoMouseHook();
	if (gThreadKeyboardHook != nullptr && gThreadKeyboardHookThreadId != currentThreadId)
		UnhookAvisoKeyboardHook();

	if (gThreadMouseHook == nullptr)
	{
		gThreadMouseHook = ::SetWindowsHookEx(WH_MOUSE, MouseMessageHookProc, nullptr, currentThreadId);
		if (gThreadMouseHook == nullptr)
		{
			const DWORD error = ::GetLastError();
			if (gLastThreadHookError != error)
			{
				Logger::info("AVISO viewport thread wheel hook install failed error=" + std::to_string(error));
				gLastThreadHookError = error;
			}
		}
		else
		{
			gThreadMouseHookThreadId = currentThreadId;
			gLastThreadHookError = ERROR_SUCCESS;
			Logger::info("AVISO viewport thread wheel hook installed thread=" + std::to_string(currentThreadId));
		}
	}

	if (gThreadKeyboardHook == nullptr)
	{
		gThreadKeyboardHook = ::SetWindowsHookEx(WH_KEYBOARD, KeyboardMessageHookProc, nullptr, currentThreadId);
		if (gThreadKeyboardHook == nullptr)
		{
			const DWORD error = ::GetLastError();
			if (gLastThreadKeyboardHookError != error)
			{
				Logger::info("AVISO viewport thread keyboard hook install failed error=" + std::to_string(error));
				gLastThreadKeyboardHookError = error;
			}
		}
		else
		{
			gThreadKeyboardHookThreadId = currentThreadId;
			gLastThreadKeyboardHookError = ERROR_SUCCESS;
			Logger::info("AVISO viewport thread keyboard hook installed thread=" + std::to_string(currentThreadId));
		}
	}

}


// ReSharper restore CppMsExtAddressOfClassRValue

//---EuroScopePlugInExitCustom-----------------------------------------------

void CSMRRadar::EuroScopePlugInExitCustom()
{
	AFX_MANAGE_STATE(AfxGetStaticModuleState())

		BeginShutdown();
		CloseVsmrControlCenterWindow();
		DestroyVsmrControlCenterWindow();

		RestoreInsetWindowProcHooks();
		UnhookAvisoThreadHooks();
}
