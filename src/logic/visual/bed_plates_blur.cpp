#include "slinky/newmod.h"
#define SLINKY_GL_MACROS
#include "slinky/gl_slots.h"
extern "C" void (**ptr_to_pGlBegin)(unsigned),(**ptr_to_pGlEnd)(),(**ptr_to_pGlVertex2f)(float,float);
extern "C" double sin(double),cos(double);
static void (**ptr_to_pGlTexCoord2f)(float,float)=(void (**)(float,float))&pGlTexCoord2f;
static unsigned texture;static int iw,ih;
extern "C" void tweaker_bed_blur_cleanup(){if(texture && pGlDeleteTextures)glDeleteTextures(1,&texture);texture=0;iw=ih=0;}
extern "C" bool tweaker_bed_blur_capture(int w,int h){
    if(w<=0||h<=0||!pGlGenTextures||!pGlCopyTexImage2D||!pGlCopyTexSubImage2D||!pGlGetIntegerv||!pGlBindTexture||!pGlTexParameteri)return false;
    int binding;glGetIntegerv(GL_TEXTURE_BINDING_2D,&binding);
    if(!texture){glGenTextures(1,&texture);iw=ih=0;}
    glBindTexture(GL_TEXTURE_2D,texture);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    if(iw!=w||ih!=h){glCopyTexImage2D(GL_TEXTURE_2D,0,GL_RGB,0,0,w,h,0);iw=w;ih=h;}else glCopyTexSubImage2D(GL_TEXTURE_2D,0,0,0,0,0,w,h);
    glBindTexture(GL_TEXTURE_2D,binding);return true;
}
extern "C" void (**ptr_to_pGlPushAttrib)(unsigned),(**ptr_to_pGlPopAttrib)(),(**ptr_to_pGlEnable)(unsigned),(**ptr_to_pGlDisable)(unsigned),(**ptr_to_pGlColor4f)(float,float,float,float),(**ptr_to_pGlBlendFunc)(unsigned,unsigned);
extern "C" void tweaker_bed_blur_draw(float x,float y,float w,float h,float radius){
    if(!texture||!iw||!ih||!ptr_to_pGlTexCoord2f||!*ptr_to_pGlTexCoord2f)return;
    (*ptr_to_pGlPushAttrib)(0xffffffff);(*ptr_to_pGlEnable)(0xde1);(*ptr_to_pGlDisable)(0xb71);(*ptr_to_pGlEnable)(0xbe2);(*ptr_to_pGlBlendFunc)(0x302,0x303);glBindTexture(GL_TEXTURE_2D,texture);
    int count=0;
    for(int dy=-4;dy<=4;dy+=2)for(int dx=-4;dx<=4;dx+=2){
        (*ptr_to_pGlColor4f)(1,1,1,1.0f/(++count));(*ptr_to_pGlBegin)(6);
        auto vertex=[&](float px,float py){(*ptr_to_pGlTexCoord2f)((px+dx)/iw,1-(py+dy)/ih);(*ptr_to_pGlVertex2f)(px,py);};
        vertex(x+w*.5f,y+h*.5f);
        for(int corner=0;corner<4;corner++)for(int k=0;k<=8;k++){
            double a=(-90.0+corner*90.0+k*90.0/8)*3.141592653589793/180;
            float cx=(corner<2?x+w-radius:x+radius),cy=(corner==0||corner==3?y+radius:y+h-radius);
            vertex(cx+(float)cos(a)*radius,cy+(float)sin(a)*radius);
        }
        vertex(x+w-radius,y);(*ptr_to_pGlEnd)();
    }
    (*ptr_to_pGlPopAttrib)();
}
