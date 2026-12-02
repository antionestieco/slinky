// Stasis - OpenJade's Stasis (+ StasisInputLock, StasisPlaceTarget), ported onto the Slinky engine.
//
// Jade hook                     -> Slinky slot
//   onEnable / onDisable        -> 5  EV_TOGGLE (game thread, under the frame lock)
//   TickStartEvent              -> 17 EV_PLAYER_UPDATE, first part (once per game tick, before the player update)
//   PreUpdateEvent  (freeze)    -> 17 EV_PLAYER_UPDATE (before EntityPlayerSP.onUpdate)
//   PostUpdateEvent (freeze)    -> 18 EV_LATE_TICK     (after EntityPlayerSP.onUpdate)
//   MoveInputEvent              -> 17: movement / jump / sneak key bindings cleared for the player update, put back
//                                  at 18 (+ 21 moveFlying strafe/forward zeroed as a second line)
//   StasisInputLock             -> the same 17/18 key clear for 2 ticks after disable; the module manager keeps the
//                                  two handlers listed meanwhile (slinky_module_handler_lingers)
//   RightClickEvent             -> 14 EV_ATTACK with flag 0 (rightClickMouse), cancel byte
//   PacketReceiveEvent          -> 2  EV_PACKET_RECEIVED (netty thread)
//   VelocityEvent               -> fires when the game thread has applied the S12 (detected at 17 from the motion
//                                  it set); for released packets directly while this module processes them
//   PacketSendEvent             -> 3  EV_PACKET_SENT + 17: vanilla is steered to send exactly Jade's packet classes
//                                  (position only every 21st packet), the netty hook writes the frozen values in
//   LoadWorldEvent              -> world object changed at 17, and S01 / S07 / S40 on 2
//   ProgressBarSource           -> 9 / 10 EV_HUD_TICK / EV_HUD_RENDER (native Slinky progress pill)
//
// Hypixel Mode holds packets like Jade: they are cancelled on the netty thread (verdict 2) and kept here as global
// references; releaseHeldPackets runs Packet.processPacket(netHandler) for each on the game thread (tick start,
// disable, shutdown), discardHeldPackets deletes the references (world change, death, disconnect). Every held
// reference is processed or deleted on each of those paths.
#include "slinky/newmod.h"
#include "slinky/aero_theme.h"

extern "C" ModDesc stasis_module;
extern "C" BoolSetting stasis_hypixel_mode, stasis_shift_place, stasis_progress_bar;

FN(double, time_now, ());
FN(bool, java_get_key_binding_key_code, (Jvm *jvm, jobject key_binding));   // physical key / mouse button down
FN(void, request_handler_relist, (unsigned long long mask));                 // module_manager.cpp

typedef void (*GlBegin)(unsigned);
typedef void (*GlVertex2f)(float, float);
typedef void (*GlEnd)();
typedef void (*GlColor4)(float, float, float, float);
extern "C" GlBegin *ptr_to_pGlBegin;
extern "C" GlVertex2f *ptr_to_pGlVertex2f;
extern "C" GlEnd *ptr_to_pGlEnd;
extern "C" GlColor4 *ptr_to_pGlColor4f;

// ---- event layouts (see java_natives_frame.cpp / java_natives_world.cpp / module_manager.cpp) ----
struct StToggle { long long type; Ctx *ctx; void *mod; unsigned char on; };
struct StHook { int type; int padding_04; Ctx *ctx; unsigned char flag, cancel; };            // 14/17/18/26
struct StPkt { int type; int padding_04; Jvm *jvm; jobject pkt; long long time; int id; int verdict; };
struct StMove { int type; int padding_04; Ctx *ctx; float strafe, forward, friction; };       // 21
struct StR2D { long long type; double cam[3]; Ctx *ctx; float w, h; };                         // 7

static const int MAX_HOLD_TICKS = 280;
static const long long MAX_HOLD_MS = 14000;
static const double EPSILON = 1.0E-6;
static const int LOCK_TICKS = 2;          // StasisInputLock
static const int QUEUE_CAP = 16384;

enum { V_DROP = 2, V_NOW = 3 };

// ---- state shared with the netty thread (atomics) ----
static volatile unsigned char st_active;
static volatile unsigned char st_in_world;
static volatile int st_self_id = -1;
static volatile unsigned char st_resync;          // resyncPosition (set on arrival, as Jade)
static volatile unsigned char st_kb_pending;      // knockbackPending
static volatile unsigned char st_holding;         // holdingPackets
static volatile unsigned char st_were_held;       // packetsWereHeld
static volatile int st_held_ticks;                // heldTicks
static volatile long long st_hold_start_ms;       // holdStartMs
static volatile unsigned char st_vel_req;         // S12 for us arrived, not yet seen applied by the game thread
static volatile int st_vel_mx, st_vel_my, st_vel_mz;
static volatile int st_in_max_id;
static volatile unsigned char st_in_max_valid;

// heldPackets: global refs, guarded by st_q_lock (never held across a Java call that can re-enter)
static volatile long st_q_lock;
static jobject st_q[QUEUE_CAP];
static int st_q_n;
static jobject st_q_work[QUEUE_CAP];      // game-thread copy while processing

// frozen position, read by the netty thread
static volatile long st_pos_lock;
static double st_frozen_x, st_frozen_y, st_frozen_z;
static unsigned char st_frozen_on_ground;

// ---- game-thread only ----
static int st_kb_ticks;
static int st_vel_req_age;
static int st_last_place_tick = -1;
static int st_sync_count;                 // ticksSincePositionSync
static double st_saved_mx, st_saved_my, st_saved_mz;
static bool st_motion_saved;
static double st_snap_mx, st_snap_my, st_snap_mz;   // player motion when the last tick ended
static bool st_snap_valid;
static bool st_keys_saved;                // keys 2..7 cleared at 17, put back at 18
static unsigned char st_key_saved_value[6];
static bool st_lrp_set;                   // lastReportedPos parked at NaN for this player update
static double st_lrp_x, st_lrp_y, st_lrp_z;
static volatile int st_lock_ticks;        // StasisInputLock.lockedTicks
static bool st_relist_pending;
static float st_progress_alpha, st_progress_fraction, st_progress_seconds;
static bool st_progress_drawn;
static double st_progress_at;
static bool st_shutting_down;
static jweak st_world_weak;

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

