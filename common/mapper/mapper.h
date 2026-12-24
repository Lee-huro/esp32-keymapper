// 鍵鼠 -> 觸點。算法參考 QtScrcpyCore 的 inputconvertgame（Apache-2.0）：
// 搖桿漸進推出、視角到邊界後抬起並回到中心、停止移動一段時間後抬起。純 C，可在電腦上測試。
#pragma once
#include "kmlink.h"
#include "profile.h"
#include "hand.h"

#define MAPPER_SLOTS 8             // 0 搖桿，1 視角，2..7 按鍵（雙指接力時 2 也給視角）

// 輪盤移動風格：存在 NVS "keymap"/"joycfg"，不改 profile 二進位格式以維持 APP／Windows 相容
enum {
    JOY_CLASSIC = 0,               // 經典 8 向（分段 S 曲線＋圓弧換向＋折線微動）
    JOY_CRISP   = 1,               // 競技俐落
    JOY_NATURAL = 2,               // 自然擬人（預設）
    JOY_DEEP    = 3,               // 深度隨機
    JOY_STYLE_DEFAULT = JOY_NATURAL,
};
static inline bool joy_style_valid(uint8_t s) { return s <= JOY_DEEP; }

// 滑動軌跡曲線算法
enum {
    CURVE_SPRING = 0,              // 生理彈簧弧（指腹四階阻尼單弧）
    CURVE_BEZIER = 1,              // 雙控點三階貝塞爾曲線（非對稱控點＋隨機微反曲）
    CURVE_SWAVE  = 2,              // 不規則 S 擺線（貝塞爾疊加非整數頻率手搓諧波）
    CURVE_SPIRAL = 3,              // 渦旋迴旋弧（外甩螺旋膨脹＋末端迴旋收鉤）
    CURVE_MIX    = 4,              // 混合隨機（每次滑動在四種不規則曲線間隨機切換）
};
static inline bool joy_curve_valid(uint8_t c) { return c <= CURVE_MIX; }

// 輪盤擬真可調參數（百分比／度數，網頁滑桿可即時微調並存於 NVS "keymap"/"joycfg"）
typedef struct {
    uint8_t roam_pct;              // 0..100：圈幅與虛擬圓心游走跨度（打破同心圓重合的程度）
    uint8_t angle_deg;             // 0..25 ：方向隨機偏角上限（度）
    uint8_t arc_pct;               // 0..100：曲線彎曲與不規則度（控制貝塞爾控點歪斜／S 擺幅／掉頭圓弧）
    uint8_t speed_pct;             // 10..100：整體跟手反應速度（越大越俐落，越小慣性越柔和）
    uint8_t sprint_jitter;         // 0..30 ：斜向奔跑角度單次按住期間持續隨機游走範圍（±度，0 = 固定角度）
    uint16_t hold_ms;              // 0..2000：延遲抬手毫秒數（0 = 關閉；開啟後放開方向鍵先滑回中心死區不抬指，延遲期內按新鍵直接滑過去）
    uint8_t curve_algo;            // 0..4  ：滑動曲線算法（CURVE_*）
    uint8_t speed_var;             // 0..100：滑動過程中的速度隨機變化程度（0 = 固定速度節奏，越大單次滑動忽快忽慢越明顯）
} joy_tune_t;

joy_tune_t joy_preset_tune(uint8_t style);
void joy_tune_sanitize(joy_tune_t *t);

// 輪盤的互斥階段，按新方向時從目前位置回到 JOY_TRACK。
typedef enum { JOY_TRACK, JOY_TAIL, JOY_HOLD, JOY_RETURN, JOY_CENTER } joy_phase_t;

typedef struct { bool down; float x, y; } touch_t;      // 遊戲方向比例 0..1

