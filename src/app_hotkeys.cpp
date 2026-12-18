// Rebindable hotkeys: combo parsing/validation, command dispatch, the Hotkeys modal panel
// and its Direct2D rendering.

#include "app.h"

#include <algorithm>
#include <cwctype>

namespace {

struct KeyNameEntry {
    UINT vk;
    const wchar_t* name;
};

const KeyNameEntry kKeyNames[] = {
    {'A', L"A"}, {'B', L"B"}, {'C', L"C"}, {'D', L"D"}, {'E', L"E"}, {'F', L"F"}, {'G', L"G"}, {'H', L"H"},
    {'I', L"I"}, {'J', L"J"}, {'K', L"K"}, {'L', L"L"}, {'M', L"M"}, {'N', L"N"}, {'O', L"O"}, {'P', L"P"},
    {'Q', L"Q"}, {'R', L"R"}, {'S', L"S"}, {'T', L"T"}, {'U', L"U"}, {'V', L"V"}, {'W', L"W"}, {'X', L"X"},
    {'Y', L"Y"}, {'Z', L"Z"},
    {'0', L"0"}, {'1', L"1"}, {'2', L"2"}, {'3', L"3"}, {'4', L"4"}, {'5', L"5"}, {'6', L"6"}, {'7', L"7"},
    {'8', L"8"}, {'9', L"9"},
    {VK_F1, L"F1"}, {VK_F2, L"F2"}, {VK_F3, L"F3"}, {VK_F4, L"F4"}, {VK_F5, L"F5"}, {VK_F6, L"F6"},
    {VK_F7, L"F7"}, {VK_F8, L"F8"}, {VK_F9, L"F9"}, {VK_F10, L"F10"}, {VK_F11, L"F11"}, {VK_F12, L"F12"},
    {VK_F13, L"F13"}, {VK_F14, L"F14"}, {VK_F15, L"F15"}, {VK_F16, L"F16"}, {VK_F17, L"F17"}, {VK_F18, L"F18"},
    {VK_F19, L"F19"}, {VK_F20, L"F20"}, {VK_F21, L"F21"}, {VK_F22, L"F22"}, {VK_F23, L"F23"}, {VK_F24, L"F24"},
    {VK_SPACE, L"Space"}, {VK_RETURN, L"Enter"}, {VK_TAB, L"Tab"}, {VK_BACK, L"Backspace"},
    {VK_INSERT, L"Insert"}, {VK_DELETE, L"Delete"}, {VK_HOME, L"Home"}, {VK_END, L"End"},
    {VK_PRIOR, L"PageUp"}, {VK_NEXT, L"PageDown"}, {VK_LEFT, L"Left"}, {VK_RIGHT, L"Right"},
    {VK_UP, L"Up"}, {VK_DOWN, L"Down"}, {VK_PAUSE, L"Pause"}, {VK_SNAPSHOT, L"PrintScreen"},
    {VK_OEM_1, L"Semicolon"}, {VK_OEM_PLUS, L"Plus"}, {VK_OEM_COMMA, L"Comma"}, {VK_OEM_MINUS, L"Minus"},
    {VK_OEM_PERIOD, L"Period"}, {VK_OEM_2, L"Slash"}, {VK_OEM_3, L"Backquote"}, {VK_OEM_4, L"BracketLeft"},
    {VK_OEM_5, L"Backslash"}, {VK_OEM_6, L"BracketRight"}, {VK_OEM_7, L"Quote"}, {VK_OEM_102, L"IntlBackslash"},
    {VK_MULTIPLY, L"NumMultiply"}, {VK_ADD, L"NumAdd"}, {VK_SUBTRACT, L"NumSubtract"},
    {VK_DECIMAL, L"NumDecimal"}, {VK_DIVIDE, L"NumDivide"},
    {VK_NUMPAD0, L"Num0"}, {VK_NUMPAD1, L"Num1"}, {VK_NUMPAD2, L"Num2"}, {VK_NUMPAD3, L"Num3"},
    {VK_NUMPAD4, L"Num4"}, {VK_NUMPAD5, L"Num5"}, {VK_NUMPAD6, L"Num6"}, {VK_NUMPAD7, L"Num7"},
    {VK_NUMPAD8, L"Num8"}, {VK_NUMPAD9, L"Num9"},
};

std::wstring vkName(UINT vk) {
    for (const auto& e : kKeyNames) {
        if (e.vk == vk) return e.name;
    }
    return {};
}

UINT vkFromName(const std::wstring& name) {
    const std::wstring lower = lowerWide(name);
    for (const auto& e : kKeyNames) {
        if (lowerWide(e.name) == lower) return e.vk;
    }
    return 0;
}

bool isFunctionKey(UINT vk) {
    return vk >= VK_F1 && vk <= VK_F24;
}

const wchar_t* actionTitle(int action) {
    switch (action) {
        case 0: return L"Global voice typing";
        case 1: return L"Start / stop recording";
        case 2: return L"Save text";
        case 3: return L"Save audio";
        case 4: return L"Import audio";
        default: return L"";
    }
}

const wchar_t* actionDescription(int action) {
    switch (action) {
        case 0: return L"Works in any application (system-wide)";
        case 1: return L"Start or stop a live recording in TinyASR";
        case 2: return L"Save the transcription as a .txt file";
        case 3: return L"Save the recorded track as a .wav file";
        case 4: return L"Open an audio file for non-realtime transcription";
        default: return L"";
    }
}

bool isReservedCombination(UINT mods, UINT vk) {
    mods &= 0x000F;
    const bool ctrl = (mods & MOD_CONTROL) != 0;
    const bool alt = (mods & MOD_ALT) != 0;
    const bool shift = (mods & MOD_SHIFT) != 0;
    const bool win = (mods & MOD_WIN) != 0;
    // Windows shell / secure attention shortcuts.
    if (ctrl && alt && !shift && !win && vk == VK_DELETE) return true;
    if (alt && !ctrl && !shift && !win && (vk == VK_TAB || vk == VK_ESCAPE || vk == VK_F4)) return true;
    if (ctrl && shift && !alt && !win && vk == VK_ESCAPE) return true;
    if (win && !ctrl && !alt && !shift) {
        if (vk == 'L' || vk == 'D' || vk == 'E' || vk == 'R' || vk == VK_TAB || vk == VK_SPACE) return true;
    }
    return false;
}

}  // namespace

