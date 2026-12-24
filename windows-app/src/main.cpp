// 視窗、繪圖和版面。
//
// 每一幀分三步：
//   1. Direct2D 把整個畫面（底、卡片、文字、控件的軌道）畫到一張貼圖；
//   2. Direct3D 把這張貼圖拷到螢幕，再用像素著色器畫每一片玻璃：讀貼圖算折射、色散、霧面、亮邊（APP 的 AGSL 照搬成 HLSL）；
//   3. Direct2D 在玻璃上面畫圓鈕的記號、霧面膠囊上的字。
// 著色器在執行時用系統的 d3dcompiler_47.dll 編譯，失敗時改畫簡化版（霧面加亮邊）。
#include "app.h"
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <dbt.h>
#include <windowsx.h>
#include <cwchar>
#include <stdarg.h>

#ifndef D3DCOMPILE_OPTIMIZATION_LEVEL3
#define D3DCOMPILE_OPTIMIZATION_LEVEL3 (1 << 15)
#endif

// ================================================================ 記錄

static wchar_t log_path[MAX_PATH];

void trace(const char *f, ...)
{
    if (!log_path[0]) return;
    char buf[1024];
    SYSTEMTIME t;
    GetLocalTime(&t);
    int n = snprintf(buf, sizeof buf, "%02d:%02d:%02d.%03d ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list a;
    va_start(a, f);
    n += vsnprintf(buf + n, sizeof buf - n - 2, f, a);
    va_end(a);
    if (n > (int)sizeof buf - 2) n = sizeof buf - 2;
    buf[n++] = '\r';
    buf[n++] = '\n';
    HANDLE h = CreateFileW(log_path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD w;
    WriteFile(h, buf, n, &w, nullptr);
    CloseHandle(h);
}

static LONG WINAPI crashed(EXCEPTION_POINTERS *e)
{
    HMODULE base = GetModuleHandleW(nullptr);
    void *at = e->ExceptionRecord->ExceptionAddress;
    trace("當機：例外 0x%08lX，位置 %p（程式內偏移 0x%llX）", e->ExceptionRecord->ExceptionCode, at,
          (unsigned long long)((char *)at - (char *)base));
    wchar_t msg[512];
    _snwprintf(msg, 511, L"程式發生錯誤（0x%08lX），即將關閉。\n\n請把這個檔案傳給開發者：\n%ls", e->ExceptionRecord->ExceptionCode, log_path);
    msg[511] = 0;
    MessageBoxW(nullptr, msg, L"CHY 鍵鼠映射", MB_ICONERROR);
    return EXCEPTION_EXECUTE_HANDLER;
}

// ================================================================ 玻璃著色器

static const char GLASS_HLSL[] = R"(
cbuffer L : register(b0) {
  float4 bounds; float2 view; float2 center; float2 hs; float2 stretch;
  float radius; float bevel; float bendPx; float disp;
  float mag; float frost; float rim; float inner;
  float topRefl; float caustic; float px; float shadow;
  float shadowSoft; float shadowOff; float pad0; float pad1;
  float4 fc; float4 fe;
};
Texture2D scene : register(t0);
SamplerState sm : register(s0);
struct V { float4 pos : SV_Position; float2 p : TEXCOORD0; };
V vs(uint id : SV_VertexID) {
  float2 uv = float2(id & 1, id >> 1);
  V o; o.p = lerp(bounds.xy, bounds.zw, uv);
  o.pos = float4(o.p.x / view.x * 2 - 1, 1 - o.p.y / view.y * 2, 0, 1);
  return o;
}
float box(float2 q, float2 h, float r) { float2 a = abs(q) - h + r; return length(max(a, 0)) + min(max(a.x, a.y), 0) - r; }
float ss(float a, float b, float x) { float t = saturate((x - a) / (b - a)); return t * t * (3 - 2 * t); }
float3 gam(float3 v) { return pow(saturate(v), 0.4545); }
float4 src(float2 local) { return scene.SampleLevel(sm, (center - hs + local) / view, 0); }
float4 ps(V i) : SV_Target {
  float2 q = (i.p - center) / stretch;
  float d = box(q, hs, radius);
  float2 dir = normalize(float2(box(q + float2(1, 0), hs, radius) - d, box(q + float2(0, 1), hs, radius) - d) + 1e-5);
  float bv = max(bevel, 1);
  float t = pow(saturate(-d / bv), 0.7142857);
  float depth = saturate(1 - sqrt(max(0, 1 - (1 - t) * (1 - t))));
  float edge = 1 - ss(0, bv * 0.35, -d);
  float2 base = hs + q * (1 - mag);
  float2 refr = -dir * bendPx * pow(edge, 1.6);
  float k = disp * 0.35;
  float4 g = src(base + refr);
  float3 c = float3(src(base + refr * (1 + k)).r, g.g, src(base + refr * (1 - k)).b);
  float a = g.a;
  c = lerp(c, lerp(fc.rgb, fe.rgb, pow(depth, 1.6)), frost); a = lerp(a, 1, frost);
  float nx = q.x / hs.x, ny = q.y / hs.y;
  c *= gam(float3(1, 1, 1) - float3(1, 1, 0.72) * (ss(0.75, -0.05, ny) * (1 - nx * 0.12) * topRefl * 0.6 + topRefl * 0.066));
  float up = saturate(-dir.y), left = saturate(-dir.x), right = saturate(dir.x), down = saturate(dir.y);
  c *= gam((1 - ss(-bv * 0.19, -bv * 0.024, d) * (up + left * 0.6 + right * 0.3 + down * 0.15) * inner * 2.2).xxx);
  c *= gam((1 - ss(-bv * 0.73, -bv * 0.13, d) * left * inner * 2).xxx);
  float e = (d + bv * 0.45) / (bv * 0.26);
  c *= gam((1 - exp(-e * e) * (right * 0.9 + up * 0.5 + left * 0.4 + down * 0.3) * inner * 1.5).xxx);
  float3 rc = lerp(float3(1, 1, 1), lerp(float3(0.82, 0.9, 1.08), float3(1.2, 0.95, 0.78), ss(0.1, -0.5, nx)), down * 0.6);
  rc = lerp(rc, float3(0.12, 0.6, 1.2), left * 0.85);
  float rw = max(px * 1.1, 1); float yy = q.y / (30 * px);
  float light = right * right * exp(-yy * yy) * 0.9 + down * down * 0.2 + left * left * 0.55 + up * up * 0.45;
  float3 add = rc * ss(rw * 1.6, 0, abs(d + rw * 1.8)) * light * rim + float3(1, 0.92, 0.86) * ss(0.72, 0.98, depth) * down * caustic;
  c += add; a = saturate(a + max(add.r, max(add.g, add.b)));
  float cover = saturate(0.5 - d);
  float4 lens = float4(min(c, a.xxx) * cover, a * cover);
  float sd = box(i.p - center - float2(0, shadowOff * 0.4), hs * stretch, radius);
  float soft = max(shadowSoft * 0.5, 1);
  float sh = shadow * (1 - ss(-soft, soft, sd));
  return lens + float4(0, 0, 0, sh) * (1 - lens.a);
}
)";

struct LensCB {
    float bounds[4], view[2], center[2], hs[2], stretch[2];
    float radius, bevel, bendPx, disp, mag, frost, rim, inner, topRefl, caustic, px, shadow, shadowSoft, shadowOff, pad0, pad1;
    float fc[4], fe[4];
};

typedef HRESULT(WINAPI *CompileFn)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO *, ID3DInclude *, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob **, ID3DBlob **);

// ================================================================ 視窗和繪圖資源

static HWND hwnd;
static float dp = 1;
static bool capsule;
static RECT capture_window;
static const int CAPSULE_W = 196, CAPSULE_H = 44;
static ID3D11Device *dev;
static ID3D11DeviceContext *ctx;
static IDXGISwapChain1 *swap;
static ID2D1Factory1 *d2f;
static ID2D1Device *d2dev;
static ID2D1DeviceContext *dc;
static IDWriteFactory *dwf;
static ID3D11Texture2D *scene_tex;
static ID3D11ShaderResourceView *scene_srv;
static ID2D1Bitmap1 *scene_bmp, *back_bmp;
static ID3D11Texture2D *back_tex;
static ID3D11RenderTargetView *back_rtv;
static ID3D11VertexShader *vs;
static ID3D11PixelShader *ps;
static ID3D11Buffer *cb;
static ID3D11BlendState *blend;
static ID3D11SamplerState *sampler;
static ID3D11RasterizerState *raster;
static int W, H;
static Gfx g;

static void release_targets()
{
    if (dc) dc->SetTarget(nullptr);
    if (ctx) ctx->OMSetRenderTargets(0, nullptr, nullptr);
    for (IUnknown **p : {(IUnknown **)&scene_bmp, (IUnknown **)&back_bmp, (IUnknown **)&scene_srv, (IUnknown **)&scene_tex,
                         (IUnknown **)&back_rtv, (IUnknown **)&back_tex})
        if (*p) { (*p)->Release(); *p = nullptr; }
}

static void make_targets()
{
    release_targets();
    swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void **)&back_tex);
    dev->CreateRenderTargetView(back_tex, nullptr, &back_rtv);
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = W;
    td.Height = H;
    td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    dev->CreateTexture2D(&td, nullptr, &scene_tex);
    dev->CreateShaderResourceView(scene_tex, nullptr, &scene_srv);
    D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    IDXGISurface *s;
    scene_tex->QueryInterface(__uuidof(IDXGISurface), (void **)&s);
    dc->CreateBitmapFromDxgiSurface(s, &bp, &scene_bmp);
    s->Release();
    bp.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
    back_tex->QueryInterface(__uuidof(IDXGISurface), (void **)&s);
    dc->CreateBitmapFromDxgiSurface(s, &bp, &back_bmp);
    s->Release();
}

static bool init_gpu()
{
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, 3, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
    if (FAILED(hr)) hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels, 3, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
    if (FAILED(hr)) return false;
    IDXGIDevice *xd;
    dev->QueryInterface(__uuidof(IDXGIDevice), (void **)&xd);
    IDXGIAdapter *ad;
    xd->GetAdapter(&ad);
    IDXGIFactory2 *xf;
    ad->GetParent(__uuidof(IDXGIFactory2), (void **)&xf);
    DXGI_SWAP_CHAIN_DESC1 sd = {};
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    hr = xf->CreateSwapChainForHwnd(dev, hwnd, &sd, nullptr, nullptr, &swap);
    if (FAILED(hr)) { sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL; hr = xf->CreateSwapChainForHwnd(dev, hwnd, &sd, nullptr, nullptr, &swap); }
    xf->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
    xf->Release();
    ad->Release();
    if (FAILED(hr)) { xd->Release(); return false; }
    D2D1_FACTORY_OPTIONS fo = {};
    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &fo, (void **)&d2f);
    d2f->CreateDevice(xd, &d2dev);
    xd->Release();
    d2dev->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc);
    dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown **)&dwf);
    g.init(d2f, dwf);

    // 玻璃著色器
    HMODULE m = LoadLibraryW(L"d3dcompiler_47.dll");
    CompileFn compile = m ? (CompileFn)GetProcAddress(m, "D3DCompile") : nullptr;
    if (compile) {
        ID3DBlob *vb = nullptr, *pb = nullptr, *err = nullptr;
        UINT opt = D3DCOMPILE_OPTIMIZATION_LEVEL3;
        if (SUCCEEDED(compile(GLASS_HLSL, sizeof GLASS_HLSL - 1, "glass", nullptr, nullptr, "vs", "vs_4_0", opt, 0, &vb, &err)) &&
            SUCCEEDED(compile(GLASS_HLSL, sizeof GLASS_HLSL - 1, "glass", nullptr, nullptr, "ps", "ps_4_0", opt, 0, &pb, &err))) {
            dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), nullptr, &vs);
            dev->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), nullptr, &ps);
        } else if (err) {
            trace("玻璃著色器編譯失敗：%.*s", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer());
        }
        for (ID3DBlob *b : {vb, pb, err}) if (b) b->Release();
    } else {
        trace("找不到 d3dcompiler_47.dll，玻璃改用簡化畫法");
    }
    D3D11_BUFFER_DESC bd = {sizeof(LensCB), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    dev->CreateBuffer(&bd, nullptr, &cb);
    D3D11_BLEND_DESC bl = {};
    bl.RenderTarget[0].BlendEnable = TRUE;
    bl.RenderTarget[0].SrcBlend = bl.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bl.RenderTarget[0].DestBlend = bl.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    bl.RenderTarget[0].BlendOp = bl.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bl.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    dev->CreateBlendState(&bl, &blend);
    D3D11_SAMPLER_DESC sa = {};
    sa.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sa.AddressU = sa.AddressV = sa.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sa.MaxLOD = D3D11_FLOAT32_MAX;
    dev->CreateSamplerState(&sa, &sampler);
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.ScissorEnable = TRUE;                     // 每片玻璃各自裁掉標題列以上
    dev->CreateRasterizerState(&rd, &raster);
    return true;
}

