#pragma once

#include "shared/PortableAssets.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>

namespace vsmr::updater::ground_layout_aviso
{
	// The cache is separate from updater-owned AVISO files. A completed snapshot
	// is immutable, so another EuroScope process cannot change an active map.
	inline std::filesystem::path ActiveDirectory(const std::filesystem::path& dataRoot)
	{
		namespace fs = std::filesystem;
		for (const auto& root : { VsmrPortableAssets::CacheDirectory(dataRoot),
			VsmrPortableAssets::LegacyCacheDirectory(dataRoot) })
		{
			std::ifstream pointer(root / L"current.txt", std::ios::binary);
			std::string commit(40, '\0');
			if (!pointer.read(commit.data(), 40) || pointer.peek() != std::char_traits<char>::eof() ||
				!std::all_of(commit.begin(), commit.end(), [](char c) {
					return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
				})) continue;
			const auto directory = root / fs::u8path(commit) / L"GeoJSON";
			std::error_code ec;
			if (fs::is_directory(directory, ec) && !ec) return directory;
		}
		return {};
	}

	// Offline maintenance must not require a GitHub connection.
	void PrepareCache(const std::filesystem::path& dataRoot) noexcept;
	bool Sync(const std::filesystem::path& dataRoot, std::wstring& message) noexcept;
}
