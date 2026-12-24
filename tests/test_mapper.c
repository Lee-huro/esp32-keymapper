#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../common/mapper/mapper.h"

static profile_t P;
static mapper_t M;
static kmlink_state_t S;
static uint32_t now;
static void step(int n) { while (n--) mapper_step(&M, &P, &S, ++now); }
static int downs(void) { int c = 0; for (int i = 0; i < MAPPER_SLOTS; i++) c += M.touch[i].down; return c; }
static bool near(float a, float b) { return fabsf(a - b) < 0.003f; }
// 按著的按鍵手指（剛放開的手指會輪流歇著，不一定是第 2 槽）；沒有就回傳空的
static touch_t key_finger(void) { for (int i = 2; i < MAPPER_SLOTS; i++) if (M.touch[i].down) return M.touch[i]; return (touch_t){0}; }
#define KEY key_finger()
static void reset(void) { mapper_init(&M); memset(&S, 0, sizeof S); step(2); }
#define F(v) ((uint16_t)((v) * 65535))
// 輪盤觸點是否在指定方向的末端附近（起步偏移 3 px + 微動範圍直徑 10 px）
static bool joy_at(float ux, float uy)
{
    return hypotf((M.touch[0].x - M.joy_dx - .18f - ux * .14f * 1080 / 2400) * 2400, (M.touch[0].y - M.joy_dy - .72f - uy * .14f) * 1080) < 13.2f;   // 扣掉這次按下的隨機起始點
}

