// Screenshare Proof: keeps everything the client draws out of recordings and screenshares (OBS game / window /
// display capture, Discord, the Windows capture APIs) while it stays on your screen. Same idea as Stitch's
// capture-safe overlay (fusion-plus menu/hooks/wglSwapBuffers.cpp): the client's pixels never reach the game's
// frame; they go to a separate top-level window over the game that Windows excludes from capture
// (SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE)).
//
// Which pixels:
//   * 2D (click GUI, HUD, notifications, mod overlay): already drawn into the NanoVG render target, which
//     hook_update_display normally pastes over the frame (draw_framebuffer_texture_over_screen). Here it goes to
//     the protected window instead.
//   * the world pass (render_world_events: every EV_RENDER_WORLD / EV_RENDER_2D module, ESP, trajectories,
//     nametags, indicators, ...) and Chams' through-wall pass: the frame is copied before the client draws
//     (snapshot A), the client draws as always into the game's own framebuffer (its depth buffer, blend modes,
//     Minecraft's font renderer all work unchanged), the result is copied (B), every pixel where B differs from A
//     is written to the protected layer (B's colour, opaque), and A is copied back: the game frame that a capture
//     sees never contains the client's drawing.
// Presentation (2026-11-30, Stitch's capture-safe GPU path, fusion-plus menu/hooks/captureSafeGpu.cpp): the protected
// layer + the 2D target stay on the graphics card (ss_proof_gpu.cpp: Direct3D 11 texture shared with GL ->
// composition swap chain -> DirectComposition visual of the protected window), in the same frame the game draws. No
// readback, and the world visuals land on the frame they were drawn for, so nothing has to be anchored by showing a
// copy of the game frame under them (that copy made the whole game look a frame behind with visuals on).
// Fallback when the driver has no GL/Direct3D sharing or any GPU step fails: the layered bitmap below (read back
// once a frame, two pixel-pack buffers, one frame behind, shown with UpdateLayeredWindow); that path keeps the
// anchoring copy, since its picture is a frame late.
// Caveats (also in the module description): the protected window is above the game, so world visuals now cover
// your hand and Minecraft's own screens; needs Windows 10 2004 or newer (checked with the real build number, as
// Stitch does: before 19041 Windows quietly treats WDA_EXCLUDEFROMCAPTURE as WDA_MONITOR, which shows the window
// as a black box in recordings instead of leaving it out).
//
// Window life (2026-11-25, after Stitch's capture-safe fixes, fusion-plus docs/audits/2026-10-19-capture-safe-*.md):
//   * the window covered is the one the game's GL context draws to (WindowFromDC(wglGetCurrentDC())), the
//     subclassed input window only as a fallback; the protected window is owned by its top-level window.
//   * F11 / Borderless Fullscreen recreate the game window (LWJGL 2 destroys and creates it), and Windows destroys
//     the protected window with its owner. A dead window or a new game window now makes a new protected window
//     (before, the dead handle stayed and nothing was shown at all: no HUD, no menu, no visuals).
//   * Win10/11 always compose the desktop, and OpenGL "fullscreen" on Windows is a topmost popup over the monitor,
//     so windowed, borderless and fullscreen all work; there is no exclusive mode to switch away from.
//   * the window is placed on the game thread (SetWindowPos, which owns it); the present thread's
//     UpdateLayeredWindow keeps that place and size, so it never sends the game thread a message and waits on it.
//   * every call that takes window coordinates runs in the game window's DPI awareness (game thread and present
//     thread), so the overlay matches the game on every monitor and scale.
//   * the frame is anchored at the bottom-left of the client area, like the GL framebuffer it copies, so a frame
//     whose size lags a resize lines up with the game.
//   * hidden while the game is minimised or hidden, and while it is dragged or resized (the game draws no frames
//     then; the present thread notices the move and hides the stale picture).
// The layered bitmap fallback works on any GPU (DWM takes a system-memory bitmap). The GPU path picks the adapter
// OpenGL renders on (hybrid laptops: the dGPU) and presents through DirectComposition, not a GL swap of the protected
// window, so it does not have Stitch's old black-game-area bug either ("Optimizations for windowed games").
#define SLINKY_GL_MACROS
#include "slinky/newmod.h"
#include "slinky/gl_slots.h"
#include "slinky/win32.h"
#include "slinky/chat_prefix.h"

extern "C" void *init_our_module_handle;
extern "C" HWND slinky_game_window();
extern "C" void slinky_logf(const char *fmt, ...);
extern "C" void (**ptr_to_pGlBegin)(unsigned), (**ptr_to_pGlEnd)(), (**ptr_to_pGlVertex2f)(float, float),
    (**ptr_to_pGlPushAttrib)(unsigned), (**ptr_to_pGlPopAttrib)();
static void (**ptr_to_pGlTexCoord2f)(float, float) = (void (**)(float, float))&pGlTexCoord2f;
extern "C" bool ssp_gpu_create(HWND window);
extern "C" const char *ssp_gpu_status();
extern "C" bool ssp_gpu_context_ok();
extern "C" int ssp_gpu_present(unsigned src, int w, int h);
extern "C" void ssp_gpu_release(bool gl_current);
FN(void *, libc_malloc, (unsigned long long n));
FN(void, libc_free, (void *ptr));
FN(void, libc_memcpy_alt, (void *d, const void *s, unsigned long long n));

