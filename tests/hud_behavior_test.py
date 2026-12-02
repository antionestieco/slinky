"""Run isolated native HUD policy/state regressions against the actual production function bodies.
JNI, GL and the module manager are stubbed; this does not claim Minecraft visual validation.
"""
from pathlib import Path
import subprocess

ROOT=Path(__file__).resolve().parents[1]
OUT=ROOT/'build-fix/hud-behavior-tests'
OUT.mkdir(exist_ok=True)
CC=Path(r'C:/Users/pandora/slinky_build_tools/bin/clang-cl.exe')

def function(text, marker):
    start=text.index(marker); brace=text.index('{',start); depth=0
    for end in range(brace,len(text)):
        if text[end]=='{':depth+=1
        if text[end]=='}':
            depth-=1
            if not depth:return text[start:end+1]
    raise ValueError(marker)

PREFIX='#include <cstdio>\n#include <cmath>\n#define CHECK(c,msg) do { if(!(c)){std::puts(msg);return 1;} } while(0)\n'

def run(name,code,expected=0):
    path=OUT/(name+'.cpp');path.write_text(PREFIX+code)
    exe=OUT/(name+'.exe')
    subprocess.run([str(CC),'/nologo','/EHsc','/std:c++17',str(path),'/Fe:'+str(exe),'/Fo:'+str(OUT/(name+'.obj'))],check=True,cwd=ROOT,capture_output=True,text=True)
    p=subprocess.run([str(exe)],capture_output=True,text=True)
    print(name+': '+p.stdout.strip())
    if p.returncode!=expected:raise RuntimeError(f'{name}: exit {p.returncode}, expected {expected}')

def outline(text):
    body=function(text,'extern "C" void block_esp_on_tick(')
    return r'''
struct Ctx { void *jvm,*world,*player; int in_game; };struct Hook{Ctx *ctx;};
struct Mesh{};Mesh mesh[1],*block_esp_meshes=mesh;
struct {unsigned long long size;} block_esp_mesh_count_capacity={0};
int block_esp_allowed_blocks_changed,block_esp_rebuild_requested,bed_box_count,refreshes,clears;
unsigned bed_tick;const int BED_REFRESH_TICKS=2;bool outline_on=true;
void rebuild_block_esp_mesh(Mesh *){}void clear_meshes(){clears++;}void block_esp_queue_loaded_chunks(Ctx *){}
void java_call_object_hash_code(void *,void *){}bool besp_outline_on(){return outline_on;}
void bed_refresh(Ctx *){refreshes++;bed_box_count=8;}
''' +body+r'''
int main(){
 Ctx c={nullptr,(void *)1,(void *)2,0};Hook h={&c};bed_box_count=8;
 block_esp_on_tick(&h);CHECK(bed_box_count==8&&refreshes==1,"FAIL: inventory/pause focus loss cleared world outline");
 c.in_game=1;bed_tick=0;block_esp_on_tick(&h);CHECK(bed_box_count==8&&refreshes==2,"FAIL: focused world did not refresh");
 c.in_game=0;c.player=nullptr;block_esp_on_tick(&h);CHECK(bed_box_count==0,"FAIL: missing player retained outline");
 c.player=(void *)2;c.world=nullptr;bed_box_count=8;block_esp_on_tick(&h);CHECK(!bed_box_count&&clears==1,"FAIL: disconnect retained outline");
 c.world=(void *)1;outline_on=false;bed_box_count=8;block_esp_on_tick(&h);CHECK(!bed_box_count,"FAIL: disabled outline retained boxes");
 std::puts("PASS: world overlay survives focus loss; player loss, disconnect and switch clear correctly");}
'''

def chat(text):
    start=text.index('bool chat_open = screen &&');start=text.index('\n',start)
    end=text.index('        jobject vis =',start)
    snippet=text[start:end]
    return r'''
struct Jni {bool hide;bool GetBooleanField(void *,void *,int){return hide;}} jni;
bool shown(bool has_screen,bool chat_open,bool hide){
 void *screen=has_screen?(void *)1:nullptr,*settings=(void *)1,*env=nullptr;int f_hide_gui=0;auto t=&jni;t->hide=hide;
 do {
''' +snippet+r'''
 return true;
 }while(false);return false;
}
int main(){
 CHECK(shown(false,false,false),"FAIL: normal HUD chat hidden");
 CHECK(shown(true,false,false),"FAIL: inventory/pause suppressed a visible chat logo");
 CHECK(shown(true,true,false),"FAIL: open chat hidden");
 CHECK(!shown(false,false,true),"FAIL: F1 HUD logo visible");
 CHECK(shown(true,false,true),"FAIL: screen-forced HUD rendering hidden by F1 setting");
 std::puts("PASS: HUD chat, inventory/pause, GuiChat and F1 visibility policies");}
'''

