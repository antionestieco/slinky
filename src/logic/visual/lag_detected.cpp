// Lag Detected - port of OpenJade's Lag Detect (jade/client/module/other/LagDetect.java). Settings: src/modules/visual/lag_detected.cpp
//
// Detection (1:1 with Jade, all times in ms, threshold = High latency * 1000):
//   * every inbound packet: if a lag is showing and this packet came less than threshold after the previous one,
//     start (or keep) the recovery timer; otherwise clear it. Then lastPacket = now.
//   * every frame (Jade RenderTickEvent END, skipped with F3 open, out of a world, in singleplayer, in limbo when
//     Ignore limbo is on): no packet for >= threshold -> lag starts at lastPacket; packets flowing steadily for
//     >= threshold (recovery timer) -> lag ends. Shown duration = now - lag start, rounded up to 100 ms, refreshed
//     at most every 100 ms.
//   * onUpdate: out of a world, in singleplayer or in limbo (Ignore limbo) -> lastPacket = now, reset.
//   * limbo = empty sidebar and dimension "The End". onEnable / onDisable reset.
//
// Jade seam                       -> Slinky
//   PacketReceiveEvent            -> 2  EV_PACKET_RECEIVED (netty; arrivals only, plain atomics)
//   onUpdate                      -> 18 EV_LATE_TICK (game thread; also caches F3 / singleplayer / limbo for the frame)
//   onRenderTick                  -> 9  EV_HUD_TICK (state machine) + 10 EV_HUD_RENDER (draw)
//
// Look: the Notifications toast drawn with its own helpers and constants (dark 42-high box, radius 20, accent
// "SLINKY" tag, body text in 0.867 grey, font 14, 0.2 s centred reveal + fade); added: an accent "!" badge
// on the tag. Scale scales the whole toast; X centres it, Y sits below the toast's 12-unit top margin.
#include "slinky/newmod.h"
#include "slinky/aero_theme.h"

typedef unsigned long long u64;

extern "C" NumSetting lag_detected_high_latency, lag_detected_scale, lag_detected_pos_x, lag_detected_pos_y;
extern "C" BoolSetting lag_detected_ignore_limbo;
extern "C" ModDesc lag_detected_module;

FN(double, time_now, ());


struct LdColor { float r, g, b, a; };
FN(LdColor, get_speed_pair, ());                 // accent colour (Notifications reads it the same way)
FN(float, ease_curve, (float t));                // smoothstep
FN(void, nvg_FontSize, (void *nvg, float size));
FN(void, nvg_TextAlign, (void *nvg, int align));
FN(void, nvg_FillColor, (void *nvg, LdColor c));
FN(void, nvg_BeginPath, (void *nvg));
FN(void, nvg_RoundedRect, (void *nvg, float x, float y, float w, float h, float r));
FN(void, nvg_Circle, (void *nvg, float x, float y, float rad));
FN(void, nvg_Fill, (void *nvg));
FN(float, nvg_text, (void *nvg, float x, float y, const char *s, const char *end));
FN(float, nvg_text_bounds, (void *nvg, float x, float y, const char *text, const char *end, const float *bounds));
FN(void, set_draw_color, (void *window, unsigned i));   // font face

static u64 now_ms() { return (u64)(time_now() * 1000.0); }
static u64 threshold_ms() { return (u64)((double)lag_detected_high_latency.value * 1000.0); }   // Jade QqQn

// ---- Jade state (written by the netty thread and the game thread; 64-bit plain loads / stores) ----
static volatile u64 s_last_packet;     // lastPacketTimeMillis
static volatile u64 s_lag_start;       // jfQ
static volatile u64 s_stall_start;     // stallStartMillis (recovery timer)
static u64 s_shown_ms;                 // Znb
static u64 s_last_refresh;             // lastDurationRefreshMillis

