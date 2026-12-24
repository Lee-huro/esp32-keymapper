// S3-B 的 Wi-Fi 和網頁版鍵位編輯。短按 BOOT 開關，長按 BOOT 清除 Wi-Fi 設定並開啟配網熱點。
// 手機或電腦連上熱點 CHY-xxxx，打開 http://192.168.4.1/CHY.html。網頁、Wi-Fi 和 lwIP 都在核心 0，
// 映射迴圈和 USB 在核心 1。
#include "web.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdatomic.h>
#include <string.h>
#include <sys/socket.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/rmt_tx.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_attr.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs.h"
#include "applink.h"
#include "hand.h"
#include "profile.h"
#include "usb.h"
#include "usbid.h"
#include "usb_pairs.h"

#define DEFAULT_PASS "chylab123"
#define TX_POWER     68          // 單位 0.25 dBm = 17 dBm：原本 8.5 dBm 在擴展塢／線材旁易掉 EAPOL 握手包致 iPhone「無法加入網路」；打遊戲時 Wi-Fi 關閉不耗電
#define KEY_RING     64
#define BOOT_GPIO    0           // 開發板的 BOOT 鍵；開機後可當普通按鍵，只有插電時按住才會進燒錄模式
#define IDLE_OFF_MS  (5 * 60 * 1000)
#define JOIN_MS      15000u
#define SCAN_MAX     20
static const int LED_GPIO[] = {38, 48};   // 開發板的 RGB 燈：DevKitC-1 v1.1 在 38，v1.0 在 48，兩個都驅動

static const char *TAG = "web";

extern const char html_start[] asm("_binary_CHY_html_start");
extern const char html_end[] asm("_binary_CHY_html_end");
extern const char js_start[] asm("_binary_profile_js_start");
extern const char js_end[] asm("_binary_profile_js_end");
extern const char hand_js_start[] asm("_binary_hand_js_start");
extern const char hand_js_end[] asm("_binary_hand_js_end");

static char ssid[16], pass[64];
static atomic_uint last_use_ms;           // 開啟 Wi-Fi 或上次收到設定網頁的請求
static volatile bool want_off, want_config, want_restart, want_on;
// 網頁切換輸出模式要重新開機；開機後熱點預設是關的，用這個記號讓熱點自動打開，網頁重新連上就能繼續
#define RESUME_MAGIC 0x57494649u
static RTC_NOINIT_ATTR uint32_t wifi_resume;
static bool wifi_on;
static esp_netif_t *ap_netif;
static wifi_mode_t live_mode;

typedef struct { uint8_t ssid[32], password[64]; } home_wifi_t;
typedef enum { WIFI_IDLE, WIFI_QUEUED, WIFI_WORKING, WIFI_READY, WIFI_FAILED, WIFI_STORE_FAILED } wifi_phase_t;
static home_wifi_t saved_home, pending_home;
static wifi_phase_t scan_phase, join_phase;
static uint8_t scan_count, scan_names[SCAN_MAX][32];
static portMUX_TYPE wifi_lock = portMUX_INITIALIZER_UNLOCKED;
static atomic_bool scan_done;
static atomic_uint home_ip;

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
static void used(void) { atomic_store(&last_use_ms, now_ms()); }

// ---------------------------------------------------------------- 編輯中按下的鍵

static portMUX_TYPE ring_lock = portMUX_INITIALIZER_UNLOCKED;
static uint8_t ring[KEY_RING][2];
static uint32_t ring_count;                // 累計筆數；網頁用它問「從第幾筆之後」

void web_key_event(uint8_t code, bool down)
{
    portENTER_CRITICAL(&ring_lock);
    ring[ring_count % KEY_RING][0] = code;
    ring[ring_count % KEY_RING][1] = down;
    ring_count++;
    portEXIT_CRITICAL(&ring_lock);
}

// ---------------------------------------------------------------- 網頁

static esp_err_t send_text(httpd_req_t *r, const char *type, const char *start, const char *end)
{
    used();
    httpd_resp_set_type(r, type);
    httpd_resp_set_hdr(r, "Cache-Control", "no-cache");
    return httpd_resp_send(r, start, end - start - 1);       // EMBED_TXTFILES 在結尾多加了 \0
}

static esp_err_t get_html(httpd_req_t *r) { return send_text(r, "text/html; charset=utf-8", html_start, html_end); }
static esp_err_t get_hand_js(httpd_req_t *r) { return send_text(r, "application/javascript; charset=utf-8", hand_js_start, hand_js_end); }
static esp_err_t get_js(httpd_req_t *r) { return send_text(r, "application/javascript; charset=utf-8", js_start, js_end); }


static esp_err_t send_json(httpd_req_t *r, const char *s)
{
    used();
    httpd_resp_set_type(r, "application/json");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    return httpd_resp_sendstr(r, s);
}

static bool is_icon_uri(const char *u)
{
    if (!u) return false;
    size_t n = strlen(u), q = strcspn(u, "?");
    if (q < n) n = q;
    return n >= 4 && (!memcmp(u + n - 4, ".ico", 4) || !memcmp(u + n - 4, ".png", 4));
}

// 其他網址一律轉到編輯頁，打錯大小寫或只打 IP 也進得來；Safari 自動請求的圖示回 204，免得重傳整份 HTML 擠爆連線
static esp_err_t not_found(httpd_req_t *r, httpd_err_code_t err)
{
    if (is_icon_uri(r->uri)) {
        httpd_resp_set_status(r, "204 No Content");
        return httpd_resp_send(r, NULL, 0);
    }
    httpd_resp_set_status(r, "302 Found");
    httpd_resp_set_hdr(r, "Location", "/CHY.html");
    return httpd_resp_send(r, NULL, 0);
}

