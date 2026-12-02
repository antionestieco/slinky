// Clutch Assist - 1:1 port of OpenJade's Clutch Assist.
// Source: JadeClient jade/client/module/player/ClutchAssist.java (+ ClutchAssist$1 = the Target struct below) and
// the helpers it calls: common/BlockUtils, PlaceUtils, BlockTypes (interactive blocks), PassableBlocks (placeable
// block filter), RotationUtils/RayTracer (traceBlockHit, traceBlockThroughUncollidable), RotationQuantizer +
// AngleUtils (GCD quantisation, look vector).
//
// Timing, Jade's order (one tick):
//   1. runTick, right before getMouseOver: RotationEvent -> onRotation picks YTbl from the eyes now, RotationHandler
//      makes it the tick's look (getMouseOver, clicks, move with MovementFix, C03 use it; the camera does not turn).
//   2. getMouseOver with that look; input block (clickMouse cancelled while clutching in the air, number keys
//      cancelled with Swap slot).
//   3. player update: move, then onUpdateWalkingPlayer: UpdateWalkingPlayerEvent -> ClutchAssist validates YTbl from
//      the eyes after the move, switches the slot (C09), places with onPlayerRightClick (C08) + swing (C0A); then the
//      C0B sprint/sneak changes and the C03 carrying YTbl.
// Here:
//   1. slinky_pre_tick_mouse_over (engine: hook_get_mouse_over, before runTick's vanilla getMouseOver, after the
//      scheduled tasks): on_rotation from Jade's lastSentRotation, then YTbl's exact angles go straight onto the
//      player (silent rotation on + movement fix, camera unchanged). Clutch claims the rotation priority above every
//      other module for the tick (CA_EXCLUSIVE_PRIORITY), so no other module turns the look until the next tick.
//      Slot 13 keeps the silent rotation on at the tick's end.
//   2. EV_ATTACK (slot 14) cancels clickMouse; slots 14/16 undo number-key slot changes (pin_hotbar_slot).
//   3. EV_PLAYER_UPDATE (slot 17) arms; the outbound-packet event (slot 23, 0x17) on the first C0B/C03 of the player
//      update runs update_walking_player: after the move, before any packet of onUpdateWalkingPlayer. It records
//      the look the C03 carries (lastSentRotation) and refuses to place if that look is not YTbl.
//
// Crash safety: every handler runs inside its own JNI local frame (PushLocalFrame/PopLocalFrame), no local ref
// survives a handler, every Java call is followed by an exception check, missing members disable the module (or the
// one feature) instead of calling with a 0 ID.
#include "slinky/newmod.h"

extern "C" NumSetting clutch_assist_randomisation;       // "Randomisation"      %     0..100  step 1, 0
extern "C" NumSetting clutch_assist_fov;                 // "FOV"                deg   1..180  step 1, 180
extern "C" NumSetting clutch_assist_max_rotation_speed;  // "Max Rotation Speed" deg   1..180  step 1, 180
extern "C" NumSetting clutch_assist_max_clutch_length;   // "Max clutch length"        1..50   step 1, 10
extern "C" NumSetting clutch_assist_minimum_fall;        // "Minimum Fall"       blocks 1..20  step 1, 4
extern "C" BoolSetting clutch_assist_ladder;             // "Ladder" (Use ladder)  false
extern "C" BoolSetting clutch_assist_swap_slot;          // "Swap slot"            true
extern "C" BoolSetting clutch_assist_holding_blocks;     // "Holding blocks"       true
extern "C" BoolSetting clutch_assist_damaged;            // "Damaged"              false
extern "C" BoolSetting clutch_assist_in_air;             // "In air"               true
extern "C" BoolSetting clutch_assist_holding_right_click;// "Holding right click"  false
extern "C" BoolSetting clutch_assist_not_holding_ladder; // "Not while holding ladder" false (ours)
extern "C" ModDesc clutch_assist_module;

struct CaRot { float yaw, pitch; };
FN(CaRot, get_entity_rotation, (Jvm *jvm, jobject object));          // jni_entity_rotation.cpp
FN(CaRot, get_silent_rotation_offset, ());                           // silent_rotation_and_chat_colors.cpp
FN(void, apply_silent_rotation, (CaRot rotation));
FN(bool, update_rotation_priority_peak, (unsigned v));
FN(bool, java_get_key_binding_key_code, (Jvm *jvm, jobject key_binding));   // physical key/button down (ClientUtils.xusXfhC)
FN(void, set_entity_rotation, (Jvm *jvm, jobject object, CaRot rotation));       // jni_entity_rotation.cpp
FN(void, set_entity_prev_rotation, (Jvm *jvm, jobject object, CaRot rotation));
FN(unsigned char, is_silent_rotation_active, ());                                // silent_rotation_and_chat_colors.cpp
FN(jobject, get_minecraft, (Jvm *jvm));                                          // classfile_hooks.cpp
FN(jobject, get_local_player, (Jvm *jvm, void *minecraft));
FN(jobject, get_world, (Jvm *jvm, void *minecraft));
FN(CaRot, get_silent_rotation, ());                                              // camera look while silent
FN(CaRot, slinky_view_rotation, (Jvm *jvm, jobject player));                     // free_look.cpp: true look (Free Look aware)
FN(bool, free_look_view_rotation, (CaRot *out));                                 // free_look.cpp: Free Look holds the camera
FN(void, apply_player_rotation, (Ctx *ctx, bool on, unsigned char moveFix, unsigned char useTarget, CaRot target));
FN(void, java_entity_player_sp_render_arm_pitch, (Jvm *jvm, jobject object, CaRot rotation));
FN(void, java_entity_player_sp_prev_render_arm_pitch, (Jvm *jvm, jobject object, CaRot rotation));
// Above every other rotation claim (Head Hitter 1000, Block In 500, Bridge Assist 300, KB/Void Displace 200, Aim
// Assist 100): Jade's RotationHandler takes Clutch Assist's angle over every other module. Claimed right after the
// engine's per-tick peak reset, it makes every other claim of the tick (and the frames up to the next tick) fail.
static const unsigned CA_EXCLUSIVE_PRIORITY = 0xffffffffu;

extern "C" {
double sin(double);
double atan2(double, double);
double sqrt(double);
double floor(double);
float fmodf(float, float);
}

// ------------------------------------------------------------------------------------------------------------
// Java helpers
// ------------------------------------------------------------------------------------------------------------
static const double DMAX = 1.7976931348623157e308;
static const int BLOCK_LADDER = 65;   // Blocks.ladder

// EnumFacing order D-U-N-S-W-E (getFront index); opposite = i ^ 1
enum { F_DOWN = 0, F_UP = 1, F_NORTH = 2, F_SOUTH = 3, F_WEST = 4, F_EAST = 5 };
static const int FX[6] = {0, 0, 0, 0, -1, 1};
static const int FY[6] = {-1, 1, 0, 0, 0, 0};
static const int FZ[6] = {0, 0, -1, 1, 0, 0};
static const int HORIZONTAL_FACINGS[4] = {F_NORTH, F_SOUTH, F_WEST, F_EAST};
static const double RUM[3] = {0.5, 0.35, 0.65};

// members the start-up table lacks
static unsigned char s_looked_up;
static jmethodID m_get_material, m_is_replaceable, m_right_click, m_sync_item, m_reach, m_get_front;
static jclass c_material, c_facing;
static jclass c_c0b;             // C0BPacketEntityAction (the first packet onUpdateWalkingPlayer may send)
static jfieldID f_air;
static jfieldID f_hotbar_keys;   // GameSettings.keyBindsHotbar
static jobject g_air;            // Material.air (global ref)
static jobject g_facing[6];      // EnumFacing values (global refs)
static unsigned char s_facings_ok;

