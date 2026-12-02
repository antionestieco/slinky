// Bridge Assist - OpenJade "Pre Place" mode, "On Doubleshift" (Aim / Prevent) and the "Holding right click" condition.
// Source: JadeClient jade/client/module/player/BridgeAssist.java and player/bridgeassist/* (SneakMode, YSnTsbaqd =
// sneak pulse, BridgeAimValidator, EdgeDistanceCalculator, EdgePlacementSolver, MovementPrediction), plus
// RotationUtils.smoothAnglesRandomized -> AngleUtils.interpolateRotation and RotationQuantizer.
//
// Pre Place: no edge sneaking. Every tick the server rotation is aimed (yaw = camera yaw, pitch 60..90 closest to the
// last sent pitch) so the crosshair ray hits the side face of a block under the player whose neighbour is free: a
// right click pre-places the next block. After every "Sneak every" placed blocks one sneak pulse starts; it holds
// sneak until the predicted box centre is over a block again.
// Stitch port (2026-11-03): the face search is Stitch's FindPrePlacePitch (fixed 1-degree sweep, pick inside the
// run), the look holds 400 ms between blocks drifting toward an anchor, waits a tick when the next tick's eyes see
// the face anyway, walks back to the camera in capped steps, lets go at once on a flick / Attack / no block, and
// "Safety sneak" sneaks at the 0.30 place-ahead edge when a block did not go down in time.
// On Doubleshift (Sneak mode): Aim = in the diagonal backwards pose, beyond the edge offset, with the crosshair on a
// "safe" (not the low corner) point, aim like Pre Place. In that pose Slinky's sneak logic keeps running, but its
// edge check becomes a "would fall" test (predicted box beyond Stitch's 0.30 place-ahead edge = no support): the
// aimed click comes before the sneak check in the same tick, so a placed block keeps the player up; no block ->
// the safety sneak. Outside the pose the normal Edge offset check runs.
// Prevent (removed here) = in that pose, cancel
// right clicks unless the crosshair is on the low corner point (300 ms grace after it left it).
//
// On doubleshift, Sneak on jump and Avoid double-sneaking also work in Pre Place (owner request): Aim is covered by
// the Pre Place aim (same rotation, one aim per tick), Prevent cancels as in Sneak mode, Sneak on jump hands the
// sneak key to Slinky's sneak logic while rising off the ground, Avoid double-sneaking is armed while the sneak
// pulse holds sneak (Slinky's place-time check in bridge_assist_place).
//
// Hooks (the original handlers call in; extra slots are patched in by bridge_assist_jade_patch):
//   slot 1  (patched)                   -> bridge_assist_jade_on_frame    Prevent state every frame (Jade onRenderTick)
//   slot 5  bridge_assist_disable       -> bridge_assist_jade_on_toggle   reset state
//   slot 14 bridge_assist_place         -> bridge_assist_jade_on_click    Prevent + C08 pre-state
//   slot 15 (patched)                   -> bridge_assist_jade_on_click_post  C08 with a face sent? (sneak pulse counter)
//   slot 17 bridge_assist_tick          -> bridge_assist_jade_tick        Pre Place sneak pulse / right click condition
//   slot 18 bridge_assist_on_late_tick  -> bridge_assist_jade_late_tick   aim for the next tick (as Clutch Assist)
//   slot 13 (patched)                   -> bridge_assist_jade_rotation_flag  keep the silent rotation on
//
// Crash safety: every handler that touches Java runs in its own JNI local frame, every call is followed by an
// exception check, members the start-up table lacks are looked up once and a 0 disables the feature.
#include "slinky/newmod.h"

extern "C" EnumSetting bridge_assist_mode;             // 0 Sneak, 1 Pre Place
extern "C" NumSetting bridge_assist_sneak_every;       // 1..8 blocks
extern "C" EnumSetting bridge_assist_on_doubleshift;   // 0 None, 1 Aim, 2 Prevent
extern "C" BoolSetting bridge_assist_holding_right_click;
extern "C" BoolSetting bridge_assist_pre_place_safety;  // Pre Place "Safety sneak" (Stitch's 0.30 place-ahead edge)
extern "C" ModDesc bridge_assist_module_descriptor;    // src/data/data.s
extern "C" unsigned char bridge_assist_sneak_held_by_us;
extern "C" unsigned char bridge_assist_placing;
extern "C" int bridge_assist_activation_mode;          // "Select blocks"
extern "C" float bridge_assist_edge_margin;            // "Edge offset" value
extern "C" unsigned char bridge_assist_only_when_looking_down;          // "Looking down"
extern "C" unsigned char bridge_assist_only_while_not_rising;           // "Not moving forward"
extern "C" unsigned char bridge_assist_only_few_ticks_after_landing;    // "Holding blocks"
extern "C" unsigned char bridge_assist_also_air_while_falling;          // "Sneak on jump"
extern "C" unsigned char bridge_assist_edge_only_placing;               // "Avoid double-sneaking"
extern "C" unsigned char bridge_assist_restrict_placing_edge;           // Avoid double-sneaking active this tick

struct BaRot { float yaw, pitch; };
FN(BaRot, get_entity_rotation, (Jvm *jvm, jobject object));          // jni_entity_rotation.cpp
FN(BaRot, get_silent_rotation_offset, ());                           // silent_rotation_and_chat_colors.cpp
FN(void, apply_silent_rotation, (BaRot rotation));
FN(bool, update_rotation_priority_peak, (unsigned v));
FN(unsigned char, is_silent_rotation_active, ());
FN(BaRot, get_silent_rotation, ());
FN(BaRot, slinky_view_rotation, (Jvm *jvm, jobject player));          // free_look.cpp: true look (Free Look aware)
FN(bool, java_get_key_binding_key_code, (Jvm *jvm, jobject key_binding));      // physical key/button down
FN(void, java_set_key_binding_pressed, (Jvm *jvm, void *key_binding, unsigned char value));
FN(double, time_now, ());                                            // seconds (files.cpp)

extern "C" {
double sin(double);
double sqrt(double);
double floor(double);
double pow(double, double);
float fmodf(float, float);
}

enum { MODE_SNEAK = 0, MODE_PRE_PLACE = 1 };
enum { DS_NONE = 0, DS_AIM = 1, DS_PREVENT = 2 };
static const unsigned AIM_PRIORITY = 300;   // below Clutch Assist (1000) and Block In (500)
enum { F_DOWN = 0, F_UP = 1, F_NORTH = 2, F_SOUTH = 3, F_WEST = 4, F_EAST = 5 };   // EnumFacing index order
static const int FX[6] = {0, 0, 0, 0, -1, 1};
static const int FY[6] = {-1, 1, 0, 0, 0, 0};
static const int FZ[6] = {0, 0, -1, 1, 0, 0};
static const int HORIZONTAL_FACINGS[4] = {F_NORTH, F_SOUTH, F_EAST, F_WEST};

static inline bool pre_place() { return bridge_assist_mode.value == MODE_PRE_PLACE; }
static inline bool sneak_mode() { return bridge_assist_mode.value == MODE_SNEAK; }
static inline int doubleshift() {
    int v = bridge_assist_on_doubleshift.value;
    return v == DS_AIM ? DS_AIM : DS_NONE;   // "Prevent" removed (owner: Avoid double-sneaking does it)
}

// ------------------------------------------------------------------------------------------------------------
// Java members the start-up table lacks
// ------------------------------------------------------------------------------------------------------------
static unsigned char s_looked_up;
static jmethodID m_is_replaceable, m_reach, m_colliding;
static jfieldID f_slip, f_movement_input, f_mi_strafe, f_mi_forward, f_mi_jump, f_mi_sneak, f_capabilities, f_is_flying;
static jclass c_movement_input, c_capabilities;

