// 連線與鍵鼠接管。
//
// 三條執行緒：
//   - 輸入：一個看不見的訊息視窗收 Raw Input 的滑鼠（原始位移，不經 Windows 加速）；接管時再掛低層鍵盤鉤子，
//     讀到的按鍵全部吃掉，電腦上的程式收不到，Win 鍵、Alt+Tab 也可以擋。
//   - 連線：找板子、開串口、送 kmlink 幀（有變化就送，最快 1 ms 一幀；沒變化每 10 ms 一幀當心跳），讀板子的狀態行。
//   - UI（main.cpp）：接管時把游標鎖在自己的視窗中央並藏起來，點擊落在自己身上；視窗失去焦點就結束接管。
#include "app.h"
#include "net.h"
#include <setupapi.h>
#include <mmsystem.h>
#include <stdio.h>
#include <string.h>
extern "C" {
#include "kmlink.h"
}

static const GUID PORTS_CLASS = {0x4D36E978, 0xE325, 0x11CE, {0xBF, 0xC1, 0x08, 0x00, 0x2B, 0xE1, 0x03, 0x18}};

std::vector<PortInfo> list_ports()
{
    std::vector<PortInfo> out;
    HDEVINFO set = SetupDiGetClassDevsW(&PORTS_CLASS, nullptr, nullptr, DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE) return out;
    SP_DEVINFO_DATA dev = {sizeof dev};
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &dev); i++) {
        HKEY key = SetupDiOpenDevRegKey(set, &dev, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
        if (key == INVALID_HANDLE_VALUE) continue;
        wchar_t name[64] = {};
        DWORD size = sizeof name - sizeof(wchar_t), type = 0;
        LONG r = RegQueryValueExW(key, L"PortName", nullptr, &type, (BYTE *)name, &size);
        RegCloseKey(key);
        if (r != ERROR_SUCCESS || wcsncmp(name, L"COM", 3)) continue;
        wchar_t desc[256] = {}, hw[512] = {};
        SetupDiGetDeviceRegistryPropertyW(set, &dev, SPDRP_FRIENDLYNAME, nullptr, (BYTE *)desc, sizeof desc - 2, nullptr);
        SetupDiGetDeviceRegistryPropertyW(set, &dev, SPDRP_HARDWAREID, nullptr, (BYTE *)hw, sizeof hw - 4, nullptr);
        bool likely = wcsstr(hw, L"VID_1A86") || wcsstr(hw, L"VID_303A") || wcsstr(hw, L"vid_1a86") || wcsstr(hw, L"vid_303a");
        PortInfo p = {name, desc, likely};
        p.rom = (wcsstr(hw, L"VID_303A") || wcsstr(hw, L"vid_303a")) && (wcsstr(hw, L"PID_1001") || wcsstr(hw, L"pid_1001"));
        out.push_back(p);
    }
    SetupDiDestroyDeviceInfoList(set);
    std::sort(out.begin(), out.end(), [](const PortInfo &a, const PortInfo &b) { return _wtoi(a.name.c_str() + 3) < _wtoi(b.name.c_str() + 3); });
    return out;
}

// ================================================================ 共用狀態

static CRITICAL_SECTION cs;
static HANDLE changed;                      // 鍵鼠狀態變了：叫醒連線執行緒立刻送
static HWND notify_wnd, input_wnd;
static volatile bool running, capture_on, block_sys = true;
static float scale = 1;
static float look_scale = 1;
static volatile int mouse_mode = -1;
static std::wstring want_port;              // 使用者選的串口，空 = 自動
static volatile LONG want_mode = -1;        // 要送給板子的換模式指令，-1 = 沒有
static volatile LONG want_cfg = 0;
static volatile bool paused, pause_ack;   // 燒錄中：不碰串口；pause_ack = 連線執行緒已經放掉串口

