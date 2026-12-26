#include <Windows.h>
#include <objidl.h>

#include "SmartGroundAlertTests.hpp"
#include "smart_ground/SmartGroundEngine.hpp"
#include "smart_ground/TagAlerts.hpp"
#include "config/RuntimeConfig.hpp"

#include <fstream>
#include <unordered_set>

std::vector<std::string> RunSmartGroundAlertTests(const std::filesystem::path& repositoryRoot)
{
	std::vector<std::string> failures;
	const auto expect = [&](bool condition, const char* message) { if (!condition) failures.push_back(message); };
	using namespace VsmrSmartGround;
	Engine engine;
	std::string loadError;
	expect(engine.Load((repositoryRoot / "vSMR/data/SmartGround").u8string(), loadError), "Load the LFPG stop catalogue");
	// Painted labels and physical CAT I nodes must resolve to the same
	// stop even when another holding position shares the taxiway name.
	const auto checkStop = [&](const char* name, double lat, double lon, double holdLat, double holdLon) {
		const auto label = engine.NearestStop(lat, lon, 2.0);
		const auto physical = engine.NearestStop(holdLat, holdLon, 2.0);
		if (name != label || label != physical) failures.push_back(std::string("LFPG label and physical hold mismatch for ") + name);
	};
	checkStop("Q4", 49.022796944, 2.562111944, 49.0223926, 2.5628038);
	checkStop("T9", 48.998438056, 2.596554444, 48.9988344, 2.5966385);
	checkStop("T10", 48.998631944, 2.599385, 48.9991517, 2.6003001);
	checkStop("T11", 48.998770556, 2.601835556, 48.9991962, 2.6023511);
	checkStop("S3", 48.99583, 2.56544, 48.9955942, 2.5663112);
	TagAlertState state;
	const auto overrun = ResolveTagAlerts({false, true, false, "", "Passed STOP TA1", true}, {});
	expect(overrun.warning && overrun.text == "STOP PASSED", "A stop overrun is a warning with a distinct tag");
	const TagAlertState stop{false, false, false, "", "Passed STOP TA1", true};
	expect(ResolveTagAlerts(stop, { OffTrackAlertSetting }).text == "STOP PASSED",
		"Disregarding or disabling Off Track cannot mask a stop overrun");
	expect(ResolveTagAlerts({false, true, false, "", "Passed STOP TA1", true}, { StopAlertSetting }).text.empty(),
		"Disabling Stop Passed cannot produce a spurious Off Track warning");
	const auto mutedStop = ResolveTagAlerts({true, false, false, "AFR1", "Passed STOP TA1", true}, { StopAlertSetting });
	expect(mutedStop.text == "SG COLL AFR1" && !mutedStop.warning && mutedStop.tooltip.find("TA1") == std::string::npos,
		"A muted stop does not leak into collision text, severity or tooltip");
	expect(ResolveTagAlerts(state, {}).text.empty(), "Smart Ground has no tag band without an active alert");
	state = { true, true, true, "afr123", "Aircraft envelopes may conflict." };
	const auto sessionDisabled = ResolveTagAlerts(state, {}, false);
	expect(sessionDisabled.text.empty() && sessionDisabled.tooltip.empty() && !sessionDisabled.warning,
		"Disabled Smart Ground hides even previously cached collision and Off Track alerts");
	expect(AppendTagAlertText("RWY INCURSION", sessionDisabled) == "RWY INCURSION",
		"Disabling Smart Ground preserves independent RIMCAS alerts");
	const auto both = ResolveTagAlerts(state, {});
	expect(both.text == "SG COLL AFR123 | OFF TRACK" && both.warning, "Smart Ground displays both independently active alerts and the opposing callsign");
	expect(AppendTagAlertText("NO TAXI CLR", both) == "NO TAXI CLR | SG COLL AFR123 | OFF TRACK", "Smart Ground preserves the existing RIMCAS alert band");
	const auto collisionDisabled = ResolveTagAlerts(state, { CollisionAlertSetting });
	expect(collisionDisabled.text == "OFF TRACK" && !collisionDisabled.warning, "Disabling collision leaves Off Track visible without disabled collision severity");
	expect(collisionDisabled.tooltip.find("Aircraft envelopes") == std::string::npos, "Disabled collision diagnostics do not leak through the Off Track tooltip");
	const auto trackDisabled = ResolveTagAlerts(state, { OffTrackAlertSetting });
	expect(trackDisabled.text == "SG COLL AFR123" && trackDisabled.warning, "Disabling Off Track leaves the collision warning visible");
	const auto disabled = ResolveTagAlerts(state, { CollisionAlertSetting, OffTrackAlertSetting });
	expect(disabled.text.empty() && disabled.tooltip.empty() && !disabled.warning, "Disabling both Smart Ground alerts restores the base tag");
	expect(AppendTagAlertText("RWY INCURSION", disabled) == "RWY INCURSION", "Disabled Smart Ground alerts cannot hide a RIMCAS runway alert");
	expect(ResolveTagAlerts(state, { "NO TAXI", "FUTURE ALERT" }).text == both.text, "Existing or unknown alert switches cannot disable Smart Ground implicitly");
	state.critical = false;
	expect(!ResolveTagAlerts(state, {}).warning, "A potential low-confidence conflict retains caution severity");
	state.conflictingCallsign = "a\nfr123<>";
	expect(ResolveTagAlerts(state, {}).text.find("AFR123") != std::string::npos && ResolveTagAlerts(state, {}).text.find('\n') == std::string::npos,
		"Opposing callsigns cannot add multiline or markup-like tag text");

	// Exercise the existing persisted inactive_alerts contract rather than
	// introducing a second Smart Ground configuration authority.
	const auto fixtureRoot = std::filesystem::temp_directory_path() /
		("vsmr-smart-ground-alerts-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()));
	std::error_code error;
	std::filesystem::create_directories(fixtureRoot, error);
	if (error) { failures.push_back("Smart Ground alert profile fixture could not be created"); return failures; }
	const auto fixture = fixtureRoot / "profiles.json";
	std::filesystem::copy_file(repositoryRoot / "vSMR/data/profile_templates.json", fixture, std::filesystem::copy_options::overwrite_existing, error);
	if (error) { failures.push_back("Smart Ground alert profile fixture could not be populated"); std::filesystem::remove_all(fixtureRoot, error); return failures; }
	{
		CConfig config(fixture.u8string(), "");
		config.setActiveProfile("Default");
		expect(config.getInactiveAlert().count(CollisionAlertSetting) == 0 && config.getInactiveAlert().count(OffTrackAlertSetting) == 0 &&
			config.getInactiveAlert().count(StopAlertSetting) == 0,
			"Smart Ground alert switches default to enabled in existing default profiles");
		expect(config.setInactiveAlert({ CollisionAlertSetting, StopAlertSetting, "NO TAXI", "FUTURE ALERT" }), "Collision and stop alerts can be disabled through the existing profile API");
		expect(config.saveConfig(), "Smart Ground alert switches save through the existing profile persistence");
	}
	{
		CConfig config(fixture.u8string(), "");
		config.setActiveProfile("Default");
		const auto inactive = config.getInactiveAlert();
		expect(inactive.count(CollisionAlertSetting) == 1 && inactive.count(StopAlertSetting) == 1 && inactive.count(OffTrackAlertSetting) == 0 && inactive.count("NO TAXI") == 1 && inactive.count("FUTURE ALERT") == 1,
			"Reload preserves independent collision, existing RIMCAS and unlisted alert settings");
		expect(config.setInactiveAlert({ OffTrackAlertSetting, "NO TAXI" }) && config.saveConfig(), "Off Track can be disabled while collision is re-enabled");
	}
	{
		CConfig config(fixture.u8string(), "");
		config.setActiveProfile("Default");
		const auto inactive = config.getInactiveAlert();
		expect(inactive.count(CollisionAlertSetting) == 0 && inactive.count(StopAlertSetting) == 0 && inactive.count(OffTrackAlertSetting) == 1 && inactive.count("NO TAXI") == 1,
			"The three Smart Ground alert switches remain independent after another reload");
	}
	std::filesystem::remove_all(fixtureRoot, error);
	return failures;
}
