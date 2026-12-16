#include "ui_icons.h"

#include "ui_theme.h"

#include <cmath>
#include <vector>

namespace icons {

namespace {

class Painter {
public:
    Painter(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, ID2D1StrokeStyle* stroke, D2D1_POINT_2F center,
            float size, uint32_t rgb, float alpha)
        : rt_(rt), brush_(brush), stroke_(stroke), c_(center), u_(size / 24.0f), color_(rgba(rgb, alpha)) {}

    float x(float v) const { return c_.x + (v - 12.0f) * u_; }
    float y(float v) const { return c_.y + (v - 12.0f) * u_; }
    float s(float v) const { return v * u_; }
    D2D1_POINT_2F p(float px, float py) const { return D2D1::Point2F(x(px), y(py)); }

    void line(float x1, float y1, float x2, float y2, float width = 1.75f) {
        rt_->DrawLine(p(x1, y1), p(x2, y2), brush_, s(width), stroke_);
    }
    void circle(float cx, float cy, float r, bool fill, float width = 1.75f) {
        D2D1_ELLIPSE e = D2D1::Ellipse(p(cx, cy), s(r), s(r));
        if (fill) rt_->FillEllipse(e, brush_);
        else rt_->DrawEllipse(e, brush_, s(width), stroke_);
    }
    void ellipse(float cx, float cy, float rx, float ry, bool fill, float width = 1.75f) {
        D2D1_ELLIPSE e = D2D1::Ellipse(p(cx, cy), s(rx), s(ry));
        if (fill) rt_->FillEllipse(e, brush_);
        else rt_->DrawEllipse(e, brush_, s(width), stroke_);
    }
    void roundRect(float l, float t, float r, float b, float rad, bool fill, float width = 1.75f) {
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(x(l), y(t), x(r), y(b)), s(rad), s(rad));
        if (fill) rt_->FillRoundedRectangle(rr, brush_);
        else rt_->DrawRoundedRectangle(rr, brush_, s(width), stroke_);
    }
    void rect(float l, float t, float r, float b, bool fill, float width = 1.75f) {
        D2D1_RECT_F rc = D2D1::RectF(x(l), y(t), x(r), y(b));
        if (fill) rt_->FillRectangle(rc, brush_);
        else rt_->DrawRectangle(rc, brush_, s(width), stroke_);
    }

    // Builds and draws a path. `closed` closes the figure. `filled` fills instead of stroking.
    void path(const std::vector<D2D1_POINT_2F>& pts, bool closed, bool filled, float width = 1.75f) {
        if (pts.size() < 2) return;
        ComPtrShim<ID2D1PathGeometry> geo;
        if (!newGeometry(geo.ptr)) return;
        ID2D1GeometrySink* sink = nullptr;
        if (FAILED(geo.ptr->Open(&sink))) return;
        sink->BeginFigure(pts[0], D2D1_FIGURE_BEGIN_FILLED);
        for (size_t i = 1; i < pts.size(); ++i) sink->AddLine(pts[i]);
        sink->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
        sink->Close();
        sink->Release();
        if (filled) rt_->FillGeometry(geo.ptr, brush_);
        else rt_->DrawGeometry(geo.ptr, brush_, s(width), stroke_);
    }

    void fillPath(const std::vector<std::pair<float, float>>& pts) {
        std::vector<D2D1_POINT_2F> out;
        out.reserve(pts.size());
        for (auto& pt : pts) out.push_back(p(pt.first, pt.second));
        path(out, true, true);
    }
    void strokePath(const std::vector<std::pair<float, float>>& pts, float width = 1.75f) {
        std::vector<D2D1_POINT_2F> out;
        out.reserve(pts.size());
        for (auto& pt : pts) out.push_back(p(pt.first, pt.second));
        path(out, false, false, width);
    }

    // Arc from start to end on an ellipse; angles in degrees, clockwise in screen coordinates.
    void arc(float cx, float cy, float rx, float ry, float startDeg, float sweepDeg, float width = 1.75f) {
        auto pt = [&](float deg) {
            float a = deg * 3.14159265358979323846f / 180.0f;
            return D2D1::Point2F(x(cx + std::cos(a) * rx), y(cy + std::sin(a) * ry));
        };
        ComPtrShim<ID2D1PathGeometry> geo;
        if (!newGeometry(geo.ptr)) return;
        ID2D1GeometrySink* sink = nullptr;
        if (FAILED(geo.ptr->Open(&sink))) return;
        sink->BeginFigure(pt(startDeg), D2D1_FIGURE_BEGIN_HOLLOW);
        D2D1_ARC_SEGMENT seg;
        seg.point = pt(startDeg + sweepDeg);
        seg.size = D2D1::SizeF(s(rx), s(ry));
        seg.rotationAngle = 0.0f;
        seg.sweepDirection = sweepDeg >= 0 ? D2D1_SWEEP_DIRECTION_CLOCKWISE : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE;
        seg.arcSize = std::fabs(sweepDeg) > 180.0f ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL;
        sink->AddArc(seg);
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
        sink->Close();
        sink->Release();
        rt_->DrawGeometry(geo.ptr, brush_, s(width), stroke_);
    }

