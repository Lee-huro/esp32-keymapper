// 液態玻璃控件，從 APP 的 LiquidSwitch、LiquidSlider、LiquidTabs、SlideToConfirm 移植（數值相同，觸控換成滑鼠）。
#include "app.h"

static uint32_t alpha(uint32_t c, float a) { return (c & 0xFFFFFF) | (uint32_t)lroundf(255 * sat(a) * (c >> 24) / 255.f) << 24; }

// ================================================================ 開關（controls/Switch.tsx）

struct Switch : Widget {
    static constexpr float TW = 137, TH = 60, KW = 81, KH = 51, PAD = (TH - KH) / 2, SCALE = 1.55f;
    bool on, pressed = false, moved = false, dragging = false;
    float drag_pos = 0, down_x = 0, start_pos = 0, trail_x = 0, u = 1, mx = 0, my = 0, travel = TW - KW - PAD * 2, dp = 1;
    long trail_t = 0;
    Spring pos, press;
    std::function<void(bool)> cb;

    void dims(Gfx &g) { dp = g.dp; u = 28 * g.dp / TH; mx = 10 * g.dp; my = 7 * g.dp; }
    float width(Gfx &g) override { dims(g); return TW * u + 2 * mx; }
    float height(Gfx &g, float) override { dims(g); return TH * u + 2 * my; }

    void set(bool v) { if (v == on) return; on = v; if (cb) cb(v); }

    bool advance(float dt) override {
        float target = dragging ? drag_pos : on ? 1 : 0;
        bool travelling = !dragging && fabsf(pos.x - target) > .08f;   // 滑過軌道時也膨脹
        bool a = dragging ? spring_step(pos, target, 40, 1, dt) : spring_step(pos, target, 15, .7f, dt);
        bool b = spring_step(press, pressed || travelling ? 1 : 0, PRESS_W, PRESS_Z, dt);
        return a || b;
    }

    void paint(Gfx &g) override {
        float l = r.left + mx, t = r.top + my, rr = l + TW * u, b = t + TH * u, rad = TH * u / 2;
        g.fill_round(l, t, rr, b, rad, g.pal.track);
        g.fill_round(l, t, rr, b, rad, alpha(g.pal.fill, pos.x));
        Lens L;
        lens_press(L, press.x, KW, KH, KW * SCALE, KH * SCALE, 1, u, KH * SCALE / 120);
        L.radius = fminf(L.hx, L.hy) - 1;            // 一直是膠囊
        L.cx = l + (PAD + KW / 2 + pos.x * travel) * u;
        L.cy = t + TH * u / 2;
        g.glass(L);
    }

    bool down(float x, float, long t) override {
        pressed = true;
        moved = false;
        down_x = trail_x = x;
        trail_t = t;
        start_pos = on ? 1 : 0;
        return true;
    }
    void move(float x, float, long t) override {
        if (t - trail_t > 80) { trail_x = x; trail_t = t; }
        float dx = x - down_x;
        if (!moved && fabsf(dx) < 4 * dp) return;
        moved = dragging = true;
        drag_pos = sat(start_pos + dx / (travel * u));
    }
    void up(float x, float, long t) override {
        pressed = false;
        if (!moved) { dragging = false; set(!on); return; }
        long span = t - trail_t;
        float speed = span > 0 && span <= 160 ? (x - trail_x) / span / dp : 0;   // 甩：每毫秒 0.11 dp 以上
        bool next = fabsf(speed) >= .11f ? speed > 0 : drag_pos > .5f;
        dragging = false;
        set(next);
    }
    void cancel() override { pressed = dragging = false; }
};

Widget *make_switch(bool on, std::function<void(bool)> changed)
{
    Switch *s = new Switch();
    s->on = on;
    s->pos.x = on ? 1 : 0;
    s->cb = std::move(changed);
    return s;
}

// ================================================================ 滑桿（controls/RangeSlider.tsx）

