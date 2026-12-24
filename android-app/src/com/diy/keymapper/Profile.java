package com.diy.keymapper;

import java.io.ByteArrayOutputStream;
import java.util.ArrayList;
import java.util.List;

/** 一個遊戲的鍵位。座標都是遊戲畫面方向的比例 0..1。不依賴 Android，方便在電腦上測試。 */
final class Profile {
    static final int HOLD = 1, TOGGLE = 2, SWIPE = 3, MENU = 4, BAG = 5, MAX_NODES = 40;   // BAG：背包，(x,y) 打開、(x2,y2) 關閉，輪流點
    static final float SIZE = .054f;                              // 按鍵圓圈預設半徑，相對螢幕短邊（約 21dp）
    /** 按住類按鍵按下後的動作；和韌體的 NF_* 旗標對應，見 common/mapper/profile.h */
    static final int MODE_HOLD = 0, MODE_TAP_PRESS = 1, MODE_REPEAT = 2, MODE_TAP_RELEASE = 3;
    static final int TAP_HOLD_DEFAULT = 200;
    static final int RADIUS = 5, REPEAT_MIN = 45;                 // 預設落點隨機半徑（遊戲畫面像素）；連點最短間隔（韌體也是）

    static final class Node {
        int type = HOLD, code;
        float x = .5f, y = .5f, x2 = .6f, y2 = .5f;
        float size = SIZE;                                        // 圓圈半徑，只用來對準遊戲的按鈕，不寫入板子
        float menuR = .2f, menuSens = 1f;                         // 多功能：長按後手指可移動的半徑（相對螢幕高度）、鼠標靈敏度
        boolean menuCursor;                                     // 多功能長按顯示游標
        int mode = MODE_HOLD;                                     // 只對「按住」類型有效
        int holdMs = 0;                                           // 點按模式的長按判定或其他模式的觸發等待；0 = 預設
        int repeatMs = 100;                                       // 連點間隔
        int radius = RADIUS;                                      // 落點隨機半徑（遊戲畫面像素）
        boolean bagHold;                                          // 只對背包：true = 按住打開、放開關閉；false = 按一下切換
        boolean stopRun;                                          // 按下時取消「按一下 Shift 切換」的奔跑（蹲、趴、開鏡）；任何類型都能用

        Node() {}
        Node(int type, int code, float x, float y) { this.type = type; this.code = code; this.x = x; this.y = y; x2 = Math.min(1, x + .1f); y2 = y; }

        /** 寫入板子的觸發旗標，只有按住類型和背包才有 */
        int flags() { return trigger() | (stopRun ? 16 : 0) | (type == MENU && menuCursor ? 128 : 0); }
        private int trigger() {
            if (type == BAG) return bagHold ? 1 : 0;              // NF_BAG_HOLD
            if (type != HOLD) return 0;
            int f = mode == MODE_TAP_PRESS ? 1 : mode == MODE_REPEAT ? 4 : mode == MODE_TAP_RELEASE ? 2 : 0;
            return holdMs > 0 && mode != MODE_TAP_RELEASE ? f | 8 : f;
        }

        Node copy() {
            Node k = new Node(type, code, x, y);
            k.x2 = x2; k.y2 = y2; k.size = size; k.menuR = menuR; k.menuSens = menuSens; k.menuCursor = menuCursor;
            k.mode = mode; k.holdMs = holdMs; k.repeatMs = repeatMs; k.radius = radius; k.bagHold = bagHold; k.stopRun = stopRun;
            return k;
        }
    }

    String name = "新遊戲";
    int rotation = 1, screenW = 2400, screenH = 1080;
    int toggleCode = 0x35;                                        // `：按一下顯示遊戲游標，再按一下隱藏
    boolean cursorHold;                                           // 呼出游標：false = 按一下切換，true = 按住顯示、放開隱藏（和 toggleCode 一樣所有遊戲共用）
    float cursorX = .5f, cursorY = .5f;                           // 游標每次出現的位置
    float cursorSens = 1f;                                        // 遊戲游標靈敏度，只取 2^(k/16) 這些值（寫進 [42] bit2..7）