// ---- packet classes the ID table lacks (resolved once on the game thread, then only read on netty) ----
#define SRV(n) "net/minecraft/network/play/server/" n
struct PktClass { ExtName name; jclass cls; };
enum {
    PC_S01, PC_S07, PC_S40, PC_S48,                                                    // world change / connection
    PC_S02, PC_S45,                                                                    // chat / title
    PC_S21, PC_S22, PC_S23, PC_S24, PC_S25, PC_S26, PC_S28, PC_S35, PC_S33,            // world updates
    PC_S0C, PC_S0F, PC_S0E, PC_S10, PC_S11, PC_S2C, PC_S13, PC_S19H, PC_S0B, PC_S0A,   // entities
    PC_S1B, PC_S1C, PC_S04, PC_S1D, PC_S1E, PC_S20, PC_S0D,
    PC_S3B, PC_S3C, PC_S3D, PC_S3E, PC_S38, PC_S47,                                    // scoreboard / tab
    PC_COUNT
};
static PktClass st_cls[PC_COUNT] = {
    {{"gt", SRV("S01PacketJoinGame"), SRV("S01PacketJoinGame")}, 0},
    {{"he", SRV("S07PacketRespawn"), SRV("S07PacketRespawn")}, 0},
    {{"gh", SRV("S40PacketDisconnect"), SRV("S40PacketDisconnect")}, 0},
    {{"hd", SRV("S48PacketResourcePackSend"), SRV("S48PacketResourcePackSend")}, 0},
    {{"fy", SRV("S02PacketChat"), SRV("S02PacketChat")}, 0},
    {{"hv", SRV("S45PacketTitle"), SRV("S45PacketTitle")}, 0},
    {{"go", SRV("S21PacketChunkData"), SRV("S21PacketChunkData")}, 0},
    {{"fz", SRV("S22PacketMultiBlockChange"), SRV("S22PacketMultiBlockChange")}, 0},
    {{"fv", SRV("S23PacketBlockChange"), SRV("S23PacketBlockChange")}, 0},
    {{"fu", SRV("S24PacketBlockAction"), SRV("S24PacketBlockAction")}, 0},
    {{"fs", SRV("S25PacketBlockBreakAnim"), SRV("S25PacketBlockBreakAnim")}, 0},
    {{"gp", SRV("S26PacketMapChunkBulk"), SRV("S26PacketMapChunkBulk")}, 0},
    {{"gq", SRV("S28PacketEffect"), SRV("S28PacketEffect")}, 0},
    {{"ft", SRV("S35PacketUpdateTileEntity"), SRV("S35PacketUpdateTileEntity")}, 0},
    {{"hw", SRV("S33PacketUpdateSign"), SRV("S33PacketUpdateSign")}, 0},
    {{"fp", SRV("S0CPacketSpawnPlayer"), SRV("S0CPacketSpawnPlayer")}, 0},
    {{"fn", SRV("S0FPacketSpawnMob"), SRV("S0FPacketSpawnMob")}, 0},
    {{"fk", SRV("S0EPacketSpawnObject"), SRV("S0EPacketSpawnObject")}, 0},
    {{"fo", SRV("S10PacketSpawnPainting"), SRV("S10PacketSpawnPainting")}, 0},
    {{"fl", SRV("S11PacketSpawnExperienceOrb"), SRV("S11PacketSpawnExperienceOrb")}, 0},
    {{"fm", SRV("S2CPacketSpawnGlobalEntity"), SRV("S2CPacketSpawnGlobalEntity")}, 0},
    {{"hb", SRV("S13PacketDestroyEntities"), SRV("S13PacketDestroyEntities")}, 0},
    {{"hf", SRV("S19PacketEntityHeadLook"), SRV("S19PacketEntityHeadLook")}, 0},
    {{"fq", SRV("S0BPacketAnimation"), SRV("S0BPacketAnimation")}, 0},
    {{"ha", SRV("S0APacketUseBed"), SRV("S0APacketUseBed")}, 0},
    {{"hl", SRV("S1BPacketEntityAttach"), SRV("S1BPacketEntityAttach")}, 0},
    {{"hk", SRV("S1CPacketEntityMetadata"), SRV("S1CPacketEntityMetadata")}, 0},
    {{"hn", SRV("S04PacketEntityEquipment"), SRV("S04PacketEntityEquipment")}, 0},
    {{"ib", SRV("S1DPacketEntityEffect"), SRV("S1DPacketEntityEffect")}, 0},
    {{"hc", SRV("S1EPacketRemoveEntityEffect"), SRV("S1EPacketRemoveEntityEffect")}, 0},
    {{"ia", SRV("S20PacketEntityProperties"), SRV("S20PacketEntityProperties")}, 0},
    {{"hy", SRV("S0DPacketCollectItem"), SRV("S0DPacketCollectItem")}, 0},
    {{"hq", SRV("S3BPacketScoreboardObjective"), SRV("S3BPacketScoreboardObjective")}, 0},
    {{"hs", SRV("S3CPacketUpdateScore"), SRV("S3CPacketUpdateScore")}, 0},
    {{"hj", SRV("S3DPacketDisplayScoreboard"), SRV("S3DPacketDisplayScoreboard")}, 0},
    {{"hr", SRV("S3EPacketTeams"), SRV("S3EPacketTeams")}, 0},
    {{"gz", SRV("S38PacketPlayerListItem"), SRV("S38PacketPlayerListItem")}, 0},
    {{"hx", SRV("S47PacketPlayerListHeaderFooter"), SRV("S47PacketPlayerListHeaderFooter")}, 0},
};
static volatile unsigned char st_classes_ready;   // classification table + Packet.processPacket available
static bool st_classes_tried;
static jclass jc_packet;
static jmethodID jm_process_packet;
static jfieldID jf_lrp_x, jf_lrp_y, jf_lrp_z, jf_pos_ticks;   // EntityPlayerSP.lastReportedPosX/Y/Z, positionUpdateTicks

static void resolve_classes(Jvm *jvm) {
    if (st_classes_tried) return;
    st_classes_tried = true;
    for (int i = 0; i < PC_COUNT; i++) ext_class(jvm, &st_cls[i].cls, st_cls[i].name);   // 0 = that check is skipped
    ext_class(jvm, &jc_packet, {"ff", "net/minecraft/network/Packet", "net/minecraft/network/Packet"});
    ext_method(jvm, &jm_process_packet, jc_packet, {"a", "processPacket", "func_148833_a"},
               {"(Lep;)V", "(Lnet/minecraft/network/INetHandler;)V", "(Lnet/minecraft/network/INetHandler;)V"}, false);
    jclass sp = jvm->ids->EntityPlayerSP;
    ext_field(jvm, &jf_lrp_x, sp, {"bK", "lastReportedPosX", "field_175172_bI"}, {"D", "D", "D"}, false);
    ext_field(jvm, &jf_lrp_y, sp, {"bL", "lastReportedPosY", "field_175166_bJ"}, {"D", "D", "D"}, false);
    ext_field(jvm, &jf_lrp_z, sp, {"bM", "lastReportedPosZ", "field_175167_bK"}, {"D", "D", "D"}, false);
    ext_field(jvm, &jf_pos_ticks, sp, {"bR", "positionUpdateTicks", "field_175168_bP"}, {"I", "I", "I"}, false);
    // holding needs processPacket (a packet that cannot be processed later is never held)
    if (jc_packet && jm_process_packet) ST(st_classes_ready, (unsigned char)1);
}

// ---- helpers on the player (game thread) ----
static inline bool in_world(Ctx *ctx) { return ctx && ctx->player && ctx->world; }

static void capture_frozen_position(Ctx *ctx) {   // captureFrozenPosition
    if (!in_world(ctx)) { ST(st_active, (unsigned char)0); return; }
    Jvm *j = (Jvm *)ctx->jvm;
    auto t = T(j);
    double x = t->GetDoubleField(j->env, (jobject)ctx->player, j->ids->Entity_posX);
    double z = t->GetDoubleField(j->env, (jobject)ctx->player, j->ids->Entity_posZ);
    double y = t->GetDoubleField(j->env, (jobject)ctx->player, j->ids->Entity_posY);
    jobject bb = t->GetObjectField(j->env, (jobject)ctx->player, j->ids->Entity_boundingBox);
    if (bb) {
        y = t->GetDoubleField(j->env, bb, j->ids->AxisAlignedBB_minY);
        t->DeleteLocalRef(j->env, bb);
    }
    unsigned char g = t->GetBooleanField(j->env, (jobject)ctx->player, j->ids->Entity_onGround) ? 1 : 0;
    spin(&st_pos_lock);
    st_frozen_x = x; st_frozen_y = y; st_frozen_z = z; st_frozen_on_ground = g;
    unspin(&st_pos_lock);
}

static jmethodID jm_set_position;
static void freeze_player(Ctx *ctx) {   // freezePlayer
    if (!in_world(ctx)) { ST(st_active, (unsigned char)0); return; }
    Jvm *j = (Jvm *)ctx->jvm;
    auto t = T(j);
    jobject p = (jobject)ctx->player;
    spin(&st_pos_lock);
    double x = st_frozen_x, y = st_frozen_y, z = st_frozen_z;
    unsigned char g = st_frozen_on_ground;
    unspin(&st_pos_lock);
    t->SetDoubleField(j->env, p, j->ids->Entity_motionX, 0.0);
    t->SetDoubleField(j->env, p, j->ids->Entity_motionY, 0.0);
    t->SetDoubleField(j->env, p, j->ids->Entity_motionZ, 0.0);
    t->SetFloatField(j->env, p, j->ids->Entity_fallDistance, 0.0f);
    jmethodID sp = ext_method(j, &jm_set_position, j->ids->Entity, {"b", "setPosition", "func_70107_b"}, {"(DDD)V", "(DDD)V", "(DDD)V"}, false);
    if (sp) {
        t->CallVoidMethod(j->env, p, sp, x, y, z);
        clear_exc(j);
    }
    t->SetBooleanField(j->env, p, j->ids->Entity_onGround, g);
}

