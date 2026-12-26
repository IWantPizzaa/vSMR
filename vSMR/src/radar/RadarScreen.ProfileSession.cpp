#include "platform/windows/PrecompiledHeader.hpp"
#include "radar/RadarScreen.hpp"

void CSMRRadar::RestoreActiveProfileFromAsr()
{
	if (CurrentConfig == nullptr)
		return;
	const std::string key = "ActiveProfile." + getActiveAirport();
	const char* saved = ActiveAirportChosen ? GetDataFromAsr(key.c_str()) : nullptr;
	if (!saved || !*saved) saved = GetDataFromAsr("ActiveProfile");
	std::string requested = saved && *saved ? saved : "Default";
	if (ActiveAirportChosen)
	{
		const auto profile = CurrentConfig->airportChoice(getActiveAirport(), "profile");
		if (!profile.empty()) requested = profile;
	}
	LoadProfile(requested, false);
	if (ActiveAirportChosen && CurrentConfig->isItActiveProfile(requested))
		SaveDataToAsr(key.c_str(), "Airport profile", requested.c_str());
	SaveActiveProfileToAsr();
}

void CSMRRadar::SaveActiveProfileToAsr()
{
	const std::string name = CurrentConfig != nullptr
		? CurrentConfig->getActiveProfileName() : "Default";
	SaveDataToAsr("ActiveProfile", "vSMR active profile", name.c_str());
}
