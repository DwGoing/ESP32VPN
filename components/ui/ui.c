#include "ui.h"
#include "ui_flags_img.h"
#include "ui_fonts.h"
#include "lcd.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include <string.h>
#include <stdio.h>

#define TAG "ui"
enum {
    INK = 0x101f30,
    PANEL = 0x16293f,
    EDGE = 0x294057,
    PAPER = 0xf2f7ff,
    MUTED = 0x9fb6cd,
    MINT = 0x56e1bd,
    CYAN = 0x70d6ff,
    AMBER = 0xffc176,
};

typedef struct {
    lv_obj_t *obj;
    int color;
    char prev[96];
} slot_t;

typedef struct {
    lv_obj_t *img;
    ui_flag_t flag;
} flag_slot_t;

static ui_status_t (*status_read)(void);
static lv_obj_t *page_status;
static TaskHandle_t screen_task;

static slot_t st_state, st_uptime, st_dn_cap, st_dn_val, st_up_cap, st_up_val;
static slot_t st_node_meta, st_rtt, st_node_name, st_egress_k, st_egress_v;
static slot_t st_gproxy_k, st_gproxy_v;
static flag_slot_t st_node_flag;
static slot_t st_usb_k, st_usb_v, st_usb_addr;
static slot_t st_wifi_v, st_ap_ssid, st_ap_key, st_err;

esp_err_t ui_set_provider(ui_status_t (*status_fn)(void))
{
    if (!status_fn) return ESP_ERR_INVALID_ARG;
    if (screen_task) return ESP_ERR_INVALID_STATE;
    status_read = status_fn;
    return ESP_OK;
}

static lv_obj_t *make_page(void)
{
    lv_obj_t *p = lv_obj_create(lv_scr_act());
    lv_obj_remove_style_all(p);
    lv_obj_set_pos(p, 0, 0);
    lv_obj_set_size(p, 172, 320);
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    return p;
}

