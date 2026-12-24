#include "mapper.h"
#include <math.h>
#include <string.h>

#define JOY_START_PX   20.f     // 輪盤每次按下的起始點在中心這個半徑內隨機（設定畫面像素），同一個點按太多次有些遊戲會不認
#define JOY_START_R    .15f     // 且不超過輪盤半徑的這個比例，固定輪盤的遊戲推的方向最多偏約 8°
#define JOY_PUSH_MIN_MS 90      // 從中心推到底的時間，每次按下在此範圍內隨機
#define JOY_PUSH_MAX_MS 120
#define JOY_TURN_MS    40       // 改向時每移動一個輪盤半徑的時間
#define JOY_BOW_MIN    .06f     // 拖動軌跡的側向弧度（相對行程），左右方向隨機
#define JOY_BOW_MAX    .12f
#define JOY_RETURN_MS  60       // 奔跑中放開方向鍵，先拉回中心的時間
#define JOY_CENTER_MS  20       // 回到中心後停多久再抬起（略多於 60fps 一幀），避免遊戲鎖定自動奔跑
#define JOY_WANDER_PX  5.f      // 推到底後的微動範圍半徑（設定畫面像素），0 = 關閉
#define JOY_WANDER_R   .04f     // 微動範圍不超過輪盤半徑的這個比例
#define JOY_WANDER_MIN_MS 70    // 每段微動的時間範圍
#define JOY_WANDER_MAX_MS 160
#define LOOK_IDLE_MS   300      // 鼠標停多久後抬起視角手指
#define LOOK_LIFT_MS   12       // 到邊界後抬起多久再按下；太短遊戲可能看不到抬起
#define LOOK_SETTLE_MS 4        // 按下後停多久才移動，避免按下和位移被併成一步而丟失
#define STEADY_MS      18       // 穩定模式：抬起、按下各停這麼久（略多於 60fps 一幀）
#define LOOK_BIAS      .35f     // 換手起點離中心多遠（相對區域大小）
#define RELAY_MARGIN   .12f     // 離邊緣多近開始接力（最小值，速度快時自動加大）
#define RELAY_MS       24       // 重疊時間上限，也用來估算要提前多遠開始接力
#define RELAY_SHORT_MS 12       // 每次接力的重疊時間在 RELAY_SHORT_MS..RELAY_MS 之間隨機；快到邊界時提前交接
#define RELAY_MIN_MS    4       // 留時間讓手機收到按下和抬起
#define CATCHUP_STEPS  12       // 分攤換手積壓，當前輸入仍即時送出
// Android 送包端會保留首次按下的位置。讓小幅壓槍在按下後 2 ms 開始、5 ms 內補完。
#define ANDROID_LOOK_SETTLE_MS 2
#define ANDROID_LOOK_CATCHUP   4
// 允許在 8 ms 輪詢下先送新指按下，再送同步移動，避免換手時重送舊指已走的距離。
#define ANDROID_RELAY_SHORT_MS 16
#define ANDROID_RELAY_LONG_MS  18
#define MIN_TAP_MS     25       // 點擊至少按住多久，避免低幀率遊戲漏掉
#define TAP_GAP_MS     20       // 同一個按鍵抬起後至少隔多久再按下（略多於 60fps 一幀），遊戲才看得到抬起
#define SLOT_REST_MS   20       // 手指放開後先歇這麼久，期間的新按鍵用別根手指
#define SLOT_REST_MIN_MS 4      // 沒有別根可用時至少歇這麼久（留時間讓手機收到抬起）
#define REPEAT_MIN_MS  (MIN_TAP_MS + TAP_GAP_MS)
// 點「關」之後背包畫面還在。視角手指這時按下會落在背包上，遊戲不把它當視角；鼠標一直動（尤其雙指接力）手指就一直不離開，
// 視角卡住，要呼出再隱藏游標才恢復。所以從點「關」起先等 BAG_LOOK_MS 才按，之後再重按一次，遊戲收畫面較慢也會自己恢復
#define BAG_LOOK_MS    (MIN_TAP_MS + 150)
#define BAG_REPRESS_MS 600
#define SWIPE_MS       120
#define MENU_HOLD_MS   200      // 多功能鍵按住超過這個時間，鼠標改為拖動它的手指
#define FIRST_TAP_SLOT 2

#define JOY_SAFE_LEFT  0.028f   // 左側防誤觸安全邊距（避開 Android/iOS 系統側滑返回與遊戲助手邊緣抑制區）
#define JOY_SAFE_TOP   0.030f   // 頂部安全邊距（避開頂部狀態列／通知中心下拉區）
#define JOY_SAFE_BOT   0.962f   // 底部防誤觸安全邊距（避開 Android 全面屏手勢白條與 iOS 底部 Home 橫條）
#define JOY_SAFE_MID   0.440f   // 右側中線硬上限（絕不跨入右半屏視角分區）
#define JOY_SAFE_LOOK  0.035f   // 與視角框左緣（look_x）保持的最小安全隔離帶

static float frac(uint16_t v) { return v / 65535.0f; }
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

static float joy_right_limit(const profile_t *p, float ox)
{
    float wall = p->look_w ? fminf(JOY_SAFE_MID, frac(p->look_x) - JOY_SAFE_LOOK) : JOY_SAFE_MID;
    return wall < ox + .04f ? fminf(.48f, ox + .04f) : wall;
}

// 以輪盤中心和視角框限制曲線，Android 輸出另保留固定的系統手勢邊距。
static void joy_safe_rect(const profile_t *p, float ox, float oy,
                          float *x_min, float *x_max, float *y_min, float *y_max)
{
    *x_min = fminf(JOY_SAFE_LEFT, ox * 0.5f);
    *y_min = fminf(JOY_SAFE_TOP, oy * 0.5f);
    *y_max = fmaxf(JOY_SAFE_BOT, 1.f - (1.f - oy) * 0.5f);
    *x_max = joy_right_limit(p, ox);
}

void mapper_init(mapper_t *m)
{
    memset(m, 0, sizeof *m);
    m->cursor_x = m->cursor_y = .5f;
    m->game_mode = true;
    m->slot_limit = MAPPER_SLOTS;
    m->relay_min = RELAY_MIN_MS;
    m->catchup_window = CATCHUP_STEPS;
    m->relay_short = RELAY_SHORT_MS;
    m->relay_long = RELAY_MS;
    mapper_release(m);
}

static void reset_look(mapper_t *m);

void mapper_release(mapper_t *m)
{
    memset(m->touch, 0, sizeof m->touch);
    memset(m->node, 0, sizeof m->node);
    for (int i = 0; i < PROFILE_MAX_NODES; i++) m->node[i].slot = -1;
    m->cursor_active = m->cursor_on = m->suppress_left = m->cursor_gap = m->left_prev = m->menu_active = false;
    m->cursor_menu = -1;
    m->cursor_double_phase = 0;
    m->cursor_double_prev = m->suppress_double = false;
    m->sprint_latched = m->shift_prev = false;
    m->joy_ta = m->joy_tb = -1;
    m->bag_look = 0;
    reset_look(m);
    m->joy_px = m->joy_py = m->joy_hx = m->joy_hy = m->joy_ahx = m->joy_ahy = 0;
    m->joy_phase = JOY_TRACK;
    m->joy_wait = m->joy_launching = m->joy_quiet = m->joy_sp_active = m->joy_has_raw = m->joy_sprint = false;
    m->joy_turn_dir = 0;
    m->joy_turn_gap = 0;
    m->joy_last_ms = m->joy_turn_ms = m->joy_idle_ms = m->joy_dir_ms = 0;
    m->joy_vx = m->joy_vy = m->joy_bias_a = m->joy_arch_k = m->joy_raw_prev = 0;
    m->joy_ell_rot = m->joy_ell_aspect = 0;
    m->joy_turn_rate = m->joy_turn_lead = 0;
    m->joy_ou_a1 = m->joy_ou_af = m->joy_ou_r1 = m->joy_ou_rf = 0;
    m->joy_roam_x = m->joy_roam_y = m->joy_roam_fx = m->joy_roam_fy = 0;
    m->joy_orb_phase = m->joy_orb_w = 0;
    m->joy_u_nx = m->joy_u_ny = m->joy_u_amp = 0;
    m->joy_sp_phase = m->joy_sp_w = m->joy_sp_ou = m->joy_sp_lp = 0;
    m->joy_seg_algo = 0;
    m->joy_seg_u = 1.f;
    m->joy_seg_rate = 0;
    m->joy_bz_t1 = m->joy_bz_t2 = m->joy_bz_d1 = m->joy_bz_d2 = 0;
    m->joy_sw_amp = m->joy_sw_freq = m->joy_sw_phase = 0;
    m->joy_tempo = 1.f;
    m->joy_ou_v = m->joy_vw_skew = m->joy_vw_rip = m->joy_vw_freq = m->joy_vw_phase = 0;
    m->joy_yaw_lp = 0;
}

static void reset_look(mapper_t *m)
{
    m->look_lifting = m->look_rejoin = m->relay = false;
    m->relay_guarded = m->relay_moving = false;
    m->catchup_steps = 0;
    m->look_slot = 1;
    m->look_vx = m->look_vy = m->look_fx = m->look_fy = 0;
    m->carry_x = m->carry_y = 0;
}

bool mapper_code_down(const kmlink_state_t *in, uint8_t c)
{
    if (c == CODE_NONE) return false;
    if (c >= 0xE0 && c <= 0xE7) return in->mods >> (c - 0xE0) & 1;
    if (c >= CODE_MOUSE_LEFT && c <= CODE_MOUSE_FORWARD) return in->buttons >> (c - CODE_MOUSE_LEFT) & 1;
    if (c >= 0xE8) return false;
    for (int i = 0; i < 6; i++) if (in->keys[i] == c) return true;
    return false;
}

void mapper_to_panel(uint8_t rot, float x, float y, float *px, float *py)
{
    switch (rot) {
    case 1: *px = 1 - y; *py = x; break;
    case 2: *px = 1 - x; *py = 1 - y; break;
    case 3: *px = y; *py = 1 - x; break;
    default: *px = x; *py = y; break;
    }
}

bool panel_map_parse(const uint8_t *d, uint16_t len, panel_map_t *m)
{
    if (len != PANEL_MAP_LEN || d[0] > 3) return false;
    float v[4];
    for (int i = 0; i < 4; i++) v[i] = (int16_t)(d[1 + 2 * i] | d[2 + 2 * i] << 8) / 16384.0f;
    if (v[2] < .05f || v[3] < .05f) return false;
    *m = (panel_map_t){d[0], v[0], v[1], v[2], v[3]};
    return true;
}

void panel_map_apply(const panel_map_t *m, float x, float y, float *px, float *py)
{
    mapper_to_panel(m->rotation, m->x + x * m->w, m->y + y * m->h, px, py);
}

// 每段接觸只取一次圓內偏移。單位為畫面像素，避免寬高比拉伸。
static float offset_sample(mapper_t *m)
{
    m->offset_seed = m->offset_seed * 1664525u + 1013904223u;
    return (m->offset_seed >> 8) / 8388608.0f - 1.0f;
}

static void disc_sample(mapper_t *m, float *x, float *y)
{
    do {
        *x = offset_sample(m);
        *y = offset_sample(m);
    } while (*x * *x + *y * *y > 1);
}

static void contact_offset(mapper_t *m, const profile_t *p, float radius, float *dx, float *dy)
{
    float x, y;
    disc_sample(m, &x, &y);
    *dx = x * radius / p->screen_w;
    *dy = y * radius / p->screen_h;
}

// 從目前位置開始一段移動。bow 為側向弧度（相對行程），0 = 直線。
static void joy_segment(mapper_t *m, float gx, float gy, float bow, uint32_t len, uint32_t now)
{
    m->joy_fx = m->joy_px; m->joy_fy = m->joy_py;
    m->joy_gx = gx; m->joy_gy = gy;
    m->joy_bow = bow;
    m->joy_seg_ms = now;
    m->joy_seg_len = len ? len : 1;
    m->joy_ta = m->joy_tb = -1;
    m->joy_arc = false;
}

static uint32_t random_ms(mapper_t *m, uint32_t lo, uint32_t hi)
{
    offset_sample(m);
    return lo + (m->offset_seed >> 8) % (hi - lo + 1);
}

static bool hand_ready(const mapper_t *m) { return m->hand && m->hand->n_push; }
static float wrap_angle(float a) { while (a > 3.14159265f) a -= 6.2831853f; while (a < -3.14159265f) a += 6.2831853f; return a; }

// 用手勢模型走這段：同類型（從中心推出／按住時轉向）裡隨機挑兩條、隨機比例混合，時間依行程長短縮放再微調 ±8%。
// (tx, ty) 是按鍵的方向；從中心推出時照模型的行程決定推多遠（可能到圈外），轉向保持原本的距離，奔跑時照奔跑鈕。
// 選好後呼叫 joy_segment 開始，回傳 false 表示沒有模型（不取亂數，舊行為和亂數序列都不變）。
static bool hand_segment(mapper_t *m, float tx, float ty, bool sprint, uint32_t min_len, uint32_t now)
{
    if (!hand_ready(m)) return false;
    const hand_t *h = m->hand;
    float fx = m->joy_px, fy = m->joy_py;
    bool turn = h->n_turn && hypotf(fx, fy) > .5f;
    int base = turn ? h->n_push : 0, cnt = turn ? h->n_turn : h->n_push;
    int a = base + (int)random_ms(m, 0, cnt - 1), b = base + (int)random_ms(m, 0, cnt - 1);
    float w = (offset_sample(m) + 1) / 2, ref = h->s[a].dist * (1 - w) + h->s[b].dist * w;
    if (!turn) m->joy_reach = clampf(ref, 1, 1.6f);
    float k = sprint ? 1 : m->joy_reach, gx = tx * k, gy = ty * k;
    float ex = gx - fx, ey = gy - fy, d = hypotf(ex, ey);
    if (d < 1e-3f) { joy_segment(m, gx, gy, 0, min_len, now); return true; }   // 已經在目標上（例如放開 1 ms 又按回來）
    float ms = (h->s[a].ms * (1 - w) + h->s[b].ms * w) * (turn ? h->turn_scale : h->push_scale);
    ms *= clampf(sqrtf(d / fmaxf(ref, .1f)), .5f, 2) * (1 + .08f * offset_sample(m));
    uint32_t len = (uint32_t)clampf(ms, 20, 1500);
    joy_segment(m, gx, gy, 0, len > min_len ? len : min_len, now);
    m->joy_ta = (int8_t)a; m->joy_tb = (int8_t)b; m->joy_tw = w;
    // 轉向的側向以遠離輪盤中心為正：換算成這段的 (-ey, ex) 方向
    m->joy_tside = !turn || (-ey * (fx + gx) + ex * (fy + gy)) >= 0 ? 1 : -1;
    return true;
}

// 模型軌跡在時間 u（0..1）的位置，along／side 相對這段的行程
static void hand_at(const mapper_t *m, float u, float *along, float *side)
{
    const hand_stroke_t *s[2] = {&m->hand->s[m->joy_ta], &m->hand->s[m->joy_tb]};
    float f = clampf(u, 0, 1) * HAND_POINTS, t, k[2] = {1 - m->joy_tw, m->joy_tw};
    int i = (int)f;
    if (i >= HAND_POINTS) i = HAND_POINTS - 1;
    t = f - i;
    *along = *side = 0;
    for (int j = 0; j < 2; j++) {
        float a0 = i ? s[j]->along[i - 1] : 0, s0 = i ? s[j]->side[i - 1] : 0;
        *along += k[j] * (a0 + (s[j]->along[i] - a0) * t);
        *side += k[j] * (s0 + (s[j]->side[i] - s0) * t);
    }
}

