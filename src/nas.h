#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "cJSON.h"
#ifdef __cplusplus
extern "C" {
#endif
void nas_init(void);
void nas_start(void);
cJSON *nas_status(void);
bool nas_configure(const cJSON *json, char *error, size_t len);
void nas_manual_begin(void);
void nas_manual_end(bool accepted);
bool nas_enabled(void);
bool nas_sleep_blocked(void);
#ifdef __cplusplus
}
#endif