static void lookup(Jvm *jvm) {
    if (s_looked_up) return;
    s_looked_up = 1;   // one attempt per session
    JIds *ids = jvm->ids;
    ext_method(jvm, &m_is_replaceable, ids->Block, {"a", "isReplaceable", "func_176200_f"},
               {"(Ladm;Lcj;)Z", "(Lnet/minecraft/world/World;Lnet/minecraft/util/BlockPos;)Z",
                "(Lnet/minecraft/world/World;Lnet/minecraft/util/BlockPos;)Z"}, false);
    ext_method(jvm, &m_reach, (jclass)ids->PlayerControllerMP, {"d", "getBlockReachDistance", "func_78757_d"}, {"()F", "()F", "()F"}, false);
    ext_method(jvm, &m_colliding, ids->World, {"a", "getCollidingBoundingBoxes", "func_72945_a"},
               {"(Lpk;Laug;)Ljava/util/List;", "(Lnet/minecraft/entity/Entity;Lnet/minecraft/util/AxisAlignedBB;)Ljava/util/List;",
                "(Lnet/minecraft/entity/Entity;Lnet/minecraft/util/AxisAlignedBB;)Ljava/util/List;"}, false);
    ext_field(jvm, &f_slip, ids->Block, {"L", "slipperiness", "field_149765_K"}, {"F", "F", "F"}, false);
    ext_field(jvm, &f_movement_input, ids->EntityPlayerSP, {"b", "movementInput", "field_71158_b"},
              {"Lbeu;", "Lnet/minecraft/util/MovementInput;", "Lnet/minecraft/util/MovementInput;"}, false);
    ext_class(jvm, &c_movement_input, {"beu", "net/minecraft/util/MovementInput", "net/minecraft/util/MovementInput"});
    ext_field(jvm, &f_mi_strafe, c_movement_input, {"a", "moveStrafe", "field_78902_a"}, {"F", "F", "F"}, false);
    ext_field(jvm, &f_mi_forward, c_movement_input, {"b", "moveForward", "field_78900_b"}, {"F", "F", "F"}, false);
    ext_field(jvm, &f_mi_jump, c_movement_input, {"c", "jump", "field_78901_c"}, {"Z", "Z", "Z"}, false);
    ext_field(jvm, &f_mi_sneak, c_movement_input, {"d", "sneak", "field_78899_d"}, {"Z", "Z", "Z"}, false);
    ext_field(jvm, &f_capabilities, ids->EntityPlayer, {"bA", "capabilities", "field_71075_bZ"},
              {"Lwl;", "Lnet/minecraft/entity/player/PlayerCapabilities;", "Lnet/minecraft/entity/player/PlayerCapabilities;"}, false);
    ext_class(jvm, &c_capabilities, {"wl", "net/minecraft/entity/player/PlayerCapabilities", "net/minecraft/entity/player/PlayerCapabilities"});
    ext_field(jvm, &f_is_flying, c_capabilities, {"b", "isFlying", "field_75100_b"}, {"Z", "Z", "Z"}, false);
    JNIEnv *env = jvm->env;
    auto t = slinky_jni(env);
    if (t && t->ExceptionCheck(env)) t->ExceptionClear(env);
}

