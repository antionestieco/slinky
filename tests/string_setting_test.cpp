#include <cassert>
#include <cstdlib>
#include <cstring>
#include <string>
#define SLINKY_STRING_INPUT_TEST
#include "../src/engine/gui/string_setting.cpp"
struct Json{std::string value;};
extern "C" void *libc_malloc(unsigned long long n){return std::malloc((size_t)n);}extern "C" void libc_free(void *p){std::free(p);}extern "C" unsigned long long libc_strlen(const char *s){return std::strlen(s);}extern "C" void *libc_memcpy_alt(void *d,const void *s,unsigned long long n){return std::memcpy(d,s,(size_t)n);}extern "C" void set_profile_dirty(unsigned char){}
extern "C" Json *cjson_get_object_item(const Json *j,const char *){return(const_cast<Json *>(j));}extern "C" char *cjson_get_string_value(const Json *j){return j?const_cast<char *>(j->value.c_str()):nullptr;}extern "C" Json *cjson_add_string_to_object(Json *j,const char *,const char *value){j->value=value;return j;}
int main(){StringSetting setting={"Long value",nullptr,nullptr,false,false};std::string original(10000,'a');assert(string_setting_assign(&setting.value,original.c_str()));GuiState g={};editing_gui=&g;editing=&setting;assert(string_setting_assign(&buffer,setting.value));length=original.size();capacity=length+1;g.input_mode=5;
 const unsigned char accent[]={0xc3,0xa9,0,0},emoji[]={0xf0,0x9f,0x98,0x80};assert(string_setting_input(&g,0,accent));assert(string_setting_input(&g,0,emoji));assert(length==10006);assert(string_setting_input(&g,0x53,nullptr));assert(length==10002);assert(string_setting_input(&g,0x55,nullptr));assert(setting.changed&&g.input_mode==0&&std::strlen(setting.value)==10002);
 Json saved;Visit visit={&saved,2,0};R_string(&visit,"text",&setting);visit.mode=1;R_string(&visit,"text",&setting);assert(saved.value==std::string(setting.value));assert(string_setting_assign(&setting.value,"temporary"));visit.mode=0;R_string(&visit,"text",&setting);assert(std::strlen(setting.value)==10002);assert(string_setting_assign(&setting.value,"temporary"));visit.mode=3;R_string(&visit,"text",&setting);assert(std::strlen(setting.value)==10002&&!visit.failed);libc_free(setting.value);libc_free(setting.saved);return 0;}
