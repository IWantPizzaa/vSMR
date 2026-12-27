#pragma once
#include "tags/TagTokenValues.hpp"
#include "aviso/AvisoRunwayVisibility.hpp"
#include "aviso/AvisoPaletteGeometry.hpp"
#include <EuroScopePlugIn.h>
#include <string>
#include <vector>
#include <array>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>
#include <chrono>
#include <GdiPlus.h>
#define _USE_MATH_DEFINES
#include <math.h>
#include "radar/RadarScreenTypes.hpp"
#include "radar/RadarUiSupport.hpp"
#include "radar/RadarHoverPointer.hpp"
#include "plugin/SmartGroundListLogic.hpp"
#include "radar/SmartGroundOverlayLogic.hpp"
#include "aircraft/CallsignLookup.hpp"
#include "config/RuntimeConfig.hpp"
#include "diagnostics/PerformanceDiagnostics.hpp"
#include "diagnostics/ZoomDiagnostics.hpp"
#include "safety/Rimcas.hpp"
#include "radar/RadarGeometry.hpp"
#include "scene/RadarScene.hpp"
#include "smart_ground/SmartGroundEngine.hpp"
#include "rendering/TagRenderer.hpp"
#include "tags/CompiledTagDefinition.hpp"
#include <memory>
#include <mutex>
#include <atomic>
#include "shared/logging/Logger.hpp"
#include "tags/TagDataTypes.hpp"
#include <filesystem>
#include <functional>
#include <iostream>
#include <optional>

using namespace Gdiplus;
using namespace EuroScopePlugIn;
namespace fs = std::filesystem;

class CVsmrControlCenterDialog;
class CInsetWindow;
class VsmrControlCenterBridge;
class VsmrControlCenterBridgeImpl;
struct AvisoViewportState;
struct VsmrRadarInteractionAccess;
struct VsmrRadarPresetAccess;
namespace VsmrTargetRendering
{
	struct IconCacheCallbacks;
}
namespace VsmrAviso
{
	class AvisoViewportRenderer;
}

