#pragma once
#include <EuroScopePlugIn.h>
#include <string>

namespace VsmrSmartGround { enum class ConditionCommand; }
namespace VsmrScene { struct RadarScene; }

// A scene may seed a pre-existing SDK report once. Further observations come
// from position callbacks; additional views never count as fresh measurements.
namespace VsmrSmartGroundBridge
{
    bool IsEnabled();
    void SetEnabled(bool enabled);
    // An airport with a Smart Ground data set, whichever one is loaded.
    bool Supports(const std::string& airport);
    // The airport whose routes and alerts are live now.
    bool IsActive(const std::string& airport);
    void Observe(EuroScopePlugIn::CRadarTarget target, bool onlyIfMissing = false);
    void Forget(const std::string& callsign);
    bool SetConditions(VsmrSmartGround::ConditionCommand command);
    std::string Status();
    void UpdateHoldingPoint(const std::string& callsign, const std::string& holdingPoint);
    bool Advance();
    void UpdateScene(VsmrScene::RadarScene& scene);
    void Shutdown();
}
