// Bed Plates: SlinkyTweaker's defense rings, status messages, bed whitelist and incremental scan.
// Native chunk/JNI access and item rendering use OpenSlinky's existing engine.
#include "slinky/newmod.h"
#include <nanovg.h>
extern "C" ModDesc bed_plates_module;
FN(bool,tweaker_bed_blur_capture,(int,int));
FN(void,tweaker_bed_blur_draw,(float,float,float,float,float));
FN(void,tweaker_bed_blur_cleanup,());
extern "C" BoolSetting bed_plates_only={{},"Bedwars only",0,{}},bed_plates_whitelist={{},"Whitelist own bed",1,{}},bed_plates_blur={{},"Blur background",1,{}},bed_plates_highlight={{},"Highlight bed",1,{}};
extern "C" NumSetting bed_plates_layers={{},"Defense layers","%.0f",1,0,1,4,3,0},bed_plates_scale={{},"Scale","%.0f%%",.05f,100,.5f,2,1,0};
static void gui(void *g,void *w){W_bool(w,g,&bed_plates_only);W_bool(w,g,&bed_plates_whitelist);W_slider(w,g,&bed_plates_layers);W_slider(w,g,&bed_plates_scale);W_bool(w,g,&bed_plates_blur);W_bool(w,g,&bed_plates_highlight);}
static void reg(void *v){R_bool(v,"bedwars_only",&bed_plates_only);R_bool(v,"whitelist_own",&bed_plates_whitelist);R_num(v,"layers",&bed_plates_layers);R_num(v,"scale",&bed_plates_scale);R_bool(v,"blur",&bed_plates_blur);R_bool(v,"highlight",&bed_plates_highlight);}
struct Vec { double x,y,z; };struct Pair { float x,y; };struct Tick { long long type;Ctx *ctx; };
struct Render { long long type;Vec cam;Ctx *ctx;char padding[0x18];float partial;unsigned char shader; };
struct WorldRender { long long type;Vec cam;Ctx *ctx;float partial; };
FN(Vec,java_get_entity_pos_x,(void *,void *));FN(jobject,java_world_get_chunk_from_chunk_coords,(Jvm *,jobject,int,int));
FN(jobject,java_get_chunk_storage_arrays,(Jvm *,jobject));FN(jobject,java_get_id_b20,(Jvm *,jobject));
FN(double,time_now,());FN(int,java_call_object_hash_code,(void *,void *));FN(bool,tweaker_bedwars_game,(Ctx *));
#include "slinky/bed_block_reader.h"
struct Bed { int x,y,z,fx,fz;unsigned short icons[64];int count,status;double refreshed; }; // status 1 bare, 2 incomplete
static Bed beds[64];static int bed_count,scan_index,scan_cx,scan_cz,world_hash;static double scan_at,game_at,own_at;static bool game,own_known;
static int own_x,own_y,own_z;
static double distance2(const Bed &b,Vec p){double dx=b.x-p.x,dy=b.y-p.y,dz=b.z-p.z;return dx*dx+dy*dy+dz*dz;}
#include "slinky/bed_defense.h"
static void defense(BedReader &r,Bed &b){float layers=bed_plates_layers.value;if(layers<1)layers=1;if(layers>4)layers=4;tweaker_defense::scan(b,(int)layers,[&](int x,int y,int z){return bed_read(r,x,y,z);});b.refreshed=time_now();}
static void scan_chunk(Jvm *j,jobject world,int cx,int cz,Vec me){
    auto t=slinky_jni(j->env);auto env=j->env;
    for(int i=0;i<bed_count;)if((beds[i].x>>4)==cx&&(beds[i].z>>4)==cz)beds[i]=beds[--bed_count];else i++;
    jobject chunk=java_world_get_chunk_from_chunk_coords(j,world,cx,cz);if(!chunk)return;
    jobjectArray sections=(jobjectArray)java_get_chunk_storage_arrays(j,chunk);if(!sections)return;
    int n=t->GetArrayLength(env,sections);if(n>16)n=16;
    BedReader reader={j,world,t,0,0,nullptr,false,true};
    for(int sy=0;sy<n;sy++){
        jobject sec=t->GetObjectArrayElement(env,sections,sy);if(!sec)continue;
        auto arr=(jcharArray)java_get_id_b20(j,sec);if(!arr){t->DeleteLocalRef(env,sec);continue;}
        jchar states[4096];t->GetCharArrayRegion(env,arr,0,4096,states);
        if(!t->ExceptionCheck(env))for(int i=0;i<4096&&bed_count<64;i++)if((states[i]>>4)==26&&(states[i]&8)){
            int x=cx*16+(i&15),y=sy*16+(i>>8),z=cz*16+((i>>4)&15);const int dx[]={0,-1,0,1},dz[]={1,0,-1,0};int facing=states[i]&3;
            Bed b={};b.x=x;b.y=y;b.z=z;b.fx=x-dx[facing];b.fz=z-dz[facing];if(distance2(b,me)>10000)continue;
            defense(reader,b);beds[bed_count++]=b;
        }
        if(t->ExceptionCheck(env))t->ExceptionClear(env);
        t->DeleteLocalRef(env,arr);t->DeleteLocalRef(env,sec);
    }
}
static void reset(){bed_count=scan_index=world_hash=0;scan_at=game_at=own_at=0;own_known=game=false;}
static bool hidden(const Bed &b){return bed_plates_whitelist.value&&own_known&&b.x==own_x&&b.y==own_y&&b.z==own_z;}
static void tick(void *ev){
    auto ctx=ev?((Tick *)ev)->ctx:nullptr;if(!ctx||!ctx->world||!ctx->player){reset();return;}
    auto j=(Jvm *)ctx->jvm;if(!j||!j->ids||!j->ids->variant)return;auto t=slinky_jni(j->env);
    if(t->PushLocalFrame(j->env,512)<0){t->ExceptionClear(j->env);return;}
    int hash=java_call_object_hash_code(j,ctx->world);double now=time_now();
    if(hash!=world_hash){reset();world_hash=hash;own_at=now+5;}
    if(now>=game_at){bool previous=game;game=tweaker_bedwars_game(ctx);game_at=now+.5;if(game&&!previous){own_known=false;own_at=now+5;}}
    Vec me=java_get_entity_pos_x(j,ctx->player);
    if(!bed_plates_only.value||game){
        for(int i=0;i<bed_count;)if(distance2(beds[i],me)>12100)beds[i]=beds[--bed_count];else i++;
        bool run=scan_index!=0||now>=scan_at;
        if(scan_index==0&&run){scan_cx=(int)__builtin_floor(me.x/16);scan_cz=(int)__builtin_floor(me.z/16);scan_at=now+2;}
        if(run){
            double start=now;int done=0;
            do{
                // centre-first square spiral, 15x15 chunks (100 block radius).
                int index=scan_index++,dx=0,dz=0;
                if(index){int ring=1;while(index>8*ring){index-=8*ring;ring++;}int edge=(index-1)/(2*ring),along=(index-1)%(2*ring);if(edge==0){dx=-ring+along;dz=-ring;}if(edge==1){dx=ring;dz=-ring+along;}if(edge==2){dx=ring-along;dz=ring;}if(edge==3){dx=-ring;dz=ring-along;}}
                if(t->PushLocalFrame(j->env,256)>=0){scan_chunk(j,(jobject)ctx->world,scan_cx+dx,scan_cz+dz,me);if(t->ExceptionCheck(j->env))t->ExceptionClear(j->env);t->PopLocalFrame(j->env,0);}
                if(scan_index>=225){scan_index=0;scan_at=time_now()+2;break;}
            }while(++done<8&&time_now()-start<.001);
        }
        if(!own_known&&time_now()>=own_at){double best=625;for(int i=0;i<bed_count;i++){double d=distance2(beds[i],me);if(d<best){best=d;own_x=beds[i].x;own_y=beds[i].y;own_z=beds[i].z;own_known=true;}}}
        BedReader r={j,(jobject)ctx->world,t,0,0,nullptr,false,true};
        for(int i=0;i<bed_count;i++)if(now-beds[i].refreshed>.5){if((bed_read(r,beds[i].x,beds[i].y,beds[i].z)>>4)!=26){beds[i]=beds[--bed_count];--i;}else defense(r,beds[i]);break;}
    }
    if(t->ExceptionCheck(j->env))t->ExceptionClear(j->env);t->PopLocalFrame(j->env,0);
}
extern "C" void (**ptr_to_pGlPushMatrix)(),(**ptr_to_pGlPopMatrix)(),(**ptr_to_pGlEnd)();
extern "C" void (**ptr_to_pGlTranslatef)(float,float,float),(**ptr_to_pGlScalef)(float,float,float),(**ptr_to_pGlColor4f)(float,float,float,float),(**ptr_to_pGlVertex2f)(float,float);
extern "C" void (**ptr_to_pGlEnable)(unsigned),(**ptr_to_pGlDisable)(unsigned),(**ptr_to_pGlBegin)(unsigned),(**ptr_to_pGlPushAttrib)(unsigned),(**ptr_to_pGlPopAttrib)();
FN(bool,project_point_ex,(void *,Vec,Pair *,float *));FN(float,gui_get_scale,());
FN(jobject,java_get_minecraft_render_item,(Jvm *,void *));FN(jobject,java_get_minecraft_render_manager,(Jvm *,void *));FN(jobject,java_get_render_manager_text_renderer,(Jvm *,void *));FN(jobject,java_get_minecraft_render_engine,(Jvm *,void *));
FN(void,java_render_item_init,(Jvm *,void *,void *,void *,void *,int,int));FN(void,java_font_draw_string,(Jvm *,void *,void *,float,float,unsigned,unsigned char));
FN(void,java_call_static_render_helper_enable_standard_item_lighting,(Jvm *));FN(void,java_call_static_render_helper_disable_standard_item_lighting,(Jvm *));
static void render(void *ev){
    auto e=(Render *)ev;if(!e||!e->ctx||!e->ctx->world||(bed_plates_only.value&&!game))return;
    auto j=(Jvm *)e->ctx->jvm;auto t=slinky_jni(j->env);if(!j->ids->variant)return;if(t->PushLocalFrame(j->env,128)<0){t->ExceptionClear(j->env);return;}
    static jmethodID ctor;ext_method(j,&ctor,j->ids->ItemStack,{"<init>","<init>","<init>"},{"(Lzw;II)V","(Lnet/minecraft/item/Item;II)V","(Lnet/minecraft/item/Item;II)V"},false);
    jobject ri=java_get_minecraft_render_item(j,e->ctx->minecraft),rm=java_get_minecraft_render_manager(j,e->ctx->minecraft),font=rm?java_get_render_manager_text_renderer(j,rm):nullptr,engine=java_get_minecraft_render_engine(j,e->ctx->minecraft);
    if(ctor&&ri&&font&&engine){
        (*ptr_to_pGlPushAttrib)(0xffffffff);
        bool blurred=bed_plates_blur.value&&tweaker_bed_blur_capture((int)((float *)&e->cam)[8],(int)((float *)&e->cam)[9]);
        float scale=bed_plates_scale.value;if(scale<.5f)scale=.5f;if(scale>2)scale=2;scale*=gui_get_scale();
        for(int i=0;i<bed_count;i++){
            const Bed &b=beds[i];if(hidden(b))continue;Pair p;float depth;Vec rel={(b.x+b.fx)*.5+.5-e->cam.x,b.y+2.0-e->cam.y,(b.z+b.fz)*.5+.5-e->cam.z};
            if(!project_point_ex(&e->cam,rel,&p,&depth))continue;
            int width=b.count*24+12;if(b.status&&width<160)width=160;float height=b.count?(b.status?54:36):32;
            if(blurred)tweaker_bed_blur_draw(p.x-width*.5f*scale,p.y-height*.5f*scale,width*scale,height*scale,8*scale);
            (*ptr_to_pGlPushMatrix)();(*ptr_to_pGlTranslatef)(p.x,p.y,0);(*ptr_to_pGlScalef)(scale,scale,scale);
            (*ptr_to_pGlDisable)(0xb71);(*ptr_to_pGlDisable)(0xde1);(*ptr_to_pGlColor4f)(.08f,.08f,.08f,.78f);
            (*ptr_to_pGlBegin)(5);(*ptr_to_pGlVertex2f)(-width*.5f,-height*.5f);(*ptr_to_pGlVertex2f)(width*.5f,-height*.5f);(*ptr_to_pGlVertex2f)(-width*.5f,height*.5f);(*ptr_to_pGlVertex2f)(width*.5f,height*.5f);(*ptr_to_pGlEnd)();
            (*ptr_to_pGlEnable)(0xde1);(*ptr_to_pGlColor4f)(1,1,1,1);
            if(b.status){jobject text=t->NewStringUTF(j->env,b.status==1?"Not Protected":"Not Full Protected");java_font_draw_string(j,font,text,-width*.5f+8,height*.5f-17,0xffffbb55u,1);t->DeleteLocalRef(j->env,text);}
            (*ptr_to_pGlEnable)(0xb71);
            java_call_static_render_helper_enable_standard_item_lighting(j);(*ptr_to_pGlScalef)(1.25f,1.25f,1);
            for(int k=0;k<b.count;k++){
                jobject item=t->CallStaticObjectMethod(j->env,j->ids->Item,j->ids->Item_getItemById,b.icons[k]>>4);
                if(item){jobject stack=t->NewObject(j->env,j->ids->ItemStack,ctor,item,1,b.icons[k]&15);if(stack){java_render_item_init(j,ri,font,engine,stack,(int)((-b.count*24*.5f+k*24+2)/1.25f),(int)((-height*.5f+8)/1.25f));t->DeleteLocalRef(j->env,stack);}t->DeleteLocalRef(j->env,item);}
                if(t->ExceptionCheck(j->env)){t->ExceptionClear(j->env);break;}
            }
            java_call_static_render_helper_disable_standard_item_lighting(j);(*ptr_to_pGlPopMatrix)();
        }
        (*ptr_to_pGlPopAttrib)();
    }
    if(t->ExceptionCheck(j->env))t->ExceptionClear(j->env);t->PopLocalFrame(j->env,0);
}
extern "C" void *pGlVertex3f;
static void (**bp_vertex3f)(float,float,float)=(void (**)(float,float,float))&pGlVertex3f;
static void highlight(void *ev){
    auto e=(WorldRender *)ev;if(!e||!bed_plates_highlight.value||(bed_plates_only.value&&!game))return;
    static const int edges[]={0,1,1,3,3,2,2,0,4,5,5,7,7,6,6,4,0,4,1,5,2,6,3,7};
    for(int i=0;i<bed_count;i++){const Bed &b=beds[i];if(hidden(b))continue;
        float x0=(float)((b.x<b.fx?b.x:b.fx)-e->cam.x),z0=(float)((b.z<b.fz?b.z:b.fz)-e->cam.z),x1=x0+(b.x==b.fx?1:2),z1=z0+(b.z==b.fz?1:2),y=(float)(b.y-e->cam.y);
        if(!*bp_vertex3f)continue;(*ptr_to_pGlColor4f)(.2f,.85f,1,.7f);(*ptr_to_pGlBegin)(1);for(int v:edges)(*bp_vertex3f)((v&1)?x1:x0,y+((v&4)?.5625f:0),(v&2)?z1:z0);(*ptr_to_pGlEnd)();
    }
    (*ptr_to_pGlColor4f)(1,1,1,1);
}
static void toggle(void *ev){struct E{long long type;Ctx *ctx;void *desc;unsigned char on;};auto e=(E *)ev;if(e&&e->desc==&bed_plates_module){reset();if(!e->on)tweaker_bed_blur_cleanup();}}
static void shutdown(void *){tweaker_bed_blur_cleanup();reset();}
extern "C" ModDesc bed_plates_module={"Bed Plates","Shows each bed's defense above it.",CAT_VISUAL,0,{},
{{},{},{},{},{},{toggle,0},{highlight,0},{render,-1000},{},{},{},{},{},{},{},{},{},{},{tick,0},{},{},{},{},{},{},{},{shutdown,0}},gui,reg,nullptr};