// ---- Win32 (resolved at run time: the image's import table is fixed) ----
struct SpRect { long left, top, right, bottom; };
struct SpPoint { long x, y; };
struct SpSize { long cx, cy; };
struct SpBlend { unsigned char op, flags, alpha, format; };
struct SpBmi { DWORD size; long w, h; unsigned short planes, bits; DWORD compression, image_size; long xppm, yppm; DWORD used, important; DWORD colors[4]; };
struct SpWndClass { UINT size, style; void *proc; int cls_extra, wnd_extra; HINSTANCE inst; void *icon, *cursor, *bg; const wchar_t *menu, *name; void *icon_sm; };
typedef void *(WINAPI *CreateWindowExWF)(DWORD, const wchar_t *, const wchar_t *, DWORD, int, int, int, int, HWND, void *, HINSTANCE, void *);
typedef unsigned short(WINAPI *RegisterClassExWF)(const SpWndClass *);
typedef BOOL(WINAPI *UnregisterClassWF)(const wchar_t *, HINSTANCE);
typedef BOOL(WINAPI *DestroyWindowF)(HWND);
typedef BOOL(WINAPI *ShowWindowF)(HWND, int);
typedef BOOL(WINAPI *UpdateLayeredWindowF)(HWND, void *, SpPoint *, SpSize *, void *, SpPoint *, DWORD, SpBlend *, DWORD);
typedef BOOL(WINAPI *SetAffinityF)(HWND, DWORD);
typedef BOOL(WINAPI *GetAffinityF)(HWND, DWORD *);
typedef BOOL(WINAPI *GetClientRectF)(HWND, SpRect *);
typedef BOOL(WINAPI *ClientToScreenF)(HWND, SpPoint *);
typedef BOOL(WINAPI *IsIconicF)(HWND);
typedef void *(WINAPI *GetDCF)(HWND);
typedef int(WINAPI *ReleaseDCF)(HWND, void *);
typedef void *(WINAPI *CreateCompatibleDCF)(void *);
typedef void *(WINAPI *CreateDIBSectionF)(void *, const SpBmi *, UINT, void **, HANDLE, DWORD);
typedef void *(WINAPI *SelectObjectF)(void *, void *);
typedef BOOL(WINAPI *DeleteObjectF)(void *);
typedef BOOL(WINAPI *DeleteDCF)(void *);
typedef BOOL(WINAPI *IsWindowF)(HWND);
typedef HWND(WINAPI *GetAncestorF)(HWND, UINT);
typedef BOOL(WINAPI *SetWindowPosF)(HWND, HWND, int, int, int, int, UINT);
typedef HWND(WINAPI *WindowFromDCF)(void *);
typedef void *(WINAPI *GetWindowDpiCtxF)(HWND);
typedef void *(WINAPI *SetThreadDpiCtxF)(void *);
typedef void *(WINAPI *WglGetCurrentDCF)();
typedef DWORD(WINAPI *MsgWaitF)(DWORD, const HANDLE *, BOOL, DWORD, DWORD);
typedef BOOL(WINAPI *PeekMessageWF)(void *, HWND, UINT, UINT, UINT);
struct SpOsVersion { DWORD size, major, minor, build, platform; wchar_t csd[128]; };
typedef long(WINAPI *RtlGetVersionF)(SpOsVersion *);
typedef int(WINAPI *GetClassNameWF)(HWND, wchar_t *, int);
typedef LONG_PTR(WINAPI *GetWindowLongPtrWF)(HWND, int);
typedef void *(WINAPI *MonitorFromWindowF)(HWND, DWORD);
struct SpMonitorInfo { DWORD size; SpRect monitor, work; DWORD flags; };
typedef BOOL(WINAPI *GetMonitorInfoWF)(void *, SpMonitorInfo *);
typedef BOOL(WINAPI *EnumWndProcF)(HWND, LPARAM);
typedef BOOL(WINAPI *EnumThreadWindowsF)(DWORD, EnumWndProcF, LPARAM);
typedef DWORD(WINAPI *DwordF)();
static struct {
    bool tried, ok;
    CreateWindowExWF create_window; RegisterClassExWF register_class; UnregisterClassWF unregister_class; DestroyWindowF destroy_window;
    ShowWindowF show_window; UpdateLayeredWindowF update_layered; SetAffinityF set_affinity; GetAffinityF get_affinity;
    GetClientRectF client_rect; ClientToScreenF client_to_screen; IsIconicF is_iconic; GetDCF get_dc; ReleaseDCF release_dc;
    CreateCompatibleDCF create_dc; CreateDIBSectionF create_dib; SelectObjectF select_object; DeleteObjectF delete_object; DeleteDCF delete_dc;
    IsWindowF is_window, is_window_visible; GetAncestorF get_ancestor; SetWindowPosF set_window_pos;
    // optional (missing: that refinement is skipped)
    ShowWindowF show_window_async; WindowFromDCF window_from_dc; WglGetCurrentDCF wgl_current_dc;
    GetWindowDpiCtxF window_dpi; SetThreadDpiCtxF set_thread_dpi; RtlGetVersionF rtl_get_version;
    MsgWaitF msg_wait; PeekMessageWF peek_message;
    GetClassNameWF class_name; GetWindowLongPtrWF window_long; MonitorFromWindowF monitor_from_window; GetMonitorInfoWF monitor_info;
    EnumThreadWindowsF enum_thread_windows; DwordF tick, thread_id; GetClientRectF window_rect;
    void *def_proc;
} w32;
static bool load_win32() {
    if (w32.tried) return w32.ok;
    w32.tried = true;
    HMODULE user = LoadLibraryA("user32.dll"), gdi = LoadLibraryA("gdi32.dll");
    if (!user || !gdi) return false;
#define U(f, n) w32.f = (decltype(w32.f))GetProcAddress(user, n)
#define G(f, n) w32.f = (decltype(w32.f))GetProcAddress(gdi, n)
    U(create_window, "CreateWindowExW"); U(register_class, "RegisterClassExW"); U(unregister_class, "UnregisterClassW");
    U(destroy_window, "DestroyWindow"); U(show_window, "ShowWindow"); U(update_layered, "UpdateLayeredWindow");
    U(set_affinity, "SetWindowDisplayAffinity"); U(get_affinity, "GetWindowDisplayAffinity"); U(client_rect, "GetClientRect");
    U(client_to_screen, "ClientToScreen"); U(is_iconic, "IsIconic"); U(get_dc, "GetDC"); U(release_dc, "ReleaseDC");
    G(create_dc, "CreateCompatibleDC"); G(create_dib, "CreateDIBSection"); G(select_object, "SelectObject");
    G(delete_object, "DeleteObject"); G(delete_dc, "DeleteDC");
    U(is_window, "IsWindow"); U(is_window_visible, "IsWindowVisible"); U(get_ancestor, "GetAncestor"); U(set_window_pos, "SetWindowPos");
    U(show_window_async, "ShowWindowAsync"); U(window_from_dc, "WindowFromDC");
    U(msg_wait, "MsgWaitForMultipleObjects"); U(peek_message, "PeekMessageW");
    U(window_dpi, "GetWindowDpiAwarenessContext"); U(set_thread_dpi, "SetThreadDpiAwarenessContext");   // Windows 10 1607+
    U(class_name, "GetClassNameW"); U(window_long, "GetWindowLongPtrW"); U(monitor_from_window, "MonitorFromWindow");
    U(monitor_info, "GetMonitorInfoW"); U(enum_thread_windows, "EnumThreadWindows"); U(window_rect, "GetWindowRect");
    if (HMODULE k = GetModuleHandleA("kernel32.dll")) {
        w32.tick = (DwordF)GetProcAddress(k, "GetTickCount");
        w32.thread_id = (DwordF)GetProcAddress(k, "GetCurrentThreadId");
    }
    w32.def_proc = GetProcAddress(user, "DefWindowProcW");
#undef U
#undef G
    if (HMODULE gl = GetModuleHandleA("opengl32.dll")) w32.wgl_current_dc = (WglGetCurrentDCF)GetProcAddress(gl, "wglGetCurrentDC");
    if (HMODULE nt = GetModuleHandleA("ntdll.dll")) w32.rtl_get_version = (RtlGetVersionF)GetProcAddress(nt, "RtlGetVersion");
    w32.ok = w32.create_window && w32.register_class && w32.unregister_class && w32.destroy_window && w32.show_window &&
             w32.update_layered && w32.set_affinity && w32.get_affinity && w32.client_rect && w32.client_to_screen && w32.is_iconic &&
             w32.get_dc && w32.release_dc && w32.create_dc && w32.create_dib && w32.select_object && w32.delete_object && w32.delete_dc &&
             w32.is_window && w32.is_window_visible && w32.get_ancestor && w32.set_window_pos && w32.def_proc;
    return w32.ok;
}
// Runs the Win32 calls of a scope in the game window's DPI awareness (a JVM thread's own awareness can differ from
// the window's; GetClientRect / ClientToScreen / SetWindowPos / UpdateLayeredWindow would then be scaled).
struct DpiScope {
    void *prev;
    explicit DpiScope(void *ctx) : prev(nullptr) { if (ctx && w32.set_thread_dpi) prev = w32.set_thread_dpi(ctx); }
    ~DpiScope() { if (prev) w32.set_thread_dpi(prev); }
};
static bool our_window(HWND h) {
    if (!h || !w32.is_window(h)) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    return pid == GetCurrentProcessId();
}
static HWND g_window;
static HWND g_owner;                   // the game window g_window covers (render_window() when it was made)
static const char *g_pick_how = "";    // how render_window() found it (status file)
// A window the protected window can cover: ours, shown (with all its parents), and with a client area unless it is
// minimised. (2026-11-30: before, the GL device context's window was taken even when hidden: a client drawing through
// a hidden helper window's DC made the protected window hide itself every frame, with the menu, HUD and visuals gone
// and no error. Stitch takes the window from the swap's DC, always the one on screen.)
static bool usable_window(HWND h) {
    if (!h || h == g_window || !our_window(h) || !w32.is_window_visible(h)) return false;
    HWND root = w32.get_ancestor(h, 2);
    if (w32.is_iconic(root ? root : h)) return true;   // minimised: kept, and hidden while it is
    SpRect cr;
    return w32.client_rect(h, &cr) && cr.right - cr.left > 0 && cr.bottom - cr.top > 0;
}
struct LargestWindow { HWND best; long long area; };
static BOOL WINAPI largest_window_proc(HWND h, LPARAM p) {
    LargestWindow *l = (LargestWindow *)p;
    SpRect cr;
    if (usable_window(h) && w32.client_rect(h, &cr)) {
        long long a = (long long)(cr.right - cr.left) * (cr.bottom - cr.top);
        if (a > l->area) { l->area = a; l->best = h; }
    }
    return 1;
}
// The window the game draws to (game thread, context current), by evidence: the GL device context's window, the one
// already covered, the subclassed input window, the foreground window when it is ours, and last the largest shown
// top-level window of this thread (LWJGL, GLFW and SDL make the game window on the render thread).
static HWND render_window() {
    if (w32.wgl_current_dc && w32.window_from_dc) {
        void *dc = w32.wgl_current_dc();
        HWND h = dc ? w32.window_from_dc(dc) : nullptr;
        if (usable_window(h)) { g_pick_how = "GL device context window"; return h; }
    }
    if (usable_window(g_owner)) return g_owner;
    HWND h = slinky_game_window();
    if (usable_window(h)) { g_pick_how = "input window"; return h; }
    HWND fg = GetForegroundWindow();
    if (usable_window(fg)) { g_pick_how = "foreground window"; return fg; }
    if (w32.enum_thread_windows && w32.thread_id) {
        LargestWindow l = {nullptr, 0};
        w32.enum_thread_windows(w32.thread_id(), largest_window_proc, (LPARAM)&l);
        if (l.best) { g_pick_how = "largest window of the render thread"; return l.best; }
    }
    return nullptr;
}