// classes for the instanceof tests (BlockTypes.INTERACTIVE_BLOCK_TYPES, PassableBlocks, BlockLiquid)
static const ExtName INTERACTIVE_NAMES[] = {
    {"akh", "net/minecraft/block/BlockTrapDoor", "net/minecraft/block/BlockTrapDoor"},
    {"agh", "net/minecraft/block/BlockDoor", "net/minecraft/block/BlockDoor"},
    {"afc", "net/minecraft/block/BlockContainer", "net/minecraft/block/BlockContainer"},
    {"ahq", "net/minecraft/block/BlockJukebox", "net/minecraft/block/BlockJukebox"},
    {"agu", "net/minecraft/block/BlockFenceGate", "net/minecraft/block/BlockFenceGate"},
    {"afs", "net/minecraft/block/BlockChest", "net/minecraft/block/BlockChest"},
    {"agp", "net/minecraft/block/BlockEnderChest", "net/minecraft/block/BlockEnderChest"},
    {"agm", "net/minecraft/block/BlockEnchantmentTable", "net/minecraft/block/BlockEnchantmentTable"},
    {"afl", "net/minecraft/block/BlockBrewingStand", "net/minecraft/block/BlockBrewingStand"},
    {"afg", "net/minecraft/block/BlockBed", "net/minecraft/block/BlockBed"},
    {"agk", "net/minecraft/block/BlockDropper", "net/minecraft/block/BlockDropper"},
    {"agg", "net/minecraft/block/BlockDispenser", "net/minecraft/block/BlockDispenser"},
    {"ahn", "net/minecraft/block/BlockHopper", "net/minecraft/block/BlockHopper"},
    {"aez", "net/minecraft/block/BlockAnvil", "net/minecraft/block/BlockAnvil"},
    {"aii", "net/minecraft/block/BlockNote", "net/minecraft/block/BlockNote"},
    {"afy", "net/minecraft/block/BlockWorkbench", "net/minecraft/block/BlockWorkbench"},
};
static const ExtName EXCLUDED_NAMES[] = {   // PassableBlocks.tqC: an ItemBlock of these is not a clutch block
    {"ajp", "net/minecraft/block/BlockSnow", "net/minecraft/block/BlockSnow"},
    {"ako", "net/minecraft/block/BlockWeb", "net/minecraft/block/BlockWeb"},
    {"ajj", "net/minecraft/block/BlockSapling", "net/minecraft/block/BlockSapling"},
    {"aga", "net/minecraft/block/BlockDaylightDetector", "net/minecraft/block/BlockDaylightDetector"},
    {"aff", "net/minecraft/block/BlockBeacon", "net/minecraft/block/BlockBeacon"},
    {"afa", "net/minecraft/block/BlockBanner", "net/minecraft/block/BlockBanner"},
    {"ago", "net/minecraft/block/BlockEndPortalFrame", "net/minecraft/block/BlockEndPortalFrame"},
    {"agn", "net/minecraft/block/BlockEndPortal", "net/minecraft/block/BlockEndPortal"},
    {"ahu", "net/minecraft/block/BlockLever", "net/minecraft/block/BlockLever"},
    {"afn", "net/minecraft/block/BlockButton", "net/minecraft/block/BlockButton"},
    {"ajm", "net/minecraft/block/BlockSkull", "net/minecraft/block/BlockSkull"},
    {"ahv", "net/minecraft/block/BlockLiquid", "net/minecraft/block/BlockLiquid"},
    {"afo", "net/minecraft/block/BlockCactus", "net/minecraft/block/BlockCactus"},
    {"agi", "net/minecraft/block/BlockDoublePlant", "net/minecraft/block/BlockDoublePlant"},
    {"akn", "net/minecraft/block/BlockLilyPad", "net/minecraft/block/BlockLilyPad"},
    {"aks", "net/minecraft/block/BlockCarpet", "net/minecraft/block/BlockCarpet"},
    {"aki", "net/minecraft/block/BlockTripWire", "net/minecraft/block/BlockTripWire"},
    {"akj", "net/minecraft/block/BlockTripWireHook", "net/minecraft/block/BlockTripWireHook"},
    {"akc", "net/minecraft/block/BlockTallGrass", "net/minecraft/block/BlockTallGrass"},
    {"agw", "net/minecraft/block/BlockFlower", "net/minecraft/block/BlockFlower"},
    {"agx", "net/minecraft/block/BlockFlowerPot", "net/minecraft/block/BlockFlowerPot"},
    {"ajl", "net/minecraft/block/BlockSign", "net/minecraft/block/BlockSign"},
    {"ahr", "net/minecraft/block/BlockLadder", "net/minecraft/block/BlockLadder"},
    {"akf", "net/minecraft/block/BlockTorch", "net/minecraft/block/BlockTorch"},
    {"ajd", "net/minecraft/block/BlockRedstoneTorch", "net/minecraft/block/BlockRedstoneTorch"},
    {"aju", "net/minecraft/block/BlockStairs", "net/minecraft/block/BlockStairs"},
    {"ahh", "net/minecraft/block/BlockSlab", "net/minecraft/block/BlockSlab"},
    {"agt", "net/minecraft/block/BlockFence", "net/minecraft/block/BlockFence"},
    {"akd", "net/minecraft/block/BlockPane", "net/minecraft/block/BlockPane"},
    {"ajt", "net/minecraft/block/BlockStainedGlassPane", "net/minecraft/block/BlockStainedGlassPane"},
    {"ahf", "net/minecraft/block/BlockGravel", "net/minecraft/block/BlockGravel"},
    {"aft", "net/minecraft/block/BlockClay", "net/minecraft/block/BlockClay"},
    {"ajh", "net/minecraft/block/BlockSand", "net/minecraft/block/BlockSand"},
    {"ajq", "net/minecraft/block/BlockSoulSand", "net/minecraft/block/BlockSoulSand"},
    {"afe", "net/minecraft/block/BlockRailBase", "net/minecraft/block/BlockRailBase"},
};
enum { N_INTERACTIVE = sizeof INTERACTIVE_NAMES / sizeof INTERACTIVE_NAMES[0], N_EXCLUDED = sizeof EXCLUDED_NAMES / sizeof EXCLUDED_NAMES[0] };
static const ExtName LIQUID_NAME = {"ahv", "net/minecraft/block/BlockLiquid", "net/minecraft/block/BlockLiquid"};
static jclass c_interactive[N_INTERACTIVE], c_excluded[N_EXCLUDED], c_liquid;

// per block id classification (blocks are singletons): computed once per session
enum { BF_DONE = 1, BF_AIR = 2, BF_LIQUID = 4, BF_INTERACTIVE = 8, BF_EXCLUDED = 16 };
static unsigned char s_block_flags[4096];

struct J {
    Jvm *jvm;
    JNIEnv *env;
    const JNINativeInterface_ *t;
    JIds *ids;
    jobject mc, world, player, pos, eye_obj;
    double px, py, pz, mx, my, mz, ex, ey, ez;
    double bminx, bminy, bminz, bmaxx, bmaxy, bmaxz;
    unsigned char on_ground;
    float sens;
};

static inline bool exc(J &j) {
    if (j.t->ExceptionCheck(j.env)) {
        j.t->ExceptionClear(j.env);
        return true;
    }
    return false;
}
static inline void del(J &j, jobject o) {
    if (o) j.t->DeleteLocalRef(j.env, o);
}

static void lookup(J &j) {
    if (s_looked_up) return;
    s_looked_up = 1;   // one attempt per session: a missing member must not retry (and throw) every tick
    Jvm *jvm = j.jvm;
    JIds *ids = j.ids;
    jmethodID mid = 0;
    jfieldID fid = 0;
    jclass cls = 0;
    m_get_material = ext_method(jvm, &mid, ids->Block, {"t", "getMaterial", "func_149688_o"},
                                {"()Larm;", "()Lnet/minecraft/block/material/Material;", "()Lnet/minecraft/block/material/Material;"}, false);
    mid = 0;
    m_is_replaceable = ext_method(jvm, &mid, ids->Block, {"a", "isReplaceable", "func_176200_f"},
                                  {"(Ladm;Lcj;)Z", "(Lnet/minecraft/world/World;Lnet/minecraft/util/BlockPos;)Z",
                                   "(Lnet/minecraft/world/World;Lnet/minecraft/util/BlockPos;)Z"}, false);
    mid = 0;
    m_right_click = ext_method(jvm, &mid, ids->PlayerControllerMP, {"a", "onPlayerRightClick", "func_178890_a"},
                               {"(Lbew;Lbdb;Lzx;Lcj;Lcq;Laui;)Z",
                                "(Lnet/minecraft/client/entity/EntityPlayerSP;Lnet/minecraft/client/multiplayer/WorldClient;Lnet/minecraft/item/ItemStack;Lnet/minecraft/util/BlockPos;Lnet/minecraft/util/EnumFacing;Lnet/minecraft/util/Vec3;)Z",
                                "(Lnet/minecraft/client/entity/EntityPlayerSP;Lnet/minecraft/client/multiplayer/WorldClient;Lnet/minecraft/item/ItemStack;Lnet/minecraft/util/BlockPos;Lnet/minecraft/util/EnumFacing;Lnet/minecraft/util/Vec3;)Z"},
                               false);
    mid = 0;
    m_sync_item = ext_method(jvm, &mid, ids->PlayerControllerMP, {"n", "syncCurrentPlayItem", "func_78750_j"}, {"()V", "()V", "()V"}, false);
    mid = 0;
    m_reach = ext_method(jvm, &mid, ids->PlayerControllerMP, {"d", "getBlockReachDistance", "func_78757_d"}, {"()F", "()F", "()F"}, false);
    c_material = ext_class(jvm, &cls, {"arm", "net/minecraft/block/material/Material", "net/minecraft/block/material/Material"});
    f_air = ext_field(jvm, &fid, c_material, {"a", "air", "field_151579_a"},
                      {"Larm;", "Lnet/minecraft/block/material/Material;", "Lnet/minecraft/block/material/Material;"}, true);
    if (c_material && f_air) {
        jobject air = j.t->GetStaticObjectField(j.env, c_material, f_air);
        if (exc(j)) air = 0;
        if (air) {
            g_air = j.t->NewGlobalRef(j.env, air);
            del(j, air);
        }
    }
    cls = 0;
    c_facing = ext_class(jvm, &cls, {"cq", "net/minecraft/util/EnumFacing", "net/minecraft/util/EnumFacing"});
    mid = 0;
    m_get_front = ext_method(jvm, &mid, c_facing, {"a", "getFront", "func_82600_a"},
                             {"(I)Lcq;", "(I)Lnet/minecraft/util/EnumFacing;", "(I)Lnet/minecraft/util/EnumFacing;"}, true);
    if (c_facing && m_get_front) {
        int ok = 1;
        for (int i = 0; i < 6; i++) {
            jobject f = j.t->CallStaticObjectMethod(j.env, c_facing, m_get_front, i);
            if (exc(j)) f = 0;
            if (f) {
                g_facing[i] = j.t->NewGlobalRef(j.env, f);
                del(j, f);
            }
            if (!g_facing[i]) ok = 0;
        }
        s_facings_ok = (unsigned char)ok;
    }
    for (int i = 0; i < N_INTERACTIVE; i++) {
        cls = 0;
        c_interactive[i] = ext_class(jvm, &cls, INTERACTIVE_NAMES[i]);
    }
    for (int i = 0; i < N_EXCLUDED; i++) {
        cls = 0;
        c_excluded[i] = ext_class(jvm, &cls, EXCLUDED_NAMES[i]);
    }
    cls = 0;
    c_liquid = ext_class(jvm, &cls, LIQUID_NAME);
    cls = 0;
    c_c0b = ext_class(jvm, &cls, {"is", "net/minecraft/network/play/client/C0BPacketEntityAction", "net/minecraft/network/play/client/C0BPacketEntityAction"});
    fid = 0;
    f_hotbar_keys = ext_field(jvm, &fid, ids->GameSettings, {"aw", "keyBindsHotbar", "field_151456_ac"},
                              {"[Lavb;", "[Lnet/minecraft/client/settings/KeyBinding;", "[Lnet/minecraft/client/settings/KeyBinding;"}, false);
    exc(j);
}

