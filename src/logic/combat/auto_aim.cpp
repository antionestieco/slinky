// Auto Aim - 1:1 port of OpenJade's Auto Aim.
// Source: JadeClient jade/client/module/combat/AutoAim.java (+ AutoAim$1 = Action, AutoAim$2 = RodState) and
// combat/autoaim/: MotionPredictor (+$1 collision check, $2 model, $3 sample, $4 per-entity state), AimSolver
// (+$1 candidate, $2 projectile kind, $3 trace result), EntityPositionTracker (+$0 queued update, $1 position),
// TargetPrediction, AimResult (+$0 status); shared/ProjectileMotion; the RotationHandler / RotationUtils behaviour
// it uses (RotationEvent priority 55, silent look with movement fix, GCD quantisation against lastSentRotation).
//
// Timing, Jade's order (one runTick):
//   TickStartEvent (runTick head)            -> slot 0 (EV_TICK: runTick, right after getMouseOver), first part
//   RotationEvent (right before getMouseOver) -> slot 0, second part: the look goes straight onto the player as the
//                                               engine's silent rotation (camera stays, movement fix on, slot 13 keeps it
//                                               on); getMouseOver of this tick already ran with the old look, as in Jade
//   input block                               -> (vanilla)
//   PreUpdateEvent (EntityPlayerSP.onUpdate)  -> slot 17 (EV_PLAYER_UPDATE): release the bow / cast / reel the rod
//   C03 of the tick                           -> slot 18 (EV_LATE_TICK) records the look it carried (lastSentRotation)
//   PacketReceiveEvent (netty thread)         -> slot 2 (EV_PACKET_RECEIVED, arrival only)
//   RenderWorldLastEvent                      -> slot 6 (EV_RENDER_WORLD): Visualise
//
// Collision checks (MotionPredictor$1.isPositionClear = World.getCollidingBoundingBoxes(target, box).isEmpty()) use the
// block collision boxes of World.getCollisionBoxes, fetched per 4x4x4 region once per tick and tested here (thousands
// of checks per solve; one JNI query each would stall the tick). Entity collision boxes (boats / minecarts) are not
// included.
//
// Crash safety: every handler runs in its own JNI local frame; every Java call is followed by an exception check;
// missing members disable the module (or the feature) instead of calling with a 0 ID.
#include "slinky/newmod.h"

extern "C" BoolSetting auto_aim_bow, auto_aim_rod, auto_aim_players, auto_aim_teammates, auto_aim_invisible;
extern "C" NumSetting auto_aim_fov, auto_aim_range, auto_aim_bow_flight, auto_aim_minimum_confidence;
extern "C" EnumSetting auto_aim_rod_mode;
extern "C" NumSetting auto_aim_minimum_rod_range, auto_aim_maximum_rod_range, auto_aim_cooldown;
extern "C" BoolSetting auto_aim_not_holding_left, auto_aim_not_holding_right, auto_aim_holding_weapon, auto_aim_opponent_looking;
extern "C" BoolSetting auto_aim_visualise;
extern "C" ModDesc auto_aim_module;

struct AaRot { float yaw, pitch; };
FN(AaRot, get_entity_rotation, (Jvm *jvm, jobject object));
FN(AaRot, get_silent_rotation_offset, ());
FN(AaRot, get_silent_rotation, ());
FN(void, apply_silent_rotation, (AaRot rotation));
FN(bool, update_rotation_priority_peak, (unsigned v));
FN(unsigned char, is_silent_rotation_active, ());
FN(void, set_entity_rotation, (Jvm *jvm, jobject object, AaRot rotation));
FN(void, set_entity_prev_rotation, (Jvm *jvm, jobject object, AaRot rotation));
FN(void, apply_player_rotation, (Ctx *ctx, bool on, unsigned char moveFix, unsigned char useTarget, AaRot target));
FN(void, java_entity_player_sp_render_arm_pitch, (Jvm *jvm, jobject object, AaRot rotation));
FN(void, java_entity_player_sp_prev_render_arm_pitch, (Jvm *jvm, jobject object, AaRot rotation));
FN(jobject, get_minecraft, (Jvm *jvm));
FN(jobject, get_world, (Jvm *jvm, void *minecraft));
FN(bool, entity_flags_has, (void *jvm, void *entity, int mask));            // 1 team-mate (Teams), 2 bot (Anti Bot), 4 friend
FN(unsigned char, is_holding_accepted_weapon, (void *jvm, void *player));   // Weapons setting (ClientUtils.isHoldingWeapon)
FN(double, time_now, ());
FN(void, disable_vertex_array_state, ());
extern "C" unsigned rotation_priority_peak;
extern "C" float gui_accent_color_setting_field_0x8, gui_accent_color_setting_field_0xc, gui_accent_color_setting_field_0x10;
extern "C" void (**ptr_to_pGlLineWidth)(float);
extern "C" void (**ptr_to_pGlColor4f)(float, float, float, float);
extern "C" void (**ptr_to_pGlEnableClientState)(unsigned);
extern "C" void (**ptr_to_pGlVertexPointer)(int, unsigned, int, const void *);
extern "C" void (**ptr_to_pGlDrawArrays)(unsigned, int, int);

extern "C" {
double sin(double);
double cos(double);
double atan2(double, double);
double sqrt(double);
double floor(double);
double pow(double, double);
float fmodf(float, float);
}

// Jade RotationEvent.PRIORITY_CRITICAL (55): above every Slinky rotation claim except Clutch Assist's exclusive one
// (Head Hitter 1000, Block In 500, Bridge Assist 300, KB/Void Displace 200, Aim Assist 100).
static const unsigned AA_PRIORITY = 2000;

typedef unsigned long long u64;
static const double DMAX = 1.7976931348623157e308;
static const double PI = 3.141592653589793;
static const double JNAN = __builtin_nan("");
static const int ITEM_BOW = 261, ITEM_FISHING_ROD = 346;

// ------------------------------------------------------------------------------------------------------------
// Java Math / MathHelper
// ------------------------------------------------------------------------------------------------------------
static inline double dabs(double v) { return v < 0 ? -v : v; }
static inline float fabs_(float v) { return v < 0 ? -v : v; }
static inline double dmin(double a, double b) { return a < b ? a : b; }   // Math.min / max (no NaN here)
static inline double dmax(double a, double b) { return a > b ? a : b; }
static inline bool isnan_(double v) { return v != v; }
static inline double jceil(double v) { return -floor(-v); }
static inline double jexp(double v) { return pow(2.718281828459045, v); }
static inline double jrint(double v) {   // Math.rint: nearest, ties to even
    double f = floor(v), d = v - f;
    if (d < 0.5) return f;
    if (d > 0.5) return f + 1.0;
    if (!(f > -4.0e18 && f < 4.0e18)) return f;   // exact already (no libm trunc: not in the import list)
    return ((long long)f & 1) == 0 ? f : f + 1.0;
}
static inline long long jround(double v) { return (long long)floor(v + 0.5); }   // Math.round
static inline double to_rad(double d) { return d / 180.0 * PI; }                  // Java 8 Math.toRadians
static inline double to_deg(double r) { return r * 180.0 / PI; }                  // Java 8 Math.toDegrees
static inline double clampd(double v, double lo, double hi) { return dmax(lo, dmin(hi, v)); }
static inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
static inline float wrap180(float v) {   // MathHelper.wrapAngleTo180_float
    v = fmodf(v, 360.0f);
    if (v >= 180.0f) v -= 360.0f;
    if (v < -180.0f) v += 360.0f;
    return v;
}
static inline bool same_bits(double a, double b) {   // Double.doubleToLongBits(a) == doubleToLongBits(b)
    if (isnan_(a) || isnan_(b)) return isnan_(a) && isnan_(b);
    return __builtin_bit_cast(u64, a) == __builtin_bit_cast(u64, b);
}
static inline double sq(double v) { return v * v; }

// ------------------------------------------------------------------------------------------------------------
// AxisAlignedBB
// ------------------------------------------------------------------------------------------------------------
struct BB { double x0, y0, z0, x1, y1, z1; };
struct V3 { double x, y, z; };
static inline BB expand(BB b, double e) { return BB{b.x0 - e, b.y0 - e, b.z0 - e, b.x1 + e, b.y1 + e, b.z1 + e}; }
static inline bool intersects(const BB &a, const BB &b) {   // AxisAlignedBB.intersectsWith (strict)
    return b.x1 > a.x0 && b.x0 < a.x1 && b.y1 > a.y0 && b.y0 < a.y1 && b.z1 > a.z0 && b.z0 < a.z1;
}
static inline double dist2(V3 a, V3 b) { return sq(b.x - a.x) + sq(b.y - a.y) + sq(b.z - a.z); }
// AxisAlignedBB.calculateIntercept(a, b): the six face planes in order (minX, maxX, minY, maxY, minZ, maxZ), each
// skipped when the segment is ~parallel (d^2 < 1e-7), crossing within [0, 1] and inside the face (inclusive); nearest wins
static bool intercept(const BB &bb, V3 a, V3 b, V3 *out) {
    double d[3] = {b.x - a.x, b.y - a.y, b.z - a.z}, o[3] = {a.x, a.y, a.z};
    double lo[3] = {bb.x0, bb.y0, bb.z0}, hi[3] = {bb.x1, bb.y1, bb.z1};
    bool found = false;
    V3 best = {};
    double bestd = 0;
    for (int k = 0; k < 3; k++) {
        if (d[k] * d[k] < 1.0E-7) continue;
        for (int s = 0; s < 2; s++) {
            double t = ((s ? hi[k] : lo[k]) - o[k]) / d[k];
            if (!(t >= 0.0 && t <= 1.0)) continue;
            V3 p = {o[0] + d[0] * t, o[1] + d[1] * t, o[2] + d[2] * t};
            double pc[3] = {p.x, p.y, p.z};
            int k1 = (k + 1) % 3, k2 = (k + 2) % 3;
            if (!(pc[k1] >= lo[k1] && pc[k1] <= hi[k1] && pc[k2] >= lo[k2] && pc[k2] <= hi[k2])) continue;
            double dd = dist2(a, p);
            if (!found || dd < bestd) { found = true; best = p; bestd = dd; }
        }
    }
    if (found) *out = best;
    return found;
}

