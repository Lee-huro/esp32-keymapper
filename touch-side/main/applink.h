// 與手機 APP 的通訊（USB 廠商介面）。幀：AB CD 命令 長度(2，小端) 內容
#pragma once
#include <stdbool.h>
#include <stdint.h>

enum {
    APP_SET_PROFILE = 0x01,    // 內容 = profile 二進位；回覆 81 [1=成功 0=格式錯誤 2=已套用但存檔失敗]
    APP_GET_PROFILE = 0x02,    // 回覆 82 [profile 二進位，可能為空]
    APP_SET_EDIT    = 0x03,    // [0/1] 編輯模式：停止觸控，並回報按鍵
    APP_PING        = 0x04,    // 回覆 84 [協議版本, 旗標, 鍵位版本, 最後寫入者, 固件版本（4 byte 小端，見 version.h；2026-12-14 第 2 版起）, 沒偵測到鍵鼠的原因（kmlink.h 的 KMLINK_D_*，2026121509 起）]；編輯模式需每秒 ping，否則 3 秒後自動退出
                               // 鍵位版本每次寫入加一（開機時隨機），變了就重新 GET_PROFILE；寫入者 1 = APP，2 = 網頁，0 = 不知道
    APP_SET_ROTATION = 0x05,   // [0..3] 螢幕方向改變時由 APP 通知
    APP_CURSOR_ENABLE = 0x06, // 懸浮窗每秒續期，0 關閉
    APP_CURSOR_RATE = 0x07,   // [每秒幀數 30..240] 游標的畫面更新率，板子以兩倍頻率送出位置
    APP_SET_HAND    = 0x08,    // 內容 = 輪盤手勢模型（格式見 common/mapper/hand.h，n = 0 清除）；回覆 88 [1=成功 0=格式錯誤 2=已套用但存檔失敗]
    APP_GET_HAND    = 0x09,    // 回覆 89 [id（4 byte 小端）, 條數]；沒有模型時 id 0、條數 0
    APP_SET_PANEL   = 0x0A,    // 取代 SET_ROTATION：手機接外接顯示器時的座標換算 [方向, x, y, w, h]，見 common/mapper/mapper.h 的 panel_map_t；之後收到 SET_ROTATION 就恢復整面
    APP_PROBE       = 0x0B,    // 內容 = 1..4 個點 [x, y]（各 uint16 小端，觸控螢幕的原始座標 0..65535）。放開所有手指，依序各點一下，APP 由實際落點算出換算方式
    APP_SET_JOY_CFG = 0x10,    // 內容 = 10 byte [風格, 游走%, 偏角°, 不規則%, 速度%, 斜跑±°, 延遲ms低8位, 延遲ms高8位, 曲線算法, 速度隨機%]；回覆 92 [1=成功 0=格式錯誤 2=已套用但存檔失敗]
    APP_GET_JOY_CFG = 0x11,    // 回覆 93 [10 byte 同上]
    APP_CURSOR = 0x91,        // flags (顯示、按下), x/y 各 16 位小端，遊戲方向
    APP_KEY_EVENT   = 0x90,    // S3-B -> APP：[代碼, 1=按下 0=鬆開]
};
#define APP_PROTOCOL_VERSION 3   // 2：有 SET_HAND／GET_HAND（2026-12-12）；3：有 SET_PANEL／PROBE（2026-12-14）
// PING 回覆的旗標：bit0 S3-A 連線 bit1 鍵盤 bit2 鼠標 bit3 編輯模式 bit4 遊戲模式 bit5 有鍵位

// 編輯模式的來源：APP 和網頁各自計時，任一個在編輯就停止觸控
enum { EDIT_APP = 1, EDIT_WEB = 2 };

// 由 main.c 實作
uint8_t app_on_set_profile(uint8_t source, const uint8_t *data, uint16_t len);   // source = EDIT_APP 或 EDIT_WEB
void app_profile_rev(uint8_t out[2]);                                               // [鍵位版本, 最後寫入者]
uint16_t app_on_get_profile(uint8_t *out, uint16_t max);
uint8_t app_on_set_hand(uint8_t source, const uint8_t *data, uint16_t len);          // source = EDIT_APP 或 EDIT_WEB
uint16_t app_on_get_hand(uint8_t *buf, uint16_t max);                                // 給網頁讀回；0 = 沒有軌跡
void app_hand_info(uint8_t out[5]);                                                 // [id（4 byte）, 條數]
void app_on_edit(uint8_t source, bool on);
void app_on_rotation(uint8_t rotation);
void app_on_panel(const uint8_t *data, uint16_t len);
void app_on_probe(const uint8_t *data, uint16_t len);
uint8_t app_on_flags(void);
uint8_t app_on_diag(void);                                                          // S3-A 說的：鍵鼠怎麼了，KMLINK_D_*