// BlockTypes / PassableBlocks / BlockLiquid / Material.air flags of a block object
static unsigned char classify(J &j, jobject block, int id) {
    if (id >= 0 && id < 4096 && (s_block_flags[id] & BF_DONE)) return s_block_flags[id];
    unsigned char fl = BF_DONE;
    if (block) {
        jobject mat = j.t->CallObjectMethod(j.env, block, m_get_material);
        if (exc(j)) mat = 0;
        if (mat && g_air && j.t->IsSameObject(j.env, mat, g_air)) fl |= BF_AIR;
        del(j, mat);
        if (c_liquid && j.t->IsInstanceOf(j.env, block, c_liquid)) fl |= BF_LIQUID;
        for (int i = 0; i < N_INTERACTIVE; i++)
            if (c_interactive[i] && j.t->IsInstanceOf(j.env, block, c_interactive[i])) { fl |= BF_INTERACTIVE; break; }
        for (int i = 0; i < N_EXCLUDED; i++)
            if (c_excluded[i] && j.t->IsInstanceOf(j.env, block, c_excluded[i])) { fl |= BF_EXCLUDED; break; }
    }
    if (id >= 0 && id < 4096 && block) s_block_flags[id] = fl;
    return fl;
}

// ---- world queries, cached for the duration of one handler (the world does not change inside it) ----
struct CacheEntry { int x, y, z; unsigned gen; int id; unsigned char fl, repl, ok, padding; };
enum { CACHE_SIZE = 8192 };
static CacheEntry s_cache[CACHE_SIZE];
static unsigned s_gen;
struct BInfo { int id; unsigned char fl, repl, ok; };   // ok = 0: the lookup failed (treated as "no block info")

static BInfo query_uncached(J &j, int x, int y, int z) {
    BInfo r = {0, 0, 0, 0};
    JIds *ids = j.ids;
    j.t->SetIntField(j.env, j.pos, ids->BlockPos_a, x);
    j.t->SetIntField(j.env, j.pos, ids->BlockPos_c, y);
    j.t->SetIntField(j.env, j.pos, ids->BlockPos_d, z);
    jobject state = j.t->CallObjectMethod(j.env, j.world, (jmethodID)ids->World_getBlockState, j.pos);
    if (exc(j) || !state) return r;
    jobject block = j.t->CallObjectMethod(j.env, state, ids->_init__getBlock);
    del(j, state);
    if (exc(j) || !block) return r;
    int id = j.t->CallStaticIntMethod(j.env, ids->Block, ids->Block_getIdFromBlock, block);
    if (exc(j)) id = -1;
    r.fl = classify(j, block, id);
    if (r.fl & BF_AIR) {
        r.repl = 1;   // air is always replaceable (Material.air / BlockAir)
    } else {
        r.repl = j.t->CallBooleanMethod(j.env, block, m_is_replaceable, j.world, j.pos) ? 1 : 0;
        if (exc(j)) r.repl = 0;
    }
    del(j, block);
    r.id = id;
    r.ok = 1;
    return r;
}

static BInfo query(J &j, int x, int y, int z) {
    unsigned h = ((unsigned)x * 73856093u) ^ ((unsigned)y * 19349663u) ^ ((unsigned)z * 83492791u);
    for (int probe = 0; probe < 16; probe++) {
        CacheEntry &e = s_cache[(h + probe) & (CACHE_SIZE - 1)];
        if (e.gen == s_gen) {
            if (e.x == x && e.y == y && e.z == z) return BInfo{e.id, e.fl, e.repl, e.ok};
            continue;
        }
        BInfo r = query_uncached(j, x, y, z);
        e.x = x; e.y = y; e.z = z; e.gen = s_gen; e.id = r.id; e.fl = r.fl; e.repl = r.repl; e.ok = r.ok;
        return r;
    }
    return query_uncached(j, x, y, z);
}

// (BInfo.repl = BlockUtils.isReplaceableAt = raw Block.isReplaceable)
// ClutchAssist.isReplaceableAt: block != null && !(liquid) && (air || replaceable)
static bool replaceable_at(J &j, int x, int y, int z) {
    BInfo b = query(j, x, y, z);
    if (!b.ok || (b.fl & BF_LIQUID)) return false;
    return (b.fl & BF_AIR) || b.repl;
}
// ClutchAssist.isSolidSupportAt: !replaceable && !interactive && !liquid
static bool solid_support_at(J &j, int x, int y, int z) {
    BInfo b = query(j, x, y, z);
    if (!b.ok) return false;
    return !b.repl && !(b.fl & BF_INTERACTIVE) && !(b.fl & BF_LIQUID);
}
static bool liquid_at(J &j, int x, int y, int z) { return (query(j, x, y, z).fl & BF_LIQUID) != 0; }

// ---- MathHelper / AngleUtils ----
static inline int ifloor(double v) {
    int i = (int)v;
    return v < (double)i ? i - 1 : i;
}
static inline float wrap180(float v) {
    v = fmodf(v, 360.0f);
    if (v >= 180.0f) v -= 360.0f;
    if (v < -180.0f) v += 360.0f;
    return v;
}
static inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
static inline double dabs(double v) { return v < 0 ? -v : v; }
static inline float fabs_(float v) { return v < 0 ? -v : v; }
static inline float mh_table(int i) { return (float)sin((double)(i & 65535) * 3.141592653589793 * 2.0 / 65536.0); }
static inline float mh_sin(float f) { return mh_table((int)(f * 10430.378f)); }
static inline float mh_cos(float f) { return mh_table((int)(f * 10430.378f + 16384.0f)); }
static inline long long jround(double v) { return (long long)floor(v + 0.5); }

// Math.random()
static unsigned long long s_rng;
static double rnd01() {
    if (!s_rng) s_rng = __builtin_ia32_rdtsc() | 1;
    s_rng ^= s_rng >> 12;
    s_rng ^= s_rng << 25;
    s_rng ^= s_rng >> 27;
    return (double)((s_rng * 2685821657736338717ull) >> 11) * (1.0 / 9007199254740992.0);
}

// RotationUtils.NSsr -> RotationQuantizer.quantizeRotation
static void quantize(float yaw, float pitch, float cy, float cp, float sens, float *out) {
    float tfp = cy + (fmodf(fmodf(yaw - cy + 180.0f, 360.0f) + 360.0f, 360.0f) - 180.0f);
    float f = sens * 0.6f + 0.2f;
    double st = (double)(f * f * f) * 1.2;
    out[0] = cy + (float)((double)jround((double)(tfp - cy) / st) * st);
    out[1] = clampf(cp + (float)((double)jround((double)(pitch - cp) / st) * st), -90.0f, 90.0f);
}

// ---- player / controller state ----
static double clutch_reach(J &j) {   // Math.min(4.5, playerController.getBlockReachDistance())
    double r = 4.5;
    if (m_reach) {
        jobject pc = j.t->GetObjectField(j.env, j.mc, j.ids->Minecraft_playerController);
        if (pc) {
            float v = j.t->CallFloatMethod(j.env, pc, m_reach);
            if (!exc(j) && (double)v < r) r = (double)v;
            del(j, pc);
        }
    }
    return r;
}

struct Hit { int type; int bx, by, bz; int side; double hx, hy, hz; };

// RayTracer.traceBlocks(reach, yaw, pitch, false, false, last)
static bool trace(J &j, double reach, float yaw, float pitch, bool last, Hit *h) {
    JIds *ids = j.ids;
    float a = -yaw * 0.017453292f - 3.1415927f;
    float b = -pitch * 0.017453292f;
    float c = -mh_cos(b);
    double lx = (double)(mh_sin(a) * c), ly = (double)mh_sin(b), lz = (double)(mh_cos(a) * c);
    jobject to = j.t->NewObject(j.env, ids->Vec3, ids->Vec3__init_, j.ex + lx * reach, j.ey + ly * reach, j.ez + lz * reach);
    if (exc(j) || !to) return false;
    jobject mop = j.t->CallObjectMethod(j.env, j.world, ids->World_rayTraceBlocks, j.eye_obj, to, 0, 0, last ? 1 : 0);
    del(j, to);
    if (exc(j) || !mop) return false;
    jobject type = j.t->GetObjectField(j.env, mop, ids->MovingObjectPosition_typeOfHit);
    h->type = type ? j.t->CallIntMethod(j.env, type, ids->Enum_ordinal) : -1;
    del(j, type);
    if (exc(j)) h->type = -1;
    jobject bp = j.t->GetObjectField(j.env, mop, ids->MovingObjectPosition_blockPos);
    h->bx = j.t->GetIntField(j.env, bp, ids->BlockPos_a);
    h->by = j.t->GetIntField(j.env, bp, ids->BlockPos_c);
    h->bz = j.t->GetIntField(j.env, bp, ids->BlockPos_d);
    del(j, bp);
    jobject side = j.t->GetObjectField(j.env, mop, (jfieldID)ids->MovingObjectPosition_sideHit);
    h->side = side ? j.t->CallIntMethod(j.env, side, ids->Enum_ordinal) : -1;
    del(j, side);
    if (exc(j)) h->side = -1;
    jobject hv = j.t->GetObjectField(j.env, mop, ids->MovingObjectPosition_hitVec);
    h->hx = j.t->GetDoubleField(j.env, hv, ids->Vec3_xCoord);
    h->hy = j.t->GetDoubleField(j.env, hv, ids->Vec3_yCoord);
    h->hz = j.t->GetDoubleField(j.env, hv, ids->Vec3_zCoord);
    del(j, hv);
    del(j, mop);
    return true;
}
// RotationUtils.traceBlockHit: typeOfHit == BLOCK or nothing
static bool trace_block_hit(J &j, double reach, float yaw, float pitch, Hit *h) {
    return trace(j, reach, yaw, pitch, false, h) && h->type == 1;
}
static inline bool hits(const Hit &h, int x, int y, int z, int face) { return h.bx == x && h.by == y && h.bz == z && h.side == face; }

// ---- hotbar ----
enum { SK_NONE = 0, SK_PASSABLE = 1, SK_LADDER = 2, SK_OTHER_BLOCK = 3 };
struct Hotbar { int kind[9]; int size[9]; int current; bool ok; };

static jobject inventory(J &j) { return j.t->GetObjectField(j.env, j.player, j.ids->EntityPlayer_inventory); }