static void read_motion(Ctx *ctx, double *x, double *y, double *z) {
    Jvm *j = (Jvm *)ctx->jvm;
    auto t = T(j);
    *x = t->GetDoubleField(j->env, (jobject)ctx->player, j->ids->Entity_motionX);
    *y = t->GetDoubleField(j->env, (jobject)ctx->player, j->ids->Entity_motionY);
    *z = t->GetDoubleField(j->env, (jobject)ctx->player, j->ids->Entity_motionZ);
}

static void restore_motion(Ctx *ctx) {
    Jvm *j = (Jvm *)ctx->jvm;
    auto t = T(j);
    t->SetDoubleField(j->env, (jobject)ctx->player, j->ids->Entity_motionX, st_saved_mx);
    t->SetDoubleField(j->env, (jobject)ctx->player, j->ids->Entity_motionY, st_saved_my);
    t->SetDoubleField(j->env, (jobject)ctx->player, j->ids->Entity_motionZ, st_saved_mz);
}

// ---- held packets ----
static inline bool is_cls(Jvm *j, jobject p, jclass c) { return c && T(j)->IsInstanceOf(j->env, p, c); }
static bool is_self_velocity(Jvm *j, jobject p) {
    return is_cls(j, p, j->ids->S12PacketEntityVelocity) &&
           T(j)->GetIntField(j->env, p, j->ids->S12PacketEntityVelocity_entityID) == LD(st_self_id);
}

// holdPacket (+ startHolding when `start`), netty thread. The holding state is checked and changed under the queue
// lock, together with release / discard taking the queue: a packet can never be pushed after the queue was taken
// (it would stay held with nobody to release it) or after the module / client went off.
static bool hold_packet(Jvm *j, jobject pkt, bool start) {
    jobject g = T(j)->NewGlobalRef(j->env, pkt);
    if (!g) return false;
    long long t0 = start ? now_ms() : 0;
    bool ok = false;
    spin(&st_q_lock);
    if (LD(st_active) && !LD(st_shutting_down) && (start ? !LD(st_holding) : LD(st_holding) != 0) && st_q_n < QUEUE_CAP) {
        st_q[st_q_n++] = g;
        ok = true;
        if (start) {   // startHolding
            ST(st_were_held, (unsigned char)1);
            ST(st_held_ticks, 0);
            ST(st_hold_start_ms, t0);
            ST(st_holding, (unsigned char)1);
        }
    }
    unspin(&st_q_lock);
    if (!ok) T(j)->DeleteGlobalRef(j->env, g);   // not held: processed normally
    return ok;
}

static int held_count() {
    spin(&st_q_lock);
    int n = st_q_n;
    unspin(&st_q_lock);
    return n;
}

static void discard_held_packets(Jvm *j) {   // discardHeldPackets (either thread)
    spin(&st_q_lock);
    ST(st_holding, (unsigned char)0);   // under the lock: nothing can be pushed once this is clear
    unspin(&st_q_lock);
    for (;;) {
        jobject g = 0;
        spin(&st_q_lock);
        if (st_q_n > 0) g = st_q[--st_q_n];
        unspin(&st_q_lock);
        if (!g) break;
        if (j) T(j)->DeleteGlobalRef(j->env, g);
    }
    ST(st_held_ticks, 0);
    ST(st_hold_start_ms, 0LL);
}

// releaseHeldPackets (game thread): processPacket on the net handler, in arrival order; a velocity for us among
// them is Jade's VelocityEvent with releasingPackets = true
static void release_held_packets(Ctx *ctx) {
    Jvm *j = ctx ? (Jvm *)ctx->jvm : 0;
    // Jade clears holdingPackets only after the loop, so packets arriving during the release were held and then
    // stranded; here holding ends together with taking the queue, so later arrivals go through normally (they are
    // processed on the next frame, after these, so the order is kept)
    spin(&st_q_lock);
    int n = st_q_n;
    for (int i = 0; i < n; i++) st_q_work[i] = st_q[i];
    st_q_n = 0;
    ST(st_holding, (unsigned char)0);
    unspin(&st_q_lock);
    ST(st_held_ticks, 0);
    ST(st_hold_start_ms, 0LL);
    jobject handler = 0;
    if (j && ctx->minecraft && jm_process_packet) {
        handler = T(j)->CallObjectMethod(j->env, (jobject)ctx->minecraft, j->ids->Minecraft_getNetHandler);
        if (clear_exc(j)) handler = 0;
    }
    for (int i = 0; i < n; i++) {
        jobject p = st_q_work[i];
        st_q_work[i] = 0;
        if (!j) continue;   // no JNI environment: cannot happen on the game thread; nothing to free with
        if (handler) {
            bool vel = LD(st_active) && is_self_velocity(j, p);
            T(j)->CallVoidMethod(j->env, p, jm_process_packet, handler);
            clear_exc(j);   // Jade: ThreadQuickExitException / anything else is swallowed
            if (vel) {
                ST(st_kb_pending, (unsigned char)1);
                st_kb_ticks = 0;
            }
        }
        T(j)->DeleteGlobalRef(j->env, p);
    }
    if (handler) T(j)->DeleteLocalRef(j->env, handler);
}

static bool hold_expired() {   // holdExpired
    long long start = LD(st_hold_start_ms);
    return LD(st_held_ticks) >= MAX_HOLD_TICKS || (start > 0 && now_ms() - start >= MAX_HOLD_MS);
}

static void reset_state() {
    ST(st_resync, (unsigned char)0);
    ST(st_kb_pending, (unsigned char)0);
    ST(st_vel_req, (unsigned char)0);
    ST(st_holding, (unsigned char)0);
    ST(st_were_held, (unsigned char)0);
    ST(st_held_ticks, 0);
    ST(st_hold_start_ms, 0LL);
    st_kb_ticks = 0;
    st_vel_req_age = 0;
    st_sync_count = 0;
    st_last_place_tick = -1;
}

// ---- movement input (MoveInputEvent): keys 2..7 of GameSettings.keyBindings = forward, left, back, right, jump, sneak ----
static bool is_shift_placing(Ctx *ctx);

static void restore_keys(Ctx *ctx) {
    if (!st_keys_saved) return;
    st_keys_saved = false;
    if (!ctx || !ctx->minecraft) return;
    Jvm *j = (Jvm *)ctx->jvm;
    auto t = T(j);
    jobject gs = t->GetObjectField(j->env, (jobject)ctx->minecraft, j->ids->Minecraft_gameSettings);
    jobject arr = gs ? t->GetObjectField(j->env, gs, j->ids->GameSettings_keyBindings) : 0;
    if (arr) {
        for (int i = 0; i < 6; i++) {
            jobject kb = t->GetObjectArrayElement(j->env, (jobjectArray)arr, 2 + i);
            if (!kb) continue;
            t->SetBooleanField(j->env, kb, j->ids->KeyBinding_pressed, st_key_saved_value[i]);
            t->DeleteLocalRef(j->env, kb);
        }
        t->DeleteLocalRef(j->env, arr);
    }
    if (gs) t->DeleteLocalRef(j->env, gs);
}