// 推到底後的下一段微動。範圍是與 (tx, ty)（按住的位置）內切的小圓，所以不會比按住的位置推得更遠。
// 有手勢模型時改用錄到的漂移半徑和速度（按住時的真實手抖，比內建微動小、慢）。
static void joy_wander_next(mapper_t *m, float tx, float ty, float radius, uint32_t now)
{
    float x, y, gx, gy, len = hypotf(tx, ty);
    if (!(len > radius)) return;                          // 停在中心附近沒有方向可算，原地不動
    float in = 1 - radius / len;
    do {                                                  // 太近的點不要，避免看起來又停住
        disc_sample(m, &x, &y);
        gx = tx * in + x * radius;
        gy = ty * in + y * radius;
    } while (hypotf(gx - m->joy_px, gy - m->joy_py) < radius * .6f);
    uint32_t ms = hand_ready(m) ? m->hand->drift_ms : 0;
    joy_segment(m, gx, gy, 0, ms ? random_ms(m, ms * 7 / 10, ms * 13 / 10) : random_ms(m, JOY_WANDER_MIN_MS, JOY_WANDER_MAX_MS), now);
}

static float random_bow(mapper_t *m)
{
    float s = offset_sample(m), bow = JOY_BOW_MIN + fabsf(s) * (JOY_BOW_MAX - JOY_BOW_MIN);
    return s < 0 ? -bow : bow;
}

// 這次按下的輪盤中心。有隨機框時，在框往內縮一個半徑的範圍裡均勻取一點，整個輪盤都在框內；
// 框比輪盤小時用框的中心。沒有隨機框時不取亂數，舊鍵位的行為和亂數序列都不變。
static void joy_center(mapper_t *m, const profile_t *p)
{
    m->joy_cx = frac(p->joy_x);
    m->joy_cy = frac(p->joy_y);
    if (!p->joy_range_w || !p->joy_range_h) return;
    float ry = frac(p->joy_r), rx = ry * p->screen_h / p->screen_w;
    float x = frac(p->joy_range_x), y = frac(p->joy_range_y), w = frac(p->joy_range_w), h = frac(p->joy_range_h);
    float lo_x = x + rx, hi_x = x + w - rx, lo_y = y + ry, hi_y = y + h - ry;
    if (hi_x < lo_x) lo_x = hi_x = x + w / 2;
    if (hi_y < lo_y) lo_y = hi_y = y + h / 2;
    float u = (offset_sample(m) + 1) / 2, v = (offset_sample(m) + 1) / 2;
    m->joy_cx = clampf(lo_x + u * (hi_x - lo_x), fminf(rx, .5f), fmaxf(1 - rx, .5f));
    m->joy_cy = clampf(lo_y + v * (hi_y - lo_y), fminf(ry, .5f), fmaxf(1 - ry, .5f));
}

static uint8_t clamp_u8(uint8_t v, uint8_t lo, uint8_t hi) { return v < lo ? lo : v > hi ? hi : v; }

joy_tune_t joy_preset_tune(uint8_t style)
{
    switch (style) {
    case JOY_CLASSIC: return (joy_tune_t){.roam_pct = 0,  .angle_deg = 0,  .arc_pct = 0,  .speed_pct = 70, .sprint_jitter = 0,  .hold_ms = 0, .curve_algo = CURVE_SPRING, .speed_var = 0};
    case JOY_CRISP:   return (joy_tune_t){.roam_pct = 35, .angle_deg = 6,  .arc_pct = 45, .speed_pct = 82, .sprint_jitter = 5,  .hold_ms = 0, .curve_algo = CURVE_BEZIER, .speed_var = 35};
    case JOY_DEEP:    return (joy_tune_t){.roam_pct = 92, .angle_deg = 18, .arc_pct = 90, .speed_pct = 44, .sprint_jitter = 15, .hold_ms = 0, .curve_algo = CURVE_MIX,    .speed_var = 85};
    default:          return (joy_tune_t){.roam_pct = 70, .angle_deg = 13, .arc_pct = 72, .speed_pct = 58, .sprint_jitter = 10, .hold_ms = 0, .curve_algo = CURVE_MIX,    .speed_var = 62};
    }
}

void joy_tune_sanitize(joy_tune_t *t)
{
    t->roam_pct = clamp_u8(t->roam_pct, 0, 100);
    t->angle_deg = clamp_u8(t->angle_deg, 0, 25);
    t->arc_pct = clamp_u8(t->arc_pct, 0, 100);
    t->speed_pct = clamp_u8(t->speed_pct, 10, 100);
    t->sprint_jitter = clamp_u8(t->sprint_jitter, 0, 30);
    if (t->hold_ms) t->hold_ms = t->hold_ms < 40 ? 40 : t->hold_ms > 2000 ? 2000 : t->hold_ms;
    if (!joy_curve_valid(t->curve_algo)) t->curve_algo = CURVE_MIX;
    t->speed_var = clamp_u8(t->speed_var, 0, 100);
}

void mapper_set_joy(mapper_t *m, uint8_t style, joy_tune_t tune)
{
    // 兩種算法的目標方向可能相同，線段終點卻不同。按住原鍵切換時從當前位置重新規劃。
    if (m->joy_style != style || m->joy_tune.curve_algo != tune.curve_algo) {
        m->joy_tx = m->joy_ty = 0;
        m->joy_vx = m->joy_vy = 0;
        m->joy_launching = m->joy_has_raw = m->joy_sp_active = false;
        m->joy_seg_u = 1.f;
        m->joy_turn_dir = 0;
        m->joy_turn_rate = m->joy_turn_lead = 0;
    }
    m->joy_quiet = false;
    m->joy_cmd = UINT8_MAX;
    m->joy_style = style;
    m->joy_tune = tune;
    m->joy_tune_custom = true;
}

static joy_tune_t joy_effective_tune(const mapper_t *m)
{
    if (!m->joy_tune_custom) return joy_preset_tune(m->joy_style);
    joy_tune_t t = m->joy_tune;
    joy_tune_sanitize(&t);
    return t;
}

// 斜向奔跑角度「單次按住期間持續隨機變化」產生器：
// 結合頻率隨機呼吸的連續相位擺動與 OU 隨機包絡，確保在單次長按 Shift+WA/WD 期間角度持續平滑往復游走，
// 不會在按下後定死在單一角度，也不會出現固定週期的機械正弦波。jitter_deg = 0 時不取亂數，維持舊行為完全一致。
static float step_sprint_wander(mapper_t *m, float dt, uint8_t jitter_deg, bool init)
{
    if (!jitter_deg) { m->joy_sp_lp = 0.f; return 0.f; }
    if (init) {
        m->joy_sp_phase = offset_sample(m) * 3.14159265f;
        m->joy_sp_w = 0.0055f + 0.0025f * fabsf(offset_sample(m));
        m->joy_sp_ou = offset_sample(m) * 0.45f;
        m->joy_sp_lp = clampf(0.68f * sinf(m->joy_sp_phase) + 0.48f * m->joy_sp_ou, -1.f, 1.f);
        return m->joy_sp_lp * (float)jitter_deg;
    }
    m->joy_sp_w = clampf(m->joy_sp_w + 0.00028f * sqrtf(dt) * offset_sample(m), 0.0040f, 0.0108f);
    m->joy_sp_phase = wrap_angle(m->joy_sp_phase + m->joy_sp_w * dt);
    float k = dt / 220.f;
    m->joy_sp_ou = clampf(m->joy_sp_ou * (1.f - k) + 0.90f * sqrtf(k) * offset_sample(m), -1.15f, 1.15f);
    float raw_w = clampf(0.70f * sinf(m->joy_sp_phase) + 0.50f * m->joy_sp_ou, -1.f, 1.f);
    m->joy_sp_lp += (raw_w - m->joy_sp_lp) * fminf(1.f, dt / 36.f);
    return m->joy_sp_lp * (float)jitter_deg;
}

// 不規則滑動曲線與單次滑動動態變速產生器：
// 支援生理彈簧弧、雙控點非對稱三階貝塞爾曲線、不規則 S 擺線、渦旋迴旋弧與混合隨機；
// 並為每一段滑動抽樣獨立的整體快慢倍率、前後偏斜（起手爆發或尾段快甩）與中途次運動頓挫波，徹底消除機械等速滑動。
static void init_slide_curve(mapper_t *m, float fx, float fy, float gx0, float gy0,
                             uint8_t curve_algo, float irr, float spd_norm, float sv)
{
    uint8_t algo = curve_algo;
    if (algo == CURVE_MIX) {
        uint32_t r = random_ms(m, 0, 99);
        algo = r < 36 ? CURVE_BEZIER : r < 64 ? CURVE_SWAVE : r < 84 ? CURVE_SPIRAL : CURVE_SPRING;
    }
    m->joy_seg_algo = algo;
    m->joy_fx = fx;
    m->joy_fy = fy;

    float dx = gx0 - fx, dy = gy0 - fy, dl = hypotf(dx, dy);
    float nx = dl > 0.04f ? -dy / dl : 0.f, ny = dl > 0.04f ? dx / dl : 1.f;
    float side_v = m->joy_vx * nx + m->joy_vy * ny;
    float sgn = fabsf(side_v) > 0.0006f ? (side_v > 0.f ? 1.f : -1.f)
                                        : (offset_sample(m) >= 0.f ? 1.f : -1.f);
    float v_tan = clampf(side_v * 14.f, -0.32f, 0.32f);

    if (algo == CURVE_BEZIER) {
        m->joy_bz_t1 = clampf(0.26f + 0.16f * irr * offset_sample(m), 0.10f, 0.45f);
        m->joy_bz_t2 = clampf(0.70f + 0.18f * irr * offset_sample(m), 0.52f, 0.92f);
        float kind = offset_sample(m);
        if (kind < -0.25f) {
            m->joy_bz_d1 = sgn * irr * (0.28f + 0.42f * fabsf(offset_sample(m))) + v_tan;
            m->joy_bz_d2 = sgn * irr * (0.04f + 0.14f * fabsf(offset_sample(m)));
        } else if (kind < 0.45f) {
            m->joy_bz_d1 = sgn * irr * (0.04f + 0.12f * fabsf(offset_sample(m))) + v_tan;
            m->joy_bz_d2 = sgn * irr * (0.30f + 0.44f * fabsf(offset_sample(m)));
        } else {
            m->joy_bz_d1 = sgn * irr * (0.22f + 0.34f * fabsf(offset_sample(m))) + v_tan;
            m->joy_bz_d2 = -sgn * irr * (0.10f + 0.24f * fabsf(offset_sample(m)));
        }
        m->joy_sw_amp = 0.f;
    } else if (algo == CURVE_SWAVE) {
        m->joy_bz_t1 = clampf(0.25f + 0.12f * offset_sample(m), 0.12f, 0.42f);
        m->joy_bz_t2 = clampf(0.72f + 0.12f * offset_sample(m), 0.56f, 0.88f);
        m->joy_bz_d1 = sgn * irr * (0.20f + 0.34f * fabsf(offset_sample(m))) + v_tan;
        m->joy_bz_d2 = -sgn * irr * (0.18f + 0.32f * fabsf(offset_sample(m)));
        m->joy_sw_amp = sgn * irr * (0.14f + 0.24f * fabsf(offset_sample(m)));
        m->joy_sw_freq = 4.6f + 3.4f * fabsf(offset_sample(m));
        m->joy_sw_phase = offset_sample(m) * 1.57f;
    } else if (algo == CURVE_SPIRAL) {
        m->joy_bz_t1 = clampf(0.20f + 0.10f * offset_sample(m), 0.10f, 0.34f);
        m->joy_bz_t2 = clampf(0.84f + 0.11f * fabsf(offset_sample(m)), 0.76f, 0.96f);
        m->joy_bz_d1 = sgn * irr * (0.30f + 0.44f * fabsf(offset_sample(m))) + v_tan;
        m->joy_bz_d2 = sgn * irr * (0.22f + 0.38f * fabsf(offset_sample(m)));
        m->joy_sw_amp = irr * (0.10f + 0.20f * fabsf(offset_sample(m)));
        m->joy_sw_freq = 0.f;
        m->joy_sw_phase = 0.f;
    }

    bool from_center = hypotf(fx, fy) < 0.38f;
    if (sv > 0.f) {
        float t_span = from_center ? 0.16f : (dl > 1.45f ? 0.24f : 0.44f);
        float t_lo = from_center ? 0.85f : 0.64f;
        float t_hi = from_center ? 1.15f : (dl > 1.45f ? 1.15f : 1.38f);
        m->joy_tempo = clampf(1.f + offset_sample(m) * t_span * sv, t_lo, t_hi);
        m->joy_vw_skew = offset_sample(m) * (from_center ? 0.55f : 0.85f);
        m->joy_vw_rip = (0.50f + 0.50f * fabsf(offset_sample(m))) * (offset_sample(m) >= 0.f ? 1.f : -1.f);
        m->joy_vw_freq = 6.3f + 4.8f * fabsf(offset_sample(m));
        m->joy_vw_phase = offset_sample(m) * 3.14159265f;
    } else {
        m->joy_tempo = 1.f;
        m->joy_vw_skew = m->joy_vw_rip = 0.f;
    }
    float base_ms = from_center
                  ? (50.f + 32.f * (1.f - spd_norm)) * clampf(0.76f + 0.22f * dl, 0.76f, 1.18f) * m->joy_tempo
                  : (20.f + 30.f * (1.f - spd_norm)) * clampf(0.55f + 0.40f * dl, 0.55f, 1.25f) * m->joy_tempo;
    m->joy_seg_rate = 1.f / fmaxf(from_center ? 38.f : 14.f, base_ms);
    m->joy_seg_u = (algo == CURVE_SPRING || dl < 0.03f) ? 1.f : 0.f;
}

static float slide_speed_warp(const mapper_t *m, float u, float sv)
{
    if (sv <= 0.f) return 1.f;
    float env = sinf(3.14159265f * u);
    float log_v = sv * (m->joy_vw_skew * (0.5f - u) * 1.45f
                + m->joy_vw_rip * (0.35f + 0.65f * env) * sinf(m->joy_vw_freq * u + m->joy_vw_phase)
                + 0.65f * m->joy_ou_v);
    return clampf(expf(log_v), 0.46f, m->joy_launching ? 1.42f : 2.35f);
}