static esp_err_t get_profile(httpd_req_t *r)
{
    used();
    static uint8_t buf[PROFILE_MAX_LEN];
    uint8_t rev[2];
    config_lock();
    app_profile_rev(rev);                                     // 先取版本再取內容：中間有人寫入的話，下次輪詢會再讀一次
    uint16_t n = app_on_get_profile(buf, sizeof buf);
    config_unlock();
    char hdr[8];
    snprintf(hdr, sizeof hdr, "%u", rev[0]);
    httpd_resp_set_type(r, "application/octet-stream");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    httpd_resp_set_hdr(r, "X-Rev", hdr);
    // 空白板的預設視角和鍵位一起回覆，不依賴 /api/info 與 /api/profile 的抵達順序。
    if (!n) httpd_resp_set_hdr(r, "X-Look-Mode", usb_ios() ? "1" : "0");
    return httpd_resp_send(r, (const char *)buf, n);
}

static int read_body(httpd_req_t *r, uint8_t *buf, size_t max)
{
    if (r->content_len > max) return -1;
    used();
    size_t got = 0;
    while (got < r->content_len) {
        int n = httpd_req_recv(r, (char *)buf + got, r->content_len - got);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (n <= 0) return -1;
        got += n;
    }
    return got;
}

static uint8_t query_id(httpd_req_t *r);

static esp_err_t post_profile(httpd_req_t *r)
{
    static uint8_t buf[PROFILE_MAX_LEN];
    int n = read_body(r, buf, sizeof buf);
    uint8_t id = query_id(r);
    config_lock();
    uint8_t ok = n > 0 && (!id || id == config_active_id()) ? app_on_set_profile(EDIT_WEB, buf, n) : 0;
    uint8_t rev[2];
    app_profile_rev(rev);
    config_unlock();
    char out[40];
    snprintf(out, sizeof out, "{\"result\":%u,\"r\":%u}", ok, rev[0]);
    return send_json(r, out);
}

// ---------------------------------------------------------------- 多份設定
// 設定資料以二進位傳，名稱用 UTF-8 純文字。只有清單和狀態是 JSON。
static uint8_t query_id(httpd_req_t *r)
{
    char q[32] = "", v[12];
    if (httpd_req_get_url_query_str(r, q, sizeof q) != ESP_OK) return 0;
    if (httpd_query_key_value(q, "id", v, sizeof v) != ESP_OK) return 0;
    return (uint8_t)strtoul(v, NULL, 10);
}

static esp_err_t get_configs(httpd_req_t *r)
{
    static char out[CONFIG_LIST_MAX];
    config_lock();
    config_list(out, sizeof out);
    config_unlock();
    return send_json(r, out);
}

static uint8_t config_body[3 + CONFIG_NAME_MAX + PROFILE_MAX_LEN + CONFIG_MODEL_MAX];

static esp_err_t post_config_create(httpd_req_t *r)
{
    char name[CONFIG_NAME_MAX + 1];
    uint8_t id = 0, source = query_id(r);
    if (source) {
        // 另存：名稱長度（1 byte）、鍵位長度（2 bytes LE）、名稱、鍵位、模型。
        int n = read_body(r, config_body, sizeof config_body);
        if (n >= 3 && source == config_active_id()) {
            unsigned nl = config_body[0], pl = config_body[1] | (config_body[2] << 8);
            int ml = n - (int)(3 + nl + pl);
            if (nl && nl <= CONFIG_NAME_MAX && pl <= PROFILE_MAX_LEN && ml > 0 && ml <= CONFIG_MODEL_MAX
                && !memchr(config_body + 3, 0, nl)) {
                memcpy(name, config_body + 3, nl);
                name[nl] = 0;
                const uint8_t *draft = config_body + 3 + nl;
                config_lock();
                if (source == config_active_id()) id = config_create(name, draft, pl, draft + pl, ml);
                config_unlock();
            }
        }
    } else {
        int n = read_body(r, (uint8_t *)name, CONFIG_NAME_MAX);
        if (n > 0) {
            name[n] = 0;
            config_lock();
            id = config_create(name, NULL, 0, NULL, 0);
            config_unlock();
        }
    }
    char out[40];
    snprintf(out, sizeof out, "{\"id\":%u,\"ok\":%u}", id, id ? 1 : 0);
    return send_json(r, out);
}

static esp_err_t post_config_name(httpd_req_t *r)
{
    char name[CONFIG_NAME_MAX + 1];
    int n = read_body(r, (uint8_t *)name, CONFIG_NAME_MAX);
    uint8_t id = query_id(r);
    if (n <= 0 || !id) return send_json(r, "{\"ok\":0}");
    name[n] = 0;
    char out[32];
    config_lock();
    uint8_t renamed = config_rename(id, name);
    config_unlock();
    snprintf(out, sizeof out, "{\"ok\":%u}", renamed ? 1 : 0);
    return send_json(r, out);
}

static esp_err_t post_config_select(httpd_req_t *r)
{
    config_lock();
    bool ok = config_activate(query_id(r)) != 0;
    uint8_t rev[2];
    app_profile_rev(rev);
    char out[56];
    snprintf(out, sizeof out, "{\"ok\":%u,\"active\":%u,\"r\":%u}", ok ? 1 : 0, config_active_id(), rev[0]);
    config_unlock();
    return send_json(r, out);
}

static esp_err_t post_config_delete(httpd_req_t *r)
{
    uint8_t id = query_id(r);
    char out[48];
    config_lock();
    snprintf(out, sizeof out, "{\"ok\":%u,\"active\":%u}", config_delete(id) ? 1 : 0, config_active_id());
    config_unlock();
    return send_json(r, out);
}

static esp_err_t post_config_save(httpd_req_t *r)
{
    int n = read_body(r, config_body, sizeof config_body);
    uint8_t id = query_id(r), ok = 0, rev[2];
    unsigned pl = n >= 2 ? config_body[0] | (config_body[1] << 8) : 0;
    int ml = n - 2 - (int)pl;
    config_lock();
    if (pl && pl <= PROFILE_MAX_LEN && ml > 0 && ml <= CONFIG_MODEL_MAX)
        ok = config_replace(id, config_body + 2, pl, config_body + 2 + pl, ml);
    app_profile_rev(rev);
    config_unlock();
    char out[48];
    snprintf(out, sizeof out, "{\"ok\":%u,\"r\":%u}", ok ? 1 : 0, rev[0]);
    return send_json(r, out);
}

