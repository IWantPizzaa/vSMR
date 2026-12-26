#pragma once

#include "rapidjson/document.h"
#include <initializer_list>

namespace VsmrUpdaterConfig
{
	// Both the loader and the settings UI must reject malformed opt-outs.
	// Falling back to true here could silently enable an unattended install.
	inline bool Supported(const rapidjson::Value& config)
	{
		if (!config.IsObject()) return false;
		for (const char* key : {"auto_check", "auto_download", "auto_install", "protect_modified_aviso"})
			if (config.HasMember(key) && !config[key].IsBool()) return false;
		for (const char* key : {"channel", "skipped_version"})
			if (config.HasMember(key) && !config[key].IsString()) return false;
		return !config.HasMember("schema_version") ||
			(config["schema_version"].IsInt() && config["schema_version"].GetInt() == 1);
	}

	// The bootstrap updater has always accepted schema-less settings. Older
	// installations therefore need a one-time migration before the Control
	// Center can edit the same file.
	inline bool NormalizeSchema(rapidjson::Document& config, bool& migrated)
	{
		migrated = false;
		if (!Supported(config)) return false;
		if (config.HasMember("schema_version")) return true;
		config.AddMember("schema_version", 1, config.GetAllocator());
		migrated = true;
		return true;
	}
}
