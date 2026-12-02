// Screenshare Proof's GPU presentation, a port of Stitch's captureSafeGpu.cpp (fusion-plus menu/hooks): the protected
// layer never leaves the graphics card. It is blitted (flipped) into a Direct3D 11 texture shared with OpenGL through
// WGL_NV_DX_interop2, copied into a DXGI composition swap chain (premultiplied alpha) and shown by a DirectComposition
// visual of the protected window. No glReadPixels, no system-memory copy, no UpdateLayeredWindow, and the picture is
// the one of the frame being drawn (not one frame late), so the visuals stay on what they mark without showing a copy
// of the whole game frame under them.
// Capability detection, not a switch: a missing interop extension, Direct3D 11, DirectComposition or any failing step
// returns false and ss_proof.cpp builds the layered bitmap window instead (the old presentation).
// Every function runs on the game thread with the game's GL context current (the interop device belongs to it).
// No Windows SDK in this build: the few COM methods used are called through their vtable slots (checked against the
// 10.0.26100 SDK headers: dxgi.h, dxgi1_2.h, d3d11.h, dcomp.h).
#define SLINKY_GL_MACROS
#include "slinky/newmod.h"
#include "slinky/gl_slots.h"
#include "slinky/win32.h"

typedef long HRES;
struct Guid { unsigned long d1; unsigned short d2, d3; unsigned char d4[8]; };
static const Guid IID_DXGIFactory1 = {0x770aae78, 0xf26f, 0x4dba, {0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87}};
static const Guid IID_DXGIFactory2 = {0x50c83a1c, 0xe072, 0x4c48, {0x87, 0xb0, 0x36, 0x30, 0xfa, 0x36, 0xa6, 0xd0}};
static const Guid IID_DXGIDevice = {0x54ec77fa, 0x1377, 0x44e6, {0x8c, 0x32, 0x88, 0xfd, 0x5f, 0x44, 0xc8, 0x4c}};
static const Guid IID_DXGIDevice1 = {0x77db970f, 0x6276, 0x48ba, {0xba, 0x28, 0x07, 0x01, 0x43, 0xb4, 0x39, 0x2c}};
static const Guid IID_D3D11Texture2D = {0x6f15aaf2, 0xd208, 0x4e89, {0x9a, 0xb4, 0x48, 0x95, 0x35, 0xd3, 0x4f, 0x9c}};
static const Guid IID_DCompositionDevice = {0xc37ea93a, 0xe7aa, 0x450d, {0xb1, 0x6f, 0x97, 0x46, 0xcb, 0x04, 0x07, 0xf3}};

// vtable slots
enum {
    UNK_QueryInterface = 0, UNK_Release = 2,
    DXGIObject_GetParent = 6,
    DXGIFactory1_EnumAdapters1 = 12,
    DXGIFactory2_CreateSwapChainForComposition = 24,
    DXGIAdapter1_GetDesc1 = 10,
    DXGIDevice_GetAdapter = 7,
    DXGIDevice1_SetMaximumFrameLatency = 12,
    DXGISwapChain_Present = 8, DXGISwapChain_GetBuffer = 9, DXGISwapChain_ResizeBuffers = 13,
    D3D11Device_CreateTexture2D = 5,
    D3D11Context_CopyResource = 47, D3D11Context_ClearState = 110, D3D11Context_Flush = 111,
    DCompDevice_Commit = 3, DCompDevice_CreateTargetForHwnd = 6, DCompDevice_CreateVisual = 7,
    DCompTarget_SetRoot = 3,
    DCompVisual_SetContent = 15,
};
template <class R, class... A> static inline R vcall(void *obj, int slot, A... a) {
    typedef R(WINAPI * F)(void *, A...);
    return ((F)(*(void ***)obj)[slot])(obj, a...);
}
static void com_release(void *&p) {
    if (p) vcall<unsigned long>(p, UNK_Release);
    p = nullptr;
}