    /** 游標靈敏度寫入板子的 6 位元：0 = 1 倍，其他 = 2^((v-32)/16) 倍。和 profile.js、profile.c 相同 */
    static int cursorSensCode(float s) {
        int v = Math.max(1, Math.min(63, Math.round(32 + 16 * (float) (Math.log(s) / Math.log(2)))));
        return v == 32 ? 0 : v;
    }
    static float cursorSensOf(int v) { return v == 0 ? 1f : (float) Math.pow(2, (v - 32) / 16.0); }
    static float snapCursorSens(float s) { return cursorSensOf(cursorSensCode(s)); }
    int sprintAngle = 45;                                         // 奔跑時按左右鍵，往側邊轉幾度
    boolean joyOn = true, lookOn = true;
    int[] joyCodes = {0x1A, 0x04, 0x16, 0x07};                    // 上左下右 = WASD
    float joyX = .17f, joyY = .72f, joyR = .14f;                  // 半徑相對螢幕高度
    boolean sprintOn = false;                                     // 輪盤正上方的奔跑鈕，Shift + 前進觸發
    float sprintReach = 2.8f;                                     // 鈕心到輪盤中心的距離，相對輪盤半徑
    boolean sprintToggle;                                         // 奔跑方式：false = 按住 Shift，true = 按一下 Shift 切換（再按一下才取消）
    boolean joyRangeOn = false;                                   // 浮動輪盤：每次按下時輪盤中心在框內隨機
    float joyRangeX = .04f, joyRangeY = .38f, joyRangeW = .3f, joyRangeH = .58f;
    float lookX = .48f, lookY = .12f, lookW = .34f, lookH = .62f;
    float sensX = 1f, sensY = 1f;                                 // 每個鼠標計數移動的像素
    int lookMode = 0;                                             // 邊緣換手：0 單指（Android 預設） 1 雙指接力 2 單指穩定
    int touchMs = 0;                                              // 觸控回報最短間隔（毫秒），0 = 每毫秒；有些遊戲收太密會卡
    final List<Node> nodes = new ArrayList<>();

    float sprintY() { return Math.max(0, joyY - joyR * sprintReach); }
    /** 奔跑鈕的半徑（占畫面高）：0 = 跟著輪盤（輪盤半徑的 0.49 倍）。只用來對準遊戲的奔跑圖示，不在二進位裡，存在手機上。 */
    float sprintSize = 0;
    float sprintR() { return sprintSize > 0 ? sprintSize : joyR * .49f; }
    /** 改輪盤大小：奔跑鈕的位置和大小都不跟著變（兩個分開調）。 */
    void setJoyR(float r) {
        float sy = joyY - joyR * sprintReach;
        if (sprintOn && sprintSize == 0) sprintSize = sprintR();
        joyR = r;
        if (sprintOn) sprintReach = Math.max(1.1f, Math.min(8f, (joyY - sy) / joyR));
    }

    /** 剛打開輪盤隨機時：框沒有包住輪盤中心，就換成以輪盤為中心、輪盤四倍大的框 */
    void fitRange() {
        float rx = joyR * screenH / screenW;
        if (joyX >= joyRangeX && joyX <= joyRangeX + joyRangeW && joyY >= joyRangeY && joyY <= joyRangeY + joyRangeH) return;
        joyRangeW = Math.min(1, rx * 4); joyRangeH = Math.min(1, joyR * 4);
        joyRangeX = Math.max(0, Math.min(1 - joyRangeW, joyX - joyRangeW / 2));
        joyRangeY = Math.max(0, Math.min(1 - joyRangeH, joyY - joyRangeH / 2));
    }

    static Profile defaults(String name) {
        Profile p = new Profile();
        p.name = name;
        p.nodes.add(new Node(HOLD, Keys.MOUSE_LEFT, .88f, .62f));
        p.nodes.add(new Node(HOLD, Keys.MOUSE_RIGHT, .80f, .40f));
        p.nodes.add(new Node(HOLD, 0x2C, .93f, .80f));
        p.nodes.add(new Node(HOLD, 0x06, .84f, .90f));
        p.nodes.add(new Node(HOLD, 0x15, .74f, .88f));
        return p;
    }

