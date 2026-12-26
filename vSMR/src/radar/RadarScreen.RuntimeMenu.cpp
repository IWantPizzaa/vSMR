#include "platform/windows/PrecompiledHeader.hpp"
#include "integrations/VsidBridgeClient.hpp"
#include "integrations/CdmBridgeClient.hpp"
#include "radar/RadarScreen.hpp"
#include "plugin/Plugin.hpp"
#include "shared/TextUtils.hpp"
#include "rendering/RuntimeMenuSurface.hpp"

extern CPoint mouseLocation;

namespace
{
	constexpr int kRailWidth = 48;
	constexpr int kDragHeight = 10;
	constexpr int kRailPadding = 3;
	constexpr int kButtonSize = 40;
	constexpr int kButtonGap = 3;
	constexpr int kAirportRowHeight = 22;
	constexpr int kRailButtonCount = 7;
	constexpr int kRailHeight =
		kDragHeight +
		(kRailPadding * 2) +
		kAirportRowHeight +
		(kButtonSize * kRailButtonCount) +
		(kButtonGap * kRailButtonCount);
	constexpr int kPopupGap = 4;
	constexpr int kPopupHeaderHeight = 23;
	constexpr int kPopupRowHeight = 28;
	constexpr int kPopupPadding = 3;
	constexpr int kPopupPagerHeight = 24;
	constexpr int kPopupControlHeight = 22;
	constexpr int kPopupActionHeight = 22;
	constexpr int kControlCornerDiameter = 6;
	constexpr int kPanelCornerDiameter = 8;
	constexpr int kInsetPopupWidth = 196;
	constexpr int kVsidPopupWidth = 220;
	constexpr int kVsidPopupHeight = 54;
	constexpr int kVsidLfpgPopupHeight = 99;
	constexpr int kStandardPopupWidth = 170;
	constexpr int kCpdlcPopupHeight = 104;
	constexpr int kIntegrationPopupGap = 6;

	struct RuntimeMenuPalette
	{
		COLORREF outerBorder;
		COLORREF railBackground;
		COLORREF popupBackground;
		COLORREF titleBackground;
		COLORREF titleStripe;
		COLORREF panelTitleBackground;
		COLORREF buttonBackground;
		COLORREF listBackground;
		COLORREF cardBackground;
		COLORREF buttonHover;
		COLORREF accent;
		COLORREF accentHover;
		COLORREF text;
		COLORREF mutedText;
		COLORREF accentText;
		COLORREF divider;
		COLORREF disabledBackground;
		COLORREF disabledText;
		COLORREF dangerText;
		COLORREF dangerHover;
	};

	RuntimeMenuPalette ResolveRuntimeMenuPalette(bool dayTheme)
	{
		if (dayTheme)
		{
			return {
				RGB(63, 72, 76), RGB(115, 125, 128), RGB(171, 178, 180),
				RGB(115, 125, 128), RGB(146, 155, 158), RGB(146, 155, 158),
				RGB(173, 181, 183), RGB(182, 188, 190), RGB(165, 173, 175),
				RGB(190, 201, 204), RGB(63, 130, 159), RGB(52, 114, 141),
				RGB(23, 33, 38), RGB(70, 83, 88), RGB(247, 251, 252),
				RGB(125, 135, 138), RGB(150, 158, 161), RGB(98, 110, 114),
				RGB(141, 52, 58), RGB(201, 111, 116)
			};
		}

		return {
			RGB(5, 7, 8), RGB(30, 40, 43), RGB(32, 42, 45),
			RGB(9, 12, 13), RGB(23, 29, 31), RGB(34, 45, 48),
			RGB(41, 57, 59), RGB(41, 56, 59), RGB(39, 52, 56),
			RGB(53, 71, 75), RGB(80, 150, 180), RGB(98, 165, 193),
			RGB(208, 217, 220), RGB(143, 161, 166), RGB(244, 248, 249),
			RGB(17, 23, 25), RGB(31, 42, 45), RGB(91, 107, 112),
			RGB(229, 167, 167), RGB(112, 51, 55)
		};
	}

	enum class RuntimeIndicator
	{
		None,
		Selection,
		Visibility
	};

	struct RuntimePopupEntry
	{
		std::string id;
		std::string label;
		RuntimeIndicator indicator = RuntimeIndicator::None;
		bool active = false;
		bool enabled = true;
	};

	bool PointInside(const CRect& rect, const CPoint& point)
	{
		return
			point.x >= rect.left &&
			point.x < rect.right &&
			point.y >= rect.top &&
			point.y < rect.bottom;
	}

	void FillRectColor(HDC hdc, const CRect& rect, COLORREF color)
	{
		::SetDCBrushColor(hdc, color);
		::FillRect(hdc, &rect, static_cast<HBRUSH>(::GetStockObject(DC_BRUSH)));
	}

	void DrawRoundedRect(HDC hdc, const CRect& rect, COLORREF fill, COLORREF border, int diameter)
	{
		::SetDCBrushColor(hdc, fill);
		::SetDCPenColor(hdc, border);
		::SelectObject(hdc, ::GetStockObject(DC_BRUSH));
		::SelectObject(hdc, ::GetStockObject(DC_PEN));
		::RoundRect(hdc, rect.left, rect.top, rect.right, rect.bottom, diameter, diameter);
	}

	void DrawSquareRect(HDC hdc, const CRect& rect, COLORREF fill, COLORREF border)
	{
		::SetDCBrushColor(hdc, fill);
		::SetDCPenColor(hdc, border);
		::SelectObject(hdc, ::GetStockObject(DC_BRUSH));
		::SelectObject(hdc, ::GetStockObject(DC_PEN));
		::Rectangle(hdc, rect.left, rect.top, rect.right, rect.bottom);
	}

	void DrawRoundedBorder(HDC hdc, const CRect& rect, COLORREF border, int diameter)
	{
		::SetDCPenColor(hdc, border);
		::SelectObject(hdc, ::GetStockObject(NULL_BRUSH));
		::SelectObject(hdc, ::GetStockObject(DC_PEN));
		::RoundRect(hdc, rect.left, rect.top, rect.right, rect.bottom, diameter, diameter);
		::SelectObject(hdc, ::GetStockObject(DC_BRUSH));
	}

	void DrawSquareBorder(HDC hdc, const CRect& rect, COLORREF border)
	{
		::SetDCPenColor(hdc, border);
		::SelectObject(hdc, ::GetStockObject(NULL_BRUSH));
		::SelectObject(hdc, ::GetStockObject(DC_PEN));
		::Rectangle(hdc, rect.left, rect.top, rect.right, rect.bottom);
		::SelectObject(hdc, ::GetStockObject(DC_BRUSH));
	}

