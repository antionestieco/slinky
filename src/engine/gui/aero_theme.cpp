// Frutiger Aero material adapted to OpenSlinky's native NanoVG GUI.
// Palette and material reference: Fusion+ Stitch menu/themeTokens.h, menuTheme.h, menuGlass.h.
// Translucent surfaces composite over the live game; no baked screenshot or opaque ice-blue board.
#include "slinky/newmod.h"
#include "slinky/aero_theme.h"
#include "slinky/gui_state.h"
#include <nanovg.h>
#include "slinky/gui_palette.h"

// Saved by name (visit_choice_setting). "Frutiger Aero" keeps index 1 because the HUD and world code test value==1; a
// saved name this build does not have falls back to index 0.
// The original look "Default" and Frutiger Aero.
// 2.. are the Stitch colour themes (gui_palette.h): palettes over the Default look.
static const char *const theme_names[]={"Default","Frutiger Aero",GUI_PALETTE_NAMES};
#define THEME_PALETTE_BASE 2
extern "C" EnumSetting gui_theme_setting={{},"Theme",sizeof(theme_names)/sizeof(theme_names[0]),theme_names,0,0,0,{}};
// GUI > Theme accent: on (default) = Frutiger Aero and the Stitch themes draw with their own accent; off = the Accent color
// setting everywhere. The saved accent setting is never changed either way.
extern "C" BoolSetting gui_theme_accent_setting={{},"Theme accent",1,{}};
static bool theme_accent(){return gui_theme_accent_setting.value!=0;}
static unsigned scope_depth,title_depth;
static int gui_palette_index_raw(){unsigned v=gui_theme_setting.value;return v>=THEME_PALETTE_BASE && v<gui_theme_setting.count?(int)(v-THEME_PALETTE_BASE):-1;}
static bool enabled_card;
extern "C" void aero_card_enter(bool on){enabled_card=on;}
extern "C" void aero_card_leave(){enabled_card=false;}
extern "C" char gui_state_block[];
static GuiColor saved_accent;
extern "C" void aero_scope_enter(){
    if(!scope_depth){
        auto g=(GuiState *)gui_state_block;saved_accent=g->accent_color;
        if(!theme_accent()){}
        else if(gui_theme_setting.value==1)g->accent_color=GuiColor{0,153.0f/255,197.0f/255,1};
        // a Stitch theme that owns its accent sets it for this frame; the accent setting itself is not changed
        else if(const GuiPalette *p=gui_palette_at(gui_palette_index_raw()))if(p->owns_accent)g->accent_color=p->accent;
    }
    ++scope_depth;
}
// The Stitch theme the Default look draws with while the GUI frame is drawn (aero_scope_enter .. leave), or -1.
extern "C" int gui_palette_index(){return scope_depth?gui_palette_index_raw():-1;}
// Theme picker swatches: accent, panel, text of theme option i (the theme's own colours), and light = panel brighter
// than text (matches every Stitch palette's light flag). Themes that leave the accent alone show the accent setting.
static float lum2(const GuiColor &c){return .2126f*c.r*c.r+.7152f*c.g*c.g+.0722f*c.b*c.b;}
extern "C" bool gui_theme_list(const void *items){return items==(const void *)theme_names;}
extern "C" bool gui_theme_preview(const void *items,unsigned long long i,GuiColor sw[3],bool *light){
    if(!gui_theme_list(items) || i>=(unsigned long long)gui_theme_setting.count)return false;
    GuiColor user=scope_depth?saved_accent:((GuiState *)gui_state_block)->accent_color;
    const GuiPalette *p=i>=THEME_PALETTE_BASE?gui_palette_at((int)(i-THEME_PALETTE_BASE)):gui_palette_default();
    if(i==1){   // Frutiger Aero: its accent, the glass board tint and the navy ink (surface_t / aero_prepare_text)
        sw[0]=theme_accent()?GuiColor{0,153.0f/255,197.0f/255,1}:user;sw[1]=GuiColor{197.0f/255,229.0f/255,240.0f/255,1};sw[2]=GuiColor{23.0f/255,61.0f/255,80.0f/255,1};
        *light=true;return true;
    }
    if(!p)return false;
    sw[0]=p->owns_accent&&theme_accent()?p->accent:user;sw[1]=p->card;sw[2]=p->text;
    *light=lum2(p->card)>lum2(p->text);
    return true;
}
// HUD toasts (Notifications): the selected Stitch theme's card, text, danger and accent colours, also outside the GUI
// frame where gui_palette() is the Default palette. accent.a is 0 when the theme leaves the accent alone. False when no
// Stitch theme is selected (Default and Frutiger Aero keep their own toast look).
extern "C" bool gui_theme_hud_colors(GuiColor out[4]){
    const GuiPalette *p=gui_palette_at(gui_palette_index_raw());if(!p)return false;
    out[0]=p->card;out[1]=p->text;out[2]=p->danger;out[3]=p->owns_accent&&theme_accent()?p->accent:GuiColor{0,0,0,0};return true;
}
extern "C" void aero_scope_leave(){
    if(scope_depth && !--scope_depth)((GuiState *)gui_state_block)->accent_color=saved_accent;
}
extern "C" void aero_title_enter(){++title_depth;}
extern "C" void aero_title_leave(){if(title_depth)--title_depth;}
extern "C" bool aero_title_active(){return title_depth!=0;}
extern "C" void tweaker_aero_frost(void *,float,float,float,float,float);
static unsigned hud_depth;static bool tint_on;static float tint_r,tint_g,tint_b;
extern "C" bool aero_enabled(){return (scope_depth||hud_depth) && gui_theme_setting.value==1;}
extern "C" bool aero_hud_on(){return gui_theme_setting.value==1;}
extern "C" void aero_hud_enter(){++hud_depth;}
extern "C" void aero_hud_leave(){if(hud_depth)--hud_depth;}
extern "C" void aero_text_tint(float r,float g,float b,bool on){tint_on=on;tint_r=r;tint_g=g;tint_b=b;}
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
// One Segoe UI face per NanoVG context (the GUI and the HUD can draw through different contexts in the same frame; the file
// is read once per context, never per draw). A context that fails to load is remembered as -1 and not retried.
struct FontSlot{void *ctx;int id;};
static FontSlot font_slots[8];
static void use_segoe(NVGcontext *n){
    FontSlot *slot=0;
    for(auto &f:font_slots){if(f.ctx==n){slot=&f;break;}}
    if(!slot){
        for(auto &f:font_slots){if(!f.ctx){slot=&f;break;}}
        if(!slot)return;   // more contexts than expected: keep the game's own font rather than load repeatedly
        slot->ctx=n;slot->id=nvgCreateFont(n,"aero-segoe-ui","C:/Windows/Fonts/segoeui.ttf");
    }
    if(slot->id>=0)nvgFontFaceId(n,slot->id);
}
extern "C" void aero_apply_font(void *nv){if(aero_enabled())use_segoe((NVGcontext *)nv);}
extern "C" void aero_prepare_text(void *nv,float x,float y,const char *text,const char *end){
    if(!aero_enabled() || !text)return;
    auto n=(NVGcontext *)nv;
    use_segoe(n);
    if(title_depth){
        nvgSave(n);nvgFontBlur(n,2.4f);nvgFillColor(n,rgba(255,255,255,.55f));nvgText(n,x,y,text,end);nvgFontBlur(n,.8f);nvgFillColor(n,rgba(255,255,255,.35f));nvgText(n,x,y,text,end);nvgRestore(n);
    }
    // Deep navy taken from Stitch's Frutiger Aero token (0x173D50).
    if(tint_on)nvgFillColor(n,nvgRGBAf(tint_r,tint_g,tint_b,1));
    else nvgFillColor(n,title_depth||enabled_card?rgba(23,61,80,1):rgba(61,94,114,1));
}
extern "C" void aero_backdrop(void *nv,float width,float height){
    auto n=(NVGcontext *)nv;
    // Keep the actual game visible. The glass board below provides the legibility tint.
    fill(n,0,0,width,height,0,rgba(31,52,70,.30f));
}
// kind: 0 module card, 1 main panel, 2 dock, 3 button/field, 4 selected dock tab.
static void surface_t(void *nv,float x,float y,float w,float h,float radius,int kind,float on_t,float hover_t,float mouse_x);
extern "C" void aero_surface(void *nv,float x,float y,float w,float h,float radius,int kind,bool enabled,bool hovered){
    surface_t(nv,x,y,w,h,radius,kind,enabled?1.0f:0.0f,hovered?1.0f:0.0f,-1);
}
// Per-card animation state (hover light and enabled fade), keyed by module address.
struct CardAnim{const void *key;float on,hover;};
static CardAnim card_anims[128];
extern "C" void aero_card_surface(void *nv,const void *key,float x,float y,float w,float h,bool enabled,bool hovered,float speed,float mouse_x){
    if(!aero_enabled())return;
    CardAnim *a=0;
    for(auto &c:card_anims)if(c.key==key){a=&c;break;}
    if(!a){for(auto &c:card_anims)if(!c.key){a=&c;break;}
        if(!a)a=&card_anims[((unsigned long long)key>>4)&127];
        a->key=key;a->on=enabled?1.0f:0.0f;a->hover=0;}
    float k1=clamp(speed*.45f,0,1),k2=clamp(speed*.30f,0,1);   // ~110 ms hover, ~170 ms enabled (Windows 7 fades)
    a->hover+=((hovered?1.0f:0.0f)-a->hover)*k1;
    a->on+=((enabled?1.0f:0.0f)-a->on)*k2;
    surface_t(nv,x,y,w,h,8,0,a->on,a->hover,hovered?mouse_x:-1);
}
static NVGcolor mix(NVGcolor a,NVGcolor b,float t){return nvgLerpRGBA(a,b,clamp(t,0,1));}
static void surface_t(void *nv,float x,float y,float w,float h,float radius,int kind,float on_t,float hover_t,float mouse_x){
    if(!aero_enabled() || w<=0 || h<=0)return;
    bool enabled=on_t>.5f,hovered=hover_t>.5f;
    auto n=(NVGcontext *)nv;nvgSave(n);
    // Pale cards mask high-frequency world geometry, preserving readable ink over any scene.
    if(kind==0)radius=8;
    if(kind==1)radius=14;
    if(kind==2)radius=minf(radius,10);
    // Real glass (Stitch: see-through base + sky tint): the frosted world shows through every surface.
    NVGcolor top=rgba(240,250,254,.85f),bottom=rgba(224,242,249,.81f);
    if(kind==1){top=rgba(197,229,240,.40f);bottom=rgba(197,229,240,.38f);}
    if(kind==2){top=rgba(240,251,255,.80f);bottom=rgba(98,171,211,.88f);}
    if(kind==3){top=rgba(246,252,255,.88f);bottom=rgba(199,224,237,.86f);}
    // Windows 7 list-item hover (#FAFBFD -> #EBF3FD, light aero blue) fades in; "selected" is the saturated aqua.
    {NVGcolor ht=rgba(250,252,255,.92f),hb=rgba(214,236,252,.88f);
     if(kind!=3&&kind!=4&&kind!=2){top=mix(top,ht,hover_t);bottom=mix(bottom,hb,hover_t);}
     else if(kind==3&&hover_t>0){top=mix(top,rgba(234,246,254,.98f),hover_t);bottom=mix(bottom,rgba(190,228,250,.98f),hover_t);}}
    if(kind==4){top=rgba(194,234,252,.93f);bottom=rgba(114,188,230,.95f);}
    else if(kind==3){if(on_t>0){top=mix(top,rgba(197,234,250,.99f),on_t);bottom=mix(bottom,rgba(176,225,244,.99f),on_t);}}
    else if(kind!=2){top=mix(top,rgba(194,234,252,.90f),on_t);bottom=mix(bottom,rgba(114,188,230,.92f),on_t);}
    // Soft outer elevation. A transparent interior and bright inner rim make it read as glass.
    nvgBeginPath(n);nvgRoundedRect(n,x-8,y-4,w+16,h+16,radius+4);nvgRoundedRect(n,x,y,w,h,radius);nvgPathWinding(n,NVG_HOLE);
    nvgFillPaint(n,nvgBoxGradient(n,x,y+4,w,h,radius,10,rgba(10,58,82,.10f),rgba(10,58,82,0)));nvgFill(n);
    if(kind==1 || kind==2)tweaker_aero_frost(n,x,y,w,h,radius);
    path(n,x,y,w,h,radius);nvgFillPaint(n,nvgLinearGradient(n,x,y,x,y+h,top,bottom));nvgFill(n);
    // Cards have a faint continuous sheen; the dock and controls keep the classic stronger gel shine.
    bool card=kind==0;
    if(card){
        band(n,x+1,y+1,w-2,h-2,radius-1,y+1,minf(h*.48f,34),.24f+.02f*on_t,.02f);
        path(n,x+1,y+1,w-2,h-2,radius-1);   // soft light bounce along the foot (Stitch AeroGloss), stronger when selected
        nvgFillPaint(n,nvgLinearGradient(n,x,y+h*.62f,x,y+h,rgba(214,246,255,0),rgba(214,246,255,.16f+.10f*on_t)));nvgFill(n);
        if(mouse_x>=0&&hover_t>.01f){   // Windows 7 style light following the pointer
            float cx=mouse_x<x+8?x+8:mouse_x>x+w-8?x+w-8:mouse_x;
            nvgSave(n);path(n,x+1,y+1,w-2,h-2,radius-1);
            nvgFillPaint(n,nvgRadialGradient(n,cx,y+h*.62f,4,w*.34f,rgba(255,255,255,.55f*hover_t),rgba(255,255,255,0)));nvgFill(n);nvgRestore(n);
        }
    }
    else {
        float half=minf(h*.5f,44);
        band(n,x+1,y+1,w-2,h-2,radius-1,y+1,half,kind==1?.10f:.34f,kind==1?0:.08f);
    }
    float edge=kind==4?.92f:.26f+(.92f-.26f)*on_t;edge+=(.95f-edge)*hover_t*(1-on_t);
    line(n,x+.5f,y+.5f,w-1,h-1,radius,kind==4?rgba(19,115,181,edge):mix(mix(rgba(22,104,140,edge*1.1f),rgba(88,160,208,edge),hover_t),rgba(19,115,181,edge),on_t));
    line(n,x+1.5f,y+1.5f,w-3,h-3,radius-1,rgba(255,255,255,kind==0?.85f:.65f));
    if(kind==4){
        for(int i=3;i>=1;--i){float g=i*1.5f;fill(n,x+12-g,y+h-5-g,w-24+2*g,3+2*g,2+g,rgba(124,255,255,.14f));}   // aqua glow
        fill(n,x+12,y+h-5,w-24,3,1.5f,rgba(0,155,210,1));
    }
    nvgRestore(n);
}
extern "C" void aero_panel(void *nv,float x,float y,float w,float h){
    if(!aero_enabled())return;
    auto n=(NVGcontext *)nv;aero_surface(n,x,y,w,h,14,1,false,false);
    // Stitch AeroSky colors, composited gently over the frosted shell.
    path(n,x+1,y+1,w-2,h-2,13);nvgFillPaint(n,nvgLinearGradient(n,x,y,x,y+h,rgba(226,247,255,.62f),rgba(34,176,230,.58f)));nvgFill(n);
    // Aero glass frame: dark hairline outside, bright hairline inside, like a Windows 7 window border.
    line(n,x-.5f,y-.5f,w+1,h+1,15,rgba(6,28,48,.55f));
    line(n,x+2.5f,y+2.5f,w-5,h-5,12,rgba(255,255,255,.35f));
    // Aurora (Windows Vista header glow + the flowing Aero swooshes of the reference art): a green-aqua light pooling at the
    // top centre and soft white ribbons sweeping up across the glass. Drawn under the cards, so they read in the margins
    // and faintly through the translucent cards.
    nvgSave(n);nvgIntersectScissor(n,x+1,y+1,w-2,h-2);
    path(n,x,y,w,h*.55f,14);
    nvgFillPaint(n,nvgRadialGradient(n,x+w*.5f,y-h*.04f,w*.04f,w*.58f,rgba(150,255,210,.34f),rgba(150,255,210,0)));nvgFill(n);
    path(n,x,y,w,h*.40f,14);
    nvgFillPaint(n,nvgRadialGradient(n,x+w*.30f,y+h*.04f,w*.02f,w*.40f,rgba(255,255,255,.26f),rgba(255,255,255,0)));nvgFill(n);
    {
        // {vertical offset, thickness, brightness}
        const float ribbons[][3]={{.00f,46.f,.20f},{.10f,26.f,.15f},{.22f,64.f,.11f}};
        for(auto &rb:ribbons){
            float o=rb[0],th=rb[1];
            float x0=x-30,x3=x+w+30;
            nvgBeginPath(n);
            nvgMoveTo(n,x0,y+h*(.80f+o));
            nvgBezierTo(n,x+w*.30f,y+h*(.46f+o),x+w*.62f,y+h*(.98f+o),x3,y+h*(.26f+o));
            nvgLineTo(n,x3,y+h*(.26f+o)+th*.5f);
            nvgBezierTo(n,x+w*.62f,y+h*(.98f+o)+th,x+w*.30f,y+h*(.46f+o)+th,x0,y+h*(.80f+o)+th*.7f);
            nvgClosePath(n);
            NVGpaint pt=nvgLinearGradient(n,x0,0,x3,0,rgba(255,255,255,0),rgba(255,255,255,0));
            pt.innerColor=rgba(255,255,255,rb[2]);pt.outerColor=rgba(255,255,255,0);
            pt=nvgLinearGradient(n,x0,y,x3,y+h*.2f,rgba(255,255,255,0),rgba(255,255,255,rb[2]));
            nvgFillPaint(n,pt);nvgFill(n);
            nvgBeginPath(n);
            nvgMoveTo(n,x0,y+h*(.80f+o));
            nvgBezierTo(n,x+w*.30f,y+h*(.46f+o),x+w*.62f,y+h*(.98f+o),x3,y+h*(.26f+o));
            nvgStrokeWidth(n,1);nvgStrokeColor(n,rgba(255,255,255,rb[2]*1.6f));nvgStroke(n);
        }
    }
    nvgRestore(n);
    // Diagonal glass reflections (the classic Aero sheen), kept faint so they never cross readable text.
    nvgSave(n);nvgIntersectScissor(n,x+1,y+1,w-2,h-2);
    nvgBeginPath(n);nvgMoveTo(n,x,y);nvgLineTo(n,x+w*.62f,y);nvgLineTo(n,x,y+h*.34f);nvgClosePath(n);
    nvgFillPaint(n,nvgLinearGradient(n,x,y,x+w*.3f,y+h*.12f,rgba(255,255,255,.17f),rgba(255,255,255,.02f)));nvgFill(n);
    nvgBeginPath(n);nvgMoveTo(n,x+w*.70f,y);nvgLineTo(n,x+w*.80f,y);nvgLineTo(n,x+w*.18f,y+h*.46f);nvgLineTo(n,x+w*.08f,y+h*.46f);nvgClosePath(n);
    nvgFillPaint(n,nvgLinearGradient(n,x+w*.75f,y,x+w*.13f,y+h*.46f,rgba(255,255,255,.07f),rgba(255,255,255,0)));nvgFill(n);
    nvgRestore(n);
    nvgSave(n);nvgIntersectScissor(n,x+4,y+4,w-8,h-8);
    // Nature and light (Frutiger Aero: grass-green and aqua glow, bubbles and bokeh), kept to the panel's foot and
    // corners so it never crosses text rows. The cards are translucent, so the orbs also read faintly behind them.
    path(n,x,y+h-110,w,110,14);
    nvgFillPaint(n,nvgLinearGradient(n,x,y+h-110,x,y+h,rgba(110,235,170,0),rgba(110,235,170,.20f)));nvgFill(n);
    path(n,x+w-220,y+h-130,220,130,14);
    nvgFillPaint(n,nvgLinearGradient(n,x+w-220,y+h-130,x+w,y+h,rgba(255,255,255,0),rgba(255,255,255,.10f)));nvgFill(n);
    // glossy bubbles: rim light, a soft body that is clearer in the middle, a bright specular and a bounce light
    // {offset from the nearest side, offset from the foot, radius, 1 = measured from the right edge}
    const float bubbles[][4]={{64,62,34,1},{128,38,16,1},{34,128,12,1},{172,92,9,1},{24,36,8,1},{40,52,22,0},{92,28,10,0},{22,100,7,0}};
    for(auto &bb:bubbles){
        float cx=bb[3]>.5f?x+w-bb[0]:x+bb[0];
        float cy=y+h-bb[1],r=bb[2];
        nvgBeginPath(n);nvgCircle(n,cx,cy,r);
        nvgFillPaint(n,nvgRadialGradient(n,cx-r*.25f,cy-r*.3f,r*.15f,r*1.05f,rgba(255,255,255,.34f),rgba(110,214,246,.07f)));nvgFill(n);
        nvgStrokeWidth(n,1);nvgStrokeColor(n,rgba(255,255,255,.42f));nvgStroke(n);
        nvgBeginPath(n);nvgEllipse(n,cx-r*.3f,cy-r*.42f,r*.38f,r*.20f);nvgFillColor(n,rgba(255,255,255,.55f));nvgFill(n);
        nvgBeginPath(n);nvgEllipse(n,cx+r*.18f,cy+r*.55f,r*.42f,r*.14f);nvgFillColor(n,rgba(150,240,255,.22f));nvgFill(n);
    }
    nvgRestore(n);
}
extern "C" void aero_switch(void *nv,float x,float y,float w,float h,float progress,bool hovered){
    if(!aero_enabled())return;
    auto n=(NVGcontext *)nv;float t=clamp(progress,0,1),radius=h*.5f;bool on=t>.5f;
    nvgSave(n);
    // Stitch-style gel track: vivid aqua-blue when on, a visibly recessed blue-grey when off.
    nvgBeginPath(n);nvgRoundedRect(n,x-3,y-1,w+6,h+6,radius+3);nvgRoundedRect(n,x,y,w,h,radius);nvgPathWinding(n,NVG_HOLE);
    nvgFillPaint(n,nvgBoxGradient(n,x,y+2,w,h,radius,5,rgba(8,52,76,.22f),rgba(8,52,76,0)));nvgFill(n);
    NVGcolor top=on?rgba(54,196,238,1):rgba(176,198,212,1),bottom=on?rgba(6,122,184,1):rgba(214,229,238,1);
    path(n,x,y,w,h,radius);nvgFillPaint(n,nvgLinearGradient(n,x,y,x,y+h,top,bottom));nvgFill(n);
    band(n,x+1,y+1,w-2,h-2,radius-1,y+1,h*.5f,on?.50f:.30f,on?.06f:.04f);
    line(n,x+.5f,y+.5f,w-1,h-1,radius,on?rgba(4,88,150,.95f):hovered?rgba(70,118,148,.95f):rgba(98,130,150,.85f));
    float r=radius-2,cx=x+radius+t*(w-h),cy=y+radius;
    nvgBeginPath(n);nvgCircle(n,cx,cy+1.2f,r);nvgFillColor(n,rgba(6,52,78,.30f));nvgFill(n);
    nvgBeginPath(n);nvgCircle(n,cx,cy,r);
    nvgFillPaint(n,nvgLinearGradient(n,cx,cy-r,cx,cy+r,rgba(255,255,255,1),rgba(196,222,236,1)));nvgFill(n);
    nvgStrokeWidth(n,1);nvgStrokeColor(n,on?rgba(8,98,152,.85f):rgba(78,114,138,.85f));nvgStroke(n);
    nvgBeginPath(n);nvgEllipse(n,cx,cy-r*.35f,r*.55f,r*.32f);nvgFillColor(n,rgba(255,255,255,.55f));nvgFill(n);
    nvgRestore(n);
}

