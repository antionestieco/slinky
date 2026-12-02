// Freeze - OpenB4's FreezeModule (xyz.daikirai.module.network.FreezeModule), ported onto the Slinky engine.
//
// OpenB4                         -> Slinky slot
//   onEnable / onDisable         -> 5  EV_TOGGLE (game thread, under the frame lock: the netty hook cannot run meanwhile)
//   canBeEnabled (singleplayer)  -> 5  on enable: message + the module is turned straight back off
//   onReceivePacket (Hooks)      -> 2  EV_PACKET_RECEIVED (netty thread; arrivals only)
//   onSendPacket (C02 / C07)     -> 3  EV_PACKET_SENT (netty thread; observe only)
//   onUpdate                     -> 18 EV_LATE_TICK (once per game tick)
//   render() (RenderDispatcher)  -> 9 / 10 EV_HUD_TICK / EV_HUD_RENDER (Slinky HUD pass, nanovg)
//   getInfo                      -> descriptor status (src/modules/utility/freeze.cpp)
//
// Hold / replay (the Stasis Hypixel Mode / Opsec keepalive model): a held packet is taken out of the pipeline on the
// netty thread (verdict 2) and kept here as a JNI global reference, in arrival order. On disable the game thread runs
// Packet.processPacket(netHandler) for each, oldest first; on the game thread the handler runs the packet at once, so
// the queue is processed before anything that arrived after it (those are scheduled behind it by the game). The
// replay never goes back through the netty pipeline, so no module's packet hook (Freeze, Knockback Delay, Backtrack,
// Blink, Fake Lag, Stasis) sees, holds or counts a replayed packet again.
// Two cases are not replayed by this module itself but left in the engine's own ordered hold queue (verdict 1) until
// the replay has run, then released by the engine in order behind it:
//   * S01 JoinGame / S07 Respawn while frozen: processing a world load from inside a module handler (under the frame
//     lock) can re-enter the frame hook through the loading screen; the freeze ends instead (leaving the world).
//   * the hard safety cap (QUEUE_CAP held packets): the freeze ends there; nothing is ever dropped while connected.
// Every global reference is either replayed and deleted or deleted: disable, S40 disconnect, no world, shutdown.
#include "slinky/newmod.h"
#include "slinky/aero_theme.h"
#include <nanovg.h>

extern "C" ModDesc freeze_module;
extern "C" NumSetting freeze_auto_disable;
extern "C" BoolSetting freeze_activate_on_hit, freeze_disable_on_bed_break, freeze_disable_on_interact, freeze_show_freeze_ticks,
    freeze_show_knockback_direction, freeze_update_chat_messages, freeze_update_block_changes, freeze_update_player_health,
    freeze_update_player_positions, freeze_update_scoreboard, freeze_update_sound_effects;

FN(double, time_now, ());
FN(bool, queue_module_toggle, (void *module_manager, void *module, unsigned char enabled));
FN(void, request_handler_relist, (unsigned long long mask));    // module_manager.cpp
FN(void, slinky_chat_print, (Jvm *jvm, const char *formatted_text));   // chat_prefix.cpp
FN(bool, tweaker_bedwars_game, (Ctx *ctx));                      // resource_timers.cpp (read-only sidebar check)
FN(double, libc_atan2, (double y, double x));
FN(double, libc_sin, (double x));
FN(jobject, java_world_get_chunk_from_chunk_coords, (Jvm *, jobject, int, int));
FN(jobject, java_get_chunk_storage_arrays, (Jvm *, jobject));
FN(jobject, java_get_id_b20, (Jvm *, jobject));
#include "slinky/bed_block_reader.h"

// ---- interplay: OpenB4 AntiKnockbackModule.reset() / BacktrackModule.flush() when the freeze starts ----
// Slinky's Knockback Delay and Backtrack hold in the engine queue (verdict 1); their packet-hook state lives in .data
// (src/logic/combat/knockback_delay.cpp, backtrack.cpp). Clearing it makes them answer "release" on the next re-ask,
// so the packets they held before the freeze go out ahead of the frozen ones.
extern "C" unsigned char knockback_delay_holding, knockback_delay_allowed;
extern "C" int knockback_delay_held_transaction_id;
extern "C" unsigned char backtrack_spin_lock, backtrack_active, backtrack_render_box;
extern "C" int backtrack_cooldown_ticks;
extern "C" float backtrack_cooldown;

#define LD(v) __atomic_load_n(&(v), __ATOMIC_SEQ_CST)
#define ST(v, x) __atomic_store_n(&(v), (x), __ATOMIC_SEQ_CST)
#define XCHG(v, x) __atomic_exchange_n(&(v), (x), __ATOMIC_SEQ_CST)