static void draw_lenses()
{
    if (g.lenses.empty() || !vs || !ps) return;
    D3D11_VIEWPORT vp = {0, 0, (float)W, (float)H, 0, 1};
    ctx->OMSetRenderTargets(1, &back_rtv, nullptr);
    ctx->RSSetViewports(1, &vp);
    ctx->RSSetState(raster);
    float factor[4] = {};
    ctx->OMSetBlendState(blend, factor, 0xFFFFFFFF);
    ctx->IASetInputLayout(nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ctx->VSSetShader(vs, nullptr, 0);
    ctx->PSSetShader(ps, nullptr, 0);
    ctx->VSSetConstantBuffers(0, 1, &cb);
    ctx->PSSetConstantBuffers(0, 1, &cb);
    ctx->PSSetShaderResources(0, 1, &scene_srv);
    ctx->PSSetSamplers(0, 1, &sampler);
    for (const Lens &L : g.lenses) {
        if (L.hx < 1 || L.hy < 1) continue;
        LensCB c = {};
        float ex = L.hx * L.stretchX + L.shadowSoft + 4 * dp, ey = L.hy * L.stretchY + L.shadowSoft + L.shadowOff + 4 * dp;
        c.bounds[0] = L.cx - ex; c.bounds[1] = L.cy - ey; c.bounds[2] = L.cx + ex; c.bounds[3] = L.cy + ey;
        c.view[0] = (float)W; c.view[1] = (float)H;
        c.center[0] = L.cx; c.center[1] = L.cy;
        c.hs[0] = L.hx; c.hs[1] = L.hy;
        c.stretch[0] = L.stretchX; c.stretch[1] = L.stretchY;
        c.radius = L.radius; c.bevel = L.bevel; c.bendPx = L.refract; c.disp = L.disp; c.mag = L.mag; c.frost = sat(L.frost);
        c.rim = L.rim; c.inner = L.inner; c.topRefl = L.topRefl; c.caustic = L.caustic; c.px = dp;
        c.shadow = L.shadow > .003f ? fminf(1, L.shadow) : 0; c.shadowSoft = L.shadowSoft; c.shadowOff = L.shadowOff;
        for (int i = 0; i < 3; i++) {
            c.fc[i] = ((L.frostCenter >> (16 - 8 * i)) & 255) / 255.f;
            c.fe[i] = ((L.frostEdge >> (16 - 8 * i)) & 255) / 255.f;
        }
        D3D11_RECT clip = {0, (LONG)L.clipTop, W, H};
        ctx->RSSetScissorRects(1, &clip);
        ctx->UpdateSubresource(cb, 0, nullptr, &c, 0, 0);
        ctx->Draw(4, 0);
    }
    ID3D11ShaderResourceView *none = nullptr;
    ctx->PSSetShaderResources(0, 1, &none);
}

// 沒有著色器時的簡化玻璃：霧面加亮邊
static void fallback_lenses()
{
    if (vs && ps) return;
    for (const Lens &L : g.lenses) {
        float hx = L.hx * L.stretchX, hy = L.hy * L.stretchY;
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(L.cx - hx, L.cy - hy, L.cx + hx, L.cy + hy), L.radius, L.radius);
        uint32_t c = L.frostCenter;
        dc->PushAxisAlignedClip(D2D1::RectF(0, L.clipTop, (float)W, (float)H), D2D1_ANTIALIAS_MODE_ALIASED);
        dc->FillRoundedRectangle(rr, g.brush((c & 0xFFFFFF) | (uint32_t)(255 * fmaxf(.25f, sat(L.frost))) << 24));
        dc->DrawRoundedRectangle(rr, g.brush(0x99FFFFFF), dp);
        dc->PopAxisAlignedClip();
    }
}

// ================================================================ 設定（登錄檔）

static const wchar_t *REG_KEY = L"Software\\CHY\\KeymapperPC";
static std::wstring cfg_port;
static float cfg_scale = 1;
static float cfg_look_scale = 1;
static float default_scale = 1, default_look_scale = 1;
static std::wstring scale_key;
static bool cfg_block = true;
static unsigned cfg_stop_mods = MOD_CONTROL | MOD_ALT, cfg_stop_vk = VK_F12;   // 結束（和開始）接管的組合鍵

static void load_settings()
{
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_KEY, 0, KEY_READ, &k)) return;
    wchar_t buf[64] = {};
    DWORD size = sizeof buf - 2, v = 0, vs_ = sizeof v;
    if (!RegQueryValueExW(k, L"Port", nullptr, nullptr, (BYTE *)buf, &size)) cfg_port = buf;
    bool have_look_scale = false;
    if (!RegQueryValueExW(k, L"Scale", nullptr, nullptr, (BYTE *)&v, &vs_)) cfg_scale = clampf(v / 1000.f, .25f, 4);
    vs_ = sizeof v;
    if (!RegQueryValueExW(k, L"LookScale", nullptr, nullptr, (BYTE *)&v, &vs_)) { cfg_look_scale = clampf(v / 1000.f, .25f, 4); have_look_scale = true; }
    if (!have_look_scale) cfg_look_scale = cfg_scale;                // 舊版只有一個倍率：先沿用，避免升級即改變行為
    default_scale = cfg_scale;
    default_look_scale = cfg_look_scale;
    vs_ = sizeof v;
    if (!RegQueryValueExW(k, L"BlockSystem", nullptr, nullptr, (BYTE *)&v, &vs_)) cfg_block = v != 0;
    vs_ = sizeof v;
    if (!RegQueryValueExW(k, L"StopKey", nullptr, nullptr, (BYTE *)&v, &vs_) && (v & 0xFF)) {   // 高 16 位 MOD_*，低 8 位 VK
        cfg_stop_mods = (v >> 16) & (MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_WIN);
        cfg_stop_vk = v & 0xFF;
    }
    RegCloseKey(k);
}

static void save_settings()
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, REG_KEY, 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr)) return;
    RegSetValueExW(k, L"Port", 0, REG_SZ, (const BYTE *)cfg_port.c_str(), (DWORD)(cfg_port.size() + 1) * 2);
    DWORD v = (DWORD)lroundf(default_scale * 1000);
    RegSetValueExW(k, L"Scale", 0, REG_DWORD, (const BYTE *)&v, sizeof v);
    v = (DWORD)lroundf(default_look_scale * 1000);
    RegSetValueExW(k, L"LookScale", 0, REG_DWORD, (const BYTE *)&v, sizeof v);
    v = cfg_block;
    RegSetValueExW(k, L"BlockSystem", 0, REG_DWORD, (const BYTE *)&v, sizeof v);
    v = cfg_stop_mods << 16 | cfg_stop_vk;
    RegSetValueExW(k, L"StopKey", 0, REG_DWORD, (const BYTE *)&v, sizeof v);
    RegCloseKey(k);
}

static void save_scales()
{
    if (scale_key.empty()) {
        default_scale = cfg_scale;
        default_look_scale = cfg_look_scale;
        save_settings();
        return;
    }
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, REG_KEY, 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr)) return;
    DWORD values[] = {(DWORD)lroundf(cfg_scale * 1000), (DWORD)lroundf(cfg_look_scale * 1000)};
    RegSetValueExW(k, scale_key.c_str(), 0, REG_BINARY, (const BYTE *)values, sizeof values);
    RegCloseKey(k);
}

// ================================================================ 畫面內容

static const uint32_t BLUE = 0xFF0A84FF, ORANGE = 0xFFFF9F0A, GREEN = 0xFF30D158, INDIGO = 0xFF5E5CE6, GRAY = 0xFF8E8E93;

static Slide *slide;
static Widget *port_tabs, *scale_slider, *look_scale_slider, *block_switch, *mode_tabs;
// 手機系統：按下後到板子回報新模式前顯示「切換中」；10 秒還沒變就放棄（板子沒收到或存檔失敗）
static const std::vector<std::wstring> MODE_NAMES = {L"Android", L"iPhone"};
static int mode_pending = -1;
static DWORD mode_pending_at;
static bool mode_failed;
static std::vector<Widget *> pages[3], bar_widgets;   // 每一頁的控件（內容座標）；標題列上的（視窗座標）
static int page;                                        // 0 控制、1 燒錄、2 更新
static Spring page_pos;                                 // 換頁動畫，跟著 page 走
static Widget *page_tabs;
static bool active_bar;                                 // 按住的控件在標題列上
static bool win_active = true, mouse_tracking;
struct CapButton { D2D1_RECT_F r{}; Spring hover, press; bool hot = false, down = false; };
static CapButton caps[2];                               // 標題列右邊：0 縮小、1 關閉
// 燒錄頁
static bool fboard_b = true;
static Widget *fboard_tabs, *fport_tabs, *fprogress, *fhelp;
static Slide *fslide;
static std::vector<PortInfo> fports;
static std::vector<std::wstring> fport_names;
static std::wstring fport_choice;                       // 空 = 自動
static flash::State fs;
static int fs_last = flash::IDLE;
static DWORD flist_tried;
static std::vector<std::wstring> port_names;    // 分段選擇裡的串口（第 0 個是「自動」）
static BoardStatus st;
static unsigned cfg_pending;
static DWORD cfg_pending_at, cfg_failed_at;
static Spring scrolls[3];
static float scroll_targets[3], content_hs[3];
static Widget *active;
static bool dark;
static POINT saved_cursor;

static std::wstring fmt(const wchar_t *f, ...)
{
    wchar_t buf[256];
    va_list a;
    va_start(a, f);
    _vsnwprintf(buf, 255, f, a);
    va_end(a);
    buf[255] = 0;
    return buf;
}

static int scale_step(float s) { return (int)lroundf(logf(s / .25f) / logf(16) * 100); }
static float step_scale(int k) { return .25f * powf(16, k / 100.f); }
static void kick();
static void open_scale_edit(bool mouse, const D2D1_RECT_F &bounds);
static void finish_scale_edit(bool save);

static void load_game_scales(const BoardStatus &s)
{
    if (!s.board) return;
    std::wstring key = s.cfg_id && s.board_id ? fmt(L"Scale.%012llX.%u", (unsigned long long)s.board_id, s.cfg_id) : L"";
    if (key == scale_key) return;
    finish_scale_edit(true);
    if (active == scale_slider || active == look_scale_slider) {
        save_scales();
        ReleaseCapture();
    }
    scale_key = std::move(key);
    cfg_scale = default_scale;
    cfg_look_scale = default_look_scale;
    DWORD values[2], size = sizeof values;
    if (!scale_key.empty() && !RegGetValueW(HKEY_CURRENT_USER, REG_KEY, scale_key.c_str(), RRF_RT_REG_BINARY, nullptr, values, &size)
        && size == sizeof values) {
        cfg_scale = clampf(values[0] / 1000.f, .25f, 4);
        cfg_look_scale = clampf(values[1] / 1000.f, .25f, 4);
    }
    slider_set(scale_slider, scale_step(cfg_scale));
    slider_set(look_scale_slider, scale_step(cfg_look_scale));
    io::set_scales(cfg_scale, cfg_look_scale);
}

static void refresh_ports()
{
    std::vector<PortInfo> all = list_ports();
    port_names = {L"自動"};
    for (auto &p : all) if (p.likely && port_names.size() < 4) port_names.push_back(p.name);
    for (auto &p : all) if (!p.likely && port_names.size() < 4) port_names.push_back(p.name);
    int sel = 0;
    if (!cfg_port.empty()) {
        auto it = std::find(port_names.begin(), port_names.end(), cfg_port);
        if (it == port_names.end()) { if (port_names.size() >= 4) port_names.pop_back(); port_names.push_back(cfg_port); sel = (int)port_names.size() - 1; }
        else sel = (int)(it - port_names.begin());
    }
    fports = all;
    fport_names = {L"自動"};
    for (auto &p : all) if (p.rom && fport_names.size() < 4) fport_names.push_back(p.name);
    for (auto &p : all) if (p.likely && !p.rom && fport_names.size() < 4) fport_names.push_back(p.name);
    for (auto &p : all) if (!p.likely && fport_names.size() < 4) fport_names.push_back(p.name);
    auto fit = std::find(fport_names.begin(), fport_names.end(), fport_choice);
    if (fit == fport_names.end()) fport_choice.clear();
    int fsel = fport_choice.empty() ? 0 : (int)(fit - fport_names.begin());
    if (fport_tabs) tabs_set(fport_tabs, fport_names, fsel);
    else fport_tabs = make_tabs(fport_names, fsel, [](int k) { fport_choice = k ? fport_names[k] : L""; flash::reset(); });
    if (port_tabs) tabs_set(port_tabs, port_names, sel);
    else port_tabs = make_tabs(port_names, sel, [](int k) {
        cfg_port = k == 0 ? L"" : port_names[k];
        io::set_port(cfg_port);
        save_settings();
    });
}

// 組合鍵的每一顆鍵（畫鍵帽用）和整串文字（提示用）
static std::wstring vk_name(unsigned vk)
{
    if (vk >= VK_F1 && vk <= VK_F24) return fmt(L"F%u", vk - VK_F1 + 1);
    if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) return std::wstring(1, (wchar_t)vk);
    UINT sc = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC_EX);
    LONG lp = (LONG)((sc & 0xFF) << 16);
    if ((sc & 0xFF00) == 0xE000) lp |= 1 << 24;          // 方向鍵、Insert、Delete 等擴充鍵
    wchar_t buf[64] = {};
    if (sc && GetKeyNameTextW(lp, buf, 63) > 0) return buf;
    return fmt(L"鍵 %u", vk);
}

