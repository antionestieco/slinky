#include <cassert>
#include <cmath>
#include <cstdio>
#include "slinky/engine.h"
#include "slinky/gui_state.h"
#include "../src/engine/gui/slider_track.inl"
static bool typed_mode=true;static const char *entry;
extern "C" unsigned char clicked_inside_r_frame(GuiState *,R16g){return 0;}
extern "C" void start_dragging_item_b(GuiState *,void *,void *){}
extern "C" bool dragged_item_is(GuiState *,void *){return typed_mode;}
extern "C" const char *take_dragged_item(GuiState *){return entry;}
extern "C" void numeric_text_filter(char *,char){}
extern "C" float libc_roundf(float x){return std::round(x);}
extern "C" const float tenth_b=.1f;
extern "C" const double factor_0_1_in_gui_controls=.1;
static float edit(const char *text,float value,float step=0,float mult=0){GuiState g={};g.click_capture=1;R16g r={0,0,100,20};unsigned char active=1;entry=text;draw_slider_track(&g,&r,&r,0,1,step,mult,&active,&value);return value;}
int main(){
    assert(edit("1000000",.25f)==1000000);
    assert(edit("-200",.25f)==-200);
    assert(edit("600",.25f,0,100)==6);
    assert(std::fabs(edit("1.26",.25f,.1f)-1.3f)<.0001f);
    assert(edit("999999999999999999999999999999999999999999999999999999999999",.25f)==.25f);
    assert(edit(nullptr,.25f)==.25f);
    typed_mode=false;GuiState g={};g.click_capture=1;R16g r={0,0,100,20};unsigned char a=1;float v=.25f;
    g.mouse_scene.x=200;draw_slider_track(&g,&r,&r,0,1,0,0,&a,&v);assert(v==1);
    g.mouse_scene.x=-200;draw_slider_track(&g,&r,&r,0,1,0,0,&a,&v);assert(v==0);
    puts("Slider checks passed: typed out-of-range, negatives, scale, step, huge input rejection, incomplete edit, drag bounds.");
}