	void DrawTextEllipsis(HDC hdc, const CRect& sourceRect, const std::string& text, COLORREF color, UINT alignment = DT_LEFT)
	{
		CRect rect(sourceRect);
		::SetTextColor(hdc, color);
		::SetBkMode(hdc, TRANSPARENT);
		UINT codePage = CP_UTF8;
		int count = ::MultiByteToWideChar(codePage, MB_ERR_INVALID_CHARS, text.c_str(), -1, nullptr, 0);
		if (count == 0) { codePage = CP_ACP; count = ::MultiByteToWideChar(codePage, 0, text.c_str(), -1, nullptr, 0); }
		if (count <= 0) return;
		std::wstring wide(static_cast<size_t>(count), L'\0');
		::MultiByteToWideChar(codePage, 0, text.c_str(), -1, wide.data(), count);
		::DrawTextW(
			hdc,
			wide.c_str(),
			-1,
			&rect,
			alignment | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
	}

	void DrawRuntimeSelectionIndicator(Gdiplus::Graphics& graphics, const CRect& rect, bool active, COLORREF color)
	{
		const Gdiplus::Color gdipColor(255, GetRValue(color), GetGValue(color), GetBValue(color));
		Gdiplus::Pen pen(gdipColor, 1.2f);
		const int diameter = 12;
		const int left = rect.left + ((rect.Width() - diameter) / 2);
		const int top = rect.top + ((rect.Height() - diameter) / 2);
		graphics.DrawEllipse(&pen, left, top, diameter, diameter);
		if (active)
		{
			Gdiplus::SolidBrush brush(gdipColor);
			graphics.FillEllipse(&brush, left + 3, top + 3, diameter - 6, diameter - 6);
		}
	}

	void DrawRuntimeVisibilityIndicator(Gdiplus::Graphics& graphics, const CRect& rect, bool visible, COLORREF color)
	{
		const Gdiplus::Color gdipColor(255, GetRValue(color), GetGValue(color), GetBValue(color));
		Gdiplus::Pen pen(gdipColor, 1.15f);
		const float centerX = static_cast<float>(rect.left + (rect.Width() / 2));
		const float centerY = static_cast<float>(rect.top + (rect.Height() / 2));
		Gdiplus::GraphicsPath eyePath;
		eyePath.AddBezier(centerX - 7.0f, centerY, centerX - 3.7f, centerY - 4.4f, centerX + 3.7f, centerY - 4.4f, centerX + 7.0f, centerY);
		eyePath.AddBezier(centerX + 7.0f, centerY, centerX + 3.7f, centerY + 4.4f, centerX - 3.7f, centerY + 4.4f, centerX - 7.0f, centerY);
		graphics.DrawPath(&pen, &eyePath);
		graphics.DrawEllipse(&pen, centerX - 2.0f, centerY - 2.0f, 4.0f, 4.0f);
		if (!visible)
			graphics.DrawLine(&pen, centerX - 6.2f, centerY - 6.2f, centerX + 6.2f, centerY + 6.2f);
	}

	void DrawRuntimeIcon(Gdiplus::Graphics& graphics, const std::string& kind, const CRect& rect, COLORREF color)
	{
		const Gdiplus::Color gdipColor(255, GetRValue(color), GetGValue(color), GetBValue(color));
		Gdiplus::Pen pen(gdipColor, 1.35f);
		pen.SetStartCap(Gdiplus::LineCapSquare);
		pen.SetEndCap(Gdiplus::LineCapSquare);
		pen.SetLineJoin(Gdiplus::LineJoinMiter);

		const float centerX = static_cast<float>(rect.left + rect.Width() / 2);
		const float centerY = static_cast<float>(rect.top + rect.Height() / 2);

		if (kind == "settings")
		{
			graphics.DrawLine(&pen, centerX - 8.0f, centerY - 6.0f, centerX - 5.0f, centerY - 6.0f);
			graphics.DrawLine(&pen, centerX - 1.0f, centerY - 6.0f, centerX + 8.0f, centerY - 6.0f);
			graphics.DrawEllipse(&pen, centerX - 5.0f, centerY - 8.0f, 4.0f, 4.0f);
			graphics.DrawLine(&pen, centerX - 8.0f, centerY, centerX + 2.0f, centerY);
			graphics.DrawLine(&pen, centerX + 6.0f, centerY, centerX + 8.0f, centerY);
			graphics.DrawEllipse(&pen, centerX + 2.0f, centerY - 2.0f, 4.0f, 4.0f);
			graphics.DrawLine(&pen, centerX - 8.0f, centerY + 6.0f, centerX - 3.0f, centerY + 6.0f);
			graphics.DrawLine(&pen, centerX + 1.0f, centerY + 6.0f, centerX + 8.0f, centerY + 6.0f);
			graphics.DrawEllipse(&pen, centerX - 3.0f, centerY + 4.0f, 4.0f, 4.0f);
			return;
		}

		if (kind == "datalink")
		{
			graphics.DrawRectangle(&pen, centerX - 9.0f, centerY - 6.5f, 18.0f, 13.0f);
			graphics.DrawLine(&pen, centerX - 9.0f, centerY - 6.5f, centerX, centerY + 0.5f);
			graphics.DrawLine(&pen, centerX + 9.0f, centerY - 6.5f, centerX, centerY + 0.5f);
			graphics.DrawLine(&pen, centerX - 9.0f, centerY + 6.5f, centerX - 2.0f, centerY + 0.5f);
			graphics.DrawLine(&pen, centerX + 9.0f, centerY + 6.5f, centerX + 2.0f, centerY + 0.5f);
			return;
		}

		if (kind == "groups")
		{
			const Gdiplus::PointF topLayer[] = {
				Gdiplus::PointF(centerX, centerY - 8.0f),
				Gdiplus::PointF(centerX + 8.0f, centerY - 4.0f),
				Gdiplus::PointF(centerX, centerY),
				Gdiplus::PointF(centerX - 8.0f, centerY - 4.0f)
			};
			const Gdiplus::PointF middleLayer[] = {
				Gdiplus::PointF(centerX - 8.0f, centerY),
				Gdiplus::PointF(centerX, centerY + 4.0f),
				Gdiplus::PointF(centerX + 8.0f, centerY)
			};
			const Gdiplus::PointF bottomLayer[] = {
				Gdiplus::PointF(centerX - 8.0f, centerY + 4.0f),
				Gdiplus::PointF(centerX, centerY + 8.0f),
				Gdiplus::PointF(centerX + 8.0f, centerY + 4.0f)
			};
			graphics.DrawPolygon(&pen, topLayer, 4);
			graphics.DrawLines(&pen, middleLayer, 3);
			graphics.DrawLines(&pen, bottomLayer, 3);
			return;
		}

		if (kind == "mode")
		{
			Gdiplus::GraphicsPath eyePath;
			eyePath.AddBezier(centerX - 8.5f, centerY, centerX - 5.3f, centerY - 5.0f, centerX + 5.3f, centerY - 5.0f, centerX + 8.5f, centerY);
			eyePath.AddBezier(centerX + 8.5f, centerY, centerX + 5.3f, centerY + 5.0f, centerX - 5.3f, centerY + 5.0f, centerX - 8.5f, centerY);
			graphics.DrawPath(&pen, &eyePath);
			graphics.DrawEllipse(&pen, centerX - 2.75f, centerY - 2.75f, 5.5f, 5.5f);
			return;
		}

		if (kind == "insets")
		{
			graphics.DrawRectangle(&pen, centerX - 8.0f, centerY - 7.0f, 16.0f, 12.0f);
			graphics.DrawLine(&pen, centerX, centerY + 5.0f, centerX, centerY + 9.0f);
			graphics.DrawLine(&pen, centerX - 4.0f, centerY + 9.0f, centerX + 4.0f, centerY + 9.0f);
			return;
		}

		if (kind == "profile")
		{
			graphics.DrawRectangle(&pen, centerX - 8.0f, centerY - 7.0f, 16.0f, 14.0f);
			graphics.DrawEllipse(&pen, centerX - 5.0f, centerY - 4.0f, 4.0f, 4.0f);
			graphics.DrawArc(&pen, centerX - 6.5f, centerY, 7.0f, 6.0f, 200.0f, 140.0f);
			graphics.DrawLine(&pen, centerX + 2.0f, centerY - 3.0f, centerX + 5.0f, centerY - 3.0f);
			graphics.DrawLine(&pen, centerX + 2.0f, centerY, centerX + 5.0f, centerY);
			graphics.DrawLine(&pen, centerX + 2.0f, centerY + 3.0f, centerX + 5.0f, centerY + 3.0f);
			return;
		}

	}

}

struct CSMRRadar::RuntimeMenuPopupRenderer
{
	CSMRRadar& radar;
	HDC hdc;
	Gdiplus::Graphics& graphics;
	const RuntimeMenuPalette& palette;
	const CRect& bounds;
	const std::string& activeProfile;
	const std::string& activeMode;
	const std::vector<AvisoGroup>& groups;
	std::string title, vsidAirport;
	std::vector<RuntimePopupEntry> entries;
	std::vector<AvisoPreset> insetPresets;
	VsmrVsid::InterfaceState vsidState;
	VsmrCdm::InterfaceState cdmState;
	std::vector<VsmrCdm::AirportStatus> cdmAirports;
	DatalinkControlState datalinkState;
	bool cpdlcPanel = false;
	bool insetPopup = false, vsidPopup = false, cdmPopup = false, showPager = false, insetPopupTooShort = false;
	int popupWidth = 0, popupHeight = 0, visibleRows = 0, contentTop = 0;
	HFONT rowFont = nullptr, actionFont = nullptr;
	bool folderView = false;
	bool BuildPopup()
	{
		// ----- Building the popup -----
		if (radar.ActiveRuntimeMenuPopup == RuntimeMenuPopup::Mode)
		{
			title = "Mode";
			const std::vector<DisplayModeSettings> modes = radar.GetProfileDisplayModesForEditor(activeProfile);
			for (size_t index = 0; index < modes.size(); ++index)
			{
				RuntimePopupEntry entry;
				entry.id = "runtime.mode." + std::to_string(index);
				entry.label = modes[index].name;
				entry.indicator = RuntimeIndicator::Selection;
				entry.active = AsciiCaseInsensitiveEquals(modes[index].name, activeMode);
				entries.push_back(entry);
			}
		}
		else if (radar.ActiveRuntimeMenuPopup == RuntimeMenuPopup::RecentAirports)
		{
			title = "Recent airports";
			for (const std::string& airport : radar.RecentAirports)
			{
				RuntimePopupEntry entry;
				entry.id = "runtime.recent-airport." + airport;
				entry.label = airport;
				entry.indicator = RuntimeIndicator::Selection;
				entry.active = airport == radar.getActiveAirport();
				entries.push_back(std::move(entry));
			}
		}
		else if (radar.ActiveRuntimeMenuPopup == RuntimeMenuPopup::Groups)
		{
			title = folderView ? radar.RuntimeMenuGroupFolder : "Groups";
			std::set<std::string> folders;
			for (size_t index = 0; index < groups.size(); ++index)
			{
				if (folderView && groups[index].folder != radar.RuntimeMenuGroupFolder) continue;
				if (!folderView && !groups[index].folder.empty())
				{
					if (folders.insert(groups[index].folder).second)
					{
						RuntimePopupEntry folder;
						folder.id = "runtime.folder." + std::to_string(index);
						folder.label = groups[index].folder;
						entries.push_back(folder);
					}
					continue;
				}
				RuntimePopupEntry entry;
				entry.id = "runtime.group." + std::to_string(index);
				entry.label = groups[index].name;
				entry.indicator = RuntimeIndicator::Visibility;
				entry.active = groups[index].visible;
				entries.push_back(entry);
			}
		}
		else if (radar.ActiveRuntimeMenuPopup == RuntimeMenuPopup::Profile)
		{
			title = "Profile";
			const std::vector<std::string> profiles = radar.GetOrderedProfileNamesForUi();
			for (size_t index = 0; index < profiles.size(); ++index)
			{
				RuntimePopupEntry entry;
				entry.id = "runtime.profile." + std::to_string(index);
				entry.label = profiles[index];
				entry.indicator = RuntimeIndicator::Selection;
				entry.active = AsciiCaseInsensitiveEquals(profiles[index], activeProfile);
				entries.push_back(entry);
			}
		}
		else if (radar.ActiveRuntimeMenuPopup == RuntimeMenuPopup::Datalink)
		{
			title = "vSID";
		}
		else if (radar.ActiveRuntimeMenuPopup == RuntimeMenuPopup::Cdm)
		{
			title = "CDM";
			cdmState = VsmrCdm::GetInterfaceState();
			if (cdmState.panel) cdmAirports = cdmState.panel->airports;
			const auto airport = radar.getActiveAirport();
			std::stable_partition(cdmAirports.begin(), cdmAirports.end(), [&](const VsmrCdm::AirportStatus& value) {
				return value.icao == airport;
			});
		}

		insetPopup = radar.ActiveRuntimeMenuPopup == RuntimeMenuPopup::Insets;
		vsidPopup = radar.ActiveRuntimeMenuPopup == RuntimeMenuPopup::Datalink;
		cdmPopup = radar.ActiveRuntimeMenuPopup == RuntimeMenuPopup::Cdm;
		const bool datalinkPopup = radar.ActiveRuntimeMenuPopup == RuntimeMenuPopup::Datalink;
		vsidState = vsidPopup
			? VsmrVsid::GetInterfaceState(radar.getActiveAirport())
			: VsmrVsid::InterfaceState();
		vsidAirport = vsidPopup
			? VsmrVsid::NormalizeAirport(radar.getActiveAirport())
			: std::string();
		CSMRPlugin* datalinkPlugin = datalinkPopup
			? static_cast<CSMRPlugin*>(radar.GetPlugIn())
			: nullptr;
		datalinkState = datalinkPlugin != nullptr
			? datalinkPlugin->GetDatalinkControlState()
			: DatalinkControlState();
		insetPresets = insetPopup
			? radar.GetAvisoPresets()
			: std::vector<AvisoPreset>();
		popupWidth = cdmPopup ? 290 : vsidPopup ? kVsidPopupWidth
			: (insetPopup ? kInsetPopupWidth : kStandardPopupWidth);
		if (bounds.Width() < popupWidth + 8)
		{
			radar.RuntimeMenuPopupArea.SetRectEmpty();
			return false;
		}
		popupHeight = 0;
		visibleRows = 0;
		showPager = false;
		insetPopupTooShort = false;
		if (cdmPopup)
		{
			const int count = static_cast<int>(cdmAirports.size());
			const int maxOffset = count > 0 ? ((count - 1) / 12) * 12 : 0;
			radar.RuntimeMenuPopupScrollOffset = std::clamp(radar.RuntimeMenuPopupScrollOffset, 0, maxOffset);
			const int rows = ((std::min)(12, count - radar.RuntimeMenuPopupScrollOffset) + 2) / 3;
			popupHeight = cdmState.panel ? kPopupHeaderHeight + 12 + (std::max)(1, rows) * 39 +
				(cdmAirports.size() > 12 ? kPopupPagerHeight : 0) + 8 + 2 * 24 + 4 : 88;
		}
		else if (vsidPopup)
		{
			popupHeight = VsmrParis::Supports(vsidAirport)
				? kVsidLfpgPopupHeight
				: kVsidPopupHeight;
			if (VsmrParis::IsRegional(vsidAirport) && !(vsidAirport == "LFOB" && vsidState.genericConfigurationAvailable)) popupHeight += kPopupActionHeight + 3;
			if (vsidAirport == "LFPG") popupHeight += kPopupActionHeight + 3;
			if (vsidState.genericConfigurationAvailable && VsmrVsid::CanResumeConfiguration(vsidState.configuration))
				popupHeight += kPopupActionHeight + 3;
		}
		else if (!insetPopup)
		{
			const int maximumHeight = (std::max)(80, bounds.Height() - 8);
			int rowCapacity = (maximumHeight - kPopupHeaderHeight - (kPopupPadding * 2)) / kPopupRowHeight;
			rowCapacity = (std::max)(1, rowCapacity);
			showPager = static_cast<int>(entries.size()) > rowCapacity;
			if (showPager)
				rowCapacity = (std::max)(1, (maximumHeight - kPopupHeaderHeight - (kPopupPadding * 2) - kPopupPagerHeight) / kPopupRowHeight);
			visibleRows = (std::min)(rowCapacity, static_cast<int>(entries.size()));
			if (entries.empty())
				popupHeight = kPopupHeaderHeight + 42;
			else
				popupHeight = kPopupHeaderHeight + (kPopupPadding * 2) + (visibleRows * kPopupRowHeight) + (showPager ? kPopupPagerHeight : 0);
		}
		else
		{
			const int presetRows = (std::min)(4, static_cast<int>(insetPresets.size()));
			const bool presetPager = insetPresets.size() > 4;
			popupHeight =
				kPopupHeaderHeight +
				kPopupPadding +
				(4 * kPopupRowHeight) +
				19 +
				(presetRows > 0 ? presetRows * kPopupRowHeight : 32) +
				(presetPager ? kPopupPagerHeight : 0) +
				(4 * kPopupActionHeight) +
				(3 * 3) +
				kPopupPadding;
			insetPopupTooShort = popupHeight > bounds.Height() - 8;
			if (insetPopupTooShort)
				popupHeight = kPopupHeaderHeight + 42;
		}

		return true;
	}

