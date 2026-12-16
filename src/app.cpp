#include "app.h"

#include "audio_decode.h"
#include "wav.h"

#include <commdlg.h>
#include <d2d1helper.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <sstream>

using namespace tiny;

namespace {

constexpr wchar_t kWindowClass[] = L"TinyAsrTranscriberWindow";
constexpr wchar_t kWindowTitle[] = L"TinyASR — voice to text";

UINT getWindowDpi(HWND hwnd) {
    using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
    static GetDpiForWindowFn fn = []() -> GetDpiForWindowFn {
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        return user32 ? reinterpret_cast<GetDpiForWindowFn>(GetProcAddress(user32, "GetDpiForWindow")) : nullptr;
    }();
    if (fn && hwnd) {
        UINT d = fn(hwnd);
        if (d) return d;
    }
    HDC dc = GetDC(nullptr);
    UINT d = dc ? static_cast<UINT>(GetDeviceCaps(dc, LOGPIXELSX)) : 96;
    if (dc) ReleaseDC(nullptr, dc);
    return d ? d : 96;
}

std::string trimAscii(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

std::wstring defaultDocumentsDir() {
    wchar_t path[MAX_PATH * 2] = {0};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PERSONAL | CSIDL_FLAG_CREATE, nullptr, SHGFP_TYPE_CURRENT, path)) &&
        path[0]) {
        return path;
    }
    return appDataDirectory();
}

std::wstring shortDeviceName(const std::wstring& name) {
    size_t p = name.find(L" (");
    if (p != std::wstring::npos && p > 0) return name.substr(0, p);
    return name;
}

// Separator to append a new paragraph to existing text without creating triple newlines.
std::wstring paragraphSeparator(const std::wstring& base) {
    if (base.empty()) return {};
    if (base.back() != L'\n') return L"\n\n";
    if (base.size() < 2 || base[base.size() - 2] != L'\n') return L"\n";
    return {};
}

void appendParagraph(std::wstring& base, const std::wstring& addition) {
    std::wstring add = trimWide(addition);
    if (add.empty()) return;
    base += paragraphSeparator(base);
    base += add;
}

bool isWordSpace(wchar_t c) {
    return c == L' ' || c == L'\t' || c == L'\n' || c == L'\r' || c == 0x00A0;
}

std::wstring timestampName(const wchar_t* prefix, const wchar_t* extension) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t name[160];
    swprintf(name, 160, L"%ls_%04u-%02u-%02u_%02u-%02u.%ls", prefix, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
             extension);
    return name;
}

}  // namespace

// ---------------------------------------------------------------------------
// Lifecycle

App::App(HINSTANCE instance) : instance_(instance) {
    animStartMs_ = GetTickCount64();
    for (int i = 0; i < kHotkeyCount; ++i) hotkeys_[i] = defaultHotkey(i);
    effectCommitted_ = std::make_unique<TextColorEffect>(rgba(theme::Text));
    effectLabelMic_ = std::make_unique<TextColorEffect>(rgba(theme::AccentHover));
    effectLabelSys_ = std::make_unique<TextColorEffect>(rgba(theme::Amber));
    effectOpen_ = std::make_unique<TextColorEffect>(rgba(theme::BluePartial));
    effectTail_ = std::make_unique<TextColorEffect>(rgba(theme::PartialTail));
    caretBlinkResetMs_ = GetTickCount64();
}

App::~App() {
    shuttingDown_.store(true);
    importCancel_.store(true);
    if (importThread_.joinable()) importThread_.join();
    if (loaderThread_.joinable()) loaderThread_.join();
    shutdownDictation();
    if (recorderA_) recorderA_->stopAndWait(true);
    if (recorderB_) recorderB_->stopAndWait(true);
    discardDeviceResources();
}

bool App::initGraphics() {
    HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr,
                                   reinterpret_cast<void**>(d2d_.put()));
    if (FAILED(hr) || !d2d_) return false;
    hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                             reinterpret_cast<IUnknown**>(dwrite_.put()));
    if (FAILED(hr) || !dwrite_) return false;

    D2D1_STROKE_STYLE_PROPERTIES strokeProps{};
    strokeProps.startCap = D2D1_CAP_STYLE_ROUND;
    strokeProps.endCap = D2D1_CAP_STYLE_ROUND;
    strokeProps.dashCap = D2D1_CAP_STYLE_ROUND;
    strokeProps.lineJoin = D2D1_LINE_JOIN_ROUND;
    strokeProps.miterLimit = 10.0f;
    strokeProps.dashStyle = D2D1_DASH_STYLE_SOLID;
    strokeProps.dashOffset = 0.0f;
    if (FAILED(d2d_->CreateStrokeStyle(&strokeProps, nullptr, 0, roundStroke_.put()))) return false;
    return createTextFormats();
}

bool App::createTextFormats() {
    auto make = [&](const wchar_t* family, DWRITE_FONT_WEIGHT weight, float size, ComPtr<IDWriteTextFormat>& out,
                    DWRITE_WORD_WRAPPING wrap, DWRITE_FONT_STYLE style = DWRITE_FONT_STYLE_NORMAL) -> bool {
        HRESULT hr = dwrite_->CreateTextFormat(family, nullptr, weight, style, DWRITE_FONT_STRETCH_NORMAL, size, L"ru-RU",
                                               out.put());
        if (FAILED(hr) || !out) return false;
        out->SetWordWrapping(wrap);
        out->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        out->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        return true;
    };
    const DWRITE_WORD_WRAPPING NW = DWRITE_WORD_WRAPPING_NO_WRAP;
    const DWRITE_WORD_WRAPPING WR = DWRITE_WORD_WRAPPING_WRAP;
    bool ok = true;
    ok &= make(L"Segoe UI", DWRITE_FONT_WEIGHT_BOLD, 15.5f, fmtBrand_, NW);
    ok &= make(L"Segoe UI", DWRITE_FONT_WEIGHT_NORMAL, 12.5f, fmtSubtitle_, NW);
    ok &= make(L"Segoe UI", DWRITE_FONT_WEIGHT_NORMAL, 13.5f, fmtUi_, NW);
    ok &= make(L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD, 13.0f, fmtUiMedium_, NW);
    ok &= make(L"Segoe UI", DWRITE_FONT_WEIGHT_NORMAL, 12.5f, fmtSmall_, NW);
    ok &= make(L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD, 12.5f, fmtSmallMedium_, NW);
    ok &= make(L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD, 10.5f, fmtCaps_, NW);
    ok &= make(L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD, 15.0f, fmtButton_, NW);
    ok &= make(L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD, 13.0f, fmtButtonSmall_, NW);
    ok &= make(L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD, 14.0f, fmtLang_, NW);
    ok &= make(L"Segoe UI", DWRITE_FONT_WEIGHT_NORMAL, 14.0f, fmtSearch_, NW);
    ok &= make(L"Segoe UI", DWRITE_FONT_WEIGHT_NORMAL, 17.5f, fmtTranscript_, WR);
    if (fmtTranscript_) fmtTranscript_->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, 29.0f, 22.0f);
    ok &= make(L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD, 20.0f, fmtEmptyTitle_, NW);
    ok &= make(L"Segoe UI", DWRITE_FONT_WEIGHT_NORMAL, 13.5f, fmtEmptyText_, WR);
    ok &= make(L"Segoe UI", DWRITE_FONT_WEIGHT_MEDIUM, 13.0f, fmtToast_, NW);
    ok &= make(L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD, 14.5f, fmtPopupItem_, NW);
    ok &= make(L"Segoe UI", DWRITE_FONT_WEIGHT_NORMAL, 11.5f, fmtPopupSub_, NW);
    ok &= make(L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD, 10.0f, fmtPopupCaps_, NW);
    ok &= make(L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD, 10.0f, fmtBadge_, NW);
    ok &= make(L"Segoe UI", DWRITE_FONT_WEIGHT_NORMAL, 12.5f, fmtStats_, NW);
    ok &= make(L"Segoe UI", DWRITE_FONT_WEIGHT_NORMAL, 12.5f, fmtStatus_, NW);
    return ok;
}

bool App::createDeviceResources() {
    if (rt_) return true;
    if (!d2d_ || !hwnd_) return false;
    RECT rc{};
    GetClientRect(hwnd_, &rc);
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
    hprops.hwnd = hwnd_;
    hprops.pixelSize = D2D1::SizeU(pw, ph);
    hprops.presentOptions = D2D1_PRESENT_OPTIONS_NONE;

    if (FAILED(d2d_->CreateHwndRenderTarget(&props, &hprops, rt_.put())) || !rt_) return false;
    rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    if (FAILED(rt_->CreateSolidColorBrush(rgba(0xFFFFFF), brush_.put())) || !brush_) {
        discardDeviceResources();
        return false;
    }
    return true;
}

void App::discardDeviceResources() {
    brush_.reset();
    rt_.reset();
}

bool App::registerAndCreateWindow(int showCommand) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = &App::wndProc;
    wc.hInstance = instance_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = static_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(1), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE));
    wc.hIconSm = static_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(1), IMAGE_ICON, 16, 16, 0));
    wc.lpszClassName = kWindowClass;
    if (!RegisterClassExW(&wc)) {
        if (GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    }

    dpi_ = getWindowDpi(nullptr);
    scale_ = static_cast<float>(dpi_) / 96.0f;

    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int w = std::max(780, static_cast<int>(std::lround(1040.0f * scale_)));
    int h = std::max(560, static_cast<int>(std::lround(720.0f * scale_)));
    int x = work.left + ((work.right - work.left) - w) / 2;
    int y = work.top + ((work.bottom - work.top) - h) / 2;

    if (hasSavedWindowRect_) {
        RECT r = savedWindowRect_;
        if (MonitorFromRect(&r, MONITOR_DEFAULTTONULL) != nullptr) {
            const int minW = static_cast<int>(std::lround(860.0f * scale_));
            const int minH = static_cast<int>(std::lround(620.0f * scale_));
            w = std::max(static_cast<int>(r.right - r.left), minW);
            h = std::max(static_cast<int>(r.bottom - r.top), minH);
            x = r.left;
            y = r.top;
            HMONITOR mon = MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            if (mon && GetMonitorInfoW(mon, &mi)) {
                x = std::clamp(x, static_cast<int>(mi.rcWork.left) - w + 160, static_cast<int>(mi.rcWork.right) - 160);
                y = std::clamp(y, static_cast<int>(mi.rcWork.top), static_cast<int>(mi.rcWork.bottom) - 64);
            }
        }
    }

    HWND hwnd = CreateWindowExW(0, kWindowClass, kWindowTitle, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, x, y, w, h, nullptr,
                                nullptr, instance_, this);
    if (!hwnd) return false;
    hwnd_ = hwnd;
    DragAcceptFiles(hwnd_, TRUE);

    UINT actualDpi = getWindowDpi(hwnd_);
    if (actualDpi) {
        dpi_ = actualDpi;
        scale_ = static_cast<float>(dpi_) / 96.0f;
    }
    RECT cr{};
    GetClientRect(hwnd_, &cr);
    width_ = static_cast<float>(std::max<LONG>(1, cr.right - cr.left)) / scale_;
    height_ = static_cast<float>(std::max<LONG>(1, cr.bottom - cr.top)) / scale_;

    ShowWindow(hwnd_, showCommand);
    UpdateWindow(hwnd_);
    return true;
}

bool App::create(int showCommand) {
    modelsDir_ = modelsDirectory();
    threads_ = recommendedThreads();
    beam_ = 4;

    const auto& catalog = languageCatalog();
    for (const auto& entry : catalog) {
        if (entry.isAuto) continue;
        if (fileExists(modelsDir_ + L"\\" + entry.modelFile)) languages_.push_back(entry);
    }
    if (languages_.empty()) {
        for (const auto& entry : catalog) {
            if (!entry.isAuto) languages_.push_back(entry);
        }
    }
    currentLangIndex_ = 0;
    int ruIdx = -1;
    for (size_t i = 0; i < languages_.size(); ++i) {
        if (languages_[i].code == "ru") {
            ruIdx = static_cast<int>(i);
            break;
        }
    }
    if (ruIdx >= 0) currentLangIndex_ = ruIdx;

    settingsPath_ = appDataDirectory() + L"\\settings.ini";
    loadSettings();

    refreshDevices(AudioSource::Microphone);
    refreshDevices(AudioSource::System);

    if (!initGraphics()) return false;
    if (!registerAndCreateWindow(showCommand)) return false;

    SetTimer(hwnd_, TIMER_ANIM, 30, nullptr);
    animStartMs_ = GetTickCount64();

    // Global voice typing: RegisterHotKey works even when another app is in the foreground.
    const HotkeyCombo& dictateKey = hotkeys_[HotkeyDictation];
    if (dictateKey.vk != 0) {
        dictationHotkeyRegistered_ =
            RegisterHotKey(hwnd_, HOTKEY_DICTATE, (dictateKey.modifiers & 0x000F) | MOD_NOREPEAT, dictateKey.vk) != FALSE;
    }
    createOverlayWindow();
    wchar_t testWav[MAX_PATH * 2] = {0};
    const DWORD envLen = GetEnvironmentVariableW(L"TINYASR_DICTATION_TEST_WAV", testWav, static_cast<DWORD>(std::size(testWav)));
    if (envLen > 0 && envLen < std::size(testWav) && fileExists(testWav)) dictationTestWav_ = testWav;

    ensureModelLoaded();
    if (dictateKey.vk != 0 && !dictationHotkeyRegistered_) {
        showNotice(L"Global dictation hotkey " + formatHotkeyText(dictateKey, true) +
                       L" is unavailable — another application is already using it.",
                   true, 8000);
    }
    return true;
}