static void read_hotbar(J &j, Hotbar *hb) {
    JIds *ids = j.ids;
    hb->ok = false;
    hb->current = -1;
    for (int i = 0; i < 9; i++) { hb->kind[i] = SK_NONE; hb->size[i] = 0; }
    jobject inv = inventory(j);
    if (!inv) return;
    hb->current = j.t->GetIntField(j.env, inv, ids->InventoryPlayer_currentItem);
    jobject arr = j.t->GetObjectField(j.env, inv, ids->InventoryPlayer_mainInventory);
    del(j, inv);
    if (!arr) return;
    int len = j.t->GetArrayLength(j.env, (jarray)arr);
    for (int i = 0; i < 9 && i < len; i++) {
        jobject st = j.t->GetObjectArrayElement(j.env, (jobjectArray)arr, i);
        if (exc(j) || !st) continue;
        jobject item = j.t->CallObjectMethod(j.env, st, ids->ItemStack_getItem);
        if (exc(j)) item = 0;
        // Block.getBlockFromItem = item instanceof ItemBlock ? ((ItemBlock)item).getBlock() : null
        jobject block = item ? j.t->CallStaticObjectMethod(j.env, ids->Block, ids->Block_getBlockFromItem, item) : 0;
        if (exc(j)) block = 0;
        if (block) {
            int id = j.t->CallStaticIntMethod(j.env, ids->Block, ids->Block_getIdFromBlock, block);
            if (exc(j)) id = -1;
            unsigned char fl = classify(j, block, id);
            if (id == BLOCK_LADDER) hb->kind[i] = SK_LADDER;
            else if (!(fl & (BF_INTERACTIVE | BF_EXCLUDED))) hb->kind[i] = SK_PASSABLE;   // PassableBlocks.isPassable
            else hb->kind[i] = SK_OTHER_BLOCK;
            hb->size[i] = j.t->GetIntField(j.env, st, ids->ItemStack_stackSize);
        }
        del(j, block);
        del(j, item);
        del(j, st);
    }
    del(j, arr);
    hb->ok = true;
}
static int held_kind(const Hotbar &hb) { return hb.current >= 0 && hb.current <= 8 ? hb.kind[hb.current] : SK_NONE; }
// ClutchAssist.isPlaceableBlockStack: ItemBlock and (ladder || passable)
static bool held_placeable(const Hotbar &hb) {
    int k = held_kind(hb);
    return k == SK_PASSABLE || k == SK_LADDER;
}
static int count_placeable(const Hotbar &hb) {
    int n = 0;
    for (int i = 0; i < 9; i++)
        if (hb.kind[i] == SK_PASSABLE) n += hb.size[i];
    return n;
}
static int find_slot(const Hotbar &hb, int kind) {   // findBlockSlot / findLadderSlot: biggest stack, first wins
    int best = -1, size = -1;
    for (int i = 0; i < 9; i++)
        if (hb.kind[i] == kind && hb.size[i] > size) { size = hb.size[i]; best = i; }
    return best;
}

static void sync_item(J &j) {
    if (!m_sync_item) return;
    jobject pc = j.t->GetObjectField(j.env, j.mc, j.ids->Minecraft_playerController);
    if (pc) {
        j.t->CallVoidMethod(j.env, pc, m_sync_item);
        exc(j);
        del(j, pc);
    }
}
// ClutchAssist.setHotbarSlot
static void set_hotbar_slot(J &j, Hotbar *hb, int slot) {
    if (slot < 0 || slot > 8 || hb->current == slot) return;
    jobject inv = inventory(j);
    if (!inv) return;
    j.t->SetIntField(j.env, inv, j.ids->InventoryPlayer_currentItem, slot);
    del(j, inv);
    hb->current = slot;
    sync_item(j);
}

// ------------------------------------------------------------------------------------------------------------
// module state (ClutchAssist fields)
// ------------------------------------------------------------------------------------------------------------
struct Target {   // ClutchAssist$1
    int bx, by, bz;        // vj4: the block clicked on
    int face;              // enumFacing: the clicked face
    double hx, hy, hz;     // vec3: hit vector
    float yaw, pitch;      // usiU / targetPitch
    bool aimed;            // stillAimedAt
    bool ladder;           // ladderClutch
};
static Target s_y;                     // YTbl
static bool s_y_set;
static bool s_wt9;                     // Wt9: rotating this tick
static int s_tomir;                    // TOmir: blocks placed during this fall
static int s_xmrx;                     // XmrX: item-use cooldown
static unsigned s_akbwsn;              // akbwsn: tick of the last cooldown update
static unsigned char s_akbwsn_set;
static bool s_damaged_in_air, s_was_in_air;
static bool s_block_pos_set;           // blockPos: last placed block
static int s_bpx, s_bpy, s_bpz;
static int s_previous_hotbar_slot = -1;
static int s_remembered_block_slot = -1;
static unsigned char s_rotating;       // YTbl's look is on the player this tick (slot 13 keeps the silent rotation on)
static unsigned s_tick;                // one per game tick (ticksExisted stand-in)
static CaRot s_last_sent;              // RotationUtils.lastSentRotation: the look the last C03 carried
static bool s_last_sent_ok;
static unsigned char s_walk_pending;   // player update running, its onUpdateWalkingPlayer point not reached yet
static int s_expected_slot = -1;       // slot the hotbar is pinned to while s_input_active (Jade: SetCurrentItemEvent cancel)
// Jade's isActivelyClutching() (Wt9 || YTbl != null) as the game's input code sees it: input runs after onRotation
// (both in runTick, onRotation first), so it is set right after on_rotation
static bool s_input_active;
// "Not while holding ladder": the held ladder is one this module equipped (Use ladder), not one the player took out
static bool s_self_ladder;

static void reset_state() {
    s_previous_hotbar_slot = -1;
    s_remembered_block_slot = -1;
    s_tomir = 0;
    s_damaged_in_air = false;
    s_was_in_air = false;
    s_block_pos_set = false;
    s_y_set = false;
    s_wt9 = false;
    s_xmrx = 0;
    s_akbwsn_set = 0;
    s_rotating = 0;
    s_walk_pending = 0;
    s_expected_slot = -1;
    s_input_active = false;
    s_last_sent_ok = false;
    s_self_ladder = false;
}

// ------------------------------------------------------------------------------------------------------------
// handler frame
// ------------------------------------------------------------------------------------------------------------
static bool begin(J &j, Ctx *ctx) {
    if (!ctx || !ctx->jvm || !ctx->player || !ctx->world || !ctx->minecraft) return false;   // ClientUtils.isInWorld
    j.jvm = (Jvm *)ctx->jvm;
    if (!j.jvm->ids || !j.jvm->env) return false;
    j.env = j.jvm->env;
    j.t = slinky_jni(j.env);
    j.ids = j.jvm->ids;
    if (!j.t || j.ids->variant == 0) return false;   // 1.8 world API (BlockPos / IBlockState) only
    if (j.t->PushLocalFrame(j.env, 64) < 0) {
        exc(j);
        return false;
    }
    lookup(j);
    JIds *ids = j.ids;
    if (!m_get_material || !m_is_replaceable || !g_air || !ids->World_getBlockState || !ids->_init__getBlock || !ids->Block_getIdFromBlock ||
        !ids->Block_getBlockFromItem || !ids->World_rayTraceBlocks || !ids->Vec3__init_ || !ids->BlockPos__init_ ||
        !ids->EntityLivingBase_getPosition || !ids->MovingObjectPosition_sideHit || !ids->MovingObjectPosition_blockPos) {
        j.t->PopLocalFrame(j.env, 0);
        return false;
    }
    j.mc = (jobject)ctx->minecraft;
    j.world = (jobject)ctx->world;
    j.player = (jobject)ctx->player;
    j.pos = j.t->NewObject(j.env, ids->BlockPos, ids->BlockPos__init_, 0, 0, 0);   // mutable query position
    if (exc(j) || !j.pos) {
        j.t->PopLocalFrame(j.env, 0);
        return false;
    }
    j.px = j.t->GetDoubleField(j.env, j.player, ids->Entity_posX);
    j.py = j.t->GetDoubleField(j.env, j.player, ids->Entity_posY);
    j.pz = j.t->GetDoubleField(j.env, j.player, ids->Entity_posZ);
    j.mx = j.t->GetDoubleField(j.env, j.player, ids->Entity_motionX);
    j.my = j.t->GetDoubleField(j.env, j.player, ids->Entity_motionY);
    j.mz = j.t->GetDoubleField(j.env, j.player, ids->Entity_motionZ);
    j.on_ground = j.t->GetBooleanField(j.env, j.player, ids->Entity_onGround) ? 1 : 0;
    jobject bb = j.t->GetObjectField(j.env, j.player, ids->Entity_boundingBox);
    if (!bb) {
        j.t->PopLocalFrame(j.env, 0);
        return false;
    }
    j.bminx = j.t->GetDoubleField(j.env, bb, ids->AxisAlignedBB_minX);
    j.bminy = j.t->GetDoubleField(j.env, bb, ids->AxisAlignedBB_minY);
    j.bminz = j.t->GetDoubleField(j.env, bb, ids->AxisAlignedBB_minZ);
    j.bmaxx = j.t->GetDoubleField(j.env, bb, ids->AxisAlignedBB_maxX);
    j.bmaxy = j.t->GetDoubleField(j.env, bb, ids->AxisAlignedBB_maxY);
    j.bmaxz = j.t->GetDoubleField(j.env, bb, ids->AxisAlignedBB_maxZ);
    del(j, bb);
    // getPositionEyes(1.0F)
    jobject eye = j.t->CallObjectMethod(j.env, j.player, ids->EntityLivingBase_getPosition, 1.0);
    if (exc(j) || !eye) {
        j.t->PopLocalFrame(j.env, 0);
        return false;
    }
    j.ex = j.t->GetDoubleField(j.env, eye, ids->Vec3_xCoord);
    j.ey = j.t->GetDoubleField(j.env, eye, ids->Vec3_yCoord);
    j.ez = j.t->GetDoubleField(j.env, eye, ids->Vec3_zCoord);
    j.eye_obj = eye;   // not modified by World.rayTraceBlocks: shared start vector for this handler
    jobject gs = j.t->GetObjectField(j.env, j.mc, ids->Minecraft_gameSettings);
    j.sens = j.t->GetFloatField(j.env, gs, ids->GameSettings_mouseSensitivity);
    del(j, gs);
    if (++s_gen == 0) ++s_gen;   // invalidate the world-query cache
    return true;
}
static void end(J &j) {
    exc(j);
    j.t->PopLocalFrame(j.env, 0);
}

