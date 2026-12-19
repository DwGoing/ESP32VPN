#pragma once
#include "tusb.h"

#if CFG_TUD_NCM != 1 || CFG_TUD_CDC != 1 || CFG_TUD_MSC != 0 || CFG_TUD_MTP != 0
#error "Enable exactly one TinyUSB CDC ACM (ITF 0..1) and one NCM (ITF 2..3) interface"
#endif
