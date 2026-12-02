#include "slinky/newmod.h"
#include "slinky/gui_state.h"
extern "C" char gui_state_block[];
#define SLINKY_GL_MACROS
#include "slinky/gl_slots.h"
#include <nanovg.h>
extern "C" int nvglCreateImageFromHandleGL3(NVGcontext *,unsigned,int,int,int);
extern "C" char mod_overlay_module_descriptor[];
extern "C" EnumSetting gui_theme_setting;
extern "C" unsigned char gui_gui_open;
extern "C" BoolSetting overlay_gradient={{},"Gradient",0,{}},overlay_blur={{},"Blur",0,{}},overlay_bloom={{},"Bloom",0,{}};
extern "C" NumSetting overlay_opacity={{},"Background opacity","%.0f%%",.01f,100,0,1,.5f,0};
struct Colour { const char *label;float r,g,b,sr,sg,sb; };
extern "C" Colour overlay_gradient_colour={"Gradient color",1,123.0f/255,0,1,123.0f/255,0};
extern "C" void tweaker_overlay_gui(void *g,void *w) {
    W_bool(w,g,&overlay_gradient);if(overlay_gradient.value)W_color(w,g,&overlay_gradient_colour);
    W_bool(w,g,&overlay_blur);W_bool(w,g,&overlay_bloom);W_slider(w,g,&overlay_opacity);
}
extern "C" void tweaker_overlay_reg(void *v) {
    R_bool(v,"gradient",&overlay_gradient);R_key(v,"gradient_color",&overlay_gradient_colour);
    R_bool(v,"blur",&overlay_blur);R_bool(v,"bloom",&overlay_bloom);R_num(v,"background_opacity",&overlay_opacity);
}
struct Window { NVGcontext *nvg;double t;int w,h;float sw,sh,scale; };
float aero_capture_width,aero_capture_height;
static NVGcontext *image_ctx;
static int image,iw,ih;
static unsigned texture;
extern "C" void tweaker_overlay_capture(void *rv) {
    auto w=(Window *)rv;
    if(!w || !w->nvg || !((overlay_blur.value && ((unsigned char *)mod_overlay_module_descriptor)[0x14]) || (gui_gui_open && gui_theme_setting.value==1)) || w->w<=0 || w->h<=0)return;
    if(!pGlGenTextures||!pGlBindTexture||!pGlGetIntegerv||!pGlTexParameteri||!pGlCopyTexImage2D||!pGlCopyTexSubImage2D)return;
    aero_capture_width=w->sw;aero_capture_height=w->sh;
    int previous=0;glGetIntegerv(GL_TEXTURE_BINDING_2D,&previous);
    if(image_ctx!=w->nvg){image=0;texture=0;image_ctx=w->nvg;}
    if(!image || iw!=w->w || ih!=w->h) {
        if(image)nvgDeleteImage(w->nvg,image);
        glGenTextures(1,&texture);glBindTexture(GL_TEXTURE_2D,texture);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
        glCopyTexImage2D(GL_TEXTURE_2D,0,GL_RGB,0,0,w->w,w->h,0);
        image=nvglCreateImageFromHandleGL3(w->nvg,texture,w->w,w->h,NVG_IMAGE_FLIPY);
        iw=w->w;ih=w->h;
        if(!image && pGlDeleteTextures){glDeleteTextures(1,&texture);texture=0;}
    } else { glBindTexture(GL_TEXTURE_2D,texture);glCopyTexSubImage2D(GL_TEXTURE_2D,0,0,0,0,0,w->w,w->h); }
    glBindTexture(GL_TEXTURE_2D,previous);
}
extern "C" void tweaker_overlay_backdrop(void *rv,float x,float y,float width,float height,float radius,float alpha) {
    auto w=(Window *)rv;auto n=w->nvg;
    if(overlay_bloom.value) {
        nvgSave(n);nvgBeginPath(n);nvgRect(n,x-20,y-20,width+40,height+40);
        nvgRoundedRect(n,x,y,width,height,radius);nvgPathWinding(n,NVG_HOLE);
        nvgFillPaint(n,nvgBoxGradient(n,x,y,width,height,radius,20,nvgRGBAf(.6f,.6f,.6f,.24f),nvgRGBAf(.6f,.6f,.6f,0)));nvgFill(n);nvgRestore(n);
    }
    if(overlay_blur.value && image && image_ctx==n) {
        // A 5x5 box filter, composited as a running mean. Capture stays on the GPU; no readback stalls.
        nvgSave(n);int count=0;
        for(int dy=-4;dy<=4;dy+=2)for(int dx=-4;dx<=4;dx+=2){
            nvgGlobalAlpha(n,alpha/(float)(++count));nvgBeginPath(n);nvgRoundedRect(n,x,y,width,height,radius);
            nvgFillPaint(n,nvgImagePattern(n,(float)dx,(float)dy,w->sw,w->sh,0,image,1));nvgFill(n);
        }
        nvgRestore(n);
    }
}


// Shared GPU capture, low-pass filtered inside the GUI shell only.
extern "C" void tweaker_aero_frost(void *nv,float x,float y,float w,float h,float radius){
    auto n=(NVGcontext *)nv;if(!image || image_ctx!=n || !iw || !ih)return;
    if(aero_capture_width<=0||aero_capture_height<=0)return;
    float q=1.0f-((GuiState *)gui_state_block)->card_open_progress;
    if(q<0)q=0;if(q>1)q=1;float opacity=1-q*q*q*q*q;
    nvgSave(n);int count=0;
    for(int dy=-8;dy<=8;dy+=4)for(int dx=-8;dx<=8;dx+=4){
        nvgGlobalAlpha(n,opacity/(float)(++count));nvgBeginPath(n);nvgRoundedRect(n,x,y,w,h,radius);
        nvgFillPaint(n,nvgImagePattern(n,(float)dx,(float)dy,aero_capture_width,aero_capture_height,0,image,1));nvgFill(n);
    }
    nvgRestore(n);
}