	void addPopupScreenObject(const char* id, const CRect& area, const char* tooltip)
	{
		CRect clippedArea;
		if (::IntersectRect(&clippedArea, &area, &radar.RuntimeMenuPopupArea) && !clippedArea.IsRectEmpty())
			radar.AddRuntimeMenuObject(RUNTIME_MENU_POPUP, id, clippedArea, false, tooltip);
	}

	int beginRoundedClip(const CRect& area)
	{
		const int clipState = ::SaveDC(hdc);
		HRGN clipRegion = ::CreateRoundRectRgn(
			area.left,
			area.top,
			area.right + 1,
			area.bottom + 1,
			kPanelCornerDiameter,
			kPanelCornerDiameter);
		if (clipRegion != nullptr)
		{
			::ExtSelectClipRgn(hdc, clipRegion, RGN_AND);
			::DeleteObject(clipRegion);
		}
		return clipState;
	}

	void drawChoiceRow(const RuntimePopupEntry& entry, const CRect& rowArea)
	{
		const bool hover = entry.enabled && PointInside(rowArea, mouseLocation);
		COLORREF fill = entry.enabled ? palette.listBackground : palette.disabledBackground;
		if (entry.active && entry.indicator == RuntimeIndicator::Selection)
			fill = palette.accent;
		else if (hover)
			fill = palette.buttonHover;
		FillRectColor(hdc, rowArea, fill);
		CRect divider(rowArea.left, rowArea.bottom - 1, rowArea.right, rowArea.bottom);
		FillRectColor(hdc, divider, palette.divider);

		const COLORREF foreground =
			!entry.enabled ? palette.disabledText :
			(entry.active && entry.indicator == RuntimeIndicator::Selection ? palette.accentText : palette.text);
		CRect indicatorArea(rowArea.left + 3, rowArea.top, rowArea.left + 20, rowArea.bottom);
		if (entry.indicator == RuntimeIndicator::Selection)
			DrawRuntimeSelectionIndicator(graphics, indicatorArea, entry.active, foreground);
		else if (entry.indicator == RuntimeIndicator::Visibility)
			DrawRuntimeVisibilityIndicator(graphics, indicatorArea, entry.active, entry.active ? foreground : palette.mutedText);

		::SelectObject(hdc, rowFont);
		const bool folderRow = entry.id.rfind("runtime.folder.", 0) == 0;
		CRect labelArea(rowArea.left + (folderRow ? 8 : 24), rowArea.top, rowArea.right - (folderRow ? 23 : 5), rowArea.bottom);
		DrawTextEllipsis(hdc, labelArea, entry.label, foreground, DT_LEFT);
		if (folderRow)
		{
			CRect arrow(rowArea.right - 21, rowArea.top, rowArea.right - 6, rowArea.bottom);
			DrawTextEllipsis(hdc, arrow, ">", foreground, DT_RIGHT);
		}
		addPopupScreenObject(entry.id.c_str(), rowArea, entry.label.c_str());
	}

	void drawRuntimeButton(
		const char* id,
		const CRect& buttonArea,
		const std::string& label,
		bool enabled,
		bool primary,
		bool danger,
		const std::string& tooltip,
		bool interactive = true)
	{
		const bool hover = enabled && PointInside(buttonArea, mouseLocation);
		COLORREF fill = enabled ? palette.buttonBackground : palette.disabledBackground;
		COLORREF foreground = enabled ? palette.text : palette.disabledText;
		if (enabled && primary)
		{
			fill = hover ? palette.accentHover : palette.accent;
			foreground = palette.accentText;
		}
		else if (enabled && danger)
		{
			fill = hover ? palette.dangerHover : palette.buttonBackground;
			foreground = hover ? RGB(255, 240, 240) : palette.dangerText;
		}
		else if (hover)
		{
			fill = palette.buttonHover;
		}
		DrawRoundedRect(hdc, buttonArea, fill, palette.outerBorder, kControlCornerDiameter);
		::SelectObject(hdc, actionFont);
		DrawTextEllipsis(hdc, buttonArea, label, foreground, DT_CENTER);
		if (enabled && interactive)
			addPopupScreenObject(id, buttonArea, tooltip.c_str());
	}

	void drawSectionLabel(const std::string& label)
	{
		::SelectObject(hdc, actionFont);
		CRect sectionArea(
			radar.RuntimeMenuPopupArea.left + 6,
			contentTop,
			radar.RuntimeMenuPopupArea.right - 6,
			contentTop + 16);
		DrawTextEllipsis(hdc, sectionArea, label, palette.mutedText);
		contentTop += 16;
	}

	void twoColumnAreas(int height, CRect& left, CRect& right)
	{
		const int gap = 3;
		const int padding = kPopupPadding;
		const int availableWidth = radar.RuntimeMenuPopupArea.Width() - (padding * 2) - gap;
		const int leftWidth = availableWidth / 2;
		left = CRect(
			radar.RuntimeMenuPopupArea.left + padding,
			contentTop,
			radar.RuntimeMenuPopupArea.left + padding + leftWidth,
			contentTop + height);
		right = CRect(
			left.right + gap,
			contentTop,
			radar.RuntimeMenuPopupArea.right - padding,
			contentTop + height);
	}

	void drawStatusLamp(const CRect& area, std::optional<bool> active)
	{
		const COLORREF color = !active.has_value() ? RGB(204, 162, 65) :
			(*active ? RGB(74, 213, 93) : RGB(230, 67, 59));
		const Gdiplus::Color ink(255, GetRValue(color), GetGValue(color), GetBValue(color));
		Gdiplus::Pen ring(ink, 1.0f);
		Gdiplus::SolidBrush fill(ink);
		const int diameter = 12;
		const int x = area.left + (area.Width() - diameter) / 2;
		const int y = area.top + (area.Height() - diameter) / 2;
		graphics.DrawEllipse(&ring, x, y, diameter, diameter);
		if (active.has_value()) graphics.FillEllipse(&fill, x + 3, y + 3, diameter - 6, diameter - 6);
		else
		{
			::SelectObject(hdc, actionFont);
			DrawTextEllipsis(hdc, area, "?", color, DT_CENTER);
		}
	}

	void drawIntegrationTitle(const char* sectionTitle, const char* state, std::optional<bool> online)
	{
		CRect area(radar.RuntimeMenuPopupArea.left + kPopupPadding, contentTop,
			radar.RuntimeMenuPopupArea.right - kPopupPadding, contentTop + kPopupHeaderHeight - 1);
		FillRectColor(hdc, area, palette.panelTitleBackground);
		FillRectColor(hdc, CRect(area.left, area.bottom - 1, area.right, area.bottom), palette.divider);
		::SelectObject(hdc, rowFont);
		DrawTextEllipsis(hdc, CRect(area.left + 5, area.top, area.right - 92, area.bottom), sectionTitle, palette.text);
		::SelectObject(hdc, actionFont);
		DrawTextEllipsis(hdc, CRect(area.right - 87, area.top, area.right - 25, area.bottom), state, palette.mutedText, DT_RIGHT);
		drawStatusLamp(CRect(area.right - 21, area.top, area.right - 3, area.bottom), online);
		contentTop += kPopupHeaderHeight + 3;
	}

	void DrawDatalink()
	{
		const std::string& normalizedAirport = vsidAirport;
		const bool canSubmit = vsidState.providerReady && !vsidState.commandLineBusy;
		CRect reloadArea, syncArea;
		twoColumnAreas(kPopupActionHeight, reloadArea, syncArea);
		const auto& reload = VsmrVsid::GeneralRuntimeActions[2];
		const auto& sync = VsmrVsid::GeneralRuntimeActions[1];
		drawRuntimeButton(reload.objectId, reloadArea, reload.label, canSubmit, false, false, reload.tooltip);
		drawRuntimeButton(sync.objectId, syncArea, sync.label, canSubmit, false, false, sync.tooltip);
		contentTop += kPopupActionHeight + 3;
		if (vsidState.genericConfigurationAvailable && VsmrVsid::CanResumeConfiguration(vsidState.configuration))
		{
			const auto& resume = VsmrVsid::ConfigurationRuntimeActions[0];
			CRect resumeArea(reloadArea.left, contentTop, syncArea.right, contentTop + kPopupActionHeight);
			drawRuntimeButton(resume.objectId, resumeArea, resume.label, canSubmit, false, false, resume.tooltip);
			contentTop += kPopupActionHeight + 3;
		}
		if (VsmrParis::Supports(normalizedAirport))
		{
			contentTop += 6;
			drawSectionLabel(VsmrVsid::ConfigurationSectionLabel(vsidState.configuration));
			const bool available = normalizedAirport == "LFPG" && !vsidState.genericConfigurationAvailable ? canSubmit :
				VsmrVsid::CanSubmitParisCommand(vsidState.providerReady,
					vsidState.commandLineBusy, vsidState.parisCommandsAvailable, normalizedAirport);
			const auto state = vsidState.paris.value_or(VsmrParis::State{});
			const auto selectedRule = VsmrParis::RegionalRule(state);
			CRect leftArea, rightArea;
			if (normalizedAirport == "LFOB" && vsidState.genericConfigurationAvailable)
			{
				twoColumnAreas(kPopupActionHeight, leftArea, rightArea);
				for (std::size_t column = 0; column < VsmrVsid::BeauvaisActions.size(); ++column)
				{
					const auto& choice = VsmrVsid::BeauvaisActions[column];
					drawRuntimeButton(choice.objectId, column == 0 ? leftArea : rightArea, choice.label, available,
						state.pg == (column == 0 ? VsmrParis::Flow::West : VsmrParis::Flow::East), false, choice.tooltip);
				}
				contentTop += kPopupActionHeight + 3;
			}
			else if (VsmrParis::IsRegional(normalizedAirport))
			{
				for (std::size_t row = 0; row < 2; ++row)
				{
					twoColumnAreas(kPopupActionHeight, leftArea, rightArea);
					for (std::size_t column = 0; column < 2; ++column)
					{
						const auto index = row * 2 + column;
						const auto& choice = VsmrVsid::RegionalActions[index];
						drawRuntimeButton(choice.objectId, column == 0 ? leftArea : rightArea,
							choice.label, available && vsidState.regionalCommandsAvailable,
							selectedRule == VsmrParis::RegionalRules[index], false, choice.tooltip);
					}
					contentTop += kPopupActionHeight + 3;
				}
			}
			else
			{
				twoColumnAreas(kPopupActionHeight, leftArea, rightArea);
				const auto& linked = VsmrVsid::LfpgLinkActions[0];
				const auto& unlinked = VsmrVsid::LfpgLinkActions[1];
				const char* linkTooltip = normalizedAirport == "LFPG" && !vsidState.genericConfigurationAvailable
					? "Toggle LFPG opposing. Clicking the published selection does nothing; if status is unknown, either button toggles the rule."
					: nullptr;
				drawRuntimeButton(linked.objectId, leftArea, linked.label, available,
					state.linked == true, false, linkTooltip ? linkTooltip : linked.tooltip);
				drawRuntimeButton(unlinked.objectId, rightArea, unlinked.label, available,
					state.linked == false, false, linkTooltip ? linkTooltip : unlinked.tooltip);
				contentTop += kPopupActionHeight + 3;
				if (normalizedAirport == "LFPG")
				{
					twoColumnAreas(kPopupActionHeight, leftArea, rightArea);
					for (const auto& mode : VsmrVsid::LfpgModeActions)
					{
						const bool minimumTaxiing = mode.action == VsmrVsid::CommandAction::LfpgMinimumTaxiing;
						const auto taxiMode = vsidState.liveLfpgTaxiAvailable
							? vsidState.lfpgTaxiMode : vsidState.lastSubmittedLfpgTaxiMode;
						const bool selected = VsmrVsid::IsLfpgTaxiActionSelected(mode.action, taxiMode);
						drawRuntimeButton(mode.objectId, minimumTaxiing ? leftArea : rightArea, mode.label, canSubmit && vsidState.lfpgTaxiCommandsAvailable && !vsidState.lfpgTaxiPending,
							selected, false, vsidState.lfpgTaxiPending ? "Waiting for vSID to confirm the LFPG areas" : vsidState.liveLfpgTaxiAvailable ? mode.tooltip :
							"Live area status unavailable in this vSID build. Highlight shows only the last command sent by vSMR.");
					}
					contentTop += kPopupActionHeight + 3;
				}
			}
		}

	}

