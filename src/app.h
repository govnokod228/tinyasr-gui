#pragma once

#include "audio_capture.h"
#include "catalog.h"
#include "common.h"
#include "engine.h"
#include "transcript.h"
#include "ui_icons.h"
#include "ui_theme.h"

#include <d2d1.h>
#include <dwrite.h>

#include <array>
#include <atomic>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace tiny;

template <class T>
class ComPtr {
public:
    ComPtr() = default;
    ~ComPtr() { reset(); }
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    ComPtr(ComPtr&& other) noexcept : p_(other.p_) { other.p_ = nullptr; }
    ComPtr& operator=(ComPtr&& other) noexcept {
        if (this != &other) {
            reset();
            p_ = other.p_;
            other.p_ = nullptr;
        }
        return *this;
    }
    T* get() const { return p_; }
    T* operator->() const { return p_; }
    explicit operator bool() const { return p_ != nullptr; }
    T** put() {
        reset();
        return &p_;
    }
    void reset() {
        if (p_) {
            p_->Release();
            p_ = nullptr;
        }
    }
    T* detach() {
        T* t = p_;
        p_ = nullptr;
        return t;
    }

private:
    T* p_ = nullptr;
};

// A tiny COM object used as DirectWrite drawing effect to pick a text color per range.
class TextColorEffect : public IUnknown {
public:
    D2D1_COLOR_F color{};
    explicit TextColorEffect(D2D1_COLOR_F c) : color(c) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** ppv) override {
        if (ppv) *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
};

class App {
public:
    explicit App(HINSTANCE instance);
    ~App();

    bool create(int showCommand);
    int run();

private:
    friend class TranscriptRenderer;

    enum class UiState { LoadingModel, Idle, Recording, Stopping, Importing };
    enum class OverlayMode { Hidden, Listening, Transcribing, Inserted, Error };
    enum class PopupKind { None, Language, Device };
    enum class Hit {
        None, Min, Max, Close, Settings, SrcMic, SrcSys, SrcDialog, Device, Lang, Start, Copy, Save, SaveAudio, Import,
        Clear, ScrollDown, Undo, Redo
    };

    struct EditSnapshot {
        std::wstring text;
        size_t anchor = 0;
        size_t focus = 0;
    };

    struct ImportResult {
        bool canceled = false;
        std::wstring text;
        std::wstring error;
        std::wstring name;
        size_t words = 0;
        double duration = 0.0;
    };

    struct TaggedEvents {
        int channel = 0;
        std::vector<AsrEvent> events;
    };

    struct HotkeyCombo {
        UINT modifiers = 0;  // MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_WIN
        UINT vk = 0;         // 0 = not assigned
        bool operator==(const HotkeyCombo& o) const { return modifiers == o.modifiers && vk == o.vk; }
        bool operator!=(const HotkeyCombo& o) const { return !(*this == o); }
    };

    enum HotkeyAction {
        HotkeyDictation = 0,
        HotkeyRecord = 1,
        HotkeySaveText = 2,
        HotkeySaveAudio = 3,
        HotkeyImportAudio = 4,
        kHotkeyCount = 5
    };
    static constexpr float kHotkeysPanelW = 600.0f;
    static constexpr float kHotkeysPanelH = 474.0f;

    struct DevicePopupItem {
        int group = 0;      // 0 = microphone, 1 = system audio
        int index = -1;     // -1 = default device, otherwise index in devices_[group]
        std::wstring title;
        std::wstring sub;
        bool selected = false;
        bool firstOfGroup = false;
    };

    static constexpr UINT WM_APP_ASR_EVENTS = WM_APP + 1;
    static constexpr UINT WM_APP_RECORDING_DONE = WM_APP + 2;
    static constexpr UINT WM_APP_MODEL_LOADED = WM_APP + 3;
    static constexpr UINT WM_APP_IMPORT_PROGRESS = WM_APP + 4;
    static constexpr UINT WM_APP_IMPORT_DONE = WM_APP + 5;
    static constexpr UINT WM_APP_DICTATION_EVENTS = WM_APP + 6;
    static constexpr UINT WM_APP_DICTATION_DONE = WM_APP + 7;
    static constexpr UINT_PTR TIMER_ANIM = 1;
    static constexpr int HOTKEY_DICTATE = 1;
    static constexpr size_t kWaveBars = 48;