int App::run() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

void App::shutdown() {
    if (shuttingDown_.exchange(true)) return;
    if (hwnd_) KillTimer(hwnd_, TIMER_ANIM);
    importCancel_.store(true);
    if (recorderA_) recorderA_->stopAndWait(true);
    if (recorderB_) recorderB_->stopAndWait(true);
    recorderA_.reset();
    recorderB_.reset();
    if (loaderThread_.joinable()) {
        loaderThread_.join();
        loaderRunning_ = false;
    }
    if (importThread_.joinable()) importThread_.join();
    importRunning_ = false;
    shutdownDictation();
    if (hwnd_) {
        MSG msg{};
        while (PeekMessageW(&msg, hwnd_, WM_APP_ASR_EVENTS, WM_APP_DICTATION_DONE, PM_REMOVE)) {
            if (msg.message == WM_APP_ASR_EVENTS) {
                delete reinterpret_cast<TaggedEvents*>(msg.lParam);
            } else if (msg.message == WM_APP_RECORDING_DONE) {
                delete reinterpret_cast<std::wstring*>(msg.lParam);
            } else if (msg.message == WM_APP_MODEL_LOADED) {
                delete reinterpret_cast<ModelLoadResult*>(msg.lParam);
            } else if (msg.message == WM_APP_IMPORT_DONE) {
                delete reinterpret_cast<ImportResult*>(msg.lParam);
            } else if (msg.message == WM_APP_DICTATION_EVENTS) {
                delete reinterpret_cast<std::vector<AsrEvent>*>(msg.lParam);
            } else if (msg.message == WM_APP_DICTATION_DONE) {
                delete reinterpret_cast<std::wstring*>(msg.lParam);
            }
        }
    }
    saveSettings();
    discardDeviceResources();
}

void App::invalidate() {
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

uint64_t App::elapsedMs() const {
    if (state_ == UiState::Recording) {
        const uint64_t now = GetTickCount64();
        return now > recordStartMs_ ? now - recordStartMs_ : 0;
    }
    return elapsedFrozenMs_;
}

bool App::hasRecordedAudio() const {
    const bool mic = recordedMic_ && recordedMic_->sampleCount() > 0;
    const bool sys = recordedSys_ && recordedSys_->sampleCount() > 0;
    return mic || sys;
}

// ---------------------------------------------------------------------------
// Window message handling

LRESULT CALLBACK App::wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    App* app = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        app = static_cast<App*>(cs->lpCreateParams);
        if (app) {
            app->hwnd_ = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
        }
    } else {
        app = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (app) return app->handleMessage(msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT App::handleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_NCCALCSIZE: {
            if (wParam) {
                auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam);
                if (IsZoomed(hwnd_)) {
                    const int fx = MulDiv(GetSystemMetrics(SM_CXSIZEFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER), dpi_, 96);
                    const int fy = MulDiv(GetSystemMetrics(SM_CYSIZEFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER), dpi_, 96);
                    params->rgrc[0].left += fx;
                    params->rgrc[0].right -= fx;
                    params->rgrc[0].top += fy;
                    params->rgrc[0].bottom -= fy;
                }
            }
            return 0;
        }
        case WM_NCACTIVATE:
            return TRUE;
        case WM_NCHITTEST: {
            if (IsZoomed(hwnd_)) return HTCLIENT;
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(hwnd_, &pt);
            RECT rc{};
            GetClientRect(hwnd_, &rc);
            const int border = std::max(4, static_cast<int>(std::lround(6.0f * scale_)));
            const bool left = pt.x < border;
            const bool right = pt.x >= rc.right - border;
            const bool top = pt.y < border;
            const bool bottom = pt.y >= rc.bottom - border;
            if (top && left) return HTTOPLEFT;
            if (top && right) return HTTOPRIGHT;
            if (bottom && left) return HTBOTTOMLEFT;
            if (bottom && right) return HTBOTTOMRIGHT;
            if (left) return HTLEFT;
            if (right) return HTRIGHT;
            if (top) return HTTOP;
            if (bottom) return HTBOTTOM;
            return HTCLIENT;
        }
        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            if (mmi) {
                mmi->ptMinTrackSize.x = MulDiv(860, dpi_, 96);
                mmi->ptMinTrackSize.y = MulDiv(620, dpi_, 96);
            }
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_SIZE:
            onSize(static_cast<UINT>(wParam), LOWORD(lParam), HIWORD(lParam));
            return 0;
        case WM_DPICHANGED:
            onDpiChanged(HIWORD(wParam), reinterpret_cast<const RECT*>(lParam));
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd_, &ps);
            if (createDeviceResources()) render();
            EndPaint(hwnd_, &ps);
            return 0;
        }
        case WM_TIMER:
            if (wParam == TIMER_ANIM) onTimer();
            return 0;
        case WM_MOUSEMOVE: {
            if (!mouseTracking_) {
                TRACKMOUSEEVENT tme{};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd_;
                if (TrackMouseEvent(&tme)) mouseTracking_ = true;
            }
            onMouseMove(static_cast<float>(GET_X_LPARAM(lParam)) / scale_, static_cast<float>(GET_Y_LPARAM(lParam)) / scale_);
            return 0;
        }
        case WM_MOUSELEAVE:
            mouseTracking_ = false;
            onMouseLeave();
            return 0;
        case WM_LBUTTONDOWN: {
            SetFocus(hwnd_);
            onLButtonDown(static_cast<float>(GET_X_LPARAM(lParam)) / scale_, static_cast<float>(GET_Y_LPARAM(lParam)) / scale_,
                          false);
            return 0;
        }
        case WM_LBUTTONDBLCLK: {
            SetFocus(hwnd_);
            onLButtonDown(static_cast<float>(GET_X_LPARAM(lParam)) / scale_, static_cast<float>(GET_Y_LPARAM(lParam)) / scale_,
                          true);
            return 0;
        }
        case WM_LBUTTONUP:
            onLButtonUp(static_cast<float>(GET_X_LPARAM(lParam)) / scale_, static_cast<float>(GET_Y_LPARAM(lParam)) / scale_);
            return 0;
        case WM_CAPTURECHANGED:
            if (selecting_ || scrollbarDrag_) {
                selecting_ = false;
                scrollbarDrag_ = false;
                invalidate();
            }
            return 0;
        case WM_MOUSEWHEEL: {
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(hwnd_, &pt);
            onMouseWheel(static_cast<float>(pt.x) / scale_, static_cast<float>(pt.y) / scale_,
                         GET_WHEEL_DELTA_WPARAM(wParam));
            return 0;
        }
        case WM_SETCURSOR: {
            if (LOWORD(lParam) == HTCLIENT) {
                LPCWSTR cursorId = IDC_ARROW;
                if (hotkeysOpen_) {
                    cursorId = pointIn(rcHotkeysPanel_, mouseX_, mouseY_) ? IDC_HAND : IDC_ARROW;
                } else if (popup_ == PopupKind::Language) {
                    if (pointIn(rcLangPopup_, mouseX_, mouseY_)) {
                        if (pointIn(rcLangSearch_, mouseX_, mouseY_) && !pointIn(rcLangClear_, mouseX_, mouseY_)) {
                            cursorId = IDC_IBEAM;
                        } else {
                            cursorId = IDC_HAND;
                        }
                    }
                } else if (popup_ == PopupKind::Device) {
                    if (pointIn(rcDevPopup_, mouseX_, mouseY_)) cursorId = IDC_HAND;
                } else if (hover_ != Hit::None) {
                    cursorId = IDC_HAND;
                } else if (pointIn(rcTextArea_, mouseX_, mouseY_) && layout_ && !layoutText_.empty()) {
                    cursorId = IDC_IBEAM;
                }
                SetCursor(LoadCursorW(nullptr, cursorId));
                return TRUE;
            }
            break;
        }
        case WM_KEYDOWN:
            onKeyDown(wParam);
            return 0;
        case WM_SYSKEYDOWN:
            if (hotkeysOpen_ || popup_ != PopupKind::None) {
                onKeyDown(wParam);
                return 0;
            }
            if (handleCommandHotkey(static_cast<UINT>(wParam))) return 0;
            break;
        case WM_SYSCHAR:
            if (hotkeysOpen_) return 0;
            break;
        case WM_CHAR:
            onChar(static_cast<wchar_t>(wParam));
            return 0;
        case WM_KILLFOCUS:
            pressed_ = Hit::None;
            if (GetCapture() == hwnd_) ReleaseCapture();
            selecting_ = false;
            scrollbarDrag_ = false;
            if (popup_ != PopupKind::None) {
                closePopups();
                updateHover(mouseX_, mouseY_);
            }
            invalidate();
            return 0;
        case WM_DROPFILES: {
            HDROP drop = reinterpret_cast<HDROP>(wParam);
            wchar_t path[MAX_PATH * 4] = {0};
            const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
            bool started = false;
            if (count > 0 && DragQueryFileW(drop, 0, path, static_cast<UINT>(std::size(path))) > 0) {
                if (state_ == UiState::Idle && loadedModel_ && loadedFile_ == requestedFile_ && !dictationActive_ &&
                    !dictationStopping_) {
                    startImport(path);
                    started = true;
                } else if (state_ == UiState::Importing) {
                    showNotice(L"Wait for the current import to finish", false, 3000);
                } else if (state_ == UiState::Recording || state_ == UiState::Stopping) {
                    showNotice(L"Import is not available while recording", true, 3500);
                } else if (dictationActive_ || dictationStopping_) {
                    showNotice(L"Import is not available while dictating", true, 3500);
                } else {
                    showNotice(L"Wait for the model to finish loading", false, 3000);
                }
            }
            DragFinish(drop);
            if (started) invalidate();
            return 0;
        }
        case WM_APP_ASR_EVENTS: {
            std::unique_ptr<TaggedEvents> payload(reinterpret_cast<TaggedEvents*>(lParam));
            if (payload) applyAsrEvents(payload->channel, payload->events);
            return 0;
        }
        case WM_APP_RECORDING_DONE: {
            std::unique_ptr<std::wstring> err(reinterpret_cast<std::wstring*>(lParam));
            handleRecordingChannelDone(static_cast<int>(wParam), err ? *err : std::wstring());
            return 0;
        }
        case WM_APP_MODEL_LOADED:
            onModelLoaded(static_cast<uint64_t>(wParam), reinterpret_cast<ModelLoadResult*>(lParam));
            return 0;
        case WM_APP_IMPORT_PROGRESS:
            onImportProgress(wParam == 1001 ? -1 : static_cast<int>(wParam));
            return 0;
        case WM_APP_IMPORT_DONE:
            onImportDone(reinterpret_cast<ImportResult*>(lParam));
            return 0;
        case WM_HOTKEY:
            if (wParam == HOTKEY_DICTATE && !hotkeysOpen_) toggleDictation();
            return 0;
        case WM_APP_DICTATION_EVENTS: {
            std::unique_ptr<std::vector<AsrEvent>> events(reinterpret_cast<std::vector<AsrEvent>*>(lParam));
            if (events) handleDictationEvents(*events);
            return 0;
        }
        case WM_APP_DICTATION_DONE: {
            std::unique_ptr<std::wstring> err(reinterpret_cast<std::wstring*>(lParam));
            handleDictationDone(err ? *err : std::wstring());
            return 0;
        }
        case WM_CLOSE:
            shutdown();
            DestroyWindow(hwnd_);
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd_, TIMER_ANIM);
            PostQuitMessage(0);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd_, msg, wParam, lParam);
}