// setMoveForward(0) setMoveStrafe(0) setJumping(false) setSneaking(sneak)
static void clear_movement_keys(Ctx *ctx, bool sneak) {
    if (st_keys_saved || !ctx->minecraft) return;
    Jvm *j = (Jvm *)ctx->jvm;
    auto t = T(j);
    jobject gs = t->GetObjectField(j->env, (jobject)ctx->minecraft, j->ids->Minecraft_gameSettings);
    jobject arr = gs ? t->GetObjectField(j->env, gs, j->ids->GameSettings_keyBindings) : 0;
    if (arr && t->GetArrayLength(j->env, (jarray)arr) > 7) {
        for (int i = 0; i < 6; i++) {
            jobject kb = t->GetObjectArrayElement(j->env, (jobjectArray)arr, 2 + i);
            unsigned char v = kb ? (t->GetBooleanField(j->env, kb, j->ids->KeyBinding_pressed) ? 1 : 0) : 0;
            st_key_saved_value[i] = v;
            if (kb) {
                t->SetBooleanField(j->env, kb, j->ids->KeyBinding_pressed, (unsigned char)(i == 5 && sneak ? 1 : 0));
                t->DeleteLocalRef(j->env, kb);
            }
        }
        st_keys_saved = true;
    }
    if (arr) t->DeleteLocalRef(j->env, arr);
    if (gs) t->DeleteLocalRef(j->env, gs);
}

// ---- position packets (PacketSendEvent): steer onUpdateWalkingPlayer so it sends the class Jade sends ----
// While frozen Jade turns every C04/C06 into C03/C05 and sends a C04/C06 with the frozen position on every 21st
// packet. Here lastReportedPos is parked at NaN for the player update (no distance can trigger a position packet)
// and positionUpdateTicks decides: 20 on the sync packet (vanilla sends C04, or C06 when rotating), 0 otherwise.
// The netty hook then writes the frozen position / onGround into the packet, as Jade's replacement carries them.
static void steer_position_packet(Ctx *ctx) {
    if (!jf_lrp_x || !jf_lrp_y || !jf_lrp_z || !jf_pos_ticks || st_lrp_set) return;
    Jvm *j = (Jvm *)ctx->jvm;
    auto t = T(j);
    jobject p = (jobject)ctx->player;
    if (!t->IsInstanceOf(j->env, p, j->ids->EntityPlayerSP)) return;
    st_lrp_x = t->GetDoubleField(j->env, p, jf_lrp_x);
    st_lrp_y = t->GetDoubleField(j->env, p, jf_lrp_y);
    st_lrp_z = t->GetDoubleField(j->env, p, jf_lrp_z);
    double nan = __builtin_nan("");
    t->SetDoubleField(j->env, p, jf_lrp_x, nan);
    t->SetDoubleField(j->env, p, jf_lrp_y, nan);
    t->SetDoubleField(j->env, p, jf_lrp_z, nan);
    st_lrp_set = true;
    if (st_sync_count >= 20) {
        t->SetIntField(j->env, p, jf_pos_ticks, 20);
        st_sync_count = 0;
    } else {
        t->SetIntField(j->env, p, jf_pos_ticks, 0);
        st_sync_count++;
    }
}

static void unsteer_position_packet(Ctx *ctx) {
    if (!st_lrp_set) return;
    st_lrp_set = false;
    if (!in_world(ctx)) return;
    Jvm *j = (Jvm *)ctx->jvm;
    auto t = T(j);
    jobject p = (jobject)ctx->player;
    double x = t->GetDoubleField(j->env, p, jf_lrp_x);
    if (x != x) {   // still NaN: no position packet went out, the server keeps the old one
        t->SetDoubleField(j->env, p, jf_lrp_x, st_lrp_x);
        t->SetDoubleField(j->env, p, jf_lrp_y, st_lrp_y);
        t->SetDoubleField(j->env, p, jf_lrp_z, st_lrp_z);
    } else if (!LD(st_resync) && !LD(st_kb_pending)) {   // the sync packet went out with the frozen position
        spin(&st_pos_lock);
        double fx = st_frozen_x, fy = st_frozen_y, fz = st_frozen_z;
        unspin(&st_pos_lock);
        t->SetDoubleField(j->env, p, jf_lrp_x, fx);
        t->SetDoubleField(j->env, p, jf_lrp_y, fy);
        t->SetDoubleField(j->env, p, jf_lrp_z, fz);
    }
}

// ---- shift place through walls (StasisPlaceTarget / tryPlaceThroughWall / findRayExit) ----
static jclass jc_item_block, jc_block_state, jc_facing;
static jmethodID jm_held_item, jm_reach, jm_eyes, jm_look, jm_get_state, jm_get_block, jm_replaceable, jm_can_place,
    jm_offset, jm_facing, jm_right_click;
static bool is_shift_placing(Ctx *ctx) {   // isShiftPlacing
    if (!LD(st_active) || !stasis_hypixel_mode.value || !stasis_shift_place.value || !in_world(ctx) || !ctx->minecraft)
        return false;
    Jvm *j = (Jvm *)ctx->jvm;
    auto t = T(j);
    jobject scr = t->GetObjectField(j->env, (jobject)ctx->minecraft, j->ids->Minecraft_currentScreen);
    if (scr) { t->DeleteLocalRef(j->env, scr); return false; }
    jobject gs = t->GetObjectField(j->env, (jobject)ctx->minecraft, j->ids->Minecraft_gameSettings);
    jobject arr = gs ? t->GetObjectField(j->env, gs, j->ids->GameSettings_keyBindings) : 0;
    jobject kb = arr ? t->GetObjectArrayElement(j->env, (jobjectArray)arr, 7) : 0;
    bool down = kb && java_get_key_binding_key_code(j, kb);
    if (kb) t->DeleteLocalRef(j->env, kb);
    if (arr) t->DeleteLocalRef(j->env, arr);
    if (gs) t->DeleteLocalRef(j->env, gs);
    return down;
}

struct V3 { double x, y, z; };
static V3 vec_of(Jvm *j, jobject v) {
    auto t = T(j);
    return {t->GetDoubleField(j->env, v, j->ids->Vec3_xCoord), t->GetDoubleField(j->env, v, j->ids->Vec3_yCoord),
            t->GetDoubleField(j->env, v, j->ids->Vec3_zCoord)};
}

// EnumFacing index of the face the look ray leaves the block through, and the exit point; -1 = none
static int find_ray_exit(int bx, int by, int bz, V3 hit, V3 look, V3 *exit) {
    double nearest = 1.7976931348623157e308;
    int face = -1;   // EnumFacing.getFront: 0 DOWN 1 UP 2 NORTH 3 SOUTH 4 WEST 5 EAST
    double lx = hit.x - bx, ly = hit.y - by, lz = hit.z - bz;
    if (look.x > EPSILON) {
        double d = (1.0 - lx) / look.x;
        if (d > EPSILON && d < nearest) { nearest = d; face = 5; }
    } else if (look.x < -EPSILON) {
        double d = (0.0 - lx) / look.x;
        if (d > EPSILON && d < nearest) { nearest = d; face = 4; }
    }
    if (look.y > EPSILON) {
        double d = (1.0 - ly) / look.y;
        if (d > EPSILON && d < nearest) { nearest = d; face = 1; }
    } else if (look.y < -EPSILON) {
        double d = (0.0 - ly) / look.y;
        if (d > EPSILON && d < nearest) { nearest = d; face = 0; }
    }
    if (look.z > EPSILON) {
        double d = (1.0 - lz) / look.z;
        if (d > EPSILON && d < nearest) { nearest = d; face = 3; }
    } else if (look.z < -EPSILON) {
        double d = (0.0 - lz) / look.z;
        if (d > EPSILON && d < nearest) { nearest = d; face = 2; }
    }
    if (face < 0) return -1;
    *exit = {hit.x + look.x * nearest, hit.y + look.y * nearest, hit.z + look.z * nearest};
    return face;
}