    // --- window & graphics -------------------------------------------------
    HINSTANCE instance_ = nullptr;
    HWND hwnd_ = nullptr;
    UINT dpi_ = 96;
    float scale_ = 1.0f;
    float width_ = 1040.0f;
    float height_ = 720.0f;
    bool mouseTracking_ = false;
    std::atomic<bool> shuttingDown_{false};
    bool windowMaximized_ = false;
    RECT savedWindowRect_{};
    bool hasSavedWindowRect_ = false;

    ComPtr<ID2D1Factory> d2d_;
    ComPtr<IDWriteFactory> dwrite_;
    ComPtr<ID2D1HwndRenderTarget> rt_;
    ComPtr<ID2D1SolidColorBrush> brush_;
    ComPtr<ID2D1StrokeStyle> roundStroke_;

    ComPtr<IDWriteTextFormat> fmtBrand_;
    ComPtr<IDWriteTextFormat> fmtSubtitle_;
    ComPtr<IDWriteTextFormat> fmtUi_;
    ComPtr<IDWriteTextFormat> fmtUiMedium_;
    ComPtr<IDWriteTextFormat> fmtSmall_;
    ComPtr<IDWriteTextFormat> fmtSmallMedium_;
    ComPtr<IDWriteTextFormat> fmtCaps_;
    ComPtr<IDWriteTextFormat> fmtButton_;
    ComPtr<IDWriteTextFormat> fmtButtonSmall_;
    ComPtr<IDWriteTextFormat> fmtLang_;
    ComPtr<IDWriteTextFormat> fmtSearch_;
    ComPtr<IDWriteTextFormat> fmtTranscript_;
    ComPtr<IDWriteTextFormat> fmtEmptyTitle_;
    ComPtr<IDWriteTextFormat> fmtEmptyText_;
    ComPtr<IDWriteTextFormat> fmtToast_;
    ComPtr<IDWriteTextFormat> fmtPopupItem_;
    ComPtr<IDWriteTextFormat> fmtPopupSub_;
    ComPtr<IDWriteTextFormat> fmtPopupCaps_;
    ComPtr<IDWriteTextFormat> fmtBadge_;
    ComPtr<IDWriteTextFormat> fmtStats_;
    ComPtr<IDWriteTextFormat> fmtStatus_;

    std::unique_ptr<TextColorEffect> effectCommitted_;
    std::unique_ptr<TextColorEffect> effectLabelMic_;
    std::unique_ptr<TextColorEffect> effectLabelSys_;
    std::unique_ptr<TextColorEffect> effectOpen_;
    std::unique_ptr<TextColorEffect> effectTail_;

    // --- layout rectangles (DIPs) -----------------------------------------
    D2D1_RECT_F rcTitle_{};
    D2D1_RECT_F rcSettings_{};
    D2D1_RECT_F rcMin_{};
    D2D1_RECT_F rcMax_{};
    D2D1_RECT_F rcClose_{};
    D2D1_RECT_F rcSrcBox_{};
    D2D1_RECT_F rcSrcMic_{};
    D2D1_RECT_F rcSrcDialog_{};
    D2D1_RECT_F rcSrcSys_{};
    D2D1_RECT_F rcDevice_{};
    D2D1_RECT_F rcLang_{};
    D2D1_RECT_F rcPanel_{};
    D2D1_RECT_F rcTextArea_{};
    D2D1_RECT_F rcScrollTrack_{};
    D2D1_RECT_F rcScrollThumb_{};
    D2D1_RECT_F rcScrollDown_{};
    D2D1_RECT_F rcUndo_{};
    D2D1_RECT_F rcRedo_{};
    D2D1_RECT_F rcStart_{};
    D2D1_RECT_F rcCopy_{};
    D2D1_RECT_F rcSave_{};
    D2D1_RECT_F rcSaveAudio_{};
    D2D1_RECT_F rcImport_{};
    D2D1_RECT_F rcClear_{};
    D2D1_RECT_F rcWave_{};
    D2D1_RECT_F rcStatus_{};

    // Popups
    D2D1_RECT_F rcLangPopup_{};
    D2D1_RECT_F rcLangSearch_{};
    D2D1_RECT_F rcLangList_{};
    D2D1_RECT_F rcLangTrack_{};
    D2D1_RECT_F rcLangThumb_{};
    D2D1_RECT_F rcLangClear_{};
    D2D1_RECT_F rcDevPopup_{};
    D2D1_RECT_F rcDevList_{};
    D2D1_RECT_F rcDevTrack_{};
    D2D1_RECT_F rcDevThumb_{};