static void eval_slide_point(const mapper_t *m, float u, float gx, float gy, float *out_x, float *out_y)
{
    float dx = gx - m->joy_fx, dy = gy - m->joy_fy, L = hypotf(dx, dy);
    if (L <= 0.015f || u >= 1.f) { *out_x = gx; *out_y = gy; return; }
    float sc = u * (0.38f + u * (1.84f - 1.22f * u));
    float omt = 1.f - sc, b1 = 3.f * omt * omt * sc, b2 = 3.f * omt * sc * sc, b3 = sc * sc * sc;
    float along = b1 * m->joy_bz_t1 + b2 * m->joy_bz_t2 + b3;
    float span = fminf(L, 1.55f);
    float side = (b1 * m->joy_bz_d1 + b2 * m->joy_bz_d2) * span;
    if (m->joy_seg_algo == CURVE_SWAVE) {
        side += m->joy_sw_amp * 4.f * sc * omt * sinf(m->joy_sw_freq * sc + m->joy_sw_phase) * span;
    }
    float nx = -dy / L, ny = dx / L;
    float bx = m->joy_fx + dx * along + nx * side;
    float by = m->joy_fy + dy * along + ny * side;
    if (m->joy_seg_algo == CURVE_SPIRAL) {
        float sw_s = sqrtf(sc) * (0.65f + 0.35f * sc);
        float swell = 1.f + m->joy_sw_amp * sinf(3.14159265f * sw_s);
        bx *= swell;
        by *= swell;
    }
    *out_x = bx;
    *out_y = by;
}

// 左右 Shift 都能切換奔跑。先取樣再執行按鍵動作，保留「停止奔跑」節點的優先權。
typedef struct {
    int x, y;
    bool held, sprint;
} joy_input_t;

static joy_input_t joy_input(mapper_t *m, const profile_t *p, const kmlink_state_t *in)
{
    bool right = mapper_code_down(in, p->joy_right), left = mapper_code_down(in, p->joy_left);
    bool up = mapper_code_down(in, p->joy_up), down = mapper_code_down(in, p->joy_down);
    bool shift = (in->mods & 0x22) != 0;
    if (p->sprint_toggle && shift && !m->shift_prev) m->sprint_latched = !m->sprint_latched;
    m->shift_prev = shift;
    bool sprint = p->sprint_toggle ? m->sprint_latched : shift;
    return (joy_input_t){right - left, down - up, right || left || down || up, sprint};
}

static void step_joystick_classic(mapper_t *m, const profile_t *p, joy_input_t key, joy_tune_t tune,
                                  bool multi_guard, uint32_t now, float dt)
{
    float tx = key.x, ty = key.y;
    touch_t *t = &m->touch[0];
    float r = frac(p->joy_r) * p->screen_h;
    bool returning = t->down && m->joy_phase != JOY_TRACK;
    if (!t->down) joy_center(m, p);
    bool sprinting = false;
    if (p->sprint_percent && ty < 0 && key.sprint && r > 0) {
        // 左右 Shift + 前進：同一根手指拖到輪盤正上方的奔跑鈕。同時按左右鍵時，觸點保持奔跑距離、
        // 繞輪盤中心往側邊轉 sprint_angle 度，遊戲依觸點相對輪盤中心的方向斜跑
        float reach = fmaxf(1, fminf(p->sprint_percent / 100.f, m->joy_cy * p->screen_h / r));
        float a = (tx != 0) * p->sprint_angle * 0.0174533f;
        tx = tx * reach * sinf(a);
        ty = -reach * cosf(a);
        sprinting = true;
    } else if (tx != 0 && ty != 0) {
        tx *= 0.7071f; ty *= 0.7071f;
    }
    bool press = !t->down;
    bool was_holding = m->joy_phase == JOY_HOLD;
    m->joy_phase = JOY_TRACK;
    if (press) {
        m->joy_reach = 1;
        contact_offset(m, p, fminf(JOY_START_PX, r * JOY_START_R), &m->joy_dx, &m->joy_dy);
        m->joy_px = m->joy_py = 0;                        // 一定從中心按下
    }
    bool fresh_push = press || (returning && (!was_holding || hypotf(m->joy_px, m->joy_py) < 0.35f));
    if (fresh_push) m->joy_push_end = now + random_ms(m, JOY_PUSH_MIN_MS, JOY_PUSH_MAX_MS);
    if (press || tx != m->joy_tx || ty != m->joy_ty) {
        m->joy_seg_u = 1.f;       // 上一段自訂曲線不能在這一段解除多指保護時續跑
        // 起步或改向：從目前位置沿弧線走到新方向。起步途中改向（如 W 後緊接 D）不會縮短推出時間
        uint32_t len = (uint32_t)(hypotf(tx - m->joy_px, ty - m->joy_py) * JOY_TURN_MS);
        int32_t rest = (int32_t)(m->joy_push_end - now);
        if (hand_ready(m)) {
            // 起步途中改向：剩下的推出時間照舊不縮短
            hand_segment(m, tx, ty, sprinting, !fresh_push && rest > 0 && rest <= 1500 ? (uint32_t)rest : 0, now);
            if (fresh_push) m->joy_push_end = now + m->joy_seg_len;
        } else {
            if (rest > 0 && rest <= JOY_PUSH_MAX_MS && (uint32_t)rest > len) len = rest;
            // 按住時改向（如 WA 換成 W）：沿圓弧轉過去，手指一直在輪盤邊上，方向平順地轉；掉頭（超過 135°）才切過中心
            float rf = hypotf(m->joy_px, m->joy_py), rg = hypotf(tx, ty);
            float turn = rf > .5f && rg > .5f ? fabsf(wrap_angle(atan2f(ty, tx) - atan2f(m->joy_py, m->joy_px))) : 9;
            bool arc = !fresh_push && turn <= 2.5f;       // 135° 加上微動的偏差
            joy_segment(m, tx, ty, arc ? 0 : random_bow(m), len, now);
            m->joy_arc = arc;
            if (!multi_guard && (tune.curve_algo != CURVE_SPRING || tune.speed_var > 0)) {
                float eff_irr = tune.arc_pct ? tune.arc_pct / 100.f : (tune.curve_algo != CURVE_SPRING ? 0.55f : 0.12f);
                init_slide_curve(m, m->joy_fx, m->joy_fy, tx, ty, tune.curve_algo, eff_irr, tune.speed_pct / 100.f, tune.speed_var / 100.f);
                if (tune.curve_algo == CURVE_SPRING) m->joy_seg_u = 0.f;
                m->joy_seg_rate = 1.f / fmaxf(12.f, (float)m->joy_seg_len * m->joy_tempo);
            }
        }
        m->joy_tx = tx; m->joy_ty = ty;
        m->joy_hx = m->joy_gx; m->joy_hy = m->joy_gy;
        m->joy_sprint = sprinting;
    }
    bool custom_slide = (!multi_guard || m->android_touch) && !hand_ready(m) &&
                        (tune.curve_algo != CURVE_SPRING || tune.speed_var > 0);
    if (custom_slide && m->joy_seg_u < 1.f) {
        float sv = tune.speed_var / 100.f;
        if (sv > 0.f) {
            float kv = dt / 38.f;
            m->joy_ou_v = clampf(m->joy_ou_v * (1.f - kv) + 0.65f * sv * sqrtf(kv) * offset_sample(m), -0.85f, 0.85f);
        }
        float warp = slide_speed_warp(m, m->joy_seg_u, sv);
        m->joy_seg_u = fminf(1.f, m->joy_seg_u + m->joy_seg_rate * dt * warp);
        float x, y;
        if (m->joy_seg_algo != CURVE_SPRING) {
            eval_slide_point(m, m->joy_seg_u, m->joy_gx, m->joy_gy, &x, &y);
        } else {
            float u = m->joy_seg_u, k = u * u * (3.f - 2.f * u);
            float ex = m->joy_gx - m->joy_fx, ey = m->joy_gy - m->joy_fy, side = 4.f * k * (1.f - k) * m->joy_bow;
            x = m->joy_fx + k * ex - side * ey;
            y = m->joy_fy + k * ey + side * ex;
            if (m->joy_arc) {
                float rf = hypotf(m->joy_fx, m->joy_fy), rg = hypotf(m->joy_gx, m->joy_gy), af = atan2f(m->joy_fy, m->joy_fx);
                float a = af + wrap_angle(atan2f(m->joy_gy, m->joy_gx) - af) * k, rr = rf + (rg - rf) * k;
                x = rr * cosf(a); y = rr * sinf(a);
            }
        }
        float limit = fmaxf(m->joy_seg_algo != CURVE_SPRING ? 1.28f : 1.f, fmaxf(hypotf(m->joy_fx, m->joy_fy), hypotf(m->joy_gx, m->joy_gy)));
        float over = fmaxf(1.f, hypotf(x, y) / limit);
        m->joy_px = x / over;
        m->joy_py = y / over;
        m->joy_seg_ms = now;
        m->joy_seg_len = m->joy_seg_u < 1.f ? 10 : 0;
    } else if (now - m->joy_seg_ms >= m->joy_seg_len) {
        m->joy_px = m->joy_gx; m->joy_py = m->joy_gy;
        // 按住不放：在目標附近持續緩動，讓遊戲一直收到移動事件
        float wander = hand_ready(m) ? fminf(m->hand->drift_r, JOY_WANDER_R) : r > 0 ? fminf(JOY_WANDER_PX / r, JOY_WANDER_R) : 0;
        if (wander > 0 && !m->android_touch) joy_wander_next(m, m->joy_hx, m->joy_hy, wander, now);
    } else {
        float u = (now - m->joy_seg_ms) / (float)m->joy_seg_len, k = u * u * (3 - 2 * u);
        float ex = m->joy_gx - m->joy_fx, ey = m->joy_gy - m->joy_fy, side = 4 * k * (1 - k) * m->joy_bow;
        if (m->joy_ta >= 0 && hand_ready(m) && m->joy_ta < m->hand->n && m->joy_tb < m->hand->n) {
            hand_at(m, u, &k, &side);
            side *= m->joy_tside;
        }
        float x = m->joy_fx + k * ex - side * ey, y = m->joy_fy + k * ey + side * ex;
        if (m->joy_arc) {                                  // 沿圓弧：角度和半徑一起內插
            float rf = hypotf(m->joy_fx, m->joy_fy), rg = hypotf(m->joy_gx, m->joy_gy), af = atan2f(m->joy_fy, m->joy_fx);
            float a = af + wrap_angle(atan2f(m->joy_gy, m->joy_gx) - af) * k, rr = rf + (rg - rf) * k;
            x = rr * cosf(a); y = rr * sinf(a);
        }
        // 弧線不超出輪盤；進出奔跑鈕時以起終點較遠的一端為限
        float limit = fmaxf(1, fmaxf(hypotf(m->joy_fx, m->joy_fy), hypotf(m->joy_gx, m->joy_gy)));
        float over = fmaxf(1, hypotf(x, y) / limit);
        m->joy_px = x / over;
        m->joy_py = y / over;
    }
    float out_px = m->joy_px, out_py = m->joy_py;
    if (sprinting && tx != 0.f && tune.sprint_jitter > 0) {
        float da_deg;
        if (multi_guard) {
            if (press || !m->joy_sp_active) m->joy_sp_lp = 0.f;
            da_deg = m->joy_sp_lp * (float)tune.sprint_jitter;
        } else {
            da_deg = step_sprint_wander(m, dt, tune.sprint_jitter, press || !m->joy_sp_active);
        }
        m->joy_sp_active = true;
        float base_deg = (float)p->sprint_angle;
        float clamped_da = clampf(base_deg + da_deg, 2.f, 84.f) - base_deg;
        float rot = (tx > 0.f ? clamped_da : -clamped_da) * 0.01745329f;
        float cs = cosf(rot), sn = sinf(rot);
        out_px = m->joy_px * cs - m->joy_py * sn;
        out_py = m->joy_px * sn + m->joy_py * cs;
    } else if (!sprinting) {
        m->joy_sp_active = false;
    }
    t->down = true;
    float ox = m->joy_cx + m->joy_dx, oy = m->joy_cy + m->joy_dy;
    if (custom_slide) {
        float x_min, x_max, y_min, y_max;
        joy_safe_rect(p, ox, oy, &x_min, &x_max, &y_min, &y_max);
        t->x = clampf(ox + out_px * r / p->screen_w, x_min, x_max);
        t->y = clampf(oy + out_py * r / p->screen_h, y_min, y_max);
    } else {
        t->x = clampf(ox + out_px * r / p->screen_w, 0, 1);
        t->y = clampf(oy + out_py * r / p->screen_h, 0, 1);
    }
}

// ---------------------------------------------------------------- 擬真 360° 移動輪盤（路徑 1+2：自由游走橢圓海＋無尖角髮夾彎筆鋒）
// 對照 Android「顯示指針位置」真人手搓軌跡設計：
// 1. 打破同心圓重合：真人盲操無固定圓框刻度，結合游走虛擬圓心 (joy_roam_*)、進動偏心橢圓、縱向拇指伸展拉伸與大跨度半徑游走（0.46..1.60 R），
//    使每一圈、每一次推拉都落在不同高度與深淺，完全脫離遊戲灰色圓框軌道；同時用方向錐護欄鎖住淨向量角度與跑速下限，確保走位精準跟手。
// 2. 徹底消滅尖角與奔跑貓耳：四階雙級平滑錨點 (ahx -> hx -> px) 保證加速度連續（無瞬時速度跳變），並在折返或頂點慢速換向時注入順勢橫向導引弧
//    (joy_u_*) 走出圓潤 U 型髮夾彎；Shift 奔跑以連續上半球餘弦圓頂融合，轉圈時自由舒展不擠成一束，直跑時穩定觸發奔跑。
// 3. 連轉角動量＋路徑 2 真人採樣融合：連續 WASD 換向無縫重建 360° 等角速度旋轉；有錄製 hand_t 時自動融合個人速度倍率、行程與手抖比例。
typedef struct {
    float roam_norm, arc_norm, spd_norm, spd_var;
    float bias_rad, max_dev;
    float r_lo, r_hi, r_span, ell_max;
    float roam_amp, orb_amp, v_stretch;
    float bow_lo, bow_hi, uturn_k, arch_span;
    float tau_a, w_pad, z_pad;
    float ou_ang, ou_rad;
    float yaw_max;
    uint8_t sprint_jitter, curve_algo;
} joy_cfg_t;

// 由使用者可調參數連續映射出完整物理係數（在競技／自然／深度三組預設值處與精調常數對齊）
static joy_cfg_t build_joy_cfg(const joy_tune_t *tn)
{
    float roam = tn->roam_pct / 100.f;
    float ang = (float)tn->angle_deg;
    float arc = tn->arc_pct / 100.f;
    float spd = clamp_u8(tn->speed_pct, 10, 100) / 100.f;
    float sv = clamp_u8(tn->speed_var, 0, 100) / 100.f;
    float r_lo = 0.94f - 0.38f * roam;
    float r_hi = 0.98f + 0.36f * roam;
    return (joy_cfg_t){
        .roam_norm = roam,
        .arc_norm = arc,
        .spd_norm = spd,
        .spd_var = sv,
        .bias_rad = ang * 0.0125f,
        .max_dev = fmaxf(0.02f, ang * 0.0205f),
        .r_lo = r_lo,
        .r_hi = r_hi,
        .r_span = fmaxf(0.04f, r_hi - r_lo - 0.04f),
        .ell_max = 0.25f * roam,
        .roam_amp = 0.26f * roam,
        .orb_amp = 0.15f * roam,
        .v_stretch = 1.f + 0.14f * roam,
        .bow_lo = 0.01f + 0.30f * arc,
        .bow_hi = 0.02f + 0.56f * arc,
        .uturn_k = 0.44f * arc,
        .arch_span = 0.02f + 0.56f * arc,
        .tau_a = 10.5f - 6.5f * spd,
        .w_pad = 0.070f + 0.060f * spd,
        .z_pad = 0.54f + 0.16f * spd,
        .ou_ang = ang * 0.017f,
        .ou_rad = 0.42f * roam,
        .yaw_max = ang * 0.0112f,
        .sprint_jitter = tn->sprint_jitter,
        .curve_algo = tn->curve_algo,
    };
}

