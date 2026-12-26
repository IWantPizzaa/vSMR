#pragma once
#include "EuroScopePlugIn.h"
#include "plugin/PluginMetadata.hpp"
#include "plugin/SmartGroundListLogic.hpp"
#include "insets/TimerCountdownState.hpp"
#include "insets/ProxyTimerState.hpp"
#include "aircraft/StandArrival.hpp"
#include "datalink/ProxyDatalinkView.hpp"
#include "platform/windows/network/HttpHelper.hpp"
#include "datalink/CpdlcSettingsDialog.hpp"
#include "datalink/DatalinkDialog.hpp"
#include <string>
#include <algorithm>
#include "radar/RadarUiSupport.hpp"
#include "Mmsystem.h"
#include <chrono>
#include <cstdint>
#include <thread>
#include <condition_variable>
#include <ctime>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <vector>
#include "radar/RadarScreen.hpp"
#include "shared/logging/Logger.hpp"

class VsmrPluginCommandHandler;
struct ESB_Api_v1;

using namespace EuroScopePlugIn;

struct DatalinkControlState
{
	bool connected = false;
	bool degraded = false;
	bool remoteSession = false;
	bool connecting = false;
	bool pollInProgress = false;
	bool controllerConnected = false;
	// DMAN polls PINEDE for this station: vSMR neither polls nor sends
	bool yieldedToDman = false;
	// The EuroScope callsign PINEDE knows this station by
	std::string logonCallsign;
	bool hasKey = false;
	std::string serverUrl;
	bool cdmBridgeLoaded = false;
	bool cdmBridgeReady = false;
	std::string activeAirport;
	std::string aliasPath;
	std::string statusMessage;
};

struct WorkerQueueSnapshot
{
	std::size_t networkWorkers = 0;
	std::size_t networkQueued = 0;
	std::size_t networkInFlight = 0;
	bool weatherWorkerRunning = false;
	std::size_t weatherQueued = 0;
	std::size_t weatherInFlight = 0;
};