static uint8_t mods, buttons;
static std::vector<uint8_t> pressed;        // 按下順序；送前 6 個
static int32_t acc_x, acc_y, acc_wheel;
static float frac_x, frac_y;
static int wheel_rest;
static LONG mouse_events, frames_sent;
static int hz_mouse, hz_frames;

static BoardStatus st;                      // 受 cs 保護

// 程式一載入就建立：設定函式可能在 io::start 之前被呼叫
static struct Init {
    Init() {
        InitializeCriticalSection(&cs);
        changed = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    }
} init_once;

static void poke() { SetEvent(changed); }

static void clear_input()
{
    EnterCriticalSection(&cs);
    mods = buttons = 0;
    pressed.clear();
    LeaveCriticalSection(&cs);
    poke();
}

// ================================================================ 按鍵：掃描碼 → USB HID 鍵碼

static uint8_t hid_from_scan(DWORD scan, bool ext, DWORD vk)
{
    if (vk == VK_PAUSE) return 0x48;
    if (vk == VK_NUMLOCK) return 0x53;
    static const uint8_t base[0x59] = {
        0, 0x29, 0x1E, 0x1F, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x2D, 0x2E, 0x2A, 0x2B,   // 00-0F
        0x14, 0x1A, 0x08, 0x15, 0x17, 0x1C, 0x18, 0x0C, 0x12, 0x13, 0x2F, 0x30, 0x28, 0xE0, 0x04, 0x16, // 10-1F
        0x07, 0x09, 0x0A, 0x0B, 0x0D, 0x0E, 0x0F, 0x33, 0x34, 0x35, 0xE1, 0x31, 0x1D, 0x1B, 0x06, 0x19, // 20-2F
        0x05, 0x11, 0x10, 0x36, 0x37, 0x38, 0xE5, 0x55, 0xE2, 0x2C, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, // 30-3F
        0x3F, 0x40, 0x41, 0x42, 0x43, 0x53, 0x47, 0x5F, 0x60, 0x61, 0x56, 0x5C, 0x5D, 0x5E, 0x57, 0x59, // 40-4F
        0x5A, 0x5B, 0x62, 0x63, 0, 0, 0x64, 0x44, 0x45,                                                 // 50-58
    };
    if (!ext) return scan < sizeof base ? base[scan] : 0;
    switch (scan) {
    case 0x1C: return 0x58;  // 數字鍵盤 Enter
    case 0x1D: return 0xE4;  // 右 Ctrl
    case 0x35: return 0x54;  // 數字鍵盤 /
    case 0x37: return 0x46;  // Print Screen
    case 0x38: return 0xE6;  // 右 Alt
    case 0x47: return 0x4A;  // Home
    case 0x48: return 0x52;  // ↑
    case 0x49: return 0x4B;  // Page Up
    case 0x4B: return 0x50;  // ←
    case 0x4D: return 0x4F;  // →
    case 0x4F: return 0x4D;  // End
    case 0x50: return 0x51;  // ↓
    case 0x51: return 0x4E;  // Page Down
    case 0x52: return 0x49;  // Insert
    case 0x53: return 0x4C;  // Delete
    case 0x5B: return 0xE3;  // 左 Win
    case 0x5C: return 0xE7;  // 右 Win
    case 0x5D: return 0x65;  // 選單鍵
    }
    return 0;                // 0x2A、0x36 帶 E0：NumLock 時系統補的假 Shift，不要
}

static void key(uint8_t code, bool down)
{
    if (!code) return;
    EnterCriticalSection(&cs);
    if (code >= 0xE0) {
        uint8_t bit = 1 << (code - 0xE0);
        mods = down ? mods | bit : mods & ~bit;
    } else {
        auto it = std::find(pressed.begin(), pressed.end(), code);
        if (down && it == pressed.end()) pressed.push_back(code);
        if (!down && it != pressed.end()) pressed.erase(it);
    }
    LeaveCriticalSection(&cs);
    poke();
}