	void DrawCpdlc()
	{
		// Drawing PDC controls
		CSMRPlugin* plugin = static_cast<CSMRPlugin*>(radar.GetPlugIn());
		const DatalinkControlState& state = datalinkState;

		auto drawCredentialRow = [&](
			const std::string& label,
			const char* id,
			const std::string& value,
			const std::string& tooltip,
			bool editable)
		{
			CRect labelArea;
			CRect valueArea;
			twoColumnAreas(kPopupActionHeight, labelArea, valueArea);
			labelArea.left += 4;
			::SelectObject(hdc, actionFont);
			DrawTextEllipsis(hdc, labelArea, label, palette.text);
			drawRuntimeButton(
				id,
				valueArea,
				value,
				editable && plugin != nullptr && !state.remoteSession && !state.connected && !state.connecting,
				false,
				false,
				tooltip);
			contentTop += kPopupActionHeight + 3;
		};
		// PINEDE knows the station by its EuroScope callsign, so it is shown, not edited
		drawCredentialRow(
			"Station",
			"runtime.datalink.station",
			state.logonCallsign.empty() ? "Not connected" : state.logonCallsign,
			"PDC requests are routed to this EuroScope callsign",
			false);
		drawCredentialRow(
			"Key",
			"runtime.datalink.credentials",
			state.hasKey ? "Change..." : "Set...",
			"Edit the PINEDE PDC key",
			true);

		CRect pollArea;
		CRect connectionArea;
		twoColumnAreas(kPopupActionHeight, pollArea, connectionArea);
		drawRuntimeButton(
			"runtime.datalink.poll",
			pollArea,
			state.pollInProgress ? "Polling..." : "Poll",
			plugin != nullptr && !state.remoteSession && state.connected && !state.pollInProgress && !state.yieldedToDman,
			false,
			false,
			state.yieldedToDman ? "PDC handled by DMAN: vSMR does not poll PINEDE" :
			state.degraded ? "PINEDE unavailable. Requests may be stale. Retry now." : "Ask PINEDE for PDC requests now");
		// PINEDE takes one poller per station, and DMAN is polling this one
		const bool canConnect = state.controllerConnected && state.hasKey && !state.yieldedToDman;
		drawRuntimeButton(
			"runtime.datalink.connection",
			connectionArea,
			state.remoteSession ? "Primary" : state.connected ? "Disconnect" : (state.connecting ? "Cancel" : "Connect"),
			plugin != nullptr && !state.remoteSession && (state.connected || state.connecting || canConnect),
			!state.connected && !state.connecting,
			state.connected,
			state.connected || state.connecting ? "Disconnect PDC" : "Connect PDC");
		contentTop += kPopupActionHeight + 3;
	}

	void DrawChoices()
	{
		// Drawing mode, group, or profile choices
		if (entries.empty())
		{
		::SelectObject(hdc, actionFont);
		CRect emptyArea(
			radar.RuntimeMenuPopupArea.left + 4,
			contentTop,
			radar.RuntimeMenuPopupArea.right - 4,
			radar.RuntimeMenuPopupArea.bottom - 4);
		const std::string emptyText =
			radar.ActiveRuntimeMenuPopup == RuntimeMenuPopup::RecentAirports ? "No recent airports." :
			radar.ActiveRuntimeMenuPopup == RuntimeMenuPopup::Groups ? "No AVISO groups." :
			radar.ActiveRuntimeMenuPopup == RuntimeMenuPopup::Mode ? "No modes in this profile." :
			"No profiles.";
		DrawTextEllipsis(hdc, emptyArea, emptyText, palette.mutedText, DT_CENTER);
		}
		else
		{
		const int maximumOffset = (std::max)(0, static_cast<int>(entries.size()) - visibleRows);
		radar.RuntimeMenuPopupScrollOffset = std::clamp(radar.RuntimeMenuPopupScrollOffset, 0, maximumOffset);
		const int endIndex = (std::min)(
			static_cast<int>(entries.size()),
			radar.RuntimeMenuPopupScrollOffset + visibleRows);
		const CRect listArea(
			radar.RuntimeMenuPopupArea.left + kPopupPadding,
			contentTop,
			radar.RuntimeMenuPopupArea.right - kPopupPadding,
			contentTop + (visibleRows * kPopupRowHeight));
		DrawRoundedRect(
			hdc,
			listArea,
			palette.listBackground,
			palette.outerBorder,
			kPanelCornerDiameter);
		const int listClipState = beginRoundedClip(listArea);

		for (int index = radar.RuntimeMenuPopupScrollOffset; index < endIndex; ++index)
		{
			CRect rowArea(
				radar.RuntimeMenuPopupArea.left + kPopupPadding,
				contentTop,
				radar.RuntimeMenuPopupArea.right - kPopupPadding,
				contentTop + kPopupRowHeight);
			const auto& choice = entries[static_cast<size_t>(index)];
			drawChoiceRow(choice, rowArea);
			contentTop += kPopupRowHeight;
		}
		::RestoreDC(hdc, listClipState);
		DrawRoundedBorder(hdc, listArea, palette.outerBorder, kPanelCornerDiameter);

		if (showPager)
		{
			CRect previousArea(
				radar.RuntimeMenuPopupArea.left + kPopupPadding,
				contentTop + 1,
				radar.RuntimeMenuPopupArea.CenterPoint().x - 1,
				contentTop + 1 + kPopupControlHeight);
			CRect nextArea(
				radar.RuntimeMenuPopupArea.CenterPoint().x + 1,
				contentTop + 1,
				radar.RuntimeMenuPopupArea.right - kPopupPadding,
				contentTop + 1 + kPopupControlHeight);
			const bool canPrevious = radar.RuntimeMenuPopupScrollOffset > 0;
			const bool canNext = radar.RuntimeMenuPopupScrollOffset < maximumOffset;
			DrawRoundedRect(hdc, previousArea, canPrevious ? palette.buttonBackground : palette.disabledBackground, palette.outerBorder, kControlCornerDiameter);
			DrawRoundedRect(hdc, nextArea, canNext ? palette.buttonBackground : palette.disabledBackground, palette.outerBorder, kControlCornerDiameter);
			::SelectObject(hdc, actionFont);
			DrawTextEllipsis(hdc, previousArea, "Previous", canPrevious ? palette.text : palette.disabledText, DT_CENTER);
			DrawTextEllipsis(hdc, nextArea, "Next", canNext ? palette.text : palette.disabledText, DT_CENTER);
			if (canPrevious)
				addPopupScreenObject(folderView ? "runtime.folder-page.previous" : "runtime.page.previous", previousArea, "Previous choices");
			if (canNext)
				addPopupScreenObject(folderView ? "runtime.folder-page.next" : "runtime.page.next", nextArea, "Next choices");
		}
		}
	}

	void DrawInsetVisibility()
	{
		// Drawing inset visibility and preset controls
		const int avisoWindowId = APPWINDOW_AVISO - APPWINDOW_BASE;
		const int weatherWindowId = APPWINDOW_WEATHER - APPWINDOW_BASE;
		const int timerWindowId = APPWINDOW_TIMER - APPWINDOW_BASE;
		const struct
		{
			const char* id;
			const char* resetId;
			const char* label;
			int appWindowId;
		} insetRows[] = {
			{ "runtime.inset.aviso", "runtime.inset.reset.aviso", "AVISO", avisoWindowId },
			{ "runtime.inset.srw1", "runtime.inset.reset.srw1", "SRW", 1 },
			{ "runtime.inset.weather", nullptr, "Weather", weatherWindowId },
			{ "runtime.inset.timer", nullptr, "Timer", timerWindowId }
		};
		const CRect insetListArea(
			radar.RuntimeMenuPopupArea.left + kPopupPadding,
			contentTop,
			radar.RuntimeMenuPopupArea.right - kPopupPadding,
			contentTop + (static_cast<int>(_countof(insetRows)) * kPopupRowHeight));
		DrawRoundedRect(
			hdc,
			insetListArea,
			palette.listBackground,
			palette.outerBorder,
			kPanelCornerDiameter);
		const int insetListClipState = beginRoundedClip(insetListArea);
		for (const auto& inset : insetRows)
		{
			const auto display = radar.appWindowDisplays.find(inset.appWindowId);
			RuntimePopupEntry entry;
			entry.id = inset.id;
			entry.label = inset.label;
			entry.indicator = RuntimeIndicator::Visibility;
			entry.active = display != radar.appWindowDisplays.end() && display->second;
			CRect rowArea(
				radar.RuntimeMenuPopupArea.left + kPopupPadding,
				contentTop,
				radar.RuntimeMenuPopupArea.right - kPopupPadding,
				contentTop + kPopupRowHeight);
			CRect visibilityArea(rowArea);
			if (inset.resetId != nullptr)
				visibilityArea.right -= 51;
			drawChoiceRow(entry, visibilityArea);
			if (inset.resetId != nullptr)
			{
				CRect resetArea(
					visibilityArea.right + 4,
					rowArea.top + 4,
					rowArea.right - 7,
					rowArea.bottom - 4);
				DrawRoundedRect(
					hdc,
					resetArea,
					PointInside(resetArea, mouseLocation) ? palette.buttonHover : palette.buttonBackground,
					palette.outerBorder,
					kControlCornerDiameter);
				::SelectObject(hdc, actionFont);
				DrawTextEllipsis(hdc, resetArea, "Reset", palette.text, DT_CENTER);
				addPopupScreenObject(inset.resetId, resetArea, "Reset this inset view");
			}
			contentTop += kPopupRowHeight;
		}
		::RestoreDC(hdc, insetListClipState);
		DrawRoundedBorder(hdc, insetListArea, palette.outerBorder, kPanelCornerDiameter);
	}

