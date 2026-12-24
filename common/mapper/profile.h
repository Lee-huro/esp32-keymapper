// 鍵位設定。APP 產生這個二進位格式，經 USB 寫入 S3-B 並存進 Flash。
// 所有座標都是「遊戲畫面方向」的比例：0 = 左/上，65535 = 右/下。多 byte 欄位為小端序。
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PROFILE_VERSION    3         // 1 = APP 1.9.4 以前；2 = APP 2.1 以前。舊版本仍可讀
#define PROFILE_MAX_NODES  40
#define PROFILE_HEADER_V1  36
#define PROFILE_HEADER_V2  44
#define PROFILE_HEADER_LEN 52
#define SPRINT_ANGLE_DEFAULT 45      // 版本 1 沒有這一項
#define PROFILE_NODE_V2    10        // 版本 1、2 的節點長度
#define PROFILE_NODE_LEN   18
#define PROFILE_MAX_LEN    (PROFILE_HEADER_LEN + PROFILE_MAX_NODES * PROFILE_NODE_LEN)
#define PROFILE_RADIUS_DEFAULT 5     // 按鍵落點隨機半徑（設定畫面像素），節點寫 0 時用這個

// 按鍵代碼：0x04..0xE7 = HID 鍵盤 usage（0xE0..0xE7 為左右 Ctrl/Shift/Alt/Win）
enum {
    CODE_NONE = 0,
    CODE_MOUSE_LEFT = 0xF0, CODE_MOUSE_RIGHT, CODE_MOUSE_MIDDLE, CODE_MOUSE_BACK, CODE_MOUSE_FORWARD,
    CODE_WHEEL_UP = 0xF5, CODE_WHEEL_DOWN = 0xF6,
};

enum {
    NODE_HOLD = 1,      // 按住 = 手指按住
    NODE_TOGGLE = 2,    // 按一下按住，再按一下鬆開（例如把「長按開鏡」變成切換）
    NODE_SWIPE = 3,     // 按下時從 (x,y) 滑到 (x2,y2)
    NODE_MENU = 4,      // 多功能：在 (x,y) 按下；長按後用滑鼠在選單起點周圍拖動，放開選取
                        // x2 = 圓的半徑（相對螢幕高度），y2 = 鼠標靈敏度（256 = 1 像素／計數）
    NODE_BAG = 5,       // 背包：第一次按下點 (x,y) 打開，再按一下點 (x2,y2) 關閉，輪流（2026-12-11 起；舊韌體不認，整份鍵位會被拒絕）
};

#define PROFILE_TOUCH_MS_MAX 20

// 節點觸發方式（版本 3），只對 NODE_HOLD 的一般按鍵有效，滾輪和其他類型忽略
enum {
    NF_TAP_PRESS   = 1,     // 按下先點一下；達到 hold_ms 時間後放開才再點一下
    NF_TAP_RELEASE = 2,     // 按住時不動作，放開才點一下；和其他旗標同時設定時以這個為準
    NF_REPEAT      = 4,     // 按住期間連點，間隔 repeat_ms
    NF_HOLD_FIRST  = 8,     // 有自訂 hold_ms：點按模式為長按判定時間，其他模式為觸發前的等待
    NF_MASK        = 15,    // 以上是觸發方式
    NF_STOP_RUN    = 16,    // 任何類型都能用：手指按下時取消「按一下 Shift 切換」的奔跑（蹲、趴、開鏡會讓遊戲停跑，2026-12-14 起；舊韌體忽略）
    NF_BAG_HOLD    = 1,     // 只對背包鍵：按住打開背包、放開關閉（不設 = 按一下切換）。和 NF_TAP_PRESS 同一位，依節點類型解讀
    NF_MENU_CENTER = 32,    // 多功能長按起點：畫面中央
    NF_MENU_CUSTOM = 64,    // 多功能長按起點：menu_x/menu_y。兩個旗標都沒有時沿用短按位置
    NF_MENU_CURSOR = 128,   // 多功能長按顯示游標，由左鍵控制觸點
};

#define PROFILE_TAP_HOLD_DEFAULT 200     // 點按模式未自訂時的長按判定時間（毫秒）

// 視角手指到達區域邊緣時怎麼換手
enum {
    LOOK_SINGLE = 0,    // 單指：抬起、在另一側重新按下
    LOOK_RELAY = 1,     // 雙指接力：第二根手指先按下，再抬起第一根；部分遊戲不支援
    LOOK_STEADY = 2,    // 單指，抬起和按下各停一幀以上，給會漏掉快速抬按的遊戲用
};

typedef struct {
    uint8_t type, code;
    uint16_t x, y, x2, y2;
    uint8_t flags;                 // NF_*，版本 2 以前為 0
    uint8_t radius;                // 落點隨機半徑（設定畫面像素）
    uint16_t hold_ms, repeat_ms;
    uint16_t menu_x, menu_y;        // 多功能自訂選單起點（畫面比例）
} profile_node_t;

typedef struct {
    uint8_t rotation;              // Android Surface.ROTATION_*：0/1/2/3
    uint8_t toggle_code;           // 按一下顯示遊戲游標，再按一下隱藏（cursor_hold 時改成按住顯示、放開隱藏）
    bool cursor_hold;              // 呼出游標的方式：false = 按一下切換，true = 按住顯示、放開隱藏
    uint16_t cursor_sens;          // 遊戲游標靈敏度，256 = 鼠標 1 格走 1 個螢幕像素；0 也當 256
    uint16_t screen_w, screen_h;   // 遊戲方向的像素尺寸，用來保持比例
    uint8_t joy_up, joy_left, joy_down, joy_right;   // 全為 0 = 不用搖桿
    uint16_t joy_x, joy_y, joy_r;  // joy_r：相對螢幕高度
    uint16_t joy_range_x, joy_range_y, joy_range_w, joy_range_h;   // 每次按下時輪盤中心在這個框內隨機（浮動輪盤用）；w = 0 = 固定在 joy_x/joy_y
    uint16_t sprint_percent;       // 奔跑鈕在輪盤正上方多遠，占輪盤半徑的百分比；0 = 不用
    uint16_t look_x, look_y, look_w, look_h;         // 視角區域左上角和大小；w = 0 = 不用
    uint16_t sens_x, sens_y;       // 每個鼠標計數移動多少像素，256 = 1 像素
    uint8_t look_mode;             // LOOK_*
    uint16_t cursor_x, cursor_y;   // 游標每次出現的位置
    uint8_t sprint_angle;          // 奔跑時按左右鍵，觸點繞輪盤中心偏轉的角度（度）
    bool sprint_toggle;            // 奔跑方式：false = 按住 Shift 奔跑，true = 按一下 Shift 切換（再按一下才取消）
    uint8_t touch_ms;              // 觸控回報最短間隔（毫秒），0 = 每毫秒；手指按下或抬起一律立刻送
    uint8_t node_count;
    profile_node_t nodes[PROFILE_MAX_NODES];
} profile_t;

// 格式不合法時回傳 false，*out 不會被修改
bool profile_parse(const uint8_t *data, size_t len, profile_t *out);
