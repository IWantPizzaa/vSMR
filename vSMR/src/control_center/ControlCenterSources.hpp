#pragma once

#include "rapidjson/document.h"
#include <string>

class CSMRRadar;

struct VsmrControlCenterSources
{
	static void AddSettings(CSMRRadar* owner, rapidjson::Value& settings,
		rapidjson::Document::AllocatorType& allocator);
	static bool Select(CSMRRadar* owner, const rapidjson::Value* payload, std::string& error);
};