void App::onSize(UINT type, int pxWidth, int pxHeight) {
    windowMaximized_ = (type == SIZE_MAXIMIZED);
    if (type == SIZE_MINIMIZED) return;
    if (pxWidth <= 0 || pxHeight <= 0) return;
    scale_ = static_cast<float>(dpi_) / 96.0f;
    width_ = static_cast<float>(pxWidth) / scale_;
    height_ = static_cast<float>(pxHeight) / scale_;
    if (rt_) {
        if (FAILED(rt_->Resize(D2D1::SizeU(static_cast<UINT32>(pxWidth), static_cast<UINT32>(pxHeight))))) {
            discardDeviceResources();
        }
    }
    if (dwrite_) updateLayout();
    invalidate();
}

void App::onDpiChanged(UINT newDpi, const RECT* suggested) {
    if (!newDpi) return;
    dpi_ = newDpi;
    scale_ = static_cast<float>(dpi_) / 96.0f;
    if (suggested) {
        SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                     suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (rt_) rt_->SetDpi(96.0f * scale_, 96.0f * scale_);
    RECT cr{};
    GetClientRect(hwnd_, &cr);
    width_ = static_cast<float>(std::max<LONG>(1, cr.right - cr.left)) / scale_;
    height_ = static_cast<float>(std::max<LONG>(1, cr.bottom - cr.top)) / scale_;
    if (rt_) {
        rt_->Resize(D2D1::SizeU(static_cast<UINT32>(std::max<LONG>(1, cr.right - cr.left)),
                                static_cast<UINT32>(std::max<LONG>(1, cr.bottom - cr.top))));
    }
    if (dwrite_) updateLayout();
    invalidate();
}

void App::toggleMaximize() {
    if (IsZoomed(hwnd_)) ShowWindow(hwnd_, SW_RESTORE);
    else ShowWindow(hwnd_, SW_MAXIMIZE);
}

// ---------------------------------------------------------------------------
// Settings

void App::loadSettings() {
    std::ifstream file(std::filesystem::path(settingsPath_), std::ios::binary);
    if (!file) return;
    std::string line;
    std::wstring savedLang;
    std::wstring savedCodeHex;
    bool haveLang = false;
    while (std::getline(file, line)) {
        line = trimAscii(line);
        if (line.empty() || line[0] == '#') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = trimAscii(line.substr(0, eq));
        std::string value = trimAscii(line.substr(eq + 1));
        if (key == "language") {
            size_t bar = value.find('|');
            if (bar != std::string::npos) {
                savedLang = utf8ToWide(value.substr(0, bar));
                savedCodeHex = utf8ToWide(value.substr(bar + 1));
                haveLang = true;
            }
        } else if (key == "source") {
            if (value == "system") source_ = SourceMode::System;
            else if (value == "dialogue") source_ = SourceMode::Dialogue;
            else source_ = SourceMode::Microphone;
        } else if (key == "mic_device") {
            selectedDeviceId_[0] = hexDecode(utf8ToWide(value));
        } else if (key == "sys_device") {
            selectedDeviceId_[1] = hexDecode(utf8ToWide(value));
        } else if (key.rfind("hotkey_", 0) == 0) {
            int action = -1;
            if (key == "hotkey_dictation") action = HotkeyDictation;
            else if (key == "hotkey_record") action = HotkeyRecord;
            else if (key == "hotkey_save_text") action = HotkeySaveText;
            else if (key == "hotkey_save_audio") action = HotkeySaveAudio;
            else if (key == "hotkey_import") action = HotkeyImportAudio;
            if (action >= 0) {
                HotkeyCombo parsed;
                if (parseHotkeyText(utf8ToWide(value), parsed)) hotkeys_[action] = parsed;
            }
        } else if (key == "window") {
            int x = 0, y = 0, w = 0, h = 0;
            if (sscanf(value.c_str(), "%d,%d,%d,%d", &x, &y, &w, &h) == 4 && w >= 640 && h >= 480) {
                savedWindowRect_ = RECT{x, y, x + w, y + h};
                hasSavedWindowRect_ = true;
            }
        }
    }
    if (haveLang) {
        std::wstring code = lowerWide(hexDecode(savedCodeHex));
        for (size_t i = 0; i < languages_.size(); ++i) {
            const auto& e = languages_[i];
            if (e.modelFile == savedLang && lowerWide(utf8ToWide(e.code)) == code) {
                currentLangIndex_ = static_cast<int>(i);
                break;
            }
        }
    }
    sanitizeLoadedHotkeys();
}

void App::saveSettings() {
    if (settingsPath_.empty()) return;
    if (hwnd_ && IsWindowVisible(hwnd_) && !IsIconic(hwnd_) && !IsZoomed(hwnd_)) {
        RECT r{};
        if (GetWindowRect(hwnd_, &r)) {
            savedWindowRect_ = r;
            hasSavedWindowRect_ = true;
        }
    }
    std::ostringstream out;
    if (currentLangIndex_ >= 0 && currentLangIndex_ < static_cast<int>(languages_.size())) {
        const auto& e = languages_[currentLangIndex_];
        out << "language=" << wideToUtf8(e.modelFile) << "|" << wideToUtf8(hexEncode(utf8ToWide(e.code))) << "\n";
    }
    const char* src = source_ == SourceMode::System ? "system" : (source_ == SourceMode::Dialogue ? "dialogue" : "mic");
    out << "source=" << src << "\n";
    out << "mic_device=" << wideToUtf8(hexEncode(selectedDeviceId_[0])) << "\n";
    out << "sys_device=" << wideToUtf8(hexEncode(selectedDeviceId_[1])) << "\n";
    out << "hotkey_dictation=" << wideToUtf8(formatHotkeyText(hotkeys_[HotkeyDictation], false)) << "\n";
    out << "hotkey_record=" << wideToUtf8(formatHotkeyText(hotkeys_[HotkeyRecord], false)) << "\n";
    out << "hotkey_save_text=" << wideToUtf8(formatHotkeyText(hotkeys_[HotkeySaveText], false)) << "\n";
    out << "hotkey_save_audio=" << wideToUtf8(formatHotkeyText(hotkeys_[HotkeySaveAudio], false)) << "\n";
    out << "hotkey_import=" << wideToUtf8(formatHotkeyText(hotkeys_[HotkeyImportAudio], false)) << "\n";
    if (hasSavedWindowRect_) {
        const RECT& r = savedWindowRect_;
        out << "window=" << r.left << "," << r.top << "," << (r.right - r.left) << "," << (r.bottom - r.top) << "\n";
    }
    std::ofstream file(std::filesystem::path(settingsPath_), std::ios::binary | std::ios::trunc);
    if (file) file << out.str();
}

// ---------------------------------------------------------------------------
// Devices & languages

void App::refreshDevices(AudioSource source) {
    const int idx = source == AudioSource::Microphone ? 0 : 1;
    devices_[idx] = enumerateAudioDevices(source);
    if (!selectedDeviceId_[idx].empty()) {
        bool found = false;
        for (const auto& d : devices_[idx]) {
            if (_wcsicmp(d.id.c_str(), selectedDeviceId_[idx].c_str()) == 0) {
                found = true;
                break;
            }
        }
        if (!found) selectedDeviceId_[idx].clear();
    }
}

std::wstring App::deviceNameForGroup(int group) const {
    const std::wstring& chosen = selectedDeviceId_[group];
    const auto& list = devices_[group];
    if (!chosen.empty()) {
        for (const auto& d : list) {
            if (_wcsicmp(d.id.c_str(), chosen.c_str()) == 0) return d.name;
        }
    }
    for (const auto& d : list) {
        if (d.isDefault) return d.name;
    }
    if (!list.empty()) return list.front().name;
    return group == 0 ? L"Default microphone" : L"Default speakers";
}

std::wstring App::currentDeviceLabel() const {
    if (source_ == SourceMode::Dialogue) {
        auto part = [&](int group) {
            if (selectedDeviceId_[group].empty()) {
                return std::wstring(group == 0 ? L"Default microphone" : L"Default speakers");
            }
            return shortDeviceName(deviceNameForGroup(group));
        };
        return part(0) + L" + " + part(1);
    }
    const int group = source_ == SourceMode::System ? 1 : 0;
    if (selectedDeviceId_[group].empty()) return group == 0 ? L"Default microphone" : L"Default speakers";
    return deviceNameForGroup(group);
}

void App::selectSource(SourceMode source) {
    if (controlsLocked() || source_ == source) return;
    source_ = source;
    saveSettings();
    updateHover(mouseX_, mouseY_);
    invalidate();
}

void App::openLanguagePopup() {
    if (controlsLocked()) return;
    popup_ = PopupKind::Language;
    langQuery_.clear();
    applyLanguageFilter();
    updateLayout();
    ensureLanguageSelectionVisible();
    invalidate();
}

void App::openDevicePopup() {
    if (controlsLocked()) return;
    devEntries_.clear();
    if (source_ == SourceMode::Dialogue) {
        refreshDevices(AudioSource::Microphone);
        refreshDevices(AudioSource::System);
    } else {
        refreshDevices(source_ == SourceMode::Microphone ? AudioSource::Microphone : AudioSource::System);
    }

    auto addGroup = [&](int group, bool withPrefix) {
        auto pushItem = [&](int index, std::wstring title, std::wstring sub) {
            DevicePopupItem it;
            it.group = group;
            it.index = index;
            it.title = std::move(title);
            it.sub = std::move(sub);
            if (index < 0) {
                it.selected = selectedDeviceId_[group].empty();
            } else {
                it.selected = !selectedDeviceId_[group].empty() &&
                              _wcsicmp(devices_[group][static_cast<size_t>(index)].id.c_str(),
                                       selectedDeviceId_[group].c_str()) == 0;
            }
            it.firstOfGroup = devEntries_.empty() || (withPrefix && index == -1);
            devEntries_.push_back(std::move(it));
        };
        const std::wstring groupName = group == 0 ? L"Microphone" : L"System audio";
        if (withPrefix) {
            pushItem(-1, groupName + L": default", L"Choose automatically");
            for (size_t i = 0; i < devices_[group].size(); ++i) {
                const auto& d = devices_[group][i];
                pushItem(static_cast<int>(i), d.name, groupName + (d.isDefault ? L" · system default" : L""));
            }
        } else {
            pushItem(-1, L"Default", L"Choose the system device automatically");
            for (size_t i = 0; i < devices_[group].size(); ++i) {
                const auto& d = devices_[group][i];
                pushItem(static_cast<int>(i), d.name, d.isDefault ? L"System default device" : L"Audio device");
            }
        }
    };
    if (source_ == SourceMode::Dialogue) {
        addGroup(0, true);
        addGroup(1, true);
    } else {
        addGroup(source_ == SourceMode::System ? 1 : 0, false);
    }
    popup_ = PopupKind::Device;
    devScroll_ = 0.0f;
    devHover_ = 0;
    for (size_t i = 0; i < devEntries_.size(); ++i) {
        if (devEntries_[i].selected) {
            devHover_ = static_cast<int>(i);
            break;
        }
    }
    updateLayout();
    const float listH = rcDevList_.bottom - rcDevList_.top;
    const float itemH = 46.0f;
    const float contentH = static_cast<float>(devEntries_.size()) * itemH;
    const float maxScroll = std::max(0.0f, contentH - listH);
    const float top = static_cast<float>(devHover_) * itemH;
    if (top + itemH > listH) devScroll_ = std::clamp(top + itemH - listH, 0.0f, maxScroll);
    updateLayout();
    invalidate();
}

void App::closePopups() {
    popup_ = PopupKind::None;
    langHover_ = -1;
    devHover_ = -1;
    langQuery_.clear();
    langFiltered_.clear();
    devEntries_.clear();
}

void App::applyLanguageFilter() {
    const std::wstring q = lowerWide(trimWide(langQuery_));
    langFiltered_.clear();
    for (size_t i = 0; i < languages_.size(); ++i) {
        if (languageMatchesQuery(languages_[i], q)) langFiltered_.push_back(static_cast<int>(i));
    }
    langHover_ = -1;
    langScroll_ = 0.0f;
    if (langFiltered_.empty()) {
        langSel_ = -1;
        return;
    }
    langSel_ = 0;
    if (q.empty()) {
        auto it = std::find(langFiltered_.begin(), langFiltered_.end(), currentLangIndex_);
        if (it != langFiltered_.end()) langSel_ = static_cast<int>(it - langFiltered_.begin());
    }
}

void App::ensureLanguageSelectionVisible() {
    if (popup_ != PopupKind::Language || langFiltered_.empty() || langSel_ < 0) return;
    updateLayout();
    const float listH = rcLangList_.bottom - rcLangList_.top;
    if (listH <= 1.0f) return;
    const float itemTop = static_cast<float>(langSel_) * 48.0f;
    const float itemBottom = itemTop + 48.0f;
    const float contentH = static_cast<float>(langFiltered_.size()) * 48.0f;
    const float maxScroll = std::max(0.0f, contentH - listH);
    if (itemTop < langScroll_) langScroll_ = itemTop;
    if (itemBottom > langScroll_ + listH) langScroll_ = itemBottom - listH;
    langScroll_ = std::clamp(langScroll_, 0.0f, maxScroll);
}

void App::selectLanguageByFilteredIndex(int filteredIndex) {
    if (filteredIndex < 0 || filteredIndex >= static_cast<int>(langFiltered_.size())) return;
    const int ci = langFiltered_[filteredIndex];
    closePopups();
    if (ci == currentLangIndex_) {
        if (!loadedError_.empty()) {
            failedFile_.clear();
            loadedError_.clear();
            ensureModelLoaded();
        }
        updateHover(mouseX_, mouseY_);
        invalidate();
        return;
    }
    currentLangIndex_ = ci;
    activeLanguage_.clear();
    const std::wstring modelFile = languages_[currentLangIndex_].modelFile;
    requestedFile_ = modelFile;
    failedFile_.clear();
    loadedError_.clear();
    saveSettings();
    ensureModelLoaded();
    updateHover(mouseX_, mouseY_);
    invalidate();
}

void App::selectDeviceByIndex(int index) {
    if (index < 0 || index >= static_cast<int>(devEntries_.size())) return;
    const DevicePopupItem item = devEntries_[static_cast<size_t>(index)];
    if (item.index < 0 || item.index >= static_cast<int>(devices_[item.group].size())) {
        selectedDeviceId_[item.group].clear();
    } else {
        selectedDeviceId_[item.group] = devices_[item.group][static_cast<size_t>(item.index)].id;
    }
    closePopups();
    saveSettings();
    updateHover(mouseX_, mouseY_);
    invalidate();
}

// ---------------------------------------------------------------------------
// Model loading

void App::ensureModelLoaded() {
    if (shuttingDown_.load()) return;
    if (state_ == UiState::Recording || state_ == UiState::Stopping || state_ == UiState::Importing) return;
    if (currentLangIndex_ < 0 || currentLangIndex_ >= static_cast<int>(languages_.size())) return;
    requestedFile_ = languages_[currentLangIndex_].modelFile;

    if (loadedModel_ && loadedFile_ == requestedFile_) {
        if (state_ == UiState::LoadingModel) state_ = UiState::Idle;
        loadedError_.clear();
        failedFile_.clear();
        return;
    }
    if (loaderRunning_) return;
    if (requestedFile_ == failedFile_) {
        if (state_ == UiState::LoadingModel) state_ = UiState::Idle;
        return;
    }
    startModelLoad(requestedFile_);
}

void App::startModelLoad(const std::wstring& file) {
    if (loaderThread_.joinable()) loaderThread_.join();
    loaderRunning_ = true;
    loadingFile_ = file;
    requestedFile_ = file;
    loadedError_.clear();
    state_ = UiState::LoadingModel;
    const uint64_t gen = ++loadGeneration_;
    if (!fileExists(modelsDir_ + L"\\" + file)) {
        loaderRunning_ = false;
        loadingFile_.clear();
        failedFile_ = file;
        loadedModel_.reset();
        loadedFile_.clear();
        loadedError_ = L"Model file not found: " + file;
        state_ = UiState::Idle;
        invalidate();
        return;
    }
    loaderThread_ = std::thread([this, gen, file]() {
        ModelLoadResult res = loadTinyAsrModel(modelsDir_, file, threads_);
        if (shuttingDown_.load()) return;
        auto* heap = new ModelLoadResult(std::move(res));
        if (!PostMessageW(hwnd_, WM_APP_MODEL_LOADED, static_cast<WPARAM>(gen), reinterpret_cast<LPARAM>(heap))) {
            delete heap;
        }
    });
    invalidate();
}

void App::onModelLoaded(uint64_t generation, ModelLoadResult* resultPtr) {
    std::unique_ptr<ModelLoadResult> result(resultPtr);
    if (loaderThread_.joinable()) loaderThread_.join();
    loaderRunning_ = false;
    if (shuttingDown_.load()) return;

    const std::wstring finished = loadingFile_;
    loadingFile_.clear();

    if (generation == loadGeneration_ && result && finished == requestedFile_ && !finished.empty()) {
        if (result->models) {
            loadedModel_ = result->models;
            loadedFile_ = finished;
            loadedError_.clear();
            failedFile_.clear();
            if (state_ == UiState::LoadingModel) state_ = UiState::Idle;
        } else {
            loadedModel_.reset();
            loadedFile_.clear();
            failedFile_ = finished;
            loadedError_ = result->error.empty() ? (L"Could not load model " + finished) : result->error;
            if (state_ == UiState::LoadingModel) state_ = UiState::Idle;
        }
    }
    if (state_ != UiState::Recording && state_ != UiState::Stopping && state_ != UiState::Importing) {
        ensureModelLoaded();
    }
    updateHover(mouseX_, mouseY_);
    invalidate();
}

// ---------------------------------------------------------------------------
// Recording

void App::startRecording() {
    if (state_ != UiState::Idle || shuttingDown_.load() || dictationActive_ || dictationStopping_) return;
    if (currentLangIndex_ < 0 || currentLangIndex_ >= static_cast<int>(languages_.size())) return;
    if (!loadedModel_ || loadedFile_ != requestedFile_ || languages_[currentLangIndex_].modelFile != requestedFile_) return;
    if (!loadedError_.empty()) return;

    closePopups();
    notice_.clear();
    noticeUntil_ = 0;
    toast_.clear();
    toastUntil_ = 0;
    recordingError_.clear();
    pendingDone_ = 0;

    if (source_ == SourceMode::Dialogue) {
        refreshDevices(AudioSource::Microphone);
        refreshDevices(AudioSource::System);
    } else if (source_ == SourceMode::Microphone) {
        refreshDevices(AudioSource::Microphone);
    } else {
        refreshDevices(AudioSource::System);
    }

    const LanguageEntry& entry = languages_[currentLangIndex_];
    const std::string fixedLang = entry.isAuto ? std::string() : entry.code;
    HWND target = hwnd_;

    auto makeEvents = [target](int ch) {
        return [target, ch](std::vector<AsrEvent>&& events) {
            auto* heap = new TaggedEvents{ch, std::move(events)};
            if (!PostMessageW(target, WM_APP_ASR_EVENTS, 0, reinterpret_cast<LPARAM>(heap))) delete heap;
        };
    };
    auto makeDone = [target](int ch) {
        return [target, ch](std::wstring error) {
            auto* heap = error.empty() ? nullptr : new std::wstring(std::move(error));
            if (!PostMessageW(target, WM_APP_RECORDING_DONE, static_cast<WPARAM>(ch), reinterpret_cast<LPARAM>(heap))) {
                delete heap;
            }
        };
    };

    auto startOne = [&](std::shared_ptr<LiveRecorder>& rec, AudioSource src, int devGroup, int channel) -> bool {
        rec = std::make_shared<LiveRecorder>();
        std::wstring error;
        if (!rec->start(loadedModel_, fixedLang, beam_, src, selectedDeviceId_[devGroup], makeEvents(channel),
                        makeDone(channel), error)) {
            rec.reset();
            const std::wstring prefix = source_ == SourceMode::Dialogue
                                            ? (src == AudioSource::Microphone ? L"Microphone: " : L"System audio: ")
                                            : L"";
            showNotice(prefix + error, true, 7000);
            return false;
        }
        return true;
    };

    if (source_ == SourceMode::Dialogue) {
        if (!startOne(recorderA_, AudioSource::Microphone, 0, 0)) return;
        if (!startOne(recorderB_, AudioSource::System, 1, 1)) {
            recorderA_->stopAndWait(true);
            recorderA_.reset();
            return;
        }
        pendingDone_ = 2;
    } else if (source_ == SourceMode::Microphone) {
        if (!startOne(recorderA_, AudioSource::Microphone, 0, 0)) return;
        pendingDone_ = 1;
    } else {
        if (!startOne(recorderA_, AudioSource::System, 1, 1)) return;
        pendingDone_ = 1;
    }

    // Snapshot for undo: Ctrl+Z after recording removes the newly appended transcript.
    undoStack_.push_back(EditSnapshot{text_, selAnchor_, selFocus_});
    if (undoStack_.size() > 200) undoStack_.erase(undoStack_.begin());
    redoStack_.clear();
    lastEditKind_ = 0;

    state_ = UiState::Recording;
    sessionTranscript_.clear();
    dialogueSession_.clear();
    activeLanguage_.clear();
    selAnchor_ = selFocus_ = text_.size();
    selecting_ = false;
    scrollbarDrag_ = false;
    autoScroll_ = true;
    recordStartMs_ = GetTickCount64();
    elapsedFrozenMs_ = 0;
    wave_.fill(0.0f);
    transcriptDirty_ = true;
    resetCaretBlink();
    updateLayout();
    scrollTarget_ = scrollCurrent_ = maxScroll_;
    updateHover(mouseX_, mouseY_);
    invalidate();
}

void App::stopRecording() {
    if (state_ != UiState::Recording) return;
    elapsedFrozenMs_ = elapsedMs();
    state_ = UiState::Stopping;
    if (recorderA_) recorderA_->stopAsync();
    if (recorderB_) recorderB_->stopAsync();
    updateHover(mouseX_, mouseY_);
    invalidate();
}

void App::handleRecordingChannelDone(int channel, std::wstring error) {
    if (state_ != UiState::Recording && state_ != UiState::Stopping) return;
    if (!error.empty()) {
        std::wstring prefix;
        if (source_ == SourceMode::Dialogue) prefix = (channel == 1) ? L"System audio: " : L"Microphone: ";
        recordingError_ = prefix + error;
    }
    if (state_ == UiState::Recording) {
        // A capture channel ended unexpectedly (device error): stop the whole session.
        elapsedFrozenMs_ = elapsedMs();
        state_ = UiState::Stopping;
        if (recorderA_) recorderA_->stopAsync();
        if (recorderB_) recorderB_->stopAsync();
    }
    if (pendingDone_ > 0) --pendingDone_;
    if (pendingDone_ == 0) finishRecording();
}

void App::finishRecording() {
    const SourceMode mode = source_;
    recordedMic_.reset();
    recordedSys_.reset();
    recordedMode_ = mode;
    if (recorderA_ && recorderA_->track()) {
        if (mode == SourceMode::System) recordedSys_ = recorderA_->track();
        else recordedMic_ = recorderA_->track();
    }
    if (recorderB_ && recorderB_->track()) recordedSys_ = recorderB_->track();
    if (recorderA_) recorderA_->stopAndWait(true);
    if (recorderB_) recorderB_->stopAndWait(true);
    recorderA_.reset();
    recorderB_.reset();

    std::wstring sessionText;
    if (mode == SourceMode::Dialogue) {
        sessionText = dialogueSession_.build(false).text;
    } else {
        DisplayTranscript d = sessionTranscript_.buildDisplay();
        const size_t n = std::min(d.committedLen, d.text.size());
        sessionText = d.text.substr(0, n);
    }
    appendParagraph(text_, sessionText);
    sessionTranscript_.clear();
    dialogueSession_.clear();
    pendingDone_ = 0;

    state_ = UiState::Idle;
    transcriptDirty_ = true;
    selAnchor_ = selFocus_ = text_.size();
    selecting_ = false;
    autoScroll_ = true;
    resetCaretBlink();
    const std::wstring err = recordingError_;
    recordingError_.clear();
    updateLayout();
    if (autoScroll_) scrollTarget_ = scrollCurrent_ = maxScroll_;
    if (!err.empty()) showNotice(err, true, 7000);
    updateHover(mouseX_, mouseY_);
    invalidate();
}

void App::applyAsrEvents(int channel, const std::vector<AsrEvent>& events) {
    if (state_ != UiState::Recording && state_ != UiState::Stopping) return;
    if (events.empty()) return;
    if (source_ == SourceMode::Dialogue) {
        dialogueSession_.onEvents(channel, events);
    } else {
        for (const auto& ev : events) {
            switch (ev.type) {
                case AsrEventType::Commit: sessionTranscript_.appendCommit(ev.words); break;
                case AsrEventType::Replace: sessionTranscript_.replaceCurrentSession(ev.words); break;
                case AsrEventType::Partial: sessionTranscript_.setPartial(ev.open, ev.tail); break;
                default: break;
            }
        }
    }
    transcriptDirty_ = true;
    invalidate();
}

void App::toggleRecording() {
    if (dictationActive_ || dictationStopping_) return;
    if (state_ == UiState::Recording) stopRecording();
    else if (state_ == UiState::Idle) startRecording();
}

// ---------------------------------------------------------------------------
// Editing helpers

void App::resetCaretBlink() {
    caretBlinkResetMs_ = GetTickCount64();
    caretBlinkPhase_ = true;
}

void App::pushUndoSnapshot() {
    undoStack_.push_back(EditSnapshot{text_, selAnchor_, selFocus_});
    if (undoStack_.size() > 200) undoStack_.erase(undoStack_.begin());
    redoStack_.clear();
}

void App::restoreSnapshot(const EditSnapshot& snap) {
    text_ = snap.text;
    const size_t len = text_.size();
    selAnchor_ = std::min(snap.anchor, len);
    selFocus_ = std::min(snap.focus, len);
    lastEditKind_ = 0;
    transcriptDirty_ = true;
    resetCaretBlink();
    updateLayout();
    ensureCaretVisible();
    updateHover(mouseX_, mouseY_);
    invalidate();
}

void App::undo() {
    if (!canEdit() || undoStack_.empty()) return;
    redoStack_.push_back(EditSnapshot{text_, selAnchor_, selFocus_});
    EditSnapshot snap = undoStack_.back();
    undoStack_.pop_back();
    restoreSnapshot(snap);
    showToast(L"Undone", 1100);
}

void App::redo() {
    if (!canEdit() || redoStack_.empty()) return;
    undoStack_.push_back(EditSnapshot{text_, selAnchor_, selFocus_});
    EditSnapshot snap = redoStack_.back();
    redoStack_.pop_back();
    restoreSnapshot(snap);
    showToast(L"Redone", 1100);
}

void App::afterTextEdit() {
    transcriptDirty_ = true;
    resetCaretBlink();
    updateLayout();
    ensureCaretVisible();
    updateHover(mouseX_, mouseY_);
    invalidate();
}

void App::insertText(const std::wstring& rawInsert) {
    if (!canEdit() || rawInsert.empty()) return;
    std::wstring insert;
    insert.reserve(rawInsert.size());
    for (wchar_t c : rawInsert) {
        if (c == L'\r') continue;
        insert.push_back(c);
    }
    if (insert.empty()) return;
    const uint64_t now = GetTickCount64();
    const bool plainChar = insert.size() == 1 && insert[0] != L'\n';
    // Coalesce consecutive typed characters into one undo step.
    const bool coalesce = plainChar && !hasSelection() && lastEditKind_ == 1 && (now - lastEditMs_) < 800 &&
                          !undoStack_.empty();
    if (!coalesce) pushUndoSnapshot();
    lastEditKind_ = plainChar ? 1 : 0;
    lastEditMs_ = now;
    const size_t a = selectionBegin();
    const size_t b = selectionEnd();
    text_.replace(a, b - a, insert);
    selAnchor_ = selFocus_ = a + insert.size();
    afterTextEdit();
}

void App::deleteSelectionOrChar(bool backspace) {
    if (!canEdit()) return;
    if (hasSelection()) {
        pushUndoSnapshot();
        lastEditKind_ = 0;
        const size_t a = selectionBegin();
        const size_t b = selectionEnd();
        text_.erase(a, b - a);
        selAnchor_ = selFocus_ = a;
        afterTextEdit();
        return;
    }
    size_t pos = selFocus_;
    const uint64_t now = GetTickCount64();
    if (backspace) {
        if (pos == 0 || text_.empty()) return;
        const bool coalesce = lastEditKind_ == 2 && (now - lastEditMs_) < 800 && !undoStack_.empty();
        if (!coalesce) pushUndoSnapshot();
        lastEditKind_ = 2;
        lastEditMs_ = now;
        size_t n = 1;
        if (pos >= 2 && text_[pos - 1] >= 0xDC00 && text_[pos - 1] <= 0xDFFF && text_[pos - 2] >= 0xD800 &&
            text_[pos - 2] <= 0xDBFF) {
            n = 2;
        }
        pos = std::min(pos, text_.size());
        text_.erase(pos - n, n);
        selAnchor_ = selFocus_ = pos - n;
        afterTextEdit();
    } else {
        if (pos >= text_.size()) return;
        const bool coalesce = lastEditKind_ == 3 && (now - lastEditMs_) < 800 && !undoStack_.empty();
        if (!coalesce) pushUndoSnapshot();
        lastEditKind_ = 3;
        lastEditMs_ = now;
        size_t n = 1;
        if (pos + 1 < text_.size() && text_[pos] >= 0xD800 && text_[pos] <= 0xDBFF && text_[pos + 1] >= 0xDC00 &&
            text_[pos + 1] <= 0xDFFF) {
            n = 2;
        }
        text_.erase(pos, n);
        selAnchor_ = selFocus_ = pos;
        afterTextEdit();
    }
}

void App::moveCaretTo(size_t pos, bool extendSelection, bool) {
    if (!canEdit()) return;
    pos = std::min(pos, text_.size());
    if (extendSelection) {
        selFocus_ = pos;
    } else {
        selAnchor_ = selFocus_ = pos;
    }
    resetCaretBlink();
    updateLayout();
    ensureCaretVisible();
    invalidate();
}

void App::moveCaretHorizontal(int dir, bool extendSelection, bool byWord) {
    if (!canEdit()) return;
    if (hasSelection() && !extendSelection && !byWord) {
        moveCaretTo(dir < 0 ? selectionBegin() : selectionEnd(), false);
        return;
    }
    size_t pos = std::min(selFocus_, text_.size());
    if (byWord) {
        if (dir < 0) {
            while (pos > 0 && isWordSpace(text_[pos - 1])) --pos;
            while (pos > 0 && !isWordSpace(text_[pos - 1])) --pos;
        } else {
            while (pos < text_.size() && !isWordSpace(text_[pos])) ++pos;
            while (pos < text_.size() && isWordSpace(text_[pos])) ++pos;
        }
    } else {
        if (dir < 0) {
            if (pos > 0) --pos;
        } else {
            if (pos < text_.size()) ++pos;
        }
    }
    moveCaretTo(pos, extendSelection);
}

void App::moveCaretVertical(int dir, bool extendSelection) {
    if (!canEdit()) return;
    if (text_.empty()) return;
    updateLayout();
    if (!layout_) return;
    float cx = 0, cy = 0, ch = 0;
    caretRectInLayout(selFocus_, cx, cy, ch);
    const float lineH = ch > 4.0f ? ch : 26.0f;
    if (dir > 0 && cy + lineH >= layoutHeight_ - 0.5f) {
        moveCaretTo(text_.size(), extendSelection);
        return;
    }
    if (dir < 0 && cy <= 0.5f) {
        moveCaretTo(0, extendSelection);
        return;
    }
    const float targetY = cy + (dir > 0 ? lineH * 1.5f : -lineH * 0.5f);
    BOOL trailing = FALSE, inside = FALSE;
    DWRITE_HIT_TEST_METRICS m{};
    if (SUCCEEDED(layout_->HitTestPoint(cx + 1.0f, targetY, &trailing, &inside, &m))) {
        const size_t pos = m.textPosition + (trailing ? m.length : 0);
        moveCaretTo(pos, extendSelection);
    }
}

void App::moveCaretLineEdge(bool toEnd, bool extendSelection, bool documentEdge) {
    if (!canEdit()) return;
    if (documentEdge) {
        moveCaretTo(toEnd ? text_.size() : 0, extendSelection);
        return;
    }
    if (text_.empty()) {
        moveCaretTo(0, extendSelection);
        return;
    }
    updateLayout();
    if (!layout_) return;
    float cx = 0, cy = 0, ch = 0;
    caretRectInLayout(selFocus_, cx, cy, ch);
    const float lineH = ch > 4.0f ? ch : 26.0f;
    const float y = cy + lineH * 0.5f;
    const float x = toEnd ? (rcTextArea_.right - rcTextArea_.left + 200.0f) : 0.5f;
    BOOL trailing = FALSE, inside = FALSE;
    DWRITE_HIT_TEST_METRICS m{};
    if (SUCCEEDED(layout_->HitTestPoint(x, y, &trailing, &inside, &m))) {
        const size_t pos = m.textPosition + (trailing ? m.length : 0);
        moveCaretTo(pos, extendSelection);
    }
}

void App::caretRectInLayout(size_t pos, float& x, float& y, float& height) const {
    x = 0.0f;
    y = 0.0f;
    height = 26.0f;
    if (!layout_) return;
    const size_t len = layoutText_.size();
    if (len == 0) return;
    FLOAT cx = 0.0f, cy = 0.0f;
    DWRITE_HIT_TEST_METRICS hm{};
    HRESULT hr = E_FAIL;
    if (pos >= len) {
        hr = layout_->HitTestTextPosition(static_cast<UINT32>(len), TRUE, &cx, &cy, &hm);
    } else {
        hr = layout_->HitTestTextPosition(static_cast<UINT32>(pos), FALSE, &cx, &cy, &hm);
    }
    if (SUCCEEDED(hr)) {
        x = cx;
        y = cy;
        height = hm.height > 1.0f ? hm.height : 26.0f;
    }
}

void App::ensureCaretVisible() {
    if (!canEdit()) return;
    if (!layout_ || layoutText_.empty()) return;
    float cx = 0, cy = 0, ch = 0;
    caretRectInLayout(selFocus_, cx, cy, ch);
    const float viewH = rcTextArea_.bottom - rcTextArea_.top;
    if (viewH <= 1.0f) return;
    const float margin = 8.0f;
    float target = scrollTarget_;
    if (cy < target + margin) target = cy - margin - 6.0f;
    else if (cy + ch > target + viewH - margin) target = cy + ch - viewH + margin + 6.0f;
    target = std::clamp(target, 0.0f, maxScroll_);
    if (std::fabs(target - scrollTarget_) > 0.5f) {
        scrollTarget_ = target;
        scrollCurrent_ = target;
        autoScroll_ = (maxScroll_ - scrollTarget_ <= 6.0f);
        updateLayout();
    }
}

// ---------------------------------------------------------------------------
// Timer

void App::onTimer() {
    const uint64_t now = GetTickCount64();
    animTime_ = static_cast<double>(now - animStartMs_) / 1000.0;

    bool expired = false;
    if (toastUntil_ && now >= toastUntil_) {
        toast_.clear();
        toastUntil_ = 0;
        expired = true;
    }
    if (noticeUntil_ && now >= noticeUntil_) {
        notice_.clear();
        noticeError_ = false;
        noticeUntil_ = 0;
        expired = true;
    }
    if (clearConfirmUntil_ && now >= clearConfirmUntil_) {
        clearConfirmUntil_ = 0;
        expired = true;
    }
    if (expired) InvalidateRect(hwnd_, nullptr, FALSE);

    // Caret blink (only while editing is possible and the window is focused).
    if (canEdit() && GetFocus() == hwnd_ && !hasSelection() && !layoutText_.empty()) {
        const bool phase = ((now - caretBlinkResetMs_) % 1060) < 580;
        if (phase != caretBlinkPhase_) {
            caretBlinkPhase_ = phase;
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }

    bool anyWave = false;
    for (float v : wave_) {
        if (v > 0.004f) {
            anyWave = true;
            break;
        }
    }
    if (state_ == UiState::Recording) {
        float lvl = 0.0f;
        if (recorderA_ && recorderA_->monitor()) lvl = recorderA_->monitor()->level.load(std::memory_order_relaxed);
        if (recorderB_ && recorderB_->monitor()) {
            lvl = std::max(lvl, recorderB_->monitor()->level.load(std::memory_order_relaxed));
        }
        const float v = std::clamp(std::pow(std::max(0.0f, lvl), 0.68f) * 1.10f, 0.0f, 1.0f);
        for (size_t i = 0; i + 1 < kWaveBars; ++i) wave_[i] = wave_[i + 1];
        wave_[kWaveBars - 1] = v;
        anyWave = true;
    } else if (anyWave) {
        for (size_t i = 0; i + 1 < kWaveBars; ++i) wave_[i] = wave_[i + 1];
        wave_[kWaveBars - 1] = 0.0f;
    }

    bool scrollAnimating = false;
    if (std::fabs(scrollTarget_ - scrollCurrent_) > 0.25f) {
        scrollCurrent_ += (scrollTarget_ - scrollCurrent_) * 0.30f;
        if (std::fabs(scrollTarget_ - scrollCurrent_) < 0.4f) scrollCurrent_ = scrollTarget_;
        scrollAnimating = true;
    } else if (scrollCurrent_ != scrollTarget_) {
        scrollCurrent_ = scrollTarget_;
    }

    tickDictationOverlay(now);

    const bool animating = state_ == UiState::LoadingModel || state_ == UiState::Recording || state_ == UiState::Stopping ||
                           state_ == UiState::Importing || dictationActive_ || dictationStopping_ ||
                           popup_ != PopupKind::None || scrollAnimating || anyWave || toastUntil_ != 0 ||
                           noticeUntil_ != 0 || selecting_ || scrollbarDrag_ || clearConfirmUntil_ != 0;
    if (animating) InvalidateRect(hwnd_, nullptr, FALSE);
}

// ---------------------------------------------------------------------------
// Input: hover and clicks

void App::updateHover(float x, float y) {
    mouseX_ = x;
    mouseY_ = y;
    updateLayout();

    if (hotkeysOpen_) {
        hover_ = Hit::None;
        langHover_ = -1;
        devHover_ = -1;
        return;
    }
    if (popup_ == PopupKind::Language) {
        hover_ = Hit::None;
        langHover_ = langItemAt(x, y);
        return;
    }
    if (popup_ == PopupKind::Device) {
        hover_ = Hit::None;
        devHover_ = devItemAt(x, y);
        return;
    }
    langHover_ = -1;

    Hit h = Hit::None;
    if (pointIn(rcSettings_, x, y)) h = Hit::Settings;
    else if (pointIn(rcClose_, x, y)) h = Hit::Close;
    else if (pointIn(rcMax_, x, y)) h = Hit::Max;
    else if (pointIn(rcMin_, x, y)) h = Hit::Min;
    else if (!controlsLocked()) {
        if (pointIn(rcSrcMic_, x, y)) h = Hit::SrcMic;
        else if (pointIn(rcSrcDialog_, x, y)) h = Hit::SrcDialog;
        else if (pointIn(rcSrcSys_, x, y)) h = Hit::SrcSys;
        else if (pointIn(rcDevice_, x, y)) h = Hit::Device;
        else if (pointIn(rcLang_, x, y)) h = Hit::Lang;
    }

    if (h == Hit::None) {
        const LanguageEntry& entry = languages_[currentLangIndex_];
        const bool modelReady = loadedModel_ && loadedFile_ == requestedFile_ && entry.modelFile == requestedFile_ &&
                                loadedError_.empty();
        const bool dictationBusy = dictationActive_ || dictationStopping_;
        const bool startEnabled = (state_ == UiState::Recording) || (state_ == UiState::Idle && modelReady && !dictationBusy);
        const bool hasText = !layoutText_.empty();
        const bool saveAudioEnabled = hasRecordedAudio() && state_ != UiState::Recording && state_ != UiState::Stopping;
        const bool importEnabled = (state_ == UiState::Importing) || (state_ == UiState::Idle && modelReady && !dictationBusy);
        const bool canClear = canEdit() && !text_.empty();
        const bool canUndo = canEdit() && !undoStack_.empty();
        const bool canRedo = canEdit() && !redoStack_.empty();
        if (startEnabled && pointIn(rcStart_, x, y)) h = Hit::Start;
        else if (canUndo && pointIn(rcUndo_, x, y)) h = Hit::Undo;
        else if (canRedo && pointIn(rcRedo_, x, y)) h = Hit::Redo;
        else if (hasText && pointIn(rcCopy_, x, y)) h = Hit::Copy;
        else if (hasText && pointIn(rcSave_, x, y)) h = Hit::Save;
        else if (saveAudioEnabled && pointIn(rcSaveAudio_, x, y)) h = Hit::SaveAudio;
        else if (importEnabled && pointIn(rcImport_, x, y)) h = Hit::Import;
        else if (canClear && pointIn(rcClear_, x, y)) h = Hit::Clear;
        else if (rcScrollDown_.right > rcScrollDown_.left && pointIn(rcScrollDown_, x, y)) h = Hit::ScrollDown;
    }
    hover_ = h;
}

void App::performClick(Hit hit) {
    if (hit != Hit::Clear) clearConfirmUntil_ = 0;
    switch (hit) {
        case Hit::Min: ShowWindow(hwnd_, SW_MINIMIZE); break;
        case Hit::Max: toggleMaximize(); break;
        case Hit::Close: PostMessageW(hwnd_, WM_CLOSE, 0, 0); break;
        case Hit::Settings: openHotkeysPanel(); break;
        case Hit::SrcMic: selectSource(SourceMode::Microphone); break;
        case Hit::SrcDialog: selectSource(SourceMode::Dialogue); break;
        case Hit::SrcSys: selectSource(SourceMode::System); break;
        case Hit::Device: openDevicePopup(); break;
        case Hit::Lang: openLanguagePopup(); break;
        case Hit::Start: toggleRecording(); break;
        case Hit::Undo: undo(); break;
        case Hit::Redo: redo(); break;
        case Hit::Copy: copyTranscript(); break;
        case Hit::Save: saveTranscript(); break;
        case Hit::SaveAudio: saveAudio(); break;
        case Hit::Import:
            if (state_ == UiState::Importing) cancelImport();
            else startImportDialog();
            break;
        case Hit::Clear: clearTranscript(); break;
        case Hit::ScrollDown:
            autoScroll_ = true;
            scrollTarget_ = maxScroll_;
            invalidate();
            break;
        default: break;
    }
}

void App::onMouseMove(float x, float y) {
    const Hit oldHover = hover_;
    const int oldLangHover = langHover_;
    const int oldDevHover = devHover_;
    const float oldX = mouseX_;
    const float oldY = mouseY_;
    updateHover(x, y);

    if (hotkeysOpen_) {
        if (oldX != x || oldY != y) invalidate();
        return;
    }

    if (selecting_) {
        size_t pos = 0;
        hitTestTranscript(x, y, pos);
        if (pos != selFocus_) {
            selFocus_ = pos;
            invalidate();
        }
        return;
    }
    if (scrollbarDrag_) {
        const float trackTop = rcScrollTrack_.top;
        const float trackH = rcScrollTrack_.bottom - rcScrollTrack_.top;
        const float thumbH = rcScrollThumb_.bottom - rcScrollThumb_.top;
        const float avail = std::max(1.0f, trackH - thumbH);
        if (maxScroll_ > 0.5f) {
            const float t = std::clamp((y - trackTop - scrollbarGrabOffset_) / avail, 0.0f, 1.0f);
            scrollTarget_ = scrollCurrent_ = t * maxScroll_;
            autoScroll_ = (maxScroll_ - scrollTarget_ <= 6.0f);
        }
        invalidate();
        return;
    }
    if (oldHover != hover_ || oldLangHover != langHover_ || oldDevHover != devHover_) invalidate();
}

void App::onMouseLeave() {
    bool changed = false;
    if (popup_ == PopupKind::Language) {
        if (langHover_ != -1) {
            langHover_ = -1;
            changed = true;
        }
    } else if (popup_ == PopupKind::Device) {
        // Keep devHover_ as the keyboard selection when the mouse leaves the popup.
    } else if (!selecting_ && !scrollbarDrag_) {
        if (hover_ != Hit::None) {
            hover_ = Hit::None;
            changed = true;
        }
    }
    if (changed) invalidate();
}

void App::onLButtonDown(float x, float y, bool doubleClick) {
    updateHover(x, y);

    if (hotkeysOpen_) {
        if (!pointIn(rcHotkeysPanel_, x, y)) return;  // modal: ignore clicks outside the panel
        if (pointIn(rcHotkeysReset_, x, y)) {
            resetPendingHotkeysToDefaults();
            return;
        }
        if (pointIn(rcHotkeysCancel_, x, y)) {
            closeHotkeysPanel(true);
            return;
        }
        if (hotkeyEditingRow_ >= 0) {
            if (pointIn(rcHotkeysSave_, x, y)) {
                hotkeyPanelError_ = L"Press a key combination or Esc to cancel capture first.";
                invalidate();
                return;
            }
            for (int i = 0; i < kHotkeyCount; ++i) {
                if (pointIn(rcHotkeyButtons_[i], x, y)) {
                    hotkeyEditingRow_ = (hotkeyEditingRow_ == i) ? -1 : i;
                    hotkeyPanelError_.clear();
                    invalidate();
                    return;
                }
            }
            return;
        }
        if (pointIn(rcHotkeysSave_, x, y)) {
            saveHotkeysFromPanel();
            return;
        }
        for (int i = 0; i < kHotkeyCount; ++i) {
            if (pointIn(rcHotkeyButtons_[i], x, y)) {
                hotkeyEditingRow_ = i;
                hotkeyPanelError_.clear();
                invalidate();
                return;
            }
        }
        return;
    }

    if (!pointIn(rcClear_, x, y)) clearConfirmUntil_ = 0;

    if (popup_ == PopupKind::Language) {
        if (!langQuery_.empty() && pointIn(rcLangClear_, x, y)) {
            langQuery_.clear();
            applyLanguageFilter();
            updateLayout();
            invalidate();
            return;
        }
        if (pointIn(rcLangPopup_, x, y)) {
            const int item = langItemAt(x, y);
            if (item >= 0) {
                selectLanguageByFilteredIndex(item);
                return;
            }
            if (pointIn(D2D1::RectF(rcLangTrack_.left - 6, rcLangTrack_.top, rcLangTrack_.right + 6, rcLangTrack_.bottom), x, y)) {
                const float listH = rcLangList_.bottom - rcLangList_.top;
                const float contentH = static_cast<float>(langFiltered_.size()) * 48.0f;
                const float maxScroll = std::max(0.0f, contentH - listH);
                if (maxScroll > 0.5f) {
                    const float th = rcLangThumb_.bottom - rcLangThumb_.top;
                    const float avail = std::max(1.0f, (rcLangTrack_.bottom - rcLangTrack_.top) - th);
                    const float rel = std::clamp((y - rcLangTrack_.top - th * 0.5f) / avail, 0.0f, 1.0f);
                    langScroll_ = rel * maxScroll;
                    updateLayout();
                    invalidate();
                }
            }
            return;
        }
        closePopups();
        updateHover(x, y);
        invalidate();
        return;
    }

    if (popup_ == PopupKind::Device) {
        if (pointIn(rcDevPopup_, x, y)) {
            const int item = devItemAt(x, y);
            if (item >= 0) {
                selectDeviceByIndex(item);
                return;
            }
            if (pointIn(D2D1::RectF(rcDevTrack_.left - 6, rcDevTrack_.top, rcDevTrack_.right + 6, rcDevTrack_.bottom), x, y)) {
                const float listH = rcDevList_.bottom - rcDevList_.top;
                const float contentH = static_cast<float>(devEntries_.size()) * 46.0f;
                const float maxScroll = std::max(0.0f, contentH - listH);
                if (maxScroll > 0.5f) {
                    const float th = rcDevThumb_.bottom - rcDevThumb_.top;
                    const float avail = std::max(1.0f, (rcDevTrack_.bottom - rcDevTrack_.top) - th);
                    const float rel = std::clamp((y - rcDevTrack_.top - th * 0.5f) / avail, 0.0f, 1.0f);
                    devScroll_ = rel * maxScroll;
                    updateLayout();
                    invalidate();
                }
            }
            return;
        }
        closePopups();
        updateHover(x, y);
        invalidate();
        return;
    }

    if (pointIn(rcSettings_, x, y)) {
        pressed_ = Hit::Settings;
        invalidate();
        return;
    }
    if (pointIn(rcClose_, x, y)) {
        pressed_ = Hit::Close;
        invalidate();
        return;
    }
    if (pointIn(rcMax_, x, y)) {
        pressed_ = Hit::Max;
        invalidate();
        return;
    }
    if (pointIn(rcMin_, x, y)) {
        pressed_ = Hit::Min;
        invalidate();
        return;
    }

    if (y < rcTitle_.bottom) {
        if (doubleClick) {
            toggleMaximize();
        } else {
            ReleaseCapture();
            SendMessageW(hwnd_, WM_NCLBUTTONDOWN, HTCAPTION, 0);
        }
        return;
    }

    if (hover_ == Hit::Start || hover_ == Hit::Undo || hover_ == Hit::Redo || hover_ == Hit::Copy || hover_ == Hit::Save ||
        hover_ == Hit::SaveAudio || hover_ == Hit::Import || hover_ == Hit::Clear || hover_ == Hit::SrcMic ||
        hover_ == Hit::SrcDialog || hover_ == Hit::SrcSys || hover_ == Hit::Device || hover_ == Hit::Lang ||
        hover_ == Hit::ScrollDown) {
        pressed_ = hover_;
        invalidate();
        return;
    }

    if (maxScroll_ > 0.5f && rcScrollThumb_.bottom > rcScrollThumb_.top) {
        const D2D1_RECT_F trackHit = D2D1::RectF(rcScrollTrack_.left - 7, rcScrollTrack_.top, rcScrollTrack_.right + 7,
                                                 rcScrollTrack_.bottom);
        if (pointIn(rcScrollThumb_, x, y) || pointIn(trackHit, x, y)) {
            const float trackH = rcScrollTrack_.bottom - rcScrollTrack_.top;
            const float thumbH = rcScrollThumb_.bottom - rcScrollThumb_.top;
            const float avail = std::max(1.0f, trackH - thumbH);
            if (pointIn(rcScrollThumb_, x, y)) {
                scrollbarGrabOffset_ = y - rcScrollThumb_.top;
            } else {
                scrollbarGrabOffset_ = thumbH * 0.5f;
                const float t = std::clamp((y - rcScrollTrack_.top - scrollbarGrabOffset_) / avail, 0.0f, 1.0f);
                scrollTarget_ = scrollCurrent_ = t * maxScroll_;
                autoScroll_ = (maxScroll_ - scrollTarget_ <= 6.0f);
            }
            scrollbarDrag_ = true;
            SetCapture(hwnd_);
            invalidate();
            return;
        }
    }

    if (pointIn(rcTextArea_, x, y)) {
        if (!layout_ || layoutText_.empty()) {
            if (canEdit()) {
                selAnchor_ = selFocus_ = 0;
                resetCaretBlink();
                invalidate();
            }
            return;
        }
        size_t pos = 0;
        hitTestTranscript(x, y, pos);
        const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if (doubleClick) {
            auto isWordChar = [](wchar_t c) { return c != L'\n' && c != L'\r' && c != L'\t' && c != L' ' && c != 0x00A0; };
            size_t a = pos, b = pos;
            while (a > 0 && isWordChar(layoutText_[a - 1])) --a;
            while (b < layoutText_.size() && isWordChar(layoutText_[b])) ++b;
            if (a == b) {
                selAnchor_ = selFocus_ = pos;
            } else {
                selAnchor_ = a;
                selFocus_ = b;
            }
            selecting_ = false;
            resetCaretBlink();
        } else if (shift && canEdit()) {
            selFocus_ = pos;
            selecting_ = false;
            resetCaretBlink();
        } else {
            selAnchor_ = selFocus_ = pos;
            selecting_ = true;
            resetCaretBlink();
            SetCapture(hwnd_);
        }
        invalidate();
        return;
    }
}

void App::onLButtonUp(float x, float y) {
    if (selecting_) {
        selecting_ = false;
        if (GetCapture() == hwnd_) ReleaseCapture();
        resetCaretBlink();
        invalidate();
        return;
    }
    if (scrollbarDrag_) {
        scrollbarDrag_ = false;
        if (GetCapture() == hwnd_) ReleaseCapture();
        invalidate();
        return;
    }
    if (pressed_ != Hit::None) {
        const Hit p = pressed_;
        pressed_ = Hit::None;
        updateHover(x, y);
        if (hover_ == p) performClick(p);
        else invalidate();
    }
}

void App::onMouseWheel(float x, float y, int wheelDelta) {
    if (hotkeysOpen_) return;
    const float notches = static_cast<float>(wheelDelta) / static_cast<float>(WHEEL_DELTA);
    if (popup_ == PopupKind::Language) {
        const float listH = rcLangList_.bottom - rcLangList_.top;
        const float contentH = static_cast<float>(langFiltered_.size()) * 48.0f;
        const float maxScroll = std::max(0.0f, contentH - listH);
        langScroll_ = std::clamp(langScroll_ - notches * 144.0f, 0.0f, maxScroll);
        updateLayout();
        langHover_ = langItemAt(x, y);
        invalidate();
        return;
    }
    if (popup_ == PopupKind::Device) {
        const float listH = rcDevList_.bottom - rcDevList_.top;
        const float contentH = static_cast<float>(devEntries_.size()) * 46.0f;
        const float maxScroll = std::max(0.0f, contentH - listH);
        devScroll_ = std::clamp(devScroll_ - notches * 138.0f, 0.0f, maxScroll);
        updateLayout();
        invalidate();
        return;
    }
    if (maxScroll_ > 0.5f && (pointIn(rcPanel_, x, y) || pointIn(rcTextArea_, x, y))) {
        scrollTarget_ = std::clamp(scrollTarget_ - notches * 96.0f, 0.0f, maxScroll_);
        autoScroll_ = (maxScroll_ - scrollTarget_ <= 6.0f);
        invalidate();
    }
}

void App::hitTestTranscript(float x, float y, size_t& pos) const {
    pos = 0;
    if (!layout_ || layoutText_.empty()) return;
    const float relX = x - rcTextArea_.left;
    const float relY = y - rcTextArea_.top + scrollCurrent_;
    if (relY <= 0.0f) {
        pos = 0;
        return;
    }
    if (relY >= layoutHeight_) {
        pos = layoutText_.size();
        return;
    }
    const float clampedX = std::clamp(relX, 0.0f, std::max(0.0f, rcTextArea_.right - rcTextArea_.left));
    BOOL trailing = FALSE, inside = FALSE;
    DWRITE_HIT_TEST_METRICS metrics{};
    if (SUCCEEDED(layout_->HitTestPoint(clampedX, relY, &trailing, &inside, &metrics))) {
        size_t p = metrics.textPosition + (trailing ? metrics.length : 0);
        pos = std::min(p, layoutText_.size());
    }
}

// ---------------------------------------------------------------------------
// Input: keyboard and text

std::wstring App::readClipboardText() const {
    std::wstring out;
    if (!OpenClipboard(hwnd_)) return out;
    HANDLE data = GetClipboardData(CF_UNICODETEXT);
    if (data) {
        const wchar_t* ptr = static_cast<const wchar_t*>(GlobalLock(data));
        if (ptr) {
            out = ptr;
            GlobalUnlock(data);
        }
    }
    CloseClipboard();
    return out;
}

void App::onKeyDown(WPARAM key) {
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;

    if (hotkeysOpen_) {
        if (hotkeyEditingRow_ >= 0) {
            if (key == VK_ESCAPE) {
                hotkeyEditingRow_ = -1;
                hotkeyPanelError_.clear();
                invalidate();
                return;
            }
            if (!isModifierKey(static_cast<UINT>(key))) captureHotkeyKey(static_cast<UINT>(key));
            return;
        }
        if (key == VK_ESCAPE) closeHotkeysPanel(true);
        else if (key == VK_RETURN) saveHotkeysFromPanel();
        return;
    }

    if (popup_ == PopupKind::Language) {
        if (key == VK_ESCAPE) {
            closePopups();
            updateHover(mouseX_, mouseY_);
            invalidate();
            return;
        }
        if (key == VK_UP || key == VK_DOWN) {
            if (!langFiltered_.empty()) {
                const int count = static_cast<int>(langFiltered_.size());
                langSel_ = std::clamp((langSel_ < 0 ? 0 : langSel_) + (key == VK_DOWN ? 1 : -1), 0, count - 1);
                langHover_ = -1;
                ensureLanguageSelectionVisible();
                updateLayout();
                invalidate();
            }
            return;
        }
        if (key == VK_RETURN) {
            if (langSel_ >= 0) selectLanguageByFilteredIndex(langSel_);
            return;
        }
        if (key == VK_BACK) {
            if (ctrl) langQuery_.clear();
            else if (!langQuery_.empty()) langQuery_.pop_back();
            applyLanguageFilter();
            updateLayout();
            invalidate();
            return;
        }
        if (key == 'V' && ctrl) {
            std::wstring clip = readClipboardText();
            for (wchar_t c : clip) {
                if (langQuery_.size() >= 48) break;
                if (c != L'\r' && c != L'\n' && c != L'\t') langQuery_.push_back(c);
            }
            applyLanguageFilter();
            updateLayout();
            invalidate();
            return;
        }
        return;
    }

    if (popup_ == PopupKind::Device) {
        const int count = static_cast<int>(devEntries_.size());
        if (key == VK_ESCAPE) {
            closePopups();
            updateHover(mouseX_, mouseY_);
            invalidate();
            return;
        }
        if (count > 0 && (key == VK_UP || key == VK_DOWN)) {
            devHover_ = std::clamp((devHover_ < 0 ? 0 : devHover_) + (key == VK_DOWN ? 1 : -1), 0, count - 1);
            updateLayout();
            const float listH = rcDevList_.bottom - rcDevList_.top;
            const float itemH = 46.0f;
            const float total = static_cast<float>(count) * itemH;
            const float maxScroll = std::max(0.0f, total - listH);
            const float top = static_cast<float>(devHover_) * itemH;
            if (top < devScroll_) devScroll_ = top;
            if (top + itemH > devScroll_ + listH) devScroll_ = top + itemH - listH;
            devScroll_ = std::clamp(devScroll_, 0.0f, maxScroll);
            updateLayout();
            invalidate();
            return;
        }
        if (key == VK_RETURN) {
            if (devHover_ >= 0) selectDeviceByIndex(devHover_);
            return;
        }
        return;
    }

    if (handleCommandHotkey(static_cast<UINT>(key))) return;
    if (ctrl && key == 'C') {
        if (!layoutText_.empty()) copyTranscript();
        return;
    }

    if (canEdit()) {
        if (ctrl && key == 'A') {
            selAnchor_ = 0;
            selFocus_ = text_.size();
            resetCaretBlink();
            updateLayout();
            invalidate();
            return;
        }
        if (ctrl && key == 'Z') {
            if (shift) redo();
            else undo();
            return;
        }
        if (ctrl && key == 'Y') {
            redo();
            return;
        }
        if (ctrl && key == 'X') {
            cutSelection();
            return;
        }
        if (ctrl && key == 'V') {
            pasteClipboard();
            return;
        }
        switch (key) {
            case VK_LEFT: moveCaretHorizontal(-1, shift, ctrl); return;
            case VK_RIGHT: moveCaretHorizontal(1, shift, ctrl); return;
            case VK_UP: moveCaretVertical(-1, shift); return;
            case VK_DOWN: moveCaretVertical(1, shift); return;
            case VK_HOME: moveCaretLineEdge(false, shift, ctrl); return;
            case VK_END: moveCaretLineEdge(true, shift, ctrl); return;
            case VK_BACK: deleteSelectionOrChar(true); return;
            case VK_DELETE: deleteSelectionOrChar(false); return;
            case VK_RETURN: insertText(L"\n"); return;
            default: break;
        }
    }

    if (key == VK_ESCAPE) {
        if (hasSelection() || selecting_) {
            if (canEdit()) selAnchor_ = selFocus_;
            else selAnchor_ = selFocus_ = 0;
            selecting_ = false;
            if (GetCapture() == hwnd_) ReleaseCapture();
            resetCaretBlink();
            updateLayout();
            invalidate();
        }
        return;
    }

    if (key == VK_PRIOR || key == VK_NEXT || ((key == VK_HOME || key == VK_END) && !canEdit())) {
        if (maxScroll_ > 0.5f) {
            const float page = (rcTextArea_.bottom - rcTextArea_.top) * 0.85f;
            if (key == VK_PRIOR) scrollTarget_ = std::clamp(scrollTarget_ - page, 0.0f, maxScroll_);
            else if (key == VK_NEXT) scrollTarget_ = std::clamp(scrollTarget_ + page, 0.0f, maxScroll_);
            else if (key == VK_HOME) scrollTarget_ = 0.0f;
            else if (key == VK_END) scrollTarget_ = maxScroll_;
            autoScroll_ = (maxScroll_ - scrollTarget_ <= 6.0f);
            invalidate();
        }
        return;
    }
}

void App::onChar(wchar_t ch) {
    if (hotkeysOpen_) return;
    if (popup_ == PopupKind::Language) {
        if (ch >= 32 && ch != 127 && langQuery_.size() < 48) {
            langQuery_.push_back(ch);
            applyLanguageFilter();
            updateLayout();
            invalidate();
        }
        return;
    }
    if (!canEdit()) return;
    if (ch >= 32 && ch != 127) {
        insertText(std::wstring(1, ch));
    }
}

// ---------------------------------------------------------------------------
// Transcript actions

void App::copyToClipboard(const std::wstring& text) {
    if (!OpenClipboard(hwnd_)) return;
    EmptyClipboard();
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (mem) {
        void* dst = GlobalLock(mem);
        if (dst) {
            memcpy(dst, text.c_str(), bytes);
            GlobalUnlock(mem);
            if (!SetClipboardData(CF_UNICODETEXT, mem)) GlobalFree(mem);
        } else {
            GlobalFree(mem);
        }
    }
    CloseClipboard();
}

void App::copyTranscript() {
    if (layoutText_.empty()) return;
    std::wstring text;
    if (hasSelection()) {
        const size_t a = selectionBegin();
        const size_t b = selectionEnd();
        if (a < layoutText_.size()) text = layoutText_.substr(a, std::min(b, layoutText_.size()) - a);
    } else {
        text = layoutText_;
    }
    text = normalizeNewlines(trimWide(text));
    if (text.empty()) return;
    copyToClipboard(text);
    showToast(L"Copied to clipboard");
}

void App::cutSelection() {
    if (!canEdit() || !hasSelection()) return;
    const size_t a = selectionBegin();
    const size_t b = selectionEnd();
    if (a >= text_.size()) return;
    std::wstring part = normalizeNewlines(trimWide(text_.substr(a, std::min(b, text_.size()) - a)));
    if (part.empty()) return;
    copyToClipboard(part);
    deleteSelectionOrChar(false);
    showToast(L"Cut to clipboard");
}

void App::pasteClipboard() {
    if (!canEdit()) return;
    std::wstring clip = readClipboardText();
    if (clip.empty()) return;
    insertText(clip);
}

void App::saveTranscript() {
    if (layoutText_.empty() || shuttingDown_.load()) return;
    closePopups();
    updateHover(mouseX_, mouseY_);
    saveSettings();

    wchar_t fileBuf[MAX_PATH * 2] = {0};
    std::wstring dir = defaultDocumentsDir();
    std::wstring initial = dir + L"\\" + timestampName(L"transcribe", L"txt");
    if (initial.size() >= std::size(fileBuf)) initial.resize(std::size(fileBuf) - 1);
    wcscpy(fileBuf, initial.c_str());

    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = L"Text file (*.txt)\0*.txt\0All files (*.*)\0*.*\0\0";
    ofn.nFilterIndex = 1;
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(fileBuf));
    ofn.lpstrDefExt = L"txt";
    ofn.lpstrTitle = L"Save transcription";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_EXPLORER | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&ofn)) return;

    std::wstring text = normalizeNewlines(trimWide(layoutText_));
    if (!text.empty() && (text.size() < 2 || text.compare(text.size() - 2, 2, L"\r\n") != 0)) text += L"\r\n";
    std::string utf8 = wideToUtf8(text);
    std::ofstream file(std::filesystem::path(fileBuf), std::ios::binary | std::ios::trunc);
    bool ok = false;
    if (file) {
        static const unsigned char bom[3] = {0xEF, 0xBB, 0xBF};
        file.write(reinterpret_cast<const char*>(bom), 3);
        file.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
        ok = static_cast<bool>(file);
    }
    if (ok) showToast(L"Saved: " + ellipsize(fileNameOf(fileBuf), fmtToast_.get(), 360.0f));
    else showNotice(L"Could not save the file", true, 5000);
    invalidate();
}

