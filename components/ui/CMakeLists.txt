idf_component_register(SRCS "ui.c" "ui_fmt.c" "ui_flag.c" "ui_flags_img.c"
                            "ui_font_cov.c" "ui_font_cjk_14.c" "ui_font_cjk_12.c" "lcd.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES esp_driver_ledc esp_driver_spi esp_lcd
                                     esp_timer lvgl__lvgl)
