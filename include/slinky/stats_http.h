#pragma once
// Stats fetcher (src/engine/jni/stats_http.cpp): worker threads that run Java's HttpURLConnection for the stats cache
// (src/modules/utility/stats_api.cpp, used by Tab Stats). No Minecraft objects are touched.
#include "slinky/newmod.h"
struct StatsHttpResult {unsigned tag;int status;char *body;};
extern "C" bool stats_http_request(Jvm *,const void *owner,unsigned tag,const char *url,const char *header,const char *value);
// POST with a JSON body (Content-Type / Accept application/json); header/value as above
extern "C" bool stats_http_post(Jvm *,const void *owner,unsigned tag,const char *url,const char *header,const char *value,const char *body);
extern "C" bool stats_http_poll(const void *owner,StatsHttpResult *);
extern "C" void stats_http_release(StatsHttpResult *);
extern "C" void stats_http_shutdown();
// small text helpers of the fetcher and the stats cache
inline float stats_clamp(float v,float low,float high){return v<low?low:v>high?high:v;}
inline void stats_copy(char *out,const char *in,unsigned cap){if(!cap)return;unsigned i=0;if(in)for(;i+1<cap&&in[i];++i)out[i]=in[i];out[i]=0;}
inline char stats_lower(char c){return c>='A'&&c<='Z'?c+32:c;}
inline bool stats_exact(const char *a,const char *b){while(*a&&*a==*b){++a;++b;}return *a==*b;}
inline bool stats_equal(const char *a,const char *b){while(*a&&stats_lower(*a)==stats_lower(*b)){++a;++b;}return *a==*b;}
inline bool stats_starts(const char *s,const char *p){while(*p)if(!*s||stats_lower(*s++)!=stats_lower(*p++))return false;return true;}
inline const char *stats_find(const char *s,const char *p){for(;*s;++s)if(stats_starts(s,p))return s;return *p?nullptr:s;}
FN(double,time_now,());
FN(int,libc_snprintf,(char *,unsigned long long,const char *,...));