// game-thread snapshot for the frame handlers
static volatile bool s_in_world, s_single, s_debug, s_limbo;
static volatile bool s_connected;     // live NetHandlerPlayClient whose NetworkManager channel is open
static volatile u64 s_tick_at;        // last EV_LATE_TICK (stale on the menus: nothing is shown)
static jobject g_net;                 // global ref: the NetHandlerPlayClient seen last (connection change)

#define LD(x) __atomic_load_n(&(x), __ATOMIC_ACQUIRE)
#define ST(x, v) __atomic_store_n(&(x), (v), __ATOMIC_RELEASE)

static void reset_lag_state() {
    ST(s_lag_start, (u64)0);
    ST(s_stall_start, (u64)0);
    s_shown_ms = 0;
    s_last_refresh = 0;
}
static u64 round_up_step(long long v) { return v <= 0 ? 0 : (u64)((v + 100 - 1) / 100 * 100); }

// ---- netty: Jade onPacketReceive ----
struct LdPkt { int type; int padding_04; Jvm *jvm; jobject pkt; long long time; int id; int verdict; };
extern "C" void lag_detected_on_packet_received(void *event) {
    LdPkt *e = (LdPkt *)event;
    if (!e || e->time != 0) return;   // arrivals only
    u64 now = now_ms();
    if (LD(s_lag_start) > 0 && now - LD(s_last_packet) < threshold_ms()) {
        if (LD(s_stall_start) == 0) ST(s_stall_start, now);
    } else {
        ST(s_stall_start, (u64)0);
    }
    ST(s_last_packet, now_ms());
}

// ---- toggle: onEnable / onDisable ----
struct LdToggle { char padding_00[8]; Ctx *ctx; void *desc; unsigned char on; };
extern "C" void lag_detected_on_toggle(void *event) {
    LdToggle *e = (LdToggle *)event;
    if (!e || e->desc != (void *)&lag_detected_module) return;
    ST(s_last_packet, e->on ? now_ms() : (u64)0);
    reset_lag_state();
}

// ---- game thread: Jade onUpdate + the reads onRenderTick needs ----
static bool s_looked_up, s_ok_single, s_ok_debug, s_ok_limbo;
static jmethodID m_single, m_get_scoreboard, m_objective_in_slot, m_sorted_scores, m_score_name, m_coll_to_array, m_dim_name;
static jfieldID f_show_debug, f_provider;
static jmethodID m_get_net_mgr, m_channel_open;

static bool exc(JNIEnv *env, const JNINativeInterface_ *t) {
    if (t->ExceptionCheck(env)) { t->ExceptionClear(env); return true; }
    return false;
}