struct Slider : Widget {
    static constexpr float TRACK = 32, LW = 245, LH = 120, RW = 132, RH = 68, LEAD = 22;
    int steps = 100, value = 0;
    bool pressed = false, moved = false;
    float down_x = 0, start = 0, stretch = 0, u = 1, mx = 0, dp = 1;
    Spring shown, press;
    std::function<void(int)> live;
    std::function<void()> done;

    float height(Gfx &g, float) override { dp = g.dp; u = 10 * g.dp / TRACK; mx = 20 * g.dp; return LH * u + 10 * g.dp; }
    float length() { return fmaxf(1, r.right - r.left - 2 * mx); }

    void set(int v) {
        v = v < 0 ? 0 : v > steps ? steps : v;
        if (v == value) return;
        value = v;
        if (live) live(v);
    }

    bool advance(float dt) override {
        float f = value / (float)steps;
        bool moving = spring_step(shown, f, 30, 1, dt);
        float speed = shown.v * length() / u;        // 設計單位／秒
        float s = clampf(speed * 9e-5f, -.04f, .04f);
        stretch += (s - stretch) * fminf(1, dt * 18);
        bool pressing = spring_step(press, pressed ? 1 : 0, PRESS_W, PRESS_Z, dt);
        return moving || pressing || fabsf(stretch) > 1e-4f;
    }

    void paint(Gfx &g) override {
        float cy = (r.top + r.bottom) / 2, th = TRACK * u, l = r.left + mx, rr = r.right - mx;
        g.fill_round(l, cy - th / 2, rr, cy + th / 2, th / 2, g.pal.track);
        float end = fmaxf(l + th, l + shown.x * length());
        g.fill_round(l, cy - th / 2, end, cy + th / 2, th / 2, g.pal.fill);
        Lens L;
        lens_press(L, press.x, RW, RH, LW, LH, 1, u, 1);
        float pc = sat(press.x), len = length(), inset = L.hx * (1 - .44f * pc);
        float x = fminf(len - inset, fmaxf(inset, shown.x * len - LEAD * u * pc));
        L.cx = l + x + stretch * -60 * u;
        L.cy = cy;
        L.stretchX = 1 + fabsf(stretch);
        L.stretchY = 1 - fabsf(stretch) * .45f;
        g.glass(L);
    }

    bool down(float x, float, long) override {
        pressed = true;
        moved = false;
        down_x = x;
        start = value / (float)steps;
        return true;
    }
    void move(float x, float, long) override {
        float dx = x - down_x;
        if (!moved) {
            if (fabsf(dx) < 4 * dp) return;
            moved = true;
            down_x = x;
            dx = 0;
        }
        set((int)lroundf((start + dx / length()) * steps));
    }
    void up(float x, float, long) override {
        pressed = false;
        if (!moved) {                                // 點在軌道上（不是圓鈕）：跳過去
            float glass = r.left + mx + shown.x * length();
            if (fabsf(x - glass) > RW * u / 2 + 8 * dp) set((int)lroundf((x - r.left - mx) / length() * steps));
        }
        if (done) done();
    }
    void cancel() override { pressed = false; }
};

Widget *make_slider(int steps, int value, std::function<void(int)> live, std::function<void()> done)
{
    Slider *s = new Slider();
    s->steps = steps;
    s->value = value;
    s->shown.x = value / (float)steps;
    s->live = std::move(live);
    s->done = std::move(done);
    return s;
}

void slider_set(Widget *w, int value)
{
    Slider *s = static_cast<Slider *>(w);
    s->value = std::clamp(value, 0, s->steps);
    s->shown = {s->value / (float)s->steps, 0};
    s->stretch = 0;
}

// ================================================================ 分段選擇（glass-tabs.tsx）

struct Tabs : Widget {
    static constexpr float UNITS = 80, OPTICS = UNITS * 1.35f / 120, TRAVEL_W = .12f, TRAVEL_H = .35f;
    std::vector<std::wstring> names;
    int selected = 0;
    bool pressed = false, dragging = false, placed = false, has_drag = false;
    float drag_x = 0, down_x = 0, m = 0, pad = 0, dp = 1;
    Spring mx_, mw, press;
    std::function<void(int)> pick;