static std::vector<std::wstring> stop_key_caps()
{
    std::vector<std::wstring> v;
    if (cfg_stop_mods & MOD_CONTROL) v.push_back(L"Ctrl");
    if (cfg_stop_mods & MOD_ALT) v.push_back(L"Alt");
    if (cfg_stop_mods & MOD_SHIFT) v.push_back(L"Shift");
    if (cfg_stop_mods & MOD_WIN) v.push_back(L"Win");
    v.push_back(vk_name(cfg_stop_vk));
    return v;
}

static std::wstring stop_key_text()
{
    std::wstring t;
    for (auto &c : stop_key_caps()) t += (t.empty() ? L"" : L"+") + c;
    return t;
}

static bool hotkey_ok = true;                   // 全域熱鍵註冊成功（失敗 = 被別的程式占用）
static bool key_recording;                      // 正在等使用者按新的組合鍵
static DWORD key_recorded_at;                   // 剛錄完：接下來放開 Alt 時別讓 Windows 打開系統選單

static void register_hotkey()
{
    UnregisterHotKey(hwnd, 1);
    hotkey_ok = RegisterHotKey(hwnd, 1, cfg_stop_mods | MOD_NOREPEAT, cfg_stop_vk);
    io::set_stop_key(cfg_stop_mods, cfg_stop_vk);
    if (!hotkey_ok) trace("註冊熱鍵失敗（mods=%u vk=%u），可能被別的程式占用", cfg_stop_mods, cfg_stop_vk);
}

static void record_key(bool on)
{
    key_recording = on;
    if (on) UnregisterHotKey(hwnd, 1);           // 錄製時現在的組合鍵也要能按得到
    else register_hotkey();
}

// 「結束接管」那一列：點一下開始錄新的組合鍵
struct KeyRow : Widget {
    bool pressed = false;
    float height(Gfx &, float) override { return 0; }
    void paint(Gfx &) override {}
    bool down(float, float, long) override { pressed = true; return true; }
    void up(float x, float y, long) override {
        if (pressed && x >= r.left && x <= r.right && y >= r.top && y <= r.bottom) record_key(!key_recording);
        pressed = false;
    }
    void cancel() override { pressed = false; }
};
static KeyRow *key_row;

// 能點的一塊：有字就是膠囊按鈕（filled = 主色底），沒有字就是清單裡的一列（按下時變色）
struct Tap : Widget {
    std::wstring label;
    bool filled = false, held = false;
    Spring press;
    std::function<void()> click;
    float height(Gfx &, float) override { return 0; }
    bool advance(float dt) override { return spring_step(press, held ? 1 : 0, 30, 1, dt); }
    bool inside(float x, float y) { return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom; }
    bool down(float, float, long) override { held = true; return true; }
    void move(float x, float y, long) override { held = inside(x, y); }
    void up(float x, float y, long) override { if (held && inside(x, y) && click) click(); held = false; }
    void cancel() override { held = false; }
    void paint(Gfx &g) override {
        float p = sat(press.x), rad = (r.bottom - r.top) / 2;
        if (filled) g.fill_round(r.left, r.top, r.right, r.bottom, rad, mix_argb(enabled ? g.pal.fill : g.pal.track, 0xFF000000, .15f * p));
        else if (p > .01f) g.fill_round(r.left, r.top, r.right, r.bottom, label.empty() ? 26 * g.dp : rad, mix_argb(label.empty() ? g.pal.card : g.pal.bg, g.pal.rowPress, p));
        if (!label.empty()) g.text(label, (r.left + r.right) / 2, (r.top + r.bottom) / 2, filled ? 16 : 14,
                                   !filled ? g.pal.accent : enabled ? 0xFFFFFFFF : g.pal.sub, filled ? 600 : 400, CENTER);
    }
};
static Tap *fw_row, *about_row, *update_go, *update_web, *update_later, *game_config;
static Tap *scale_value, *look_scale_value;
static update::State us;
static void update_sync();
static void go_page(int k);

static void pick_game_config()
{
    auto configs = st.configs;
    if (!st.board || !configs || configs->empty()) return;
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    for (const auto &c : *configs) {
        std::wstring label;
        for (wchar_t ch : c.name) { if (ch == L'&') label += L'&'; label += ch; }
        AppendMenuW(menu, MF_STRING | (c.id == st.cfg_id ? MF_CHECKED : MF_UNCHECKED), c.id, label.c_str());
    }
    POINT p;
    GetCursorPos(&p);
    unsigned id = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, p.x, p.y, 0, hwnd, nullptr);
    DestroyMenu(menu);
    if (id && id != st.cfg_id && st.configs == configs) {
        cfg_failed_at = 0;
        cfg_pending = id;
        cfg_pending_at = GetTickCount();
        io::request_config(id);
    }
}

static void capsule_region()
{
    RECT r;
    if (!GetWindowRect(hwnd, &r)) return;
    int w = r.right - r.left, h = r.bottom - r.top;
    HRGN region = CreateRoundRectRgn(0, 0, w + 1, h + 1, h, h);
    if (region && !SetWindowRgn(hwnd, region, TRUE)) DeleteObject(region);
}

static void show_capsule()
{
    MONITORINFO mon = {sizeof mon};
    if (!GetWindowRect(hwnd, &capture_window) ||
        !GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mon)) return;
    int w = (int)lroundf(CAPSULE_W * dp), h = (int)lroundf(CAPSULE_H * dp);
    int edge = (int)lroundf(16 * dp);
    capsule = true;
    if (!SetWindowPos(hwnd, HWND_TOPMOST, mon.rcWork.right - w - edge, mon.rcWork.top + edge, w, h,
                      SWP_NOACTIVATE | SWP_FRAMECHANGED)) {
        capsule = false;
        return;
    }
    capsule_region();
}

static void begin_capture()
{
    if (io::capturing() || us.forced) return;
    finish_scale_edit(true);
    if (key_recording) record_key(false);
    SetForegroundWindow(hwnd);
    GetCursorPos(&saved_cursor);
    io::begin_capture();
    show_capsule();
    RECT rc;
    GetClientRect(hwnd, &rc);
    POINT c = {rc.right / 2, rc.bottom / 2};
    ClientToScreen(hwnd, &c);
    RECT clip = {c.x, c.y, c.x + 1, c.y + 1};
    ClipCursor(&clip);
    SetCursor(nullptr);
    SetTimer(hwnd, 2, 200, nullptr);
}

static void end_capture(bool restore_window = true)
{
    if (!io::capturing()) return;
    io::end_capture();
    KillTimer(hwnd, 2);
    ClipCursor(nullptr);
    if (capsule) {
        capsule = false;
        if (restore_window) {
            SetWindowRgn(hwnd, nullptr, FALSE);
            SetWindowPos(hwnd, HWND_NOTOPMOST, capture_window.left, capture_window.top,
                         capture_window.right - capture_window.left, capture_window.bottom - capture_window.top,
                         SWP_NOACTIVATE | SWP_FRAMECHANGED);
        }
    }
    SetCursorPos(saved_cursor.x, saved_cursor.y);
    if (slide->done()) slide->unlock();
    update_sync();
}

static void build_widgets()
{
    slide = make_slide(L"滑動開始接管", L"正在接管", L"接管中", false);
    slide->confirm = [](Slide *s) {
        begin_capture();
        if (io::capturing()) s->success(); else s->unlock();
    };
    slide->stop = [] { end_capture(); };
    refresh_ports();
    scale_slider = make_slider(100, scale_step(cfg_scale), [](int k) { cfg_scale = step_scale(k); io::set_scale(cfg_scale); }, save_scales);
    look_scale_slider = make_slider(100, scale_step(cfg_look_scale), [](int k) { cfg_look_scale = step_scale(k); io::set_scales(cfg_scale, cfg_look_scale); }, save_scales);
    scale_value = new Tap;
    scale_value->click = [] { open_scale_edit(false, scale_value->r); };
    look_scale_value = new Tap;
    look_scale_value->click = [] { open_scale_edit(true, look_scale_value->r); };
    block_switch = make_switch(cfg_block, [](bool v) { cfg_block = v; io::set_block_system(v); save_settings(); });
    key_row = new KeyRow;
    mode_tabs = make_tabs(MODE_NAMES, 0, [](int k) {
        if (!st.board || st.ios < 0) return;
        if (k == (mode_pending >= 0 ? mode_pending : st.ios)) return;
        mode_pending = k;
        mode_pending_at = GetTickCount();
        mode_failed = false;
        io::request_mode(k == 1);               // 計時器 1 每 0.5 秒重畫，逾時會在畫面上恢復
    });
    fw_row = new Tap;
    fw_row->click = [] { if (fs.state != flash::RUNNING) { fboard_b = true; tabs_set(fboard_tabs, {L"S3-B", L"S3-A"}, 0); } go_page(1); };
    about_row = new Tap;
    about_row->click = [] { if (us.available && fs.state != flash::RUNNING) go_page(2); else update::check(true); };
    game_config = new Tap;
    game_config->click = pick_game_config;
    pages[0] = {game_config, slide, port_tabs, mode_tabs, scale_value, look_scale_value, scale_slider, look_scale_slider,
                block_switch, key_row, about_row, fw_row};
    update_go = new Tap;
    update_go->filled = true;
    update_go->click = [] { update::download(); };
    update_web = new Tap;
    update_web->click = [] { ShellExecuteW(hwnd, L"open", update::url().c_str(), nullptr, nullptr, SW_SHOWNORMAL); };
    update_later = new Tap;
    update_later->label = L"稍後";
    update_later->click = [] { go_page(0); };
    pages[2] = {update_go, update_web, update_later};
}

// 2026121402 → 「2026-12-14 第 2 版」
static std::wstring fw_name(int v)
{
    return v <= 0 ? std::wstring(L"沒有版本號的舊版") : fmt(L"%d-%02d-%02d 第 %d 版", v / 1000000, v / 10000 % 100, v / 100 % 100, v % 100);
}
static bool fw_old() { return st.board && st.fw < update::want_fw(); }

// 卡片：圓角 26，裡面的列之間畫分隔線（從文字開始）
struct Card { float l, t, r, b; };

static void row_icon(float l, float cy, Icon ic, uint32_t color)
{
    g.fill_round(l + 16 * dp, cy - 15 * dp, l + 46 * dp, cy + 15 * dp, 8 * dp, color);
    g.icon(ic, l + 31 * dp, cy, 19 * dp, 0xFFFFFFFF);
}

static void separator(float l, float r, float y) { g.line(l + 58 * dp, y, r, y, fmaxf(1, dp / 3), g.pal.line); }

static float keycap(const std::wstring &s, float right, float cy)
{
    float w = fmaxf(30 * dp, g.text_width(s, 14, 700) + 16 * dp), h = 28 * dp, l = right - w;
    g.fill_round(l, cy - h / 2, right, cy + h / 2, 7 * dp, dark ? 0xFF141416 : 0xFFC7C7CC);
    g.fill_round(l, cy - h / 2, right, cy + h / 2 - 1.5f * dp, 7 * dp, dark ? 0xFF3A3A3C : 0xFFF2F2F5);
    g.text(s, l + w / 2, cy - .75f * dp, 14, g.pal.text, 700, CENTER);
    return l;
}

// 訊號鏈：鍵鼠 → 電腦 → 板子 → 手機。每一段 0 = 不知道（虛線）、1 = 通（綠）、2 = 斷（橘色叉）
static void chain(float l, float r, float top, const int seg[3])
{
    static const wchar_t *NAMES[4] = {L"鍵鼠", L"電腦", L"板子", L"手機"};
    static const Icon ICS[4] = {IC_KEYBOARD, IC_PC, IC_CHIP, IC_PHONE};
    float b = 46 * dp, step = (r - l - b) / 3, mid = top + b / 2;
    for (int i = 0; i < 4; i++) {
        float x = l + i * step, cx = x + b / 2;
        bool on = (i == 0 && seg[0] == 1) || (i > 0 && seg[i - 1] == 1) || (i < 3 && seg[i] == 1);
        g.fill_round(x, top, x + b, top + b, 14 * dp, g.pal.cell2);
        g.icon(ICS[i], cx, mid, 22 * dp, on ? g.pal.text : g.pal.sub);
        g.text(NAMES[i], cx, top + b + 16 * dp, 13, g.pal.sub, 400, CENTER);
        if (i == 3) break;
        float a = x + b + 7 * dp, e = x + step - 7 * dp, m = (a + e) / 2, k = 4.5f * dp;
        if (seg[i] == 2) {
            g.line(m - k, mid - k, m + k, mid + k, 2 * dp, g.pal.warn);
            g.line(m - k, mid + k, m + k, mid - k, 2 * dp, g.pal.warn);
        } else {
            g.line(a, mid, e, mid, 2 * dp, seg[i] == 1 ? g.pal.good : g.pal.ter, seg[i] != 1);
        }
    }
}

static float place(Widget *w, float l, float t, float width)
{
    float h = w->height(g, width);
    w->r = D2D1::RectF(l, t, l + width, t + h);
    return h;
}

