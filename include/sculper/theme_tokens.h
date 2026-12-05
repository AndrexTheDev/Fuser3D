// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// GENERATED FILE - do not edit. Source: branding/theme/tokens.json
// Generator: tools/theme/gen_theme.py --check is a CI gate.

#pragma once

#include <string_view>

namespace sculper::theme {

struct Color {
  float r, g, b, a;
};

inline constexpr std::string_view kThemeName = "Sculper Dark";
inline constexpr std::string_view kThemeVersion = "0.1.0";
inline constexpr std::string_view kProductName = "Sculper";

// --- semantic roles (resolved tokens) ---------------------------------
inline constexpr Color kButtonDangerLabel{1.000000f, 0.372549f, 0.337255f, 1.000000f};
inline constexpr Color kButtonPrimaryBackground{0.560784f, 0.878431f, 0.298039f, 1.000000f};
inline constexpr Color kButtonPrimaryHover{0.650980f, 0.933333f, 0.419608f, 1.000000f};
inline constexpr Color kButtonPrimaryLabel{0.043137f, 0.058824f, 0.054902f, 1.000000f};
inline constexpr Color kButtonPrimaryPress{0.435294f, 0.768627f, 0.215686f, 1.000000f};
inline constexpr Color kButtonSecondaryBackground{0.141176f, 0.203922f, 0.188235f, 1.000000f};
inline constexpr Color kButtonSecondaryLabel{0.909804f, 0.949020f, 0.925490f, 1.000000f};
inline constexpr Color kControlBackground{0.141176f, 0.203922f, 0.188235f, 1.000000f};
inline constexpr Color kControlBorder{0.172549f, 0.231373f, 0.211765f, 1.000000f};
inline constexpr Color kControlFocusRing{0.560784f, 0.878431f, 0.298039f, 1.000000f};
inline constexpr Color kControlHover{0.117647f, 0.160784f, 0.149020f, 1.000000f};
inline constexpr Color kControlPress{0.141176f, 0.203922f, 0.188235f, 1.000000f};
inline constexpr Color kKeyframeMarker{1.000000f, 0.831373f, 0.278431f, 1.000000f};
inline constexpr Color kModifiedMarker{1.000000f, 0.831373f, 0.278431f, 1.000000f};
inline constexpr Color kNumericDragIndicator{1.000000f, 0.831373f, 0.278431f, 1.000000f};
inline constexpr Color kPanelBackground{0.066667f, 0.090196f, 0.082353f, 1.000000f};
inline constexpr Color kPanelBorder{0.121569f, 0.168627f, 0.152941f, 1.000000f};
inline constexpr Color kPanelHeaderBackground{0.066667f, 0.090196f, 0.082353f, 1.000000f};
inline constexpr Color kPanelResizeHandle{0.239216f, 0.317647f, 0.290196f, 1.000000f};
inline constexpr Color kPopupBackground{0.090196f, 0.125490f, 0.113725f, 1.000000f};
inline constexpr Color kPopupBorder{0.172549f, 0.231373f, 0.211765f, 1.000000f};
inline constexpr Color kProgressFill{0.560784f, 0.878431f, 0.298039f, 1.000000f};
inline constexpr Color kProgressTrack{0.141176f, 0.203922f, 0.188235f, 1.000000f};
inline constexpr Color kSelectionFill{0.305882f, 0.486275f, 0.200000f, 1.000000f};
inline constexpr Color kSelectionOutline{0.560784f, 0.878431f, 0.298039f, 1.000000f};
inline constexpr Color kStatusError{1.000000f, 0.372549f, 0.337255f, 1.000000f};
inline constexpr Color kStatusInfo{0.262745f, 0.850980f, 0.768627f, 1.000000f};
inline constexpr Color kStatusSuccess{0.560784f, 0.878431f, 0.298039f, 1.000000f};
inline constexpr Color kStatusWarning{0.949020f, 0.698039f, 0.235294f, 1.000000f};
inline constexpr Color kTabActiveLabel{0.909804f, 0.949020f, 0.925490f, 1.000000f};
inline constexpr Color kTabActiveUnderline{0.560784f, 0.878431f, 0.298039f, 1.000000f};
inline constexpr Color kTabInactiveLabel{0.662745f, 0.741176f, 0.701961f, 1.000000f};
inline constexpr Color kTabInactiveUnderline{0.305882f, 0.486275f, 0.200000f, 1.000000f};
inline constexpr Color kTextDisabled{0.352941f, 0.419608f, 0.392157f, 1.000000f};
inline constexpr Color kTextOnAccent{0.043137f, 0.058824f, 0.054902f, 1.000000f};
inline constexpr Color kTextPrimary{0.909804f, 0.949020f, 0.925490f, 1.000000f};
inline constexpr Color kTextSecondary{0.662745f, 0.741176f, 0.701961f, 1.000000f};
inline constexpr Color kTextTertiary{0.486275f, 0.568627f, 0.533333f, 1.000000f};
inline constexpr Color kViewportActive{1.000000f, 0.831373f, 0.278431f, 1.000000f};
inline constexpr Color kViewportAxisX{0.894118f, 0.360784f, 0.360784f, 1.000000f};
inline constexpr Color kViewportAxisY{0.486275f, 0.827451f, 0.360784f, 1.000000f};
inline constexpr Color kViewportAxisZ{0.360784f, 0.549020f, 0.894118f, 1.000000f};
inline constexpr Color kViewportBackground{0.043137f, 0.058824f, 0.054902f, 1.000000f};
inline constexpr Color kViewportCursor{1.000000f, 0.831373f, 0.278431f, 1.000000f};
inline constexpr Color kViewportGridMajor{0.141176f, 0.200000f, 0.188235f, 1.000000f};
inline constexpr Color kViewportGridMinor{0.101961f, 0.141176f, 0.129412f, 1.000000f};
inline constexpr Color kViewportOverlayScrim{0.043137f, 0.058824f, 0.054902f, 0.800000f};
inline constexpr Color kViewportSelection{0.560784f, 0.878431f, 0.298039f, 1.000000f};
inline constexpr Color kViewportWire{0.290196f, 0.372549f, 0.341176f, 1.000000f};
inline constexpr Color kWindowBackground{0.043137f, 0.058824f, 0.054902f, 1.000000f};

// --- raw tokens -------------------------------------------------------
inline constexpr Color kTokenAccentAmber = {0.949020f, 0.698039f, 0.235294f, 1.000000f};
inline constexpr Color kTokenAccentGreen = {0.560784f, 0.878431f, 0.298039f, 1.000000f};
inline constexpr Color kTokenAccentGreenDim = {0.305882f, 0.486275f, 0.200000f, 1.000000f};
inline constexpr Color kTokenAccentGreenHover = {0.650980f, 0.933333f, 0.419608f, 1.000000f};
inline constexpr Color kTokenAccentGreenPress = {0.435294f, 0.768627f, 0.215686f, 1.000000f};
inline constexpr Color kTokenAccentRed = {1.000000f, 0.372549f, 0.337255f, 1.000000f};
inline constexpr Color kTokenAccentTeal = {0.262745f, 0.850980f, 0.768627f, 1.000000f};
inline constexpr Color kTokenAccentYellow = {1.000000f, 0.831373f, 0.278431f, 1.000000f};
inline constexpr Color kTokenBgActive = {0.141176f, 0.203922f, 0.188235f, 1.000000f};
inline constexpr Color kTokenBgBase = {0.043137f, 0.058824f, 0.054902f, 1.000000f};
inline constexpr Color kTokenBgElevated = {0.090196f, 0.125490f, 0.113725f, 1.000000f};
inline constexpr Color kTokenBgHover = {0.117647f, 0.160784f, 0.149020f, 1.000000f};
inline constexpr Color kTokenBgPanel = {0.066667f, 0.090196f, 0.082353f, 1.000000f};
inline constexpr Color kTokenBorderDefault = {0.172549f, 0.231373f, 0.211765f, 1.000000f};
inline constexpr Color kTokenBorderStrong = {0.239216f, 0.317647f, 0.290196f, 1.000000f};
inline constexpr Color kTokenBorderSubtle = {0.121569f, 0.168627f, 0.152941f, 1.000000f};
inline constexpr Color kTokenTextDisabled = {0.352941f, 0.419608f, 0.392157f, 1.000000f};
inline constexpr Color kTokenTextOnAccent = {0.043137f, 0.058824f, 0.054902f, 1.000000f};
inline constexpr Color kTokenTextPrimary = {0.909804f, 0.949020f, 0.925490f, 1.000000f};
inline constexpr Color kTokenTextSecondary = {0.662745f, 0.741176f, 0.701961f, 1.000000f};
inline constexpr Color kTokenTextTertiary = {0.486275f, 0.568627f, 0.533333f, 1.000000f};
inline constexpr Color kTokenViewportActive = {1.000000f, 0.831373f, 0.278431f, 1.000000f};
inline constexpr Color kTokenViewportAxisX = {0.894118f, 0.360784f, 0.360784f, 1.000000f};
inline constexpr Color kTokenViewportAxisY = {0.486275f, 0.827451f, 0.360784f, 1.000000f};
inline constexpr Color kTokenViewportAxisZ = {0.360784f, 0.549020f, 0.894118f, 1.000000f};
inline constexpr Color kTokenViewportCursor = {1.000000f, 0.831373f, 0.278431f, 1.000000f};
inline constexpr Color kTokenViewportGridMajor = {0.141176f, 0.200000f, 0.188235f, 1.000000f};
inline constexpr Color kTokenViewportGridMinor = {0.101961f, 0.141176f, 0.129412f, 1.000000f};
inline constexpr Color kTokenViewportOverlayScrim = {0.043137f, 0.058824f, 0.054902f, 0.800000f};
inline constexpr Color kTokenViewportSelection = {0.560784f, 0.878431f, 0.298039f, 1.000000f};
inline constexpr Color kTokenViewportWire = {0.290196f, 0.372549f, 0.341176f, 1.000000f};

// --- metrics ----------------------------------------------------------
inline constexpr int kSpace2 = 2;
inline constexpr int kSpace4 = 4;
inline constexpr int kSpace6 = 6;
inline constexpr int kSpace8 = 8;
inline constexpr int kSpace12 = 12;
inline constexpr int kSpace16 = 16;
inline constexpr int kSpace24 = 24;
inline constexpr int kSpace32 = 32;
inline constexpr int kRadiusControl = 4;
inline constexpr int kRadiusPanel = 6;
inline constexpr int kRadiusPill = 999;
inline constexpr int kBorderWidth = 1;
inline constexpr int kFocusRingWidth = 2;
inline constexpr int kTypeComfortableSize = 13;
inline constexpr int kTypeDefaultSize = 12;
inline constexpr int kTypeDenseSize = 11;
inline constexpr int kTypeHeadingSize = 16;
inline constexpr int kTypeNumericSize = 12;
inline constexpr int kDensityComfortableRow = 28;
inline constexpr int kDensityCompactRow = 20;
inline constexpr int kDensityDefaultRow = 24;

}  // namespace sculper::theme