struct AdapterDesc1 {                  // DXGI_ADAPTER_DESC1
    wchar_t description[128];
    UINT vendor, device, subsys, revision;
    size_t dedicated_video, dedicated_system, shared_system;
    DWORD luid_low; long luid_high;
    UINT flags;
};
struct SwapDesc1 {                     // DXGI_SWAP_CHAIN_DESC1
    UINT width, height, format; BOOL stereo; UINT sample_count, sample_quality, usage, buffer_count, scaling, swap_effect, alpha_mode, flags;
};
struct Tex2DDesc {                     // D3D11_TEXTURE2D_DESC
    UINT width, height, mips, array, format, sample_count, sample_quality, usage, bind, cpu, misc;
};
enum : UINT {
    FMT_B8G8R8A8 = 87, USAGE_RENDER_TARGET_OUTPUT = 0x20, SCALING_STRETCH = 0, EFFECT_FLIP_SEQUENTIAL = 3, EFFECT_FLIP_DISCARD = 4,
    ALPHA_PREMULTIPLIED = 1, BIND_SHADER_RESOURCE = 0x8, BIND_RENDER_TARGET = 0x20, CREATE_BGRA_SUPPORT = 0x20, SDK_VERSION = 7,
    PRESENT_DO_NOT_WAIT = 0x8, ADAPTER_SOFTWARE = 2,
};
static const HRES ERR_NOT_FOUND = (HRES)0x887A0002, ERR_STILL_DRAWING = (HRES)0x887A000A;

typedef HRES(WINAPI *CreateDeviceF)(void *, int, HMODULE, UINT, const int *, UINT, UINT, void **, int *, void **);
typedef HRES(WINAPI *CreateFactoryF)(const Guid &, void **);
typedef HRES(WINAPI *CompositionDeviceF)(void *, const Guid &, void **);
typedef void *(WINAPI *WglProcF)(const char *);
typedef void *(WINAPI *WglCurrentF)();
typedef const char *(WINAPI *ExtensionsF)(void *);
typedef HANDLE(WINAPI *DxOpenF)(void *);
typedef BOOL(WINAPI *DxCloseF)(HANDLE);
typedef HANDLE(WINAPI *DxRegisterF)(HANDLE, void *, GLuint, GLenum, GLenum);
typedef BOOL(WINAPI *DxUnregisterF)(HANDLE, HANDLE);
typedef BOOL(WINAPI *DxLockF)(HANDLE, GLint, HANDLE *);

static struct {
    bool created;
    void *glrc;                        // the GL context the interop device was opened on
    DxOpenF open; DxCloseF close; DxRegisterF reg; DxUnregisterF unreg; DxLockF lock, unlock;
    HANDLE dev, obj;                   // interop device, the shared texture's registration
    GLuint rb, fb;                     // the shared texture as a GL renderbuffer, and its framebuffer
    void *device, *context, *factory, *swap, *tex, *comp, *target, *visual;
    int w, h;
} g;
static WglCurrentF s_wgl_current_context;
// why the last ssp_gpu_create failed, or the adapter it opened (for the status file)
static char s_status[200];
static void set_status(const char *a, const char *b = nullptr) {
    int n = 0;
    for (const char *t = a; t && *t && n < (int)sizeof s_status - 1; t++) s_status[n++] = *t;
    for (const char *t = b; t && *t && n < (int)sizeof s_status - 1; t++) s_status[n++] = *t;
    s_status[n] = 0;
}
extern "C" const char *ssp_gpu_status() { return s_status; }
#define GPU_FAIL(msg) do { set_status(msg); return false; } while (0)

static bool str_has(const char *s, const char *word) {
    if (!s) return false;
    for (; *s; s++) {
        const char *a = s, *b = word;
        while (*a && *b && *a == *b) { a++; b++; }
        if (!*b) return true;
    }
    return false;
}
static void *wgl_proc(WglProcF get, const char *name) {
    void *p = get(name);
    long long v = (long long)p;
    return v > 3 || v < -1 ? p : nullptr;   // some drivers return 1, 2, 3 or -1 for "missing"
}
// The PCI vendor of the adapter OpenGL renders on (from GL_VENDOR), 0 when not recognised.
static UINT gl_vendor_id() {
    const char *v = (const char *)glGetString(GL_VENDOR);
    if (str_has(v, "NVIDIA")) return 0x10de;
    if (str_has(v, "ATI") || str_has(v, "AMD") || str_has(v, "Advanced Micro")) return 0x1002;
    if (str_has(v, "Intel")) return 0x8086;
    return 0;
}