static float random_bow_range(mapper_t *m, float lo, float hi)
{
    float s = offset_sample(m), b = lo + fabsf(s) * (hi - lo);
    return s < 0.f ? -b : b;
}

// 非對稱四象限柔性橢圓安全包絡：漸進圓弧收彎（漸近上限 < 1.0），絕不撞上螢幕邊緣手勢區或右半屏視角框，也不產生硬裁切直線
static void soft_quad_bound(float *ax, float *ay, float rx_l, float rx_r, float ry_u, float ry_d, float knee)
{
    float rx = *ax < 0.f ? rx_l : rx_r;
    float ry = *ay < 0.f ? ry_u : ry_d;
    float nx = *ax / fmaxf(rx, 0.15f), ny = *ay / fmaxf(ry, 0.15f);
    float u = hypotf(nx, ny);
    if (u > knee) {
        float ex = u - knee, span = 0.995f - knee;
        float u_soft = knee + span * (ex / sqrtf(0.12f + ex * ex));
        float sc = u_soft / u;
        *ax *= sc;
        *ay *= sc;
    }
}

static void sample_hand_profile(mapper_t *m, const joy_cfg_t *cfg, bool turn, float *out_reach, float *out_bow)
{
    const hand_t *h = m->hand;
    int base = (turn && h->n_turn) ? h->n_push : 0;
    int cnt = (turn && h->n_turn) ? h->n_turn : h->n_push;
    int a = base + (int)random_ms(m, 0, cnt - 1), b = base + (int)random_ms(m, 0, cnt - 1);
    float w = (offset_sample(m) + 1.f) * 0.5f;
    float ref = h->s[a].dist * (1.f - w) + h->s[b].dist * w;
    if (!turn) {
        *out_reach = ref > 1.08f ? clampf(ref * (1.f + 0.06f * offset_sample(m)), 1.06f, 1.60f)
                                 : clampf(cfg->r_lo + cfg->r_span * (0.20f + 0.80f * ((offset_sample(m) + 1.f) * 0.5f)), cfg->r_lo, cfg->r_hi);
    }
    float side_mid = h->s[a].side[7] * (1.f - w) + h->s[b].side[7] * w;
    float fallback = random_bow_range(m, cfg->bow_lo, cfg->bow_hi);
    *out_bow = fabsf(side_mid) > 0.02f ? clampf(side_mid * 1.4f + 0.35f * fallback, -0.60f, 0.60f) : fallback;
}