static inline void spin(volatile long *l) { while (__atomic_exchange_n(l, 1, __ATOMIC_ACQUIRE)) __builtin_ia32_pause(); }
static inline void unspin(volatile long *l) { __atomic_store_n(l, 0, __ATOMIC_RELEASE); }
static inline long long now_ms() { return (long long)(time_now() * 1000.0); }
static inline bool id_after(int a, int b) { return (int)((unsigned)a - (unsigned)b) > 0; }   // wrap-safe a > b
static inline const JNINativeInterface_ *T(Jvm *j) { return slinky_jni(j->env); }
static inline bool clear_exc(Jvm *j) {
    if (T(j)->ExceptionCheck(j->env)) { T(j)->ExceptionClear(j->env); return true; }
    return false;
}

enum { V_QUEUE = 1, V_DROP = 2 };
static const int QUEUE_CAP = 32768;          // hard safety cap: the freeze ends there (released, never dropped)
static const int FADE_MS = 125;               // OpenB4 render(): 125 ms fade, alpha 240
static const int MAX_ALPHA = 240;

// ---- state shared with the netty thread ----
static volatile unsigned char fz_on;          // module on (enable handled, not shutting down)
static volatile unsigned char fz_frozen;      // OpenB4 frozen (changed under fz_q_lock)
static volatile unsigned char fz_overflow;    // world change / cap: new arrivals wait in the engine queue
static volatile unsigned char fz_disable_req; // netty -> game thread: turn the module off now
static volatile unsigned char fz_disable_next;// OpenB4 disableNext (interact / bed break), acted on in onUpdate
static volatile unsigned char fz_in_world, fz_single, fz_bedwars, fz_shutting_down;
static volatile int fz_self_id = -1;
static volatile int fz_ticks;                 // OpenB4 ticks
static volatile unsigned char fz_kb;          // OpenB4 knockback (+ knockbackX / Z as the raw S12 values)
static volatile int fz_kb_mx, fz_kb_mz;
static volatile unsigned char fz_bed_valid;   // the bed block being dug (game thread), for the C07 check
static volatile int fz_bed_x, fz_bed_y, fz_bed_z;
static volatile int fz_in_max_id;
static volatile unsigned char fz_in_max_valid;

// held packets: global refs, arrival order; fz_q_lock is never held across a Java call
static volatile long fz_q_lock;
static jobject fz_q[QUEUE_CAP];
static int fz_q_n;
static jobject fz_q_work[QUEUE_CAP];          // game-thread copy while replaying

// ---- game thread only ----
static bool fz_shown;                         // OpenB4 shown
static long long fz_shown_at, fz_hidden_at;
static bool fz_off_queued;                    // a disable is queued (queue_module_toggle must not get it twice)
static char fz_text[16];                      // OpenB4 text ("" = null)
static float fz_alpha;                        // text alpha 0..240 (HUD tick)
static float fz_yaw;                          // player yaw for the arrow (HUD tick)
static int fz_gui_scale_setting;              // GameSettings.guiScale (0 = auto)
static bool fz_drawn;
static int fz_bedwars_poll;
static jweak fz_world_weak;

// ---- Java members the ID table lacks (resolved once on the game thread, then only read on netty) ----
#define SRV(n) "net/minecraft/network/play/server/" n
static volatile unsigned char fz_classes_ready;
static bool fz_classes_tried;
static jclass jc_s01, jc_s07, jc_s40, jc_s02, jc_s22, jc_s23, jc_s3b, jc_s3c, jc_s3d, jc_s3e, jc_s1d, jc_packet;
static jfieldID jf_s1d_entity, jf_s1d_effect, jf_s1d_duration, jf_c07_pos, jf_current_block, jf_gui_scale;
static jmethodID jm_process_packet, jm_single;