void App::saveAudio() {
    if (!hasRecordedAudio() || state_ == UiState::Recording || state_ == UiState::Stopping || shuttingDown_.load()) return;
    closePopups();
    updateHover(mouseX_, mouseY_);
    saveSettings();

    wchar_t fileBuf[MAX_PATH * 2] = {0};
    std::wstring dir = defaultDocumentsDir();
    std::wstring initial = dir + L"\\" + timestampName(L"recording", L"wav");
    if (initial.size() >= std::size(fileBuf)) initial.resize(std::size(fileBuf) - 1);
    wcscpy(fileBuf, initial.c_str());

    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = L"Audio WAV (*.wav)\0*.wav\0All files (*.*)\0*.*\0\0";
    ofn.nFilterIndex = 1;
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(fileBuf));
    ofn.lpstrDefExt = L"wav";
    ofn.lpstrTitle = recordedMode_ == SourceMode::Dialogue
                         ? L"Save dialogue recording (stereo: left — microphone, right — system audio)"
                         : L"Save recording";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_EXPLORER | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&ofn)) return;

    std::vector<int16_t> mic = recordedMic_ ? recordedMic_->snapshot() : std::vector<int16_t>{};
    std::vector<int16_t> sys = recordedSys_ ? recordedSys_->snapshot() : std::vector<int16_t>{};
    std::wstring error;
    bool ok = false;
    if (recordedMode_ == SourceMode::Dialogue) {
        if (mic.empty() && sys.empty()) {
            error = L"No recorded audio";
        } else {
            if (mic.empty()) mic.assign(sys.size(), 0);
            if (sys.empty()) sys.assign(mic.size(), 0);
            ok = writeWavPcm16(fileBuf, mic, &sys, error);
        }
    } else {
        const std::vector<int16_t>& data = recordedMode_ == SourceMode::Microphone ? mic : sys;
        if (data.empty()) error = L"No recorded audio";
        else ok = writeWavPcm16(fileBuf, data, nullptr, error);
    }
    if (ok) showToast(L"Audio saved: " + ellipsize(fileNameOf(fileBuf), fmtToast_.get(), 340.0f));
    else showNotice(error.empty() ? L"Could not save audio" : error, true, 6000);
    invalidate();
}

