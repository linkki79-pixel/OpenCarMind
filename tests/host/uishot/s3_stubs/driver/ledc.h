#pragma once
#include "esp_host.h"
#define LEDC_LOW_SPEED_MODE 0
#define LEDC_TIMER_10_BIT 10
#define LEDC_TIMER_0 0
#define LEDC_CHANNEL_0 0
#define LEDC_AUTO_CLK 0
typedef struct {int speed_mode,duty_resolution,timer_num,freq_hz,clk_cfg;} ledc_timer_config_t;
typedef struct {int gpio_num,speed_mode,channel,intr_type,timer_sel,duty,hpoint;} ledc_channel_config_t;
static inline esp_err_t ledc_timer_config(const ledc_timer_config_t *c){(void)c;return ESP_OK;}
static inline esp_err_t ledc_channel_config(const ledc_channel_config_t *c){(void)c;return ESP_OK;}
static inline esp_err_t ledc_set_duty(int mode,int channel,int duty){(void)mode;(void)channel;(void)duty;return ESP_OK;}
static inline esp_err_t ledc_update_duty(int mode,int channel){(void)mode;(void)channel;return ESP_OK;}
static inline esp_err_t ledc_stop(int mode,int channel,int idle){(void)mode;(void)channel;(void)idle;return ESP_OK;}
#define GPIO_MODE_OUTPUT 1
static inline void gpio_set_direction(int gpio,int mode){(void)gpio;(void)mode;}
static inline void gpio_set_level(int gpio,int level){(void)gpio;(void)level;}
static inline void gpio_hold_en(int gpio){(void)gpio;}