static void resolve_classes(Jvm *j) {
    if (fz_classes_tried) return;
    fz_classes_tried = true;
    JIds *ids = j->ids;
    ext_class(j, &jc_s01, {"gt", SRV("S01PacketJoinGame"), SRV("S01PacketJoinGame")});
    ext_class(j, &jc_s07, {"he", SRV("S07PacketRespawn"), SRV("S07PacketRespawn")});
    ext_class(j, &jc_s40, {"gh", SRV("S40PacketDisconnect"), SRV("S40PacketDisconnect")});
    ext_class(j, &jc_s02, {"fy", SRV("S02PacketChat"), SRV("S02PacketChat")});
    ext_class(j, &jc_s22, {"fz", SRV("S22PacketMultiBlockChange"), SRV("S22PacketMultiBlockChange")});
    ext_class(j, &jc_s23, {"fv", SRV("S23PacketBlockChange"), SRV("S23PacketBlockChange")});
    ext_class(j, &jc_s3b, {"hq", SRV("S3BPacketScoreboardObjective"), SRV("S3BPacketScoreboardObjective")});
    ext_class(j, &jc_s3c, {"hs", SRV("S3CPacketUpdateScore"), SRV("S3CPacketUpdateScore")});
    ext_class(j, &jc_s3d, {"hj", SRV("S3DPacketDisplayScoreboard"), SRV("S3DPacketDisplayScoreboard")});
    ext_class(j, &jc_s3e, {"hr", SRV("S3EPacketTeams"), SRV("S3EPacketTeams")});
    ext_class(j, &jc_s1d, {"ib", SRV("S1DPacketEntityEffect"), SRV("S1DPacketEntityEffect")});
    ext_field(j, &jf_s1d_entity, jc_s1d, {"a", "entityId", "field_149434_a"}, {"I", "I", "I"}, false);
    ext_field(j, &jf_s1d_effect, jc_s1d, {"b", "effectId", "field_149432_b"}, {"B", "B", "B"}, false);
    ext_field(j, &jf_s1d_duration, jc_s1d, {"d", "duration", "field_149431_d"}, {"I", "I", "I"}, false);
    ext_field(j, &jf_c07_pos, ids->C07PacketPlayerDigging, {"a", "position", "field_179717_a"},
              {"Lcj;", "Lnet/minecraft/util/BlockPos;", "Lnet/minecraft/util/BlockPos;"}, false);
    ext_field(j, &jf_current_block, ids->PlayerControllerMP, {"c", "currentBlock", "field_178895_c"},
              {"Lcj;", "Lnet/minecraft/util/BlockPos;", "Lnet/minecraft/util/BlockPos;"}, false);
    ext_field(j, &jf_gui_scale, ids->GameSettings, {"aL", "guiScale", "field_74335_Z"}, {"I", "I", "I"}, false);
    ext_class(j, &jc_packet, {"ff", "net/minecraft/network/Packet", "net/minecraft/network/Packet"});
    ext_method(j, &jm_process_packet, jc_packet, {"a", "processPacket", "func_148833_a"},
               {"(Lep;)V", "(Lnet/minecraft/network/INetHandler;)V", "(Lnet/minecraft/network/INetHandler;)V"}, false);
    ext_method(j, &jm_single, ids->Minecraft, {"F", "isSingleplayer", "func_71356_B"}, {"()Z", "()Z", "()Z"}, false);
    clear_exc(j);
    // holding needs processPacket and the disconnect class (a packet that cannot be replayed is never held)
    if (jc_packet && jm_process_packet && jc_s40) ST(fz_classes_ready, (unsigned char)1);
}

static inline bool in_world(Ctx *ctx) { return ctx && ctx->jvm && ctx->player && ctx->world; }

static bool is_singleplayer(Ctx *ctx) {
    if (!ctx || !ctx->minecraft || !jm_single) return false;
    Jvm *j = (Jvm *)ctx->jvm;
    bool s = T(j)->CallBooleanMethod(j->env, (jobject)ctx->minecraft, jm_single) != 0;
    if (clear_exc(j)) return false;
    return s;
}

// ---- interplay ----
static void knockback_delay_reset() {   // Knockback Delay's own reset path (knockback_delay.cpp "reset:")
    knockback_delay_holding = 0;
    XCHG(knockback_delay_allowed, (unsigned char)0);
    knockback_delay_held_transaction_id = 0;
}
static void backtrack_flush() {         // Backtrack's own reset path (backtrack.cpp "reset:")
    while (__atomic_exchange_n(&backtrack_spin_lock, (unsigned char)1, __ATOMIC_SEQ_CST)) __builtin_ia32_pause();
    if (backtrack_active == 1) {
        backtrack_cooldown_ticks = (int)backtrack_cooldown;
        backtrack_active = 0;
    }
    __atomic_store_n(&backtrack_spin_lock, (unsigned char)0, __ATOMIC_SEQ_CST);
    backtrack_render_box = 0;
}

// OpenB4 setFrozen(true) (netty thread on a hit, game thread on enable; both under the frame lock)
static void start_freeze() {
    if (LD(fz_frozen)) return;
    knockback_delay_reset();   // AntiKnockbackModule.reset()
    backtrack_flush();         // BacktrackModule.flush()
    spin(&fz_q_lock);
    if (LD(fz_on) && !LD(fz_shutting_down)) {
        ST(fz_frozen, (unsigned char)1);
        ST(fz_ticks, 0);
    }
    unspin(&fz_q_lock);
}

// take every held packet and free it unreplayed (disconnected / no world / no JNI frame): either thread
static void discard_held(Jvm *j) {
    spin(&fz_q_lock);
    ST(fz_frozen, (unsigned char)0);   // under the lock: nothing can be pushed once this is clear
    unspin(&fz_q_lock);
    for (;;) {
        jobject g = 0;
        spin(&fz_q_lock);
        if (fz_q_n > 0) g = fz_q[--fz_q_n];
        unspin(&fz_q_lock);
        if (!g) break;
        if (j && j->env) T(j)->DeleteGlobalRef(j->env, g);
    }
}

