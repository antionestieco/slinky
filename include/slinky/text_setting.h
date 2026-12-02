#pragma once
struct TextSetting { const char *label; char value[101]; char saved[101]; };
extern "C" void W_text(void *window,void *gui,TextSetting *s);
extern "C" void R_text(void *visitor,const char *name,TextSetting *s);