// ---- state ----
enum { WDA_EXCLUDEFROMCAPTURE = 0x11 };
static const wchar_t kClass[] = L"SlinkyScreenshareProof";
static void *g_dpi;                    // g_owner's DPI awareness context
static bool g_started;                 // a protected window was made since the module was turned on
static int g_no_window_frames;         // frames in a row without a game window to cover
static bool g_placed;
static SpPoint g_place_at;
static int g_place_w, g_place_h;
// read by the present thread while no frames come (the game is dragged or resized): where the game's client area
// was when the window was last placed
static volatile long g_watch_live, g_watch_x, g_watch_y, g_watch_w, g_watch_h;
static HWND volatile g_watch_window, g_watch_owner;
static bool g_class_registered;
static void *g_dc, *g_dib, *g_old_bitmap, *g_bits;
static int g_dib_w, g_dib_h;
static bool g_failed;                  // a step failed: protection off until the module is turned on again
static volatile unsigned char g_want;  // the module is on (written by the module toggle)
static bool g_gpu;                     // the protected window presents through ss_proof_gpu.cpp
static bool g_gpu_unavailable;         // the GPU path failed: layered windows until the module is turned on again

struct Target { GLuint fbo, tex; };
static Target t_a, t_b, t_layer;
static int g_w, g_h;                   // size of the targets
static GLuint g_pbo[2];
static int g_pbo_w[2], g_pbo_h[2];
static int g_pbo_next;
static bool g_pbo_empty[2];           // the frame read into that buffer had nothing to show
static GLuint g_diff_prog, g_copy_prog, g_opaque_prog;
static GLint u_diff_a, u_diff_b, u_copy_a, u_opaque_a;
static unsigned g_frame, g_layer_frame;    // g_layer_frame: the frame whose world layer t_layer holds
static bool g_shown_empty;
static bool g_job_busy;                // a job is with the present thread, its done not yet seen (game thread).
                                       // Cleared ONLY by that job's own done (worker_wait) or by the thread's exit
                                       // (worker_reap): a timed-out job stays busy and its buffer stays mapped

// ---- status file: %USERPROFILE%\.slinky\screenshare_proof.txt, rewritten each time the protected window is made
// (this build keeps no log; this is what to send when the protected window does not show on someone's PC) ----
static char g_diag[4096];
static int g_diag_len;
static void diag(const char *t) { for (; t && *t && g_diag_len < (int)sizeof g_diag - 1; t++) g_diag[g_diag_len++] = *t; }
static void diag_num(long long v) {
    char t[24];
    int n = 0;
    unsigned long long u = v < 0 ? (unsigned long long)-v : (unsigned long long)v;
    do { t[n++] = (char)('0' + u % 10); u /= 10; } while (u);
    if (v < 0) t[n++] = '-';
    char out[25];
    int k = 0;
    while (n) out[k++] = t[--n];
    out[k] = 0;
    diag(out);
}
static void diag_hex(unsigned long long v) {
    char out[19] = "0x";
    int n = 2;
    bool started = false;
    for (int i = 60; i >= 0; i -= 4) {
        int d = (int)(v >> i) & 15;
        if (!d && !started && i) continue;
        started = true;
        out[n++] = (char)(d < 10 ? '0' + d : 'a' + d - 10);
    }
    out[n] = 0;
    diag(out);
}
static void diag_wide(const wchar_t *w) {
    char t[256];
    int n = WideCharToMultiByte(65001, 0, w, -1, t, sizeof t, nullptr, nullptr);
    diag(n > 0 ? t : "?");
}
static void diag_flush() {
    const wchar_t *home = _wgetenv(L"USERPROFILE");
    if (!home || !home[0]) return;
    wchar_t path[300];
    int n = 0;
    for (; home[n] && n < 200; n++) path[n] = home[n];
    for (const wchar_t *t = L"\\.slinky"; *t; t++) path[n++] = *t;
    path[n] = 0;
    CreateDirectoryW(path, nullptr);
    for (const wchar_t *t = L"\\screenshare_proof.txt"; *t; t++) path[n++] = *t;
    path[n] = 0;
    HANDLE f = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE) return;
    DWORD done = 0;
    WriteFile(f, g_diag, (DWORD)g_diag_len, &done, nullptr);
    CloseHandle(f);
}
static void diag_window(const char *label, HWND h) {
    diag(label);
    if (!h) { diag("none\r\n"); return; }
    wchar_t cls[128] = L"?";
    if (w32.class_name) w32.class_name(h, cls, 128);
    diag("class \""); diag_wide(cls); diag("\"");
    SpRect cr = {};
    SpPoint org = {0, 0};
    w32.client_rect(h, &cr);
    w32.client_to_screen(h, &org);
    diag(", client "); diag_num(cr.right - cr.left); diag("x"); diag_num(cr.bottom - cr.top);
    diag(" at "); diag_num(org.x); diag(","); diag_num(org.y);
    if (w32.window_long) { diag(", style "); diag_hex((unsigned long long)w32.window_long(h, -16)); diag(" ex "); diag_hex((unsigned long long)w32.window_long(h, -20)); }
    diag(w32.is_window_visible(h) ? ", visible" : ", HIDDEN");
    if (w32.is_iconic(h)) diag(", minimised");
    if (w32.monitor_from_window && w32.monitor_info) {
        SpMonitorInfo mi = {};
        mi.size = sizeof mi;
        if (w32.monitor_info(w32.monitor_from_window(h, 2), &mi)) {
            diag(", monitor "); diag_num(mi.monitor.right - mi.monitor.left); diag("x"); diag_num(mi.monitor.bottom - mi.monitor.top);
            if (org.x == mi.monitor.left && org.y == mi.monitor.top && cr.right - cr.left == mi.monitor.right - mi.monitor.left &&
                cr.bottom - cr.top == mi.monitor.bottom - mi.monitor.top)
                diag(" (covers the monitor: fullscreen or borderless)");
        }
    }
    diag("\r\n");
}

static void diag_header() {
    g_diag_len = 0;
    diag("Slinky Screenshare Proof status (rewritten each time it starts; send this file when it does not work)\r\n");
    if (w32.rtl_get_version) {
        SpOsVersion v;
        v.size = sizeof v;
        if (w32.rtl_get_version(&v) == 0) { diag("Windows "); diag_num(v.major); diag("."); diag_num(v.minor); diag(" build "); diag_num(v.build); diag("\r\n"); }
    }
    if (pGlGetString) {
        diag("OpenGL: "); diag((const char *)glGetString(GL_VENDOR)); diag(" | "); diag((const char *)glGetString(GL_RENDERER));
        diag(" | "); diag((const char *)glGetString(GL_VERSION)); diag("\r\n");
    }
}
// every window the game might draw to (when none could be covered)
static void diag_candidates() {
    if (w32.wgl_current_dc && w32.window_from_dc) {
        void *dc = w32.wgl_current_dc();
        diag_window("GL device context window: ", dc ? w32.window_from_dc(dc) : nullptr);
    }
    diag_window("input window: ", slinky_game_window());
    diag_window("foreground window: ", GetForegroundWindow());
}
// ---- fullscreen: keep the game window composed ----
// A GL game window that covers its monitor exactly (the game's fullscreen, and the "borderless fullscreen" options of
// Lunar and Badlion, which only resize the same window) is scanned out directly by the driver (NVIDIA: the game's
// frames skip the desktop compositor). Nothing over it is drawn then, the protected window included: the menu, HUD and
// visuals were gone, with no error (2026-11-30, measured on an RTX 5080: the compositor's copy of the game went stale
// with the protected window on top). One pixel taller (the extra row is below the screen) the game is composed again,
// like any window, and the protected window shows. Put back when protection ends.
static HWND g_nudged;          // the game window made one pixel taller
static SpRect g_nudged_from;   // its rect before (the monitor's)
static DWORD g_nudge_at, g_nudge_checked;
static int g_nudge_fights;     // the game put it back right after: after a few, it is left alone
static bool g_nudge_gave_up;
static void fullscreen_nudge(HWND root) {
    if (!w32.window_rect || !w32.monitor_from_window || !w32.monitor_info || !w32.tick || g_nudge_gave_up) return;
    DWORD now = w32.tick();
    if (now - g_nudge_checked < 200) return;   // a few checks a second are enough
    g_nudge_checked = now;
    SpRect wr;
    SpMonitorInfo mi = {};
    mi.size = sizeof mi;
    if (!w32.window_rect(root, &wr) || !w32.monitor_info(w32.monitor_from_window(root, 2), &mi)) return;
    const SpRect &m = mi.monitor;
    if (wr.left != m.left || wr.top != m.top || wr.right != m.right || wr.bottom != m.bottom) return;
    if (g_nudged == root && g_nudge_at && now - g_nudge_at < 3000) {
        if (++g_nudge_fights >= 4) {
            g_nudge_gave_up = true;
            diag("fullscreen: the game keeps its window exactly the size of the screen; use windowed mode\r\n");
            diag_flush();
            return;
        }
    } else {
        g_nudge_fights = 0;
    }
    // SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER
    if (!w32.set_window_pos(root, nullptr, m.left, m.top, m.right - m.left, m.bottom - m.top + 1, 0x0004 | 0x0010 | 0x0200)) return;
    g_nudged = root;
    g_nudged_from = wr;
    g_nudge_at = now;
    diag("fullscreen: the game window covered the screen exactly (shown directly by the driver, nothing over it would "
         "show); made one pixel taller so it is composed\r\n");
    diag_flush();
}
static void fullscreen_restore() {
    HWND h = g_nudged;
    g_nudged = nullptr;
    g_nudge_at = g_nudge_checked = 0;
    g_nudge_fights = 0;
    g_nudge_gave_up = false;
    if (!h || !w32.window_rect || !w32.is_window(h)) return;
    SpRect wr;
    const SpRect &f = g_nudged_from;
    // only if it is still the way it was left (one pixel taller than the screen)
    if (!w32.window_rect(h, &wr) || wr.left != f.left || wr.top != f.top || wr.right != f.right || wr.bottom != f.bottom + 1) return;
    // SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_ASYNCWINDOWPOS
    w32.set_window_pos(h, nullptr, f.left, f.top, f.right - f.left, f.bottom - f.top, 0x0004 | 0x0010 | 0x0200 | 0x4000);
}

