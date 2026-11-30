#pragma once
#include "esp_http_server.h"
void lan_register(httpd_handle_t server);
void lan_start(void);
esp_err_t lan_portal(httpd_req_t *req);
esp_err_t lan_fallback(httpd_req_t *req);