static void destroy_targets(bool gl_current) {
    if (g.obj && gl_current) g.unreg(g.dev, g.obj);
    g.obj = nullptr;
    com_release(g.tex);
}
static bool create_targets(int w, int h) {
    Tex2DDesc d = {};
    d.width = (UINT)w;
    d.height = (UINT)h;
    d.mips = 1;
    d.array = 1;
    d.format = FMT_B8G8R8A8;
    d.sample_count = 1;
    d.bind = BIND_RENDER_TARGET | BIND_SHADER_RESOURCE;
    if (vcall<HRES>(g.device, D3D11Device_CreateTexture2D, (const Tex2DDesc *)&d, (const void *)nullptr, &g.tex) < 0 || !g.tex) return false;
    if (!g.rb) glGenRenderbuffers(1, &g.rb);
    if (!g.fb) glGenFramebuffers(1, &g.fb);
    g.obj = g.reg(g.dev, g.tex, g.rb, GL_RENDERBUFFER, 0x0002);   // WGL_ACCESS_WRITE_DISCARD_NV
    if (!g.obj) return false;
    HANDLE obj = g.obj;
    if (!g.lock(g.dev, 1, &obj)) return false;
    GLint prev_fb = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prev_fb);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g.fb);
    glFramebufferRenderbuffer(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, g.rb);
    bool complete = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)prev_fb);
    g.unlock(g.dev, 1, &obj);
    return complete;
}

extern "C" void ssp_gpu_release(bool gl_current) {
    // interop registrations first (they need the GL context), then the interop device, then Direct3D
    destroy_targets(gl_current);
    if (gl_current) {
        if (g.fb) glDeleteFramebuffers(1, &g.fb);
        if (g.rb) glDeleteRenderbuffers(1, &g.rb);
        if (g.dev) g.close(g.dev);
    }
    com_release(g.visual);
    com_release(g.target);
    com_release(g.comp);
    com_release(g.swap);
    if (g.context) {
        vcall<void>(g.context, D3D11Context_ClearState);
        vcall<void>(g.context, D3D11Context_Flush);
    }
    com_release(g.context);
    com_release(g.factory);
    com_release(g.device);
    __builtin_memset(&g, 0, sizeof g);
}