    // Hotkeys settings panel (modal, centred).
    D2D1_RECT_F rcHotkeysPanel_{};
    D2D1_RECT_F rcHotkeyRows_[5]{};
    D2D1_RECT_F rcHotkeyButtons_[5]{};
    D2D1_RECT_F rcHotkeysReset_{};
    D2D1_RECT_F rcHotkeysCancel_{};
    D2D1_RECT_F rcHotkeysSave_{};

    // --- interaction state -------------------------------------------------
    Hit hover_ = Hit::None;
    Hit pressed_ = Hit::None;
    float mouseX_ = 0.0f;
    float mouseY_ = 0.0f;
    std::wstring tooltip_;

    // --- domain state ------------------------------------------------------
    UiState state_ = UiState::LoadingModel;
    std::wstring modelsDir_;
    std::vector<LanguageEntry> languages_;
    int currentLangIndex_ = 0;
    SourceMode source_ = SourceMode::Microphone;
    std::vector<AudioDeviceInfo> devices_[2];
    std::wstring selectedDeviceId_[2];
    uint32_t threads_ = 0;
    uint32_t beam_ = 4;

    // Model loading
    ModelsPtr loadedModel_;
    std::wstring loadedFile_;
    std::wstring loadedError_;
    std::wstring requestedFile_;
    std::wstring loadingFile_;
    std::wstring failedFile_;
    std::thread loaderThread_;
    bool loaderRunning_ = false;
    uint64_t loadGeneration_ = 0;

    // Recording
    std::shared_ptr<LiveRecorder> recorderA_;  // microphone / single source
    std::shared_ptr<LiveRecorder> recorderB_;  // system audio (dialogue only)
    int pendingDone_ = 0;
    std::wstring recordingError_;
    uint64_t recordStartMs_ = 0;
    uint64_t elapsedFrozenMs_ = 0;
    std::wstring activeLanguage_;

    // Recorded audio tracks of the last live recording (16 kHz PCM16).
    std::shared_ptr<RecordedAudio> recordedMic_;
    std::shared_ptr<RecordedAudio> recordedSys_;
    SourceMode recordedMode_ = SourceMode::Microphone;

    // Transcript text
    std::wstring text_;                 // canonical editable text (base + finished sessions)
    Transcript sessionTranscript_;      // live single-source session
    DialogueSession dialogueSession_;   // live two-speaker session
    ComPtr<IDWriteTextLayout> layout_;
    std::wstring layoutText_;           // text currently shown (text_ or live display)
    std::vector<TextStyleRange> layoutStyles_;
    bool transcriptDirty_ = true;
    float layoutWidth_ = -1.0f;
    float layoutHeight_ = 0.0f;
    size_t layoutCommittedLen_ = 0;

    // Selection / caret / scrolling
    size_t selAnchor_ = 0;
    size_t selFocus_ = 0;   // active end = caret position
    bool selecting_ = false;
    bool scrollbarDrag_ = false;
    float scrollbarGrabOffset_ = 0.0f;
    float scrollCurrent_ = 0.0f;
    float scrollTarget_ = 0.0f;
    float maxScroll_ = 0.0f;
    bool autoScroll_ = true;
    uint64_t caretBlinkResetMs_ = 0;
    bool caretBlinkPhase_ = true;

    // Undo / redo
    std::vector<EditSnapshot> undoStack_;
    std::vector<EditSnapshot> redoStack_;
    int lastEditKind_ = 0;   // 1 = typing, 2 = backspace, 3 = delete
    uint64_t lastEditMs_ = 0;

    // Non-realtime audio import
    std::thread importThread_;
    std::atomic<bool> importCancel_{false};
    bool importRunning_ = false;
    std::wstring importName_;
    int importProgress_ = -1;  // -1 decoding, 0..1000 transcribing
    uint64_t importStartMs_ = 0;

    // Rebindable hotkeys and the hotkeys settings panel.
    HotkeyCombo hotkeys_[kHotkeyCount]{};
    HotkeyCombo pendingHotkeys_[kHotkeyCount]{};
    bool hotkeysOpen_ = false;
    bool hotkeySuspended_ = false;  // global hotkey temporarily unregistered while the panel is open
    int hotkeyEditingRow_ = -1;
    std::wstring hotkeyPanelError_;