static HHOOK kb_hook;
static volatile unsigned stop_mods = MOD_CONTROL | MOD_ALT, stop_vk = VK_F12;   // 結束接管的組合鍵（MOD_*、VK_*）
// 接管時按著的修飾鍵，鉤子自己記。被鉤子吃掉的按鍵不會更新 GetAsyncKeyState，所以不能靠它判斷 Ctrl、Alt
static bool held_l[4], held_r[4];           // 0 Ctrl、1 Alt、2 Shift、3 Win

static int mod_index(DWORD vk, bool *right)
{
    switch (vk) {
    case VK_LCONTROL: *right = false; return 0;
    case VK_RCONTROL: *right = true;  return 0;
    case VK_LMENU:    *right = false; return 1;
    case VK_RMENU:    *right = true;  return 1;
    case VK_LSHIFT:   *right = false; return 2;
    case VK_RSHIFT:   *right = true;  return 2;
    case VK_LWIN:     *right = false; return 3;
    case VK_RWIN:     *right = true;  return 3;
    }
    return -1;
}

static unsigned held_mods()
{
    static const unsigned BIT[4] = {MOD_CONTROL, MOD_ALT, MOD_SHIFT, MOD_WIN};
    unsigned m = 0;
    for (int i = 0; i < 4; i++) if (held_l[i] || held_r[i]) m |= BIT[i];
    return m;
}

// 開始接管時（鉤子掛上前）讀一次實際按著的修飾鍵，之後由鉤子自己更新
static void sync_held()
{
    static const int L[4] = {VK_LCONTROL, VK_LMENU, VK_LSHIFT, VK_LWIN}, R[4] = {VK_RCONTROL, VK_RMENU, VK_RSHIFT, VK_RWIN};
    for (int i = 0; i < 4; i++) {
        held_l[i] = GetAsyncKeyState(L[i]) & 0x8000;
        held_r[i] = GetAsyncKeyState(R[i]) & 0x8000;
    }
}

static LRESULT CALLBACK kb_proc(int code, WPARAM w, LPARAM l)
{
    if (code != HC_ACTION || !capture_on) return CallNextHookEx(kb_hook, code, w, l);
    const KBDLLHOOKSTRUCT *k = (const KBDLLHOOKSTRUCT *)l;
    if (k->flags & LLKHF_INJECTED) return CallNextHookEx(kb_hook, code, w, l);   // 別的程式模擬的按鍵不管
    bool down = w == WM_KEYDOWN || w == WM_SYSKEYDOWN;
    bool right;
    int mi = mod_index(k->vkCode, &right);
    if (mi >= 0) (right ? held_r : held_l)[mi] = down;
    // 結束接管的組合鍵：不送給手機（要的修飾鍵都按著就算，多按了別的修飾鍵也行）
    unsigned sm = stop_mods;
    if (k->vkCode == stop_vk && (held_mods() & sm) == sm) {
        if (down) PostMessageW(notify_wnd, WM_IO_STOP, 0, 0);
        return 1;
    }
    key(hid_from_scan(k->scanCode, k->flags & LLKHF_EXTENDED, k->vkCode), down);
    if (!block_sys) {                       // 不擋系統按鍵：Win 鍵和 Alt 組合照常給 Windows（切走後接管會結束）
        bool sys = k->vkCode == VK_LWIN || k->vkCode == VK_RWIN || (k->flags & LLKHF_ALTDOWN) || k->vkCode == VK_MENU ||
                   k->vkCode == VK_LMENU || k->vkCode == VK_RMENU || k->vkCode == VK_ESCAPE;
        if (sys) return CallNextHookEx(kb_hook, code, w, l);
    }
    return 1;                               // 電腦上的程式收不到
}

// ================================================================ 輸入執行緒

#define WM_HOOK (WM_APP + 10)

