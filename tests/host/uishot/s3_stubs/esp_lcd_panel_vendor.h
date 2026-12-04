#pragma once
#include "esp_host.h"
static inline esp_err_t esp_lcd_new_panel_st7789(esp_lcd_panel_io_handle_t i,const esp_lcd_panel_dev_config_t *c,esp_lcd_panel_handle_t *p)
{(void)i;(void)c;*p=NULL;return ESP_OK;}
static inline esp_err_t esp_lcd_panel_set_gap(esp_lcd_panel_handle_t p,int x,int y)
{(void)p;(void)x;(void)y;return ESP_OK;}
static inline esp_err_t esp_lcd_panel_invert_color(esp_lcd_panel_handle_t p,bool on)
{(void)p;(void)on;return ESP_OK;}
