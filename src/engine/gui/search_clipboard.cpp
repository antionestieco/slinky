#include "slinky/win32.h"
static void *user(const char *name){return GetProcAddress(GetModuleHandleA("user32.dll"),name);}
extern "C" bool search_modifier(int key){auto get=(short(WINAPI *)(int))user("GetKeyState");return get&&(get(key)&0x8000);}
extern "C" bool search_clipboard_copy(const char *text,unsigned size){
 auto open=(BOOL(WINAPI *)(HWND))user("OpenClipboard");auto close=(BOOL(WINAPI *)())user("CloseClipboard");auto empty=(BOOL(WINAPI *)())user("EmptyClipboard");auto set=(HANDLE(WINAPI *)(UINT,HANDLE))user("SetClipboardData");
 auto kernel=GetModuleHandleA("kernel32.dll");auto alloc=(HANDLE(WINAPI *)(UINT,size_t))GetProcAddress(kernel,"GlobalAlloc");auto lock=(void *(WINAPI *)(HANDLE))GetProcAddress(kernel,"GlobalLock");auto unlock=(BOOL(WINAPI *)(HANDLE))GetProcAddress(kernel,"GlobalUnlock");auto free=(HANDLE(WINAPI *)(HANDLE))GetProcAddress(kernel,"GlobalFree");
 if(!size||!open||!close||!empty||!set||!alloc||!lock||!unlock||!free)return false;
 wchar_t wide[102];int n=MultiByteToWideChar(65001,8,text,(int)size,wide,101);if(n<=0)return false;wide[n]=0;HANDLE memory=alloc(2,(n+1)*sizeof(wchar_t));if(!memory)return false;auto dest=(wchar_t *)lock(memory);if(!dest){free(memory);return false;}for(int i=0;i<=n;++i)dest[i]=wide[i];unlock(memory);
 bool ok=false;if(open(nullptr)){if(empty())ok=set(13,memory)!=nullptr;close();}if(!ok)free(memory);return ok;
}
extern "C" bool search_clipboard_paste(char *out,unsigned capacity){
 auto open=(BOOL(WINAPI *)(HWND))user("OpenClipboard");auto close=(BOOL(WINAPI *)())user("CloseClipboard");auto get=(HANDLE(WINAPI *)(UINT))user("GetClipboardData");auto kernel=GetModuleHandleA("kernel32.dll");auto lock=(void *(WINAPI *)(HANDLE))GetProcAddress(kernel,"GlobalLock");auto unlock=(BOOL(WINAPI *)(HANDLE))GetProcAddress(kernel,"GlobalUnlock");
 if(!open||!close||!get||!lock||!unlock||!open(nullptr))return false;bool ok=false;HANDLE memory=get(13);auto wide=memory?(const wchar_t *)lock(memory):nullptr;if(wide){unsigned n=0;while(wide[n]&&wide[n]>=32&&n<100)++n;if(n&&wide[n-1]>=0xd800&&wide[n-1]<=0xdbff)--n;while(n){int bytes=WideCharToMultiByte(65001,0,wide,n,out,capacity-1,nullptr,nullptr);if(bytes>0){out[bytes]=0;ok=true;break;}--n;if(n&&wide[n-1]>=0xd800&&wide[n-1]<=0xdbff)--n;}unlock(memory);}close();return ok;
}