    // Global voice typing and its always-on-top overlay.
    bool dictationHotkeyRegistered_ = false;
    std::wstring dictationTestWav_;  // optional test fixture from TINYASR_DICTATION_TEST_WAV
    bool dictationActive_ = false;
    bool dictationStopping_ = false;
    bool dictationUseTest_ = false;
    std::shared_ptr<LiveRecorder> dictationRecorder_;
    Transcript dictationTranscript_;
    uint64_t dictationStartMs_ = 0;
    std::thread dictationTestThread_;
    std::atomic<bool> dictationTestStop_{false};
    std::atomic<float> dictationTestLevel_{0.0f};
    HWND overlayHwnd_ = nullptr;
    ComPtr<ID2D1HwndRenderTarget> overlayRt_;
    ComPtr<ID2D1SolidColorBrush> overlayBrush_;
    OverlayMode overlayMode_ = OverlayMode::Hidden;
    std::wstring overlayMain_;
    std::wstring overlaySub_;
    uint64_t overlayHideAt_ = 0;
    std::array<float, 12> overlayWave_{};
    float overlayLevel_ = 0.0f;

    // Popups
    PopupKind popup_ = PopupKind::None;
    std::vector<int> langFiltered_;
    std::wstring langQuery_;
    int langHover_ = -1;
    int langSel_ = 0;
    float langScroll_ = 0.0f;
    std::vector<DevicePopupItem> devEntries_;
    int devHover_ = -1;
    float devScroll_ = 0.0f;

    // Visual feedback
    std::array<float, kWaveBars> wave_{};
    std::wstring notice_;
    bool noticeError_ = false;
    uint64_t noticeUntil_ = 0;
    std::wstring toast_;
    uint64_t toastUntil_ = 0;
    uint64_t clearConfirmUntil_ = 0;
    double animTime_ = 0.0;
    uint64_t animStartMs_ = 0;

    std::wstring settingsPath_;

    // --- window / lifecycle (app.cpp) --------------------------------------
    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT handleMessage(UINT msg, WPARAM wParam, LPARAM lParam);
    bool registerAndCreateWindow(int showCommand);
    bool initGraphics();
    bool createDeviceResources();
    void discardDeviceResources();
    bool createTextFormats();
    void shutdown();
    void onDpiChanged(UINT newDpi, const RECT* suggested);
    void onSize(UINT type, int pxWidth, int pxHeight);
    void toggleMaximize();
    void onTimer();

    // --- input -------------------------------------------------------------
    void onMouseMove(float x, float y);
    void onMouseLeave();
    void onLButtonDown(float x, float y, bool doubleClick);
    void onLButtonUp(float x, float y);
    void onMouseWheel(float x, float y, int wheelDelta);
    void onKeyDown(WPARAM key);
    void onChar(wchar_t ch);
    void updateHover(float x, float y);
    void performClick(Hit hit);

    // --- actions -----------------------------------------------------------
    void selectSource(SourceMode source);
    void openLanguagePopup();
    void openDevicePopup();
    void closePopups();
    void applyLanguageFilter();
    void ensureLanguageSelectionVisible();
    void selectLanguageByFilteredIndex(int filteredIndex);
    void selectDeviceByIndex(int index);
    void refreshDevices(AudioSource source);
    void loadSettings();
    void saveSettings();
    void startRecording();
    void stopRecording();
    void handleRecordingChannelDone(int channel, std::wstring error);
    void finishRecording();
    void applyAsrEvents(int channel, const std::vector<AsrEvent>& events);
    void toggleRecording();
    void ensureModelLoaded();
    void startModelLoad(const std::wstring& file);
    void onModelLoaded(uint64_t generation, ModelLoadResult* result);

    // Text editing / actions
    bool canEdit() const {
        return (state_ == UiState::Idle || state_ == UiState::LoadingModel) && !dictationActive_ && !dictationStopping_;
    }
    bool hasSelection() const { return selAnchor_ != selFocus_; }
    size_t selectionBegin() const { return std::min(selAnchor_, selFocus_); }
    size_t selectionEnd() const { return std::max(selAnchor_, selFocus_); }
    void resetCaretBlink();
    void pushUndoSnapshot();
    void restoreSnapshot(const EditSnapshot& snap);
    void undo();
    void redo();
    void afterTextEdit();
    void insertText(const std::wstring& insert);
    void deleteSelectionOrChar(bool backspace);
    void copyTranscript();
    void cutSelection();
    void pasteClipboard();
    void saveTranscript();
    void saveAudio();
    // Hotkey configuration helpers (app_hotkeys.cpp).
    static HotkeyCombo defaultHotkey(int action);
    static bool parseHotkeyText(const std::wstring& text, HotkeyCombo& out);
    static std::wstring formatHotkeyText(const HotkeyCombo& combo, bool spaced);
    static bool isModifierKey(UINT vk);
    static bool validateHotkeyCombo(int action, const HotkeyCombo& combo, const HotkeyCombo* fullSet, std::wstring& error);
    bool handleCommandHotkey(UINT vk);
    void openHotkeysPanel();
    void closeHotkeysPanel(bool restoreHotkey);
    void saveHotkeysFromPanel();
    void resetPendingHotkeysToDefaults();
    void captureHotkeyKey(UINT vk);
    void sanitizeLoadedHotkeys();
    void clearTranscript();
    void startImportDialog();
    void startImport(const std::wstring& path);
    void cancelImport();
    void onImportProgress(int progress);
    void onImportDone(ImportResult* result);
    void copyToClipboard(const std::wstring& text);
    std::wstring readClipboardText() const;
    void showNotice(const std::wstring& text, bool error, uint32_t ms);
    void showToast(const std::wstring& text, uint32_t ms = 1900);
    void invalidate();
    uint64_t elapsedMs() const;

