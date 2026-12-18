#include "lcd.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "lvgl.h"
#include <stdatomic.h>

#define TRY(expr) ESP_RETURN_ON_ERROR((expr), "lcd", #expr)
enum { WIDTH = 172, HEIGHT = 320, PIXELS = WIDTH * 16 };
static esp_lcd_panel_handle_t panel;
static lv_disp_draw_buf_t buffer;
static lv_disp_drv_t display;
static atomic_uint completed;

unsigned lcd_completed(void) { return atomic_load(&completed); }

static bool pixels_done(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *event, void *ctx)
{
    atomic_fetch_add(&completed, 1);
    lv_disp_flush_ready(ctx);
    return false;
}

static void draw(lv_disp_drv_t *drv, const lv_area_t *a, lv_color_t *pixels)
{
    if (esp_lcd_panel_draw_bitmap(panel, a->x1, a->y1, a->x2+1, a->y2+1, pixels) != ESP_OK) {
        ESP_LOGE("lcd", "SPI draw failed");
        lv_disp_flush_ready(drv);
    }
}

esp_err_t lcd_start(void)
{
    lv_init();
    lv_color_t *pixels = heap_caps_malloc(PIXELS * sizeof *pixels, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!pixels) return ESP_ERR_NO_MEM;
    lv_disp_draw_buf_init(&buffer, pixels, NULL, PIXELS);
    lv_disp_drv_init(&display);
    display.hor_res = WIDTH;
    display.ver_res = HEIGHT;
    display.draw_buf = &buffer;
    display.flush_cb = draw;
    const spi_bus_config_t bus = {
        .sclk_io_num = 40, .mosi_io_num = 45, .miso_io_num = -1,
        .quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = PIXELS * 2,
    };
    TRY(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));
    const esp_lcd_panel_io_spi_config_t spi = {
        .dc_gpio_num = 41, .cs_gpio_num = 42, .pclk_hz = 12000000,
        .lcd_cmd_bits = 8, .lcd_param_bits = 8, .spi_mode = 0, .trans_queue_depth = 10,
        .on_color_trans_done = pixels_done, .user_ctx = &display,
    };
    esp_lcd_panel_io_handle_t io;
    TRY(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &spi, &io));
    const esp_lcd_panel_dev_config_t config = {
        .reset_gpio_num = 39, .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR,
        .bits_per_pixel = 16, .data_endian = LCD_RGB_DATA_ENDIAN_LITTLE,
    };
    TRY(esp_lcd_new_panel_st7789(io, &config, &panel));
    TRY(esp_lcd_panel_reset(panel));
    TRY(esp_lcd_panel_init(panel));
    // Panel timings, RAM byte order and gamma from Waveshare 01_lcd_demo (219b25c).
    static const struct { uint8_t reg, size, bytes[14]; } setup[] = {
        {0xb0,2,{0,0xe8}}, {0xb2,5,{12,12,0,0x33,0x33}}, {0xb7,1,{0x75}},
        {0xbb,1,{0x1a}}, {0xc0,1,{0x80}}, {0xc2,2,{1,0xff}}, {0xc3,1,{0x13}},
        {0xc4,1,{0x20}}, {0xc6,1,{0x0f}}, {0xd0,2,{0xa4,0xa1}},
        {0xe0,14,{0xd0,13,20,13,13,9,0x38,0x44,0x4e,0x3a,0x17,0x18,0x2f,0x30}},
        {0xe1,14,{0xd0,9,15,8,7,20,0x37,0x44,0x4d,0x38,0x15,0x16,0x2c,0x2e}},
    };
    for (size_t i = 0; i < sizeof setup / sizeof *setup; ++i)
        TRY(esp_lcd_panel_io_tx_param(io, setup[i].reg, setup[i].bytes, setup[i].size));
    TRY(esp_lcd_panel_set_gap(panel, 34, 0));
    TRY(esp_lcd_panel_invert_color(panel, true));
    TRY(esp_lcd_panel_mirror(panel, true, false));
    TRY(esp_lcd_panel_disp_on_off(panel, true));
    if (!lv_disp_drv_register(&display)) return ESP_ERR_NO_MEM;
    const ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE, .timer_num = LEDC_TIMER_0,
        .duty_resolution = LEDC_TIMER_13_BIT, .freq_hz = 5000, .clk_cfg = LEDC_AUTO_CLK,
    };
    const ledc_channel_config_t light = {
        .gpio_num = 48, .speed_mode = LEDC_LOW_SPEED_MODE, .channel = LEDC_CHANNEL_0,
        .timer_sel = LEDC_TIMER_0, .duty = 4096,
    };
    TRY(ledc_timer_config(&timer));
    TRY(ledc_channel_config(&light));
    return ESP_OK;
}