    /** 就地換成另一份內容（復原用）。畫布和面板都拿著同一個物件。 */
    void copyFrom(Profile o) {
        name = o.name; rotation = o.rotation; screenW = o.screenW; screenH = o.screenH; toggleCode = o.toggleCode; cursorHold = o.cursorHold;
        joyOn = o.joyOn; lookOn = o.lookOn; joyCodes = o.joyCodes.clone();
        joyRangeOn = o.joyRangeOn; joyRangeX = o.joyRangeX; joyRangeY = o.joyRangeY; joyRangeW = o.joyRangeW; joyRangeH = o.joyRangeH;
        joyX = o.joyX; joyY = o.joyY; joyR = o.joyR; sprintOn = o.sprintOn; sprintReach = o.sprintReach; sprintSize = o.sprintSize; sprintToggle = o.sprintToggle; sprintAngle = o.sprintAngle;
        cursorX = o.cursorX; cursorY = o.cursorY; cursorSens = o.cursorSens;
        lookX = o.lookX; lookY = o.lookY; lookW = o.lookW; lookH = o.lookH;
        sensX = o.sensX; sensY = o.sensY; lookMode = o.lookMode; touchMs = o.touchMs;
        List<Node> copy = new ArrayList<>();
        for (Node n : o.nodes) copy.add(n.copy());
        nodes.clear();
        nodes.addAll(copy);
    }

    /** 這個按鍵目前用在哪裡。超過一項代表按一下會同時觸發多件事，可能是故意的，所以只提醒。 */
    List<String> uses(int code) {
        List<String> u = new ArrayList<>();
        if (code == 0) return u;
        String[] dir = {"移動・上", "移動・左", "移動・下", "移動・右"}, type = {"", "按住", "切換", "滑動", "多功能", "背包"};
        if (joyOn) for (int i = 0; i < 4; i++) if (joyCodes[i] == code) u.add(dir[i]);
        if (joyOn && sprintOn && (code == 0xE1 || code == 0xE5)) u.add("Shift 奔跑");
        if (toggleCode == code) u.add(cursorHold ? "按住顯示游標" : "顯示／隱藏游標");
        for (Node n : nodes) if (n.code == code) u.add("按鍵（" + type[n.type] + "）");
        return u;
    }

    /** 奔跑方式「按一下切換」下面的說明：哪些鍵會取消奔跑（和 profile.js 的 stopRunNote 相同） */
    String stopRunNote() {
        java.util.LinkedHashSet<String> keys = new java.util.LinkedHashSet<>();
        for (Node n : nodes) if (n.stopRun && n.code != 0) keys.add(Keys.name(n.code));
        return !keys.isEmpty() ? "會取消奔跑的按鍵：" + String.join("、", keys) + "。按了之後再按一下 Shift 就重新奔跑。"
                : "遊戲會因為蹲下、趴下、開鏡停止奔跑時：點那個按鍵，打開「按下時取消奔跑」，之後再按一下 Shift 就會重新奔跑，不用按兩下。";
    }

    private static void u16(ByteArrayOutputStream o, int v) {
        v = Math.max(0, Math.min(65535, v));
        o.write(v & 0xFF);
        o.write(v >> 8);
    }

    private static void frac(ByteArrayOutputStream o, float v) { u16(o, Math.round(v * 65535)); }

    /** 輪盤隨機框會寫入板子：輪盤開著、有綁按鍵、框不是空的 */
    boolean rangeUsed() {
        return joyOn && joyRangeOn && (joyCodes[0] | joyCodes[1] | joyCodes[2] | joyCodes[3]) != 0
                && Math.round(joyRangeW * 65535) > 0 && Math.round(joyRangeH * 65535) > 0;
    }

    /** 有背包鍵：2026-12-11 以前的 S3-B 固件不認得，整份鍵位會被拒絕 */
    boolean hasBag() {
        for (int i = 0; i < Math.min(nodes.size(), MAX_NODES); i++) if (nodes.get(i).type == BAG) return true;
        return false;
    }

    /** 有沒有用到版本 3 的功能。沒用到就照舊寫版本 2，舊韌體也讀得懂，現有鍵位的內容不變。 */
    boolean needsV3() {
        if (rangeUsed()) return true;
        for (int i = 0; i < Math.min(nodes.size(), MAX_NODES); i++) { Node k = nodes.get(i); if (k.flags() != 0 || k.radius != RADIUS) return true; }
        return false;
    }

