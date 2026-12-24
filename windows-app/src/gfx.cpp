// 繪圖工具：彈簧、透鏡參數、配色、文字、圖示。玻璃本身在 main.cpp 用 Direct3D 的像素著色器畫。
//
// 彈簧和透鏡移植自 liquid-glass（github.com/bilalgursen/liquid-glass，MIT 授權，Copyright (c) Bilal Gürsen），
// 和 APP 的 Liquid.java 是同一份。
#include "app.h"
#include <map>
#include <ctype.h>
#include <stdlib.h>

bool spring_step(Spring &s, float target, float omega, float zeta, float dt)
{
    float d = s.x - target;
    if (zeta > .9995f) {
        float b = s.v + omega * d, e = expf(-omega * dt);
        s.x = target + (d + b * dt) * e;
        s.v = (s.v - omega * b * dt) * e;
    } else {
        float wd = omega * sqrtf(1 - zeta * zeta), b = (s.v + zeta * omega * d) / wd;
        float e = expf(-zeta * omega * dt), c = cosf(wd * dt), sn = sinf(wd * dt);
        float x = (d * c + b * sn) * e;
        s.x = target + x;
        s.v = e * wd * (b * c - d * sn) - zeta * omega * x;
    }
    bool settled = fabsf(s.x - target) < 5e-4f * fmaxf(1, fabsf(target)) && fabsf(s.v) < .005f;
    if (settled) { s.x = target; s.v = 0; }
    return !settled;
}

uint32_t mix_argb(uint32_t a, uint32_t b, float t)
{
    t = sat(t);
    uint32_t out = 0;
    for (int sh = 0; sh < 32; sh += 8) {
        float x = lerpf((float)((a >> sh) & 255), (float)((b >> sh) & 255), t);
        out |= (uint32_t)lroundf(x) << sh;
    }
    return out;
}

void lens_press(Lens &L, float press, float rw, float rh, float lw, float lh, float frostAtRest, float u, float k)
{
    float p = clampf(press, -.12f, 1.15f), pc = sat(press);
    L.hx = lerpf(rw / 2, lw / 2, p) * u;
    L.hy = lerpf(rh / 2, lh / 2, p) * u;
    L.frost = frostAtRest * (1 - pc);
    float clear = 1 - L.frost;
    L.radius = fminf(lerpf(rh / 2, 126 * k, pc) * u, fminf(L.hx, L.hy) - 1);
    L.bevel = fmaxf(lerpf(rh * .42f, 62 * k, pc), 2) * u;
    L.refract = lerpf(6 * k, 37 * k, pc) * lerpf(.06f, 1, clear) * u;
    L.disp = .12f * clear;
    L.rim = .55f * lerpf(.04f, 1, clear);
    L.caustic = .08f * clear;
    L.inner = .1f * clear;
    L.topRefl = .3f * clear;
    L.shadow = .12f * lerpf(.55f, 1, pc) * clear;
    L.shadowSoft = 34 * k * lerpf(.6f, 1, pc) * u;
    L.shadowOff = 22 * k * lerpf(.5f, 1, pc) * u;
    L.mag = 0;
}

// APP 的 Ui(flat = true)
Palette Palette::make(bool dark)
{
    Palette p;
    p.dark = dark;
    p.bg = dark ? 0xFF000000 : 0xFFF2F2F7;
    p.card = dark ? 0xFF1C1C1E : 0xFFFFFFFF;
    p.cell2 = dark ? 0xFF2C2C2E : 0xFFE9E9EE;
    p.text = dark ? 0xFFFFFFFF : 0xFF000000;
    p.sub = dark ? 0xFF98989F : 0xFF6C6C70;
    p.ter = dark ? 0xFF5A5A5F : 0xFFC4C4C7;
    p.line = dark ? 0x8C545458 : 0x383C3C43;
    p.fill = 0xFF3291FF;
    p.accent = dark ? 0xFF3291FF : 0xFF0066D6;
    p.good = dark ? 0xFF30D158 : 0xFF248A3D;
    p.warn = dark ? 0xFFFFB867 : 0xFF8A4200;
    p.danger = dark ? 0xFFFF9A92 : 0xFFB3261E;
    p.track = dark ? 0xFF3A3A3C : 0xFFE3E3E8;
    p.rowPress = dark ? 0xFF3A3A3C : 0xFFD1D1D6;
    return p;
}

static D2D1_COLOR_F color(uint32_t c)
{
    return D2D1::ColorF(((c >> 16) & 255) / 255.f, ((c >> 8) & 255) / 255.f, (c & 255) / 255.f, (c >> 24) / 255.f);
}

void Gfx::init(ID2D1Factory1 *f, IDWriteFactory *w)
{
    factory = f;
    dw = w;
    D2D1_STROKE_STYLE_PROPERTIES p = D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
    f->CreateStrokeStyle(p, nullptr, 0, &round);
}