// ---------------------------------------------------------------------------
// Hotkey helpers

App::HotkeyCombo App::defaultHotkey(int action) {
    switch (action) {
        case HotkeyDictation: return HotkeyCombo{MOD_CONTROL, VK_SPACE};
        case HotkeyRecord: return HotkeyCombo{MOD_CONTROL, 'R'};
        case HotkeySaveText: return HotkeyCombo{MOD_CONTROL, 'S'};
        case HotkeySaveAudio: return HotkeyCombo{MOD_CONTROL | MOD_SHIFT, 'S'};
        case HotkeyImportAudio: return HotkeyCombo{MOD_CONTROL, 'O'};
        default: return HotkeyCombo{};
    }
}

std::wstring App::formatHotkeyText(const HotkeyCombo& combo, bool spaced) {
    if (combo.vk == 0) return spaced ? L"Not set" : L"None";
    std::wstring key = vkName(combo.vk);
    if (key.empty()) key = L"Key";
    const std::wstring sep = spaced ? L" + " : L"+";
    std::wstring out;
    auto add = [&](const wchar_t* part) {
        if (!out.empty()) out += sep;
        out += part;
    };
    if (combo.modifiers & MOD_CONTROL) add(L"Ctrl");
    if (combo.modifiers & MOD_ALT) add(L"Alt");
    if (combo.modifiers & MOD_SHIFT) add(L"Shift");
    if (combo.modifiers & MOD_WIN) add(L"Win");
    if (!out.empty()) out += sep;
    out += key;
    return out;
}