static void fail(const char *why) {
    if (g_failed) return;
    g_failed = true;
    fullscreen_restore();   // protection is off: the game may be scanned out directly again
    slinky_logf("Screenshare Proof: %s", why);
    if (!g_diag_len) diag_header();
    if (!g_window && w32.ok) diag_candidates();
    diag("STOPPED: "); diag(why); diag("\r\n");
    diag_flush();
}
// Never leave the player without menu, HUD and visuals: a frame that should show the client and cannot (no game
// window to cover, the protected window could not be placed or presented) starts a clock; 3 s of that in a row turns
// protection off with a reason (chat line, status file) and the client is drawn into the game frame again. Frames
// that hide it on purpose (the game minimised or another program in front) stop the clock.
static DWORD g_unshown_since;
static void shown_ok() { g_unshown_since = 0; }
static void unshown(const char *why) {
    DWORD t = w32.tick ? w32.tick() : 0;
    if (!t) return;
    if (!g_unshown_since) { g_unshown_since = t; return; }
    if (t - g_unshown_since > 3000) fail(why);
}

// ---- GL objects ----
static void target_free(Target &t) {
    if (t.fbo) glDeleteFramebuffers(1, &t.fbo);
    if (t.tex) glDeleteTextures(1, &t.tex);
    t.fbo = t.tex = 0;
}
static bool target_make(Target &t, int w, int h) {
    target_free(t);
    GLint prev_tex = 0, prev_fbo = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prev_tex);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prev_fbo);
    glGenTextures(1, &t.tex);
    glBindTexture(GL_TEXTURE_2D, t.tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glGenFramebuffers(1, &t.fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, t.fbo);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.tex, 0);
    bool ok = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)prev_fbo);
    glBindTexture(GL_TEXTURE_2D, (GLuint)prev_tex);
    if (!ok) target_free(t);
    return ok;
}
static GLuint compile(GLenum type, const char *src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { glDeleteShader(s); return 0; }
    return s;
}
static GLuint link(const char *frag) {
    static const char *vs = "#version 110\nvoid main(){gl_TexCoord[0]=gl_MultiTexCoord0;gl_Position=gl_Vertex;}\n";
    GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, frag);
    if (!v || !f) { if (v) glDeleteShader(v); if (f) glDeleteShader(f); return 0; }
    GLuint p = glCreateProgram();
    glAttachShader(p, v);
    glAttachShader(p, f);
    glLinkProgram(p);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { glDeleteProgram(p); return 0; }
    return p;
}
static bool programs() {
    if (g_diff_prog && g_copy_prog && g_opaque_prog) return true;
    // the client's pixels: where the frame after the client drew (b) differs from the frame before (a)
    g_diff_prog = link("#version 110\nuniform sampler2D a;uniform sampler2D b;void main(){vec4 ca=texture2D(a,gl_TexCoord[0].st);"
                       "vec4 cb=texture2D(b,gl_TexCoord[0].st);vec3 d=abs(cb.rgb-ca.rgb);if(max(d.r,max(d.g,d.b))<0.5/255.0)discard;"
                       "gl_FragColor=vec4(cb.rgb,1.0);}\n");
    g_copy_prog = link("#version 110\nuniform sampler2D a;void main(){gl_FragColor=texture2D(a,gl_TexCoord[0].st);}\n");
    // the finished game frame, opaque (the back buffer's alpha is not meaningful)
    g_opaque_prog = link("#version 110\nuniform sampler2D a;void main(){gl_FragColor=vec4(texture2D(a,gl_TexCoord[0].st).rgb,1.0);}\n");
    if (!g_diff_prog || !g_copy_prog || !g_opaque_prog) return false;
    u_opaque_a = glGetUniformLocation(g_opaque_prog, "a");
    u_diff_a = glGetUniformLocation(g_diff_prog, "a");
    u_diff_b = glGetUniformLocation(g_diff_prog, "b");
    u_copy_a = glGetUniformLocation(g_copy_prog, "a");
    return true;
}
static bool gl_available() {
    return pGlBlitFramebuffer && pGlGenFramebuffers && pGlBindFramebuffer && pGlFramebufferTexture2D && pGlCheckFramebufferStatus &&
           pGlCreateShader && pGlCreateProgram && pGlUseProgram && pGlActiveTexture && pGlGenBuffers && pGlBindBuffer && pGlBufferData &&
           pGlMapBuffer && pGlUnmapBuffer && pGlReadPixels && pGlReadBuffer && pGlGetUniformLocation && pGlUniform1i && pGlTexImage2D &&
           ptr_to_pGlBegin && *ptr_to_pGlBegin && ptr_to_pGlTexCoord2f && *ptr_to_pGlTexCoord2f && *ptr_to_pGlPushAttrib;
}
static bool ensure_targets(int w, int h) {
    if (w <= 0 || h <= 0) return false;
    if (w == g_w && h == g_h && t_a.fbo && t_b.fbo && t_layer.fbo) return true;
    if (!programs()) { fail("the GL shaders did not compile"); return false; }
    if (!target_make(t_a, w, h) || !target_make(t_b, w, h) || !target_make(t_layer, w, h)) {
        fail("could not create the offscreen framebuffers");
        return false;
    }
    g_w = w;
    g_h = h;
    g_layer_frame = g_frame - 1;   // the new layer has garbage: clear before use
    return true;
}
static void gl_release() {
    target_free(t_a);
    target_free(t_b);
    target_free(t_layer);
    // a job still busy (the present thread would not stop) reads its mapped buffer: deleting it would unmap it
    // under that thread. The buffers stay until worker_reap has seen the thread exit.
    if (!g_job_busy) {
        if (g_pbo[0] || g_pbo[1]) glDeleteBuffers(2, g_pbo);
        g_pbo[0] = g_pbo[1] = 0;
        g_pbo_w[0] = g_pbo_w[1] = g_pbo_h[0] = g_pbo_h[1] = 0;
        g_pbo_empty[0] = g_pbo_empty[1] = false;
    }
    g_shown_empty = false;
    if (g_diff_prog) glDeleteProgram(g_diff_prog);
    if (g_copy_prog) glDeleteProgram(g_copy_prog);
    if (g_opaque_prog) glDeleteProgram(g_opaque_prog);
    g_diff_prog = g_copy_prog = g_opaque_prog = 0;
    g_w = g_h = 0;
}