// The game's context is current. Opens the interop device, Direct3D 11 and the DirectComposition target of `window`
// (made WS_EX_NOREDIRECTIONBITMAP). The swap chain and the shared texture follow with the first present.
extern "C" bool ssp_gpu_create(HWND window) {
    if (g.created) return true;
    HMODULE gl = GetModuleHandleA("opengl32.dll");
    WglProcF get = gl ? (WglProcF)GetProcAddress(gl, "wglGetProcAddress") : nullptr;
    WglCurrentF current_dc = gl ? (WglCurrentF)GetProcAddress(gl, "wglGetCurrentDC") : nullptr;
    s_wgl_current_context = gl ? (WglCurrentF)GetProcAddress(gl, "wglGetCurrentContext") : nullptr;
    if (!get || !current_dc || !s_wgl_current_context || !pGlGetString || !pGlGenRenderbuffers || !pGlFramebufferRenderbuffer ||
        !pGlDeleteRenderbuffers || !pGlBlitFramebuffer || !pGlCheckFramebufferStatus)
        GPU_FAIL("GL entry points missing");
    ExtensionsF ext = (ExtensionsF)wgl_proc(get, "wglGetExtensionsStringARB");
    if (!ext || !str_has(ext(current_dc()), "WGL_NV_DX_interop2")) GPU_FAIL("the graphics driver has no WGL_NV_DX_interop2");
    g.open = (DxOpenF)wgl_proc(get, "wglDXOpenDeviceNV");
    g.close = (DxCloseF)wgl_proc(get, "wglDXCloseDeviceNV");
    g.reg = (DxRegisterF)wgl_proc(get, "wglDXRegisterObjectNV");
    g.unreg = (DxUnregisterF)wgl_proc(get, "wglDXUnregisterObjectNV");
    g.lock = (DxLockF)wgl_proc(get, "wglDXLockObjectsNV");
    g.unlock = (DxLockF)wgl_proc(get, "wglDXUnlockObjectsNV");
    if (!g.open || !g.close || !g.reg || !g.unreg || !g.lock || !g.unlock) GPU_FAIL("WGL_NV_DX_interop2 entry points missing");

    HMODULE d3d11 = LoadLibraryA("d3d11.dll"), dxgi = LoadLibraryA("dxgi.dll"), dcomp = LoadLibraryA("dcomp.dll");
    CreateDeviceF create_device = d3d11 ? (CreateDeviceF)GetProcAddress(d3d11, "D3D11CreateDevice") : nullptr;
    CreateFactoryF create_factory = dxgi ? (CreateFactoryF)GetProcAddress(dxgi, "CreateDXGIFactory1") : nullptr;
    CompositionDeviceF create_comp = dcomp ? (CompositionDeviceF)GetProcAddress(dcomp, "DCompositionCreateDevice") : nullptr;
    if (!create_device || !create_factory || !create_comp) GPU_FAIL("Direct3D 11 / DirectComposition unavailable");
    void *factory1 = nullptr;
    if (create_factory(IID_DXGIFactory1, &factory1) < 0 || !factory1) GPU_FAIL("no DXGI factory");
    g.created = true;   // from here ssp_gpu_release frees the partial state
    g.glrc = s_wgl_current_context();

    // The interop device must be on the adapter OpenGL renders on (on a laptop: the NVIDIA / AMD chip the game runs on,
    // not the integrated one that drives the screen). Adapters of the GL vendor are tried first, then the rest; the
    // first one the driver accepts is kept.
    static const int levels[] = {0xb100, 0xb000, 0xa100, 0xa000};   // 11_1, 11_0, 10_1, 10_0
    UINT want_vendor = gl_vendor_id();
    for (int pass = want_vendor ? 0 : 1; pass < 2 && !g.dev; pass++) {
        for (UINT i = 0; !g.dev; i++) {
            void *adapter = nullptr;
            HRES hr = vcall<HRES>(factory1, DXGIFactory1_EnumAdapters1, i, &adapter);
            if (hr == ERR_NOT_FOUND || hr < 0 || !adapter) break;
            AdapterDesc1 desc = {};
            vcall<HRES>(adapter, DXGIAdapter1_GetDesc1, &desc);
            bool vendor_match = desc.vendor == want_vendor;
            if ((desc.flags & ADAPTER_SOFTWARE) || (pass == 0) != vendor_match) { com_release(adapter); continue; }
            void *device = nullptr, *context = nullptr;
            int level = 0;
            hr = create_device(adapter, 0 /* D3D_DRIVER_TYPE_UNKNOWN */, nullptr, CREATE_BGRA_SUPPORT, levels, 4, SDK_VERSION, &device, &level, &context);
            if (hr < 0 && hr == (HRES)0x80070057)   // E_INVALIDARG: no 11_1 on this system, try without it
                hr = create_device(adapter, 0, nullptr, CREATE_BGRA_SUPPORT, levels + 1, 3, SDK_VERSION, &device, &level, &context);
            com_release(adapter);
            if (hr < 0 || !device) { com_release(device); com_release(context); continue; }
            HANDLE opened = g.open(device);
            if (!opened) { com_release(device); com_release(context); continue; }
            g.dev = opened;
            g.device = device;
            g.context = context;
            char name[128];
            int len = WideCharToMultiByte(65001, 0, desc.description, -1, name, sizeof name, nullptr, nullptr);
            set_status("adapter ", len > 0 ? name : "?");
        }
    }
    com_release(factory1);
    if (!g.dev) GPU_FAIL("no graphics adapter accepts OpenGL/Direct3D sharing");
    // the swap chain comes from the factory of this device's adapter; at most one frame queued
    void *dxgi_device = nullptr, *owner = nullptr, *dxgi_device1 = nullptr;
    if (vcall<HRES>(g.device, UNK_QueryInterface, &IID_DXGIDevice, &dxgi_device) < 0 || !dxgi_device) GPU_FAIL("no DXGI device");
    if (vcall<HRES>(dxgi_device, DXGIDevice_GetAdapter, &owner) >= 0 && owner) {
        vcall<HRES>(owner, DXGIObject_GetParent, &IID_DXGIFactory2, &g.factory);
        com_release(owner);
    }
    if (vcall<HRES>(g.device, UNK_QueryInterface, &IID_DXGIDevice1, &dxgi_device1) >= 0 && dxgi_device1) {
        vcall<HRES>(dxgi_device1, DXGIDevice1_SetMaximumFrameLatency, 1u);
        com_release(dxgi_device1);
    }
    HRES hr = g.factory ? create_comp(dxgi_device, IID_DCompositionDevice, &g.comp) : -1;
    com_release(dxgi_device);
    if (hr < 0 || !g.comp) GPU_FAIL("no DirectComposition device");
    if (vcall<HRES>(g.comp, DCompDevice_CreateTargetForHwnd, window, (BOOL)1, &g.target) < 0 || !g.target) GPU_FAIL("no DirectComposition target");
    if (vcall<HRES>(g.comp, DCompDevice_CreateVisual, &g.visual) < 0 || !g.visual) GPU_FAIL("no DirectComposition visual");
    if (vcall<HRES>(g.target, DCompTarget_SetRoot, g.visual) < 0) GPU_FAIL("DirectComposition SetRoot failed");
    return true;
}