static void lookup(Jvm *jvm, JIds *ids) {
    if (s_looked_up) return;
    s_looked_up = true;
    jfieldID fid;
    jmethodID mid;
    jclass cls;
    jclass c_scoreboard, c_objective, c_score, c_collection, c_provider;
#define LD_FIELD(dst, owner, n0, n1, n2, s0, s1) fid = 0; dst = ext_field(jvm, &fid, owner, {n0, n1, n2}, {s0, s1, s1}, false)
#define LD_METHOD(dst, owner, n0, n1, n2, s0, s1) mid = 0; dst = ext_method(jvm, &mid, owner, {n0, n1, n2}, {s0, s1, s1}, false)
#define LD_CLASS(dst, n0, n1) cls = 0; dst = ext_class(jvm, &cls, {n0, n1, n1})
    LD_METHOD(m_single, ids->Minecraft, "F", "isSingleplayer", "func_71356_B", "()Z", "()Z");
    LD_FIELD(f_show_debug, ids->GameSettings, "aC", "showDebugInfo", "field_74330_P", "Z", "Z");
    LD_CLASS(c_provider, "anm", "net/minecraft/world/WorldProvider");
    LD_FIELD(f_provider, ids->World, "t", "provider", "field_73011_w", "Lanm;", "Lnet/minecraft/world/WorldProvider;");
    LD_METHOD(m_dim_name, c_provider, "k", "getDimensionName", "func_80007_l", "()Ljava/lang/String;", "()Ljava/lang/String;");
    LD_METHOD(m_get_scoreboard, ids->World, "Z", "getScoreboard", "func_96441_U", "()Lauo;", "()Lnet/minecraft/scoreboard/Scoreboard;");
    LD_CLASS(c_scoreboard, "auo", "net/minecraft/scoreboard/Scoreboard");
    LD_CLASS(c_objective, "auk", "net/minecraft/scoreboard/ScoreObjective");
    LD_CLASS(c_score, "aum", "net/minecraft/scoreboard/Score");
    (void)c_objective;
    LD_METHOD(m_objective_in_slot, c_scoreboard, "a", "getObjectiveInDisplaySlot", "func_96539_a", "(I)Lauk;",
              "(I)Lnet/minecraft/scoreboard/ScoreObjective;");
    LD_METHOD(m_sorted_scores, c_scoreboard, "i", "getSortedScores", "func_96534_i", "(Lauk;)Ljava/util/Collection;",
              "(Lnet/minecraft/scoreboard/ScoreObjective;)Ljava/util/Collection;");
    LD_METHOD(m_score_name, c_score, "e", "getPlayerName", "func_96653_e", "()Ljava/lang/String;", "()Ljava/lang/String;");
    LD_CLASS(c_collection, "java/util/Collection", "java/util/Collection");
    LD_METHOD(m_coll_to_array, c_collection, "toArray", "toArray", "toArray", "()[Ljava/lang/Object;", "()[Ljava/lang/Object;");
    // connection: NetHandlerPlayClient.getNetworkManager().isChannelOpen()
    LD_METHOD(m_get_net_mgr, ids->NetHandlerPlayClient, "a", "getNetworkManager", "func_147298_b", "()Lek;", "()Lnet/minecraft/network/NetworkManager;");
    jclass c_nm;
    LD_CLASS(c_nm, "ek", "net/minecraft/network/NetworkManager");
    LD_METHOD(m_channel_open, c_nm, "g", "isChannelOpen", "func_150724_d", "()Z", "()Z");
#undef LD_FIELD
#undef LD_METHOD
#undef LD_CLASS
    s_ok_single = m_single;
    s_ok_debug = ids->Minecraft_gameSettings && f_show_debug;
    s_ok_limbo = f_provider && m_dim_name && m_get_scoreboard && m_objective_in_slot && m_sorted_scores && m_score_name && m_coll_to_array;
}

// ScoreboardUtils.dj854(mc).isEmpty(): no sidebar objective, or no score name not starting with '#'
static bool sidebar_empty(JNIEnv *env, const JNINativeInterface_ *t, jobject world) {
    jobject board = t->CallObjectMethod(env, world, m_get_scoreboard);
    if (exc(env, t) || !board) return true;
    jobject obj = t->CallObjectMethod(env, board, m_objective_in_slot, 1);
    if (exc(env, t) || !obj) return true;
    jobject coll = t->CallObjectMethod(env, board, m_sorted_scores, obj);
    jobjectArray arr = (!exc(env, t) && coll) ? (jobjectArray)t->CallObjectMethod(env, coll, m_coll_to_array) : 0;
    jsize n = (!exc(env, t) && arr) ? t->GetArrayLength(env, arr) : 0;
    if (exc(env, t) || n < 0) n = 0;
    for (jsize i = 0; i < n; i++) {
        jobject score = t->GetObjectArrayElement(env, arr, i);
        if (exc(env, t) || !score) continue;
        jstring name = (jstring)t->CallObjectMethod(env, score, m_score_name);
        bool kept = false;
        if (!exc(env, t) && name) {
            jsize len = t->GetStringLength(env, name);
            jchar first = 0;
            if (!exc(env, t) && len > 0) t->GetStringRegion(env, name, 0, 1, &first);
            kept = !exc(env, t) && !(len > 0 && first == '#');
        }
        if (name) t->DeleteLocalRef(env, name);
        t->DeleteLocalRef(env, score);
        if (kept) return false;
    }
    return true;
}
static bool dimension_is_end(JNIEnv *env, const JNINativeInterface_ *t, jobject world) {
    jobject prov = t->GetObjectField(env, world, f_provider);
    if (exc(env, t) || !prov) return false;
    jstring s = (jstring)t->CallObjectMethod(env, prov, m_dim_name);
    if (exc(env, t) || !s) return false;
    const char *c = t->GetStringUTFChars(env, s, nullptr);
    if (exc(env, t) || !c) return false;
    bool end = __builtin_strcmp(c, "The End") == 0;
    t->ReleaseStringUTFChars(env, s, c);
    return end;
}