// OpenB4 release(): game thread. Holding ends together with taking the queue; then every packet runs on the net
// handler, oldest first. Without a world or handler the references are only freed (the connection is gone).
static void release_held(Ctx *ctx) {
    spin(&fz_q_lock);
    int n = fz_q_n;
    for (int i = 0; i < n; i++) fz_q_work[i] = fz_q[i];
    fz_q_n = 0;
    ST(fz_frozen, (unsigned char)0);
    unspin(&fz_q_lock);
    if (n <= 0) return;
    Jvm *j = ctx ? (Jvm *)ctx->jvm : 0;
    if (!j || !j->env) {   // no JNI environment: cannot happen on the game thread; nothing to free with
        for (int i = 0; i < n; i++) fz_q_work[i] = 0;
        return;
    }
    auto t = T(j);
    bool frame = t->PushLocalFrame(j->env, 16) == 0;
    if (!frame) clear_exc(j);
    jobject handler = 0;
    if (frame && in_world(ctx) && ctx->minecraft && jm_process_packet) {
        handler = t->CallObjectMethod(j->env, (jobject)ctx->minecraft, j->ids->Minecraft_getNetHandler);
        if (clear_exc(j)) handler = 0;
    }
    for (int i = 0; i < n; i++) {
        jobject p = fz_q_work[i];
        fz_q_work[i] = 0;
        if (handler) {
            t->CallVoidMethod(j->env, p, jm_process_packet, handler);
            clear_exc(j);   // OpenB4 prints "freeze e1" and goes on with the next one
        }
        t->DeleteGlobalRef(j->env, p);
    }
    if (frame) t->PopLocalFrame(j->env, 0);
}

static void clear_knockback() {
    ST(fz_kb, (unsigned char)0);
    ST(fz_kb_mx, 0);
    ST(fz_kb_mz, 0);
}

// game thread: turn the module off (applied by the manager on this or the next frame)
static void request_off(Ctx *ctx) {
    if (fz_off_queued || !freeze_module.enabled || !ctx || !ctx->module_manager) return;
    if (queue_module_toggle(ctx->module_manager, &freeze_module, 0)) fz_off_queued = true;
}

static void module_message(Jvm *j, const char *text) {   // OpenB4 Chat.moduleMessage: "&bFreeze&7: &r" + text
    char buf[160];
    log_fmt(buf, sizeof buf, "\xc2\xa7" "bFreeze\xc2\xa7" "7: \xc2\xa7r%s", text);
    slinky_chat_print(j, buf);
}

static int auto_disable_ticks() {   // autoDisable.getInput() * 20 (the 0.2 s steps are whole ticks)
    float v = freeze_auto_disable.value;
    return v > 0.0f ? (int)(v * 20.0f + 0.5f) : 0;
}

extern "C" int freeze_info_ticks() { return LD(fz_ticks); }

// ================================ handlers ================================

struct FzToggle { long long type; Ctx *ctx; void *mod; unsigned char on; };
struct FzHook { int type; int padding_04; Ctx *ctx; };
struct FzPkt { int type; int padding_04; Jvm *jvm; jobject pkt; long long time; int id; int verdict; };

extern "C" void freeze_on_toggle(void *event) {
    FzToggle *e = (FzToggle *)event;
    if (!e || e->mod != (void *)&freeze_module) return;
    Ctx *ctx = e->ctx;
    if (e->on == 1) {   // onEnable (+ canBeEnabled)
        fz_off_queued = false;
        ST(fz_disable_req, (unsigned char)0);
        ST(fz_disable_next, (unsigned char)0);
        ST(fz_overflow, (unsigned char)0);
        ST(fz_ticks, 0);
        clear_knockback();
        fz_text[0] = 0;
        if (!in_world(ctx)) {   // OpenB4: the first packet out of a world disables it
            request_off(ctx);
            return;
        }
        Jvm *j = (Jvm *)ctx->jvm;
        resolve_classes(j);
        if (is_singleplayer(ctx)) {
            module_message(j, "\xc2\xa7" "cCan't enable in singleplayer.");
            request_off(ctx);
            return;
        }
        if (!LD(fz_classes_ready)) {
            module_message(j, "\xc2\xa7" "cNot available on this client.");
            request_off(ctx);
            return;
        }
        ST(fz_self_id, T(j)->GetIntField(j->env, (jobject)ctx->player, j->ids->Entity_entityId));
        ST(fz_single, (unsigned char)0);
        ST(fz_in_world, (unsigned char)1);
        ST(fz_bed_valid, (unsigned char)0);
        fz_bedwars_poll = 0;
        if (fz_world_weak) T(j)->DeleteWeakGlobalRef(j->env, fz_world_weak);
        fz_world_weak = T(j)->NewWeakGlobalRef(j->env, (jobject)ctx->world);
        clear_exc(j);
        ST(fz_on, (unsigned char)1);
        // setShown(true)
        fz_shown = true;
        fz_shown_at = now_ms();
        if (!freeze_activate_on_hit.value) start_freeze();
        return;
    }
    // onDisable: release(), clearKnockback(), setShown(false)
    ST(fz_on, (unsigned char)0);
    release_held(ctx);
    ST(fz_overflow, (unsigned char)0);   // after the replay: the engine releases what waited behind it, in order
    ST(fz_frozen, (unsigned char)0);
    ST(fz_disable_next, (unsigned char)0);
    ST(fz_disable_req, (unsigned char)0);
    ST(fz_bed_valid, (unsigned char)0);
    clear_knockback();
    if (fz_shown) {
        fz_shown = false;
        fz_hidden_at = now_ms();
    }
    fz_off_queued = false;
}

