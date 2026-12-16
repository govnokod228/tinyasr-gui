#include "app.h"

#include <d2d1helper.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <string_view>

namespace {

constexpr float kPi = 3.14159265358979323846f;

std::wstring pluralWords(size_t n) {
    return n == 1 ? L"word" : L"words";
}

bool rectEmpty(const D2D1_RECT_F& r) {
    return r.right - r.left <= 0.01f || r.bottom - r.top <= 0.01f;
}

std::wstring appendSeparator(const std::wstring& base) {
    if (base.empty()) return {};
    if (base.back() != L'\n') return L"\n\n";
    if (base.size() < 2 || base[base.size() - 2] != L'\n') return L"\n";
    return {};
}

}  // namespace

// ---------------------------------------------------------------------------
// DirectWrite renderer that colors glyph runs through a TextColorEffect.

class TranscriptRenderer : public IDWriteTextRenderer {
public:
    TranscriptRenderer(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, TextColorEffect* fallback, float pixelsPerDip)
        : rt_(rt), brush_(brush), fallback_(fallback), ppd_(pixelsPerDip) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IDWriteTextRenderer) ||
            riid == __uuidof(IDWritePixelSnapping)) {
            *ppv = static_cast<IDWriteTextRenderer*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }

    HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void*, BOOL* isDisabled) override {
        if (isDisabled) *isDisabled = FALSE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetCurrentTransform(void*, DWRITE_MATRIX* matrix) override {
        if (!matrix) return E_POINTER;
        D2D1_MATRIX_3X2_F m;
        rt_->GetTransform(&m);
        matrix->m11 = m._11;
        matrix->m12 = m._12;
        matrix->m21 = m._21;
        matrix->m22 = m._22;
        matrix->dx = m._31;
        matrix->dy = m._32;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void*, FLOAT* pixelsPerDip) override {
        if (pixelsPerDip) *pixelsPerDip = ppd_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DrawGlyphRun(void*, FLOAT baselineOriginX, FLOAT baselineOriginY,
                                           DWRITE_MEASURING_MODE measuringMode, const DWRITE_GLYPH_RUN* glyphRun,
                                           const DWRITE_GLYPH_RUN_DESCRIPTION*, IUnknown* clientDrawingEffect) override {
        if (!glyphRun) return S_OK;
        D2D1_COLOR_F color = fallback_ ? fallback_->color : rgba(theme::Text);
        if (clientDrawingEffect) {
            auto* effect = static_cast<TextColorEffect*>(clientDrawingEffect);
            color = effect->color;
        }
        brush_->SetColor(color);
        rt_->DrawGlyphRun(D2D1::Point2F(baselineOriginX, baselineOriginY), glyphRun, brush_, measuringMode);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DrawUnderline(void*, FLOAT, FLOAT, const DWRITE_UNDERLINE*, IUnknown*) override {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DrawStrikethrough(void*, FLOAT, FLOAT, const DWRITE_STRIKETHROUGH*, IUnknown*) override {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DrawInlineObject(void*, FLOAT, FLOAT, IDWriteInlineObject*, BOOL, BOOL, IUnknown*) override {
        return S_OK;
    }

private:
    ID2D1RenderTarget* rt_;
    ID2D1SolidColorBrush* brush_;
    TextColorEffect* fallback_;
    float ppd_;
};

// ---------------------------------------------------------------------------
// Layout content and text layout

std::wstring App::buildLayoutContent(std::vector<TextStyleRange>& styles, size_t& committedLen) const {
    styles.clear();
    committedLen = 0;

    if (state_ == UiState::Recording || state_ == UiState::Stopping) {
        const std::wstring sep = appendSeparator(text_);
        const size_t offset = text_.size() + sep.size();
        if (source_ == SourceMode::Dialogue) {
            DialogueDisplay dlg = dialogueSession_.build(true);
            if (dlg.text.empty()) {
                committedLen = text_.size();
                styles = detectSpeakerLabels(text_);
                return text_;
            }
            std::wstring out = text_ + sep + dlg.text;
            committedLen = offset + dlg.committedLen;
            styles = detectSpeakerLabels(text_);
            for (auto r : dlg.styles) {
                r.begin += offset;
                r.end += offset;
                styles.push_back(r);
            }
            std::stable_sort(styles.begin(), styles.end(), [](const TextStyleRange& a, const TextStyleRange& b) {
                return a.begin < b.begin;
            });
            return out;
        }
        DisplayTranscript d = sessionTranscript_.buildDisplay();
        if (d.text.empty()) {
            committedLen = text_.size();
            styles = detectSpeakerLabels(text_);
            return text_;
        }
        std::wstring out = text_ + sep + d.text;
        committedLen = offset + d.committedLen;
        styles = detectSpeakerLabels(out);
        if (d.tailEnd > d.openBegin) {
            if (d.openEnd > d.openBegin) {
                styles.push_back({offset + d.openBegin, offset + d.openEnd, TextStylePartialOpen});
            }
            if (d.tailEnd > d.openEnd) {
                styles.push_back({offset + d.openEnd, offset + d.tailEnd, TextStylePartialTail});
            }
        }
        std::stable_sort(styles.begin(), styles.end(), [](const TextStyleRange& a, const TextStyleRange& b) {
            return a.begin < b.begin;
        });
        return out;
    }

    committedLen = text_.size();
    styles = detectSpeakerLabels(text_);
    return text_;
}

void App::ensureTranscriptLayout() {
    const float textW = std::max(40.0f, rcTextArea_.right - rcTextArea_.left);
    if (!transcriptDirty_ && std::fabs(layoutWidth_ - textW) < 0.25f) return;

    layout_.reset();
    layoutText_ = buildLayoutContent(layoutStyles_, layoutCommittedLen_);
    layoutWidth_ = textW;
    layoutHeight_ = 0.0f;
    transcriptDirty_ = false;

    if (layoutText_.empty() || !dwrite_ || !fmtTranscript_) return;
    if (FAILED(dwrite_->CreateTextLayout(layoutText_.data(), static_cast<UINT32>(layoutText_.size()),
                                         fmtTranscript_.get(), textW, 200000.0f, layout_.put()))) {
        return;
    }

    const UINT32 total = static_cast<UINT32>(layoutText_.size());
    layout_->SetDrawingEffect(effectCommitted_.get(), DWRITE_TEXT_RANGE{0, total});
    for (const auto& r : layoutStyles_) {
        const size_t a = std::min(r.begin, layoutText_.size());
        const size_t b = std::min(r.end, layoutText_.size());
        if (b <= a) continue;
        TextColorEffect* effect = nullptr;
        bool bold = false;
        switch (r.style) {
            case TextStyleLabelMic: effect = effectLabelMic_.get(); bold = true; break;
            case TextStyleLabelSys: effect = effectLabelSys_.get(); bold = true; break;
            case TextStylePartialOpen: effect = effectOpen_.get(); break;
            case TextStylePartialTail: effect = effectTail_.get(); break;
            default: break;
        }
        if (!effect && !bold) continue;
        const DWRITE_TEXT_RANGE range{static_cast<UINT32>(a), static_cast<UINT32>(b - a)};
        if (effect) layout_->SetDrawingEffect(effect, range);
        if (bold) layout_->SetFontWeight(DWRITE_FONT_WEIGHT_SEMI_BOLD, range);
    }

    DWRITE_TEXT_METRICS metrics{};
    if (SUCCEEDED(layout_->GetMetrics(&metrics))) layoutHeight_ = metrics.height;

    if (selAnchor_ > layoutText_.size()) selAnchor_ = layoutText_.size();
    if (selFocus_ > layoutText_.size()) selFocus_ = layoutText_.size();
    const size_t maxSel = std::max(selAnchor_, selFocus_);
    if (!canEdit() && maxSel > layoutCommittedLen_) {
        selAnchor_ = selFocus_ = 0;
    }
}

// ---------------------------------------------------------------------------
// Layout

void App::updateLayout() {
    const float W = width_;
    const float H = height_;
    const float M = 24.0f;

    rcTitle_ = D2D1::RectF(0, 0, W, 46);
    rcClose_ = D2D1::RectF(W - 46, 8, W - 10, 40);
    rcMax_ = D2D1::RectF(rcClose_.left - 40, 8, rcClose_.left - 4, 40);
    rcMin_ = D2D1::RectF(rcMax_.left - 40, 8, rcMax_.left - 4, 40);
    rcSettings_ = D2D1::RectF(rcMin_.left - 112, 8, rcMin_.left - 10, 40);

    // Top bar: microphone | dialogue | system audio, device chip, language pill.
    const float topY = 58.0f, topH = 42.0f;
    rcSrcBox_ = D2D1::RectF(M, topY, M + 364, topY + topH);
    rcSrcMic_ = D2D1::RectF(rcSrcBox_.left + 3, topY + 3, rcSrcBox_.left + 121, topY + topH - 3);
    rcSrcDialog_ = D2D1::RectF(rcSrcBox_.left + 125, topY + 3, rcSrcBox_.left + 221, topY + topH - 3);
    rcSrcSys_ = D2D1::RectF(rcSrcBox_.left + 225, topY + 3, rcSrcBox_.right - 3, topY + topH - 3);
    rcLang_ = D2D1::RectF(W - M - 252, topY, W - M, topY + topH);
    rcDevice_ = D2D1::RectF(rcSrcBox_.right + 10, topY, rcLang_.left - 10, topY + topH);

    // Transcript panel.
    rcPanel_ = D2D1::RectF(M, 112, W - M, H - 106);
    const float contentTop = rcPanel_.top + 64;
    const float contentBottom = rcPanel_.bottom - 20;
    rcTextArea_ = D2D1::RectF(rcPanel_.left + 26, contentTop, rcPanel_.right - 28, contentBottom);
    rcScrollTrack_ = D2D1::RectF(rcPanel_.right - 15, contentTop + 2, rcPanel_.right - 10, contentBottom - 2);

    // Header undo / redo buttons.
    const float headerCY = rcPanel_.top + 26.0f;
    rcRedo_ = D2D1::RectF(rcPanel_.right - 26 - 28, headerCY - 14, rcPanel_.right - 26, headerCY + 14);
    rcUndo_ = D2D1::RectF(rcRedo_.left - 6 - 28, headerCY - 14, rcRedo_.left - 6, headerCY + 14);

    // Bottom bar.
    const float startW = 210.0f, startH = 54.0f;
    rcStart_ = D2D1::RectF(M, H - 80, M + startW, H - 80 + startH);
    const float ab = 44.0f, gap = 8.0f;
    const float by = H - 75.0f;
    rcClear_ = D2D1::RectF(W - M - ab, by, W - M, by + ab);
    rcImport_ = D2D1::RectF(rcClear_.left - gap - ab, by, rcClear_.left - gap, by + ab);
    rcSaveAudio_ = D2D1::RectF(rcImport_.left - gap - ab, by, rcImport_.left - gap, by + ab);
    rcSave_ = D2D1::RectF(rcSaveAudio_.left - gap - ab, by, rcSaveAudio_.left - gap, by + ab);
    rcCopy_ = D2D1::RectF(rcSave_.left - gap - ab, by, rcSave_.left - gap, by + ab);
    rcWave_ = D2D1::RectF(rcStart_.right + 26, H - 79, rcCopy_.left - 24, H - 45);
    rcStatus_ = D2D1::RectF(rcWave_.left, H - 34, rcCopy_.left - 12, H - 12);

    ensureTranscriptLayout();

    const float viewH = rcTextArea_.bottom - rcTextArea_.top;
    maxScroll_ = std::max(0.0f, layoutHeight_ - viewH);
    if (autoScroll_) scrollTarget_ = maxScroll_;
    scrollTarget_ = std::clamp(scrollTarget_, 0.0f, maxScroll_);
    scrollCurrent_ = std::clamp(scrollCurrent_, 0.0f, maxScroll_);

    const float trackH = rcScrollTrack_.bottom - rcScrollTrack_.top;
    if (maxScroll_ > 0.5f && trackH > 10.0f) {
        const float thumbH = std::clamp(trackH * viewH / (viewH + maxScroll_), 34.0f, trackH);
        const float ty = rcScrollTrack_.top + (trackH - thumbH) * (scrollCurrent_ / maxScroll_);
        rcScrollThumb_ = D2D1::RectF(rcScrollTrack_.left, ty, rcScrollTrack_.right, ty + thumbH);
    } else {
        rcScrollThumb_ = D2D1::RectF(0, 0, 0, 0);
    }

    if (maxScroll_ > 4.0f && !autoScroll_ && (maxScroll_ - scrollCurrent_ > 6.0f)) {
        rcScrollDown_ = D2D1::RectF(rcTextArea_.right - 42, rcTextArea_.bottom - 42, rcTextArea_.right - 6,
                                    rcTextArea_.bottom - 6);
    } else {
        rcScrollDown_ = D2D1::RectF(0, 0, 0, 0);
    }

    if (popup_ == PopupKind::Language) {
        const float pw = 392.0f;
        const float px = W - M - pw;
        const float py = rcLang_.bottom + 8.0f;
        const float maxH = std::max(130.0f, H - py - 14.0f);
        const float contentH = static_cast<float>(std::max<size_t>(1, langFiltered_.size())) * 48.0f;
        float ph = std::min(486.0f, maxH);
        ph = std::min(ph, 64.0f + contentH + 14.0f);
        ph = std::clamp(ph, 130.0f, std::max(130.0f, maxH));
        rcLangPopup_ = D2D1::RectF(px, py, px + pw, py + ph);
        rcLangSearch_ = D2D1::RectF(px + 12, py + 11, px + pw - 12, py + 45);
        rcLangClear_ = D2D1::RectF(rcLangSearch_.right - 30, rcLangSearch_.top + 5, rcLangSearch_.right - 4,
                                   rcLangSearch_.bottom - 5);
        rcLangList_ = D2D1::RectF(px + 6, py + 56, px + pw - 6, py + ph - 6);
        const float listH = rcLangList_.bottom - rcLangList_.top;
        const float maxScroll = std::max(0.0f, contentH - listH);
        langScroll_ = std::clamp(langScroll_, 0.0f, maxScroll);
        rcLangTrack_ = D2D1::RectF(px + pw - 10, rcLangList_.top + 3, px + pw - 6, rcLangList_.bottom - 3);
        const float th = rcLangTrack_.bottom - rcLangTrack_.top;
        if (maxScroll > 0.5f && th > 10.0f) {
            const float thumbH = std::clamp(th * listH / std::max(1.0f, contentH), 28.0f, th);
            const float ty = rcLangTrack_.top + (th - thumbH) * (langScroll_ / maxScroll);
            rcLangThumb_ = D2D1::RectF(rcLangTrack_.left, ty, rcLangTrack_.right, ty + thumbH);
        } else {
            rcLangThumb_ = D2D1::RectF(0, 0, 0, 0);
        }
    }

    if (popup_ == PopupKind::Device) {
        const float pw = std::clamp(rcDevice_.right - rcDevice_.left + 80.0f, 340.0f, 460.0f);
        const float px = std::clamp(rcDevice_.left, M, std::max(M, W - M - pw));
        const float py = rcDevice_.bottom + 8.0f;
        const float maxH = std::max(100.0f, H - py - 14.0f);
        const float contentH = static_cast<float>(std::max<size_t>(1, devEntries_.size())) * 46.0f;
        float ph = std::min(maxH, 42.0f + contentH + 10.0f);
        ph = std::max(ph, 92.0f);
        rcDevPopup_ = D2D1::RectF(px, py, px + pw, py + ph);
        rcDevList_ = D2D1::RectF(px + 6, py + 40, px + pw - 6, py + ph - 6);
        const float listH = rcDevList_.bottom - rcDevList_.top;
        const float maxScroll = std::max(0.0f, contentH - listH);
        devScroll_ = std::clamp(devScroll_, 0.0f, maxScroll);
        rcDevTrack_ = D2D1::RectF(px + pw - 10, rcDevList_.top + 3, px + pw - 6, rcDevList_.bottom - 3);
        const float th = rcDevTrack_.bottom - rcDevTrack_.top;
        if (maxScroll > 0.5f && th > 10.0f) {
            const float thumbH = std::clamp(th * listH / std::max(1.0f, contentH), 28.0f, th);
            const float ty = rcDevTrack_.top + (th - thumbH) * (devScroll_ / maxScroll);
            rcDevThumb_ = D2D1::RectF(rcDevTrack_.left, ty, rcDevTrack_.right, ty + thumbH);
        } else {
            rcDevThumb_ = D2D1::RectF(0, 0, 0, 0);
        }
    }

    // Hotkeys modal panel.
    if (hotkeysOpen_) {
        const float pw = std::min(kHotkeysPanelW, std::max(480.0f, W - 32.0f));
        const float ph = kHotkeysPanelH;
        const float px = (W - pw) * 0.5f;
        const float py = std::max(8.0f, (H - ph) * 0.5f);
        rcHotkeysPanel_ = D2D1::RectF(px, py, px + pw, py + ph);
        const float rowLeft = px + 24.0f;
        const float rowRight = px + pw - 24.0f;
        float rowTop = py + 72.0f;
        for (int i = 0; i < kHotkeyCount; ++i) {
            rcHotkeyRows_[i] = D2D1::RectF(rowLeft, rowTop, rowRight, rowTop + 54.0f);
            rcHotkeyButtons_[i] = D2D1::RectF(rowRight - 12.0f - 206.0f, rowTop + 9.0f, rowRight - 12.0f, rowTop + 45.0f);
            rowTop += 62.0f;
        }
        const float buttonsTop = py + ph - 56.0f;
        rcHotkeysReset_ = D2D1::RectF(rowLeft, buttonsTop, rowLeft + 152.0f, buttonsTop + 36.0f);
        rcHotkeysSave_ = D2D1::RectF(rowRight - 112.0f, buttonsTop, rowRight, buttonsTop + 36.0f);
        rcHotkeysCancel_ = D2D1::RectF(rcHotkeysSave_.left - 10.0f - 104.0f, buttonsTop, rcHotkeysSave_.left - 10.0f,
                                       buttonsTop + 36.0f);
    }

    // Tooltip.
    tooltip_.clear();
    if (popup_ == PopupKind::None && !hotkeysOpen_) {
        auto hotkeySuffix = [&](int action) -> std::wstring {
            const HotkeyCombo& c = hotkeys_[action];
            return c.vk != 0 ? L" (" + formatHotkeyText(c, false) + L")" : std::wstring();
        };
        switch (hover_) {
            case Hit::Settings:
                tooltip_ = L"Customize keyboard shortcuts";
                break;
            case Hit::Start:
                if (state_ == UiState::Recording) tooltip_ = L"Stop recording" + hotkeySuffix(HotkeyRecord);
                else if (state_ == UiState::Idle) tooltip_ = L"Start recording" + hotkeySuffix(HotkeyRecord);
                break;
            case Hit::Undo:
                if (canEdit() && !undoStack_.empty()) tooltip_ = L"Undo (Ctrl+Z)";
                break;
            case Hit::Redo:
                if (canEdit() && !redoStack_.empty()) tooltip_ = L"Redo (Ctrl+Y)";
                break;
            case Hit::Copy:
                if (!layoutText_.empty()) tooltip_ = L"Copy text (Ctrl+C)";
                break;
            case Hit::Save:
                if (!layoutText_.empty()) tooltip_ = L"Save text to file" + hotkeySuffix(HotkeySaveText);
                break;
            case Hit::SaveAudio:
                if (hasRecordedAudio()) {
                    tooltip_ = (recordedMode_ == SourceMode::Dialogue
                                    ? L"Save recording as WAV (stereo: You — left channel, Other party — right)"
                                    : L"Save recording as WAV (16 kHz, mono)") +
                               hotkeySuffix(HotkeySaveAudio);
                }
                break;
            case Hit::Import:
                if (state_ == UiState::Importing) tooltip_ = L"Cancel import";
                else {
                    tooltip_ = L"Import an audio file for transcription" + hotkeySuffix(HotkeyImportAudio) +
                               L" — or drop a file onto the window";
                }
                break;
            case Hit::Clear:
                if (canEdit() && !text_.empty()) {
                    tooltip_ = GetTickCount64() < clearConfirmUntil_ ? L"Click again to clear the text"
                                                                     : L"Clear text";
                }
                break;
            case Hit::Device:
                if (!controlsLocked()) {
                    if (source_ == SourceMode::Dialogue) {
                        tooltip_ = L"Microphone: " + deviceNameForGroup(0) + L"  ·  System audio: " + deviceNameForGroup(1);
                    } else {
                        const int group = source_ == SourceMode::System ? 1 : 0;
                        tooltip_ = deviceNameForGroup(group) + L" — choose " +
                                   (source_ == SourceMode::Microphone ? L"microphone" : L"playback device");
                    }
                }
                break;
            case Hit::Lang:
                if (!controlsLocked()) tooltip_ = L"Choose the recognition language";
                break;
            case Hit::SrcMic:
                if (!controlsLocked()) tooltip_ = L"Listen to the microphone";
                break;
            case Hit::SrcDialog:
                if (!controlsLocked()) tooltip_ = L"Listen to the microphone and system audio at once — dialogue “You / Other party”";
                break;
            case Hit::SrcSys:
                if (!controlsLocked()) tooltip_ = L"Listen to the sound playing on this computer";
                break;
            default:
                break;
        }
    }
}

// ---------------------------------------------------------------------------
// Drawing primitives

void App::fillRect(const D2D1_RECT_F& rc, const D2D1_COLOR_F& color) {
    if (!rt_ || !brush_) return;
    brush_->SetColor(color);
    rt_->FillRectangle(rc, brush_.get());
}

void App::fillRound(const D2D1_RECT_F& rc, float radius, const D2D1_COLOR_F& color) {
    if (!rt_ || !brush_) return;
    if (rc.right - rc.left <= 0 || rc.bottom - rc.top <= 0) return;
    const float maxR = std::min(rc.right - rc.left, rc.bottom - rc.top) * 0.5f;
    radius = std::clamp(radius, 0.0f, maxR);
    brush_->SetColor(color);
    rt_->FillRoundedRectangle(D2D1::RoundedRect(rc, radius, radius), brush_.get());
}

void App::strokeRound(const D2D1_RECT_F& rc, float radius, const D2D1_COLOR_F& color, float lineWidth) {
    if (!rt_ || !brush_) return;
    const float maxR = std::min(rc.right - rc.left, rc.bottom - rc.top) * 0.5f;
    radius = std::clamp(radius, 0.0f, maxR);
    brush_->SetColor(color);
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(rc, radius, radius), brush_.get(), lineWidth);
}

void App::drawText(std::wstring_view text, IDWriteTextFormat* fmt, const D2D1_RECT_F& rc, const D2D1_COLOR_F& color,
                   DWRITE_TEXT_ALIGNMENT align, DWRITE_PARAGRAPH_ALIGNMENT valign, bool clip) {
    if (text.empty() || !fmt || !rt_ || !brush_ || !dwrite_) return;
    const float w = std::max(1.0f, rc.right - rc.left);
    const float h = std::max(1.0f, rc.bottom - rc.top);
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite_->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), fmt, w, h, layout.put()))) return;
    layout->SetTextAlignment(align);
    layout->SetParagraphAlignment(valign);
    brush_->SetColor(color);
    rt_->DrawTextLayout(D2D1::Point2F(rc.left, rc.top), layout.get(), brush_.get(),
                        clip ? D2D1_DRAW_TEXT_OPTIONS_CLIP : D2D1_DRAW_TEXT_OPTIONS_NONE);
}

