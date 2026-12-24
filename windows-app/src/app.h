// CHY 鍵鼠映射 Windows 版：電腦讀鍵盤滑鼠，經 USB 線（板子的 COM 口）送給 S3-B，由 S3-B 轉成觸控給手機。
// 送的是和 S3-A 一樣的 kmlink 幀，板子不分來源。
#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <stdint.h>
#include <math.h>
#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#define APP_VERSION L"1.4.3"
#define APP_BUILD 10403             // 主×10000＋次×100＋修，和伺服器 update.json 的 code、min 比
#define NEED_FW 2026122404          // 這版程式需要的 S3-B 固件（touch-side/main/version.h 的 FW_BUILD）
#define APP_NOTICE L"本軟件為抖音（我是學生）閒魚（我是學生）QQ（陈皓月）開發，如果你是通過購買得來那麼恭喜妳被騙了"

// 啟動和錯誤記錄，寫在 %TEMP%\keymapper-pc.log（main.cpp）
void trace(const char *fmt, ...);

// ================================================================ io.cpp：連線與鍵鼠接管

struct PortInfo {
    std::wstring name, desc;        // COM5、裝置名稱
    bool likely;                    // CH34x 或 Espressif 的 USB 串口，自動尋找時先試
    bool rom = false;               // ESP32-S3 下載模式的 USB-Serial-JTAG（303A:1001）
};
std::vector<PortInfo> list_ports();

struct GameConfig { unsigned id; std::wstring name; };
struct BoardStatus {
    bool board = false;             // 收到板子的狀態行（新版 S3-B 韌體每 0.5 秒一行）
    bool open = false;              // 串口開著（舊版韌體沒有狀態行，但仍可送鍵鼠）
    bool phone = false;             // 手機已把板子當 USB 裝置接上
    bool app = false;               // 手機上的懸浮球在線
    int src = -1;                   // 板子目前用的輸入：0 = S3-A，1 = 電腦，-1 = 都沒有
    unsigned flags = 0;
    int ios = -1;                   // 板子的輸出模式：0 Android、1 iPhone／iPad、-1 = 不知道（舊版韌體不回報）
    int fw = 0;                     // 板子的固件版本（年月日＋當天第幾版），0 = 舊固件不會回報
    int mouse_mode = -1;
    uint64_t board_id = 0;
    unsigned cfg_id = 0, cfg_rev = 0, cfg_list_rev = 0, cfg_reply = 0;
    int cfg_result = 0;
    std::shared_ptr<const std::vector<GameConfig>> configs;
    std::wstring port;
};

namespace io {
void start(HWND notify);            // 啟動輸入執行緒和連線執行緒
void stop();
void begin_capture();               // 開始把鍵鼠送給手機（UI 執行緒呼叫，先把游標鎖好）
void end_capture();                 // 結束：送出「全部放開」
bool capturing();
void set_port(const std::wstring &p);   // L"" = 自動
void request_mode(bool ios);        // 要板子換輸出模式（板子存好後重新開機，約 2 秒）
void request_config(unsigned id);
void pause(bool on);                // 燒錄時讓出串口：on = 關掉串口、不再自動連線（等到真的關掉才回來）
void set_scale(float s);            // 滑鼠倍率
void set_scales(float normal, float look);
void set_block_system(bool b);      // 接管時擋住 Win 鍵、Alt+Tab
void set_stop_key(unsigned mods, unsigned vk);   // 結束接管的組合鍵：mods 是 MOD_CONTROL／MOD_ALT／MOD_SHIFT／MOD_WIN，vk 是 VK_*
BoardStatus status();
void rates(int *mouse_hz, int *frames_per_s);
}

#define WM_IO_STATUS (WM_APP + 1)   // 連線狀態變了
#define WM_IO_STOP   (WM_APP + 2)   // 在接管中按了結束接管的組合鍵
#define WM_FLASH     (WM_APP + 3)   // 燒錄進度或固件清單變了

// ================================================================ flash.cpp：燒錄

namespace flash {
enum { IDLE, RUNNING, DONE, FAILED };
const int STEPS = 6;
extern const wchar_t *STEP_NAMES[STEPS];

struct Firmware {
    std::string id, path, sha256;
    std::wstring name, version;
    int size = 0, offset = 0;
    bool board_b = false;
};

struct State {
    int state = IDLE, step = 0;
    float fraction = 0;
    bool indeterminate = false;
    std::wstring title, detail;
};

void load_list(HWND notify, bool force);    // 背景下載 manifest.json
bool loading();
std::wstring list_error();
bool firmware(bool board_b, Firmware *out);
// 一律從 0x0 整片寫入（鍵位和設定會清空）。port = 要燒的 COM 口；rom_port = 那是已經在下載模式的 USB 口（303A:1001）
void start(HWND notify, const Firmware &fw, bool target_b, const std::wstring &port, bool rom_port);
State state();
float overall(const State &s);              // 0–1，各步驟加權
void reset();                               // 完成／失敗後回到平常
}