extern "C" void freeze_on_shutdown(void *event) {
    FzHook *e = (FzHook *)event;
    Ctx *ctx = e ? e->ctx : 0;
    spin(&fz_q_lock);
    ST(fz_shutting_down, (unsigned char)1);   // read by the netty hook under the lock: nothing new is held
    unspin(&fz_q_lock);
    ST(fz_on, (unsigned char)0);
    if (in_world(ctx)) release_held(ctx);     // OpenB4 onDisable
    Jvm *j = ctx ? (Jvm *)ctx->jvm : 0;
    discard_held(j);
    ST(fz_overflow, (unsigned char)0);
    clear_knockback();
    fz_shown = false;
    fz_text[0] = 0;
    fz_alpha = 0;
    if (j && j->env && fz_world_weak) T(j)->DeleteWeakGlobalRef(j->env, fz_world_weak);
    fz_world_weak = 0;
}

// slot 18: OpenB4 onUpdate (+ the game-thread state the netty hook reads)
extern "C" void freeze_on_late_tick(void *event) {
    FzHook *e = (FzHook *)event;
    Ctx *ctx = e ? e->ctx : 0;
    if (!freeze_module.enabled || !LD(fz_on) || !in_world(ctx)) return;
    Jvm *j = (Jvm *)ctx->jvm;
    auto t = T(j);
    if (t->PushLocalFrame(j->env, 32) != 0) { clear_exc(j); return; }
    ST(fz_self_id, t->GetIntField(j->env, (jobject)ctx->player, j->ids->Entity_entityId));
    bool single = is_singleplayer(ctx);
    ST(fz_single, (unsigned char)single);
    if (single) request_off(ctx);
    if (freeze_activate_on_hit.value && !LD(fz_frozen)) {   // Hypixel.bedwars(2), polled for the netty hook
        if (--fz_bedwars_poll <= 0) {
            fz_bedwars_poll = 10;
            ST(fz_bedwars, (unsigned char)(tweaker_bedwars_game(ctx) ? 1 : 0));
            clear_exc(j);
        }
    }
    if (LD(fz_frozen) && freeze_disable_on_bed_break.value && jf_current_block) {   // the bed being dug
        jobject pc = t->GetObjectField(j->env, (jobject)ctx->minecraft, j->ids->Minecraft_playerController);
        if (pc && t->GetBooleanField(j->env, pc, j->ids->PlayerControllerMP_isHittingBlock)) {
            jobject pos = t->GetObjectField(j->env, pc, jf_current_block);
            if (pos && !clear_exc(j)) {
                int x = t->GetIntField(j->env, pos, j->ids->BlockPos_a);
                int y = t->GetIntField(j->env, pos, j->ids->BlockPos_c);
                int z = t->GetIntField(j->env, pos, j->ids->BlockPos_d);
                BedReader r = {j, (jobject)ctx->world, t, 0, 0, nullptr, false, true};
                bool bed = (bed_read(r, x, y, z) >> 4) == 26;
                if (bed) {
                    ST(fz_bed_x, x); ST(fz_bed_y, y); ST(fz_bed_z, z);
                    ST(fz_bed_valid, (unsigned char)1);
                } else {
                    ST(fz_bed_valid, (unsigned char)0);
                }
            }
        }
        clear_exc(j);
    }
    t->PopLocalFrame(j->env, 0);

    if (fz_off_queued) return;
    if (LD(fz_frozen)) {
        if (XCHG(fz_disable_next, (unsigned char)0)) {
            request_off(ctx);
            return;
        }
        int limit = auto_disable_ticks();
        if (limit > 0 && LD(fz_ticks) >= limit) {
            request_off(ctx);
            return;
        }
        int ticks = __atomic_add_fetch(&fz_ticks, 1, __ATOMIC_SEQ_CST);
        log_fmt(fz_text, sizeof fz_text, "%d", limit > 0 ? limit - ticks + 1 : ticks);
        if (backtrack_active == 1) backtrack_flush();   // BacktrackModule.canStart(): never while frozen
    } else {
        log_fmt(fz_text, sizeof fz_text, "%s", "idle");
    }
}

// ---- netty thread ----
static inline bool is_cls(Jvm *j, jobject p, jclass c) { return c && T(j)->IsInstanceOf(j->env, p, c); }

static bool passes_through(Jvm *j, jobject p) {   // the "Update ..." settings
    JIds *ids = j->ids;
    if (freeze_update_chat_messages.value && is_cls(j, p, jc_s02)) return true;
    if (freeze_update_block_changes.value && (is_cls(j, p, jc_s22) || is_cls(j, p, jc_s23))) return true;
    if (freeze_update_player_health.value && is_cls(j, p, ids->S06PacketUpdateHealth)) return true;
    if (freeze_update_player_positions.value && is_cls(j, p, ids->S14PacketEntity)) return true;   // + S15 / S16 / S17
    if (freeze_update_scoreboard.value &&
        (is_cls(j, p, jc_s3b) || is_cls(j, p, jc_s3c) || is_cls(j, p, jc_s3d) || is_cls(j, p, jc_s3e)))
        return true;
    if (freeze_update_sound_effects.value && is_cls(j, p, ids->S29PacketSoundEffect)) return true;
    return false;
}