extern "C" void lag_detected_on_late_tick(void *event) {
    Ctx *ctx = event ? ((Hook *)event)->ctx : nullptr;
    if (!lag_detected_module.enabled || !ctx || !ctx->jvm || !ctx->minecraft) return;
    Jvm *jvm = (Jvm *)ctx->jvm;
    if (!jvm->ids || !jvm->env || jvm->ids->variant == 0) return;
    JNIEnv *env = jvm->env;
    const JNINativeInterface_ *t = slinky_jni(env);
    if (!t || t->PushLocalFrame(env, 64) < 0) { if (t) exc(env, t); return; }
    lookup(jvm, jvm->ids);
    bool in_world = ctx->player && ctx->world;   // ClientUtils.isInWorld
    bool single = false, debug = false, limbo = false, connected = false, changed = false;
    // a live connection: Minecraft.getNetHandler() != null and its NetworkManager channel is open
    jobject net = 0;
    if (in_world && jvm->ids->Minecraft_getNetHandler && m_get_net_mgr && m_channel_open) {
        net = t->CallObjectMethod(env, (jobject)ctx->minecraft, jvm->ids->Minecraft_getNetHandler);
        if (exc(env, t)) net = 0;
        jobject nm = net ? t->CallObjectMethod(env, net, m_get_net_mgr) : 0;
        if (exc(env, t)) nm = 0;
        if (nm) { connected = t->CallBooleanMethod(env, nm, m_channel_open) != 0; if (exc(env, t)) connected = false; }
    }
    // connection change (new NetHandlerPlayClient, or none): forget the old one
    if (!net || !g_net || !t->IsSameObject(env, net, g_net)) {
        changed = g_net != 0 || net != 0;
        if (g_net) { t->DeleteGlobalRef(env, g_net); g_net = 0; }
        if (net) g_net = t->NewGlobalRef(env, net);
        exc(env, t);
    }
    in_world = in_world && connected;
    if (in_world) {
        if (s_ok_single) { single = t->CallBooleanMethod(env, (jobject)ctx->minecraft, m_single) != 0; if (exc(env, t)) single = false; }
        if (s_ok_debug) {
            jobject gs = t->GetObjectField(env, (jobject)ctx->minecraft, jvm->ids->Minecraft_gameSettings);
            if (!exc(env, t) && gs) { debug = t->GetBooleanField(env, gs, f_show_debug) != 0; if (exc(env, t)) debug = false; }
        }
        // isInLimbo: sidebar empty -> dimension name == "The End"
        if (s_ok_limbo && lag_detected_ignore_limbo.value) limbo = sidebar_empty(env, t, (jobject)ctx->world) && dimension_is_end(env, t, (jobject)ctx->world);
    }
    exc(env, t);
    t->PopLocalFrame(env, 0);
    s_in_world = in_world;
    s_single = single;
    s_debug = debug;
    s_limbo = limbo;
    s_connected = connected;
    ST(s_tick_at, now_ms());
    // Jade onUpdate (+ not connected / connection changed)
    if (!in_world || changed || single || (lag_detected_ignore_limbo.value && limbo)) {
        ST(s_last_packet, now_ms());
        reset_lag_state();
    }
}

// ---- frame: Jade onRenderTick state machine + fade ----
static float s_alpha;          // 0..1 shown amount (smoothstep applied when drawing)
static u64 s_draw_ms;          // duration drawn (kept while fading out)
static bool s_requested;
static u64 s_last_frame;