static void mouse(const RAWMOUSE &m)
{
    if (!capture_on) return;
    EnterCriticalSection(&cs);
    bool moved = false;
    if (!(m.usFlags & MOUSE_MOVE_ABSOLUTE) && (m.lLastX || m.lLastY)) {   // 遠端桌面、繪圖板的絕對座標不管
        float active_scale = mouse_mode > 0 ? look_scale : scale;
        frac_x += m.lLastX * active_scale;
        frac_y += m.lLastY * active_scale;
        int dx = (int)floorf(frac_x), dy = (int)floorf(frac_y);
        frac_x -= dx;
        frac_y -= dy;
        acc_x += dx;
        acc_y += dy;
        moved = true;
    }
    USHORT f = m.usButtonFlags;
    static const USHORT dn[5] = {RI_MOUSE_BUTTON_1_DOWN, RI_MOUSE_BUTTON_2_DOWN, RI_MOUSE_BUTTON_3_DOWN, RI_MOUSE_BUTTON_4_DOWN, RI_MOUSE_BUTTON_5_DOWN};
    static const USHORT upf[5] = {RI_MOUSE_BUTTON_1_UP, RI_MOUSE_BUTTON_2_UP, RI_MOUSE_BUTTON_3_UP, RI_MOUSE_BUTTON_4_UP, RI_MOUSE_BUTTON_5_UP};
    for (int i = 0; i < 5; i++) {
        if (f & dn[i]) buttons |= 1 << i;
        if (f & upf[i]) buttons &= ~(1 << i);
    }
    if (f & RI_MOUSE_WHEEL) {               // 一格 120；高解析度滾輪累積到一格再算
        wheel_rest += (SHORT)m.usButtonData;
        int n = wheel_rest / WHEEL_DELTA;
        wheel_rest -= n * WHEEL_DELTA;
        acc_wheel += n;
    }
    LeaveCriticalSection(&cs);
    if (moved) InterlockedIncrement(&mouse_events);
    poke();
}

static LRESULT CALLBACK input_proc(HWND h, UINT msg, WPARAM w, LPARAM l)
{
    if (msg == WM_INPUT) {
        alignas(8) BYTE buf[sizeof(RAWINPUT) + 64];
        UINT size = sizeof buf;
        if (GetRawInputData((HRAWINPUT)l, RID_INPUT, buf, &size, sizeof(RAWINPUTHEADER)) != (UINT)-1) {
            const RAWINPUT *ri = (const RAWINPUT *)buf;
            if (ri->header.dwType == RIM_TYPEMOUSE) mouse(ri->data.mouse);
        }
        return DefWindowProcW(h, msg, w, l);
    }
    if (msg == WM_HOOK) {
        if (w && !kb_hook) kb_hook = SetWindowsHookExW(WH_KEYBOARD_LL, kb_proc, GetModuleHandleW(nullptr), 0);
        if (!w && kb_hook) { UnhookWindowsHookEx(kb_hook); kb_hook = nullptr; }
        return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}

static DWORD WINAPI input_thread(void *ready)
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    WNDCLASSW wc = {};
    wc.lpfnWndProc = input_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"CHYKeymapperInput";
    RegisterClassW(&wc);
    input_wnd = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
    RAWINPUTDEVICE rid = {0x01, 0x02, RIDEV_INPUTSINK, input_wnd};   // 滑鼠；視窗不在前景也收得到
    RegisterRawInputDevices(&rid, 1, sizeof rid);
    SetEvent((HANDLE)ready);
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) DispatchMessageW(&m);
    if (kb_hook) UnhookWindowsHookEx(kb_hook);
    return 0;
}

// ================================================================ 連線執行緒

static HANDLE port = INVALID_HANDLE_VALUE;
static char line_buf[14000];                 // #KMC 帶最多 32 份配置名稱的 JSON
static int line_len;
static DWORD last_status;                   // 上次收到狀態行的時間