static void on_received(FzPkt *e) {
    Jvm *j = e->jvm;
    auto t = T(j);
    JIds *ids = j->ids;
    jobject p = e->pkt;
    if (is_cls(j, p, jc_s40)) {   // always let it through; the connection is going: free what is held
        discard_held(j);
        ST(fz_overflow, (unsigned char)0);
        ST(fz_disable_req, (unsigned char)1);
        return;
    }
    if (!LD(fz_in_world) || LD(fz_single)) {   // the game thread turns the module off (and frees / replays)
        ST(fz_disable_req, (unsigned char)1);
        return;
    }
    int self = LD(fz_self_id);
    bool vel = is_cls(j, p, ids->S12PacketEntityVelocity) && t->GetIntField(j->env, p, ids->S12PacketEntityVelocity_entityID) == self;
    if (!LD(fz_frozen)) {
        if (!freeze_activate_on_hit.value) return;
        bool hit = false;
        if (vel) {
            hit = t->GetIntField(j->env, p, ids->S12PacketEntityVelocity_motionY) != -627;
        } else if (is_cls(j, p, jc_s1d) && jf_s1d_entity && jf_s1d_effect && jf_s1d_duration) {
            hit = t->GetIntField(j->env, p, jf_s1d_entity) == self && t->GetByteField(j->env, p, jf_s1d_effect) == 2 &&   // moveSlowdown
                  t->GetIntField(j->env, p, jf_s1d_duration) == 20 && LD(fz_bedwars);
        }
        if (!hit) return;
        start_freeze();
        if (!LD(fz_frozen)) return;
    }
    if (vel) {   // knockback direction
        int mx = t->GetIntField(j->env, p, ids->S12PacketEntityVelocity_motionX);
        int mz = t->GetIntField(j->env, p, ids->S12PacketEntityVelocity_motionZ);
        if ((mx < 0 ? -mx : mx) < 400 && (mz < 0 ? -mz : mz) < 400) {
            clear_knockback();
        } else {
            ST(fz_kb_mx, mx);
            ST(fz_kb_mz, mz);
            ST(fz_kb, (unsigned char)1);
        }
    }
    if (is_cls(j, p, jc_s01) || is_cls(j, p, jc_s07)) {   // leaving the world: end the freeze, keep the order
        ST(fz_overflow, (unsigned char)1);
        ST(fz_disable_req, (unsigned char)1);
        e->verdict = V_QUEUE;
        return;
    }
    if (passes_through(j, p)) return;
    if (LD(fz_overflow)) {
        e->verdict = V_QUEUE;
        return;
    }
    jobject g = t->NewGlobalRef(j->env, p);
    if (clear_exc(j)) g = 0;
    if (!g) {   // cannot hold it here: keep it in order in the engine queue and end the freeze
        ST(fz_overflow, (unsigned char)1);
        ST(fz_disable_req, (unsigned char)1);
        e->verdict = V_QUEUE;
        return;
    }
    bool held = false, full = false;
    spin(&fz_q_lock);
    if (LD(fz_frozen) && LD(fz_on) && !LD(fz_shutting_down)) {
        if (fz_q_n < QUEUE_CAP) {
            fz_q[fz_q_n++] = g;
            held = true;
        } else {
            full = true;
            ST(fz_overflow, (unsigned char)1);
        }
    }
    unspin(&fz_q_lock);
    if (held) {
        e->verdict = V_DROP;
        knockback_delay_reset();   // Knockback Delay sees nothing while frozen (as behind OpenB4's Freeze)
        return;
    }
    t->DeleteGlobalRef(j->env, g);
    if (full) {
        ST(fz_disable_req, (unsigned char)1);
        e->verdict = V_QUEUE;
    }
}

extern "C" void freeze_on_packet_received(void *event) {
    FzPkt *e = (FzPkt *)event;
    if (!e || !e->jvm || !e->pkt || !e->jvm->ids || !e->jvm->env) return;
    // only a packet's arrival; re-asks are packets the engine queue (verdict 1) still holds
    bool arrival = e->time == 0 && (!LD(fz_in_max_valid) || id_after(e->id, LD(fz_in_max_id)));
    if (!arrival) {
        if (LD(fz_overflow) && LD(fz_on)) e->verdict = V_QUEUE;   // keeps them behind the frozen ones until the replay
        return;
    }
    ST(fz_in_max_id, e->id);
    ST(fz_in_max_valid, (unsigned char)1);
    if (!LD(fz_on) || LD(fz_shutting_down) || !LD(fz_classes_ready) || e->verdict == V_DROP) return;
    Jvm *j = e->jvm;
    auto t = T(j);
    if (t->PushLocalFrame(j->env, 8) != 0) { clear_exc(j); return; }
    on_received(e);
    clear_exc(j);
    t->PopLocalFrame(j->env, 0);
}