// ------------------------------------------------------------------------------------------------------------
// ClutchAssist logic
// ------------------------------------------------------------------------------------------------------------
// isItemUseBlocked + updateItemUseCooldown (isBlocking() implies isUsingItem() in 1.8.9)
static bool item_use_blocked(J &j) {
    bool using_item = j.t->CallBooleanMethod(j.env, j.player, j.ids->EntityPlayer_isUsingItem) != 0;
    if (exc(j)) using_item = false;
    // Jade keys the step on mc.thePlayer.ticksExisted (it increments inside the player update, between onRotation
    // and onUpdateWalkingPlayer); s_tick (incremented at the same point, slot 17) only if the field is missing
    unsigned tick = s_tick;
    if (j.ids->Entity_ticksExisted) tick = (unsigned)j.t->GetIntField(j.env, j.player, j.ids->Entity_ticksExisted);
    if (!s_akbwsn_set || s_akbwsn != tick) {
        s_akbwsn = tick;
        s_akbwsn_set = 1;
        if (using_item) s_xmrx = 3;
        else if (s_xmrx > 0) s_xmrx--;
    }
    return using_item || s_xmrx > 0;
}

// KINXj: at or above the feet, or inside the player's box
static bool kinxj(J &j, int x, int y, int z) {
    if (y >= ifloor(j.bminy)) return true;
    return j.bmaxx > (double)x && j.bminx < (double)x + 1.0 && j.bmaxy > (double)y && j.bminy < (double)y + 1.0 && j.bmaxz > (double)z &&
           j.bminz < (double)z + 1.0;
}

static int predict_ticks_until_height(J &j, double h) {
    double y = j.py, m = j.my;
    for (int t = 1; t <= 12; t++) {
        y += m;
        m = (m - 0.08) * 0.98;
        if (y <= h + 0.05) return t;
    }
    return -1;
}

// CTNt: will the player pass over this spot when reaching its top?
static bool ctnt(J &j, int x, int y, int z) {
    int t = predict_ticks_until_height(j, (double)y + 1.0);
    if (t < 0) return false;
    double ax = j.px + j.mx * t, az = j.pz + j.mz * t;
    return dabs(ax - ((double)x + 0.5)) <= 1.45 && dabs(az - ((double)z + 0.5)) <= 1.45;
}

static bool landing_block_solid(J &j, int x, int y, int z) {
    if (s_block_pos_set && s_bpx == x && s_bpy == y && s_bpz == z) return true;
    BInfo b = query(j, x, y, z);
    return b.ok && !(b.fl & BF_AIR) && !(b.fl & BF_LIQUID) && !b.repl;
}

// Cdqi: lands on something within 8 ticks anyway
static bool lands_soon(J &j) {
    double y = j.py, m = j.my;
    for (int t = 1; t <= 8; t++) {
        double ax = j.px + j.mx * t, az = j.pz + j.mz * t;
        y += m;
        m = (m - 0.08) * 0.98;
        if (landing_block_solid(j, ifloor(ax), ifloor(y) - 1, ifloor(az))) return true;
    }
    return false;
}

static int fall_distance_to_ground(J &j) {
    int x = ifloor(j.px), z = ifloor(j.pz), y0 = ifloor(j.py) - 1;
    for (int y = y0; y >= 0; y--) {
        BInfo b = query(j, x, y, z);
        if (b.ok && !(b.fl & BF_AIR) && !(b.fl & BF_LIQUID)) return y0 - y;
    }
    return -1;
}

static bool can_start_clutch(J &j, const Hotbar &hb) {
    if (item_use_blocked(j)) return false;
    if (clutch_assist_in_air.value && j.on_ground) return false;
    if (clutch_assist_holding_right_click.value) {
        bool down = j.t->CallStaticBooleanMethod(j.env, j.ids->Mouse, j.ids->Mouse_isButtonDown, 1) != 0;
        if (exc(j) || !down) return false;
    }
    if (clutch_assist_damaged.value && !s_damaged_in_air) return false;
    if (clutch_assist_not_holding_ladder.value && held_kind(hb) == SK_LADDER && !s_self_ladder) {
        // the player holds a ladder (placing ladders themselves): no clutch, and a running one stops without
        // switching back to the slot it started from
        s_previous_hotbar_slot = -1;
        s_remembered_block_slot = -1;
        return false;
    }
    if (!clutch_assist_swap_slot.value && clutch_assist_holding_blocks.value && !held_placeable(hb)) return false;
    if (s_tomir >= (int)clutch_assist_max_clutch_length.value) return false;
    if (!(count_placeable(hb) > 0 || (clutch_assist_ladder.value && find_slot(hb, SK_LADDER) != -1))) return false;
    if (j.my >= 0.0) return false;
    if (lands_soon(j)) return false;
    int fall = fall_distance_to_ground(j);
    int min = (int)clutch_assist_minimum_fall.value;
    return fall == -1 || fall >= min;
}

static void point_on_face(int bx, int by, int bz, int face, double d, double d2, double *p) {
    double x = (double)bx + 0.5 + (double)FX[face] * 0.5;
    double y = (double)by + 0.5 + (double)FY[face] * 0.5;
    double z = (double)bz + 0.5 + (double)FZ[face] * 0.5;
    switch (face) {
    case F_UP:
    case F_DOWN:
        x = (double)bx + d;
        z = (double)bz + d2;
        break;
    case F_EAST:
    case F_WEST:
        y = (double)by + d;
        z = (double)bz + d2;
        break;
    default:   // NORTH / SOUTH
        x = (double)bx + d;
        y = (double)by + d2;
        break;
    }
    p[0] = x;
    p[1] = y;
    p[2] = z;
}

// computeAnglesToPoint
static bool angles_to_point(J &j, const double *p, float cy, float cp, double reach, float *out) {
    double dx = p[0] - j.ex, dy = p[1] - j.ey, dz = p[2] - j.ez;
    if (dx * dx + dy * dy + dz * dz > reach * reach) return false;
    double h2 = dx * dx + dz * dz;
    const double deg = (double)(float)(180.0 / 3.141592653589793);
    float yaw = h2 < 1.0e-8 ? cy : cy + wrap180((float)(atan2(dz, dx) * deg) - 90.0f - cy);
    float pitch = clampf((float)(-(atan2(dy, sqrt(h2)) * deg)), -90.0f, 90.0f);
    quantize(yaw, pitch, cy, cp, j.sens, out);
    return true;
}

// RHBJsc: best block face to clutch on
static bool find_block_target(J &j, float cy, float cp, Target *out) {
    double m4x = j.mx * 4.0, m4z = j.mz * 4.0;
    double px4 = j.px + m4x, py4 = j.py + j.my * 4.0, pz4 = j.pz + m4z;
    int x0 = ifloor(j.bminx < j.bminx + m4x ? j.bminx : j.bminx + m4x) - 2;
    int x1 = ifloor(j.bmaxx > j.bmaxx + m4x ? j.bmaxx : j.bmaxx + m4x) + 2;
    int z0 = ifloor(j.bminz < j.bminz + m4z ? j.bminz : j.bminz + m4z) - 2;
    int z1 = ifloor(j.bmaxz > j.bmaxz + m4z ? j.bmaxz : j.bmaxz + m4z) + 2;
    int ytop = ifloor(j.py);
    int ybot = ifloor(j.py < py4 ? j.py : py4) - 5;
    if (ybot < 0) ybot = 0;
    float rnd = (float)(clutch_assist_randomisation.value / 100.0 * 5.0);
    float fov = (float)clutch_assist_fov.value;
    double reach = clutch_reach(j);
    bool have = false, best_ctnt = false;
    double best = DMAX;
    Target t = {};
    for (int y = ytop; y >= ybot; y--) {
        for (int x = x0; x <= x1; x++) {
            for (int z = z0; z <= z1; z++) {
                if (kinxj(j, x, y, z)) continue;            // pure test first (same result as Jade's order)
                if (!replaceable_at(j, x, y, z)) continue;
                bool c = ctnt(j, x, y, z);
                for (int f = 0; f < 6; f++) {
                    int nx = x + FX[f], ny = y + FY[f], nz = z + FZ[f];
                    if (!solid_support_at(j, nx, ny, nz) || liquid_at(j, nx, ny, nz) || !(ny < ytop + 2)) continue;
                    int face = f ^ 1;
                    if (face == F_DOWN) continue;
                    if (!(face == F_UP || y == ny)) continue;   // isSidePlacementValid
                    if (!(face == F_UP || replaceable_at(j, nx, ny + 1, nz))) continue;
                    for (int a = 0; a < 3; a++) {
                        for (int b = 0; b < 3; b++) {
                            double p[3];
                            point_on_face(nx, ny, nz, face, RUM[a], RUM[b], p);
                            float ang[2];
                            if (!angles_to_point(j, p, cy, cp, reach, ang)) continue;
                            float dyaw = wrap180(ang[0] - cy);
                            float dpitch = ang[1] - cp;
                            if (sqrt((double)(dyaw * dyaw + dpitch * dpitch)) > (double)fov) continue;
                            double sx = (double)x + 0.5 - px4, sy = (double)y + 0.5 - py4, sz = (double)z + 0.5 - pz4;
                            double score = sqrt(sx * sx + sz * sz) * 5.0 + dabs(sy) * 1.5 + (double)fabs_(dyaw) * 0.03 + (double)fabs_(dpitch) * 0.03;
                            if (!c) score += 30.0;
                            // Jade traces before scoring; the trace only accepts or rejects, so only a candidate
                            // that would become the new best needs it (identical result, far fewer traces)
                            if (!((c && !best_ctnt) || (c == best_ctnt && score < best))) continue;
                            Hit h;
                            if (!trace_block_hit(j, reach, ang[0], ang[1], &h) || !hits(h, nx, ny, nz, face)) continue;
                            best_ctnt = c;
                            best = score;
                            t = Target{nx, ny, nz, face, p[0], p[1], p[2], ang[0], ang[1], true, false};
                            have = true;
                        }
                    }
                }
            }
        }
    }
    if (have && rnd > 0.0f) {
        float ry = t.yaw + (float)(rnd01() * 2.0 - 1.0) * rnd;
        float rp = clampf(t.pitch + (float)(rnd01() * 2.0 - 1.0) * rnd, -90.0f, 90.0f);
        Hit h;
        if (trace_block_hit(j, reach, ry, rp, &h) && hits(h, t.bx, t.by, t.bz, t.face))
            t = Target{t.bx, t.by, t.bz, t.face, h.hx, h.hy, h.hz, ry, rp, true, t.ladder};
    }
    if (have) *out = t;
    return have;
}