// ================================================================ update.cpp：程式更新

#define WM_UPDATE    (WM_APP + 4)   // 更新的狀態變了

namespace update {
enum { IDLE, LOADING, FAILED, RESTART };    // RESTART = 已經換成新版，等主視窗重新打開
struct State {
    int state = IDLE;
    float fraction = 0;
    bool available = false, forced = false, checking = false, check_failed = false;
    bool quark = false;                     // 有夸克網盤可以下載
    std::wstring version, notes, error;
};
bool after_restart(const wchar_t *cmd);     // 程式一開始：剛換成新版就等舊的程式放手。回傳 true = 新版打不開，剛換回這一版
void start(HWND notify);                    // 讀上次存的清單，再問伺服器
void check(bool now = false);               // now = 使用者自己按的
void tick();                                // 定時呼叫：讀到過就每 6 小時、沒讀到就每分鐘再問一次；新版跑起來後告訴舊的程式、刪掉舊檔
void download();                            // 下載、核對、換掉自己
bool relaunch();                            // 打開新的程式；成功後這一個要關視窗，最後呼叫 watch
void watch();                               // 程式要結束時：等新版真的跑起來，跑不起來就換回舊版再打開
void revert();
State state();
std::wstring url();                         // 自己下載的網址：夸克網盤，沒有就是伺服器上的檔案
std::wstring url_code();                    // 夸克的提取碼，可能是空的
int want_fw();                              // S3-B 應該有的固件版本：這版程式需要的、伺服器上最新的，取新的那個
}

// ================================================================ gfx.cpp：彈簧、玻璃、文字、圖示