static HANDLE open_port(const std::wstring &name)
{
    std::wstring path = L"\\\\.\\" + name;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return h;
    // 板子的 DTR、RTS 接到 IO0 和 EN（燒錄時自動重開機用）。先放掉 RTS 再放掉 DTR，中間不會出現「只有 RTS」把板子重開
    EscapeCommFunction(h, CLRRTS);
    EscapeCommFunction(h, CLRDTR);
    SetupComm(h, 8192, 4096);
    DCB dcb = {sizeof dcb};
    GetCommState(h, &dcb);
    dcb.BaudRate = KMLINK_BAUD;
    dcb.ByteSize = 8;
    dcb.Parity = NOPARITY;
    dcb.StopBits = ONESTOPBIT;
    dcb.fBinary = TRUE;
    dcb.fParity = FALSE;
    dcb.fOutxCtsFlow = dcb.fOutxDsrFlow = FALSE;
    dcb.fDtrControl = DTR_CONTROL_DISABLE;
    dcb.fRtsControl = RTS_CONTROL_DISABLE;
    dcb.fOutX = dcb.fInX = FALSE;
    dcb.fDsrSensitivity = FALSE;
    dcb.fAbortOnError = FALSE;
    if (!SetCommState(h, &dcb)) { CloseHandle(h); return INVALID_HANDLE_VALUE; }
    COMMTIMEOUTS t = {MAXDWORD, 0, 0, 0, 100};   // 讀：有多少拿多少，立刻回來
    SetCommTimeouts(h, &t);
    PurgeComm(h, PURGE_RXCLEAR | PURGE_TXCLEAR);
    return h;
}

static void set_status(const BoardStatus &n)
{
    EnterCriticalSection(&cs);
    bool diff = n.board != st.board || n.open != st.open || n.phone != st.phone || n.app != st.app || n.src != st.src ||
                n.flags != st.flags || n.port != st.port || n.ios != st.ios || n.mouse_mode != st.mouse_mode ||
                n.board_id != st.board_id || n.cfg_id != st.cfg_id || n.cfg_reply != st.cfg_reply || n.configs != st.configs;
    st = n;
    mouse_mode = n.mouse_mode;
    LeaveCriticalSection(&cs);
    if (diff) PostMessageW(notify_wnd, WM_IO_STATUS, 0, 0);
}

static BoardStatus get_status()
{
    EnterCriticalSection(&cs);
    BoardStatus s = st;
    LeaveCriticalSection(&cs);
    return s;
}

static void read_configs(const char *line, BoardStatus *s)
{
    char *json;
    unsigned rev = strtoul(line + 5, &json, 10);
    if (*json != ' ') return;
    ++json;
    Json root = parse_json(std::vector<uint8_t>(json, json + strlen(json)));
    if (root["items"].t != Json::ARR || root["items"].a.size() > 32) return;
    auto items = std::make_shared<std::vector<GameConfig>>();
    for (const auto &c : root["items"].a) {
        if (c["id"].t != Json::NUM || c["id"].n < 1 || c["id"].n > 255 || c["name"].t != Json::STR) return;
        items->push_back({(unsigned)c["id"].n, wide(c["name"].s)});
    }
    s->configs = items;
    s->cfg_list_rev = rev;
}

