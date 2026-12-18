#pragma once
#include "lvgl.h"
#include "ui.h"

enum { UI_FLAG_W = 24, UI_FLAG_H = 16 };

const lv_img_dsc_t *ui_flag_img(ui_flag_t flag);