static esp_err_t get_config_model(httpd_req_t *r)
{
    used();
    uint16_t n = config_get_model(config_active_id(), config_body, CONFIG_MODEL_MAX);
    httpd_resp_set_type(r, "application/json");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    httpd_resp_set_hdr(r, "X-Config", config_active_id() ? "1" : "0");
    return httpd_resp_send(r, (const char *)config_body, n);
}

static esp_err_t post_config_model(httpd_req_t *r)
{
    int n = read_body(r, config_body, CONFIG_MODEL_MAX);
    uint8_t id = query_id(r);
    config_lock();
    bool ok = n > 0 && (!id || id == config_active_id()) && config_set_model(config_body, (uint16_t)n);
    char out[40];
    snprintf(out, sizeof out, "{\"ok\":%u,\"active\":%u}", ok ? 1 : 0, config_active_id());
    config_unlock();
    return send_json(r, out);
}

// 輪盤軌跡（格式見 common/mapper/hand.h）：讀回是空的表示沒有；寫入 n = 0 表示清除，恢復內建輪盤
static esp_err_t get_hand(httpd_req_t *r)
{
    used();
    static uint8_t buf[HAND_MAX_LEN];
    uint16_t n = app_on_get_hand(buf, sizeof buf);
    httpd_resp_set_type(r, "application/octet-stream");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    return httpd_resp_send(r, (const char *)buf, n);
}

static esp_err_t post_hand(httpd_req_t *r)
{
    static uint8_t buf[HAND_MAX_LEN];
    int n = read_body(r, buf, sizeof buf);
    char out[24];
    snprintf(out, sizeof out, "{\"result\":%u}", n > 0 ? app_on_set_hand(EDIT_WEB, buf, n) : 0);
    return send_json(r, out);
}

// 網頁約每 150ms 問一次：保持或結束編輯模式、取走新按下的鍵、目前的觸點（測試畫面用）
static esp_err_t get_poll(httpd_req_t *r)
{
    char q[64] = "", v[16];
    uint32_t since = 0;
    bool edit = false;
    used();
    if (httpd_req_get_url_query_str(r, q, sizeof q) == ESP_OK) {
        if (httpd_query_key_value(q, "since", v, sizeof v) == ESP_OK) since = strtoul(v, NULL, 10);
        if (httpd_query_key_value(q, "edit", v, sizeof v) == ESP_OK) edit = v[0] == '1';
    }
    app_on_edit(EDIT_WEB, edit);

    uint8_t keys[KEY_RING][2];
    portENTER_CRITICAL(&ring_lock);
    uint32_t count = ring_count, from = since;
    if (from > count) from = count;                           // 板子重開過，舊的序號作廢
    if (count - from > KEY_RING) from = count - KEY_RING;     // 太久沒問，只給最近的
    for (uint32_t i = from; i < count; i++) memcpy(keys[i - from], ring[i % KEY_RING], 2);
    portEXIT_CRITICAL(&ring_lock);

    static char out[1024];
    uint8_t rev[2];
    app_profile_rev(rev);
    // p：手機 0 沒連上、1 連上、2 連過但沒動靜；n：手機收走幾筆觸控；q：自動重接幾次
    int state = usb_phone_state();
    uint32_t count_n = usb_touch_reports();
    unsigned cuts = usb_phone_cuts();
    int n = snprintf(out, sizeof out, "{\"f\":%u,\"a\":%u,\"p\":%d,\"n\":%lu,\"q\":%u,\"i\":%d,\"r\":%u,\"w\":%u,\"s\":%lu,\"k\":[", app_on_flags(), app_on_diag(), state, (unsigned long)count_n, cuts, usb_ios(), rev[0], rev[1], (unsigned long)count);
    for (uint32_t i = 0; i < count - from; i++)
        n += snprintf(out + n, sizeof out - n, "%s[%u,%u]", i ? "," : "", keys[i][0], keys[i][1]);
    touch_t t[MAPPER_SLOTS];
    app_touches(t);
    n += snprintf(out + n, sizeof out - n, "],\"t\":[");
    for (int i = 0, first = 1; i < MAPPER_SLOTS; i++) {
        if (!t[i].down) continue;
        n += snprintf(out + n, sizeof out - n, "%s[%.4f,%.4f]", first ? "" : ",", t[i].x, t[i].y);
        first = 0;
    }
    uint8_t c[5];
    app_cursor_state(c);
    uint8_t hd[5];
    app_hand_info(hd);                                        // h：目前軌跡的編號，0 = 沒有；網頁看到變了就重讀
    snprintf(out + n, sizeof out - n, "],\"h\":%lu,\"c\":[%u,%.4f,%.4f],\"x\":%u}", (unsigned long)(hd[0] | hd[1] << 8 | hd[2] << 16 | (uint32_t)hd[3] << 24), c[0], (c[1] | c[2] << 8) / 65535.f, (c[3] | c[4] << 8) / 65535.f, config_active_id());
    return send_json(r, out);
}