    /** 格式見 common/mapper/profile.c */
    byte[] toBytes() {
        ByteArrayOutputStream o = new ByteArrayOutputStream();
        int n = Math.min(nodes.size(), MAX_NODES);
        boolean v3 = needsV3();
        o.write('K'); o.write('M'); o.write(v3 ? 3 : 2);
        o.write(rotation); o.write(toggleCode); o.write(n);
        u16(o, screenW); u16(o, screenH);
        for (int c : joyCodes) o.write(joyOn ? c : 0);
        frac(o, joyX); frac(o, joyY); frac(o, joyR);
        frac(o, lookX); frac(o, lookY); frac(o, lookOn ? lookW : 0); frac(o, lookOn ? lookH : 0);
        u16(o, Math.round(sensX * 256)); u16(o, Math.round(sensY * 256));
        u16(o, lookMode); u16(o, sprintOn ? Math.round(sprintReach * 100) : 0);
        frac(o, cursorX); frac(o, cursorY);
        o.write(Math.max(0, Math.min(80, sprintAngle))); o.write(Math.max(0, Math.min(20, touchMs)));
        o.write((cursorHold ? 1 : 0) | (sprintToggle ? 2 : 0) | cursorSensCode(cursorSens) << 2); o.write(0);   // [42] bit0 游標按住才顯示、bit1 切換奔跑、bit2..7 游標靈敏度（舊韌體忽略）
        if (v3) {
            boolean range = rangeUsed();
            frac(o, range ? joyRangeX : 0); frac(o, range ? joyRangeY : 0); frac(o, range ? joyRangeW : 0); frac(o, range ? joyRangeH : 0);
        }
        for (int i = 0; i < n; i++) {
            Node k = nodes.get(i);
            o.write(k.type); o.write(k.code);
            frac(o, k.x); frac(o, k.y);
            if (k.type == MENU) { frac(o, k.menuR); u16(o, Math.round(k.menuSens * 256)); }
            else { frac(o, k.x2); frac(o, k.y2); }
            if (v3) {
                int f = k.flags();
                o.write(f); o.write(k.radius == RADIUS ? 0 : Math.max(1, Math.min(255, k.radius)));
                u16(o, (f & 8) != 0 ? k.holdMs : 0); u16(o, (f & 4) != 0 ? k.repeatMs : 0);
                o.write(0); o.write(0);                           // 預留給步驟序列
            }
        }
        return o.toByteArray();
    }