// 畫整個畫面（也算出每個控件的位置）。回傳內容高度
static float paint_scene(bool draw)
{
    float pad = 16 * dp, l = pad, r = W - pad, y = 12 * dp;
    bool capturing = io::capturing();
    int mouse_hz, frames;
    io::rates(&mouse_hz, &frames);

    game_config->enabled = st.board && st.configs && !st.configs->empty() && !capturing;
    game_config->r = D2D1::RectF(l, y, r, y + 48 * dp);
    if (draw) {
        float cy = y + 24 * dp;
        g.fill_round(l, y, r, y + 48 * dp, 18 * dp, g.pal.card);
        game_config->paint(g);
        g.text(L"遊戲配置", l + 16 * dp, cy, 15, g.pal.text, 600);
        std::wstring name = st.board ? L"等待配置清單" : L"等待板子";
        if (st.board && !st.cfg_id) name = L"板子尚未提供配置";
        if (st.configs) for (const auto &c : *st.configs) if (c.id == st.cfg_id) { name = c.name; break; }
        if (cfg_pending && GetTickCount() - cfg_pending_at >= 3000) { cfg_pending = 0; cfg_failed_at = GetTickCount(); }
        if (cfg_pending) name = L"切換中…";
        else if (cfg_failed_at && GetTickCount() - cfg_failed_at < 4000) name = L"切換失敗，請結束編輯";
        if (g.text_width(name, 15, 400) > r - l - 132 * dp) {
            while (!name.empty() && g.text_width(name + L"…", 15, 400) > r - l - 132 * dp) name.pop_back();
            name += L"…";
        }
        g.text(name, r - 40 * dp, cy, 15, g.pal.sub, 400, RIGHT);
        g.icon(IC_CHEVRON, r - 20 * dp, cy, 15 * dp, g.pal.sub);
    }
    y += 60 * dp;

    // ---------------- 狀態卡片
    std::wstring title, detail;
    uint32_t dot;
    int seg[3] = {capturing ? 1 : 0, st.board || st.open ? 1 : 2, st.board ? (st.phone ? 1 : 2) : 0};
    if (fs.state == flash::RUNNING) { title = L"正在燒錄"; detail = L"燒錄頁正在用串口，燒完會自動連回"; dot = BLUE; }
    else if (!st.open) { title = L"找不到板子"; detail = L"用 USB 線把板子的 COM 口接到電腦"; dot = g.pal.warn; }
    else if (!st.board) { title = L"板子沒有回應"; detail = st.port + L" 開著，但沒收到板子的狀態。板子可能是舊版韌體"; dot = g.pal.warn; }
    else if (!st.phone) { title = L"手機沒接上"; detail = L"板子已連線（" + st.port + L"），把板子的 USB 口接到手機"; dot = g.pal.warn; }
    else if (capturing) {
        title = L"接管中";
        detail = fmt(L"滑鼠 %d Hz · 每秒送出 %d 幀", mouse_hz, frames);
        if (st.src == 0) detail = L"板子正在用 S3-A 的鍵鼠，電腦送的會被忽略";
        dot = g.pal.good;
    } else {
        title = L"準備就緒";
        detail = st.port + (st.ios == 1 ? std::wstring(L" · iPhone 模式（游標用 AssistiveTouch 指標）")
                            : st.app ? L" · 手機上的懸浮球已開" : L" · 手機上的懸浮球沒開，遊戲游標不會顯示");
        dot = g.pal.good;
    }
    float card_t = y, card_b = y + 158 * dp;
    if (draw) {
        g.fill_round(l, card_t, r, card_b, 26 * dp, g.pal.card);
        g.fill_circle(l + 24 * dp, card_t + 30 * dp, 5 * dp, dot);
        g.text(title, l + 38 * dp, card_t + 30 * dp, 20, g.pal.text, 700);
        g.text(detail, l + 20 * dp, card_t + 56 * dp, 13, g.pal.sub);
        chain(l + 20 * dp, r - 20 * dp, card_t + 78 * dp, seg);
    }
    y = card_b;

    // ---------------- 固件版本校驗：板子的固件太舊才出現，點了到燒錄頁
    fw_row->r = D2D1::RectF(-100, -100, -100, -100);
    if (fw_old() && fs.state != flash::RUNNING) {
        std::wstring s = L"板子上是" + std::wstring(st.fw > 0 ? L" " : L"") + fw_name(st.fw) + L"，需要 " + fw_name(update::want_fw()) + L"。舊固件會讓部分設定沒有作用。點這裡到「燒錄」更新，燒完鍵位會清空，要重新寫入。";
        y += 12 * dp;
        float fh = g.para(s, l + 58 * dp, 0, r - l - 78 * dp, 13, 0, false), ft = y;
        y += 40 * dp + fh + 14 * dp;
        fw_row->r = D2D1::RectF(l, ft, r, y);
        if (draw) {
            g.fill_round(l, ft, r, y, 26 * dp, g.pal.card);
            fw_row->paint(g);
            row_icon(l, ft + 31 * dp, IC_CHIP, ORANGE);
            g.text(L"S3-B 固件要更新", l + 58 * dp, ft + 24 * dp, 16, g.pal.warn, 600);
            g.para(s, l + 58 * dp, ft + 38 * dp, r - l - 78 * dp, 13, g.pal.sub);
        }
    }

    // ---------------- 滑動確認
    slide->enabled = st.open && fs.state != flash::RUNNING;
    if (!st.open && !slide->done()) slide->set_labels(L"先接上板子", L"正在接管", L"接管中");
    else slide->set_labels(L"滑動開始接管", L"正在接管", L"接管中");
    y += 14 * dp;
    y += place(slide, l - 16 * dp, y - 14 * dp, r - l + 32 * dp) - 28 * dp;
    if (draw) slide->paint(g);
    std::wstring hint = capturing ? L"鍵盤滑鼠現在只送到手機。按 " + stop_key_text() + L" 結束接管，滑鼠游標就會回來。"
                                  : L"滑到最右邊開始接管，也可以按 " + stop_key_text() + L"。接管時游標會藏起來，鍵盤滑鼠只送到手機。";
    y += 10 * dp;
    y += g.para(hint, l + 20 * dp, y, r - l - 40 * dp, 13, g.pal.sub, draw) + 4 * dp;

    // ---------------- 連線
    if (draw) g.text(L"連線", l + 20 * dp, y + 30 * dp, 13, g.pal.sub);
    y += 44 * dp;
    float t = y, rowh = 52 * dp;
    float tw = port_tabs->width(g), th = port_tabs->height(g, tw), m = 8 * dp;
    float row1 = t + rowh / 2, row2 = t + rowh * 1.5f, row3 = t + rowh * 2.5f;
    if (draw) g.fill_round(l, t, r, t + rowh * 3, 26 * dp, g.pal.card);
    port_tabs->r = D2D1::RectF(r - 16 * dp + m - tw, row1 - th / 2, r - 16 * dp + m, row1 + th / 2);
    // 手機系統：板子回報了模式才能切換
    if (mode_pending >= 0 && st.board && st.ios == mode_pending) mode_pending = -1;
    if (mode_pending >= 0 && GetTickCount() - mode_pending_at > 10000) { mode_pending = -1; mode_failed = true; }
    bool mode_known = st.board && st.ios >= 0;
    tabs_set(mode_tabs, MODE_NAMES, mode_pending >= 0 ? mode_pending : st.ios == 1);
    float mw = mode_tabs->width(g), mh = mode_tabs->height(g, mw);
    mode_tabs->r = mode_known || mode_pending >= 0 ? D2D1::RectF(r - 16 * dp + m - mw, row3 - mh / 2, r - 16 * dp + m, row3 + mh / 2)
                                                   : D2D1::RectF(-100, -100, -100, -100);
    std::wstring mode_sub = mode_pending >= 0 ? L"切換中，板子正在重新開機…"
                          : mode_failed ? L"板子沒有切換，請再試一次"
                          : st.ios == 1 ? L"iPhone 要先打開「縮放」" : L"";
    if (draw) {
        row_icon(l, row1, IC_CHIP, BLUE);
        g.text(L"板子", l + 58 * dp, row1, 16, g.pal.text);
        port_tabs->paint(g);
        separator(l, r, t + rowh);
        row_icon(l, row2, IC_WAVE, GREEN);
        g.text(L"回報率", l + 58 * dp, row2, 16, g.pal.text);
        g.text(capturing ? fmt(L"滑鼠 %d Hz · %d 幀/秒", mouse_hz, frames) : std::wstring(L"接管時顯示"), r - 16 * dp, row2, 15, g.pal.sub, 400, RIGHT);
        separator(l, r, t + rowh * 2);
        row_icon(l, row3, IC_PHONE, ORANGE);
        if (mode_sub.empty()) g.text(L"手機系統", l + 58 * dp, row3, 16, g.pal.text);
        else {
            g.text(L"手機系統", l + 58 * dp, row3 - 9 * dp, 16, g.pal.text);
            g.text(mode_sub, l + 58 * dp, row3 + 11 * dp, 13, mode_failed && mode_pending < 0 ? g.pal.warn : g.pal.sub);
        }
        if (mode_known || mode_pending >= 0) mode_tabs->paint(g);
        else g.text(st.board ? L"板子韌體太舊" : L"接上板子後可切換", r - 16 * dp, row3, 15, g.pal.sub, 400, RIGHT);
    }
    y = t + rowh * 3 + 8 * dp;
    std::wstring foot = st.open ? L"目前用 " + st.port + L"。自動會試每個 CH34x 和 ESP32 的串口，找到會回報狀態的板子。"
                                : L"自動會試每個 CH34x 和 ESP32 的串口，找到會回報狀態的板子。找不到時可以直接選串口。";
    foot += L"\n手機系統要和接的手機一致，換了之後板子會重新開機（約 2 秒），鍵位會保留。iPhone／iPad 要先在「設定 → 輔助使用 → 縮放」打開縮放，墊底位置在板子的網頁上調。";
    y += g.para(foot, l + 20 * dp, y, r - l - 40 * dp, 13, g.pal.sub, draw);

    // ---------------- 接管
    if (draw) g.text(L"接管", l + 20 * dp, y + 30 * dp, 13, g.pal.sub);
    y += 44 * dp;
    t = y;
    float slider_h = scale_slider->height(g, r - l), r1 = t + 26 * dp;
    look_scale_slider->height(g, r - l);                 // 每個滑桿都要更新自己的縮放；否則新滑桿會用預設尺度畫出超大圓鈕
    float slider_t = t + 34 * dp, look_row = slider_t + slider_h + 24 * dp;
    float look_slider_t = look_row + 8 * dp, row_a = look_slider_t + slider_h - 6 * dp;
    float sw_c = row_a + rowh / 2, key_c = row_a + rowh * 1.5f;
    float bottom = row_a + rowh * 2;
    scale_slider->r = D2D1::RectF(l + 16 * dp - 20 * dp, slider_t, r - 16 * dp + 20 * dp, slider_t + slider_h);
    look_scale_slider->r = D2D1::RectF(l + 16 * dp - 20 * dp, look_slider_t, r - 16 * dp + 20 * dp, look_slider_t + slider_h);
    scale_value->r = D2D1::RectF(r - 88 * dp, r1 - 15 * dp, r - 16 * dp, r1 + 15 * dp);
    look_scale_value->r = D2D1::RectF(r - 88 * dp, look_row - 15 * dp, r - 16 * dp, look_row + 15 * dp);
    float sww = block_switch->width(g), swh = block_switch->height(g, sww);
    block_switch->r = D2D1::RectF(r - 16 * dp + 10 * dp - sww, sw_c - swh / 2, r - 16 * dp + 10 * dp, sw_c + swh / 2);
    if (draw) {
        g.fill_round(l, t, r, bottom, 26 * dp, g.pal.card);
        row_icon(l, r1, IC_CURSOR, ORANGE);
        g.text(L"視角區域倍率", l + 58 * dp, r1, 16, g.pal.text);
        g.fill_round(scale_value->r.left, scale_value->r.top, scale_value->r.right, scale_value->r.bottom, 9 * dp, g.pal.cell2);
        g.text(fmt(L"%.2f×", cfg_scale), r - 52 * dp, r1, 15, g.pal.accent, 600, CENTER);
        scale_slider->paint(g);
        separator(l, r, look_row - 20 * dp);
        row_icon(l, look_row, IC_MOUSE, BLUE);
        g.text(L"滑鼠倍率", l + 58 * dp, look_row, 16, g.pal.text);
        g.fill_round(look_scale_value->r.left, look_scale_value->r.top, look_scale_value->r.right, look_scale_value->r.bottom, 9 * dp, g.pal.cell2);
        g.text(fmt(L"%.2f×", cfg_look_scale), r - 52 * dp, look_row, 15, g.pal.accent, 600, CENTER);
        look_scale_slider->paint(g);
        separator(l, r, row_a);
        row_icon(l, sw_c, IC_SHIELD, INDIGO);
        g.text(L"擋住系統按鍵", l + 58 * dp, sw_c - 9 * dp, 16, g.pal.text);
        g.text(L"Win 鍵、Alt+Tab 不會切走遊戲", l + 58 * dp, sw_c + 11 * dp, 13, g.pal.sub);
        block_switch->paint(g);
        separator(l, r, row_a + rowh);
        row_icon(l, key_c, IC_KEYBOARD, key_recording ? BLUE : GRAY);
        std::wstring sub = key_recording ? L"按下新的組合鍵，Esc 取消"
                         : !hotkey_ok ? L"被別的程式占用，接管前要用滑動開始"
                         : L"點一下更改，也用來開始接管";
        g.text(L"結束接管", l + 58 * dp, key_c - 9 * dp, 16, g.pal.text);
        g.text(sub, l + 58 * dp, key_c + 11 * dp, 13, !key_recording && !hotkey_ok ? g.pal.warn : g.pal.sub);
        if (key_recording) g.text(L"等待按鍵…", r - 16 * dp, key_c, 15, BLUE, 600, RIGHT);
        else {
            auto caps_ = stop_key_caps();
            float x = r - 16 * dp + 6 * dp;
            for (int i = (int)caps_.size() - 1; i >= 0; i--) x = keycap(caps_[i], x - 6 * dp, key_c);
        }
    }
    key_row->r = D2D1::RectF(l, row_a + rowh, r, bottom);
    y = bottom + 8 * dp;
    std::wstring note = L"視角區域倍率用於一般遊戲視角；呼出游標或多功能按鈕後改用滑鼠倍率。兩者都是電腦送出的位移倍率，視角靈敏度仍可在手機 APP 調。鍵位在手機 APP 或板子的網頁上設定。";
    if (!vs || !ps) note += L"\n\n這台電腦編譯不了玻璃著色器，改用簡化的畫法。錯誤記錄在 %TEMP%\\keymapper-pc.log。";
    y += g.para(note, l + 20 * dp, y, r - l - 40 * dp, 13, g.pal.sub, draw);

    // ---------------- 關於
    if (draw) g.text(L"關於", l + 20 * dp, y + 30 * dp, 13, g.pal.sub);
    y += 44 * dp;
    about_row->r = D2D1::RectF(l, y, r, y + rowh);
    if (draw) {
        g.fill_round(l, y, r, y + rowh, 26 * dp, g.pal.card);
        about_row->paint(g);
        row_icon(l, y + rowh / 2, IC_CLOUD, BLUE);
        g.text(L"版本 " APP_VERSION, l + 58 * dp, y + rowh / 2, 16, g.pal.text);
        g.text(us.checking ? L"檢查中…" : us.available ? L"有新版 " + us.version : us.check_failed ? L"讀不到更新資料，點一下重試" : L"已是最新版",
               r - 16 * dp, y + rowh / 2, 15, us.available ? g.pal.accent : g.pal.sub, 400, RIGHT);
    }
    y += rowh + 8 * dp;
    y += g.para(APP_NOTICE, l + 20 * dp, y, r - l - 40 * dp, 13, g.pal.sub, draw);
    return y + 24 * dp;
}

