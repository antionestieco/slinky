// Windows entry of the client DLL: it is injected into the game process (LoadLibrary), so DllMain only starts the
// start-up thread (slinky_setup runs JNI and file I/O, which must not happen under the loader lock).
#include "slinky/platform.h"
#include "slinky/win32.h"

extern "C" void start_unload_thread(HMODULE self);   // protected/input.cpp: unload thread (teardown, then FreeLibraryAndExitThread)

// ---- one client per game: slinky.dll refuses to start next to a second copy of itself ----
// The running client holds the mutex Local\OpenSlinky-Slinky-<pid>. CreateMutexW / MessageBoxW are looked up at run
// time so the import table stays the one of the original image.
typedef HANDLE (WINAPI *CreateMutexWFn)(void *security, BOOL owner, const wchar_t *name);
typedef int (WINAPI *MessageBoxWFn)(HWND owner, const wchar_t *text, const wchar_t *title, UINT type);
#define OWN_TAG L"Slinky"
static const char *const own_dll = "slinky.dll";
static const wchar_t *const refused_copy = L"Slinky is already running in this game, so the second copy was not started.";
static HANDLE g_instance_mutex;
static void instance_name(wchar_t *out, const wchar_t *tag) {   // Local\OpenSlinky-<tag>-<pid>
    const wchar_t *prefix = L"Local\\OpenSlinky-";
    unsigned n = 0;
    for (const wchar_t *p = prefix; *p; ++p) out[n++] = *p;
    for (const wchar_t *p = tag; *p; ++p) out[n++] = *p;
    out[n++] = L'-';
    wchar_t digits[12]; unsigned d = 0;
    DWORD pid = GetCurrentProcessId();
    do { digits[d++] = (wchar_t)(L'0' + pid % 10); pid /= 10; } while (pid && d < 12);
    while (d) out[n++] = digits[--d];
    out[n] = 0;
}
// 0: this client may start; 1: a second copy of it is running
static int claim_instance(HMODULE self) {
    HMODULE kernel = GetModuleHandleA("kernel32.dll");
    auto create = kernel ? (CreateMutexWFn)GetProcAddress(kernel, "CreateMutexW") : nullptr;
    wchar_t name[64];
    HMODULE same = GetModuleHandleA(own_dll);
    if (same && same != self) return 1;   // the same DLL loaded from another folder
    if (create) {
        instance_name(name, OWN_TAG);
        HANDLE mine = create(0, 0, name);
        if (mine && GetLastError() == ERROR_ALREADY_EXISTS) { CloseHandle(mine); return 1; }
        g_instance_mutex = mine;
    }
    return 0;
}
static void show_refusal() {
    HMODULE user = GetModuleHandleA("user32.dll");
    if (!user) user = LoadLibraryA("user32.dll");
    auto box = user ? (MessageBoxWFn)GetProcAddress(user, "MessageBoxW") : nullptr;
    if (box) box(0, refused_copy, OWN_TAG, 0x30 | 0x10000 | 0x40000);   // MB_ICONWARNING | MB_SETFOREGROUND | MB_TOPMOST
}
// unload_thread (protected/input.cpp): the client is gone, another one may start
extern "C" void slinky_release_instance() {
    if (g_instance_mutex) { CloseHandle(g_instance_mutex); g_instance_mutex = 0; }
}

static DWORD start_thread(LPVOID self) {
    if (claim_instance((HMODULE)self)) {   // nothing is hooked or allocated yet: just leave again
        show_refusal();
        FreeLibraryAndExitThread((HMODULE)self, 0);
    }
    int status=slinky_setup(self);
    if (status&&status!=0x6f000001) start_unload_thread((HMODULE)self);   // failed: report was printed, take the DLL out again
    return 0;
}

extern "C" BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, void *) {
    if (reason == 1 /* DLL_PROCESS_ATTACH */) {
        DisableThreadLibraryCalls(self);
        CloseHandle(CreateThread(0, 0, start_thread, self, 0, 0));
    }
    return 1;
}

// logging removed (owner): no debugger output, stderr or %TEMP%\slinky.log any more
extern "C" void slinky_log_write(const char *) {}

// ---- OpenGL: wglGetProcAddress for extensions, opengl32 itself for GL 1.1 ----
typedef void *(WINAPI *WglGetProcAddress)(const char *);
extern "C" void *slinky_gl_get_proc(const char *name) {
    static HMODULE gl;
    static WglGetProcAddress wgl;
    if (!gl) {
        gl = GetModuleHandleA("opengl32");
        if (!gl) gl = LoadLibraryA("opengl32.dll");
        if (!gl) return 0;
        wgl = (WglGetProcAddress)GetProcAddress(gl, "wglGetProcAddress");
    }
    void *p = wgl ? wgl(name) : 0;
    if (p && p != (void *)1 && p != (void *)2 && p != (void *)3 && p != (void *)-1) return p;   // wgl failure values
    return GetProcAddress(gl, name);
}