static void step_joystick_human(mapper_t *m, const profile_t *p, joy_input_t key, joy_tune_t tune,
                                int32_t look_dx, bool multi_guard, uint32_t now, float dt)
{
    joy_cfg_t cfg_val = build_joy_cfg(&tune);
    const joy_cfg_t *cfg = &cfg_val;
    int kx = key.x, ky = key.y;
    touch_t *t = &m->touch[0];
    float r = frac(p->joy_r) * p->screen_h;
    float ou_scale = !hand_ready(m) ? 1.f : m->hand->drift_r <= 0.f ? 0.f : clampf(m->hand->drift_r / 0.022f, 0.55f, 1.75f);
    bool press = !t->down;
    bool quick_resume = !press && m->joy_phase == JOY_HOLD && hypotf(m->joy_px, m->joy_py) >= 0.35f;
    bool was_returning = !press && m->joy_phase != JOY_TRACK && !quick_resume;
    m->joy_phase = JOY_TRACK;
    if (press) joy_center(m, p);

    float ux = (float)kx, uy = (float)ky;
    if (ux != 0.f && uy != 0.f) { ux *= 0.70710678f; uy *= 0.70710678f; }
    bool sprint_mode = p->sprint_percent != 0 && key.sprint;
    bool sprinting = sprint_mode && ky < 0;
    bool diag_sprint = sprinting && kx != 0;
    float max_sp = fmaxf(1.f, (m->joy_cy - JOY_SAFE_TOP - 0.005f) * p->screen_h / r);
    float sprint_reach = sprint_mode ? fmaxf(1.f, fminf(p->sprint_percent / 100.f, max_sp)) : 1.f;
    float base_key_theta;
    if (sprinting) {
        float sa0 = (kx != 0 ? (float)p->sprint_angle : 0.f) * 0.01745329f;
        base_key_theta = atan2f(-cosf(sa0), (float)kx * sinf(sa0));
    } else {
        base_key_theta = atan2f(uy, ux);
    }
    if (!sprinting) m->joy_sp_active = false;

    bool hand_outer = false;
    if (press) {
        contact_offset(m, p, fminf(JOY_START_PX * 1.4f, r * 0.20f), &m->joy_dx, &m->joy_dy);
        m->joy_px = m->joy_py = m->joy_vx = m->joy_vy = m->joy_hx = m->joy_hy = m->joy_ahx = m->joy_ahy = 0;
        m->joy_bias_a = 0.5f * (offset_sample(m) + offset_sample(m)) * cfg->bias_rad * (multi_guard ? 0.20f : 1.f);
        m->joy_arch_k = (-0.42f + ((offset_sample(m) + 1.f) * 0.5f)) * cfg->arch_span;
        m->joy_ell_rot = -0.85f + 0.50f * offset_sample(m);
        m->joy_ell_aspect = cfg->ell_max * (0.48f + 0.52f * fabsf(offset_sample(m))) * (multi_guard ? 0.20f : 1.f);
        float init_ou = multi_guard ? 0.f : ou_scale;
        m->joy_ou_a1 = offset_sample(m) * cfg->ou_ang * 0.52f * init_ou;
        m->joy_ou_af = m->joy_ou_a1;
        m->joy_ou_r1 = offset_sample(m) * cfg->ou_rad * 0.45f * init_ou;
        m->joy_ou_rf = m->joy_ou_r1;
        m->joy_roam_x = offset_sample(m) * cfg->roam_amp * 0.55f * init_ou;
        m->joy_roam_y = (offset_sample(m) - 0.12f) * cfg->roam_amp * 0.65f * init_ou;
        m->joy_roam_fx = m->joy_roam_x;
        m->joy_roam_fy = m->joy_roam_y;
        m->joy_orb_phase = (offset_sample(m) + 1.f) * 3.14159f;
        m->joy_orb_w = (offset_sample(m) >= 0.f ? 1.f : -1.f) * 0.0052f;
        m->joy_u_nx = m->joy_u_ny = m->joy_u_amp = 0;
        m->joy_yaw_lp = 0;
        if (diag_sprint && cfg->sprint_jitter > 0) {
            if (multi_guard) m->joy_sp_lp = 0.f;
            else step_sprint_wander(m, 1.f, cfg->sprint_jitter, true);
            m->joy_sp_active = true;
        } else {
            m->joy_sp_active = false;
        }
        if (hand_ready(m)) {
            sample_hand_profile(m, cfg, false, &m->joy_reach, &m->joy_bow);
        } else if (multi_guard) {
            m->joy_reach = 0.96f + 0.06f * ((offset_sample(m) + 1.f) * 0.5f);
            m->joy_bow = random_bow_range(m, 0.05f, 0.11f);
            m->joy_arch_k = clampf(m->joy_arch_k, -0.10f, 0.10f);
        } else {
            m->joy_reach = clampf(cfg->r_lo + cfg->r_span * (0.28f + 0.65f * ((offset_sample(m) + 1.f) * 0.5f)), cfg->r_lo, cfg->r_hi);
            m->joy_bow = random_bow_range(m, cfg->bow_lo, cfg->bow_hi);
        }
        float init_r = sprinting ? sprint_reach : m->joy_reach;
        m->joy_ou_v = 0.f;
        init_slide_curve(m, 0.f, 0.f, init_r * cosf(base_key_theta), init_r * sinf(base_key_theta),
                         multi_guard ? CURVE_SPRING : cfg->curve_algo,
                         multi_guard ? 0.15f : cfg->arc_norm, cfg->spd_norm,
                         multi_guard ? 0.f : cfg->spd_var);
        m->joy_ta = m->joy_tb = -1;
        m->joy_launching = true;
        m->joy_raw_prev = base_key_theta;
        m->joy_has_raw = true;
        m->joy_turn_ms = m->joy_dir_ms = now;
        m->joy_turn_gap = 85;
        m->joy_turn_dir = 0;
        m->joy_turn_rate = m->joy_turn_lead = 0;
        m->joy_tx = ux;
        m->joy_ty = uy;
        m->joy_sprint = sprinting;
        t->down = true;
        t->x = clampf(m->joy_cx + m->joy_dx, 0, 1);
        t->y = clampf(m->joy_cy + m->joy_dy, 0, 1);
        return;
    }

    hand_outer = hand_ready(m) && m->joy_reach > 1.05f;
    if (was_returning || quick_resume || ux != m->joy_tx || uy != m->joy_ty || sprinting != m->joy_sprint) {
        float rf_now = hypotf(m->joy_px, m->joy_py);
        float spd_now = hypotf(m->joy_vx, m->joy_vy);
        m->joy_dir_ms = now;
        if (was_returning) {
            m->joy_launching = true;
            m->joy_turn_dir = 0;
            m->joy_turn_rate = m->joy_turn_lead = m->joy_u_amp = 0;
            if (hand_ready(m)) {
                sample_hand_profile(m, cfg, false, &m->joy_reach, &m->joy_bow);
            } else if (multi_guard) {
                m->joy_reach = 0.96f + 0.06f * ((offset_sample(m) + 1.f) * 0.5f);
                m->joy_bow = random_bow_range(m, 0.05f, 0.11f);
            } else {
                m->joy_reach = clampf(cfg->r_lo + cfg->r_span * (0.20f + 0.75f * ((offset_sample(m) + 1.f) * 0.5f)), cfg->r_lo, cfg->r_hi);
                m->joy_bow = random_bow_range(m, cfg->bow_lo, cfg->bow_hi);
            }
            float gr = sprinting ? sprint_reach : m->joy_reach;
            init_slide_curve(m, m->joy_px, m->joy_py, gr * cosf(base_key_theta), gr * sinf(base_key_theta),
                             multi_guard ? CURVE_SPRING : cfg->curve_algo,
                             multi_guard ? 0.15f : cfg->arc_norm, cfg->spd_norm,
                             multi_guard ? 0.f : cfg->spd_var);
        } else if (multi_guard) {
            if (rf_now > 0.45f) m->joy_launching = false;
            m->joy_turn_dir = 0;
            m->joy_turn_rate = m->joy_turn_lead = m->joy_u_amp = 0;
            if (!hand_outer) m->joy_reach = 0.96f + 0.06f * ((offset_sample(m) + 1.f) * 0.5f);
            m->joy_bow = random_bow_range(m, 0.05f, 0.11f);
            m->joy_arch_k = random_bow_range(m, 0.04f, 0.10f);
            m->joy_seg_algo = CURVE_SPRING;
            m->joy_seg_u = 1.f;
            m->joy_turn_ms = now;
            m->joy_bias_a *= 0.35f;
        } else {
            if (rf_now > 0.45f) m->joy_launching = false;
            float step_da = m->joy_has_raw ? wrap_angle(base_key_theta - m->joy_raw_prev) : 0.f;
            uint32_t gap = now - m->joy_turn_ms;
            int8_t dir = step_da > 0.05f ? 1 : (step_da < -0.05f ? -1 : 0);

            // 每次換鍵讓橢圓傾角與游走圓心自然進動，確保連續多圈絕不疊在同一條圓周上
            m->joy_ell_rot = wrap_angle(m->joy_ell_rot + 0.40f * offset_sample(m));
            m->joy_ell_aspect = cfg->ell_max > 0.f
                              ? clampf(m->joy_ell_aspect + 0.30f * cfg->ell_max * offset_sample(m), 0.22f * cfg->ell_max, cfg->ell_max)
                              : 0.f;
            m->joy_roam_x = clampf(m->joy_roam_x + cfg->roam_amp * 0.65f * ou_scale * offset_sample(m),
                                   -cfg->roam_amp * ou_scale, cfg->roam_amp * ou_scale);
            m->joy_roam_y = clampf(m->joy_roam_y + cfg->roam_amp * 0.80f * ou_scale * offset_sample(m),
                                   -cfg->roam_amp * 1.35f * ou_scale, cfg->roam_amp * 1.15f * ou_scale);

            if (m->joy_has_raw && dir != 0 && dir == m->joy_turn_dir &&
                fabsf(step_da) >= 0.35f && fabsf(step_da) <= 1.35f &&
                gap >= 14 && gap <= 190) {
                float r_est = clampf(step_da / (float)gap, -0.026f, 0.026f);
                m->joy_turn_rate = m->joy_turn_rate != 0.f ? (0.30f * m->joy_turn_rate + 0.70f * r_est) : r_est;
                m->joy_turn_gap = (uint16_t)gap;
                m->joy_turn_lead = clampf(m->joy_turn_lead - step_da, -0.95f, 0.95f);
                if (!hand_outer) m->joy_reach = clampf(m->joy_reach + cfg->r_span * 0.42f * offset_sample(m), cfg->r_lo, cfg->r_hi);
                m->joy_arch_k = clampf(m->joy_arch_k + 0.45f * cfg->arch_span * offset_sample(m), -0.52f * cfg->arch_span, 0.62f * cfg->arch_span);
                m->joy_seg_u = 1.f;
            } else {
                m->joy_turn_rate = 0;
                m->joy_turn_lead = 0;
                float dummy_r = m->joy_reach;
                if (hand_ready(m)) {
                    sample_hand_profile(m, cfg, rf_now > 0.5f, &dummy_r, &m->joy_bow);
                    if (!hand_outer) m->joy_reach = dummy_r;
                } else {
                    m->joy_reach = clampf(cfg->r_lo + cfg->r_span * (0.10f + 0.85f * ((offset_sample(m) + 1.f) * 0.5f)), cfg->r_lo, cfg->r_hi);
                    m->joy_bow = random_bow_range(m, cfg->bow_lo, cfg->bow_hi);
                }
                m->joy_arch_k = (-0.45f + ((offset_sample(m) + 1.f) * 0.5f)) * cfg->arch_span;
                float gr = sprinting ? sprint_reach : m->joy_reach;
                init_slide_curve(m, m->joy_px, m->joy_py, gr * cosf(base_key_theta), gr * sinf(base_key_theta),
                                 cfg->curve_algo, cfg->arc_norm, cfg->spd_norm, cfg->spd_var);

                // 圓潤 U 型髮夾彎導引：大角度掉頭或從慢速頂點出發時，順著當前速度橫向甩開圓弧，絕不原地折返出尖角
                if (rf_now > 0.30f && (fabsf(step_da) > 0.85f || spd_now < 0.008f)) {
                    float gx0 = gr * cosf(base_key_theta), gy0 = gr * sinf(base_key_theta);
                    float dx0 = gx0 - m->joy_px, dy0 = gy0 - m->joy_py, dl = hypotf(dx0, dy0);
                    if (dl > 0.08f) {
                        float nx = -dy0 / dl, ny = dx0 / dl;
                        float side_v = m->joy_vx * nx + m->joy_vy * ny;
                        float sgn = fabsf(side_v) > 0.0008f ? (side_v > 0.f ? 1.f : -1.f)
                                                            : (offset_sample(m) >= 0.f ? 1.f : -1.f);
                        m->joy_u_nx = nx * sgn;
                        m->joy_u_ny = ny * sgn;
                        m->joy_u_amp = cfg->uturn_k * (0.75f + 0.50f * fabsf(offset_sample(m))) * fminf(1.30f, dl);
                        m->joy_bow = sgn * fabsf(m->joy_bow);
                    }
                }
            }
            m->joy_turn_dir = dir;
            m->joy_turn_ms = now;
            m->joy_bias_a = 0.45f * m->joy_bias_a + 0.55f * (0.5f * (offset_sample(m) + offset_sample(m)) * cfg->bias_rad);
        }
        m->joy_raw_prev = base_key_theta;
        m->joy_has_raw = true;
        m->joy_tx = ux;
        m->joy_ty = uy;
        m->joy_sprint = sprinting;
    }

    float live_key_theta = base_key_theta;
    if (diag_sprint && cfg->sprint_jitter > 0) {
        float sp_da_deg;
        if (multi_guard) {
            if (!m->joy_sp_active) m->joy_sp_lp = 0.f;
            sp_da_deg = m->joy_sp_lp * (float)cfg->sprint_jitter;
        } else {
            sp_da_deg = step_sprint_wander(m, dt, cfg->sprint_jitter, !m->joy_sp_active);
        }
        m->joy_sp_active = true;
        float sa_deg = clampf((float)p->sprint_angle + sp_da_deg, 2.f, 84.f);
        float sa = sa_deg * 0.01745329f;
        live_key_theta = atan2f(-cosf(sa), (float)kx * sinf(sa));
    }

    if (multi_guard) {
        m->joy_seg_u = 1.f;
        m->joy_ou_v = 0.f;
        m->joy_turn_rate *= fmaxf(0.f, 1.f - dt / 14.f);
        m->joy_turn_lead *= fmaxf(0.f, 1.f - dt / 14.f);
        if (fabsf(m->joy_turn_rate) < 1e-4f) { m->joy_turn_rate = 0.f; m->joy_turn_dir = 0; }
        if (fabsf(m->joy_turn_lead) < 1e-4f) m->joy_turn_lead = 0.f;
        m->joy_u_amp *= fmaxf(0.f, 1.f - dt / 10.f);
        m->joy_bow = clampf(m->joy_bow, -0.11f, 0.11f);
        m->joy_arch_k = clampf(m->joy_arch_k, -0.11f, 0.11f);
    } else if (cfg->spd_var > 0.f && ou_scale > 0.f) {
        // 滑動過程中的連續肌力速度波動 OU（讓轉圈與滑動中途都有自然的快慢呼吸）
        float kv = dt / 38.f;
        m->joy_ou_v = clampf(m->joy_ou_v * (1.f - kv) + 0.65f * cfg->spd_var * sqrtf(kv) * offset_sample(m), -0.85f, 0.85f);
    } else {
        m->joy_ou_v = 0.f;
    }

    bool spinning = false;
    if (!multi_guard && m->joy_turn_rate != 0.f) {
        spinning = true;
        float turn_v = cfg->spd_var > 0.f ? clampf(expf(0.75f * m->joy_ou_v), 0.58f, 1.62f) : 1.f;
        float sgn = m->joy_turn_rate > 0.f ? 1.f : -1.f;
        float signed_lead = m->joy_turn_lead * sgn;
        if (signed_lead < 0.f) {
            m->joy_turn_lead += m->joy_turn_rate * turn_v * dt;
        } else if (now - m->joy_turn_ms <= (uint32_t)m->joy_turn_gap + 22u) {
            float room = fmaxf(0.f, 1.f - signed_lead / 0.16f);
            m->joy_turn_lead += m->joy_turn_rate * turn_v * room * dt;
        } else {
            m->joy_turn_rate *= fmaxf(0.f, 1.f - dt / 28.f);
            m->joy_turn_lead *= fmaxf(0.f, 1.f - dt / 32.f);
            if (fabsf(m->joy_turn_rate) < 1e-4f) { m->joy_turn_rate = 0; m->joy_turn_dir = 0; spinning = false; }
        }
    } else if (!multi_guard && m->joy_turn_lead != 0.f) {
        m->joy_turn_lead *= fmaxf(0.f, 1.f - dt / 32.f);
        if (fabsf(m->joy_turn_lead) < 1e-4f) m->joy_turn_lead = 0;
    }

    if (!multi_guard) m->joy_u_amp *= fmaxf(0.f, 1.f - dt / 40.f);

    // 宏觀長週期平滑 OU：推出與連續換鍵轉圈期間自由舒展，按住單一方向不換向滿 ~185ms 後自動停駐穩態錨點，
    // 防止長按時觸點持續跨幾十像素游走被手機系統誤判為三指截圖／分屏／捏合手勢而發出 ACTION_CANCEL
    uint32_t hold_age = now - m->joy_dir_ms;
    float wander_drive = multi_guard ? 0.f
                       : spinning ? 1.f
                       : clampf(1.f - ((float)hold_age - 125.f) / 75.f, 0.f, 1.f);
    if (wander_drive > 0.f) {
        float ka = (dt * wander_drive) / 460.f, sa = sqrtf(ka);
        float kr = (dt * wander_drive) / 480.f, sr = sqrtf(kr);
        m->joy_ou_a1 += -m->joy_ou_a1 * ka + cfg->ou_ang * ou_scale * sa * offset_sample(m);
        m->joy_ou_r1 += -m->joy_ou_r1 * kr + cfg->ou_rad * ou_scale * sr * offset_sample(m);
        m->joy_roam_x += -m->joy_roam_x * kr + cfg->roam_amp * 1.2f * ou_scale * sr * offset_sample(m);
        m->joy_roam_y += -m->joy_roam_y * kr + cfg->roam_amp * 1.4f * ou_scale * sr * offset_sample(m);
    }
    m->joy_ou_af += (m->joy_ou_a1 - m->joy_ou_af) * fminf(1.f, dt / 42.f);
    m->joy_ou_rf += (m->joy_ou_r1 - m->joy_ou_rf) * fminf(1.f, dt / 45.f);
    m->joy_roam_fx += (m->joy_roam_x - m->joy_roam_fx) * fminf(1.f, dt / 48.f);
    m->joy_roam_fy += (m->joy_roam_y - m->joy_roam_fy) * fminf(1.f, dt / 48.f);

    // 按住慢速時的橢圓微旋渦：穩態與三指以上對戰時收斂至 <=2.4..3.2px 指腹靜止微顫（與經典模式一致，遠低於 24px touchSlop）
    float spd = hypotf(m->joy_vx, m->joy_vy);
    float calm = (ou_scale <= 0.f) ? 0.f : (1.f / (1.f + spd * 38.f));
    if (!multi_guard) m->joy_orb_w = clampf(m->joy_orb_w + 0.00014f * offset_sample(m), -0.0075f, 0.0075f);
    if (fabsf(m->joy_orb_w) < 0.0032f) m->joy_orb_w = (m->joy_orb_w >= 0.f ? 0.0038f : -0.0038f);
    m->joy_orb_phase = wrap_angle(m->joy_orb_phase + m->joy_orb_w * dt);
    float steady_px = multi_guard ? 2.4f : 3.2f;
    float steady_orb = fminf(cfg->orb_amp, fminf(steady_px / r, multi_guard ? 0.018f : 0.023f));
    float eff_orb = steady_orb + (cfg->orb_amp - steady_orb) * wander_drive;
    float orb_x = eff_orb * ou_scale * calm * cosf(m->joy_orb_phase);
    float orb_y = eff_orb * 1.12f * ou_scale * calm * sinf(m->joy_orb_phase * 0.88f + 0.5f);

    // 右手滑鼠水平轉視角微耦合（滿三指對戰時凍結當前耦合角，避免移動滑鼠同時帶動輪盤指構成雙指連動手勢）
    if (!multi_guard) {
        float mx_px = look_dx * (p->sens_x / 256.0f);
        m->joy_yaw_lp += (clampf(mx_px, -35.f, 35.f) - m->joy_yaw_lp) * fminf(1.f, dt / 45.f);
    }
    float ynorm = m->joy_yaw_lp * 0.058f;
    bool steady_diag = diag_sprint && !spinning;
    float yaw_bias = (ynorm / sqrtf(1.f + ynorm * ynorm)) * cfg->yaw_max * (steady_diag ? 0.25f : sprinting ? 0.55f : 1.f);

    float ang_wander = (m->joy_bias_a + m->joy_ou_af) * (steady_diag ? 0.12f : 1.f);
    float theta = wrap_angle(live_key_theta + m->joy_turn_lead + ang_wander + yaw_bias);
    // 左下掌根（CMC 關節）微偏心疊加隨機進動橢圓與不規則擺線花瓣，兼顧生理解剖傾向與每圈不重複形狀
    float cmc_proj = cosf(theta + 0.78539816f);
    float cmc = 1.f + 0.058f * cfg->roam_norm * cmc_proj;
    float petal = (!hand_outer && (m->joy_seg_algo == CURVE_SWAVE || cfg->curve_algo == CURVE_SWAVE))
                ? (0.085f * cfg->arc_norm * sinf(3.f * theta + m->joy_sw_phase)) : 0.f;
    float ell = hand_outer ? (1.f + 0.03f * cmc_proj) : (cmc + m->joy_ell_aspect * cosf(2.f * (theta - m->joy_ell_rot)) + petal);
    float base_r = m->joy_reach * ell + (hand_outer ? m->joy_ou_rf * 0.35f : m->joy_ou_rf);

    if (sprinting) {
        float up = clampf(-sinf(theta), 0.f, 1.f);
        float dome = up * up * (3.f - 2.f * up);
        float sp_lo_k = spinning ? 0.62f : 0.96f;
        float norm_r = clampf((m->joy_reach - cfg->r_lo) / fmaxf(0.15f, cfg->r_span), 0.f, 1.f);
        float sp_var = sprint_reach * (sp_lo_k + 0.08f * norm_r + 0.05f * m->joy_ou_rf);
        base_r = base_r * (1.f - dome) + sp_var * dome;
    }

    float r_lo = (sprinting && !spinning) ? fmaxf(0.92f, sprint_reach * 0.95f)
               : hand_outer ? fmaxf(1.05f, m->joy_reach * 0.90f) : cfg->r_lo;
    float r_hi = sprinting ? fmaxf(cfg->r_hi, sprint_reach * 1.05f)
               : hand_outer ? fmaxf(1.50f, m->joy_reach * 1.15f) : cfg->r_hi;
    float target_r = clampf(base_r, r_lo, r_hi);

    float v_str = (sprinting || hand_outer) ? (steady_diag ? 1.f : 1.04f) : cfg->v_stretch;
    float roam_k = steady_diag ? 0.14f : hand_outer ? 0.25f : 1.f;
    float gx = target_r * cosf(theta) + m->joy_roam_fx * roam_k + orb_x * roam_k;
    float gy = target_r * sinf(theta) * v_str + m->joy_roam_fy * roam_k + orb_y * roam_k;

    // 方向錐精準度護欄：不論圓心與橢圓如何大跨度游走，相對於按下的原點始終保持滿跑速與精準走位方向錐；
    // 斜向奔跑穩態下改由 sprint_jitter 專門統管角度游走範圍，避免疊加額外偏角超出遊戲奔跑扇區而掉回走路
    float net_r = hypotf(gx, gy);
    float ref_th = wrap_angle(live_key_theta + m->joy_turn_lead + yaw_bias);
    float eff_max_dev = steady_diag ? 0.035f : cfg->max_dev;
    if (net_r < r_lo) {
        float sc = r_lo / fmaxf(net_r, 1e-3f);
        gx *= sc; gy *= sc; net_r = r_lo;
    }
    float g_th = atan2f(gy, gx);
    float dev = wrap_angle(g_th - ref_th);
    if (fabsf(dev) > eff_max_dev) {
        g_th = wrap_angle(ref_th + (dev > 0.f ? eff_max_dev : -eff_max_dev));
        gx = net_r * cosf(g_th);
        gy = net_r * sinf(g_th);
    }

    float speed_k = 1.f;
    if (hand_ready(m)) {
        float sc = m->joy_launching ? m->hand->push_scale : m->hand->turn_scale;
        if (sc > 0.f) speed_k = 1.f / clampf(sc, 0.55f, 1.80f);
    }

    int steps = (int)dt;
    if (steps < 1) steps = 1;
    float ox = m->joy_cx + m->joy_dx, oy = m->joy_cy + m->joy_dy;
    float x_min, x_max, y_min, y_max;
    joy_safe_rect(p, ox, oy, &x_min, &x_max, &y_min, &y_max);
    float rx_unit = r / p->screen_w, ry_unit = r / p->screen_h;
    float cap_l = fmaxf(0.25f, (ox - x_min) / rx_unit);
    float cap_r = fmaxf(0.25f, (x_max - ox) / rx_unit);
    float cap_u = fmaxf(0.25f, (oy - y_min) / ry_unit);
    float cap_d = fmaxf(0.25f, (y_max - oy) / ry_unit);

    float base_rx = hand_outer ? fmaxf(1.55f, m->joy_reach * 1.25f) : 1.34f;
    float sp_rx = sprint_reach * 1.10f;
    float bound_l = fminf(cap_l, (sprinting && kx < 0) ? fmaxf(base_rx, sp_rx) : (hand_outer ? base_rx : 1.28f));
    float bound_r = fminf(cap_r, (sprinting && kx > 0) ? fmaxf(base_rx, sp_rx) : base_rx);
    float bound_up = fminf(cap_u, sprinting ? fmaxf(1.46f, sprint_reach * 1.10f) : (hand_outer ? base_rx : 1.44f));
    float bound_dn = fminf(cap_d, hand_outer ? base_rx : 1.24f);
    for (int s = 0; s < steps; s++) {
        float rf = hypotf(m->joy_px, m->joy_py);
        if (m->joy_launching && (m->joy_seg_algo == CURVE_SPRING || m->joy_seg_u >= 1.f) &&
            hypotf(gx - m->joy_px, gy - m->joy_py) < 0.18f) {
            m->joy_launching = false;
        }
        float ax, ay;
        bool use_guide = (m->joy_seg_algo != CURVE_SPRING && m->joy_seg_u < 1.f && !spinning);
        if (use_guide) {
            float warp = slide_speed_warp(m, m->joy_seg_u, cfg->spd_var);
            m->joy_seg_u = fminf(1.f, m->joy_seg_u + m->joy_seg_rate * speed_k * warp);
            eval_slide_point(m, m->joy_seg_u, gx, gy, &ax, &ay);
            ax += m->joy_u_nx * m->joy_u_amp * 0.35f;
            ay += m->joy_u_ny * m->joy_u_amp * 0.35f;
        } else {
            float ex = gx - m->joy_px, ey = gy - m->joy_py, d = hypotf(ex, ey);
            ax = gx + m->joy_u_nx * m->joy_u_amp;
            ay = gy + m->joy_u_ny * m->joy_u_amp;
            if (d > 0.02f) {
                float nx = -ey, ny = ex;
                float arch = (!m->joy_launching && rf > 0.42f && d < 1.10f)
                           ? (m->joy_arch_k * (steady_diag && rf > 0.85f ? 0.18f : 1.f))
                           : (m->joy_bow * (1.f - 0.45f * fminf(1.f, m->joy_u_amp)));
                ax += nx * arch * fminf(1.05f, d * 0.72f);
                ay += ny * arch * fminf(1.05f, d * 0.72f);
            }
        }
        soft_quad_bound(&ax, &ay, bound_l, bound_r, bound_up, bound_dn, 0.78f);

        float v_mod = 1.f;
        if (!multi_guard && !use_guide && cfg->spd_var > 0.f && hypotf(gx - m->joy_px, gy - m->joy_py) > 0.08f) {
            float ph = (float)(now + (uint32_t)s) * 0.028f + m->joy_vw_phase;
            v_mod = clampf(m->joy_tempo * expf(cfg->spd_var * (0.45f * m->joy_vw_rip * sinf(ph) + 0.70f * m->joy_ou_v)), 0.42f, 1.80f);
        }
        bool gentle = multi_guard || m->joy_launching;
        float tau_eff = multi_guard ? 4.6f : use_guide ? (m->joy_launching ? 4.2f : 2.6f) : fmaxf(gentle ? 4.2f : 2.5f, cfg->tau_a / v_mod);
        float alpha = fminf(1.f, speed_k / tau_eff);
        m->joy_ahx += (ax - m->joy_ahx) * alpha;
        m->joy_ahy += (ay - m->joy_ahy) * alpha;
        m->joy_hx += (m->joy_ahx - m->joy_hx) * alpha;
        m->joy_hy += (m->joy_ahy - m->joy_hy) * alpha;

        float w = multi_guard ? fminf(0.112f, 0.105f * speed_k)
                : use_guide ? fminf(m->joy_launching ? 0.122f : 0.20f, (m->joy_launching ? 0.115f : 0.18f) * speed_k)
                : fminf(m->joy_launching ? 0.118f : 0.145f, cfg->w_pad * speed_k * sqrtf(v_mod));
        float z = multi_guard ? 0.90f
                : use_guide ? (m->joy_launching ? 0.89f : 0.86f)
                : m->joy_launching ? fmaxf(cfg->z_pad, 0.82f)
                : ((sprinting && !spinning) ? fmaxf(cfg->z_pad, 0.74f) : cfg->z_pad);
        float dvx = w * w * (m->joy_hx - m->joy_px) - 2.f * z * w * m->joy_vx;
        float dvy = w * w * (m->joy_hy - m->joy_py) - 2.f * z * w * m->joy_vy;
        float dv = hypotf(dvx, dvy), dv_max = multi_guard ? 0.014f : m->joy_launching ? 0.015f : 0.022f;
        if (dv > dv_max) { float sc = dv_max / dv; dvx *= sc; dvy *= sc; }
        m->joy_vx += dvx;
        m->joy_vy += dvy;
        if (multi_guard || m->joy_launching) {
            float sp_scale = sprinting ? clampf(0.72f + 0.28f * sprint_reach, 1.f, 1.45f) : 1.f;
            float v_max = (multi_guard ? 0.0155f : 0.0185f) * sp_scale;
            float v_cur = hypotf(m->joy_vx, m->joy_vy);
            if (v_cur > v_max) { float sc = v_max / v_cur; m->joy_vx *= sc; m->joy_vy *= sc; }
        }
        m->joy_px += m->joy_vx;
        m->joy_py += m->joy_vy;
        soft_quad_bound(&m->joy_px, &m->joy_py, cap_l, cap_r, cap_u, cap_d, 0.88f);
    }

    t->down = true;
    t->x = clampf(ox + m->joy_px * rx_unit, x_min, x_max);
    t->y = clampf(oy + m->joy_py * ry_unit, y_min, y_max);
}

