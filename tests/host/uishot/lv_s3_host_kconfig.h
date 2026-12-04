/* Host-only: a 64-bit LVGL object contains wider pointers than the ESP32.
 * Keep allocation accounting enabled; give the renderer a larger pool and
 * turn assertions into a process failure rather than a spinning MCU halt. */
#pragma once
#include "lv_host_kconfig.h"
#include <stdlib.h>
#define LV_MEM_SIZE (128 * 1024)
#define LV_ASSERT_HANDLER abort();
#define LV_USE_LOG 1
#define LV_LOG_PRINTF 1
#undef CONFIG_LV_FONT_DEFAULT_MONTSERRAT_16
#define CONFIG_LV_FONT_DEFAULT_MONTSERRAT_14 1