struct Spring { float x = 0, v = 0; };
// liquid-glass physics.ts 的 stepSpring（解析解）。omega = 速度，zeta = 阻尼比。回傳是否還在動。
bool spring_step(Spring &s, float target, float omega, float zeta, float dt);
const float PRESS_W = 16, PRESS_Z = .6f;
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
inline float sat(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
inline float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
inline float smooth(float a, float b, float v) { float t = sat((v - a) / (b - a)); return t * t * (3 - 2 * t); }
uint32_t mix_argb(uint32_t a, uint32_t b, float t);

// 一片透鏡此刻的樣子（像素）。和 APP 的 Liquid.Lens 一樣。
struct Lens {
    float cx = 0, cy = 0, hx = 0, hy = 0, radius = 0, bevel = 0, refract = 0, mag = 0, disp = 0, frost = 1;
    float rim = 0, inner = 0, topRefl = 0, caustic = 0, shadow = 0, shadowSoft = 0, shadowOff = 0;
    float stretchX = 1, stretchY = 1;
    float clipTop = 0;              // 視窗座標：這條線以上不畫（標題列）
    uint32_t frostCenter = 0xFFFFFFFF, frostEdge = 0xFFE9EBEF;
};
// pressedLens：從平常的小膠囊（rw × rh）變成按住的大透鏡（lw × lh）
void lens_press(Lens &L, float press, float rw, float rh, float lw, float lh, float frostAtRest, float u, float k);

struct Palette {
    bool dark;
    uint32_t bg, card, cell2, text, sub, ter, line, fill, accent, good, warn, danger, track, rowPress;
    static Palette make(bool dark);
};

enum Icon { IC_KEYBOARD, IC_CHIP, IC_PHONE, IC_PC, IC_GEAR, IC_WAVE, IC_CURSOR, IC_SHIELD, IC_LINK,
            IC_BOLT, IC_CLOUD, IC_LAYERS, IC_MINUS, IC_CLOSE, IC_CHEVRON, IC_CHECK, IC_PLUG, IC_MOUSE, IC_COUNT };
enum Align { LEFT, CENTER, RIGHT };

struct Gfx {
    float dp = 1;
    Palette pal = Palette::make(false);
    ID2D1Factory1 *factory = nullptr;
    ID2D1DeviceContext *dc = nullptr;
    IDWriteFactory *dw = nullptr;
    ID2D1SolidColorBrush *solid = nullptr;
    ID2D1StrokeStyle *round = nullptr;              // 圓頭圓角的線
    std::vector<Lens> lenses;                       // 這一幀要畫的玻璃，畫完底再一起畫
    std::vector<std::function<void()>> overs;       // 畫在玻璃上面的東西（圓鈕上的記號等）
    float oy = 0;                                   // 捲動：內容座標 → 視窗座標的位移
    float ox = 0;                                   // 換頁時整頁的水平位移（D2D 用變換，玻璃加在 cx 上）
    float clip_top = 0;                             // 這一頁的內容不畫到標題列上

    void init(ID2D1Factory1 *f, IDWriteFactory *w);
    void begin(ID2D1DeviceContext *c);              // 每一幀開始畫底時
    ID2D1SolidColorBrush *brush(uint32_t argb);
    void fill_round(float l, float t, float r, float b, float rad, uint32_t c);
    void fill_round4(float l, float t, float r, float b, float tl, float bl, uint32_t c);   // 上下兩組圓角不同
    void fill_circle(float cx, float cy, float r, uint32_t c);
    void line(float x0, float y0, float x1, float y1, float w, uint32_t c, bool dashed = false);
    // 文字：cy 是這一行的垂直中線
    void text(const std::wstring &s, float x, float cy, float size, uint32_t c, int weight = 400, Align a = LEFT, ID2D1Brush *b = nullptr);
    float text_width(const std::wstring &s, float size, int weight = 400);
    // 會換行的段落，回傳高度
    float para(const std::wstring &s, float x, float top, float width, float size, uint32_t c, bool draw = true);
    void icon(Icon id, float cx, float cy, float size, uint32_t c, float stroke = 1.7f);
    void glass(const Lens &L) { Lens l = L; l.cx += ox; l.cy += oy; l.clipTop = clip_top; lenses.push_back(l); }
    // 玻璃上面的東西：記下此刻的捲動、換頁位移和裁切，畫的時候還原
    void over(std::function<void()> f) {
        float o = oy, x = ox, c = clip_top;
        overs.push_back([this, f, o, x, c]() {
            float keep = oy;
            oy = o;
            dc->PushAxisAlignedClip(D2D1::RectF(-1e5f, c, 1e5f, 1e5f), D2D1_ANTIALIAS_MODE_ALIASED);
            dc->SetTransform(D2D1::Matrix3x2F::Translation(x, 0));
            f();
            dc->SetTransform(D2D1::Matrix3x2F::Identity());
            dc->PopAxisAlignedClip();
            oy = keep;
        });
    }
    IDWriteTextFormat *format(float size, int weight);
    ID2D1PathGeometry *geometry();                  // 新的空路徑，呼叫者 Release
};

// ================================================================ widgets.cpp：液態玻璃控件

struct Widget {
    D2D1_RECT_F r{};                // 版面位置（內容座標，像素）
    bool enabled = true;
    virtual ~Widget() {}
    virtual float width(Gfx &g) { return 0; }          // 固定寬度的控件（開關、分段選擇）；0 = 填滿
    virtual float height(Gfx &g, float width) = 0;
    virtual bool advance(float dt) { return false; }    // 回傳是否還在動
    virtual void paint(Gfx &g) = 0;
    virtual bool down(float x, float y, long t) { return false; }   // 回傳是否接手這次拖動
    virtual void move(float x, float y, long t) {}
    virtual void up(float x, float y, long t) {}
    virtual void cancel() {}
};

Widget *make_switch(bool on, std::function<void(bool)> changed);
Widget *make_slider(int steps, int value, std::function<void(int)> live, std::function<void()> done);
void slider_set(Widget *w, int value);
Widget *make_tabs(std::vector<std::wstring> names, int selected, std::function<void(int)> pick);
void tabs_set(Widget *w, std::vector<std::wstring> names, int selected);

struct Slide : Widget {
    std::function<void(Slide *)> confirm;   // 滑到底
    std::function<void()> stop;             // 完成後點勾
    std::function<void()> changed;          // 狀態變了
    virtual void success() = 0;             // 外面的動作完成：圓鈕變成勾
    virtual void unlock() = 0;              // 回到平常
    virtual bool done() = 0;
    virtual void slide_to_end() = 0;        // 快捷鍵：自己滑到底
    virtual void set_labels(const std::wstring &label, const std::wstring &pending, const std::wstring &ok) = 0;
};
Slide *make_slide(const std::wstring &label, const std::wstring &pending, const std::wstring &ok, bool done);