static esp_err_t get_info(httpd_req_t *r)
{
    char out[896];
    unsigned opts = app_usb_options();
    uint32_t d[6];
    uint16_t gx, gy, jc[8];
    uint8_t js;
    app_diag(d);
    app_get_dummy(&gx, &gy);
    app_get_joy_cfg(&js, jc);
    snprintf(out, sizeof out, "{\"ssid\":\"%s\",\"pair\":%d,\"pairs\":%u,\"ids\":\"%04X:%04X\",\"maker\":%d,\"iface\":%d,\"revision\":%d,\"manufacturer\":\"%s\",\"interface\":\"%s\",\"bcd\":\"0x%04X\",\"rename\":%d,\"product\":\"%s\",\"fresh\":%d,\"sn\":\"%s\",\"ios\":%d,\"dummy\":[%.4f,%.4f],\"retap\":%u,\"joy\":%u,\"joycfg\":[%u,%u,%u,%u,%u,%u,%u,%u],\"format\":%d,\"drops\":%lu,\"aboots\":%lu,\"appgaps\":%lu,\"longest\":%lu,\"crc\":%lu,\"aerr\":%lu,\"up\":%lu}",
             ssid, !!(opts & ID_BIT(ID_PAIR)), (unsigned)USB_PAIR_COUNT, (unsigned)usb_vid(), (unsigned)usb_pid(), !!(opts & ID_BIT(ID_MAKER)), !!(opts & ID_BIT(ID_INTERFACE)), !!(opts & ID_BIT(ID_REVISION)),
             usb_maker(), usb_interface_name(), (unsigned)usb_device_revision(),
             !!(opts & ID_BIT(ID_PRODUCT)), usb_product(), !!(opts & ID_BIT(ID_SERIAL)), usb_fresh_serial() ? usb_fresh_serial() : "", usb_ios(), gx / 65535.f, gy / 65535.f, (unsigned)app_get_retap(), (unsigned)js,
             (unsigned)jc[0], (unsigned)jc[1], (unsigned)jc[2], (unsigned)jc[3], (unsigned)jc[4], (unsigned)jc[5], (unsigned)jc[6], (unsigned)jc[7],
             PROFILE_VERSION, (unsigned long)d[0], (unsigned long)d[1], (unsigned long)d[2], (unsigned long)d[3], (unsigned long)d[4], (unsigned long)d[5],
             (unsigned long)(now_ms() / 1000));
    return send_json(r, out);
}

// ---------------------------------------------------------------- Wi-Fi

static bool ap_request(httpd_req_t *r)
{
    struct sockaddr_storage local;
    socklen_t len = sizeof local;
    esp_netif_ip_info_t ap;
    if (!ap_netif || getsockname(httpd_req_to_sockfd(r), (struct sockaddr *)&local, &len) != 0 ||
        esp_netif_get_ip_info(ap_netif, &ap) != ESP_OK) return false;
    if (local.ss_family == AF_INET) return ((struct sockaddr_in *)&local)->sin_addr.s_addr == ap.ip.addr;
    const struct in6_addr *ip6 = &((struct sockaddr_in6 *)&local)->sin6_addr;
    return local.ss_family == AF_INET6 && IN6_IS_ADDR_V4MAPPED(ip6) && !memcmp(ip6->s6_addr + 12, &ap.ip.addr, 4);
}

static esp_err_t get_home_wifi(httpd_req_t *r)
{
    static const char *const phases[] = {"idle", "queued", "working", "ready", "failed", "store_failed"};
    const bool setup = ap_request(r);
    uint8_t names[SCAN_MAX][32], count;
    wifi_phase_t scan, join;
    portENTER_CRITICAL(&wifi_lock);
    scan = scan_phase; join = join_phase;
    count = setup && scan == WIFI_READY ? scan_count : 0;
    memcpy(names, scan_names, count * sizeof names[0]);
    portEXIT_CRITICAL(&wifi_lock);
    esp_ip4_addr_t ip = {.addr = atomic_load(&home_ip)};
    char ip_text[16] = "";
    if (ip.addr && (join == WIFI_READY || join == WIFI_STORE_FAILED)) snprintf(ip_text, sizeof ip_text, IPSTR, IP2STR(&ip));
    static char out[96 + SCAN_MAX * 68];
    int n = snprintf(out, sizeof out, "{\"setup\":%s,\"scan\":\"%s\",\"join\":\"%s\",\"ip\":\"%s\",\"names\":[",
                     setup ? "true" : "false", phases[scan], phases[join], ip_text);
    static const char hex[] = "0123456789abcdef";
    for (unsigned i = 0; i < count; i++) {
        if (i) out[n++] = ',';
        out[n++] = '"';
        for (unsigned j = 0; j < sizeof names[i] && names[i][j]; j++) {
            out[n++] = hex[names[i][j] >> 4];
            out[n++] = hex[names[i][j] & 15];
        }
        out[n++] = '"';
    }
    memcpy(out + n, "]}", 3);
    return send_json(r, out);
}

static bool wifi_busy(void)
{
    return scan_phase == WIFI_QUEUED || scan_phase == WIFI_WORKING ||
           join_phase == WIFI_QUEUED || join_phase == WIFI_WORKING;
}

static esp_err_t post_home_scan(httpd_req_t *r)
{
    bool ok = ap_request(r);
    portENTER_CRITICAL(&wifi_lock);
    ok = ok && !wifi_busy() && join_phase != WIFI_READY && join_phase != WIFI_STORE_FAILED;
    if (ok) scan_phase = WIFI_QUEUED;
    portEXIT_CRITICAL(&wifi_lock);
    return send_json(r, ok ? "{\"ok\":1}" : "{\"ok\":0}");
}

static esp_err_t post_home_join(httpd_req_t *r)
{
    uint8_t buf[1 + sizeof(home_wifi_t)];
    int n = read_body(r, buf, sizeof buf);
    unsigned nl = n > 0 ? buf[0] : 0;
    int pl = n - 1 - (int)nl;
    bool ok = ap_request(r) && nl > 0 && nl <= sizeof pending_home.ssid && pl >= 8 && pl <= 63 &&
              !memchr(buf + 1, 0, nl);
    for (int i = 0; ok && i < pl; i++) ok = buf[1 + nl + i] >= 0x20 && buf[1 + nl + i] <= 0x7e;
    portENTER_CRITICAL(&wifi_lock);
    ok = ok && !wifi_busy() && join_phase != WIFI_READY && join_phase != WIFI_STORE_FAILED;
    if (ok) {
        pending_home = (home_wifi_t){0};
        memcpy(pending_home.ssid, buf + 1, nl);
        memcpy(pending_home.password, buf + 1 + nl, pl);
        join_phase = WIFI_QUEUED;
    }
    portEXIT_CRITICAL(&wifi_lock);
    return send_json(r, ok ? "{\"ok\":1}" : "{\"ok\":0}");
}

