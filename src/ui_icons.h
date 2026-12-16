#pragma once

#include <d2d1.h>
#include <cstdint>

namespace icons {

enum class Icon {
    Mic,
    Speaker,
    ChevronDown,
    Globe,
    Search,
    Record,
    Stop,
    Copy,
    Save,
    Trash,
    Check,
    Close,
    Minimize,
    Maximize,
    Restore,
    ArrowDown,
    Sparkle,
    Waveform,
    Dialog,
    Undo,
    Redo,
    Import,
    Keyboard,
};

// Draws a vector icon centered at `center` in a square of size `size` DIPs.
void draw(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, ID2D1StrokeStyle* roundStroke, Icon icon,
          D2D1_POINT_2F center, float size, uint32_t rgb, float alpha = 1.0f);

}  // namespace icons