float App::measureText(std::wstring_view text, IDWriteTextFormat* fmt) const {
    if (text.empty() || !fmt || !dwrite_) return 0.0f;
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite_->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), fmt, 10000.0f, 1000.0f,
                                         layout.put()))) {
        return 0.0f;
    }
    DWRITE_TEXT_METRICS m{};
    layout->GetMetrics(&m);
    return m.widthIncludingTrailingWhitespace;
}

std::wstring App::ellipsize(std::wstring_view text, IDWriteTextFormat* fmt, float maxWidth) const {
    if (text.empty()) return {};
    if (measureText(text, fmt) <= maxWidth) return std::wstring(text);
    const std::wstring ell = L"…";
    size_t lo = 0, hi = text.size();
    while (lo < hi) {
        size_t mid = (lo + hi + 1) / 2;
        std::wstring candidate(text.substr(0, mid));
        candidate += ell;
        if (measureText(candidate, fmt) <= maxWidth) lo = mid;
        else hi = mid - 1;
    }
    std::wstring out(text.substr(0, lo));
    out += ell;
    return out;
}

D2D1_POINT_2F App::iconCenter(const D2D1_RECT_F& rc) const {
    return D2D1::Point2F((rc.left + rc.right) * 0.5f, (rc.top + rc.bottom) * 0.5f);
}