static void apply_wifi(void)
{
    // Apple 2.4GHz 規範：強制 20MHz 頻寬（HT40 在 iOS 易握手失敗）、純 CCMP 加密與 PMF capable；連線上限放寬並縮短閒置清理以相容 iOS 輪替 MAC
    wifi_config_t c = {
        .ap = {
            .channel = 6,
            .max_connection = 5,
            .beacon_interval = 100,
            .authmode = WIFI_AUTH_WPA2_PSK,
            .pairwise_cipher = WIFI_CIPHER_TYPE_CCMP,
            .pmf_cfg = {.capable = true, .required = false},
        },
    };
    memcpy(c.ap.ssid, ssid, strlen(ssid));
    c.ap.ssid_len = strlen(ssid);
    memcpy(c.ap.password, pass, strlen(pass));
    esp_err_t err = esp_wifi_set_config(WIFI_IF_AP, &c);
    if (err != ESP_OK) ESP_LOGE(TAG, "Wi-Fi 設定失敗：%s", esp_err_to_name(err));
    esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW_HT20);
    esp_wifi_set_inactive_time(WIFI_IF_AP, 60);
}

// 改密碼：先回覆網頁，稍後才在 wifi_task 套用（套用時所有連線會斷開）
static esp_err_t post_wifi(httpd_req_t *r)
{
    uint8_t buf[64];
    int n = read_body(r, buf, sizeof buf - 1);
    bool ok = ap_request(r) && n >= 8 && n <= 63;
    for (int i = 0; ok && i < n; i++) ok = buf[i] >= 0x20 && buf[i] <= 0x7E;
    if (ok) {
        nvs_handle_t h;
        ok = nvs_open("wifi", NVS_READWRITE, &h) == ESP_OK;
        if (ok) {
            buf[n] = 0;
            ok = nvs_set_str(h, "pass", (char *)buf) == ESP_OK && nvs_commit(h) == ESP_OK;
            nvs_close(h);
        }
        if (ok) {
            memcpy(pass, buf, n + 1);
            want_config = true;
            ESP_LOGI(TAG, "Wi-Fi 密碼已更改");
        }
    }
    return send_json(r, ok ? "{\"ok\":1}" : "{\"ok\":0}");
}

// 輸出模式：內容 "0" = Android、"1" = iOS。存好後回覆，稍後在 wifi_task 重新開機
static esp_err_t post_output(httpd_req_t *r)
{
    uint8_t buf[4];
    int n = read_body(r, buf, sizeof buf);
    bool ok = n == 1 && (buf[0] == '0' || buf[0] == '1');
    if (ok && (buf[0] == '1') != usb_ios()) {
        ok = app_set_ios(buf[0] == '1');
        if (ok) want_restart = true;
    }
    return send_json(r, ok ? "{\"ok\":1}" : "{\"ok\":0}");
}

// USB 序號：內容 "0" = 固定、"1" = 每次插電換一個。存好後重新開機
static esp_err_t post_fresh(httpd_req_t *r)
{
    unsigned option = (uintptr_t)r->user_ctx;
    uint8_t buf[4];
    int n = read_body(r, buf, sizeof buf);
    bool ok = n == 1 && (buf[0] == '0' || buf[0] == '1');
    if (option >= ID_COUNT) ok = false;
    if (ok && (buf[0] == '1') != !!(app_usb_options() & ID_BIT(option))) {
        ok = app_set_usb_option(option, buf[0] == '1');
        if (ok) want_restart = true;
    }
    return send_json(r, ok ? "{\"ok\":1}" : "{\"ok\":0}");
}

// 墊底手指位置：「x,y」，遊戲畫面比例 0..1
static esp_err_t post_dummy(httpd_req_t *r)
{
    char buf[32];
    int n = read_body(r, (uint8_t *)buf, sizeof buf - 1);
    float x, y;
    bool ok = n > 0;
    if (ok) { buf[n] = 0; ok = sscanf(buf, "%f,%f", &x, &y) == 2 && x >= 0 && x <= 1 && y >= 0 && y <= 1; }
    if (ok) ok = app_set_dummy((uint16_t)(x * 65535 + .5f), (uint16_t)(y * 65535 + .5f));
    return send_json(r, ok ? "{\"ok\":1}" : "{\"ok\":0}");
}

// iOS 三指防卡視角抬手檔位（毫秒）：0（關閉）、12、18（預設）、28、45
static esp_err_t post_retap(httpd_req_t *r)
{
    char buf[16];
    int n = read_body(r, (uint8_t *)buf, sizeof buf - 1);
    int ms = -1;
    bool ok = n > 0;
    if (ok) { buf[n] = 0; ok = sscanf(buf, "%d", &ms) == 1 && ms >= 0 && ms <= 255; }
    if (ok) ok = app_set_retap((uint8_t)ms);
    return send_json(r, ok ? "{\"ok\":1}" : "{\"ok\":0}");
}

// 輪盤擬真風格與細調參數：「style」或「style,游走%,偏角°,不規則度%,速度%,斜跑±°,延遲抬手ms,曲線算法,速度隨機%」
static esp_err_t post_joy(httpd_req_t *r)
{
    char buf[64];
    int n = read_body(r, (uint8_t *)buf, sizeof buf - 1);
    int st = -1, v[8];
    bool ok = n > 0;
    if (ok) {
        buf[n] = 0;
        int cnt = sscanf(buf, "%d,%d,%d,%d,%d,%d,%d,%d,%d", &st, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]);
        if (cnt == 9 && st >= 0 && st <= 255) {
            uint16_t cfg[8];
            for (int i = 0; i < 8; i++) cfg[i] = v[i] < 0 ? 0 : v[i] > 5000 ? 5000 : (uint16_t)v[i];
            ok = app_set_joy_cfg(EDIT_WEB, (uint8_t)st, cfg) != 0;
        } else if (cnt == 1 && st >= 0 && st <= 255) {
            ok = app_set_joy_cfg(EDIT_WEB, (uint8_t)st, NULL) != 0;
        } else {
            ok = false;
        }
    }
    return send_json(r, ok ? "{\"ok\":1}" : "{\"ok\":0}");
}