	void DrawInsetPresets()
	{
		::SelectObject(hdc, actionFont);
		CRect sectionArea(
			radar.RuntimeMenuPopupArea.left + 5,
			contentTop,
			radar.RuntimeMenuPopupArea.right - 5,
			contentTop + 19);
		DrawTextEllipsis(hdc, sectionArea, "PRESET", palette.mutedText);
		contentTop += 19;

		const std::vector<AvisoPreset>& presets = insetPresets;
		const std::string activePreset = radar.GetActiveAvisoPresetName();
		const int presetRows = (std::min)(4, static_cast<int>(presets.size()));
		const int maximumPresetOffset = (std::max)(0, static_cast<int>(presets.size()) - presetRows);
		radar.RuntimeMenuPopupScrollOffset = std::clamp(radar.RuntimeMenuPopupScrollOffset, 0, maximumPresetOffset);
		if (presets.empty())
		{
			CRect emptyArea(
				radar.RuntimeMenuPopupArea.left + kPopupPadding,
				contentTop,
				radar.RuntimeMenuPopupArea.right - kPopupPadding,
				contentTop + 32);
			DrawTextEllipsis(hdc, emptyArea, "No inset presets.", palette.mutedText, DT_CENTER);
			contentTop += 32;
		}
		else
		{
			const CRect presetListArea(
				radar.RuntimeMenuPopupArea.left + kPopupPadding,
				contentTop,
				radar.RuntimeMenuPopupArea.right - kPopupPadding,
				contentTop + (presetRows * kPopupRowHeight));
			DrawRoundedRect(
				hdc,
				presetListArea,
				palette.listBackground,
				palette.outerBorder,
				kPanelCornerDiameter);
			const int presetListClipState = beginRoundedClip(presetListArea);
			for (int row = 0; row < presetRows; ++row)
			{
				const int presetIndex = radar.RuntimeMenuPopupScrollOffset + row;
				RuntimePopupEntry entry;
				entry.id = "runtime.preset." + std::to_string(presetIndex);
				entry.label = presets[static_cast<size_t>(presetIndex)].name;
				entry.indicator = RuntimeIndicator::Selection;
				entry.active = AsciiCaseInsensitiveEquals(entry.label, activePreset);
				CRect rowArea(
					radar.RuntimeMenuPopupArea.left + kPopupPadding,
					contentTop,
					radar.RuntimeMenuPopupArea.right - kPopupPadding,
					contentTop + kPopupRowHeight);
				drawChoiceRow(entry, rowArea);
				contentTop += kPopupRowHeight;
			}
			::RestoreDC(hdc, presetListClipState);
			DrawRoundedBorder(hdc, presetListArea, palette.outerBorder, kPanelCornerDiameter);
		}

		if (presets.size() > 4)
		{
			CRect previousArea(
				radar.RuntimeMenuPopupArea.left + kPopupPadding,
				contentTop + 1,
				radar.RuntimeMenuPopupArea.CenterPoint().x - 1,
				contentTop + 1 + kPopupControlHeight);
			CRect nextArea(
				radar.RuntimeMenuPopupArea.CenterPoint().x + 1,
				contentTop + 1,
				radar.RuntimeMenuPopupArea.right - kPopupPadding,
				contentTop + 1 + kPopupControlHeight);
			const bool canPrevious = radar.RuntimeMenuPopupScrollOffset > 0;
			const bool canNext = radar.RuntimeMenuPopupScrollOffset < maximumPresetOffset;
			DrawRoundedRect(hdc, previousArea, canPrevious ? palette.buttonBackground : palette.disabledBackground, palette.outerBorder, kControlCornerDiameter);
			DrawRoundedRect(hdc, nextArea, canNext ? palette.buttonBackground : palette.disabledBackground, palette.outerBorder, kControlCornerDiameter);
			::SelectObject(hdc, actionFont);
			DrawTextEllipsis(hdc, previousArea, "Previous", canPrevious ? palette.text : palette.disabledText, DT_CENTER);
			DrawTextEllipsis(hdc, nextArea, "Next", canNext ? palette.text : palette.disabledText, DT_CENTER);
			if (canPrevious)
				addPopupScreenObject("runtime.preset.page.previous", previousArea, "Previous presets");
			if (canNext)
				addPopupScreenObject("runtime.preset.page.next", nextArea, "Next presets");
			contentTop += kPopupPagerHeight;
		}
	}

	void DrawPresetActions()
	{
		const auto& presets = insetPresets;
		const std::string activePreset = radar.GetActiveAvisoPresetName();
		const std::string defaultPreset = radar.GetDefaultAvisoPresetName();

		const bool hasActivePreset =
			!activePreset.empty() &&
			std::any_of(presets.begin(), presets.end(), [&](const AvisoPreset& preset)
			{
				return AsciiCaseInsensitiveEquals(preset.name, activePreset);
			});
		const bool hasDefaultPreset = !defaultPreset.empty();
		const bool clearDefaultAction =
			hasDefaultPreset && (!hasActivePreset || AsciiCaseInsensitiveEquals(activePreset, defaultPreset));
		const bool canChangeDefault = hasActivePreset || hasDefaultPreset;
		enum class ActionTone
		{
			Normal,
			Primary,
			Danger
		};

		const struct
		{
			const char* id;
			std::string label;
			bool enabled;
			ActionTone tone;
		} actions[] = {
			{ "runtime.preset.none", "No preset", true, ActionTone::Normal },
			{ "runtime.preset.save", "Save current", true, ActionTone::Primary },
			{ "runtime.preset.update", "Update", hasActivePreset, ActionTone::Normal },
			{ "runtime.preset.rename", "Rename", hasActivePreset, ActionTone::Normal },
			{ "runtime.preset.duplicate", "Duplicate", hasActivePreset, ActionTone::Normal },
			{ "runtime.preset.default", clearDefaultAction ? "Clear default" : "Set default", canChangeDefault, ActionTone::Normal },
			{ "runtime.preset.reset", "Reload", hasActivePreset, ActionTone::Normal },
			{ "runtime.preset.delete", "Delete", hasActivePreset, ActionTone::Danger }
		};

		const int actionGap = 3;
		const int actionWidth =
			(radar.RuntimeMenuPopupArea.Width() - (kPopupPadding * 2) - actionGap) / 2;
		for (size_t index = 0; index < _countof(actions); ++index)
		{
			const int column = static_cast<int>(index % 2);
			const int row = static_cast<int>(index / 2);
			CRect actionArea(
				radar.RuntimeMenuPopupArea.left + kPopupPadding + (column * (actionWidth + actionGap)),
				contentTop + (row * (kPopupActionHeight + actionGap)),
				radar.RuntimeMenuPopupArea.left + kPopupPadding + (column * (actionWidth + actionGap)) + actionWidth,
				contentTop + (row * (kPopupActionHeight + actionGap)) + kPopupActionHeight);
			const bool enabled = actions[index].enabled;
			const bool hover = enabled && PointInside(actionArea, mouseLocation);
			COLORREF fill = palette.buttonBackground;
			COLORREF foreground = palette.text;
			if (!enabled)
			{
				fill = palette.disabledBackground;
				foreground = palette.disabledText;
			}
			else if (actions[index].tone == ActionTone::Primary)
			{
				fill = hover ? palette.accentHover : palette.accent;
				foreground = palette.accentText;
			}
			else if (actions[index].tone == ActionTone::Danger)
			{
				fill = hover ? palette.dangerHover : palette.buttonBackground;
				foreground = hover ? RGB(255, 240, 240) : palette.dangerText;
			}
			else if (hover)
			{
				fill = palette.buttonHover;
			}
			DrawRoundedRect(hdc, actionArea, fill, palette.outerBorder, kControlCornerDiameter);
			::SelectObject(hdc, actionFont);
			DrawTextEllipsis(hdc, actionArea, actions[index].label, foreground, DT_CENTER);
			if (enabled)
				addPopupScreenObject(actions[index].id, actionArea, actions[index].label.c_str());
		}
	}

	void DrawIntegrationPopups()
	{
		const int firstHeight = popupHeight;
		const int combinedHeight = firstHeight + kIntegrationPopupGap + kCpdlcPopupHeight;
		const bool stacked = combinedHeight <= bounds.Height() - 8;
		const int groupWidth = stacked ? popupWidth : popupWidth * 2 + kIntegrationPopupGap;
		const int groupHeight = stacked ? combinedHeight : (std::max)(firstHeight, kCpdlcPopupHeight);
		if (groupWidth > bounds.Width() - 8 || groupHeight > bounds.Height() - 8) return;
		int left = radar.RuntimeMenuArea.right + kPopupGap;
		if (left + groupWidth > bounds.right - 4)
			left = radar.RuntimeMenuArea.left - kPopupGap - groupWidth;
		left = std::clamp(left, static_cast<int>(bounds.left + 4), static_cast<int>(bounds.right - groupWidth - 4));
		const int top = std::clamp(static_cast<int>(radar.RuntimeMenuArea.top + 8),
			static_cast<int>(bounds.top + 4), static_cast<int>(bounds.bottom - groupHeight - 4));
		DrawPopup(left, top);
		const CRect vsidArea = radar.RuntimeMenuPopupArea;
		cpdlcPanel = true;
		title = "PDC";
		popupHeight = kCpdlcPopupHeight;
		DrawPopup(stacked ? left : left + popupWidth + kIntegrationPopupGap,
			stacked ? top + firstHeight + kIntegrationPopupGap : top);
		radar.RuntimeMenuSecondaryPopupArea = radar.RuntimeMenuPopupArea;
		radar.RuntimeMenuPopupArea = vsidArea;
	}