typedef struct {
    touch_t touch[MAPPER_SLOTS];
    bool game_mode;                // false = 不輸出觸控（沒有鍵位、編輯中）；位移和滾輪累積在 mouse_*，由呼叫端取用後清零
    int32_t mouse_dx, mouse_dy, mouse_wheel;
    uint8_t mouse_buttons;

    bool cursor_enabled;           // 懸浮窗在線，才能顯示游標
    bool cursor_on;                // 切換鍵按出來的游標（懸浮窗短暫失聯時保留，恢復後再顯示）
    bool cursor_fresh;             // 下次出現時回到設定的位置（只有按切換鍵叫出來時）
    bool cursor_active, suppress_left, cursor_gap, left_prev, menu_active;
    float cursor_x, cursor_y;
    uint32_t cursor_change_ms, cursor_press_ms, cursor_seq;
    int8_t cursor_menu;             // 正在顯示游標的多功能按鍵，-1 = 無
    uint8_t cursor_double_code, cursor_double_phase;
    bool cursor_double_prev, suppress_double;

    // 以下為內部狀態
    bool has_base, toggle_prev;
    // 背包鍵目前是不是打開的（每個節點一位）。mapper_release 不清：鍵鼠短暫斷線後下一下仍是關閉；換鍵位時呼叫端清零
    uint64_t bag_open;
    // 關閉背包後的視角手指：0 平常，1 等背包畫面收掉（先不按下），2 已按下、等著重按一次，3 正在重按
    uint8_t bag_look;
    uint32_t bag_close_ms;
    bool sprint_latched, shift_prev;   // 切換奔跑：按一下 Shift 鎖定奔跑，再按一下才取消
    uint8_t session;
    uint16_t base_x, base_y, base_wheel;
    uint32_t offset_seed;
    // 按鍵手指剛放開的時間：歇一下才重用，手機才看得到抬起（見 mapper.c 的 alloc_slot）。每位一槽
    uint8_t slot_down, slot_rest;
    uint32_t slot_lift_ms[MAPPER_SLOTS];
    uint8_t slot_limit;            // 按鍵最多用到第幾槽（不含），預設 MAPPER_SLOTS；iOS 觸控板 7 指、留一格墊底，設成 6
    // 雙指接力的交接時間（毫秒）：新指按下後至少等 relay_min 才放開舊指，平常重疊 relay_short..relay_long（隨機）。
    // 預設照 Android 調；iOS 的觸控經縮放轉換，新指的按下晚一點才到遊戲，要重疊久一點
    uint8_t relay_min, relay_short, relay_long;
    // 接力重疊期間新指也跟著動（按下停 LOOK_SETTLE_MS 後和舊指同步位移）：遊戲若改跟最新按下的手指，
    // 重疊期間轉動也不會停。2026-12-10 iOS 實測接力本身沒有空檔，但新指要原地停 38–46 ms，推測是黏手的原因
    bool relay_follow;
    // iOS 防卡視角下，單按 1 個方向鍵且墊底尚未鎖定時，暫停雙指接力重疊以避免湊出第 3 指半途拍下墊底搶視角
    bool suppress_relay;
    // 視角手指按下（起步、換手）後，累積的位移分幾步補完（每步約 1 ms）。預設 12；iOS 用 3（2026-12-10 實測起步較跟手）
    uint8_t catchup_window;
    bool relay_moving;                     // 新指已補完接手時的位移，後續跟著舊指同步移動
    bool relay_guarded;                   // Android 輪盤移動、快速甩動或低回報率時，只交接、不同步滑動
    float relay_ax, relay_ay;              // 補償起點，指向新指還沒有跟上的那段位移的起始位置
    // 輪盤手勢模型（APP 採樣頁錄的）；NULL 或沒有推出軌跡時照舊用內建的弧線和微動。換模型後要呼叫 mapper_release
    const hand_t *hand;
    int8_t joy_ta, joy_tb;                 // 這段移動混合的兩條軌跡，-1 = 這段不用模型
    float joy_tw, joy_tside;               // 混合比例、側向的正負
    float joy_reach;                       // 這次推出的距離（輪盤半徑為 1；照手勢模型可能推到圈外），轉向時保持
    float joy_hx, joy_hy;                  // 按住時停的位置（微動繞著它）
    bool joy_arc;                          // 這段沿圓弧走（轉向）：角度和半徑一起內插，不切過輪盤裡面
    bool joy_sprint;                       // 目前的目標是奔跑鈕：放開時要先拉回中心，避免遊戲鎖定自動奔跑
    float joy_px, joy_py, joy_dx, joy_dy;
    float joy_cx, joy_cy;                  // 這次按下的輪盤中心（比例）；有隨機框時每次按下重新取
    float joy_tx, joy_ty, joy_fx, joy_fy, joy_gx, joy_gy, joy_bow;   // 目標方向、本段移動的起點、終點和弧度
    uint32_t joy_seg_ms, joy_seg_len, joy_push_end;
    uint8_t joy_style;                     // JOY_* 輪盤移動風格（mapper_release 保留）
    bool joy_tune_custom;                  // true = 使用 joy_tune 自訂滑桿值；false = 自動跟隨 joy_style 預設值
    joy_tune_t joy_tune;                   // 使用者自訂擬真參數（mapper_release 保留）
    bool android_touch;                   // Android 觸控螢幕輸出限速、邊距和穩態節流
    bool joy_wait;                        // 首次按下尚未送出或 USB 持續忙，暫停累積輸出位移
    bool joy_quiet, joy_launching;
    uint8_t joy_cmd;                      // 方向和奔跑狀態，變動時結束穩態
    joy_phase_t joy_phase;
    bool joy_sp_active;                    // 目前正處於奔跑斜向角度連續游走期
    bool joy_has_raw;                      // 已記錄上一次按鍵原始角度
    int8_t joy_turn_dir;                   // 連續轉向方向（+1 順時針、-1 逆時針、0 無）
    uint16_t joy_turn_gap;                 // 最近兩次同向 45° 換鍵間隔（ms）
    uint32_t joy_last_ms, joy_turn_ms, joy_idle_ms, joy_dir_ms;
    float joy_vx, joy_vy;                  // 擬真輪盤連續速度（半徑／ms）
    float joy_ahx, joy_ahy;                // 四階筆鋒前級平滑錨點（確保加速度連續無尖角）
    float joy_bias_a, joy_arch_k;          // 自然基準角偏置（rad）、本段內外弧曲率
    float joy_ell_rot, joy_ell_aspect;     // 隨機進動的拇指橢圓長軸傾角與扁率
    float joy_raw_prev;                    // 上一次按鍵原始角度（rad）
    float joy_turn_rate, joy_turn_lead;    // 連續 WASD 轉圈角速度估計（rad/ms）與無縫超前角（rad）
    float joy_ou_a1, joy_ou_af;            // 宏觀平滑角度 OU 游走（rad）
    float joy_ou_r1, joy_ou_rf;            // 宏觀大跨度半徑 OU 游走（打破同心圓重合）
    float joy_roam_x, joy_roam_y;          // 游走虛擬圓心目標（模擬盲操無固定圓心刻度）
    float joy_roam_fx, joy_roam_fy;        // 游走虛擬圓心平滑值
    float joy_orb_phase, joy_orb_w;        // 按住時的慢速橢圓微旋渦相位與角頻率（防頂點停死出尖角）
    float joy_u_nx, joy_u_ny, joy_u_amp;   // 掉頭／慢速換向的橫向圓弧迴旋導引向量與幅度（U 型髮夾彎）
    float joy_sp_phase, joy_sp_w;          // 斜向奔跑單次持續游走的變頻相位與角速度
    float joy_sp_ou, joy_sp_lp;            // 斜向奔跑單次持續游走的隨機包絡與低通平滑值（-1..+1）
    uint8_t joy_seg_algo;                  // 本段實際採用的滑動曲線算法（0..3）
    float joy_seg_u, joy_seg_rate;         // 本段不規則曲線進度（0..1）與基準推進率（1/ms）
    float joy_bz_t1, joy_bz_t2;            // 三階貝塞爾非對稱縱向控點比例
    float joy_bz_d1, joy_bz_d2;            // 三階貝塞爾非對稱橫向控點偏移
    float joy_sw_amp, joy_sw_freq, joy_sw_phase; // 不規則 S 擺線／渦旋膨脹的振幅、非整數頻率與隨機相位
    float joy_tempo, joy_ou_v;             // 本段整體快慢隨機倍率、滑動過程連續肌力速度 OU 波動
    float joy_vw_skew, joy_vw_rip;         // 單次滑動內部前後快慢偏斜與中途次運動頓挫波幅
    float joy_vw_freq, joy_vw_phase;       // 單次滑動內部速度波動頻率與相位
    float joy_yaw_lp;                      // 右手滑鼠水平角速度低通濾波（視角微耦合）
    float look_px, look_py, carry_x, carry_y;
    float look_vx, look_vy;                // 近期移動方向（約 50ms 平均）
    float look_fx, look_fy;                // 反應較快的速度（約 8ms），用來算接力提前量
    uint32_t look_last_ms, look_lift_ms, look_press_ms, relay_ms;
    uint8_t relay_hold;             // 這次接力要重疊多久（ms），每次隨機
    bool look_lifting, look_rejoin, relay;
    uint8_t catchup_steps;                 // 剩餘幾步補完換手期間累積的位移
    uint8_t look_slot;                     // 目前負責視角的手指
    // mx/my：多功能鍵被鼠標拖動的距離（像素）。phase/key_ms/gap_ms：有觸發旗標的按鍵（見 step_flagged）
    struct { bool pressed, latched, menu_started; int8_t slot; uint8_t phase, taps; uint32_t start_ms, key_ms, gap_ms, rseed; float dx, dy, mx, my; } node[PROFILE_MAX_NODES];
} mapper_t;