// hS87: a wall face along the predicted fall to put a ladder on
static bool find_ladder_target(J &j, const Hotbar &hb, float cy, float cp, Target *out) {
    if (find_slot(hb, SK_LADDER) == -1) return false;
    bool have = false;
    double best = DMAX;
    double y = j.py, m = j.my;
    double reach = clutch_reach(j);
    int eye_block = ifloor(j.ey);   // floor(posY + getEyeHeight())
    Target t = {};
    for (int k = 1; k <= 12; k++) {
        double ax = j.px + j.mx * k, az = j.pz + j.mz * k;
        y += m;
        m = (m - 0.08) * 0.98;
        int sx = ifloor(ax), sy = ifloor(y + 0.2), sz = ifloor(az);
        if (!(sy < eye_block) || !replaceable_at(j, sx, sy, sz)) continue;   // pure test first (same result)
        for (int i = 0; i < 4; i++) {
            int face = HORIZONTAL_FACINGS[i];
            int op = face ^ 1;
            int wx = sx + FX[op], wy = sy + FY[op], wz = sz + FZ[op];
            if (!solid_support_at(j, wx, wy, wz)) continue;
            for (int a = 0; a < 3; a++) {
                for (int b = 0; b < 3; b++) {
                    double p[3];
                    point_on_face(wx, wy, wz, face, RUM[a], RUM[b], p);
                    float ang[2];
                    if (!angles_to_point(j, p, cy, cp, reach, ang)) continue;
                    double dx = (double)sx + 0.5 - ax, dz = (double)sz + 0.5 - az;
                    double score = (double)k * 2.0 + sqrt(dx * dx + dz * dz) + (double)fabs_(wrap180(ang[0] - cy)) * 0.03;
                    if (!(score < best)) continue;           // trace only a candidate that would win (same result)
                    Hit h;
                    if (!trace_block_hit(j, reach, ang[0], ang[1], &h) || !hits(h, wx, wy, wz, face)) continue;
                    best = score;
                    t = Target{wx, wy, wz, face, p[0], p[1], p[2], ang[0], ang[1], true, true};
                    have = true;
                }
            }
        }
    }
    if (have) *out = t;
    return have;
}

// limitRotationStep
static Target limit_rotation_step(J &j, const Target &t, float cy, float cp) {
    float dyaw = wrap180(t.yaw - cy);
    float dpitch = t.pitch - cp;
    float dist = (float)sqrt((double)(dyaw * dyaw + dpitch * dpitch));
    float max = (float)clutch_assist_max_rotation_speed.value;
    if (!(dist <= max) && !(dist < 0.001f)) {
        float k = max / dist;
        float ny = cy + dyaw * k;
        float np = clampf(cp + dpitch * k, -90.0f, 90.0f);
        Hit h;
        bool aimed = trace_block_hit(j, clutch_reach(j), ny, np, &h) && hits(h, t.bx, t.by, t.bz, t.face);
        Target r = t;
        if (aimed) { r.hx = h.hx; r.hy = h.hy; r.hz = h.hz; }
        r.yaw = ny;
        r.pitch = np;
        r.aimed = aimed;
        return r;
    }
    return t;
}

// TaAt: attack key physically down or the controller is mining
static bool mining(J &j) {
    JIds *ids = j.ids;
    jobject pc = j.t->GetObjectField(j.env, j.mc, ids->Minecraft_playerController);
    if (!pc) return false;
    bool r = false;
    jobject gs = j.t->GetObjectField(j.env, j.mc, ids->Minecraft_gameSettings);
    jobject keys = gs ? j.t->GetObjectField(j.env, gs, ids->GameSettings_keyBindings) : 0;
    jobject attack = keys ? j.t->GetObjectArrayElement(j.env, (jobjectArray)keys, 0) : 0;   // keyBindAttack
    if (exc(j)) attack = 0;
    if (attack && java_get_key_binding_key_code(j.jvm, attack)) r = true;
    exc(j);
    if (!r && j.t->GetBooleanField(j.env, pc, ids->PlayerControllerMP_isHittingBlock)) r = true;
    if (!r && j.t->GetFloatField(j.env, pc, ids->PlayerControllerMP_curBlockDamageMP) > 0.0f) r = true;
    del(j, attack);
    del(j, keys);
    del(j, gs);
    del(j, pc);
    return r;
}

// stopMining
static void stop_mining(J &j) {
    JIds *ids = j.ids;
    jobject gs = j.t->GetObjectField(j.env, j.mc, ids->Minecraft_gameSettings);
    jobject keys = gs ? j.t->GetObjectField(j.env, gs, ids->GameSettings_keyBindings) : 0;
    jobject attack = keys ? j.t->GetObjectArrayElement(j.env, (jobjectArray)keys, 0) : 0;
    if (exc(j)) attack = 0;
    if (attack) j.t->SetBooleanField(j.env, attack, ids->KeyBinding_pressed, 0);   // KeyBinding.setKeyBindState(attack, false)
    del(j, attack);
    del(j, keys);
    del(j, gs);
    jobject pc = j.t->GetObjectField(j.env, j.mc, ids->Minecraft_playerController);
    if (pc) {
        j.t->SetBooleanField(j.env, pc, ids->PlayerControllerMP_isHittingBlock, 0);
        j.t->SetFloatField(j.env, pc, ids->PlayerControllerMP_curBlockDamageMP, 0.0f);
        j.t->SetIntField(j.env, pc, ids->PlayerControllerMP_blockHitDelay, 0);
        del(j, pc);
    }
}

static void set_right_click_delay(J &j, int v) { j.t->SetIntField(j.env, j.mc, j.ids->Minecraft_rightClickDelayTimer, v); }

// placeBlockAt: playerController.onPlayerRightClick(player, world, heldItem, pos, facing, hitVec), swing on success
static bool place_block_at(J &j, const Hotbar &hb, int bx, int by, int bz, int face, double hx, double hy, double hz) {
    if (!held_placeable(hb) || !m_right_click || !s_facings_ok || face < 0 || face > 5) return false;
    JIds *ids = j.ids;
    jobject inv = inventory(j);
    jobject arr = inv ? j.t->GetObjectField(j.env, inv, ids->InventoryPlayer_mainInventory) : 0;
    jobject st = arr ? j.t->GetObjectArrayElement(j.env, (jobjectArray)arr, hb.current) : 0;
    if (exc(j)) st = 0;
    jobject pc = j.t->GetObjectField(j.env, j.mc, ids->Minecraft_playerController);
    bool ok = false;
    if (st && pc) {
        // fresh BlockPos / Vec3: the C08 packet keeps the BlockPos until netty writes it
        jobject bp = j.t->NewObject(j.env, ids->BlockPos, ids->BlockPos__init_, bx, by, bz);
        if (exc(j)) bp = 0;
        jobject hv = j.t->NewObject(j.env, ids->Vec3, ids->Vec3__init_, hx, hy, hz);
        if (exc(j)) hv = 0;
        if (bp && hv) {
            ok = j.t->CallBooleanMethod(j.env, pc, m_right_click, j.player, j.world, st, bp, g_facing[face], hv) != 0;
            if (exc(j)) ok = false;
            if (ok) {
                j.t->CallVoidMethod(j.env, j.player, ids->EntityLivingBase_swingItem);   // virtual: EntityPlayerSP sends the swing
                exc(j);
            }
        }
        del(j, hv);
        del(j, bp);
    }
    del(j, pc);
    del(j, st);
    del(j, arr);
    del(j, inv);
    return ok;
}

// hasPlaceableBlock
static bool has_placeable_block(const Hotbar &hb) {
    if (clutch_assist_swap_slot.value && find_slot(hb, SK_PASSABLE) != -1) return true;
    return held_kind(hb) == SK_PASSABLE;
}
// ANhh: select the block slot
static bool select_block_slot(J &j, Hotbar *hb) {
    int slot = find_slot(*hb, SK_PASSABLE);
    if (slot == -1) return false;
    if (s_remembered_block_slot == -1) s_remembered_block_slot = slot;
    if (s_previous_hotbar_slot == -1) s_previous_hotbar_slot = hb->current;
    if (clutch_assist_swap_slot.value) set_hotbar_slot(j, hb, slot);
    if (held_kind(*hb) == SK_PASSABLE) return true;
    s_remembered_block_slot = -1;
    return false;
}
// equipLadder
static bool equip_ladder(J &j, Hotbar *hb) {
    int slot = find_slot(*hb, SK_LADDER);
    if (slot == -1) return false;
    if (s_previous_hotbar_slot == -1) s_previous_hotbar_slot = hb->current;
    set_hotbar_slot(j, hb, slot);
    if (held_kind(*hb) != SK_LADDER) return false;
    s_self_ladder = true;
    return true;
}


// ------------------------------------------------------------------------------------------------------------
// handlers
// ------------------------------------------------------------------------------------------------------------
struct ToggleEv { char padding_00[8]; Ctx *ctx; void *desc; unsigned char on; };
struct AttackEv { char padding_00[8]; Ctx *ctx; unsigned char phase; unsigned char cancel; };   // phase 1 = clickMouse, 0 = rightClickMouse

// Jade onSetCurrentItem: with Swap slot on and isActivelyClutching(), runTick's number-key write to
// inventory.currentItem is cancelled and the wanted slot becomes the slot to go back to. Jade redirects only that
// PUTFIELD: scrolling (InventoryPlayer.changeCurrentItem) and pick block are not touched. The game changes the slot
// only inside runTick's input block, before the clicks (EV_ATTACK fires right before each) and before the world tick
// (EV_PLACE_TICK); putting a number-key change back at those points means it never reaches a packet, the HUD or a
// click. A change counts as a number key when the hotbar key of the new slot is down; anything else (scroll, pick
// block) is accepted as the slot to keep.
static bool hotbar_key_down(Jvm *jvm, JNIEnv *env, const JNINativeInterface_ *t, jobject mc, int slot) {
    if (!f_hotbar_keys) return true;   // keyBindsHotbar missing: treat every change as a number key
    bool down = false;
    jobject gs = t->GetObjectField(env, mc, jvm->ids->Minecraft_gameSettings);
    jobject keys = gs ? t->GetObjectField(env, gs, f_hotbar_keys) : 0;
    jobject kb = keys && slot < t->GetArrayLength(env, (jarray)keys) ? t->GetObjectArrayElement(env, (jobjectArray)keys, slot) : 0;
    if (t->ExceptionCheck(env)) {
        t->ExceptionClear(env);
        kb = 0;
    }
    if (kb) {
        down = t->GetBooleanField(env, kb, jvm->ids->KeyBinding_pressed) != 0 || java_get_key_binding_key_code(jvm, kb);
        if (t->ExceptionCheck(env)) t->ExceptionClear(env);
        t->DeleteLocalRef(env, kb);
    }
    if (keys) t->DeleteLocalRef(env, keys);
    if (gs) t->DeleteLocalRef(env, gs);
    return down;
}

