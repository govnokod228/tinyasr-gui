#pragma once

#include <d2d1.h>
#include <cstdint>

inline D2D1_COLOR_F rgba(uint32_t rgb, float alpha = 1.0f) {
    return D2D1_COLOR_F{static_cast<float>((rgb >> 16) & 0xFF) / 255.0f,
                        static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
                        static_cast<float>(rgb & 0xFF) / 255.0f, alpha};
}

inline D2D1_COLOR_F withAlpha(D2D1_COLOR_F c, float alpha) {
    c.a = alpha;
    return c;
}

inline D2D1_COLOR_F mixColor(D2D1_COLOR_F a, D2D1_COLOR_F b, float t) {
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    return D2D1_COLOR_F{a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t,
                        a.a + (b.a - a.a) * t};
}

namespace theme {

constexpr uint32_t Bg = 0x0B0E14;
constexpr uint32_t Panel = 0x11151D;
constexpr uint32_t PanelBorder = 0x212836;
constexpr uint32_t ControlBg = 0x131821;
constexpr uint32_t ControlBgHover = 0x1A212D;
constexpr uint32_t ControlBorder = 0x242C3A;
constexpr uint32_t ControlBorderHover = 0x37445B;
constexpr uint32_t SegmentSelected = 0x222B45;
constexpr uint32_t SegmentSelectedBorder = 0x3B4D88;
constexpr uint32_t Accent = 0x6C7CFF;
constexpr uint32_t AccentHover = 0x8492FF;
constexpr uint32_t AccentPressed = 0x5866E6;
constexpr uint32_t Cyan = 0x6FD6F5;
constexpr uint32_t Text = 0xEDF1F7;
constexpr uint32_t TextDim = 0xA9B4C8;
constexpr uint32_t TextMuted = 0x79859B;
constexpr uint32_t TextFaint = 0x505B70;
constexpr uint32_t Green = 0x4CD99B;
constexpr uint32_t Red = 0xFF5E6C;
constexpr uint32_t RedHover = 0xFF7481;
constexpr uint32_t RedPressed = 0xE14B59;
constexpr uint32_t BluePartial = 0x8FB4FF;
constexpr uint32_t PartialTail = 0x74829C;
constexpr uint32_t Amber = 0xF2B755;
constexpr uint32_t HoverBg = 0x1C2432;
constexpr uint32_t PopupBg = 0x141923;
constexpr uint32_t PopupBorder = 0x2D3749;
constexpr uint32_t InputBg = 0x0D1118;
constexpr uint32_t SelectedItemBg = 0x1D2740;
constexpr uint32_t HoverItemBg = 0x1B2231;
constexpr uint32_t Divider = 0x1E2532;

}  // namespace theme