    void dims(Gfx &g) { dp = g.dp; m = 8 * g.dp; pad = 3 * g.dp; }
    float width(Gfx &g) override { dims(g); return 54 * g.dp * names.size() + 2 * m; }
    float height(Gfx &g, float) override { dims(g); return 34 * g.dp + 2 * m; }
    float item_w() { return (r.right - r.left - 2 * (m + pad)) / names.size(); }
    float center(int i) { return r.left + m + pad + item_w() * (i + .5f); }
    int nearest(float x) {
        int best = 0;
        for (int i = 1; i < (int)names.size(); i++) if (fabsf(center(i) - x) < fabsf(center(best) - x)) best = i;
        return best;
    }

    bool advance(float dt) override {
        float gx = center(selected), gw = item_w();
        if (has_drag) gx = clampf(drag_x, center(0), center((int)names.size() - 1));
        if (!placed) { mx_.x = gx; mw.x = gw; placed = true; }
        float w = has_drag ? 40 : 14, z = has_drag ? .999f : .75f;
        bool a = spring_step(mx_, gx, w, z, dt), b = spring_step(mw, gw, w, z, dt);
        bool traveling = !has_drag && fabsf(mx_.x - gx) > gw * .06f;   // 還沒到：保持透明
        bool c = spring_step(press, pressed || traveling ? 1 : 0, PRESS_W, PRESS_Z, dt);
        return a || b || c;
    }

    void labels(Gfx &g, bool top) {
        float cy = (r.top + r.bottom) / 2;
        for (int i = 0; i < (int)names.size(); i++) {
            bool on = i == selected;
            g.text(names[i], center(i), cy, 14, top || on ? g.pal.text : g.pal.sub, on ? 700 : 400, CENTER);
        }
    }

    void paint(Gfx &g) override {
        float h = r.bottom - r.top - 2 * m;
        g.fill_round(r.left + m, r.top + m, r.right - m, r.bottom - m, h / 2, g.pal.track);
        labels(g, false);
        if (!placed) return;
        float p = clampf(press.x, -.12f, 1.15f), pc = sat(press.x), mh = h - 2 * pad, unit = mh / UNITS;
        Lens L;
        L.hx = mw.x / 2 * (1 + TRAVEL_W * p);
        L.hy = mh / 2 * (1 + TRAVEL_H * p);
        L.cx = mx_.x;
        L.cy = (r.top + r.bottom) / 2;
        L.radius = fminf(L.hx, L.hy) - .5f;
        L.bevel = lerpf(UNITS * .42f, 62 * OPTICS, pc) * unit;
        L.refract = lerpf(6, 37, pc) * OPTICS * lerpf(.06f, 1, pc) * unit;
        L.mag = .12f * pc;
        L.disp = .12f * pc;
        L.frost = 1 - pc;
        L.rim = .55f * lerpf(.04f, 1, pc);
        L.inner = .1f * pc;
        L.topRefl = .3f * pc;
        L.caustic = .08f * pc;
        L.shadow = .12f * lerpf(.55f, 1, pc) * pc;
        L.shadowSoft = 34 * OPTICS * lerpf(.6f, 1, pc) * unit;
        L.shadowOff = 22 * OPTICS * lerpf(.5f, 1, pc) * unit;
        uint32_t hl = g.pal.dark ? 0xFF636366 : 0xFFFFFFFF;
        L.frostCenter = hl;
        L.frostEdge = hl == 0xFFFFFFFF ? 0xFFE9EBEF : hl;
        g.glass(L);
        if (L.frost > .02f) {                        // 霧面膠囊上的文字：裁成透鏡的形狀
            g.over([this, &g, L]() {
                ID2D1RoundedRectangleGeometry *clip = nullptr;
                float cy = L.cy + g.oy;              // L 是內容座標
                g.factory->CreateRoundedRectangleGeometry(D2D1::RoundedRect(D2D1::RectF(L.cx - L.hx, cy - L.hy, L.cx + L.hx, cy + L.hy), L.radius, L.radius), &clip);
                g.dc->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), clip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), sat(L.frost)), nullptr);
                labels(g, true);
                g.dc->PopLayer();
                clip->Release();
            });
        }
    }

    bool down(float x, float, long) override {
        down_x = x;
        dragging = false;
        pressed = nearest(x) == selected;            // 按在目前的選項上：原地打開
        return true;
    }
    void move(float x, float, long) override {
        if (!dragging) {
            if (fabsf(x - down_x) < 4 * dp) return;
            dragging = pressed = true;
        }
        drag_x = x;
        has_drag = true;
    }
    void up(float x, float, long) override {
        int k = nearest(dragging && has_drag ? drag_x : x);
        pressed = dragging = has_drag = false;
        if (k != selected) { selected = k; if (pick) pick(k); }
    }
    void cancel() override { pressed = dragging = has_drag = false; }
};