// ================================================================ 更新頁（一定要更新時取代整個畫面）

static float paint_update(bool draw)
{
    float pad = 24 * dp, l = pad, r = W - pad, mid = W / 2.f, y = 36 * dp;
    bool loading = us.state == update::LOADING || us.state == update::RESTART, failed = us.state == update::FAILED;
    if (draw) {
        g.fill_round(mid - 38 * dp, y, mid + 38 * dp, y + 76 * dp, 20 * dp, BLUE);
        g.icon(IC_CLOUD, mid, y + 38 * dp, 44 * dp, 0xFFFFFFFF);
        g.text(us.forced ? L"請先更新程式" : L"有新版程式", mid, y + 110 * dp, 24, g.pal.text, 700, CENTER);
        g.text(L"目前 " APP_VERSION L"　→　最新 " + us.version, mid, y + 140 * dp, 14, g.pal.sub, 400, CENTER);
    }
    y += 164 * dp;
    if (!us.notes.empty()) {
        float h = g.para(us.notes, 0, 0, r - l - 40 * dp, 14, 0, false) + 32 * dp;
        if (draw) {
            g.fill_round(l, y, r, y + h, 26 * dp, g.pal.card);
            g.para(us.notes, l + 20 * dp, y + 16 * dp, r - l - 40 * dp, 14, g.pal.text);
        }
        y += h + 20 * dp;
    }
    if (loading && draw) {
        g.fill_round(l, y, r, y + 6 * dp, 3 * dp, g.pal.track);
        float w = (r - l) * (us.state == update::RESTART ? 1 : sat(us.fraction));
        if (w > .5f) g.fill_round(l, y, l + fmaxf(w, 6 * dp), y + 6 * dp, 3 * dp, g.pal.fill);
    }
    y += 20 * dp;
    update_go->enabled = !loading;
    update_go->label = us.state == update::RESTART ? std::wstring(L"正在重新打開…") : loading ? fmt(L"下載中 %d%%", (int)lroundf(us.fraction * 100)) : failed ? L"重試" : L"更新並重新打開";
    update_go->r = D2D1::RectF(l, y, r, y + 48 * dp);
    if (draw) update_go->paint(g);
    y += 60 * dp;
    update_web->label = us.quark ? L"用夸克網盤下載" : L"用瀏覽器下載";
    std::wstring code = update::url_code(), other = us.quark ? L"。\n也可以用夸克網盤下載，裡面永遠是最新版" + (code.empty() ? L"" : L"，提取碼 " + code) : L"";
    y += g.para(failed ? us.error + other : L"從 chenhaoyue.top 下載，換好後會自己重新打開，設定都會保留。", l + 4 * dp, y, r - l - 8 * dp, 13, failed ? g.pal.danger : g.pal.sub, draw) + 12 * dp;
    float bw = 136 * dp, bh = 36 * dp;
    update_later->enabled = !us.forced && !loading;
    update_web->r = update_later->enabled ? D2D1::RectF(mid - bw - 4 * dp, y, mid - 4 * dp, y + bh) : D2D1::RectF(mid - bw / 2, y, mid + bw / 2, y + bh);
    update_later->r = D2D1::RectF(mid + 4 * dp, y, mid + 4 * dp + bw, y + bh);
    if (draw) { update_web->paint(g); if (update_later->enabled) update_later->paint(g); }
    y += bh + 24 * dp;
    y += g.para(APP_NOTICE, l + 4 * dp, y, r - l - 8 * dp, 13, g.pal.sub, draw);
    return y + 24 * dp;
}


// ================================================================ 標題列（自己畫，不用 Windows 的）

static float bar_h() { return 52 * dp; }
static float page_ox(int p) { return roundf((p - page_pos.x) * W); }

static HWND scale_edit;
static WNDPROC scale_edit_proc;
static bool editing_mouse_scale;

static void finish_scale_edit(bool save)
{
    HWND edit = scale_edit;
    if (!edit) return;
    scale_edit = nullptr;
    if (save) {
        wchar_t text[24];
        int n = GetWindowTextW(edit, text, (int)(sizeof text / sizeof text[0]));
        std::replace(text, text + n, L',', L'.');
        wchar_t *end;
        float value = wcstof(text, &end);
        if (end != text && !*end && value >= .25f && value <= 4.f) {
            float &scale = editing_mouse_scale ? cfg_look_scale : cfg_scale;
            scale = roundf(value * 100) / 100;
            slider_set(editing_mouse_scale ? look_scale_slider : scale_slider, scale_step(scale));
            io::set_scales(cfg_scale, cfg_look_scale);
            save_scales();
        } else MessageBeep(MB_ICONWARNING);
    }
    DestroyWindow(edit);
    kick();
}

static LRESULT CALLBACK scale_edit_window(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_KEYDOWN && (wp == VK_RETURN || wp == VK_ESCAPE)) {
        finish_scale_edit(wp == VK_RETURN);
        SetFocus(hwnd);
        return 0;
    }
    if (msg == WM_KILLFOCUS && h == scale_edit) { finish_scale_edit(true); return 0; }
    if (msg == WM_MOUSEWHEEL) { PostMessageW(hwnd, msg, wp, lp); return 0; }
    return CallWindowProcW(scale_edit_proc, h, msg, wp, lp);
}

static void open_scale_edit(bool mouse, const D2D1_RECT_F &bounds)
{
    finish_scale_edit(true);
    editing_mouse_scale = mouse;
    scale_edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", fmt(L"%.2f", mouse ? cfg_look_scale : cfg_scale).c_str(),
                                 WS_CHILD | WS_VISIBLE | ES_CENTER | ES_AUTOHSCROLL,
                                 (int)lroundf(bounds.left + page_ox(0)), (int)lroundf(bounds.top + bar_h() - scrolls[0].x),
                                 (int)lroundf(bounds.right - bounds.left), (int)lroundf(bounds.bottom - bounds.top),
                                 hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!scale_edit) return;
    scale_edit_proc = (WNDPROC)SetWindowLongPtrW(scale_edit, GWLP_WNDPROC, (LONG_PTR)scale_edit_window);
    SendMessageW(scale_edit, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
    SendMessageW(scale_edit, EM_SETLIMITTEXT, 12, 0);
    SetFocus(scale_edit);
    SendMessageW(scale_edit, EM_SETSEL, 0, -1);
}
static uint32_t alpha(uint32_t c, float a) { return (c & 0xFFFFFF) | (uint32_t)lroundf(((c >> 24) & 255) * sat(a)) << 24; }

static int cap_at(float x, float y)
{
    for (int i = 0; i < 2; i++)
        if (x >= caps[i].r.left && x <= caps[i].r.right && y >= caps[i].r.top && y <= caps[i].r.bottom) return i;
    return -1;
}

static void paint_bar()
{
    float bh = bar_h(), cy = bh / 2;
    g.fill_round(0, 0, (float)W, bh, 0, g.pal.bg);
    // 內容捲上來時才出現的細線（和 iOS 的導覽列一樣）
    float a = page == 2 ? sat(scrolls[2].x / (12 * dp)) : lerpf(sat(scrolls[0].x / (12 * dp)), sat(scrolls[1].x / (12 * dp)), sat(page_pos.x));
    if (a > .01f) g.line(0, bh - .5f, (float)W, bh - .5f, fmaxf(1, dp / 3), alpha(g.pal.line, a));
    uint32_t ink = win_active ? g.pal.text : g.pal.sub;
    g.text(L"CHY 鍵鼠映射", 18 * dp, cy, 14, ink, 600);
    float tw = page_tabs->width(g), th = page_tabs->height(g, tw);
    page_tabs->r = D2D1::RectF(roundf((W - tw) / 2), cy - th / 2, roundf((W - tw) / 2) + tw, cy + th / 2);
    page_tabs->enabled = page != 2;                  // 更新頁不能切走，藏起來
    if (page != 2) page_tabs->paint(g);
    float rad = 14 * dp;
    for (int i = 0; i < 2; i++) {                // 0 縮小、1 關閉：平常只有記號，指上去才浮出圓底
        float cx = W - 14 * dp - rad - (1 - i) * (2 * rad + 6 * dp);
        caps[i].r = D2D1::RectF(cx - rad, cy - rad, cx + rad, cy + rad);
        float hv = sat(caps[i].hover.x), pr = sat(caps[i].press.x);
        uint32_t base = i == 1 ? 0xFFFF453A : g.pal.track;
        if (hv > .01f) g.fill_circle(cx, cy, rad * (1 - .1f * pr), alpha(i == 1 ? mix_argb(base, 0xFFD70015, pr) : mix_argb(base, g.pal.rowPress, pr), hv));
        g.icon(i ? IC_CLOSE : IC_MINUS, cx, cy, 20 * dp, i == 1 ? mix_argb(ink, 0xFFFFFFFF, hv) : ink);
    }
}

static void go_page(int k)
{
    if (k == 2 || page == 2) { page_pos = Spring(); page_pos.x = (float)k; }   // 更新頁直接換，不從別頁滑過去
    page = k;
    if (k != 2) tabs_set(page_tabs, {L"控制", L"燒錄"}, k);
    flash::Firmware fw;
    if (k == 1 && !flash::firmware(true, &fw) && !flash::loading()) { flist_tried = GetTickCount(); flash::load_list(hwnd, false); }
}

static const wchar_t *BROKEN_NEW = L"新版在這台電腦打不開，已經換回原本的版本，可以照常使用。";

// 更新狀態變了、接管或燒錄結束時：一定要更新就換到更新頁。接管中、燒錄中不打斷，結束後才換
static void update_sync()
{
    us = update::state();
    if (!page_tabs) return;
    if (us.forced && page != 2 && !io::capturing() && flash::state().state != flash::RUNNING) {
        if (key_recording) record_key(false);
        trace("版本太舊，一定要更新到 %ls", us.version.c_str());
        go_page(2);
    } else if (!us.available && page == 2) go_page(0);
}

// ================================================================ 燒錄頁

// 要燒哪個串口。自動：下載模式的 USB 口 → 回報狀態的 S3-B → 唯一一個 CH34x／ESP32 串口
static bool flash_target(std::wstring *port, bool *rom, std::wstring *title, std::wstring *why)
{
    *rom = false;
    if (!fport_choice.empty()) {
        *port = fport_choice;
        for (auto &p : fports) if (p.name == fport_choice) *rom = p.rom;
        return true;
    }
    for (auto &p : fports) if (p.rom) { *port = p.name; *rom = true; return true; }
    if (fboard_b && st.board && !st.port.empty()) { *port = st.port; return true; }
    std::vector<std::wstring> c;
    for (auto &p : fports) if (p.likely && !(st.board && p.name == st.port)) c.push_back(p.name);
    if (c.size() == 1) { *port = c[0]; return true; }
    if (c.empty()) {
        *title = L"找不到板子";
        *why = !fboard_b && st.board ? L"現在只接著 S3-B（" + st.port + L"）。用 USB 線把 S3-A 的 COM 口接到電腦"
             : fboard_b ? L"用 USB 線把 S3-B 的 COM 口接到電腦" : L"用 USB 線把 S3-A 的 COM 口接到電腦";
    } else {
        *title = L"有好幾個串口";
        *why = L"在下面的「串口」選要燒的那一個";
    }
    return false;
}