static void joy_lift(mapper_t *m)
{
    m->touch[0].down = false;
    m->joy_phase = JOY_TRACK;
    m->joy_sprint = m->joy_launching = m->joy_sp_active = m->joy_has_raw = m->joy_quiet = false;
    m->joy_px = m->joy_py = m->joy_vx = m->joy_vy = 0;
    m->joy_hx = m->joy_hy = m->joy_ahx = m->joy_ahy = 0;
}

// 兩種輪盤共用收指。相反鍵重疊只回中，未放開全部方向鍵前不斷開原來的手指。
static void joy_rest(mapper_t *m, const profile_t *p, joy_tune_t tune, bool held, bool extra, uint32_t now, float dt)
{
    if (!m->touch[0].down) return;
    float r = frac(p->joy_r) * p->screen_h;
    bool hold = held || (tune.hold_ms && !m->cursor_active);
    if (m->joy_phase == JOY_TRACK || (held && m->joy_phase == JOY_TAIL)) {
        bool sprint = m->joy_sprint;
        bool tail = !sprint && !hold && !extra && m->joy_style != JOY_CLASSIC && hypotf(m->joy_px, m->joy_py) >= 0.25f;
        if (!sprint && !hold && !tail) { joy_lift(m); return; }
        m->joy_phase = sprint ? JOY_RETURN : hold ? JOY_HOLD : JOY_TAIL;
        m->joy_idle_ms = now;
        m->joy_sprint = m->joy_launching = m->joy_sp_active = m->joy_has_raw = false;
        m->joy_tx = m->joy_ty = 0;
        m->joy_turn_dir = 0;
        m->joy_turn_rate = m->joy_turn_lead = m->joy_u_amp = 0;
        if (tail) {
            uint32_t len = (uint32_t)(24.3f - 0.17f * tune.speed_pct);
            joy_segment(m, m->joy_px * .36f - .07f, m->joy_py * .36f + .07f, 0, len, now - (uint32_t)dt);
        } else {
            joy_segment(m, 0, 0, random_bow(m) * .4f, sprint ? JOY_RETURN_MS : 36, now);
        }
    }
    if (held) m->joy_idle_ms = now;
    uint32_t age = now - m->joy_seg_ms;
    bool timed_out = !held && (!hold || now - m->joy_idle_ms >= tune.hold_ms);
    bool tail = m->joy_phase == JOY_TAIL;
    if ((tail && (extra || age >= m->joy_seg_len))
        || (timed_out && (m->joy_phase == JOY_HOLD || (m->joy_phase == JOY_CENTER && age >= JOY_CENTER_MS)))) {
        joy_lift(m);
        return;
    }
    float u = m->joy_phase == JOY_CENTER ? 1.f : fminf(1.f, age / (float)m->joy_seg_len);
    float k = tail ? .35f * u + .65f * u * u : u * u * (3.f - 2.f * u);
    float side = 4.f * k * (1.f - k) * m->joy_bow;
    float x = (1.f - k) * m->joy_fx + k * m->joy_gx + side * m->joy_fy;
    float y = (1.f - k) * m->joy_fy + k * m->joy_gy - side * m->joy_fx;
    m->joy_vx = (x - m->joy_px) / dt;
    m->joy_vy = (y - m->joy_py) / dt;
    m->joy_px = m->joy_hx = m->joy_ahx = x;
    m->joy_py = m->joy_hy = m->joy_ahy = y;
    m->touch[0].x = clampf(m->joy_cx + m->joy_dx + x * r / p->screen_w, 0, 1);
    m->touch[0].y = clampf(m->joy_cy + m->joy_dy + y * r / p->screen_h, 0, 1);
}

// 對實際輸出的指尖做最後一道限制，包含起點、轉向、回中和拖尾。Android 以螢幕像素計速，
// 同一毫秒不重複前進，映射任務延遲時一次最多補 4 ms。回傳本幀是否已追上目標。
static bool joy_android(mapper_t *m, const profile_t *p, touch_t prev, bool extra, uint32_t elapsed)
{
    touch_t *t = &m->touch[0];
    t->x = clampf(t->x, JOY_SAFE_LEFT, joy_right_limit(p, m->joy_cx + m->joy_dx));
    t->y = clampf(t->y, JOY_SAFE_TOP, JOY_SAFE_BOT);
    if (!prev.down) return true;
    float dx = t->x - prev.x, dy = t->y - prev.y;
    float distance = hypotf(dx * p->screen_w, dy * p->screen_h);
    float vmax = (extra ? 2.5f : 3.1f) * fminf(1.f, p->screen_h / 1080.f);
    float limit = vmax * (elapsed > 4 ? 4 : elapsed);
    if (distance <= limit) return true;
    t->x = prev.x + dx * (limit / distance);
    t->y = prev.y + dy * (limit / distance);
    return false;
}

static uint8_t joy_command(joy_input_t key, bool sprint)
{
    return (key.x + 1) + (key.y + 1) * 3 + (sprint ? 9 : 0);
}

static void step_joystick(mapper_t *m, const profile_t *p, joy_input_t key, int32_t look_dx, uint32_t now)
{
    touch_t prev = m->touch[0];
    if (!p->screen_w || !p->screen_h) { joy_lift(m); return; }
    uint32_t elapsed = now - m->joy_last_ms;
    float dt = !prev.down || !elapsed ? 1.f : elapsed > 20 ? 20.f : (float)elapsed;
    m->joy_last_ms = now;
    bool idle = !key.x && !key.y;
    if (idle && !prev.down) return;

    // 在視角和按鍵真正分配完槽位後計數，包含接力重疊首幀、延遲點按、滾輪及背包。
    int extra = 0;
    for (int i = 1; i < MAPPER_SLOTS; i++) extra += m->touch[i].down;
    if (m->look_lifting && !m->touch[1].down && !(p->look_mode == LOOK_RELAY && m->touch[2].down)) extra++;
    bool multi = extra >= 2;
    joy_tune_t tune = joy_effective_tune(m);
    bool sprint = key.sprint && p->sprint_percent && key.y < 0;
    uint8_t cmd = joy_command(key, sprint);
    bool wander = sprint && key.x && tune.sprint_jitter && !extra;
    if (!prev.down || idle || cmd != m->joy_cmd) {
        m->joy_quiet = false;
        m->joy_dir_ms = now;
        m->joy_cmd = cmd;
    }
    if (wander) m->joy_quiet = false;
    if (m->android_touch && m->joy_quiet) return;

    if (idle) {
        joy_rest(m, p, tune, key.held, extra > 0, now, dt);
    } else if (!p->joy_r) {
        if (!prev.down) joy_center(m, p);
        m->joy_dx = m->joy_dy = 0;
        m->touch[0] = (touch_t){true, m->joy_cx, m->joy_cy};
    } else if (m->joy_style == JOY_CLASSIC || !joy_style_valid(m->joy_style)) {
        step_joystick_classic(m, p, key, tune, multi, now, dt);
    } else {
        step_joystick_human(m, p, key, tune, look_dx, multi, now, dt);
    }
    if (!m->touch[0].down) return;
    if (m->android_touch) {
        // 端點受阻時仍更新按放、換向與曲線，但下一個 USB 報告不可跳過整段軌跡。
        if (m->joy_wait) elapsed = 0;
        if (!joy_android(m, p, prev, extra > 0, elapsed)) return;
        // 真正停在同一個 HID 座標，只留 20 ms 保活。改向或重新按鍵才繼續算曲線。
        bool arrived = m->joy_style == JOY_CLASSIC ? now - m->joy_seg_ms >= m->joy_seg_len : !m->joy_launching;
        if (!idle && !wander && elapsed && now - m->joy_dir_ms >= 200 && (arrived || now - m->joy_dir_ms >= 500)
            && hypotf((m->touch[0].x - prev.x) * p->screen_w, (m->touch[0].y - prev.y) * p->screen_h) < .15f) {
            m->joy_quiet = true;
            m->joy_vx = m->joy_vy = 0;
        }
    }
    // 奔跑放開後，真正回到中心才開始計 20 ms，避免受限速影響提前抬指。
    if (m->joy_phase == JOY_RETURN && now - m->joy_seg_ms >= m->joy_seg_len) {
        m->joy_phase = JOY_CENTER;
        m->joy_seg_ms = now;
    }
}

// 換手後的起點：往移動方向的反側偏，讓下一段行程接近整個區域，而不是半個
static void look_start(const mapper_t *m, float x0, float y0, float w, float h, float *x, float *y)
{
    float ux = m->look_vx, uy = m->look_vy, len = sqrtf(ux * ux + uy * uy);
    if (len > 0) { ux /= len; uy /= len; }
    *x = x0 + w * (.5f - LOOK_BIAS * ux);
    *y = y0 + h * (.5f - LOOK_BIAS * uy);
}

static void lift_look(mapper_t *m, const profile_t *p)
{
    m->touch[1].down = false;
    if (p->look_mode == LOOK_RELAY) m->touch[2].down = false;
}