Widget *make_tabs(std::vector<std::wstring> names, int selected, std::function<void(int)> pick)
{
    Tabs *t = new Tabs();
    t->names = std::move(names);
    t->selected = selected;
    t->pick = std::move(pick);
    return t;
}

void tabs_set(Widget *w, std::vector<std::wstring> names, int selected)
{
    Tabs *t = (Tabs *)w;
    if (t->names.size() != names.size()) t->placed = false;
    t->names = std::move(names);
    t->selected = selected;
}

// ================================================================ 滑動確認（glass-slide-to-confirm.tsx）

struct SlideImpl : Slide {
    static constexpr float UNITS = 80, OPTICS = UNITS * 1.35f / 120;
    std::wstring label, pending, ok;
    int state = 0;                                   // 0 平常，1 執行中，2 完成
    Spring x, tail, swell, press, collapse, spin, dissolve, morph, popX, popY;
    bool dragging = false, locked = false, arrived = false, reopening = false, homing = false, greeted = false, nudged = false, thumb_down = false;
    float drag_goal = 0, grab = 0, trail_x = 0, spin_angle = 0, travel = 1, h = 0, pad = 0, d = 0, mx = 0, my = 0, dp = 1;
    long trail_t = 0;
    DWORD last_nudge = GetTickCount(), shimmer0 = GetTickCount();
    // 這一幀的形狀
    float squash = 0, shown = 0, stretchX = 1, stretchY = 1, speed = 0, fade = 1, shift = 0, show = 0, off = 0, lead = 0, over_ = 0;

    float height(Gfx &g, float width) override {
        dp = g.dp;
        h = 56 * dp;
        pad = 4 * dp;
        d = h - 2 * pad;
        mx = 16 * dp;
        my = 14 * dp;
        travel = fmaxf(1, width - 2 * mx - h);
        if (arrived && !dragging) { x.x = tail.x = travel; x.v = tail.v = 0; }
        return h + 2 * my;
    }

    void set_labels(const std::wstring &l, const std::wstring &p, const std::wstring &o) override { label = l; pending = p; ok = o; }
    void success() override { state = 2; if (changed) changed(); }
    void unlock() override {
        state = 0;
        dragging = false;
        if (locked) { arrived = false; reopening = true; }
        if (changed) changed();
    }
    bool done() override { return state == 2; }
    void slide_to_end() override { if (state == 0 && !locked && enabled) { nudged = true; locked = true; } }