// saved GL state around every pass (FBO bindings, program, texture units 0/1, viewport, scissor, the attrib stack)
struct Saved { GLint read_fbo, draw_fbo, program, active, tex0, tex1, pack_buffer, viewport[4]; float clear[4]; };
static void save(Saved &s) {
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &s.read_fbo);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &s.draw_fbo);
    glGetIntegerv(GL_CURRENT_PROGRAM, &s.program);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &s.active);
    glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &s.pack_buffer);
    glGetIntegerv(GL_VIEWPORT, s.viewport);
    glGetFloatv(GL_COLOR_CLEAR_VALUE, s.clear);
    glActiveTexture(GL_TEXTURE1);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &s.tex1);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &s.tex0);
    (*ptr_to_pGlPushAttrib)(0xffffffff);
}
static void restore(const Saved &s) {
    (*ptr_to_pGlPopAttrib)();
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, (GLuint)s.tex1);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, (GLuint)s.tex0);
    glActiveTexture((GLenum)s.active);
    glUseProgram((GLuint)s.program);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, (GLuint)s.pack_buffer);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)s.read_fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)s.draw_fbo);
    glViewport(s.viewport[0], s.viewport[1], s.viewport[2], s.viewport[3]);
    glClearColor(s.clear[0], s.clear[1], s.clear[2], s.clear[3]);
}
static void blit(GLuint from, GLuint to, int w, int h) {
    glBindFramebuffer(GL_READ_FRAMEBUFFER, from);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, to);
    glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
}
static void quad() {
    (*ptr_to_pGlBegin)(7);   // GL_QUADS
    (*ptr_to_pGlTexCoord2f)(0, 0); (*ptr_to_pGlVertex2f)(-1, -1);
    (*ptr_to_pGlTexCoord2f)(1, 0); (*ptr_to_pGlVertex2f)(1, -1);
    (*ptr_to_pGlTexCoord2f)(1, 1); (*ptr_to_pGlVertex2f)(1, 1);
    (*ptr_to_pGlTexCoord2f)(0, 1); (*ptr_to_pGlVertex2f)(-1, 1);
    (*ptr_to_pGlEnd)();
}
// plain state for our own draws (pushed attribs are restored afterwards)
static void plain_state(int w, int h) {
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(0x0BC0);   // GL_ALPHA_TEST (compatibility enums are not in glcorearb.h)
    glDisable(GL_STENCIL_TEST);
    glDisable(0x0B50);   // GL_LIGHTING
    glDisable(0x0B60);   // GL_FOG
    glColorMask(1, 1, 1, 1);
    glDepthMask(0);
    glViewport(0, 0, w, h);
}
static void clear_layer_if_new() {
    if (g_layer_frame == g_frame) return;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, t_layer.fbo);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    g_layer_frame = g_frame;
}

// ================================================================================================
// capture passes (render_world_events, Chams)
// ================================================================================================
static int g_capture_depth;
static GLint g_capture_fbo;
static bool g_capture_on;
static int g_cr[4];   // the captured region (x0, y0, x1, y1): the whole frame, or an entity's screen box (Chams)

// Also while the protected window is being made again (the game recreated its window): the visuals then go to the
// layer and are dropped for those frames instead of landing in the captured game frame.
extern "C" bool ss_proof_active() {
    return g_want && !g_failed && (g_window || g_started);
}
// before the client draws into the game frame: snapshot A (of the region rect, or of the whole frame)
static void capture_begin_rect(const int *rect) {
    if (g_capture_depth++ || !ss_proof_active()) return;
    GLint vp[4];
    glGetIntegerv(GL_VIEWPORT, vp);
    int w = vp[0] + vp[2], h = vp[1] + vp[3];
    g_capture_on = false;
    if (!ensure_targets(w, h)) return;
    if (rect) {
        g_cr[0] = rect[0] < 0 ? 0 : rect[0];
        g_cr[1] = rect[1] < 0 ? 0 : rect[1];
        g_cr[2] = rect[2] > w ? w : rect[2];
        g_cr[3] = rect[3] > h ? h : rect[3];
        if (g_cr[2] <= g_cr[0] || g_cr[3] <= g_cr[1]) return;   // off screen: nothing of it can show
    } else {
        g_cr[0] = g_cr[1] = 0;
        g_cr[2] = w;
        g_cr[3] = h;
    }
    Saved s;
    save(s);
    g_capture_fbo = s.draw_fbo;
    plain_state(w, h);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)g_capture_fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, t_a.fbo);
    glBlitFramebuffer(g_cr[0], g_cr[1], g_cr[2], g_cr[3], g_cr[0], g_cr[1], g_cr[2], g_cr[3], GL_COLOR_BUFFER_BIT, GL_NEAREST);
    restore(s);
    g_capture_on = true;
}
extern "C" void ss_proof_capture_begin() { capture_begin_rect(nullptr); }
// Chams: only the entity's screen box is copied and compared (a full-frame pass per player cost a lot of FPS).
// (x, y, z) is the entity's feet relative to the camera, as RendererLivingEntity.doRender gets it; the modelview is
// the camera's at that point. A box corner behind the camera falls back to the whole frame.
extern "C" void ss_proof_capture_begin_entity(double x, double y, double z) {
    if (g_capture_depth || !ss_proof_active()) { capture_begin_rect(nullptr); return; }
    float mv[16], pr[16];
    GLint vp[4];
    glGetFloatv(0x0BA6, mv);   // GL_MODELVIEW_MATRIX
    glGetFloatv(0x0BA7, pr);   // GL_PROJECTION_MATRIX
    glGetIntegerv(GL_VIEWPORT, vp);
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (int i = 0; i < 8; i++) {
        float vx = (float)(x + ((i & 1) ? 1.0 : -1.0)), vy = (float)(y + ((i & 2) ? 2.9 : -0.6)), vz = (float)(z + ((i & 4) ? 1.0 : -1.0));
        float e[4], c[4];
        for (int r = 0; r < 4; r++) e[r] = mv[r] * vx + mv[4 + r] * vy + mv[8 + r] * vz + mv[12 + r];
        for (int r = 0; r < 4; r++) c[r] = pr[r] * e[0] + pr[4 + r] * e[1] + pr[8 + r] * e[2] + pr[12 + r] * e[3];
        if (c[3] < 0.05f) { capture_begin_rect(nullptr); return; }   // behind / at the camera
        float sx = (float)vp[0] + (c[0] / c[3] * 0.5f + 0.5f) * (float)vp[2];
        float sy = (float)vp[1] + (c[1] / c[3] * 0.5f + 0.5f) * (float)vp[3];
        if (sx < x0) x0 = sx;
        if (sx > x1) x1 = sx;
        if (sy < y0) y0 = sy;
        if (sy > y1) y1 = sy;
    }
    int rect[4] = {(int)x0 - 8, (int)y0 - 8, (int)x1 + 9, (int)y1 + 9};
    capture_begin_rect(rect);
}
// after the client drew: the changed pixels go to the protected layer, the frame gets A back
extern "C" void ss_proof_capture_end() {
    if (g_capture_depth <= 0 || --g_capture_depth || !g_capture_on) return;
    g_capture_on = false;
    Saved s;
    save(s);
    if (s.draw_fbo != g_capture_fbo) { restore(s); return; }   // someone changed the target mid-pass: leave it
    int w = g_w, h = g_h;
    plain_state(w, h);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)g_capture_fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, t_b.fbo);
    glBlitFramebuffer(g_cr[0], g_cr[1], g_cr[2], g_cr[3], g_cr[0], g_cr[1], g_cr[2], g_cr[3], GL_COLOR_BUFFER_BIT, GL_NEAREST);
    clear_layer_if_new();
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, t_layer.fbo);
    glDisable(GL_BLEND);
    glEnable(GL_SCISSOR_TEST);   // the diff only over the captured region
    glScissor(g_cr[0], g_cr[1], g_cr[2] - g_cr[0], g_cr[3] - g_cr[1]);
    glUseProgram(g_diff_prog);
    glUniform1i(u_diff_a, 0);
    glUniform1i(u_diff_b, 1);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, t_b.tex);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, t_a.tex);
    glEnable(0x0DE1);   // GL_TEXTURE_2D (fixed function; ignored with the shader)
    quad();
    glUseProgram(0);
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, t_a.fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)g_capture_fbo);
    glBlitFramebuffer(g_cr[0], g_cr[1], g_cr[2], g_cr[3], g_cr[0], g_cr[1], g_cr[2], g_cr[3], GL_COLOR_BUFFER_BIT, GL_NEAREST);
    restore(s);
}

// ================================================================================================
// the protected window
// ================================================================================================
static void dib_free() {
    if (g_dc && g_old_bitmap) w32.select_object(g_dc, g_old_bitmap);
    if (g_dib) w32.delete_object(g_dib);
    if (g_dc) w32.delete_dc(g_dc);
    g_dc = g_dib = g_old_bitmap = g_bits = nullptr;
    g_dib_w = g_dib_h = 0;
}
static bool dib_make(int w, int h) {
    if (g_dib && w == g_dib_w && h == g_dib_h) return true;
    dib_free();
    void *screen = w32.get_dc(nullptr);
    g_dc = w32.create_dc(screen);
    w32.release_dc(nullptr, screen);
    if (!g_dc) return false;
    SpBmi bmi = {};
    bmi.size = 40;
    bmi.w = w;
    bmi.h = h;   // bottom-up rows, the order glReadPixels writes them
    bmi.planes = 1;
    bmi.bits = 32;
    g_dib = w32.create_dib(g_dc, &bmi, 0, &g_bits, nullptr, 0);
    if (!g_dib || !g_bits) { dib_free(); return false; }
    g_old_bitmap = w32.select_object(g_dc, g_dib);
    g_dib_w = w;
    g_dib_h = h;
    return true;
}
// ---- present thread: the copy into the bitmap and UpdateLayeredWindow (2-4 ms at 1080p) run here, overlapped with
// the next game frame, instead of on the game thread. The game thread maps last frame's pixel buffer and hands the
// pointer over; it unmaps it at the start of the next present (after waiting, normally not at all).
typedef HANDLE(WINAPI *CreateEventAF)(void *, BOOL, BOOL, const char *);
typedef BOOL(WINAPI *SetEventF)(HANDLE);
typedef DWORD(WINAPI *WaitF)(HANDLE, DWORD);
typedef DWORD(WINAPI *TickF)();
static CreateEventAF k_create_event;
static SetEventF k_set_event;
static WaitF k_wait;
static TickF k_tick;
static HANDLE g_worker, g_job_ev, g_done_ev;
static volatile long g_worker_quit;
static volatile long g_ulw_error;          // set by the present thread, logged by the game thread
// hwnd / at / size: where the game thread placed the window (SetWindowPos), so UpdateLayeredWindow moves nothing.
// seq: the present thread writes it back (g_done_seq) when it is done with that job's buffer.
struct Job { const void *src; int w, h; SpPoint at; HWND hwnd; void *dpi; long seq; };
static Job g_job;
static int g_job_pbo = -1;                 // the pixel buffer mapped for the present thread
static long g_job_seq;                     // the last job handed over (game thread)
static volatile long g_done_seq;           // the last job the present thread finished
static bool g_worker_stuck;                // the present thread did not exit when stopped: its handles, bitmap and
                                           // mapped buffer are kept until it has (worker_reap)