	void DrawCdm()
	{
		if (!cdmState.panel)
		{
			::SelectObject(hdc, actionFont);
			CRect line(radar.RuntimeMenuPopupArea.left + 8, contentTop + 5,
				radar.RuntimeMenuPopupArea.right - 8, contentTop + 26);
			DrawTextEllipsis(hdc, line, !cdmState.bridgeCompatible ? "Load EuroScopeBridge.dll and CDM." :
				!cdmState.providerReady ? "Load the CDM plugin." : "Update CDM to enable its airport panel.", palette.mutedText, DT_CENTER);
			line.OffsetRect(0, 22);
			DrawTextEllipsis(hdc, line, "Aircraft timing tags remain independent.", palette.mutedText, DT_CENTER);
			return;
		}
		const auto& panel = *cdmState.panel;
		const int total = static_cast<int>(cdmAirports.size());
		const int maximumOffset = total > 0 ? ((total - 1) / 12) * 12 : 0;
		radar.RuntimeMenuPopupScrollOffset = std::clamp(radar.RuntimeMenuPopupScrollOffset, 0, maximumOffset);
		const int start = radar.RuntimeMenuPopupScrollOffset;
		const int count = (std::min)(12, total - start);
		contentTop += 3;
		const int left = radar.RuntimeMenuPopupArea.left + 6;
		const int width = (radar.RuntimeMenuPopupArea.Width() - 12 - 8) / 3;
		for (int i = 0; i < count; ++i)
		{
			const auto& airport = cdmAirports[static_cast<size_t>(start + i)];
			CRect card(left + (i % 3) * (width + 4), contentTop + (i / 3) * 39,
				left + (i % 3) * (width + 4) + width, contentTop + (i / 3) * 39 + 35);
			const COLORREF fill = airport.pending ? RGB(255, 200, 30) : airport.local ? RGB(0, 145, 55) :
				airport.master.empty() ? RGB(190, 35, 45) : RGB(145, 35, 150);
			DrawRoundedRect(hdc, card, fill, airport.icao == radar.getActiveAirport() ? palette.accentText : palette.outerBorder,
				kControlCornerDiameter);
			const COLORREF foreground = airport.pending ? RGB(40, 35, 15) : RGB(255, 255, 255);
			CRect upper = card; upper.bottom = upper.top + 18;
			::SelectObject(hdc, rowFont);
			DrawTextEllipsis(hdc, upper, airport.icao, foreground, DT_CENTER);
			CRect lower = card; lower.top += 17;
			::SelectObject(hdc, actionFont);
			DrawTextEllipsis(hdc, lower, airport.pending ? "Pending" : airport.local ? "Master" :
				airport.master.empty() ? "No Master" : airport.master, foreground, DT_CENTER);
			if (!cdmState.commandLineBusy && !airport.pending)
			{
				const std::string tooltip = airport.icao + (airport.local ? ": click to become Slave." : ": click to become Master.") +
					(airport.master.empty() ? "" : " Current Master: " + airport.master + ".") + " Right-click: capacity / BMI.";
				addPopupScreenObject(("runtime.cdm.airport." + airport.icao).c_str(), card, tooltip.c_str());
			}
		}
		if (count == 0)
		{
			CRect message(left, contentTop, radar.RuntimeMenuPopupArea.right - 3, contentTop + 35);
			DrawTextEllipsis(hdc, message, "No CDM airports configured.", palette.mutedText, DT_CENTER);
		}
		contentTop += (std::max)(1, (count + 2) / 3) * 39;
		if (total > 12)
		{
			const int half = (radar.RuntimeMenuPopupArea.Width() - 16) / 2;
			drawRuntimeButton("runtime.cdm.page.previous", CRect(left, contentTop, left + half, contentTop + 21),
				"Previous", start > 0, false, false, "Previous CDM airports");
			drawRuntimeButton("runtime.cdm.page.next", CRect(left + half + 4, contentTop, left + half * 2 + 4, contentTop + 21),
				"Next", start + count < total, false, false, "Next CDM airports");
			contentTop += kPopupPagerHeight;
		}
		FillRectColor(hdc, CRect(left, contentTop + 2, radar.RuntimeMenuPopupArea.right - 6, contentTop + 3), palette.divider);
		contentTop += 8;
		const bool canOpen = !cdmState.commandLineBusy && !cdmState.proxy;
		const bool knownAirport = std::any_of(cdmAirports.begin(), cdmAirports.end(), [&](const VsmrCdm::AirportStatus& airport) {
			return airport.icao == radar.getActiveAirport();
		});
		const int half = (radar.RuntimeMenuPopupArea.Width() - 16) / 2;
		const std::string viewHelp = cdmState.proxy ? "Open CDM floating panels in the primary EuroScope instance" :
			"Open or close the draggable CDM panel";
		drawRuntimeButton("runtime.cdm.atfcm", CRect(left, contentTop, left + half, contentTop + 24),
			"ATFCM", canOpen, panel.atfcm, false, viewHelp);
		drawRuntimeButton("runtime.cdm.capacity", CRect(left + half + 4, contentTop, left + half * 2 + 4, contentTop + 24),
			panel.bmi ? "BMI" : "Runway capacity", canOpen && knownAirport,
			panel.capacityAirport == radar.getActiveAirport(), false, knownAirport ? viewHelp : "Select a configured CDM airport");
		contentTop += 28;
		drawRuntimeButton("runtime.cdm.native-panel", CRect(left, contentTop, left + half, contentTop + 24),
			"Original panel", canOpen, panel.nativePanel, false, "Show or hide the original CDM airport panel");
		drawRuntimeButton("runtime.cdm.refresh", CRect(left + half + 4, contentTop, left + half * 2 + 4, contentTop + 24),
			"Refresh CDM", !cdmState.commandLineBusy, false, false, "Ask CDM to refresh its operational data");
	}