    bool advance(float dt) override {
        float goal = locked ? travel : 0;
        if (dragging) goal = drag_goal < 0 ? pad * drag_goal / (d / 2 - drag_goal) : fminf(drag_goal, travel);   // 往起點外拉：越拉越緊
        if (dragging) homing = false;
        bool a = dragging ? spring_step(x, goal, 40, .999f, dt) : homing ? spring_step(x, goal, 22, .75f, dt) : spring_step(x, goal, 14, .75f, dt);
        if (!a) homing = false;
        bool open = dragging || fabsf(x.x - goal) > d * .06f;            // 還沒到：保持透明
        bool b = spring_step(press, open ? 1 : 0, PRESS_W, PRESS_Z, dt);
        bool c = spring_step(tail, x.x, 17, .8f, dt);
        bool e = spring_step(swell, dragging ? 1 : 0, 24, .32f, dt);
        bool moving = a || b || c || e;
        if (locked && !arrived && !reopening && fabsf(x.x - travel) <= d * .06f) {   // 到底：執行
            arrived = nudged = true;
            state = 1;
            if (changed) changed();
            if (confirm) confirm(this);
        }
        bool closing = spring_step(collapse, arrived ? 1 : 0, 13.4f, 1, dt);
        bool freed = false;
        if (reopening && collapse.x <= .09f) { reopening = locked = false; freed = homing = true; }
        bool confirmed = state == 2 && !dragging && collapse.x > .99f;
        if (confirmed && !greeted) { popX.v += 29; popY.v += 18.7f; }
        greeted = confirmed;
        float spin_goal = state == 1 && collapse.x > .6f ? 1.f : 0.f;
        float dissolve_goal = confirmed || (state != 2 && dissolve.x > .5f && collapse.x > .75f) ? 1.f : 0.f;
        bool m1 = spring_step(spin, spin_goal, spin_goal > 0 ? 18 : 40, 1, dt);
        bool m2 = spring_step(dissolve, dissolve_goal, 40, 1, dt);
        bool m3 = spring_step(morph, confirmed ? 1 : 0, 20, 1, dt);
        bool m4 = spring_step(popX, 0, 17, .42f, dt), m5 = spring_step(popY, 0, 12, .34f, dt);
        if (spin.x > .01f) spin_angle = fmodf(spin_angle + dt * 360, 360);
        // 平常時每 4.2 秒推圓鈕一下，提示它可以滑，直到第一次碰它
        if (!nudged && state == 0 && enabled && !dragging && GetTickCount() - last_nudge > 4200) { last_nudge = GetTickCount(); x.v = 8 * d; moving = true; }
        bool shimmering = state == 0 && enabled && collapse.x < .3f;       // 文字上的光一直在跑
        return moving || closing || m1 || m2 || m3 || m4 || m5 || freed || spin.x > .01f || shimmering;
    }

    void write() {
        float p = sat(x.x / travel), c = sat(collapse.x), rr = d / 2;
        off = c * travel;
        float push = dragging ? 0 : fmaxf(0, -x.x);  // 落回起點時撞牆壓扁，手指推只會靠過去
        squash = fminf(.2f, 1.15f * push / d);
        shown = fmaxf(x.x, -(pad + rr * squash));
        speed = sat(fabsf(x.v) / (22 * d));
        lead = fminf(16 * dp, .75f * fminf(pad, fmaxf(0, -shown)));
        over_ = fminf(16 * dp, .78f * fmaxf(0, shown - travel));
        stretchX = (1 + .2f * speed) * (1 - squash) * (1 + .12f * popX.x);
        stretchY = (1 - .12f * speed) * (1 + .6f * squash) * (1 + .12f * popY.x);
        fade = (1 - .7f * p) * (1 - smooth(0, 1 / 3.f, c));
        shift = 12 * dp * p;
    }

    static float rise(float at, float amp, float centre, float reach) { float k = (at - centre) / reach; return amp * expf(-k * k); }

