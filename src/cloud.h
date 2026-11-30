#pragma once
#include "esp_http_server.h"
#include <stdbool.h>
void cloud_init(void);
void cloud_start(void);
void cloud_register(httpd_handle_t server);
void cloud_manual_begin(void);
void cloud_manual_end(bool accepted);
bool cloud_enabled(void);