static void make_rule(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *line = lv_obj_create(parent);
    lv_obj_remove_style_all(line);
    lv_obj_set_pos(line, x, y);
    lv_obj_set_size(line, w, h);
    lv_obj_set_style_bg_color(line, lv_color_hex(EDGE), 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
    lv_obj_clear_flag(line, LV_OBJ_FLAG_SCROLLABLE);
}

static slot_t make_label(lv_obj_t *parent, int x, int y, int w, int h,
                         const lv_font_t *font, lv_text_align_t align, lv_label_long_mode_t mode)
{
    lv_obj_t *obj = lv_label_create(parent);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_text_font(obj, font, 0);
    lv_obj_set_style_text_align(obj, align, 0);
    lv_label_set_long_mode(obj, mode);
    lv_label_set_text(obj, "");
    return (slot_t){.obj = obj, .color = -1};
}

static void slot_set(slot_t *s, int color, const char *text)
{
    if (!text) text = "";
    if (s->color != color) {
        s->color = color;
        lv_obj_set_style_text_color(s->obj, lv_color_hex(color), 0);
    }
    if (strcmp(s->prev, text)) {
        snprintf(s->prev, sizeof s->prev, "%s", text);
        lv_label_set_text(s->obj, text);
    }
}

static void set_visible(lv_obj_t *obj, bool show)
{
    bool hidden = lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN);
    if (show && hidden) lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
    else if (!show && !hidden) lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

static flag_slot_t make_flag(lv_obj_t *parent, int x, int y)
{
    lv_obj_t *img = lv_img_create(parent);
    lv_obj_remove_style_all(img);
    lv_obj_set_pos(img, x, y);
    lv_obj_set_size(img, UI_FLAG_W, UI_FLAG_H);
    lv_obj_add_flag(img, LV_OBJ_FLAG_HIDDEN);
    return (flag_slot_t){.img = img, .flag = UI_FLAG_NONE};
}

static void node_row_set(flag_slot_t *fs, slot_t *lbl, int x, int y, int w, int h,
                         ui_flag_t flag, int color, const char *text)
{
    if (fs->flag != flag) {
        const lv_img_dsc_t *src = ui_flag_img(flag);
        if (src) {
            lv_img_set_src(fs->img, src);
            set_visible(fs->img, true);
            lv_obj_set_pos(lbl->obj, x + UI_FLAG_W + 4, y);
            lv_obj_set_size(lbl->obj, w - UI_FLAG_W - 4, h);
        } else {
            set_visible(fs->img, false);
            lv_obj_set_pos(lbl->obj, x, y);
            lv_obj_set_size(lbl->obj, w, h);
        }
        fs->flag = flag;
        lbl->prev[0] = '\0';
    }
    slot_set(lbl, color, text);
}

static void build_screen(void)
{
    page_status = make_page();

    // Status page
    st_state = make_label(page_status, 10, 10, 96, 24, &lv_font_montserrat_20,
                          LV_TEXT_ALIGN_LEFT, LV_LABEL_LONG_CLIP);
    st_uptime = make_label(page_status, 106, 16, 56, 15, &lv_font_montserrat_12,
                           LV_TEXT_ALIGN_RIGHT, LV_LABEL_LONG_CLIP);

    lv_obj_t *card = lv_obj_create(page_status);
    lv_obj_remove_style_all(card);
    lv_obj_set_pos(card, 8, 38);
    lv_obj_set_size(card, 156, 48);
    lv_obj_set_style_bg_color(card, lv_color_hex(PANEL), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(EDGE), 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 6, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    make_rule(card, 77, 6, 1, 36);
    st_dn_cap = make_label(card, 2, 5, 73, 15, &lv_font_montserrat_12,
                           LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_CLIP);
    st_dn_val = make_label(card, 2, 21, 73, 24, &lv_font_montserrat_20,
                           LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_CLIP);
    st_up_cap = make_label(card, 80, 5, 73, 15, &lv_font_montserrat_12,
                           LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_CLIP);
    st_up_val = make_label(card, 80, 21, 73, 24, &lv_font_montserrat_20,
                           LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_CLIP);
    slot_set(&st_dn_cap, MINT, "DN Mbps");
    slot_set(&st_up_cap, CYAN, "UP Mbps");

    st_node_meta = make_label(page_status, 8, 94, 96, 15, &lv_font_montserrat_12,
                              LV_TEXT_ALIGN_LEFT, LV_LABEL_LONG_CLIP);
    st_rtt = make_label(page_status, 104, 94, 60, 15, &lv_font_montserrat_12,
                        LV_TEXT_ALIGN_RIGHT, LV_LABEL_LONG_CLIP);
    st_node_flag = make_flag(page_status, 8, 113);
    st_node_name = make_label(page_status, 8, 112, 156, 20, &ui_font_cjk_14,
                              LV_TEXT_ALIGN_LEFT, LV_LABEL_LONG_DOT);
    st_egress_k = make_label(page_status, 8, 136, 76, 15, &lv_font_montserrat_12,
                             LV_TEXT_ALIGN_LEFT, LV_LABEL_LONG_CLIP);
    st_egress_v = make_label(page_status, 84, 136, 80, 15, &lv_font_montserrat_12,
                             LV_TEXT_ALIGN_RIGHT, LV_LABEL_LONG_CLIP);
    slot_set(&st_egress_k, MUTED, "EGRESS");

    st_gproxy_k = make_label(page_status, 8, 154, 76, 15, &lv_font_montserrat_12,
                             LV_TEXT_ALIGN_LEFT, LV_LABEL_LONG_CLIP);
    st_gproxy_v = make_label(page_status, 84, 154, 80, 15, &lv_font_montserrat_12,
                             LV_TEXT_ALIGN_RIGHT, LV_LABEL_LONG_CLIP);
    slot_set(&st_gproxy_k, MUTED, "PROXY");

    make_rule(page_status, 8, 174, 156, 1);

    st_usb_k = make_label(page_status, 8, 180, 100, 15, &lv_font_montserrat_12,
                          LV_TEXT_ALIGN_LEFT, LV_LABEL_LONG_CLIP);
    st_usb_v = make_label(page_status, 108, 180, 56, 15, &lv_font_montserrat_12,
                          LV_TEXT_ALIGN_RIGHT, LV_LABEL_LONG_CLIP);
    st_usb_addr = make_label(page_status, 8, 198, 156, 18, LV_FONT_DEFAULT,
                             LV_TEXT_ALIGN_LEFT, LV_LABEL_LONG_DOT);
    slot_set(&st_usb_k, MUTED, "USB VPN GW");

    make_rule(page_status, 8, 221, 156, 1);

    st_wifi_v = make_label(page_status, 8, 227, 156, 15, &lv_font_montserrat_12,
                           LV_TEXT_ALIGN_LEFT, LV_LABEL_LONG_CLIP);
    lv_label_set_recolor(st_wifi_v.obj, true);
    st_ap_ssid = make_label(page_status, 8, 245, 156, 19, &ui_font_cjk_12,
                            LV_TEXT_ALIGN_LEFT, LV_LABEL_LONG_DOT);
    st_ap_key = make_label(page_status, 8, 266, 156, 15, &lv_font_montserrat_12,
                           LV_TEXT_ALIGN_LEFT, LV_LABEL_LONG_DOT);

    st_err = make_label(page_status, 8, 286, 156, 19, &ui_font_cjk_12,
                        LV_TEXT_ALIGN_LEFT, LV_LABEL_LONG_DOT);
}

static void render(const ui_status_t *s)
{
    char up_buf[16], dn_buf[16], uptime_buf[16], rtt_buf[24], usb_addr[24];
    ui_format_mbps(s->up_mbps, up_buf, sizeof up_buf);
    ui_format_mbps(s->down_mbps, dn_buf, sizeof dn_buf);
    ui_format_uptime(s->uptime_s, uptime_buf, sizeof uptime_buf);
    ui_format_rtt(s->latency_ms, rtt_buf, sizeof rtt_buf);
    ui_format_usb_addr(s->usb_ip, s->proxy_port, usb_addr, sizeof usb_addr);

    int rtt_color = s->latency_ms > 0 ? MINT : (s->latency_ms < 0 ? AMBER : MUTED);
    const char *egress_text = s->wifi_egress ? "WI-FI" : "HOST";
    int egress_color = s->wifi_egress ? CYAN : MINT;
    ui_flag_t flag = *s->node_name ? ui_node_flag(s->node_name) : UI_FLAG_NONE;

    slot_set(&st_state, s->vpn_up ? MINT : AMBER,
             s->vpn_up ? "ONLINE" : s->ready ? "READY" : "OFFLINE");
    slot_set(&st_uptime, MUTED, uptime_buf);
    slot_set(&st_dn_val, PAPER, dn_buf);
    slot_set(&st_up_val, PAPER, up_buf);

    char node_meta[24];
    if (*s->node_type) snprintf(node_meta, sizeof node_meta, "NODE %s", s->node_type);
    else snprintf(node_meta, sizeof node_meta, "NODE");
    slot_set(&st_node_meta, MUTED, node_meta);
    slot_set(&st_rtt, rtt_color, rtt_buf);
    char node_buf[96];
    ui_format_node_name(s->node_name, node_buf, sizeof node_buf);
    const char *display_name = *node_buf ? node_buf : (*s->node_name ? s->node_name : "Select a node");
    node_row_set(&st_node_flag, &st_node_name, 8, 112, 156, 20, flag,
                 PAPER, display_name);
    slot_set(&st_egress_v, egress_color, egress_text);
    slot_set(&st_gproxy_v, s->gproxy ? MINT : MUTED, s->gproxy ? "ON" : "OFF");

    slot_set(&st_usb_v, s->usb_link ? MINT : AMBER, s->usb_link ? "UP" : "DOWN");
    slot_set(&st_usb_addr, PAPER, usb_addr);

    char wifi_plain[24], wifi_buf[64];
    ui_format_wifi_status(s->ap, s->sta_up, wifi_plain, sizeof wifi_plain);
    const char *sep = strstr(wifi_plain, " | ");
    if (sep) {
        snprintf(wifi_buf, sizeof wifi_buf, "#%06x %.*s# | #%06x %s#",
                 s->ap ? AMBER : MUTED, (int)(sep - wifi_plain), wifi_plain,
                 s->sta_up ? MINT : AMBER, sep + 3);
    } else {
        snprintf(wifi_buf, sizeof wifi_buf, "%s", wifi_plain);
    }
    slot_set(&st_wifi_v, MUTED, wifi_buf);
    char key_buf[24];
    snprintf(key_buf, sizeof key_buf, "KEY %s", *s->ap_key ? s->ap_key : "--");
    slot_set(&st_ap_ssid, PAPER, *s->ap_ssid ? s->ap_ssid : "--");
    slot_set(&st_ap_key, MUTED, key_buf);
    slot_set(&st_err, AMBER, s->last_error);
}

static void screen(void *arg)
{
    (void)arg;
    if (lcd_start() != ESP_OK) {
        ESP_LOGE(TAG, "screen unavailable");
        vTaskDelete(NULL);
        return;
    }
    lv_obj_set_style_bg_color(lv_scr_act(), lv_color_hex(INK), 0);
    lv_obj_clear_flag(lv_scr_act(), LV_OBJ_FLAG_SCROLLABLE);
    build_screen();

    uint32_t start = esp_timer_get_time() / 1000;
    uint32_t tick = start, refresh = start - 1000, report = start, peak_draw_us = 0;
    for (;;) {
        uint32_t now = esp_timer_get_time() / 1000;
        lv_tick_inc(now - tick);
        tick = now;
        if (now - refresh >= 1000) {
            refresh = now;
            ui_status_t status = status_read();
            render(&status);
            if (now - report >= 5000) {
                report = now;
                char up_buf[16], dn_buf[16], uptime_buf[16], wifi_buf[24];
                ui_format_mbps(status.up_mbps, up_buf, sizeof up_buf);
                ui_format_mbps(status.down_mbps, dn_buf, sizeof dn_buf);
                ui_format_uptime(status.uptime_s, uptime_buf, sizeof uptime_buf);
                ui_format_wifi_status(status.ap, status.sta_up, wifi_buf, sizeof wifi_buf);
                const char *fc = ui_flag_code(ui_node_flag(status.node_name));
                ESP_LOGI(TAG, "LVGL %d.%d.%d core=%d page=%d rtt=%d sta=%d ip=%s "
                         "usb=%d usb_ip=%s egress=%s gproxy=%d ap=%d ap_ssid=%s wifi=\"%s\" up=%s down=%s uptime=%s "
                         "vpn=%d ready=%d flush=%u type=%s flag=%s draw_us=%u",
                         LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR, LVGL_VERSION_PATCH,
                         xPortGetCoreID(), PAGE_STATUS, status.latency_ms, status.sta_up, status.ip,
                         status.usb_link, status.usb_ip, status.wifi_egress ? "wifi" : "host",
                         (int)status.gproxy, (int)status.ap, status.ap_ssid, wifi_buf,
                         up_buf, dn_buf, uptime_buf, status.vpn_up, status.ready,
                         lcd_completed(), status.node_type, *fc ? fc : "none",
                         (unsigned)peak_draw_us);
                peak_draw_us = 0;
            }
        }
        int64_t t0 = esp_timer_get_time();
        lv_timer_handler();
        uint32_t dt = (uint32_t)(esp_timer_get_time() - t0);
        if (dt > peak_draw_us) peak_draw_us = dt;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

void ui_screen_start(void)
{
    if (!status_read || screen_task) return;
    if (xTaskCreatePinnedToCore(screen, "screen", 8192, NULL, 3, &screen_task, 0) != pdPASS)
        ESP_LOGE(TAG, "screen task allocation failed");
}