    // --- layout / render (app_render.cpp) ----------------------------------
    void updateLayout();
    void ensureTranscriptLayout();
    std::wstring buildLayoutContent(std::vector<TextStyleRange>& styles, size_t& committedLen) const;
    bool hasRecordedAudio() const;
    void render();
    void drawBackgroundAndTitle();
    void drawTopBar();
    void drawTranscriptPanel();
    void drawTranscriptContent();
    void drawEmptyState();
    void drawBottomBar();
    void drawToast();
    void drawLanguagePopup();
    void drawDevicePopup();
    void drawTooltip();
    void drawWindowButtons();
    void drawHotkeysPanel();

    void fillRect(const D2D1_RECT_F& rc, const D2D1_COLOR_F& color);
    void fillRound(const D2D1_RECT_F& rc, float radius, const D2D1_COLOR_F& color);
    void strokeRound(const D2D1_RECT_F& rc, float radius, const D2D1_COLOR_F& color, float lineWidth = 1.0f);
    void drawText(std::wstring_view text, IDWriteTextFormat* fmt, const D2D1_RECT_F& rc, const D2D1_COLOR_F& color,
                  DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT valign = DWRITE_PARAGRAPH_ALIGNMENT_NEAR, bool clip = false);
    float measureText(std::wstring_view text, IDWriteTextFormat* fmt) const;
    std::wstring ellipsize(std::wstring_view text, IDWriteTextFormat* fmt, float maxWidth) const;
    D2D1_POINT_2F iconCenter(const D2D1_RECT_F& rc) const;
    void hitTestTranscript(float x, float y, size_t& pos) const;
    bool pointIn(const D2D1_RECT_F& rc, float x, float y) const;
    void drawSpinner(D2D1_POINT_2F center, float radius, float thickness, uint32_t rgb, float speed = 1.0f,
                     float baseAlpha = 0.22f);
    std::wstring statusText(D2D1_COLOR_F& color, bool& spinner) const;
    std::wstring currentDeviceLabel() const;
    std::wstring deviceNameForGroup(int group) const;
    bool controlsLocked() const {
        return state_ == UiState::Recording || state_ == UiState::Stopping || state_ == UiState::Importing ||
               dictationActive_ || dictationStopping_;
    }
    void drawPopupShadow(const D2D1_RECT_F& rc, float radius);
    void drawBadge(const D2D1_RECT_F& rc, const std::wstring& text, uint32_t bg, uint32_t fg, IDWriteTextFormat* fmt);
    int langItemAt(float x, float y) const;
    int devItemAt(float x, float y) const;

    // --- global voice typing (app_dictation.cpp) ---------------------------
    bool createOverlayWindow();
    bool ensureOverlayResources();
    void renderOverlay();
    void showOverlay(OverlayMode mode, std::wstring mainText, std::wstring subText, uint64_t hideAfterMs);
    void hideOverlay();
    void tickDictationOverlay(uint64_t now);
    void toggleDictation();
    void startDictation();
    void stopDictation();
    void handleDictationEvents(const std::vector<AsrEvent>& events);
    void handleDictationDone(std::wstring error);
    void shutdownDictation();
    void startTestDictation(const std::wstring& wavPath);
    bool typeTextIntoActiveApp(const std::wstring& text);
    std::wstring buildDictationText() const;
    static LRESULT CALLBACK overlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    // Caret helpers
    void caretRectInLayout(size_t pos, float& x, float& y, float& height) const;
    void ensureCaretVisible();
    void moveCaretTo(size_t pos, bool extendSelection, bool keepGoal = false);
    void moveCaretHorizontal(int dir, bool extendSelection, bool byWord);
    void moveCaretVertical(int dir, bool extendSelection);
    void moveCaretLineEdge(bool toEnd, bool extendSelection, bool documentEdge);
};
