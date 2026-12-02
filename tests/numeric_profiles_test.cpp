#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include "slinky/engine.h"
struct cJSON {const char *key;int type;double number;cJSON *first,*next;};
struct Visit {cJSON *json;int mode;unsigned char failed;};
extern "C" cJSON *cjson_get_object_item(const cJSON *o,const char *key){for(auto p=o?o->first:nullptr;p;p=p->next)if(!std::strcmp(key,p->key))return p;return nullptr;}
extern "C" int cjson_is_number(const cJSON *p){return p&&p->type==1;}
extern "C" int cjson_is_object(const cJSON *p){return p&&p->type==2;}
extern "C" double cjson_get_number_value(const cJSON *p){return cjson_is_number(p)?p->number:NAN;}
static double saved_float;
extern "C" cJSON *cjson_add_number_to_object(cJSON *p,const char *,double v){saved_float=v;return p;}
extern "C" cJSON *cjson_add_bool_to_object(cJSON *p,const char *){return p;}
extern "C" const char str_min[]="min",str_max[]="max";
#include "../src/engine/gui/numeric_setting_visitors.inl"
int main(){
    cJSON value={"value",1,1000000,nullptr,nullptr},root={"",2,0,&value,nullptr};Visit v={&root,0,0};
    FloatSet f={};f.min=0;f.max=1;f.saved=.25f;
    visit_float_setting(&v,"value",&f);assert(f.value==1000000);
    v.mode=2;visit_float_setting(&v,"value",&f);f.value=0;v.mode=3;visit_float_setting(&v,"value",&f);assert(f.value==1000000);
    v.mode=1;visit_float_setting(&v,"value",&f);assert(saved_float==1000000&&!v.failed);
    v.mode=0;value.number=INFINITY;visit_float_setting(&v,"value",&f);assert(f.value==f.saved);
    value.number=-200;visit_float_setting(&v,"value",&f);assert(f.value==-200);
    cJSON max={"max",1,-200,nullptr,nullptr},min={"min",1,200,nullptr,&max},range={"range",2,0,&min,nullptr};root.first=&range;
    RangeSet r={};r.lo=0;r.hi=1;r.saved={.1f,.9f};
    visit_range_setting(&v,"range",&r);assert(r.cur.min==-200&&r.cur.max==200);
    min.number=INFINITY;visit_range_setting(&v,"range",&r);assert(r.cur.min==.1f&&r.cur.max==.9f);
    puts("Profile checks passed: unrestricted load/save/remember/restore, negatives, nonfinite fallback, normalized ranges.");
}