static void step_look(mapper_t *m, const profile_t *p, joy_input_t key, int32_t dx, int32_t dy, uint32_t now)
{
    touch_t *t = &m->touch[m->look_slot];
    if (!p->look_w || !p->look_h) { t->down = false; return; }
    float x0 = frac(p->look_x) * p->screen_w, y0 = frac(p->look_y) * p->screen_h;
    float w = frac(p->look_w) * p->screen_w, h = frac(p->look_h) * p->screen_h;
    bool relay_mode = p->look_mode == LOOK_RELAY && !m->suppress_relay, steady = p->look_mode == LOOK_STEADY;
    bool fast = m->android_touch && !steady;
    uint32_t settle = steady ? STEADY_MS : (fast ? ANDROID_LOOK_SETTLE_MS : LOOK_SETTLE_MS);
    float mx = dx * (p->sens_x / 256.0f), my = dy * (p->sens_y / 256.0f);

    m->carry_x += mx;
    m->carry_y += my;
    m->look_vx += (mx - m->look_vx) * .02f;
    m->look_vy += (my - m->look_vy) * .02f;
    m->look_fx += (mx - m->look_fx) * .12f;
    m->look_fy += (my - m->look_fy) * .12f;
    if (dx || dy) m->look_last_ms = now;

    if (m->look_lifting) {                                // 抬起期間的位移先累積，不丟
        if (now - m->look_lift_ms < (steady || m->bag_look == 3 ? STEADY_MS : LOOK_LIFT_MS)) return;
        m->look_lifting = false;
        m->bag_look = m->bag_look == 3 ? 0 : m->bag_look;
        m->look_rejoin = true;
    }
    // 舊指下一步會撞牆時提前交接，避免停在邊界等滿固定重疊時間。
    uint32_t overlap = now - m->relay_ms;
    // 輪盤換向時不讓三指一起滑。回報間隔過長也不補移，兩種情況都只做最短交接。
    // 視角比輪盤先更新，換方向的第一幀還不能只看上一幀的 joy_quiet。
    bool sprint = key.sprint && p->sprint_percent && key.y < 0;
    bool moving = m->touch[0].down && (!m->joy_quiet || joy_command(key, sprint) != m->joy_cmd);
    bool guard = fast && (moving || p->touch_ms > ANDROID_RELAY_SHORT_MS / 2);
    if (m->relay && guard) {
        m->relay_guarded = true;
        m->relay_hold = m->relay_min;
    }
    float tx = m->look_px + m->carry_x, ty = m->look_py + m->carry_y;
    bool blocked = tx < x0 || tx > x0 + w || ty < y0 || ty > y0 + h;
    if (m->relay && overlap >= m->relay_min && (blocked || overlap >= m->relay_hold)) {
        t->down = false;
        m->look_slot = m->look_slot == 1 ? 2 : 1;
        t = &m->touch[m->look_slot];
        m->look_px = t->x * p->screen_w;
        m->look_py = t->y * p->screen_h;
        m->relay = false;
        m->relay_ms = now;
        m->catchup_steps = m->catchup_window; // 新指已按下，可在舊指抬起時繼續移動
    }
    if (!t->down) {
        if (m->carry_x == 0 && m->carry_y == 0) { m->look_rejoin = false; return; }
        m->look_px = x0 + w / 2;
        m->look_py = y0 + h / 2;
        if (m->look_rejoin) look_start(m, x0, y0, w, h, &m->look_px, &m->look_py);
        // 單指碰到邊界後會積壓較多位移，仍用原來的補償時間，避免重按時突然跳動。
        m->catchup_steps = fast && !m->look_rejoin ? ANDROID_LOOK_CATCHUP : m->catchup_window;
        m->look_rejoin = false;
        m->look_press_ms = now;
        t->down = true;                                   // 先按下，停一下才移動
    } else if (now - m->look_press_ms < settle) {
        return;                                           // 讓遊戲先看到按下的位置，位移繼續累積
    } else if (!m->relay && now - m->look_last_ms > LOOK_IDLE_MS && m->carry_x == 0 && m->carry_y == 0) {
        t->down = false;
        return;
    } else {
        float pending_x = 0, pending_y = 0;
        if (m->catchup_steps) {
            float keep = (m->catchup_steps - 1) / (float)m->catchup_steps;
            pending_x = (m->carry_x - mx) * keep;
            pending_y = (m->carry_y - my) * keep;
            m->catchup_steps--;
        }
        float nx = m->look_px + (m->carry_x - pending_x);
        float ny = m->look_py + (m->carry_y - pending_y);
        float cx = clampf(nx, x0, x0 + w), cy = clampf(ny, y0, y0 + h);
        // 超出區域的部分留到換手後再走；限制上限，避免極端靈敏度下停不下來
        m->carry_x = clampf(pending_x + (nx - cx), -w, w);
        m->carry_y = clampf(pending_y + (ny - cy), -h, h);
        // Android 新指從下一毫秒跟隨。若遊戲立即改跟新指，轉向時不必等舊指放開。
        bool follow = fast ? !m->relay_guarded && overlap >= 1 : m->relay_follow && overlap >= LOOK_SETTLE_MS;
        if (m->relay && follow) {
            touch_t *o = &m->touch[m->look_slot == 1 ? 2 : 1];
            // 第一次跟動補上新指按住不動時，舊指走過的距離。
            float ax = m->relay_moving ? m->look_px : m->relay_ax, ay = m->relay_moving ? m->look_py : m->relay_ay;
            if (fast && overlap == 1) {
                // 按下新指那一幀仍是舊指在移動。分兩步補這一幀，不把兩步距離擠在第一步。
                float rx = (m->look_px - ax) * .5f, ry = (m->look_py - ay) * .5f;
                ax += rx;
                ay += ry;
                m->relay_ax = cx - rx;
                m->relay_ay = cy - ry;
            } else m->relay_moving = true;
            o->x = clampf((o->x * p->screen_w + cx - ax) / p->screen_w, x0 / p->screen_w, (x0 + w) / p->screen_w);
            o->y = clampf((o->y * p->screen_h + cy - ay) / p->screen_h, y0 / p->screen_h, (y0 + h) / p->screen_h);
        }
        m->look_px = cx;
        m->look_py = cy;
        if (!relay_mode) {
            if (nx != cx || ny != cy) {
                // 這一步仍按住並送出邊界位置，下一步再抬起
                m->look_lifting = true;
                m->look_lift_ms = now;
            }
        } else if (!m->relay && now - m->relay_ms >= m->relay_min) {
            // 甩得越快越早開始，最多提前 40%
            uint8_t lo = fast ? ANDROID_RELAY_SHORT_MS : m->relay_short;
            uint8_t hi = fast ? ANDROID_RELAY_LONG_MS : m->relay_long;
            uint8_t lead = guard ? m->relay_min : hi;
            float factor = fast ? 1.f : 1.2f;
            float gx = clampf(fmaxf(fabsf(m->look_vx), fabsf(m->look_fx)) * lead * factor, w * RELAY_MARGIN, w * .4f);
            float gy = clampf(fmaxf(fabsf(m->look_vy), fabsf(m->look_fy)) * lead * factor, h * RELAY_MARGIN, h * .4f);
            if (nx != cx || ny != cy || (m->look_vx > 0 && cx > x0 + w - gx) || (m->look_vx < 0 && cx < x0 + gx) ||
                (m->look_vy > 0 && cy > y0 + h - gy) || (m->look_vy < 0 && cy < y0 + gy)) {
                float sx, sy;
                look_start(m, x0, y0, w, h, &sx, &sy);
                if (fast) {
                    // 快甩在 40% 提前量內放不下完整交接及換指間隔時，避免下一輪又補到上一輪的位移。
                    float span = hi + m->relay_min;
                    guard = guard || nx != cx || ny != cy || fabsf(cx - t->x * p->screen_w) * span > w * .4f
                                                         || fabsf(cy - t->y * p->screen_h) * span > h * .4f;
                }
                m->touch[m->look_slot == 1 ? 2 : 1] = (touch_t){true, clampf(sx / p->screen_w, 0, 1), clampf(sy / p->screen_h, 0, 1)};
                m->relay = true;
                m->relay_ms = now;
                m->relay_hold = guard ? m->relay_min : random_ms(m, lo, hi);
                m->relay_moving = false;
                m->relay_guarded = guard;
                m->relay_ax = fast ? t->x * p->screen_w : cx;
                m->relay_ay = fast ? t->y * p->screen_h : cy;
            }
        }
    }
    t->x = clampf(m->look_px / p->screen_w, 0, 1);
    t->y = clampf(m->look_py / p->screen_h, 0, 1);
}

// 按住超過 MENU_HOLD_MS 的多功能鍵；沒有則回傳 -1
static int held_menu(const mapper_t *m, const profile_t *p, const kmlink_state_t *in, uint32_t now)
{
    for (int i = 0; i < p->node_count; i++) {
        const profile_node_t *n = &p->nodes[i];
        if (n->type != NODE_MENU) continue;
        if (n->flags & NF_MENU_CURSOR) {
            if (m->cursor_enabled && m->node[i].pressed && now - m->node[i].key_ms >= MENU_HOLD_MS && mapper_code_down(in, n->code)) return i;
            continue;
        }
        if (m->node[i].slot < 0 || now - m->node[i].start_ms < MENU_HOLD_MS) continue;
        if ((n->flags & (NF_MENU_CENTER | NF_MENU_CUSTOM)) && !mapper_code_down(in, n->code)) continue;
        return i;
    }
    return -1;
}

static void step_cursor_touch(mapper_t *m, bool left, bool double_tap, uint32_t now)
{
    touch_t *t = &m->touch[1];
    if (double_tap && !left && !t->down && !m->cursor_double_phase) {
        *t = (touch_t){true, m->cursor_x, m->cursor_y};
        m->cursor_press_ms = now;
        m->cursor_double_phase = 1;
    }
    if (m->cursor_double_phase) {
        const uint8_t phase = m->cursor_double_phase;
        if (now - m->cursor_press_ms >= (phase == 2 ? TAP_GAP_MS : MIN_TAP_MS)) {
            t->down = phase == 2;
            m->cursor_press_ms = now;
            m->cursor_double_phase = phase == 3 ? 0 : phase + 1;
        }
    } else if (left) {
        if (!t->down) m->cursor_press_ms = now;
        *t = (touch_t){true, m->cursor_x, m->cursor_y};
    } else if (now - m->cursor_press_ms >= MIN_TAP_MS) {
        t->down = false;
    }
}

// 鼠標拖動多功能鍵的手指，不超出設定的圓
static void step_menu(mapper_t *m, const profile_t *p, int i, int32_t dx, int32_t dy)
{
    const profile_node_t *n = &p->nodes[i];
    if (!m->node[i].menu_started && (n->flags & (NF_MENU_CENTER | NF_MENU_CUSTOM))) {
        m->node[i].menu_started = true;
        return;                                             // 先回報長按起點，再套用滑鼠移動
    }
    float s = n->y2 / 256.0f, r = frac(n->x2) * p->screen_h;
    float x = m->node[i].mx + dx * s, y = m->node[i].my + dy * s, len = hypotf(x, y);
    if (len > r && len > 0) { x *= r / len; y *= r / len; }
    m->node[i].mx = x;
    m->node[i].my = y;
}

// 記下哪些手指剛放開。放開的地方很多，統一在這裡比對
static void scan_slots(mapper_t *m, uint32_t now)
{
    for (int s = FIRST_TAP_SLOT; s < MAPPER_SLOTS; s++) {
        uint8_t bit = 1 << s;
        if (m->touch[s].down) { m->slot_down |= bit; m->slot_rest &= ~bit; continue; }
        if (m->slot_down & bit) { m->slot_down &= ~bit; m->slot_rest |= bit; m->slot_lift_ms[s] = now; }
        else if (m->slot_rest & bit && now - m->slot_lift_ms[s] >= SLOT_REST_MS) m->slot_rest &= ~bit;
    }
}

// 放開 A 和按下 B 常落在同一次鍵盤回報裡。B 若接著用 A 那根手指，手機收到的是同一根手指滑過去，看不到抬起和按下，
// B 就沒反應。所以剛放開的手指先不用；全都剛放開時用歇最久的，還不到 SLOT_REST_MIN_MS 就回傳 -1，下一圈再試
static int alloc_slot(mapper_t *m, const profile_t *p, uint32_t now)
{
    scan_slots(m, now);
    int best = -1;
    uint32_t rest = SLOT_REST_MIN_MS;
    const int limit = m->slot_limit && m->slot_limit < MAPPER_SLOTS ? m->slot_limit : MAPPER_SLOTS;
    for (int s = FIRST_TAP_SLOT + (p->look_mode == LOOK_RELAY); s < limit; s++) {
        bool used = m->touch[s].down;
        for (int i = 0; i < PROFILE_MAX_NODES && !used; i++) used = m->node[i].slot == s;
        if (used) continue;
        if (!(m->slot_rest >> s & 1)) return s;
        if (now - m->slot_lift_ms[s] >= rest) { best = s; rest = now - m->slot_lift_ms[s] + 1; }
    }
    return best;
}

// 按鍵的手指按下。每次按下都在 radius 內重新取一個落點。沒有空的手指時回傳 false。
static bool press_node(mapper_t *m, const profile_t *p, int i, uint32_t now)
{
    const profile_node_t *n = &p->nodes[i];
    int s = alloc_slot(m, p, now);
    if (s < 0) return false;
    m->node[i].slot = (int8_t)s;
    m->node[i].start_ms = now;
    m->node[i].latched = true;
    m->node[i].menu_started = false;
    m->node[i].mx = m->node[i].my = 0;
    // 遊戲會因為這個鍵停止奔跑（蹲、趴、開鏡）：跟著回到走路，下一次按 Shift 就是重新奔跑。
    // 放在真的按下手指的地方：長按才生效的鍵提早放開、手指用完沒按到，都不會誤取消
    if (n->flags & NF_STOP_RUN) m->sprint_latched = false;
    float x = frac(n->x), y = frac(n->y), dx, dy;
    if (n->type == NODE_BAG) {                          // 背包：打開、關閉輪流點兩個位置
        uint64_t bit = (uint64_t)1 << i;
        bool closing = m->bag_open & bit;
        if (closing) { x = frac(n->x2); y = frac(n->y2); }
        m->bag_open ^= bit;
        // 打開背包同時叫出遊戲游標（從設定的位置出現），關閉時一起收起；下一步 mapper_step 生效
        m->cursor_on = !closing;
        if (!closing) m->cursor_fresh = true;
        m->bag_look = closing;
        m->bag_close_ms = now;
    }
    float x2 = n->type == NODE_SWIPE ? frac(n->x2) : x;
    float y2 = n->type == NODE_SWIPE ? frac(n->y2) : y;
    m->node[i].rseed = 0;
    if (n->type == NODE_SWIPE) {
        joy_tune_t tn = joy_effective_tune(m);
        if (tn.curve_algo != CURVE_SPRING || tn.arc_pct > 0 || tn.speed_var > 0) {
            offset_sample(m);
            m->node[i].rseed = m->offset_seed ? m->offset_seed : 1u;
        }
    }
    contact_offset(m, p, n->radius ? n->radius : PROFILE_RADIUS_DEFAULT, &dx, &dy);
    // 滑動鍵整段平移，起終點均留在畫面內。
    m->node[i].dx = clampf(dx, -fminf(x, x2), 1 - fmaxf(x, x2));
    m->node[i].dy = clampf(dy, -fminf(y, y2), 1 - fmaxf(y, y2));
    m->touch[s] = (touch_t){true, x + m->node[i].dx, y + m->node[i].dy};
    return true;
}

static void lift_node(mapper_t *m, int i)
{
    if (m->node[i].slot >= 0) m->touch[m->node[i].slot].down = false;
    m->node[i].slot = -1;
}

enum { PH_IDLE, PH_WAIT, PH_DOWN, PH_GAP };

// 連點時每一下按住多久：約半個週期，但至少 MIN_TAP_MS，抬起至少 TAP_GAP_MS
static uint32_t repeat_period(const profile_node_t *n) { return n->repeat_ms > REPEAT_MIN_MS ? n->repeat_ms : REPEAT_MIN_MS; }
static uint32_t repeat_down(const profile_node_t *n)
{
    uint32_t t = repeat_period(n), d = t / 2;
    if (d > t - TAP_GAP_MS) d = t - TAP_GAP_MS;
    return d < MIN_TAP_MS ? MIN_TAP_MS : d;
}

// 有觸發旗標的按住鍵：
//   NF_TAP_RELEASE  按住時不動作，放開後點一下（按住 MIN_TAP_MS）
//   NF_HOLD_FIRST   普通／連點模式按住 hold_ms 後才開始
//   NF_TAP_PRESS    按下立即點一下；長按後放開再點一下
//   NF_REPEAT       開始後每 repeat_ms 點一下（最短 REPEAT_MIN_MS），放開就停
// 點擊中途放開，仍按滿 MIN_TAP_MS 才抬起，遊戲才看得到
static void step_flagged(mapper_t *m, const profile_t *p, int i, bool held, uint32_t now)
{
    const profile_node_t *n = &p->nodes[i];
    uint8_t f = n->flags;
    bool edge = held && !m->node[i].pressed, released = !held && m->node[i].pressed;
    m->node[i].pressed = held;
    uint32_t age = now - m->node[i].start_ms;

    if (f & NF_TAP_RELEASE) {
        if (m->node[i].slot >= 0) { if (age >= MIN_TAP_MS) lift_node(m, i); }
        else if (released) press_node(m, p, i, now);
        return;
    }
    if ((f & NF_TAP_PRESS) && !(f & NF_REPEAT)) {
        uint32_t threshold = (f & NF_HOLD_FIRST) && n->hold_ms ? n->hold_ms : PROFILE_TAP_HOLD_DEFAULT;
        if (edge) m->node[i].key_ms = now;
        if ((edge || (released && now - m->node[i].key_ms >= threshold)) && m->node[i].taps < UINT8_MAX)
            m->node[i].taps++;
        if (m->node[i].slot >= 0) {
            if (age >= MIN_TAP_MS) {
                lift_node(m, i);
                m->node[i].gap_ms = now;
                m->node[i].phase = PH_GAP;
            }
        } else if (m->node[i].taps && (m->node[i].phase != PH_GAP || now - m->node[i].gap_ms >= TAP_GAP_MS)
                   && press_node(m, p, i, now)) {
            m->node[i].taps--;
            m->node[i].phase = PH_DOWN;
        }
        return;
    }
    if (edge && m->node[i].phase == PH_IDLE) {
        m->node[i].phase = PH_WAIT;
        m->node[i].key_ms = now;
    }
    switch (m->node[i].phase) {
    case PH_WAIT:
        if (!held) m->node[i].phase = PH_IDLE;
        else if ((!(f & NF_HOLD_FIRST) || now - m->node[i].key_ms >= n->hold_ms) && press_node(m, p, i, now))
            m->node[i].phase = PH_DOWN;
        break;
    case PH_DOWN: {
        bool tapping = f & NF_REPEAT;
        uint32_t hold = f & NF_REPEAT ? repeat_down(n) : MIN_TAP_MS;
        if (!held || tapping) {
            if (age < (held ? hold : MIN_TAP_MS)) break;
            lift_node(m, i);
            m->node[i].gap_ms = now;
            m->node[i].phase = held ? PH_GAP : PH_IDLE;
        }
        break;
    }
    case PH_GAP: {
        uint32_t gap = f & NF_REPEAT ? repeat_period(n) - repeat_down(n) : TAP_GAP_MS;
        if (!held) m->node[i].phase = PH_IDLE;
        else if (now - m->node[i].gap_ms >= gap && press_node(m, p, i, now)) m->node[i].phase = PH_DOWN;
        break;
    }
    }
}