// Still the context the interop device was opened on? (A new GL context needs a new interop device.)
extern "C" bool ssp_gpu_context_ok() {
    return g.created && s_wgl_current_context && s_wgl_current_context() == g.glrc;
}

static bool resize(int w, int h) {
    destroy_targets(true);
    if (!g.swap) {
        SwapDesc1 d = {};
        d.width = (UINT)w;
        d.height = (UINT)h;
        d.format = FMT_B8G8R8A8;
        d.sample_count = 1;
        d.usage = USAGE_RENDER_TARGET_OUTPUT;
        d.buffer_count = 2;
        d.scaling = SCALING_STRETCH;
        d.swap_effect = EFFECT_FLIP_DISCARD;
        d.alpha_mode = ALPHA_PREMULTIPLIED;
        HRES hr = vcall<HRES>(g.factory, DXGIFactory2_CreateSwapChainForComposition, g.device, (const SwapDesc1 *)&d, (void *)nullptr, &g.swap);
        if (hr < 0 || !g.swap) {   // older DXGI: the flip model of Windows 8
            d.swap_effect = EFFECT_FLIP_SEQUENTIAL;
            hr = vcall<HRES>(g.factory, DXGIFactory2_CreateSwapChainForComposition, g.device, (const SwapDesc1 *)&d, (void *)nullptr, &g.swap);
        }
        if (hr < 0 || !g.swap) return false;
        if (vcall<HRES>(g.visual, DCompVisual_SetContent, g.swap) < 0) return false;
        if (vcall<HRES>(g.comp, DCompDevice_Commit) < 0) return false;
    } else if (vcall<HRES>(g.swap, DXGISwapChain_ResizeBuffers, 0u, (UINT)w, (UINT)h, 0u /* DXGI_FORMAT_UNKNOWN */, 0u) < 0) {
        return false;
    }
    if (!create_targets(w, h)) return false;
    g.w = w;
    g.h = h;
    return true;
}

// Shows the w x h picture of framebuffer `src` (GL rows from the bottom). The caller saved the GL state and puts it
// back (framebuffer bindings change here). 1: shown, 2: the compositor was busy and this frame was dropped (the next
// one carries the news), 0: a step failed (the caller falls back to the layered window).
extern "C" int ssp_gpu_present(unsigned src, int w, int h) {
    if (!g.created || w <= 0 || h <= 0) return 0;
    if ((!g.swap || !g.obj || w != g.w || h != g.h) && !resize(w, h)) return 0;
    HANDLE obj = g.obj;
    if (!g.lock(g.dev, 1, &obj)) return 0;
    // upside down: GL rows count from the bottom, Direct3D's from the top
    glBindFramebuffer(GL_READ_FRAMEBUFFER, src);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g.fb);
    glBlitFramebuffer(0, 0, w, h, 0, h, w, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, src);
    g.unlock(g.dev, 1, &obj);
    void *back = nullptr;
    if (vcall<HRES>(g.swap, DXGISwapChain_GetBuffer, 0u, &IID_D3D11Texture2D, &back) < 0 || !back) return 0;
    vcall<void>(g.context, D3D11Context_CopyResource, back, g.tex);
    com_release(back);
    // never wait for the compositor
    HRES hr = vcall<HRES>(g.swap, DXGISwapChain_Present, 0u, PRESENT_DO_NOT_WAIT);
    if (hr == ERR_STILL_DRAWING) return 2;
    return hr < 0 ? 0 : 1;
}
