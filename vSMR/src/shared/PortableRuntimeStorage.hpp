#pragma once

#include <Windows.h>
#include <shlobj.h>

#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

namespace VsmrPortable
{
	namespace fs = std::filesystem;

	// Shared by the loader and runtime. Old settings may still belong to a
	// second installation, so import without moving or modifying the source.
	inline fs::path LegacyAppRoot()
	{
		PWSTR folder = nullptr;
		const HRESULT result = ::SHGetKnownFolderPath(
			FOLDERID_LocalAppData, KF_FLAG_DONT_VERIFY, nullptr, &folder);
		const fs::path known = SUCCEEDED(result) && folder ? fs::path(folder) : fs::path{};
		::CoTaskMemFree(folder);
		if (known.is_absolute()) return known / L"vSMR";
		std::vector<wchar_t> buffer(32768);
		const DWORD length = ::GetEnvironmentVariableW(
			L"LOCALAPPDATA", buffer.data(), static_cast<DWORD>(buffer.size()));
		if (!length || length >= buffer.size()) return {};
		const fs::path fallback(buffer.data());
		return fallback.is_absolute() ? fallback / L"vSMR" : fs::path{};
	}

	inline bool IsOrdinaryDirectory(const fs::path& path)
	{
		const DWORD attributes = ::GetFileAttributesW(path.c_str());
		return attributes != INVALID_FILE_ATTRIBUTES &&
			(attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == FILE_ATTRIBUTE_DIRECTORY;
	}

	inline bool IsOrdinaryFile(const fs::path& path)
	{
		const DWORD attributes = ::GetFileAttributesW(path.c_str());
		return attributes != INVALID_FILE_ATTRIBUTES &&
			!(attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
	}

	// Returns the path to READ. If the portable directory is read-only, use
	// the legacy copy until the next successful migration. Writes always
	// target the portable file, never this fallback.
	inline fs::path ImportPreference(const fs::path& legacy, const fs::path& target)
	{
		if (!target.is_absolute()) return {};
		std::error_code ec;
		if (fs::exists(target, ec) || !legacy.is_absolute() || !IsOrdinaryFile(legacy))
			return target;
		if (ec) return legacy;
		fs::create_directories(target.parent_path(), ec);
		if (ec || !IsOrdinaryDirectory(target.parent_path())) return legacy;
		static volatile LONG sequence = 0;
		fs::path temporary = target;
		temporary += L".import-" + std::to_wstring(::GetCurrentProcessId()) +
			L"-" + std::to_wstring(::GetTickCount64()) +
			L"-" + std::to_wstring(::InterlockedIncrement(&sequence)) + L".tmp";
		if (::CopyFileW(legacy.c_str(), temporary.c_str(), TRUE))
		{
			// A second EuroScope process might already have installed or
			// edited this preference. Never replace a file it committed.
			if (::MoveFileExW(temporary.c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH))
				return target;
			::DeleteFileW(temporary.c_str());
		}
		return IsOrdinaryFile(target) ? target : legacy;
	}

	inline fs::path UpdaterSettings(const fs::path& root, const fs::path& legacyRoot)
	{
		return ImportPreference(legacyRoot / L"Updater" / L"config.json", root / L"UserData" / L"updater.json");
	}

	inline fs::path UpdaterCache(const fs::path& root)
	{
		return root.is_absolute() ? root / L"Cache" / L"Updater" : fs::path{};
	}

	inline void PreparePreferences(const fs::path& root) noexcept
	{
		// During the first in-place upgrade the outgoing loader still runs
		// this session. Import both files here even if the UI is never opened.
		try
		{
			const auto legacy = LegacyAppRoot();
			UpdaterSettings(root, legacy);
			ImportPreference(legacy / L"control-center-window.json", root / L"UserData" / L"control-center-window.json");
		}
		catch (...) {}
	}

	// Rotate once daily and expire only exact names owned by vSMR. This is
	// run at startup, never on a frame or in the crash-reporting path.
	inline void PruneLogs(const fs::path& root) noexcept
	{
		try
		{
			if (!root.is_absolute()) return;
			const fs::path logs = root / L"Logs";
			std::error_code ec;
			for (const wchar_t* name : { L"vsmr.log", L"vsmr.log.1" })
			{
				const auto old = root / name;
				if (!IsOrdinaryFile(old)) continue;
				fs::create_directories(logs, ec);
				if (ec || !IsOrdinaryDirectory(logs)) return;
				::MoveFileExW(old.c_str(), (logs / name).c_str(), MOVEFILE_WRITE_THROUGH);
			}
			if (!IsOrdinaryDirectory(logs)) return;
			const auto cutoff = fs::file_time_type::clock::now() - std::chrono::hours(7 * 24);
			SYSTEMTIME today{};
			::GetSystemTime(&today);
			for (const wchar_t* name : { L"vsmr.log", L"vsmr.log.1", L"bootstrap.log" })
			{
				const auto path = logs / name;
				for (int day = 1; day <= 7; ++day)
				{
					const auto archive = logs / (std::wstring(name) + L".day" + std::to_wstring(day));
					if (!IsOrdinaryFile(archive)) continue;
					const auto modified = fs::last_write_time(archive, ec);
					if (!ec && modified < cutoff) fs::remove(archive, ec);
				}
				if (!IsOrdinaryFile(path)) continue;
				const auto modified = fs::last_write_time(path, ec);
				if (ec) continue;
				if (modified < cutoff)
				{
					fs::remove(path, ec);
					continue;
				}
				// Last-write time alone never rotates an actively used log.
				WIN32_FILE_ATTRIBUTE_DATA attributes{};
				SYSTEMTIME created{};
				if (!::GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attributes) ||
					!::FileTimeToSystemTime(&attributes.ftCreationTime, &created) ||
					(created.wYear == today.wYear && created.wMonth == today.wMonth && created.wDay == today.wDay))
					continue;
				for (int day = 1; day <= 7; ++day)
				{
					const auto archive = logs / (std::wstring(name) + L".day" + std::to_wstring(day));
					if (::MoveFileExW(path.c_str(), archive.c_str(), MOVEFILE_WRITE_THROUGH)) break;
				}
			}
		}
		catch (...) {}
	}
}