static esp_err_t post_off(httpd_req_t *r)
{
    want_off = true;
    return send_json(r, "{\"ok\":1}");
}

// ---------------------------------------------------------------- 燈和 BOOT 鍵

static rmt_channel_handle_t led_ch[2];
static rmt_encoder_handle_t led_enc;

static void led_init(void)
{
    // WS2812：10MHz 計時，0 = 高 0.4us 低 0.8us，1 = 高 0.8us 低 0.4us
    const rmt_bytes_encoder_config_t e = {
        .bit0 = {.level0 = 1, .duration0 = 4, .level1 = 0, .duration1 = 8},
        .bit1 = {.level0 = 1, .duration0 = 8, .level1 = 0, .duration1 = 4},
        .flags.msb_first = 1,
    };
    if (rmt_new_bytes_encoder(&e, &led_enc) != ESP_OK) return;
    for (int i = 0; i < 2; i++) {
        const rmt_tx_channel_config_t c = {.gpio_num = LED_GPIO[i], .clk_src = RMT_CLK_SRC_DEFAULT,
                                           .resolution_hz = 10 * 1000 * 1000, .mem_block_symbols = 48, .trans_queue_depth = 2};
        if (rmt_new_tx_channel(&c, &led_ch[i]) == ESP_OK) rmt_enable(led_ch[i]);
        else led_ch[i] = NULL;
    }
}

static void led(bool blue)
{
    const uint8_t grb[3] = {0, 0, blue ? 40 : 0};
    const rmt_transmit_config_t t = {0};
    for (int i = 0; i < 2; i++) {
        if (!led_ch[i]) continue;
        rmt_transmit(led_ch[i], led_enc, grb, sizeof grb, &t);
        rmt_tx_wait_all_done(led_ch[i], 50);
    }
}

static bool net_init(void);

static void set_join_phase(wifi_phase_t phase)
{
    portENTER_CRITICAL(&wifi_lock);
    join_phase = phase;
    portEXIT_CRITICAL(&wifi_lock);
}

static bool wifi_set(bool on, wifi_mode_t mode)
{
    if (on == wifi_on) return true;
    if (on) {
        if (!net_init() || esp_wifi_set_mode(mode) != ESP_OK) return false;
        if (mode == WIFI_MODE_AP) apply_wifi();
    }
    esp_err_t err = on ? esp_wifi_start() : esp_wifi_stop();
    if (err != ESP_OK) { ESP_LOGE(TAG, "Wi-Fi %s失敗：%s", on ? "打開" : "關閉", esp_err_to_name(err)); return false; }
    if (on) {
        esp_wifi_set_ps(WIFI_PS_NONE);
        if (mode == WIFI_MODE_AP) esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW_HT20);
        esp_wifi_set_max_tx_power(TX_POWER);
        live_mode = mode;
    } else {
        atomic_store(&home_ip, 0);
        atomic_store(&scan_done, false);
        portENTER_CRITICAL(&wifi_lock);
        scan_phase = join_phase = WIFI_IDLE;
        pending_home = (home_wifi_t){0};
        portEXIT_CRITICAL(&wifi_lock);
    }
    wifi_on = on;
    led(on);
    if (on && mode == WIFI_MODE_AP) ESP_LOGI(TAG, "配網熱點 %s： http://192.168.4.1/CHY.html", ssid);
    else if (!on) ESP_LOGI(TAG, "Wi-Fi 已關閉");
    return true;
}

static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == IP_EVENT) {
        if (id == IP_EVENT_STA_GOT_IP) atomic_store(&home_ip, ((ip_event_got_ip_t *)data)->ip_info.ip.addr);
        else if (id == IP_EVENT_STA_LOST_IP) atomic_store(&home_ip, 0);
    } else if (id == WIFI_EVENT_SCAN_DONE) atomic_store(&scan_done, true);
    else if (id == WIFI_EVENT_STA_DISCONNECTED) atomic_store(&home_ip, 0);
}

static bool enable_sta(void)
{
    if (live_mode != WIFI_MODE_AP) return true;
    if (esp_wifi_set_mode(WIFI_MODE_APSTA) != ESP_OK) return false;
    live_mode = WIFI_MODE_APSTA;
    return true;
}

static void fall_back_to_ap(void)
{
    if (live_mode == WIFI_MODE_STA) {
        if (wifi_set(false, WIFI_MODE_NULL)) wifi_set(true, WIFI_MODE_AP);
    } else if (live_mode == WIFI_MODE_APSTA && esp_wifi_set_mode(WIFI_MODE_AP) == ESP_OK) {
        live_mode = WIFI_MODE_AP;
    }
    atomic_store(&home_ip, 0);
    set_join_phase(WIFI_FAILED);
}

static void finish_scan(void)
{
    static wifi_ap_record_t records[SCAN_MAX];
    uint16_t count = SCAN_MAX;
    bool ok = esp_wifi_scan_get_ap_records(&count, records) == ESP_OK;
    portENTER_CRITICAL(&wifi_lock);
    scan_count = 0;
    for (unsigned i = 0; ok && i < count; i++) {
        wifi_auth_mode_t a = records[i].authmode;
        if (!records[i].ssid[0] || (a != WIFI_AUTH_WPA2_PSK && a != WIFI_AUTH_WPA_WPA2_PSK &&
                                   a != WIFI_AUTH_WPA3_PSK && a != WIFI_AUTH_WPA2_WPA3_PSK)) continue;
        unsigned j = 0;
        while (j < scan_count && strncmp((const char *)scan_names[j], (const char *)records[i].ssid, 32)) j++;
        if (j == scan_count) memcpy(scan_names[scan_count++], records[i].ssid, 32);
    }
    scan_phase = ok ? WIFI_READY : WIFI_FAILED;
    portEXIT_CRITICAL(&wifi_lock);
}

static uint32_t scan_at, join_at;
static home_wifi_t joining;
static bool persist_join;