void App::clearTranscript() {
    if (!canEdit() || text_.empty()) return;
    const uint64_t now = GetTickCount64();
    if (now >= clearConfirmUntil_) {
        clearConfirmUntil_ = now + 3000;
        invalidate();
        return;
    }
    clearConfirmUntil_ = 0;
    pushUndoSnapshot();
    lastEditKind_ = 0;
    text_.clear();
    sessionTranscript_.clear();
    dialogueSession_.clear();
    selAnchor_ = selFocus_ = 0;
    selecting_ = false;
    scrollTarget_ = scrollCurrent_ = 0.0f;
    scrollbarDrag_ = false;
    autoScroll_ = true;
    transcriptDirty_ = true;
    resetCaretBlink();
    showToast(L"Text cleared");
    updateLayout();
    updateHover(mouseX_, mouseY_);
    invalidate();
}

// ---------------------------------------------------------------------------
// Non-realtime audio import

void App::startImportDialog() {
    if (state_ == UiState::Importing) {
        cancelImport();
        return;
    }
    if (state_ != UiState::Idle || dictationActive_ || dictationStopping_) return;
    if (!loadedModel_ || loadedFile_ != requestedFile_ || !loadedError_.empty()) return;
    closePopups();
    updateHover(mouseX_, mouseY_);
    saveSettings();

    wchar_t fileBuf[MAX_PATH * 2] = {0};
    std::wstring dir = defaultDocumentsDir();
    if (dir.size() < std::size(fileBuf)) wcscpy(fileBuf, dir.c_str());

    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = L"Audio files (*.wav;*.mp3;*.m4a;*.aac;*.flac;*.wma)\0*.wav;*.mp3;*.m4a;*.aac;*.flac;*.wma\0"
                      L"WAV (*.wav)\0*.wav\0MP3 (*.mp3)\0*.mp3\0M4A/AAC (*.m4a;*.aac)\0*.m4a;*.aac\0"
                      L"FLAC (*.flac)\0*.flac\0All files (*.*)\0*.*\0\0";
    ofn.nFilterIndex = 1;
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(fileBuf));
    ofn.lpstrTitle = L"Import audio for transcription";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return;
    startImport(fileBuf);
}