void app_cursor_enable(bool on);
void app_cursor_rate(uint8_t fps);
void app_cursor_state(uint8_t out[5]);
void app_get_dummy(uint16_t *x, uint16_t *y);                                     // iOS 墊底手指位置（遊戲畫面比例 0..65535）
bool app_set_dummy(uint16_t x, uint16_t y);
uint8_t app_get_retap(void);                                                       // iOS 三指防卡視角抬手檔位（0/12/18/28/45 ms，預設 0 關閉）
bool app_set_retap(uint8_t ms);
void app_joy_rev(uint8_t out[2]);                                                  // [輪盤參數版本, 最後寫入者]
void app_get_joy_cfg(uint8_t *style, uint16_t out[8]);                             // 輪盤風格與 8 項參數 [游走%, 偏角°, 不規則度%, 速度%, 斜跑±°, 延遲抬手ms, 曲線算法, 速度隨機%]
uint8_t app_set_joy_cfg(uint8_t source, uint8_t style, const uint16_t cfg[8]);     // 回傳 1=成功 0=格式錯誤 2=已套用但存檔失敗；cfg == NULL 時套用風格預設值
// 無線網頁的多份設定（S3-B 專用「config」NVS 分區）。所有變更都作用於目前啟用的設定。
#define CONFIG_MAX 32
#define CONFIG_NAME_MAX 64
#define CONFIG_MODEL_MAX 12000
#define CONFIG_LIST_MAX (64 + CONFIG_MAX * (6 * CONFIG_NAME_MAX + 24))
bool config_available(void);
uint8_t config_active_id(void);
uint32_t config_generation(void);
void config_lock(void);
void config_unlock(void);
uint16_t config_list(char *out, uint16_t max);                    // JSON：{active,items:[{id,name}]}
uint8_t config_create(const char *name, const uint8_t *draft, uint16_t draft_len,
                      const uint8_t *model, uint16_t model_len);
uint8_t config_rename(uint8_t id, const char *name);
uint8_t config_delete(uint8_t id);
uint8_t config_activate(uint8_t id);
uint8_t config_replace(uint8_t id, const uint8_t *draft, uint16_t draft_len, const uint8_t *model, uint16_t model_len);
uint16_t config_get_model(uint8_t id, uint8_t *out, uint16_t max); // 0 = 沒有編輯補充資料
bool config_set_model(const uint8_t *data, uint16_t len);
unsigned app_usb_options(void);
bool app_set_usb_option(unsigned option, bool on);

bool app_set_ios(bool on);                                                         // 存輸出模式（0 Android、1 iOS），重新開機後生效
void app_request_mode(bool ios);                                                   // Windows 程式或 APP 要求換模式：主迴圈存檔後重新開機（模式相同就不動）
// USB 廠商控制請求（兩種模式都收，iOS 模式也能用）：bmRequestType 0x40、bRequest = USB_REQ_SET_MODE、wValue 0 = Android、1 = iOS。
// Android APP 偵測到 iOS 模式的板子（PID 0x4015）就送這個，把板子切回 Android
#define USB_REQ_SET_MODE 0x4D
// 同樣的廠商請求，bRequest = USB_REQ_DOWNLOAD、wValue 0：板子重新開機進 ROM 下載模式，USB 口變成 USB-Serial-JTAG（303A:1001），
// 手機 APP 直接用同一條線燒錄。燒完由 APP 用看門狗重新開機
#define USB_REQ_DOWNLOAD 0x44
void app_request_download(void);
void app_diag(uint32_t out[6]);                                                    // 斷線、S3-A 重開機、懸浮窗心跳中斷次數、最長斷線 ms、CRC 錯誤、S3-A USB 傳輸錯誤
void applink_start(void);
void applink_key_event(uint8_t code, bool down);    // 可從其他任務呼叫
