#pragma once
// Dynamically sized UTF-8 values used by Java settings and profiles.
struct StringSetting { const char *label; char *value; char *saved; bool secret,changed; };
extern "C" bool W_string(void *window,void *gui,StringSetting *);
extern "C" void R_string(void *visitor,const char *name,StringSetting *);
extern "C" bool string_setting_input(void *gui,int key,const unsigned char *chars);
extern "C" void string_setting_cancel();
extern "C" bool string_setting_assign(char **target,const char *value);