// ---------------------------------------------------------------------------------------------------------------
// HUD pieces. They never touch the frost capture (a toast can show with no GUI open) and keep the same palette.
extern "C" void aero_hud_font(void *nv){use_segoe((NVGcontext *)nv);}
extern "C" void aero_hud_panel(void *nv,float x,float y,float w,float h,float radius){
    if(w<=0||h<=0)return;auto n=(NVGcontext *)nv;nvgSave(n);
    nvgBeginPath(n);nvgRoundedRect(n,x-6,y-3,w+12,h+12,radius+4);nvgRoundedRect(n,x,y,w,h,radius);nvgPathWinding(n,NVG_HOLE);
    nvgFillPaint(n,nvgBoxGradient(n,x,y+3,w,h,radius,9,rgba(10,58,82,.22f),rgba(10,58,82,0)));nvgFill(n);
    path(n,x,y,w,h,radius);nvgFillPaint(n,nvgLinearGradient(n,x,y,x,y+h,rgba(240,251,255,.95f),rgba(184,221,243,.95f)));nvgFill(n);
    band(n,x+1,y+1,w-2,h-2,radius-1,y+1,h*.5f,.30f,.04f);
    line(n,x-.5f,y-.5f,w+1,h+1,radius+.5f,rgba(6,28,48,.50f));
    line(n,x+.5f,y+.5f,w-1,h-1,radius,rgba(255,255,255,.75f));
    nvgRestore(n);
}
extern "C" void aero_hud_pill(void *nv,float x,float y,float w,float h,float radius,float r,float g,float b){
    if(w<=0||h<=0)return;auto n=(NVGcontext *)nv;nvgSave(n);
    NVGcolor base=nvgRGBAf(r,g,b,1);
    path(n,x,y,w,h,radius);
    nvgFillPaint(n,nvgLinearGradient(n,x,y,x,y+h,nvgLerpRGBA(base,nvgRGBAf(1,1,1,1),.78f),nvgLerpRGBA(base,nvgRGBAf(1,1,1,1),.42f)));nvgFill(n);
    band(n,x+1,y+1,w-2,h-2,radius-1,y+1,h*.5f,.38f,.04f);
    line(n,x+.5f,y+.5f,w-1,h-1,radius,nvgLerpRGBA(nvgRGBAf(r*.55f,g*.55f,b*.55f,.85f),nvgRGBAf(r*.55f,g*.55f,b*.55f,.85f),0));
    line(n,x+1.5f,y+1.5f,w-3,h-3,radius-1,rgba(255,255,255,.55f));
    nvgRestore(n);
}
// Windows 7 style progress bar: recessed track, glossy blue fill, a soft shine sweeping across the fill.
extern "C" void aero_hud_bar(void *nv,float x,float y,float w,float h,float fraction,float time){
    if(w<=0||h<=0)return;auto n=(NVGcontext *)nv;float radius=h*.5f;fraction=clamp(fraction,0,1);nvgSave(n);
    path(n,x,y,w,h,radius);nvgFillPaint(n,nvgLinearGradient(n,x,y,x,y+h,rgba(139,166,184,1),rgba(205,223,234,1)));nvgFill(n);
    line(n,x+.5f,y+.5f,w-1,h-1,radius,rgba(70,106,128,.9f));
    float fw=w*fraction;
    if(fw>1){
        float fr=fw<h?fw*.5f:radius;
        nvgSave(n);path(n,x,y,fw<2?2:fw,h,fr);
        nvgFillPaint(n,nvgLinearGradient(n,x,y,x,y+h,rgba(92,216,242,1),rgba(8,128,190,1)));nvgFill(n);
        nvgIntersectScissor(n,x,y,fw,h);
        band(n,x+1,y+1,(fw<4?4:fw)-2,h-2,fr,y+1,h*.5f,.55f,.08f);
        float t=time*.9f;t=t-(float)(int)(t/1.6f)*1.6f;float sx=x+(t-.3f)*fw;
        nvgBeginPath(n);nvgRect(n,sx-10,y,26,h);
        nvgFillPaint(n,nvgLinearGradient(n,sx-10,0,sx+16,0,rgba(255,255,255,0),rgba(255,255,255,.0f)));
        nvgFillPaint(n,nvgBoxGradient(n,sx-4,y,14,h,h*.5f,10,rgba(255,255,255,.55f),rgba(255,255,255,0)));nvgFill(n);
        nvgRestore(n);
        path(n,x+.5f,y+.5f,(fw<2?2:fw)-1,h-1,fr);nvgStrokeWidth(n,1);nvgStrokeColor(n,rgba(4,90,150,.9f));nvgStroke(n);
    }
    nvgRestore(n);
}