static bool block_replaceable(Jvm *j, jobject world, jobject pos) {   // BlockUtils.isReplaceableAt
    auto t = T(j);
    jobject state = t->CallObjectMethod(j->env, world, jm_get_state, pos);
    if (clear_exc(j) || !state) return true;   // Jade: no world -> true; unknown -> treat as not solid
    jobject block = t->CallObjectMethod(j->env, state, jm_get_block);
    if (clear_exc(j) || !block) return true;
    bool r = t->CallBooleanMethod(j->env, block, jm_replaceable, world, pos) != 0;
    if (clear_exc(j)) return true;
    return r;
}

static bool try_place_through_wall(Ctx *ctx) {
    Jvm *j = (Jvm *)ctx->jvm;
    auto t = T(j);
    JIds *ids = j->ids;
    // resolve once; any missing member disables the feature (normal right click goes through)
    ext_class(j, &jc_item_block, {"yo", "net/minecraft/item/ItemBlock", "net/minecraft/item/ItemBlock"});
    ext_class(j, &jc_block_state, {"alz", "net/minecraft/block/state/IBlockState", "net/minecraft/block/state/IBlockState"});
    ext_class(j, &jc_facing, {"cq", "net/minecraft/util/EnumFacing", "net/minecraft/util/EnumFacing"});
    ext_method(j, &jm_held_item, ids->EntityLivingBase, {"bA", "getHeldItem", "func_70694_bm"},
               {"()Lzx;", "()Lnet/minecraft/item/ItemStack;", "()Lnet/minecraft/item/ItemStack;"}, false);
    ext_method(j, &jm_reach, ids->PlayerControllerMP, {"d", "getBlockReachDistance", "func_78757_d"}, {"()F", "()F", "()F"}, false);
    ext_method(j, &jm_eyes, ids->Entity, {"e", "getPositionEyes", "func_174824_e"},
               {"(F)Laui;", "(F)Lnet/minecraft/util/Vec3;", "(F)Lnet/minecraft/util/Vec3;"}, false);
    ext_method(j, &jm_look, ids->Entity, {"d", "getLook", "func_70676_i"},
               {"(F)Laui;", "(F)Lnet/minecraft/util/Vec3;", "(F)Lnet/minecraft/util/Vec3;"}, false);
    ext_method(j, &jm_get_state, ids->World, {"p", "getBlockState", "func_180495_p"},
               {"(Lcj;)Lalz;", "(Lnet/minecraft/util/BlockPos;)Lnet/minecraft/block/state/IBlockState;",
                "(Lnet/minecraft/util/BlockPos;)Lnet/minecraft/block/state/IBlockState;"}, false);
    ext_method(j, &jm_get_block, jc_block_state, {"c", "getBlock", "func_177230_c"},
               {"()Lafh;", "()Lnet/minecraft/block/Block;", "()Lnet/minecraft/block/Block;"}, false);
    ext_method(j, &jm_replaceable, ids->Block, {"a", "isReplaceable", "func_176200_f"},
               {"(Ladm;Lcj;)Z", "(Lnet/minecraft/world/World;Lnet/minecraft/util/BlockPos;)Z",
                "(Lnet/minecraft/world/World;Lnet/minecraft/util/BlockPos;)Z"}, false);
    ext_method(j, &jm_can_place, jc_item_block, {"a", "canPlaceBlockOnSide", "func_179222_a"},
               {"(Ladm;Lcj;Lcq;Lwn;Lzx;)Z",
                "(Lnet/minecraft/world/World;Lnet/minecraft/util/BlockPos;Lnet/minecraft/util/EnumFacing;Lnet/minecraft/entity/player/EntityPlayer;Lnet/minecraft/item/ItemStack;)Z",
                "(Lnet/minecraft/world/World;Lnet/minecraft/util/BlockPos;Lnet/minecraft/util/EnumFacing;Lnet/minecraft/entity/player/EntityPlayer;Lnet/minecraft/item/ItemStack;)Z"}, false);
    ext_method(j, &jm_offset, ids->BlockPos, {"a", "offset", "func_177972_a"},
               {"(Lcq;)Lcj;", "(Lnet/minecraft/util/EnumFacing;)Lnet/minecraft/util/BlockPos;",
                "(Lnet/minecraft/util/EnumFacing;)Lnet/minecraft/util/BlockPos;"}, false);
    ext_method(j, &jm_facing, jc_facing, {"a", "getFront", "func_82600_a"},
               {"(I)Lcq;", "(I)Lnet/minecraft/util/EnumFacing;", "(I)Lnet/minecraft/util/EnumFacing;"}, true);
    ext_method(j, &jm_right_click, ids->PlayerControllerMP, {"a", "onPlayerRightClick", "func_178890_a"},
               {"(Lbew;Lbdb;Lzx;Lcj;Lcq;Laui;)Z",
                "(Lnet/minecraft/client/entity/EntityPlayerSP;Lnet/minecraft/client/multiplayer/WorldClient;Lnet/minecraft/item/ItemStack;Lnet/minecraft/util/BlockPos;Lnet/minecraft/util/EnumFacing;Lnet/minecraft/util/Vec3;)Z",
                "(Lnet/minecraft/client/entity/EntityPlayerSP;Lnet/minecraft/client/multiplayer/WorldClient;Lnet/minecraft/item/ItemStack;Lnet/minecraft/util/BlockPos;Lnet/minecraft/util/EnumFacing;Lnet/minecraft/util/Vec3;)Z"}, false);
    if (!jc_item_block || !jc_block_state || !jc_facing || !jm_held_item || !jm_reach || !jm_eyes || !jm_look || !jm_get_state ||
        !jm_get_block || !jm_replaceable || !jm_can_place || !jm_offset || !jm_facing || !jm_right_click || !ids->World_rayTraceBlocks ||
        !ids->Vec3 || !ids->Vec3__init_ || !ids->MovingObjectPosition_blockPos || !ids->BlockPos)
        return false;

    if (t->PushLocalFrame(j->env, 32) != 0) { clear_exc(j); return false; }
    bool placed = false;
    jobject player = (jobject)ctx->player, world = (jobject)ctx->world;
    jobject controller = t->GetObjectField(j->env, (jobject)ctx->minecraft, ids->Minecraft_playerController);
    jobject held = t->CallObjectMethod(j->env, player, jm_held_item);
    if (clear_exc(j)) held = 0;
    jobject item = held ? t->CallObjectMethod(j->env, held, ids->ItemStack_getItem) : 0;
    if (clear_exc(j)) item = 0;
    if (controller && held && item && t->IsInstanceOf(j->env, item, jc_item_block)) {
        double reach = t->CallFloatMethod(j->env, controller, jm_reach);
        jobject eyes_o = t->CallObjectMethod(j->env, player, jm_eyes, 1.0f);
        jobject look_o = t->CallObjectMethod(j->env, player, jm_look, 1.0f);
        if (!clear_exc(j) && eyes_o && look_o) {
            V3 eyes = vec_of(j, eyes_o), look = vec_of(j, look_o);
            jobject end = t->NewObject(j->env, ids->Vec3, ids->Vec3__init_, eyes.x + look.x * reach, eyes.y + look.y * reach,
                                       eyes.z + look.z * reach);
            jobject hit = end ? t->CallObjectMethod(j->env, world, ids->World_rayTraceBlocks, eyes_o, end, (jboolean)0, (jboolean)0, (jboolean)0) : 0;
            if (clear_exc(j)) hit = 0;
            jobject type = hit ? t->GetObjectField(j->env, hit, ids->MovingObjectPosition_typeOfHit) : 0;
            int ordinal = type ? t->CallIntMethod(j->env, type, ids->Enum_ordinal) : -1;
            jobject hit_pos = hit ? t->GetObjectField(j->env, hit, ids->MovingObjectPosition_blockPos) : 0;
            jobject hit_vec = hit ? t->GetObjectField(j->env, hit, ids->MovingObjectPosition_hitVec) : 0;
            if (!clear_exc(j) && ordinal == 1 && hit_pos && hit_vec) {   // MovingObjectType.BLOCK
                int bx = t->GetIntField(j->env, hit_pos, ids->BlockPos_a);
                int by = t->GetIntField(j->env, hit_pos, ids->BlockPos_c);
                int bz = t->GetIntField(j->env, hit_pos, ids->BlockPos_d);
                V3 exit;
                int face_idx = find_ray_exit(bx, by, bz, vec_of(j, hit_vec), look, &exit);
                jobject face = face_idx >= 0 ? t->CallStaticObjectMethod(j->env, jc_facing, jm_facing, face_idx) : 0;
                if (clear_exc(j)) face = 0;
                jobject place_pos = face ? t->CallObjectMethod(j->env, hit_pos, jm_offset, face) : 0;
                if (clear_exc(j)) place_pos = 0;
                if (place_pos && !block_replaceable(j, world, hit_pos) && block_replaceable(j, world, place_pos)) {
                    bool can = t->CallBooleanMethod(j->env, item, jm_can_place, world, hit_pos, face, player, held) != 0;
                    if (!clear_exc(j) && can) {
                        jobject exit_vec = t->NewObject(j->env, ids->Vec3, ids->Vec3__init_, exit.x, exit.y, exit.z);
                        bool ok = exit_vec &&
                                  t->CallBooleanMethod(j->env, controller, jm_right_click, player, world, held, hit_pos, face, exit_vec) != 0;
                        if (!clear_exc(j) && ok) {
                            t->CallVoidMethod(j->env, player, ids->EntityLivingBase_swingItem);   // virtual: EntityPlayerSP sends C0A
                            clear_exc(j);
                            placed = true;
                        }
                    }
                }
            }
        }
    }
    clear_exc(j);
    t->PopLocalFrame(j->env, 0);
    return placed;
}


