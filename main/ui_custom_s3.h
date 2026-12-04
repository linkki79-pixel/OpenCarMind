/* The optional custom-PID screen on the original 172x320 S3 dashboard.
 * Presentation only: does not acquire measurements or modify configuration. */
#pragma once
#include "lvgl.h"
#include "status.h"
#include "custom_pids.h"

#define UI_CUSTOM_MAX_AGE_MS 15000u
typedef struct {
    lv_obj_t *title, *note;
    lv_obj_t *name[CUSTOM_PID_MAX], *value[CUSTOM_PID_MAX];
} ui_custom_s3_t;

void ui_custom_s3_build(ui_custom_s3_t *view,lv_obj_t *screen,uint32_t accent,uint32_t muted,uint32_t text);
void ui_custom_s3_refresh(ui_custom_s3_t *view,const obd_values_t *obd,bool live,uint32_t now_ms,
                          uint32_t muted,uint32_t text,uint32_t estimate);
bool ui_custom_s3_fuel_fresh(const obd_values_t *obd,bool live,uint32_t now_ms);