static std::wstring size_text(int n) { return n >= 1 << 20 ? fmt(L"%.1f MB", n / 1048576.0) : fmt(L"%d KB", n / 1024); }

// 進度卡：六個步驟的節點、總進度條、目前在做什麼。沒在燒錄時收起來
struct FlashProgress : Widget {
    Spring show, line, bar, good, bad, pop[flash::STEPS];
    float clock = 0, h_full = 0;
    int last = flash::IDLE;
    flash::State s;

    float height(Gfx &g, float width) override {
        h_full = 136 * g.dp + g.para(s.detail, 0, 0, width - 40 * g.dp, 13, 0, false) + 18 * g.dp;
        return h_full * sat(show.x);
    }
    bool advance(float dt) override {
        s = fs;
        if (s.state == flash::RUNNING && last != flash::RUNNING) {   // 新的一次：從頭開始，不要倒退動畫
            line = bar = good = bad = Spring();
            for (Spring &p : pop) p = Spring();
        }
        last = s.state;
        bool on = s.state != flash::IDLE, m = false;
        m |= spring_step(show, on ? 1 : 0, 13, 1, dt);
        m |= spring_step(line, s.state == flash::DONE ? flash::STEPS - 1 : (float)s.step, 11, 1, dt);
        m |= spring_step(bar, flash::overall(s), 9, 1, dt);
        m |= spring_step(good, s.state == flash::DONE ? 1 : 0, 9, 1, dt);
        m |= spring_step(bad, s.state == flash::FAILED ? 1 : 0, 9, 1, dt);
        for (int i = 0; i < flash::STEPS; i++)
            m |= spring_step(pop[i], s.state == flash::DONE || (s.state != flash::IDLE && i < s.step) ? 1 : 0, 18, .5f, dt);
        if (s.state == flash::RUNNING) { clock += dt; m = true; }
        return m;
    }
    void paint(Gfx &g) override {
        float k = sat(show.x);
        if (k < .01f) return;
        float d = g.dp, l = r.left, t = r.top, rr = r.right, a = k * k;
        g.fill_round(l, t, rr, r.bottom, 26 * d, g.pal.card);
        g.dc->PushAxisAlignedClip(D2D1::RectF(l, t + g.oy, rr, r.bottom + g.oy), D2D1_ANTIALIAS_MODE_ALIASED);
        uint32_t tone = mix_argb(mix_argb(g.pal.fill, GREEN, good.x), 0xFFFF453A, bad.x);
        g.text(s.title, l + 20 * d, t + 28 * d, 16, alpha(g.pal.text, a), 600);
        g.text(fmt(L"%d%%", (int)lroundf(sat(bar.x) * 100)), rr - 20 * d, t + 28 * d, 15, alpha(g.pal.sub, a), 400, RIGHT);
        // 節點和連線
        float cy = t + 68 * d, x0 = l + 34 * d, step = (rr - l - 68 * d) / (flash::STEPS - 1), R = 11 * d;
        g.line(x0, cy, x0 + step * (flash::STEPS - 1), cy, 3 * d, alpha(g.pal.track, a));
        if (line.x > .01f) g.line(x0, cy, x0 + step * clampf(line.x, 0, flash::STEPS - 1), cy, 3 * d, alpha(tone, a));
        for (int i = 0; i < flash::STEPS; i++) {
            float x = x0 + step * i, p = pop[i].x;
            bool current = s.state != flash::DONE && i == s.step, failed = current && s.state == flash::FAILED;
            g.fill_circle(x, cy, R, alpha(g.pal.card, a));
            if (failed) {
                g.fill_circle(x, cy, R, alpha(0xFFFF453A, a));
                g.text(L"!", x, cy - .5f * d, 14, alpha(0xFFFFFFFF, a), 800, CENTER);
            } else if (p > .01f) {                          // 完成：彈出實心圓，勾畫出來
                g.fill_circle(x, cy, R * fmaxf(0, p), alpha(tone, a));
                if (p > .4f) g.icon(IC_CHECK, x, cy, 15 * d * fminf(1.1f, p), alpha(0xFFFFFFFF, a * sat((p - .4f) / .4f)));
            } else if (current) {                           // 進行中：一圈往外擴的光暈
                float ph = fmodf(clock * 1.1f, 1);
                g.fill_circle(x, cy, R + 7 * d * ph, alpha(tone, a * .32f * (1 - ph)));
                g.fill_circle(x, cy, R, alpha(tone, a));
                g.fill_circle(x, cy, R - 3 * d, alpha(g.pal.card, a));
                g.fill_circle(x, cy, 3.5f * d, alpha(tone, a));
            } else {
                g.fill_circle(x, cy, R, alpha(g.pal.track, a));
                g.fill_circle(x, cy, R - 3 * d, alpha(g.pal.card, a));
            }
            bool lit = current || p > .5f;
            g.text(flash::STEP_NAMES[i], x, cy + 25 * d, 12, alpha(lit ? g.pal.text : g.pal.sub, a), lit ? 600 : 400, CENTER);
        }
        // 總進度條；擦除時沒有進度可報，空的那段有一道光來回跑
        float bl = l + 20 * d, br = rr - 20 * d, by = t + 116 * d, bh = 6 * d;
        g.fill_round(bl, by, br, by + bh, bh / 2, alpha(g.pal.track, a));
        float fill = (br - bl) * sat(bar.x);
        if (s.indeterminate && s.state == flash::RUNNING) {
            float free = br - bl - fill, seg = fminf(free, 70 * d), u = .5f + .5f * sinf(clock * 3);
            if (seg > bh) g.fill_round(bl + fill + (free - seg) * u, by, bl + fill + (free - seg) * u + seg, by + bh, bh / 2, alpha(tone, a * .35f));
        }
        if (fill > .5f) g.fill_round(bl, by, bl + fmaxf(fill, bh), by + bh, bh / 2, alpha(tone, a));
        g.para(s.detail, l + 20 * d, t + 132 * d, rr - l - 40 * d, 13, alpha(s.state == flash::FAILED ? g.pal.danger : g.pal.sub, a));
        g.dc->PopAxisAlignedClip();
    }
};

// 說明：和設定頁一樣的摺疊列，一次開一個，箭頭轉 90°、內文跟著高度淡入
struct Help : Widget {
    struct Item { std::wstring title, body; Spring open, press; float body_h = 0; };
    std::vector<Item> items;
    int opened = -1, held = -1;
    float rowh = 50;

    float height(Gfx &g, float width) override {
        rowh = 50 * g.dp;
        float h = 0;
        for (Item &it : items) {
            it.body_h = g.para(it.body, 0, 0, width - 40 * g.dp, 14, 0, false) + 16 * g.dp;
            h += rowh + it.body_h * sat(it.open.x);
        }
        return h;
    }
    bool advance(float dt) override {
        bool m = false;
        for (int i = 0; i < (int)items.size(); i++) {
            m |= spring_step(items[i].open, i == opened ? 1 : 0, 14, 1, dt);
            m |= spring_step(items[i].press, i == held ? 1 : 0, 30, 1, dt);
        }
        return m;
    }
    int at(float y) {
        float t = r.top;
        for (int i = 0; i < (int)items.size(); i++) {
            if (y >= t && y < t + rowh) return i;
            t += rowh + items[i].body_h * sat(items[i].open.x);
        }
        return -1;
    }
    bool down(float, float y, long) override { held = at(y); return held >= 0; }
    void move(float, float y, long) override { if (held >= 0 && at(y) != held) held = -1; }
    void up(float, float y, long) override {
        if (held >= 0 && at(y) == held) opened = opened == held ? -1 : held;
        held = -1;
    }
    void cancel() override { held = -1; }
    void paint(Gfx &g) override {
        float d = g.dp, l = r.left, rr = r.right, t = r.top, R = 26 * d;
        g.fill_round(l, r.top, rr, r.bottom, R, g.pal.card);
        int n = (int)items.size();
        for (int i = 0; i < n; i++) {
            Item &it = items[i];
            float o = sat(it.open.x), cy = t + rowh / 2;
            if (it.press.x > .01f) g.fill_round4(l, t, rr, t + rowh, i == 0 ? R : 0, i == n - 1 && o < .01f ? R : 0, alpha(g.pal.rowPress, it.press.x));
            g.text(it.title, l + 20 * d, cy, 16, g.pal.text);
            D2D1_MATRIX_3X2_F old;
            g.dc->GetTransform(&old);
            float ax = rr - 24 * d;
            g.dc->SetTransform(D2D1::Matrix3x2F::Rotation(90 * o, D2D1::Point2F(ax, cy + g.oy)) * old);
            g.icon(IC_CHEVRON, ax, cy, 16 * d, g.pal.ter);
            g.dc->SetTransform(old);
            float body = it.body_h * o;
            if (body > .5f) {
                g.dc->PushAxisAlignedClip(D2D1::RectF(l, t + rowh + g.oy, rr, t + rowh + body + g.oy), D2D1_ANTIALIAS_MODE_ALIASED);
                g.para(it.body, l + 20 * d, t + rowh - 4 * d + 6 * d * (1 - o), rr - l - 40 * d, 14, alpha(g.pal.sub, o * o));
                g.dc->PopAxisAlignedClip();
            }
            t += rowh + body;
            if (i + 1 < n) g.line(l + 20 * d, t, rr, t, fmaxf(1, d / 3), g.pal.line);
        }
    }
};

static void build_flash()
{
    fboard_tabs = make_tabs({L"S3-B", L"S3-A"}, 0, [](int k) { fboard_b = k == 0; flash::reset(); });   // 換了選項：收起上一次的結果
    fslide = make_slide(L"滑動開始燒錄", L"正在燒錄", L"燒錄完成", false);
    fslide->confirm = [](Slide *s) {
        flash::Firmware fw;
        std::wstring port, title, why;
        bool rom = false;
        if (!flash::firmware(fboard_b, &fw) || !flash_target(&port, &rom, &title, &why)) { s->unlock(); return; }
        end_capture();
        trace("燒錄 %s 到 %ls", fw.id.c_str(), port.c_str());
        flash::start(hwnd, fw, fboard_b, port, rom);
    };
    fslide->stop = [] { flash::reset(); fslide->unlock(); };
    fprogress = new FlashProgress();
    Help *h = new Help();
    h->items = {
        {L"開始使用", L"用 USB 線把板子的 COM 口（CH343 那個）接到電腦，選好板子，滑到最右邊。程式會自己讓板子進入下載模式，不用按按鍵。燒錄時控制頁的連線會暫停，燒完板子重新開機，程式自動連回去。"},
        {L"S3-B 怎麼燒", L"接 S3-B 的 COM 口就行，接手機的那條 USB 線可以不拔，燒完手機會重新連上。\n如果 COM 口沒反應：按住 BOOT 鍵，把 S3-B 的 USB 口插到電腦再放開，板子會變成「下載模式的 USB 串口」，這裡會自動找到它。"},
        {L"S3-A 怎麼燒", L"S3-A 只能接 COM 口燒錄。它的 USB 口是給鍵盤滑鼠用的，會往外供電，不要接到電腦或手機。\n兩塊板子都接著電腦時，在「串口」選 S3-A 的那一個。選錯了也不怕：程式會先讀板上的韌體，和選的板子不同就先停下來，不會改動；確定沒選錯，再滑一次才寫入。"},
        {L"為什麼鍵位會清空", L"每次都從 0x0 把完整固件整片寫入，新板、舊版、別的程式都燒得好，不會留下舊資料。板上的鍵位、Wi-Fi 密碼和手機模式會一起清空，燒完請把鍵位再寫入一次。"},
        {L"固件從哪裡來", L"從 chenhaoyue.top 的固件庫下載，和網頁燒錄器是同一份。下載後核對大小和 SHA-256，存在 %LOCALAPPDATA%\\CHY-keymapper，同一版不會重複下載。寫入後會再讀回校驗，不一致會告訴你。"},
        {L"燒不進去時", L"串口打不開：關掉 Arduino、串口監視器這類占著串口的程式，或拔掉重插。\n板子沒有進入下載模式：按住 BOOT、按一下 RST、放開 BOOT，再滑一次。\n找不到 COM 口：電腦要有 CH343 的驅動（Windows 10 以上通常會自己裝）。"},
    };
    fhelp = h;
    pages[1] = {fboard_tabs, fport_tabs, fslide, fprogress, fhelp};
    page_tabs = make_tabs({L"控制", L"燒錄"}, 0, [](int k) { go_page(k); });
    bar_widgets = {page_tabs};
}

// 燒錄執行緒回報：完成時滑塊變勾，失敗時放開
static void flash_event()
{
    fs = flash::state();
    if (fs.state == fs_last) return;
    if (fs.state == flash::DONE) fslide->success();
    else if (fs.state == flash::FAILED || (fs.state == flash::IDLE && fslide->done())) fslide->unlock();
    if (fs.state != flash::RUNNING && fs_last == flash::RUNNING) refresh_ports();
    fs_last = fs.state;
}

