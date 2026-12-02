// Frutiger Aero material adapted to OpenSlinky's native NanoVG GUI.
// Palette and material reference: Fusion+ Stitch menu/themeTokens.h, menuTheme.h, menuGlass.h.
// Translucent surfaces composite over the live game; no baked screenshot or opaque ice-blue board.
#include "slinky/newmod.h"
#include "slinky/aero_theme.h"
#include "slinky/gui_state.h"
#include <nanovg.h>

static const char *const theme_names[]={"Default","Frutiger Aero"};
extern "C" EnumSetting gui_theme_setting={{},"Theme",2,theme_names,0,0,0,{}};
static unsigned scope_depth,title_depth;
extern "C" char gui_state_block[];
static GuiColor saved_accent;
extern "C" void aero_scope_enter(){
    if(!scope_depth){
        auto g=(GuiState *)gui_state_block;saved_accent=g->accent_color;
        if(gui_theme_setting.value==1)g->accent_color=GuiColor{0,153.0f/255,197.0f/255,1};
    }
    ++scope_depth;
}
extern "C" void aero_scope_leave(){
    if(scope_depth && !--scope_depth)((GuiState *)gui_state_block)->accent_color=saved_accent;
}
extern "C" void aero_title_enter(){++title_depth;}
extern "C" void aero_title_leave(){if(title_depth)--title_depth;}
extern "C" bool aero_enabled(){return scope_depth && gui_theme_setting.value==1;}
static NVGcolor rgba(unsigned r,unsigned g,unsigned b,float a){return nvgRGBAf(r/255.0f,g/255.0f,b/255.0f,a);}
static float minf(float a,float b){return a<b?a:b;}
static float clamp(float x,float lo,float hi){return x<lo?lo:x>hi?hi:x;}
static void path(NVGcontext *n,float x,float y,float w,float h,float radius){nvgBeginPath(n);nvgRoundedRect(n,x,y,w,h,radius);}
static void fill(NVGcontext *n,float x,float y,float w,float h,float radius,NVGcolor c){path(n,x,y,w,h,radius);nvgFillColor(n,c);nvgFill(n);}
static void line(NVGcontext *n,float x,float y,float w,float h,float radius,NVGcolor c){path(n,x,y,w,h,radius);nvgStrokeWidth(n,1);nvgStrokeColor(n,c);nvgStroke(n);}
static void band(NVGcontext *n,float x,float y,float w,float h,float radius,float top,float height,float a0,float a1){
    nvgSave(n);nvgIntersectScissor(n,x,top,w,height);path(n,x,y,w,h,radius);
    nvgFillPaint(n,nvgLinearGradient(n,0,top,0,top+height,rgba(255,255,255,a0),rgba(255,255,255,a1)));nvgFill(n);nvgRestore(n);
}
extern "C" void aero_prepare_text(void *nv,float x,float y,const char *text,const char *end){
    if(!aero_enabled() || !text)return;
    auto n=(NVGcontext *)nv;
    if(title_depth){
        nvgSave(n);nvgFontBlur(n,3.0f);nvgFillColor(n,rgba(255,255,255,.92f));nvgText(n,x,y,text,end);nvgRestore(n);
    }
    // Deep navy taken from Stitch's Frutiger Aero token (0x173D50).
    nvgFillColor(n,rgba(23,61,80,1));
}
extern "C" void aero_backdrop(void *nv,float width,float height){
    auto n=(NVGcontext *)nv;
    // Keep the actual game visible. The glass board below provides the legibility tint.
    fill(n,0,0,width,height,0,rgba(12,45,61,.10f));
}
// kind: 0 module card, 1 main panel, 2 dock, 3 button/field, 4 selected dock tab.
extern "C" void aero_surface(void *nv,float x,float y,float w,float h,float radius,int kind,bool enabled,bool hovered){
    if(!aero_enabled() || w<=0 || h<=0)return;
    auto n=(NVGcontext *)nv;nvgSave(n);
    NVGcolor top=rgba(233,249,255,.59f),bottom=rgba(188,225,239,.36f);
    if(kind==1){top=rgba(197,229,240,.38f);bottom=rgba(151,218,226,.20f);}
    if(kind==2){top=rgba(220,248,255,.78f);bottom=rgba(118,200,224,.62f);}
    if(kind==3){top=rgba(249,254,255,.83f);bottom=rgba(184,224,240,.70f);}
    if(enabled || kind==4){top=rgba(227,255,255,.85f);bottom=rgba(113,214,239,.68f);}
    else if(hovered){top=rgba(238,253,255,.76f);bottom=rgba(162,221,243,.58f);}
    // Soft outer elevation. A transparent interior and bright inner rim make it read as glass.
    nvgBeginPath(n);nvgRoundedRect(n,x-8,y-4,w+16,h+16,radius+4);nvgRoundedRect(n,x,y,w,h,radius);nvgPathWinding(n,NVG_HOLE);
    nvgFillPaint(n,nvgBoxGradient(n,x,y+4,w,h,radius,16,rgba(10,58,82,.20f),rgba(10,58,82,0)));nvgFill(n);
    path(n,x,y,w,h,radius);nvgFillPaint(n,nvgLinearGradient(n,x,y,x,y+h,top,bottom));nvgFill(n);
    // Cards have a faint continuous sheen; the dock and controls keep the classic stronger gel shine.
    bool card=kind==0;
    if(card)band(n,x+1,y+1,w-2,h-2,radius-1,y+1,minf(h*.42f,32),.15f,0);
    else {
        float half=minf(h*.5f,44);
        band(n,x+1,y+1,w-2,h-2,radius-1,y+1,half,kind==1?.24f:.55f,kind==1?0:.14f);
    }
    float edge=enabled||kind==4?.88f:hovered?.72f:.40f;
    line(n,x+.5f,y+.5f,w-1,h-1,radius,rgba(21,120,164,edge));
    line(n,x+1.5f,y+1.5f,w-3,h-3,radius-1,rgba(255,255,255,kind==0?.50f:.70f));
    if(kind==4){
        fill(n,x+12,y+h-4,w-24,2,1,rgba(0,153,197,.8f));
    }
    nvgRestore(n);
}
extern "C" void aero_panel(void *nv,float x,float y,float w,float h){
    if(!aero_enabled())return;
    auto n=(NVGcontext *)nv;aero_surface(n,x,y,w,h,24,1,false,false);
    nvgSave(n);nvgIntersectScissor(n,x+4,y+4,w-8,h-8);
    // Two restrained shafts of light, with an aqua-green bounce at the foot of the glass.
    path(n,x+4,y+4,w-8,h-8,20);
    nvgFillPaint(n,nvgLinearGradient(n,x+w*.4f,y,x+w,y+h,rgba(255,255,255,.10f),rgba(255,255,255,0)));nvgFill(n);
    nvgBeginPath(n);nvgMoveTo(n,x+w*.64f,y+4);nvgLineTo(n,x+w*.70f,y+4);nvgLineTo(n,x+w*.30f,y+h*.6f);nvgLineTo(n,x+w*.24f,y+h*.6f);nvgClosePath(n);
    nvgFillPaint(n,nvgLinearGradient(n,x,y, x,y+h*.6f,rgba(255,255,255,.07f),rgba(255,255,255,0)));nvgFill(n);
    nvgBeginPath(n);nvgRoundedRect(n,x+4,y+h-100,w-8,96,20);
    nvgFillPaint(n,nvgLinearGradient(n,0,y+h-100,0,y+h,rgba(101,238,189,0),rgba(101,238,189,.05f)));nvgFill(n);
    const float bubbles[][3]={{36,40,16},{72,64,8},{100,28,12}};
    for(auto &b:bubbles){
        float cx=x+w-b[0],cy=y+h-b[1],r=b[2];
        nvgBeginPath(n);nvgCircle(n,cx,cy,r);nvgStrokeWidth(n,1);nvgStrokeColor(n,rgba(255,255,255,.17f));nvgStroke(n);
        nvgBeginPath(n);nvgCircle(n,cx-r*.3f,cy-r*.3f,r*.2f);nvgFillColor(n,rgba(255,255,255,.10f));nvgFill(n);
    }
    nvgRestore(n);
}
extern "C" void aero_switch(void *nv,float x,float y,float w,float h,float progress,bool hovered){
    auto n=(NVGcontext *)nv;float t=clamp(progress,0,1),radius=h*.5f;
    aero_surface(n,x,y,w,h,radius,3,t>.5f,hovered);
    nvgSave(n);
    float r=radius-2,cx=x+radius+t*(w-h),cy=y+radius;
    nvgBeginPath(n);nvgCircle(n,cx,cy+1,r);nvgFillColor(n,rgba(12,66,89,.22f));nvgFill(n);
    nvgBeginPath(n);nvgCircle(n,cx,cy,r);
    nvgFillPaint(n,nvgLinearGradient(n,cx,cy-r,cx,cy+r,rgba(255,255,255,1),rgba(191,226,242,1)));nvgFill(n);
    nvgStrokeWidth(n,1);nvgStrokeColor(n,rgba(35,112,145,.72f));nvgStroke(n);
    nvgRestore(n);
}
