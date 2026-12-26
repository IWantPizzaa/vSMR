#pragma once

#include "shared/PortableConfig.hpp"
#include "updater/UpdaterVerification.hpp"
#include <algorithm>
#include <vector>

namespace VsmrConfigHistory
{
	namespace fs = std::filesystem;
	using VsmrPortableConfig::IsPlain;
	using vsmr::updater::verification::Sha256File;

	// Sequence rather than mtime: copying/restoring an installation can change
	// timestamps and a system clock adjustment must not reverse the history.
	struct Entry
	{
		unsigned long long sequence;
		std::string hash;
		fs::path path;
	};

	inline std::vector<Entry> History(const fs::path& root)
	{
		const auto folder = root / L"Backups" / L"Config";
		std::vector<Entry> result;
		if (!IsPlain(folder.parent_path(), true) || !IsPlain(folder, true)) return result;
		std::error_code ec;
		for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
		{
			const auto& file = *it;
			const auto name = file.path().filename().u8string();
			if (name.compare(0, 7, "config-") != 0 || !IsPlain(file.path(), false)) continue;
			const auto split = name.find('-', 7);
			if (split == std::string::npos || split <= 7 || split > 25 ||
				name.size() != split + 70 || name.substr(split + 65) != ".json" ||
				name.find_first_not_of("0123456789", 7) != split) continue;
			const auto digest = name.substr(split + 1, 64);
			if (digest.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) continue;
			result.push_back({std::stoull(name.substr(7, split - 7)), digest, file.path()});
		}
		std::sort(result.begin(), result.end(), [](const Entry& a, const Entry& b) { return a.sequence > b.sequence; });
		return result;
	}

	inline bool Verified(const Entry& entry)
	{
		std::string actual;
		return Sha256File(entry.path, actual) && actual == entry.hash;
	}

	inline fs::path Latest(const fs::path& root)
	{
		for (const auto& entry : History(root))
			if (Verified(entry)) return entry.path;
		return {};
	}

	// Caller holds the config mutex and has validated the document. Publish a
	// verified copy before retiring any older snapshots. Never prune foreign files.
	inline bool Snapshot(const fs::path& user) noexcept
	{
		try
		{
			const auto root = user.parent_path().parent_path();
			const auto backups = root / L"Backups";
			const auto folder = backups / L"Config";
			if (!IsPlain(user, false) || !VsmrPortableConfig::EnsureDirectory(backups) ||
				!VsmrPortableConfig::EnsureDirectory(folder)) return false;
			std::string hash;
			if (!Sha256File(user, hash)) return false;
			const auto entries = History(root);
			if (!entries.empty() && entries.front().hash == hash && Verified(entries.front())) return true;
			const auto sequence = entries.empty() ? 1ULL : entries.front().sequence + 1;
			const auto target = folder / ("config-" + std::to_string(sequence) + "-" + hash + ".json");
			if (!::CopyFileW(user.c_str(), target.c_str(), TRUE)) return false;
			if (!Verified({sequence, hash, target}))
			{
				::DeleteFileW(target.c_str());
				return false;
			}
			if (entries.size() >= 5)
			{
				for (size_t i = 4; i < entries.size(); ++i)
					if (Verified(entries[i])) ::DeleteFileW(entries[i].path.c_str());
			}
			return true;
		}
		catch (...) { return false; }
	}

	// No recursive deletion. These files are no longer active after both
	// importers have committed. Keep conflicts in place and retry on next use.
	inline void ArchiveLegacy(const fs::path& data)
	{
		using namespace VsmrPortableConfig;
		if (!Installed(data) || !IsPlain(data, true)) return;
		const auto root = data.parent_path();
		const auto archive = root / L"Backups" / L"Legacy";
		const auto move = [&](const fs::path& from, bool directory) {
			if (!IsPlain(from, directory) || !EnsureDirectory(archive.parent_path()) ||
				!EnsureDirectory(archive)) return;
			::MoveFileExW(from.c_str(), (archive / from.filename()).c_str(), MOVEFILE_WRITE_THROUGH);
		};
		for (const auto name : { L"profile_templates.json", L"vSMR_Profiles.json",
			L"runway_group_visibility.json", L"AVISO-UPDATE-REPORT.json", L"DATA-UPDATE-REPORT.json" })
			move(data / name, false);
		for (const auto name : { L"AVISO_Updates", L"Data_Updates", L"vSMR_Backups" })
			move(data / name, true);
		for (const auto name : { L"BACKUP-METADATA.json", L"TRANSACTION-OUTCOME.json" })
			move(root / name, false);
		if (IsPlain(root / L"config.json", false) && EnsureDirectory(archive.parent_path()) && EnsureDirectory(archive))
			::MoveFileExW((root / L"config.json").c_str(), (archive / L"previous_config.json").c_str(), MOVEFILE_WRITE_THROUGH);
		const auto system = data / L"System";
		if (!EnsureDirectory(system)) return;
		const auto relocate = [&](const wchar_t* old, const wchar_t* name) {
			if (IsPlain(data / old, false))
				::MoveFileExW((data / old).c_str(), (system / name).c_str(), MOVEFILE_WRITE_THROUGH);
		};
		relocate(L"AVISO-UPDATE-POLICY.json", L"aviso_update_policy.json");
		relocate(L"AVISO-INVENTORY.json", L"aviso_inventory.json");
		relocate(L"RELEASE-METADATA.json", L"release_metadata.json");
		relocate(L"INSTALLATION.json", L"installation.json");
		relocate(L"SHA256SUMS.txt", L"sha256sums.txt");
	}
}