	void DrawPopup(int forcedLeft = -1, int forcedTop = -1)
	{
		// ----- Drawing the popup -----
		const int popupRightCandidate = radar.RuntimeMenuArea.right + kPopupGap;
		int popupLeft = popupRightCandidate;
		if (popupRightCandidate + popupWidth > bounds.right - 4)
			popupLeft = radar.RuntimeMenuArea.left - kPopupGap - popupWidth;
		popupLeft = std::clamp(
			popupLeft,
			static_cast<int>(bounds.left + 4),
			static_cast<int>(bounds.right - popupWidth - 4));

		int popupTop = radar.RuntimeMenuArea.top + 8;
		if (popupTop + popupHeight > bounds.bottom - 4)
			popupTop = bounds.bottom - popupHeight - 4;
		popupTop = (std::max)(static_cast<int>(bounds.top + 4), popupTop);
		if (forcedLeft >= 0) popupLeft = forcedLeft;
		if (forcedTop >= 0) popupTop = forcedTop;
		radar.RuntimeMenuPopupArea = CRect(popupLeft, popupTop, popupLeft + popupWidth, popupTop + popupHeight);

		DrawRoundedRect(hdc, radar.RuntimeMenuPopupArea, palette.popupBackground, palette.outerBorder, kPanelCornerDiameter);
		radar.AddRuntimeMenuObject(RUNTIME_MENU_POPUP, cpdlcPanel ? "runtime.popup.cpdlc" : "runtime.popup", radar.RuntimeMenuPopupArea, false, title.c_str());
		const int popupClipDc = ::SaveDC(hdc);
		HRGN popupClip = ::CreateRoundRectRgn(
			radar.RuntimeMenuPopupArea.left,
			radar.RuntimeMenuPopupArea.top,
			radar.RuntimeMenuPopupArea.right + 1,
			radar.RuntimeMenuPopupArea.bottom + 1,
			kPanelCornerDiameter,
			kPanelCornerDiameter);
		if (popupClip != nullptr)
		{
			::ExtSelectClipRgn(hdc, popupClip, RGN_AND);
			::DeleteObject(popupClip);
		}
		const Gdiplus::GraphicsState popupGraphicsState = graphics.Save();
		graphics.SetClip(
			Gdiplus::Rect(
				radar.RuntimeMenuPopupArea.left,
				radar.RuntimeMenuPopupArea.top,
				radar.RuntimeMenuPopupArea.Width(),
				radar.RuntimeMenuPopupArea.Height()),
			Gdiplus::CombineModeIntersect);

		CRect titleArea(
			radar.RuntimeMenuPopupArea.left + 1,
			radar.RuntimeMenuPopupArea.top + 1,
			radar.RuntimeMenuPopupArea.right - 1,
			radar.RuntimeMenuPopupArea.top + kPopupHeaderHeight);
		FillRectColor(hdc, titleArea, palette.panelTitleBackground);
		CRect titleDivider(titleArea.left, titleArea.bottom - 1, titleArea.right, titleArea.bottom);
		FillRectColor(hdc, titleDivider, palette.divider);

		HFONT headerFont = static_cast<HFONT>(radar.RuntimeOverlayFont.GetSafeHandle());
		rowFont = headerFont;
		actionFont = static_cast<HFONT>(radar.RuntimeMenuActionFont.GetSafeHandle());

		HFONT oldFont = static_cast<HFONT>(::SelectObject(hdc, headerFont));
		CRect titleText(titleArea.left + 7, titleArea.top, titleArea.right - 7, titleArea.bottom);
		if (cdmPopup)
		{
			contentTop = titleArea.top;
			drawIntegrationTitle("CDM", cdmState.providerReady ? "Online" : "Offline", cdmState.providerReady);
		}
		else if (vsidPopup)
		{
			contentTop = titleArea.top;
			if (cpdlcPanel)
				// DMAN serving this station's PDC is a working PDC, not an outage
				drawIntegrationTitle("PDC", datalinkState.yieldedToDman ? "DMAN" :
					datalinkState.degraded ? "Degraded" : datalinkState.connected ? "Online" : (datalinkState.connecting ? "Connecting" : "Offline"),
					datalinkState.yieldedToDman ? std::optional<bool>{true} :
					(datalinkState.connecting || datalinkState.degraded) ? std::optional<bool>{} : std::optional<bool>{datalinkState.connected});
			else
				drawIntegrationTitle("vSID", vsidState.lfpgTaxiPending ? "Pending" : vsidState.providerReady ? "Online" : "Offline",
					vsidState.lfpgTaxiPending ? std::optional<bool>{} : std::optional<bool>{vsidState.providerReady});
		}
		else DrawTextEllipsis(hdc, titleText, insetPopup ? "Insets" : title, palette.text);

		contentTop = titleArea.bottom + kPopupPadding;
		if (cdmPopup) DrawCdm();
		else if (vsidPopup && cpdlcPanel) DrawCpdlc();
		else if (vsidPopup) DrawDatalink();
		else if (!insetPopup) DrawChoices();
		else if (insetPopupTooShort)
		{
			::SelectObject(hdc, actionFont);
			CRect messageArea(radar.RuntimeMenuPopupArea.left + 5, contentTop,
				radar.RuntimeMenuPopupArea.right - 5, radar.RuntimeMenuPopupArea.bottom - 4);
			DrawTextEllipsis(hdc, messageArea, "Increase radar height.", palette.mutedText, DT_CENTER);
		}
		else
		{
			DrawInsetVisibility();
			DrawInsetPresets();
			DrawPresetActions();
		}
		graphics.Restore(popupGraphicsState);
		::RestoreDC(hdc, popupClipDc);
		DrawRoundedBorder(hdc, radar.RuntimeMenuPopupArea, palette.outerBorder, kPanelCornerDiameter);
		::SelectObject(hdc, oldFont);
	}
};

void CSMRRadar::AddRuntimeMenuObject(int type, const char* id, RECT area, bool movable, const char* message)
{
	if (!RuntimeMenuPaintOnly)
	{
		RuntimeMenuHitTargets.push_back({ type, id != nullptr ? id : "", area });
		AddScreenObject(type, id, area, movable, message);
	}
}

void CSMRRadar::ProtectRuntimeMenuDuringHostPaint(HWND window, HDC eraseDc) const noexcept
{
	if (!IsInsetsOnly() || IsShutdownRequested() ||
		window != AvisoRefreshHostWindow.load(std::memory_order_acquire)) return;
	if (RuntimeMenuArea.left != RuntimeMenuPosition.x || RuntimeMenuArea.top != RuntimeMenuPosition.y ||
		RuntimeMenuArea.Height() != (RuntimeMenuMinimized ? kDragHeight : kRailHeight)) return;
	// Keep the previous opaque menu visible while the host paints its targets.
	// The final pass below replaces it in one blit, rather than erasing/rebuilding it.
	const CRect popup = ActiveRuntimeMenuPopup == RuntimeMenuPopup::None ? CRect(0, 0, 0, 0) : RuntimeMenuPopupArea;
	const CRect secondary = ActiveRuntimeMenuPopup == RuntimeMenuPopup::None ? CRect(0, 0, 0, 0) : RuntimeMenuSecondaryPopupArea;
	for (CRect area : { RuntimeMenuArea, popup, secondary })
	{
		if (area.IsRectEmpty()) continue;
		area.OffsetRect(RuntimeMenuDcOrigin);
		if (eraseDc) {
			POINT corners[] = { { area.left, area.top }, { area.right, area.bottom } };
			::DPtoLP(eraseDc, corners, 2);
			::ExcludeClipRect(eraseDc, corners[0].x, corners[0].y, corners[1].x, corners[1].y);
		} else ::ValidateRect(window, &area);
	}
}

void CSMRRadar::RepaintRuntimeMenuAfterHost(HWND window) noexcept
{
	if (!IsInsetsOnly() || IsShutdownRequested() || RuntimeMenuPaintOnly || RuntimeMenuArea.IsRectEmpty() ||
		window != AvisoRefreshHostWindow.load(std::memory_order_acquire)) return;
	HDC dc = ::GetDC(window);
	if (dc == nullptr) return;
	CRect area(RuntimeMenuArea);
	for (const CRect popup : { RuntimeMenuPopupArea, RuntimeMenuSecondaryPopupArea })
		if (!popup.IsRectEmpty()) area.UnionRect(area, popup);
	// This renderer mixes GDI, GDI+ and device-coordinate clipping regions.
	// Keep its logical coordinates identical to bitmap coordinates. Translating
	// the memory DC alone shifts GDI but not every GDI+/region operation.
	const SIZE surface = VsmrRendering::RuntimeMenuSurfaceSize(area);
	if (!surface.cx || !surface.cy) { ::ReleaseDC(window, dc); return; }
	HDC buffer = ::CreateCompatibleDC(dc);
	HBITMAP bitmap = buffer ? ::CreateCompatibleBitmap(dc, surface.cx, surface.cy) : nullptr;
	if (!bitmap) { if (buffer) ::DeleteDC(buffer); ::ReleaseDC(window, dc); return; }
	const HGDIOBJ previous = ::SelectObject(buffer, bitmap);
	const int left = area.left + RuntimeMenuDcOrigin.x, top = area.top + RuntimeMenuDcOrigin.y;
	::BitBlt(buffer, area.left, area.top, area.Width(), area.Height(), dc, left, top, SRCCOPY);
	RuntimeMenuPaintOnly = true;
	try
	{
		Gdiplus::Graphics graphics(buffer);
		graphics.SetPageUnit(Gdiplus::UnitPixel);
		RenderRuntimeMenu(buffer, graphics);
		graphics.Flush(Gdiplus::FlushIntentionSync);
		::GdiFlush();
		::BitBlt(dc, left, top, area.Width(), area.Height(), buffer, area.left, area.top, SRCCOPY);
	}
	catch (...) { /* A cosmetic final pass must not disrupt the host. */ }
	RuntimeMenuPaintOnly = false;
	::SelectObject(buffer, previous);
	::DeleteObject(bitmap);
	::DeleteDC(buffer);
	::ReleaseDC(window, dc);
}

void CSMRRadar::RenderRuntimeMenu(HDC hdc, Gdiplus::Graphics& graphics)
{
	if (hdc == nullptr)
		return;
	graphics.Flush(Gdiplus::FlushIntentionSync);
	::GdiFlush();
	if (!RuntimeMenuPaintOnly) ::GetViewportOrgEx(hdc, &RuntimeMenuDcOrigin);

	const bool dayTheme = GetUiColorTheme() == "day";
	const RuntimeMenuPalette palette = ResolveRuntimeMenuPalette(dayTheme);
	const COLORREF kOuterBorder = palette.outerBorder;
	const COLORREF kRailBackground = palette.railBackground;
	const COLORREF kTitleBackground = palette.titleBackground;
	const COLORREF kTitleStripe = palette.titleStripe;
	const COLORREF kButtonBackground = palette.buttonBackground;
	const COLORREF kButtonHover = palette.buttonHover;
	const COLORREF kAccent = palette.accent;
	const COLORREF kText = palette.text;
	const COLORREF kMutedText = palette.mutedText;
	const COLORREF kAccentText = palette.accentText;
	const COLORREF kDisabledText = palette.disabledText;

	CRect bounds(GetRadarArea());
	CRect chatArea(GetChatArea());
	bounds.NormalizeRect();
	chatArea.NormalizeRect();
	if (!chatArea.IsRectEmpty() && chatArea.top > bounds.top && chatArea.top < bounds.bottom)
		bounds.bottom = chatArea.top;
	const int railHeight = RuntimeMenuMinimized ? kDragHeight : kRailHeight;
	if (bounds.Width() < kRailWidth + 8 || bounds.Height() < railHeight + 8)
		return;
	// A transient invalid/undersized host DC during activation must not leave
	// an already visible rail with no clickable targets until an SDK hover.
	if (!RuntimeMenuPaintOnly)
		RuntimeMenuHitTargets.clear();

	if (!RuntimeMenuPositionInitialized)
	{
		RuntimeMenuPosition.x = bounds.left + 14;
		RuntimeMenuPosition.y = bounds.top + ((bounds.Height() - railHeight) / 2);
		RuntimeMenuPositionInitialized = true;
		if (RuntimeMenuStateLoaded)
			PublishSharedRuntimeMenuPosition(false);
	}

	const LONG minLeft = bounds.left + 4;
	const LONG maxLeft = bounds.right - kRailWidth - 4;
	const LONG minTop = bounds.top + 4;
	const LONG maxTop = bounds.bottom - railHeight - 4;
	const LONG renderedLeft = std::clamp(RuntimeMenuPosition.x, minLeft, maxLeft);
	const LONG renderedTop = std::clamp(RuntimeMenuPosition.y, minTop, maxTop);
	RuntimeMenuArea = CRect(
		renderedLeft,
		renderedTop,
		renderedLeft + kRailWidth,
		renderedTop + railHeight);

	// ----- Drawing the rail -----
	const int savedDc = ::SaveDC(hdc);
	::SelectObject(hdc, ::GetStockObject(DC_BRUSH));
	::SelectObject(hdc, ::GetStockObject(DC_PEN));
	if (RuntimeOverlayFont.GetSafeHandle() != nullptr)
		::SelectObject(hdc, RuntimeOverlayFont.GetSafeHandle());
	const Gdiplus::GraphicsState initialGraphicsState = graphics.Save();
	graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

	DrawSquareRect(hdc, RuntimeMenuArea, kRailBackground, kOuterBorder);

	CRect dragArea(
		RuntimeMenuArea.left + 1,
		RuntimeMenuArea.top + 1,
		RuntimeMenuArea.right - 1,
		RuntimeMenuArea.top + kDragHeight);
	const int dragClipDc = ::SaveDC(hdc);
	HRGN railClip = ::CreateRectRgn(
		RuntimeMenuArea.left,
		RuntimeMenuArea.top,
		RuntimeMenuArea.right + 1,
		RuntimeMenuArea.bottom + 1);
	if (railClip != nullptr)
	{
		::ExtSelectClipRgn(hdc, railClip, RGN_AND);
		::DeleteObject(railClip);
	}
	FillRectColor(hdc, dragArea, kTitleBackground);
	const int stripeDc = ::SaveDC(hdc);
	if (stripeDc != 0)
	{
		::IntersectClipRect(
			hdc,
			dragArea.left,
			dragArea.top,
			dragArea.right,
			dragArea.bottom);
		::SetDCPenColor(hdc, kTitleStripe);
		for (int x = dragArea.left - dragArea.Height(); x < dragArea.right; x += 5)
		{
			::MoveToEx(hdc, x, dragArea.bottom, nullptr);
			::LineTo(hdc, x + dragArea.Height(), dragArea.top);
			::MoveToEx(hdc, x + 1, dragArea.bottom, nullptr);
			::LineTo(hdc, x + dragArea.Height() + 1, dragArea.top);
		}
		::RestoreDC(hdc, stripeDc);
	}
	::RestoreDC(hdc, dragClipDc);
	DrawSquareBorder(hdc, RuntimeMenuArea, kOuterBorder);
	AddRuntimeMenuObject(
		RUNTIME_MENU_RAIL,
		"runtime.drag",
		dragArea,
		true,
		RuntimeMenuMinimized
			? "Drag vSMR runtime menu; right-click to expand"
			: "Drag vSMR runtime menu; right-click to minimize");

	if (RuntimeMenuMinimized)
	{
		if (IsInsetsOnly())
			DrawTextEllipsis(hdc, dragArea, "vSMR", kText, DT_CENTER);
		ActiveRuntimeMenuPopup = RuntimeMenuPopup::None;
		RuntimeMenuPopupScrollOffset = 0;
		RuntimeMenuPopupArea.SetRectEmpty();
	RuntimeMenuSecondaryPopupArea.SetRectEmpty();
		graphics.Restore(initialGraphicsState);
		::RestoreDC(hdc, savedDc);
		return;
	}

	CRect airportArea(
		RuntimeMenuArea.left + 4,
		RuntimeMenuArea.top + kDragHeight + kRailPadding,
		RuntimeMenuArea.right - 4,
		RuntimeMenuArea.top + kDragHeight + kRailPadding + kAirportRowHeight);
	const bool airportEditing = RuntimeInlineEditType == RuntimeInlineEditKind::Airport;
	const bool airportHover = !airportEditing && PointInside(airportArea, mouseLocation);
	DrawRoundedRect(
		hdc,
		airportArea,
		airportHover ? kButtonHover : kButtonBackground,
		kOuterBorder,
		kControlCornerDiameter);
	if (!airportEditing)
		DrawTextEllipsis(hdc, airportArea, getActiveAirport(), kText, DT_CENTER);
	AddRuntimeMenuObject(
		RUNTIME_MENU_RAIL,
		"runtime.airport",
		airportArea,
		false,
		"Left-click: edit airport. Right-click: five recent airports.");

	const std::string activeProfile = GetActiveProfileNameForEditor();
	const std::string activeMode = activeProfile.empty() ? "" : GetActiveProfileDisplayModeForEditor(activeProfile);
	const std::vector<AvisoGroup> groups = GetAvisoGroups();
	if (ActiveRuntimeMenuPopup != RuntimeMenuPopup::Groups) RuntimeMenuGroupFolder.clear();
	size_t visibleGroupCount = 0;
	for (const AvisoGroup& group : groups)
	{
		if (group.visible)
			++visibleGroupCount;
	}

	struct RailButton
	{
		const char* id;
		const char* icon;
		const char* tooltip;
		RuntimeMenuPopup popup;
	};
	const RailButton buttons[] = {
		{ "runtime.button.mode", "mode", "Mode", RuntimeMenuPopup::Mode },
		{ "runtime.button.groups", "groups", "Groups", RuntimeMenuPopup::Groups },
		{ "runtime.button.insets", "insets", "Insets", RuntimeMenuPopup::Insets },
		{ "runtime.button.profile", "profile", "Profile", RuntimeMenuPopup::Profile },
		{ "runtime.button.datalink", "vsid", "vSID / PDC", RuntimeMenuPopup::Datalink },
		{ "runtime.button.cdm", "cdm", "CDM", RuntimeMenuPopup::Cdm },
		{ "runtime.button.control-center", "settings", "Open Control Center", RuntimeMenuPopup::None }
	};

	int buttonTop = airportArea.bottom + kButtonGap;
	for (size_t index = 0; index < _countof(buttons); ++index)
	{
		const RailButton& button = buttons[index];
		CRect buttonArea(
			RuntimeMenuArea.left + 4,
			buttonTop,
			RuntimeMenuArea.left + 4 + kButtonSize,
			buttonTop + kButtonSize);
		const bool popupButton = button.popup != RuntimeMenuPopup::None;
		const bool open = popupButton && ActiveRuntimeMenuPopup == button.popup;
		const bool hover = PointInside(buttonArea, mouseLocation);
		const COLORREF fill = open ? kAccent : (hover ? kButtonHover : kButtonBackground);
		const COLORREF foreground = open ? kAccentText : kText;
		DrawRoundedRect(hdc, buttonArea, fill, kOuterBorder, kControlCornerDiameter);
		if (std::strcmp(button.icon, "cdm") == 0)
		{
			HFONT previousFont = static_cast<HFONT>(::SelectObject(hdc, RuntimeMenuActionFont.GetSafeHandle()));
			DrawTextEllipsis(hdc, buttonArea, "CDM", foreground, DT_CENTER);
			if (previousFont != nullptr) ::SelectObject(hdc, previousFont);
		}
		else if (std::strcmp(button.icon, "vsid") == 0)
		{
			HFONT previousFont = static_cast<HFONT>(
				::SelectObject(hdc, RuntimeMenuActionFont.GetSafeHandle()));
			CRect vsidLabel = buttonArea;
			vsidLabel.bottom = buttonArea.CenterPoint().y;
			CRect cpdlcLabel = buttonArea;
			cpdlcLabel.top = vsidLabel.bottom;
			DrawTextEllipsis(hdc, vsidLabel, "vSID", foreground, DT_CENTER);
			DrawTextEllipsis(hdc, cpdlcLabel, "PDC", foreground, DT_CENTER);
			if (previousFont != nullptr)
				::SelectObject(hdc, previousFont);
		}
		else
		{
			DrawRuntimeIcon(graphics, button.icon, buttonArea, foreground);
		}

		if (popupButton)
		{
			POINT triangle[] = {
				{ buttonArea.right - 2, buttonArea.bottom - 2 },
				{ buttonArea.right - 10, buttonArea.bottom - 2 },
				{ buttonArea.right - 2, buttonArea.bottom - 10 }
			};
			::SetDCBrushColor(hdc, open ? kAccentText : kMutedText);
			::SelectObject(hdc, ::GetStockObject(DC_BRUSH));
			::SelectObject(hdc, ::GetStockObject(NULL_PEN));
			::Polygon(hdc, triangle, _countof(triangle));
			::SelectObject(hdc, ::GetStockObject(DC_PEN));
		}

		if (button.popup == RuntimeMenuPopup::Insets)
		{
			const int appWindowIds[] = {
				APPWINDOW_AVISO - APPWINDOW_BASE,
				1,
				APPWINDOW_WEATHER - APPWINDOW_BASE,
				APPWINDOW_TIMER - APPWINDOW_BASE
			};
			const int dotY = buttonArea.bottom - 6;
			for (int dot = 0; dot < static_cast<int>(_countof(appWindowIds)); ++dot)
			{
				const auto display = appWindowDisplays.find(appWindowIds[dot]);
				const bool visible = display != appWindowDisplays.end() && display->second;
				const int dotX = buttonArea.left + 11 + (dot * 5);
				::SetDCBrushColor(hdc, visible ? kAccentText : kDisabledText);
				::SetDCPenColor(hdc, kOuterBorder);
				::SelectObject(hdc, ::GetStockObject(DC_BRUSH));
				::SelectObject(hdc, ::GetStockObject(DC_PEN));
				::Ellipse(hdc, dotX, dotY, dotX + 4, dotY + 4);
			}
		}

		std::string tooltip = button.tooltip;
		if (button.popup == RuntimeMenuPopup::Mode && !activeMode.empty())
			tooltip += ": " + activeMode;
		else if (button.popup == RuntimeMenuPopup::Groups)
			tooltip += ": " + std::to_string(visibleGroupCount) + "/" + std::to_string(groups.size()) + " visible";
		else if (button.popup == RuntimeMenuPopup::Profile && !activeProfile.empty())
			tooltip += ": " + activeProfile;
		AddRuntimeMenuObject(RUNTIME_MENU_RAIL, button.id, buttonArea, false, tooltip.c_str());
		buttonTop += kButtonSize + kButtonGap;
	}

	RuntimeMenuPopupArea.SetRectEmpty();
	RuntimeMenuSecondaryPopupArea.SetRectEmpty();
	if (ActiveRuntimeMenuPopup == RuntimeMenuPopup::None)
	{
		graphics.Flush(Gdiplus::FlushIntentionSync);
		DrawRuntimeInlineEdit(hdc);
		graphics.Restore(initialGraphicsState);
		::RestoreDC(hdc, savedDc);
		return;
	}

	RuntimeMenuPopupRenderer popup{ *this, hdc, graphics, palette, bounds, activeProfile, activeMode, groups };
	if (popup.BuildPopup())
	{
		if (popup.vsidPopup) popup.DrawIntegrationPopups();
		else
		{
			popup.DrawPopup();
			if (ActiveRuntimeMenuPopup == RuntimeMenuPopup::Groups && !RuntimeMenuGroupFolder.empty())
			{
				const CRect parent = RuntimeMenuPopupArea;
				const int parentScroll = RuntimeMenuPopupScrollOffset;
				RuntimeMenuPopupRenderer child{ *this, hdc, graphics, palette, bounds, activeProfile, activeMode, groups };
				child.folderView = true;
				RuntimeMenuPopupScrollOffset = RuntimeMenuGroupFolderScroll;
				if (child.BuildPopup() && !child.entries.empty() && child.popupHeight <= bounds.Height() - 8 &&
					(parent.right + child.popupWidth <= bounds.right - 4 || parent.left - child.popupWidth >= bounds.left + 4))
				{
					int left = parent.right;
					if (left + child.popupWidth > bounds.right - 4) left = parent.left - child.popupWidth;
					left = std::clamp(left, static_cast<int>(bounds.left + 4), static_cast<int>(bounds.right - child.popupWidth - 4));
					const int top = std::clamp(RuntimeMenuGroupFolderTop, static_cast<int>(bounds.top + 4), static_cast<int>(bounds.bottom - child.popupHeight - 4));
					child.DrawPopup(left, top);
					RuntimeMenuSecondaryPopupArea = RuntimeMenuPopupArea;
				}
				RuntimeMenuGroupFolderScroll = RuntimeMenuPopupScrollOffset;
				RuntimeMenuPopupScrollOffset = parentScroll;
				RuntimeMenuPopupArea = parent;
			}
		}
	}
	graphics.Flush(Gdiplus::FlushIntentionSync);
	DrawRuntimeInlineEdit(hdc);
	graphics.Restore(initialGraphicsState);
	::RestoreDC(hdc, savedDc);
}

void CSMRRadar::DrawRuntimeInlineEdit(HDC dc)
{
	if (dc == nullptr || RuntimeInlineEditType == RuntimeInlineEditKind::None)
		return;
	if (RuntimeInlineEditType == RuntimeInlineEditKind::Preset &&
		ActiveRuntimeMenuPopup != RuntimeMenuPopup::Insets)
		return;
	const RECT area = RuntimeInlineEditArea;
	if (area.right - area.left < 12 || area.bottom - area.top < 12)
		return;
	const int saved = ::SaveDC(dc);
	if (saved == 0) return;
	const bool day = GetUiColorTheme() == "day";
	const COLORREF background = RuntimeInlineEditType == RuntimeInlineEditKind::Preset
		? (day ? RGB(182, 188, 190) : RGB(41, 56, 59))
		: (day ? RGB(173, 181, 183) : RGB(41, 57, 59));
	const COLORREF foreground = day ? RGB(23, 33, 38) : RGB(208, 217, 220);
	const COLORREF accent = day ? RGB(63, 130, 159) : RGB(80, 150, 180);
	const COLORREF selectedForeground = RGB(244, 248, 249);
	::SelectObject(dc, ::GetStockObject(DC_BRUSH));
	::SelectObject(dc, ::GetStockObject(DC_PEN));
	::SetDCBrushColor(dc, background);
	::SetDCPenColor(dc, accent);
	::RoundRect(dc, area.left, area.top, area.right, area.bottom, 6, 6);
	const HFONT font = static_cast<HFONT>((RuntimeInlineEditType == RuntimeInlineEditKind::Airport
		? RuntimeOverlayFont : RuntimeMenuActionFont).GetSafeHandle());
	if (font != nullptr) ::SelectObject(dc, font);
	::SetBkMode(dc, TRANSPARENT);
	::SetTextColor(dc, foreground);
	RECT inner = { area.left + 4, area.top + 2, area.right - 4, area.bottom - 2 };
	::IntersectClipRect(dc, inner.left, inner.top, inner.right, inner.bottom);
	TEXTMETRIC metrics{};
	::GetTextMetrics(dc, &metrics);
	const int top = inner.top + ((inner.bottom - inner.top - metrics.tmHeight) / 2);
	auto width = [&](size_t count)
	{
		if (count == 0) return 0;
		SIZE extent{};
		::GetTextExtentPoint32W(dc, RuntimeInlineEditText.data(),
			static_cast<int>((std::min)(count, RuntimeInlineEditText.size())), &extent);
		return static_cast<int>(extent.cx);
	};
	const int fullWidth = width(RuntimeInlineEditText.size());
	const size_t cursor = (std::min)(RuntimeInlineEditCursor, RuntimeInlineEditText.size());
	const int cursorWidth = width(cursor);
	int left = inner.left + 2;
	if (RuntimeInlineEditType == RuntimeInlineEditKind::Airport &&
		fullWidth < inner.right - inner.left)
		left = inner.left + ((inner.right - inner.left - fullWidth) / 2);
	else if (left + cursorWidth > inner.right - 2)
		left = inner.right - 2 - cursorWidth;
	::ExtTextOutW(dc, left, top, ETO_CLIPPED, &inner,
		RuntimeInlineEditText.data(), static_cast<UINT>(RuntimeInlineEditText.size()), nullptr);
	const size_t begin = (std::min)(RuntimeInlineEditAnchor, cursor);
	const size_t end = (std::max)(RuntimeInlineEditAnchor, cursor);
	if (begin != end)
	{
		const int prefixWidth = width(begin);
		const int selectedWidth = width(end) - prefixWidth;
		RECT selected = { left + prefixWidth, top - 1,
			left + prefixWidth + selectedWidth, top + metrics.tmHeight + 1 };
		::SetDCBrushColor(dc, accent);
		::FillRect(dc, &selected, static_cast<HBRUSH>(::GetStockObject(DC_BRUSH)));
		::SetTextColor(dc, selectedForeground);
		::ExtTextOutW(dc, left + prefixWidth, top, ETO_CLIPPED, &inner,
			RuntimeInlineEditText.data() + begin, static_cast<UINT>(end - begin), nullptr);
	}
	else if (((::GetTickCount64() - RuntimeInlineEditCaretTick) / 500) % 2 == 0)
	{
		const int caretX = left + cursorWidth;
		::SetDCPenColor(dc, accent);
		::MoveToEx(dc, caretX, top - 1, nullptr);
		::LineTo(dc, caretX, top + metrics.tmHeight + 1);
	}
	::RestoreDC(dc, saved);
}
