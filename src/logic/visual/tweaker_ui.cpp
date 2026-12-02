#include "slinky/newmod.h"
#include "slinky/gui_state.h"
#include <nanovg.h>
extern "C" char java_natives_world_module_manager[], gui_state_block[];
extern "C" unsigned char gui_gui_open, mod_overlay_dirty;
extern "C" ModDesc hud_editor_module;
extern "C" NumSetting hud_overlay_x = {{}, "Mod Overlay X", "%.1f%%", .1f, 0, 0, 100, 100, 0};
extern "C" NumSetting hud_overlay_y = {{}, "Mod Overlay Y", "%.1f%%", .1f, 0, 0, 100, 0, 0};
extern "C" NumSetting hud_notify_x = {{}, "Notifications X", "%.1f%%", .1f, 0, 0, 100, 0, 0};
extern "C" NumSetting hud_notify_y = {{}, "Notifications Y", "%.1f%%", .1f, 0, 0, 100, 0, 0};
static BoolSetting editing = {{}, "Edit HUD (Escape to finish)", 0, {}};
static BoolSetting hidden[128];
static ModDesc *hidden_mod[128];
static unsigned hidden_count;
static bool same(const char *a,const char *b) { while (*a && *a == *b) { ++a; ++b; } return *a == *b; }
static void catalog() {
    struct List { ModDesc **p; unsigned long long n; };
    auto l = (List *)java_natives_world_module_manager;
    if (!l->p || hidden_count) return;
    for (unsigned i=0;i<l->n && hidden_count<128;i++) {
        ModDesc *m=l->p[i];
        if (m == &hud_editor_module || same(m->name,"GUI")) continue;
        hidden_mod[hidden_count]=m;
        hidden[hidden_count].label=m->name;
        ++hidden_count;
    }
}
extern "C" bool tweaker_module_hidden(void *m) {
    for (unsigned i=0;i<hidden_count;i++) if (hidden_mod[i] == m) return hidden[i].value != 0;
    return false;
}
static const char *const categories[]={"Combat","Move","Visual","Block","Utility"};
static EnumSetting category={{},"Hide modules",5,categories,0,0,0,{}};
FN(void, set_profile_dirty,(unsigned char));
static void gui(void *g,void *w) {
    catalog();
    W_bool(w,g,&editing);
    W_label(g,w,"Positions");
    W_slider(w,g,&hud_overlay_x); W_slider(w,g,&hud_overlay_y);
    W_slider(w,g,&hud_notify_x); W_slider(w,g,&hud_notify_y);
    W_label(g,w,"Module visibility"); W_enumw(w,g,&category);
    for (unsigned i=0;i<hidden_count;i++) if (hidden_mod[i]->category == (unsigned)category.value) W_bool(w,g,&hidden[i]);
}
static void reg(void *v) {
    catalog();
    R_num(v,"overlay_x",&hud_overlay_x); R_num(v,"overlay_y",&hud_overlay_y);
    R_num(v,"notifications_x",&hud_notify_x); R_num(v,"notifications_y",&hud_notify_y);
    for (unsigned i=0;i<hidden_count;i++) R_bool(v,hidden_mod[i]->name,&hidden[i]);
}
// A passive settings module. Editing is active only with the click GUI open.
extern "C" ModDesc hud_editor_module={"HUD Editor","Moves HUD elements and hides module cards.",CAT_VISUAL,0,{}, {},gui,reg,nullptr};
struct Window { NVGcontext *nvg; double t; int w,h; float sw,sh,scale; };
FN(void,set_draw_color,(void *,int));
static int drag=-1;
static float dx,dy;
extern "C" bool tweaker_hud_input(int type,int key,unsigned char down) {
    if (!editing.value || !gui_gui_open) return false;
    if (type==2 && down && key==0x57) { editing.value=0; drag=-1; set_profile_dirty(1); return true; }
    return false;
}
extern "C" bool tweaker_hud_draw(void *v) {
    if (!editing.value || !gui_gui_open) { drag=-1; return false; }
    Window *w=(Window *)v;
    if (!w || !w->nvg || w->sw<=0 || w->sh<=0) return false;
    auto g=(GuiState *)gui_state_block;
    float mx=g->mouse_raw.x/w->scale, my=g->mouse_raw.y/w->scale;
    NumSetting *xs[2]={&hud_overlay_x,&hud_notify_x}, *ys[2]={&hud_overlay_y,&hud_notify_y};
    const char *labels[2]={"Mod Overlay","Notifications"};
    float widths[2]={180,300},heights[2]={130,42};
    // A right-anchored list and a left-anchored notification stack, matching their native layout.
    if (g->click_capture==0) drag=-1;
    set_draw_color(w,0);
    auto n=w->nvg;
    nvgSave(n); nvgResetTransform(n); nvgScale(n,w->scale,w->scale);
    nvgFontSize(n,14); nvgTextAlign(n,NVG_ALIGN_LEFT|NVG_ALIGN_TOP);
    for(int i=0;i<2;i++) {
        float x=xs[i]->value*.01f*w->sw-(i==0?widths[i]:-12), y=ys[i]->value*.01f*w->sh+(i==1?12:0);
        if (x<0)x=0; if(y<0)y=0;
        bool hover=mx>=x && mx<=x+widths[i] && my>=y && my<=y+heights[i];
        if (drag<0 && hover && g->click_capture==1 && !g->click_consumed) { drag=i; dx=mx-x; dy=my-y; g->click_consumed=1; }
        if (drag==i) {
            x=mx-dx; y=my-dy;
            if(x<0)x=0; if(x>w->sw-widths[i])x=w->sw-widths[i];
            if(y<0)y=0; if(y>w->sh-heights[i])y=w->sh-heights[i];
            xs[i]->value=(x+(i==0?widths[i]:-12))/w->sw*100;
            ys[i]->value=(y-(i==1?12:0))/w->sh*100;
            set_profile_dirty(1);
        }
        nvgBeginPath(n); nvgRoundedRect(n,x,y,widths[i],heights[i],8);
        nvgFillColor(n,nvgRGBAf(.08f,.08f,.08f,.8f)); nvgFill(n);
        nvgStrokeWidth(n,1.5f); nvgStrokeColor(n,nvgRGBAf(g->accent_color.r,g->accent_color.g,g->accent_color.b,hover||drag==i?1:.6f)); nvgStroke(n);
        nvgFillColor(n,nvgRGBAf(.87f,.87f,.87f,1)); nvgText(n,x+10,y+12,labels[i],0);
    }
    nvgFillColor(n,nvgRGBAf(.87f,.87f,.87f,1));
    nvgText(n,20,w->sh-30,"Drag to move. Press Escape to finish.",0);
    nvgRestore(n);
    g->click_consumed=g->click_capture;
    g->card_anim_start_time=w->t;
    return true;
}
// Notification title: a normal native text editor, saved with the notification settings (key "custom_name").
// Default "SLINKY".
#define NOTIFY_DEFAULT "SLINKY"
static char title[21]=NOTIFY_DEFAULT, remembered[21]=NOTIFY_DEFAULT;
static void copy_title(char *dst,const char *src) { unsigned i=0; for(;src && src[i] && i<20;i++) dst[i]=src[i]; dst[i]=0; }
extern "C" const char *tweaker_notification_name() { return title[0]?title:NOTIFY_DEFAULT; }
struct Rect { float x,y,w,h; };
FN(Rect,add_cell,(void *,float));
FN(float,draw_text,(void *,Rect,int,int,const char *));
FN(unsigned char,clicked_inside_r_frame,(GuiState *,Rect));
FN(void,start_dragging_item_b,(GuiState *,void *,void *));
FN(bool,dragged_item_is,(GuiState *,void *));
FN(const char *,take_dragged_item,(GuiState *));
FN(bool,mouse_over_rect_r,(GuiState *,Rect));
static void title_filter(char *buf,char ch) { unsigned n=0; while(buf[n]&&n<20)n++; if(n<20 && ch>=32 && ch<127){buf[n]=ch;buf[n+1]=0;} }
extern "C" void tweaker_notification_gui(void *gv,void *w) {
    auto g=(GuiState *)gv; Rect r=add_cell(g,24);
    bool active=dragged_item_is(g,title);
    if(active) { const char *s=take_dragged_item(g); if(s){copy_title(title,s);set_profile_dirty(1);active=false;} }
    draw_text(w,r,0,0,"Notification name"); r.x+=r.w*.5f; r.w*=.5f;
    draw_text(w,r,0,0,active?g->edit_text:tweaker_notification_name());
    if(clicked_inside_r_frame(g,r)){start_dragging_item_b(g,(void *)title_filter,title);copy_title(g->edit_text,title);}
}
struct cJSON; struct Visit { cJSON *json; int mode; unsigned char failed; };
FN(cJSON *,cjson_get_object_item,(const cJSON *,const char *));
FN(char *,cjson_get_string_value,(const cJSON *));
FN(cJSON *,cjson_add_string_to_object,(cJSON *,const char *,const char *));
extern "C" void tweaker_notification_reg(void *vv) {
    auto v=(Visit *)vv; if(v->failed)return;
    if(v->mode==0){const char *s=cjson_get_string_value(cjson_get_object_item(v->json,"custom_name"));copy_title(title,s?s:remembered);}
    if(v->mode==1)v->failed|=!cjson_add_string_to_object(v->json,"custom_name",title);
    if(v->mode==2)copy_title(remembered,title);
    if(v->mode==3)copy_title(title,remembered);
}