// 讀串口裡已經到的資料，找狀態行。回傳 false = 串口壞了（拔掉）
static bool read_lines(HANDLE h, BoardStatus *s)
{
    char buf[512];
    DWORD n = 0;
    if (!ReadFile(h, buf, sizeof buf, &n, nullptr)) return false;
    for (DWORD i = 0; i < n; i++) {
        char c = buf[i];
        if (c == '\n' || c == '\r') {
            line_buf[line_len] = 0;
            int phone, app, src;
            unsigned flags;
            const char *at = strstr(line_buf, "#KM ");
            if (at && sscanf(at, "#KM phone=%d app=%d src=%d flags=%u", &phone, &app, &src, &flags) == 4) {
                s->board = true;
                s->phone = phone;
                s->app = app;
                s->src = src;
                s->flags = flags;
                const char *m = strstr(at, " ios=");
                s->ios = m && (m[5] == '0' || m[5] == '1') ? m[5] - '0' : -1;
                const char *v = strstr(at, " fw=");
                s->fw = v ? atoi(v + 4) : 0;
                const char *mode = strstr(at, " mode=");
                s->mouse_mode = mode ? atoi(mode + 6) : -1;
                const char *cfg = strstr(at, " cfg="), *rev = strstr(at, " cfgrev="), *board = strstr(at, " board=");
                uint64_t board_id = board ? strtoull(board + 7, nullptr, 16) : 0;
                if (board_id != s->board_id) s->configs.reset();
                s->board_id = board_id;
                s->cfg_id = cfg ? strtoul(cfg + 5, nullptr, 10) : 0;
                s->cfg_rev = rev ? strtoul(rev + 8, nullptr, 10) : 0;
                last_status = GetTickCount();
            } else if (!strncmp(line_buf, "#KMC ", 5)) read_configs(line_buf, s);
            else {
                unsigned id, ok;
                if (sscanf(line_buf, "#KMCS id=%u ok=%u", &id, &ok) == 2 && id > 0 && id <= 255) {
                    s->cfg_result = ok ? (int)id : -(int)id;
                    s->cfg_reply++;
                }
            }
            line_len = 0;
        } else if (line_len < (int)sizeof line_buf - 1) {
            line_buf[line_len++] = c;
        } else {
            line_len = 0;                   // 不是文字（開機時 115200 的訊息在 2 Mbps 下是亂碼）
        }
    }
    return true;
}

// 試一個串口：開起來等狀態行，最多 1.2 秒
static bool probe(const std::wstring &name)
{
    if (paused) return false;
    HANDLE h = open_port(name);
    if (h == INVALID_HANDLE_VALUE) return false;
    BoardStatus s;
    line_len = 0;
    DWORD start = GetTickCount();
    while (running && !paused && GetTickCount() - start < 1200) {
        if (!read_lines(h, &s)) break;
        if (s.board) {
            port = h;
            s.open = true;
            s.port = name;
            set_status(s);
            return true;
        }
        Sleep(20);
    }
    CloseHandle(h);
    return false;
}

static void connect()
{
    EnterCriticalSection(&cs);
    std::wstring want = want_port;
    LeaveCriticalSection(&cs);
    line_len = 0;
    if (!want.empty()) {                    // 手動選的：開得起來就用（舊版韌體沒有狀態行也能送）
        HANDLE h = open_port(want);
        if (h == INVALID_HANDLE_VALUE) return;
        port = h;
        last_status = GetTickCount();
        BoardStatus s;
        s.open = true;
        s.port = want;
        set_status(s);
        return;
    }
    std::vector<PortInfo> all = list_ports();
    for (int pass = 0; pass < 2 && port == INVALID_HANDLE_VALUE; pass++)   // 先試 CH34x／Espressif，再試其他
        for (auto &p : all)
            if (p.likely == (pass == 0) && running && probe(p.name)) break;
}

static void disconnect()
{
    if (port != INVALID_HANDLE_VALUE) CloseHandle(port);
    port = INVALID_HANDLE_VALUE;
    set_status(BoardStatus());
}

static bool write_command(const char *command)
{
    DWORD len = (DWORD)strlen(command), sent = 0;
    return WriteFile(port, command, len, &sent, nullptr) && sent == len;
}

