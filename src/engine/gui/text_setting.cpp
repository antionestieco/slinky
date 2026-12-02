#include "slinky/newmod.h"
#include "slinky/gui_state.h"
#include "slinky/text_setting.h"
#include "slinky/gui_palette.h"
struct cJSON;
struct VisitText{cJSON *json;int mode;unsigned char failed;};
FN(cJSON *,cjson_get_object_item,(const cJSON *,const char *));
FN(char *,cjson_get_string_value,(const cJSON *));
FN(cJSON *,cjson_add_string_to_object,(cJSON *,const char *,const char *));
static void copy(char *to,const char *from){unsigned i=0;if(from)for(;i<100&&from[i];++i)to[i]=from[i];to[i]=0;}
extern "C" void R_text(void *visitor,const char *name,TextSetting *s){
 auto v=(VisitText *)visitor;if(v->failed)return;
 switch(v->mode){
 case 0:{const char *text=cjson_get_string_value(cjson_get_object_item(v->json,name));copy(s->value,text?text:s->saved);break;}
 case 1:v->failed|=cjson_add_string_to_object(v->json,name,s->value)==nullptr;break;
 case 2:copy(s->saved,s->value);break;
 case 3:copy(s->value,s->saved);break;
 }
}
struct R{float x,y,w,h;};struct Color{float r,g,b,a;};
FN(R,add_cell,(GuiState *,float));
FN(bool,clicked_inside_r_frame,(GuiState *,R));
FN(bool,dragged_item_is,(GuiState *,void *));
FN(void,start_dragging_item_b,(GuiState *,void *,void *));
FN(char *,take_dragged_item,(GuiState *));
FN(void,nvg_FontSize,(void *,float));
FN(void,nvg_FillColor,(void *,Color *));
FN(void,draw_rect_rounded,(void *,const R *,float));
FN(float,draw_text,(void *,R,int,int,const char *));
FN(void,nvg_Save,(void *));
FN(void,nvg_Restore,(void *));
FN(void,nvgIntersectScissor,(void *,float,float,float,float));
FN(void,set_profile_dirty,(unsigned char));
static void text_filter(char *buf,char c,void *){unsigned n=0;while(n<100&&buf[n])++n;if((unsigned char)c>=32&&n<100){buf[n]=c;buf[n+1]=0;}}
FN(bool,mouse_over_rect_r,(GuiState *,R));
extern "C" void W_text(void *window,void *gui,TextSetting *s){
 auto g=(GuiState *)gui;
 W_label(g,window,s->label);R rect=add_cell(g,28.0f);
 if(clicked_inside_r_frame(g,rect)){start_dragging_item_b(g,(void *)text_filter,s);copy(g->edit_text,s->value);}
 bool active=dragged_item_is(g,s);void *nvg=*(void **)window;
 const GuiPalette *pal=gui_palette();
 Color bg={pal->text_field_bg.r,pal->text_field_bg.g,pal->text_field_bg.b,1.0f};nvg_FillColor(nvg,&bg);draw_rect_rounded(window,&rect,6.0f);
 Color ink={pal->text_field_text.r,pal->text_field_text.g,pal->text_field_text.b,1.0f};nvg_FillColor(nvg,&ink);nvg_FontSize(nvg,14.0f);
 R inner=rect;inner.x+=8;inner.w-=16;
 const char *text=active?g->edit_text:s->value;
 nvg_Save(nvg);nvgIntersectScissor(nvg,inner.x,inner.y,inner.w,inner.h);
 draw_text(window,inner,0,0,text[0]?text:(active?"Type, then press Enter":"Click to edit"));
 nvg_Restore(nvg);
 if(active && g->edit_confirmed){const char *v=take_dragged_item(g);if(v){copy(s->value,v);set_profile_dirty(1);}}
}

extern "C" bool text_setting_allows_empty(GuiState *g){return g->edit_char_filter==(void *)text_filter;}

