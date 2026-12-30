#pragma once

#include <array>
#include <string>

namespace VsmrSmartGround
{
// Everything about an airport that its own data files do not say.
struct Airport
{
    const char* icao;
    const char* files; // Prefix of its four files in vSMR_Data/SmartGround.
    double latitude, longitude; // Origin of the local metres used in its graph.
    double south, north, west, east; // Surface traffic is only read inside this box.
    double lowestFeet, highestFeet;
    std::array<const char*, 2> configurations; // Its two runway directions, in mask order.
    std::array<std::array<const char*, 2>, 2> runways; // Designators in use in each direction.

    // Empty for a runway that belongs to neither direction.
    std::string ConfigurationOf(const std::string& runway) const
    {
        for (std::size_t i = 0; i < configurations.size(); ++i)
            for (const char* designator : runways[i])
                if (runway.compare(0, 2, designator) == 0) return configurations[i];
        return {};
    }
    bool Contains(double lat, double lon, double feet) const
    {
        return lat >= south && lat <= north && lon >= west && lon <= east && feet >= lowestFeet && feet <= highestFeet;
    }
};

inline constexpr std::array<Airport, 2> Airports{ {
    { "LFPG", "lfpg", 49.0097, 2.5479, 48.965, 49.06, 2.43, 2.70, 100.0, 950.0,
        { { "east", "west" } }, { { { { "08", "09" } }, { { "26", "27" } } } } },
    // Origin and rules: smart-ground/scripts/import_lfll.py.
    { "LFLL", "lfll", 45.725556, 5.081111, 45.695, 45.760, 5.055, 5.115, 500.0, 1200.0,
        { { "north", "south" } }, { { { { "35", "36" } }, { { "17", "18" } } } } },
} };

inline const Airport* FindAirport(const std::string& icao)
{
    for (const auto& airport : Airports) if (icao == airport.icao) return &airport;
    return nullptr;
}
}