static void start_home_join(const home_wifi_t *net, bool persist)
{
    wifi_config_t c = {.sta = {.threshold.authmode = WIFI_AUTH_WPA2_PSK, .sae_pwe_h2e = WPA3_SAE_PWE_BOTH}};
    memcpy(c.sta.ssid, net->ssid, sizeof net->ssid);
    memcpy(c.sta.password, net->password, sizeof net->password);
    joining = *net;
    persist_join = persist;
    join_at = now_ms();
    atomic_store(&home_ip, 0);
    set_join_phase(WIFI_WORKING);
    if (!enable_sta() || esp_wifi_set_config(WIFI_IF_STA, &c) != ESP_OK || esp_wifi_connect() != ESP_OK) fall_back_to_ap();
}

static void wifi_open(void)
{
    if (!wifi_on) used();
    if (!saved_home.ssid[0]) wifi_set(true, WIFI_MODE_AP);
    else if (wifi_set(true, WIFI_MODE_STA)) start_home_join(&saved_home, false);
    else wifi_set(true, WIFI_MODE_AP);
}

static void wifi_reset(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open("wifi", NVS_READWRITE, &h);
    if (err == ESP_OK) {
        esp_err_t home = nvs_erase_key(h, "home"), ap = nvs_erase_key(h, "pass");
        err = nvs_commit(h);
        nvs_close(h);
        if (err == ESP_OK && home != ESP_ERR_NVS_NOT_FOUND) err = home;
        if (err == ESP_OK && ap != ESP_ERR_NVS_NOT_FOUND) err = ap;
    }
    saved_home = (home_wifi_t){0};
    strcpy(pass, DEFAULT_PASS);
    used();
    if (wifi_set(false, WIFI_MODE_NULL)) wifi_set(true, WIFI_MODE_AP);
    ESP_LOGI(TAG, "Wi-Fi 設定初始化：%s", esp_err_to_name(err));
}

// 所有開關都在這裡做，避免網頁、按鍵和逾時同時去開關 Wi-Fi
static void wifi_task(void *arg)
{
    unsigned low = 0;
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(20));
        if (gpio_get_level(BOOT_GPIO) == 0) {
            if (low < 250 && ++low == 250) wifi_reset();
        } else if (low) {
            if (low >= 2 && low < 250) {
                if (wifi_on) wifi_set(false, WIFI_MODE_NULL);
                else wifi_open();
            }
            low = 0;
        }
        if (want_on) { want_on = false; wifi_open(); }
        if (want_off) { want_off = false; vTaskDelay(pdMS_TO_TICKS(300)); wifi_set(false, WIFI_MODE_NULL); }
        if (want_config) { want_config = false; vTaskDelay(pdMS_TO_TICKS(300)); apply_wifi(); }
        if (want_restart) {
            ESP_LOGI(TAG, "設定改了，重新開機（熱點會自動打開）");
            vTaskDelay(pdMS_TO_TICKS(500));         // 先讓回覆送出去
            wifi_resume = RESUME_MAGIC;
            usb_disconnect();
            vTaskDelay(pdMS_TO_TICKS(300));
            esp_restart();
        }
        if (!wifi_on) continue;
        const uint32_t last = atomic_load(&last_use_ms);
        if ((int32_t)(now_ms() - last) >= IDLE_OFF_MS) {
            ESP_LOGI(TAG, "Wi-Fi 5 分鐘未收到設定網頁請求");
            wifi_set(false, WIFI_MODE_NULL);
            continue;
        }
        portENTER_CRITICAL(&wifi_lock);
        wifi_phase_t scan = scan_phase, join = join_phase;
        home_wifi_t candidate;
        if (scan == WIFI_QUEUED) scan_phase = WIFI_WORKING;
        if (join == WIFI_QUEUED) { candidate = pending_home; pending_home = (home_wifi_t){0}; }
        portEXIT_CRITICAL(&wifi_lock);
        if (scan == WIFI_QUEUED) {
            atomic_store(&scan_done, false);
            scan_at = now_ms();
            if (!enable_sta() || esp_wifi_scan_start(NULL, false) != ESP_OK) {
                portENTER_CRITICAL(&wifi_lock);
                scan_phase = WIFI_FAILED;
                portEXIT_CRITICAL(&wifi_lock);
            }
        } else if (scan == WIFI_WORKING) {
            if (atomic_exchange(&scan_done, false)) finish_scan();
            else if (now_ms() - scan_at > JOIN_MS) {
                esp_wifi_scan_stop();
                esp_wifi_clear_ap_list();
                portENTER_CRITICAL(&wifi_lock);
                scan_phase = WIFI_FAILED;
                portEXIT_CRITICAL(&wifi_lock);
            }
        }
        if (join == WIFI_QUEUED) start_home_join(&candidate, true);
        else if (join == WIFI_WORKING) {
            esp_ip4_addr_t ip = {.addr = atomic_load(&home_ip)};
            if (ip.addr) {
                bool ok = true;
                if (persist_join) {
                    nvs_handle_t h;
                    ok = nvs_open("wifi", NVS_READWRITE, &h) == ESP_OK;
                    if (ok) {
                        ok = nvs_set_blob(h, "home", &joining, sizeof joining) == ESP_OK && nvs_commit(h) == ESP_OK;
                        nvs_close(h);
                    }
                    if (ok) saved_home = joining;
                }
                set_join_phase(ok ? WIFI_READY : WIFI_STORE_FAILED);
                ESP_LOGI(TAG, "家庭 Wi-Fi 網址：http://" IPSTR "/CHY.html", IP2STR(&ip));
            } else if (now_ms() - join_at >= JOIN_MS) fall_back_to_ap();
        } else if ((join == WIFI_READY || join == WIFI_STORE_FAILED) && !atomic_load(&home_ip)) {
            if (join == WIFI_READY && saved_home.ssid[0]) start_home_join(&saved_home, false);
            else fall_back_to_ap();
        }
    }
}

#define TRY(x) do { esp_err_t e_ = (x); if (e_ != ESP_OK) { ESP_LOGE(TAG, "%s：%s", #x, esp_err_to_name(e_)); return false; } } while (0)