// hotbar slot `slot` holds ladders (Block.getBlockFromItem(stack.getItem()) == Blocks.ladder)
static bool slot_is_ladder(Jvm *jvm, JNIEnv *env, const JNINativeInterface_ *t, jobject inv, int slot) {
    JIds *ids = jvm->ids;
    bool ladder = false;
    jobject arr = t->GetObjectField(env, inv, ids->InventoryPlayer_mainInventory);
    jobject st = (!t->ExceptionCheck(env) && arr) ? t->GetObjectArrayElement(env, (jobjectArray)arr, slot) : 0;
    jobject item = (!t->ExceptionCheck(env) && st) ? t->CallObjectMethod(env, st, ids->ItemStack_getItem) : 0;
    jobject block = (!t->ExceptionCheck(env) && item) ? t->CallStaticObjectMethod(env, ids->Block, ids->Block_getBlockFromItem, item) : 0;
    if (!t->ExceptionCheck(env) && block) {
        int id = t->CallStaticIntMethod(env, ids->Block, ids->Block_getIdFromBlock, block);
        ladder = !t->ExceptionCheck(env) && id == BLOCK_LADDER;
    }
    if (t->ExceptionCheck(env)) t->ExceptionClear(env);
    if (block) t->DeleteLocalRef(env, block);
    if (item) t->DeleteLocalRef(env, item);
    if (st) t->DeleteLocalRef(env, st);
    if (arr) t->DeleteLocalRef(env, arr);
    return ladder;
}

static void pin_hotbar_slot(Ctx *ctx) {
    if (!clutch_assist_swap_slot.value || !s_input_active || s_expected_slot < 0 || s_expected_slot > 8) return;
    if (!ctx || !ctx->jvm || !ctx->player || !ctx->minecraft) return;
    Jvm *jvm = (Jvm *)ctx->jvm;
    if (!jvm->ids || !jvm->env) return;
    JNIEnv *env = jvm->env;
    const JNINativeInterface_ *t = slinky_jni(env);
    if (!t) return;
    jobject inv = t->GetObjectField(env, (jobject)ctx->player, jvm->ids->EntityPlayer_inventory);
    if (!inv) return;
    int cur = t->GetIntField(env, inv, jvm->ids->InventoryPlayer_currentItem);
    if (cur != s_expected_slot && cur >= 0 && cur <= 8) {
        if (clutch_assist_not_holding_ladder.value && slot_is_ladder(jvm, env, t, inv, cur)) {
            // "Not while holding ladder": the player took out a ladder mid-clutch: let the switch through, stop the
            // clutch now (no placement or look this tick) and leave the ladder in hand
            s_expected_slot = cur;
            s_previous_hotbar_slot = -1;
            s_remembered_block_slot = -1;
            s_self_ladder = false;
            s_y_set = false;
            s_wt9 = false;
            s_input_active = false;
        } else if (hotbar_key_down(jvm, env, t, (jobject)ctx->minecraft, cur)) {
            s_previous_hotbar_slot = cur;   // Jade: previousHotbarSlot.set(event.slot); event cancelled
            t->SetIntField(env, inv, jvm->ids->InventoryPlayer_currentItem, s_expected_slot);
        } else {
            s_expected_slot = cur;          // scroll / pick block: Jade lets it through
        }
    }
    t->DeleteLocalRef(env, inv);
}

// onEnable / onDisable
extern "C" void clutch_assist_on_toggle(void *event) {
    ToggleEv *e = (ToggleEv *)event;
    if (!e || e->desc != (void *)&clutch_assist_module) return;
    if (!e->on && s_previous_hotbar_slot != -1) {
        J j;
        if (begin(j, e->ctx)) {
            Hotbar hb;
            read_hotbar(j, &hb);
            if (hb.ok) set_hotbar_slot(j, &hb, s_previous_hotbar_slot);
            end(j);
        }
    }
    reset_state();
}

// slot 13: keep the engine's silent rotation (with movement fix) on while this tick's target rotation is set
extern "C" void clutch_assist_rotation_flag(void *event) {
    if (s_rotating == 1 && event) *(unsigned short *)((char *)event + 8) = 0x101;
}

// Jade onMouse: MouseEvent(button 0) is posted only at the head of clickMouse; while airborne and clutching it is
// cancelled, which skips that clickMouse call and nothing else (keyBindAttack keeps its state, so a held left button
// still reaches sendClickBlockToController; the place step then sees it in TaAt and only stops mining).
extern "C" void clutch_assist_on_attack(void *event) {
    AttackEv *e = (AttackEv *)event;
    if (!e) return;
    Ctx *ctx = e->ctx;
    pin_hotbar_slot(ctx);   // before the click syncs the slot to the server
    if (e->phase != 1 || !s_input_active) return;
    if (!ctx || !ctx->jvm || !ctx->player) return;
    Jvm *jvm = (Jvm *)ctx->jvm;
    if (!jvm->ids || !jvm->env) return;
    JNIEnv *env = jvm->env;
    const JNINativeInterface_ *t = slinky_jni(env);
    if (!t || t->GetBooleanField(env, (jobject)ctx->player, jvm->ids->Entity_onGround)) return;
    e->cancel = 1;
}

// slot 16: right after runTick's input block, start of WorldClient.updateEntities
extern "C" void clutch_assist_on_tick_start(void *event) {
    Ctx *ctx = event ? ((Hook *)event)->ctx : nullptr;
    pin_hotbar_slot(ctx);
}

// Jade ClutchAssist.onUpdateWalkingPlayer: after the player moved, before onUpdateWalkingPlayer sends anything.
// c03_built: the C03 of this update already exists (the packet event is the C03 itself, or the late-tick fallback
// after it was sent), so the look on the player is the one it carries; otherwise only a C0B went out so far.
static void update_walking_player(J &j, Hotbar &hb, bool c03_built) {
    // RotationUtils.lastSentRotation: nothing turns the player between here and the C03 of this update
    CaRot er = get_entity_rotation(j.jvm, j.player);
    s_last_sent = er;
    s_last_sent_ok = true;
    int hurt = j.t->GetIntField(j.env, j.player, j.ids->EntityLivingBase_hurtTime);
    if (hurt > 0 && !j.on_ground) s_damaged_in_air = true;
    if (j.on_ground) {
        if (s_was_in_air) {
            s_tomir = 0;
            s_damaged_in_air = false;
            s_wt9 = false;
        }
        s_was_in_air = false;
    } else {
        s_was_in_air = true;
    }
    // "Not while holding ladder": a ladder the player took out this tick (Swap slot off lets any switch through)
    // stops the clutch before it places anything, and the ladder stays in hand
    if (clutch_assist_not_holding_ladder.value && (s_wt9 || s_y_set) && held_kind(hb) == SK_LADDER && !s_self_ladder) {
        s_previous_hotbar_slot = -1;
        s_remembered_block_slot = -1;
        s_y_set = false;
        s_wt9 = false;
    }
    if (!s_wt9 && s_previous_hotbar_slot != -1) {
        set_hotbar_slot(j, &hb, s_previous_hotbar_slot);
        s_previous_hotbar_slot = -1;
        s_remembered_block_slot = -1;
    }
    if (!s_wt9) s_self_ladder = false;
    if (!s_y_set) return;
    if (item_use_blocked(j)) {
        s_y_set = false;
        s_wt9 = false;
        return;
    }
    // var1.ebfpOkg(YTbl.usiU, YTbl.targetPitch): the C03 carries YTbl, which on_rotation put on the player at the
    // start of the tick (exclusive rotation priority: no other module turns it). Last line: if the look is not
    // YTbl anyway, put it back while the C03 is not built yet; if the C03 already carries another look, do not
    // place (never send a place traced with a look the C03 does not carry).
    const Target y = s_y;
    s_y_set = false;   // every path below ends with YTbl = null
    if (er.yaw != y.yaw || er.pitch != y.pitch) {
        if (c03_built) return;
        CaRot r = {y.yaw, y.pitch};
        set_entity_rotation(j.jvm, j.player, r);
        set_entity_prev_rotation(j.jvm, j.player, r);
        s_last_sent = r;
        if (exc(j)) return;
    }
    int sx = y.bx + FX[y.face], sy = y.by + FY[y.face], sz = y.bz + FZ[y.face];
    if (!replaceable_at(j, sx, sy, sz) || (!y.ladder && kinxj(j, sx, sy, sz)) || !solid_support_at(j, y.bx, y.by, y.bz)) return;
    if (!y.aimed) return;
    if (!(y.ladder ? equip_ladder(j, &hb) : (has_placeable_block(hb) && select_block_slot(j, &hb)))) return;
    double reach = clutch_reach(j);
    // RotationUtils.traceBlockThroughUncollidable(reach, yaw, pitch) from the eyes after the move
    double hx = y.hx, hy = y.hy, hz = y.hz;
    Hit h;
    if (trace(j, reach, y.yaw, y.pitch, true, &h) && h.type == 1 && hits(h, y.bx, y.by, y.bz, y.face)) {   // QUaF
        hx = h.hx;
        hy = h.hy;
        hz = h.hz;
    } else {
        double dx = hx - j.ex, dy = hy - j.ey, dz = hz - j.ez;   // isWithinReach(vec3, reach)
        if (!(sqrt(dx * dx + dy * dy + dz * dz) <= reach + 0.01)) return;
    }
    if (mining(j)) {   // TaAt
        stop_mining(j);
        return;
    }
    stop_mining(j);
    set_right_click_delay(j, 0);
    if (place_block_at(j, hb, y.bx, y.by, y.bz, y.face, hx, hy, hz)) {
        s_tomir++;
        s_block_pos_set = true;
        s_bpx = sx;
        s_bpy = sy;
        s_bpz = sz;
        set_right_click_delay(j, 0);
    }
}

