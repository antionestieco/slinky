#include "slinky/newmod.h"
#include "slinky/gui_state.h"
#include "slinky/string_setting.h"
#include "slinky/gui_palette.h"
#include <nanovg.h>
FN(void *,libc_malloc,(unsigned long long));FN(void,libc_free,(void *));FN(unsigned long long,libc_strlen,(const char *));FN(void *,libc_memcpy_alt,(void *,const void *,unsigned long long));
struct Json;struct Visit{Json *json;int mode;unsigned char failed;};
FN(Json *,cjson_get_object_item,(const Json *,const char *));FN(char *,cjson_get_string_value,(const Json *));FN(Json *,cjson_add_string_to_object,(Json *,const char *,const char *));
FN(GuiCell,add_cell,(GuiState *,float));FN(bool,clicked_inside_r_frame,(GuiState *,GuiCell));FN(void,set_profile_dirty,(unsigned char));
static GuiState *editing_gui;static StringSetting *editing;static char *buffer;static unsigned long long length,capacity;
extern "C" bool string_setting_assign(char **target,const char *value){if(!value)value="";auto n=libc_strlen(value);char *fresh=(char *)libc_malloc(n+1);if(!fresh)return false;libc_memcpy_alt(fresh,value,n+1);libc_free(*target);*target=fresh;return true;}
extern "C" void string_setting_cancel(){if(editing_gui&&editing_gui->input_mode==5)editing_gui->input_mode=0;editing_gui=nullptr;editing=nullptr;libc_free(buffer);buffer=nullptr;length=capacity=0;}
extern "C" bool string_setting_input(void *gui,int key,const unsigned char *chars){auto g=(GuiState *)gui;if(g!=editing_gui||g->input_mode!=5)return false;
 if(key==0x57||key==1){string_setting_cancel();return key!=1;}
 if(key==0x55){if(editing&&string_setting_assign(&editing->value,buffer)){editing->changed=true;set_profile_dirty(1);string_setting_cancel();}return true;}
 if(key==0x53){if(length){do{--length;}while(length&&((unsigned char)buffer[length]&0xc0)==0x80);buffer[length]=0;}return true;}
 unsigned n=0;while(n<4&&chars&&chars[n])++n;if(!n||chars[0]<32)return true;
 if(length+n+1>capacity){unsigned long long next=capacity?capacity*2:128;if(next<length+n+1)next=length+n+1;char *fresh=(char *)libc_malloc(next);if(!fresh)return true;if(length)libc_memcpy_alt(fresh,buffer,length);libc_free(buffer);buffer=fresh;capacity=next;}
 libc_memcpy_alt(buffer+length,chars,n);length+=n;buffer[length]=0;return true;
}
#ifndef SLINKY_STRING_INPUT_TEST
FN(bool,mouse_over_rect_r,(GuiState *,GuiCell));
// The Default-look palette (gui_palette.cpp). A test build that links this file without it gets the fallback: the name
// falls back to string_setting_palette_none and the field keeps its built-in colours (the Default palette's values).
extern "C" const GuiPalette *string_setting_palette();
extern "C" const GuiPalette *string_setting_palette_none(){return nullptr;}
#pragma comment(linker,"/alternatename:string_setting_palette=string_setting_palette_none")
static NVGcolor field_rgb(const GuiColor &c){NVGcolor n;n.r=c.r;n.g=c.g;n.b=c.b;n.a=1.0f;return n;}
extern "C" bool W_string(void *window,void *gui,StringSetting *s){auto g=(GuiState *)gui;if(editing_gui==g&&g->input_mode!=5)string_setting_cancel();
 GuiCell rect;
 W_label(g,window,s->label);rect=add_cell(g,28);
 if(clicked_inside_r_frame(g,rect)){string_setting_cancel();if(string_setting_assign(&buffer,s->value)){editing=s;editing_gui=g;length=libc_strlen(buffer);capacity=length+1;g->input_mode=5;}}
 auto nvg=(NVGcontext *)*(void **)window;nvgSave(nvg);nvgBeginPath(nvg);nvgRoundedRect(nvg,rect.x,rect.y,rect.w,rect.h,6);const GuiPalette *pal=string_setting_palette();nvgFillColor(nvg,pal?field_rgb(pal->field_bg):nvgRGBA(20,31,46,255));nvgFill(nvg);nvgIntersectScissor(nvg,rect.x+8,rect.y,rect.w-16,rect.h);nvgFontSize(nvg,14);nvgTextAlign(nvg,NVG_ALIGN_LEFT|NVG_ALIGN_MIDDLE);nvgFillColor(nvg,pal?field_rgb(pal->field_text):nvgRGB(224,235,255));const char *value=editing==s?buffer:s->value;if(!value)value="";char masked[81];if(s->secret&&*value){unsigned n=0;while(value[n]&&n<80){masked[n]='*';++n;}masked[n]=0;value=masked;}nvgText(nvg,rect.x+8,rect.y+rect.h*.5f,*value?value:editing==s?"Type, then press Enter":"Click to edit",nullptr);nvgRestore(nvg);bool changed=s->changed;s->changed=false;return changed;
}
#endif
extern "C" void R_string(void *visitor,const char *name,StringSetting *s){auto v=(Visit *)visitor;if(v->failed)return;switch(v->mode){case 0:{const char *value=cjson_get_string_value(cjson_get_object_item(v->json,name));v->failed|=!string_setting_assign(&s->value,value?value:s->saved);s->changed=true;break;}case 1:v->failed|=cjson_add_string_to_object(v->json,name,s->value?s->value:"")==nullptr;break;case 2:v->failed|=!string_setting_assign(&s->saved,s->value);break;case 3:v->failed|=!string_setting_assign(&s->value,s->saved);s->changed=true;break;}}