    /** 板子上的鍵位 -> 模型，和 touch-side/web/profile.js 的 fromBytes 相同。不合法時回傳 null。
     *  按鍵大小、名稱、關閉的輪盤和視角原本的位置不在二進位裡，用預設值；要保留手機上的請用 adopt。 */
    static Profile fromBytes(byte[] b) {
        if (b == null || b.length < 36 || b[0] != 'K' || b[1] != 'M' || b[2] < 1 || b[2] > 3) return null;
        boolean v2 = b[2] >= 2, v3 = b[2] == 3;
        int head = v3 ? 52 : v2 ? 44 : 36, size = v3 ? 18 : 10, count = b[5] & 255;
        if (b.length < head || (b[3] & 255) > 3 || count > MAX_NODES || b.length != head + count * size || u16(b, 6) == 0 || u16(b, 8) == 0) return null;
        if (v3 && b[43] != 0) return null;
        Profile p = new Profile();
        p.rotation = b[3]; p.toggleCode = b[4] & 255;
        p.screenW = u16(b, 6); p.screenH = u16(b, 8);
        int[] codes = {b[10] & 255, b[11] & 255, b[12] & 255, b[13] & 255};
        p.joyOn = (codes[0] | codes[1] | codes[2] | codes[3]) != 0;
        if (p.joyOn) p.joyCodes = codes;
        p.joyX = f(b, 14); p.joyY = f(b, 16); p.joyR = f(b, 18);
        p.lookOn = u16(b, 24) > 0;
        p.lookX = f(b, 20); p.lookY = f(b, 22);
        if (p.lookOn) { p.lookW = f(b, 24); p.lookH = f(b, 26); }
        p.sensX = u16(b, 28) / 256f; p.sensY = u16(b, 30) / 256f;
        p.lookMode = (b[32] & 255) <= 2 ? b[32] : 0;
        int reach = u16(b, 34);
        p.sprintOn = b[33] == 0 && reach >= 110 && reach <= 800;
        if (p.sprintOn) p.sprintReach = reach / 100f;
        if (v2) { p.cursorX = f(b, 36); p.cursorY = f(b, 38); p.sprintAngle = Math.min(80, b[40] & 255); p.touchMs = (b[41] & 255) <= 20 ? b[41] : 0; p.cursorHold = (b[42] & 1) != 0; p.sprintToggle = (b[42] & 2) != 0; p.cursorSens = cursorSensOf((b[42] & 255) >> 2); }
        if (v3 && u16(b, 48) > 0 && u16(b, 50) > 0) {
            p.joyRangeOn = true;
            p.joyRangeX = f(b, 44); p.joyRangeY = f(b, 46); p.joyRangeW = f(b, 48); p.joyRangeH = f(b, 50);
        }
        for (int i = 0; i < count; i++) {
            int o = head + i * size;
            Node k = new Node(b[o] & 255, b[o + 1] & 255, f(b, o + 2), f(b, o + 4));
            if (k.type < HOLD || k.type > (v2 ? BAG : SWIPE)) return null;
            if (k.type == MENU) { k.menuR = f(b, o + 6); k.menuSens = u16(b, o + 8) / 256f; }
            else { k.x2 = f(b, o + 6); k.y2 = f(b, o + 8); }
            if (v3) {
                if (b[o + 17] != 0) return null;
                k.stopRun = (b[o + 10] & 16) != 0;
                k.menuCursor = k.type == MENU && (b[o + 10] & 128) != 0;
                int fl = b[o + 10] & 15;
                if (k.type == BAG) { k.bagHold = (fl & 1) != 0; fl = 0; }
                k.mode = (fl & 2) != 0 ? MODE_TAP_RELEASE : (fl & 4) != 0 ? MODE_REPEAT : (fl & 1) != 0 ? MODE_TAP_PRESS : MODE_HOLD;
                if ((fl & 8) != 0) k.holdMs = u16(b, o + 12);
                if ((fl & 4) != 0) k.repeatMs = u16(b, o + 14);
                if (b[o + 11] != 0) k.radius = b[o + 11] & 255;
            }
            p.nodes.add(k);
        }
        return p;
    }

    private static int u16(byte[] b, int i) { return (b[i] & 255) | (b[i + 1] & 255) << 8; }
    private static float f(byte[] b, int i) { return u16(b, i) / 65535f; }

    /** 換成板子上的鍵位（例如網頁改過的），保留只存在手機上的東西：名稱、呼出游標的按鍵、按鍵大小（類型和按鍵相同、位置最近的那個）、
     *  關閉的視角範圍和輪盤按鍵、關閉時的奔跑距離和輪盤隨機框。格式不對時不改動並回傳 false。 */
    boolean adopt(byte[] b) {
        Profile q = fromBytes(b);
        if (q == null) return false;
        q.name = name;
        q.toggleCode = toggleCode;                                // 所有遊戲共用，只在 APP 的設定裡改
        q.cursorHold = cursorHold;
        if (!q.lookOn) { q.lookW = lookW; q.lookH = lookH; }
        if (!q.joyOn) q.joyCodes = joyCodes.clone();
        if (!q.sprintOn) q.sprintReach = sprintReach;
        q.sprintSize = sprintSize;
        if (!q.joyRangeOn) { q.joyRangeX = joyRangeX; q.joyRangeY = joyRangeY; q.joyRangeW = joyRangeW; q.joyRangeH = joyRangeH; }
        boolean[] used = new boolean[nodes.size()];
        for (Node k : q.nodes) {
            int best = -1;
            float bestD = Float.MAX_VALUE;
            for (int i = 0; i < nodes.size(); i++) {
                Node n = nodes.get(i);
                float d = (n.x - k.x) * (n.x - k.x) + (n.y - k.y) * (n.y - k.y);
                if (!used[i] && n.type == k.type && n.code == k.code && d < bestD) { best = i; bestD = d; }
            }
            if (best >= 0) { used[best] = true; k.size = nodes.get(best).size; }
        }
        copyFrom(q);
        return true;
    }
}
