// Global voice typing: the global shortcut (Ctrl+Space by default, rebindable) starts/stops a
// microphone dictation session even when another application is in the foreground. The result
// is typed into the active app with SendInput (Unicode), while a small no-activate overlay
// shows the dictation state.

#include "app.h"

#include "wav.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace {

constexpr wchar_t kOverlayClass[] = L"TinyAsrDictationOverlay";
constexpr float kOverlayW = 440.0f;
constexpr float kOverlayH = 72.0f;

std::wstring singleLineText(const std::wstring& raw) {
    std::wstring out;
    out.reserve(raw.size());
    bool pendingSpace = false;
    for (wchar_t c : raw) {
        if (c == L' ' || c == L'\t' || c == L'\n' || c == L'\r' || c == 0x00A0) {
            pendingSpace = !out.empty();
            continue;
        }
        if (pendingSpace) {
            out.push_back(L' ');
            pendingSpace = false;
        }
        out.push_back(c);
    }
    return out;
}

}  // namespace

// ---------------------------------------------------------------------------
// Overlay window

bool App::createOverlayWindow() {
    if (overlayHwnd_) return true;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &App::overlayWndProc;
    wc.hInstance = instance_;
    wc.lpszClassName = kOverlayClass;
    if (!RegisterClassExW(&wc)) {
        if (GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    }
    overlayHwnd_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, kOverlayClass,
                                   L"TinyASR Dictation", WS_POPUP, 0, 0, 16, 16, nullptr, nullptr, instance_, this);
    return overlayHwnd_ != nullptr;
}

LRESULT CALLBACK App::overlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    App* app = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        app = static_cast<App*>(cs->lpCreateParams);
        if (app) {
            app->overlayHwnd_ = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
        }
        return TRUE;
    }
    app = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_NCHITTEST:
            return HTTRANSPARENT;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd, &ps);
            if (app) app->renderOverlay();
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_DESTROY:
            if (app && app->overlayHwnd_ == hwnd) app->overlayHwnd_ = nullptr;
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool App::ensureOverlayResources() {
    if (overlayRt_ && overlayBrush_) return true;
    if (!d2d_ || !overlayHwnd_) return false;
    RECT rc{};
    GetClientRect(overlayHwnd_, &rc);
    const UINT pw = static_cast<UINT>(std::max<LONG>(1, rc.right - rc.left));
    const UINT ph = static_cast<UINT>(std::max<LONG>(1, rc.bottom - rc.top));
    D2D1_RENDER_TARGET_PROPERTIES props{};
    props.type = D2D1_RENDER_TARGET_TYPE_DEFAULT;
    props.pixelFormat = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE);
    props.dpiX = 96.0f * scale_;
    props.dpiY = 96.0f * scale_;
    props.usage = D2D1_RENDER_TARGET_USAGE_NONE;
    props.minLevel = D2D1_FEATURE_LEVEL_DEFAULT;
    D2D1_HWND_RENDER_TARGET_PROPERTIES hprops{};
    hprops.hwnd = overlayHwnd_;
    hprops.pixelSize = D2D1::SizeU(pw, ph);
    hprops.presentOptions = D2D1_PRESENT_OPTIONS_NONE;
    if (FAILED(d2d_->CreateHwndRenderTarget(&props, &hprops, overlayRt_.put())) || !overlayRt_) return false;
    overlayRt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    if (FAILED(overlayRt_->CreateSolidColorBrush(rgba(0xFFFFFF), overlayBrush_.put())) || !overlayBrush_) {
        overlayBrush_.reset();
        overlayRt_.reset();
        return false;
    }
    return true;
}