// connected to a server and the game ticked lately (no client ticks on the menus: the snapshot would be stale)
static bool session_live(u64 now) {
    u64 at = LD(s_tick_at);
    return lag_detected_module.enabled && s_in_world && s_connected && at != 0 && now - at < 500;
}
static bool frame_active(u64 now) {
    return session_live(now) && !s_debug && !s_single && !(lag_detected_ignore_limbo.value && s_limbo);
}

struct LdHudTick { int type; int padding_04; void *ctx; unsigned flags; float dt; };
extern "C" void lag_detected_on_hud_tick(void *event) {
    LdHudTick *e = (LdHudTick *)event;
    if (!e) return;
    u64 now = now_ms();
    bool lagging = false;
    if (!session_live(now)) {
        // menus / disconnected: drop everything at once, no pill fades in or out here
        reset_lag_state();
        s_alpha = 0.0f;
        s_draw_ms = 0;
    } else if (frame_active(now)) {
        u64 last = LD(s_last_packet);
        long long since = (long long)(now - last);
        u64 thr = threshold_ms();
        if (since >= (long long)thr && LD(s_lag_start) == 0) {
            ST(s_lag_start, last);
            ST(s_stall_start, (u64)0);
        }
        u64 stall = LD(s_stall_start);
        if (stall > 0 && now - stall >= thr) reset_lag_state();
        u64 start = LD(s_lag_start);
        if (start != 0) {
            long long dur = (long long)(now - start);
            if (s_last_refresh == 0 || now - s_last_refresh >= 100) {
                s_shown_ms = round_up_step(dur);
                s_last_refresh = now;
            }
            s_draw_ms = s_shown_ms > 0 ? s_shown_ms : round_up_step(dur);
            lagging = true;
        }
    }
    // fade: 0.2 s in / out, as Notifications
    float dt = s_last_frame ? (float)(now - s_last_frame) / 1000.0f : 0.0f;
    if (dt > 0.1f) dt = 0.1f;
    s_last_frame = now;
    float target = lagging ? 1.0f : 0.0f;
    if (s_alpha < target) { s_alpha += dt / 0.2f; if (s_alpha > target) s_alpha = target; }
    else if (s_alpha > target) { s_alpha -= dt / 0.2f; if (s_alpha < target) s_alpha = target; }
    if (s_alpha > 0.0f || lagging) {
        e->flags |= 3;   // draw + keep animating (the duration ticks every 100 ms)
        s_requested = true;
    } else if (s_requested) {
        e->flags |= 2;   // one last frame to clear
        s_requested = false;
    }
}

// ---- draw: the Notifications toast (notifications_draw_slide_boxes), same helpers and constants ----
struct LdRect { float x, y, w, h; };
struct LdUi { void *dl; };
struct LdHudRender { long long type; void *ctx; LdUi *ui; float dt; };   // ui at +0x10, as the toast's DrawHook
struct LdRend { void *nvg; double t; int w, h; float sw, sh; float scale; };   // frame_render_target prefix
extern "C" const float font_size_14_in_notifications, notification_top_margin, alpha_1_in_notifications, factor_neg_100,
    offset_102, colour_level_0_0784314_in_notifications, colour_level_0_866667_in_notifications, corner_radius_20_in_notifications,
    rect_extent_8_in_notifications, rect_extent_neg_16_in_notifications, rect_extent_70, colour_alpha_0_15_in_notifications,
    corner_radius_10_in_notifications;
S(str_slinky_in_notifications);   // "SLINKY"
FN(void, nvg_GlobalAlpha, (void *nvg, float alpha));
FN(LdColor, nvg_rgba_f, (float r, float g, float b, float a));
FN(LdColor, nvg_rgb_f, (float r, float g, float b));
FN(LdColor, nvg_trans_rgba_f, (LdColor c, float mul));
FN(LdRect, make_rect, (float x, float y, float w, float h));
FN(void, draw_rect_rounded, (LdUi *ui, LdRect r, float rounding));
FN(void, draw_text, (LdUi *ui, LdRect r, int align, int flags, const char *text));
FN(void, nvg_Save, (void *nvg));
FN(void, nvg_Restore, (void *nvg));
FN(void, nvg_Translate, (void *nvg, float x, float y));
FN(void, nvg_Scale, (void *nvg, float x, float y));