// ------------------------------------------------------------------------------------------------------------
// JNI context
// ------------------------------------------------------------------------------------------------------------
struct J {
    Jvm *jvm;
    JNIEnv *env;
    const JNINativeInterface_ *t;
    JIds *ids;
    jobject mc, world, player;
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

static unsigned char s_looked_up, s_ok;
static jfieldID f_server_x, f_server_y, f_server_z, f_width, f_height, f_death_time, f_yaw_head, f_fish_entity, f_caught,
    f_entity_ids;
static jmethodID m_eye_height, m_is_invisible, m_is_blocking, m_item_in_use, m_held_item, m_can_see, m_amplifier,
    m_stop_using, m_use_item, m_sync_item, m_player_info, m_response_time, m_collision_boxes;
static jclass c_item_block, c_potion_effect, c_s13, c_fish_hook;
static jobject g_potion_jump;   // Potion.jump (global ref)

static void lookup(J &j) {
    if (s_looked_up) return;
    s_looked_up = 1;
    Jvm *jvm = j.jvm;
    JIds *ids = j.ids;
    jclass cls = 0;
    ext_field(jvm, &f_server_x, ids->Entity, {"bW", "serverPosX", "field_70118_ct"}, {"I", "I", "I"}, false);
    ext_field(jvm, &f_server_y, ids->Entity, {"bX", "serverPosY", "field_70117_cu"}, {"I", "I", "I"}, false);
    ext_field(jvm, &f_server_z, ids->Entity, {"bY", "serverPosZ", "field_70116_cv"}, {"I", "I", "I"}, false);
    ext_field(jvm, &f_width, ids->Entity, {"J", "width", "field_70130_N"}, {"F", "F", "F"}, false);
    ext_field(jvm, &f_height, ids->Entity, {"K", "height", "field_70131_O"}, {"F", "F", "F"}, false);
    ext_field(jvm, &f_death_time, ids->EntityLivingBase, {"ax", "deathTime", "field_70725_aQ"}, {"I", "I", "I"}, false);
    ext_field(jvm, &f_yaw_head, ids->EntityLivingBase, {"aK", "rotationYawHead", "field_70759_as"}, {"F", "F", "F"}, false);
    ext_field(jvm, &f_fish_entity, ids->EntityPlayer, {"bG", "fishEntity", "field_71104_cf"},
              {"Lur;", "Lnet/minecraft/entity/projectile/EntityFishHook;", "Lnet/minecraft/entity/projectile/EntityFishHook;"}, false);
    c_fish_hook = ext_class(jvm, &cls, {"ur", "net/minecraft/entity/projectile/EntityFishHook", "net/minecraft/entity/projectile/EntityFishHook"});
    if (c_fish_hook)
        ext_field(jvm, &f_caught, c_fish_hook, {"c", "caughtEntity", "field_146043_c"},
                  {"Lpk;", "Lnet/minecraft/entity/Entity;", "Lnet/minecraft/entity/Entity;"}, false);
    ext_method(jvm, &m_eye_height, ids->Entity, {"aS", "getEyeHeight", "func_70047_e"}, {"()F", "()F", "()F"}, false);
    ext_method(jvm, &m_is_invisible, ids->Entity, {"ax", "isInvisible", "func_82150_aj"}, {"()Z", "()Z", "()Z"}, false);
    ext_method(jvm, &m_is_blocking, ids->EntityPlayer, {"bW", "isBlocking", "func_70632_aY"}, {"()Z", "()Z", "()Z"}, false);
    ext_method(jvm, &m_item_in_use, ids->EntityPlayer, {"bQ", "getItemInUse", "func_71011_bu"},
               {"()Lzx;", "()Lnet/minecraft/item/ItemStack;", "()Lnet/minecraft/item/ItemStack;"}, false);
    ext_method(jvm, &m_held_item, ids->EntityLivingBase, {"bA", "getHeldItem", "func_70694_bm"},
               {"()Lzx;", "()Lnet/minecraft/item/ItemStack;", "()Lnet/minecraft/item/ItemStack;"}, false);
    ext_method(jvm, &m_can_see, ids->EntityLivingBase, {"t", "canEntityBeSeen", "func_70685_l"},
               {"(Lpk;)Z", "(Lnet/minecraft/entity/Entity;)Z", "(Lnet/minecraft/entity/Entity;)Z"}, false);
    cls = 0;
    c_potion_effect = ext_class(jvm, &cls, {"pf", "net/minecraft/potion/PotionEffect", "net/minecraft/potion/PotionEffect"});
    if (c_potion_effect) ext_method(jvm, &m_amplifier, c_potion_effect, {"c", "getAmplifier", "func_76458_c"}, {"()I", "()I", "()I"}, false);
    ext_method(jvm, &m_stop_using, ids->PlayerControllerMP, {"c", "onStoppedUsingItem", "func_78766_c"},
               {"(Lwn;)V", "(Lnet/minecraft/entity/player/EntityPlayer;)V", "(Lnet/minecraft/entity/player/EntityPlayer;)V"}, false);
    ext_method(jvm, &m_use_item, ids->PlayerControllerMP, {"a", "sendUseItem", "func_78769_a"},
               {"(Lwn;Ladm;Lzx;)Z",
                "(Lnet/minecraft/entity/player/EntityPlayer;Lnet/minecraft/world/World;Lnet/minecraft/item/ItemStack;)Z",
                "(Lnet/minecraft/entity/player/EntityPlayer;Lnet/minecraft/world/World;Lnet/minecraft/item/ItemStack;)Z"}, false);
    ext_method(jvm, &m_sync_item, ids->PlayerControllerMP, {"n", "syncCurrentPlayItem", "func_78750_j"}, {"()V", "()V", "()V"}, false);
    if (ids->NetHandlerPlayClient)
        ext_method(jvm, &m_player_info, ids->NetHandlerPlayClient, {"a", "getPlayerInfo", "func_175102_a"},
                   {"(Ljava/util/UUID;)Lbdc;", "(Ljava/util/UUID;)Lnet/minecraft/client/network/NetworkPlayerInfo;",
                    "(Ljava/util/UUID;)Lnet/minecraft/client/network/NetworkPlayerInfo;"}, false);
    if (ids->NetworkPlayerInfo)
        ext_method(jvm, &m_response_time, ids->NetworkPlayerInfo, {"c", "getResponseTime", "func_178853_c"}, {"()I", "()I", "()I"}, false);
    ext_method(jvm, &m_collision_boxes, ids->World, {"a", "getCollisionBoxes", "func_147461_a"},
               {"(Laug;)Ljava/util/List;", "(Lnet/minecraft/util/AxisAlignedBB;)Ljava/util/List;",
                "(Lnet/minecraft/util/AxisAlignedBB;)Ljava/util/List;"}, false);
    cls = 0;
    c_item_block = ext_class(jvm, &cls, {"yo", "net/minecraft/item/ItemBlock", "net/minecraft/item/ItemBlock"});
    cls = 0;
    c_s13 = ext_class(jvm, &cls, {"hb", "net/minecraft/network/play/server/S13PacketDestroyEntities",
                                  "net/minecraft/network/play/server/S13PacketDestroyEntities"});
    if (c_s13) ext_field(jvm, &f_entity_ids, c_s13, {"a", "entityIDs", "field_149100_a"}, {"[I", "[I", "[I"}, false);
    exc(j);
    if (ids->Potion && ids->Potion_potionTypes) {   // Potion.jump = potionTypes[8]
        jobject arr = j.t->GetStaticObjectField(j.env, ids->Potion, ids->Potion_potionTypes);
        if (exc(j)) arr = 0;
        jobject p = arr ? j.t->GetObjectArrayElement(j.env, (jobjectArray)arr, 8) : 0;
        if (exc(j)) p = 0;
        if (p) g_potion_jump = j.t->NewGlobalRef(j.env, p);
        del(j, p);
        del(j, arr);
    }
    s_ok = f_server_x && f_server_y && f_server_z && f_width && f_height && f_death_time && f_yaw_head && f_fish_entity &&
           m_eye_height && m_is_invisible && m_is_blocking && m_item_in_use && m_held_item && m_can_see && m_stop_using &&
           m_use_item && m_sync_item && ids->World_rayTraceBlocks && ids->Vec3__init_ && ids->World_getEntityByID &&
           ids->Mouse_isButtonDown;
}

static bool begin(J &j, Ctx *ctx, int frame) {
    if (!ctx || !ctx->jvm) return false;
    j.jvm = (Jvm *)ctx->jvm;
    if (!j.jvm->ids || !j.jvm->env) return false;
    j.env = j.jvm->env;
    j.t = slinky_jni(j.env);
    j.ids = j.jvm->ids;
    if (!j.t || j.ids->variant == 0) return false;   // 1.8 API only
    if (j.t->PushLocalFrame(j.env, frame) < 0) {
        exc(j);
        return false;
    }
    lookup(j);
    j.mc = (jobject)ctx->minecraft;
    j.world = (jobject)ctx->world;
    j.player = (jobject)ctx->player;
    return true;
}
static void end(J &j) {
    exc(j);
    j.t->PopLocalFrame(j.env, 0);
}

// ---- entity reads ----
static inline double posx(J &j, jobject e) { return j.t->GetDoubleField(j.env, e, j.ids->Entity_posX); }
static inline double posy(J &j, jobject e) { return j.t->GetDoubleField(j.env, e, j.ids->Entity_posY); }
static inline double posz(J &j, jobject e) { return j.t->GetDoubleField(j.env, e, j.ids->Entity_posZ); }
static inline int entity_id(J &j, jobject e) { return j.t->GetIntField(j.env, e, j.ids->Entity_entityId); }
static inline float eye_height(J &j, jobject e) {
    float v = j.t->CallFloatMethod(j.env, e, m_eye_height);
    if (exc(j)) v = 1.62f;
    return v;
}
static inline float ewidth(J &j, jobject e) { return j.t->GetFloatField(j.env, e, f_width); }
static inline float eheight(J &j, jobject e) { return j.t->GetFloatField(j.env, e, f_height); }
static inline bool is_dead(J &j, jobject e) { return j.t->GetBooleanField(j.env, e, j.ids->Entity_isDead) != 0; }
static inline float health(J &j, jobject e) {
    float v = j.t->CallFloatMethod(j.env, e, j.ids->EntityLivingBase_getHealth);
    if (exc(j)) v = 0.0f;
    return v;
}
static bool mouse_down(J &j, int b) {   // org.lwjgl.input.Mouse.isButtonDown
    bool v = j.t->CallStaticBooleanMethod(j.env, j.ids->Mouse, j.ids->Mouse_isButtonDown, b) != 0;
    if (exc(j)) v = false;
    return v;
}
static int item_id_of_stack(J &j, jobject st) {
    if (!st) return -1;
    jobject item = j.t->CallObjectMethod(j.env, st, j.ids->ItemStack_getItem);
    if (exc(j) || !item) return -1;
    int id = j.t->CallStaticIntMethod(j.env, j.ids->Item, j.ids->Item_getIdFromItem, item);
    if (exc(j)) id = -1;
    del(j, item);
    return id;
}
static bool stack_is_item_block(J &j, jobject st) {
    if (!st || !c_item_block) return false;
    jobject item = j.t->CallObjectMethod(j.env, st, j.ids->ItemStack_getItem);
    if (exc(j) || !item) return false;
    bool r = j.t->IsInstanceOf(j.env, item, c_item_block) != 0;
    del(j, item);
    return r;
}
static int held_item_id(J &j, jobject e) {
    jobject st = j.t->CallObjectMethod(j.env, e, m_held_item);
    if (exc(j)) st = 0;
    int id = item_id_of_stack(j, st);
    del(j, st);
    return id;
}
static int item_in_use_id(J &j, jobject e) {
    jobject st = j.t->CallObjectMethod(j.env, e, m_item_in_use);
    if (exc(j)) st = 0;
    int id = item_id_of_stack(j, st);
    del(j, st);
    return id;
}
static inline bool is_sword(int id) { return id == 267 || id == 268 || id == 272 || id == 276 || id == 283; }
// getActivePotionEffect(Potion.jump): amplifier, -1 = none
static int jump_amplifier(J &j, jobject e) {
    if (!g_potion_jump || !m_amplifier) return -1;
    jobject pe = j.t->CallObjectMethod(j.env, e, j.ids->EntityLivingBase_getActivePotionEffect, g_potion_jump);
    if (exc(j) || !pe) return -1;
    int a = j.t->CallIntMethod(j.env, pe, m_amplifier);
    if (exc(j)) a = -1;
    del(j, pe);
    return a;
}
static jobject fish_entity(J &j) { return f_fish_entity ? j.t->GetObjectField(j.env, j.player, f_fish_entity) : 0; }
static BB entity_box(J &j, jobject e) {
    BB b = {};
    jobject bb = j.t->GetObjectField(j.env, e, j.ids->Entity_boundingBox);
    if (!bb) return b;
    b.x0 = j.t->GetDoubleField(j.env, bb, j.ids->AxisAlignedBB_minX);
    b.y0 = j.t->GetDoubleField(j.env, bb, j.ids->AxisAlignedBB_minY);
    b.z0 = j.t->GetDoubleField(j.env, bb, j.ids->AxisAlignedBB_minZ);
    b.x1 = j.t->GetDoubleField(j.env, bb, j.ids->AxisAlignedBB_maxX);
    b.y1 = j.t->GetDoubleField(j.env, bb, j.ids->AxisAlignedBB_maxY);
    b.z1 = j.t->GetDoubleField(j.env, bb, j.ids->AxisAlignedBB_maxZ);
    del(j, bb);
    return b;
}

// World.rayTraceBlocks(a, b, false, true, false): hit vector of the block hit, false = none
static bool ray_trace_blocks(J &j, V3 a, V3 b, V3 *hit) {
    JIds *ids = j.ids;
    jobject va = j.t->NewObject(j.env, ids->Vec3, ids->Vec3__init_, a.x, a.y, a.z);
    if (exc(j)) va = 0;
    jobject vb = va ? j.t->NewObject(j.env, ids->Vec3, ids->Vec3__init_, b.x, b.y, b.z) : 0;
    if (exc(j)) vb = 0;
    bool r = false;
    if (va && vb) {
        jobject mop = j.t->CallObjectMethod(j.env, j.world, ids->World_rayTraceBlocks, va, vb, 0, 1, 0);
        if (exc(j)) mop = 0;
        if (mop) {
            jobject hv = j.t->GetObjectField(j.env, mop, ids->MovingObjectPosition_hitVec);
            if (hv) {
                hit->x = j.t->GetDoubleField(j.env, hv, ids->Vec3_xCoord);
                hit->y = j.t->GetDoubleField(j.env, hv, ids->Vec3_yCoord);
                hit->z = j.t->GetDoubleField(j.env, hv, ids->Vec3_zCoord);
                r = true;
                del(j, hv);
            }
            del(j, mop);
        }
    }
    del(j, vb);
    del(j, va);
    return r;
}

// ------------------------------------------------------------------------------------------------------------
// block collision boxes (World.getCollisionBoxes per 4x4x4 region, once per tick)
// ------------------------------------------------------------------------------------------------------------
struct Region { int rx, ry, rz; unsigned gen; int start, count; };
enum { REGION_SLOTS = 2048, BOX_POOL = 16384, REGION_BUDGET = 384 };
static Region s_regions[REGION_SLOTS];
static BB s_boxes[BOX_POOL];
static int s_box_n, s_region_budget;
static unsigned s_region_gen = 1;
static J *s_cj;   // the handler's JNI context while a solve runs

static void regions_new_tick() {
    if (++s_region_gen == 0) s_region_gen = 1;
    s_box_n = 0;
    s_region_budget = REGION_BUDGET;
}
static void query_region(J &j, Region *r) {
    r->start = s_box_n;
    r->count = 0;
    JIds *ids = j.ids;
    if (!m_collision_boxes || !ids->AxisAlignedBB || !ids->AxisAlignedBB__init_ || !ids->List_size || !ids->List_get || !j.world) return;
    if (s_region_budget <= 0) return;
    s_region_budget--;
    if (j.t->PushLocalFrame(j.env, 16) < 0) {
        exc(j);
        return;
    }
    double x = r->rx * 4.0, y = r->ry * 4.0, z = r->rz * 4.0;
    jobject bb = j.t->NewObject(j.env, ids->AxisAlignedBB, ids->AxisAlignedBB__init_, x, y, z, x + 4.0, y + 4.0, z + 4.0);
    jobject list = (exc(j) || !bb) ? 0 : j.t->CallObjectMethod(j.env, j.world, m_collision_boxes, bb);
    if (exc(j)) list = 0;
    if (list) {
        int n = j.t->CallIntMethod(j.env, list, ids->List_size);
        if (exc(j)) n = 0;
        for (int i = 0; i < n && s_box_n < BOX_POOL; i++) {
            jobject b = j.t->CallObjectMethod(j.env, list, ids->List_get, i);
            if (exc(j) || !b) continue;
            BB &o = s_boxes[s_box_n++];
            o.x0 = j.t->GetDoubleField(j.env, b, ids->AxisAlignedBB_minX);
            o.y0 = j.t->GetDoubleField(j.env, b, ids->AxisAlignedBB_minY);
            o.z0 = j.t->GetDoubleField(j.env, b, ids->AxisAlignedBB_minZ);
            o.x1 = j.t->GetDoubleField(j.env, b, ids->AxisAlignedBB_maxX);
            o.y1 = j.t->GetDoubleField(j.env, b, ids->AxisAlignedBB_maxY);
            o.z1 = j.t->GetDoubleField(j.env, b, ids->AxisAlignedBB_maxZ);
            j.t->DeleteLocalRef(j.env, b);
            r->count++;
        }
    }
    j.t->PopLocalFrame(j.env, 0);
}
static Region *region(J &j, int rx, int ry, int rz) {
    unsigned h = ((unsigned)rx * 73856093u) ^ ((unsigned)ry * 19349663u) ^ ((unsigned)rz * 83492791u);
    for (int p = 0; p < 32; p++) {
        Region *r = &s_regions[(h + p) & (REGION_SLOTS - 1)];
        if (r->gen == s_region_gen) {
            if (r->rx == rx && r->ry == ry && r->rz == rz) return r;
            continue;
        }
        r->rx = rx; r->ry = ry; r->rz = rz; r->gen = s_region_gen;
        query_region(j, r);
        return r;
    }
    return nullptr;
}
static inline int rfloor(double v) { return (int)floor(v / 4.0); }

// MotionPredictor$1 (AutoAim.createCollisionCheck / AimSolver.XOBf2): getCollidingBoundingBoxes(target, box).isEmpty().
// `token` stands for the Java object identity the predictor's path cache compares.
struct Pred { u64 token; double hw; double h; };
static u64 s_pred_tokens;
static Pred make_pred(float width, float height) {
    Pred p;
    p.token = ++s_pred_tokens;
    p.hw = (double)width * 0.5;
    p.h = (double)height;
    return p;
}
static bool position_clear(const Pred *p, double x, double y, double z) {
    if (!s_cj || !s_cj->world) return false;   // AutoAim: theWorld != null
    J &j = *s_cj;
    BB b = {x - p->hw, y, z - p->hw, x + p->hw, y + p->h, z + p->hw};
    int x0 = rfloor(b.x0), x1 = rfloor(b.x1), y0 = rfloor(b.y0), y1 = rfloor(b.y1), z0 = rfloor(b.z0), z1 = rfloor(b.z1);
    if (x1 - x0 > 4 || y1 - y0 > 4 || z1 - z0 > 4) return true;
    for (int rx = x0; rx <= x1; rx++)
        for (int ry = y0; ry <= y1; ry++)
            for (int rz = z0; rz <= z1; rz++) {
                Region *r = region(j, rx, ry, rz);
                if (!r) continue;
                for (int i = 0; i < r->count; i++)
                    if (intersects(b, s_boxes[r->start + i])) return false;
            }
    return true;
}

// ------------------------------------------------------------------------------------------------------------
// TargetPrediction / MotionPredictor
// ------------------------------------------------------------------------------------------------------------
struct TP { double x, y, z, uncertainty, confidence; };
struct Sample { double t, x, y, z; };   // MotionPredictor$3
enum { MAX_SAMPLES = 21 };
struct Track {                          // MotionPredictor$4
    int id;
    bool used;
    Sample s[MAX_SAMPLES];
    int n;
    double w[5];                        // YQOZK: per-candidate error
    double hvx, hvy, hvz, htime;        // velocity packet hint
    bool has_hint;
    int hint_ticks;
    float yaw_head;
    bool using_item, sprinting, on_ground, placing_down, has_input;
    int jump_amp;
    bool last_falling, falling_init;    // LPNLp / kCp99
    u64 c_pred;                         // path cache (cachedCollisionPredicate, AxmlyD, ZBiq3, SuoBk, cu95, LUSOr/nqY/lastSafeZ, ...)
    double c_time;
    int c_idx;
    double c_t, c_block_t, c_x, c_y, c_z, c_vy;
    bool c_free_y, c_free_x, c_free_z;  // MuE / xBlocked / wrhla
};
struct Model {                          // MotionPredictor$2
    const Sample *last;
    double vx, vy_s, vy, vz, ax, ay, az, turn, interval, age;
    bool falling, still, dropped, erratic, applying, recent, straight;
    double retention, avx, avz;
};
enum { MAX_TRACKS = 512 };
static Track s_tracks[MAX_TRACKS];
static int s_track_last = -1;
static double s_now = JNAN;             // currentTime

static void track_init(Track *t, int id) {
    __builtin_memset(t, 0, sizeof *t);
    t->id = id;
    t->used = true;
    t->w[0] = t->w[1] = t->w[2] = t->w[3] = 0.35;
    t->w[4] = 0.12;
    t->htime = JNAN;
    t->jump_amp = -1;
    t->c_time = JNAN;
    t->c_idx = -1;
    t->c_block_t = DMAX;
}
static Track *track_find(int id) {
    if (s_track_last >= 0 && s_tracks[s_track_last].used && s_tracks[s_track_last].id == id) return &s_tracks[s_track_last];
    for (int i = 0; i < MAX_TRACKS; i++)
        if (s_tracks[i].used && s_tracks[i].id == id) {
            s_track_last = i;
            return &s_tracks[i];
        }
    return nullptr;
}
static Track *track_get(int id) {
    Track *t = track_find(id);
    if (t) return t;
    for (int i = 0; i < MAX_TRACKS; i++)
        if (!s_tracks[i].used) {
            track_init(&s_tracks[i], id);
            s_track_last = i;
            return &s_tracks[i];
        }
    return nullptr;
}
static void pred_remove(int id) {   // AVgoK
    Track *t = track_find(id);
    if (t) t->used = false;
}
static void pred_reset_all() {
    for (int i = 0; i < MAX_TRACKS; i++) s_tracks[i].used = false;
    s_track_last = -1;
}
static bool pred_has_samples(int id) {
    Track *t = track_find(id);
    return t && t->n > 0;
}
static double pred_dist2_last(int id, double x, double y, double z) {
    Track *t = track_find(id);
    if (!t || t->n == 0) return DMAX;
    const Sample &l = t->s[t->n - 1];
    return sq(l.x - x) + sq(l.y - y) + sq(l.z - z);
}

static inline double tick_gap(double v) { return dmax(1.0, dmin(10.0, jrint(dmax(0.0, v)))); }   // DyAi

static void reset_path_cache(Track *t) {
    t->c_pred = 0;
    t->c_idx = -1;
    t->c_t = 0.0;
    t->c_block_t = DMAX;
    t->c_free_y = t->c_free_x = t->c_free_z = false;
    t->c_vy = 0.0;
}
static void reset_candidate_weights(Track *t) {
    for (int i = 0; i < 5; i++) t->w[i] = i == 4 ? 0.12 : 0.35;
    t->falling_init = false;
}
static void clear_velocity_packet_state(Track *t) {
    t->has_hint = false;
    t->htime = JNAN;
    t->hint_ticks = 3;
}
static void reset_tracked_motion(Track *t) {
    reset_candidate_weights(t);
    clear_velocity_packet_state(t);
}
static bool has_recent_velocity_packet(const Track *t) {
    return t->has_hint && t->hint_ticks < 3 && (isnan_(s_now) || isnan_(t->htime) || s_now - t->htime <= 3.5);
}
static bool pred_has_recent_velocity(int id) {
    Track *t = track_find(id);
    return t && has_recent_velocity_packet(t);
}

static void average_velocity(const Sample *s, int n, double *ox, double *oz) {
    int a = n - 8 > 1 ? n - 8 : 1;
    double dx = 0.0, dz = 0.0, dt = 0.0;
    for (int i = a; i < n; i++) {
        double g = tick_gap(s[i].t - s[i - 1].t);
        dx += s[i].x - s[i - 1].x;
        dz += s[i].z - s[i - 1].z;
        dt += g;
    }
    if (dt <= 0.0) {
        *ox = *oz = 0.0;
        return;
    }
    double vx = dx / dt, vz = dz / dt;
    double sp = sqrt(vx * vx + vz * vz);
    if (sp > 0.65) {
        vx *= 0.65 / sp;
        vz *= 0.65 / sp;
    }
    *ox = vx;
    *oz = vz;
}
static void pred_average_velocity(int id, double *vx, double *vz) {   // TjaA
    Track *t = track_find(id);
    if (t && t->n >= 2) average_velocity(t->s, t->n, vx, vz);
    else *vx = *vz = 0.0;
}
static bool moving_straight(const Sample *s, int n) {
    if (n < 4) return false;
    int a = n - 8 > 1 ? n - 8 : 1;
    double dx = s[n - 1].x - s[a - 1].x, dz = s[n - 1].z - s[a - 1].z;
    double l = sqrt(dx * dx + dz * dz);
    if (l < 0.15) return false;
    double ux = dx / l, uz = dz / l;
    for (int i = a; i < n; i++) {
        double sx = s[i].x - s[i - 1].x, sz = s[i].z - s[i - 1].z;
        double sl = sqrt(sx * sx + sz * sz);
        if (sl < 0.04) return false;
        if ((sx * ux + sz * uz) / sl < 0.965) return false;
    }
    return true;
}
static double wrap_pi(double v) {
    while (v <= -PI) v += PI * 2;
    while (v > PI) v -= PI * 2;
    return v;
}
static double turn_rate(const Sample *s, int n) {
    if (n < 4) return 0.0;
    int a = n - 3 > 2 ? n - 3 : 2;
    double sum = 0.0;
    int cnt = 0, sign = 0;
    for (int i = a; i < n; i++) {
        const Sample &p0 = s[i - 2], &p1 = s[i - 1], &p2 = s[i];
        double g1 = tick_gap(p1.t - p0.t), g2 = tick_gap(p2.t - p1.t);
        double v1x = (p1.x - p0.x) / g1, v1z = (p1.z - p0.z) / g1;
        double v2x = (p2.x - p1.x) / g2, v2z = (p2.z - p1.z) / g2;
        if (!(sqrt(v1x * v1x + v1z * v1z) < 0.05) && !(sqrt(v2x * v2x + v2z * v2z) < 0.05)) {
            double r = wrap_pi(atan2(v2z, v2x) - atan2(v1z, v1x)) / dmax(0.05, (g1 + g2) * 0.5);
            if (!(dabs(r) < 0.015)) {
                int sg = r < 0.0 ? -1 : 1;
                if (sign != 0 && sign != sg) return 0.0;
                sign = sg;
                sum += r;
                cnt++;
            }
        }
    }
    return cnt < 2 ? 0.0 : clampd(sum / cnt, -0.25, 0.25);
}
static bool nearly_still(const Sample *s, int n) {
    if (n < 4) return false;
    int a = n - 4 > 1 ? n - 4 : 1;
    for (int i = a; i < n; i++) {
        double g = tick_gap(s[i].t - s[i - 1].t);
        double h = sqrt(sq(s[i].x - s[i - 1].x) + sq(s[i].z - s[i - 1].z)) / g;
        double v = dabs(s[i].y - s[i - 1].y) / g;
        if (h > 0.018 || v > 0.025) return false;
    }
    return true;
}
static bool vertical_motion(const Sample *s, int n, const Model &m) {
    if (dabs(m.vy) > 0.035) return true;
    if (n < 3) return false;
    const Sample &a = s[n - 3], &b = s[n - 2], &c = s[n - 1];
    double v1 = (b.y - a.y) / tick_gap(b.t - a.t);
    double v2 = (c.y - b.y) / tick_gap(c.t - b.t);
    return dabs(v1) > 0.025 && dabs(v2) > 0.015;
}
static double speed_retention(const Sample *s, int n) {
    if (n < 4) return 1.0;
    int a = n - 3 > 2 ? n - 3 : 2;
    double sum = 0.0, lo = DMAX, hi = -DMAX;
    int cnt = 0;
    for (int i = a; i < n; i++) {
        const Sample &p0 = s[i - 2], &p1 = s[i - 1], &p2 = s[i];
        double g1 = tick_gap(p1.t - p0.t), g2 = tick_gap(p2.t - p1.t);
        double v1x = (p1.x - p0.x) / g1, v1z = (p1.z - p0.z) / g1;
        double v2x = (p2.x - p1.x) / g2, v2z = (p2.z - p1.z) / g2;
        double s1 = sqrt(v1x * v1x + v1z * v1z), s2 = sqrt(v2x * v2x + v2z * v2z);
        if (s1 < 0.05 || s2 < 0.05) return 1.0;
        if ((v1x * v2x + v1z * v2z) / (s1 * s2) < 0.985) return 1.0;
        double r = s2 / s1;
        if (r < 0.72 || r > 0.975) return 1.0;
        lo = dmin(lo, r);
        hi = dmax(hi, r);
        sum += r;
        cnt++;
    }
    return cnt >= 2 && hi - lo <= 0.06 ? clampd(sum / cnt, 0.72, 0.975) : 1.0;
}
static double smooth_vertical_velocity(double dy, double interval) {
    long long nr = jround(interval);
    int n = (int)(nr < 1 ? 1 : (nr > 10 ? 10 : nr));
    double a = 0.0, b = 0.0, k = 1.0, g = 0.0;
    for (int i = 0; i < n; i++) {
        a += k;
        b += g;
        k *= 0.98;
        g = (g - 0.08) * 0.98;
    }
    double v = (dy - b) / a;
    for (int i = 0; i < n; i++) v = (v - 0.08) * 0.98;
    return v;
}
static void clamp_model_velocity(const Track *t, Model &m) {
    double sp = sqrt(m.vx * m.vx + m.vz * m.vz);
    if (sp > 0.65) m.erratic = true;
    double lim = t->has_input && t->using_item ? 0.11 : 0.65;
    if (sp > lim && sp > 1.0E-6) {
        m.vx *= lim / sp;
        m.vz *= lim / sp;
    }
    if (m.vy_s > 0.82 || m.vy > 0.82 || m.vy_s < -1.5 || m.vy < -1.5) m.erratic = true;
    m.vy_s = clampd(m.vy_s, -1.5, 0.82);
    m.vy = clampd(m.vy, -1.5, 0.82);
}
static Model build_model(const Track *t) {
    Model m;
    __builtin_memset(&m, 0, sizeof m);
    m.retention = 1.0;
    m.last = t->n ? &t->s[t->n - 1] : nullptr;
    if (m.last && !isnan_(s_now)) m.age = clampd(s_now - m.last->t, 0.0, 20.0);
    if (t->n < 2) {
        m.still = true;
        return m;
    }
    const Sample *s = t->s;
    int n = t->n;
    const Sample &b = s[n - 2], &c = s[n - 1];
    average_velocity(s, n, &m.avx, &m.avz);
    double g = tick_gap(c.t - b.t);
    m.interval = g;
    m.vx = (c.x - b.x) / g;
    m.vy = (c.y - b.y) / g;
    m.vy_s = smooth_vertical_velocity(c.y - b.y, g);
    m.vz = (c.z - b.z) / g;
    m.recent = has_recent_velocity_packet(t);
    m.applying = !m.recent && t->has_hint && (isnan_(s_now) || isnan_(t->htime) || s_now - t->htime <= 3.5);
    if (m.applying) {
        m.vx = m.vx * 0.35 + t->hvx * 0.65;
        m.vy_s = m.vy_s * 0.35 + t->hvy * 0.65;
        m.vy = m.vy * 0.35 + t->hvy * 0.65;
        m.vz = m.vz * 0.35 + t->hvz * 0.65;
    }
    clamp_model_velocity(t, m);
    if (n >= 3) {
        const Sample &a = s[n - 3];
        double g2 = tick_gap(b.t - a.t);
        double px = (b.x - a.x) / g2, py = (b.y - a.y) / g2, pz = (b.z - a.z) / g2;
        double span = dmax(0.05, (g + g2) * 0.5);
        m.ax = clampd((m.vx - px) / span, -0.12, 0.12);
        m.ay = clampd((m.vy_s - py) / span, -0.12, 0.12);
        m.az = clampd((m.vz - pz) / span, -0.12, 0.12);
        double ps = sqrt(px * px + pz * pz), cs = sqrt(m.vx * m.vx + m.vz * m.vz);
        m.dropped = ps > 0.16 && cs < ps * 0.72;
        m.retention = speed_retention(s, n);
        m.turn = turn_rate(s, n);
    }
    m.still = nearly_still(s, n) || m.age >= 4.0 || (t->has_hint && !m.applying);
    if (m.still) {
        m.vx = m.vy_s = m.vz = 0.0;
        m.ax = m.ay = m.az = 0.0;
        m.turn = 0.0;
    }
    m.falling = !m.still && !t->on_ground && vertical_motion(s, n, m);
    m.straight = t->sprinting && moving_straight(s, n) && (!m.falling || m.retention > 0.85);
    if (m.straight) {
        m.vx = m.avx;
        m.vz = m.avz;
        m.retention = 1.0;
    } else if (!m.falling) {
        m.retention = 1.0;
    }
    return m;
}
static void limit_distance_from_last(double *p, const Sample *l, double t) {
    double dx = p[0] - l->x, dz = p[2] - l->z;
    double d = sqrt(dx * dx + dz * dz);
    double lim = 0.65 * dmax(0.0, t);
    if (d > lim && d > 1.0E-6) {
        p[0] = l->x + dx * lim / d;
        p[2] = l->z + dz * lim / d;
    }
}
static void limit_lateral_offset(double *p, const double *base, double t) {
    double dx = p[0] - base[0], dz = p[2] - base[2];
    double d = sqrt(dx * dx + dz * dz);
    double lim = 0.6 + dmin(1.2, t * 0.05);
    if (d > lim) {
        p[0] = base[0] + dx * lim / d;
        p[2] = base[2] + dz * lim / d;
    }
}
// predictCandidatePositions: 0 velocity, 1 acceleration, 2 turn, 3 airborne, 4 stationary
static void candidates(const Track *tr, const Model &m, double t, double out[5][3]) {
    __builtin_memset(out, 0, sizeof(double) * 15);
    const Sample *l = m.last;
    if (!l) return;
    out[0][0] = l->x + m.vx * t;
    out[0][1] = l->y;
    out[0][2] = l->z + m.vz * t;
    double ta = dmin(4.0, t), tb = t - ta;
    double ex = m.vx + m.ax * ta, ez = m.vz + m.az * ta;
    double es = sqrt(ex * ex + ez * ez);
    if (es > 0.45) {
        ex *= 0.45 / es;
        ez *= 0.45 / es;
    }
    out[1][0] = l->x + m.vx * ta + 0.5 * m.ax * ta * ta + ex * tb;
    out[1][1] = l->y;
    out[1][2] = l->z + m.vz * ta + 0.5 * m.az * ta * ta + ez * tb;
    double sp = sqrt(m.vx * m.vx + m.vz * m.vz);
    if (dabs(m.turn) > 1.0E-4 && sp > 1.0E-4) {
        double h = atan2(m.vz, m.vx);
        double r = sp / m.turn;
        out[2][0] = l->x + r * (sin(h + m.turn * t) - sin(h));
        out[2][2] = l->z - r * (cos(h + m.turn * t) - cos(h));
    } else {
        out[2][0] = out[0][0];
        out[2][2] = out[0][2];
    }
    out[2][1] = out[0][1];
    limit_lateral_offset(out[1], out[0], t);
    limit_lateral_offset(out[2], out[0], t);
    double x = l->x, y = l->y, z = l->z, vx = m.vx, vy = m.vy_s, vz = m.vz;
    int whole = (int)floor(t);
    for (int i = 0; i < whole; i++) {
        x += vx;
        z += vz;
        vx *= m.retention;
        vz *= m.retention;
        if (m.falling) {
            y += vy;
            vy = (vy - 0.08) * 0.98;
        }
    }
    double fr = t - whole;
    out[3][0] = x + vx * fr;
    out[3][1] = m.falling ? y + vy * fr : l->y;
    out[3][2] = z + vz * fr;
    out[4][0] = l->x;
    out[4][1] = l->y;
    out[4][2] = l->z;
    for (int i = 0; i < 5; i++) limit_distance_from_last(out[i], l, t);
    (void)tr;
}
static void candidate(const Track *tr, const Model &m, double t, int idx, double *p) {
    double c[5][3];
    candidates(tr, m, t, c);
    p[0] = c[idx][0];
    p[1] = c[idx][1];
    p[2] = c[idx][2];
}
static void update_airborne_weights(Track *t, const Model &m) {
    if (!t->falling_init) {
        t->last_falling = m.falling;
        t->falling_init = true;
    } else if (t->last_falling != m.falling) {
        t->last_falling = m.falling;
        if (m.falling) t->w[3] = dmin(t->w[3], 0.12);
        else t->w[4] = dmin(t->w[4], 0.08);
    }
}
static int select_index(const Track *t, const Model &m) {
    if (m.still) return 4;
    if (m.straight) return 3;
    if (m.falling) return 3;
    if (!t->using_item && !m.dropped) {
        int best = 0;
        double bw = DMAX;
        for (int i = 0; i < 4; i++) {
            double w = t->w[i];
            if (i == 1 && sqrt(m.ax * m.ax + m.az * m.az) > 0.025) w *= 0.82;
            if (i == 2 && dabs(m.turn) > 0.035) w *= 0.72;
            if (w < bw) {
                bw = w;
                best = i;
            }
        }
        return best;
    }
    return 0;
}
static void update_candidate_weights(Track *t, const Sample &last, double tt, double x, double y, double z) {
    double dt = tt - last.t;
    if (dt <= 0.0 || dt > 10.0) return;
    Model m = build_model(t);
    double c[5][3];
    candidates(t, m, dt, c);
    for (int i = 0; i < 5; i++) {
        double dx = c[i][0] - x, dy = c[i][1] - y, dz = c[i][2] - z;
        double d = sqrt(dx * dx + dy * dy + dz * dz);
        t->w[i] = t->w[i] * 0.78 + dmin(4.0, d) * 0.22;
    }
}
// SJz3: a position sample
static void pred_add_sample(int id, double tt, double x, double y, double z, bool teleported) {
    Track *t = track_get(id);
    if (!t) return;
    bool recent = has_recent_velocity_packet(t);
    if (recent && t->hint_ticks == 0) {
        t->n = 0;
        reset_candidate_weights(t);
    }
    const Sample *last = t->n ? &t->s[t->n - 1] : nullptr;
    double d2 = last ? sq(x - last->x) + sq(y - last->y) + sq(z - last->z) : 0.0;
    if (!teleported && !(d2 > 64.0) && (last == nullptr || !(tt <= last->t))) {
        if (last && t->n >= 3) update_candidate_weights(t, *last, tt, x, y, z);
    } else {
        t->n = 0;
        reset_tracked_motion(t);
    }
    if (t->n == MAX_SAMPLES) {
        __builtin_memmove(&t->s[0], &t->s[1], sizeof(Sample) * (MAX_SAMPLES - 1));
        t->n--;
    }
    t->s[t->n++] = Sample{tt, x, y, z};
    reset_path_cache(t);
    if (recent) {
        t->hint_ticks++;
        if (t->hint_ticks >= 3) clear_velocity_packet_state(t);
    } else {
        clear_velocity_packet_state(t);
    }
    while (t->n > 20) {
        __builtin_memmove(&t->s[0], &t->s[1], sizeof(Sample) * (t->n - 1));
        t->n--;
    }
}
static void pred_velocity_packet(int id, double tt, double vx, double vy, double vz) {   // applyVelocityPacket
    Track *t = track_get(id);
    if (!t) return;
    t->hvx = vx;
    t->hvy = vy;
    t->hvz = vz;
    t->htime = tt;
    t->has_hint = true;
    t->hint_ticks = 0;
    reset_path_cache(t);
    for (int i = 0; i < 4; i++) t->w[i] = dmax(t->w[i], 0.45);
    t->w[4] = dmax(t->w[4], 0.18);
}
static void pred_motion_state(int id, float yaw_head, bool using_item, bool sprinting, bool on_ground, int amp, bool placing_down) {
    Track *t = track_get(id);
    if (!t) return;
    if (t->has_input && t->using_item != using_item) {
        reset_tracked_motion(t);
        reset_path_cache(t);
    } else if (t->has_input && t->placing_down != placing_down) {
        reset_path_cache(t);
    }
    t->yaw_head = yaw_head;
    t->using_item = using_item;
    t->sprinting = sprinting;
    t->on_ground = on_ground;
    t->placing_down = placing_down;
    t->jump_amp = amp;
    t->has_input = true;
}
static double resolve_vertical(Track *t, double x, double z, double dt, const Pred *p) {
    double y = t->c_y;
    if (!position_clear(p, x, y, z)) return y;
    if (!position_clear(p, x, y - 0.001, z)) {
        t->c_vy = 0.0;
        return y;
    }
    double drag = pow(0.98, dt);
    double nv = (t->c_vy - 0.08 * dt) * drag;
    double ny = y + (t->c_vy + nv) * 0.5 * dt;
    t->c_vy = nv;
    if (position_clear(p, x, ny, z)) return ny;
    double lo = y, hi = ny;
    for (int i = 0; i < 8; i++) {
        double mid = (lo + hi) * 0.5;
        if (position_clear(p, x, mid, z)) lo = mid;
        else hi = mid;
    }
    t->c_vy = 0.0;
    return lo + 0.001;
}
static void resolve_collision_free(Track *t, const Model &m, int idx, double tt, const Pred *p, double *out) {
    if (t->c_pred != p->token || t->c_idx != idx || !same_bits(t->c_time, s_now) || tt < t->c_t) {
        t->c_pred = p->token;
        t->c_time = s_now;
        t->c_idx = idx;
        t->c_t = 0.0;
        t->c_block_t = DMAX;
        t->c_free_y = t->c_free_x = t->c_free_z = false;
        double c0[3];
        candidate(t, m, 0.0, idx, c0);
        t->c_x = c0[0];
        t->c_y = c0[1];
        t->c_z = c0[2];
        t->c_vy = 0.0;
    }
    if (tt >= t->c_block_t) {
        if (t->c_free_y) {
            double c[3];
            candidate(t, m, tt, idx, c);
            out[0] = c[0]; out[1] = t->c_y; out[2] = c[2];
            return;
        }
        if (t->c_free_x || t->c_free_z) {
            double c[3];
            candidate(t, m, tt, idx, c);
            double x = t->c_free_x ? c[0] : t->c_x;
            double z = t->c_free_z ? c[2] : t->c_z;
            if (position_clear(p, x, c[1], z)) { out[0] = x; out[1] = c[1]; out[2] = z; return; }
            if (position_clear(p, x, t->c_y, z)) { out[0] = x; out[1] = t->c_y; out[2] = z; return; }
        }
        out[0] = t->c_x; out[1] = t->c_y; out[2] = t->c_z;
        return;
    }
    while (t->c_t < tt) {
        double step = dmin(tt, t->c_t + 0.5);
        double c[3];
        candidate(t, m, step, idx, c);
        if (!m.falling && !t->placing_down) c[1] = resolve_vertical(t, c[0], c[2], step - t->c_t, p);
        if (!position_clear(p, c[0], c[1], c[2])) {
            double lo = t->c_t, hi = step;
            double safe[3] = {t->c_x, t->c_y, t->c_z};
            for (int i = 0; i < 7; i++) {
                double mid = (lo + hi) * 0.5;
                double q[3];
                candidate(t, m, mid, idx, q);
                if (position_clear(p, q[0], q[1], q[2])) {
                    lo = mid;
                    safe[0] = q[0]; safe[1] = q[1]; safe[2] = q[2];
                } else {
                    hi = mid;
                }
            }
            t->c_block_t = hi;
            t->c_x = safe[0];
            t->c_y = safe[1];
            t->c_z = safe[2];
            t->c_free_y = position_clear(p, c[0], safe[1], c[2]);
            if (t->c_free_y) {
                if (c[1] < safe[1] && position_clear(p, c[0], safe[1] + 0.001, c[2])) t->c_y = safe[1] + 0.001;
                double f[3];
                candidate(t, m, tt, idx, f);
                out[0] = f[0]; out[1] = t->c_y; out[2] = f[2];
                return;
            }
            t->c_free_x = position_clear(p, c[0], c[1], safe[2]);
            t->c_free_z = position_clear(p, safe[0], c[1], c[2]);
            if (t->c_free_x || t->c_free_z) {
                double f[3];
                candidate(t, m, tt, idx, f);
                double x = t->c_free_x ? f[0] : safe[0];
                double z = t->c_free_z ? f[2] : safe[2];
                if (position_clear(p, x, f[1], z)) { out[0] = x; out[1] = f[1]; out[2] = z; return; }
                if (position_clear(p, x, safe[1], z)) { out[0] = x; out[1] = safe[1]; out[2] = z; return; }
                t->c_free_x = false;
                t->c_free_z = false;
            }
            out[0] = safe[0]; out[1] = safe[1]; out[2] = safe[2];
            return;
        }
        t->c_t = step;
        t->c_x = c[0];
        t->c_y = c[1];
        t->c_z = c[2];
    }
    out[0] = t->c_x; out[1] = t->c_y; out[2] = t->c_z;
}
// ygp3: where entity `id` is `ticks` ticks from now (null = no samples)
static bool predict(int id, double ticks, const Pred *p, TP *out) {
    Track *t = track_find(id);
    if (!t || t->n == 0) return false;
    ticks = dmax(0.0, dmin(80.0, ticks));
    Model m = build_model(t);
    update_airborne_weights(t, m);
    double tt = dmin(80.0, ticks + m.age);
    double c[5][3];
    candidates(t, m, tt, c);
    int idx = select_index(t, m);
    double x = c[idx][0], y = c[idx][1], z = c[idx][2];
    if (p && tt > 0.0) {
        double r[3];
        resolve_collision_free(t, m, idx, tt, p, r);
        x = r[0];
        y = r[1];
        z = r[2];
    }
    if (m.erratic) {
        x = m.last->x;
        y = m.last->y;
        z = m.last->z;
    }
    double err = dmax(0.015, t->w[idx]);
    double samples = dmin(1.0, dmax(0.18, (t->n - 1) / 5.0));
    if (m.still) samples = dmax(samples, dmin(1.0, 0.58 + m.age * 0.1));
    double stale = !m.still && !(m.age <= 2.0) ? jexp(-(m.age - 2.0) * 0.18) : 1.0;
    double horizon = jexp(-tt * (0.005 + dmin(0.012, err * 0.009)));
    double conf = clampd(samples * jexp(-err * 1.9) * stale * horizon, 0.02, 0.99);
    if (m.erratic) conf = dmin(conf, 0.25);
    else if (m.applying || m.recent) conf = dmin(conf, 0.3);
    double unc = 0.08 + err * 1.8 + tt * (0.018 + err * 0.02);
    if (m.erratic) unc = dmax(unc, 0.75);
    *out = TP{x, y, z, unc, conf};
    return true;
}

// ------------------------------------------------------------------------------------------------------------
// EntityPositionTracker (packets on the netty thread, flushed at tick start)
// ------------------------------------------------------------------------------------------------------------
struct Upd { int id; double t, a, b, c; bool teleported, velocity; };   // EntityPositionTracker$0
struct Pos { int id; unsigned char state; double x, y, z; };             // $1 (state 0 empty, 1 used, 2 deleted)
enum { UPD_CAP = 8192, POS_CAP = 8192, REMOVED_CAP = 2048 };
static Upd s_upd[UPD_CAP];
static int s_upd_n;
static Pos s_pos[POS_CAP];
static int s_pos_used, s_pos_dead;
static int s_removed[REMOVED_CAP];
static int s_removed_n;
static volatile int s_tracker_lock;
static void lock() {
    while (__atomic_exchange_n(&s_tracker_lock, 1, __ATOMIC_ACQUIRE)) __builtin_ia32_pause();
}
static void unlock() { __atomic_store_n(&s_tracker_lock, 0, __ATOMIC_RELEASE); }

static inline unsigned pos_hash(int id) { return ((unsigned)id * 2654435761u) & (POS_CAP - 1); }
static Pos *pos_find(int id) {
    unsigned h = pos_hash(id);
    for (int i = 0; i < POS_CAP; i++) {
        Pos *p = &s_pos[(h + i) & (POS_CAP - 1)];
        if (p->state == 0) return nullptr;
        if (p->state == 1 && p->id == id) return p;
    }
    return nullptr;
}
static void pos_clear() {
    __builtin_memset(s_pos, 0, sizeof s_pos);
    s_pos_used = s_pos_dead = 0;
}
static void pos_remove(int id) {
    Pos *p = pos_find(id);
    if (p) {
        p->state = 2;
        s_pos_used--;
        s_pos_dead++;
    }
}
static void pos_put(int id, double x, double y, double z) {
    Pos *p = pos_find(id);
    if (!p) {
        if (s_pos_used + s_pos_dead >= POS_CAP * 3 / 4) {   // rehash (drops deleted slots)
            static Pos tmp[POS_CAP];
            __builtin_memcpy(tmp, s_pos, sizeof s_pos);
            pos_clear();
            for (int i = 0; i < POS_CAP; i++)
                if (tmp[i].state == 1 && s_pos_used < POS_CAP / 2) {
                    unsigned h = pos_hash(tmp[i].id);
                    for (int k = 0; k < POS_CAP; k++) {
                        Pos *q = &s_pos[(h + k) & (POS_CAP - 1)];
                        if (q->state == 0) {
                            *q = tmp[i];
                            s_pos_used++;
                            break;
                        }
                    }
                }
        }
        unsigned h = pos_hash(id);
        for (int k = 0; k < POS_CAP; k++) {
            Pos *q = &s_pos[(h + k) & (POS_CAP - 1)];
            if (q->state != 1) {
                if (q->state == 2) s_pos_dead--;
                q->state = 1;
                q->id = id;
                p = q;
                s_pos_used++;
                break;
            }
        }
        if (!p) return;
    }
    p->x = x;
    p->y = y;
    p->z = z;
}
static void upd_push(const Upd &u) {
    if (s_upd_n < UPD_CAP) s_upd[s_upd_n++] = u;
}
static void drop_queued(int id) {   // dropQueuedUpdates
    int k = 0;
    for (int i = 0; i < s_upd_n; i++)
        if (s_upd[i].id != id) s_upd[k++] = s_upd[i];
    s_upd_n = k;
}
static inline double now_ticks() { return time_now() * 20.0; }   // System.nanoTime() / 5.0E7
static void tracker_clear() {   // ELFwOy
    lock();
    pos_clear();
    s_upd_n = 0;
    s_removed_n = 0;
    unlock();
}
static void tracker_track_initial(int id, double x, double y, double z) {
    lock();
    if (!pos_find(id)) {
        pos_put(id, x, y, z);
        upd_push(Upd{id, now_ticks(), x, y, z, false, false});
    }
    unlock();
}
static void tracker_reset_position(int id, double x, double y, double z) {   // MVkfPjx
    lock();
    pos_put(id, x, y, z);
    upd_push(Upd{id, now_ticks(), x, y, z, true, false});
    unlock();
}
static void tracker_remove(int id) {
    lock();
    pos_remove(id);
    drop_queued(id);
    unlock();
}
static int tracker_take_removed(int *out, int cap) {   // Thdhe
    lock();
    int n = s_removed_n < cap ? s_removed_n : cap;
    for (int i = 0; i < n; i++) out[i] = s_removed[i];
    s_removed_n = 0;
    unlock();
    return n;
}
static bool tracker_has_pending_velocity(int id) {   // hasPendingTeleport
    lock();
    bool r = false;
    for (int i = 0; i < s_upd_n; i++)
        if (s_upd[i].id == id && s_upd[i].velocity) {
            r = true;
            break;
        }
    unlock();
    return r;
}
// flushToPredictor (only player ids reach the predictor: the others are never asked for)
static int s_flush_ids[512];
static int s_flush_n;
static bool flush_wanted(int id) {
    for (int i = 0; i < s_flush_n; i++)
        if (s_flush_ids[i] == id) return true;
    return false;
}
static void tracker_flush() {
    static Upd local[UPD_CAP];
    lock();
    int n = s_upd_n;
    __builtin_memcpy(local, s_upd, sizeof(Upd) * n);
    s_upd_n = 0;
    unlock();
    for (int i = 0; i < n; i++) {
        const Upd &u = local[i];
        if (!flush_wanted(u.id)) continue;
        if (u.velocity) pred_velocity_packet(u.id, u.t, u.a, u.b, u.c);
        else pred_add_sample(u.id, u.t, u.a, u.b, u.c, u.teleported);
    }
}

// ------------------------------------------------------------------------------------------------------------
// ProjectileMotion / AimSolver
// ------------------------------------------------------------------------------------------------------------
static double draw_progress(double ticks) {   // RxIh5
    double v = dmax(0.0, ticks) / 20.0;
    v = (v * v + v * 2.0) / 3.0;
    return dmin(1.0, v);
}
static double geometric_sum(double r, double n) { return n <= 0.0 ? 0.0 : (1.0 - pow(r, n)) / (1.0 - r); }
static bool launch_velocity(double dx, double dy, double dz, double drag, double grav, double t, double *v) {
    double g = geometric_sum(drag, t);
    if (g <= 0.0) return false;
    double drop = grav / (1.0 - drag) * (t - geometric_sum(drag, t));
    v[0] = dx / g;
    v[1] = (dy + drop) / g;
    v[2] = dz / g;
    return true;
}
struct Kind { double drag, gravity, expand; int max_ticks; };   // AimSolver$2
static const Kind BOW = {0.99, 0.05, 0.3, 70};
static const Kind FISHING_ROD = {0.92, 0.04, 0.3, 35};

enum { ST_HIT, ST_LOW_CONFIDENCE, ST_BLOCKED, ST_IMPOSSIBLE };
struct AimResult {
    int status;
    float yaw, pitch;
    int ticks;
    double confidence;
    bool has_pred;
    TP pred;
    bool has_hit;
    V3 hit;
};
struct Cand {   // AimSolver$1
    float yaw, pitch;
    int ticks;
    double exact, err, delta;
    bool blocked, hit;
    TP pred;
    bool has_hit;
    V3 hitv;
};
struct Shooter { double x, y, z; float eye; };
struct Target { int id; float width, height; };

static bool solve_angles(const Shooter &me, double x, double y, double z, const Kind &k, double speed, double t, Cand *c) {
    double yaw = atan2(z - me.z, x - me.x) - PI / 2;
    double vx = 0, vy = 0, vz = 0;
    for (int i = 0; i < 3; i++) {
        double sx = me.x - cos(yaw) * 0.16;
        double sy = me.y + (double)me.eye - 0.10000000149;
        double sz = me.z - sin(yaw) * 0.16;
        double v[3];
        if (!launch_velocity(x - sx, y - sy, z - sz, k.drag, k.gravity, t, v)) return false;
        vx = v[0];
        vy = v[1];
        vz = v[2];
        yaw = atan2(vz, vx) - PI / 2;
    }
    double sp = sqrt(vx * vx + vy * vy + vz * vz);
    double h = sqrt(vx * vx + vz * vz);
    c->yaw = (float)(atan2(vz, vx) * 180.0 / PI) - 90.0f;
    c->pitch = (float)(-(atan2(vy, h) * 180.0 / PI));
    c->exact = t;
    c->ticks = (int)jceil(t);
    c->delta = sp - speed;
    c->err = dabs(sp - speed);
    c->blocked = c->hit = c->has_hit = false;
    return true;
}
static bool solve_at(const Shooter &me, const Target &tg, const Kind &k, double speed, double lat, double t, const Pred *p, Cand *c) {
    TP tp;
    if (!predict(tg.id, lat + t, p, &tp)) return false;
    double ay = tp.y + (double)tg.height * 0.58;
    if (!solve_angles(me, tp.x, ay, tp.z, k, speed, t, c)) return false;
    c->pred = tp;
    return true;
}
static inline bool sign_change(double a, double b) { return a == 0.0 || b == 0.0 || (a < 0.0) != (b < 0.0); }   // mqYli
static bool refine(const Shooter &me, const Target &tg, const Kind &k, double speed, double lat, double lo, double hi, const Pred *p, Cand *out) {
    Cand a, b;
    if (!solve_at(me, tg, k, speed, lat, lo, p, &a)) return false;
    if (!solve_at(me, tg, k, speed, lat, hi, p, &b)) return false;
    Cand best = a.err <= b.err ? a : b;
    for (int i = 0; i < 12; i++) {
        double mid = (lo + hi) * 0.5;
        Cand m;
        if (!solve_at(me, tg, k, speed, lat, mid, p, &m)) break;
        if (m.err < best.err) best = m;
        if (sign_change(a.delta, m.delta)) {
            hi = mid;
        } else {
            lo = mid;
            a = m;
        }
    }
    *out = best;
    return true;
}
enum { MAX_CANDS = 64 };
static int build_candidates(const Shooter &me, const Target &tg, const Kind &k, double speed, double lat, const Pred *p, Cand *out) {
    int n = 0;
    Cand prev, best;
    bool has_prev = solve_at(me, tg, k, speed, lat, 0.25, p, &prev);
    bool has_best = has_prev;
    if (has_prev) best = prev;
    for (double t = 0.5; t <= k.max_ticks; t += 0.25) {
        Cand c;
        if (!solve_at(me, tg, k, speed, lat, t, p, &c)) continue;
        if (!has_best || c.err < best.err) {
            best = c;
            has_best = true;
        }
        if (has_prev && sign_change(prev.delta, c.delta)) {
            Cand r;
            if (refine(me, tg, k, speed, lat, prev.exact, c.exact, p, &r) &&
                (n == 0 || dabs(r.exact - out[n - 1].exact) > 0.2) && n < MAX_CANDS)
                out[n++] = r;
        }
        prev = c;
        has_prev = true;
    }
    if (has_best && n == 0) out[n++] = best;
    return n;
}
// traceAimPath: the projectile tick by tick against the blocks and the swept predicted box
static void trace_path(J &j, const Shooter &me, const Target &tg, Cand *c, const Kind &k, double speed, double lat, const Pred *p) {
    double yr = to_rad((double)c->yaw), pr = to_rad((double)c->pitch);
    double x = me.x - cos(yr) * 0.16, y = me.y + (double)me.eye - 0.10000000149, z = me.z - sin(yr) * 0.16;
    double vx = -sin(yr) * cos(pr) * speed, vy = -sin(pr) * speed, vz = cos(yr) * cos(pr) * speed;
    double hw = (double)tg.width * 0.5;
    for (int i = 1; i <= c->ticks + 2; i++) {
        V3 a = {x, y, z}, b = {x + vx, y + vy, z + vz};
        V3 bh;
        bool block = ray_trace_blocks(j, a, b, &bh);
        TP p0, p1;
        bool ok0 = predict(tg.id, lat + i - 1.0, p, &p0);
        bool ok1 = predict(tg.id, lat + i, p, &p1);
        if (!ok1 || !ok0) return;
        BB b0 = {p0.x - hw, p0.y, p0.z - hw, p0.x + hw, p0.y + tg.height, p0.z + hw};
        BB b1 = {p1.x - hw, p1.y, p1.z - hw, p1.x + hw, p1.y + tg.height, p1.z + hw};
        BB u = {dmin(b0.x0, b1.x0), dmin(b0.y0, b1.y0), dmin(b0.z0, b1.z0), dmax(b0.x1, b1.x1), dmax(b0.y1, b1.y1), dmax(b0.z1, b1.z1)};
        u = expand(u, k.expand);
        V3 eh;
        bool ent = intercept(u, a, b, &eh);
        double db = block ? dist2(a, bh) : DMAX;
        double de = ent ? dist2(a, eh) : DMAX;
        if (ent && de <= db) {
            c->hit = true;
            c->has_hit = true;
            c->hitv = eh;
            return;
        }
        if (block) {
            c->blocked = true;
            c->has_hit = true;
            c->hitv = bh;
            return;
        }
        x = b.x;
        y = b.y;
        z = b.z;
        vx *= k.drag;
        vy = vy * k.drag - k.gravity;
        vz *= k.drag;
    }
}
// UMZR
static AimResult solve(J &j, const Shooter &me, const Target &tg, const Kind &k, double speed, double lat, double min_conf) {
    AimResult r;
    __builtin_memset(&r, 0, sizeof r);
    r.status = ST_IMPOSSIBLE;
    if (speed <= 0.05) return r;
    Pred pred = make_pred(tg.width, tg.height);
    static Cand cands[MAX_CANDS];
    int n = build_candidates(me, tg, k, speed, lat, &pred, cands);
    Cand *best = nullptr, *fallback = nullptr;
    bool any_blocked = false;
    for (int i = 0; i < n; i++) {
        Cand *c = &cands[i];
        trace_path(j, me, tg, c, k, speed, lat, &pred);
        any_blocked |= c->blocked;
        if (!c->hit || (best != nullptr && !(c->exact < best->exact))) {
            if (!c->hit && (fallback == nullptr || c->err < fallback->err)) fallback = c;
        } else {
            best = c;
        }
    }
    Cand *use = best ? best : fallback;
    if (best) r.status = best->pred.confidence >= min_conf ? ST_HIT : ST_LOW_CONFIDENCE;
    else r.status = (fallback ? !fallback->blocked : !any_blocked) ? ST_IMPOSSIBLE : ST_BLOCKED;
    if (!use) return r;
    r.yaw = use->yaw;
    r.pitch = use->pitch;
    r.ticks = use->ticks;
    r.confidence = use->pred.confidence;
    r.has_pred = true;
    r.pred = use->pred;
    r.has_hit = use->has_hit;
    r.hit = use->hitv;
    return r;
}

// ------------------------------------------------------------------------------------------------------------
// AutoAim state
// ------------------------------------------------------------------------------------------------------------
enum Action { A_NONE, A_RELEASE_BOW, A_SWAP_TO_ROD, A_CAST_ROD, A_RECYCLE_ROD, A_REEL_ROD_HIT, A_REEL_ROD_MISS };   // AutoAim$1
enum RodState { R_READY, R_CAST, R_COOLDOWN };                                                                    // AutoAim$2

static jobject s_target;         // entityPlayer (global ref)
static int s_target_id = -1;
static bool s_aim_set;           // aimSolution != null
static AimResult s_aim;
static int s_pending = A_NONE;
static int s_rod_state = R_READY;
static int s_hit_streak, s_cooldown_ticks, s_cast_start_tick, s_miss_streak;
static double s_latency;         // smoothedLatencyMillis
static bool s_casting;           // LvifHr
static bool s_swapped_to_rod;
static int s_prev_slot = -1;     // Vx3
static bool s_smooth_init;       // srOx1
static float s_smooth_yaw, s_smooth_pitch;
// sets / maps of AutoAim
enum { MAX_IDS = 512 };
static int s_alive_ids[MAX_IDS], s_alive_n;     // BXFwSu
static int s_reset_ids[MAX_IDS], s_reset_n;     // TcE
struct Tracked { int id; jobject ref; };        // trackedPlayersById
static Tracked s_tracked[MAX_IDS];
static int s_tracked_n;
// rotation plumbing
static AaRot s_last_sent;        // RotationUtils.lastSentRotation
static bool s_last_sent_ok;
static unsigned char s_rotating; // our look is on the player this tick (slot 13 keeps the silent rotation on)
static jobject s_world_ref;      // weak ref: world change = LoadWorldEvent
static bool s_had_world;

static bool id_in(const int *a, int n, int id) {
    for (int i = 0; i < n; i++)
        if (a[i] == id) return true;
    return false;
}
static bool id_remove(int *a, int *n, int id) {
    for (int i = 0; i < *n; i++)
        if (a[i] == id) {
            a[i] = a[--*n];
            return true;
        }
    return false;
}
static void id_add(int *a, int *n, int id) {
    if (!id_in(a, *n, id) && *n < MAX_IDS) a[(*n)++] = id;
}
static void tracked_remove(J &j, int id) {
    for (int i = 0; i < s_tracked_n; i++)
        if (s_tracked[i].id == id) {
            if (s_tracked[i].ref) j.t->DeleteGlobalRef(j.env, s_tracked[i].ref);
            s_tracked[i] = s_tracked[--s_tracked_n];
            return;
        }
}
static void tracked_clear(J *j) {
    for (int i = 0; i < s_tracked_n; i++)
        if (s_tracked[i].ref && j) j->t->DeleteGlobalRef(j->env, s_tracked[i].ref);
    s_tracked_n = 0;
}
static void set_target(J &j, jobject e) {
    if (s_target && e && j.t->IsSameObject(j.env, s_target, e)) return;
    if (s_target) j.t->DeleteGlobalRef(j.env, s_target);
    s_target = e ? j.t->NewGlobalRef(j.env, e) : 0;
    s_target_id = s_target ? entity_id(j, s_target) : -1;
}
static void drop_target(J *j) {
    if (s_target && j) j->t->DeleteGlobalRef(j->env, s_target);
    s_target = 0;
    s_target_id = -1;
}

static inline double min_confidence() { return (double)auto_aim_minimum_confidence.value / 100.0; }
static inline bool rod_automatic() { return (int)jround((double)auto_aim_rod_mode.value) == 1; }   // PMaFht
static inline int bow_flight_ticks() { long long v = jround((double)auto_aim_bow_flight.value * 20.0); return v < 1 ? 1 : (int)v; }

static void clear_aim(J *j, bool target) {   // clearAimSolution
    s_aim_set = false;
    s_hit_streak = 0;
    s_pending = A_NONE;
    if (target) drop_target(j);
}
static void reset_visualisation() {}   // Visualise keeps no smoothing state (Trajectories style)

// ---- hotbar ----
static jobject inventory(J &j) { return j.t->GetObjectField(j.env, j.player, j.ids->EntityPlayer_inventory); }
static int current_slot(J &j) {
    jobject inv = inventory(j);
    if (!inv) return -1;
    int c = j.t->GetIntField(j.env, inv, j.ids->InventoryPlayer_currentItem);
    del(j, inv);
    return c;
}
static int slot_item_id(J &j, int slot) {
    jobject inv = inventory(j);
    jobject arr = inv ? j.t->GetObjectField(j.env, inv, j.ids->InventoryPlayer_mainInventory) : 0;
    jobject st = arr ? j.t->GetObjectArrayElement(j.env, (jobjectArray)arr, slot) : 0;
    if (exc(j)) st = 0;
    int id = item_id_of_stack(j, st);
    del(j, st);
    del(j, arr);
    del(j, inv);
    return id;
}
static int find_hotbar_slot(J &j, int item) {
    for (int i = 0; i < 9; i++)
        if (slot_item_id(j, i) == item) return i;
    return -1;
}
static int find_sword_slot(J &j) {
    int cur = current_slot(j);
    if (cur >= 0 && cur <= 8 && is_sword(slot_item_id(j, cur))) return cur;
    for (int i = 0; i < 9; i++)
        if (is_sword(slot_item_id(j, i))) return i;
    return -1;
}
static void select_slot(J &j, int slot) {
    if (!j.player || !j.world || slot < 0 || slot > 8) return;
    jobject inv = inventory(j);
    if (!inv) return;
    if (j.t->GetIntField(j.env, inv, j.ids->InventoryPlayer_currentItem) != slot) {
        j.t->SetIntField(j.env, inv, j.ids->InventoryPlayer_currentItem, slot);
        jobject pc = j.t->GetObjectField(j.env, j.mc, j.ids->Minecraft_playerController);
        if (pc) {
            j.t->CallVoidMethod(j.env, pc, m_sync_item);
            exc(j);
            del(j, pc);
        }
    }
    del(j, inv);
}
static bool holding_rod(J &j) { return j.player && held_item_id(j, j.player) == ITEM_FISHING_ROD; }
static void restore_hotbar_slot(J *j) {
    if (!s_swapped_to_rod) return;
    if (j && j->player && j->world && holding_rod(*j)) select_slot(*j, s_prev_slot);
    s_swapped_to_rod = false;
    s_prev_slot = -1;
}

// ---- the look (Jade RotationHandler: silent, movement fix, quantised against lastSentRotation) ----
static AaRot last_sent(J &j) { return s_last_sent_ok ? s_last_sent : get_entity_rotation(j.jvm, j.player); }
static AaRot camera(J &j) { return is_silent_rotation_active() ? get_silent_rotation() : get_entity_rotation(j.jvm, j.player); }
static float sensitivity(J &j) {
    jobject gs = j.t->GetObjectField(j.env, j.mc, j.ids->Minecraft_gameSettings);
    float s = gs ? j.t->GetFloatField(j.env, gs, j.ids->GameSettings_mouseSensitivity) : 0.5f;
    del(j, gs);
    return s;
}
// RotationUtils.NSsr -> RotationQuantizer.quantizeRotation
static AaRot quantize(J &j, float yaw, float pitch, AaRot last) {
    float cy = last.yaw, cp = last.pitch;
    float near = cy + (fmodf(fmodf(yaw - cy + 180.0f, 360.0f) + 360.0f, 360.0f) - 180.0f);
    float f = sensitivity(j) * 0.6f + 0.2f;
    double st = (double)(f * f * f) * 1.2;
    AaRot r;
    r.yaw = cy + (float)((double)jround((double)(near - cy) / st) * st);
    r.pitch = clampf(cp + (float)((double)jround((double)(pitch - cp) / st) * st), -90.0f, 90.0f);
    return r;
}
static void put_look(J &j, Ctx *ctx, AaRot r) {
    AaRot cam = camera(j);
    apply_player_rotation(ctx, true, 1, 0, cam);
    AaRot off = get_silent_rotation_offset();
    if (off.yaw != 0.0f || off.pitch != 0.0f) apply_silent_rotation(AaRot{-off.yaw, -off.pitch});
    set_entity_rotation(j.jvm, j.player, r);
    set_entity_prev_rotation(j.jvm, j.player, r);
    java_entity_player_sp_prev_render_arm_pitch(j.jvm, j.player, r);
    java_entity_player_sp_render_arm_pitch(j.jvm, j.player, r);
    exc(j);
}
static void release_look(J &j, Ctx *ctx) {
    if (!is_silent_rotation_active()) return;
    AaRot cam = get_silent_rotation();
    apply_player_rotation(ctx, true, 0, 0, cam);
    apply_player_rotation(ctx, false, 0, 0, cam);
    exc(j);
}

static void reset_combat_state(J *j) {   // resetCombatState
    restore_hotbar_slot(j);
    drop_target(j);
    s_aim_set = false;
    s_pending = A_NONE;
    s_rod_state = R_READY;
    s_hit_streak = 0;
    s_cooldown_ticks = 0;
    s_miss_streak = 0;
    s_casting = false;
    s_swapped_to_rod = false;
    s_prev_slot = -1;
    s_smooth_init = false;
    reset_visualisation();
}
static void reset_module_state(J *j) {   // resetModuleState
    reset_combat_state(j);
    pred_reset_all();
    tracker_clear();
    s_alive_n = 0;
    s_reset_n = 0;
    tracked_clear(j);
    s_latency = 0.0;
}

// ---- targets ----
struct Snap { jobject e; int id; };
enum { MAX_PLAYERS = 256 };
static Snap s_players[MAX_PLAYERS];
static int s_players_n;
static void snapshot_players(J &j) {
    s_players_n = 0;
    jobject list = j.t->GetObjectField(j.env, j.world, j.ids->World_playerEntities);
    if (!list) return;
    int n = j.t->CallIntMethod(j.env, list, j.ids->List_size);
    if (exc(j)) n = 0;
    for (int i = 0; i < n && s_players_n < MAX_PLAYERS; i++) {
        jobject e = j.t->CallObjectMethod(j.env, list, j.ids->List_get, i);
        if (exc(j) || !e) continue;
        s_players[s_players_n].e = e;
        s_players[s_players_n].id = entity_id(j, e);
        s_players_n++;
    }
    del(j, list);
}
static bool in_player_list(J &j, jobject e) {   // playerEntities.contains(e)
    int id = entity_id(j, e);
    for (int i = 0; i < s_players_n; i++)
        if (s_players[i].id == id && j.t->IsSameObject(j.env, s_players[i].e, e)) return true;
    return false;
}
// getCrosshairAngle: from the player's own (camera) look
static double crosshair_angle(J &j, jobject e) {
    AaRot cam = camera(j);
    double dx = posx(j, e) - posx(j, j.player);
    double dz = posz(j, e) - posz(j, j.player);
    double dy = posy(j, e) + (double)eye_height(j, e) * 0.8 - (posy(j, j.player) + (double)eye_height(j, j.player));
    double h = sqrt(dx * dx + dz * dz);
    float yaw = (float)to_deg(atan2(dz, dx)) - 90.0f;
    float pitch = (float)(-to_deg(atan2(dy, h)));
    double a = (double)wrap180(yaw - cam.yaw);
    double b = (double)(pitch - cam.pitch);
    return sqrt(a * a + b * b);
}
static double dist_sq(J &j, jobject e) {   // getDistanceSqToEntity
    double dx = posx(j, j.player) - posx(j, e), dy = posy(j, j.player) - posy(j, e), dz = posz(j, j.player) - posz(j, e);
    return dx * dx + dy * dy + dz * dz;
}
static bool valid_target(J &j, jobject e, double fov) {   // isValidTarget
    if (!e || j.t->IsSameObject(j.env, e, j.player) || is_dead(j, e) || j.t->GetIntField(j.env, e, f_death_time) != 0 ||
        health(j, e) <= 0.0f)
        return false;
    if (!j.world) return false;
    jobject w = j.t->CallObjectMethod(j.env, j.world, j.ids->World_getEntityByID, entity_id(j, e));
    if (exc(j)) w = 0;
    bool same = w && j.t->IsSameObject(j.env, w, e);
    del(j, w);
    if (!same || !in_player_list(j, e)) return false;
    if (entity_flags_has(j.jvm, e, 4) || entity_flags_has(j.jvm, e, 2)) return false;   // ClientUtils.isFriend / AntiBot
    bool mate = entity_flags_has(j.jvm, e, 1);                                         // ClientUtils.isTeammate
    if (!(mate ? auto_aim_teammates.value : auto_aim_players.value)) return false;
    if (!auto_aim_invisible.value) {
        bool inv = j.t->CallBooleanMethod(j.env, e, m_is_invisible) != 0;
        if (exc(j)) inv = false;
        if (inv) return false;
    }
    double r = (double)auto_aim_range.value;
    if (dist_sq(j, e) > r * r) return false;
    bool seen = j.t->CallBooleanMethod(j.env, j.player, m_can_see, e) != 0;
    if (exc(j)) seen = false;
    if (!seen) return false;
    return crosshair_angle(j, e) <= fov;
}
static bool opponent_looking(J &j, jobject e) {   // WCrjIv
    double dx = posx(j, j.player) - posx(j, e), dz = posz(j, j.player) - posz(j, e);
    double d = sqrt(dx * dx + dz * dz);
    if (d < 1.0E-6) return true;
    double yr = to_rad((double)j.t->GetFloatField(j.env, e, f_yaw_head));
    double fx = -sin(yr), fz = cos(yr);
    return fx * (dx / d) + fz * (dz / d) >= cos(to_rad(80.0));
}
static bool valid_rod_target(J &j, jobject e, double fov) {
    if (!valid_target(j, e, fov)) return false;
    if (auto_aim_opponent_looking.value && !opponent_looking(j, e)) return false;
    double lo = dmin((double)auto_aim_minimum_rod_range.value, (double)auto_aim_maximum_rod_range.value);
    double hi = dmax((double)auto_aim_minimum_rod_range.value, (double)auto_aim_maximum_rod_range.value);
    double d = dist_sq(j, e);
    return d >= lo * lo && d <= hi * hi;
}
// DEhn / selectRodTarget; returns a local ref or the current global target
static jobject select_target(J &j, bool rod) {
    double fov = (double)auto_aim_fov.value;
    jobject cur = s_target;
    bool keep = cur && (rod ? valid_rod_target(j, cur, fov) : valid_target(j, cur, fov));
    double cur_angle = keep ? crosshair_angle(j, cur) : DMAX;
    jobject best = 0;
    double best_angle = fov;
    for (int i = 0; i < s_players_n; i++) {
        jobject e = s_players[i].e;
        if (rod ? valid_rod_target(j, e, fov) : valid_target(j, e, fov)) {
            double a = crosshair_angle(j, e);
            if (a < best_angle) {
                best_angle = a;
                best = e;
            }
        }
    }
    bool differ = !(best && cur && j.t->IsSameObject(j.env, best, cur)) && !(best == 0 && cur == 0);
    if (keep && differ && !(best_angle + 1.25 < cur_angle)) return cur;
    return best;
}

// ---- conditions ----
static bool can_operate(J &j) {   // isInWorld && currentScreen == null && inGameHasFocus && !isDead
    if (!j.player || !j.world) return false;
    jobject scr = j.t->GetObjectField(j.env, j.mc, j.ids->Minecraft_currentScreen);
    bool open = scr != 0;
    del(j, scr);
    if (open) return false;
    if (!j.t->GetBooleanField(j.env, j.mc, j.ids->Minecraft_inGameHasFocus)) return false;
    return !is_dead(j, j.player);
}
static bool bow_fully_drawn(J &j) {
    if (!j.player) return false;
    return held_item_id(j, j.player) == ITEM_BOW && item_in_use_id(j, j.player) == ITEM_BOW &&
           j.t->GetIntField(j.env, j.player, j.ids->EntityPlayer_itemInUseCount) > 0;
}
static bool using_bow(J &j) {
    if (!auto_aim_bow.value || !j.player || !mouse_down(j, 1)) return false;
    return held_item_id(j, j.player) == ITEM_BOW;
}
static bool automatic_conditions(J &j) {
    if (auto_aim_not_holding_left.value && mouse_down(j, 0)) return false;
    if (auto_aim_not_holding_right.value && mouse_down(j, 1)) return false;
    return !auto_aim_holding_weapon.value || is_holding_accepted_weapon(j.jvm, j.player);
}

static bool is_viable(const AimResult &r) { return r.status == ST_HIT || r.status == ST_LOW_CONFIDENCE; }
static bool is_hit(const AimResult &r) { return r.status == ST_HIT; }
static void update_outcome(J &j) {   // updateAimOutcome
    if (s_aim_set && is_hit(s_aim)) {
        s_hit_streak++;
        s_miss_streak = 0;
    } else if (s_aim_set && is_viable(s_aim)) {
        s_hit_streak = 0;
        s_miss_streak = 0;
    } else {
        s_hit_streak = 0;
        s_miss_streak++;
        if (s_miss_streak > 20) drop_target(&j);
    }
}
static bool within_tolerance(J &j, double ty, double tp) {   // isWithinAngleTolerance
    if (!s_aim_set) return false;
    AaRot ls = last_sent(j);
    double dy = dabs((double)wrap180(s_aim.yaw - ls.yaw));
    double dp = dabs((double)(s_aim.pitch - ls.pitch));
    return dy <= ty && dp <= tp;
}
static bool target_reachable(J &j) {   // isTargetReachable
    if (!s_aim_set || !s_aim.has_pred || s_aim.pred.confidence < 0.18) return false;
    double base = s_target ? (double)j.t->GetIntField(j.env, s_target, f_server_y) / 32.0 : s_aim.pred.y;
    double d = s_aim.pred.y - base;
    int amp = s_target ? jump_amplifier(j, s_target) : -1;
    double up = 1.5 + (amp < 0 ? 0.0 : (double)(amp + 1) * 0.75);
    return d >= -1.5 && d <= up;
}

// ---- rotation smoothing ----
static float step_toward(float d, float lim) { return fabs_(d) <= 0.08f ? d : clampf(d * 0.45f, -lim, lim); }   // gcPk
static float step_yaw(float from, float to) { return from + step_toward(wrap180(to - from), 40.0f); }
static float step_pitch(float from, float to) { return clampf(from + step_toward(to - from, 15.0f), -90.0f, 90.0f); }

// the RotationEvent result of this tick (setRotation(yaw, pitch, 55))
static bool s_want;
static float s_want_yaw, s_want_pitch;
static void set_rotation(float yaw, float pitch) {
    s_want = true;
    s_want_yaw = yaw;
    s_want_pitch = pitch;
}
static void apply_smoothed() {
    if (s_smooth_init) set_rotation(s_smooth_yaw, s_smooth_pitch);
}
static void smooth_toward(J &j, float yaw, float pitch) {
    if (!s_smooth_init) {
        AaRot ls = last_sent(j);   // RotationEvent yaw/pitch are null here: lastSentRotation
        s_smooth_yaw = ls.yaw;
        s_smooth_pitch = ls.pitch;
        s_smooth_init = true;
    }
    s_smooth_yaw = step_yaw(s_smooth_yaw, yaw);
    s_smooth_pitch = step_pitch(s_smooth_pitch, pitch);
    apply_smoothed();
}
static void drift_toward_player(J &j) {
    if (s_smooth_init && j.player) {
        AaRot cam = camera(j);
        s_smooth_yaw = step_yaw(s_smooth_yaw, cam.yaw);
        s_smooth_pitch = step_pitch(s_smooth_pitch, cam.pitch);
        apply_smoothed();
    }
}

static Shooter shooter(J &j) { return Shooter{posx(j, j.player), posy(j, j.player), posz(j, j.player), eye_height(j, j.player)}; }
static Target target_info(J &j, jobject e) { return Target{entity_id(j, e), ewidth(j, e), eheight(j, e)}; }
static Pred collision_check(J &j, jobject e) { return make_pred(ewidth(j, e), eheight(j, e)); }   // createCollisionCheck

// getLateralLeadCorrection
static double squared_sine_between(double ax, double az, double bx, double bz) {
    double la = sqrt(ax * ax + az * az), lb = sqrt(bx * bx + bz * bz);
    if (!(la < 1.0E-6) && !(lb < 0.04)) {
        double c = dabs(ax * bz - az * bx);
        double s = c / (la * lb);
        return dmax(0.0, dmin(1.0, s * s));
    }
    return 0.0;
}
static double lateral_lead(J &j, jobject e) {
    if (!e || !j.player) return 0.0;
    double vx, vz;
    pred_average_velocity(entity_id(j, e), &vx, &vz);
    double dx = (double)j.t->GetIntField(j.env, e, f_server_x) / 32.0 - posx(j, j.player);
    double dz = (double)j.t->GetIntField(j.env, e, f_server_z) / 32.0 - posz(j, j.player);
    return 4.0 * squared_sine_between(dx, dz, vx, vz);
}

// ------------------------------------------------------------------------------------------------------------
// TickStartEvent
// ------------------------------------------------------------------------------------------------------------
static void purge_removed_players(J &j) {
    static int ids[REMOVED_CAP];
    int n = tracker_take_removed(ids, REMOVED_CAP);
    for (int i = 0; i < n; i++) {
        int id = ids[i];
        pred_remove(id);
        id_add(s_reset_ids, &s_reset_n, id);
        tracked_remove(j, id);
        if (s_target && s_target_id == id) {
            clear_aim(&j, true);
            reset_visualisation();
        }
    }
}
static void update_player_tracking(J &j) {
    s_alive_n = 0;
    for (int i = 0; i < s_players_n; i++) {
        jobject e = s_players[i].e;
        if (j.t->IsSameObject(j.env, e, j.player)) continue;
        int id = s_players[i].id;
        // trackedPlayersById.put(id, e): the previous object of this id
        bool replaced = false;
        Tracked *tr = nullptr;
        for (int k = 0; k < s_tracked_n; k++)
            if (s_tracked[k].id == id) tr = &s_tracked[k];
        if (tr) {
            replaced = !j.t->IsSameObject(j.env, tr->ref, e);
            if (replaced) {
                j.t->DeleteGlobalRef(j.env, tr->ref);
                tr->ref = j.t->NewGlobalRef(j.env, e);
            }
        } else if (s_tracked_n < MAX_IDS) {
            s_tracked[s_tracked_n].id = id;
            s_tracked[s_tracked_n].ref = j.t->NewGlobalRef(j.env, e);
            s_tracked_n++;
        }
        if (!is_dead(j, e) && j.t->GetIntField(j.env, e, f_death_time) <= 0 && !(health(j, e) <= 0.0f)) {
            id_add(s_alive_ids, &s_alive_n, id);
            double sx = (double)j.t->GetIntField(j.env, e, f_server_x) / 32.0;
            double sy = (double)j.t->GetIntField(j.env, e, f_server_y) / 32.0;
            double sz = (double)j.t->GetIntField(j.env, e, f_server_z) / 32.0;
            bool reset = id_remove(s_reset_ids, &s_reset_n, id) || replaced;
            if (reset) {
                pred_remove(id);
                tracker_remove(id);
                tracker_reset_position(id, sx, sy, sz);
                if (s_target && s_target_id == id) {
                    clear_aim(&j, true);
                    reset_visualisation();
                }
            }
            int amp = jump_amplifier(j, e);
            bool using_item = j.t->CallBooleanMethod(j.env, e, j.ids->EntityPlayer_isUsingItem) != 0;
            if (exc(j)) using_item = false;
            bool blocking = j.t->CallBooleanMethod(j.env, e, m_is_blocking) != 0;
            if (exc(j)) blocking = false;
            bool busy = blocking || (using_item && item_in_use_id(j, e) == ITEM_BOW);
            bool placing = false;
            {
                jobject st = j.t->CallObjectMethod(j.env, e, m_held_item);
                if (exc(j)) st = 0;
                placing = st && stack_is_item_block(j, st) && j.t->GetFloatField(j.env, e, j.ids->Entity_rotationPitch) > 70.0f;
                del(j, st);
            }
            bool sprinting = j.t->CallBooleanMethod(j.env, e, j.ids->Entity_isSprinting) != 0;
            if (exc(j)) sprinting = false;
            bool on_ground = j.t->GetBooleanField(j.env, e, j.ids->Entity_onGround) != 0;
            pred_motion_state(id, j.t->GetFloatField(j.env, e, f_yaw_head), busy, sprinting, on_ground, amp, placing);
            if (pred_has_samples(id) && pred_dist2_last(id, sx, sy, sz) > 2.25) {
                pred_remove(id);
                tracker_reset_position(id, sx, sy, sz);
            } else if (!pred_has_samples(id)) {
                tracker_track_initial(id, sx, sy, sz);
            }
        } else {
            id_add(s_reset_ids, &s_reset_n, id);
            pred_remove(id);
            tracker_remove(id);
            if (s_target && s_target_id == id) {
                clear_aim(&j, true);
                reset_visualisation();
            }
        }
    }
    if (s_target && !id_in(s_alive_ids, s_alive_n, s_target_id)) {
        pred_remove(s_target_id);
        drop_target(&j);
    }
    // NetworkPlayerInfo.getResponseTime of the local player
    if (m_player_info && m_response_time && j.ids->Minecraft_getNetHandler && j.ids->Entity_uniqueId) {
        jobject nh = j.t->CallObjectMethod(j.env, j.mc, j.ids->Minecraft_getNetHandler);
        if (exc(j)) nh = 0;
        jobject uuid = nh ? j.t->GetObjectField(j.env, j.player, j.ids->Entity_uniqueId) : 0;
        jobject info = uuid ? j.t->CallObjectMethod(j.env, nh, m_player_info, uuid) : 0;
        if (exc(j)) info = 0;
        if (info) {
            int rt = j.t->CallIntMethod(j.env, info, m_response_time);
            if (exc(j)) rt = -1;
            if (rt >= 0) {
                double v = dmin(1000.0, (double)rt);
                s_latency = s_latency == 0.0 ? v : s_latency * 0.85 + v * 0.15;
            }
        }
        del(j, info);
        del(j, uuid);
        del(j, nh);
    }
}

static void begin_rod_cooldown() {
    s_rod_state = R_COOLDOWN;
    if (s_swapped_to_rod) {
        long long v = jround((double)auto_aim_cooldown.value * 20.0);
        s_cooldown_ticks = v < 1 ? 1 : (int)v;
    } else {
        s_cooldown_ticks = 1;
    }
    s_aim_set = false;
    s_hit_streak = 0;
    s_casting = false;
}
static bool should_recycle_hook(J &j, int hook_age, int ticks) {
    if (!s_target) return true;
    double ahead = dmax(1.0, (double)(ticks - hook_age));
    Pred p = collision_check(j, s_target);
    TP tp;
    if (!predict(s_target_id, s_latency / 100.0 + ahead, &p, &tp)) return true;
    return tp.confidence < min_confidence();
}
static bool hook_touches(J &j, jobject hook) {   // lnfE04
    BB t = expand(entity_box(j, s_target), 0.35);
    BB h = entity_box(j, hook);
    return intersects(t, h);
}
static bool hook_will_hit(J &j, jobject hook) {   // TEfdK
    if (!s_target || !valid_target(j, s_target, 360.0)) return false;
    double x = posx(j, hook), y = posy(j, hook), z = posz(j, hook);
    double vx = j.t->GetDoubleField(j.env, hook, j.ids->Entity_motionX);
    double vy = j.t->GetDoubleField(j.env, hook, j.ids->Entity_motionY);
    double vz = j.t->GetDoubleField(j.env, hook, j.ids->Entity_motionZ);
    double lat = s_latency / 100.0;
    Pred p = collision_check(j, s_target);
    double hw = (double)ewidth(j, s_target) * 0.5;
    float h = eheight(j, s_target);
    for (int i = 1; i <= 24; i++) {
        V3 a = {x, y, z}, b = {x + vx, y + vy, z + vz};
        V3 bh;
        bool block = ray_trace_blocks(j, a, b, &bh);
        TP tp;
        if (!predict(s_target_id, lat + i, &p, &tp)) return true;
        BB box = expand(BB{tp.x - hw, tp.y, tp.z - hw, tp.x + hw, tp.y + h, tp.z + hw}, 0.3);
        V3 eh;
        if (intercept(box, a, b, &eh) && (!block || dist2(a, eh) <= dist2(a, bh))) return true;
        if (block) return false;
        x += vx;
        y += vy;
        z += vz;
        vx *= 0.92;
        vy = vy * 0.92 - 0.04;
        vz *= 0.92;
    }
    return false;
}
static void tick_fishing_rod(J &j) {
    if (!auto_aim_rod.value) {
        restore_hotbar_slot(&j);
        s_rod_state = R_READY;
        return;
    }
    if (!holding_rod(j)) {
        if (s_rod_state != R_COOLDOWN && (!s_swapped_to_rod || s_pending != A_SWAP_TO_ROD)) {
            s_swapped_to_rod = false;
            s_prev_slot = -1;
            s_rod_state = R_READY;
        }
        return;
    }
    jobject hook = fish_entity(j);
    if (!hook) {
        int wait = 10 + (int)jceil(s_latency / 50.0);
        int ticks = j.t->GetIntField(j.env, j.player, j.ids->Entity_ticksExisted);
        if (s_rod_state == R_CAST && ticks - s_cast_start_tick > wait) begin_rod_cooldown();
        return;
    }
    if (s_casting) {
        s_rod_state = R_CAST;
        jobject caught = f_caught ? j.t->GetObjectField(j.env, hook, f_caught) : 0;
        bool hit = s_target && ((caught && j.t->IsSameObject(j.env, caught, s_target)) || hook_touches(j, hook));
        bool other = caught && !(s_target && j.t->IsSameObject(j.env, caught, s_target));
        int ticks = s_aim_set ? s_aim.ticks : 20;
        int age = j.t->GetIntField(j.env, hook, j.ids->Entity_ticksExisted);
        bool expired = age > ticks + 10;
        bool miss = age > 3 && !hook_will_hit(j, hook);
        bool recycle = should_recycle_hook(j, age, ticks);
        if (hit) s_pending = A_REEL_ROD_HIT;
        else if (recycle) s_pending = A_RECYCLE_ROD;
        else if (other || expired || miss || is_dead(j, hook)) s_pending = A_REEL_ROD_MISS;
        del(j, caught);
    }
    del(j, hook);
}

static void on_tick_start(J &j) {
    if (!j.player || !j.world) {   // !ClientUtils.isInWorld()
        reset_combat_state(&j);
        return;
    }
    s_flush_n = 0;
    for (int i = 0; i < s_players_n && s_flush_n < 512; i++) s_flush_ids[s_flush_n++] = s_players[i].id;
    tracker_flush();
    s_now = now_ticks();
    purge_removed_players(j);
    update_player_tracking(j);
    if (s_cooldown_ticks > 0) {
        s_cooldown_ticks--;
        if (s_cooldown_ticks == 0) s_rod_state = R_READY;
    }
    tick_fishing_rod(j);
}

// ------------------------------------------------------------------------------------------------------------
// RotationEvent
// ------------------------------------------------------------------------------------------------------------
static void on_rotation(J &j) {
    if (!can_operate(j)) {
        jobject hook = j.player ? fish_entity(j) : 0;
        if (!j.player || !hook) restore_hotbar_slot(&j);
        del(j, hook);
        clear_aim(&j, false);
        s_smooth_init = false;
        return;
    }
    bool bow = using_bow(j);
    bool drawn = bow && bow_fully_drawn(j);
    bool auto_rod = rod_automatic() && auto_aim_rod.value && !bow;
    bool manual_rod = !rod_automatic() && auto_aim_rod.value && holding_rod(j);
    if (!bow && !manual_rod && !auto_rod) {
        clear_aim(&j, true);
        s_smooth_init = false;
        return;
    }
    if (auto_rod && !automatic_conditions(j)) {
        if (s_swapped_to_rod) restore_hotbar_slot(&j);
        clear_aim(&j, true);
        return;
    }
    jobject old = s_target ? j.t->NewLocalRef(j.env, s_target) : 0;
    jobject sel = select_target(j, auto_rod);
    if (sel == s_target) {
        // kept
    } else if (sel) {
        set_target(j, sel);
    } else {
        drop_target(&j);
    }
    bool changed = !((old == 0 && s_target == 0) || (old && s_target && j.t->IsSameObject(j.env, old, s_target)));
    del(j, old);
    if (changed) {
        s_aim_set = false;
        s_hit_streak = 0;
        s_pending = A_NONE;
        reset_visualisation();
    }
    jobject hook = fish_entity(j);
    bool hook_out = hook != 0;
    del(j, hook);
    if (!s_target) {
        if (s_swapped_to_rod && !hook_out) restore_hotbar_slot(&j);
        s_aim_set = false;
        s_hit_streak = 0;
        if (bow) drift_toward_player(j);
        return;
    }
    if (auto_rod && s_rod_state == R_READY && !hook_out && !holding_rod(j)) {
        int rod_slot = find_hotbar_slot(j, ITEM_FISHING_ROD);
        int sword_slot = find_sword_slot(j);
        if (rod_slot < 0 || sword_slot < 0) {
            clear_aim(&j, true);
            return;
        }
        s_prev_slot = sword_slot;
    }
    if (auto_rod && holding_rod(j) && !s_swapped_to_rod) {
        s_prev_slot = find_sword_slot(j);
        if (s_prev_slot < 0) return;
        s_swapped_to_rod = true;
    }
    double conf = min_confidence();
    double lat = s_latency / 100.0;
    Shooter me = shooter(j);
    Target tg = target_info(j, s_target);
    if (bow) {
        if (pred_has_recent_velocity(tg.id)) {
            s_aim_set = false;
            s_hit_streak = 0;
            s_pending = A_NONE;
            apply_smoothed();
        } else {
            double progress = draw_progress((double)(72000 - j.t->GetIntField(j.env, j.player, j.ids->EntityPlayer_itemInUseCount)));
            double lead = lat + lateral_lead(j, s_target);
            s_aim = solve(j, me, tg, BOW, 3.0, lead, conf);
            s_aim_set = true;
            update_outcome(j);
            if (s_aim_set && is_hit(s_aim) && target_reachable(j) && drawn && progress >= 1.0 && s_aim.ticks <= bow_flight_ticks() &&
                within_tolerance(j, 1.5, 1.5) && s_hit_streak >= 2)
                s_pending = A_RELEASE_BOW;
        }
    } else if (s_rod_state == R_READY && !hook_out) {
        s_aim = solve(j, me, tg, FISHING_ROD, 1.5, lat, conf);
        s_aim_set = true;
        update_outcome(j);
        if (is_hit(s_aim) && within_tolerance(j, 3.0, 3.0) && s_hit_streak >= 2)
            s_pending = auto_rod && !holding_rod(j) ? A_SWAP_TO_ROD : A_CAST_ROD;
    }
    bool ok = !bow || (s_aim_set && s_aim.ticks <= bow_flight_ticks() && target_reachable(j));
    if (s_aim_set && is_viable(s_aim) && ok) {
        if (bow) smooth_toward(j, s_aim.yaw, s_aim.pitch);
        else set_rotation(s_aim.yaw, s_aim.pitch);
    } else if (bow) {
        apply_smoothed();
    }
}

// ------------------------------------------------------------------------------------------------------------
// handlers
// ------------------------------------------------------------------------------------------------------------
struct ToggleEv { char padding_00[8]; Ctx *ctx; void *desc; unsigned char on; };
struct PktEv { int type; int padding_04; Jvm *jvm; jobject pkt; long long time; int id; int result; };
struct RenderEv { long long type; double camx, camy, camz; Ctx *ctx; float partial; };

static bool track_world(J &j) {   // true = LoadWorldEvent / DisconnectEvent since the last tick
    bool changed = false;
    if (!j.world) {
        changed = s_had_world;
        s_had_world = false;
    } else {
        bool same = s_world_ref && j.t->IsSameObject(j.env, s_world_ref, j.world);
        if (!same) {
            changed = true;
            if (s_world_ref) j.t->DeleteWeakGlobalRef(j.env, s_world_ref);
            s_world_ref = j.t->NewWeakGlobalRef(j.env, j.world);
        }
        s_had_world = true;
    }
    exc(j);
    return changed;
}

// slot 0: runTick, right after getMouseOver (Jade TickStart + RotationEvent)
extern "C" void auto_aim_on_tick(void *event) {
    Ctx *ctx = event ? ((Hook *)event)->ctx : nullptr;
    unsigned char was_rotating = s_rotating;
    s_rotating = 0;
    s_want = false;
    J j;
    if (!begin(j, ctx, 512)) return;
    if (!s_ok) {
        end(j);
        return;
    }
    regions_new_tick();
    s_cj = &j;
    if (track_world(j)) reset_module_state(&j);
    if (j.world) snapshot_players(j);
    else s_players_n = 0;
    on_tick_start(j);
    on_rotation(j);
    if (j.player && j.world) {
        if (s_want && update_rotation_priority_peak(AA_PRIORITY)) {
            put_look(j, ctx, quantize(j, s_want_yaw, s_want_pitch, last_sent(j)));
            s_rotating = 1;
        } else if (was_rotating && rotation_priority_peak <= AA_PRIORITY) {
            release_look(j, ctx);   // RotationHandler drops the look at tick start: this tick's C03 carries the player's own
        }
    }
    s_players_n = 0;   // the snapshot's local refs end with this frame
    s_cj = nullptr;
    end(j);
}

// slot 17: Jade PreUpdateEvent
extern "C" void auto_aim_on_player_update(void *event) {
    if (s_pending == A_NONE) return;
    Ctx *ctx = event ? ((Hook *)event)->ctx : nullptr;
    J j;
    if (!begin(j, ctx, 64)) return;
    if (!s_ok || !can_operate(j)) {
        end(j);
        return;
    }
    int a = s_pending;
    s_pending = A_NONE;
    jobject pc = j.t->GetObjectField(j.env, j.mc, j.ids->Minecraft_playerController);
    if (a == A_RELEASE_BOW) {
        if (using_bow(j) && bow_fully_drawn(j) && s_target && !tracker_has_pending_velocity(s_target_id) && pc) {
            j.t->CallVoidMethod(j.env, pc, m_stop_using, j.player);
            exc(j);
            if (mouse_down(j, 1)) j.t->SetIntField(j.env, j.mc, j.ids->Minecraft_rightClickDelayTimer, 0);
            s_hit_streak = 0;
        }
    } else if (a == A_SWAP_TO_ROD && s_prev_slot >= 0) {
        int rod = find_hotbar_slot(j, ITEM_FISHING_ROD);
        if (rod >= 0) {
            s_swapped_to_rod = true;
            select_slot(j, rod);
            jobject st = j.t->CallObjectMethod(j.env, j.player, m_held_item);
            if (exc(j)) st = 0;
            jobject hook = fish_entity(j);
            if (st && item_id_of_stack(j, st) == ITEM_FISHING_ROD && !hook && pc) {
                j.t->CallBooleanMethod(j.env, pc, m_use_item, j.player, j.world, st);
                exc(j);
                s_rod_state = R_CAST;
                s_cast_start_tick = j.t->GetIntField(j.env, j.player, j.ids->Entity_ticksExisted);
                s_casting = true;
                s_hit_streak = 0;
            }
            del(j, hook);
            del(j, st);
        }
    } else if ((a == A_CAST_ROD || a == A_RECYCLE_ROD || a == A_REEL_ROD_HIT || a == A_REEL_ROD_MISS) && holding_rod(j)) {
        jobject st = j.t->CallObjectMethod(j.env, j.player, m_held_item);
        if (exc(j)) st = 0;
        jobject hook = fish_entity(j);
        bool out = hook != 0;
        del(j, hook);
        if (st) {
            if (a == A_CAST_ROD && !out) {
                if (pc) j.t->CallBooleanMethod(j.env, pc, m_use_item, j.player, j.world, st);
                exc(j);
                s_rod_state = R_CAST;
                s_cast_start_tick = j.t->GetIntField(j.env, j.player, j.ids->Entity_ticksExisted);
                s_casting = true;
            } else if (a == A_RECYCLE_ROD) {
                s_casting = false;
                s_rod_state = R_READY;
                s_cooldown_ticks = 0;
                s_aim_set = false;
                if (s_swapped_to_rod) {
                    restore_hotbar_slot(&j);
                } else if (out && pc) {
                    j.t->CallBooleanMethod(j.env, pc, m_use_item, j.player, j.world, st);
                    exc(j);
                }
            } else if (a == A_REEL_ROD_HIT || a == A_REEL_ROD_MISS) {
                s_casting = false;
                if (s_swapped_to_rod) {
                    begin_rod_cooldown();
                    restore_hotbar_slot(&j);
                } else {
                    if (out && pc) {
                        j.t->CallBooleanMethod(j.env, pc, m_use_item, j.player, j.world, st);
                        exc(j);
                    }
                    begin_rod_cooldown();
                }
            }
            s_hit_streak = 0;
        }
        del(j, st);
    }
    del(j, pc);
    end(j);
}

// slot 18: after the player update; the look this tick's C03 carried
extern "C" void auto_aim_on_late_tick(void *event) {
    Ctx *ctx = event ? ((Hook *)event)->ctx : nullptr;
    if (!ctx || !ctx->jvm || !ctx->player) {
        s_last_sent_ok = false;
        return;
    }
    s_last_sent = get_entity_rotation((Jvm *)ctx->jvm, (jobject)ctx->player);
    s_last_sent_ok = true;
}

// slot 13: keep the engine's silent rotation (with movement fix) on while our look is set this tick
extern "C" void auto_aim_rotation_flag(void *event) {
    if (s_rotating == 1 && event) *(unsigned short *)((char *)event + 8) = 0x101;
}

// slot 5: onEnable / onDisable -> resetModuleState (+ RotationHandler.NkF5: drop the look)
extern "C" void auto_aim_on_toggle(void *event) {
    ToggleEv *e = (ToggleEv *)event;
    if (!e || e->desc != (void *)&auto_aim_module) return;
    J j;
    if (begin(j, e->ctx, 64)) {
        if (s_rotating && j.player) release_look(j, e->ctx);
        if (!j.player || !j.world) j.player = 0;
        reset_module_state(&j);
        end(j);
    } else {
        reset_module_state(nullptr);
    }
    s_rotating = 0;
    s_last_sent_ok = false;
}

// slot 2 (netty thread): EntityPositionTracker.onPacketReceived
extern "C" void auto_aim_on_packet_received(void *event) {
    PktEv *e = (PktEv *)event;
    if (!e || !e->jvm || !e->pkt || !e->jvm->ids || !e->jvm->env || e->time != 0 || e->result == 2) return;
    if (!s_ok) return;   // members looked up on the game thread first
    Jvm *jvm = e->jvm;
    JIds *ids = jvm->ids;
    JNIEnv *env = jvm->env;
    const JNINativeInterface_ *t = slinky_jni(env);
    if (!t) return;
    jobject p = e->pkt;
    double now = now_ticks();
    if (c_s13 && f_entity_ids && t->IsInstanceOf(env, p, c_s13)) {
        jintArray arr = (jintArray)t->GetObjectField(env, p, f_entity_ids);
        if (!arr) return;
        int n = t->GetArrayLength(env, arr);
        static int buf[4096];
        if (n > 4096) n = 4096;
        t->GetIntArrayRegion(env, arr, 0, n, buf);
        t->DeleteLocalRef(env, arr);
        if (t->ExceptionCheck(env)) {
            t->ExceptionClear(env);
            return;
        }
        lock();
        for (int i = 0; i < n; i++) {
            pos_remove(buf[i]);
            drop_queued(buf[i]);
            if (s_removed_n < REMOVED_CAP) s_removed[s_removed_n++] = buf[i];
        }
        unlock();
    } else if (ids->S14PacketEntity && t->IsInstanceOf(env, p, ids->S14PacketEntity)) {
        int id = t->GetIntField(env, p, ids->S14PacketEntity_entityId);
        signed char bx = (signed char)t->GetByteField(env, p, ids->S14PacketEntity_posX);
        signed char by = (signed char)t->GetByteField(env, p, ids->S14PacketEntity_posY);
        signed char bz = (signed char)t->GetByteField(env, p, ids->S14PacketEntity_posZ);
        lock();
        Pos *s = pos_find(id);
        bool have = s != nullptr;
        double x = 0, y = 0, z = 0;
        if (have) {
            x = s->x;
            y = s->y;
            z = s->z;
        }
        unlock();
        if (!have) {   // the entity's server position from the world
            jobject mc = get_minecraft(jvm);
            jobject world = mc ? get_world(jvm, mc) : 0;
            jobject ent = world ? t->CallObjectMethod(env, world, ids->World_getEntityByID, id) : 0;
            if (t->ExceptionCheck(env)) {
                t->ExceptionClear(env);
                ent = 0;
            }
            if (ent) {
                x = (double)t->GetIntField(env, ent, f_server_x) / 32.0;
                y = (double)t->GetIntField(env, ent, f_server_y) / 32.0;
                z = (double)t->GetIntField(env, ent, f_server_z) / 32.0;
                t->DeleteLocalRef(env, ent);
            }
            if (world) t->DeleteLocalRef(env, world);
            if (mc) t->DeleteLocalRef(env, mc);
            if (!ent) return;
        }
        x += (double)bx / 32.0;
        y += (double)by / 32.0;
        z += (double)bz / 32.0;
        lock();
        pos_put(id, x, y, z);
        upd_push(Upd{id, now, x, y, z, false, false});
        unlock();
    } else if (ids->S18PacketEntityTeleport && t->IsInstanceOf(env, p, ids->S18PacketEntityTeleport)) {
        int id = t->GetIntField(env, p, ids->S18PacketEntityTeleport_entityId);
        double x = (double)t->GetIntField(env, p, ids->S18PacketEntityTeleport_posX) / 32.0;
        double y = (double)t->GetIntField(env, p, ids->S18PacketEntityTeleport_posY) / 32.0;
        double z = (double)t->GetIntField(env, p, ids->S18PacketEntityTeleport_posZ) / 32.0;
        lock();
        pos_put(id, x, y, z);
        upd_push(Upd{id, now, x, y, z, true, false});
        unlock();
    } else if (ids->S12PacketEntityVelocity && t->IsInstanceOf(env, p, ids->S12PacketEntityVelocity)) {
        int id = t->GetIntField(env, p, ids->S12PacketEntityVelocity_entityID);
        double x = (double)t->GetIntField(env, p, ids->S12PacketEntityVelocity_motionX) / 8000.0;
        double y = (double)t->GetIntField(env, p, ids->S12PacketEntityVelocity_motionY) / 8000.0;
        double z = (double)t->GetIntField(env, p, ids->S12PacketEntityVelocity_motionZ) / 8000.0;
        lock();
        upd_push(Upd{id, now, x, y, z, false, true});
        unlock();
    }
    if (t->ExceptionCheck(env)) t->ExceptionClear(env);
}

// ------------------------------------------------------------------------------------------------------------
// Visualise (onRenderWorldLast)
// ------------------------------------------------------------------------------------------------------------
// Visualise, Slinky's Trajectories style: while bowing a target, the path of the solved aim (not the camera look),
// drawn with Trajectories' line width / hit and miss colours / GL helpers, plus its landing marker (the target box
// where the arrow meets it).
extern "C" float trajectories_line_width;
extern "C" float trajectories_hit_colour, trajectories_hit_colour_second, trajectories_hit_colour_third;
extern "C" float trajectories_miss_colour, trajectories_miss_colour_second, trajectories_miss_colour_third;
extern "C" void (**ptr_to_pGlEnable)(unsigned);
extern "C" void (**ptr_to_pGlColor3f)(float, float, float);
extern "C" void (**ptr_to_pGlPushMatrix)();
extern "C" void (**ptr_to_pGlPopMatrix)();
extern "C" void (**ptr_to_pGlTranslatef)(float, float, float);
extern "C" void (**ptr_to_pGlScalef)(float, float, float);
FN(void, gl_array_xyz_float, ());
FN(void, gl_array_color2, ());
static float s_path[3 * 80];
extern "C" void auto_aim_on_render_world(void *event) {
    RenderEv *h = (RenderEv *)event;
    if (!auto_aim_visualise.value || !h || !h->ctx || !s_target || !s_ok || !s_aim_set || !is_viable(s_aim)) return;
    J j;
    if (!begin(j, h->ctx, 32)) return;
    if (!j.player || !j.world || !using_bow(j)) {
        end(j);
        return;
    }
    JIds *ids = j.ids;
    double pt = (double)h->partial;
    double px = j.t->GetDoubleField(j.env, j.player, ids->Entity_prevPosX), py = j.t->GetDoubleField(j.env, j.player, ids->Entity_prevPosY),
           pz = j.t->GetDoubleField(j.env, j.player, ids->Entity_prevPosZ);
    px += (posx(j, j.player) - px) * pt;
    py += (posy(j, j.player) - py) * pt;
    pz += (posz(j, j.player) - pz) * pt;
    float eye = eye_height(j, j.player);
    double hw = (double)ewidth(j, s_target) * 0.5;
    float ht = eheight(j, s_target);
    end(j);
    // the arrow of the solved look (AimSolver.traceAimPath start / velocity)
    double yr = to_rad((double)s_aim.yaw), pr = to_rad((double)s_aim.pitch);
    double x = px - cos(yr) * 0.16, y = py + (double)eye - 0.10000000149, z = pz - sin(yr) * 0.16;
    double vx = -sin(yr) * cos(pr) * 3.0, vy = -sin(pr) * 3.0, vz = cos(yr) * cos(pr) * 3.0;
    bool hit = s_aim.status == ST_HIT;
    int n = 0, steps = s_aim.ticks + 2;
    for (int i = 0; i <= steps && n < 80; i++) {
        s_path[3 * n] = (float)(x - h->camx);
        s_path[3 * n + 1] = (float)(y - h->camy);
        s_path[3 * n + 2] = (float)(z - h->camz);
        n++;
        V3 a = {x, y, z}, b = {x + vx, y + vy, z + vz};
        if (s_aim.has_hit) {   // stop at the solved impact point
            double seg = dist2(a, b), to = dist2(a, s_aim.hit);
            if (to <= seg && n < 80) {
                s_path[3 * n] = (float)(s_aim.hit.x - h->camx);
                s_path[3 * n + 1] = (float)(s_aim.hit.y - h->camy);
                s_path[3 * n + 2] = (float)(s_aim.hit.z - h->camz);
                n++;
                break;
            }
        }
        x = b.x; y = b.y; z = b.z;
        vx *= 0.99;
        vy = vy * 0.99 - 0.05;
        vz *= 0.99;
    }
    (*ptr_to_pGlEnable)(0xbe2);
    (*ptr_to_pGlLineWidth)(trajectories_line_width);
    if (hit) (*ptr_to_pGlColor3f)(trajectories_hit_colour, trajectories_hit_colour_second, trajectories_hit_colour_third);
    else (*ptr_to_pGlColor3f)(trajectories_miss_colour, trajectories_miss_colour_second, trajectories_miss_colour_third);
    (*ptr_to_pGlEnableClientState)(0x8074);
    (*ptr_to_pGlVertexPointer)(3, 0x1406, 0, s_path);
    (*ptr_to_pGlDrawArrays)(3, 0, n);   // GL_LINE_STRIP, as Trajectories
    if (hit && s_aim.has_pred) {        // Trajectories' hit box: unit cube scaled to the half extents, at the predicted target
        const TP &p = s_aim.pred;
        (*ptr_to_pGlPushMatrix)();
        (*ptr_to_pGlTranslatef)((float)(p.x - h->camx), (float)(p.y + ht * 0.5 - h->camy), (float)(p.z - h->camz));
        (*ptr_to_pGlScalef)((float)hw, ht * 0.5f, (float)hw);
        gl_array_xyz_float();
        gl_array_color2();
        (*ptr_to_pGlPopMatrix)();
    }
    disable_vertex_array_state();
}