bool App::parseHotkeyText(const std::wstring& text, HotkeyCombo& out) {
    out = HotkeyCombo{};
    const std::wstring t = trimWide(text);
    if (t.empty()) return false;
    const std::wstring lower = lowerWide(t);
    if (lower == L"none" || lower == L"not set") return true;
    UINT mods = 0;
    size_t start = 0;
    for (size_t i = 0; i <= t.size(); ++i) {
        if (i != t.size() && t[i] != L'+') continue;
        const std::wstring token = trimWide(std::wstring_view(t).substr(start, i - start));
        start = i + 1;
        if (token.empty()) return false;
        const std::wstring tl = lowerWide(token);
        if (i < t.size()) {
            // Everything before the last '+' has to be a modifier.
            if (tl == L"ctrl" || tl == L"control") mods |= MOD_CONTROL;
            else if (tl == L"alt") mods |= MOD_ALT;
            else if (tl == L"shift") mods |= MOD_SHIFT;
            else if (tl == L"win" || tl == L"windows") mods |= MOD_WIN;
            else return false;
        } else {
            UINT vk = vkFromName(token);
            if (vk == 0 && token.size() == 1) {
                const wchar_t c = static_cast<wchar_t>(std::towupper(token[0]));
                if ((c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9')) vk = static_cast<UINT>(c);
            }
            if (vk == 0) return false;
            out.modifiers = mods & 0x000F;
            out.vk = vk;
            return true;
        }
    }
    return false;
}

bool App::isModifierKey(UINT vk) {
    switch (vk) {
        case VK_SHIFT:
        case VK_LSHIFT:
        case VK_RSHIFT:
        case VK_CONTROL:
        case VK_LCONTROL:
        case VK_RCONTROL:
        case VK_MENU:
        case VK_LMENU:
        case VK_RMENU:
        case VK_LWIN:
        case VK_RWIN:
        case VK_CAPITAL:
        case VK_NUMLOCK:
        case VK_APPS:
            return true;
        default:
            return false;
    }
}

bool App::validateHotkeyCombo(int action, const HotkeyCombo& combo, const HotkeyCombo* fullSet, std::wstring& error) {
    error.clear();
    if (combo.vk == 0) return true;  // unassigned / disabled
    const UINT mods = combo.modifiers & 0x000F;
    if (action < 0 || action >= kHotkeyCount) return false;
    if (isModifierKey(combo.vk) || combo.vk == VK_ESCAPE) {
        error = L"Esc and modifier keys cannot be used in a shortcut.";
        return false;
    }
    if (vkName(combo.vk).empty()) {
        error = L"This key is not supported in shortcuts.";
        return false;
    }
    if (!isFunctionKey(combo.vk) && (mods & (MOD_CONTROL | MOD_ALT | MOD_WIN)) == 0) {
        error = L"Add Ctrl, Alt or Win, or choose a function key (F1–F24).";
        return false;
    }
    if (isReservedCombination(mods, combo.vk)) {
        error = L"This key combination is reserved by Windows.";
        return false;
    }
    // Standard text-editing shortcuts stay fixed to their usual keys.
    const bool plainCtrl = (mods & (MOD_ALT | MOD_SHIFT | MOD_WIN)) == 0 && (mods & MOD_CONTROL) != 0;
    if (plainCtrl) {
        const UINT vk = combo.vk;
        if (vk == 'C' || vk == 'V' || vk == 'X' || vk == 'A' || vk == 'Z' || vk == 'Y') {
            error = L"Ctrl+C, Ctrl+V, Ctrl+X, Ctrl+A and Ctrl+Z/Y are fixed.";
            return false;
        }
        if (action == HotkeyDictation && ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9'))) {
            error = L"Global shortcuts cannot use plain Ctrl + letter or digit.";
            return false;
        }
    }
    if (fullSet) {
        for (int j = 0; j < kHotkeyCount; ++j) {
            if (j == action) continue;
            if (fullSet[j].vk != 0 && fullSet[j] == HotkeyCombo{mods, combo.vk}) {
                error = std::wstring(L"Already assigned to \"") + actionTitle(j) + L"\".";
                return false;
            }
        }
    }
    return true;
}

void App::sanitizeLoadedHotkeys() {
    HotkeyCombo accepted[kHotkeyCount]{};
    for (int i = 0; i < kHotkeyCount; ++i) {
        HotkeyCombo cand = hotkeys_[i];
        cand.modifiers &= 0x000F;
        std::wstring err;
        if (cand.vk == 0) {
            accepted[i] = HotkeyCombo{};
            continue;
        }
        if (validateHotkeyCombo(i, cand, accepted, err)) {
            accepted[i] = cand;
        } else {
            const HotkeyCombo d = defaultHotkey(i);
            std::wstring err2;
            if (validateHotkeyCombo(i, d, accepted, err2)) accepted[i] = d;
            else accepted[i] = HotkeyCombo{};
        }
    }
    for (int i = 0; i < kHotkeyCount; ++i) hotkeys_[i] = accepted[i];
}

bool App::handleCommandHotkey(UINT vk) {
    if (hotkeysOpen_ || popup_ != PopupKind::None) return false;
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool win = ((GetKeyState(VK_LWIN) | GetKeyState(VK_RWIN)) & 0x8000) != 0;
    const UINT mods = (ctrl ? MOD_CONTROL : 0) | (alt ? MOD_ALT : 0) | (shift ? MOD_SHIFT : 0) | (win ? MOD_WIN : 0);
    for (int action = HotkeyRecord; action < kHotkeyCount; ++action) {
        const HotkeyCombo& c = hotkeys_[action];
        if (c.vk == 0 || c.vk != vk || (c.modifiers & 0x000F) != mods) continue;
        switch (action) {
            case HotkeyRecord: toggleRecording(); break;
            case HotkeySaveText:
                if (!layoutText_.empty()) saveTranscript();
                break;
            case HotkeySaveAudio: saveAudio(); break;
            case HotkeyImportAudio:
                if (state_ == UiState::Importing) cancelImport();
                else startImportDialog();
                break;
            default: break;
        }
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Panel lifecycle

void App::openHotkeysPanel() {
    if (hotkeysOpen_) return;
    if (dictationActive_ || dictationStopping_) return;
    if (!(state_ == UiState::Idle || state_ == UiState::LoadingModel)) {
        showNotice(L"Stop recording or wait for the import to finish before changing hotkeys.", true, 3200);
        return;
    }
    closePopups();
    for (int i = 0; i < kHotkeyCount; ++i) pendingHotkeys_[i] = hotkeys_[i];
    hotkeyEditingRow_ = -1;
    hotkeyPanelError_.clear();
    hotkeysOpen_ = true;
    pressed_ = Hit::None;
    // Release the system-wide shortcut while editing so the same keys can be captured again.
    if (dictationHotkeyRegistered_) {
        UnregisterHotKey(hwnd_, HOTKEY_DICTATE);
        dictationHotkeyRegistered_ = false;
        hotkeySuspended_ = true;
    }
    hover_ = Hit::None;
    updateLayout();
    invalidate();
}

void App::closeHotkeysPanel(bool restoreHotkey) {
    if (!hotkeysOpen_) return;
    hotkeysOpen_ = false;
    hotkeyEditingRow_ = -1;
    hotkeyPanelError_.clear();
    if (restoreHotkey && hotkeySuspended_) {
        hotkeySuspended_ = false;
        if (hotkeys_[HotkeyDictation].vk != 0) {
            const HotkeyCombo& g = hotkeys_[HotkeyDictation];
            dictationHotkeyRegistered_ =
                RegisterHotKey(hwnd_, HOTKEY_DICTATE, (g.modifiers & 0x000F) | MOD_NOREPEAT, g.vk) != FALSE;
            if (!dictationHotkeyRegistered_) {
                showNotice(L"Global shortcut " + formatHotkeyText(g, true) + L" is unavailable — already in use.", true, 7000);
            }
        }
    }
    updateHover(mouseX_, mouseY_);
    invalidate();
}

void App::resetPendingHotkeysToDefaults() {
    for (int i = 0; i < kHotkeyCount; ++i) pendingHotkeys_[i] = defaultHotkey(i);
    hotkeyEditingRow_ = -1;
    hotkeyPanelError_.clear();
    invalidate();
}

void App::saveHotkeysFromPanel() {
    if (!hotkeysOpen_) return;
    if (hotkeyEditingRow_ >= 0) {
        hotkeyPanelError_ = L"Press a key combination or Esc to cancel capture first.";
        invalidate();
        return;
    }
    for (int i = 0; i < kHotkeyCount; ++i) {
        std::wstring err;
        if (!validateHotkeyCombo(i, pendingHotkeys_[i], pendingHotkeys_, err)) {
            hotkeyPanelError_ = err;
            hotkeyEditingRow_ = i;
            invalidate();
            return;
        }
    }

    // Claim the requested system-wide shortcut. The previous one is unregistered while the panel is open.
    bool newGlobalRegistered = false;
    if (pendingHotkeys_[HotkeyDictation].vk != 0) {
        const HotkeyCombo& g = pendingHotkeys_[HotkeyDictation];
        if (!RegisterHotKey(hwnd_, HOTKEY_DICTATE, (g.modifiers & 0x000F) | MOD_NOREPEAT, g.vk)) {
            hotkeyPanelError_ = L"Shortcut " + formatHotkeyText(g, true) +
                                L" is already in use by another application.";
            invalidate();
            return;
        }
        newGlobalRegistered = true;
    }
    for (int i = 0; i < kHotkeyCount; ++i) hotkeys_[i] = pendingHotkeys_[i];
    dictationHotkeyRegistered_ = newGlobalRegistered;
    hotkeySuspended_ = false;
    hotkeyEditingRow_ = -1;
    hotkeyPanelError_.clear();
    hotkeysOpen_ = false;
    saveSettings();
    showToast(L"Hotkeys saved");
    updateHover(mouseX_, mouseY_);
    invalidate();
}

void App::captureHotkeyKey(UINT vk) {
    if (!hotkeysOpen_ || hotkeyEditingRow_ < 0) return;
    if (isModifierKey(vk)) return;
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool win = ((GetKeyState(VK_LWIN) | GetKeyState(VK_RWIN)) & 0x8000) != 0;
    HotkeyCombo cand;
    cand.modifiers = (ctrl ? MOD_CONTROL : 0) | (alt ? MOD_ALT : 0) | (shift ? MOD_SHIFT : 0) | (win ? MOD_WIN : 0);
    cand.vk = vk;
    if ((vk == VK_BACK || vk == VK_DELETE) && cand.modifiers == 0) {
        pendingHotkeys_[hotkeyEditingRow_] = HotkeyCombo{};
        hotkeyEditingRow_ = -1;
        hotkeyPanelError_.clear();
        invalidate();
        return;
    }
    std::wstring err;
    if (!validateHotkeyCombo(hotkeyEditingRow_, cand, pendingHotkeys_, err)) {
        hotkeyPanelError_ = err;
        invalidate();
        return;
    }
    pendingHotkeys_[hotkeyEditingRow_] = cand;
    hotkeyEditingRow_ = -1;
    hotkeyPanelError_.clear();
    invalidate();
}

// ---------------------------------------------------------------------------
// Panel rendering

void App::drawHotkeysPanel() {
    if (!hotkeysOpen_) return;
    // Dim the rest of the window.
    fillRect(D2D1::RectF(0, 0, width_, height_), rgba(0x05070B, 0.66f));
    drawPopupShadow(rcHotkeysPanel_, 18.0f);
    fillRound(rcHotkeysPanel_, 18.0f, rgba(theme::PopupBg));
    strokeRound(rcHotkeysPanel_, 18.0f, rgba(theme::PopupBorder), 1.0f);

    const D2D1_RECT_F iconBox = D2D1::RectF(rcHotkeysPanel_.left + 24, rcHotkeysPanel_.top + 18,
                                            rcHotkeysPanel_.left + 60, rcHotkeysPanel_.top + 54);
    fillRound(iconBox, 10.0f, rgba(theme::Accent, 0.13f));
    strokeRound(iconBox, 10.0f, rgba(theme::Accent, 0.36f), 1.0f);
    icons::draw(rt_.get(), brush_.get(), roundStroke_.get(), icons::Icon::Keyboard, iconCenter(iconBox), 21.0f,
                theme::AccentHover, 1.0f);
    drawText(L"Hotkeys", fmtEmptyTitle_.get(),
             D2D1::RectF(rcHotkeysPanel_.left + 72, rcHotkeysPanel_.top + 12, rcHotkeysPanel_.right - 24,
                         rcHotkeysPanel_.top + 38),
             rgba(theme::Text), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    drawText(L"Click a shortcut, then press the new keys. Backspace clears it; Esc cancels.", fmtSmall_.get(),
             D2D1::RectF(rcHotkeysPanel_.left + 72, rcHotkeysPanel_.top + 36, rcHotkeysPanel_.right - 24,
                         rcHotkeysPanel_.top + 58),
             rgba(theme::TextMuted), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    for (int i = 0; i < kHotkeyCount; ++i) {
        const D2D1_RECT_F& row = rcHotkeyRows_[i];
        const bool capturing = (hotkeyEditingRow_ == i);
        const bool buttonHover = !capturing && pointIn(rcHotkeyButtons_[i], mouseX_, mouseY_);
        fillRound(row, 11.0f, rgba(0x10141C));
        strokeRound(row, 11.0f, capturing ? rgba(theme::Accent, 0.78f) : rgba(0x232B3A), capturing ? 1.3f : 1.0f);

        const D2D1_RECT_F& brc = rcHotkeyButtons_[i];
        const float textRight = brc.left - 10.0f;
        drawText(actionTitle(i), fmtPopupItem_.get(),
                 D2D1::RectF(row.left + 16, row.top + 7, textRight, row.top + 29), rgba(theme::Text),
                 DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        drawText(actionDescription(i), fmtPopupSub_.get(),
                 D2D1::RectF(row.left + 16, row.top + 27, textRight, row.top + 47), rgba(theme::TextMuted),
                 DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        if (capturing) {
            fillRound(brc, 9.0f, rgba(theme::Accent, 0.18f));
            strokeRound(brc, 9.0f, rgba(theme::Accent, 0.85f), 1.2f);
        } else {
            fillRound(brc, 9.0f, buttonHover ? rgba(theme::ControlBgHover) : rgba(theme::InputBg));
            strokeRound(brc, 9.0f, buttonHover ? rgba(theme::ControlBorderHover) : rgba(theme::ControlBorder), 1.0f);
        }
        const std::wstring comboText = capturing ? L"Press shortcut…" : formatHotkeyText(pendingHotkeys_[i], true);
        const D2D1_COLOR_F comboColor = capturing ? rgba(theme::AccentHover)
                                                  : (pendingHotkeys_[i].vk ? rgba(theme::Text) : rgba(theme::TextMuted));
        drawText(ellipsize(comboText, fmtSmallMedium_.get(), brc.right - brc.left - 16), fmtSmallMedium_.get(), brc,
                 comboColor, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    // Footer: error, capture hint or the fixed-keys note.
    const float footerTop = rcHotkeyRows_[kHotkeyCount - 1].bottom + 12.0f;
    const D2D1_RECT_F footerRc = D2D1::RectF(rcHotkeysPanel_.left + 24, footerTop - 10.0f, rcHotkeysPanel_.right - 24,
                                              footerTop + 10.0f);
    if (!hotkeyPanelError_.empty()) {
        drawText(ellipsize(hotkeyPanelError_, fmtSmall_.get(), footerRc.right - footerRc.left), fmtSmall_.get(), footerRc,
                 rgba(theme::RedHover), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    } else if (hotkeyEditingRow_ >= 0) {
        drawText(L"Hold Ctrl, Alt, Shift or Win and press a key — Esc cancels, Backspace clears.", fmtSmall_.get(),
                 footerRc, rgba(theme::AccentHover), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    } else {
        drawText(L"Editing keys (arrows, Home/End, Ctrl+C/V/X, Ctrl+A, Ctrl+Z/Y, Delete) stay fixed.", fmtSmall_.get(),
                 footerRc, rgba(theme::TextMuted), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    auto panelButton = [&](const D2D1_RECT_F& rc, const wchar_t* label, bool primary, bool hover) {
        if (primary) {
            fillRound(rc, 10.0f, hover ? rgba(theme::AccentHover) : rgba(theme::Accent));
        } else {
            fillRound(rc, 10.0f, hover ? rgba(theme::ControlBgHover) : rgba(theme::ControlBg));
            strokeRound(rc, 10.0f, hover ? rgba(theme::ControlBorderHover) : rgba(theme::ControlBorder), 1.0f);
        }
        drawText(label, fmtButtonSmall_.get(), rc, primary ? rgba(0xFFFFFF) : rgba(theme::Text),
                 DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    };
    panelButton(rcHotkeysReset_, L"Reset defaults", false, pointIn(rcHotkeysReset_, mouseX_, mouseY_));
    panelButton(rcHotkeysCancel_, L"Cancel", false, pointIn(rcHotkeysCancel_, mouseX_, mouseY_));
    panelButton(rcHotkeysSave_, L"Save", true, pointIn(rcHotkeysSave_, mouseX_, mouseY_));
}