static int g_busy_frames;                  // frames in a row skipped because the present thread was still busy
// No frames for a while: if the game's client area moved or changed size since the window was placed (a drag or a
// resize holds the game thread in Windows' move loop, so the game draws nothing), hide the stale picture. The game
// thread shows it again on its next frame. ShowWindowAsync: posted, never waits for the game thread.
static void present_thread_watch() {
    if (!__atomic_load_n(&g_watch_live, __ATOMIC_ACQUIRE) || !w32.show_window_async) return;
    HWND window = g_watch_window, owner = g_watch_owner;
    if (!window || !owner) return;
    SpRect cr;
    SpPoint org = {0, 0};
    if (!w32.client_rect(owner, &cr) || !w32.client_to_screen(owner, &org)) return;
    if (org.x == g_watch_x && org.y == g_watch_y && cr.right - cr.left == g_watch_w && cr.bottom - cr.top == g_watch_h) return;
    __atomic_store_n(&g_watch_live, 0, __ATOMIC_RELEASE);
    w32.show_window_async(window, 0);   // SW_HIDE
}
static DWORD WINAPI present_thread(void *) {
    void *dpi = nullptr;
    for (;;) {
        DWORD woke = k_wait(g_job_ev, 100);
        if (__atomic_load_n(&g_worker_quit, __ATOMIC_ACQUIRE)) break;
        if (woke == 0x102) { present_thread_watch(); continue; }   // WAIT_TIMEOUT
        if (woke != 0) { Sleep(1); continue; }
        Job j = g_job;
        if (j.dpi && j.dpi != dpi && w32.set_thread_dpi) {   // the game window's DPI awareness, as on the game thread
            w32.set_thread_dpi(j.dpi);
            dpi = j.dpi;
        }
        if (j.src && j.hwnd && dib_make(j.w, j.h)) {
            libc_memcpy_alt(g_bits, j.src, (unsigned long long)j.w * j.h * 4);
            SpSize size = {j.w, j.h};
            SpPoint zero = {0, 0};
            SpBlend blend = {0, 0, 255, 1};   // AC_SRC_OVER, per-pixel alpha (premultiplied)
            if (!w32.update_layered(j.hwnd, nullptr, &j.at, &size, g_dc, &zero, 0, &blend, 2))   // ULW_ALPHA
                __atomic_store_n(&g_ulw_error, (long)GetLastError() | 0x40000000, __ATOMIC_RELEASE);
        }
        __atomic_store_n(&g_done_seq, j.seq, __ATOMIC_RELEASE);
        k_set_event(g_done_ev);
    }
    return 0;
}
static bool worker_start() {
    if (g_worker) return !g_worker_stuck;
    HMODULE k = GetModuleHandleA("kernel32.dll");
    if (!k) return false;
    k_create_event = (CreateEventAF)GetProcAddress(k, "CreateEventA");
    k_set_event = (SetEventF)GetProcAddress(k, "SetEvent");
    k_wait = (WaitF)GetProcAddress(k, "WaitForSingleObject");
    k_tick = (TickF)GetProcAddress(k, "GetTickCount");
    if (!k_create_event || !k_set_event || !k_wait || !k_tick) return false;
    if (!g_job_ev) g_job_ev = k_create_event(nullptr, 0, 0, nullptr);
    if (!g_done_ev) g_done_ev = k_create_event(nullptr, 0, 0, nullptr);
    if (!g_job_ev || !g_done_ev) return false;
    __atomic_store_n(&g_worker_quit, 0, __ATOMIC_RELEASE);
    g_worker = CreateThread(nullptr, 0, present_thread, nullptr, 0, nullptr);
    return g_worker != nullptr;
}
// Waits for h for up to ms (0xffffffff: no limit). While it waits, the game thread still takes messages SENT to its
// windows (only those: posted messages stay queued for the game), so a present thread whose UpdateLayeredWindow waits
// on the game thread can finish instead of both waiting on each other.
static bool wait_pumping(HANDLE h, DWORD ms) {
    if (!w32.msg_wait || !w32.peek_message || !k_tick) return k_wait(h, ms) == 0;
    DWORD start = k_tick();
    for (;;) {
        DWORD left = 0xffffffff;
        if (ms != 0xffffffff) {
            DWORD spent = k_tick() - start;
            left = spent >= ms ? 0 : ms - spent;
        }
        DWORD r = w32.msg_wait(1, &h, 0, left, 0x0040);   // QS_SENDMESSAGE
        if (r == 0) return true;
        if (r != 1) return false;                         // timeout or failure
        unsigned long long msg[8];                        // MSG
        w32.peek_message(msg, nullptr, 0, 0, 0x00400000);  // PM_NOREMOVE | PM_QS_SENDMESSAGE: deliver sent messages
        if (left == 0) return k_wait(h, 0) == 0;
    }
}
static void unmap_job_buffer() {
    if (g_job_pbo < 0) return;
    GLint prev = 0;
    glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &prev);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, g_pbo[g_job_pbo]);
    glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, (GLuint)prev);
    g_job_pbo = -1;
}
// game thread, GL current: the present thread is done with the buffer it had; unmap it. False: the job handed over
// last is not finished within ms; it stays busy and its buffer stays mapped (no new job may be handed over). A done
// signal left from an older job does not count: only g_done_seq == g_job_seq does. (Before 2026-11-25 a timeout
// cleared busy without the job's done, whose late signal then let the next job's buffer be unmapped while the present
// thread copied it: an access violation in the JVM.)
static bool worker_wait(DWORD ms, bool pump = false) {
    if (g_job_busy) {
        while (__atomic_load_n(&g_done_seq, __ATOMIC_ACQUIRE) != g_job_seq) {
            bool woke = pump ? wait_pumping(g_done_ev, ms) : k_wait(g_done_ev, ms) == 0;
            if (!woke && __atomic_load_n(&g_done_seq, __ATOMIC_ACQUIRE) != g_job_seq) return false;
        }
        g_job_busy = false;
    }
    unmap_job_buffer();
    return true;
}
// The present thread has exited (after a stop that found it stuck): now its handles, its bitmap and the buffer it had
// can go. Game thread, GL current. True: nothing of it is left.
static bool worker_reap() {
    if (!g_worker) return true;
    if (!g_worker_stuck || k_wait(g_worker, 0) != 0) return false;
    CloseHandle(g_worker);
    g_worker = nullptr;
    if (g_job_ev) CloseHandle(g_job_ev);
    if (g_done_ev) CloseHandle(g_done_ev);
    g_job_ev = g_done_ev = nullptr;
    g_job_busy = false;   // the thread is gone: nothing reads the buffer any more
    unmap_job_buffer();
    dib_free();
    g_worker_stuck = false;
    return true;
}
// Stops the present thread. True: it has exited and its handles are closed (the bitmap is then free to go).
// unload: wait without a limit. FreeLibrary follows on_shutdown (unload_thread, 1 s later), and a thread still in this
// DLL's code would then run unmapped memory; the wait takes the game thread's sent messages (wait_pumping), so only
// a Windows call that never returns can hold it, and that freezes the game instead of crashing it.
// Otherwise (module off) up to 3 s each for the job and the exit; a thread still running keeps its handles, bitmap and
// mapped buffer (g_worker_stuck), and worker_reap frees them once it has exited.
static bool worker_stop(bool unload) {
    __atomic_store_n(&g_watch_live, 0, __ATOMIC_RELEASE);
    if (!g_worker) return true;
    if (g_worker_stuck && !unload) return worker_reap();   // already given its 3 s: free it only if it has exited
    DWORD limit = unload ? 0xffffffff : 3000;
    // the job it has first: quit set while a handed-over job is not picked up yet would drop that job, and its done
    // (which this waits for) would never come
    bool job_done = worker_wait(limit, true);
    __atomic_store_n(&g_worker_quit, 1, __ATOMIC_RELEASE);
    k_set_event(g_job_ev);
    if (!job_done || !wait_pumping(g_worker, limit)) {
        if (!g_worker_stuck) slinky_logf("Screenshare Proof: the present thread did not stop in 3 s; its resources are kept until it does");
        g_worker_stuck = true;
        return false;
    }
    g_worker_stuck = true;   // exited: reap it
    return worker_reap();
}