// ================================ handlers ================================

// manager query: the 17/18 handlers stay listed while the post-disable input lock runs (StasisInputLock)
extern "C" __attribute__((weak)) bool pearl_interceptor_handler_lingers(const void *mod, unsigned type);
extern "C" __attribute__((weak)) bool freeze_handler_lingers(const void *mod, unsigned type);
extern "C" bool slinky_module_handler_lingers(const void *mod, unsigned type) {
    if (pearl_interceptor_handler_lingers && pearl_interceptor_handler_lingers(mod, type)) return true;   // Pearl Interceptor: Stasis release / HUD clear
    if (freeze_handler_lingers && freeze_handler_lingers(mod, type)) return true;   // Freeze: freeze-ticks fade-out (logic/utility/freeze.cpp)
    if (mod != (const void *)&stasis_module) return false;
    if (type == 9 || type == 10) return st_progress_alpha > 0.0f || st_progress_drawn;
    if (type != 17 && type != 18) return false;
    return LD(st_lock_ticks) > 0 || st_keys_saved;
}

static void end_input_lock() {
    ST(st_lock_ticks, 0);
    if (st_relist_pending) {
        st_relist_pending = false;
        request_handler_relist((1ull << 17) | (1ull << 18));   // lists rebuilt on the next frame, without these
    }
}

extern "C" void stasis_on_toggle(void *event) {
    StToggle *e = (StToggle *)event;
    if (!e || e->mod != (void *)&stasis_module) return;
    Ctx *ctx = e->ctx;
    if (e->on == 1) {   // onEnable
        end_input_lock();   // StasisInputLock.reset
        reset_state();
        st_motion_saved = false;
        st_snap_valid = false;
        if (!in_world(ctx)) {
            ST(st_active, (unsigned char)0);
            return;
        }
        Jvm *j = (Jvm *)ctx->jvm;
        ST(st_self_id, T(j)->GetIntField(j->env, (jobject)ctx->player, j->ids->Entity_entityId));
        read_motion(ctx, &st_saved_mx, &st_saved_my, &st_saved_mz);   // saveMotion
        st_motion_saved = true;
        capture_frozen_position(ctx);
        ST(st_in_world, (unsigned char)1);
        ST(st_active, (unsigned char)1);
        return;
    }
    // onDisable
    bool world = in_world(ctx);
    bool lock_after = LD(st_active) && world && !st_shutting_down;
    bool restore = world && st_motion_saved && !LD(st_were_held);
    if (world) release_held_packets(ctx);
    else discard_held_packets(ctx ? (Jvm *)ctx->jvm : 0);
    if (restore) restore_motion(ctx);
    ST(st_active, (unsigned char)0);
    reset_state();
    st_motion_saved = false;
    if (lock_after) {   // StasisInputLock.lockInput: rebuild() (right after this) keeps the 17/18 handlers listed
        ST(st_lock_ticks, LOCK_TICKS);
        st_relist_pending = true;
    }
}

extern "C" void stasis_on_shutdown(void *event) {
    StHook *e = (StHook *)event;
    Ctx *ctx = e ? e->ctx : 0;
    ST(st_shutting_down, true);   // read by hold_packet on the netty thread
    if (in_world(ctx)) {
        restore_keys(ctx);
        unsteer_position_packet(ctx);
        if (LD(st_active)) release_held_packets(ctx);   // Jade onDisable
    }
    Jvm *j = ctx ? (Jvm *)ctx->jvm : 0;
    if (j) discard_held_packets(j);
    st_keys_saved = false;
    ST(st_lock_ticks, 0);
    ST(st_active, (unsigned char)0);
    if (j && st_world_weak) T(j)->DeleteWeakGlobalRef(j->env, st_world_weak);
    st_world_weak = 0;
}

// slot 17: LoadWorldEvent check, VelocityEvent, TickStartEvent, PreUpdateEvent, MoveInputEvent
extern "C" void stasis_on_pre_update(void *event) {
    StHook *e = (StHook *)event;
    Ctx *ctx = e ? e->ctx : 0;
    if (!in_world(ctx)) return;
    Jvm *j = (Jvm *)ctx->jvm;
    auto t = T(j);
    resolve_classes(j);
    ST(st_in_world, (unsigned char)1);
    ST(st_self_id, t->GetIntField(j->env, (jobject)ctx->player, j->ids->Entity_entityId));

    // LoadWorldEvent: a different world object than last tick
    if (!st_world_weak || !t->IsSameObject(j->env, st_world_weak, (jobject)ctx->world)) {
        bool had = st_world_weak != 0;
        if (st_world_weak) t->DeleteWeakGlobalRef(j->env, st_world_weak);
        st_world_weak = t->NewWeakGlobalRef(j->env, (jobject)ctx->world);
        if (had) {
            discard_held_packets(j);   // Stasis.onLoadWorld
            if (LD(st_lock_ticks) > 0) end_input_lock();   // StasisInputLock.onLoadWorld
            st_snap_valid = false;
        }
    }

    // StasisInputLock.onMoveInput (module off, lock running)
    if (!LD(st_active)) {
        if (LD(st_lock_ticks) > 0) {
            clear_movement_keys(ctx, false);
            __atomic_fetch_sub(&st_lock_ticks, 1, __ATOMIC_SEQ_CST);
        }
        return;
    }

    // VelocityEvent: Jade sees it when the game thread handles the S12 (the scheduled task drained before this tick).
    // The handler sets the player's motion, so a motion different from the one the last tick ended with means it ran.
    if (LD(st_vel_req)) {
        double mx, my, mz;
        read_motion(ctx, &mx, &my, &mz);
        double vx = LD(st_vel_mx) / 8000.0, vy = LD(st_vel_my) / 8000.0, vz = LD(st_vel_mz) / 8000.0;
        bool changed = !st_snap_valid || mx != st_snap_mx || my != st_snap_my || mz != st_snap_mz;
        bool invisible = st_snap_valid && vx == st_snap_mx && vy == st_snap_my && vz == st_snap_mz;   // no motion change to see
        if (changed || invisible || ++st_vel_req_age > 20) {
            ST(st_vel_req, (unsigned char)0);
            st_vel_req_age = 0;
            ST(st_kb_pending, (unsigned char)1);
            st_kb_ticks = 0;
        }
    }

    // onTickStart
    if (stasis_hypixel_mode.value && LD(st_holding)) {
        if (t->GetBooleanField(j->env, (jobject)ctx->player, j->ids->Entity_isDead)) {
            discard_held_packets(j);
        } else if (held_count() <= 0) {
            discard_held_packets(j);
        } else {
            __atomic_fetch_add(&st_held_ticks, 1, __ATOMIC_SEQ_CST);
            if (hold_expired()) release_held_packets(ctx);
        }
    }

    // onPreUpdate (+ the PacketSendEvent decision for this tick's movement packet)
    if (!LD(st_resync) && !LD(st_kb_pending)) {
        freeze_player(ctx);
        if (LD(st_active)) steer_position_packet(ctx);
    }

    // onMoveInput
    if (LD(st_active)) clear_movement_keys(ctx, is_shift_placing(ctx));
}