    void setColor(uint32_t rgb, float alpha = 1.0f) { brush_->SetColor(rgba(rgb, alpha)); }

private:
    bool newGeometry(ID2D1PathGeometry*& out) {
        out = nullptr;
        ID2D1Factory* factory = nullptr;
        rt_->GetFactory(&factory);
        if (!factory) return false;
        HRESULT hr = factory->CreatePathGeometry(&out);
        factory->Release();
        return SUCCEEDED(hr) && out != nullptr;
    }

    // Minimal COM holder local to the icon painter (no exceptions).
    template <class T>
    struct ComPtrShim {
        T* ptr = nullptr;
        ~ComPtrShim() {
            if (ptr) ptr->Release();
        }
    };

    ID2D1RenderTarget* rt_;
    ID2D1SolidColorBrush* brush_;
    ID2D1StrokeStyle* stroke_;
    D2D1_POINT_2F c_;
    float u_;
    D2D1_COLOR_F color_;
};

}  // namespace

void draw(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, ID2D1StrokeStyle* roundStroke, Icon icon,
          D2D1_POINT_2F center, float size, uint32_t rgb, float alpha) {
    if (!rt || !brush) return;
    Painter g(rt, brush, roundStroke, center, size, rgb, alpha);
    switch (icon) {
        case Icon::Mic:
            g.roundRect(8.5f, 3.0f, 15.5f, 14.5f, 3.5f, false, 1.7f);
            g.arc(12.0f, 11.0f, 5.4f, 5.6f, 0.0f, 180.0f, 1.7f);
            g.line(12.0f, 17.0f, 12.0f, 20.5f, 1.7f);
            g.line(8.3f, 20.6f, 15.7f, 20.6f, 1.7f);
            break;
        case Icon::Speaker: {
            g.fillPath({{3.5f, 9.2f}, {7.5f, 9.2f}, {12.5f, 5.0f}, {12.5f, 19.0f}, {7.5f, 14.8f}, {3.5f, 14.8f}});
            g.arc(12.8f, 12.0f, 3.6f, 3.6f, -52.0f, 104.0f, 1.7f);
            g.arc(12.8f, 12.0f, 6.6f, 6.6f, -52.0f, 104.0f, 1.7f);
            break;
        }
        case Icon::ChevronDown:
            g.strokePath({{6.5f, 9.2f}, {12.0f, 14.8f}, {17.5f, 9.2f}}, 1.9f);
            break;
        case Icon::Globe:
            g.circle(12.0f, 12.0f, 8.7f, false, 1.6f);
            g.ellipse(12.0f, 12.0f, 3.7f, 8.7f, false, 1.5f);
            g.line(3.4f, 12.0f, 20.6f, 12.0f, 1.5f);
            break;
        case Icon::Search:
            g.circle(10.5f, 10.5f, 6.0f, false, 1.8f);
            g.line(15.0f, 15.0f, 20.0f, 20.0f, 2.0f);
            break;
        case Icon::Record:
            g.circle(12.0f, 12.0f, 5.2f, true);
            break;
        case Icon::Stop:
            g.roundRect(6.6f, 6.6f, 17.4f, 17.4f, 2.2f, true);
            break;
        case Icon::Copy:
            g.roundRect(8.6f, 8.6f, 19.4f, 19.4f, 2.4f, false, 1.6f);
            g.roundRect(4.6f, 4.6f, 15.4f, 15.4f, 2.4f, false, 1.6f);
            break;
        case Icon::Save:
            g.line(12.0f, 3.5f, 12.0f, 14.2f, 1.8f);
            g.strokePath({{7.8f, 10.4f}, {12.0f, 14.6f}, {16.2f, 10.4f}}, 1.8f);
            g.strokePath({{4.2f, 15.4f}, {4.2f, 19.6f}, {5.8f, 20.4f}, {18.2f, 20.4f}, {19.8f, 19.6f}, {19.8f, 15.4f}}, 1.8f);
            break;
        case Icon::Trash:
            g.line(4.0f, 7.0f, 20.0f, 7.0f, 1.7f);
            g.strokePath({{9.0f, 7.0f}, {9.2f, 4.4f}, {14.8f, 4.4f}, {15.0f, 7.0f}}, 1.7f);
            g.strokePath({{6.2f, 7.2f}, {7.1f, 20.2f}, {16.9f, 20.2f}, {17.8f, 7.2f}}, 1.7f);
            g.line(10.1f, 10.6f, 10.4f, 16.8f, 1.5f);
            g.line(13.9f, 10.6f, 13.6f, 16.8f, 1.5f);
            break;
        case Icon::Check:
            g.strokePath({{5.0f, 12.5f}, {10.0f, 17.4f}, {19.2f, 7.0f}}, 2.2f);
            break;
        case Icon::Close:
            g.line(6.2f, 6.2f, 17.8f, 17.8f, 1.7f);
            g.line(17.8f, 6.2f, 6.2f, 17.8f, 1.7f);
            break;
        case Icon::Minimize:
            g.line(6.0f, 12.5f, 18.0f, 12.5f, 1.6f);
            break;
        case Icon::Maximize:
            g.roundRect(5.6f, 5.6f, 18.4f, 18.4f, 1.2f, false, 1.5f);
            break;
        case Icon::Restore:
            g.strokePath({{8.4f, 8.0f}, {8.4f, 5.6f}, {18.4f, 5.6f}, {18.4f, 15.6f}, {16.0f, 15.6f}}, 1.5f);
            g.roundRect(5.6f, 8.4f, 15.6f, 18.4f, 1.2f, false, 1.5f);
            break;
        case Icon::ArrowDown:
            g.strokePath({{6.5f, 9.6f}, {12.0f, 15.2f}, {17.5f, 9.6f}}, 2.0f);
            break;
        case Icon::Sparkle: {
            g.fillPath({{12.0f, 3.0f}, {14.1f, 9.9f}, {21.0f, 12.0f}, {14.1f, 14.1f},
                        {12.0f, 21.0f}, {9.9f, 14.1f}, {3.0f, 12.0f}, {9.9f, 9.9f}});
            break;
        }
        case Icon::Waveform: {
            const float hs[] = {5.0f, 9.0f, 14.0f, 10.0f, 6.0f};
            const float xs[] = {5.0f, 8.5f, 12.0f, 15.5f, 19.0f};
            for (int i = 0; i < 5; ++i) {
                g.line(xs[i], 12.0f - hs[i], xs[i], 12.0f + hs[i], 2.2f);
            }
            break;
        }
        case Icon::Dialog: {
            // Back speech bubble (outline) with a tail.
            g.strokePath({{4.0f, 5.4f}, {13.8f, 5.4f}, {13.8f, 11.4f}, {8.2f, 11.4f}, {6.4f, 13.6f}, {6.4f, 11.4f}, {4.0f, 11.4f}, {4.0f, 5.4f}}, 1.6f);
            // Front speech bubble (filled, overlapping in the lower right).
            g.fillPath({{9.6f, 9.0f}, {20.0f, 9.0f}, {20.0f, 15.6f}, {15.4f, 15.6f}, {15.4f, 18.6f}, {12.6f, 15.6f},
                        {9.6f, 15.6f}});
            break;
        }
        case Icon::Undo: {
            g.line(18.2f, 11.0f, 18.2f, 16.4f, 1.8f);
            g.arc(12.0f, 11.0f, 6.1f, 5.6f, 0.0f, -180.0f, 1.8f);
            g.strokePath({{6.2f, 12.8f}, {6.2f, 10.9f}, {3.7f, 8.4f}}, 1.8f);
            g.line(6.2f, 10.9f, 8.8f, 8.4f, 1.8f);
            break;
        }
        case Icon::Redo: {
            g.line(5.8f, 11.0f, 5.8f, 16.4f, 1.8f);
            g.arc(12.0f, 11.0f, 6.1f, 5.6f, 180.0f, 180.0f, 1.8f);
            g.strokePath({{17.8f, 12.8f}, {17.8f, 10.9f}, {20.3f, 8.4f}}, 1.8f);
            g.line(17.8f, 10.9f, 15.2f, 8.4f, 1.8f);
            break;
        }
        case Icon::Import: {
            // Arrow up out of a tray: "import / open audio file".
            g.line(12.0f, 14.6f, 12.0f, 3.6f, 1.8f);
            g.strokePath({{7.8f, 7.8f}, {12.0f, 3.6f}, {16.2f, 7.8f}}, 1.8f);
            g.strokePath({{4.2f, 14.8f}, {4.2f, 19.6f}, {5.8f, 20.4f}, {18.2f, 20.4f}, {19.8f, 19.6f}, {19.8f, 14.8f}}, 1.8f);
            break;
        }
        case Icon::Keyboard: {
            g.roundRect(2.8f, 6.2f, 21.2f, 17.8f, 2.6f, false, 1.6f);
            for (float kx : {5.8f, 9.2f, 12.6f, 16.0f}) {
                g.roundRect(kx, 8.6f, kx + 2.2f, 10.6f, 0.5f, true);
            }
            g.roundRect(7.6f, 12.7f, 16.4f, 14.5f, 0.7f, true);
            break;
        }
    }
}

}  // namespace icons