void App::renderOverlay() {
    if (!overlayHwnd_ || overlayMode_ == OverlayMode::Hidden) return;
    if (!ensureOverlayResources()) return;

    // Temporarily point the shared drawing helpers at the overlay render target.
    ComPtr<ID2D1HwndRenderTarget> mainRt = std::move(rt_);
    ComPtr<ID2D1SolidColorBrush> mainBrush = std::move(brush_);
    rt_ = std::move(overlayRt_);
    brush_ = std::move(overlayBrush_);

    rt_->BeginDraw();
    rt_->SetTransform(D2D1::Matrix3x2F::Identity());
    rt_->Clear(rgba(0x0E1219));
    fillRound(D2D1::RectF(0, 0, kOverlayW, kOverlayH), 18.0f, rgba(0x151A24));
    strokeRound(D2D1::RectF(0.75f, 0.75f, kOverlayW - 0.75f, kOverlayH - 0.75f), 17.5f, rgba(0x354159), 1.0f);

    const float iconCx = 37.0f, iconCy = 36.0f;
    const float textLeft = 70.0f;

    if (overlayMode_ == OverlayMode::Listening) {
        fillRound(D2D1::RectF(iconCx - 20, iconCy - 20, iconCx + 20, iconCy + 20), 20.0f, rgba(theme::Accent, 0.15f));
        strokeRound(D2D1::RectF(iconCx - 20, iconCy - 20, iconCx + 20, iconCy + 20), 20.0f, rgba(theme::Accent, 0.42f), 1.0f);
        icons::draw(rt_.get(), brush_.get(), roundStroke_.get(), icons::Icon::Mic, D2D1::Point2F(iconCx, iconCy), 21.0f,
                    theme::AccentHover, 1.0f);
        const float pulse = 0.55f + 0.45f * std::sin(static_cast<float>(animTime_ * 4.8));
        fillRound(D2D1::RectF(iconCx + 10, iconCy + 8, iconCx + 19, iconCy + 17), 4.5f, rgba(theme::Red, pulse));
        strokeRound(D2D1::RectF(iconCx + 10, iconCy + 8, iconCx + 19, iconCy + 17), 4.5f, rgba(0x151A24), 1.5f);

        const float rightBlock = 92.0f;
        drawText(L"Listening…", fmtUiMedium_.get(), D2D1::RectF(textLeft, 11, kOverlayW - rightBlock, 33),
                 rgba(theme::Text), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        drawText(ellipsize(overlaySub_, fmtSmall_.get(), kOverlayW - rightBlock - textLeft - 4), fmtSmall_.get(),
                 D2D1::RectF(textLeft, 33, kOverlayW - rightBlock, 54), rgba(theme::TextMuted), DWRITE_TEXT_ALIGNMENT_LEADING,
                 DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        const uint64_t sec = (GetTickCount64() - dictationStartMs_) / 1000;
        const std::wstring timer = formatTime(sec);
        drawText(timer, fmtSmallMedium_.get(), D2D1::RectF(kOverlayW - rightBlock + 8, 10, kOverlayW - 20, 32),
                 rgba(theme::TextDim), DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        // Mini waveform (10 recent values from the 12-slot history).
        const int bars = 10;
        const float bw = 3.6f, gap = 3.6f;
        const float total = bars * bw + (bars - 1) * gap;
        const float bx = kOverlayW - 20 - total;
        const float cy = 48.0f;
        for (int i = 0; i < bars; ++i) {
            const float v = std::clamp(overlayWave_[static_cast<size_t>(2 + i)], 0.0f, 1.0f);
            const float halfH = 1.4f + v * 8.2f;
            const float x = bx + static_cast<float>(i) * (bw + gap);
            const D2D1_COLOR_F col = mixColor(rgba(0x2E394F), rgba(0x8090FF), std::pow(v, 0.75f));
            fillRound(D2D1::RectF(x, cy - halfH, x + bw, cy + halfH), bw * 0.5f, col);
        }
    } else if (overlayMode_ == OverlayMode::Transcribing) {
        fillRound(D2D1::RectF(iconCx - 20, iconCy - 20, iconCx + 20, iconCy + 20), 20.0f, rgba(theme::Accent, 0.07f));
        drawSpinner(D2D1::Point2F(iconCx, iconCy), 11.5f, 2.4f, theme::AccentHover, 1.3f, 0.20f);
        drawText(L"Transcribing…", fmtUiMedium_.get(), D2D1::RectF(textLeft, 11, kOverlayW - 20, 33),
                 rgba(theme::Text), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        drawText(ellipsize(overlaySub_, fmtSmall_.get(), kOverlayW - textLeft - 28), fmtSmall_.get(),
                 D2D1::RectF(textLeft, 33, kOverlayW - 18, 54), rgba(theme::TextMuted), DWRITE_TEXT_ALIGNMENT_LEADING,
                 DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    } else if (overlayMode_ == OverlayMode::Inserted) {
        fillRound(D2D1::RectF(iconCx - 20, iconCy - 20, iconCx + 20, iconCy + 20), 20.0f, rgba(theme::Green, 0.15f));
        strokeRound(D2D1::RectF(iconCx - 20, iconCy - 20, iconCx + 20, iconCy + 20), 20.0f, rgba(theme::Green, 0.42f), 1.0f);
        icons::draw(rt_.get(), brush_.get(), roundStroke_.get(), icons::Icon::Check, D2D1::Point2F(iconCx, iconCy), 20.0f,
                    theme::Green, 1.0f);
        drawText(overlayMain_.empty() ? L"Text inserted" : overlayMain_, fmtUiMedium_.get(),
                 D2D1::RectF(textLeft, 11, kOverlayW - 20, 33), rgba(theme::Text), DWRITE_TEXT_ALIGNMENT_LEADING,
                 DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        drawText(ellipsize(overlaySub_, fmtSmall_.get(), kOverlayW - textLeft - 28), fmtSmall_.get(),
                 D2D1::RectF(textLeft, 33, kOverlayW - 18, 54), rgba(theme::TextMuted), DWRITE_TEXT_ALIGNMENT_LEADING,
                 DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    } else {  // Error
        fillRound(D2D1::RectF(iconCx - 20, iconCy - 20, iconCx + 20, iconCy + 20), 20.0f, rgba(theme::Red, 0.15f));
        strokeRound(D2D1::RectF(iconCx - 20, iconCy - 20, iconCx + 20, iconCy + 20), 20.0f, rgba(theme::Red, 0.42f), 1.0f);
        icons::draw(rt_.get(), brush_.get(), roundStroke_.get(), icons::Icon::Close, D2D1::Point2F(iconCx, iconCy), 18.0f,
                    theme::Red, 1.0f);
        drawText(overlayMain_.empty() ? L"Dictation" : overlayMain_, fmtUiMedium_.get(),
                 D2D1::RectF(textLeft, 11, kOverlayW - 20, 33), rgba(theme::Text), DWRITE_TEXT_ALIGNMENT_LEADING,
                 DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        drawText(ellipsize(overlaySub_, fmtSmall_.get(), kOverlayW - textLeft - 28), fmtSmall_.get(),
                 D2D1::RectF(textLeft, 33, kOverlayW - 18, 54), rgba(0xF0B4BA), DWRITE_TEXT_ALIGNMENT_LEADING,
                 DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    const HRESULT hr = rt_->EndDraw();
    overlayRt_ = std::move(rt_);
    overlayBrush_ = std::move(brush_);
    rt_ = std::move(mainRt);
    brush_ = std::move(mainBrush);

    if (hr == D2DERR_RECREATE_TARGET) {
        overlayRt_.reset();
        overlayBrush_.reset();
        if (overlayHwnd_) InvalidateRect(overlayHwnd_, nullptr, FALSE);
    }
}

void App::showOverlay(OverlayMode mode, std::wstring mainText, std::wstring subText, uint64_t hideAfterMs) {
    overlayMode_ = mode;
    overlayMain_ = std::move(mainText);
    overlaySub_ = std::move(subText);
    overlayHideAt_ = hideAfterMs ? GetTickCount64() + hideAfterMs : 0;
    if (!overlayHwnd_) {
        if (mode == OverlayMode::Hidden || !createOverlayWindow()) return;
    }
    if (mode == OverlayMode::Hidden) {
        ShowWindow(overlayHwnd_, SW_HIDE);
        return;
    }

    // Position at the bottom center of the monitor that hosts the active application.
    HWND fg = GetForegroundWindow();
    HMONITOR mon = MonitorFromWindow((fg && fg != overlayHwnd_) ? fg : hwnd_, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    RECT work{};
    if (mon && GetMonitorInfoW(mon, &mi)) {
        work = mi.rcWork;
    } else {
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    }
    const int wPx = std::max(1, static_cast<int>(std::lround(kOverlayW * scale_)));
    const int hPx = std::max(1, static_cast<int>(std::lround(kOverlayH * scale_)));
    const int margin = static_cast<int>(std::lround(26.0f * scale_));
    const int x = work.left + ((work.right - work.left) - wPx) / 2;
    const int y = work.bottom - hPx - margin;
    SetWindowPos(overlayHwnd_, HWND_TOPMOST, x, y, wPx, hPx, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    const int radius = static_cast<int>(std::lround(20.0f * scale_));
    HRGN rgn = CreateRoundRectRgn(0, 0, wPx + 1, hPx + 1, radius * 2, radius * 2);
    if (rgn) {
        if (!SetWindowRgn(overlayHwnd_, rgn, TRUE)) DeleteObject(rgn);
    }
    if (overlayRt_) {
        overlayRt_->SetDpi(96.0f * scale_, 96.0f * scale_);
        overlayRt_->Resize(D2D1::SizeU(static_cast<UINT32>(wPx), static_cast<UINT32>(hPx)));
    }
    ShowWindow(overlayHwnd_, SW_SHOWNOACTIVATE);
    InvalidateRect(overlayHwnd_, nullptr, FALSE);
}

void App::hideOverlay() {
    overlayMode_ = OverlayMode::Hidden;
    overlayHideAt_ = 0;
    if (overlayHwnd_) ShowWindow(overlayHwnd_, SW_HIDE);
}

void App::tickDictationOverlay(uint64_t now) {
    if (overlayMode_ == OverlayMode::Listening) {
        float lvl = 0.0f;
        if (dictationUseTest_) {
            lvl = dictationTestLevel_.load(std::memory_order_relaxed);
        } else if (dictationRecorder_ && dictationRecorder_->monitor()) {
            lvl = dictationRecorder_->monitor()->level.load(std::memory_order_relaxed);
        }
        overlayLevel_ = lvl;
        for (size_t i = 0; i + 1 < overlayWave_.size(); ++i) overlayWave_[i] = overlayWave_[i + 1];
        overlayWave_[overlayWave_.size() - 1] = std::clamp(std::pow(std::max(0.0f, lvl), 0.68f) * 1.10f, 0.0f, 1.0f);
    }
    if (overlayMode_ == OverlayMode::Listening || overlayMode_ == OverlayMode::Transcribing) {
        if (overlayHwnd_) InvalidateRect(overlayHwnd_, nullptr, FALSE);
    } else if (overlayHideAt_ && now >= overlayHideAt_) {
        hideOverlay();
    }
}

// ---------------------------------------------------------------------------
// Dictation session

void App::toggleDictation() {
    if (shuttingDown_.load()) return;
    if (dictationActive_) {
        stopDictation();
        return;
    }
    if (dictationStopping_) return;
    startDictation();
}

void App::startDictation() {
    if (dictationActive_ || dictationStopping_) return;
    if (state_ == UiState::LoadingModel) {
        showOverlay(OverlayMode::Error, L"Dictation unavailable", L"The model is still loading — try again in a moment.", 2800);
        return;
    }
    if (state_ == UiState::Recording || state_ == UiState::Stopping) {
        showOverlay(OverlayMode::Error, L"Dictation unavailable", L"Stop the current recording in TinyASR first.", 3000);
        return;
    }
    if (state_ == UiState::Importing) {
        showOverlay(OverlayMode::Error, L"Dictation unavailable", L"Wait for the audio import to finish.", 3000);
        return;
    }
    if (state_ != UiState::Idle || !loadedModel_ || loadedFile_ != requestedFile_ || !loadedError_.empty() ||
        currentLangIndex_ < 0 || currentLangIndex_ >= static_cast<int>(languages_.size())) {
        const std::wstring sub = loadedError_.empty() ? L"Open TinyASR once so it can load a recognition model."
                                                      : ellipsize(loadedError_, fmtSmall_.get(), 330);
        showOverlay(OverlayMode::Error, L"Dictation unavailable", sub, 3800);
        return;
    }

    const LanguageEntry& entry = languages_[currentLangIndex_];
    if (!dictationTestWav_.empty()) {
        startTestDictation(dictationTestWav_);
        return;
    }

    refreshDevices(AudioSource::Microphone);
    dictationRecorder_ = std::make_shared<LiveRecorder>();
    HWND target = hwnd_;
    auto onEvents = [target](std::vector<AsrEvent>&& events) {
        auto* heap = new std::vector<AsrEvent>(std::move(events));
        if (!PostMessageW(target, WM_APP_DICTATION_EVENTS, 0, reinterpret_cast<LPARAM>(heap))) delete heap;
    };
    auto onDone = [target](std::wstring error) {
        auto* heap = error.empty() ? nullptr : new std::wstring(std::move(error));
        if (!PostMessageW(target, WM_APP_DICTATION_DONE, 0, reinterpret_cast<LPARAM>(heap))) delete heap;
    };
    std::wstring error;
    if (!dictationRecorder_->start(loadedModel_, entry.code, beam_, AudioSource::Microphone, selectedDeviceId_[0], onEvents,
                                   onDone, error)) {
        dictationRecorder_.reset();
        showOverlay(OverlayMode::Error, L"Dictation unavailable", ellipsize(error, fmtSmall_.get(), 330), 3800);
        return;
    }

    dictationUseTest_ = false;
    dictationActive_ = true;
    dictationStopping_ = false;
    dictationStartMs_ = GetTickCount64();
    dictationTranscript_.clear();
    overlayWave_.fill(0.0f);
    overlayLevel_ = 0.0f;
    showOverlay(OverlayMode::Listening, L"Listening…",
                L"Press " + formatHotkeyText(hotkeys_[HotkeyDictation], false) + L" to finish  ·  " + entry.englishName, 0);
    updateHover(mouseX_, mouseY_);
    invalidate();
}

void App::stopDictation() {
    if (!dictationActive_) return;
    dictationActive_ = false;
    dictationStopping_ = true;
    if (dictationUseTest_) {
        dictationTestStop_.store(true);
    } else if (dictationRecorder_) {
        dictationRecorder_->stopAsync();
    }
    showOverlay(OverlayMode::Transcribing, L"Transcribing…", L"Text will be inserted into the active app", 0);
    updateHover(mouseX_, mouseY_);
    invalidate();
}

void App::handleDictationEvents(const std::vector<AsrEvent>& events) {
    if (!dictationActive_ && !dictationStopping_) return;
    for (const auto& ev : events) {
        switch (ev.type) {
            case AsrEventType::Commit: dictationTranscript_.appendCommit(ev.words); break;
            case AsrEventType::Replace: dictationTranscript_.replaceCurrentSession(ev.words); break;
            case AsrEventType::Partial: dictationTranscript_.setPartial(ev.open, ev.tail); break;
            default: break;
        }
    }
}

std::wstring App::buildDictationText() const {
    DisplayTranscript d = dictationTranscript_.buildDisplay();
    const size_t n = std::min(d.committedLen, d.text.size());
    return singleLineText(d.text.substr(0, n));
}

bool App::typeTextIntoActiveApp(const std::wstring& text) {
    if (text.empty()) return true;
    size_t i = 0;
    bool sentAny = false;
    while (i < text.size()) {
        INPUT inputs[64] = {};
        UINT count = 0;
        size_t chars = 0;
        while (i < text.size() && chars < 32) {
            wchar_t ch = text[i++];
            if (ch == L'\r') continue;
            if (ch == L'\n') ch = L' ';
            INPUT down{};
            down.type = INPUT_KEYBOARD;
            down.ki.wVk = 0;
            down.ki.wScan = ch;
            down.ki.dwFlags = KEYEVENTF_UNICODE;
            inputs[count++] = down;
            INPUT up = down;
            up.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
            inputs[count++] = up;
            ++chars;
        }
        if (count == 0) continue;
        const UINT sent = SendInput(count, inputs, sizeof(INPUT));
        if (sent == 0) return false;
        sentAny = true;
        Sleep(2);
    }
    return sentAny;
}

void App::handleDictationDone(std::wstring error) {
    if (dictationTestThread_.joinable()) dictationTestThread_.join();
    dictationTestStop_.store(false);
    if (dictationRecorder_) {
        dictationRecorder_->stopAndWait(true);
        dictationRecorder_.reset();
    }
    dictationUseTest_ = false;
    dictationActive_ = false;
    dictationStopping_ = false;
    updateHover(mouseX_, mouseY_);
    invalidate();

    if (!error.empty()) {
        showOverlay(OverlayMode::Error, L"Dictation error", ellipsize(error, fmtSmall_.get(), 330), 3800);
        return;
    }
    const std::wstring text = buildDictationText();
    if (text.empty()) {
        showOverlay(OverlayMode::Error, L"No speech detected", L"Try again and speak clearly into the microphone.", 2600);
        return;
    }
    std::wstring typed = text;
    typed.push_back(L' ');
    if (!typeTextIntoActiveApp(typed)) {
        copyToClipboard(normalizeNewlines(typed));
        showOverlay(OverlayMode::Error, L"Could not type automatically", L"Text copied to clipboard — press Ctrl+V to paste.", 4200);
        return;
    }
    showOverlay(OverlayMode::Inserted, L"Text inserted", ellipsize(L"“" + text + L"”", fmtSmall_.get(), 330), 1900);
}

void App::shutdownDictation() {
    if (dictationHotkeyRegistered_ && hwnd_) {
        UnregisterHotKey(hwnd_, HOTKEY_DICTATE);
        dictationHotkeyRegistered_ = false;
    }
    dictationActive_ = false;
    dictationStopping_ = false;
    if (dictationRecorder_) {
        dictationRecorder_->stopAndWait(true);
        dictationRecorder_.reset();
    }
    dictationTestStop_.store(true);
    if (dictationTestThread_.joinable()) dictationTestThread_.join();
    dictationTestStop_.store(false);
    dictationUseTest_ = false;
    overlayMode_ = OverlayMode::Hidden;
    overlayHideAt_ = 0;
    if (overlayHwnd_) {
        HWND h = overlayHwnd_;
        overlayHwnd_ = nullptr;
        DestroyWindow(h);
    }
    overlayRt_.reset();
    overlayBrush_.reset();
}

// ---------------------------------------------------------------------------
// Test fixture: feeds a WAV file in real time instead of the microphone
// (active only when TINYASR_DICTATION_TEST_WAV points to an existing file).

void App::startTestDictation(const std::wstring& wavPath) {
    std::vector<float> samples;
    std::wstring wavError;
    if (!fileExists(wavPath) || !loadWav16kMono(wavPath, samples, wavError) || samples.empty()) {
        showOverlay(OverlayMode::Error, L"Dictation test fixture error",
                    ellipsize(wavError.empty() ? wavPath : wavError, fmtSmall_.get(), 330), 3600);
        return;
    }
    if (dictationTestThread_.joinable()) dictationTestThread_.join();

    const LanguageEntry& entry = languages_[currentLangIndex_];
    ModelsPtr models = loadedModel_;
    const std::string lang = entry.code;
    const uint32_t beam = beam_;
    HWND target = hwnd_;

    dictationUseTest_ = true;
    dictationActive_ = true;
    dictationStopping_ = false;
    dictationStartMs_ = GetTickCount64();
    dictationTranscript_.clear();
    overlayWave_.fill(0.0f);
    overlayLevel_ = 0.0f;
    dictationTestStop_.store(false);
    dictationTestLevel_.store(0.0f);
    showOverlay(OverlayMode::Listening, L"Listening…",
                L"Press " + formatHotkeyText(hotkeys_[HotkeyDictation], false) + L" to finish  ·  " + entry.englishName, 0);
    updateHover(mouseX_, mouseY_);
    invalidate();

    dictationTestThread_ = std::thread([this, target, samples = std::move(samples), models, lang, beam]() {
        tinyasr_session* session = tinyasr_session_new(models.get(), lang.c_str(), lang.c_str(), nullptr, beam, 0);
        if (!session) {
            if (!shuttingDown_.load()) {
                auto* heap = new std::wstring(L"Could not create recognition session");
                if (!PostMessageW(target, WM_APP_DICTATION_DONE, 0, reinterpret_cast<LPARAM>(heap))) delete heap;
            }
            return;
        }
        auto postEvents = [&](const char* json) {
            if (!json) return;
            auto events = parseAsrEvents(json);
            if (events.empty()) return;
            auto* heap = new std::vector<AsrEvent>(std::move(events));
            if (!PostMessageW(target, WM_APP_DICTATION_EVENTS, 0, reinterpret_cast<LPARAM>(heap))) delete heap;
        };
        const auto start = std::chrono::steady_clock::now();
        size_t pos = 0;
        while (!dictationTestStop_.load() && !shuttingDown_.load()) {
            if (pos < samples.size()) {
                const size_t n = std::min<size_t>(320, samples.size() - pos);
                const auto due = start + std::chrono::milliseconds(static_cast<long long>((pos + n) * 1000 / 16000));
                std::this_thread::sleep_until(due);
                double sum = 0.0;
                for (size_t i = 0; i < n; ++i) sum += static_cast<double>(samples[pos + i]) * samples[pos + i];
                const float rms = static_cast<float>(std::sqrt(sum / static_cast<double>(n)));
                dictationTestLevel_.store(std::clamp(rms * 6.0f, 0.0f, 1.0f), std::memory_order_relaxed);
                const char* json = tinyasr_session_push(session, samples.data() + pos, n);
                postEvents(json);
                pos += n;
            } else {
                dictationTestLevel_.store(0.0f, std::memory_order_relaxed);
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        }
        dictationTestLevel_.store(0.0f, std::memory_order_relaxed);
        const char* fin = tinyasr_session_finish(session);
        postEvents(fin);
        tinyasr_session_free(session);
        if (!shuttingDown_.load()) PostMessageW(target, WM_APP_DICTATION_DONE, 0, 0);
    });
}