static DWORD WINAPI link_thread(void *)
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    timeBeginPeriod(1);
    kmlink_state_t s = {};
    s.session = (uint8_t)(GetTickCount() ^ GetCurrentProcessId());
    kmlink_state_t sent = {};
    bool have_sent = false;
    LARGE_INTEGER freq, now;
    QueryPerformanceFrequency(&freq);
    double last_send = 0, last_rate = 0;
    DWORD cfg_query_at = 0;
    std::wstring opened_for;
    while (running) {
        if (paused) {                       // 燒錄：送一幀全部放開後關掉串口，等恢復
            if (port != INVALID_HANDLE_VALUE) {
                kmlink_state_t up = s;
                memset(up.keys, 0, sizeof up.keys);
                up.mods = up.buttons = 0;
                up.seq++;
                uint8_t frame[KMLINK_FRAME_LEN];
                kmlink_encode(&up, frame);
                DWORD w;
                WriteFile(port, frame, sizeof frame, &w, nullptr);
                disconnect();
            }
            pause_ack = true;
            Sleep(30);
            continue;
        }
        pause_ack = false;
        if (port == INVALID_HANDLE_VALUE) {
            connect();
            if (port == INVALID_HANDLE_VALUE) { WaitForSingleObject(changed, 1500); continue; }
            EnterCriticalSection(&cs);
            opened_for = want_port;
            LeaveCriticalSection(&cs);
            have_sent = false;
            cfg_query_at = 0;
        }
        WaitForSingleObject(changed, 1);
        BoardStatus bs = get_status();
        if (!read_lines(port, &bs)) { disconnect(); continue; }
        LONG cfg = InterlockedExchange(&want_cfg, 0);
        if (cfg && bs.board && bs.cfg_id) {
            char cmd[24];
            snprintf(cmd, sizeof cmd, "\n#KMCFG %ld\n", cfg);
            if (!write_command(cmd)) { disconnect(); continue; }
        }
        if (bs.board && bs.cfg_id && (!bs.configs || bs.cfg_rev != bs.cfg_list_rev) &&
            (!cfg_query_at || GetTickCount() - cfg_query_at >= 1000)) {
            if (!write_command("\n#KMCFG\n")) { disconnect(); continue; }
            cfg_query_at = GetTickCount();
        }
        LONG mode = InterlockedExchange(&want_mode, -1);
        if (mode >= 0) {                    // 文字指令夾在幀之間，板子的 kmlink 解析會跳過它；開頭的換行先結束任何半截的行
            char cmd[24];
            int len = snprintf(cmd, sizeof cmd, "\n#KMSET ios=%ld\n", mode);
            DWORD w = 0;
            if (!WriteFile(port, cmd, len, &w, nullptr) || w != (DWORD)len) { disconnect(); continue; }
            trace("送出換模式指令 ios=%ld", mode);
        }
        // 自動模式：3 秒沒有狀態行就重新找；換了串口設定也重新連
        EnterCriticalSection(&cs);
        bool switched = want_port != opened_for;
        LeaveCriticalSection(&cs);
        if (switched || (opened_for.empty() && GetTickCount() - last_status > 3000)) { disconnect(); continue; }
        if (bs.board && GetTickCount() - last_status > 3000) bs.board = false;   // 手動模式：板子沒回應
        if (!bs.board) bs.mouse_mode = -1;                                      // 沒有狀態列就不能沿用舊的視角模式
        set_status(bs);

        EnterCriticalSection(&cs);
        s.mods = mods;
        memset(s.keys, 0, sizeof s.keys);
        for (size_t i = 0; i < pressed.size() && i < 6; i++) s.keys[i] = pressed[i];
        s.buttons = buttons;
        s.x = (uint16_t)acc_x;
        s.y = (uint16_t)acc_y;
        s.wheel = (uint16_t)acc_wheel;
        LeaveCriticalSection(&cs);
        s.flags = KMLINK_F_KEYBOARD | KMLINK_F_MOUSE;
        QueryPerformanceCounter(&now);
        double t = (double)now.QuadPart * 1000 / freq.QuadPart;
        bool diff = !have_sent || memcmp(&s.mods, &sent.mods, offsetof(kmlink_state_t, flags) - offsetof(kmlink_state_t, mods));
        if ((diff && t - last_send >= 1) || t - last_send >= KMLINK_KEEPALIVE_MS) {
            s.seq++;
            uint8_t frame[KMLINK_FRAME_LEN];
            kmlink_encode(&s, frame);
            DWORD w = 0;
            if (!WriteFile(port, frame, sizeof frame, &w, nullptr) || w != sizeof frame) { disconnect(); continue; }
            sent = s;
            have_sent = true;
            last_send = t;
            InterlockedIncrement(&frames_sent);
        }
        if (t - last_rate >= 1000) {        // 每秒算一次回報率
            hz_mouse = InterlockedExchange(&mouse_events, 0);
            hz_frames = InterlockedExchange(&frames_sent, 0);
            last_rate = t;
        }
    }
    if (port != INVALID_HANDLE_VALUE) {     // 結束前送一幀全部放開
        memset(s.keys, 0, sizeof s.keys);
        s.mods = s.buttons = 0;
        s.seq++;
        uint8_t frame[KMLINK_FRAME_LEN];
        kmlink_encode(&s, frame);
        DWORD w;
        WriteFile(port, frame, sizeof frame, &w, nullptr);
        CloseHandle(port);
        port = INVALID_HANDLE_VALUE;
    }
    timeEndPeriod(1);
    return 0;
}