int main(void)
{
    P = (profile_t){.rotation = 1, .toggle_code = 0x35, .screen_w = 2400, .screen_h = 1080,
        .joy_up = 0x1A, .joy_left = 0x04, .joy_down = 0x16, .joy_right = 0x07, .joy_x = F(.18), .joy_y = F(.72), .joy_r = F(.14),
        .look_x = F(.45), .look_y = F(.15), .look_w = F(.35), .look_h = F(.6), .sens_x = 256, .sens_y = 256, .node_count = 5,
        .cursor_x = F(.5), .cursor_y = F(.5), .sprint_angle = 45,
        .nodes = {{NODE_HOLD, CODE_MOUSE_LEFT, F(.88), F(.62), 0, 0, 0, 0, 0, 0}, {NODE_TOGGLE, CODE_MOUSE_RIGHT, F(.8), F(.4), 0, 0, 0, 0, 0, 0},
                  {NODE_HOLD, 0x2C, F(.92), F(.8), 0, 0, 0, 0, 0, 0}, {NODE_SWIPE, 0x14, F(.5), F(.5), F(.6), F(.7), 0, 0, 0, 0},
                  {NODE_HOLD, CODE_WHEEL_UP, F(.4), F(.9), 0, 0, 0, 0, 0, 0}}};
    float x, y;
    mapper_to_panel(1, 0, 0, &x, &y); assert(x == 1 && y == 0);
    mapper_to_panel(3, 0, 0, &x, &y); assert(x == 0 && y == 1);

    // 外接顯示器：20:9 畫面放進 16:9，上下各留 10%；和 APP 的 PanelCheck 用同一組 byte
    {
        const uint8_t b[PANEL_MAP_LEN] = {0, 0x00, 0x00, 0x66, 0x06, 0x00, 0x40, 0x33, 0x33};
        panel_map_t m = {0};
        assert(panel_map_parse(b, sizeof b, &m));
        panel_map_apply(&m, 0, 0, &x, &y); assert(near(x, 0) && near(y, .1f));
        panel_map_apply(&m, 1, 1, &x, &y); assert(near(x, 1) && near(y, .9f));
        uint8_t bad[PANEL_MAP_LEN]; memcpy(bad, b, sizeof b);
        bad[0] = 4; assert(!panel_map_parse(bad, sizeof bad, &m) && m.rotation == 0);
        bad[0] = 0; bad[5] = bad[6] = 0; assert(!panel_map_parse(bad, sizeof bad, &m) && near(m.w, 1));
        assert(!panel_map_parse(b, sizeof b - 1, &m));
    }

    // 搖桿：先按在中心，再推到半徑處；斜向不超過半徑；鬆開即抬起
    reset(); S.keys[0] = 0x1A; step(1);
    assert(M.touch[0].down && near(M.touch[0].y, .72f + M.joy_dy));
    step(130); assert(joy_at(0, -1));
    S.keys[1] = 0x07; step(60); assert(joy_at(.7071f, -.7071f));
    S.keys[0] = S.keys[1] = 0; step(1); assert(!M.touch[0].down);

    // 按住不放：觸點持續微動、不跳動、不超出輪盤；轉向時從目前位置接續
    static const uint8_t dirs[][2] = {{0x1A, 0}, {0x04, 0}, {0x16, 0}, {0x07, 0}, {0x1A, 0x07}, {0x16, 0x04}};
    static const float dxy[][2] = {{0, -1}, {-1, 0}, {0, 1}, {1, 0}, {.7071f, -.7071f}, {-.7071f, .7071f}};
    reset();
    float still_worst = 0, peak_step = 0, deepest = 1, xmin = 9, xmax = -9;
    for (int d = 0; d < 6; d++) {
        S.keys[0] = dirs[d][0]; S.keys[1] = dirs[d][1];
        touch_t a = M.touch[0];
        for (int i = 0; i < 20000; i++) {
            step(1);
            touch_t c = M.touch[0];
            assert(c.down);
            float mv = hypotf((c.x - a.x) * 2400, (c.y - a.y) * 1080);
            if (a.down) assert(mv < .14f * 1080 / 40 * 1.75f);    // 含轉向；平滑曲線峰值 1.5 倍，另加弧線
            a = c;
            if (i < 130) continue;                                // 起步最長 120 ms
            assert(joy_at(dxy[d][0], dxy[d][1]));
            float len = hypotf(M.joy_px, M.joy_py);
            assert(len <= 1.0001f);
            deepest = fminf(deepest, len);
            peak_step = fmaxf(peak_step, mv);
            if (!d) { xmin = fminf(xmin, M.joy_px); xmax = fmaxf(xmax, M.joy_px); }
        }
        // 統計最長多久移動不足 0.5 px
        float bx = M.joy_px, by = M.joy_py; int still = 0;
        for (int i = 0; i < 20000; i++) {
            step(1);
            if (hypotf(M.joy_px - bx, M.joy_py - by) * .14f * 1080 < .5f) still++;
            else { still_worst = fmaxf(still_worst, still); still = 0; bx = M.joy_px; by = M.joy_py; }
        }
    }
    printf("輪盤微動：最長 %.0f ms 移動不足 0.5 px，單步最大 %.2f px，最淺半徑 %.3f，W 左右 %.1f..%.1f px\n",
           still_worst, peak_step, deepest, xmin * 151.2f, xmax * 151.2f);
    assert(still_worst < 100 && deepest > .9f && xmin < 0 && xmax > 0);
    S.keys[0] = S.keys[1] = 0; step(1); assert(!M.touch[0].down);
    // 輪盤半徑為 0 也不能出錯
    uint16_t jr = P.joy_r; P.joy_r = 0; S.keys[0] = 0x1A; step(500);
    assert(M.touch[0].down && near(M.touch[0].x, .18f) && near(M.touch[0].y, .72f));
    P.joy_r = jr; S.keys[0] = 0; step(1);

    // 起步：從中心按下，弧線推出，每次 90..120 ms；四個方向都一樣
    int tmin = 999, tmax = 0; float bmin = 9, bmax = 0, first_move = 0; bool left_bow = false, right_bow = false;
    for (int n = 0; n < 4000; n++) {
        int d = n % 6;
        reset(); M.offset_seed = n * 7919u + 1;
        S.keys[0] = dirs[d][0]; S.keys[1] = dirs[d][1]; step(1);
        assert(M.touch[0].down && M.joy_px == 0 && M.joy_py == 0);
        float prev = 0, bow = 0; int ms = 0;
        while (1) {
            step(1); ms++;
            float along = M.joy_px * dxy[d][0] + M.joy_py * dxy[d][1], side = M.joy_px * dxy[d][1] - M.joy_py * dxy[d][0];
            if (hypotf(M.joy_px - dxy[d][0], M.joy_py - dxy[d][1]) < 1e-5f) break;
            assert(along >= prev - 1e-4f && ms < 130);            // 一路向前，不回頭
            prev = along;
            if (fabsf(side) > fabsf(bow)) bow = side;
            if (ms == 8) first_move = fmaxf(first_move, along);
        }
        if (ms < tmin) tmin = ms;
        if (ms > tmax) tmax = ms;
        bmin = fminf(bmin, fabsf(bow)); bmax = fmaxf(bmax, fabsf(bow));
        left_bow |= bow < 0; right_bow |= bow > 0;
    }
    printf("輪盤起步：%d..%d ms，側向弧度 %.3f..%.3f R，按下 8 ms 後最多移動 %.3f R\n", tmin, tmax, bmin, bmax, first_move);
    assert(tmin == 90 && tmax == 120 && bmin > .05f && bmax < .125f && left_bow && right_bow);
    // 起步途中改向：仍不早於 90 ms 到達；中途放開立即抬起，再按又從中心開始
    for (int n = 0; n < 500; n++) {
        reset(); M.offset_seed = n * 7919u + 1;
        S.keys[0] = 0x1A; step(11); S.keys[1] = 0x07;
        int ms = 10;                                              // 按下那一步算 0 ms
        do { step(1); ms++; } while (ms < 200 && hypotf(M.joy_px - .7071f, M.joy_py + .7071f) > 1e-5f);
        assert(ms >= 90 && ms <= 120);
    }
    S.keys[0] = S.keys[1] = 0; step(1); assert(!M.touch[0].down);
    S.keys[0] = 0x1A; step(40); assert(M.touch[0].down); S.keys[0] = 0; step(1); assert(!M.touch[0].down);
    S.keys[0] = 0x16; step(1); assert(M.touch[0].down && M.joy_px == 0 && M.joy_py == 0);

    // 按住時改向：沿圓弧轉過去（手指一直在輪盤邊上，不切過輪盤裡面）；掉頭才切過中心
    for (int n = 0; n < 50; n++) {
        static const uint8_t from[][2] = {{0x1A, 0}, {0x1A, 0x04}, {0x07, 0}, {0x1A, 0x07}};
        static const uint8_t to[][2] = {{0x07, 0}, {0x1A, 0}, {0x1A, 0x04}, {0x04, 0}};
        int c = n % 4;
        reset(); M.offset_seed = n * 977u + 5;
        S.keys[0] = from[c][0]; S.keys[1] = from[c][1]; step(300);
        S.keys[0] = to[c][0]; S.keys[1] = to[c][1];
        float r0 = hypotf(M.joy_px, M.joy_py);         // 微動中，可能略在圈內
        step(1); assert(M.joy_arc);
        uint32_t L = M.joy_seg_len; float lo = 9;
        for (uint32_t i = 0; i < L; i++) { step(1); lo = fminf(lo, hypotf(M.joy_px, M.joy_py)); }
        assert(lo > fminf(r0, 1) - .005f && L <= 80);  // 45° 約 31 ms、90° 約 57 ms、135° 約 74 ms，途中不往輪盤裡面切
        S.keys[0] = S.keys[1] = 0; step(200);
    }
    reset(); S.keys[0] = 0x1A; step(300); S.keys[0] = 0x16; step(1); assert(!M.joy_arc);   // W 換 S：切過中心
    { float lo = 9; for (int i = 0; i < 90; i++) { step(1); lo = fminf(lo, hypotf(M.joy_px, M.joy_py)); } assert(lo < .3f); }
    S.keys[0] = 0; step(200);

    // 輪盤手勢模型：推出照錄到的軌跡走（兩條隨機混合），按住時用錄到的漂移，轉向往外凸
    {
        static uint8_t blob[HAND_MAX_LEN];
        static hand_t H, H2;
        const int np = 4, nt = 2;
        size_t len = HAND_HEADER + (np + nt) * HAND_STROKE_LEN;
        memset(blob, 0, sizeof blob);
        blob[0] = 'H'; blob[1] = 'D'; blob[2] = 2; blob[3] = np + nt;
        blob[4] = 0x78; blob[5] = 0x56; blob[6] = 0x34; blob[7] = 0x12;
        blob[8] = 100; blob[9] = 0;                    // 漂移半徑 0.01
        blob[10] = 300 & 255; blob[11] = 300 >> 8;     // 300 ms
        for (int i = 0; i < np + nt; i++) {
            uint8_t *q = blob + HAND_HEADER + i * HAND_STROKE_LEN;
            q[0] = i < np ? HAND_PUSH : HAND_TURN;
            q[1] = 40;                                 // 160 ms
            q[2] = i < np ? 100 : 141;                 // 推出 1 個半徑；轉向 90° 弦長 1.41
            for (int k = 0; k < HAND_POINTS; k++) {
                float u = (k + 1) / (float)HAND_POINTS, al = u * u * (3 - 2 * u);
                float sd = (i < np ? .05f * (i + 1) : .15f) * sinf(3.14159f * u);
                q[3 + k] = (uint8_t)lroundf(al * 200);
                q[3 + HAND_POINTS + k] = (uint8_t)(int8_t)lroundf(sd * 400);
            }
        }
        assert(hand_parse(blob, len, &H) && H.id == 0x12345678 && H.n == 6 && H.n_push == 4 && H.n_turn == 2);
        assert(near(H.drift_r, .01f) && H.drift_ms == 300 && H.s[0].ms == 160 && near(H.s[5].dist, 1.41f));
        assert(near(H.s[0].along[HAND_POINTS - 1], 1) && near(H.s[3].side[7], .2f * sinf(3.14159f * .5f)));
        // 不合法：長度、魔數、條數、轉向排在推出前面、漂移時間太短
        H2 = H;
        assert(!hand_parse(blob, len - 1, &H2) && H2.id == H.id);
        blob[0] = 'X'; assert(!hand_parse(blob, len, &H2)); blob[0] = 'H';
        blob[3] = 33; assert(!hand_parse(blob, HAND_HEADER + 33 * HAND_STROKE_LEN, &H2)); blob[3] = np + nt;
        blob[HAND_HEADER] = HAND_TURN; assert(!hand_parse(blob, len, &H2)); blob[HAND_HEADER] = HAND_PUSH;
        blob[10] = 10; blob[11] = 0; assert(!hand_parse(blob, len, &H2)); blob[10] = 300 & 255; blob[11] = 300 >> 8;
        uint8_t empty[HAND_HEADER] = {'H', 'D', 2, 0};
        assert(hand_parse(empty, sizeof empty, &H2) && H2.n == 0);

        float mids[8];
        for (int round = 0; round < 8; round++) {
            reset(); M.hand = &H; M.offset_seed = round * 7919u + 3;
            S.keys[0] = 0x1A; step(1);
            assert(M.joy_ta >= 0 && M.joy_ta < np && M.joy_tb >= 0 && M.joy_tb < np);
            uint32_t len0 = M.joy_seg_len;
            assert(len0 >= 145 && len0 <= 175);                         // 160 ms ± 8%
            step(len0 / 2 - 1);
            assert(fabsf(M.joy_py + .5f) < .06f);                       // 走到一半：沿行程約 0.5
            mids[round] = M.joy_px;                                     // 側向（往上推時 (-ey, ex) 是 +x）
            assert(M.joy_px > .04f && M.joy_px < .21f);
            step(len0 / 2 + 2); assert(joy_at(0, -1));
            for (int i = 0; i < 1500; i++) {                            // 按住：只在 0.01 半徑內慢慢漂移
                step(1);
                assert(hypotf(M.joy_px, M.joy_py + 1) < .021f && M.joy_ta < 0);
            }
            // 按住時轉向右：用轉向軌跡，往外凸（中途離中心比弦的中點遠）
            S.keys[0] = 0x07; step(1);
            assert(M.joy_ta >= np && M.joy_tb >= np && M.joy_tside != 0);
            uint32_t lt = M.joy_seg_len;
            assert(lt >= 145 && lt <= 180);
            step(lt / 2); assert(hypotf(M.joy_px, M.joy_py) > .85f);
            step(lt); assert(joy_at(1, 0));
            S.keys[0] = 0; step(30); assert(!downs());
        }
        int differ = 0;
        for (int i = 1; i < 8; i++) differ += fabsf(mids[i] - mids[0]) > .01f;
        assert(differ >= 5);                                            // 每次都不一樣
        // 按住時往左轉：側向正負跟著換，一樣往外凸
        reset(); M.hand = &H;
        S.keys[0] = 0x1A; step(400); S.keys[0] = 0x04; step(1); assert(M.joy_ta >= np);
        step(M.joy_seg_len / 2); assert(hypotf(M.joy_px, M.joy_py) > .85f && M.joy_px < 0);
        S.keys[0] = 0; step(400);
        // 漂移半徑 0：推到底後完全不動
        H2 = H; H2.drift_r = 0;
        reset(); M.hand = &H2; S.keys[0] = 0x16; step(300);
        float hx = M.joy_px, hy = M.joy_py;
        step(800); assert(M.joy_px == hx && M.joy_py == hy && joy_at(0, 1));
        S.keys[0] = 0; step(30);
        // 播放速度：APP 設定推出 90 ms、轉向 60 ms（錄的是 160 ms），保留形狀
        blob[12] = 90; blob[13] = 0; blob[14] = 60; blob[15] = 0;
        assert(hand_parse(blob, len, &H2) && near(H2.push_scale, 90 / 160.f) && near(H2.turn_scale, 60 / 160.f));
        blob[12] = 10; assert(!hand_parse(blob, len, &H2)); blob[12] = 90;
        // 推出圈外：錄到的行程 1.3 個半徑，播放也推到 1.3；放開立刻抬起（不是奔跑，不用拉回中心）
        for (int i = 0; i < np; i++) blob[HAND_HEADER + i * HAND_STROKE_LEN + 2] = 130;
        assert(hand_parse(blob, len, &H2) && near(H2.s[0].dist, 1.3f));
        reset(); M.hand = &H2; S.keys[0] = 0x1A; step(1);
        assert(M.joy_seg_len >= 80 && M.joy_seg_len <= 100);
        step(150); assert(fabsf(M.joy_py + 1.3f) < .03f && fabsf(M.joy_px) < .03f && near(M.joy_reach, 1.3f));
        S.keys[0] = 0x07; step(1); assert(M.joy_seg_len >= 50 && M.joy_seg_len <= 80);   // 轉向 60 ms，圈外的弦長一點：約 68 ms
        step(80); assert(fabsf(hypotf(M.joy_px, M.joy_py) - 1.3f) < .04f && M.joy_px > 1.25f);   // 轉過去仍在 1.3
        S.keys[0] = 0; step(1); assert(!downs());
        for (int i = 0; i < np; i++) blob[HAND_HEADER + i * HAND_STROKE_LEN + 2] = 100;
        blob[12] = blob[14] = 0;

        // 沒有推出軌跡的模型：照舊（和沒有模型的亂數、軌跡完全相同）
        H2.n = H2.n_push = H2.n_turn = 0;
        mapper_t ref; reset(); ref = M; M.hand = &H2; ref.hand = NULL;
        for (int i = 0; i < 400; i++) {
            S.keys[0] = i < 300 ? 0x1A : 0; uint32_t t0 = now;
            mapper_step(&ref, &P, &S, t0 + 1); step(1);
            assert(M.touch[0].down == ref.touch[0].down && M.touch[0].x == ref.touch[0].x && M.touch[0].y == ref.touch[0].y);
        }
        reset();
    }

    // 奔跑：預設關閉；開啟後 Shift + 前進把同一觸點拖到正上方
    reset(); S.mods = 2; S.keys[0] = 0x1A; step(200); assert(joy_at(0, -1));
    S.mods = 0; S.keys[0] = 0; step(1); assert(!downs());
    P.sprint_percent = 280;
    for (int n = 0; n < 500; n++) {
        reset(); M.offset_seed = n * 7919u + 1;
        S.mods = n & 1 ? 2 : 0x20; step(5); assert(!downs());      // 只按 Shift 不動
        S.mods = 0; S.keys[0] = 0x1A; step(200); assert(joy_at(0, -1));
        S.mods = n & 1 ? 2 : 0x20;
        for (int i = 0; i < 100; i++) { step(1); assert(downs() == 1 && M.touch[0].down && M.touch[0].y - M.joy_dy > .72f - .14f * 2.8f - .004f); }
        for (int i = 0; i < 500; i++) { step(1); assert(joy_at(0, -2.8f)); }
        S.keys[1] = 0x07; step(100); assert(joy_at(2.8f * .7071f, -2.8f * .7071f));   // 斜跑：同距離往右轉 45°
        S.keys[1] = 0x04; step(150); assert(joy_at(-2.8f * .7071f, -2.8f * .7071f)); S.keys[1] = 0;
        if (n % 3 == 0) {                                          // 放開 Shift：退回輪盤
            S.mods = 0; step(120); assert(M.touch[0].down && joy_at(0, -1));
            S.keys[0] = 0; step(1); assert(!downs());              // 走路時放開仍立即抬起
            continue;
        }
        S.keys[0] = 0; touch_t last = M.touch[0]; int ms = 0, settled = 0;   // 奔跑中放開 W：回中心停一下才抬起
        while (step(1), M.touch[0].down) {
            last = M.touch[0]; settled = M.joy_px == 0 && M.joy_py == 0 ? settled + 1 : 0;
            assert(++ms < 100);
            if (n % 3 == 2 && ms == 40) break;
        }
        if (n % 3 == 1) { assert(settled >= 18 && hypotf((last.x - M.joy_dx - .18f) * 2400, (last.y - M.joy_dy - .72f) * 1080) < .3f); continue; }
        S.mods = 0; S.keys[0] = 0x16; ms = 0;                      // 回程中又按方向鍵：同一觸點接著走，仍至少 90 ms
        do { step(1); ms++; assert(M.touch[0].down); } while (hypotf(M.joy_px, M.joy_py - 1) > 1e-5f && ms < 200);
        assert(ms >= 90 && ms <= 125);
        S.keys[0] = 0; step(1); assert(!downs());
    }
    reset(); S.mods = 2; S.keys[0] = 0x1A; step(1); assert(M.joy_px == 0 && M.joy_py == 0); step(130); assert(joy_at(0, -2.8f));   // 一開始就奔跑
    S.keys[0] = 0x16; step(250); assert(joy_at(0, 1)); S.keys[0] = 0x04; step(120); assert(joy_at(-1, 0));                     // 後退、橫移不奔跑
    P.sprint_percent = 800; S.keys[0] = 0x1A; step(400); assert(M.touch[0].y >= 0 && M.touch[0].y < .02f);                    // 不出螢幕
    // 切換奔跑：按一下 Shift 鎖定（放開仍奔跑），再按一下才取消；停下來再走、斜前方也照樣奔跑
    P.sprint_percent = 280; P.sprint_toggle = true; S.mods = 0; S.keys[0] = 0; reset();
    S.keys[0] = 0x1A; step(200); assert(joy_at(0, -1));
    S.mods = 2; step(1); S.mods = 0; step(500); assert(joy_at(0, -2.8f));       // 按一下就一直跑
    S.mods = 2; step(1); S.mods = 0; step(300); assert(joy_at(0, -1));          // 再按一下取消
    S.mods = 2; step(1); S.mods = 0; step(500); assert(joy_at(0, -2.8f));
    S.keys[0] = 0; step(150); assert(!downs());                                  // 停下來
    S.keys[0] = 0x1A; step(500); assert(joy_at(0, -2.8f));                       // 再走：照樣奔跑
    S.keys[1] = 0x04; step(300);                                                 // 換成 WA：奔跑鈕往左轉
    { float a = atan2f(M.joy_px, -M.joy_py); assert(hypotf(M.joy_px, M.joy_py) > 2.6f && a < -.1f); }
    S.keys[1] = 0; step(1); S.keys[0] = 0; step(1); S.keys[0] = 0x1A; S.keys[1] = 0x07; step(300);   // 中間空一幀再換 WD
    { float a = atan2f(M.joy_px, -M.joy_py); assert(hypotf(M.joy_px, M.joy_py) > 2.6f && a > .1f); }
    S.keys[1] = 0; step(300); assert(joy_at(0, -2.8f));
    S.keys[0] = 0x04; step(300); assert(joy_at(-1, 0));                          // 橫移不奔跑，但不取消
    S.keys[0] = 0x1A; step(400); assert(joy_at(0, -2.8f));
    S.mods = 2; step(1); S.mods = 0; step(300); assert(joy_at(0, -1));          // 按一下 Shift 取消
    S.keys[0] = 0; step(150); S.keys[0] = 0x1A; step(300); assert(joy_at(0, -1));   // 取消後再走：走路
    S.mods = 2; step(300); assert(joy_at(0, -2.8f));                             // 按住 Shift 等於按一下
    S.mods = 0; step(300); assert(joy_at(0, -2.8f));
    S.mods = 0x20; step(1); S.mods = 0; step(300); assert(joy_at(0, -1));       // 右 Shift 也能取消
    // 會打斷奔跑的鍵（蹲、趴）：按下後回到走路，再按「一下」Shift 就重新奔跑；沒設定的鍵不影響
    #define SHIFT() (S.mods = 2, step(1), S.mods = 0, step(400))
    #define TAP(k, ms) (S.keys[1] = (k), step(ms), S.keys[1] = 0, step(400))
    SHIFT(); assert(joy_at(0, -2.8f));
    TAP(0x2C, 60); assert(joy_at(0, -2.8f));                                     // 沒設定
    P.nodes[2].flags = NF_STOP_RUN;
    S.keys[1] = 0x2C; step(1); assert(downs() == 2); S.keys[1] = 0; step(30); assert(downs() == 1);   // 按鍵本身照常點，觸發方式不變
    step(400); assert(joy_at(0, -1));
    SHIFT(); assert(joy_at(0, -2.8f));                                           // 一下就跑
    TAP(0x2C, 500); assert(joy_at(0, -1)); TAP(0x2C, 60); assert(joy_at(0, -1)); // 再站起來：仍是走路，不會反過來變成奔跑
    SHIFT(); assert(joy_at(0, -2.8f));
    P.nodes[2].flags = NF_STOP_RUN | NF_HOLD_FIRST; P.nodes[2].hold_ms = 200;    // 長按才趴下：提早放開不算
    TAP(0x2C, 100); assert(joy_at(0, -2.8f)); TAP(0x2C, 260); assert(joy_at(0, -1));
    P.nodes[2].flags = 0; P.nodes[2].hold_ms = 0;
    P.nodes[1].flags = NF_STOP_RUN; SHIFT(); S.buttons = 2; step(60); S.buttons = 0; step(400);       // 切換類型（開鏡）
    assert(M.touch[0].down && downs() == 2 && joy_at(0, -1));
    SHIFT(); S.buttons = 2; step(60); S.buttons = 0; step(400); assert(downs() == 1 && joy_at(0, -2.8f));   // 收鏡是放開手指，不取消
    P.nodes[1].flags = 0; SHIFT(); assert(joy_at(0, -1));
    P.sprint_toggle = false; P.nodes[2].flags = NF_STOP_RUN; S.mods = 2; step(400);                    // 按住 Shift 的方式不受影響
    TAP(0x2C, 60); assert(joy_at(0, -2.8f)); S.mods = 0; P.nodes[2].flags = 0; step(400);
    S.keys[0] = 0; step(150); P.sprint_toggle = false;
    P.sprint_percent = 0; S.mods = 0; S.keys[0] = 0;

    // 每次按下可有不同落點，同一次長按或轉向不重抽。
    reset();
    float first_x = 0, first_j = 0;
    bool varied = false, joy_varied = false, joy_far = false;
    for (int i = 0; i < 128; ++i) {
        S.buttons = 1; S.keys[0] = P.joy_up; step(1);
        touch_t b = M.touch[2], j = M.touch[0];
        float jdx = M.joy_dx, jdy = M.joy_dy;
        assert(b.down && j.down);
        assert(hypotf((b.x - P.nodes[0].x / 65535.f)*2400, (b.y - P.nodes[0].y / 65535.f)*1080) <= 5.01f);
        assert(hypotf((j.x - P.joy_x / 65535.f)*2400, (j.y - P.joy_y / 65535.f)*1080) <= fminf(20, .15f * P.joy_r / 65535.f * 1080) + .01f);
        joy_far |= hypotf((j.x - P.joy_x / 65535.f)*2400, (j.y - P.joy_y / 65535.f)*1080) > 12;   // 起始點真的會散開，不只是原本的 3 px
        if (!i) { first_x = b.x; first_j = j.x; }
        varied |= b.x != first_x; joy_varied |= j.x != first_j;
        step(130);
        assert(M.touch[2].x == b.x && M.touch[2].y == b.y);
        assert(joy_at(0, -1) && M.joy_dx == jdx && M.joy_dy == jdy);
        S.keys[0] = P.joy_right; step(65);
        assert(joy_at(1, 0) && M.joy_dx == jdx && M.joy_dy == jdy);
        S.buttons = S.keys[0] = 0; step(30); assert(!downs());
    }
    assert(varied && joy_varied && joy_far);

    // 視角：三種換手方式都不能丟位移；統計換手次數和最長停頓
    static const char *names[] = {"單指", "雙指接力", "單指穩定"};
    for (int speed = 1; speed <= 5; speed += 2) for (int mode = 0; mode < 3; mode++) for (int dir = -1; dir <= 1; dir += 2) {
        P.look_mode = mode; reset();
        float total = 0; touch_t prev[3] = {0}; int lifts = 0, stall = 0, worst = 0;
        for (int i = 0; i < 4000; i++) {
            if (i < 2000) S.x += speed * dir;
            step(1);
            float d = 0; int n = 0;
            for (int k = 1; k <= 2; k++) {
                touch_t c = M.touch[k];
                if (c.down && prev[k].down) d += (c.x - prev[k].x) * 2400;
                if (prev[k].down && !c.down) { lifts++; assert(fabsf(c.x - prev[k].x) < 1e-6f); }
                if (c.down) { n++; assert(c.x >= .449f && c.x <= .801f && c.y >= .149f && c.y <= .751f); }
                prev[k] = c;
            }
            assert(n <= (mode == 1 ? 2 : 1));
            total += d;
            if (i > 50 && i < 1999) { stall = fabsf(d) < .01f ? stall + 1 : 0; if (stall > worst) worst = stall; }
        }
        if (dir > 0) printf("look %s 速度%d：應移動 %d，實際 %.0f，抬起 %d 次，最長停頓 %d ms\n", names[mode], speed, 2000 * speed, total, lifts, worst);
        assert(fabsf(total - 2000 * speed * dir) < 30 && lifts > 1 && !M.touch[1].down && !M.touch[2].down);
        if (mode == 1) assert(worst <= 2);
    }
    // 接力時新指同步移動（iOS）：模擬兩種遊戲——跟最早按下的手指、改跟最新按下的手指——各收到多少轉動
    P.look_mode = LOOK_RELAY;
    for (int follow = 0; follow <= 1; follow++) for (int speed = 2; speed <= 12; speed += 10) {
        reset();
        M.relay_min = 20; M.relay_short = 30; M.relay_long = 45; M.relay_follow = follow;
        touch_t prev[3] = {0};
        uint32_t pressed[3] = {0};
        int track_old = 0, now_i = 0;
        float got_old = 0, got_new = 0, worst_new = 0;
        int stall_new = 0;
        for (int i = 0; i < 3000; i++, now_i++) {
            if (i < 2000) S.x += speed;
            step(1);
            for (int k = 1; k <= 2; k++) if (M.touch[k].down && !prev[k].down) pressed[k] = now_i;
            // 跟最早的：一直跟同一指，它抬起才換另一指
            if (!track_old || !M.touch[track_old].down) track_old = M.touch[1].down && (!M.touch[2].down || pressed[1] <= pressed[2]) ? 1 : M.touch[2].down ? 2 : 0;
            if (track_old && prev[track_old].down) got_old += (M.touch[track_old].x - prev[track_old].x) * P.screen_w;
            // 跟最新的：兩指都按著時跟後按下的那指
            int nw = M.touch[1].down && M.touch[2].down ? (pressed[1] > pressed[2] ? 1 : 2) : M.touch[1].down ? 1 : M.touch[2].down ? 2 : 0;
            float d = nw && prev[nw].down ? (M.touch[nw].x - prev[nw].x) * P.screen_w : 0;
            got_new += d;
            if (i > 50 && i < 1999) { stall_new = fabsf(d) < .01f ? stall_new + 1 : 0; if (stall_new > worst_new) worst_new = stall_new; }
            for (int k = 1; k <= 2; k++) {
                if (M.touch[k].down) assert(M.touch[k].x >= .449f && M.touch[k].x <= .801f);
                prev[k] = M.touch[k];
            }
        }
        printf("接力%s 速度%d：應轉 %d，跟最早的手指 %.0f，跟最新的手指 %.0f（最長停 %.0f ms）\n",
               follow ? "（新指同步）" : "（新指等待）", speed, 2000 * speed, got_old, got_new, worst_new);
        assert(fabsf(got_old - 2000 * speed) < 30);
        if (follow) { assert(got_new > 2000 * speed * .97f); assert(worst_new <= 8); }   // 停頓不超過 120 Hz 的一幀
        assert(!M.touch[1].down && !M.touch[2].down);
    }
    M.relay_follow = false; P.look_mode = 0;
    // 小區域快速橫移，量測停頓、單步跳幅及停手後的總位移
    P.look_w = F(.10);
    for (int mode = 0; mode < 3; mode++) {
        P.look_mode = mode; reset();
        touch_t prev[3] = {0};
        float total = 0, peak = 0;
        int stall = 0, worst = 0;
        // 單指需留時間抬起，使用其可持續的速度
        int speed = mode == LOOK_RELAY ? 12 : 2;
        for (int i = 0; i < 1500; ++i) {
            if (i < 1000) S.x += speed;
            step(1);
            float d = 0;
            for (int k = 1; k <= 2; ++k) {
                touch_t c = M.touch[k];
                if (c.down && prev[k].down) d += (c.x - prev[k].x) * P.screen_w;
                prev[k] = c;
            }
            total += d;
            peak = fmaxf(peak, d);
            if (i >= 50 && i < 1000) {
                stall = fabsf(d) < .01f ? stall + 1 : 0;
                if (stall > worst) worst = stall;
            }
        }
        printf("窄區 %s：停頓 %d ms，最大步幅 %.1f px，總位移 %.1f/%d\n",
               names[mode], worst, peak, total, speed * 1000);
        assert(fabsf(total - speed * 1000) < 1);
        assert(peak < speed * 4);
        assert(mode != LOOK_RELAY || worst <= 2);
        assert(!M.touch[1].down && !M.touch[2].down);
    }
    P.look_w = F(.35);
    // 亂動：不越界、不卡住手指、不和按鍵搶槽位
    for (int mode = 0; mode < 3; mode++) {
        P.look_mode = mode; reset();
        for (int i = 0; i < 200000; i++) {
            if (i % 400 < 300) { S.x += rand() % 41 - 20 + (i / 700 % 3 - 1) * 15; S.y += rand() % 21 - 10 + (i / 900 % 3 - 1) * 8; }
            if (i % 37 == 0) S.buttons = rand() & 3;
            step(1);
            for (int k = 0; k < PROFILE_MAX_NODES; k++) assert(M.node[k].slot < 0 || M.node[k].slot >= (mode == 1 ? 3 : 2));
        }
        mapper_release(&M); assert(downs() == 0);
        S.buttons = 0; S.x += 5; step(3); assert(downs() == 1); step(800); assert(downs() == 0);
    }
    P.look_mode = 0;

    // 點擊最短時間
    reset(); S.buttons = 1; step(1); S.buttons = 0; step(10);
    assert(M.touch[2].down && near(M.touch[2].x, .88f)); step(30); assert(downs() == 0);
    // 切換式開鏡
    S.buttons = 2; step(40); S.buttons = 0; step(100); assert(downs() == 1);
    S.buttons = 2; step(40); assert(downs() == 0); S.buttons = 0; step(40); assert(downs() == 0);
    S.buttons = 2; step(40); S.buttons = 0; step(40); assert(downs() == 1); S.buttons = 2; step(1); S.buttons = 0; step(40); assert(downs() == 0);
    // 滑動
    S.keys[0] = 0x14; step(1); assert(downs() == 1); step(125); assert(near(M.touch[2].x, .6f)); step(20); assert(downs() == 0); S.keys[0] = 0; step(5);
    // 滾輪：一格 = 一次點擊
    S.wheel += 1; step(1); assert(downs() == 1); step(40); assert(downs() == 0);
    // 同時：前進 + 視角 + 開火 + 跳
    S.keys[0] = 0x1A; S.keys[1] = 0x2C; S.buttons = 1; S.x += 5; step(1); assert(downs() == 4);
    // 不再有普通鼠標：切換鍵（`）在沒有懸浮窗時什麼都不做，其他觸點不受影響
    S.keys[2] = 0x35; step(1); assert(downs() == 4 && M.game_mode && !M.cursor_active);
    S.keys[0] = S.keys[1] = S.keys[2] = 0; S.buttons = 0; step(40);

    // 游標：` 按一下顯示、再按一下隱藏；每次從設定的位置出現；保留搖桿、解除視角、點擊不觸發原左鍵
    P.look_mode = LOOK_RELAY; reset();
    S.mods = 4; step(5); assert(!M.cursor_active && !downs());           // 左 Alt 不再呼出游標
    S.mods = 0; S.keys[1] = 0x35; step(1); S.keys[1] = 0; step(1); assert(!M.cursor_active);   // 沒有懸浮窗
    M.cursor_enabled = true; S.keys[0] = P.joy_up;
    S.x += 50; step(10); assert(M.touch[0].down && M.touch[1].down);
    S.keys[1] = 0x35; step(6);
    assert(M.cursor_active && downs() == 1 && M.touch[0].down && near(M.cursor_x, .5f) && near(M.cursor_y, .5f));
    S.keys[1] = 0; step(5); assert(M.cursor_active);                    // 放開切換鍵仍顯示
    S.x += 240; S.y -= 108; step(1);
    assert(near(M.cursor_x, .6f) && near(M.cursor_y, .4f));
    P.cursor_sens = 512; S.x += 120; S.y += 54; step(1);              // 2 倍靈敏度：一半的位移走一樣遠
    assert(near(M.cursor_x, .7f) && near(M.cursor_y, .5f));
    P.cursor_sens = 128; S.x -= 480; S.y -= 216; step(1);             // 0.5 倍
    assert(near(M.cursor_x, .6f) && near(M.cursor_y, .4f));
    P.cursor_sens = 0;
    S.buttons = 1; step(1);
    assert(downs() == 2 && M.touch[1].down && near(M.touch[1].x, .6f) && near(M.touch[1].y, .4f));
    S.x += 5000; S.y -= 5000; step(30);
    assert(M.touch[1].x > .998f && M.touch[1].y < .002f && downs() == 2);
    S.keys[1] = 0x35; step(1); S.keys[1] = 0; step(30);                  // 再按一下隱藏
    assert(!M.cursor_active && downs() == 1 && M.touch[0].down);
    S.buttons = 0; step(1); S.buttons = 1; step(1);
    assert(downs() == 2); // 重新按下才恢復原綁定
    S.keys[1] = 0x35; step(1); S.keys[1] = 0; step(10);
    assert(downs() == 1 && near(M.cursor_x, .5f) && near(M.cursor_y, .5f));   // 再次出現仍在中心
    S.buttons = 0; step(1); S.buttons = 1; step(1); S.buttons = 0; step(1);
    assert(M.touch[1].down); step(25); assert(!M.touch[1].down);
    S.buttons = 1; step(1); M.cursor_enabled = false; step(6);           // 懸浮窗關掉：游標消失
    assert(!M.cursor_active && downs() == 1);
    S.buttons = 0; S.x += 10; step(6); assert(M.touch[1].down);
    float cx = M.cursor_x, cy = M.cursor_y;
    M.cursor_enabled = true; step(6); assert(M.cursor_active && !M.touch[1].down);   // 懸浮窗短暫失聯後恢復：游標自己回來，留在原位
    assert(near(M.cursor_x, cx) && near(M.cursor_y, cy));
    { bool on = M.cursor_on; mapper_release(&M); M.cursor_on = on; }    // 鍵鼠連線短暫中斷（main.c 的做法）
    step(6); assert(M.cursor_active && near(M.cursor_x, cx) && near(M.cursor_y, cy));
    mapper_release(&M); assert(!M.cursor_active && !M.cursor_on && !downs());
    P.cursor_x = F(.2); P.cursor_y = F(.9); M.cursor_enabled = true; S.keys[1] = 0x35; step(1); S.keys[1] = 0; step(1);
    assert(M.cursor_active && near(M.cursor_x, .2f) && near(M.cursor_y, .9f));   // 出現位置可調
    P.cursor_x = P.cursor_y = F(.5); P.look_mode = LOOK_SINGLE;

    // 游標按住才顯示（cursor_hold）：按住出現、放開消失；每次按下都從設定的位置出現
    reset(); P.cursor_hold = true; M.cursor_enabled = true;
    S.keys[1] = 0x35; step(6); assert(M.cursor_active && near(M.cursor_x, .5f));
    S.x += 240; step(1); assert(near(M.cursor_x, .6f));
    S.buttons = 1; step(1); assert(M.touch[1].down && near(M.touch[1].x, .6f));   // 按住期間能點
    S.buttons = 0; step(30);
    S.keys[1] = 0; step(6); assert(!M.cursor_active && !M.cursor_on && !downs());
    S.keys[1] = 0x35; step(6); assert(M.cursor_active && near(M.cursor_x, .5f));  // 再按住：回到設定的位置
    S.keys[1] = 0; step(1); M.cursor_enabled = false; S.keys[1] = 0x35; step(3); assert(!M.cursor_active);   // 沒有懸浮窗不顯示
    M.cursor_enabled = true; step(3); assert(M.cursor_active);                    // 懸浮窗回來時還按著就顯示
    S.keys[1] = 0; step(3); assert(!M.cursor_active);
    P.cursor_hold = false;

    // 背包鍵：第一下點「打開」的位置，第二下點「關閉」的位置，輪流；按住按鍵也只點一下
    {
        profile_t B = P;
        B.nodes[B.node_count++] = (profile_node_t){NODE_BAG, 0x2B, F(.3), F(.3), F(.7), F(.2), 0, 0, 0, 0};
        const int bi = B.node_count - 1;
        profile_t keep = P; P = B; reset();
        #define AT(t, X, Y) (fabsf((t).x - (X)) < .006f && fabsf((t).y - (Y)) < .006f)
        for (int round = 0; round < 3; round++) {
            S.keys[0] = 0x2B; step(1); assert(downs() == 1 && AT(KEY, .3f, .3f));   // 打開
            step(200); assert(!downs());                                                     // 按住也只點一下
            S.keys[0] = 0; step(5);
            S.keys[0] = 0x2B; step(1); assert(downs() == 1 && AT(KEY, .7f, .2f));   // 關閉
            step(30); assert(!downs());
            S.keys[0] = 0; step(5);
        }
        S.keys[0] = 0x2B; step(1); S.keys[0] = 0; step(30);                                 // 打開後鍵鼠斷線
        assert(M.bag_open >> bi & 1);
        mapper_release(&M); S.keys[0] = 0x2B; step(1); assert(AT(KEY, .7f, .2f));   // 斷線後仍記得要關閉
        S.keys[0] = 0; step(30);
        // 打開背包同時叫出游標（從設定的位置出現），關閉時一起收起
        reset(); M.cursor_enabled = true;
        S.keys[0] = 0x2B; step(1); assert(AT(KEY, .3f, .3f)); step(5); assert(M.cursor_active && near(M.cursor_x, .5f) && near(M.cursor_y, .5f));
        S.keys[0] = 0; step(30);
        S.x += 240; step(1); assert(near(M.cursor_x, .6f));
        S.keys[0] = 0x2B; step(1); assert(AT(KEY, .7f, .2f)); step(5); assert(!M.cursor_active && !M.cursor_on);
        S.keys[0] = 0; step(30);
        S.keys[1] = 0x35; step(1); S.keys[1] = 0; step(5); assert(M.cursor_active);   // 單獨呼出游標不影響背包
        S.keys[0] = 0x2B; step(1); assert(AT(KEY, .3f, .3f)); step(5); assert(M.cursor_active);
        S.keys[0] = 0; step(30);
        S.keys[0] = 0x2B; step(1); step(5); assert(!M.cursor_active); S.keys[0] = 0; step(30);
        // 按住模式：按住打開背包並叫出游標，放開就關閉、游標收起
        P.nodes[bi].flags = NF_BAG_HOLD; reset(); M.cursor_enabled = true;
        for (int round = 0; round < 3; round++) {
            S.keys[0] = 0x2B; step(1); assert(downs() == 1 && AT(KEY, .3f, .3f)); step(5); assert(M.cursor_active);
            step(300); assert(M.cursor_active && (M.bag_open >> bi & 1) && !KEY.down);   // 按住期間不再點
            S.keys[0] = 0; step(1); assert(AT(KEY, .7f, .2f) && KEY.down); step(5); assert(!M.cursor_active);
            step(30); assert(!downs() && !(M.bag_open >> bi & 1));
        }
        S.keys[0] = 0x2B; step(3); S.keys[0] = 0; step(1);                   // 很快放開：等「開」點完才點「關」
        assert(AT(KEY, .3f, .3f));
        step(30); assert(!(M.bag_open >> bi & 1)); step(30); assert(!downs());
        P.nodes[bi].flags = 0;
        // 關背包時鼠標一直在動：等背包畫面收掉，視角手指才按下（否則落在背包上，遊戲不當視角，卡住）；
        // 之後全部放開一次再按，位移不丟。三種換手方式、有沒有懸浮窗、切換和按住都一樣
        for (int mode = LOOK_SINGLE; mode <= LOOK_STEADY; mode++) for (int k = 0; k < 4; k++) {
            P.look_mode = mode; P.nodes[bi].flags = k & 1 ? NF_BAG_HOLD : 0;
            reset(); M.cursor_enabled = k & 2;
            #define LOOKING (M.touch[1].down || (mode == LOOK_RELAY && M.touch[2].down))
            for (int i = 0; i < 100; i++) { S.x += 3; step(1); }
            assert(LOOKING);
            S.keys[0] = 0x2B; for (int i = 0; i < 60; i++) { S.x += 3; step(1); }
            if (!(k & 1)) { S.keys[0] = 0; step(60); S.keys[0] = 0x2B; } else S.keys[0] = 0;
            S.x += 3; step(1);                                              // 這一步點「關」
            int first = 0, up = 0, longest = 0;
            for (int i = 1; i <= 1000; i++) {
                S.x += 3; if (i == 40) S.keys[0] = 0;
                step(1);
                if (LOOKING) { if (!first) first = i; up = 0; }
                else if (first && i > 500 && ++up > longest) longest = up;
            }
            assert(first >= 170 && first <= 185);
            assert(longest >= 17 && longest <= 24);                         // 重按：放開略多於一幀
            for (int i = 0; i < 400; i++) { S.x += 3; step(1); assert(mode != LOOK_RELAY || LOOKING); }   // 只重按一次
            S.keys[0] = 0x2B; step(1); S.keys[0] = 0; step(30);              // 再打開：照樣立刻叫出游標
            if (k & 2) assert(k & 1 ? !M.cursor_active : M.cursor_active);
            #undef LOOKING
        }
        P.look_mode = keep.look_mode; P.nodes[bi].flags = 0;
        M.cursor_enabled = false;
        #undef AT
        P = keep;
    }

    // 游標支援自訂起點、cursor_seq 和靈敏度；左鍵以觸點沿游標拖動。
    reset(); M.cursor_enabled = true;
    P.cursor_x = F(.75); P.cursor_y = F(.35);
    uint32_t seq0 = M.cursor_seq;
    S.keys[1] = 0x35; step(1); S.keys[1] = 0; step(6);
    assert(M.cursor_active && M.cursor_seq == seq0 + 1 && near(M.cursor_x, .75f) && near(M.cursor_y, .35f));
    S.x += 7; S.y -= 3; step(1); assert(!downs());
    P.cursor_sens = 512; S.x += 120; S.y += 54; step(1);              // iOS 同樣支援 2 倍游標靈敏度（2400x1080 下各走 +10%）
    assert(near(M.cursor_x, .75f + 7.f / 2400 + .1f) && near(M.cursor_y, .35f - 3.f / 1080 + .1f));
    P.cursor_sens = 0;
    S.buttons = 1; step(1); assert(M.touch[1].down && downs() == 1 && !M.mouse_buttons);
    step(1000); assert(M.touch[1].down);
    S.buttons = 0; step(1); assert(!M.touch[1].down);
    S.keys[1] = 0x35; step(1); S.keys[1] = 0; S.buttons = 1; step(6);       // 收起游標：左鍵回到鍵位，不再送滑鼠
    assert(!M.cursor_active && M.mouse_buttons == 0);
    S.buttons = 0; step(2);
    S.keys[1] = 0x35; step(1); S.keys[1] = 0; step(6);                      // 再次呼出：回到自訂十字起點且 cursor_seq 遞增
    assert(M.cursor_active && M.cursor_seq == seq0 + 2 && near(M.cursor_x, .75f) && near(M.cursor_y, .35f));
    P.cursor_x = P.cursor_y = F(.5);
    reset();

    // 多功能鍵：短按 = 點擊；長按後鼠標拖動同一根手指（不超過半徑），視角暫停，放開時抬起
    P.nodes[5] = (profile_node_t){NODE_MENU, 0x15, F(.6), F(.5), F(.1), 512, 0, 0, 0, 0};   // 半徑 = 10% 螢幕高 = 108 px，靈敏度 2
    P.node_count = 6; reset();
    S.keys[0] = 0x15; step(1); assert(downs() == 1);
    int ms_slot = -1; for (int i = 2; i < MAPPER_SLOTS; i++) if (M.touch[i].down) ms_slot = i;
    touch_t c0 = M.touch[ms_slot];
    assert(hypotf((c0.x - .6f) * 2400, (c0.y - .5f) * 1080) <= 5.01f);
    step(40); S.keys[0] = 0; step(1); assert(downs() == 0);              // 短按：點一下
    S.keys[0] = 0x15; S.x += 30; step(1); step(100);
    for (int i = 2; i < MAPPER_SLOTS; i++) if (M.touch[i].down) ms_slot = i;
    assert(M.touch[1].down && !M.menu_active);                           // 按住前 200 ms 鼠標仍是視角
    step(120); assert(M.menu_active && !M.touch[1].down);
    c0 = M.touch[ms_slot];
    S.x += 20; S.y -= 10; step(1);
    assert(!M.touch[1].down && near((M.touch[ms_slot].x - c0.x) * 2400, 40) && near((M.touch[ms_slot].y - c0.y) * 1080, -20));
    S.x += 4000; step(1);
    float off = hypotf((M.touch[ms_slot].x - .6f - M.node[5].dx) * 2400, (M.touch[ms_slot].y - .5f - M.node[5].dy) * 1080);
    assert(fabsf(off - 108) < 1);                                        // 停在圓周上
    S.keys[0] = 0; step(1); assert(downs() == 0);
    step(2); assert(!M.menu_active);
    S.x += 30; step(10); assert(M.touch[1].down);                        // 放開後視角恢復
    for (unsigned custom = 0; custom < 2; custom++) {
        P.nodes[5].flags = custom ? NF_MENU_CUSTOM : NF_MENU_CENTER;
        P.nodes[5].menu_x = F(.25f); P.nodes[5].menu_y = F(.7f);
        const float x = custom ? .25f : .5f, y = custom ? .7f : .5f;
        reset();
        S.keys[0] = 0x15; step(1);
        const int slot = M.node[5].slot;
        assert(slot >= 0 && M.touch[slot].down);
        assert(hypotf((M.touch[slot].x - .6f) * 2400, (M.touch[slot].y - .5f) * 1080) <= 5.01f);
        step(199); assert(!M.menu_active);
        step(1); assert(M.menu_active && M.touch[slot].down);
        assert(near(M.touch[slot].x, x) && near(M.touch[slot].y, y));
        S.x += 4000; step(1);
        assert(fabsf((M.touch[slot].x - x) * 2400 - 108) < 1 && near(M.touch[slot].y, y));
        S.keys[0] = 0; step(1); assert(!M.menu_active && !M.touch[slot].down);
        S.keys[0] = 0x15; step(40);
        assert(!M.menu_active && near(M.touch[M.node[5].slot].x, .6f));
    }
    P.nodes[5].flags = NF_MENU_CURSOR | NF_MENU_CUSTOM;
    P.nodes[6] = (profile_node_t){NODE_HOLD, 0x09, F(.8), F(.5)}; // F 也有普通鍵位
    P.node_count = 7;
    for (int menu_cursor = 0; menu_cursor < 2; menu_cursor++) {
        reset(); M.cursor_enabled = true; M.cursor_double_code = 0x09;
        const uint8_t open = menu_cursor ? 0x15 : P.toggle_code;
        if (menu_cursor) {
            S.keys[0] = open; step(190); assert(!downs() && !M.cursor_active);
            S.keys[0] = 0; step(1); assert(downs() == 1 && near(KEY.x, .6f));
            step(25); assert(!downs());
        }
        S.keys[0] = open; step(menu_cursor ? 201 : 1);
        assert(M.cursor_active && !!M.menu_active == menu_cursor && !downs());
        assert(near(M.cursor_x, menu_cursor ? .25f : .5f));
        assert(near(M.cursor_y, menu_cursor ? .7f : .5f));
        S.x += 120; step(1);
        float from = M.cursor_x;
        S.buttons = 1; step(1); assert(M.touch[1].down && near(M.touch[1].x, from));
        S.x += 50; step(1000); assert(M.touch[1].down && M.touch[1].x > from);
        S.buttons = 0; step(1); assert(!downs());
        S.keys[1] = 0x09; step(1);
        touch_t first = M.touch[1]; assert(first.down && downs() == 1);
        S.x += 30; step(24); assert(M.touch[1].down && M.touch[1].x == first.x);
        step(1); assert(!downs());
        step(19); assert(!downs());
        step(1); assert(M.touch[1].down && downs() == 1 && M.touch[1].x == first.x && M.touch[1].y == first.y);
        step(25); assert(!downs());
        step(100); assert(!downs());  // 一直按住 F 不會連發
        S.keys[1] = 0; step(1);
        S.keys[1] = 0x09; step(1); assert(M.touch[1].down);
        S.keys[0] = 0; step(1);
        if (!menu_cursor) { S.keys[0] = open; step(1); S.keys[0] = 0; }
        step(70); assert(!M.cursor_active && !downs());
        S.keys[1] = 0; step(1); S.keys[1] = 0x09; step(1);
        assert(downs() == 1 && KEY.down && near(KEY.x, .8f));
    }
    P.node_count = 5; S.x = S.y = 0; reset();

    // 觸發方式（版本 3）：第 6 個按鍵 R，統計它的手指按下次數、最短按住和最短抬起時間
    P.nodes[5] = (profile_node_t){NODE_HOLD, 0x15, F(.6), F(.5), 0, 0, 0, 0, 0, 0};
    P.node_count = 6;
    {
        struct { uint8_t flags; uint16_t hold, rep; int press_ms, want_lo, want_hi; } cases[] = {
            {0, 0, 0, 300, 1, 1},
            {NF_TAP_RELEASE, 0, 0, 500, 1, 1},
            {NF_TAP_RELEASE | NF_HOLD_FIRST, 200, 0, 500, 1, 1},   // 鬆開才點為準
            {NF_HOLD_FIRST, 200, 0, 100, 0, 0},                    // 沒按滿就放開：不動作
            {NF_HOLD_FIRST, 200, 0, 500, 1, 1},
            {NF_TAP_PRESS, 0, 0, 500, 2, 2},
            {NF_TAP_PRESS, 0, 0, 10, 1, 1},
            {NF_TAP_PRESS, 0, 0, PROFILE_TAP_HOLD_DEFAULT - 1, 1, 1},
            {NF_TAP_PRESS, 0, 0, PROFILE_TAP_HOLD_DEFAULT, 2, 2},
            {NF_TAP_PRESS | NF_HOLD_FIRST, 320, 0, 319, 1, 1},
            {NF_TAP_PRESS | NF_HOLD_FIRST, 320, 0, 320, 2, 2},
            {NF_REPEAT, 0, 100, 1000, 10, 11},
            {NF_REPEAT, 0, 10, 1000, 22, 23},                      // 太快：最短 45 ms 一下
            {NF_REPEAT | NF_HOLD_FIRST, 300, 100, 1000, 7, 8},
        };
        for (unsigned c = 0; c < sizeof cases / sizeof cases[0]; c++) {
            P.nodes[5].flags = cases[c].flags; P.nodes[5].hold_ms = cases[c].hold; P.nodes[5].repeat_ms = cases[c].rep;
            reset();
            int edges = 0, first = -1, run = 0, min_down = 9999, min_up = 9999; bool was = false, ever = false;
            for (int t = 0; t < cases[c].press_ms + 300; t++) {
                S.keys[0] = t < cases[c].press_ms ? 0x15 : 0;
                step(1);
                int sl = M.node[5].slot; bool d = sl >= 0 && M.touch[sl].down;
                if (d != was) {
                    if (was) min_down = run < min_down ? run : min_down;
                    else if (ever) min_up = run < min_up ? run : min_up;
                    run = 0;
                }
                run++;
                if (d && !was) { edges++; ever = true; if (first < 0) first = t; }
                if (cases[c].flags & NF_TAP_RELEASE && t < cases[c].press_ms) assert(!d);   // 按住期間完全不動作
                if ((cases[c].flags & NF_TAP_PRESS) && t < cases[c].press_ms) assert(edges == 1);
                was = d;
            }
            assert(!was && downs() == 0);
            if (edges < cases[c].want_lo || edges > cases[c].want_hi) { printf("觸發方式 %u：按下 %d 次\n", c, edges); assert(0); }
            if (edges) assert(min_down >= 25);
            if (edges > 1) assert(min_up >= 20);
            if (cases[c].flags == NF_HOLD_FIRST && edges) assert(first == 200);
            if (cases[c].flags & NF_TAP_RELEASE) assert(first == cases[c].press_ms);
            if (cases[c].flags & NF_TAP_PRESS) assert(first == 0);
        }
        // 滾輪不套用觸發方式
        P.nodes[5] = (profile_node_t){NODE_HOLD, CODE_WHEEL_DOWN, F(.6), F(.5), 0, 0, NF_TAP_RELEASE, 0, 0, 0};
        reset(); S.wheel -= 1; step(1); assert(downs() == 1);
        step(40); assert(downs() == 0);
        // 落點半徑：可調，預設 5 px
        P.nodes[5] = (profile_node_t){NODE_HOLD, 0x15, F(.6), F(.5), 0, 0, 0, 30, 0, 0};
        float far = 0;
        for (int i = 0; i < 300; i++) {
            S.keys[0] = 0x15; step(1);
            int sl = M.node[5].slot; assert(sl >= 0);
            float d = hypotf((M.touch[sl].x - .6f) * 2400, (M.touch[sl].y - .5f) * 1080);
            assert(d <= 30.01f); far = fmaxf(far, d);
            S.keys[0] = 0; step(30);
        }
        assert(far > 20);
        P.node_count = 5;
    }

    // 輪盤隨機框：每次按下中心不同，整個輪盤留在框內；按住期間不漂移
    {
        P.joy_range_x = F(.05); P.joy_range_y = F(.4); P.joy_range_w = F(.3); P.joy_range_h = F(.55);
        float rx = .14f * 1080 / 2400, ry = .14f, sx = 0, sxx = 0;
        reset();
        for (int i = 0; i < 200; i++) {
            S.keys[0] = 0x1A; step(1);
            float cx = M.joy_cx, cy = M.joy_cy;
            assert(cx - rx >= .05f - 1e-4f && cx + rx <= .35f + 1e-4f && cy - ry >= .4f - 1e-4f && cy + ry <= .95f + 1e-4f);
            assert(near(M.touch[0].x, cx + M.joy_dx) && near(M.touch[0].y, cy + M.joy_dy));
            step(150); assert(M.joy_cx == cx && M.joy_cy == cy);
            sx += cx; sxx += cx * cx;
            S.keys[0] = 0; step(30); assert(!M.touch[0].down);
        }
        assert(sxx / 200 - (sx / 200) * (sx / 200) > 1e-4f);
        P.joy_range_w = F(.05); P.joy_range_h = F(.05);                   // 框比輪盤小：用框的中心
        S.keys[0] = 0x1A; step(1); assert(near(M.joy_cx, .075f) && near(M.joy_cy, .425f));
        S.keys[0] = 0; step(100);
        P.joy_range_w = 0; S.keys[0] = 0x1A; step(1); assert(M.joy_cx == F(.18) / 65535.0f);   // 關閉：固定位置
        S.keys[0] = 0; step(100);
        P.joy_range_x = P.joy_range_y = P.joy_range_h = 0;
    }

    // iOS 模式（slot_limit = 7）：同時按 6 個按鍵，最多只用到第 7 槽（索引 6），第 8 槽永遠不按下
    {
        profile_t keep = P;
        P.node_count = 6;
        for (int k = 0; k < 6; k++) P.nodes[k] = (profile_node_t){NODE_HOLD, 0x1E + k, F(.1f + k * .12f), F(.5), 0, 0, 0, 0, 0, 0};
        reset(); M.slot_limit = 7;
        for (int k = 0; k < 6; k++) S.keys[k] = 0x1E + k;
        step(5);
        assert(!M.touch[MAPPER_SLOTS - 1].down);
        int n = 0; for (int i = 0; i < 7; i++) n += M.touch[i].down;
        assert(n == 7 - 2 - (P.look_mode == LOOK_RELAY));      // 第 2 槽起（接力時第 3 槽起）到第 6 槽
        memset(S.keys, 0, sizeof S.keys); step(2);
        reset();                                                // 預設 8 槽：6 個按鍵都按得下去
        for (int k = 0; k < 6; k++) S.keys[k] = 0x1E + k;
        step(5);
        n = 0; for (int i = 0; i < MAPPER_SLOTS; i++) n += M.touch[i].down;
        assert(n == (P.look_mode == LOOK_RELAY ? 5 : 6));
        memset(S.keys, 0, sizeof S.keys); step(2);
        P = keep;
    }

    // 快速換鍵：放開 A 和按下 B 落在同一次鍵盤回報裡。B 要用另一根手指，否則手機看不到抬起，以為是同一根手指滑過去，B 沒反應
    {
        profile_t keep = P;
        for (int mode = LOOK_SINGLE; mode <= LOOK_STEADY; mode++) for (int limit = 6; limit <= MAPPER_SLOTS; limit += 2) {
            P.look_mode = mode; P.node_count = 12;
            for (int k = 0; k < 12; k++) P.nodes[k] = (profile_node_t){NODE_HOLD, 0x1E + k, F(.05f + k * .05f), F(.3f), 0, 0, 0, 0, 0, 0};
            const int first = 2 + (mode == LOOK_RELAY);
            reset(); M.slot_limit = limit;
            S.keys[0] = 0x1E; step(30);
            bool was[MAPPER_SLOTS]; for (int i = 0; i < MAPPER_SLOTS; i++) was[i] = M.touch[i].down;
            S.keys[0] = 0x1F; step(1);
            int n = 0;
            for (int i = first; i < MAPPER_SLOTS; i++) { assert(!(was[i] && M.touch[i].down)); n += M.touch[i].down; }
            assert(n == 1);                                       // 有空的手指就不延遲
            S.keys[0] = 0; step(60); assert(!downs());

            // 隨機連打：同一根手指放開到再按下至少 4 ms；還按著的鍵最後都按得到
            uint32_t up[MAPPER_SLOTS] = {0}; bool prev[MAPPER_SLOTS] = {0};
            for (int i = 0; i < MAPPER_SLOTS; i++) up[i] = now - 100;
            for (int r = 0; r < 20000; r++) {
                int cnt = rand() % (limit - first + 1), base = rand() % 6;
                for (int k = 0; k < 6; k++) S.keys[k] = k < cnt ? 0x1E + base + k : 0;
                for (int t = rand() % 40 + 30; t; t--) {
                    step(1);
                    for (int i = first; i < MAPPER_SLOTS; i++) {
                        if (M.touch[i].down && !prev[i]) assert(now - up[i] >= 4);
                        if (!M.touch[i].down && prev[i]) up[i] = now;
                        prev[i] = M.touch[i].down;
                    }
                }
                assert(downs() == cnt);
            }
            memset(S.keys, 0, sizeof S.keys); step(60);
        }
        P = keep;
    }

    // 錄過手勢時，奔跑中放開方向鍵 1 ms 又按回來：輪盤觸點不能變成無效數字（以前會跳到角落）
    {
        profile_t keep = P; hand_t h = {.n = 2, .n_push = 1, .n_turn = 1, .drift_r = .02f, .drift_ms = 200, .push_scale = 1, .turn_scale = 1};
        for (int i = 0; i < 2; i++) {
            h.s[i].type = i; h.s[i].ms = 100; h.s[i].dist = 1;
            for (int k = 0; k < HAND_POINTS; k++) h.s[i].along[k] = (k + 1) / (float)HAND_POINTS;
        }
        P.sprint_percent = 180;
        for (int t = 1; t < 400; t++) {                           // 奔跑推到底的任何一刻放開 1 ms 又按回來
            reset(); M.hand = &h; S.mods = 2; S.keys[0] = 0x1A; step(t);
            S.keys[0] = 0; step(1); S.keys[0] = 0x1A;
            for (int i = 0; i < 600; i++) { step(1); assert(isfinite(M.joy_px) && isfinite(M.joy_py)); }
            assert(M.touch[0].down && hypotf(M.joy_px, M.joy_py) > 1.5f);       // 仍推在奔跑鈕上
        }
        P = keep; reset();
    }

    // S3-A 重啟：不能產生跳動
    reset(); S.session = 9; S.x = 30000; step(3); assert(!M.touch[1].down);

    // 擬真 360° 移動輪盤（路徑 1+2：JOY_CRISP / JOY_NATURAL / JOY_DEEP + hand_t 融合）
    {
        profile_t keep = P;
        P.sprint_percent = 0; P.sprint_toggle = false;

        // 1. 三檔推桿偏角散佈遞增、平均不偏斜、半徑大跨度不重合（自然檔跨度 >0.35 R）且保底滿跑速，mapper_release 保留 joy_style
        float stds[4] = {0};
        for (uint8_t st = JOY_CRISP; st <= JOY_DEEP; st++) {
            float sum = 0, sum2 = 0, rmin = 9, rmax = 0;
            const int N = 160;
            for (int n = 0; n < N; n++) {
                reset(); M.joy_style = st; M.offset_seed = (uint32_t)(n * 104729u + st * 97u + 7u);
                mapper_release(&M); assert(M.joy_style == st);
                S.keys[0] = 0x1A; step(1);
                assert(M.touch[0].down && M.joy_px == 0 && M.joy_py == 0);
                step(220);
                float a = atan2f(M.joy_px, -M.joy_py);   // 相對正上方 (0, -1) 的偏角
                float rr = hypotf(M.joy_px, M.joy_py);
                sum += a; sum2 += a * a;
                if (rr < rmin) rmin = rr;
                if (rr > rmax) rmax = rr;
                S.keys[0] = 0; step(30); assert(!M.touch[0].down);
            }
            float mean = sum / N, var = fmaxf(0.f, sum2 / N - mean * mean);
            stds[st] = sqrtf(var);
            assert(fabsf(mean) < 0.065f && rmin >= 0.44f);
            if (st >= JOY_NATURAL) assert(rmax - rmin > 0.35f);
        }
        printf("擬真輪盤推桿偏角標準差：競技 %.2f°、自然 %.2f°、深度 %.2f°\n",
               stds[JOY_CRISP] * 57.2958f, stds[JOY_NATURAL] * 57.2958f, stds[JOY_DEEP] * 57.2958f);
        assert(stds[JOY_CRISP] > 0.020f && stds[JOY_NATURAL] > stds[JOY_CRISP] * 1.35f && stds[JOY_DEEP] > stds[JOY_NATURAL] * 1.20f);

        // 2. 開啟奔跑下 WASD 連續多圈旋轉：徹底打破同心圓重合（半徑跨度 >0.55 R，橫跨圈內與圈外）且全程四階平滑無尖角折返
        {
            static const uint8_t cseq[8][2] = {
                {0x1A, 0}, {0x1A, 0x07}, {0x07, 0}, {0x16, 0x07},
                {0x16, 0}, {0x16, 0x04}, {0x04, 0}, {0x1A, 0x04}
            };
            P.sprint_percent = 175;
            reset(); M.joy_style = JOY_NATURAL; M.offset_seed = 424242u;
            S.mods = 2; S.keys[0] = 0x1A; S.keys[1] = 0; step(180);
            float c_rmin = 9, c_rmax = 0, pvx = M.joy_vx, pvy = M.joy_vy;
            for (int k = 1; k <= 32; k++) {
                S.keys[0] = cseq[k % 8][0]; S.keys[1] = cseq[k % 8][1];
                for (int t = 0; t < 64; t++) {
                    step(1);
                    float rr = hypotf(M.joy_px, M.joy_py);
                    if (k >= 2) { c_rmin = fminf(c_rmin, rr); c_rmax = fmaxf(c_rmax, rr); }
                    // 驗證無單步速度瞬跳尖角（加速度受四階錨點約束）
                    assert(hypotf(M.joy_vx - pvx, M.joy_vy - pvy) < 0.025f);
                    pvx = M.joy_vx; pvy = M.joy_vy;
                }
            }
            assert(c_rmin < 0.88f && c_rmax > 1.18f && (c_rmax - c_rmin) > 0.55f);
            S.keys[0] = S.keys[1] = 0; S.mods = 0; step(120);
            P.sprint_percent = 0;
        }

        // 2b. 按住單一方向穩態：既有指腹活體微顫（不死點），又自動收斂在 <10px 內（遠低於 Android 24px 三指手勢閾值），且推出峰值速度溫和擬真
        for (int st = JOY_CRISP; st <= JOY_DEEP; st++) {
            reset(); M.joy_style = (uint8_t)st; M.offset_seed = 86420u + (uint32_t)st * 977u;
            S.keys[0] = 0x1A;
            float peak_push_v = 0.f;
            touch_t prev = M.touch[0];
            for (int i = 0; i < 260; i++) {
                step(1);
                if (prev.down && M.touch[0].down) {
                    float v = hypotf((M.touch[0].x - prev.x) * P.screen_w, (M.touch[0].y - prev.y) * P.screen_h);
                    peak_push_v = fmaxf(peak_push_v, v);
                }
                prev = M.touch[0];
            }
            assert(peak_push_v < 3.2f);   // < 3200 px/s，杜絕 6600 px/s 超音速快甩誤觸系統手勢
            float ax0 = M.touch[0].x * P.screen_w, ay0 = M.touch[0].y * P.screen_h;
            float xmin_px = ax0, xmax_px = ax0, ymin_px = ay0, ymax_px = ay0, max_disp = 0.f;
            for (int i = 0; i < 2400; i++) {
                step(1);
                float cx = M.touch[0].x * P.screen_w, cy = M.touch[0].y * P.screen_h;
                xmin_px = fminf(xmin_px, cx); xmax_px = fmaxf(xmax_px, cx);
                ymin_px = fminf(ymin_px, cy); ymax_px = fmaxf(ymax_px, cy);
                max_disp = fmaxf(max_disp, hypotf(cx - ax0, cy - ay0));
            }
            float span_px = hypotf(xmax_px - xmin_px, ymax_px - ymin_px);
            assert(span_px > 2.5f && max_disp < 10.5f);
            S.keys[0] = 0; step(30);
        }

        // 3. 點按微偏（按住 W 時短點 D 22ms）：走出中間角度並平順回正，全程不斷觸
        reset(); M.joy_style = JOY_NATURAL; M.offset_seed = 98765u;
        S.keys[0] = 0x1A; step(220);
        float base_a = atan2f(M.joy_px, -M.joy_py), peak_a = base_a;
        S.keys[1] = 0x07;
        for (int i = 0; i < 22; i++) { step(1); assert(M.touch[0].down); peak_a = fmaxf(peak_a, atan2f(M.joy_px, -M.joy_py)); }
        S.keys[1] = 0;
        for (int i = 0; i < 180; i++) { step(1); assert(M.touch[0].down); peak_a = fmaxf(peak_a, atan2f(M.joy_px, -M.joy_py)); }
        float infl = peak_a - base_a, end_a = atan2f(M.joy_px, -M.joy_py);
        assert(infl > 0.12f && infl < 0.85f && fabsf(end_a - base_a) < 0.35f);
        S.keys[0] = 0; step(30);

        // 4. 反向急停（A -> D）：走出圓潤 U 型髮夾彎與大弧線（|py| > 0.12 R，絕不走死板直線或尖角折返），且快速跨過中心反轉
        reset(); M.joy_style = JOY_NATURAL; M.offset_seed = 13579u;
        S.keys[0] = 0x04; step(220); assert(M.joy_px < -0.50f);
        S.keys[0] = 0x07;
        float cross_max_y = 0; int cross0_ms = -1, reach_ms = -1;
        for (int i = 1; i <= 95; i++) {
            step(1);
            cross_max_y = fmaxf(cross_max_y, fabsf(M.joy_py));
            if (cross0_ms < 0 && M.joy_px >= 0.f) cross0_ms = i;
            if (reach_ms < 0 && M.joy_px > 0.55f) reach_ms = i;
        }
        assert(cross_max_y > 0.12f && cross0_ms > 0 && cross0_ms <= 45 && reach_ms > 0 && reach_ms <= 75);
        S.keys[0] = 0; step(30);

        // 5. 起步雙鍵先後按下（W 後 5ms 緊接 D）：無位置跳變且快速跨過死區
        reset(); M.joy_style = JOY_NATURAL; M.offset_seed = 24680u;
        S.keys[0] = 0x1A; step(5);
        float px0 = M.joy_px, py0 = M.joy_py;
        S.keys[1] = 0x07;
        int chord_ms = 5; float max_hop = 0;
        while (chord_ms < 160 && hypotf(M.joy_px, M.joy_py) < 0.60f) {
            step(1); chord_ms++;
            max_hop = fmaxf(max_hop, hypotf(M.joy_px - px0, M.joy_py - py0));
            px0 = M.joy_px; py0 = M.joy_py;
        }
        assert(max_hop < 0.08f && chord_ms >= 14 && chord_ms <= 75);
        S.keys[0] = S.keys[1] = 0; step(30);

        // 6. 左下拇指支點生理解剖傾向：右上伸展（W+D）平均半徑 > 左下屈曲（S+A）平均半徑
        float r_ext = 0, r_flex = 0;
        for (int n = 0; n < 240; n++) {
            reset(); M.joy_style = JOY_NATURAL; M.offset_seed = (uint32_t)(n * 65537u + 11u);
            S.keys[0] = 0x1A; S.keys[1] = 0x07; step(240); r_ext += hypotf(M.joy_px, M.joy_py);
            S.keys[0] = S.keys[1] = 0; step(30);
            reset(); M.joy_style = JOY_NATURAL; M.offset_seed = (uint32_t)(n * 65537u + 11u);
            S.keys[0] = 0x16; S.keys[1] = 0x04; step(240); r_flex += hypotf(M.joy_px, M.joy_py);
            S.keys[0] = S.keys[1] = 0; step(30);
        }
        assert(r_ext / 240.f > r_flex / 240.f + 0.03f);

        // 7. 右手滑鼠水平轉視角微耦合（游標模式下自動關閉）
        reset(); M.joy_style = JOY_NATURAL; M.offset_seed = 7777u;
        S.keys[0] = 0x1A; step(220);
        for (int i = 0; i < 120; i++) { S.x += 12; step(1); }
        float ang_right = atan2f(M.joy_px, -M.joy_py);
        reset(); M.joy_style = JOY_NATURAL; M.offset_seed = 7777u;
        S.keys[0] = 0x1A; step(220);
        for (int i = 0; i < 120; i++) { S.x -= 12; step(1); }
        float ang_left = atan2f(M.joy_px, -M.joy_py);
        assert(ang_right - ang_left > 0.10f);
        reset(); M.joy_style = JOY_NATURAL; M.cursor_enabled = true; M.offset_seed = 7777u;
        S.keys[1] = P.toggle_code; step(2); S.keys[1] = 0; step(2); assert(M.cursor_active);
        S.keys[0] = 0x1A; step(220);
        for (int i = 0; i < 120; i++) { S.x += 12; step(1); }
        float ang_cur = atan2f(M.joy_px, -M.joy_py);
        assert(ang_right - ang_cur > 0.04f);

        // 8. 鬆手內收拖尾（14ms）、拖尾中途換鍵不斷觸，以及奔跑回中心停頓保護
        reset(); M.joy_style = JOY_NATURAL; M.offset_seed = 31415u;
        S.keys[0] = 0x1A; step(220);
        float r_hold = hypotf(M.joy_px, M.joy_py);
        S.keys[0] = 0;
        for (int i = 1; i < 14; i++) { step(1); assert(M.touch[0].down); }
        float r_tail = hypotf(M.joy_px, M.joy_py);
        step(1); assert(!M.touch[0].down && r_tail < r_hold * 0.72f);

        S.keys[0] = 0x1A; step(220);
        S.keys[0] = 0; step(5); assert(M.touch[0].down);
        S.keys[0] = 0x07;
        for (int i = 0; i < 120; i++) { step(1); assert(M.touch[0].down); }
        assert(M.joy_px > 0.52f);
        S.keys[0] = 0; step(30); assert(!M.touch[0].down);

        P.sprint_percent = 240;
        reset(); M.joy_style = JOY_NATURAL; S.mods = 2; S.keys[0] = 0x1A; step(240);
        assert(M.joy_py < -2.2f);
        S.keys[0] = 0; S.mods = 0;
        int sp_ms = 0, sp_settled = 0;
        while (step(1), M.touch[0].down) {
            sp_settled = (M.joy_px == 0 && M.joy_py == 0) ? sp_settled + 1 : 0;
            assert(++sp_ms < 100);
        }
        assert(sp_settled >= 18);
        P.sprint_percent = 0;

        // 9. 路徑 2：融合真人手勢模型（1.28 R 圈外行程 + 轉向保持圈外 + drift_r=0 零抖動 + 隨機壓力測試）
        hand_t hm = {.n = 2, .n_push = 1, .n_turn = 1, .drift_r = 0.02f, .drift_ms = 220, .push_scale = 1.f, .turn_scale = 1.f};
        for (int i = 0; i < 2; i++) {
            hm.s[i].type = i; hm.s[i].ms = 110; hm.s[i].dist = 1.28f;
            for (int k = 0; k < HAND_POINTS; k++) {
                float u = (k + 1) / (float)HAND_POINTS;
                hm.s[i].along[k] = u * u * (3.f - 2.f * u);
                hm.s[i].side[k] = 0.08f * sinf(3.14159f * u);
            }
        }
        reset(); M.joy_style = JOY_NATURAL; M.hand = &hm; M.offset_seed = 55555u;
        S.keys[0] = 0x1A; step(260);
        assert(hypotf(M.joy_px, M.joy_py) > 1.18f && hypotf(M.joy_px, M.joy_py) < 1.42f);
        S.keys[0] = 0x07; step(160);
        assert(M.joy_px > 1.15f && hypotf(M.joy_px, M.joy_py) > 1.18f);
        hm.drift_r = 0.f;
        reset(); M.joy_style = JOY_NATURAL; M.hand = &hm; M.offset_seed = 55555u;
        S.keys[0] = 0x1A; step(320);
        float fx = M.joy_px, fy = M.joy_py;
        step(400); assert(hypotf(M.joy_px - fx, M.joy_py - fy) < 1e-3f);

        // 10. 開放自訂擬真參數（joy_tune_custom）：低游走／低偏角顯著收斂，高游走／高偏角跨度顯著放大，且 mapper_release 保留自訂值
        {
            float span_lo = 0, span_hi = 0;
            for (int mode = 0; mode < 2; mode++) {
                float rmin = 9, rmax = 0, amin = 9, amax = -9;
                for (int n = 0; n < 80; n++) {
                    reset(); M.joy_style = JOY_NATURAL; M.joy_tune_custom = true;
                    M.joy_tune = mode ? (joy_tune_t){.roam_pct = 96, .angle_deg = 22, .arc_pct = 88, .speed_pct = 48, .sprint_jitter = 0, .hold_ms = 0}
                                      : (joy_tune_t){.roam_pct = 5,  .angle_deg = 2,  .arc_pct = 15, .speed_pct = 90, .sprint_jitter = 0, .hold_ms = 0};
                    M.offset_seed = (uint32_t)(n * 7919u + 19u);
                    mapper_release(&M); assert(M.joy_tune_custom && M.joy_tune.roam_pct == (mode ? 96 : 5));
                    S.keys[0] = 0x1A; step(200);
                    float rr = hypotf(M.joy_px, M.joy_py), aa = atan2f(M.joy_px, -M.joy_py);
                    rmin = fminf(rmin, rr); rmax = fmaxf(rmax, rr);
                    amin = fminf(amin, aa); amax = fmaxf(amax, aa);
                }
                if (!mode) { span_lo = rmax - rmin; assert(span_lo < 0.14f && (amax - amin) * 57.2958f < 7.5f); }
                else { span_hi = rmax - rmin; assert(span_hi > 0.60f && (amax - amin) * 57.2958f > 22.f); }
            }
            assert(span_hi > span_lo * 5.f);
        }

        // 11. 斜向奔跑角度「單次持續變化」（按住 Shift+W+D 不放連續 2600ms：角度在 ±sprint_jitter 內持續平滑往復，絕非定死單一角度）
        {
            P.sprint_percent = 200; P.sprint_angle = 45;
            // a) 自然模式 sprint_jitter = 15°：單次長按內跨度 >16°、多次平滑折返、無單步跳變且不超出安全扇區
            reset(); M.joy_style = JOY_NATURAL; M.joy_tune_custom = true;
            M.joy_tune = joy_preset_tune(JOY_NATURAL); M.joy_tune.sprint_jitter = 15;
            M.offset_seed = 20261219u;
            S.mods = 2; S.keys[0] = 0x1A; S.keys[1] = 0x07;
            step(160);
            float amin = 999, amax = -999, prev_a = atan2f(M.joy_px, -M.joy_py) * 57.2958f, anchor_a = prev_a;
            int dir_flips = 0, cur_dir = 0;
            for (int i = 0; i < 2600; i++) {
                step(1);
                assert(M.touch[0].down && hypotf(M.joy_px, M.joy_py) > 1.75f);
                float deg = atan2f(M.joy_px, -M.joy_py) * 57.2958f;
                assert(fabsf(deg - prev_a) < 0.75f && deg >= 25.f && deg <= 65.f);
                amin = fminf(amin, deg); amax = fmaxf(amax, deg);
                if (deg - anchor_a > 3.5f) { if (cur_dir < 0) dir_flips++; cur_dir = 1; anchor_a = deg; }
                else if (anchor_a - deg > 3.5f) { if (cur_dir > 0) dir_flips++; cur_dir = -1; anchor_a = deg; }
                prev_a = deg;
            }
            printf("斜向奔跑單次持續游走（45°±15°）：實測範圍 %.1f°..%.1f°（跨度 %.1f°，平滑往復折返 %d 次）\n",
                   amin, amax, amax - amin, dir_flips);
            assert((amax - amin) > 16.f && dir_flips >= 2);

            // b) 自然模式 sprint_jitter = 0°：關閉斜向游走時穩守 45° 附近
            reset(); M.joy_style = JOY_NATURAL; M.joy_tune_custom = true;
            M.joy_tune = joy_preset_tune(JOY_NATURAL); M.joy_tune.sprint_jitter = 0;
            M.offset_seed = 20261219u;
            S.mods = 2; S.keys[0] = 0x1A; S.keys[1] = 0x07;
            step(180);
            float zmin = 999, zmax = -999;
            for (int i = 0; i < 1600; i++) {
                step(1);
                float deg = atan2f(M.joy_px, -M.joy_py) * 57.2958f;
                zmin = fminf(zmin, deg); zmax = fmaxf(zmax, deg);
            }
            assert(zmin > 41.5f && zmax < 48.5f && (zmax - zmin) < 5.5f);

            // c) 經典模式同樣支援斜向奔跑單次持續游走
            reset(); M.joy_style = JOY_CLASSIC; M.joy_tune_custom = true;
            M.joy_tune = joy_preset_tune(JOY_CLASSIC); M.joy_tune.sprint_jitter = 14;
            M.offset_seed = 1234567u;
            S.mods = 2; S.keys[0] = 0x1A; S.keys[1] = 0x07;
            step(180);
            float cmin = 999, cmax = -999;
            for (int i = 0; i < 2400; i++) {
                step(1);
                float dx = (M.touch[0].x - M.joy_cx - M.joy_dx) * P.screen_w;
                float dy = (M.touch[0].y - M.joy_cy - M.joy_dy) * P.screen_h;
                float deg = atan2f(dx, -dy) * 57.2958f;
                assert(deg >= 28.f && deg <= 62.f);
                cmin = fminf(cmin, deg); cmax = fmaxf(cmax, deg);
            }
            assert((cmax - cmin) > 15.f);
            S.keys[0] = S.keys[1] = 0; S.mods = 0; step(120);
            P.sprint_percent = 0;
        }

        // 12. 輪盤延遲抬手開關（hold_ms）：放開按鍵立即滑回中心死區停步但維持按住，延遲期內再按鍵直接滑過去不抬手，逾時才抬手
        for (int classic = 0; classic < 2; classic++) {
            reset();
            M.joy_style = classic ? JOY_CLASSIC : JOY_NATURAL;
            M.joy_tune_custom = true;
            M.joy_tune = joy_preset_tune(M.joy_style);
            M.joy_tune.hold_ms = 320;
            M.offset_seed = 97531u;

            // 按 W 推出 -> 放開 W：45ms 內必須回到死區 (<0.12 R) 讓角色立即停步且不反方向過衝，300ms 內全程不抬手
            S.keys[0] = 0x1A; step(200);
            assert(M.touch[0].down && M.joy_py < -0.50f);
            S.keys[0] = 0;
            for (int i = 1; i <= 180; i++) {
                step(1);
                assert(M.touch[0].down);
                assert(M.joy_py <= 0.05f);   // 絕不反向過衝走出後退步
                if (i >= 48) assert(hypotf(M.joy_px, M.joy_py) < 0.10f);
            }
            // 在延遲期 180ms 時按下 D：全程 touch[0].down 維持 true 直接滑過去，無任何抬起再按下
            S.keys[0] = 0x07;
            for (int i = 0; i < 140; i++) { step(1); assert(M.touch[0].down); }
            assert(M.joy_px > 0.55f);

            // 極短換鍵空檔（D 放開 12ms 立刻按 W）：全程不抬手且直接圓弧滑向 W
            S.keys[0] = 0;
            float quick_min_r = 9;
            for (int i = 0; i < 12; i++) { step(1); assert(M.touch[0].down); quick_min_r = fminf(quick_min_r, hypotf(M.joy_px, M.joy_py)); }
            if (!classic) assert(quick_min_r > 0.35f);
            S.keys[0] = 0x1A;
            for (int i = 0; i < 140; i++) { step(1); assert(M.touch[0].down); }
            assert(M.joy_py < -0.50f);

            // 完全放開超過 320ms：準時抬起手指
            S.keys[0] = 0;
            for (int i = 1; i < 318; i++) { step(1); assert(M.touch[0].down); }
            step(10);
            assert(!M.touch[0].down);
        }

        // 13. 多種不規則滑動曲線算法（生理弧／雙控點貝塞爾／S 擺線／渦旋弧／混合）與不規則度可調
        {
            // a) 雙控點貝塞爾：非對稱弧頂（既有前段拱起 <0.45，也有後段收鉤 >0.55）且偏離直線
            bool has_front = false, has_back = false;
            float side_low_arc = 0, side_high_arc = 0;
            for (int mode = 0; mode < 2; mode++) {
                for (int n = 0; n < 40; n++) {
                    reset(); M.joy_style = JOY_NATURAL; M.joy_tune_custom = true;
                    M.joy_tune = (joy_tune_t){.roam_pct = 20, .angle_deg = 0, .arc_pct = mode ? 92 : 12,
                                              .speed_pct = 60, .curve_algo = CURVE_BEZIER, .speed_var = 0};
                    M.offset_seed = (uint32_t)(n * 12289u + 31u);
                    S.keys[0] = 0x1A; step(1);
                    float peak_s = 0, peak_along = 0.5f;
                    for (int t = 0; t < 110; t++) {
                        step(1);
                        float along = -M.joy_py, side = fabsf(M.joy_px);
                        if (along > 0.10f && along < 0.90f && side > peak_s) { peak_s = side; peak_along = along; }
                    }
                    if (mode) {
                        side_high_arc += peak_s;
                        if (peak_along < 0.46f) has_front = true;
                        if (peak_along > 0.56f) has_back = true;
                    } else {
                        side_low_arc += peak_s;
                    }
                }
            }
            assert(has_front && has_back && side_high_arc > side_low_arc * 2.8f);

            // b) 不規則 S 擺線（CURVE_SWAVE）：單次滑動途中橫跨弦線兩側走出真實 S 型雙向反曲（正負側偏均顯著）
            int swave_inflects = 0;
            for (int n = 0; n < 30; n++) {
                reset(); M.joy_style = JOY_NATURAL; M.joy_tune_custom = true;
                M.joy_tune = (joy_tune_t){.roam_pct = 0, .angle_deg = 0, .arc_pct = 90,
                                          .speed_pct = 50, .curve_algo = CURVE_SWAVE, .speed_var = 0};
                M.offset_seed = (uint32_t)(n * 15485863u + 7u);
                S.keys[0] = 0x04; step(180);   // 先推到左邊 A (-1, 0)
                float y0 = M.joy_py;
                S.keys[0] = 0x07;               // 滑到右邊 D (+1, 0)
                float smin = 9, smax = -9;
                for (int t = 0; t < 120; t++) {
                    step(1);
                    float u_lin = fminf(1.f, fmaxf(0.f, (M.joy_px + 1.f) * 0.5f));
                    float dy = M.joy_py - y0 * (1.f - u_lin);
                    smin = fminf(smin, dy); smax = fmaxf(smax, dy);
                }
                if (smax > 0.035f && smin < -0.035f) swave_inflects++;
            }
            assert(swave_inflects >= 12);

            // c) 渦旋迴旋弧（CURVE_SPIRAL）與混合隨機（CURVE_MIX）及滑動按鍵（NODE_SWIPE）曲線化
            reset(); M.joy_style = JOY_NATURAL; M.joy_tune_custom = true;
            M.joy_tune = (joy_tune_t){.roam_pct = 40, .angle_deg = 5, .arc_pct = 85,
                                      .speed_pct = 58, .curve_algo = CURVE_SPIRAL, .speed_var = 75};
            M.offset_seed = 654321u;
            S.keys[0] = 0x14; step(1);          // NODE_SWIPE: (0.5, 0.5) -> (0.6, 0.7)
            int sw_slot = M.node[3].slot; assert(sw_slot >= 2);
            float sx0 = M.touch[sw_slot].x, sy0 = M.touch[sw_slot].y, sw_dev = 0;
            for (int t = 1; t < 118; t++) {
                step(1);
                // 偏離 (0.5,0.5)->(0.6,0.7) 直線的法向距離
                float dx = M.touch[sw_slot].x - sx0, dy = M.touch[sw_slot].y - sy0;
                float cross = fabsf(dx * 0.2f - dy * 0.1f) / hypotf(0.1f, 0.2f);
                sw_dev = fmaxf(sw_dev, cross);
            }
            step(10);
            assert(sw_dev > 0.006f && near(M.touch[sw_slot].x, 0.6f + M.node[3].dx));
            step(20); S.keys[0] = 0; step(5);
        }

        // 14. 滑動過程中的速度隨機變化（speed_var）：拒絕固定等速滑動，單次滑動中途具忽快忽慢波動且不同次滑動耗時隨機分散
        {
            int t_min = 999, t_max = 0, variable_strokes = 0;
            for (int n = 0; n < 45; n++) {
                reset(); M.joy_style = JOY_NATURAL; M.joy_tune_custom = true;
                M.joy_tune = (joy_tune_t){.roam_pct = 30, .angle_deg = 5, .arc_pct = 70,
                                          .speed_pct = 55, .curve_algo = CURVE_BEZIER, .speed_var = 90};
                M.offset_seed = (uint32_t)(n * 99991u + 13u);
                S.keys[0] = 0x04; step(180);    // 從左 (-1, 0) 滑向右 (+1, 0)，行程約 2R
                S.keys[0] = 0x07;
                float px_prev = M.joy_px, py_prev = M.joy_py;
                float mid_vmin = 9, mid_vmax = 0;
                int reach_t = -1;
                for (int t = 1; t <= 130; t++) {
                    step(1);
                    float v = hypotf(M.joy_px - px_prev, M.joy_py - py_prev);
                    px_prev = M.joy_px; py_prev = M.joy_py;
                    if (M.joy_px > -0.65f && M.joy_px < 0.65f) {
                        mid_vmin = fminf(mid_vmin, v);
                        mid_vmax = fmaxf(mid_vmax, v);
                    }
                    if (reach_t < 0 && M.joy_px > 0.65f) reach_t = t;
                }
                assert(reach_t > 0);
                if (reach_t < t_min) t_min = reach_t;
                if (reach_t > t_max) t_max = reach_t;
                if (mid_vmin > 0.f && mid_vmax / mid_vmin > 1.55f) variable_strokes++;
            }
            printf("動態變速滑動：A->D 抵達耗時分散 %d..%d ms，中段顯著忽快忽慢筆數 %d/45\n", t_min, t_max, variable_strokes);
            assert((t_max - t_min) >= 12 && variable_strokes >= 28);
        }

        // 15. 回歸測試：極端 iPad 4:3／16:9 大輪盤＋開啟切換奔跑＋深度隨機下，絕不貼死螢幕邊緣手勢區、絕不越界衝入右半屏視角框
        {
            profile_t ipad = P;
            ipad.screen_w = 2388; ipad.screen_h = 1668;
            ipad.joy_x = F(.19); ipad.joy_y = F(.78); ipad.joy_r = F(.20);
            ipad.look_x = F(.48); ipad.look_w = F(.34);
            ipad.sprint_percent = 280; ipad.sprint_toggle = true;
            mapper_init(&M);
            M.joy_style = JOY_DEEP;
            M.sprint_latched = true;
            M.offset_seed = 0x20261219u;
            memset(&S, 0, sizeof S);
            static const uint8_t dirs8[][2] = {
                {0x1A, 0}, {0x1A, 0x07}, {0x07, 0}, {0x16, 0x07},
                {0x16, 0}, {0x16, 0x04}, {0x04, 0}, {0x1A, 0x04},
                {0x1A, 0}, {0x16, 0}, {0x04, 0}, {0x07, 0},
            };
            for (int t = 0; t < 8000; t++) {
                int idx = (t / 110) % 12;
                S.keys[0] = dirs8[idx][0];
                S.keys[1] = dirs8[idx][1];
                if (t % 4 == 0) S.x += 10;
                mapper_step(&M, &ipad, &S, ++now);
                if (M.touch[0].down) {
                    assert(M.touch[0].x >= 0.025f && M.touch[0].x <= 0.450f);
                    assert(M.touch[0].y >= 0.025f && M.touch[0].y <= 0.966f);
                }
            }
        }

        // 16. 群友實戰回歸：三鍵齊按（W + 左鍵 + 空白鍵）與兩鍵加移動滑鼠（W + 空白鍵 + 滑鼠視角）在競技／自然／深度三檔下
        //     均進入與經典模式同級的三指防手勢護欄（穩態位移 <7px、滑鼠不連動拉扯輪盤指、放開方向鍵 0ms 立即抬起、斜跑游走自動凍結無跳變）
        for (int st = JOY_CRISP; st <= JOY_DEEP; st++) {
            // a) 三鍵同時拍下：全程 3 指在場，推出速度溫和、穩態偏移 <7px，放開 W 當拍 0ms 立即抬指
            reset(); M.joy_style = (uint8_t)st; M.offset_seed = 202612190u + (uint32_t)st;
            S.keys[0] = 0x1A; S.keys[1] = 0x2C; S.buttons = 1;
            float peak_v = 0.f;
            touch_t prev = M.touch[0];
            for (int t = 0; t < 240; t++) {
                step(1);
                assert(downs() == 3 && M.touch[0].down);
                if (prev.down) {
                    float v = hypotf((M.touch[0].x - prev.x) * P.screen_w, (M.touch[0].y - prev.y) * P.screen_h);
                    peak_v = fmaxf(peak_v, v);
                }
                prev = M.touch[0];
            }
            assert(peak_v < 2.8f);
            float x0 = M.touch[0].x * P.screen_w, y0 = M.touch[0].y * P.screen_h, disp3 = 0.f;
            for (int t = 0; t < 1500; t++) {
                step(1);
                assert(downs() == 3);
                disp3 = fmaxf(disp3, hypotf(M.touch[0].x * P.screen_w - x0, M.touch[0].y * P.screen_h - y0));
            }
            assert(disp3 < 7.0f);
            S.keys[0] = 0; step(1);
            assert(!M.touch[0].down && downs() == 2);
            S.keys[1] = 0; S.buttons = 0; step(30);

            // b) 兩鍵按住（W + 空白鍵）再移動滑鼠湊成 3 指（覆蓋單指換手與雙指接力）：滑鼠大幅甩動絕不拉扯 touch[0]，且不產生瞬間跳變
            for (int lm = 0; lm < 2; lm++) {
                uint8_t old_lm = P.look_mode;
                P.look_mode = lm ? LOOK_RELAY : 0;
                reset(); M.joy_style = (uint8_t)st; M.offset_seed = 909090u + (uint32_t)st;
                S.keys[0] = 0x1A; S.keys[1] = 0x2C; step(260);
                assert(downs() == 2);
                float mx0 = M.touch[0].x * P.screen_w, my0 = M.touch[0].y * P.screen_h, mdisp = 0.f;
                for (int t = 0; t < 600; t++) {
                    S.x += (t < 300) ? 16 : -16;
                    step(1);
                    assert(M.touch[0].down && (!lm || downs() >= 3));
                    mdisp = fmaxf(mdisp, hypotf(M.touch[0].x * P.screen_w - mx0, M.touch[0].y * P.screen_h - my0));
                }
                assert(mdisp < 7.0f);
                S.keys[0] = S.keys[1] = 0; step(350);
                P.look_mode = old_lm;
            }

            // c) 斜向奔跑游走中（Shift+W+D）新按第 2、3 指（空白鍵＋滑鼠）：不跳變且立即凍結斜跑大擺幅
            P.sprint_percent = 200; P.sprint_angle = 45;
            reset(); M.joy_style = (uint8_t)st; M.joy_tune_custom = true;
            M.joy_tune = joy_preset_tune((uint8_t)st); M.joy_tune.sprint_jitter = 15;
            M.offset_seed = 717171u + (uint32_t)st;
            S.mods = 2; S.keys[0] = 0x1A; S.keys[1] = 0x07; step(320);
            float sx0 = M.touch[0].x * P.screen_w, sy0 = M.touch[0].y * P.screen_h;
            S.keys[2] = 0x2C; S.buttons = 1;
            float sdisp = 0.f, px = sx0, py = sy0;
            for (int t = 0; t < 900; t++) {
                S.x += (t & 1) ? 8 : -8;
                step(1);
                float cx = M.touch[0].x * P.screen_w, cy = M.touch[0].y * P.screen_h;
                assert(hypotf(cx - px, cy - py) < 2.2f);
                if (t == 80) { sx0 = cx; sy0 = cy; }
                if (t > 80) sdisp = fmaxf(sdisp, hypotf(cx - sx0, cy - sy0));
                px = cx; py = cy;
            }
            assert(sdisp < 7.0f);
            S.keys[0] = S.keys[1] = S.keys[2] = 0; S.mods = 0; S.buttons = 0; step(350);
            P.sprint_percent = 0;
        }

        // 隨機切換四檔、自訂參數、五種曲線、動態變速、延遲抬手、方向、奔跑與滑鼠位移 40000 步：座標永遠合法無 NaN
        P.sprint_percent = 220;
        for (int i = 0; i < 40000; i++) {
            if (i % 80 == 0) {
                M.joy_style = (uint8_t)(rand() % 4);
                M.joy_tune_custom = (rand() & 1) != 0;
                M.joy_tune = (joy_tune_t){
                    .roam_pct = (uint8_t)(rand() % 101),
                    .angle_deg = (uint8_t)(rand() % 26),
                    .arc_pct = (uint8_t)(rand() % 101),
                    .speed_pct = (uint8_t)(10 + rand() % 91),
                    .sprint_jitter = (uint8_t)(rand() % 31),
                    .hold_ms = (rand() & 1) ? (uint16_t)(40 + rand() % 600) : 0,
                    .curve_algo = (uint8_t)(rand() % 5),
                    .speed_var = (uint8_t)(rand() % 101),
                };
            }
            if (i % 25 == 0) {
                static const uint8_t ks[5] = {0, 0x1A, 0x04, 0x16, 0x07};
                S.keys[0] = ks[rand() % 5];
                S.keys[1] = ks[rand() % 5];
                S.mods = (rand() & 3) == 0 ? 2 : 0;
            }
            S.x += (int16_t)(rand() % 21 - 10);
            step(1);
            assert(isfinite(M.touch[0].x) && isfinite(M.touch[0].y));
            if (M.touch[0].down) assert(M.touch[0].x >= 0.f && M.touch[0].x <= 1.f && M.touch[0].y >= 0.f && M.touch[0].y <= 1.f);
        }
        P = keep; reset();
    }

    // profile 解析：隨機資料不越界、錯誤長度被拒
    static uint8_t b[PROFILE_MAX_LEN]; profile_t q;
    for (int i = 0; i < 300000; i++) {
        size_t l = rand() % (PROFILE_MAX_LEN + 1); uint8_t *d = malloc(l + 1);
        for (size_t k = 0; k < l; k++) d[k] = rand();
        if (l > 5) { d[0] = 'K'; d[1] = 'M'; d[2] = 1 + i % 3; }
        profile_parse(d, l, &q); free(d);
    }
    (void)b;
    puts("mapper 全部通過");
}
