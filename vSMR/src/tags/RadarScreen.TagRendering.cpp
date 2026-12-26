#include "platform/windows/PrecompiledHeader.hpp"
#include "platform/windows/ResourceIds.h"
#include "radar/RadarScreen.hpp"
#include "rendering/TagRenderer.hpp"
#include "smart_ground/TagAlerts.hpp"
#include "integrations/SmartGroundIntegration.hpp"
#include "radar/SmartGroundOverlayLogic.hpp"

#include <algorithm>

#include "shared/RefreshLog.hpp"

extern CPoint mouseLocation;
extern int LeaderLineDefaultlenght;

namespace
{
	Gdiplus::Color ToGdiColor(const VsmrScene::Color& color)
	{
		return Gdiplus::Color(color.alpha, color.red, color.green, color.blue);
	}

	bool MouseWithinTag(const CRect& rect)
	{
		return mouseLocation.x >= rect.left + 1 &&
			mouseLocation.x <= rect.right - 1 &&
			mouseLocation.y >= rect.top + 1 &&
			mouseLocation.y <= rect.bottom - 1;
	}

	std::string ResolveMovementAlertText(CRimcas::RimcasAlerts alert)
	{
		switch (alert)
		{
		case CRimcas::RimcasAlerts::STATRPA:
			return "STAT RPA";
		case CRimcas::RimcasAlerts::NOPUSH:
			return "NO PUSH CLR";
		case CRimcas::RimcasAlerts::NOTKOF:
			return "NO TKOF CLR";
		case CRimcas::RimcasAlerts::NOTAXI:
			return "NO TAXI CLR";
		case CRimcas::RimcasAlerts::RWYINC:
			return "RWY INCURSION";
		case CRimcas::RimcasAlerts::RWYTYPE:
			return "RWY TYPE";
		case CRimcas::RimcasAlerts::RWYCLSD:
			return "RWY CLOSED";
		case CRimcas::RimcasAlerts::HIGHSPD:
			return "HIGH SPEED";
		case CRimcas::RimcasAlerts::EMERG:
			return "EMERG";
		default:
			return std::string();
		}
	}


}