void App::startImport(const std::wstring& path) {
    if (state_ != UiState::Idle || shuttingDown_.load() || dictationActive_ || dictationStopping_) return;
    if (!loadedModel_ || loadedFile_ != requestedFile_ || !loadedError_.empty()) return;
    if (currentLangIndex_ < 0 || currentLangIndex_ >= static_cast<int>(languages_.size())) return;
    closePopups();
    notice_.clear();
    noticeUntil_ = 0;
    toast_.clear();
    toastUntil_ = 0;

    const LanguageEntry& entry = languages_[currentLangIndex_];
    const std::string lang = entry.isAuto ? std::string() : entry.code;
    const std::wstring name = fileNameOf(path);
    HWND target = hwnd_;
    ModelsPtr models = loadedModel_;
    const uint32_t beam = beam_;

    importCancel_.store(false);
    importRunning_ = true;
    importName_ = name;
    importProgress_ = -1;
    importStartMs_ = GetTickCount64();
    state_ = UiState::Importing;
    const int gen = ++loadGeneration_;  // invalidate any stale model load results
    (void)gen;

    if (importThread_.joinable()) importThread_.join();

    importThread_ = std::thread([this, target, path, name, models, lang, beam]() {
        auto* result = new ImportResult();
        result->name = name;
        std::vector<float> pcm;
        std::wstring err;
        DecodeStatus st = decodeAudioFile16kMono(path, pcm, err, &importCancel_);
        if (st == DecodeStatus::Canceled) {
            result->canceled = true;
        } else if (st == DecodeStatus::Error) {
            result->error = err.empty() ? L"Could not decode the audio file" : err;
        } else {
            result->duration = static_cast<double>(pcm.size()) / 16000.0;
            if (shuttingDown_.load() || importCancel_.load()) {
                result->canceled = true;
            } else {
                if (!shuttingDown_.load()) PostMessageW(target, WM_APP_IMPORT_PROGRESS, static_cast<WPARAM>(1001), 0);
                int lastPermille = -1;
                std::function<void(float)> onProgress = [this, target, &lastPermille](float p) {
                    const int pm = static_cast<int>(std::lround(std::clamp(p, 0.0f, 1.0f) * 1000.0f));
                    if (pm == lastPermille) return;
                    lastPermille = pm;
                    if (!shuttingDown_.load()) {
                        PostMessageW(target, WM_APP_IMPORT_PROGRESS, static_cast<WPARAM>(pm), 0);
                    }
                };
                OfflineTranscribeResult tr = transcribePcmOffline(models, pcm, lang, beam, &importCancel_, &onProgress);
                result->canceled = tr.canceled;
                result->error = std::move(tr.error);
                result->text = std::move(tr.text);
                result->words = tr.words;
                if (!result->canceled && result->error.empty() && trimWide(result->text).empty()) {
                    result->error = L"No speech was recognized in the file";
                }
            }
        }
        if (shuttingDown_.load()) {
            delete result;
            return;
        }
        if (!PostMessageW(target, WM_APP_IMPORT_DONE, 0, reinterpret_cast<LPARAM>(result))) delete result;
    });
    updateHover(mouseX_, mouseY_);
    invalidate();
}