// The protected window goes, the present thread stays (a new game window: the protected window is made again).
// Its handle may already be dead: Windows destroys an owned window with its owner, and the game recreates its
// window on F11 / Borderless Fullscreen (Stitch's error-1400 fix, fusion-plus docs/runtime-core.md).
// A job still in UpdateLayeredWindow on the old window stays busy (its buffer mapped); ss_proof_present skips frames
// until it is done. Destroying the window under it only makes that call fail.
// The GPU presentation's objects go before their window (game thread; GL current unless the game switched contexts,
// then the GL side is left to that dead context).
static void gpu_drop() {
    if (!g_gpu) return;
    ssp_gpu_release(ssp_gpu_context_ok());
    g_gpu = false;
}
static void window_retire() {
    __atomic_store_n(&g_watch_live, 0, __ATOMIC_RELEASE);
    if (g_job_busy) worker_wait(3000, true);
    gpu_drop();
    if (g_window && our_window(g_window)) w32.destroy_window(g_window);
    g_window = nullptr;
    g_watch_window = nullptr;
    g_owner = nullptr;
    g_placed = false;
    g_shown_empty = false;
}
static void window_destroy(bool unload) {
    bool stopped = worker_stop(unload);   // before the window and the bitmap go
    gpu_drop();
    if (w32.tried && w32.ok) {
        __atomic_store_n(&g_watch_live, 0, __ATOMIC_RELEASE);
        if (g_window && our_window(g_window)) w32.destroy_window(g_window);
    }
    g_window = nullptr;
    g_watch_window = nullptr;
    g_owner = nullptr;
    g_placed = false;
    g_shown_empty = false;
    if (stopped) dib_free();   // else the present thread may still use it (worker_reap frees it)
}
// game thread; render is the window the game draws to (our process)
static bool window_create(HWND render) {
    if (g_window) return true;
    // the real build (GetVersionEx answers by the process manifest; javaw's says nothing about Windows 10 builds)
    if (w32.rtl_get_version) {
        SpOsVersion v;
        v.size = sizeof v;
        if (w32.rtl_get_version(&v) == 0 && (v.major < 10 || (v.major == 10 && v.build < 19041))) {
            fail("Windows 10 version 2004 (build 19041) or newer is required");
            return false;
        }
    }
    HWND root = w32.get_ancestor(render, 2);   // GA_ROOT: the owner must be a top-level window
    if (!root) root = render;
    HINSTANCE inst = (HINSTANCE)init_our_module_handle;
    if (!g_class_registered) {
        SpWndClass wc = {};
        wc.size = sizeof wc;
        wc.proc = w32.def_proc;
        wc.inst = inst;
        wc.name = kClass;
        // a class left by an earlier injection at the same base is just as good (its procedure is user32's)
        g_class_registered = w32.register_class(&wc) != 0 || GetLastError() == 1410;   // ERROR_CLASS_ALREADY_EXISTS
        if (!g_class_registered) { fail("RegisterClassEx failed"); return false; }
    }
    void *dpi = w32.window_dpi ? w32.window_dpi(render) : nullptr;
    {
        DpiScope scope(dpi);   // the window gets the thread's awareness: the game window's
        // WS_POPUP; layered, click-through, no taskbar button, never activated; owned by the game (stays above it,
        // topmost with it, minimised with it). The GPU presentation shows a DirectComposition visual: no redirection
        // bitmap (WS_EX_NOREDIRECTIONBITMAP, a style that cannot be added later, so the fallback makes a new window).
        const DWORD ex = 0x00080000 | 0x00000020 | 0x00000080 | 0x08000000 | (g_gpu_unavailable ? 0 : 0x00200000);
        g_window = (HWND)w32.create_window(ex, kClass, L"", 0x80000000, 0, 0, 1, 1, root, nullptr, inst, nullptr);
    }
    if (!g_window) { fail("CreateWindowEx failed"); return false; }
    DWORD affinity = 0;
    if (!w32.set_affinity(g_window, WDA_EXCLUDEFROMCAPTURE) || !w32.get_affinity(g_window, &affinity) || affinity != WDA_EXCLUDEFROMCAPTURE) {
        window_destroy(false);
        fail("Windows refused capture exclusion (needs Windows 10 2004 or newer)");
        return false;
    }
    if (!g_gpu_unavailable) {
        // game thread, the game's GL context current (the interop device is opened on it)
        if (ssp_gpu_create(g_window)) {
            g_gpu = true;
        } else {
            ssp_gpu_release(true);
            g_gpu_unavailable = true;
            slinky_logf("Screenshare Proof: GPU presentation unavailable; using the layered window");
            w32.destroy_window(g_window);
            g_window = nullptr;
            return window_create(render);
        }
    }
    // the present thread: the layered window's copies, and (both presentations) hiding a stale picture while the
    // game window is dragged or resized
    worker_reap();   // a present thread that would not stop earlier: freed if it has exited since
    if (!worker_start()) {
        window_destroy(false);
        fail("could not start the present thread");
        return false;
    }
    g_owner = render;
    g_dpi = dpi;
    g_watch_owner = render;
    g_watch_window = g_window;
    g_placed = false;
    g_shown_empty = false;
    g_started = true;
    diag_header();
    diag("game window (found as: "); diag(g_pick_how); diag("): ");
    diag_window("", render);
    if (root != render) diag_window("its top-level window: ", root);
    diag("presentation: ");
    if (g_gpu) { diag("GPU (Direct3D 11 + DirectComposition), "); diag(ssp_gpu_status()); }
    else { diag("layered bitmap (GPU unavailable: "); diag(ssp_gpu_status()); diag(")"); }
    diag("\r\nprotected window: made, capture exclusion on, DPI context "); diag_hex((unsigned long long)dpi); diag("\r\n");
    diag_flush();
    return true;
}
// Is there a protected window over the game window this frame? (game thread) A dead one, or one over a window the
// game no longer draws to, is made again.
static bool window_ready(HWND render) {
    if (!load_win32()) { fail("Windows functions unavailable"); return false; }
    if (g_window && (render != g_owner || !w32.is_window(g_window))) {
        if (!render && w32.is_window(g_window) && our_window(g_owner)) return true;   // no window found this frame: keep it
        window_retire();
    }
    if (!g_window) {
        if (!render) {
            // the game window is being recreated (or not found): try again next frame, give up after 3 s
            unshown("no shown game window to cover");
            return false;
        }
        if (!window_create(render)) return false;
    }
    g_no_window_frames = 0;
    return true;
}
static DWORD g_topmost_at;
static void window_hide() {
    __atomic_store_n(&g_watch_live, 0, __ATOMIC_RELEASE);
    if (g_window && w32.is_window_visible(g_window)) w32.show_window(g_window, 0);   // SW_HIDE
    g_placed = false;
}
// Places (and shows) the window over the client area, on the game thread that owns it. The w x h picture is
// anchored at the client area's bottom-left, where GL puts a framebuffer of that size (a size lagging a resize by a
// frame lines up). The present thread's UpdateLayeredWindow then gets this exact place and size. False: leave it.
static bool window_place(HWND owner, int w, int h, SpPoint *at) {
    SpRect cr;
    SpPoint org = {0, 0};
    if (!w32.client_rect(owner, &cr) || !w32.client_to_screen(owner, &org)) return false;
    int cw = cr.right - cr.left, ch = cr.bottom - cr.top;
    if (cw <= 0 || ch <= 0) return false;
    at->x = org.x;
    at->y = org.y + (ch - h);
    bool visible = w32.is_window_visible(g_window) != 0;   // also: hidden by the drag watch or by window_hide
    DWORD now = w32.tick ? w32.tick() : 0;
    if (!g_placed || !visible || at->x != g_place_at.x || at->y != g_place_at.y || w != g_place_w || h != g_place_h) {
        // topmost, like Stitch (above a topmost fullscreen game window too; hidden while another program is in
        // front): SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW
        if (!w32.set_window_pos(g_window, (HWND)(LONG_PTR)-1, at->x, at->y, w, h, 0x0010 | 0x0200 | 0x0040)) return false;
        g_place_at = *at;
        g_place_w = w;
        g_place_h = h;
        g_placed = true;
        g_topmost_at = now;
    } else if (now - g_topmost_at > 1000) {
        // again every second: a game window that makes itself topmost (LWJGL fullscreen on focus) can cover it
        w32.set_window_pos(g_window, (HWND)(LONG_PTR)-1, 0, 0, 0, 0, 0x0001 | 0x0002 | 0x0010 | 0x0200);
        g_topmost_at = now;
    }
    g_watch_x = org.x;
    g_watch_y = org.y;
    g_watch_w = cw;
    g_watch_h = ch;
    __atomic_store_n(&g_watch_live, 1, __ATOMIC_RELEASE);
    return true;
}