static float paint_flash(bool draw)
{
    float pad = 16 * dp, l = pad, r = W - pad, y = 12 * dp;
    fs = flash::state();
    bool running = fs.state == flash::RUNNING;
    flash::Firmware fw;
    bool have_fw = flash::firmware(fboard_b, &fw), loading = flash::loading();
    if (!have_fw && !loading && GetTickCount() - flist_tried > 15000) {   // 讀不到：15 秒後再試
        flist_tried = GetTickCount();
        flash::load_list(hwnd, true);
        loading = true;
    }
    std::wstring port, why_title, why;
    bool rom = false, have_port = flash_target(&port, &rom, &why_title, &why);
    const wchar_t *board = fboard_b ? L"S3-B" : L"S3-A";

    // ---------------- 狀態
    std::wstring title, detail;
    uint32_t tile = BLUE;
    Icon ic = IC_BOLT;
    if (running) { title = std::wstring(L"正在燒錄 ") + board; detail = L"不要拔線，也不要關掉程式。控制頁的連線暫停到燒完為止。"; }
    else if (fs.state == flash::DONE) { title = fs.title; detail = fs.detail; tile = GREEN; ic = IC_CHECK; }
    else if (fs.state == flash::FAILED) { title = fs.title; detail = fs.detail; tile = 0xFFFF453A; ic = IC_CLOSE; }
    else if (!have_port) { title = why_title; detail = why; tile = ORANGE; ic = IC_PLUG; }
    else if (rom) { title = L"板子在下載模式"; detail = port + L" · 可以直接燒錄"; }
    else {
        title = L"可以燒錄";
        detail = (fboard_b && st.board && port == st.port ? L"S3-B 在 " : L"會用 ") + port;
        if (fboard_b && st.board && port == st.port) detail += L" · 板上 " + fw_name(st.fw) + (fw_old() ? L"，要更新" : L"，已是最新");
        detail += have_fw ? L" · 固件庫 " + fw.version : loading ? std::wstring(L" · 正在讀取固件庫") : std::wstring(L" · 讀不到固件庫");
    }
    float dh = g.para(detail, l + 72 * dp, 0, r - l - 92 * dp, 13, 0, false);
    float card_t = y, card_b = y + fmaxf(92 * dp, 50 * dp + dh + 18 * dp);
    if (draw) {
        g.fill_round(l, card_t, r, card_b, 26 * dp, g.pal.card);
        g.fill_round(l + 16 * dp, card_t + 16 * dp, l + 60 * dp, card_t + 60 * dp, 12 * dp, tile);
        g.icon(ic, l + 38 * dp, card_t + 38 * dp, 26 * dp, 0xFFFFFFFF);
        g.text(title, l + 72 * dp, card_t + 33 * dp, 19, g.pal.text, 700);
        g.para(detail, l + 72 * dp, card_t + 50 * dp, r - l - 92 * dp, 13, fs.state == flash::FAILED ? g.pal.danger : g.pal.sub);
    }
    y = card_b;

    // ---------------- 固件
    if (draw) g.text(L"固件", l + 20 * dp, y + 30 * dp, 13, g.pal.sub);
    y += 44 * dp;
    float t = y, rowh = 52 * dp, m = 8 * dp;
    float rows[3] = {t + rowh / 2, t + rowh * 1.5f, t + rowh * 2.5f};
    Widget *tabs[2] = {fboard_tabs, fport_tabs};
    float tab_row[2] = {rows[0], rows[2]};
    for (int i = 0; i < 2; i++) {
        float tw = tabs[i]->width(g), th = tabs[i]->height(g, tw);
        tabs[i]->r = D2D1::RectF(r - 16 * dp + m - tw, tab_row[i] - th / 2, r - 16 * dp + m, tab_row[i] + th / 2);
        tabs[i]->enabled = !running;
    }
    if (draw) {
        g.fill_round(l, t, r, t + rowh * 3, 26 * dp, g.pal.card);
        row_icon(l, rows[0], IC_CHIP, BLUE);
        g.text(L"板子", l + 58 * dp, rows[0], 16, g.pal.text);
        fboard_tabs->paint(g);
        separator(l, r, t + rowh);
        row_icon(l, rows[1], IC_CLOUD, INDIGO);
        std::wstring name = have_fw ? fw.name.substr(0, std::min(fw.name.find(L'（'), fw.name.find(L'('))) + L" · " + size_text(fw.size) : loading ? L"正在讀取固件庫…" : flash::list_error().empty() ? L"固件庫裡沒有這塊板子的固件" : flash::list_error();
        g.text(L"版本", l + 58 * dp, rows[1] - 9 * dp, 16, g.pal.text);
        g.text(name, l + 58 * dp, rows[1] + 11 * dp, 13, have_fw || loading ? g.pal.sub : g.pal.warn);
        if (have_fw) g.text(fw.version, r - 16 * dp, rows[1], 15, g.pal.sub, 400, RIGHT);
        separator(l, r, t + rowh * 2);
        row_icon(l, rows[2], IC_LINK, GREEN);
        if (fport_choice.empty()) {
            g.text(L"串口", l + 58 * dp, rows[2] - 9 * dp, 16, g.pal.text);
            g.text(have_port ? L"自動：" + port : L"自動：沒找到", l + 58 * dp, rows[2] + 11 * dp, 13, have_port ? g.pal.sub : g.pal.warn);
        } else g.text(L"串口", l + 58 * dp, rows[2], 16, g.pal.text);
        fport_tabs->paint(g);
    }
    y = t + rowh * 3 + 8 * dp;
    std::wstring foot = std::wstring(fboard_b ? L"S3-B 接 COM 口燒錄。" : L"S3-A 只能接 COM 口燒錄，不要把它的 USB 口接到電腦。") + L"每次都從 0x0 寫入完整固件，鍵位、Wi-Fi 和設定會清空，燒完要重新寫入鍵位。";
    y += g.para(foot, l + 20 * dp, y, r - l - 40 * dp, 13, g.pal.warn, draw);

    // ---------------- 滑動開始
    fslide->enabled = running || fslide->done() || (have_fw && have_port);
    fslide->set_labels(!have_fw ? (loading ? L"正在讀取固件" : L"讀不到固件") : !have_port ? L"先接上板子" : L"滑動開始燒錄",
                       L"正在燒錄", L"燒錄完成");
    y += 22 * dp;
    y += place(fslide, l - 16 * dp, y - 14 * dp, r - l + 32 * dp) - 28 * dp;
    if (draw) fslide->paint(g);
    std::wstring hint = running ? L"燒錄中，完成後板子會自己重新開機。"
                      : fslide->done() ? L"點一下勾回到平常。"
                      : L"滑到最右邊開始。燒錄時會暫停控制頁的連線，燒完自動連回。";
    y += 10 * dp;
    y += g.para(hint, l + 20 * dp, y, r - l - 40 * dp, 13, g.pal.sub, draw) + 4 * dp;

    // ---------------- 進度（燒錄時展開）
    float gap = 12 * dp * sat(((FlashProgress *)fprogress)->show.x), ph = place(fprogress, l, y + gap, r - l);
    if (draw) fprogress->paint(g);
    y += ph + gap;

    // ---------------- 說明
    if (draw) g.text(L"說明", l + 20 * dp, y + 30 * dp, 13, g.pal.sub);
    y += 44 * dp;
    y += place(fhelp, l, y, r - l);
    if (draw) fhelp->paint(g);
    y += 8 * dp;
    y += g.para(L"固件和網頁燒錄器同一份，來自 chenhaoyue.top。燒錄的記錄在 %TEMP%\\keymapper-pc.log。", l + 20 * dp, y, r - l - 40 * dp, 13, g.pal.sub, draw);
    return y + 24 * dp;
}

// ================================================================ 一幀

static DWORD last_frame;

static bool advance()
{
    DWORD now = GetTickCount();
    float dt = last_frame ? fminf((now - last_frame) / 1000.f, 1 / 24.f) : 1 / 60.f;
    if (dt <= 0) dt = 1 / 240.f;
    bool moving = false;
    for (Widget *w : bar_widgets) moving |= w->advance(dt);
    for (auto &list : pages) for (Widget *w : list) moving |= w->advance(dt);
    for (CapButton &c : caps) {
        moving |= spring_step(c.hover, c.hot || c.down ? 1 : 0, 28, 1, dt);
        moving |= spring_step(c.press, c.hot && c.down ? 1 : 0, 34, 1, dt);
    }
    moving |= spring_step(page_pos, (float)page, 16, 1, dt);
    for (int p = 0; p < 3; p++) {
        scroll_targets[p] = clampf(scroll_targets[p], 0, fmaxf(0, content_hs[p] - (H - bar_h())));
        moving |= spring_step(scrolls[p], scroll_targets[p], 22, 1, dt);
    }
    last_frame = moving ? now : 0;
    return moving;
}

static bool render()
{
    if (!swap || W <= 0 || H <= 0) return false;
    g.dp = dp;
    g.pal = Palette::make(dark);
    g.begin(dc);
    if (capsule) {
        int mouse_hz, frames;
        io::rates(&mouse_hz, &frames);
        const bool connected = st.board && st.phone;
        float cx = 24 * dp, cy = H / 2.f;
        dc->SetTarget(back_bmp);
        dc->BeginDraw();
        dc->SetTransform(D2D1::Matrix3x2F::Identity());
        g.ox = g.oy = g.clip_top = 0;
        dc->Clear(g.brush(g.pal.card)->GetColor());
        const auto edge = D2D1::RoundedRect(D2D1::RectF(.5f, .5f, W - .5f, H - .5f), cy, cy);
        dc->DrawRoundedRectangle(edge, g.brush(g.pal.line));
        g.fill_circle(cx, cy, 13 * dp, connected ? (dark ? 0xFF173652 : 0xFFE5F2FF) : g.pal.cell2);
        g.icon(connected ? IC_CHECK : IC_MINUS, cx, cy, 15 * dp, connected ? BLUE : g.pal.ter);
        g.text(fmt(L"%d Hz  ·  %d 幀/秒", mouse_hz, frames), 47 * dp, cy, 14, g.pal.text, 600);
        dc->EndDraw();
        swap->Present(1, 0);
        return false;
    }
    bool moving = advance();
    dc->SetTarget(scene_bmp);
    dc->BeginDraw();
    dc->Clear(D2D1::ColorF(((g.pal.bg >> 16) & 255) / 255.f, ((g.pal.bg >> 8) & 255) / 255.f, (g.pal.bg & 255) / 255.f));
    float bh = bar_h();
    for (int p = 0; p < 3; p++) {                // 換頁時兩頁並排滑動；看不到的那頁不畫
        float ox = page_ox(p);
        if (fabsf(ox) >= W) continue;
        g.ox = ox;
        g.oy = bh - roundf(scrolls[p].x);
        g.clip_top = bh;
        dc->SetTransform(D2D1::Matrix3x2F::Translation(ox, 0));
        content_hs[p] = p == 2 ? paint_update(true) : p ? paint_flash(true) : paint_scene(true);
    }
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    g.ox = g.oy = g.clip_top = 0;
    paint_bar();
    dc->EndDraw();
    ctx->CopyResource(back_tex, scene_tex);
    draw_lenses();
    dc->SetTarget(back_bmp);
    dc->BeginDraw();
    fallback_lenses();
    for (auto &f : g.overs) f();
    if (io::capturing()) {                       // 接管中：畫面蓋一層淡淡的主色，提醒游標被鎖住了
        dc->FillRectangle(D2D1::RectF(0, 0, (float)W, 3 * dp), g.brush(g.pal.fill));
    }
    dc->EndDraw();
    swap->Present(1, 0);
    return moving;
}

static bool animating;
static void kick() { if (!animating) { animating = true; last_frame = 0; } }

// ================================================================ 主題、DPI

static bool system_dark()
{
    DWORD v = 1, size = sizeof v;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &size);
    return v == 0;
}

static void apply_theme()
{
    dark = system_dark();
    BOOL d = dark;
    DwmSetWindowAttribute(hwnd, 20, &d, sizeof d);   // DWMWA_USE_IMMERSIVE_DARK_MODE
    int corner = 2;                                    // DWMWA_WINDOW_CORNER_PREFERENCE = 圓角（Windows 11）
    DwmSetWindowAttribute(hwnd, 33, &corner, sizeof corner);
}

static float client_width() { return 420 * dp; }

// ================================================================ 視窗訊息

static float content_y(LPARAM l) { return GET_Y_LPARAM(l) - bar_h() + roundf(scrolls[page].x); }
static float content_x(LPARAM l) { return GET_X_LPARAM(l) - page_ox(page); }
static float px(LPARAM l) { return active_bar ? (float)GET_X_LPARAM(l) : content_x(l); }
static float py(LPARAM l) { return active_bar ? (float)GET_Y_LPARAM(l) : content_y(l); }

static Widget *hit(const std::vector<Widget *> &list, float x, float y)
{
    for (Widget *w : list)
        if (w->enabled && x >= w->r.left && x <= w->r.right && y >= w->r.top && y <= w->r.bottom) return w;
    return nullptr;
}

static void hover_caps(int k)
{
    for (int i = 0; i < 2; i++)
        if (caps[i].hot != (i == k)) { caps[i].hot = i == k; kick(); }
}

static LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_SIZE:
        finish_scale_edit(true);
        W = LOWORD(lp);
        H = HIWORD(lp);
        if (swap && W > 0 && H > 0) {
            release_targets();
            swap->ResizeBuffers(0, W, H, DXGI_FORMAT_UNKNOWN, 0);
            make_targets();
            render();
        }
        return 0;
    case WM_PAINT:
        ValidateRect(h, nullptr);
        if (render()) kick();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_NCCALCSIZE:                          // 整個視窗都是內容：不要 Windows 的標題列和邊框（陰影和圓角由 DWM 畫）
        if (wp) {
            if (!capsule && IsZoomed(h)) {
                NCCALCSIZE_PARAMS *p = (NCCALCSIZE_PARAMS *)lp;
                int f = GetSystemMetrics(SM_CYFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER);
                InflateRect(&p->rgrc[0], -f, -f);
            }
            return 0;
        }
        break;
    case WM_NCHITTEST: {                         // 標題列空白處可以拖；上下緣可以拉高度
        if (capsule) return HTCLIENT;
        POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(h, &p);
        float e = 6 * dp;
        if (!IsZoomed(h) && !io::capturing()) {
            if (p.y < e) return HTTOP;
            if (p.y >= H - e) return HTBOTTOM;
        }
        if (p.y < bar_h() && !io::capturing() && cap_at((float)p.x, (float)p.y) < 0 && !hit(bar_widgets, (float)p.x, (float)p.y)) return HTCAPTION;
        return HTCLIENT;
    }
    case WM_NCACTIVATE:                          // 不讓 Windows 重畫非內容區；標題字跟著變淡
        win_active = wp != FALSE;
        kick();
        return DefWindowProcW(h, msg, wp, -1);
    case WM_GETMINMAXINFO: {
        MINMAXINFO *m = (MINMAXINFO *)lp;
        m->ptMinTrackSize.x = m->ptMaxTrackSize.x = capsule ? (LONG)lroundf(CAPSULE_W * dp) : (LONG)client_width();
        m->ptMinTrackSize.y = capsule ? (LONG)lroundf(CAPSULE_H * dp) : (LONG)(360 * dp);
        return 0;
    }
    case WM_CLOSE:
        if (flash::state().state == flash::RUNNING &&
            MessageBoxW(h, L"正在燒錄。現在關掉，板子會停在寫了一半的狀態，要重新燒錄才能用。\n\n確定要關閉嗎？", L"CHY 鍵鼠映射",
                        MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
            return 0;
        break;
    case WM_DPICHANGED: {
        dp = HIWORD(wp) / 96.f;
        RECT *r = (RECT *)lp;
        int w = capsule ? (int)lroundf(CAPSULE_W * dp) : r->right - r->left;
        int hgt = capsule ? (int)lroundf(CAPSULE_H * dp) : r->bottom - r->top;
        SetWindowPos(h, nullptr, r->left, r->top, w, hgt, SWP_NOZORDER | SWP_NOACTIVATE);
        if (capsule) capsule_region();
        kick();
        return 0;
    }
    case WM_SETTINGCHANGE:
        if (lp && !wcscmp((const wchar_t *)lp, L"ImmersiveColorSet")) { apply_theme(); kick(); }
        return 0;
    case WM_SETCURSOR:
        if (io::capturing() && LOWORD(lp) == HTCLIENT) { SetCursor(nullptr); return TRUE; }
        break;
    case WM_LBUTTONDOWN: {
        if (io::capturing()) return 0;
        finish_scale_edit(true);
        float x = (float)GET_X_LPARAM(lp), y = (float)GET_Y_LPARAM(lp);
        int c = cap_at(x, y);
        if (c >= 0) { caps[c].down = true; SetCapture(h); kick(); return 0; }
        active_bar = y < bar_h();
        x = px(lp);
        y = py(lp);
        Widget *w = hit(active_bar ? bar_widgets : pages[page], x, y);
        if (w && w->down(x, y, GetMessageTime())) { active = w; SetCapture(h); kick(); }
        return 0;
    }
    case WM_MOUSEMOVE:
        if (!mouse_tracking) {
            TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE, h, 0};
            mouse_tracking = TrackMouseEvent(&t);
        }
        hover_caps(io::capturing() ? -1 : cap_at((float)GET_X_LPARAM(lp), (float)GET_Y_LPARAM(lp)));
        if (active) { active->move(px(lp), py(lp), GetMessageTime()); kick(); }
        return 0;
    case WM_MOUSELEAVE:
        mouse_tracking = false;
        hover_caps(-1);
        return 0;
    case WM_LBUTTONUP:
        for (int i = 0; i < 2; i++) {
            if (!caps[i].down) continue;
            caps[i].down = false;
            ReleaseCapture();
            kick();
            if (cap_at((float)GET_X_LPARAM(lp), (float)GET_Y_LPARAM(lp)) == i) {
                hover_caps(-1);
                if (i == 0) ShowWindow(h, SW_MINIMIZE);
                else PostMessageW(h, WM_CLOSE, 0, 0);
            }
            return 0;
        }
        if (active) {
            Widget *w = active;
            active = nullptr;
            ReleaseCapture();
            w->up(px(lp), py(lp), GetMessageTime());
            kick();
        }
        return 0;
    case WM_CAPTURECHANGED:
        for (CapButton &c : caps) c.down = false;
        if (active) { active->cancel(); active = nullptr; }
        kick();
        return 0;
    case WM_MOUSEWHEEL: {
        if (io::capturing()) return 0;
        finish_scale_edit(true);
        float delta = GET_WHEEL_DELTA_WPARAM(wp) / (float)WHEEL_DELTA;
        scroll_targets[page] -= delta * 80 * dp;
        kick();
        return 0;
    }
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (!key_recording) break;
        if (wp == VK_SHIFT || wp == VK_CONTROL || wp == VK_MENU || wp == VK_LWIN || wp == VK_RWIN ||
            wp == VK_CAPITAL || wp == VK_NUMLOCK || wp == VK_SCROLL) return 0;   // 修飾鍵：等主鍵
        {
            unsigned mods = (GetKeyState(VK_CONTROL) < 0 ? MOD_CONTROL : 0) | (GetKeyState(VK_MENU) < 0 ? MOD_ALT : 0) |
                            (GetKeyState(VK_SHIFT) < 0 ? MOD_SHIFT : 0) | (GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0 ? MOD_WIN : 0);
            if (wp == VK_ESCAPE && !mods) { record_key(false); kick(); return 0; }   // 取消，保留原本的
            if (wp <= 0xFF) {
                cfg_stop_mods = mods;
                cfg_stop_vk = (unsigned)wp;
                save_settings();
                trace("結束接管改成 mods=%u vk=%u", mods, (unsigned)wp);
            }
            key_recorded_at = GetTickCount();
            record_key(false);
            kick();
        }
        return 0;
    case WM_SYSKEYUP:                            // 錄製中或剛錄完放開 Alt：別打開系統選單
        if (key_recording || GetTickCount() - key_recorded_at < 1500) return 0;
        break;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) {         // 切到別的視窗：結束接管、取消錄製
            end_capture();
            if (key_recording) record_key(false);
            kick();
        }
        return 0;
    case WM_TIMER:
        if (wp == 1) update::tick();
        if (wp == 1) kick();                     // 每 0.5 秒更新回報率
        if (wp == 2 && io::capturing()) {        // 接管中：確認還在前景，游標還鎖著
            if (GetForegroundWindow() != h) end_capture();
            else {
                RECT rc;
                GetClientRect(h, &rc);
                POINT c = {rc.right / 2, rc.bottom / 2};
                ClientToScreen(h, &c);
                RECT clip = {c.x, c.y, c.x + 1, c.y + 1};
                ClipCursor(&clip);
            }
        }
        return 0;
    case WM_HOTKEY:                              // 沒在接管時按結束接管的組合鍵：自己滑到底
        if (!io::capturing()) {
            ShowWindow(h, SW_RESTORE);
            SetForegroundWindow(h);
            if (us.forced) { update_sync(); kick(); return 0; }
            if (page != 0) go_page(0);
            slide->slide_to_end();
            kick();
        }
        return 0;
    case WM_IO_STOP:
        end_capture();
        kick();
        return 0;
    case WM_IO_STATUS: {
        BoardStatus next = io::status();
        if (cfg_pending && next.cfg_reply != st.cfg_reply && next.cfg_result == -(int)cfg_pending) {
            cfg_pending = 0;
            cfg_failed_at = GetTickCount();
        }
        if (!next.board || next.cfg_id == cfg_pending) cfg_pending = 0;
        load_game_scales(next);
        st = std::move(next);
        kick();
        return 0;
    }
    case WM_FLASH:
        flash_event();
        update_sync();
        kick();
        return 0;
    case WM_UPDATE:
        update_sync();
        if (us.state == update::RESTART) {
            if (update::relaunch()) DestroyWindow(h);
            else MessageBoxW(h, BROKEN_NEW, L"CHY 鍵鼠映射", MB_ICONINFORMATION);
        }
        kick();
        return 0;
    case WM_DEVICECHANGE:
        if (wp == DBT_DEVNODES_CHANGED) { refresh_ports(); kick(); }
        return TRUE;
    case WM_DESTROY:
        end_capture(false);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE, LPSTR, int show)
{
    GetTempPathW(MAX_PATH, log_path);
    wcscat(log_path, L"keymapper-pc.log");
    DeleteFileW(log_path);
    SetUnhandledExceptionFilter(crashed);
    OSVERSIONINFOW ver = {sizeof ver};
    typedef LONG(WINAPI * VerFn)(OSVERSIONINFOW *);
    VerFn rtl_ver = (VerFn)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
    if (rtl_ver) rtl_ver(&ver);
    trace("CHY 鍵鼠映射 %ls 啟動，Windows %lu.%lu.%lu", APP_VERSION, ver.dwMajorVersion, ver.dwMinorVersion, ver.dwBuildNumber);
    bool went_back = update::after_restart(GetCommandLineW());
    HANDLE one = CreateMutexW(nullptr, TRUE, L"CHYKeymapperPC");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {   // 已經開著：叫出原本的視窗；找不到視窗（上次卡住了）就照常啟動
        HWND w = FindWindowW(L"CHYKeymapperPC", nullptr);
        if (w) { trace("已經開著，叫出原本的視窗"); ShowWindow(w, SW_RESTORE); SetForegroundWindow(w); return 0; }
        trace("有另一個執行個體但找不到視窗，照常啟動");
    }
    typedef BOOL(WINAPI * AwareFn)(HANDLE);         // Windows 10 1703 以上
    AwareFn aware = (AwareFn)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext");
    if (!aware || !aware((HANDLE)-4)) SetProcessDPIAware();   // -4 = DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    load_settings();

    WNDCLASSEXW wc = {sizeof wc};
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.lpszClassName = L"CHYKeymapperPC";
    RegisterClassExW(&wc);

    POINT origin = {0, 0};
    HMONITOR mon = MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
    UINT dpx = 96, dpy = 96;
    typedef HRESULT(WINAPI * GetDpiFn)(HMONITOR, int, UINT *, UINT *);
    HMODULE shcore = LoadLibraryW(L"shcore.dll");
    GetDpiFn get_dpi = shcore ? (GetDpiFn)GetProcAddress(shcore, "GetDpiForMonitor") : nullptr;
    if (get_dpi) get_dpi(mon, 0, &dpx, &dpy);
    dp = dpx / 96.f;
    MONITORINFO mi = {sizeof mi};
    GetMonitorInfoW(mon, &mi);
    float work_h = (float)(mi.rcWork.bottom - mi.rcWork.top);
    RECT r = {0, 0, (LONG)client_width(), (LONG)fminf(812 * dp, work_h - 80 * dp)};
    hwnd = CreateWindowExW(0, wc.lpszClassName, L"CHY 鍵鼠映射", WS_OVERLAPPEDWINDOW & ~WS_MAXIMIZEBOX, CW_USEDEFAULT, CW_USEDEFAULT,
                           r.right - r.left, r.bottom - r.top, nullptr, nullptr, inst, nullptr);
    trace("視窗 %p，縮放 %.2f", (void *)hwnd, dp);
    apply_theme();
    MARGINS frame = {0, 0, 0, 1};                    // 留一條給 DWM：沒有標題列也有陰影
    DwmExtendFrameIntoClientArea(hwnd, &frame);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    if (!init_gpu()) {
        trace("建立 Direct3D 失敗");
        MessageBoxW(hwnd, L"這台電腦無法建立 Direct3D 11 繪圖裝置，程式無法執行。", L"CHY 鍵鼠映射", MB_ICONERROR);
        return 1;
    }
    RECT cr;
    GetClientRect(hwnd, &cr);
    W = cr.right;
    H = cr.bottom;
    trace("繪圖裝置就緒，著色器%s", vs && ps ? "可用" : "不可用");
    make_targets();
    build_widgets();
    build_flash();
    trace("控件就緒");
    io::set_port(cfg_port);
    io::set_scales(cfg_scale, cfg_look_scale);
    io::set_block_system(cfg_block);
    io::start(hwnd);
    register_hotkey();
    SetTimer(hwnd, 1, 500, nullptr);
    update::start(hwnd);
    update_sync();
    ShowWindow(hwnd, show);
    trace("視窗已顯示");
    kick();
    if (went_back) MessageBoxW(hwnd, BROKEN_NEW, L"CHY 鍵鼠映射", MB_ICONINFORMATION);

    MSG m;
    while (true) {
        if (animating) {
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
                if (m.message == WM_QUIT) goto done;
                TranslateMessage(&m);
                DispatchMessageW(&m);
            }
            animating = render();
        } else {
            if (GetMessageW(&m, nullptr, 0, 0) <= 0) break;
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
done:
    io::stop();
    ReleaseMutex(one);
    CloseHandle(one);
    update::watch();
    return 0;
}
