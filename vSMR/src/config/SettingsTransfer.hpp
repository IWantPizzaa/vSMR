#pragma once

#include "rapidjson/document.h"
#include <string>

class CConfig;
namespace VsmrSettingsTransfer
{
	// A portable settings document never carries installation/migration records
	// or references to a file on the original machine.
	bool Export(const CConfig& source, rapidjson::Document& output, std::string& error);
	bool Read(const std::string& path, rapidjson::Document& settings, std::string& error);
	bool Write(const std::string& path, const rapidjson::Document& report, std::string& error);
}