bool App::pointIn(const D2D1_RECT_F& rc, float x, float y) const {
    return x >= rc.left && x <= rc.right && y >= rc.top && y <= rc.bottom;
}

void App::drawBadge(const D2D1_RECT_F& rc, const std::wstring& text, uint32_t bg, uint32_t fg, IDWriteTextFormat* fmt) {
    fillRound(rc, (rc.bottom - rc.top) * 0.5f, rgba(bg, 0.16f));
    drawText(text, fmt, rc, rgba(fg), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

void App::drawSpinner(D2D1_POINT_2F center, float radius, float thickness, uint32_t rgb, float speed, float baseAlpha) {
    if (!rt_ || !brush_ || !roundStroke_) return;
    brush_->SetColor(rgba(rgb, baseAlpha));
    rt_->DrawEllipse(D2D1::Ellipse(center, radius, radius), brush_.get(), thickness, roundStroke_.get());
    const float startDeg = static_cast<float>(std::fmod(animTime_ * 300.0 * speed, 360.0));
    const float sweepDeg = 105.0f;
    auto pt = [&](float deg) {
        float a = deg * kPi / 180.0f;
        return D2D1::Point2F(center.x + std::cos(a) * radius, center.y + std::sin(a) * radius);
    };
    ComPtr<ID2D1PathGeometry> geo;
    if (FAILED(d2d_->CreatePathGeometry(geo.put()))) return;
    ID2D1GeometrySink* sink = nullptr;
    if (FAILED(geo->Open(&sink))) return;
    sink->BeginFigure(pt(startDeg), D2D1_FIGURE_BEGIN_HOLLOW);
    D2D1_ARC_SEGMENT seg{};
    seg.point = pt(startDeg + sweepDeg);
    seg.size = D2D1::SizeF(radius, radius);
    seg.rotationAngle = 0.0f;
    seg.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
    seg.arcSize = D2D1_ARC_SIZE_SMALL;
    sink->AddArc(seg);
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    sink->Close();
    sink->Release();
    brush_->SetColor(rgba(rgb, 0.95f));
    rt_->DrawGeometry(geo.get(), brush_.get(), thickness, roundStroke_.get());
}

// ---------------------------------------------------------------------------
// Render entry point

void App::render() {
    if (!rt_) return;
    rt_->BeginDraw();
    rt_->SetTransform(D2D1::Matrix3x2F::Identity());
    rt_->Clear(rgba(theme::Bg));
    updateLayout();
    drawBackgroundAndTitle();
    drawTopBar();
    drawTranscriptPanel();
    drawBottomBar();
    drawToast();
    if (hotkeysOpen_) {
        drawHotkeysPanel();
    } else {
        if (popup_ == PopupKind::Language) drawLanguagePopup();
        else if (popup_ == PopupKind::Device) drawDevicePopup();
        drawTooltip();
    }

    brush_->SetColor(rgba(0x1A2230, 1.0f));
    rt_->DrawRectangle(D2D1::RectF(0.5f, 0.5f, width_ - 0.5f, height_ - 0.5f), brush_.get(), 1.0f);

    HRESULT hr = rt_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        discardDeviceResources();
        invalidate();
    }
}

// ---------------------------------------------------------------------------
// Title bar

void App::drawWindowButtons() {
    {
        const bool hot = (hover_ == Hit::Settings) && (popup_ == PopupKind::None) && !hotkeysOpen_;
        const bool down = hot && pressed_ == Hit::Settings;
        if (hotkeysOpen_) {
            fillRound(rcSettings_, 9.0f, rgba(theme::Accent, 0.16f));
            strokeRound(rcSettings_, 9.0f, rgba(theme::Accent, 0.55f), 1.0f);
        } else {
            fillRound(rcSettings_, 9.0f, hot ? rgba(theme::ControlBgHover, down ? 0.90f : 1.0f)
                                            : rgba(theme::ControlBg, 0.85f));
            strokeRound(rcSettings_, 9.0f, hot ? rgba(theme::ControlBorderHover) : rgba(theme::ControlBorder, 0.85f),
                        1.0f);
        }
        const float cy = (rcSettings_.top + rcSettings_.bottom) * 0.5f;
        const uint32_t iconRgb = hotkeysOpen_ ? theme::AccentHover : (hot ? theme::Text : theme::TextDim);
        icons::draw(rt_.get(), brush_.get(), roundStroke_.get(), icons::Icon::Keyboard, D2D1::Point2F(rcSettings_.left + 18.0f, cy),
                    15.0f, iconRgb, 1.0f);
        drawText(L"Hotkeys", fmtSmallMedium_.get(),
                 D2D1::RectF(rcSettings_.left + 31.0f, rcSettings_.top, rcSettings_.right - 8.0f, rcSettings_.bottom),
                 rgba(iconRgb), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    auto button = [&](const D2D1_RECT_F& rc, Hit hit, bool isClose, icons::Icon icon) {
        const bool hot = (hover_ == hit) && (popup_ == PopupKind::None) && !hotkeysOpen_;
        const bool down = hot && pressed_ == hit;
        if (hot) {
            fillRound(rc, 9.0f, isClose ? rgba(theme::Red, down ? 0.90f : 0.95f)
                                        : rgba(0x1B2332, down ? 0.95f : 0.85f));
        }
        const uint32_t rgb = hot ? (isClose ? 0xFFFFFF : theme::Text) : theme::TextMuted;
        icons::draw(rt_.get(), brush_.get(), roundStroke_.get(), icon, iconCenter(rc), 16.0f, rgb, 1.0f);
    };
    button(rcMin_, Hit::Min, false, icons::Icon::Minimize);
    button(rcMax_, Hit::Max, false, windowMaximized_ ? icons::Icon::Restore : icons::Icon::Maximize);
    button(rcClose_, Hit::Close, true, icons::Icon::Close);
}

void App::drawBackgroundAndTitle() {
    fillRect(D2D1::RectF(0, 0, width_, height_), rgba(theme::Bg));

    const D2D1_RECT_F logo = D2D1::RectF(24, 10, 50, 36);
    fillRound(logo, 8.0f, rgba(theme::Accent));
    icons::draw(rt_.get(), brush_.get(), roundStroke_.get(), icons::Icon::Waveform,
                D2D1::Point2F(37, 23), 20.0f, 0xFFFFFF, 1.0f);

    const std::wstring brand = L"TinyASR";
    drawText(brand, fmtBrand_.get(), D2D1::RectF(60, 10, 160, 36), rgba(theme::Text), DWRITE_TEXT_ALIGNMENT_LEADING,
             DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    const float brandW = measureText(brand, fmtBrand_.get());
    drawText(L"voice to text", fmtSubtitle_.get(), D2D1::RectF(60 + brandW + 10, 11, 260, 35), rgba(theme::TextMuted),
             DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    drawWindowButtons();
}

// ---------------------------------------------------------------------------
// Top bar

void App::drawTopBar() {
    const bool locked = controlsLocked();

    fillRound(rcSrcBox_, 13.0f, rgba(theme::ControlBg));
    strokeRound(rcSrcBox_, 13.0f, rgba(theme::ControlBorder), 1.0f);

    auto drawSegment = [&](const D2D1_RECT_F& rc, SourceMode mode, icons::Icon icon, const wchar_t* label, Hit hit) {
        const bool selected = (source_ == mode);
        const bool hot = !locked && hover_ == hit && popup_ == PopupKind::None;
        const bool down = hot && pressed_ == hit;
        if (selected) {
            fillRound(rc, 10.0f, rgba(theme::SegmentSelected, down ? 0.92f : 1.0f));
            strokeRound(rc, 10.0f, rgba(theme::SegmentSelectedBorder), 1.0f);
        } else if (hot) {
            fillRound(rc, 10.0f, rgba(theme::HoverBg, down ? 0.85f : 0.6f));
        }
        icons::draw(rt_.get(), brush_.get(), roundStroke_.get(), icon, D2D1::Point2F(rc.left + 19.0f, (rc.top + rc.bottom) * 0.5f),
                    17.0f, selected ? theme::AccentHover : theme::TextMuted, selected ? 1.0f : (locked ? 0.5f : 1.0f));
        drawText(label, fmtUiMedium_.get(), D2D1::RectF(rc.left + 34, rc.top, rc.right - 3, rc.bottom),
                 selected ? rgba(theme::Text) : rgba(theme::TextDim, locked ? 0.5f : 1.0f), DWRITE_TEXT_ALIGNMENT_LEADING,
                 DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    };
    drawSegment(rcSrcMic_, SourceMode::Microphone, icons::Icon::Mic, L"Microphone", Hit::SrcMic);
    drawSegment(rcSrcDialog_, SourceMode::Dialogue, icons::Icon::Dialog, L"Dialogue", Hit::SrcDialog);
    drawSegment(rcSrcSys_, SourceMode::System, icons::Icon::Speaker, L"System audio", Hit::SrcSys);

    // Device selector chip.
    {
        const bool hot = !locked && hover_ == Hit::Device && popup_ == PopupKind::None;
        const bool down = hot && pressed_ == Hit::Device;
        fillRound(rcDevice_, 12.0f, hot ? rgba(theme::ControlBgHover, down ? 0.95f : 1.0f) : rgba(theme::ControlBg));
        strokeRound(rcDevice_, 12.0f, hot ? rgba(theme::ControlBorderHover) : rgba(theme::ControlBorder), 1.0f);
        const float cy = (rcDevice_.top + rcDevice_.bottom) * 0.5f;
        const icons::Icon devIcon = source_ == SourceMode::Dialogue
                                        ? icons::Icon::Dialog
                                        : (source_ == SourceMode::Microphone ? icons::Icon::Mic : icons::Icon::Speaker);
        icons::draw(rt_.get(), brush_.get(), roundStroke_.get(), devIcon, D2D1::Point2F(rcDevice_.left + 20, cy), 15.0f,
                    locked ? theme::TextMuted : theme::TextDim, locked ? 0.5f : 1.0f);
        const std::wstring label = ellipsize(currentDeviceLabel(), fmtSmall_.get(), std::max(20.0f, rcDevice_.right - rcDevice_.left - 62));
        drawText(label, fmtSmall_.get(), D2D1::RectF(rcDevice_.left + 36, rcDevice_.top, rcDevice_.right - 28, rcDevice_.bottom),
                 rgba(theme::TextDim, locked ? 0.55f : 1.0f), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        icons::draw(rt_.get(), brush_.get(), roundStroke_.get(), icons::Icon::ChevronDown,
                    D2D1::Point2F(rcDevice_.right - 17, cy), 14.0f, theme::TextMuted, locked ? 0.45f : 1.0f);
    }

    // Language pill.
    {
        const bool hot = !locked && hover_ == Hit::Lang && popup_ == PopupKind::None;
        const bool open = popup_ == PopupKind::Language;
        const bool down = hot && pressed_ == Hit::Lang;
        const D2D1_COLOR_F bg = (hot || open) ? rgba(theme::ControlBgHover, down ? 0.95f : 1.0f) : rgba(theme::ControlBg);
        fillRound(rcLang_, 12.0f, bg);
        strokeRound(rcLang_, 12.0f, open ? rgba(theme::Accent, 0.70f)
                                          : (hot ? rgba(theme::ControlBorderHover) : rgba(theme::ControlBorder)), 1.0f);
        const float cy = (rcLang_.top + rcLang_.bottom) * 0.5f;
        icons::draw(rt_.get(), brush_.get(), roundStroke_.get(), icons::Icon::Globe, D2D1::Point2F(rcLang_.left + 21, cy), 18.0f,
                    theme::AccentHover, locked ? 0.5f : 1.0f);

        const LanguageEntry& entry = languages_[currentLangIndex_];
        std::wstring codeW = upperWide(utf8ToWide(entry.code));
        size_t sep = codeW.find_first_of(L"-_");
        if (codeW.size() > 4 && sep != std::wstring::npos) codeW = codeW.substr(0, sep);
        if (codeW.size() > 6) codeW.resize(6);
        const float badgeW = std::max(34.0f, measureText(codeW, fmtBadge_.get()) + 18.0f);
        const float badgeH = 22.0f;
        const D2D1_RECT_F badgeRc = D2D1::RectF(rcLang_.right - 34 - badgeW, cy - badgeH * 0.5f, rcLang_.right - 34,
                                               cy + badgeH * 0.5f);
        drawBadge(badgeRc, codeW, theme::Accent, theme::AccentHover, fmtBadge_.get());

        const float titleLeft = rcLang_.left + 41.0f;
        const float titleRight = badgeRc.left - 8.0f;
        const std::wstring title = ellipsize(entry.englishName, fmtUiMedium_.get(), std::max(20.0f, titleRight - titleLeft));
        drawText(title, fmtUiMedium_.get(), D2D1::RectF(titleLeft, rcLang_.top, titleRight, rcLang_.bottom),
                 rgba(theme::Text, locked ? 0.60f : 1.0f), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        icons::draw(rt_.get(), brush_.get(), roundStroke_.get(), icons::Icon::ChevronDown, D2D1::Point2F(rcLang_.right - 17, cy),
                    14.0f, theme::TextMuted, locked ? 0.45f : 1.0f);
    }
}

// ---------------------------------------------------------------------------
// Transcript panel

std::wstring App::statusText(D2D1_COLOR_F& color, bool& spinner) const {
    spinner = false;
    const uint64_t now = GetTickCount64();
    if (!notice_.empty() && now < noticeUntil_) {
        color = rgba(noticeError_ ? theme::Red : theme::Green);
        return notice_;
    }
    if (dictationActive_) {
        color = rgba(theme::Red);
        return L"Dictation · listening — press " + formatHotkeyText(hotkeys_[HotkeyDictation], false) + L" to finish";
    }
    if (dictationStopping_) {
        color = rgba(theme::AccentHover);
        spinner = true;
        return L"Transcribing dictation…";
    }
    switch (state_) {
        case UiState::LoadingModel:
            color = rgba(theme::AccentHover);
            spinner = true;
            return L"Loading model " + loadingFile_ + L"…";
        case UiState::Recording:
            color = rgba(theme::Red);
            return L"Recording · " + std::wstring(sourceModeTitle(source_)) + L" · " + formatTime(elapsedMs() / 1000);
        case UiState::Stopping:
            color = rgba(theme::TextDim);
            spinner = true;
            return L"Finishing transcription…";
        case UiState::Importing: {
            color = rgba(theme::AccentHover);
            spinner = true;
            if (importCancel_.load()) return L"Cancelling import…";
            std::wstring name = ellipsize(importName_, fmtStatus_.get(), 170.0f);
            if (importProgress_ < 0) return L"Reading audio file: " + name + L"…";
            return L"Transcribing: " + name + L" · " + std::to_wstring((importProgress_ * 100) / 1000) + L"%";
        }
        case UiState::Idle:
        default:
            if (!loadedError_.empty()) {
                color = rgba(theme::Red);
                return loadedError_;
            }
            if (!loadedModel_ || loadedFile_ != requestedFile_) {
                color = rgba(theme::Amber);
                return L"Model is not loaded";
            }
            color = rgba(theme::Green);
            return L"Ready to record · " + std::wstring(sourceModeTitle(source_));
    }
}

void App::drawTranscriptContent() {
    if (!rt_) return;
    rt_->PushAxisAlignedClip(rcTextArea_, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    const float originX = rcTextArea_.left;
    const float originY = rcTextArea_.top - scrollCurrent_;

    if (!layout_ || layoutText_.empty()) {
        rt_->PopAxisAlignedClip();
        drawEmptyState();
        return;
    }

    if (selAnchor_ != selFocus_) {
        const size_t a = selectionBegin();
        const size_t b = selectionEnd();
        const UINT32 len = static_cast<UINT32>(std::min<size_t>(b - a, 100000));
        if (len > 0) {
            UINT32 count = 0;
            layout_->HitTestTextRange(static_cast<UINT32>(a), len, 0, 0, nullptr, 0, &count);
            if (count > 0) {
                std::vector<DWRITE_HIT_TEST_METRICS> hits(count);
                UINT32 actual = 0;
                if (SUCCEEDED(layout_->HitTestTextRange(static_cast<UINT32>(a), len, 0, 0, hits.data(), count, &actual))) {
                    for (UINT32 i = 0; i < actual; ++i) {
                        const auto& m = hits[i];
                        if (m.width <= 0 || m.height <= 0) continue;
                        fillRect(D2D1::RectF(originX + m.left, originY + m.top, originX + m.left + m.width,
                                             originY + m.top + m.height),
                                 rgba(theme::Accent, 0.32f));
                    }
                }
            }
        }
    }

    TranscriptRenderer renderer(rt_.get(), brush_.get(), effectCommitted_.get(), scale_);
    layout_->Draw(nullptr, &renderer, originX, originY);

    // Caret: editable caret in idle/loading, end-of-live caret while recording.
    size_t caretPos = 0;
    bool showCaret = false;
    if (canEdit() && GetFocus() == hwnd_ && selAnchor_ == selFocus_) {
        const uint64_t elapsed = (GetTickCount64() - caretBlinkResetMs_) % 1060;
        showCaret = elapsed < 580;
        caretPos = selFocus_;
    } else if (state_ == UiState::Recording && selAnchor_ == selFocus_) {
        showCaret = std::fmod(animTime_, 1.02) < 0.58;
        caretPos = layoutText_.size();
    }
    if (showCaret) {
        float cx = 0, cy = 0, ch = 0;
        caretRectInLayout(caretPos, cx, cy, ch);
        const float caretH = 22.0f;
        const float top = originY + cy + std::max(0.0f, (ch - caretH) * 0.5f);
        const D2D1_RECT_F caret = D2D1::RectF(originX + cx + 1.0f, top, originX + cx + 3.2f, top + caretH);
        if (caret.bottom > rcTextArea_.top && caret.top < rcTextArea_.bottom) {
            fillRound(caret, 1.0f, rgba(theme::AccentHover, 0.95f));
        }
    }

    rt_->PopAxisAlignedClip();
}

void App::drawEmptyState() {
    const float cx = (rcTextArea_.left + rcTextArea_.right) * 0.5f;
    const float areaTop = rcTextArea_.top;
    const float areaH = rcTextArea_.bottom - rcTextArea_.top;
    const float centerY = areaTop + areaH * 0.5f - 8.0f;

    if (state_ == UiState::Importing) {
        drawSpinner(D2D1::Point2F(cx, centerY - 66.0f), 14.0f, 2.4f, theme::AccentHover, 1.0f, 0.20f);
        drawText(L"Transcribing audio file…", fmtEmptyTitle_.get(), D2D1::RectF(cx - 300, centerY - 26, cx + 300, centerY + 8),
                 rgba(theme::Text), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        std::wstring sub = ellipsize(importName_, fmtEmptyText_.get(), 420.0f);
        if (importProgress_ >= 0) sub += L"  ·  " + std::to_wstring((importProgress_ * 100) / 1000) + L"%";
        else sub += L"  ·  reading audio";
        drawText(sub, fmtEmptyText_.get(), D2D1::RectF(cx - 260, centerY + 14, cx + 260, centerY + 42), rgba(theme::TextMuted),
                 DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        return;
    }

    if (state_ == UiState::Recording || (state_ == UiState::Stopping && layoutText_.empty())) {
        const bool dialog = source_ == SourceMode::Dialogue;
        const D2D1_POINT_2F c = D2D1::Point2F(cx, centerY - 78.0f);
        brush_->SetColor(rgba(theme::Accent, 0.11f));
        rt_->FillEllipse(D2D1::Ellipse(c, 38.0f, 38.0f), brush_.get());
        brush_->SetColor(rgba(theme::Accent, 0.26f));
        rt_->DrawEllipse(D2D1::Ellipse(c, 38.0f, 38.0f), brush_.get(), 1.0f);
        const icons::Icon icon = dialog ? icons::Icon::Dialog
                                        : (source_ == SourceMode::Microphone ? icons::Icon::Mic : icons::Icon::Speaker);
        icons::draw(rt_.get(), brush_.get(), roundStroke_.get(), icon, c, 32.0f, theme::AccentHover, 1.0f);
        std::wstring title = state_ == UiState::Stopping ? L"Finishing…" : (dialog ? L"Listening to dialogue" : L"Listening");
        if (state_ == UiState::Recording) {
            const int dots = 1 + static_cast<int>(animTime_ * 2.2) % 3;
            title.append(static_cast<size_t>(dots), L'.');
        }
        drawText(title, fmtEmptyTitle_.get(), D2D1::RectF(cx - 300, centerY - 20, cx + 300, centerY + 12), rgba(theme::Text),
                 DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        const wchar_t* sub = dialog ? L"Microphone — “You”  ·  system audio — “Other party”. Turns will appear here."
                                    : L"Speak — text will appear here in real time";
        drawText(sub, fmtEmptyText_.get(), D2D1::RectF(cx - 320, centerY + 18, cx + 320, centerY + 46), rgba(theme::TextMuted),
                 DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        return;
    }

    if (state_ == UiState::LoadingModel) {
        drawSpinner(D2D1::Point2F(cx, centerY - 64.0f), 14.0f, 2.4f, theme::AccentHover, 1.0f, 0.20f);
        drawText(L"Loading model…", fmtEmptyTitle_.get(), D2D1::RectF(cx - 260, centerY - 26, cx + 260, centerY + 8),
                 rgba(theme::Text), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        drawText(ellipsize(loadingFile_, fmtEmptyText_.get(), 420.0f), fmtEmptyText_.get(),
                 D2D1::RectF(cx - 240, centerY + 14, cx + 240, centerY + 42), rgba(theme::TextMuted),
                 DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        return;
    }

    if (!loadedError_.empty()) {
        const D2D1_POINT_2F c = D2D1::Point2F(cx, centerY - 82.0f);
        fillRound(D2D1::RectF(c.x - 36, c.y - 36, c.x + 36, c.y + 36), 36.0f, rgba(theme::Red, 0.12f));
        strokeRound(D2D1::RectF(c.x - 36, c.y - 36, c.x + 36, c.y + 36), 36.0f, rgba(theme::Red, 0.28f), 1.0f);
        icons::draw(rt_.get(), brush_.get(), roundStroke_.get(), icons::Icon::Close, c, 26.0f, theme::Red, 1.0f);
        drawText(L"Could not load model", fmtEmptyTitle_.get(), D2D1::RectF(cx - 300, centerY - 26, cx + 300, centerY + 8),
                 rgba(theme::Text), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        drawText(loadedError_, fmtEmptyText_.get(), D2D1::RectF(cx - 280, centerY + 16, cx + 280, centerY + 92),
                 rgba(theme::TextMuted), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
        return;
    }

    const bool idleDialog = source_ == SourceMode::Dialogue;
    const D2D1_POINT_2F c = D2D1::Point2F(cx, centerY - 96.0f);
    brush_->SetColor(rgba(theme::Accent, 0.10f));
    rt_->FillEllipse(D2D1::Ellipse(c, 40.0f, 40.0f), brush_.get());
    brush_->SetColor(rgba(theme::Accent, 0.22f));
    rt_->DrawEllipse(D2D1::Ellipse(c, 40.0f, 40.0f), brush_.get(), 1.0f);
    icons::draw(rt_.get(), brush_.get(), roundStroke_.get(), idleDialog ? icons::Icon::Dialog : icons::Icon::Waveform, c, 36.0f,
                theme::AccentHover, 1.0f);

    drawText(idleDialog ? L"Live dialogue" : L"Turn speech into text", fmtEmptyTitle_.get(),
             D2D1::RectF(cx - 340, centerY - 36, cx + 340, centerY - 2), rgba(theme::Text), DWRITE_TEXT_ALIGNMENT_CENTER,
             DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    const wchar_t* sub = idleDialog
                             ? L"Microphone is “You”, system audio is “Other party”: turns are interleaved by time.\r\nEdit the text afterwards, save the recording as WAV, or import audio files."
                             : L"Choose Microphone, Dialogue or System audio, then click “Start recording”.\r\nAfter you stop, you can edit the text, save it and the WAV recording, or import an audio file.";
    drawText(sub, fmtEmptyText_.get(), D2D1::RectF(cx - 335, centerY + 8, cx + 335, centerY + 66), rgba(theme::TextMuted),
             DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);

    if (areaH > 250.0f) {
        const float hintY = centerY + 90.0f;
        const std::wstring k1 = hotkeys_[HotkeyRecord].vk ? formatHotkeyText(hotkeys_[HotkeyRecord], true) : std::wstring();
        const std::wstring l1 = L"record";
        const std::wstring k2 = hotkeys_[HotkeyDictation].vk ? formatHotkeyText(hotkeys_[HotkeyDictation], true) : std::wstring();
        const std::wstring l2 = L"voice typing in any app";
        const float kw1 = k1.empty() ? 0.0f : measureText(k1, fmtBadge_.get()) + 18.0f;
        const float lw1 = k1.empty() ? 0.0f : measureText(l1, fmtSmall_.get());
        const float kw2 = k2.empty() ? 0.0f : measureText(k2, fmtBadge_.get()) + 18.0f;
        const float lw2 = k2.empty() ? 0.0f : measureText(l2, fmtSmall_.get());
        const float sep = 22.0f;
        const float w1 = k1.empty() ? 0.0f : kw1 + 8.0f + lw1;
        const float w2 = k2.empty() ? 0.0f : kw2 + 8.0f + lw2;
        const float total = w1 + (w1 > 0.0f && w2 > 0.0f ? sep : 0.0f) + w2;
        float x = cx - total * 0.5f;
        auto drawHint = [&](const std::wstring& key, const std::wstring& label, float kw, float lw) {
            const D2D1_RECT_F keyRc = D2D1::RectF(x, hintY, x + kw, hintY + 24.0f);
            fillRound(keyRc, 6.0f, rgba(theme::ControlBg));
            strokeRound(keyRc, 6.0f, rgba(theme::ControlBorder), 1.0f);
            drawText(key, fmtBadge_.get(), keyRc, rgba(theme::TextDim), DWRITE_TEXT_ALIGNMENT_CENTER,
                     DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            drawText(label, fmtSmall_.get(), D2D1::RectF(x + kw + 8, hintY, x + kw + 8 + lw + 4, hintY + 24),
                     rgba(theme::TextMuted), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            x += kw + 8.0f + lw + sep;
        };
        if (!k1.empty()) drawHint(k1, l1, kw1, lw1);
        if (!k2.empty()) drawHint(k2, l2, kw2, lw2);
    }
}

void App::drawTranscriptPanel() {
    fillRound(rcPanel_, 16.0f, rgba(theme::Panel));
    strokeRound(rcPanel_, 16.0f, rgba(theme::PanelBorder), 1.0f);

    drawText(source_ == SourceMode::Dialogue ? L"DIALOGUE" : L"TRANSCRIPTION", fmtCaps_.get(),
             D2D1::RectF(rcPanel_.left + 26, rcPanel_.top + 16, rcPanel_.left + 240, rcPanel_.top + 38), rgba(theme::TextMuted),
             DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    // Undo / redo buttons in the header.
    const bool canUndo = canEdit() && !undoStack_.empty();
    const bool canRedo = canEdit() && !redoStack_.empty();
    auto headerButton = [&](const D2D1_RECT_F& rc, Hit hit, icons::Icon icon, bool enabled) {
        const bool hot = enabled && hover_ == hit && popup_ == PopupKind::None;
        const bool down = hot && pressed_ == hit;
        if (hot) fillRound(rc, 8.0f, rgba(theme::HoverBg, down ? 0.85f : 0.80f));
        const uint32_t rgb = enabled ? (hot ? 0xFFFFFF : static_cast<uint32_t>(theme::TextDim)) : static_cast<uint32_t>(theme::TextMuted);
        icons::draw(rt_.get(), brush_.get(), roundStroke_.get(), icon, iconCenter(rc), 17.0f, rgb, enabled ? 1.0f : 0.30f);
    };
    headerButton(rcUndo_, Hit::Undo, icons::Icon::Undo, canUndo);
    headerButton(rcRedo_, Hit::Redo, icons::Icon::Redo, canRedo);

    const size_t words = countTextWords(layoutText_);
    std::wstring stats = std::to_wstring(words) + L" " + pluralWords(words) + L"  ·  " +
                         formatTime(elapsedMs() / 1000);
    drawText(stats, fmtStats_.get(),
             D2D1::RectF(rcPanel_.left + 240, rcPanel_.top + 16, rcUndo_.left - 10, rcPanel_.top + 38), rgba(theme::TextMuted),
             DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    fillRect(D2D1::RectF(rcPanel_.left + 26, rcPanel_.top + 52, rcPanel_.right - 26, rcPanel_.top + 53), rgba(theme::Divider));

    drawTranscriptContent();

    if (maxScroll_ > 0.5f && rcScrollThumb_.bottom > rcScrollThumb_.top) {
        const bool hot = pointIn(rcScrollTrack_, mouseX_, mouseY_) || scrollbarDrag_;
        fillRound(rcScrollThumb_, 2.5f, hot ? rgba(theme::TextDim, 0.75f) : rgba(theme::TextMuted, 0.42f));
    }

    if (!rectEmpty(rcScrollDown_)) {
        const bool hot = pointIn(rcScrollDown_, mouseX_, mouseY_) && popup_ == PopupKind::None;
        fillRound(rcScrollDown_, 18.0f, hot ? rgba(0x25304A) : rgba(0x1B2334));
        strokeRound(rcScrollDown_, 18.0f, rgba(theme::Accent, hot ? 0.75f : 0.40f), 1.0f);
        icons::draw(rt_.get(), brush_.get(), roundStroke_.get(), icons::Icon::ArrowDown, iconCenter(rcScrollDown_), 18.0f,
                    theme::AccentHover, 1.0f);
    }

    // Import progress strip at the bottom of the panel.
    if (state_ == UiState::Importing) {
        const D2D1_RECT_F track = D2D1::RectF(rcPanel_.left + 26, rcPanel_.bottom - 9, rcPanel_.right - 26, rcPanel_.bottom - 6);
        fillRound(track, 1.5f, rgba(theme::Accent, 0.16f));
        const float total = track.right - track.left;
        if (importProgress_ >= 0) {
            const float frac = std::clamp(static_cast<float>(importProgress_) / 1000.0f, 0.0f, 1.0f);
            if (frac > 0.005f) fillRound(D2D1::RectF(track.left, track.top, track.left + total * frac, track.bottom), 1.5f, rgba(theme::Accent));
        } else {
            const float segW = total * 0.24f;
            const float t = static_cast<float>(std::fmod(animTime_ * 0.65, 1.0));
            const float segLeft = track.left + (total - segW) * t;
            fillRound(D2D1::RectF(segLeft, track.top, segLeft + segW, track.bottom), 1.5f, rgba(theme::Accent));
        }
    }
}

// ---------------------------------------------------------------------------
// Bottom bar

void App::drawBottomBar() {
    const LanguageEntry& entry = languages_[currentLangIndex_];
    const bool modelReady = loadedModel_ && loadedFile_ == requestedFile_ && entry.modelFile == requestedFile_ &&
                            loadedError_.empty();
    const bool recording = state_ == UiState::Recording;
    const bool dictationBusy = dictationActive_ || dictationStopping_;
    const bool startEnabled = recording || (state_ == UiState::Idle && modelReady && !dictationBusy);
    const bool startHot = startEnabled && hover_ == Hit::Start && popup_ == PopupKind::None;
    const bool startDown = startHot && pressed_ == Hit::Start;

    // Start / stop button.
    {
        if (startEnabled) {
            if (startHot) {
                const D2D1_RECT_F glow = D2D1::RectF(rcStart_.left - 3, rcStart_.top - 3, rcStart_.right + 3, rcStart_.bottom + 3);
                fillRound(glow, 17.0f, recording ? rgba(theme::Red, 0.12f) : rgba(theme::Accent, 0.14f));
            }
            D2D1_COLOR_F bg;
            if (recording) bg = rgba(startDown ? theme::RedPressed : (startHot ? theme::RedHover : theme::Red));
            else bg = rgba(startDown ? theme::AccentPressed : (startHot ? theme::AccentHover : theme::Accent));
            fillRound(rcStart_, 14.0f, bg);
            const D2D1_POINT_2F ic = D2D1::Point2F(rcStart_.left + 35, (rcStart_.top + rcStart_.bottom) * 0.5f);
            icons::draw(rt_.get(), brush_.get(), roundStroke_.get(), recording ? icons::Icon::Stop : icons::Icon::Record, ic,
                        recording ? 19.0f : 20.0f, 0xFFFFFF, 1.0f);
            drawText(recording ? L"Stop" : L"Start recording", fmtButton_.get(),
                     D2D1::RectF(rcStart_.left + 58, rcStart_.top, rcStart_.right - 12, rcStart_.bottom), rgba(0xFFFFFF),
                     DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        } else {
            fillRound(rcStart_, 14.0f, rgba(0x182031));
            strokeRound(rcStart_, 14.0f, rgba(theme::ControlBorder), 1.0f);
            const D2D1_POINT_2F ic = D2D1::Point2F(rcStart_.left + 35, (rcStart_.top + rcStart_.bottom) * 0.5f);
            const bool busy = (state_ == UiState::LoadingModel || state_ == UiState::Stopping || state_ == UiState::Importing ||
                               dictationBusy);
            if (busy) drawSpinner(ic, 8.0f, 2.0f, theme::TextMuted, 1.0f, 0.20f);
            else icons::draw(rt_.get(), brush_.get(), roundStroke_.get(), icons::Icon::Record, ic, 20.0f, theme::TextMuted, 0.65f);
            const wchar_t* label = state_ == UiState::LoadingModel ? L"Loading…"
                                  : state_ == UiState::Stopping     ? L"Finishing…"
                                  : state_ == UiState::Importing    ? L"Importing…"
                                  : dictationActive_                ? L"Listening…"
                                  : dictationStopping_              ? L"Transcribing…"
                                                                    : L"Start recording";
            drawText(label, fmtButton_.get(), D2D1::RectF(rcStart_.left + 58, rcStart_.top, rcStart_.right - 12, rcStart_.bottom),
                     rgba(theme::TextMuted, 0.85f), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
    }

    // Waveform.
    {
        const float totalW = std::min(rcWave_.right - rcWave_.left, static_cast<float>(kWaveBars) * 12.0f);
        const float startX = rcWave_.left + ((rcWave_.right - rcWave_.left) - totalW) * 0.5f;
        const float spacing = totalW / static_cast<float>(kWaveBars);
        const float barW = std::min(4.0f, spacing * 0.48f);
        const float cy = (rcWave_.top + rcWave_.bottom) * 0.5f;
        const float maxHalf = (rcWave_.bottom - rcWave_.top) * 0.5f;
        const D2D1_COLOR_F quiet = rgba(0x2B354B);
        const D2D1_COLOR_F loud = rgba(0x8090FF);
        for (size_t i = 0; i < kWaveBars; ++i) {
            float v = std::clamp(wave_[i], 0.0f, 1.0f);
            float halfH = 1.6f + v * (maxHalf - 1.6f);
            float x = startX + spacing * (static_cast<float>(i) + 0.5f);
            D2D1_RECT_F bar = D2D1::RectF(x - barW * 0.5f, cy - halfH, x + barW * 0.5f, cy + halfH);
            D2D1_COLOR_F col = mixColor(quiet, loud, std::pow(v, 0.75f));
            float fade = 0.55f + 0.45f * (static_cast<float>(i) / static_cast<float>(kWaveBars - 1));
            col.a = 1.0f;
            col = mixColor(rgba(theme::Bg), col, fade);
            fillRound(bar, barW * 0.5f, col);
        }
    }

    // Status line.
    {
        D2D1_COLOR_F dotColor{};
        bool spinner = false;
        std::wstring status = statusText(dotColor, spinner);
        const float cy = (rcStatus_.top + rcStatus_.bottom) * 0.5f;
        if (spinner) {
            drawSpinner(D2D1::Point2F(rcStatus_.left + 8, cy), 5.5f, 1.8f, theme::AccentHover, 1.0f, 0.20f);
        } else {
            if ((state_ == UiState::Recording || dictationActive_) && (notice_.empty() || GetTickCount64() >= noticeUntil_)) {
                float pulse = 0.65f + 0.35f * std::sin(static_cast<float>(animTime_ * 4.5));
                dotColor.a = pulse;
            }
            fillRound(D2D1::RectF(rcStatus_.left + 4, cy - 3.2f, rcStatus_.left + 10.4f, cy + 3.2f), 3.2f, dotColor);
        }
        D2D1_COLOR_F textColor = rgba(theme::TextMuted);
        if (state_ == UiState::Idle && !loadedError_.empty()) textColor = rgba(theme::Red);
        if (!notice_.empty() && GetTickCount64() < noticeUntil_) {
            textColor = noticeError_ ? rgba(theme::Red) : rgba(theme::Green);
        }
        const float maxW = rcStatus_.right - (rcStatus_.left + 19);
        const std::wstring shown = ellipsize(status, fmtStatus_.get(), std::max(30.0f, maxW));
        drawText(shown, fmtStatus_.get(), D2D1::RectF(rcStatus_.left + 19, rcStatus_.top, rcStatus_.right, rcStatus_.bottom),
                 textColor, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    // Action buttons: copy, save text, save audio, import, clear.
    const bool hasText = !layoutText_.empty();
    const bool saveAudioEnabled = hasRecordedAudio() && state_ != UiState::Recording && state_ != UiState::Stopping;
    const bool importCancelMode = state_ == UiState::Importing;
    const bool importEnabled = importCancelMode || (state_ == UiState::Idle && modelReady && !dictationBusy);
    const bool canClear = canEdit() && !text_.empty();
    const bool clearPending = canClear && GetTickCount64() < clearConfirmUntil_;
    auto actionButton = [&](const D2D1_RECT_F& rc, Hit hit, icons::Icon icon, bool enabled, bool danger = false) {
        const bool hot = enabled && hover_ == hit && popup_ == PopupKind::None;
        const bool down = hot && pressed_ == hit;
        if (danger) {
            fillRound(rc, 12.0f, rgba(theme::Red, (hot ? 0.24f : 0.16f) * (down ? 0.85f : 1.0f)));
            strokeRound(rc, 12.0f, rgba(theme::Red, 0.62f), 1.0f);
        } else {
            fillRound(rc, 12.0f, hot ? rgba(theme::ControlBgHover, down ? 0.85f : 1.0f) : rgba(theme::ControlBg));
            strokeRound(rc, 12.0f, hot ? rgba(theme::ControlBorderHover) : rgba(theme::ControlBorder), 1.0f);
        }
        const uint32_t rgb = !enabled ? theme::TextMuted : (danger ? theme::RedHover : (hot ? 0xFFFFFF : 0xC6CFDF));
        icons::draw(rt_.get(), brush_.get(), roundStroke_.get(), icon, iconCenter(rc), 19.0f, rgb, enabled ? 1.0f : 0.30f);
    };
    actionButton(rcCopy_, Hit::Copy, icons::Icon::Copy, hasText);
    actionButton(rcSave_, Hit::Save, icons::Icon::Save, hasText);
    actionButton(rcSaveAudio_, Hit::SaveAudio, icons::Icon::Waveform, saveAudioEnabled);
    actionButton(rcImport_, Hit::Import, importCancelMode ? icons::Icon::Close : icons::Icon::Import, importEnabled, importCancelMode);
    actionButton(rcClear_, Hit::Clear, icons::Icon::Trash, canClear, clearPending);
}

void App::drawToast() {
    const uint64_t now = GetTickCount64();
    if (toast_.empty() || now >= toastUntil_ || rectEmpty(rcPanel_)) return;
    const float rem = static_cast<float>(toastUntil_ - now);
    const float alpha = std::clamp(rem / 260.0f, 0.0f, 1.0f);
    const float tw = measureText(toast_, fmtToast_.get());
    const float w = tw + 52.0f;
    const float h = 36.0f;
    const float x = (rcPanel_.left + rcPanel_.right) * 0.5f - w * 0.5f;
    const float y = rcPanel_.bottom - 54.0f;
    const D2D1_RECT_F rc = D2D1::RectF(x, y, x + w, y + h);
    drawPopupShadow(rc, 18.0f);
    fillRound(rc, 18.0f, rgba(0x1D2535, 0.97f * alpha));
    strokeRound(rc, 18.0f, rgba(theme::PopupBorder, alpha), 1.0f);
    icons::draw(rt_.get(), brush_.get(), roundStroke_.get(), icons::Icon::Check, D2D1::Point2F(x + 22, y + h * 0.5f), 16.0f,
                theme::Green, alpha);
    drawText(toast_, fmtToast_.get(), D2D1::RectF(x + 38, y, x + w - 12, y + h), rgba(theme::Text, alpha),
             DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

// ---------------------------------------------------------------------------
// Popups

void App::drawPopupShadow(const D2D1_RECT_F& rc, float radius) {
    for (int i = 5; i >= 1; --i) {
        const float e = static_cast<float>(i) * 3.0f;
        fillRound(D2D1::RectF(rc.left - e, rc.top - e + 7.0f, rc.right + e, rc.bottom + e + 7.0f), radius + e,
                  rgba(0x000000, 0.055f));
    }
}

int App::langItemAt(float x, float y) const {
    if (popup_ != PopupKind::Language || !pointIn(rcLangList_, x, y)) return -1;
    const float rel = (y - rcLangList_.top) + langScroll_;
    const int idx = static_cast<int>(std::floor(rel / 48.0f));
    if (idx < 0 || idx >= static_cast<int>(langFiltered_.size())) return -1;
    return idx;
}

int App::devItemAt(float x, float y) const {
    if (popup_ != PopupKind::Device || !pointIn(rcDevList_, x, y)) return -1;
    const float rel = (y - rcDevList_.top) + devScroll_;
    const int idx = static_cast<int>(std::floor(rel / 46.0f));
    if (idx < 0 || idx >= static_cast<int>(devEntries_.size())) return -1;
    return idx;
}

void App::drawLanguagePopup() {
    drawPopupShadow(rcLangPopup_, 14.0f);
    fillRound(rcLangPopup_, 14.0f, rgba(theme::PopupBg, 0.995f));
    strokeRound(rcLangPopup_, 14.0f, rgba(theme::PopupBorder), 1.0f);

    fillRound(rcLangSearch_, 10.0f, rgba(theme::InputBg));
    strokeRound(rcLangSearch_, 10.0f, rgba(theme::Accent, 0.55f), 1.0f);
    const float midY = (rcLangSearch_.top + rcLangSearch_.bottom) * 0.5f;
    icons::draw(rt_.get(), brush_.get(), roundStroke_.get(), icons::Icon::Search, D2D1::Point2F(rcLangSearch_.left + 19, midY), 16.0f,
                theme::TextMuted, 1.0f);
    const float textLeft = rcLangSearch_.left + 38.0f;
    const float textRight = (langQuery_.empty() ? rcLangSearch_.right - 12.0f : rcLangClear_.left - 6.0f);
    if (langQuery_.empty()) {
        drawText(L"Search language…", fmtSearch_.get(), D2D1::RectF(textLeft, rcLangSearch_.top, textRight, rcLangSearch_.bottom),
                 rgba(theme::TextMuted, 0.8f), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    } else {
        const std::wstring shown = ellipsize(langQuery_, fmtSearch_.get(), std::max(20.0f, textRight - textLeft - 2));
        drawText(shown, fmtSearch_.get(), D2D1::RectF(textLeft, rcLangSearch_.top, textRight, rcLangSearch_.bottom),
                 rgba(theme::Text), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        if (std::fmod(animTime_, 1.0) < 0.56) {
            const float w = std::min(measureText(langQuery_, fmtSearch_.get()), textRight - textLeft - 2);
            fillRect(D2D1::RectF(textLeft + w + 1.5f, midY - 9.0f, textLeft + w + 3.0f, midY + 9.0f), rgba(theme::AccentHover));
        }
        const bool clearHot = pointIn(rcLangClear_, mouseX_, mouseY_);
        if (clearHot) fillRound(rcLangClear_, 8.0f, rgba(theme::HoverBg));
        icons::draw(rt_.get(), brush_.get(), roundStroke_.get(), icons::Icon::Close, iconCenter(rcLangClear_), 12.5f,
                    clearHot ? theme::Text : theme::TextMuted, 1.0f);
    }

    rt_->PushAxisAlignedClip(rcLangList_, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    if (langFiltered_.empty()) {
        drawText(L"Nothing found", fmtUi_.get(),
                 D2D1::RectF(rcLangList_.left, rcLangList_.top, rcLangList_.right, rcLangList_.bottom), rgba(theme::TextMuted),
                 DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    } else {
        const float itemH = 48.0f;
        const int first = std::max(0, static_cast<int>(std::floor(langScroll_ / itemH)));
        const int visible = static_cast<int>(std::ceil((rcLangList_.bottom - rcLangList_.top) / itemH)) + 1;
        for (int k = first; k < static_cast<int>(langFiltered_.size()) && k < first + visible; ++k) {
            const float y = rcLangList_.top + static_cast<float>(k) * itemH - langScroll_;
            const D2D1_RECT_F itemRc = D2D1::RectF(rcLangList_.left + 4, y + 2, rcLangList_.right - 4, y + itemH - 2);
            const int ci = langFiltered_[k];
            const LanguageEntry& e = languages_[ci];
            const bool current = (ci == currentLangIndex_);
            const bool hovered = (k == langHover_);
            const bool keyboard = (k == langSel_);
            if (hovered) fillRound(itemRc, 9.0f, rgba(theme::HoverItemBg));
            else if (keyboard) fillRound(itemRc, 9.0f, rgba(theme::SelectedItemBg, 0.62f));
            else if (current) fillRound(itemRc, 9.0f, rgba(theme::SelectedItemBg, 0.38f));

            const float textX = itemRc.left + 13.0f;
            const float checkReserve = 30.0f;
            const float availW = itemRc.right - checkReserve - textX;
            const D2D1_COLOR_F mainColor = (hovered || keyboard || current) ? rgba(theme::Text) : rgba(0xCAD3E3);
            drawText(ellipsize(e.englishName, fmtPopupItem_.get(), std::max(40.0f, availW)), fmtPopupItem_.get(),
                     D2D1::RectF(textX, y + 5, textX + availW, y + 27), mainColor, DWRITE_TEXT_ALIGNMENT_LEADING,
                     DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            const std::wstring codeW = utf8ToWide(e.code);
            const std::wstring sub = (e.englishName == e.nativeName) ? codeW + L" · " + modelShortName(e.modelFile)
                                                                     : e.nativeName + L" · " + codeW;
            drawText(ellipsize(sub, fmtPopupSub_.get(), std::max(40.0f, availW)), fmtPopupSub_.get(),
                     D2D1::RectF(textX, y + 25, textX + availW, y + 44), rgba(theme::TextMuted), DWRITE_TEXT_ALIGNMENT_LEADING,
                     DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            if (current) {
                icons::draw(rt_.get(), brush_.get(), roundStroke_.get(), icons::Icon::Check,
                            D2D1::Point2F(itemRc.right - 20, y + itemH * 0.5f), 17.0f, theme::AccentHover, 1.0f);
            }
        }
    }
    rt_->PopAxisAlignedClip();
    if (rcLangThumb_.bottom > rcLangThumb_.top) fillRound(rcLangThumb_, 2.0f, rgba(theme::TextMuted, 0.55f));
}

void App::drawDevicePopup() {
    drawPopupShadow(rcDevPopup_, 14.0f);
    fillRound(rcDevPopup_, 14.0f, rgba(theme::PopupBg, 0.995f));
    strokeRound(rcDevPopup_, 14.0f, rgba(theme::PopupBorder), 1.0f);

    const wchar_t* header = source_ == SourceMode::Dialogue ? L"DIALOGUE DEVICES"
                            : source_ == SourceMode::Microphone ? L"INPUT DEVICE"
                                                                : L"PLAYBACK DEVICE";
    drawText(header, fmtPopupCaps_.get(), D2D1::RectF(rcDevPopup_.left + 15, rcDevPopup_.top + 10, rcDevPopup_.right - 15,
                                                       rcDevPopup_.top + 32),
             rgba(theme::TextMuted), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    rt_->PushAxisAlignedClip(rcDevList_, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    const float itemH = 46.0f;
    const int count = static_cast<int>(devEntries_.size());
    const int first = std::max(0, static_cast<int>(std::floor(devScroll_ / itemH)));
    for (int k = first; k < count; ++k) {
        const float y = rcDevList_.top + static_cast<float>(k) * itemH - devScroll_;
        if (y > rcDevList_.bottom) break;
        const DevicePopupItem& item = devEntries_[static_cast<size_t>(k)];
        if (item.firstOfGroup && k > 0) {
            fillRect(D2D1::RectF(rcDevList_.left + 12, y + 1, rcDevList_.right - 12, y + 2), rgba(theme::Divider));
        }
        const D2D1_RECT_F itemRc = D2D1::RectF(rcDevList_.left + 4, y + 3, rcDevList_.right - 4, y + itemH - 2);
        const bool hovered = (k == devHover_);
        if (hovered) fillRound(itemRc, 9.0f, rgba(theme::HoverItemBg));
        else if (item.selected) fillRound(itemRc, 9.0f, rgba(theme::SelectedItemBg, 0.46f));

        const float textX = itemRc.left + 13.0f;
        const float availW = itemRc.right - 34.0f - textX;
        drawText(ellipsize(item.title, fmtPopupItem_.get(), std::max(40.0f, availW - 26.0f)), fmtPopupItem_.get(),
                 D2D1::RectF(textX, y + 4, textX + availW, y + 26), (hovered || item.selected) ? rgba(theme::Text) : rgba(0xCED6E4),
                 DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        drawText(ellipsize(item.sub, fmtPopupSub_.get(), std::max(40.0f, availW)), fmtPopupSub_.get(),
                 D2D1::RectF(textX, y + 24, textX + availW, y + 42), rgba(theme::TextMuted), DWRITE_TEXT_ALIGNMENT_LEADING,
                 DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        if (item.selected) {
            icons::draw(rt_.get(), brush_.get(), roundStroke_.get(), icons::Icon::Check,
                        D2D1::Point2F(itemRc.right - 20, y + itemH * 0.5f + 1), 17.0f, theme::AccentHover, 1.0f);
        }
    }
    rt_->PopAxisAlignedClip();
    if (rcDevThumb_.bottom > rcDevThumb_.top) fillRound(rcDevThumb_, 2.0f, rgba(theme::TextMuted, 0.55f));
}

void App::drawTooltip() {
    if (hotkeysOpen_ || tooltip_.empty() || popup_ != PopupKind::None) return;
    const float tw = measureText(tooltip_, fmtSmall_.get());
    const float w = tw + 22.0f;
    const float h = 28.0f;
    float x = mouseX_ + 14.0f;
    float y = mouseY_ + 22.0f;
    if (hover_ == Hit::Settings) {
        x = (rcSettings_.left + rcSettings_.right) * 0.5f - w * 0.5f;
        y = rcSettings_.bottom + 8.0f;
    } else if (hover_ == Hit::Start || hover_ == Hit::Copy || hover_ == Hit::Save || hover_ == Hit::SaveAudio ||
               hover_ == Hit::Import || hover_ == Hit::Clear) {
        const D2D1_RECT_F& rc = (hover_ == Hit::Start)      ? rcStart_
                                : (hover_ == Hit::Copy)     ? rcCopy_
                                : (hover_ == Hit::Save)     ? rcSave_
                                : (hover_ == Hit::SaveAudio) ? rcSaveAudio_
                                : (hover_ == Hit::Import)   ? rcImport_
                                                            : rcClear_;
        x = (rc.left + rc.right) * 0.5f - w * 0.5f;
        y = rcStart_.top - h - 10.0f;
    } else if (hover_ == Hit::Lang || hover_ == Hit::Device || hover_ == Hit::SrcMic || hover_ == Hit::SrcDialog ||
               hover_ == Hit::SrcSys) {
        float centerX = mouseX_;
        if (hover_ == Hit::Lang) centerX = (rcLang_.left + rcLang_.right) * 0.5f;
        else if (hover_ == Hit::Device) centerX = (rcDevice_.left + rcDevice_.right) * 0.5f;
        else if (hover_ == Hit::SrcMic) centerX = (rcSrcMic_.left + rcSrcMic_.right) * 0.5f;
        else if (hover_ == Hit::SrcDialog) centerX = (rcSrcDialog_.left + rcSrcDialog_.right) * 0.5f;
        else if (hover_ == Hit::SrcSys) centerX = (rcSrcSys_.left + rcSrcSys_.right) * 0.5f;
        x = centerX - w * 0.5f;
        y = rcDevice_.bottom + 8.0f;
    }
    if (x + w > width_ - 10.0f) x = width_ - 10.0f - w;
    if (x < 10.0f) x = 10.0f;
    if (y + h > height_ - 8.0f) y = mouseY_ - h - 10.0f;
    if (y < 6.0f) y = 6.0f;
    const D2D1_RECT_F rc = D2D1::RectF(x, y, x + w, y + h);
    fillRound(rc, 8.0f, rgba(0x1E2636, 0.98f));
    strokeRound(rc, 8.0f, rgba(theme::ControlBorderHover, 0.9f), 1.0f);
    drawText(tooltip_, fmtSmall_.get(), D2D1::RectF(x + 11, y, x + w - 8, y + h), rgba(theme::Text),
             DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}