void App::cancelImport() {
    if (state_ != UiState::Importing) return;
    importCancel_.store(true);
    invalidate();
}

void App::onImportProgress(int progress) {
    if (state_ != UiState::Importing) return;
    importProgress_ = progress;
    invalidate();
}

void App::onImportDone(ImportResult* resultPtr) {
    std::unique_ptr<ImportResult> result(resultPtr);
    if (importThread_.joinable()) importThread_.join();
    importRunning_ = false;
    if (state_ != UiState::Importing) return;
    state_ = UiState::Idle;
    importProgress_ = -1;
    if (!result) {
        invalidate();
        return;
    }
    if (result->canceled) {
        showToast(L"Import cancelled");
        updateHover(mouseX_, mouseY_);
        invalidate();
        return;
    }
    if (!result->error.empty()) {
        showNotice(result->error, true, 7000);
        updateHover(mouseX_, mouseY_);
        invalidate();
        return;
    }
    pushUndoSnapshot();
    lastEditKind_ = 0;
    appendParagraph(text_, result->text);
    elapsedFrozenMs_ = static_cast<uint64_t>(std::llround(std::max(0.0, result->duration) * 1000.0));
    selAnchor_ = selFocus_ = text_.size();
    selecting_ = false;
    autoScroll_ = true;
    transcriptDirty_ = true;
    resetCaretBlink();
    showToast(L"Imported: " + ellipsize(result->name, fmtToast_.get(), 320.0f));
    updateLayout();
    scrollTarget_ = scrollCurrent_ = maxScroll_;
    updateHover(mouseX_, mouseY_);
    invalidate();
}

// ---------------------------------------------------------------------------
// Notices

void App::showNotice(const std::wstring& text, bool error, uint32_t ms) {
    notice_ = text;
    noticeError_ = error;
    noticeUntil_ = GetTickCount64() + ms;
    invalidate();
}

void App::showToast(const std::wstring& text, uint32_t ms) {
    toast_ = text;
    toastUntil_ = GetTickCount64() + ms;
    invalidate();
}