class CSMRPlugin :
	public EuroScopePlugIn::CPlugIn
{
public:
	CSMRPlugin();
	virtual ~CSMRPlugin();
	const TimerCountdownState& GetTimerCountdowns() const { return TimerCountdowns; }
	void ChangeTimerCountdown(int durationMinutes, bool reset);
	bool HighlightArrivalStandEnabled() const { return HighlightArrivalStand; }
	bool ResetStatusAtStandEnabled() const { return ResetStatusAtStand; }
	void SetStandOptions(bool highlight, bool reset);

	DatalinkControlState GetDatalinkControlState() const;
	bool UpdateDatalinkKey(const std::string& key, std::string& error);
	bool ConnectDatalink(std::string& error);
	bool DisconnectDatalink(std::string& error);
	bool PollDatalink(std::string& error);
	bool EditDatalinkCredentials(std::string& error);
	static std::string GetActiveProfilesConfigPath(
		bool* selectionClaimed = nullptr);
	static void PublishActiveProfilesConfigPath(
		const std::string& path,
		bool claimSelection);
	bool TryGetSharedRuntimeMenuPosition(POINT& position);
	void SetSharedRuntimeMenuPosition(POINT position, bool persist);
	bool QueueNetworkJob(std::function<void()> job);
	void StopNetworkWorkers();
	void StopWeatherFetchWorker();
	WorkerQueueSnapshot GetWorkerQueueSnapshot();

	//---OnCompileCommand------------------------------------------

	virtual bool OnCompileCommand(const char * sCommandLine);

	//---OnFunctionCall------------------------------------------

	virtual void OnFunctionCall(int FunctionId, const char * sItemString, POINT Pt, RECT Area);

	//---OnGetTagItem------------------------------------------

	virtual void OnGetTagItem(CFlightPlan FlightPlan, CRadarTarget RadarTarget, int ItemCode, int TagData, char sItemString[16], int * pColorCode, COLORREF * pRGB, double * pFontSize);

	//---OnFlightPlanControllerAssignedDataUpdate-------------------

	void OnFlightPlanControllerAssignedDataUpdate(CFlightPlan FlightPlan, int DataType) override;
	void OnFlightPlanFlightPlanDataUpdate(CFlightPlan FlightPlan) override;
	void OnRadarTargetPositionUpdate(CRadarTarget RadarTarget) override;

	//---OnFlightPlanDisconnect------------------------------------------

	virtual void OnFlightPlanDisconnect(CFlightPlan FlightPlan);

	//---OnTimer------------------------------------------

	virtual void OnTimer(int Counter);
	void OnTimerImpl(int Counter);

	//---OnNewMetarReceived------------------------------------------

	virtual void OnNewMetarReceived(const char* sStation, const char* sFullMetar);

	//---OnAirportRunwayActivityChanged-----------------------------

	void OnAirportRunwayActivityChanged() override;

	//---OnControllerPositionUpdate/Disconnect----------------------

	void OnControllerPositionUpdate(CController Controller) override;
	void OnControllerDisconnect(CController Controller) override;

	//---OnRadarScreenCreated------------------------------------------

	virtual CRadarScreen * OnRadarScreenCreated(const char * sDisplayName, bool NeedRadarContent, bool GeoReferenced, bool CanBeSaved, bool CanBeCreated);

private:
	bool HighlightArrivalStand = true;
	bool ResetStatusAtStand = true;
	std::string SelectedStandCallsign;
	std::uint64_t StandReportSerial = 0;
	std::map<std::string, std::uint64_t> StandPositionReports;
	VsmrStand::ArrivalTracker StandArrivals;
	struct StandCatalogEntry
	{
		std::shared_ptr<const std::vector<VsmrStand::Zone>> zones;
		std::uint64_t nextAttempt = 0;
		bool inFlight = false;
	};
	std::mutex StandCatalogMutex;
	std::map<std::string, StandCatalogEntry> StandCatalogs;
	void QueueStandCatalog(const std::string& airport, const std::string& dataPath);
	void UpdateArrivalsAtStands();
	void RefreshDatalinkStation();
	void RefreshDatalinkDmanYield();
	TimerCountdownState TimerCountdowns;
	std::uint64_t TimerAlarmRetryUntil = 0;
	ProxyTimerState ProxyTimers;
	ProxyDatalinkView ProxyDatalink;
	bool DatalinkProxyClient = false;
	bool SharedRuntimeMenuPositionLoaded = false;
	bool SharedRuntimeMenuPositionKnown = false;
	POINT SharedRuntimeMenuPosition = {};
	// Also publishes vsmr/dcl through bridgeApi, this tick's VsmrPluginBridge::BeginTick
	void SynchronizeProxyDatalink(const ESB_Api_v1* bridgeApi);
	void SynchronizeProxyRuntime();
	std::map<std::string, std::string> ProxyRootRevisions;
	std::map<std::string, std::string> ProxyFailedConfigRevisions;
	friend class VsmrPluginCommandHandler;
	friend bool VsmrShutdownPlugin();

	bool WriteDiagnosticsReport(
		std::string& reportPath,
		std::string& error);
	void ResetDatalinkRuntime();
	void LoadDatalinkSettings();
	void ResetDatalinkProfileSource();
	void PersistDatalinkSettings();
	void PrepareDatalinkRuntimeForExit();
	bool HandleLanguageFunctionCall(int functionId, const char* itemString, RECT area);
	bool HandleReleasedFunctionCall(int functionId, POINT point, RECT area);
	bool HandleHoldingPointFunctionCall(
		int functionId,
		const char* itemString,
		RECT area);
	bool HandleSmartGroundRouteFunctionCall(int functionId, const char* itemString, RECT area);
	void ForgetSmartGroundRouteMenus(const std::string& callsign);
	VsmrSmartGroundList::Actions SmartGroundRouteActions;
	std::mutex SmartGroundRouteActionsMutex;
	void HandleDatalinkFunctionCall(
		int functionId,
		const char* itemString,
		RECT area);
	void ForgetDatalinkFlightPlan(const std::string& callsign);
	void RunDatalinkTimerCycle();
	void LoadHoldingPointCatalog(const std::string& path);
	void NetworkWorkerMain();
	void QueueWeatherFetch(const std::string& station);
	void WeatherFetchThreadMain();
	void RefreshControllerDependentOverlays();

	// Shared network worker state
	std::mutex NetworkWorkerMutex;
	std::condition_variable NetworkWorkerCondition;
	std::vector<std::thread> NetworkWorkers;
	std::deque<std::function<void()>> NetworkJobs;
	std::size_t NetworkWorkerThreadsRunning = 0;
	std::size_t NetworkJobsInFlight = 0;
	std::atomic<bool> NetworkCancellationRequested{ false };
	bool NetworkWorkersStopping = false;

	// METAR fallback worker state
	std::mutex WeatherFetchMutex;
	std::condition_variable WeatherFetchCondition;
	std::thread WeatherFetchThread;
	std::atomic<bool> WeatherFetchCancellationRequested{ false };
	bool WeatherFetchStop = false;
	bool WeatherWorkerRunning = false;
	std::deque<std::string> WeatherFetchQueue;
	std::size_t WeatherFetchesInFlight = 0;
	std::set<std::string> WeatherFetchQueued;
	std::map<std::string, std::time_t> WeatherLastAttemptUtc;
	bool AtisFetchQueued = false;
	std::time_t AtisLastAttemptUtc = 0;
};

// Called by the runtime ABI when EuroScope unloads the plug-in. Returns true
// only after every radar screen has already released itself and the plug-in
// instance has been deleted, as required by the EuroScope SDK contract.
bool VsmrShutdownPlugin();