// ================================================================================================
// once a frame (hook_update_display): returns true when the 2D target went to the protected window (the caller
// then does not paste it over the frame)
// ================================================================================================
extern "C" bool ss_proof_present(unsigned hud_texture, bool hud_on, int w, int h) {
    unsigned frame = g_frame++;
    if (!g_want || g_failed) return false;
    if (!gl_available()) { fail("the GL functions it needs are missing"); return false; }
    HWND game = load_win32() ? render_window() : nullptr;
    // false with g_failed: protection is off, the caller draws as usual. Without g_failed the window is being made
    // again: nothing of the client is shown this frame (never pasted into the captured frame).
    if (!window_ready(game)) return !g_failed;
    if (g_gpu && !ssp_gpu_context_ok()) { window_retire(); return true; }   // a new GL context: made again next frame
    game = g_owner;
    DpiScope dpi(g_dpi);
    HWND root = w32.get_ancestor(game, 2);   // GA_ROOT
    if (!root) root = game;
    if (w <= 0 || h <= 0 || w32.is_iconic(root)) { window_hide(); shown_ok(); return true; }   // minimised
    fullscreen_nudge(root);
    if (!w32.is_window_visible(root)) { window_hide(); unshown("the game window is hidden"); return !g_failed; }
    // another program in front: hidden (the protected window is topmost and would cover it)
    if (HWND fg = GetForegroundWindow()) {
        DWORD pid = 0;
        GetWindowThreadProcessId(fg, &pid);
        if (pid && pid != GetCurrentProcessId()) { window_hide(); shown_ok(); return true; }
    }
    bool world = g_layer_frame == frame && t_layer.fbo;   // a capture pass wrote this frame's layer
    if (world && (w != g_w || h != g_h)) { w = g_w; h = g_h; }   // keep the captured layer (recreating would wipe it)
    else if (!ensure_targets(w, h)) return !g_failed;
    if (!world && !hud_on && g_shown_empty) { shown_ok(); return true; }   // nothing to show, the window is already empty
    Saved s;
    save(s);
    plain_state(w, h);
    if (!world) {   // no world pass this frame: an empty layer (g_frame already counts the next frame here, so
                    // clear_layer_if_new() would wipe the layer the capture passes just wrote)
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, t_layer.fbo);
        glClearColor(0, 0, 0, 0);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    g_layer_frame = frame;
    if (world && !g_gpu) {
        // Anchoring (layered fallback only, its picture is a frame late): the window shows the whole finished frame
        // (the game's back buffer, about to be swapped) under the
        // world layer, so the visuals and the world they mark always come from the same frame and never drift apart
        // when the camera moves. Recordings still see only the game window, without the visuals.
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        glReadBuffer(0x0405);   // GL_BACK
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, t_b.fbo);
        glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, t_layer.fbo);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE_MINUS_DST_ALPHA, GL_ONE);   // under the layer: only where nothing was captured
        glUseProgram(g_opaque_prog);
        glUniform1i(u_opaque_a, 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, t_b.tex);
        glEnable(0x0DE1);   // GL_TEXTURE_2D (fixed function; ignored with the shader)
        quad();
        glUseProgram(0);
    }
    if (hud_on && hud_texture) {
        // the NanoVG target holds premultiplied colour
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, t_layer.fbo);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        glUseProgram(g_copy_prog);
        glUniform1i(u_copy_a, 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, hud_texture);
        glEnable(0x0DE1);   // GL_TEXTURE_2D (fixed function; ignored with the shader)
        quad();
        glUseProgram(0);
    }
    if (g_gpu) {
        // this frame's layer straight to the screen (no readback, no present thread)
        int r = 0;
        bool placed = false;
        SpPoint at = {0, 0};
        if (window_place(game, w, h, &at)) {
            placed = true;
            r = ssp_gpu_present(t_layer.fbo, w, h);
        }
        restore(s);
        if (placed && !r) {
            // a GPU step failed (device lost, driver refused): the next frame builds the layered window. Not a
            // protection failure; this frame shows nothing (never pasted into the captured frame).
            slinky_logf("Screenshare Proof: GPU presentation failed; using the layered window");
            diag("GPU presentation failed while drawing; switched to the layered bitmap\r\n");
            diag_flush();
            g_gpu_unavailable = true;
            window_retire();
            return true;
        }
        if (r == 1) shown_ok();
        else unshown(placed ? "the compositor took no frame of the protected window" : "the protected window could not be placed over the game");
        // stop presenting only once an empty frame is on screen (a dropped one is sent again next frame)
        g_shown_empty = r == 1 && !world && !hud_on;
        return !g_failed;
    }
    // the present thread is done with the buffer it had (it got a whole frame for it); unmap it. Still busy after
    // 100 ms: skip this frame's hand-over (the game thread never waits long, and never on a message of its own)
    if (!worker_wait(100)) {
        restore(s);
        // still busy after ~3 s of frames: the overlay is frozen; turn protection off (the chat warning) instead
        if (++g_busy_frames > 30) { fail("the present thread stopped responding"); return false; }
        return true;
    }
    g_busy_frames = 0;
    // read back: this frame into one buffer, hand the other (last frame's) to the present thread
    int cur = g_pbo_next, prev = cur ^ 1;
    g_pbo_next = prev;
    if (!g_pbo[0]) glGenBuffers(2, g_pbo);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, g_pbo[cur]);
    if (g_pbo_w[cur] != w || g_pbo_h[cur] != h) {
        glBufferData(GL_PIXEL_PACK_BUFFER, (GLsizeiptr)w * h * 4, nullptr, GL_STREAM_READ);
        g_pbo_w[cur] = w;
        g_pbo_h[cur] = h;
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, t_layer.fbo);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, w, h, GL_BGRA, GL_UNSIGNED_BYTE, nullptr);
    g_pbo_empty[cur] = !world && !hud_on;
    bool shown = false;
    int pw = g_pbo_w[prev], ph = g_pbo_h[prev];
    SpPoint at = {0, 0};
    if (pw > 0 && ph > 0 && g_pbo[prev] && window_place(game, pw, ph, &at)) {
        glBindBuffer(GL_PIXEL_PACK_BUFFER, g_pbo[prev]);
        void *src = glMapBuffer(GL_PIXEL_PACK_BUFFER, GL_READ_ONLY);
        if (src) {
            g_job = Job{src, pw, ph, at, g_window, g_dpi, ++g_job_seq};
            g_job_pbo = prev;
            g_job_busy = true;
            k_set_event(g_job_ev);
            shown = true;
        }
    }
    restore(s);
    long err = __atomic_exchange_n(&g_ulw_error, 0, __ATOMIC_ACQ_REL);
    static bool logged_fail;
    if (err && !logged_fail) {
        logged_fail = true;
        slinky_logf("Screenshare Proof: UpdateLayeredWindow failed (error %ld)", err & 0x3fffffff);
    }
    // stop presenting only once an empty frame is on screen (what is shown is the previous frame's buffer)
    g_shown_empty = shown && g_pbo_empty[prev] && !world && !hud_on;
    if (shown) shown_ok();
    else if (pw > 0) unshown("the protected window could not be placed over the game");   // pw 0: the first frame
    return !g_failed;
}

// the module: on / off (game thread)
extern "C" void ss_proof_set(bool on) {
    g_want = on ? 1 : 0;
    g_started = false;
    g_unshown_since = 0;
    g_diag_len = 0;
    g_no_window_frames = 0;
    g_busy_frames = 0;
    if (on) {
        g_failed = false;
        g_gpu_unavailable = false;   // try the GPU presentation again
        return;
    }
    fullscreen_restore();
    window_destroy(false);
    gl_release();
}
extern "C" const char *ss_proof_error() { return g_failed ? "Screenshare Proof stopped: see the client log." : nullptr; }
extern "C" bool ss_proof_failed() { return g_failed; }
// unload (game thread, GL context current)
extern "C" void ss_proof_shutdown() {
    g_want = 0;
    g_started = false;
    fullscreen_restore();
    window_destroy(true);   // waits for the present thread to exit: FreeLibrary follows (see worker_stop)
    gl_release();
    if (g_class_registered && w32.unregister_class) w32.unregister_class(kClass, (HINSTANCE)init_our_module_handle);
    g_class_registered = false;
}