    // 膠囊形，上下兩條長邊照 rise 鼓起（薄膜）
    ID2D1PathGeometry *pill(Gfx &g, float x0, float x1, float top, float bottom, float amp, float centre, float reach) {
        float R = (bottom - top) / 2;
        if (x1 - x0 < 2 * R) x1 = x0 + 2 * R;
        int steps = std::max(2, (int)lroundf((x1 - x0 - 2 * R) / (6 * dp)));
        float a = x0 + R, b = x1 - R, s = rise(a, amp, centre, reach), e = rise(b, amp, centre, reach);
        ID2D1PathGeometry *geo = g.geometry();
        ID2D1GeometrySink *k;
        geo->Open(&k);
        float oy = g.oy;
        k->BeginFigure(D2D1::Point2F(a, top - s + oy), D2D1_FIGURE_BEGIN_FILLED);
        for (int i = 1; i <= steps; i++) { float at = a + (b - a) * i / steps; k->AddLine(D2D1::Point2F(at, top - rise(at, amp, centre, reach) + oy)); }
        k->AddArc(D2D1::ArcSegment(D2D1::Point2F(b, bottom + e + oy), D2D1::SizeF(R, R + e), 0, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
        for (int i = steps - 1; i >= 0; i--) { float at = a + (b - a) * i / steps; k->AddLine(D2D1::Point2F(at, bottom + rise(at, amp, centre, reach) + oy)); }
        k->AddArc(D2D1::ArcSegment(D2D1::Point2F(a, top - s + oy), D2D1::SizeF(R, R + s), 0, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
        k->EndFigure(D2D1_FIGURE_END_CLOSED);
        k->Close();
        k->Release();
        return geo;
    }

    void paint(Gfx &g) override {
        write();
        float left = r.left + mx, top = r.top + my, bottom = top + h, rr = d / 2, centre = left + pad + shown + rr;
        float amp = fmaxf(0, swell.x) * .043f * h * (1 + .8f * speed), reach = 1.35f * d / 2;
        // 軌道
        ID2D1PathGeometry *bed = pill(g, left + off - lead, left + travel + h + over_, top, bottom, amp, centre, reach);
        g.dc->FillGeometry(bed, g.brush(g.pal.track));
        bed->Release();
        // 文字：偏暗，一道光每 2 秒從左掃到右
        float tx = left + h + travel / 2 + shift, ty = top + h / 2;
        if (fade > .01f) {
            float wide = g.text_width(label, 16, 500), t = fmodf((GetTickCount() - shimmer0) / 1000.f, 2) / 2;
            float band = 4 * label.size() * dp, at = tx - wide * .75f + wide * 1.5f * t;
            ID2D1Brush *br = nullptr;
            ID2D1GradientStopCollection *stops = nullptr;
            ID2D1LinearGradientBrush *lg = nullptr;
            if (enabled) {
                auto col = [&](uint32_t c) { return D2D1::ColorF(((c >> 16) & 255) / 255.f, ((c >> 8) & 255) / 255.f, (c & 255) / 255.f, fade); };
                D2D1_GRADIENT_STOP s[3] = {{0, col(g.pal.sub)}, {.5f, col(g.pal.text)}, {1, col(g.pal.sub)}};
                g.dc->CreateGradientStopCollection(s, 3, &stops);
                g.dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(at - band, 0), D2D1::Point2F(at + band, 0)), stops, &lg);
                br = lg;
            }
            g.text(label, tx, ty, 16, alpha(g.pal.sub, fade), 500, CENTER, br);
            if (lg) lg->Release();
            if (stops) stops->Release();
        }
        // 狀態文字：在收起的軌道左邊
        float c1 = sat(collapse.x);
        const std::wstring &status = state == 1 ? pending : state == 2 || reopening ? ok : label;
        if (state != 0 || reopening) {
            if (c1 > .4f) g.text(status, left + off - lead - 12 * dp, ty, 16, alpha(g.pal.text, smooth(.4f, 1, c1)), 500, RIGHT);
        }
        // 填充：從起點到尾巴，再一條越拉越細的橋接到圓鈕
        float back = fminf(0, shown + rr * squash);
        float tail_at = fmaxf(0, tail.x - off - back), head_at = fmaxf(0, shown - off - back), gap = head_at - tail_at;
        float out = fmaxf(tail_at, head_at) - .5f;
        show = lerpf(sat(press.x), 1, sat(out / (6 * dp)));
        if (show >= .01f) {
            float fx = left + pad + off + back, ft = top + pad, fb = ft + d, lift = amp * .8f, oy = g.oy;
            ID2D1PathGeometry *fill;
            if (gap > .5f) {
                float a = fx + tail_at + rr, b = fx + head_at + rr, waist = fminf(.2f * gap, .74f * rr), mid = (a + b) / 2;
                fill = g.geometry();
                ID2D1GeometrySink *k;
                fill->Open(&k);
                int steps = std::max(1, (int)lroundf((a - fx - rr) / (6 * dp)));
                float s0 = rise(fx + rr, lift, centre, reach), eb = rise(b, lift, centre, reach), ea = rise(a, lift, centre, reach);
                k->BeginFigure(D2D1::Point2F(fx + rr, ft - s0 + oy), D2D1_FIGURE_BEGIN_FILLED);
                for (int i = 1; i <= steps; i++) { float at = fx + rr + (a - fx - rr) * i / steps; k->AddLine(D2D1::Point2F(at, ft - rise(at, lift, centre, reach) + oy)); }
                k->AddBezier(D2D1::BezierSegment(D2D1::Point2F(mid, ft + waist + oy), D2D1::Point2F(mid, ft + waist + oy), D2D1::Point2F(b, ft - eb + oy)));
                k->AddArc(D2D1::ArcSegment(D2D1::Point2F(b, fb + eb + oy), D2D1::SizeF(rr, rr + eb), 0, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                k->AddBezier(D2D1::BezierSegment(D2D1::Point2F(mid, fb - waist + oy), D2D1::Point2F(mid, fb - waist + oy), D2D1::Point2F(a, fb + ea + oy)));
                for (int i = steps - 1; i >= 0; i--) { float at = fx + rr + (a - fx - rr) * i / steps; k->AddLine(D2D1::Point2F(at, fb + rise(at, lift, centre, reach) + oy)); }
                k->AddArc(D2D1::ArcSegment(D2D1::Point2F(fx + rr, ft - s0 + oy), D2D1::SizeF(rr, rr + s0), 0, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                k->EndFigure(D2D1_FIGURE_END_CLOSED);
                k->Close();
                k->Release();
            } else {
                fill = pill(g, fx, fx + fmaxf(tail_at, head_at) + d, ft, fb, lift, centre, reach);
            }
            g.dc->FillGeometry(fill, g.brush(alpha(g.pal.fill, show)));
            if (fade > .01f) {                       // 填充蓋住的文字是白色
                g.dc->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), fill), nullptr);
                g.text(label, tx, ty, 16, alpha(0xFFFFFFFF, fade * sat(show)), 500, CENTER);
                g.dc->PopLayer();
            }
            fill->Release();
        }
        // 圓鈕：一片玻璃，平常是白色霧面，拖動時透明，完成時溶成主色
        float pc = sat(press.x), p = clampf(press.x, -.12f, 1.15f), unit = d / UNITS;
        Lens L;
        L.cx = centre;
        L.cy = top + h / 2;
        L.hx = rr * (1 + .12f * p) * stretchX;
        L.hy = rr * (1 + .12f * p) * stretchY;
        L.radius = fminf(L.hx, L.hy) - .5f;
        L.bevel = lerpf(UNITS * .42f, 62 * OPTICS, pc) * unit;
        L.refract = lerpf(6, 37, pc) * OPTICS * lerpf(.06f, 1, pc) * unit;
        L.mag = .12f * pc;
        L.disp = .12f * pc;
        L.frost = 1 - pc;
        L.rim = .55f * lerpf(.04f, 1, pc);
        L.inner = .1f * pc;
        L.topRefl = .3f * pc;
        L.caustic = .08f * pc;
        L.shadow = .12f * lerpf(.55f, 1, pc);        // 白色圓鈕平常也有一點投影
        L.shadowSoft = 34 * OPTICS * lerpf(.6f, 1, pc) * unit;
        L.shadowOff = 22 * OPTICS * lerpf(.5f, 1, pc) * unit;
        L.frostCenter = mix_argb(0xFFFFFFFF, g.pal.fill, dissolve.x);
        L.frostEdge = mix_argb(0xFFE9EBEF, g.pal.fill, dissolve.x);
        g.glass(L);
        // 圓鈕上的記號：箭頭彎成勾；執行中換成轉圈
        uint32_t ink = mix_argb(0xFF1D1D1F, 0xFFFFFFFF, fmaxf(pc * sat(show), dissolve.x));
        float cx = L.cx, cy = L.cy + g.oy;           // L 是內容座標，畫的時候要加上捲動
        float k = morph.x, sp = spin.x, ang = spin_angle;
        g.over([&g, cx, cy, k, sp, ang, ink, this]() {
            static const float CHEVRON[6] = {9.5f, 5.5f, 16, 12, 9.5f, 18.5f}, CHECK[6] = {4.5f, 12.75f, 10.5f, 18.75f, 19.5f, 5.25f};
            float size = 22 * dp, s = size / 24, x0 = cx - size / 2, y0 = cy - size / 2;
            auto P = [&](int i) { return D2D1::Point2F(x0 + lerpf(CHEVRON[i], CHECK[i], k) * s, y0 + lerpf(CHEVRON[i + 1], CHECK[i + 1], k) * s); };
            if (sp < .99f) {
                ID2D1PathGeometry *geo = g.geometry();
                ID2D1GeometrySink *sk;
                geo->Open(&sk);
                sk->BeginFigure(P(0), D2D1_FIGURE_BEGIN_HOLLOW);
                sk->AddLine(P(2));
                sk->AddLine(P(4));
                sk->EndFigure(D2D1_FIGURE_END_OPEN);
                sk->Close();
                sk->Release();
                g.dc->DrawGeometry(geo, g.brush(alpha(ink, 1 - sat(sp))), 2.4f * s, g.round);
                geo->Release();
            }
            if (sp > .01f) {
                float R = 9 * s, a0 = ang * 3.14159265f / 180, a1 = a0 + 290 * 3.14159265f / 180;
                ID2D1PathGeometry *geo = g.geometry();
                ID2D1GeometrySink *sk;
                geo->Open(&sk);
                sk->BeginFigure(D2D1::Point2F(cx + R * cosf(a0), cy + R * sinf(a0)), D2D1_FIGURE_BEGIN_HOLLOW);
                sk->AddArc(D2D1::ArcSegment(D2D1::Point2F(cx + R * cosf(a1), cy + R * sinf(a1)), D2D1::SizeF(R, R), 0, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_LARGE));
                sk->EndFigure(D2D1_FIGURE_END_OPEN);
                sk->Close();
                sk->Release();
                g.dc->DrawGeometry(geo, g.brush(alpha(ink, sat(sp))), 2.4f * s, g.round);
                geo->Release();
            }
        });
    }

    bool on_thumb(float at) { float l = r.left + mx + pad + x.x; return at >= l - 10 * dp && at <= l + d + 10 * dp; }
    void commit() { locked = true; dragging = false; }

    bool down(float px, float, long t) override {
        thumb_down = false;
        if (state == 2 && collapse.x > .9f) {        // 完成後點圓鈕停止
            thumb_down = fabsf(px - (r.left + mx + pad + x.x + d / 2)) < d;
            return thumb_down;
        }
        if (!enabled || locked || state != 0 || !on_thumb(px)) return false;   // 只有圓鈕能開始滑
        nudged = dragging = true;
        grab = px - x.x;
        drag_goal = trail_x = x.x;
        trail_t = t;
        return true;
    }
    void move(float px, float, long t) override {
        if (!dragging) return;
        drag_goal = px - grab;
        if (t - trail_t > 80) { trail_x = drag_goal; trail_t = t; }
        if (drag_goal >= travel) commit();           // 到底就算，不必等放開
    }
    void up(float, float, long t) override {
        if (thumb_down) {
            thumb_down = false;
            if (state == 2) { if (stop) stop(); unlock(); }
            return;
        }
        if (!dragging) return;
        float way = clampf(drag_goal, 0, travel) / travel;
        long span = t - trail_t;
        float sp = span > 0 && span <= 160 ? (drag_goal - trail_x) / span / dp : 0;   // dp／毫秒
        if (way >= .9f || (way >= .5f && sp >= .6f)) commit(); else dragging = false;
    }
    void cancel() override { thumb_down = dragging = false; }
};

Slide *make_slide(const std::wstring &label, const std::wstring &pending, const std::wstring &ok, bool done)
{
    SlideImpl *s = new SlideImpl();
    s->label = label;
    s->pending = pending;
    s->ok = ok;
    if (done) {
        s->state = 2;
        s->locked = s->arrived = s->greeted = s->nudged = true;
        s->collapse.x = s->dissolve.x = s->morph.x = 1;
    }
    return s;
}