static void step_nodes(mapper_t *m, const profile_t *p, const kmlink_state_t *in, int32_t wheel, uint32_t now)
{
    scan_slots(m, now);                                  // 先記下上一圈按著的手指，這一圈放開的才認得出來
    // 先處理抬起，再處理按下
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < p->node_count; i++) {
            const profile_node_t *n = &p->nodes[i];
            bool is_wheel = n->code == CODE_WHEEL_UP || n->code == CODE_WHEEL_DOWN;
            bool down = is_wheel ? (n->code == CODE_WHEEL_UP ? wheel > 0 : wheel < 0) : mapper_code_down(in, n->code);
            int8_t *slot = &m->node[i].slot;
            uint32_t age = now - m->node[i].start_ms;
            bool flagged = n->type == NODE_HOLD && (n->flags & NF_MASK) && !is_wheel;

            if (n->type == NODE_MENU && (n->flags & NF_MENU_CURSOR)) {
                if (pass == 0) {
                    if (*slot >= 0 && age >= MIN_TAP_MS) lift_node(m, i);
                } else {
                    if (down && !m->node[i].pressed) m->node[i].key_ms = now;
                    if (!down && m->node[i].pressed && now - m->node[i].key_ms < MENU_HOLD_MS) m->node[i].taps = 1;
                    m->node[i].pressed = down;
                    if (m->node[i].taps && *slot < 0 && press_node(m, p, i, now)) m->node[i].taps = 0;
                }
                continue;
            }

            if (pass == 0) {
                if (*slot < 0 || flagged) continue;
                touch_t *t = &m->touch[*slot];
                bool release;
                if (n->type == NODE_SWIPE) {
                    float x0 = frac(n->x), y0 = frac(n->y), ex = frac(n->x2) - x0, ey = frac(n->y2) - y0;
                    float u = clampf(age / (float)SWIPE_MS, 0, 1);
                    if (!m->node[i].rseed) {
                        t->x = x0 + ex * u + m->node[i].dx;
                        t->y = y0 + ey * u + m->node[i].dy;
                    } else {
                        joy_tune_t tn = joy_effective_tune(m);
                        uint32_t sd = m->node[i].rseed;
                        float r1 = ((sd >> 4) & 0xFF) / 127.5f - 1.f;
                        float r2 = ((sd >> 12) & 0xFF) / 127.5f - 1.f;
                        float r3 = ((sd >> 20) & 0xFF) / 127.5f - 1.f;
                        float sv = tn.speed_var / 100.f, irr = (tn.arc_pct ? tn.arc_pct : 50) / 100.f;
                        // 單次滑動內部動態變速（起終點精準抵達，中途忽快忽慢）
                        float uw = clampf(u + sv * u * (1.f - u) * (0.85f * r1 + 0.55f * sinf(6.2831853f * u + r2 * 3.14f)), 0.f, 1.f);
                        float sc = uw * (0.35f + uw * (1.95f - 1.30f * uw));
                        float omt = 1.f - sc, b1 = 3.f * omt * omt * sc, b2 = 3.f * omt * sc * sc, b3 = sc * sc * sc;
                        uint8_t alg = tn.curve_algo == CURVE_MIX ? (uint8_t)((sd & 3)) : tn.curve_algo;
                        float sgn = r3 >= 0.f ? 1.f : -1.f;
                        float d1 = sgn * irr * (0.12f + 0.22f * fabsf(r1));
                        float d2 = (alg == CURVE_SWAVE ? -sgn : sgn) * irr * (0.08f + 0.20f * fabsf(r2));
                        float along = b1 * (0.28f + 0.10f * r1) + b2 * (0.68f + 0.10f * r2) + b3;
                        float side = b1 * d1 + b2 * d2;
                        if (alg == CURVE_SWAVE) side += sgn * irr * 0.12f * 4.f * sc * omt * sinf(5.8f * sc + r3);
                        t->x = clampf(x0 + ex * along - ey * side + m->node[i].dx, 0, 1);
                        t->y = clampf(y0 + ey * along + ex * side + m->node[i].dy, 0, 1);
                    }
                    release = age > SWIPE_MS + 10;
                } else if (n->type == NODE_MENU) {
                    float x = frac(n->x) + m->node[i].dx, y = frac(n->y) + m->node[i].dy;
                    if (m->node[i].menu_started) {
                        x = n->flags & NF_MENU_CUSTOM ? frac(n->menu_x) : .5f;
                        y = n->flags & NF_MENU_CUSTOM ? frac(n->menu_y) : .5f;
                    }
                    t->x = clampf(x + m->node[i].mx / p->screen_w, 0, 1);
                    t->y = clampf(y + m->node[i].my / p->screen_h, 0, 1);
                    release = !down && age >= MIN_TAP_MS;
                } else if (n->type == NODE_BAG) {
                    release = age >= MIN_TAP_MS;                      // 點一下就放，按住按鍵也不會一直按著
                } else if (n->type == NODE_TOGGLE && !is_wheel) {
                    if (down && !m->node[i].pressed) m->node[i].latched = false;
                    release = !m->node[i].latched && age >= MIN_TAP_MS;
                } else {
                    release = !down && age >= MIN_TAP_MS;
                }
                if (release) {
                    t->down = false;
                    *slot = -1;
                    if (n->type == NODE_TOGGLE) m->node[i].pressed = down;   // 這次按下已用於鬆開
                }
                continue;
            }

            if (flagged) { step_flagged(m, p, i, down, now); continue; }
            if (n->type == NODE_BAG && (n->flags & NF_BAG_HOLD)) {
                // 按住模式：背包開著與否跟著按鍵走，不一致就點一下（按下點「開」、放開點「關」）。
                // 上一下還沒點完（手指還按著）就等下一圈，手指用完也下一圈再試
                if (down != ((m->bag_open >> i) & 1) && *slot < 0) press_node(m, p, i, now);
                m->node[i].pressed = down;
                continue;
            }
            // 手指用完時不記成已按下，下一圈再試，空出來就補按（否則要放開重按才有反應）
            if (down && !m->node[i].pressed && *slot < 0 && !press_node(m, p, i, now)) continue;
            m->node[i].pressed = down;
        }
    }
}

void mapper_step(mapper_t *m, const profile_t *p, const kmlink_state_t *in, uint32_t now)
{
    if (!m->has_base || m->session != in->session) {       // S3-A 重啟過，重新取位移基準
        m->has_base = true;
        m->session = in->session;
        m->base_x = in->x; m->base_y = in->y; m->base_wheel = in->wheel;
    }
    int32_t dx = (int16_t)(in->x - m->base_x), dy = (int16_t)(in->y - m->base_y);
    int32_t wheel = (int16_t)(in->wheel - m->base_wheel);
    m->base_x = in->x; m->base_y = in->y; m->base_wheel = in->wheel;

    // 切換鍵按一下顯示游標，再按一下隱藏（cursor_hold：按住顯示、放開隱藏）；懸浮窗不在時不顯示。游標期間左鍵只控制游標觸點。
    // 懸浮窗心跳短暫中斷（cursor_enabled 暫時為 false）只先藏起來，恢復後在原位置重新出現；真的關掉由呼叫端清 cursor_on。
    bool toggle = mapper_code_down(in, p->toggle_code);
    if (p->cursor_hold) {
        if (toggle != m->toggle_prev && m->game_mode) {
            if (toggle) m->cursor_fresh = true;               // 每次按下都從設定的位置出現
            m->cursor_on = toggle;
        }
    } else if (toggle && !m->toggle_prev && m->game_mode && m->cursor_enabled) m->cursor_fresh = m->cursor_on = !m->cursor_on;
    m->toggle_prev = toggle;
    if (!m->game_mode) m->cursor_on = false;
    kmlink_state_t filtered = *in;
    const bool game_cursor = m->cursor_on && m->cursor_enabled;
    const int menu = m->game_mode && !game_cursor ? held_menu(m, p, in, now) : -1;
    const int cursor_menu = menu >= 0 && (p->nodes[menu].flags & NF_MENU_CURSOR) ? menu : -1;
    const bool cursor = game_cursor || cursor_menu >= 0;
    bool left = (in->buttons & 1) != 0;
    if (!left) m->suppress_left = false;
    if (cursor != m->cursor_active || cursor_menu != m->cursor_menu) {
        m->cursor_active = cursor;
        m->cursor_menu = cursor_menu;
        m->cursor_double_phase = 0;
        m->suppress_left = left && (!cursor || m->left_prev);
        bool was_down = m->touch[1].down || (p->look_mode == LOOK_RELAY && m->touch[2].down);
        if (cursor_menu >= 0) {
            const profile_node_t *n = &p->nodes[cursor_menu];
            m->cursor_x = n->flags & NF_MENU_CUSTOM ? frac(n->menu_x) : n->flags & NF_MENU_CENTER ? .5f : frac(n->x);
            m->cursor_y = n->flags & NF_MENU_CUSTOM ? frac(n->menu_y) : n->flags & NF_MENU_CENTER ? .5f : frac(n->y);
            m->cursor_seq++;
        } else if (cursor && m->cursor_fresh) {           // 按切換鍵叫出來時從設定的位置出現
            m->cursor_fresh = false;
            m->cursor_x = frac(p->cursor_x);
            m->cursor_y = frac(p->cursor_y);
            m->cursor_seq++;
        }
        if (cursor) {
            // 解除已按住或鎖定的左鍵，其他鍵位與搖桿繼續運作。
            for (int i = 0; i < p->node_count; ++i) {
                if (p->nodes[i].code != CODE_MOUSE_LEFT) continue;
                int slot = m->node[i].slot;
                if (slot >= 0) m->touch[slot].down = false;
                m->node[i].slot = -1;
                m->node[i].pressed = m->node[i].latched = false;
                m->node[i].phase = PH_IDLE;
            }
        }
        if (cursor) m->bag_look = 0;
        lift_look(m, p);
        reset_look(m);
        // 同一觸點 ID 重用前，讓手機有時間收到抬起。
        m->cursor_change_ms = now;
        m->cursor_gap = was_down;
    }
    m->left_prev = left;
    if (m->cursor_gap && now - m->cursor_change_ms >= 4) m->cursor_gap = false;
    if (cursor || m->suppress_left) filtered.buttons &= ~1;
    const uint8_t double_code = m->cursor_double_code;
    const bool double_held = mapper_code_down(in, double_code);
    const bool double_available = cursor && double_code != p->toggle_code &&
                                  (cursor_menu < 0 || double_code != p->nodes[cursor_menu].code);
    const bool double_tap = double_available && double_held && !m->cursor_double_prev;
    m->cursor_double_prev = double_held;
    m->suppress_double = double_held && (m->suppress_double || double_available);
    if (m->suppress_double) {
        if (double_code >= CODE_MOUSE_LEFT) filtered.buttons &= ~(1u << (double_code - CODE_MOUSE_LEFT));
        else if (double_code >= 0xE0) filtered.mods &= ~(1u << (double_code - 0xE0));
        else for (int i = 0; i < 6; i++) if (filtered.keys[i] == double_code) filtered.keys[i] = 0;
    }
    if (m->game_mode) in = &filtered;

    if (!m->game_mode) {
        m->mouse_dx += dx; m->mouse_dy += dy; m->mouse_wheel += wheel;
        m->mouse_buttons = in->buttons;
        return;
    }
    m->mouse_dx = m->mouse_dy = m->mouse_wheel = 0;
    m->mouse_buttons = 0;

    if (m->look_lifting) lift_look(m, p);                  // 上一步已送出邊界位置
    joy_input_t key = joy_input(m, p, in);
    if ((menu >= 0) != m->menu_active) {                 // 多功能鍵長按：視角手指先抬起，鼠標改拖選單
        m->menu_active = menu >= 0;
        if (m->menu_active && !cursor) {
            m->touch[m->look_slot].down = false;
            if (m->relay) m->touch[m->look_slot == 1 ? 2 : 1].down = false;
            reset_look(m);
        }
    }
    if (cursor) {
        uint16_t sens = cursor_menu >= 0 ? p->nodes[cursor_menu].y2 : p->cursor_sens;
        float cs = sens ? sens / 256.f : 1;
        if (p->screen_w && p->screen_h) {
            m->cursor_x = clampf(m->cursor_x + dx * cs / p->screen_w, 0, 1);
            m->cursor_y = clampf(m->cursor_y + dy * cs / p->screen_h, 0, 1);
        }
        if (!m->cursor_gap) step_cursor_touch(m, left && !m->suppress_left, double_tap, now);
    } else if (menu >= 0) {
        step_menu(m, p, menu, dx, dy);
    } else if (m->bag_look == 1 && now - m->bag_close_ms < BAG_LOOK_MS) {
        lift_look(m, p);                                  // 背包畫面還在：這段位移丟掉，免得之後突然轉一下
        reset_look(m);
    } else if (!m->cursor_gap) {
        if (m->bag_look == 1) m->bag_look = 2;
        if (m->bag_look == 2 && now - m->bag_close_ms >= BAG_REPRESS_MS) {
            m->bag_look = 0;
            if (m->touch[m->look_slot].down) {            // 鼠標停過就已經放開過，不用重按。重按期間的位移照樣累積補上
                lift_look(m, p);
                m->relay = false;
                m->look_lifting = true;
                m->look_lift_ms = now;
                m->bag_look = 3;
            }
        }
        step_look(m, p, key, dx, dy, now);
    } else {
        m->carry_x += dx * (p->sens_x / 256.0f);
        m->carry_y += dy * (p->sens_y / 256.0f);
        if (dx || dy) m->look_last_ms = now;
    }
    step_nodes(m, p, in, wheel, now);
    step_joystick(m, p, key, !m->cursor_active && menu < 0 ? dx : 0, now);
}