static ID2D1StrokeStyle *dashed_style;

void Gfx::begin(ID2D1DeviceContext *c)
{
    if (dc != c) {
        if (solid) solid->Release();
        solid = nullptr;
        dc = c;
        dc->CreateSolidColorBrush(D2D1::ColorF(0), &solid);
    }
    lenses.clear();
    overs.clear();
}

ID2D1SolidColorBrush *Gfx::brush(uint32_t c)
{
    solid->SetColor(color(c));
    return solid;
}

void Gfx::fill_round(float l, float t, float r, float b, float rad, uint32_t c)
{
    rad = fminf(rad, fminf(r - l, b - t) / 2);
    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(l, t + oy, r, b + oy), rad, rad), brush(c));
}

void Gfx::fill_round4(float l, float t, float r, float b, float tr, float br, uint32_t c)
{
    float h = b - t;
    tr = fminf(tr, h / 2);
    br = fminf(br, h / 2);
    ID2D1PathGeometry *g = geometry();
    ID2D1GeometrySink *s;
    g->Open(&s);
    t += oy;
    b += oy;
    s->BeginFigure(D2D1::Point2F(l + tr, t), D2D1_FIGURE_BEGIN_FILLED);
    s->AddLine(D2D1::Point2F(r - tr, t));
    if (tr > 0) s->AddArc(D2D1::ArcSegment(D2D1::Point2F(r, t + tr), D2D1::SizeF(tr, tr), 0, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    s->AddLine(D2D1::Point2F(r, b - br));
    if (br > 0) s->AddArc(D2D1::ArcSegment(D2D1::Point2F(r - br, b), D2D1::SizeF(br, br), 0, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    s->AddLine(D2D1::Point2F(l + br, b));
    if (br > 0) s->AddArc(D2D1::ArcSegment(D2D1::Point2F(l, b - br), D2D1::SizeF(br, br), 0, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    s->AddLine(D2D1::Point2F(l, t + tr));
    if (tr > 0) s->AddArc(D2D1::ArcSegment(D2D1::Point2F(l + tr, t), D2D1::SizeF(tr, tr), 0, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    s->EndFigure(D2D1_FIGURE_END_CLOSED);
    s->Close();
    s->Release();
    dc->FillGeometry(g, brush(c));
    g->Release();
}

void Gfx::fill_circle(float cx, float cy, float r, uint32_t c)
{
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy + oy), r, r), brush(c));
}

void Gfx::line(float x0, float y0, float x1, float y1, float w, uint32_t c, bool dashed)
{
    if (dashed && !dashed_style) {
        float dashes[] = {1.5f, 2.5f};
        D2D1_STROKE_STYLE_PROPERTIES p = D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                                     D2D1_LINE_JOIN_ROUND, 10, D2D1_DASH_STYLE_CUSTOM);
        factory->CreateStrokeStyle(p, dashes, 2, &dashed_style);
    }
    dc->DrawLine(D2D1::Point2F(x0, y0 + oy), D2D1::Point2F(x1, y1 + oy), brush(c), w, dashed ? dashed_style : round);
}

ID2D1PathGeometry *Gfx::geometry()
{
    ID2D1PathGeometry *g = nullptr;
    factory->CreatePathGeometry(&g);
    return g;
}

IDWriteTextFormat *Gfx::format(float size, int weight)
{
    static std::map<std::pair<int, int>, IDWriteTextFormat *> cache;
    auto key = std::make_pair((int)lroundf(size * 10), weight);
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    static const wchar_t *family = nullptr;      // 繁體系統有正黑體；簡體系統通常只有雅黑
    if (!family) {
        family = L"Microsoft YaHei UI";
        IDWriteFontCollection *fonts = nullptr;
        UINT32 index;
        BOOL found = FALSE;
        if (SUCCEEDED(dw->GetSystemFontCollection(&fonts)) && SUCCEEDED(fonts->FindFamilyName(L"Microsoft JhengHei UI", &index, &found)) && found)
            family = L"Microsoft JhengHei UI";
        if (fonts) fonts->Release();
        trace("字型：%ls", family);
    }
    IDWriteTextFormat *f = nullptr;
    dw->CreateTextFormat(family, nullptr, (DWRITE_FONT_WEIGHT)weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"zh-tw", &f);
    if (f) f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    cache[key] = f;
    return f;
}

static IDWriteTextLayout *layout(IDWriteFactory *dw, IDWriteTextFormat *f, const std::wstring &s, float width = 4096)
{
    IDWriteTextLayout *l = nullptr;
    dw->CreateTextLayout(s.c_str(), (UINT32)s.size(), f, width, 4096, &l);
    return l;
}

void Gfx::text(const std::wstring &s, float x, float cy, float size, uint32_t c, int weight, Align a, ID2D1Brush *b)
{
    IDWriteTextLayout *l = layout(dw, format(size * dp, weight), s);
    if (!l) return;
    DWRITE_TEXT_METRICS m;
    l->GetMetrics(&m);
    float left = a == CENTER ? x - m.width / 2 : a == RIGHT ? x - m.width : x;
    dc->DrawTextLayout(D2D1::Point2F(left, cy + oy - m.height / 2), l, b ? b : brush(c), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
    l->Release();
}

float Gfx::text_width(const std::wstring &s, float size, int weight)
{
    IDWriteTextLayout *l = layout(dw, format(size * dp, weight), s);
    if (!l) return 0;
    DWRITE_TEXT_METRICS m;
    l->GetMetrics(&m);
    l->Release();
    return m.width;
}

float Gfx::para(const std::wstring &s, float x, float top, float width, float size, uint32_t c, bool draw)
{
    IDWriteTextLayout *l = layout(dw, format(size * dp, 400), s, width);
    if (!l) return 0;
    l->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    DWRITE_TEXT_RANGE all = {0, (UINT32)s.size()};
    (void)all;
    l->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, size * dp * 1.45f, size * dp * 1.1f);
    DWRITE_TEXT_METRICS m;
    l->GetMetrics(&m);
    if (draw) dc->DrawTextLayout(D2D1::Point2F(x, top + oy), l, brush(c));
    l->Release();
    return m.height;
}

// ---------------------------------------------------------------- 圖示：APP 的向量圖（24 × 24），簡單的路徑解析

struct IconDef { const char *path; bool fill; float stroke; };
static const IconDef ICONS[IC_COUNT] = {
    {"M5,6h14a2.5,2.5 0 0 1 2.5,2.5v7a2.5,2.5 0 0 1 -2.5,2.5h-14a2.5,2.5 0 0 1 -2.5,-2.5v-7a2.5,2.5 0 0 1 2.5,-2.5zM6.5,10h0.01M9.8,10h0.01M13.2,10h0.01M16.5,10h0.01M8,14h8", false, 1.7f},
    {"M8.5,6h7a2.5,2.5 0 0 1 2.5,2.5v7a2.5,2.5 0 0 1 -2.5,2.5h-7a2.5,2.5 0 0 1 -2.5,-2.5v-7a2.5,2.5 0 0 1 2.5,-2.5zM9.5,3v3M14.5,3v3M9.5,18v3M14.5,18v3M3,9.5h3M3,14.5h3M18,9.5h3M18,14.5h3", false, 1.7f},
    {"M9.3,2.5h5.4a2.8,2.8 0 0 1 2.8,2.8v13.4a2.8,2.8 0 0 1 -2.8,2.8h-5.4a2.8,2.8 0 0 1 -2.8,-2.8v-13.4a2.8,2.8 0 0 1 2.8,-2.8zM10.5,18.5h3", false, 1.7f},
    {"M4.5,4.5h15a2,2 0 0 1 2,2v9a2,2 0 0 1 -2,2h-15a2,2 0 0 1 -2,-2v-9a2,2 0 0 1 2,-2zM8.5,21h7M12,17.5v3.5", false, 1.7f},
    {"M12,9a3,3 0 1 1 0,6a3,3 0 1 1 0,-6M12,2.5v3M12,18.5v3M2.5,12h3M18.5,12h3M5.3,5.3l2.1,2.1M16.6,16.6l2.1,2.1M5.3,18.7l2.1,-2.1M16.6,7.4l2.1,-2.1", false, 1.9f},
    {"M4,18l5,-9l4,5l3,-4l4,8z", true, 0},
    {"M6,3l12,9l-5.5,1.2l2.5,6.8l-2.5,1l-2.6,-6.6l-3.9,3.6z", true, 0},
    {"M12,3l7,2.8v5.7c0,4.4 -2.9,8.1 -7,9.5c-4.1,-1.4 -7,-5.1 -7,-9.5v-5.7z", false, 1.8f},
    {"M10,14l4,-4M8.2,11.8l-1.6,1.6a3,3 0 0 0 4.2,4.2l1.6,-1.6M15.8,12.2l1.6,-1.6a3,3 0 0 0 -4.2,-4.2l-1.6,1.6", false, 1.8f},
    {"M13,3l-7.5,10.5h6l-1,7.5l7.5,-10.5h-6z", false, 1.8f},
    {"M7,18.5h10a4,4 0 0 0 0.6,-7.95a5.75,5.75 0 0 0 -11.1,1.2a3.4,3.4 0 0 0 0.5,6.75zM12,10v6M9.5,13.5l2.5,2.5l2.5,-2.5", false, 1.7f},
    {"M12,3.5l8.5,4.5l-8.5,4.5l-8.5,-4.5zM3.5,12.2l8.5,4.5l8.5,-4.5M3.5,16.2l8.5,4.5l8.5,-4.5", false, 1.7f},
    {"M6.5,12h11", false, 1.5f},
    {"M7.5,7.5l9,9M16.5,7.5l-9,9", false, 1.5f},
    {"M9.5,5.5l6.5,6.5l-6.5,6.5", false, 2.2f},
    {"M5.5,12.5l4.2,4.2l8.8,-9.4", false, 2.6f},
    {"M9,3v4.5M15,3v4.5M6.5,7.5h11v3.5a5.5,5.5 0 0 1 -11,0zM12,16.5v4.5", false, 1.8f},
    {"M12,2.5c-4,0 -7,3 -7,7v5a7,7 0 0 0 14,0v-5c0,-4 -3,-7 -7,-7zM12,6v3.5", false, 1.8f},
};

static ID2D1PathGeometry *parse(ID2D1Factory1 *f, const char *d, bool fill)
{
    ID2D1PathGeometry *g = nullptr;
    f->CreatePathGeometry(&g);
    ID2D1GeometrySink *s;
    g->Open(&s);
    s->SetFillMode(D2D1_FILL_MODE_WINDING);
    float x = 0, y = 0, sx = 0, sy = 0;
    bool open = false;
    char cmd = 0;
    const char *p = d;
    auto num = [&]() { while (*p == ',' || *p == ' ') p++; char *e; float v = strtof(p, &e); p = e; return v; };
    auto more = [&]() { while (*p == ',' || *p == ' ') p++; return *p && (isdigit((unsigned char)*p) || *p == '-' || *p == '.'); };
    auto begin = [&]() {
        if (open) s->EndFigure(D2D1_FIGURE_END_OPEN);
        s->BeginFigure(D2D1::Point2F(x, y), fill ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
        open = true;
        sx = x;
        sy = y;
    };
    while (*p) {
        if (isalpha((unsigned char)*p)) cmd = *p++;
        else if (!more()) { p++; continue; }
        bool rel = islower((unsigned char)cmd);
        switch (tolower(cmd)) {
        case 'm': { float a = num(), b = num(); x = rel ? x + a : a; y = rel ? y + b : b; begin(); cmd = rel ? 'l' : 'L'; break; }
        case 'l': { float a = num(), b = num(); x = rel ? x + a : a; y = rel ? y + b : b; s->AddLine(D2D1::Point2F(x, y)); break; }
        case 'h': { float a = num(); x = rel ? x + a : a; s->AddLine(D2D1::Point2F(x, y)); break; }
        case 'v': { float a = num(); y = rel ? y + a : a; s->AddLine(D2D1::Point2F(x, y)); break; }
        case 'c': {
            float v[6];
            for (float &k : v) k = num();
            if (rel) for (int i = 0; i < 6; i += 2) { v[i] += x; v[i + 1] += y; }
            s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(v[0], v[1]), D2D1::Point2F(v[2], v[3]), D2D1::Point2F(v[4], v[5])));
            x = v[4];
            y = v[5];
            break;
        }
        case 'a': {
            float rx = num(), ry = num(), rot = num(), large = num(), sweep = num(), a = num(), b = num();
            x = rel ? x + a : a;
            y = rel ? y + b : b;
            s->AddArc(D2D1::ArcSegment(D2D1::Point2F(x, y), D2D1::SizeF(rx, ry), rot,
                                       sweep != 0 ? D2D1_SWEEP_DIRECTION_CLOCKWISE : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,
                                       large != 0 ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
            break;
        }
        case 'z':
            if (open) s->EndFigure(D2D1_FIGURE_END_CLOSED);
            open = false;
            x = sx;
            y = sy;
            break;
        default: p++;
        }
    }
    if (open) s->EndFigure(D2D1_FIGURE_END_OPEN);
    s->Close();
    s->Release();
    return g;
}

void Gfx::icon(Icon id, float cx, float cy, float size, uint32_t c, float)
{
    static ID2D1PathGeometry *cache[IC_COUNT];
    if (!cache[id]) cache[id] = parse(factory, ICONS[id].path, ICONS[id].fill);
    D2D1_MATRIX_3X2_F old;
    dc->GetTransform(&old);
    float k = size / 24;
    dc->SetTransform(D2D1::Matrix3x2F::Scale(k, k) * D2D1::Matrix3x2F::Translation(cx - size / 2, cy + oy - size / 2) * old);
    if (ICONS[id].fill) dc->FillGeometry(cache[id], brush(c));
    else dc->DrawGeometry(cache[id], brush(c), ICONS[id].stroke, round);
    dc->SetTransform(old);
}