static void run_walking_player(Ctx *ctx, bool c03_built) {
    J j;
    if (!begin(j, ctx)) return;
    Hotbar hb;
    read_hotbar(j, &hb);
    if (hb.ok) update_walking_player(j, hb, c03_built);
    end(j);
}

// Jade RotationHandler with Clutch Assist's target: the look is the tick's look for getMouseOver, the clicks, the
// move (movement fix) and the C03, the camera stays. Silent rotation on (camera look = render target, movement fix
// requested for this tick's player update), turns other modules queued and could not apply dropped, YTbl's exact
// angles on the player (Jade's C03 carries YTbl as is: ClutchAssist.onUpdateWalkingPlayer ebfpOkg).
static void put_look(J &j, Ctx *ctx, const Target &y) {
    // camera look = the movement fix's render target; while Free Look holds the camera it is the true look (the
    // keys keep moving the player the way they do while freelooking), not the free camera
    CaRot cam = slinky_view_rotation(j.jvm, j.player);
    apply_player_rotation(ctx, true, 1, 0, cam);
    CaRot off = get_silent_rotation_offset();
    if (off.yaw != 0.0f || off.pitch != 0.0f) apply_silent_rotation(CaRot{-off.yaw, -off.pitch});
    CaRot r = {y.yaw, y.pitch};
    set_entity_rotation(j.jvm, j.player, r);
    set_entity_prev_rotation(j.jvm, j.player, r);
    java_entity_player_sp_prev_render_arm_pitch(j.jvm, j.player, r);
    java_entity_player_sp_render_arm_pitch(j.jvm, j.player, r);
    exc(j);
}

// No target this tick after one last tick: Jade's RotationHandler drops the target at tick start, so this tick's
// C03 carries the player's own look again. Give the camera look back now instead of at the tick's end (slot 13).
static void release_look(J &j, Ctx *ctx) {
    if (!is_silent_rotation_active()) return;
    CaRot view;
    if (free_look_view_rotation(&view)) {
        // Free Look keeps the silent rotation on (it owns the camera): the release below would put the FREE camera
        // look on the player. Put the true look back instead and leave the silent rotation to Free Look.
        apply_player_rotation(ctx, true, 0, 0, view);   // clears the movement-fix request left by the last tick
        CaRot cur = get_entity_rotation(j.jvm, j.player);
        CaRot r = {wrap180(view.yaw - cur.yaw) + cur.yaw, view.pitch};
        set_entity_rotation(j.jvm, j.player, r);
        set_entity_prev_rotation(j.jvm, j.player, r);
        java_entity_player_sp_prev_render_arm_pitch(j.jvm, j.player, r);
        java_entity_player_sp_render_arm_pitch(j.jvm, j.player, r);
        exc(j);
        return;
    }
    CaRot cam = get_silent_rotation();
    apply_player_rotation(ctx, true, 0, 0, cam);    // clears the movement-fix request left by the last tick
    apply_player_rotation(ctx, false, 0, 0, cam);   // camera look back on the player
    exc(j);
}

// Jade ClutchAssist.onRotation (RotationEvent, posted right before runTick's getMouseOver), here at the same point
// (slinky_pre_tick_mouse_over). Base = var1.MGzP2 / lastSentRotation; with the exclusive priority no other module
// sets MGzP2 first, so it is lastSentRotation.
static void on_rotation(J &j, Hotbar &hb, Ctx *ctx) {
    s_y_set = false;   // YTbl = null
    CaRot base = s_last_sent_ok ? s_last_sent : get_entity_rotation(j.jvm, j.player);
    float cy = base.yaw, cp = base.pitch;
    if (hb.ok && can_start_clutch(j, hb)) {
        Target t;
        bool found = count_placeable(hb) > 0 && find_block_target(j, cy, cp, &t);
        if (!found && clutch_assist_ladder.value) found = find_ladder_target(j, hb, cy, cp, &t);
        // claimed right after the engine's per-tick reset with the highest value: never fails, and every other
        // module's claim fails until the next tick
        if (found && update_rotation_priority_peak(CA_EXCLUSIVE_PRIORITY)) {
            s_y = limit_rotation_step(j, t, cy, cp);
            s_y_set = true;
            s_wt9 = true;
            put_look(j, ctx, s_y);
            s_rotating = 1;
            return;
        }
    }
    s_wt9 = false;
}

// Engine hook (src/engine/protected/hooks.cpp, weak): start of runTick's getMouseOver call, after the scheduled
// tasks (velocity / teleports / block changes are in), before getMouseOver, the input block and the player update.
extern "C" void slinky_auto_ladder_pre_tick(Jvm *,void *);
static void clutch_pre_tick_mouse_over(Jvm *jvm, void *minecraft) {
    slinky_auto_ladder_pre_tick(jvm,minecraft);
    if (clutch_assist_module.enabled != 1) return;
    if (!jvm || !jvm->ids || !jvm->env || !minecraft) return;
    JNIEnv *env = jvm->env;
    const JNINativeInterface_ *t = slinky_jni(env);
    if (!t) return;
    unsigned char was_rotating = s_rotating;
    s_rotating = 0;
    if (t->PushLocalFrame(env, 16) < 0) {
        if (t->ExceptionCheck(env)) t->ExceptionClear(env);
        s_y_set = false;
        return;
    }
    Ctx ctx = {};
    ctx.jvm = jvm;
    ctx.minecraft = minecraft;
    ctx.player = get_local_player(jvm, minecraft);
    if (ctx.player) ctx.world = get_world(jvm, minecraft);
    if (t->ExceptionCheck(env)) t->ExceptionClear(env);
    J j;
    if (begin(j, &ctx)) {
        Hotbar hb;
        read_hotbar(j, &hb);
        on_rotation(j, hb, &ctx);
        if (was_rotating && !s_rotating) release_look(j, &ctx);
        // isActivelyClutching() for this runTick's input, which in Jade runs after onRotation
        s_input_active = s_wt9;
        s_expected_slot = s_input_active && hb.ok ? hb.current : -1;
        end(j);
    } else {
        s_y_set = false;   // not in a world: nothing to aim at; the engine releases at the tick's end (slot 13)
    }
    t->PopLocalFrame(env, 0);
}

// Knockback Displace (src/logic/combat/knockback_displace.cpp): Jade's KB Displace takes the RotationEvent at LOWEST
// priority, after Clutch Assist / Auto Ladder, whose claims (higher priority) win the tick's look.
extern "C" void knockback_displace_pre_tick(Jvm *jvm, void *minecraft);
extern "C" void fisherman_pre_tick(Jvm *jvm, void *minecraft);   // src/logic/combat/fisherman.cpp (same release)
extern "C" void slinky_pre_tick_mouse_over(Jvm *jvm, void *minecraft) {
    clutch_pre_tick_mouse_over(jvm, minecraft);
    knockback_displace_pre_tick(jvm, minecraft);
    fisherman_pre_tick(jvm, minecraft);
}

// slot 17: right before WorldClient.updateEntities runs the player update (ticksExisted++, move, then
// onUpdateWalkingPlayer with its C0B/C03 packets)
extern "C" void clutch_assist_on_player_update(void *event) {
    (void)event;
    s_tick++;
    s_walk_pending = 1;
}

// outbound packet (event 0x17, NetHandlerPlayClient.addToSendQueue on the calling thread, before the packet is
// sent). The first C0B (sprint/sneak change) or C03 of the player update is the start of onUpdateWalkingPlayer:
// the move is done and nothing of it is sent yet, which is where Jade's UpdateWalkingPlayerEvent fires. The place
// runs here, so its C09 / C08 / swing go out right before this packet, as in Jade. Our own packets come back
// through here with s_walk_pending already cleared.
struct PktEv { long long type; Jvm *jvm; void *net; void *pkt; unsigned char cancel; };
extern "C" void clutch_assist_on_packet_send(void *event) {
    if (!s_walk_pending) return;
    PktEv *e = (PktEv *)event;
    if (!e || !e->jvm || !e->pkt) return;
    Jvm *jvm = e->jvm;
    if (!jvm->ids || !jvm->env) return;
    JNIEnv *env = jvm->env;
    const JNINativeInterface_ *t = slinky_jni(env);
    if (!t) return;
    jobject pkt = (jobject)e->pkt;
    bool walking = (jvm->ids->C03PacketPlayer && t->IsInstanceOf(env, pkt, jvm->ids->C03PacketPlayer)) ||
                   (c_c0b && t->IsInstanceOf(env, pkt, c_c0b));
    if (!walking) return;
    s_walk_pending = 0;
    if (t->PushLocalFrame(env, 16) < 0) {
        if (t->ExceptionCheck(env)) t->ExceptionClear(env);
        return;
    }
    Ctx ctx = {};
    ctx.jvm = jvm;
    ctx.minecraft = get_minecraft(jvm);
    if (ctx.minecraft) {
        ctx.player = get_local_player(jvm, ctx.minecraft);
        ctx.world = get_world(jvm, ctx.minecraft);
    }
    if (t->ExceptionCheck(env)) t->ExceptionClear(env);
    bool c03 = jvm->ids->C03PacketPlayer && t->IsInstanceOf(env, pkt, jvm->ids->C03PacketPlayer);
    run_walking_player(&ctx, c03);
    t->PopLocalFrame(env, 0);
}

// End of the world tick (the player moved and sent this tick's C03). s_rotating stays set for slot 13, which runs
// after this event and keeps the silent rotation on until the next tick's slinky_pre_tick_mouse_over.
extern "C" void clutch_assist_on_late_tick(void *event) {
    Ctx *ctx = event ? ((Hook *)event)->ctx : nullptr;
    // the packet hook did not see this tick's onUpdateWalkingPlayer (no player update, or no packet hook on this
    // client): run it now, after the C03
    if (s_walk_pending) {
        s_walk_pending = 0;
        run_walking_player(ctx, true);
    }
}
