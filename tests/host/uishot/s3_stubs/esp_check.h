#pragma once
#include "esp_host.h"
#define ESP_RETURN_ON_ERROR(expr,tag,...) do { (void)(tag); esp_err_t e=(expr); if(e!=ESP_OK)return e; } while(0)
