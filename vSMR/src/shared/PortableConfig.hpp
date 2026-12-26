#pragma once

#include <Windows.h>
#include <filesystem>

namespace VsmrPortableConfig
{
	namespace fs = std::filesystem;

	// External profile directories retain the original adjacent pair of JSON
	// files. Only the installed vSMR_Data directory has a portable parent.
	inline bool Installed(const fs::path& data)
	{
		return _wcsicmp(data.filename().c_str(), L"vSMR_Data") == 0;
	}

	inline fs::path UserFile(const fs::path& data)
	{
		return (Installed(data) ? data.parent_path() / L"UserData" : data) / L"config.json";
	}

	inline fs::path StateFile(const fs::path& data)
	{
		return data / L"System" / L"migration.json";
	}

	inline fs::path OldFile(const fs::path& data)
	{
		const auto previous = data.parent_path() / L"config.json";
		std::error_code ec;
		return Installed(data) && (fs::exists(previous, ec) || ec) ? previous : data / L"config.json";
	}

	inline fs::path Technical(const fs::path& data, const wchar_t* name, const wchar_t* legacy)
	{
		const auto path = data / L"System" / name;
		std::error_code ec;
		return fs::exists(path, ec) || ec ? path : data / legacy;
	}

	inline fs::path DefaultsFor(const fs::path& selected)
	{
		auto directory = selected.parent_path();
		std::error_code ec;
		if (_wcsicmp(directory.filename().c_str(), L"UserData") == 0 &&
			_wcsicmp(selected.filename().c_str(), L"config.json") == 0 &&
			fs::is_regular_file(directory.parent_path() / L"vSMR_Data" / L"default.json", ec))
			return directory.parent_path() / L"vSMR_Data" / L"default.json";
		if (_wcsicmp(selected.filename().c_str(), L"config.json") == 0 &&
			fs::is_regular_file(directory / L"vSMR_Data" / L"default.json", ec))
			directory /= L"vSMR_Data";
		return directory / L"default.json";
	}

	inline bool IsPlain(const fs::path& path, bool directory)
	{
		const DWORD flags = ::GetFileAttributesW(path.c_str());
		return flags != INVALID_FILE_ATTRIBUTES && !(flags & FILE_ATTRIBUTE_REPARSE_POINT) &&
			!!(flags & FILE_ATTRIBUTE_DIRECTORY) == directory;
	}

	inline bool EnsureDirectory(const fs::path& path)
	{
		std::error_code ec;
		fs::create_directory(path, ec);
		return !ec && IsPlain(path, true);
	}

	// Only the new loader may retire the old path. An older loader still needs
	// its migration flags until its own deferred replacement has completed.
	inline void RetireOldConfig(const fs::path& data)
	{
		const auto old = data / L"config.json";
		const auto backups = data.parent_path() / L"Backups";
		if (!Installed(data) || !IsPlain(old, false) || !IsPlain(data, true) ||
			!EnsureDirectory(backups) || !EnsureDirectory(backups / L"Legacy")) return;
		::MoveFileExW(old.c_str(), (backups / L"Legacy" / L"config.json").c_str(), MOVEFILE_WRITE_THROUGH);
	}
}