void CSMRRadar::RenderTags(Graphics& graphics, CDC& dc)
{
	(void)dc;
	const auto previouslyDetailed = std::move(DetailedTagCallsigns);
	DetailedTagCallsigns.clear();
	const bool hoverAllowed = CanHoverTags(mouseLocation);
	VsmrRefreshLog("Tags loop");
	if (CurrentConfig == nullptr || RimcasInstance == nullptr)
	{
		if (Logger::is_verbose_mode())
			Logger::info("RenderTags: skipped (missing config/rimcas dependency)");
		return;
	}

	const Value& activeProfile = CurrentConfig->getActiveProfile();
	if (!activeProfile.IsObject() ||
		!activeProfile.HasMember("labels") ||
		!activeProfile["labels"].IsObject())
	{
		if (Logger::is_verbose_mode())
			Logger::info("RenderTags: active profile has no valid labels object");
		return;
	}

	const Value& labels = activeProfile["labels"];
	const bool roundedCorners =
		(!labels.HasMember("rounded_corners") || !labels["rounded_corners"].IsBool()) ||
		labels["rounded_corners"].GetBool();

	auto font = customFonts.find(currentFontSize);
	Gdiplus::Font* regularFont = font != customFonts.end() ? font->second.get() : nullptr;
	VsmrTagRendering::FontContext fonts(graphics, regularFont, 1, &TagTextCache);
	if (!fonts.IsValid())
	{
		if (Logger::is_verbose_mode())
			Logger::info("RenderTags: no font loaded for size=" + std::to_string(currentFontSize));
		return;
	}

	const auto profileColor = [&](const char* key, const Color& fallback) -> Color
	{
		if (activeProfile.HasMember("rimcas") && activeProfile["rimcas"].IsObject())
		{
			const Value& rimcas = activeProfile["rimcas"];
			if (rimcas.HasMember(key) && rimcas[key].IsObject())
				return CurrentConfig->getConfigColor(rimcas[key]);
		}
		return fallback;
	};

	const Color cautionText = profileColor("caution_alert_text_color", Color(255, 30, 30, 30));
	const Color warningText = profileColor("warning_alert_text_color", Color(255, 255, 255, 255));
	const Color cautionBackground = profileColor("caution_alert_background_color", Color(230, 255, 215, 0));
	const Color warningBackground = profileColor("warning_alert_background_color", Color(230, 200, 40, 40));

	const VsmrScene::RadarScene* scene = GetCurrentRadarScene();
	if (scene == nullptr)
		return;
	const auto inactiveAlerts = CurrentConfig->getInactiveAlert();

	for (const VsmrScene::Target& sceneTarget : scene->targets)
	{
		if (!sceneTarget.tagVisible || !sceneTarget.position.valid)
			continue;

		const std::string& callsign = sceneTarget.callsign;
		CPosition position;
		position.m_Latitude = sceneTarget.position.latitude;
		position.m_Longitude = sceneTarget.position.longitude;
		const POINT targetPoint = ConvertCoordFromPositionToPixel(position);

		POINT tagCenter = {};
		const auto offset = TagsOffsets.find(callsign);
		if (offset != TagsOffsets.end())
		{
			tagCenter = { targetPoint.x + offset->second.x, targetPoint.y + offset->second.y };
		}
		else
		{
			if (TagAngles.find(callsign) == TagAngles.end())
				TagAngles[callsign] = 270.0f;
			double leaderLength = LeaderLineDefaultlenght;
			const auto configuredLength = TagLeaderLineLength.find(callsign);
			if (configuredLength != TagLeaderLineLength.end())
				leaderLength = configuredLength->second;
			leaderLength *= GetDisplayScale();
			tagCenter.x = long(targetPoint.x + float(leaderLength * cos(VsmrRadarUiSupport::DegToRad(TagAngles[callsign]))));
			tagCenter.y = long(targetPoint.y + float(leaderLength * sin(VsmrRadarUiSupport::DegToRad(TagAngles[callsign]))));
		}

		const bool dragged = TagBeingDragged == callsign;
		VsmrTagRendering::Layout normalLayout;
		if (!VsmrTagRendering::MeasureLayout(fonts, sceneTarget.tag.normal, normalLayout))
			continue;

		const bool isDeparture = sceneTarget.role == VsmrScene::TargetRole::Departure;
		const CRimcas::RimcasAlerts movementAlert =
			static_cast<CRimcas::RimcasAlerts>(sceneTarget.rimcas.movementAlert);
		const std::string movementAlertText = isDeparture
			? ResolveMovementAlertText(movementAlert)
			: std::string();
		const CRimcas::RimcasAlertSeverity severity =
			static_cast<CRimcas::RimcasAlertSeverity>(sceneTarget.rimcas.severity);
		const bool smartGroundEnabled = VsmrSmartGroundBridge::IsEnabled();
		const auto smartGroundAlerts = VsmrSmartGround::ResolveTagAlerts(
			{ sceneTarget.smartGround.collision, sceneTarget.smartGround.offTrack,
				sceneTarget.smartGround.critical, sceneTarget.smartGround.conflictingCallsign,
				sceneTarget.smartGround.reason, sceneTarget.smartGround.stopOverrun }, inactiveAlerts, smartGroundEnabled);
		const std::string alertText = VsmrSmartGround::AppendTagAlertText(movementAlertText, smartGroundAlerts);
		const bool offTrackVisible = smartGroundEnabled && sceneTarget.smartGround.offTrack && !sceneTarget.smartGround.stopOverrun &&
			inactiveAlerts.count(VsmrSmartGround::OffTrackAlertSetting) == 0;
		const char* deviationText = VsmrSmartGround::OffTrackAlertSetting;
		const bool onlyOffTrack = offTrackVisible && alertText == deviationText;
		const bool warningBand = smartGroundAlerts.warning ||
			(!movementAlertText.empty() && severity == CRimcas::RimcasAlertSeverity::WARNING);
		VsmrTagRendering::TopBand alertBand;
		if (!alertText.empty())
		{
			alertBand.text = alertText;
			alertBand.action = offTrackVisible ? VsmrSmartGroundOverlay::OffTrackAlertObjectType : TAG_CITEM_NO;
			alertBand.background = warningBand
				? warningBackground
				: cautionBackground;
			alertBand.textColor = warningBand
				? warningText
				: cautionText;
		}

		VsmrTagRendering::PaintOptions options;
		options.displayScale = GetDisplayScale();
		options.targetPoint = targetPoint;
		options.tagCenter = tagCenter;
		options.roundedCorners = roundedCorners;
		options.fitBackgroundToText = GetTagFitBackgroundToText();
		options.extendScratchpadHit = true;
		options.scratchpadAction = TAG_CITEM_SCRATCHPAD;
		options.topBand = !alertText.empty() ? &alertBand : nullptr;
        options.topBandHitMode = onlyOffTrack ? VsmrTagRendering::TopBandHitMode::FullBand
            : VsmrTagRendering::TopBandHitMode::TextOnly;
		VsmrTagRendering::Layout layout;
		const bool detailed = VsmrTagRendering::SelectHoveredLayout(
			fonts, sceneTarget.tag, options, mouseLocation, hoverAllowed, dragged,
			previouslyDetailed.count(callsign) != 0, normalLayout, layout);
		if (detailed) DetailedTagCallsigns.insert(callsign);
		const auto& palette = detailed ? sceneTarget.tag.detailedPalette : sceneTarget.tag.normalPalette;
		options.background = ToGdiColor(sceneTarget.rimcas.onRunway ? palette.backgroundOnRunway : palette.background);
		options.highlighted = dragged || (hoverAllowed && MouseWithinTag(
			VsmrTagRendering::CalculateBounds(fonts, layout, options)));

		const VsmrTagRendering::PaintResult painted =
			VsmrTagRendering::Paint(graphics, fonts, layout, options);
		if (painted.bounds.IsRectEmpty())
			continue;

		VsmrTagRendering::PaintOptions collisionOptions = options;
		collisionOptions.highlighted = false;
		tagAreas[callsign] = painted.bounds;
		tagCollisionAreas[callsign] =
			VsmrTagRendering::CalculateBounds(fonts, normalLayout, collisionOptions);
		std::string bottomLine = sceneTarget.bottomLine;
		if (!smartGroundAlerts.tooltip.empty())
		{
			if (!bottomLine.empty()) bottomLine += "\n";
			bottomLine += smartGroundAlerts.tooltip;
		}
		AddScreenObject(DRAWING_TAG, callsign.c_str(), painted.bounds, true, bottomLine.c_str());
		for (const VsmrTagRendering::HitRegion& hit : painted.hitRegions)
		{
			CRect hitArea = hit.area;
            if (hit.action == VsmrSmartGroundOverlay::OffTrackAlertObjectType && !onlyOffTrack)
			{
				// OFF TRACK is the final label. Leave any preceding RIMCAS or
				// collision label with its existing behaviour and priority.
				const int width = fonts.Measure(deviationText).Width;
				hitArea.left = (std::max)(hitArea.left, hitArea.right - width);
			}
			AddScreenObject(hit.action, callsign.c_str(), hitArea, true, bottomLine.c_str());
		}
	}
}