// slot 18: PostUpdateEvent (+ keys and lastReportedPos go back)
extern "C" void stasis_on_post_update(void *event) {
    StHook *e = (StHook *)event;
    Ctx *ctx = e ? e->ctx : 0;
    if (!ctx) return;
    restore_keys(ctx);
    unsteer_position_packet(ctx);
    if (!LD(st_active)) {
        if (LD(st_lock_ticks) <= 0 && st_relist_pending) end_input_lock();
        return;
    }
    if (!in_world(ctx)) return;
    if (LD(st_resync)) {
        capture_frozen_position(ctx);
        ST(st_resync, (unsigned char)0);
    } else if (LD(st_kb_pending)) {
        if (++st_kb_ticks >= 2) {
            capture_frozen_position(ctx);
            ST(st_kb_pending, (unsigned char)0);
            st_kb_ticks = 0;
            freeze_player(ctx);
        }
    } else {
        freeze_player(ctx);
    }
    if (LD(st_active)) {
        read_motion(ctx, &st_snap_mx, &st_snap_my, &st_snap_mz);
        st_snap_valid = true;
    }
}

// slot 21: moveFlying(strafe, forward, friction) of the local player
extern "C" void stasis_on_move_flying(void *event) {
    StMove *e = (StMove *)event;
    if (!e || !LD(st_active)) return;
    e->strafe = 0.0f;
    e->forward = 0.0f;
}

// slot 14: rightClickMouse (flag 0) - onRightClick
extern "C" void stasis_on_right_click(void *event) {
    StHook *e = (StHook *)event;
    if (!e || e->flag != 0) return;   // flag 1 = clickMouse (left)
    Ctx *ctx = e->ctx;
    if (!ctx || !is_shift_placing(ctx)) return;
    Jvm *j = (Jvm *)ctx->jvm;
    int ticks = T(j)->GetIntField(j->env, (jobject)ctx->player, j->ids->Entity_ticksExisted);
    if (st_last_place_tick == ticks) {
        e->cancel = 1;
        return;
    }
    if (try_place_through_wall(ctx)) {
        st_last_place_tick = ticks;
        e->cancel = 1;
    }
}

// ---- inbound classification (netty thread; only cached classes / IDs) ----
static inline bool is_pc(Jvm *j, jobject p, int i) { return is_cls(j, p, st_cls[i].cls); }
static bool is_world_change(Jvm *j, jobject p) { return is_pc(j, p, PC_S01) || is_pc(j, p, PC_S07) || is_pc(j, p, PC_S40); }
static bool is_connection(Jvm *j, jobject p) { return is_cls(j, p, j->ids->S00PacketKeepAlive) || is_pc(j, p, PC_S48); }

static bool is_passthrough(Jvm *j, jobject p) {   // isPassthroughPacket
    JIds *ids = j->ids;
    if (is_pc(j, p, PC_S02) || is_pc(j, p, PC_S45)) return true;
    for (int i = PC_S21; i <= PC_S33; i++) if (is_pc(j, p, i)) return true;                 // world updates (+ S28)
    for (int i = PC_S0C; i <= PC_S0D; i++) if (is_pc(j, p, i)) return true;                 // entities / player status
    if (is_cls(j, p, ids->S14PacketEntity) || is_cls(j, p, ids->S18PacketEntityTeleport) ||
        is_cls(j, p, ids->S19PacketEntityStatus) || is_cls(j, p, ids->S06PacketUpdateHealth) ||
        is_cls(j, p, ids->S29PacketSoundEffect))
        return true;
    if (is_cls(j, p, ids->S12PacketEntityVelocity) &&                                       // isOtherEntityVelocity
        T(j)->GetIntField(j->env, p, ids->S12PacketEntityVelocity_entityID) != LD(st_self_id))
        return true;
    for (int i = PC_S3B; i <= PC_S47; i++) if (is_pc(j, p, i)) return true;                 // scoreboard / tab list
    return false;
}

static bool is_self_knockback(Jvm *j, jobject p) {   // isSelfKnockback
    if (!is_self_velocity(j, p)) return false;
    auto t = T(j);
    return t->GetIntField(j->env, p, j->ids->S12PacketEntityVelocity_motionX) != 0 ||
           t->GetIntField(j->env, p, j->ids->S12PacketEntityVelocity_motionY) != 0 ||
           t->GetIntField(j->env, p, j->ids->S12PacketEntityVelocity_motionZ) != 0;
}

static bool is_explosion_knockback(Jvm *j, jobject p) {   // isExplosionKnockback
    if (!is_cls(j, p, j->ids->S27PacketExplosion)) return false;
    auto t = T(j);
    double x = t->GetFloatField(j->env, p, j->ids->S27PacketExplosion_f);
    double y = t->GetFloatField(j->env, p, j->ids->S27PacketExplosion_g);
    double z = t->GetFloatField(j->env, p, j->ids->S27PacketExplosion_h);
    return x * x + y * y + z * z > EPSILON;
}

// Jade processInboundPacket from the receive handler: process now, ahead of what is held (bypass the pipeline queue)
static inline void process_now(StPkt *e) { if (e->verdict == 0) e->verdict = V_NOW; }

extern "C" void stasis_on_packet_received(void *event) {
    StPkt *e = (StPkt *)event;
    if (!e || !e->jvm || !e->pkt || !e->jvm->ids) return;
    Jvm *j = e->jvm;
    // only a packet's arrival is Jade's PacketReceiveEvent; re-asks for packets other modules queued are not
    if (e->time != 0 || (LD(st_in_max_valid) && !id_after(e->id, LD(st_in_max_id)))) return;
    ST(st_in_max_id, e->id);
    ST(st_in_max_valid, (unsigned char)1);

    if (!LD(st_active) || e->verdict == V_DROP) return;   // Jade: !event.isCanceled()
    jobject p = e->pkt;
    if (is_world_change(j, p)) {
        discard_held_packets(j);
        ST(st_in_world, (unsigned char)0);
        return;
    }
    if (!LD(st_in_world)) {
        discard_held_packets(j);
        return;
    }
    bool hypixel = stasis_hypixel_mode.value != 0;
    bool can_hold = hypixel && LD(st_classes_ready);
    if (is_cls(j, p, j->ids->S08PacketPlayerPosLook)) {
        if (can_hold && LD(st_holding) && hold_packet(j, p, false)) {
            e->verdict = V_DROP;
            return;
        }
        ST(st_resync, (unsigned char)1);   // resyncPosition = true (on arrival, as Jade; also if the hold queue is full)
        return;
    }
    if (can_hold) {
        if (!LD(st_holding)) {
            if (is_self_knockback(j, p) || is_explosion_knockback(j, p)) {
                if (hold_packet(j, p, true)) e->verdict = V_DROP;   // startHolding + holdPacket
            }
        } else if (!is_connection(j, p)) {
            if (is_passthrough(j, p)) process_now(e);
            else if (hold_packet(j, p, false)) e->verdict = V_DROP;
        } else {
            process_now(e);   // not cancelled by Jade: must not wait behind other modules' queue
        }
        return;
    }
    // onVelocity outside a release: (!hypixel) and ours -> knockbackPending once the game thread has applied it
    if (!hypixel && is_self_velocity(j, p)) {
        auto t = T(j);
        ST(st_vel_mx, t->GetIntField(j->env, p, j->ids->S12PacketEntityVelocity_motionX));
        ST(st_vel_my, t->GetIntField(j->env, p, j->ids->S12PacketEntityVelocity_motionY));
        ST(st_vel_mz, t->GetIntField(j->env, p, j->ids->S12PacketEntityVelocity_motionZ));
        ST(st_vel_req, (unsigned char)1);
    }
}