// OpenB4 onSendPacket: C02 while frozen (Disable on interact), C07 STOP_DESTROY_BLOCK on a bed (Disable on bed break)
extern "C" void freeze_on_packet_sent(void *event) {
    FzPkt *e = (FzPkt *)event;
    if (!e || !e->jvm || !e->pkt || !e->jvm->ids || !e->jvm->env || e->time != 0 || e->verdict == V_DROP) return;
    if (!LD(fz_on) || !LD(fz_frozen) || !LD(fz_classes_ready)) return;
    Jvm *j = e->jvm;
    auto t = T(j);
    JIds *ids = j->ids;
    if (t->PushLocalFrame(j->env, 8) != 0) { clear_exc(j); return; }
    if (freeze_disable_on_interact.value && is_cls(j, e->pkt, ids->C02PacketUseEntity)) {
        ST(fz_disable_next, (unsigned char)1);
    } else if (freeze_disable_on_bed_break.value && jf_c07_pos && LD(fz_bed_valid) && is_cls(j, e->pkt, ids->C07PacketPlayerDigging)) {
        jobject status = t->GetObjectField(j->env, e->pkt, ids->C07PacketPlayerDigging_status);
        int ord = status ? t->CallIntMethod(j->env, status, ids->Enum_ordinal) : -1;
        if (clear_exc(j)) ord = -1;
        jobject pos = ord == 2 ? t->GetObjectField(j->env, e->pkt, jf_c07_pos) : 0;   // STOP_DESTROY_BLOCK
        if (pos && !clear_exc(j) && t->GetIntField(j->env, pos, ids->BlockPos_a) == LD(fz_bed_x) &&
            t->GetIntField(j->env, pos, ids->BlockPos_c) == LD(fz_bed_y) && t->GetIntField(j->env, pos, ids->BlockPos_d) == LD(fz_bed_z))
            ST(fz_disable_next, (unsigned char)1);
    }
    clear_exc(j);
    t->PopLocalFrame(j->env, 0);
}

// ---- HUD: OpenB4 render() (countdown under the crosshair, knockback arrow above it) ----
struct FzHudTick { int type, padding; Ctx *ctx; unsigned flags; float dt; };
struct FzHudRender { long long type; Ctx *ctx; void *ui; float dt; };
struct FzUi { NVGcontext *nvg; double t; int w, h; float sw, sh, scale; };
struct FzRect { float x, y, w, h; };
struct FzColour { float r, g, b, a; };
FN(FzColour, get_speed_pair, ());                                 // the accent colour (key_names.cpp)
FN(void, set_draw_color, (void *, unsigned));
FN(float, draw_text, (void *, FzRect, int, int, const char *));
struct FzRot { float yaw, pitch; };
FN(FzRot, get_entity_rotation, (Jvm *jvm, jobject entity));          // jni_entity_rotation.cpp (Rot)

static bool fading_out() { return !fz_shown && fz_text[0] && now_ms() - fz_hidden_at < FADE_MS; }

// manager query (via stasis.cpp slinky_module_handler_lingers): keep 9 / 10 listed while the text fades out
extern "C" bool freeze_handler_lingers(const void *mod, unsigned type) {
    if (mod != (const void *)&freeze_module || (type != 9 && type != 10)) return false;
    return fz_drawn || fading_out();
}

extern "C" void freeze_on_hud_tick(void *event) {
    FzHudTick *e = (FzHudTick *)event;
    if (!e) return;
    Ctx *ctx = e->ctx;
    bool world = in_world(ctx);
    if (freeze_module.enabled && LD(fz_on)) {
        if (!world) {   // OpenB4: !Chat.inWorld() -> disable
            ST(fz_in_world, (unsigned char)0);
            request_off(ctx);
        } else {
            Jvm *j = (Jvm *)ctx->jvm;
            if (LD(fz_frozen) && fz_world_weak && !T(j)->IsSameObject(j->env, fz_world_weak, (jobject)ctx->world)) request_off(ctx);
            if (XCHG(fz_disable_req, (unsigned char)0)) request_off(ctx);
        }
    }
    bool arrow = false;
    if (world && !LD(fz_shutting_down)) {
        Jvm *j = (Jvm *)ctx->jvm;
        auto t = T(j);
        if (t->PushLocalFrame(j->env, 4) == 0) {
            fz_yaw = get_entity_rotation(j, (jobject)ctx->player).yaw;
            jobject gs = ctx->minecraft ? t->GetObjectField(j->env, (jobject)ctx->minecraft, j->ids->Minecraft_gameSettings) : 0;
            if (gs && jf_gui_scale) fz_gui_scale_setting = t->GetIntField(j->env, gs, jf_gui_scale);
            clear_exc(j);
            t->PopLocalFrame(j->env, 0);
        } else {
            clear_exc(j);
        }
        arrow = freeze_show_knockback_direction.value && LD(fz_kb);
    }
    // text alpha, as OpenB4 render()
    long long now = now_ms();
    float a = 0;
    if (fz_shown) {
        long long age = now - fz_shown_at;
        a = age < FADE_MS ? (float)age / FADE_MS * MAX_ALPHA : (float)MAX_ALPHA;
    } else {
        long long age = now - fz_hidden_at;
        if (age < FADE_MS) a = MAX_ALPHA - (float)age / FADE_MS * MAX_ALPHA;
        else fz_text[0] = 0;
    }
    if (!world || !freeze_show_freeze_ticks.value || !fz_text[0]) a = 0;
    fz_alpha = a;
    if (a > 0 || arrow) {
        e->flags |= 3;   // draw + keep repainting (the count changes every tick, the fade every frame)
        fz_drawn = true;
    } else if (fz_drawn) {
        e->flags |= 2;   // one last frame to clear
        fz_drawn = false;
        if (!freeze_module.enabled) request_handler_relist((1ull << 9) | (1ull << 10));
    }
}