class CSMRRadar :
	public EuroScopePlugIn::CRadarScreen
{
public:
	using POINT2 = VsmrRadarTypes::Point2;
	using Patatoide_Points = VsmrRadarTypes::PatatoidePoints;
	using AircraftSpec = VsmrRadarTypes::AircraftSpec;
	using RealisticIconCacheEntry = VsmrRadarTypes::RealisticIconCacheEntry;
	using AvisoPoint = VsmrRadarTypes::AvisoPoint;
	using AvisoGroup = VsmrRadarTypes::AvisoGroup;
	using AvisoFeature = VsmrRadarTypes::AvisoFeature;
	using AvisoLabel = VsmrRadarTypes::AvisoLabel;
	using AvisoMainViewPreset = VsmrRadarTypes::AvisoMainViewPreset;
	using AvisoPreset = VsmrRadarTypes::AvisoPreset;
	using AvisoRasterRenderRequest = VsmrRadarTypes::AvisoRasterRenderRequest;
	using AvisoRasterRenderResult = VsmrRadarTypes::AvisoRasterRenderResult;
	using AvisoLoadPerformance = VsmrRadarTypes::AvisoLoadPerformance;
	using RuntimeMenuPopup = VsmrRadarTypes::RuntimeMenuPopup;
	using CachedRunwayGeometry = VsmrRadarTypes::CachedRunwayGeometry;
	using CorrelationSettings = VsmrRadarTypes::CorrelationSettings;
	using DisplayModeStatusVisibility = VsmrRadarTypes::DisplayModeStatusVisibility;
	using DisplayModeSettings = VsmrRadarTypes::DisplayModeSettings;

	explicit CSMRRadar(bool insetsOnly = false, bool needRadarContent = false);
	bool IsInsetsOnly() const noexcept { return InsetsOnly; }
	std::string ShowInsetHostMenu();
	virtual ~CSMRRadar();
	static bool CanUnloadRuntimeCallbacks() noexcept;
	POINT ConvertCoordFromPositionToPixel(CPosition position);
	CPosition ConvertCoordFromPixelToPosition(POINT point);
	VsmrPerformance::Snapshot GetPerformanceSnapshot(
		std::uint32_t windowSeconds = 60,
		std::size_t maximumSeriesPoints = 240);
	void ResetPerformanceDiagnostics();
	bool HandleSmartGroundFunction(int functionId, const char* text, POINT point, RECT area);
	void ClearSmartGroundMenu() { SmartGroundRouteActions.Clear(); }
	void ForgetSmartGroundMenu(const std::string& callsign) { SmartGroundRouteActions.Forget(callsign); }
	void ResetSmartGroundInteraction();
	bool CancelSmartGroundGesture(HWND foreground);
	void ResetZoomDiagnostics() noexcept { ZoomTimings.Reset(); }
	void RecordZoomWheel(bool claimed, int delta, std::uint32_t messageAgeMs) noexcept
	{
		ZoomTimings.RecordWheel(claimed, delta, messageAgeMs);
	}
	std::string BuildPerformanceReportJson(
		std::uint32_t windowSeconds = 0,
		std::size_t maximumSeriesPoints = VsmrPerformance::MaximumFrameSamples);
	void MarkPerformanceRefreshReason(
		VsmrPerformance::FrameRefreshReason reason) noexcept;
	void SamplePerformanceResourcesIfDue(bool force = false);
	void PublishCrashRadarState(
		const char* radar = "main",
		const char* inset = nullptr) const noexcept;

	bool ReloadConfig(bool persistNormalization = true);
	bool ReloadProxyConfig(bool reloadProfiles);
	bool HasClockSensitiveTagRules() const;
	bool SetProfilesConfigPath(
		const std::string& path,
		std::string* errorText = nullptr,
		bool persistToAsr = true);
	void RefreshAfterAirportRunwayActivityChange();
	bool IsAppWindowDisplayed(int appWindowId) const;
	// Claim mouse input over the painted runtime menu and modeless Control
	// Center before a later-rendering plugin can activate covered objects.
	bool HandleOverlayMouseMessage(HWND sourceWindow, POINT screenPoint, UINT message);
	// Driven by a short-lived host-window timer while an inset snap cue animates.
	bool TickInsetSnapPreview();

private:
	// These collaborators implement tightly coupled rendering or same-screen
	// coordination. Named friends keep mutable radar state private from every
	// other consumer while avoiding public container accessors.
	friend class CInsetWindow;
	friend class VsmrControlCenterBridge;
	friend struct VsmrControlCenterSources;
	friend class VsmrControlCenterBridgeImpl;
	friend struct AvisoViewportState;
	friend struct VsmrRadarInteractionAccess;
	friend struct VsmrRadarPresetAccess;
	friend void ClearAvisoWheelRoutingState(bool cancelWindowInteractions);

	static std::map<std::string, std::string> vStripsStands;

	std::map<std::string, POINT> TagsOffsets;

	std::map<std::string, Patatoide_Points> Patatoides;

	int RadarViewZoomLevel = 0;
	std::map<std::string, CRimcas::RunwayStatus> LastMapRunwayStatuses;
	std::string LastMapActiveAirport;

	std::string DllPath;
	std::string DataPath;
	std::string ConfigPath;
	std::string mapsPath;
	std::unique_ptr<CCallsignLookup> Callsigns;
	std::map<std::string, std::unique_ptr<Gdiplus::Bitmap>> AircraftIcons;
	std::string IconsPath;
	std::map<std::string, AircraftSpec> AircraftSpecs;
	std::map<std::string, RealisticIconCacheEntry> RealisticIconBitmapCache;
	unsigned long long RealisticIconCacheFrame = 0;
	VsmrTags::DefinitionCache CompiledTagDefinitions;
	VsmrTagRendering::TextCache TagTextCache;
	mutable bool StructuredTagRulesCacheValid = false;
	mutable std::vector<StructuredTagColorRule> StructuredTagRulesCache;
	size_t AvisoGeoJsonFeatureCount = 0;
	size_t AvisoGeoJsonLabelCount = 0;
	std::shared_ptr<const std::vector<AvisoFeature>> AvisoGeoJsonFeatureSnapshot;
	std::shared_ptr<const std::vector<AvisoLabel>> AvisoGeoJsonLabelSnapshot;
	std::shared_ptr<const VsmrAviso::AvisoRenderScene> AvisoRenderSceneSnapshot;
	size_t AvisoGeoJsonSourceFeatureCount = 0;
	std::vector<AvisoGroup> AvisoRuntimeGroups;
	std::shared_ptr<const std::unordered_map<std::string, bool>> AvisoGroupVisibilitySnapshot;
	mutable std::mutex AvisoGroupMutex;
	std::atomic<unsigned long long> AvisoGroupGeneration{ 0 };
	mutable std::string AvisoGeoJsonResolvedAirport;
	mutable std::string AvisoGeoJsonResolvedDllPath;
	mutable std::string AvisoGeoJsonResolvedPath;
	std::unordered_map<std::string, std::string> AvisoGeoJsonOverridePaths;
	// Explicit automatic / bundled selections suspend the manual path without losing it.
	std::unordered_map<std::string, std::string> AvisoGeoJsonSourceModes;
	std::string ManualAvisoSource(const std::string& airport) const;
	std::string AvisoSourceMode(const std::string& airport) const;
	// A newer vSMR may own these airport-scoped ASR records.  Keep them
	// untouched instead of silently replacing them with this build's schema.
	std::unordered_set<std::string> UnsupportedInsetAsrStateAirports;
	std::string AvisoGeoJsonLoadedPath;
	std::string AvisoGeoJsonViewInitializedPath;
	fs::file_time_type AvisoGeoJsonLoadedWriteTime;
	std::string AvisoGeoJsonLoadedConfigRevision;
	unsigned long AvisoGeoJsonLastStatTick = 0;
	std::string AvisoGeoJsonLastFailedPath;
	fs::file_time_type AvisoGeoJsonLastFailedWriteTime;
	unsigned long AvisoGeoJsonLastFailedTick = 0;
	bool AvisoGeoJsonLastFailedWriteTimeValid = false;
	std::unique_ptr<VsmrAviso::AvisoViewportRenderer> AvisoNativeViewportRenderer;
	bool AvisoGeoJsonLoadAttempted = false;
	bool AvisoGeoJsonLoaded = false;
	bool AvisoGeoJsonRenderDisabled = false;
	std::string AvisoGeoJsonRenderDisabledPath;
	bool AvisoGeoJsonHasBounds = false;
	double AvisoGeoJsonMinLongitude = 0.0;
	double AvisoGeoJsonMinLatitude = 0.0;
	double AvisoGeoJsonMaxLongitude = 0.0;
	double AvisoGeoJsonMaxLatitude = 0.0;
	std::atomic<HWND> AvisoRefreshHostWindow{ nullptr };
	VsmrRadarInteraction::HoverPointer TagHoverPointer;
	std::atomic<bool> ShutdownRequested{ false };
	bool AvisoGeoJsonScrollSelected = false;
	bool AvisoViewsLinked = false;
	std::string ActiveAvisoPresetName;
	double PerfLastFrameMs = 0.0;
	double PerfLastAvisoMs = 0.0;
	double PerfLastTargetsMs = 0.0;
	double PerfLastRimcasMs = 0.0;
	double PerfLastTagsMs = 0.0;
	double PerfLastSrwMs = 0.0;
	double PerfLastAvisoInsetMs = 0.0;
	double PerfLastRdfMs = 0.0;
	double PerfLastInsetChromeMs = 0.0;
	AvisoLoadPerformance LastAvisoLoadPerformance;
	unsigned long PerfLastLogTick = 0;
	std::shared_ptr<const VsmrScene::RadarScene> CurrentRadarScene;
	std::array<std::shared_ptr<VsmrScene::RadarScene>, 2> RadarSceneBuffers;
	std::size_t RadarSceneBuildBufferIndex = 0;
	std::uint64_t RadarSceneFrameId = 0;
	double PerfLastSceneBuildMs = 0.0;
	VsmrPerformance::PerformanceDiagnostics PerformanceDiagnostics;
	VsmrPerformance::ZoomTimingWindow ZoomTimings;
	std::uint64_t PerformanceLastResourceSampleMilliseconds = 0;
	std::atomic<std::uint32_t> PendingPerformanceRefreshReasonMask{
		VsmrPerformance::RefreshReasonMask(VsmrPerformance::FrameRefreshReason::Initial) };
	bool PerformanceLastMainViewValid = false;
	double PerformanceLastMainViewMinLongitude = 0.0;
	double PerformanceLastMainViewMinLatitude = 0.0;
	double PerformanceLastMainViewMaxLongitude = 0.0;
	double PerformanceLastMainViewMaxLatitude = 0.0;

	std::map<int, bool> appWindowDisplays;

	std::map<std::string, CRect> tagAreas;
	std::map<std::string, CRect> tagCollisionAreas;
	std::unordered_map<std::string, CRect> targetAreas;
	std::map<std::string, double> TagAngles;
	std::map<std::string, int> TagLeaderLineLength;
	std::set<std::string> DetailedTagCallsigns;
	std::string TagBeingDragged;
	std::string SmartGroundDragCallsign;
	VsmrSmartGroundOverlay::RouteVisibility SmartGroundSelection;
	VsmrSmartGroundOverlay::Gesture SmartGroundGesture;
	VsmrSmartGroundList::Actions SmartGroundRouteActions;
	POINT SmartGroundGestureStart{};
	std::uint64_t SmartGroundSelectionRevision = 0;
	std::map<int, std::vector<CRect>> SmartGroundControls;
	struct StopClick
	{
		POINT start{};
		int viewport = -1;
		std::string callsign;
		ULONGLONG time = 0;
		bool released = false;
		std::uint64_t revision = 0;
	};
	StopClick SmartGroundStopClick;
	StopClick SmartGroundStopFailure;
	std::string SmartGroundStopMessage;
	std::string SmartGroundDragAnchor;
	CPosition SmartGroundDragPosition;
	POINT SmartGroundDragMousePoint{};
	std::string SmartGroundDragTarget;
	VsmrSmartGround::Snapshot SmartGroundDragPreview;
	std::uint64_t SmartGroundDragPreviewRevision = 0;
	bool SmartGroundDragPreviewComputed = false;
	std::string SmartGroundDragPreviewError;
	bool SmartGroundDragging = false;
	int SmartGroundDragViewport = 0;
	std::map<int, std::function<CPosition(POINT)>> SmartGroundUnproject;
	std::map<int, CRect> SmartGroundViewAreas;
	std::map<std::string, POINT> TagDragOffsetFromCenter;

	std::unique_ptr<CVsmrControlCenterDialog> VsmrControlCenterDialog;
	std::string TagDefinitionEditorType = "departure";
	bool TagDefinitionEditorDetailed = false;
	std::string TagDefinitionEditorDepartureStatus = "default";
	int TagDefinitionEditorSelectedLine = 0;
	static const int TagDefinitionEditorMaxLines = 4;

	bool isLVP = false;

	std::map<std::string, RECT> TimePopupAreas;

	std::map<std::string, RECT> MenuPositions;
	RuntimeMenuPopup ActiveRuntimeMenuPopup = RuntimeMenuPopup::None;
	std::vector<std::string> RecentAirports;
	std::string PendingGroundStatusCallsign;
	POINT RuntimeMenuPosition = { 14, 100 };
	bool RuntimeMenuPositionInitialized = false;
	bool RuntimeMenuStateLoaded = false;
	bool RuntimeMenuMinimized = false;
	bool InitialInsetStateRestorePending = false;
	bool InitialAvisoPlacementShared = false;
	CRect InitialInsetStateRestoreBounds = { 0, 0, 0, 0 };
	int InitialInsetStateRestoreStableFrames = 0;
	unsigned long InitialInsetStateRestoreBoundsChangedTick = 0;
	CRect RuntimeMenuArea = { 0, 0, 0, 0 };
	CRect RuntimeMenuPopupArea = { 0, 0, 0, 0 };
	CRect RuntimeMenuSecondaryPopupArea = { 0, 0, 0, 0 };
	struct RuntimeMenuHitTarget
	{
		int type = 0;
		std::string id;
		RECT area{};
	};
	std::vector<RuntimeMenuHitTarget> RuntimeMenuHitTargets;
	struct RuntimeMenuPointerPress
	{
		bool active = false;
		bool dragging = false;
		int button = 0;
		RuntimeMenuHitTarget target;
		POINT startPoint{};
	};
	RuntimeMenuPointerPress RuntimeMenuPress;
	int RuntimeMenuPopupScrollOffset = 0;
	std::string RuntimeMenuGroupFolder;
	int RuntimeMenuGroupFolderTop = 0;
	int RuntimeMenuGroupFolderScroll = 0;
	bool ShowNorthIndicator = true;
	bool KeepAvisoWindowPlacement = true;
	POINT NorthIndicatorOffset = { -1, -1 };
	void LoadNorthIndicatorStateFromAsr();
	void SaveNorthIndicatorStateToAsr();
	bool UiUseDayColorTheme = false;
	std::string AvisoColorPalette = "light";
	std::string AvisoPreferredColorPalette = "light";
	mutable VsmrAviso::PaletteCache AvisoPalettes;
	std::string AvisoAppliedPaletteGeneration;
	std::string UnsavedPaletteAirport, UnsavedProfileAirport;
	std::map<std::string, std::string> AvisoPaletteByAirport;
	COLORREF AvisoDarkBackgroundColor = RGB(67, 74, 79);
	COLORREF AvisoLightBackgroundColor = RGB(67, 74, 79);
	COLORREF AvisoRealBackgroundColor = RGB(67, 74, 79);
	std::array<double, 3> AvisoBackgroundOpacities{ 1.0, 1.0, 1.0 };
	bool RuntimeMenuPaintOnly = false;
	POINT RuntimeMenuDcOrigin{};
public:
	enum class RuntimeInlineEditKind { None, Airport, Preset };
	RuntimeInlineEditKind RuntimeInlineEditType = RuntimeInlineEditKind::None;
	std::wstring RuntimeInlineEditText;
	size_t RuntimeInlineEditCursor = 0;
	size_t RuntimeInlineEditAnchor = 0;
	RECT RuntimeInlineEditArea{};
	std::uint64_t RuntimeInlineEditCaretTick = 0;
	void StartRuntimeInlineEdit(RuntimeInlineEditKind kind, RECT area, const std::string& value);
	void FinishRuntimeInlineEdit(bool accept);
	bool HandleRuntimeInlineEditKey(WPARAM key);
	void PlaceRuntimeInlineEditCaret(int logicalX, bool selectAll);
	void DrawRuntimeInlineEdit(HDC dc);
	HWND RuntimeInlineEditHostWindow() const noexcept
	{
		return AvisoRefreshHostWindow.load(std::memory_order_acquire);
	}
private:
	CFont RuntimeOverlayFont;
	CFont RuntimeMenuActionFont;
	bool AirportPositionsCacheValid = false;
	std::vector<CachedRunwayGeometry> CachedRunwayGeometries;
	bool CachedRunwayGeometryValid = false;
	std::string CachedRunwayAirport;
	std::string CachedRunwayProfile;
	bool CachedRunwayIsLvp = false;
	unsigned long RunwayStatusLastRefreshTick = 0;
	std::string RunwayStatusLastAirport;
	VsmrAviso::AirportRunwayActivity AirportRunwayActivity;
	mutable std::string RunwayVisibilityRuleError;
	mutable std::string RunwayVisibilityDiagnostic;
	mutable std::map<std::string, VsmrAviso::RunwayVisibilityMemory> RunwayVisibilityByAirport;

	std::map<std::string, std::chrono::steady_clock::time_point> RecentlyAutoMovedTags;

	std::unique_ptr<CRimcas> RimcasInstance;
	std::unique_ptr<CConfig> CurrentConfig;

	std::map<int, std::unique_ptr<Gdiplus::Font>> customFonts;
	std::map<int, std::unique_ptr<CInsetWindow>> appWindows;
	ULONG_PTR m_gdiplusToken = 0;
	const bool InsetsOnly;
	const bool HostNeedsRadarContent;
	unsigned int InsetHostRefreshPhasesSeen = 0;
	int currentFontSize = 1;

	std::map<std::string, CPosition> AirportPositions;

	//----
	// Tag types
	//---

	enum TagTypes { Departure, Arrival, Airborne, Uncorrelated };


	std::string ActiveAirport = "EGKK";
	bool ActiveAirportChosen = false;
	bool WeatherAllAirports = true;
	std::set<std::string> OtherFirWeatherStations;
	char CrashActiveProfile[96] = "unavailable";
	mutable char CrashLastAirport[16]{};
	mutable char CrashLastProfile[96]{};
	mutable char CrashLastRadar[96]{};
	mutable char CrashLastInset[96]{};

	void InvalidateAirportPositionCache();
	void InvalidateRunwayGeometryCache();
	void EnsureAirportPositionCache();
	void EnsureRunwayGeometryCache();
	void RefreshRunwayStatuses(bool force);
	bool ApplyRunwayGroupVisibility(std::vector<AvisoGroup>& groups) const;
	void SyncRunwayGroups();
	void RefreshRimcasRunwayMonitoring();
	VsmrTargetRendering::IconCacheCallbacks CreateTargetIconCacheCallbacks();
	struct RefreshPerformance;
	using RefreshStageCallback = std::function<void(const char*)>;
	bool PrepareRefreshPhase(HDC hDC, int phase);
	void RefreshSectorMap(RefreshPerformance& performance, const RefreshStageCallback& setRefreshStage);
	void PrepareRefreshInsetLayout(CRect& insetLayoutBounds);
	std::shared_ptr<const VsmrScene::RadarScene> BuildRefreshSceneAndRenderAviso(
		HDC hDC, Gdiplus::Graphics& graphics, RefreshPerformance& performance,
		const RefreshStageCallback& setRefreshStage);
	void RenderClosedRunwayOverlays(
		Gdiplus::Graphics& graphics, const RefreshStageCallback& setRefreshStage);
	void RenderSmartGroundRoute(Gdiplus::Graphics& graphics, const VsmrScene::RadarScene* scene, const RECT& area);
	void RenderSmartGroundRouteProjected(Gdiplus::Graphics& graphics, const VsmrScene::RadarScene* scene, const RECT& area, int viewportId,
		const std::function<POINT(const CPosition&)>& project, const std::function<CPosition(POINT)>& unproject);
	bool HandleSmartGroundMove(int objectType, const char* objectId, POINT point, RECT area, bool released);
	bool HandleSmartGroundClick(int objectType, const char* objectId, POINT point, RECT area, int button);
	bool OpenSmartGroundAircraftMenu(const std::string& callsign, POINT point, RECT area);
	void BeginSmartGroundGesture(int objectType, const char* objectId, POINT point, int button);
	void ClearSmartGroundDrag();
	bool SmartGroundOwnsPoint(int viewportId, POINT point);
	void TrackStopClick(UINT message, POINT point, bool overMenu);
	std::string StopNear(int viewport, POINT point) const;
	bool AssignStopNear(const StopClick& click);
	bool HideSmartGroundRouteAt(POINT point);
	bool SmartGroundConsumeLeftUp = false;
	void UpdateSmartGroundDragPreview(const VsmrSmartGround::Snapshot& snapshot);
	void RenderRefreshTargets(
		Gdiplus::Graphics& graphics, CDC& dc, const RECT& radarArea,
		const VsmrScene::RadarScene* frameScene, RefreshPerformance& performance,
		const RefreshStageCallback& setRefreshStage);
	void RenderRefreshRimcasPanels(
		CDC& dc, const VsmrScene::RadarScene* frameScene, RefreshPerformance& performance,
		const RefreshStageCallback& setRefreshStage);
	void DeconflictRefreshTags(
		const VsmrScene::RadarScene* frameScene, RefreshPerformance& performance,
		const RefreshStageCallback& setRefreshStage);
	void RenderRefreshInsets(
		HDC hDC, Gdiplus::Graphics& graphics, RefreshPerformance& performance,
		const RefreshStageCallback& setRefreshStage);
	void RenderRefreshTagsAndRdf(
		HDC hDC, Gdiplus::Graphics& graphics, CDC& dc, RefreshPerformance& performance,
		const RefreshStageCallback& setRefreshStage);
	void RecordRefreshPerformance(
		const VsmrScene::RadarScene* frameScene, RefreshPerformance& performance);


public:
	inline std::string getActiveAirport() const {
		return ActiveAirport;
	}
	std::vector<std::string> GetOpenWeatherAirports() const;
	const std::string& GetDllPath() const noexcept { return DllPath; }
	const std::string& GetDataPath() const noexcept { return DataPath; }
	const CConfig* GetConfiguration() const noexcept { return CurrentConfig.get(); }
	const std::string& GetIconsPath() const noexcept { return IconsPath; }
	std::string LookupCallsignName(const std::string& code) const
	{
		return Callsigns != nullptr ? Callsigns->getCallsign(code) : std::string();
	}

	std::string setActiveAirport(
		std::string value,
		bool switchInsetContext = true,
		bool syncControlCenter = true);

	inline bool TryGetActiveAirportPosition(CPosition& outPosition) const
	{
		auto airportIt = AirportPositions.find(ActiveAirport);
		if (airportIt == AirportPositions.end())
			return false;
		outPosition = airportIt->second;
		return true;
	}

	//---GenerateTagData--------------------------------------------

	static void GenerateTagData(VsmrTags::TokenValues& TagReplacingMap, const CRadarTarget& Rt, const CFlightPlan& fp, bool isASEL, bool isAcCorrelated, bool isProMode, int TransitionAltitude, const std::string& ActiveAirport, const std::string& stableCallsign = "", const CdmPilotData* capturedCdmData = nullptr, const int* capturedPreviousFlightLevel = nullptr);
	using TagReplacingMap = VsmrTags::TokenValues;

	//---IsCorrelatedFuncs---------------------------------------------

	CorrelationSettings BuildCorrelationSettings() const;
	bool IsCorrelatedWithSettings(CFlightPlan fp, CRadarTarget rt, const CorrelationSettings& settings) const;
	virtual bool IsCorrelated(CFlightPlan fp, CRadarTarget rt);
	DisplayModeSettings GetActiveDisplayModeSettings() const;
	bool IsWithinAirborneDisplayLimits(int reportedGs, int pressureAltitudeFt, const DisplayModeSettings& settings) const;
	bool ShouldDisplayTargetForDisplayMode(CFlightPlan fp, bool acIsCorrelated, int reportedGs, int pressureAltitudeFt, bool targetOnRunway, const DisplayModeSettings& settings, const CdmPilotData* capturedCdmData) const;

	//---LoadCustomFont--------------------------------------------

	virtual void LoadCustomFont();

	//---LoadProfile--------------------------------------------

	virtual void LoadProfile(
		std::string profileName,
		bool saveOutgoingState = true,
		bool persistNormalization = true);
	void EnsureTargetGroundStatusColorEntries(bool persistChanges = true);
	bool EnsureVsmrControlCenterWindowCreated();
	void OpenVsmrControlCenterWindow();
	void OpenVsmrControlCenterWindow(const std::string& pageName);
	void CloseVsmrControlCenterWindow();
	void DestroyVsmrControlCenterWindow();
	void OnVsmrControlCenterWindowClosed();
	std::vector<std::string> GetOrderedProfileNamesForUi() const;
	std::string GetActiveProfileNameForEditor() const;
	bool SetActiveProfileForEditor(const std::string& name, bool persistToDisk);
	void RestoreActiveProfileFromAsr();
	void SaveActiveProfileToAsr();
	std::vector<DisplayModeSettings> GetProfileDisplayModesForEditor(const std::string& profileName) const;
	std::string GetActiveProfileDisplayModeForEditor(const std::string& profileName) const;
	bool SetProfileDisplayModeActiveForEditor(const std::string& profileName, const std::string& modeName);
	std::vector<std::string> GetTagDefinitionTokens() const;
	std::string NormalizeTagDefinitionType(const std::string& type) const;
	std::string TagDefinitionTypeLabel(const std::string& type) const;
	std::string NormalizeTagDefinitionDepartureStatus(const std::string& status) const;
	std::string TagDefinitionDepartureStatusLabel(const std::string& status) const;
	std::vector<std::string> GetTagDefinitionStatusesForType(const std::string& type) const;
	bool IsTagDefinitionStatusAllowedForType(const std::string& type, const std::string& status) const;
	bool GetTagRoundedCornersEnabledForEditor() const;
	bool GetTagFitBackgroundToText() const;
	bool GetTagDefinitionDetailedSameAsDefinition() const;
	bool SetTagDefinitionDetailedSameAsDefinition(bool sameAsDefinition, bool persistToDisk);
	bool GetTagDefinitionDetailedSameAsDefinition(const std::string& type, const std::string& status) const;
	bool SetTagDefinitionDetailedSameAsDefinition(const std::string& type, const std::string& status, bool sameAsDefinition, bool persistToDisk);
	void GetTagDefinitionEditorContext(std::string& type, bool& detailed, std::string& status) const;
	void SetTagDefinitionEditorContext(const std::string& type, bool detailed, const std::string& status);
	std::string GetTagEditorTargetColorPath() const;
	std::string GetTagEditorLabelColorPath() const;
	bool GetTagDefinitionArray(std::string type, bool detailed, rapidjson::Value*& outArray, bool createIfMissing, const std::string& departureStatus = "default");
	std::vector<std::string> GetTagDefinitionLineStrings(std::string type, bool detailed, int maxLines, bool createIfMissing, const std::string& departureStatus = "default");
	void SetTagDefinitionLineString(std::string type, bool detailed, int lineIndex, const std::string& lineText, const std::string& departureStatus = "default");
	void InsertTagDefinitionTokenIntoLine(const std::string& token, bool makeBold = false);
	VsmrTags::TokenValues BuildTagDefinitionPreviewMap(const std::string& type);
	std::vector<std::string> BuildTagDefinitionPreviewLines();
	std::vector<std::string> BuildTagDefinitionPreviewLinesForContext(const std::string& type, bool detailed, const std::string& departureStatus);
	void SaveTagDefinitionConfig();
	std::string NormalizeTargetIconStyle(const std::string& style) const;
	std::string GetActiveTargetIconStyle() const;
	bool SetActiveTargetIconStyle(const std::string& style, bool persistToDisk);
	std::string NormalizeSmallTargetIconBoostResolutionPreset(const std::string& preset) const;
	std::string GetSmallTargetIconBoostResolutionPreset() const;
	bool SetSmallTargetIconBoostResolutionPreset(const std::string& preset, bool persistToDisk);
	double GetSmallTargetIconBoostResolutionScale() const;
	double GetDisplayScale() const;
	void RefreshDisplayScale();
	double AppliedDisplayScale = 0.0;
	std::vector<std::string> GetAvailableTagFonts() const;
	int GetActiveLabelFontSize() const;
	bool SetActiveLabelFontSize(int size, bool persistToDisk);
	std::string GetActiveTagFontName() const;
	bool SetActiveTagFontName(const std::string& fontName, bool persistToDisk);
	std::string NormalizeStructuredRuleSource(const std::string& source) const;
	std::string NormalizeStructuredRuleToken(const std::string& source, const std::string& token) const;
	std::string NormalizeStructuredRuleCondition(const std::string& source, const std::string& condition) const;
	std::string NormalizeStructuredRuleTagType(const std::string& tagType) const;
	std::string NormalizeStructuredRuleStatus(const std::string& status) const;
	std::string NormalizeStructuredRuleDetail(const std::string& detail) const;
	const std::vector<StructuredTagColorRule>& GetStructuredTagColorRules() const;
	bool SetStructuredTagColorRules(const std::vector<StructuredTagColorRule>& rules, bool persistToDisk);
	Gdiplus::Bitmap* GetAircraftIcon(const std::string& acType);
	void TrimRealisticIconBitmapCache(const std::string& protectedCacheKey, unsigned long long cacheFrame);
	Gdiplus::Bitmap* GetCachedRealisticIconBitmap(
		const std::string& iconType,
		Gdiplus::Bitmap* sourceBitmap,
		UINT sourceWidth,
		UINT sourceHeight,
		bool applyTint,
		const Gdiplus::Color& tintColor,
		double drawW,
		double drawH,
		unsigned long long cacheFrame,
		int& outDrawW,
		int& outDrawH,
		std::string& outCacheKey);
	RealisticIconCacheEntry* GetCachedRotatedRealisticIconBitmap(
		const std::string& scaledCacheKey,
		Gdiplus::Bitmap* scaledBitmap,
		int scaledWidth,
		int scaledHeight,
		double rotationDeg,
		unsigned long long cacheFrame);
	void LoadAircraftSpecs();
	void InvalidateStructuredTagRuleCache();

	//---OnAsrContentLoaded--------------------------------------------

	virtual void OnAsrContentLoaded(bool Loaded);
	bool LoadInsetStateFromAsrForAirport(const std::string& airport, bool allowLegacyFallback);
	void SaveInsetStateToAsrForAirport(const std::string& airport);
	void ResetInsetWindowState(int appWindowId, bool preserveVisibility = true);
	void ResetAllInsetWindowStates(bool preserveVisibility = true);

	//---OnAsrContentToBeSaved------------------------------------------

	virtual void OnAsrContentToBeSaved();

	//---OnRefresh------------------------------------------------------

	virtual void OnRefresh(HDC hDC, int Phase);
	std::shared_ptr<const VsmrScene::RadarScene> BuildRadarScene(
		bool lowVisibilityProcedures,
		double* outRimcasMilliseconds = nullptr);
	const VsmrScene::RadarScene* GetCurrentRadarScene() const noexcept;
	void SyncRuntimeMenuControlCenter(const std::string& reason = "runtime");
	bool HandleRuntimeCdmClick(const char* id, int button);
	bool HandleRuntimeDatalinkClick(const char* id, RECT area);
	bool HandleRuntimeListClick(const char* id);
	bool HandleRuntimeInsetClick(const char* id);
	bool HandleRuntimePresetClick(const char* id, RECT area);
	struct RuntimeMenuPopupRenderer;
	void RenderRuntimeMenu(HDC hDC, Gdiplus::Graphics& graphics);
	void RepaintRuntimeMenuAfterHost(HWND window) noexcept;
	void ProtectRuntimeMenuDuringHostPaint(HWND window, HDC eraseDc = nullptr) const noexcept;
	void AddRuntimeMenuObject(int type, const char* id, RECT area, bool movable, const char* message);
	bool HandleRuntimeMenuClick(int objectType, const char* objectId, POINT point, RECT area,
		int button, bool fromHostScreenObject = false);
	bool HandleRuntimeMenuMove(int objectType, const char* objectId, POINT point, RECT area, bool released);
	void CloseRuntimeMenuPopup();
	void LoadRuntimeMenuState();
	void SaveRuntimeMenuMinimizedToAsr();
	void PublishSharedRuntimeMenuPosition(bool persist);
	std::string DetectDefaultAirportFromAviso() const;
	std::string ResolveAvisoGeoJsonPathForAirport(const std::string& airport) const;
	std::string GetAvisoGeoJsonEditorPathForAirport(const std::string& airport) const;
	bool ApplyAvisoUserOverrides(const std::string& path, rapidjson::Document& document,
		std::string& error) const;
	bool MergeAutomaticLfpgLvp(const std::string& path, const std::string& source,
		rapidjson::Document& document, std::string& error) const;
	std::string GetAvisoDefaultSource(const std::string& path, std::string& error) const;
	std::string GetAvisoOverridesRevision(bool forceRefresh = false) const;
	void SetAvisoGeoJsonOverrideForAirport(const std::string& airport, const std::string& path,
		const std::string& mode = {});
	bool EnsureAvisoGeoJsonLoaded(
		const std::string& path,
		bool retainPreviousOnFailure = true);
	bool ForceReloadAvisoGeoJson();
	std::vector<AvisoGroup> GetAvisoGroups(bool includeOtherPalettes = false) const;
	void SaveAvisoGroupChoices();
	void ResetAirportPreferenceCache();
	void ReportUnsavedPreference(const char* setting, const std::string& reason);
	void ApplyGlobalAvisoPalette(const std::string& palette);
	void RestoreAirportPalette(bool includeLegacy);
	bool LoadAvisoGeoJsonSource(const std::string& path, bool retainPreviousOnFailure);
	std::shared_ptr<const std::unordered_map<std::string, bool>> GetAvisoGroupVisibilitySnapshot(
		unsigned long long* outGeneration = nullptr) const;
	bool GetAvisoRenderSnapshots(
		std::shared_ptr<const std::vector<AvisoFeature>>& outFeatures,
		std::shared_ptr<const std::vector<AvisoLabel>>& outLabels,
		std::shared_ptr<const std::unordered_map<std::string, bool>>& outGroupVisibility,
		unsigned long long& outGeneration,
		std::shared_ptr<const VsmrAviso::AvisoRenderScene>* outScene = nullptr) const;
	bool ApplyAvisoGroupMembershipSnapshot(
		const rapidjson::Value& aviso,
		std::string* outError = nullptr);
	bool SetAvisoGroupVisibility(const std::string& groupId, bool visible);
	bool ToggleAvisoGroupVisibility(const std::string& groupId, bool* outVisible = nullptr);
	bool SetAvisoGroupVisibilities(const std::vector<std::pair<std::string, bool>>& visibility,
		bool rememberManualChoices = true);
	bool UpdateAvisoGroups(const std::vector<AvisoGroup>& groups);
	std::string GetAvisoColorPalette() const;
	std::string GetSelectedArrivalStandKey();
	std::pair<std::string, std::string> GetGlobalAvisoPalette() const;
	void DrawAvisoBackground(Gdiplus::Graphics& graphics, const RECT& area) const;
	std::vector<std::string> GetAvailableAvisoColorPalettes(const std::string& airport) const;
	bool EnsureAvisoColorPaletteAvailable(bool persistToAsr = true);
	bool SetAvisoColorPalette(const std::string& palette, bool persistToAsr = true);
	std::string GetUiColorTheme() const;
	bool SetUiColorTheme(const std::string& theme, bool persistToAsr = true);
	void InvalidateAvisoGroupRendering();
	void ClearAvisoGeoJsonRasterCache();
	CRect ResolveMainAvisoRenderArea();
	COLORREF GetAvisoBackgroundColor() const noexcept;
	Gdiplus::Color GetAvisoRasterBackgroundColor() const noexcept;
	void RenderAvisoGeoJson(HDC hDC, Gdiplus::Graphics& graphics);
	void BeginShutdown();
	bool IsShutdownRequested() const;
	void RequestRefreshFromWorker();
	bool PrewarmAvisoForActiveAirport();
	std::vector<AvisoPreset> GetAvisoPresets() const;
	std::string GetDefaultAvisoPresetName() const;
	std::string GetActiveAvisoPresetName() const;
	bool SaveAvisoPreset(
		const std::string& requestedName,
		bool overwriteExisting,
		std::string* outSavedName = nullptr,
		std::optional<bool> linkedMovementOverride = std::nullopt);
	bool LoadAvisoPreset(const std::string& name);
	bool RenameAvisoPreset(
		const std::string& oldName,
		const std::string& newName,
		std::optional<bool> linkedMovementOverride = std::nullopt);
	bool DuplicateAvisoPreset(const std::string& sourceName, const std::string& requestedName, std::string* outSavedName = nullptr);
	bool DeleteAvisoPreset(const std::string& name);
	bool SetDefaultAvisoPreset(const std::string& name);
	bool ClearDefaultAvisoPreset();
	bool ApplyDefaultAvisoPresetIfConfigured();
	void ResetAvisoPresetStateForActiveAirport(bool applyDefaultPreset = true);
	void ActivateNoAvisoPreset();
	bool UpdateActiveAvisoPreset();
	bool ResetActiveAvisoPreset();
	bool SetActiveAvisoPresetLinkedMovement(bool linked);
	bool IsAvisoPresetLinkedMovementEnabled() const;
	void SyncLinkedAvisoSecondaryToMainView();
	void RenderTags(Graphics& graphics, CDC& dc);

	//---OnClickScreenObject-----------------------------------------

	virtual void OnClickScreenObject(int ObjectType, const char * sObjectId, POINT Pt, RECT Area, int Button);
	void OnClickScreenObjectImpl(int ObjectType, const char * sObjectId, POINT Pt, RECT Area, int Button);

	//---OnButtonDownScreenObject-------------------------------------

	virtual void OnButtonDownScreenObject(int ObjectType, const char * sObjectId, POINT Pt, RECT Area, int Button);

	//---OnButtonUpScreenObject---------------------------------------

	virtual void OnButtonUpScreenObject(int ObjectType, const char * sObjectId, POINT Pt, RECT Area, int Button);

	//---OnMoveScreenObject---------------------------------------------

	virtual void OnMoveScreenObject(int ObjectType, const char * sObjectId, POINT Pt, RECT Area, bool Released);

	//---OnOverScreenObject---------------------------------------------

	virtual void OnOverScreenObject(int ObjectType, const char * sObjectId, POINT Pt, RECT Area);
	bool HandleInsetSetCursor(HWND hwnd);
	bool CanHoverTags(POINT point, const CInsetWindow* inset = nullptr);
	bool HasDetailedTags() const;
	void CancelTagDrag();
	bool HandleAvisoMouseWheel(HWND hwnd, WPARAM wParam, LPARAM lParam);
	bool HandleAvisoMouseWheelAtScreenPoint(POINT screenPoint, int wheelDelta, HWND sourceHwnd);
	void CancelInsetWindowInteractions();

	//---OnCompileCommand-----------------------------------------

	virtual bool OnCompileCommand(const char * sCommandLine);

	//---OnRadarTargetPositionUpdate---------------------------------------------

	virtual void OnRadarTargetPositionUpdate(CRadarTarget RadarTarget);

	//---OnFlightPlanDisconnect---------------------------------------------

	virtual void OnFlightPlanDisconnect(CFlightPlan FlightPlan);

	//---Haversine---------------------------------------------
	// Heading in deg, distance in m
	const double PI = SMRGeometry::Pi;

	virtual CPosition Haversine(CPosition origin, double heading, double distance);
	virtual double Haversine(CPosition origin, CPosition dest);

	//---GetZoomLevelFromCrossDistance-----------------------------
	int maxZoomLevel = 14;
	virtual int getZoomLevelFromCrossDistance(double crossDistance);

	//---getIntFromCategory-------------------------------------------
	virtual int getIntFromCategory(std::string category);

	//---GetBottomLine---------------------------------------------

	virtual std::string GetBottomLine(const char * Callsign);

	//---OnFunctionCall-------------------------------------------------

	virtual void OnFunctionCall(int FunctionId, const char * sItemString, POINT Pt, RECT Area);

	//---OnAsrContentToBeClosed-----------------------------------------

	void EuroScopePlugInExitCustom();

	virtual void OnAsrContentToBeClosed(void);
};