// ------------------------------------------------------------------------------------------------------------
// handler frame
// ------------------------------------------------------------------------------------------------------------
struct J {
    Jvm *jvm;
    JNIEnv *env;
    const JNINativeInterface_ *t;
    JIds *ids;
    jobject mc, world, player, pos;
    double px, py, pz, mx, my, mz;
    double bminx, bminy, bminz, bmaxx, bmaxy, bmaxz;
    bool on_ground;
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

static bool begin(J &j, Ctx *ctx) {
    if (!ctx || !ctx->jvm || !ctx->player || !ctx->world || !ctx->minecraft) return false;
    j.jvm = (Jvm *)ctx->jvm;
    if (!j.jvm->ids || !j.jvm->env) return false;
    j.env = j.jvm->env;
    j.t = slinky_jni(j.env);
    j.ids = j.jvm->ids;
    if (!j.t || j.ids->variant == 0) return false;   // 1.8 world API (BlockPos / IBlockState) only
    lookup(j.jvm);
    JIds *ids = j.ids;
    if (!m_is_replaceable || !ids->World_getBlockState || !ids->_init__getBlock || !ids->BlockPos__init_) return false;
    if (j.t->PushLocalFrame(j.env, 64) < 0) {
        exc(j);
        return false;
    }
    j.mc = (jobject)ctx->minecraft;
    j.world = (jobject)ctx->world;
    j.player = (jobject)ctx->player;
    j.pos = j.t->NewObject(j.env, ids->BlockPos, ids->BlockPos__init_, 0, 0, 0);   // mutable query position
    jobject bb = j.pos ? j.t->GetObjectField(j.env, j.player, ids->Entity_boundingBox) : 0;
    if (exc(j) || !j.pos || !bb) {
        j.t->PopLocalFrame(j.env, 0);
        return false;
    }
    j.px = j.t->GetDoubleField(j.env, j.player, ids->Entity_posX);
    j.py = j.t->GetDoubleField(j.env, j.player, ids->Entity_posY);
    j.pz = j.t->GetDoubleField(j.env, j.player, ids->Entity_posZ);
    j.mx = j.t->GetDoubleField(j.env, j.player, ids->Entity_motionX);
    j.my = j.t->GetDoubleField(j.env, j.player, ids->Entity_motionY);
    j.mz = j.t->GetDoubleField(j.env, j.player, ids->Entity_motionZ);
    j.on_ground = j.t->GetBooleanField(j.env, j.player, ids->Entity_onGround) != 0;
    j.bminx = j.t->GetDoubleField(j.env, bb, ids->AxisAlignedBB_minX);
    j.bminy = j.t->GetDoubleField(j.env, bb, ids->AxisAlignedBB_minY);
    j.bminz = j.t->GetDoubleField(j.env, bb, ids->AxisAlignedBB_minZ);
    j.bmaxx = j.t->GetDoubleField(j.env, bb, ids->AxisAlignedBB_maxX);
    j.bmaxy = j.t->GetDoubleField(j.env, bb, ids->AxisAlignedBB_maxY);
    j.bmaxz = j.t->GetDoubleField(j.env, bb, ids->AxisAlignedBB_maxZ);
    del(j, bb);
    exc(j);
    return true;
}
static void end(J &j) {
    exc(j);
    j.t->PopLocalFrame(j.env, 0);
}
// begin() without the world queries (no BlockPos, no box): enough for the Prevent state
static bool begin_light(J &j, Ctx *ctx) {
    if (!ctx || !ctx->jvm || !ctx->player || !ctx->minecraft) return false;
    j.jvm = (Jvm *)ctx->jvm;
    if (!j.jvm->ids || !j.jvm->env) return false;
    j.env = j.jvm->env;
    j.t = slinky_jni(j.env);
    j.ids = j.jvm->ids;
    if (!j.t || j.ids->variant == 0) return false;
    lookup(j.jvm);
    if (j.t->PushLocalFrame(j.env, 32) < 0) {
        exc(j);
        return false;
    }
    j.mc = (jobject)ctx->minecraft;
    j.world = (jobject)ctx->world;
    j.player = (jobject)ctx->player;
    j.pos = 0;
    j.on_ground = j.t->GetBooleanField(j.env, j.player, j.ids->Entity_onGround) != 0;
    exc(j);
    return true;
}

// ------------------------------------------------------------------------------------------------------------
// math (MathHelper / AngleUtils)
// ------------------------------------------------------------------------------------------------------------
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
static inline float fabs_(float v) { return v < 0 ? -v : v; }
static inline float mh_table(int i) { return (float)sin((double)(i & 65535) * 3.141592653589793 * 2.0 / 65536.0); }
static inline float mh_sin(float f) { return mh_table((int)(f * 10430.378f)); }
static inline float mh_cos(float f) { return mh_table((int)(f * 10430.378f + 16384.0f)); }
static inline long long jround(double v) { return (long long)floor(v + 0.5); }

static unsigned long long s_rng;
static double rnd01() {   // Math.random()
    if (!s_rng) s_rng = __builtin_ia32_rdtsc() | 1;
    s_rng ^= s_rng >> 12;
    s_rng ^= s_rng << 25;
    s_rng ^= s_rng >> 27;
    return (double)((s_rng * 2685821657736338717ull) >> 11) * (1.0 / 9007199254740992.0);
}

// AngleUtils.interpolateRotation(from, to, speed, randomisation)
static void interpolate(float fy, float fp, float ty, float tp, int speed, float rnd, float *out) {
    if (speed <= 0) { out[0] = fy; out[1] = clampf(fp, -90.0f, 90.0f); return; }
    if (speed >= 30) { out[0] = ty; out[1] = clampf(tp, -90.0f, 90.0f); return; }
    float dy = wrap180(ty - fy), dp = tp - fp;
    float dist = (float)sqrt((double)(dy * dy + dp * dp));
    if (dist < 0.001f) { out[0] = ty; out[1] = clampf(tp, -90.0f, 90.0f); return; }
    float k = (float)speed / 30.0f;
    float max = k * k * 180.0f;
    float r = 0.6f * (float)(rnd / 100.0);
    if (r > 0.001f) max *= 1.0f - r / 2.0f + (float)(rnd01() * (double)r);
    float d = dist / 180.0f;
    if (d > 1.0f) d = 1.0f;
    float curve = (float)pow((double)d, 0.7);
    float rr = (float)(rnd / 100.0);
    float scale = 1.0f - rr * (1.0f - curve);
    if (scale < 0.8f) scale = 0.8f;
    float m = max * scale;
    float f = (m < dist ? m : dist) / dist;
    out[0] = fy + dy * f;
    out[1] = clampf(fp + dp * f, -90.0f, 90.0f);
}

// RotationQuantizer.quantizeRotation (Jade's RotationHandler sends the target in whole mouse steps)
static void quantize(float yaw, float pitch, float cy, float cp, float sens, float *out) {
    float tfp = cy + (fmodf(fmodf(yaw - cy + 180.0f, 360.0f) + 360.0f, 360.0f) - 180.0f);
    float f = sens * 0.6f + 0.2f;
    double st = (double)(f * f * f) * 1.2;
    out[0] = cy + (float)((double)jround((double)(tfp - cy) / st) * st);
    out[1] = clampf(cp + (float)((double)jround((double)(pitch - cp) / st) * st), -90.0f, 90.0f);
}

// ------------------------------------------------------------------------------------------------------------
// Java state helpers
// ------------------------------------------------------------------------------------------------------------
// camera rotation (mc.thePlayer.rotationYaw/Pitch in Jade's handlers). While Free Look holds the camera this is
// the player's true look (the look saved on key down), not the free camera: Pre Place / On doubleshift Aim aim,
// trace and test "Looking down" / flicks exactly as with Free Look off (src/logic/visual/free_look.cpp).
static BaRot camera_rotation(J &j) {
    return slinky_view_rotation(j.jvm, j.player);
}

struct MoveIn { float strafe, forward; bool jump, sneak, ok; };
static MoveIn movement_input(J &j) {
    MoveIn m = {0, 0, false, false, false};
    if (!f_movement_input || !f_mi_strafe || !f_mi_forward || !f_mi_jump) return m;
    jobject mi = j.t->GetObjectField(j.env, j.player, f_movement_input);
    if (exc(j) || !mi) return m;
    m.strafe = j.t->GetFloatField(j.env, mi, f_mi_strafe);
    m.forward = j.t->GetFloatField(j.env, mi, f_mi_forward);
    m.jump = j.t->GetBooleanField(j.env, mi, f_mi_jump) != 0;
    m.sneak = f_mi_sneak && j.t->GetBooleanField(j.env, mi, f_mi_sneak) != 0;
    del(j, mi);
    m.ok = !exc(j);
    return m;
}

static bool is_flying(J &j) {
    if (!f_capabilities || !f_is_flying) return false;
    jobject caps = j.t->GetObjectField(j.env, j.player, f_capabilities);
    if (exc(j) || !caps) return false;
    bool r = j.t->GetBooleanField(j.env, caps, f_is_flying) != 0;
    del(j, caps);
    exc(j);
    return r;
}

static bool screen_open(J &j) {
    jobject s = j.t->GetObjectField(j.env, j.mc, j.ids->Minecraft_currentScreen);
    exc(j);
    bool r = s != 0;
    del(j, s);
    return r;
}

static jobject key_binding(J &j, int index) {   // gameSettings.keyBindings[index]: 1 use, 7 sneak
    jobject gs = j.t->GetObjectField(j.env, j.mc, j.ids->Minecraft_gameSettings);
    jobject keys = gs ? j.t->GetObjectField(j.env, gs, j.ids->GameSettings_keyBindings) : 0;
    jobject k = keys ? j.t->GetObjectArrayElement(j.env, (jobjectArray)keys, index) : 0;
    if (exc(j)) k = 0;
    del(j, keys);
    del(j, gs);
    return k;
}
static bool right_mouse_held(J &j) {   // ClientUtils.xusXfhC(keyBindUseItem)
    jobject k = key_binding(j, 1);
    if (!k) return false;
    bool r = java_get_key_binding_key_code(j.jvm, k);
    exc(j);
    del(j, k);
    return r;
}

// held stack: ItemBlock? (Block.getBlockFromItem != null) and its size
struct Held { bool block; int size; };
static Held held_stack(J &j) {
    Held h = {false, 0};
    JIds *ids = j.ids;
    jobject inv = j.t->GetObjectField(j.env, j.player, ids->EntityPlayer_inventory);
    if (exc(j) || !inv) return h;
    int cur = j.t->GetIntField(j.env, inv, ids->InventoryPlayer_currentItem);
    jobject arr = j.t->GetObjectField(j.env, inv, ids->InventoryPlayer_mainInventory);
    del(j, inv);
    if (exc(j) || !arr || cur < 0 || cur > 8) {
        del(j, arr);
        return h;
    }
    jobject st = j.t->GetObjectArrayElement(j.env, (jobjectArray)arr, cur);
    del(j, arr);
    if (exc(j) || !st) return h;
    jobject item = j.t->CallObjectMethod(j.env, st, ids->ItemStack_getItem);
    if (exc(j)) item = 0;
    jobject block = item ? j.t->CallStaticObjectMethod(j.env, ids->Block, ids->Block_getBlockFromItem, item) : 0;
    if (exc(j)) block = 0;
    h.block = block != 0;
    h.size = j.t->GetIntField(j.env, st, ids->ItemStack_stackSize);
    exc(j);
    del(j, block);
    del(j, item);
    del(j, st);
    return h;
}

static jobject block_at(J &j, int x, int y, int z) {
    JIds *ids = j.ids;
    j.t->SetIntField(j.env, j.pos, ids->BlockPos_a, x);
    j.t->SetIntField(j.env, j.pos, ids->BlockPos_c, y);
    j.t->SetIntField(j.env, j.pos, ids->BlockPos_d, z);
    jobject state = j.t->CallObjectMethod(j.env, j.world, (jmethodID)ids->World_getBlockState, j.pos);
    if (exc(j) || !state) return 0;
    jobject block = j.t->CallObjectMethod(j.env, state, ids->_init__getBlock);
    del(j, state);
    if (exc(j)) return 0;
    return block;
}
// BlockUtils.isReplaceableAt: getBlock().isReplaceable(world, pos)
static bool replaceable_at(J &j, int x, int y, int z) {
    jobject block = block_at(j, x, y, z);
    if (!block) return false;
    bool r = j.t->CallBooleanMethod(j.env, block, m_is_replaceable, j.world, j.pos) != 0;
    if (exc(j)) r = false;
    del(j, block);
    return r;
}
static int block_id_at(J &j, int x, int y, int z) {
    jobject block = block_at(j, x, y, z);
    if (!block) return -1;
    int id = j.t->CallStaticIntMethod(j.env, j.ids->Block, j.ids->Block_getIdFromBlock, block);
    if (exc(j)) id = -1;
    del(j, block);
    return id;
}

static double block_reach(J &j) {   // playerController.getBlockReachDistance()
    double r = 4.5;
    if (!m_reach) return r;
    jobject pc = j.t->GetObjectField(j.env, j.mc, j.ids->Minecraft_playerController);
    if (exc(j) || !pc) return r;
    float v = j.t->CallFloatMethod(j.env, pc, m_reach);
    if (!exc(j) && v > 0.0f) r = (double)v;
    del(j, pc);
    return r;
}

// ------------------------------------------------------------------------------------------------------------
// ray traces (RayTracer.traceBlocks(reach, yaw, pitch, false, false, false), block hits only)
// ------------------------------------------------------------------------------------------------------------
struct Hit { int bx, by, bz, side; double hx, hy, hz; };

static bool read_hit(J &j, jobject mop, Hit *h) {
    JIds *ids = j.ids;
    jobject type = j.t->GetObjectField(j.env, mop, ids->MovingObjectPosition_typeOfHit);
    int ord = type ? j.t->CallIntMethod(j.env, type, ids->Enum_ordinal) : -1;
    del(j, type);
    if (exc(j) || ord != 1) return false;   // MovingObjectType.BLOCK
    jobject bp = j.t->GetObjectField(j.env, mop, ids->MovingObjectPosition_blockPos);
    jobject hv = j.t->GetObjectField(j.env, mop, ids->MovingObjectPosition_hitVec);
    jobject side = j.t->GetObjectField(j.env, mop, (jfieldID)ids->MovingObjectPosition_sideHit);
    bool ok = bp && hv && side;
    if (ok) {
        h->bx = j.t->GetIntField(j.env, bp, ids->BlockPos_a);
        h->by = j.t->GetIntField(j.env, bp, ids->BlockPos_c);
        h->bz = j.t->GetIntField(j.env, bp, ids->BlockPos_d);
        h->hx = j.t->GetDoubleField(j.env, hv, ids->Vec3_xCoord);
        h->hy = j.t->GetDoubleField(j.env, hv, ids->Vec3_yCoord);
        h->hz = j.t->GetDoubleField(j.env, hv, ids->Vec3_zCoord);
        h->side = j.t->CallIntMethod(j.env, side, ids->Enum_ordinal);
    }
    del(j, side);
    del(j, hv);
    del(j, bp);
    if (exc(j)) return false;
    return ok;
}

struct Tracer { jobject eye; double ex, ey, ez; bool ok; };
static Tracer tracer(J &j) {
    Tracer tr = {0, 0, 0, 0, false};
    if (!j.ids->EntityLivingBase_getPosition || !j.ids->World_rayTraceBlocks || !j.ids->Vec3__init_) return tr;
    jobject eye = j.t->CallObjectMethod(j.env, j.player, j.ids->EntityLivingBase_getPosition, 1.0);   // getPositionEyes(1.0F)
    if (exc(j) || !eye) return tr;
    tr.eye = eye;
    tr.ex = j.t->GetDoubleField(j.env, eye, j.ids->Vec3_xCoord);
    tr.ey = j.t->GetDoubleField(j.env, eye, j.ids->Vec3_yCoord);
    tr.ez = j.t->GetDoubleField(j.env, eye, j.ids->Vec3_zCoord);
    tr.ok = !exc(j);
    return tr;
}
static bool trace_block_hit(J &j, const Tracer &tr, double reach, float yaw, float pitch, Hit *h) {
    if (!tr.ok) return false;
    JIds *ids = j.ids;
    float a = -yaw * 0.017453292f - 3.1415927f;
    float b = -pitch * 0.017453292f;
    float c = -mh_cos(b);
    double lx = (double)(mh_sin(a) * c), ly = (double)mh_sin(b), lz = (double)(mh_cos(a) * c);
    jobject to = j.t->NewObject(j.env, ids->Vec3, ids->Vec3__init_, tr.ex + lx * reach, tr.ey + ly * reach, tr.ez + lz * reach);
    if (exc(j) || !to) return false;
    jobject mop = j.t->CallObjectMethod(j.env, j.world, ids->World_rayTraceBlocks, tr.eye, to, 0, 0, 0);
    del(j, to);
    if (exc(j) || !mop) return false;
    bool r = read_hit(j, mop, h);
    del(j, mop);
    return r;
}

// ------------------------------------------------------------------------------------------------------------
// BridgeAimValidator
// ------------------------------------------------------------------------------------------------------------
static bool hit_point_near_edge(double x, double y, double z, int side) {
    if (y < 0.0 || y > 1.0) return false;
    double c;
    if (side == F_NORTH || side == F_SOUTH) c = x;
    else if (side == F_WEST || side == F_EAST) c = z;
    else return false;
    double d;
    if (c <= 0.12) d = 0.12 - c;
    else if (c >= 0.88) d = c - 0.88;
    else return false;
    double k = d / 0.12;
    if (k < 0.0) k = 0.0;
    if (k > 1.0) k = 1.0;
    return y <= 0.68 + k * 0.22;
}
static bool hit_point_safe(const Hit &h) {
    return !hit_point_near_edge(h.hx - h.bx, h.hy - h.by, h.hz - h.bz, h.side);
}
// isDiagonalEdgePose: on ground, not jumping, walking straight back, looking down, yaw diagonal
static bool diagonal_edge_pose(J &j, const MoveIn &mi, BaRot cam) {
    if (!j.on_ground || !mi.ok || mi.jump) return false;
    if (mi.forward >= -0.01f || fabs_(mi.strafe) > 0.01f || cam.pitch < 75.0f) return false;
    float y = fmodf(wrap180(cam.yaw), 90.0f);   // Java % keeps the sign
    if (y < 0.0f) y += 90.0f;
    return y > 20.0f && y < 70.0f;
}

// ------------------------------------------------------------------------------------------------------------
// MovementPrediction + EdgeDistanceCalculator
// ------------------------------------------------------------------------------------------------------------
struct Box { double x0, y0, z0, x1, y1, z1; };
enum { MAX_BOXES = 64 };
static Box s_boxes[MAX_BOXES];

// world.getCollidingBoundingBoxes(player, box) -> s_boxes; -1 = query unavailable
static int colliding_boxes(J &j, const Box &q) {
    JIds *ids = j.ids;
    if (!m_colliding || !ids->AxisAlignedBB__init_ || !ids->List_size || !ids->List_get) return -1;
    jobject bb = j.t->NewObject(j.env, ids->AxisAlignedBB, ids->AxisAlignedBB__init_, q.x0, q.y0, q.z0, q.x1, q.y1, q.z1);
    if (exc(j) || !bb) return -1;
    jobject list = j.t->CallObjectMethod(j.env, j.world, m_colliding, j.player, bb);
    del(j, bb);
    if (exc(j) || !list) return -1;
    int n = j.t->CallIntMethod(j.env, list, ids->List_size);
    if (exc(j)) n = 0;
    int k = 0;
    for (int i = 0; i < n && k < MAX_BOXES; i++) {
        jobject b = j.t->CallObjectMethod(j.env, list, ids->List_get, i);
        if (exc(j) || !b) continue;
        Box &o = s_boxes[k++];
        o.x0 = j.t->GetDoubleField(j.env, b, ids->AxisAlignedBB_minX);
        o.y0 = j.t->GetDoubleField(j.env, b, ids->AxisAlignedBB_minY);
        o.z0 = j.t->GetDoubleField(j.env, b, ids->AxisAlignedBB_minZ);
        o.x1 = j.t->GetDoubleField(j.env, b, ids->AxisAlignedBB_maxX);
        o.y1 = j.t->GetDoubleField(j.env, b, ids->AxisAlignedBB_maxY);
        o.z1 = j.t->GetDoubleField(j.env, b, ids->AxisAlignedBB_maxZ);
        del(j, b);
    }
    del(j, list);
    exc(j);
    return k;
}

static float slipperiness_below(J &j) {
    if (!f_slip) return 0.6f;
    jobject block = block_at(j, ifloor(j.px), ifloor(j.bminy) - 1, ifloor(j.pz));
    if (!block) return 0.6f;
    float s = j.t->GetFloatField(j.env, block, f_slip);
    if (exc(j) || !(s > 0.0f)) s = 0.6f;
    del(j, block);
    return s;
}

// MovementPrediction.getPredictedBoundingBox with the given move input
static Box predicted_box(J &j, float strafe_in, float forward_in) {
    float strafe = strafe_in * 0.98f, forward = forward_in * 0.98f;
    bool using_item = j.ids->EntityPlayer_isUsingItem && j.t->CallBooleanMethod(j.env, j.player, j.ids->EntityPlayer_isUsingItem) != 0;
    if (exc(j)) using_item = false;
    if (using_item) {
        strafe *= 0.2f;
        forward *= 0.2f;
    }
    float speed = 0.02f;
    if (j.on_ground) {
        float ai = j.t->GetFloatField(j.env, j.player, j.ids->EntityLivingBase_landMovementFactor);   // getAIMoveSpeed()
        if (exc(j)) ai = 0.1f;
        float s = slipperiness_below(j) * 0.91f;
        speed = ai * (0.16277136f / (s * s * s));
    }
    double mx = j.mx, mz = j.mz;
    float f = strafe * strafe + forward * forward;
    if (f >= 1.0e-4f) {
        f = (float)sqrt((double)f);
        if (f < 1.0f) f = 1.0f;
        strafe *= speed / f;
        forward *= speed / f;
        float yaw = camera_rotation(j).yaw * 3.1415927f / 180.0f;   // Jade: mc.thePlayer.rotationYaw (camera)
        float sn = mh_sin(yaw), cs = mh_cos(yaw);
        mx += (double)(strafe * cs - forward * sn);
        mz += (double)(forward * cs + strafe * sn);
    }
    Box a = {j.bminx, j.bminy, j.bminz, j.bmaxx, j.bmaxy, j.bmaxz};
    Box q = a;   // addCoord(mx, 0, mz)
    if (mx < 0) q.x0 += mx; else q.x1 += mx;
    if (mz < 0) q.z0 += mz; else q.z1 += mz;
    int n = colliding_boxes(j, q);
    for (int i = 0; i < n; i++) {   // AxisAlignedBB.calculateXOffset
        const Box &b = s_boxes[i];
        if (a.y1 > b.y0 && a.y0 < b.y1 && a.z1 > b.z0 && a.z0 < b.z1) {
            if (mx > 0.0 && a.x1 <= b.x0) {
                double d = b.x0 - a.x1;
                if (d < mx) mx = d;
            } else if (mx < 0.0 && a.x0 >= b.x1) {
                double d = b.x1 - a.x0;
                if (d > mx) mx = d;
            }
        }
    }
    a.x0 += mx;
    a.x1 += mx;
    for (int i = 0; i < n; i++) {   // AxisAlignedBB.calculateZOffset
        const Box &b = s_boxes[i];
        if (a.x1 > b.x0 && a.x0 < b.x1 && a.y1 > b.y0 && a.y0 < b.y1) {
            if (mz > 0.0 && a.z1 <= b.z0) {
                double d = b.z0 - a.z1;
                if (d < mz) mz = d;
            } else if (mz < 0.0 && a.z0 >= b.z1) {
                double d = b.z1 - a.z0;
                if (d > mz) mz = d;
            }
        }
    }
    a.z0 += mz;
    a.z1 += mz;
    return a;
}

static inline double outside(double v, double lo, double hi) { return v < lo ? lo - v : (v > hi ? v - hi : 0.0); }
// EdgeDistanceCalculator.computeEdgeDistance over the 0.01 thick slab under the box; *none = no ground boxes (NaN)
static double edge_distance(J &j, const Box &a, bool *none) {
    Box probe = {a.x0, a.y0 - 0.01, a.z0, a.x1, a.y0, a.z1};
    int n = colliding_boxes(j, probe);
    *none = n <= 0;
    if (n <= 0) return 0.0;
    double cx = a.x0 + (a.x1 - a.x0) * 0.5, cz = a.z0 + (a.z1 - a.z0) * 0.5;
    double best = 1.0e300;
    for (int i = 0; i < n; i++) {
        double dx = outside(cx, s_boxes[i].x0, s_boxes[i].x1), dz = outside(cz, s_boxes[i].z0, s_boxes[i].z1);
        double d = dx > dz ? dx : dz;
        if (d < best) best = d;
    }
    return best;
}

// ------------------------------------------------------------------------------------------------------------
// EdgePlacementSolver.findPlacementAngles
// ------------------------------------------------------------------------------------------------------------
// Stitch bridgeAssistAimPolicy.h FindPrePlacePitch (Jade's solver, made reliable):
//   - the open side faces of the blocks under the box (at most 3x3 blocks x 4 sides);
//   - a ray counts only when its FIRST block hit is one of those exact faces (block + horizontal side);
//   - fixed 1-degree samples 60..90 (31 traces). Jade's random 0.4..1.8 step could jump over the face band,
//     which is only 1.3..2.6 degrees tall right past the edge, so a tick found nothing and the block went late;
//   - the pick sits up to 1 degree INSIDE a run of good samples, closest to the base pitch. Jade took the run's
//     edge sample, and the mouse-step snap (quantize) / float error then put the look just off the face: the
//     right click hit air or the top face and placed nothing.
struct Cand { int x, y, z, face; };
enum { MAX_CANDS = 36 };
static const float PP_MIN_PITCH = 60.0f, PP_MAX_PITCH = 90.0f, PP_SAMPLE_DEG = 1.0f, PP_MARGIN_DEG = 1.0f;

static int collect_faces(J &j, int x0, int x1, int z0, int z1, int y, Cand (&cands)[MAX_CANDS]) {
    if (x1 < x0 || z1 < z0 || x1 - x0 > 2 || z1 - z0 > 2) return 0;   // UsableArea
    int nc = 0;
    for (int x = x0; x <= x1; x++) {
        for (int z = z0; z <= z1; z++) {
            if (replaceable_at(j, x, y, z)) continue;
            for (int i = 0; i < 4; i++) {
                int f = HORIZONTAL_FACINGS[i];
                if (nc < MAX_CANDS && replaceable_at(j, x + FX[f], y, z + FZ[f])) cands[nc++] = Cand{x, y, z, f};
            }
        }
    }
    return nc;
}
// HitsOpenFace: the first block hit of the ray is one of the faces (which: *which)
static bool hits_open_face(J &j, const Tracer &tr, double reach, float yaw, float pitch, const Cand *cands, int nc, int *which) {
    Hit h;
    if (!trace_block_hit(j, tr, reach, yaw, pitch, &h) || h.side < F_NORTH || h.side > F_EAST) return false;
    for (int i = 0; i < nc; i++) {
        if (cands[i].x == h.bx && cands[i].y == h.by && cands[i].z == h.bz && cands[i].face == h.side) {
            if (which) *which = i;
            return true;
        }
    }
    return false;
}
static bool find_placement_pitch(J &j, float yaw, float base_pitch, double reach, float *out_pitch) {
    if (!(yaw == yaw) || !(base_pitch == base_pitch)) return false;
    Cand cands[MAX_CANDS];
    int nc = collect_faces(j, ifloor(j.bminx), ifloor(j.bmaxx), ifloor(j.bminz), ifloor(j.bmaxz), ifloor(j.bminy) - 1, cands);
    if (!nc) return false;
    Tracer tr = tracer(j);
    if (!tr.ok) return false;
    bool found = false, in_run = false;
    float best = 0.0f, best_delta = 1.0e9f, run_lo = 0.0f, run_hi = 0.0f;
    const int samples = (int)((PP_MAX_PITCH - PP_MIN_PITCH) / PP_SAMPLE_DEG + 0.5f) + 1;
    for (int i = 0; i <= samples; i++) {
        bool hit = false;
        float p = 0.0f;
        if (i < samples) {
            p = PP_MIN_PITCH + (float)i * PP_SAMPLE_DEG;
            if (p > PP_MAX_PITCH) p = PP_MAX_PITCH;
            hit = hits_open_face(j, tr, reach, yaw, p, cands, nc, nullptr);
        }
        if (hit) {
            if (!in_run) {
                in_run = true;
                run_lo = p;
            }
            run_hi = p;
        } else if (in_run) {   // close the run: the pitches between two good samples count as good
            float half = (run_hi - run_lo) * 0.5f;
            float margin = PP_MARGIN_DEG < half ? PP_MARGIN_DEG : half;
            float pick = clampf(base_pitch, run_lo + margin, run_hi - margin);
            float d = fabs_(pick - base_pitch);
            if (d < best_delta) {
                best_delta = d;
                best = pick;
                found = true;
            }
            in_run = false;
        }
    }
    del(j, tr.eye);
    if (found) *out_pitch = best;
    return found;
}

// Stitch PlaceLookOnFaceNextTick: does the look (yaw, pitch) hit an open face from the NEXT tick's eyes (eyes now
// + last tick's step)? *past = how far those eyes are past that face's plane. Used for the one-tick wait.
static bool on_face_next_tick(J &j, double sx, double sz, float yaw, float pitch, double reach, double *past) {
    Cand cands[MAX_CANDS];
    int nc = collect_faces(j, ifloor(j.bminx + sx), ifloor(j.bmaxx + sx), ifloor(j.bminz + sz), ifloor(j.bmaxz + sz),
                           ifloor(j.bminy) - 1, cands);
    if (!nc) return false;
    Tracer now = tracer(j);
    if (!now.ok) return false;
    Tracer tr = now;
    tr.ex += sx;
    tr.ez += sz;
    tr.eye = j.t->NewObject(j.env, j.ids->Vec3, j.ids->Vec3__init_, tr.ex, tr.ey, tr.ez);
    del(j, now.eye);
    if (exc(j) || !tr.eye) return false;
    int which = -1;
    bool r = hits_open_face(j, tr, reach, yaw, pitch, cands, nc, &which) && which >= 0;
    if (r) {   // PastFace
        const Cand &c = cands[which];
        int dx = FX[c.face], dz = FZ[c.face];
        *past = dx != 0 ? (tr.ex - (double)(c.x + (dx > 0 ? 1 : 0))) * dx : (tr.ez - (double)(c.z + (dz > 0 ? 1 : 0))) * dz;
    }
    del(j, tr.eye);
    return r;
}

// ------------------------------------------------------------------------------------------------------------
// module state
// ------------------------------------------------------------------------------------------------------------
static unsigned char s_rotating;        // slot 13: keep the silent rotation on this tick
// YSnTsbaqd (sneak pulse)
static int s_placement_count, s_pulse_pending;
static bool s_pulse_active;
// Prevent (mAdl)
static bool s_handles_right_click = true, s_jtx;
static double s_qxvq;
// C08 detection around rightClickMouse
static bool s_click_armed, s_click_block_held;
// Pre Place "Sneak on jump": the original sneak logic owns the sneak key until its jump sneak ends
static bool s_jump_mode;
// Pre Place: the sneak pulse holds the sneak key (released at once when it ends, as before)
static bool s_pulse_holding;
// Place look (Stitch UpdatePrePlace / ReleasePrePlace): our silent look went out last tick (aim, hold or walk back)
static bool s_look_owned;
static double s_last_found_t;            // the last tick a face was found (seconds), 0 = none: the 400 ms hold
static float s_last_found_yaw;
static bool s_have_anchor;               // the steady hold's anchor: where the look sat on the face lately
static float s_anchor;
static double s_anchor_t;
static unsigned s_late_ticks;            // late ticks seen (one per game tick)
static bool s_have_last_box, s_step_known;   // the player's step over the last tick (next tick's eyes)
static double s_last_x, s_last_y, s_last_z, s_step_x, s_step_z;
static unsigned s_last_box_tick;
static bool s_have_cam;                  // camera history for the flick test
static float s_last_cam_yaw, s_last_cam_pitch;

static void reset_look() {
    s_look_owned = false;
    s_last_found_t = 0.0;
    s_have_anchor = false;
    s_have_last_box = false;
    s_step_known = false;
    s_have_cam = false;
}

static void reset_state() {
    reset_look();
    s_pulse_holding = false;
    s_rotating = 0;
    s_placement_count = 0;
    s_pulse_pending = 0;
    s_pulse_active = false;
    s_handles_right_click = true;
    s_jtx = false;
    s_qxvq = time_now();
    s_click_armed = false;
    s_jump_mode = false;
}

static bool pulse_active() {   // isSneakPulseActive
    if (s_pulse_pending > 0) {
        s_pulse_pending--;
        s_pulse_active = true;
    }
    return s_pulse_active;
}
static void record_placement() {   // recordPlacement(sneakEvery)
    int every = (int)bridge_assist_sneak_every.value;
    if (every < 1) every = 1;
    if (++s_placement_count >= every) {
        s_placement_count = 0;
        s_pulse_pending = 1;
    }
}

static inline bool prevent_mode() { return false; }   // "On doubleshift: Prevent" removed; Avoid double-sneaking covers it
static void prevent_reset(double now) {
    s_handles_right_click = true;
    s_jtx = false;
    s_qxvq = now;
}

// mc.objectMouseOver as a block hit
static bool mouse_over_hit(J &j, Hit *h) {
    jobject mop = j.t->GetObjectField(j.env, j.mc, j.ids->Minecraft_objectMouseOver);
    if (exc(j) || !mop) return false;
    bool r = read_hit(j, mop, h);
    del(j, mop);
    return r;
}

// mAdl: should the module let right clicks through? (Prevent). Jade runs it every frame and on every right click.
static void update_prevent(J &j) {
    double now = time_now();
    if (prevent_mode() && !screen_open(j) && !is_flying(j)) {
        MoveIn mi = movement_input(j);
        if (diagonal_edge_pose(j, mi, camera_rotation(j))) {
            if (held_stack(j).block) {
                Hit h;
                if (mouse_over_hit(j, &h)) {
                    if (!hit_point_safe(h)) {
                        s_handles_right_click = true;
                        s_jtx = true;
                        s_qxvq = now;
                    } else if (!s_jtx || now - s_qxvq >= 0.3) {
                        s_handles_right_click = false;
                    }
                }
            } else {
                prevent_reset(now);
            }
            return;
        }
    }
    prevent_reset(now);
}

// Jade conditions shared by the aim and the C08 counter ("Looking down" is 70 degrees in Jade)
static bool conditions_ok(J &j, const MoveIn &mi, BaRot cam) {
    if (bridge_assist_only_while_not_rising == 1 && mi.ok && mi.forward > 0.0f) return false;
    if (bridge_assist_only_when_looking_down == 1 && cam.pitch < 70.0f) return false;
    if (bridge_assist_holding_right_click.value && !right_mouse_held(j)) return false;
    return true;
}

// Jade shouldAimOnDoubleShift + the onRotation conditions (Sneak mode, On doubleshift = Aim): diagonal backwards pose,
// predicted box beyond the edge offset, crosshair on a safe point. Screen / flying / held block checked by the caller.
// The Aim pose without the edge test: diagonal backwards pose, conditions, crosshair on a safe point.
static bool doubleshift_aim_pose(J &j, const MoveIn &mi, BaRot cam, double reach) {
    if (!sneak_mode() || doubleshift() != DS_AIM) return false;
    if (!diagonal_edge_pose(j, mi, cam) || !conditions_ok(j, mi, cam)) return false;
    Tracer tr = tracer(j);
    Hit h;
    bool ok = trace_block_hit(j, tr, reach, cam.yaw, cam.pitch, &h) && hit_point_safe(h);
    del(j, tr.eye);
    return ok;
}
// "Would fall" edge for the Aim pose: Stitch's place-ahead edge (kPlaceAheadEdgeDistance 0.30, where the next
// step leaves the block: the box is 0.6 wide, so beyond 0.30 nothing under the predicted box supports it). The
// side face the aim needs only comes into sight once the eyes are past the edge; an Edge offset sneak (0..0.3,
// Randomize lowers it) predicts a step ahead and crouched before that, on every block. Stitch uses this
// last-moment edge for its no-sneak place mode for that reason.
static const double PLACE_AHEAD_EDGE = 0.30;
static bool would_fall(J &j, const MoveIn &mi) {
    float s = mi.strafe, f = mi.forward;
    if (mi.sneak) {   // where the player would be without a sneak (Stitch: the uncut input, vanilla cuts 0.3x)
        s /= 0.3f;
        f /= 0.3f;
    }
    bool none;
    double dist = edge_distance(j, predicted_box(j, s, f), &none);
    return none || dist > PLACE_AHEAD_EDGE;
}

static bool doubleshift_aim_applies(J &j, const MoveIn &mi, BaRot cam, double reach) {
    bool none;
    double dist = edge_distance(j, predicted_box(j, mi.strafe, mi.forward), &none);
    // isBeyondEdgeOffset; also whenever the next tick's would-fall test fires, so the aim is always on the
    // player for the click that comes right before that test (Edge offset caps at 0.30, this only differs while
    // sneaking, where Jade's prediction uses the 0.3x input)
    if (!(none || dist > (double)bridge_assist_edge_margin) && !would_fall(j, mi)) return false;
    return doubleshift_aim_pose(j, mi, cam, reach);
}
// Set by slot 17 for Slinky's edge check: -1 = its own edge check, 0 / 1 = the Aim pose's would-fall result.
extern "C" int bridge_assist_jade_edge_override = -1;

// ------------------------------------------------------------------------------------------------------------
// hooks
// ------------------------------------------------------------------------------------------------------------
extern "C" void bridge_assist_jade_on_toggle(void *desc, unsigned char on) {
    if (desc != (void *)&bridge_assist_module_descriptor) return;
    (void)on;
    reset_state();
}

// slot 13: keep the engine's silent rotation (with movement fix) on while this tick's aim is set
extern "C" void bridge_assist_jade_rotation_flag(void *event) {
    if (s_rotating == 1 && event) *(unsigned short *)((char *)event + 8) = 0x101;
}

// slot 1 (every frame): Jade onRenderTick(END) -> mAdl
extern "C" void bridge_assist_jade_on_frame(void *event) {
    if (!prevent_mode()) {
        prevent_reset(time_now());
        return;
    }
    Ctx *ctx = event ? ((Hook *)event)->ctx : nullptr;
    J j;
    if (!begin_light(j, ctx)) return;
    update_prevent(j);
    end(j);
}

// slot 17 (before the player moves). 0 = run the original sneak logic, 1 = handled (Pre Place), 2 = release
// ("Holding right click" not met in Sneak mode), 3 = run the original sneak logic with "Sneak key pressed" off
// (Pre Place "Sneak on jump").
extern "C" int bridge_assist_jade_tick(Ctx *ctx) {
    bridge_assist_jade_edge_override = -1;
    if (!pre_place()) {
        s_jump_mode = false;
        if (!ctx || !ctx->jvm || !ctx->minecraft) return 0;
        if (bridge_assist_holding_right_click.value) {
            Jvm *jvm = (Jvm *)ctx->jvm;
            if (!jvm->ids || !jvm->env || !slinky_jni(jvm->env)) return 0;
            JNIEnv *env = jvm->env;
            auto t = slinky_jni(env);
            if (t->PushLocalFrame(env, 16) < 0) {
                if (t->ExceptionCheck(env)) t->ExceptionClear(env);
                return 0;
            }
            J j;
            j.jvm = jvm;
            j.env = env;
            j.t = t;
            j.ids = jvm->ids;
            j.mc = (jobject)ctx->minecraft;
            bool down = right_mouse_held(j);
            end(j);
            if (!down) return 2;
        }
        // On doubleshift = Aim, in the Aim pose: Slinky's sneak logic runs with its edge check replaced by the
        // would-fall test. The aim set in the last late tick is on the player before this tick's getMouseOver and
        // right click (runTick input block, before this onUpdate slot), so a block placed on the aimed side face is
        // already in the world here and gives the predicted box ground: no sneak. No click, no valid pitch or no
        // face hit -> the predicted box leaves the block and the sneak fires (with Unsneak delay etc. as usual).
        if (doubleshift() == DS_AIM) {
            J j;
            if (begin(j, ctx)) {
                if (!screen_open(j) && !is_flying(j) && held_stack(j).block) {
                    MoveIn mi = movement_input(j);
                    if (doubleshift_aim_pose(j, mi, camera_rotation(j), block_reach(j)))
                        bridge_assist_jade_edge_override = would_fall(j, mi) ? 1 : 0;
                }
                end(j);
            }
        }
        return 0;
    }
    // Pre Place: the original edge sneaking stays off
    J j;
    if (!begin(j, ctx)) return 1;
    int ret = 1;
    jobject key = key_binding(j, 7);   // keyBindSneak
    if (key) {
        BaRot cam = camera_rotation(j);
        MoveIn mi = movement_input(j);   // still last tick's input here, as in Jade's onMoveInput
        bool usable = !screen_open(j) && !is_flying(j);
        bridge_assist_placing = bridge_assist_activation_mode != 0 && usable && conditions_ok(j, mi, cam);   // "Select blocks"
        bool sneak = false;
        if (pulse_active()) {
            sneak = true;
            // isFarFromEdge: MovementPrediction reads mc.thePlayer.movementInput, which onMoveInput sees before
            // this tick's values are written (last tick's forward/strafe, with last tick's sneak slowdown)
            bool none;
            double dist = edge_distance(j, predicted_box(j, mi.strafe, mi.forward), &none);
            if (!(none || dist > 0.0)) s_pulse_active = false;   // !isFarFromEdge: last sneaking tick
        }
        // "Sneak on jump" (Slinky's sneak logic, as in Sneak mode): while rising off the ground, and until that
        // jump sneak is released, the original logic drives the sneak key. The pulse goes first.
        bool pressed = j.t->GetBooleanField(j.env, key, j.ids->KeyBinding_pressed) != 0;
        exc(j);
        bool rc_ok = !bridge_assist_holding_right_click.value || right_mouse_held(j);
        bool rising = !j.on_ground && !(0.0 > j.my);
        if (!sneak && bridge_assist_also_air_while_falling == 1 && rc_ok && (rising || (s_jump_mode && pressed))) {
            s_jump_mode = true;
            s_pulse_holding = false;   // the jump sneak owns the key now
            ret = 3;
        } else {
            s_jump_mode = false;
            if (sneak) {
                java_set_key_binding_pressed(j.jvm, key, 1);
                bridge_assist_sneak_held_by_us = 1;
                s_pulse_holding = true;
                bridge_assist_restrict_placing_edge = bridge_assist_edge_only_placing;   // "Avoid double-sneaking"
            } else if (!s_pulse_holding && bridge_assist_pre_place_safety.value && usable) {
                // "Safety sneak" (Stitch Pre place: DecideTick placeAheadEdge): Slinky's sneak logic runs with its edge
                // check replaced by the would-fall test at the 0.30 place-ahead edge, the last moment the box still
                // stands on the block. The face the look aims at only comes into sight once the eyes are past the
                // edge, and the next tick's right click places there before this test, so it only catches a block
                // that did not go down in time (no click, no face in reach) instead of walking off. Without a block
                // in hand or with a condition off, the normal Edge offset check (as Stitch).
                ret = 3;
                if (held_stack(j).block && conditions_ok(j, mi, cam)) bridge_assist_jade_edge_override = would_fall(j, mi) ? 1 : 0;
            } else if (bridge_assist_sneak_held_by_us == 1) {
                java_set_key_binding_pressed(j.jvm, key, java_get_key_binding_key_code(j.jvm, key) ? 1 : 0);
                bridge_assist_sneak_held_by_us = 0;
                s_pulse_holding = false;
            } else {
                s_pulse_holding = false;
            }
        }
        exc(j);
        del(j, key);
    }
    end(j);
    return ret;
}

// slot 14 (right before clickMouse / rightClickMouse). Returns 1 when the right click is cancelled (Prevent).
struct ClickEv { char padding_00[8]; Ctx *ctx; unsigned char phase; unsigned char cancel; };   // phase 0 = rightClickMouse
extern "C" unsigned char bridge_assist_jade_on_click(void *event) {
    ClickEv *e = (ClickEv *)event;
    s_click_armed = false;
    if (!e || e->phase != 0) return 0;
    bool prevent = prevent_mode();
    if (!pre_place() && !prevent) return 0;
    J j;
    if (!begin(j, e->ctx)) return 0;
    unsigned char cancel = 0;
    if (prevent) {   // onRightClick: mAdl, then cancel
        update_prevent(j);
        if (!s_handles_right_click) {
            e->cancel = 1;
            cancel = 1;
        }
    }
    if (!cancel && pre_place()) {
        // rightClickMouse sends a C08 with a face (Jade's placement count) when it is not mining and the
        // crosshair is on a non-air block, whatever the outcome of the placement and whatever is held
        Hit h;
        bool hitting = false;
        jobject pc = j.t->GetObjectField(j.env, j.mc, j.ids->Minecraft_playerController);
        if (pc && j.ids->PlayerControllerMP_isHittingBlock)
            hitting = j.t->GetBooleanField(j.env, pc, j.ids->PlayerControllerMP_isHittingBlock) != 0;
        del(j, pc);
        if (exc(j)) hitting = true;
        if (!hitting && mouse_over_hit(j, &h) && block_id_at(j, h.bx, h.by, h.bz) > 0) {
            s_click_block_held = held_stack(j).block;   // C08 stack = the held stack before the click
            s_click_armed = true;
        }
    }
    end(j);
    return cancel;
}

// slot 15 (right after rightClickMouse): the C08 went out -> canSneakForPlacement -> sneak pulse counter
extern "C" void bridge_assist_jade_on_click_post(void *event) {
    ClickEv *e = (ClickEv *)event;
    if (!e || e->phase != 0 || !s_click_armed) return;
    s_click_armed = false;
    if (!pre_place()) return;
    if (bridge_assist_only_few_ticks_after_landing == 1 && !s_click_block_held) return;   // "Holding blocks"
    J j;
    if (!begin_light(j, e->ctx)) return;
    if (!screen_open(j) && !is_flying(j)) {
        MoveIn mi = movement_input(j);
        if (conditions_ok(j, mi, camera_rotation(j))) record_placement();
    }
    end(j);
}

// ------------------------------------------------------------------------------------------------------------
// the place look (Stitch bridgeAssist.cpp UpdatePrePlace / ReleasePrePlace + bridgeAssistAimPolicy.h)
// ------------------------------------------------------------------------------------------------------------
static const double PP_HOLD_S = 0.4;            // kPrePlaceHoldMs: hold the look this long between two blocks
static const float PP_HOLD_YAW_DEG = 5.0f;      // kPrePlaceHoldYawDeg: ...while still facing the way it found the face
static const double PP_ANCHOR_S = 4.0;          // kPrePlaceAnchorMs
static const float PP_SMALL_FIX_DEG = 2.0f;     // kPlaceLookSmallFixDeg
static const double PP_WAIT_PAST_FACE = 0.28;   // kPlaceLookWaitPastFace (under the 0.30 safety sneak edge)

static float pp_rand() { return (float)rnd01(); }

// PlaceLookDrift: one tick of the held look toward the anchor (35 % of the gap, at most 0.84..1.92 deg, 0.4 deadband)
static float place_look_drift(float sent, float anchor) {
    float gap = anchor - sent;
    if (fabs_(gap) <= 0.4f) return sent;
    float cap = 1.2f * (0.7f + 0.6f * pp_rand());
    float step = fabs_(gap) * 0.35f;
    if (step > cap) step = cap;
    return clampf(sent + (gap > 0.0f ? step : -step), -90.0f, 90.0f);
}
static void note_on_face(float pitch, double now) {   // NotePlaceLookOnFace / PlaceLookAnchor
    bool have = s_have_anchor && now >= s_anchor_t && now - s_anchor_t <= PP_ANCHOR_S;
    s_anchor = have ? s_anchor + (pitch - s_anchor) * 0.3f : pitch;
    s_have_anchor = true;
    s_anchor_t = now;
}
// PrePlaceReturnStep: one tick of the walk back to the camera; false once within 1 degree (let go then)
static bool return_step(float sy, float sp, float cy, float cp, float *oy, float *op) {
    float dy = wrap180(cy - sy), dp = cp - sp;
    float size = (float)sqrt((double)(dy * dy + dp * dp));
    if (!(size > 1.0f)) return false;
    float base = 1.5f + 1.5f * pp_rand();
    float share = 0.45f + 0.15f * pp_rand();
    float step = size > base ? (size - base) * share + base : size;
    float cap = 8.0f + 4.0f * pp_rand();
    if (step > cap) step = cap;
    float k = step / size;
    *oy = sy + dy * k;
    *op = clampf(sp + dp * k, -90.0f, 90.0f);
    return true;
}
// PrePlaceCameraFlicked: the camera turned more than 20 deg of yaw or 8 of pitch since the last tick
static bool camera_flicked(BaRot cam) {
    bool flick = s_have_cam && (fabs_(wrap180(cam.yaw - s_last_cam_yaw)) > 20.0f || fabs_(cam.pitch - s_last_cam_pitch) > 8.0f);
    s_have_cam = true;
    s_last_cam_yaw = cam.yaw;
    s_last_cam_pitch = cam.pitch;
    return flick;
}
// NotePreMotionStep: the box centre one tick apart, on the ground at one height -> the step for the next tick's eyes
static void note_step(J &j) {
    s_step_known = false;
    double x = (j.bminx + j.bmaxx) * 0.5, y = j.bminy, z = (j.bminz + j.bmaxz) * 0.5;
    if (s_have_last_box && s_last_box_tick + 1 == s_late_ticks && j.on_ground) {
        double dy = y - s_last_y;
        if (dy < 1.0e-3 && dy > -1.0e-3) {
            s_step_x = x - s_last_x;
            s_step_z = z - s_last_z;
            s_step_known = s_step_x < 0.5 && s_step_x > -0.5 && s_step_z < 0.5 && s_step_z > -0.5;
        }
    }
    s_have_last_box = true;
    s_last_x = x;
    s_last_y = y;
    s_last_z = z;
    s_last_box_tick = s_late_ticks;
}
static bool attack_held(J &j) {   // GameKeybinds::IsPhysicalDown(Attack): keyBindAttack
    jobject k = key_binding(j, 0);
    if (!k) return false;
    bool r = java_get_key_binding_key_code(j.jvm, k);
    exc(j);
    del(j, k);
    return r;
}

// Sends (yaw, pitch) as the next tick's silent look from the last sent (cy, cp): whole mouse steps, as the
// engine applies them. Returns false when a higher-priority module owns the rotation this tick.
static bool send_look(J &j, float cy, float cp, float yaw, float pitch, float *sent_pitch) {
    if (!update_rotation_priority_peak(AIM_PRIORITY)) return false;
    jobject gs = j.t->GetObjectField(j.env, j.mc, j.ids->Minecraft_gameSettings);
    float sens = gs ? j.t->GetFloatField(j.env, gs, j.ids->GameSettings_mouseSensitivity) : 0.5f;
    del(j, gs);
    exc(j);
    float q[2];
    quantize(yaw, pitch, cy, cp, sens, q);
    // the engine applies the offset in whole steps, truncating: a 1/1000 step nudge keeps float error
    // from dropping a step (as Clutch Assist)
    float f = sens * 0.6f + 0.2f;
    float step = f * f * f * 1.2f;
    float dy = q[0] - cy, dp = q[1] - cp;
    if (dy != 0.0f) dy += (dy > 0.0f ? 1.0f : -1.0f) * step * 0.001f;
    if (dp != 0.0f) dp += (dp > 0.0f ? 1.0f : -1.0f) * step * 0.001f;
    apply_silent_rotation(BaRot{dy, dp});
    s_rotating = 1;
    if (sent_pitch) *sent_pitch = q[1];
    return true;
}

// ReleasePrePlace: hard = the server look goes back to the camera at once (Bridge Assist off, a menu, flying,
// no block in hand, Attack held, a camera flick); soft = while we still hold the look it walks back a capped
// step per tick (8..12 deg) and lets go within a degree. Before, every release (= after EVERY block, as the
// placed block covers the face) snapped the server pitch back to the camera in one packet.
static void release_look(J &j, bool hard, BaRot cam, float cy, float cp) {
    s_last_found_t = 0.0;
    if (!hard && s_look_owned) {
        float ny, np;
        if (return_step(cy, cp, cam.yaw, cam.pitch, &ny, &np) && send_look(j, cy, cp, ny, np, nullptr)) return;
    }
    s_look_owned = false;
}

// slot 18 (after the player moved and sent this tick's C03): the look for the next tick's block pick and right
// click, aimed from the eyes that pick traces from (the moved eyes). One aim per tick: Pre Place aims whenever a
// face is in sight (and holds / walks back between blocks); "On doubleshift: Aim" adds the diagonal-pose aim in
// Sneak mode and is covered by the Pre Place aim in Pre Place (same rotation).
extern "C" void bridge_assist_jade_late_tick(Hook *hook) {
    s_rotating = 0;
    s_late_ticks++;
    bool ds_aim = doubleshift() == DS_AIM;
    if (!pre_place() && !ds_aim) {
        reset_look();
        return;
    }
    Ctx *ctx = hook ? hook->ctx : nullptr;
    J j;
    if (!begin(j, ctx)) {
        s_look_owned = false;
        return;
    }
    double now = time_now();
    BaRot cam = camera_rotation(j);
    bool flick = camera_flicked(cam);
    note_step(j);
    // last sent rotation: the player's (server) rotation plus what other modules queued this tick
    BaRot er = get_entity_rotation(j.jvm, j.player);
    BaRot off = get_silent_rotation_offset();
    float cy = er.yaw + off.yaw, cp = er.pitch + off.pitch;
    if (screen_open(j) || is_flying(j) || !held_stack(j).block || flick || attack_held(j)) {
        release_look(j, true, cam, cy, cp);
        end(j);
        return;
    }
    MoveIn mi = movement_input(j);
    double reach = block_reach(j);
    bool aim = pre_place() ? conditions_ok(j, mi, cam) : doubleshift_aim_applies(j, mi, cam, reach);   // shouldAimOnDoubleShift
    if (!aim) {
        release_look(j, false, cam, cy, cp);
        end(j);
        return;
    }
    float target = cp;
    bool saw_face = find_placement_pitch(j, cam.yaw, cp, reach, &target);
    bool waited = false;
    if (saw_face) {
        s_last_found_t = now;
        s_last_found_yaw = cam.yaw;
        // PlaceLookCanWait (Pre Place with the safety sneak only): a turn bigger than a hand correction waits a
        // tick when the next tick's eyes see a face under the held look, at most 0.28 past it (before the 0.30
        // safety sneak), so the look stays steady instead of nodding onto every block.
        double past = 0.0;
        if (pre_place() && bridge_assist_pre_place_safety.value && s_look_owned && s_step_known &&
            fabs_(target - cp) > PP_SMALL_FIX_DEG && on_face_next_tick(j, s_step_x, s_step_z, cam.yaw, cp, reach, &past) &&
            past > 0.0 && past <= PP_WAIT_PAST_FACE) {
            target = cp;
            waited = true;
        }
    } else if (s_look_owned && s_last_found_t != 0.0 && now - s_last_found_t <= PP_HOLD_S && j.on_ground &&
               fabs_(wrap180(cam.yaw - s_last_found_yaw)) <= PP_HOLD_YAW_DEG) {
        // between two blocks (the placed block covers the face): hold the pitch, drifting toward the anchor,
        // instead of springing back to the camera and down again for the next block
        bool anchor_fresh = s_have_anchor && now >= s_anchor_t && now - s_anchor_t <= PP_ANCHOR_S;
        target = anchor_fresh ? place_look_drift(cp, s_anchor) : cp;
    } else {
        release_look(j, false, cam, cy, cp);
        end(j);
        return;
    }
    // Jade's turn (speed 15, 20 % randomization): onto the face, or the yaw catching up while it holds
    float sm[2];
    interpolate(cy, cp, cam.yaw, target, 15, 20.0f, sm);
    float sent = sm[1];
    if (send_look(j, cy, cp, sm[0], sm[1], &sent)) {
        s_look_owned = true;
        if (saw_face && !waited && fabs_(sent - target) < 0.5f) note_on_face(sent, now);
    } else {
        s_look_owned = false;
    }
    end(j);
}

// Adds the slots Bridge Assist's descriptor lacks: 1 (frame: Prevent state), 13 (rotation flag) and 15 (after the
// right click). Called once from create_module_manager, before the manager reads the descriptors.
extern "C" void bridge_assist_jade_patch() {
    static bool done;
    if (done) return;
    done = true;
    ModDesc &d = bridge_assist_module_descriptor;
    if (!d.slot[EV_FRAME].f) d.slot[EV_FRAME].f = bridge_assist_jade_on_frame;
    if (!d.slot[EV_ROTATION].f) d.slot[EV_ROTATION].f = bridge_assist_jade_rotation_flag;
    if (!d.slot[EV_ATTACK_POST].f) d.slot[EV_ATTACK_POST].f = bridge_assist_jade_on_click_post;
}
