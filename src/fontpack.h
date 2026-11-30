#pragma once
#include "esp_http_server.h"
#include <stdbool.h>
#include <stdint.h>
bool fontpack_ready(void);
void fontpack_register(httpd_handle_t server);
bool fontpack_begin(void);
bool fontpack_end(void);
void fontpack_landscape(bool enabled);
const char *fontpack_error(void);
void fontpack_text(uint8_t *fb,int fw,int fh,int x,int y,const char *text,int scale,int colour,int max_width,int max_lines);
void fontpack_rect(uint8_t *fb,int fw,int fh,int x,int y,int w,int h,int colour);
