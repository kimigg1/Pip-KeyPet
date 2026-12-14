#pragma once
#include "lvgl.h"
#include <stdbool.h>
#include <stdint.h>
void chat_open(lv_obj_t *scr);
void chat_close(void);
bool chat_button(int id);
bool chat_recording(void);
bool chat_pending(void);
void chat_audio(const int16_t *pcm, int n);
void chat_usb(const char *s, char *out, size_t cap);
const char *chat_draft(void);