static const float BADGE_R = 7.0f;   // the one addition: an accent "!" badge on the tag's top-right corner

extern "C" void lag_detected_on_hud_render(void *event) {
    LdHudRender *e = (LdHudRender *)event;
    if (!e || s_alpha <= 0.0f || !e->ui) return;
    LdUi *window = e->ui;
    LdRend *r = (LdRend *)window;
    void *nvg = window->dl;
    if (!nvg || r->w <= 0 || r->h <= 0) return;
    float os = r->scale > 0.0f ? r->scale : 1.0f;
    float sw = (float)r->w / os, sh = (float)r->h / os;
    float k = lag_detected_scale.value;
    if (k < 0.5f) k = 0.5f;
    if (k > 2.0f) k = 2.0f;

    // "Lag detected (" + digits + " ms)"; the digits sit in fixed cells (widest digit's advance), and the box reserves
    // RESERVED_DIGITS cells, so the toast keeps its width while the number changes.
    static const char *const PREFIX = "Lag detected (";
    static const char *const SUFFIX = " ms)";
    static const int RESERVED_DIGITS = 5;   // up to 99900 ms without the box growing
    char digits[24];
    int nd = 0;
    {
        char rev[24];
        u64 v = s_draw_ms;
        do { rev[nd++] = (char)('0' + v % 10); v /= 10; } while (v && nd < 20);
        for (int i = 0; i < nd; i++) digits[i] = rev[nd - 1 - i];
        digits[nd] = 0;
    }

    nvg_FontSize(nvg, font_size_14_in_notifications);
    static float s_cell;   // widest digit advance at the toast's font size (measured once; re-measured when the theme changes)
    const bool aero = aero_hud_on();
    static bool s_aero_last;
    if (aero != s_aero_last) { s_aero_last = aero; s_cell = 0.0f; }
    if (aero) aero_hud_font(nvg);
    if (s_cell <= 0.0f) {
        char d[2] = {0, 0};
        for (char ch = '0'; ch <= '9'; ch++) {
            d[0] = ch;
            float dw = nvg_text_bounds(nvg, 0.0f, 0.0f, d, nullptr, nullptr);
            if (dw > s_cell) s_cell = dw;
        }
    }
    float w_pre = nvg_text_bounds(nvg, 0.0f, 0.0f, PREFIX, nullptr, nullptr);
    float w_suf = nvg_text_bounds(nvg, 0.0f, 0.0f, SUFFIX, nullptr, nullptr);
    int cells = nd > RESERVED_DIGITS ? nd : RESERVED_DIGITS;
    // toast alpha: ease over 0.2 s, capped at 1
    float a = ease_curve(s_alpha);
    float alpha = alpha_1_in_notifications < a ? alpha_1_in_notifications : a;
    float w = w_pre + (float)cells * s_cell + w_suf + offset_102;   // toast: text width + 102
    float h = 42.0f;
    // anchor (screen units): X = box centre, Y = box top below the toast's 12 margin
    float ax = lag_detected_pos_x.value / 100.0f * sw - w * 0.5f * k;
    float ay = lag_detected_pos_y.value / 100.0f * sh + notification_top_margin;
    if (ax < 0.0f) ax = 0.0f;
    if (ax + w * k > sw) ax = sw - w * k;
    if (ay + h * k > sh) ay = sh - h * k;

    nvg_Save(nvg);
    // The anchor is the pill centre, so enter and exit never pull a centred warning sideways.
    // A restrained 2% reveal and 6-unit vertical settle keep the notification material and timing.
    float reveal = 0.98f + 0.02f * alpha;
    nvg_Translate(nvg, ax + w * k * 0.5f, ay + h * k * 0.5f + (1.0f - alpha) * 6.0f * k);
    nvg_Scale(nvg, k * reveal, k * reveal);
    nvg_Translate(nvg, -w * 0.5f, -h * 0.5f);
    nvg_GlobalAlpha(nvg, alpha);
    float x = 0.0f;
    LdColor acc = get_speed_pair();
    LdColor c = nvg_rgb_f(acc.r, acc.g, acc.b);
    LdRect box = make_rect(x, 0.0f, w, h);
    if (aero) aero_hud_panel(nvg, box.x, box.y, box.w, box.h, 12.0f);
    else {
    nvg_FillColor(nvg, nvg_rgba_f(colour_level_0_0784314_in_notifications, colour_level_0_0784314_in_notifications, colour_level_0_0784314_in_notifications, 1.0f));
    draw_rect_rounded(window, box, corner_radius_20_in_notifications);
    }
    LdRect bar = make_rect(box.x + rect_extent_8_in_notifications, box.y + rect_extent_8_in_notifications, rect_extent_70, box.h + rect_extent_neg_16_in_notifications);
    if (aero) aero_hud_pill(nvg, bar.x, bar.y, bar.w, bar.h, 8.0f, c.r, c.g, c.b);
    else {
    nvg_FillColor(nvg, nvg_trans_rgba_f(c, colour_alpha_0_15_in_notifications));
    draw_rect_rounded(window, bar, corner_radius_10_in_notifications);
    nvg_FillColor(nvg, c);
    }
    const char *tag = str_slinky_in_notifications;   // "SLINKY"
    if (aero) { AeroHudScope hs; aero_text_tint(c.r * .36f, c.g * .36f, c.b * .36f, true); draw_text(window, bar, 1, 0, tag); aero_text_tint(0, 0, 0, false); }
    else draw_text(window, bar, 1, 0, tag);
    LdRect body = make_rect(bar.x + bar.w + rect_extent_8_in_notifications, box.y, box.w - bar.w + rect_extent_neg_16_in_notifications, box.h);
    nvg_FillColor(nvg, nvg_rgba_f(colour_level_0_866667_in_notifications, colour_level_0_866667_in_notifications, colour_level_0_866667_in_notifications, 1.0f));
    AeroHudScope aero_scope; AeroTitleScope aero_ink;   // no-ops unless Frutiger Aero is selected (aero_enabled)
    draw_text(window, body, 0, 0, PREFIX);
    {
        char d[2] = {0, 0};
        for (int i = 0; i < nd; i++) {
            d[0] = digits[i];
            draw_text(window, make_rect(body.x + w_pre + (float)i * s_cell, body.y, s_cell, body.h), 1, 0, d);   // centred in its cell
        }
        draw_text(window, make_rect(body.x + w_pre + (float)nd * s_cell, body.y, body.w - w_pre - (float)nd * s_cell, body.h), 0, 0, SUFFIX);
    }
    // badge: accent disc with a dark "!" on the tag's top-right corner
    float bx = bar.x + bar.w - 2.0f, by = bar.y + 2.0f;
    nvg_BeginPath(nvg);
    nvg_Circle(nvg, bx, by, BADGE_R);
    nvg_FillColor(nvg, c);
    nvg_Fill(nvg);
    nvg_FillColor(nvg, aero ? nvg_rgba_f(1.0f, 1.0f, 1.0f, 1.0f) : nvg_rgba_f(colour_level_0_0784314_in_notifications, colour_level_0_0784314_in_notifications, colour_level_0_0784314_in_notifications, 1.0f));
    if (aero) aero_text_tint(1.0f, 1.0f, 1.0f, true);
    draw_text(window, make_rect(bx - BADGE_R, by - BADGE_R, BADGE_R * 2.0f, BADGE_R * 2.0f), 1, 0, "!");
    if (aero) aero_text_tint(0, 0, 0, false);
    nvg_GlobalAlpha(nvg, alpha_1_in_notifications);
    nvg_Restore(nvg);
}