void mapper_init(mapper_t *m);
// 套用已驗證的輪盤設定，保留當前觸點和收指計時。
void mapper_set_joy(mapper_t *m, uint8_t style, joy_tune_t tune);
// 鬆開全部手指（斷線、換設定、進入編輯時呼叫）。不改變遊戲/鼠標模式。
void mapper_release(mapper_t *m);
// 約每 1ms 呼叫一次
void mapper_step(mapper_t *m, const profile_t *p, const kmlink_state_t *in, uint32_t now_ms);

// 某個代碼目前是否按下（滾輪除外）
bool mapper_code_down(const kmlink_state_t *in, uint8_t code);
// 遊戲方向 -> 手機直屏方向（Android 觸控屏座標固定為直屏）
void mapper_to_panel(uint8_t rotation, float x, float y, float *px, float *py);

// 手機接外接顯示器（HDMI）鏡像時，Android 把 USB 觸控螢幕改對應到那台顯示器，畫面在裡面等比例置中、有黑邊。
// 遊戲畫面 (0..1) 先縮放位移到顯示器上的內容範圍，再依顯示器方向旋轉。沒接顯示器時是整面 (0, 0, 1, 1)。
typedef struct { uint8_t rotation; float x, y, w, h; } panel_map_t;
#define PANEL_MAP_LEN 9
// 內容：方向、x、y、w、h（各 int16 小端，1/16384）。不合法時回傳 false，*m 不變
bool panel_map_parse(const uint8_t *d, uint16_t len, panel_map_t *m);
void panel_map_apply(const panel_map_t *m, float x, float y, float *px, float *py);
