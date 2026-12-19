#pragma once
#include "tusb.h"

#if (CFG_TUD_NCM != 1 && CFG_TUD_ECM_RNDIS != 1) || CFG_TUD_CDC != 1
#error "Enable one TinyUSB net interface (NCM or ECM/RNDIS) and one CDC ACM interface"
#endif