def lag(text):
    end=text.index('    LdColor acc =',text.index('extern "C" void lag_detected_on_hud_render'))
    start=text.rfind('    nvg_Save(nvg);',0,end);snippet=text[start:end]
    return r'''
static double sx,sy,tx,ty;
void nvg_Save(void *){}void nvg_GlobalAlpha(void *,float){}
void nvg_Translate(void *,float x,float y){tx+=sx*x;ty+=sy*y;}void nvg_Scale(void *,float x,float y){sx*=x;sy*=y;}
const float alpha_1_in_notifications=1,factor_neg_100=-100;
int main(){
 void *nvg=nullptr;float ax=317,ay=12,w=360,h=42;
 for(float k:{.5f,1.0f,2.0f})for(float alpha:{0.0f,.2f,.5f,.9f,1.0f}){
  sx=sy=1;tx=ty=0;
''' +snippet+r'''
  double centre=tx+sx*(x+w*.5f);
  CHECK(std::fabs(centre-(ax+w*k*.5f))<.001,"FAIL: centered lag pill moved sideways during reveal");
 }
 std::puts("PASS: lag pill horizontal center invariant across 15 scale/animation states");}
'''

def stasis(text):
    body=function(text,'extern "C" void stasis_on_hud_tick(')
    linger=function(text,'extern "C" bool slinky_module_handler_lingers(')
    return r'''
#define LD(v) (v)
struct Ctx {void *world,*player;};struct StHudTick{int type,padding;Ctx *ctx;unsigned flags;float dt;};
struct {int enabled;} stasis_module={1};struct Setting{int value;};Setting stasis_progress_bar={1},stasis_hypixel_mode={1};
float st_progress_alpha,st_progress_fraction,st_progress_seconds;bool st_progress_drawn;double st_progress_at;
bool st_shutting_down,st_active=true,st_holding=true,st_keys_saved;int st_held_ticks=140,st_lock_ticks;const int MAX_HOLD_TICKS=280;
double clock_now=100;double time_now(){return clock_now;}unsigned long long relisted;
void request_handler_relist(unsigned long long mask){relisted|=mask;}
''' +body+'\n'+linger+r'''
int main(){
 Ctx c={(void *)1,(void *)2};StHudTick e={9,0,&c,0,0};
 for(int i=0;i<10;i++){clock_now+=.05;e.flags=0;stasis_on_hud_tick(&e);}
 CHECK(st_progress_alpha==1&&std::fabs(st_progress_fraction-.5f)<.001,"FAIL: hold progress did not become visible accurately");
 CHECK(st_progress_seconds==7,"FAIL: hold seconds mismatch");
 stasis_module.enabled=0;st_holding=false;st_held_ticks=0;clock_now+=.05;e.flags=0;stasis_on_hud_tick(&e);
 CHECK(st_progress_alpha>0&&st_progress_alpha<1,"FAIL: disable did not fade");
 CHECK(st_progress_seconds==7,"FAIL: timer jumped to zero while fading out");
 CHECK(slinky_module_handler_lingers(&stasis_module,9)&&slinky_module_handler_lingers(&stasis_module,10),"FAIL: disabled HUD callbacks not retained for fade");
 bool cleared=false;for(int i=0;i<10;i++){clock_now+=.05;e.flags=0;stasis_on_hud_tick(&e);cleared|=(e.flags&2)!=0;}
 CHECK(cleared&&!st_progress_drawn&&st_progress_alpha==0,"FAIL: HUD did not clear after fade");
 CHECK(relisted==((1ull<<9)|(1ull<<10)),"FAIL: visual-only listener relist mask mismatch");
 CHECK(!slinky_module_handler_lingers(&stasis_module,9),"FAIL: HUD callback lingered after clearing");
 st_lock_ticks=2;CHECK(slinky_module_handler_lingers(&stasis_module,17)&&slinky_module_handler_lingers(&stasis_module,18),"FAIL: input lock linger regressed");
 st_progress_alpha=1;st_progress_drawn=true;c.world=nullptr;stasis_on_hud_tick(&e);CHECK(st_progress_alpha==0,"FAIL: disconnected progress remained visible");
 std::puts("PASS: Stasis hold fraction, fade, timer retention, cleanup/relist, input-lock preservation, disconnect");}
'''

backup=ROOT/'docs/hud-fix-backups'
for name,rel,generator in [('outline','src/logic/visual/block_esp.cpp',outline),('chat','src/logic/chat_prefix.cpp',chat),('lag','src/logic/visual/lag_detected.cpp',lag)]:
    # The failing pre-fix run demonstrates the regression checks detect each reported fault.
    baseline=(backup/rel.replace('/','__')).read_text()
    code=generator(baseline)
    if name=='lag':code='#include <initializer_list>\n'+code
    run(name+'-before',code,1)
    code=generator((ROOT/rel).read_text())
    if name=='lag':code='#include <initializer_list>\n'+code
    run(name+'-after',code)
run('stasis-state',stasis((ROOT/'src/logic/move/stasis.cpp').read_text()))