// 第一次按 BOOT 才啟動 Wi-Fi 和網頁伺服器：平常打遊戲時 Wi-Fi 驅動完全不載入
static bool net_init(void)
{
    static bool ready, failed;
    if (ready || failed) return ready;
    failed = true;                          // Wi-Fi 出問題只關掉網頁功能，不影響映射；失敗後不再重試
    TRY(esp_netif_init());
    TRY(esp_event_loop_create_default());
    ap_netif = esp_netif_create_default_wifi_ap();
    esp_netif_t *sta_netif = esp_netif_create_default_wifi_sta();
    if (!ap_netif || !sta_netif) { ESP_LOGE(TAG, "建立網路介面失敗"); return false; }
    TRY(esp_netif_set_hostname(sta_netif, ssid));
    wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
    TRY(esp_wifi_init(&ic));
    TRY(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    TRY(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, NULL));
    TRY(esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, NULL));
    const httpd_uri_t uris[] = {
        {.uri = "/CHY.html", .method = HTTP_GET, .handler = get_html},
        {.uri = "/profile.js", .method = HTTP_GET, .handler = get_js},
        {.uri = "/hand.js", .method = HTTP_GET, .handler = get_hand_js},
        {.uri = "/api/hand", .method = HTTP_GET, .handler = get_hand},
        {.uri = "/api/hand", .method = HTTP_POST, .handler = post_hand},
        {.uri = "/api/profile", .method = HTTP_GET, .handler = get_profile},
        {.uri = "/api/profile", .method = HTTP_POST, .handler = post_profile},
        {.uri = "/api/configs", .method = HTTP_GET, .handler = get_configs},
        {.uri = "/api/config/create", .method = HTTP_POST, .handler = post_config_create},
        {.uri = "/api/config/rename", .method = HTTP_POST, .handler = post_config_name},
        {.uri = "/api/config/select", .method = HTTP_POST, .handler = post_config_select},
        {.uri = "/api/config/delete", .method = HTTP_POST, .handler = post_config_delete},
        {.uri = "/api/config/save", .method = HTTP_POST, .handler = post_config_save},
        {.uri = "/api/config/model", .method = HTTP_GET, .handler = get_config_model},
        {.uri = "/api/config/model", .method = HTTP_POST, .handler = post_config_model},
        {.uri = "/api/poll", .method = HTTP_GET, .handler = get_poll},
        {.uri = "/api/info", .method = HTTP_GET, .handler = get_info},
        {.uri = "/api/wifi", .method = HTTP_POST, .handler = post_wifi},
        {.uri = "/api/wifi/home", .method = HTTP_GET, .handler = get_home_wifi},
        {.uri = "/api/wifi/home", .method = HTTP_POST, .handler = post_home_join},
        {.uri = "/api/wifi/scan", .method = HTTP_POST, .handler = post_home_scan},
        {.uri = "/api/wifi/off", .method = HTTP_POST, .handler = post_off},
        {.uri = "/api/output", .method = HTTP_POST, .handler = post_output},
        {.uri = "/api/dummy", .method = HTTP_POST, .handler = post_dummy},
        {.uri = "/api/retap", .method = HTTP_POST, .handler = post_retap},
        {.uri = "/api/joy", .method = HTTP_POST, .handler = post_joy},
        {.uri = "/api/pair", .method = HTTP_POST, .handler = post_fresh, .user_ctx = (void *)ID_PAIR},
        {.uri = "/api/rename", .method = HTTP_POST, .handler = post_fresh, .user_ctx = (void *)ID_PRODUCT},
        {.uri = "/api/fresh", .method = HTTP_POST, .handler = post_fresh, .user_ctx = (void *)ID_SERIAL},
        {.uri = "/api/maker", .method = HTTP_POST, .handler = post_fresh, .user_ctx = (void *)ID_MAKER},
        {.uri = "/api/iface", .method = HTTP_POST, .handler = post_fresh, .user_ctx = (void *)ID_INTERFACE},
        {.uri = "/api/revision", .method = HTTP_POST, .handler = post_fresh, .user_ctx = (void *)ID_REVISION},
    };
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.core_id = 0;
    cfg.stack_size = 6144;
    cfg.max_uri_handlers = sizeof uris / sizeof uris[0];
    cfg.max_open_sockets = 8;               // iOS Safari 對同主機最多同時開 6 條連線，留餘裕防 Keep-Alive 被提前踢斷
    cfg.lru_purge_enable = true;
    httpd_handle_t srv;
    TRY(httpd_start(&srv, &cfg));
    for (size_t i = 0; i < sizeof uris / sizeof uris[0]; i++) TRY(httpd_register_uri_handler(srv, &uris[i]));
    httpd_register_err_handler(srv, HTTPD_404_NOT_FOUND, not_found);
    failed = false;
    ready = true;
    return true;
}

void web_start(void)
{
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    snprintf(ssid, sizeof ssid, "CHY-%02X%02X", mac[4], mac[5]);
    strcpy(pass, DEFAULT_PASS);
    nvs_handle_t h;
    if (nvs_open("wifi", NVS_READONLY, &h) == ESP_OK) {
        size_t len = sizeof pass;
        if (nvs_get_str(h, "pass", pass, &len) != ESP_OK) strcpy(pass, DEFAULT_PASS);
        len = sizeof saved_home;
        if (nvs_get_blob(h, "home", &saved_home, &len) != ESP_OK || len != sizeof saved_home) saved_home = (home_wifi_t){0};
        nvs_close(h);
    }

    const gpio_config_t boot = {.pin_bit_mask = 1ULL << BOOT_GPIO, .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE};
    gpio_config(&boot);
    led_init();
    led(false);
    const bool resume = wifi_resume == RESUME_MAGIC && esp_reset_reason() == ESP_RST_SW;
    wifi_resume = 0;
    xTaskCreatePinnedToCore(wifi_task, "wifi_btn", 6144, NULL, 3, NULL, 0);   // Wi-Fi 和網頁伺服器在這裡第一次初始化
    if (resume) want_on = true;
    ESP_LOGI(TAG, "按 BOOT 打開 Wi-Fi 熱點 %s 調整鍵位", ssid);
}
