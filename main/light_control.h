#pragma once
#include <stdbool.h>
#include "esp_err.h"

esp_err_t light_control_start(void (*set_output)(bool), int on_minute, int off_minute);
void light_control_time_ready(void);
