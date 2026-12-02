// Native worker executes the Java standard HTTP API, as in the supplied source.
// No Minecraft objects, feature classes, or game-thread actions are used by this worker.
#include "slinky/stats_http.h"
#include "slinky/win32.h"
FN(void *,libc_malloc,(unsigned long long));FN(void,libc_free,(void *));
struct VmTable{void *fn[8];};
struct Request{const void *owner;unsigned tag;char url[768],header[64],value[256];char *body;};   // body: JSON for a POST (libc_malloc, freed by the worker)
struct Response{const void *owner;StatsHttpResult result;};
static unsigned char lock;static Request requests[32];static unsigned request_head,request_count;static Response responses[32];static unsigned response_count;
static HANDLE workers[3];static JavaVM *vm;static int stop;
typedef DWORD (WINAPI *WaitFn)(HANDLE,DWORD);static WaitFn wait_for;
static void acquire(){while(__atomic_test_and_set(&lock,__ATOMIC_ACQUIRE)){} }static void release(){__atomic_clear(&lock,__ATOMIC_RELEASE);}
static bool exception(JNIEnv *env){if((*env)->ExceptionCheck(env)){(*env)->ExceptionClear(env);return true;}return false;}
static StatsHttpResult fetch(JNIEnv *env,const Request &job){StatsHttpResult result={job.tag,0,nullptr};auto t=*env;if(t->PushLocalFrame(env,64)<0){exception(env);return result;}
 jclass url_class=t->FindClass(env,"java/net/URL"),connection_class=t->FindClass(env,"java/net/URLConnection"),http_class=t->FindClass(env,"java/net/HttpURLConnection"),stream_class=t->FindClass(env,"java/io/InputStream");if(exception(env)||!url_class||!connection_class||!http_class||!stream_class){t->PopLocalFrame(env,nullptr);return result;}
 jmethodID ctor=t->GetMethodID(env,url_class,"<init>","(Ljava/lang/String;)V"),open=t->GetMethodID(env,url_class,"openConnection","()Ljava/net/URLConnection;"),connect_timeout=t->GetMethodID(env,connection_class,"setConnectTimeout","(I)V"),read_timeout=t->GetMethodID(env,connection_class,"setReadTimeout","(I)V"),header=t->GetMethodID(env,connection_class,"setRequestProperty","(Ljava/lang/String;Ljava/lang/String;)V"),code=t->GetMethodID(env,http_class,"getResponseCode","()I"),input=t->GetMethodID(env,connection_class,"getInputStream","()Ljava/io/InputStream;"),error_stream=t->GetMethodID(env,http_class,"getErrorStream","()Ljava/io/InputStream;"),read=t->GetMethodID(env,stream_class,"read","([B)I"),close=t->GetMethodID(env,stream_class,"close","()V"),disconnect=t->GetMethodID(env,http_class,"disconnect","()V");
 if(exception(env)||!ctor||!open||!connect_timeout||!read_timeout||!header||!code||!input||!read||!close||!disconnect){t->PopLocalFrame(env,nullptr);return result;}
 jstring address=t->NewStringUTF(env,job.url);jobject url=address?t->NewObject(env,url_class,ctor,address):nullptr;jobject connection=url?t->CallObjectMethod(env,url,open):nullptr;
 if(exception(env)||!connection){t->PopLocalFrame(env,nullptr);return result;}
 t->CallVoidMethod(env,connection,connect_timeout,3000);t->CallVoidMethod(env,connection,read_timeout,3000);
 jstring user_agent=t->NewStringUTF(env,"User-Agent"),agent=t->NewStringUTF(env,"Mozilla/5.0");if(user_agent&&agent)t->CallVoidMethod(env,connection,header,user_agent,agent);
 if(job.header[0]){jstring name=t->NewStringUTF(env,job.header),value=t->NewStringUTF(env,job.value);if(name&&value)t->CallVoidMethod(env,connection,header,name,value);}
 if(job.body){   // POST application/json (Xadia / Coral batch lookups)
  jmethodID method=t->GetMethodID(env,http_class,"setRequestMethod","(Ljava/lang/String;)V"),output=t->GetMethodID(env,connection_class,"setDoOutput","(Z)V"),out_stream=t->GetMethodID(env,connection_class,"getOutputStream","()Ljava/io/OutputStream;");
  jclass os_class=t->FindClass(env,"java/io/OutputStream");jmethodID write=os_class?t->GetMethodID(env,os_class,"write","([B)V"):nullptr,os_close=os_class?t->GetMethodID(env,os_class,"close","()V"):nullptr;
  if(exception(env)||!method||!output||!out_stream||!write||!os_close){t->CallVoidMethod(env,connection,disconnect);exception(env);t->PopLocalFrame(env,nullptr);return result;}
  jstring post=t->NewStringUTF(env,"POST");t->CallVoidMethod(env,connection,method,post);t->CallVoidMethod(env,connection,output,(jboolean)1);
  jstring type_name=t->NewStringUTF(env,"Content-Type"),type_value=t->NewStringUTF(env,"application/json"),accept_name=t->NewStringUTF(env,"Accept");
  if(type_name&&type_value)t->CallVoidMethod(env,connection,header,type_name,type_value);if(accept_name&&type_value)t->CallVoidMethod(env,connection,header,accept_name,type_value);
  unsigned n=0;while(job.body[n])++n;jbyteArray bytes=t->NewByteArray(env,(jsize)n);if(bytes)t->SetByteArrayRegion(env,bytes,0,(jsize)n,(const jbyte *)job.body);
  jobject os=exception(env)||!bytes?nullptr:t->CallObjectMethod(env,connection,out_stream);if(exception(env))os=nullptr;
  if(!os){t->CallVoidMethod(env,connection,disconnect);exception(env);t->PopLocalFrame(env,nullptr);return result;}
  t->CallVoidMethod(env,os,write,bytes);bool failed=exception(env);t->CallVoidMethod(env,os,os_close);exception(env);
  if(failed){t->CallVoidMethod(env,connection,disconnect);exception(env);t->PopLocalFrame(env,nullptr);return result;}
 }
 result.status=t->CallIntMethod(env,connection,code);if(exception(env))result.status=0;
 jobject stream=result.status>=200&&result.status<400?t->CallObjectMethod(env,connection,input):(error_stream?t->CallObjectMethod(env,connection,error_stream):nullptr);
 if(exception(env))stream=nullptr;
 if(stream){const unsigned capacity=1024*1024;char *data=(char *)libc_malloc(capacity+1);jbyteArray buffer=t->NewByteArray(env,4096);unsigned used=0;double start=time_now();bool complete=false;
  if(data&&buffer){while(!__atomic_load_n(&stop,__ATOMIC_ACQUIRE)&&time_now()-start<12){jint n=t->CallIntMethod(env,stream,read,buffer);if(exception(env))break;if(n<0){complete=true;break;}if(!n)continue;if(n>4096||used+(unsigned)n>capacity)break;t->GetByteArrayRegion(env,buffer,0,n,(jbyte *)(data+used));if(exception(env))break;used+=(unsigned)n;}
   if(complete){data[used]=0;result.body=data;data=nullptr;}}
  if(data)libc_free(data);t->CallVoidMethod(env,stream,close);exception(env);
 }
 t->CallVoidMethod(env,connection,disconnect);exception(env);t->PopLocalFrame(env,nullptr);return result;
}
static DWORD WINAPI run(void *){JNIEnv *env=nullptr;auto table=(VmTable **)vm;auto attach=(int (*)(void *,void **,void *))(*table)->fn[7];auto detach=(int (*)(void *))(*table)->fn[5];if(!attach||attach(vm,(void **)&env,nullptr)||!env)return 1;
 while(!__atomic_load_n(&stop,__ATOMIC_ACQUIRE)){Request job={};bool have=false;acquire();if(request_count){job=requests[request_head];request_head=(request_head+1)%32;--request_count;have=true;}release();if(!have){Sleep(20);continue;}StatsHttpResult result=fetch(env,job);if(job.body)libc_free(job.body);acquire();if(response_count<32&&!__atomic_load_n(&stop,__ATOMIC_ACQUIRE))responses[response_count++]={job.owner,result};else if(result.body)libc_free(result.body);release();}
 detach(vm);return 0;
}
static bool enqueue(Jvm *j,const void *owner,unsigned tag,const char *url,const char *header,const char *value,const char *body);
extern "C" bool stats_http_request(Jvm *j,const void *owner,unsigned tag,const char *url,const char *header,const char *value){return enqueue(j,owner,tag,url,header,value,nullptr);}
extern "C" bool stats_http_post(Jvm *j,const void *owner,unsigned tag,const char *url,const char *header,const char *value,const char *body){return enqueue(j,owner,tag,url,header,value,body?body:"");}
static bool enqueue(Jvm *j,const void *owner,unsigned tag,const char *url,const char *header,const char *value,const char *body){if(!j||!owner||!url||(!stats_starts(url,"https://")&&!stats_starts(url,"http://")))return false;
 if(!workers[0]){if((*j->env)->GetJavaVM(j->env,&vm)||!vm)return false;wait_for=(WaitFn)GetProcAddress(GetModuleHandleA("kernel32.dll"),"WaitForSingleObject");if(!wait_for)return false;__atomic_store_n(&stop,0,__ATOMIC_RELEASE);workers[0]=CreateThread(nullptr,0,run,nullptr,0,nullptr);if(!workers[0])return false;for(int i=1;i<3;++i)workers[i]=CreateThread(nullptr,0,run,nullptr,0,nullptr);}
 Request job={};job.owner=owner;job.tag=tag;stats_copy(job.url,url,sizeof(job.url));stats_copy(job.header,header?header:"",sizeof(job.header));stats_copy(job.value,value?value:"",sizeof(job.value));
 if(body){unsigned n=0;while(body[n])++n;job.body=(char *)libc_malloc(n+1);if(!job.body)return false;for(unsigned i=0;i<=n;++i)job.body[i]=body[i];}
 acquire();bool accepted=request_count<32;if(accepted){requests[(request_head+request_count++)%32]=job;}release();if(!accepted&&job.body)libc_free(job.body);return accepted;
}
extern "C" bool stats_http_poll(const void *owner,StatsHttpResult *out){acquire();bool found=false;for(unsigned i=0;i<response_count;++i)if(responses[i].owner==owner){*out=responses[i].result;for(unsigned k=i+1;k<response_count;++k)responses[k-1]=responses[k];--response_count;found=true;break;}release();return found;}
extern "C" void stats_http_release(StatsHttpResult *result){if(result->body)libc_free(result->body);result->body=nullptr;}
extern "C" void stats_http_shutdown(){__atomic_store_n(&stop,1,__ATOMIC_RELEASE);for(auto &worker:workers)if(worker){wait_for(worker,0xffffffff);CloseHandle(worker);worker=nullptr;}acquire();for(unsigned i=0;i<response_count;++i)if(responses[i].result.body)libc_free(responses[i].result.body);for(unsigned i=0;i<request_count;++i){char *&b=requests[(request_head+i)%32].body;if(b){libc_free(b);b=nullptr;}}response_count=request_head=request_count=0;release();}
