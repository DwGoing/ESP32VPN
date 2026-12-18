#pragma once
#include "tusb.h"

#if CFG_TUD_NCM != 1 || CFG_TUD_CDC != 1
#error "Enable one TinyUSB NCM and one CDC ACM interface"
#endif