// onPacketSend: the packet class was chosen at 17 (steer_position_packet); here the frozen values go in
extern "C" void stasis_on_packet_sent(void *event) {
    StPkt *e = (StPkt *)event;
    if (!e || !e->jvm || !e->pkt || !e->jvm->ids || e->time != 0) return;
    Jvm *j = e->jvm;
    if (!LD(st_active) || !LD(st_in_world) || e->verdict == V_DROP) return;
    if (LD(st_resync) || LD(st_kb_pending)) return;
    JIds *ids = j->ids;
    if (!is_cls(j, e->pkt, ids->C03PacketPlayer)) return;
    auto t = T(j);
    spin(&st_pos_lock);
    double x = st_frozen_x, y = st_frozen_y, z = st_frozen_z;
    unsigned char g = st_frozen_on_ground;
    unspin(&st_pos_lock);
    // sendFrozenPosition; a riding C06 (y = -999, x/z = motion) is not a position and keeps its values
    if (t->GetBooleanField(j->env, e->pkt, ids->C03PacketPlayer_moving) &&
        t->GetDoubleField(j->env, e->pkt, ids->C03PacketPlayer_b) != -999.0) {
        t->SetDoubleField(j->env, e->pkt, ids->C03PacketPlayer_a, x);
        t->SetDoubleField(j->env, e->pkt, ids->C03PacketPlayer_b, y);
        t->SetDoubleField(j->env, e->pkt, ids->C03PacketPlayer_c, z);
    }
    t->SetBooleanField(j->env, e->pkt, ids->C03PacketPlayer_onGround, g);   // frozenOnGround
}


// ProgressBarSource: keep the packet-hold fraction, but use the same rounded surface, typeface,
// neutral text and accent treatment as Slinky's Notifications. This is a HUD pass, not GL quads.
struct StHudTick { int type, padding; Ctx *ctx; unsigned flags; float dt; };
struct StHudRender { long long type; Ctx *ctx; void *ui; float dt; };
struct StUi { void *nvg; double t; int w,h; float sw,sh,scale; };
struct StRect { float x,y,w,h; };
struct StColour { float r,g,b,a; };
FN(StColour, get_speed_pair, ());
FN(float, ease_curve, (float));
FN(void, set_draw_color, (void *, unsigned));
FN(void, nvg_Save, (void *)); FN(void, nvg_Restore, (void *));
FN(void, nvg_FontSize, (void *, float)); FN(void, nvg_GlobalAlpha, (void *,float));
FN(void, nvg_FillColor, (void *,StColour));
FN(void, nvg_BeginPath, (void *)); FN(void, nvg_RoundedRect, (void *,float,float,float,float,float)); FN(void,nvg_Fill,(void *));
FN(void,nvg_Translate,(void *,float,float)); FN(void,nvg_Scale,(void *,float,float));
FN(float, draw_text, (void *,StRect,int,int,const char *));
extern "C" const float font_size_14_in_notifications;

extern "C" void stasis_on_hud_tick(void *event) {
    auto e=(StHudTick *)event; if(!e)return;
    double now=time_now(); float dt=st_progress_at>0?(float)(now-st_progress_at):0;st_progress_at=now;
    if(dt<0)dt=0;if(dt>.1f)dt=.1f;
    bool world=e->ctx && e->ctx->world && e->ctx->player;
    bool active=world && stasis_module.enabled && stasis_progress_bar.value && stasis_hypixel_mode.value && LD(st_active) && LD(st_holding);
    if(!world || st_shutting_down){st_progress_alpha=0;st_progress_fraction=0;st_progress_seconds=0;}
    else {
        float target=active?1.0f:0.0f;
        float delta=dt/.2f;
        if(st_progress_alpha<target){st_progress_alpha+=delta;if(st_progress_alpha>target)st_progress_alpha=target;}
        else if(st_progress_alpha>target){st_progress_alpha-=delta;if(st_progress_alpha<target)st_progress_alpha=target;}
        if(active){
            int ticks=LD(st_held_ticks);
            float fraction=(float)ticks/(float)MAX_HOLD_TICKS;
            if(fraction<0)fraction=0;if(fraction>1)fraction=1;
            st_progress_seconds=fraction*14.0f;
            // Reset promptly for a new hold; ease only forward updates so the fill does not step at 20 Hz.
            if(fraction<st_progress_fraction || st_progress_alpha==0)st_progress_fraction=fraction;
            else st_progress_fraction+=(fraction-st_progress_fraction)*(dt/(dt+.06f));
        }
    }
    if(st_progress_alpha>0 || active){e->flags|=3;st_progress_drawn=true;}
    else if(st_progress_drawn){
        e->flags|=2;st_progress_drawn=false;
        if(!stasis_module.enabled)request_handler_relist((1ull<<9)|(1ull<<10));
    }
}
extern "C" void stasis_on_hud_render(void *event) {
    auto e=(StHudRender *)event;if(!e||!e->ui||st_progress_alpha<=0)return;
    auto ui=(StUi *)e->ui;void *n=ui->nvg;if(!n||ui->sw<=0||ui->sh<=0)return;
    float a=ease_curve(st_progress_alpha),width=176,height=30;
    float x=(ui->sw-width)*.5f,y=ui->sh*.5f+30;
    float reveal=.98f+.02f*a;
    nvg_Save(n);set_draw_color(ui,0);nvg_FontSize(n,font_size_14_in_notifications);
    nvg_Translate(n,x+width*.5f,y+height*.5f+(1-a)*4);
    nvg_Scale(n,reveal,reveal);nvg_Translate(n,-width*.5f,-height*.5f);
    nvg_GlobalAlpha(n,a);
    auto rounded=[&](StRect r,float radius,StColour colour){
        nvg_BeginPath(n);nvg_RoundedRect(n,r.x,r.y,r.w,r.h,radius);nvg_FillColor(n,colour);nvg_Fill(n);
    };
    // Slim layout: just the bar and the timer (no label).
    const bool aero=aero_hud_on();
    StColour accent=get_speed_pair();
    char text[32];
    float seconds=st_progress_seconds;
    log_fmt(text,sizeof text,"%.1fs / 14s",(double)seconds);
    StRect track={12,(height-6)*.5f,width-24-62,6};
    if(aero){
        AeroHudScope hs;
        aero_hud_font(n);
        aero_hud_panel(n,0,0,width,height,10);
        aero_hud_bar(n,track.x,track.y,track.w,track.h,st_progress_fraction,(float)time_now());
        { AeroTitleScope ink; draw_text(ui,{track.x+track.w+8,0,width-track.x-track.w-20,height},2,0,text); }
    } else {
        rounded({0,0,width,height},12,{.0784314f,.0784314f,.0784314f,1});
        nvg_FillColor(n,{.866667f,.866667f,.866667f,1});draw_text(ui,{track.x+track.w+8,0,width-track.x-track.w-20,height},2,0,text);
        rounded(track,3,{1,1,1,.09f});
        float fill=track.w*st_progress_fraction;
        // Clip the leading round cap rather than expanding very small progress into a visible blob.
        if(fill>0){
            rounded({track.x,track.y,fill,track.h},fill<6?fill*.5f:3,{accent.r,accent.g,accent.b,1});
        }
    }
    nvg_Restore(n);
}