// ================================================================ 對外

static HANDLE threads[2];

void io::start(HWND n)
{
    notify_wnd = n;
    running = true;
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    threads[0] = CreateThread(nullptr, 0, input_thread, ready, 0, nullptr);
    WaitForSingleObject(ready, 3000);
    CloseHandle(ready);
    threads[1] = CreateThread(nullptr, 0, link_thread, nullptr, 0, nullptr);
}

void io::stop()
{
    end_capture();
    running = false;
    poke();
    PostMessageW(input_wnd, WM_QUIT, 0, 0);
    PostThreadMessageW(GetThreadId(threads[0]), WM_QUIT, 0, 0);
    WaitForMultipleObjects(2, threads, TRUE, 3000);
}

void io::begin_capture()
{
    if (capture_on) return;
    mouse_mode = 0;
    clear_input();
    sync_held();
    capture_on = true;
    SendMessageW(input_wnd, WM_HOOK, 1, 0);
}

void io::end_capture()
{
    if (!capture_on) return;
    capture_on = false;
    mouse_mode = 0;
    if (input_wnd) SendMessageW(input_wnd, WM_HOOK, 0, 0);
    clear_input();                          // 手機上的手指全部抬起
}

bool io::capturing() { return capture_on; }

void io::set_port(const std::wstring &p)
{
    EnterCriticalSection(&cs);
    want_port = p;
    LeaveCriticalSection(&cs);
    poke();
}

void io::pause(bool on)
{
    pause_ack = false;
    paused = on;
    poke();
    if (!on) return;
    for (int i = 0; i < 150 && !pause_ack; i++) Sleep(20);   // 最多等 3 秒（正在試串口時要等它放掉）   // 最多等 2 秒（probe 中的串口開著）
}

void io::request_mode(bool ios)
{
    InterlockedExchange(&want_mode, ios ? 1 : 0);
    poke();
}

void io::request_config(unsigned id)
{
    InterlockedExchange(&want_cfg, id);
    poke();
}

void io::set_scale(float s) { set_scales(s, look_scale); }
void io::set_scales(float normal, float look)
{
    EnterCriticalSection(&cs);
    scale = normal;
    look_scale = look;
    LeaveCriticalSection(&cs);
}
void io::set_block_system(bool b) { block_sys = b; }
void io::set_stop_key(unsigned mods, unsigned vk) { stop_mods = mods; stop_vk = vk; }
BoardStatus io::status() { return get_status(); }
void io::rates(int *m, int *f) { *m = hz_mouse; *f = hz_frames; }