static int mc_scale_factor(int w, int h) {   // ScaledResolution.scaleFactor
    int limit = fz_gui_scale_setting > 0 ? fz_gui_scale_setting : 1000;
    int s = 1;
    while (s < limit && w / (s + 1) >= 320 && h / (s + 1) >= 240) s++;
    return s;
}

extern "C" void freeze_on_hud_render(void *event) {
    FzHudRender *e = (FzHudRender *)event;
    if (!e || !e->ui) return;
    FzUi *ui = (FzUi *)e->ui;
    NVGcontext *n = ui->nvg;
    if (!n || ui->w <= 0 || ui->h <= 0 || ui->sw <= 0 || ui->sh <= 0) return;
    bool arrow = freeze_show_knockback_direction.value && LD(fz_kb) && in_world(e->ctx);
    if (fz_alpha <= 0 && !arrow) return;
    float os = ui->scale > 0 ? ui->scale : 1.0f;
    float k = (float)mc_scale_factor(ui->w, ui->h) / os;   // UI units per Minecraft GUI pixel
    float cx = ui->sw * 0.5f, cy = ui->sh * 0.5f;
    FzColour acc = get_speed_pair();
    nvgSave(n);
    if (arrow) {   // OpenB4 renderArrow(): knockback direction relative to the view, 14 px above the crosshair
        double kx = LD(fz_kb_mx) / 8000.0, kz = LD(fz_kb_mz) / 8000.0;
        double d = libc_atan2(kz, kx) - (fz_yaw + 90.0f) * (3.14159265358979323846 / 180.0);
        float sn = (float)libc_sin(d), cs = (float)-libc_sin(d + 1.5707963267948966);
        float ay = cy - 14.0f * k, len = 7.0f, head = 3.0f;
        float x1 = -sn * 2.5f, y1 = -cs * 2.5f, x2 = sn * len, y2 = cs * len;
        float x3 = x2 - sn * head - cs * (head * 0.65f), y3 = y2 - cs * head + sn * (head * 0.65f);
        float x4 = x2 - sn * head + cs * (head * 0.65f), y4 = y2 - cs * head - sn * (head * 0.65f);
        auto path = [&]() {
            nvgBeginPath(n);
            nvgMoveTo(n, cx + x1 * k, ay + y1 * k); nvgLineTo(n, cx + x2 * k, ay + y2 * k);
            nvgMoveTo(n, cx + x2 * k, ay + y2 * k); nvgLineTo(n, cx + x3 * k, ay + y3 * k);
            nvgMoveTo(n, cx + x2 * k, ay + y2 * k); nvgLineTo(n, cx + x4 * k, ay + y4 * k);
        };
        nvgLineCap(n, NVG_BUTT);
        path();   // dark outline: GL line width 3.5 px, colour 0xB0000000
        nvgStrokeWidth(n, 3.5f / os);
        nvgStrokeColor(n, nvgRGBAf(0, 0, 0, 176.0f / 255.0f));
        nvgStroke(n);
        path();   // accent line: 1.75 px
        nvgStrokeWidth(n, 1.75f / os);
        nvgStrokeColor(n, nvgRGBAf(acc.r, acc.g, acc.b, 1.0f));
        nvgStroke(n);
        float s = 1.75f * k;   // centre square
        nvgBeginPath(n);
        nvgRect(n, cx - s, ay - s, s * 2, s * 2);
        nvgFillColor(n, nvgRGBAf(acc.r, acc.g, acc.b, 1.0f));
        nvgFill(n);
    }
    if (fz_alpha > 0 && fz_text[0]) {   // the count: 9 px below the centre, accent colour, Minecraft-style shadow
        float a = fz_alpha / 255.0f;
        set_draw_color(ui, 0);
        nvgFontSize(n, 10.0f * k);
        FzRect r = {cx - 60.0f * k, cy + 9.0f * k, 120.0f * k, 9.0f * k};
        FzRect sh = {r.x + k, r.y + k, r.w, r.h};
        nvgFillColor(n, nvgRGBAf(acc.r * 0.25f, acc.g * 0.25f, acc.b * 0.25f, a));
        draw_text(ui, sh, 1, 0, fz_text);
        nvgFillColor(n, nvgRGBAf(acc.r, acc.g, acc.b, a));
        draw_text(ui, r, 1, 0, fz_text);
    }
    nvgRestore(n);
}
