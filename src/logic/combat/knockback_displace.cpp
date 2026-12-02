// Knockback Displace - 1:1 port of OpenB4's Displace.
// Source: OpenB4 xyz/daikirai/module/combat/DisplaceModule.java, with util/WorldUtils.dropSide (Void), util/KeyUtils.click
// (the attack press), util/RotationManager (the turn is a server-side rotation request, movement fix on: OpenB4's
// "Movement fix" setting defaults to on) and SettingsModule "Hittable hurt time" (3, OpenB4's default).
//
// OpenB4's events and where they run here (one game tick):
//   MouseEvent (button 0 down)   head of clickMouse -> slot 14 phase 1, priority 1000 (cancel = setCanceled). Every
//                                attack decision lands here (manual presses, Auto Clicker); our own press does not
//                                re-trigger (OpenB4's KeyUtils.click fires no MouseEvent)
//   getRotations (onUpdate HEAD) the turn: camera yaw + offset(), camera pitch. Applied right at the cancelled click
//                                (slot 14): nothing between clickMouse and the player update reads the look, so this
//                                tick's movement packet carries it exactly as OpenB4's request does
//   KeyUtils.click               slot 18 (late tick, after the movement packet): the press is handled by the next
//                                runTick's clickMouse, before the packet that turns the look back
//   onPostMotion / next request  slot 13 (end of the tick): no rotation next tick (getRotations returns null)
//   RenderWorldLastEvent         slot 6: "Render arrow" - Slinky's Pointers dart on the ground at the target, along
//                                the predicted flight (OpenB4's floating 3D arrow was replaced)
//   EntityJoinWorldEvent         slot 20: onDisable
// Not ported: the KillAura activation (Slinky has no Kill Aura), Aim Assist's silent target as the click target
// (Slinky's Aim Assist publishes none), Hide rotations (OpenB4 PacketQueue blink, off by default).
#include "slinky/newmod.h"

// ---- settings (src/modules/combat/knockback_displace.cpp) ----
extern "C" EnumSetting b4d_mode;                // "Mode" Left / Right / Random / Void
extern "C" EnumSetting b4d_angle_mode;          // Slinky: "Angle mode" Auto / Manual
extern "C" NumSetting b4d_angle;                // "Angle" 10..180 step 5, 100
extern "C" NumSetting b4d_cooldown;             // "Cooldown" 0..1000 ms step 10, 500
extern "C" BoolSetting b4d_only_knockback_items;
extern "C" BoolSetting b4d_override_attacks;
extern "C" BoolSetting b4d_players_only;
extern "C" BoolSetting b4d_render_arrow;       // Slinky: the Pointers dart at the target along its flight (OpenB4's floating arrow is gone)
extern "C" BoolSetting b4d_manual;
extern "C" BoolSetting b4d_auto_clicker;
extern "C" ModDesc knockback_displace_module_descriptor;
extern "C" char auto_clicker_module_descriptor[];   // enabled flag at +0x14

// ---- engine types / helpers ----
struct KRot { float yaw, pitch; };
struct KVec3 { double x, y, z; };
struct KdToggleEv { char padding_00[8]; Ctx *ctx; void *desc; unsigned char on; };
struct KdAttackEv { char padding_00[8]; Ctx *ctx; unsigned char phase; unsigned char cancel; };   // phase 1 = clickMouse
struct KdRotEv { int type; int padding_04; unsigned char on, move_fix, use_target, e; KRot rot; };  // event 0xd
struct KdRenderEv { long long type; KVec3 cam; Ctx *ctx; float partial; };

FN(bool, update_rotation_priority_peak, (unsigned v));
FN(void, apply_silent_rotation, (KRot rotation));
FN(KRot, get_silent_rotation_offset, ());
FN(void, apply_player_rotation, (Ctx *ctx, bool on, unsigned char moveFix, unsigned char useTarget, KRot target));
FN(void, set_entity_rotation, (Jvm *jvm, jobject object, KRot rotation));
FN(void, set_entity_prev_rotation, (Jvm *jvm, jobject object, KRot rotation));
FN(KRot, slinky_view_rotation, (Jvm *jvm, jobject player));
FN(double, time_now, ());
FN(jint, java_get_entity_entity_id, (Jvm *jvm, void *entity));
FN(KVec3, java_get_entity_pos_x, (Jvm *jvm, jobject entity));
FN(jobject, java_call_world_get_entity_by_id, (Jvm *jvm, void *world, int value));
FN(jobject, get_game_settings, (Jvm *jvm, void *minecraft));
FN(jobject, java_get_game_settings_attack_key, (Jvm *jvm, jobject game_settings));
FN(bool, is_key_down, (Jvm *jvm, void *key_binding));
FN(void, java_increment_key_binding_press_time, (Jvm *jvm, jobject key_binding));
FN(jobject, java_get_entity_player_inventory, (Jvm *jvm, void *entity_player));
FN(jint, java_get_inventory_player_current_item, (Jvm *jvm, void *inventory_player));
FN(jobject, java_call_iinventory_get_stack_in_slot, (Jvm *jvm, void *i_inventory, int value));
FN(jobject, java_call_item_stack_get_enchantment_tag_list, (Jvm *jvm, void *item_stack));
FN(jint, java_call_nbttag_list_tag_count, (Jvm *jvm, void *nbt_tag_list));
FN(jobject, java_call_nbttag_list_get_compound_tag_at, (Jvm *jvm, void *nbt_tag_list, int value));
FN(jshort, java_jni_call_short_method_nbttag_compound_get_short, (Jvm *jvm, void *nbt_tag_compound, void *value));
FN(jobject, java_new_vec3_init, (Jvm *jvm, KVec3 v));
FN(jobject, java_get_moving_object_position_hit_vec, (Jvm *jvm, void *moving_object_position));
FN(KVec3, java_get_vec3_x_coord, (Jvm *jvm, jobject vec3));
FN(jobject, java_world_ray_trace_blocks, (Jvm *jvm, jobject object, void *other_object, void *b, bool c, bool d, bool e));
FN(jobject, java_get_minecraft_object_mouse_over, (Jvm *jvm, void *minecraft));
FN(jint, java_get_moving_object_position_type_ordinal, (Jvm *jvm, jobject moving_object_position));
FN(jobject, java_get_moving_object_position_entity_hit, (Jvm *jvm, void *moving_object_position));
FN(void *, java_jni_is_instance_of_entity_living_base, (Jvm *jvm, void *ent));
FN(void *, java_jni_is_instance_of_entity_player, (void *jvm, void *candidate));
FN(int, java_get_entity_living_base_hurt_time, (void *jvm, void *entity_living_base));
FN(bool, java_call_entity_is_sprinting, (Jvm *jvm, void *entity));
FN(jobject, get_local_player, (Jvm *jvm, void *minecraft));
extern "C" bool world_event_is_new_world(void *event, void **weak_slot);
extern "C" void log_fmt(void *self, int len, const char *fmt, ...);
extern "C" void (**ptr_to_pGlPushMatrix)();
extern "C" void (**ptr_to_pGlPopMatrix)();
extern "C" void (**ptr_to_pGlTranslatef)(float, float, float);
extern "C" void (**ptr_to_pGlRotatef)(float, float, float, float);
extern "C" void (**ptr_to_pGlLineWidth)(float);
extern "C" void (**ptr_to_pGlColor4f)(float, float, float, float);
extern "C" void (**ptr_to_pGlEnable)(unsigned);
extern "C" void (**ptr_to_pGlDisable)(unsigned);
extern "C" void (**ptr_to_pGlVertexPointer)(int, unsigned, int, const void *);
extern "C" void (**ptr_to_pGlEnableClientState)(unsigned);
extern "C" void (**ptr_to_pGlDisableClientState)(unsigned);
extern "C" void (**ptr_to_pGlDrawArrays)(int, int, int);
extern "C" void (**ptr_to_pGlScalef)(float, float, float);
extern "C" void (**ptr_to_pGlDrawElements)(int, int, int, const void *);
extern "C" float gui_accent_color_setting_field_0x8, gui_accent_color_setting_field_0xc, gui_accent_color_setting_field_0x10;
extern "C" bool aero_hud_on();
extern "C" void aero_world_pointer_a(float r, float g, float b, float alpha);
FN(void, gl_array_xy_float2, ());
FN(void, gl_array_color5, ());
FN(void, gl_array_color6, ());
FN(void, disable_vertex_array_state, ());
extern "C" {
double sin(double);
double cos(double);
double atan2(double, double);
double sqrt(double);
double floor(double);
}

// ---- constants ----
static const double KD_PI = 3.141592653589793;
static const unsigned KD_PRIORITY = 200;      // rotation priority: above Aim Assist 100, below Bridge Assist / Clutch
static const int HITTABLE_HURT_TIME = 3;      // OpenB4 SettingsModule "Hittable hurt time" default

// ---- OpenB4's fields ----
static bool rotate;                 // a displace is requested for this tick's rotation
static double last_at;              // lastAt (seconds; 0 = never)
static int last_side = -1, side = -1;
static int last_target_id;          // lastTarget (entity id)
static bool last_target_set;
// Show direction: the target's feet and the yaw the hit went out with (its extra knockback goes along it)
static double dart_at;              // seconds; 0 = none
static double dart_x, dart_y, dart_z;
static float dart_yaw;              // the yaw the target flies along (base + turned knockback together)
static int hit_level;               // can_displace: sprint (1) + the held item's Knockback level, for the auto angle
static float flight_yaw;            // offset(): the predicted flight direction of this hit
static bool dart_void;
// ---- port state ----
static bool rotating;               // the turned look is on the player this tick (released in slot 13)
static bool press_queued;           // KeyUtils.click is due after this tick's movement packet
static bool own_press;              // the next clickMouse is our press: let it through untouched
static unsigned long long rng_state;
static void *world_weak;

static inline Jvm *JV(Ctx *ctx) { return (Jvm *)ctx->jvm; }
static inline bool in_world(Ctx *ctx) {   // Chat.inWorld
    return ctx && ctx->jvm && JV(ctx)->env && JV(ctx)->ids && ctx->minecraft && ctx->world && ctx->player;
}
static void clear_exc(Ctx *ctx) {
    JNIEnv *env = JV(ctx)->env;
    if (slinky_jni(env)->ExceptionCheck(env)) slinky_jni(env)->ExceptionClear(env);
}
static double random_unit() {
    if (!rng_state) rng_state = __builtin_ia32_rdtsc() | 1;
    rng_state ^= rng_state >> 12;
    rng_state ^= rng_state << 25;
    rng_state ^= rng_state >> 27;
    return (double)((rng_state * 2685821657736338717ull) >> 11) * (1.0 / 9007199254740992.0);
}
static float random_float(float lo, float hi) { return lo + (hi - lo) * (float)random_unit(); }   // MathUtils.randomFloat
static bool random_bool() { return random_unit() < 0.5; }
static inline double now_ms() { return time_now() * 1000.0; }   // System.currentTimeMillis

static void on_disable() {
    dart_at = 0.0;
    rotate = false;
    last_side = -1;
    side = -1;
    press_queued = false;
    own_press = false;
}

// ---- EnchantmentHelper.getKnockbackModifier(thePlayer): the held item's Knockback level (enchantment 19) ----
static jobject str_id, str_lvl;   // global refs "id" / "lvl" (NBT keys)
static int knockback_modifier(Ctx *ctx) {
    Jvm *jvm = JV(ctx);
    JNIEnv *env = jvm->env;
    auto t = slinky_jni(env);
    if (!str_id) {
        jobject s = t->NewStringUTF(env, "id");
        if (s) { str_id = t->NewGlobalRef(env, s); t->DeleteLocalRef(env, s); }
    }
    if (!str_lvl) {
        jobject s = t->NewStringUTF(env, "lvl");
        if (s) { str_lvl = t->NewGlobalRef(env, s); t->DeleteLocalRef(env, s); }
    }
    if (t->ExceptionCheck(env)) t->ExceptionClear(env);
    if (t->PushLocalFrame(env, 32) != 0) { if (t->ExceptionCheck(env)) t->ExceptionClear(env); return 0; }
    int level = 0;
    jobject inv = java_get_entity_player_inventory(jvm, ctx->player);
    int slot = inv ? java_get_inventory_player_current_item(jvm, inv) : -1;
    jobject stack = slot >= 0 && slot <= 8 ? java_call_iinventory_get_stack_in_slot(jvm, inv, slot) : 0;
    if (stack) {
        jobject list = java_call_item_stack_get_enchantment_tag_list(jvm, stack);
        if (list && str_id && str_lvl) {
            int n = java_call_nbttag_list_tag_count(jvm, list);
            for (int i = 0; i < n && i < 64; i++) {
                jobject tag = java_call_nbttag_list_get_compound_tag_at(jvm, list, i);
                if (!tag) continue;
                if (java_jni_call_short_method_nbttag_compound_get_short(jvm, tag, str_id) == 19) {
                    int lvl = java_jni_call_short_method_nbttag_compound_get_short(jvm, tag, str_lvl);
                    if (lvl > level) level = lvl;
                }
                t->DeleteLocalRef(env, tag);
            }
        }
    }
    if (t->ExceptionCheck(env)) { t->ExceptionClear(env); level = 0; }
    t->PopLocalFrame(env, 0);
    return level;
}

// ---- World.rayTraceBlocks(Vec3, Vec3, true): two Vec3 reused for a scan ----
static struct { Ctx *ctx; jobject from, to; bool open, failed; } tr;
static bool tr_begin(Ctx *ctx) {
    if (tr.open) return false;
    Jvm *jvm = JV(ctx);
    JNIEnv *env = jvm->env;
    auto t = slinky_jni(env);
    if (t->PushLocalFrame(env, 16) != 0) { if (t->ExceptionCheck(env)) t->ExceptionClear(env); return false; }
    tr.open = true;
    tr.ctx = ctx;
    tr.failed = false;
    tr.from = java_new_vec3_init(jvm, KVec3{0.0, 0.0, 0.0});
    tr.to = java_new_vec3_init(jvm, KVec3{0.0, 0.0, 0.0});
    if (t->ExceptionCheck(env)) t->ExceptionClear(env);
    if (!tr.from || !tr.to || !jvm->ids->Vec3_xCoord) tr.failed = true;
    return true;
}
static bool tr_end() {   // true when every trace of the scan worked
    if (!tr.open) return false;
    JNIEnv *env = JV(tr.ctx)->env;
    auto t = slinky_jni(env);
    if (t->ExceptionCheck(env)) { t->ExceptionClear(env); tr.failed = true; }
    t->PopLocalFrame(env, 0);
    tr.open = false;
    tr.from = tr.to = 0;
    return !tr.failed;
}
// true = the trace hit a block (rayTraceBlocks(...) != null); stopOnLiquid = true; `hit` = its hit vector
static bool ray(double ax, double ay, double az, double bx, double by, double bz, KVec3 *hit = 0) {
    if (!tr.open || tr.failed) return false;
    Jvm *jvm = JV(tr.ctx);
    JNIEnv *env = jvm->env;
    auto t = slinky_jni(env);
    JIds *ids = jvm->ids;
    t->SetDoubleField(env, tr.from, ids->Vec3_xCoord, ax);
    t->SetDoubleField(env, tr.from, ids->Vec3_yCoord, ay);
    t->SetDoubleField(env, tr.from, ids->Vec3_zCoord, az);
    t->SetDoubleField(env, tr.to, ids->Vec3_xCoord, bx);
    t->SetDoubleField(env, tr.to, ids->Vec3_yCoord, by);
    t->SetDoubleField(env, tr.to, ids->Vec3_zCoord, bz);
    jobject r = java_world_ray_trace_blocks(jvm, (jobject)tr.ctx->world, tr.from, tr.to, true, false, false);
    if (t->ExceptionCheck(env)) {
        t->ExceptionClear(env);
        tr.failed = true;
        if (r) t->DeleteLocalRef(env, r);
        return false;
    }
    if (!r) return false;
    if (hit) {
        jobject hv = java_get_moving_object_position_hit_vec(jvm, r);
        *hit = hv ? java_get_vec3_x_coord(jvm, hv) : KVec3{bx, by, bz};
        if (hv) t->DeleteLocalRef(env, hv);
        if (t->ExceptionCheck(env)) { t->ExceptionClear(env); tr.failed = true; }
    }
    t->DeleteLocalRef(env, r);
    return true;
}

// How far the target can fly from (x, y, z) along (ux, uz) before its body hits a block: rays at the feet step
// (+0.6, a 1-high block stops it), the waist and the eyes, each along the middle and both sides of the 0.6-wide
// hitbox (0.28 out, so a target pressed against a wall does not start a ray inside it). Void past a wall, a pillar
// or a fence the side of the body runs into is not reachable with this hit.
static double clear_distance(double x, double y, double z, double ux, double uz, double reach) {
    static const double heights[3] = {0.6, 1.25, 1.62};
    static const double sides[3] = {0.0, 0.28, -0.28};
    double best = reach;
    for (int h = 0; h < 3; ++h)
        for (int k = 0; k < 3; ++k) {
            const double ox = x - uz * sides[k], oz = z + ux * sides[k], oy = y + heights[h];
            KVec3 hit;
            if (ray(ox, oy, oz, ox + ux * reach, oy, oz + uz * reach, &hit)) {
                const double d = sqrt((hit.x - ox) * (hit.x - ox) + (hit.z - oz) * (hit.z - oz));
                if (d < best) best = d;
            }
        }
    return best;
}

// ---- WorldUtils.dropSide: 0 = the minus side, 1 = the plus side (across the line player -> target), -1 = none ----
static int drop_side(Ctx *ctx, jobject entity, int previous) {
    Jvm *jvm = JV(ctx);
    KVec3 e = java_get_entity_pos_x(jvm, entity);
    KVec3 p = java_get_entity_pos_x(jvm, (jobject)ctx->player);
    double dx = e.x - p.x;
    double dz = e.z - p.z;
    double len = sqrt(dx * dx + dz * dz);
    if (len < 0.001) return -1;
    dz /= len;
    dx /= len;
    double px = -dz;
    double pz = dx;
    double y = e.y;
    int minus_side = 0, plus_side = 0, behind = 0;
    static const int dists[6] = {1, 2, 3, 4, 6, 8};
    if (!tr_begin(ctx)) return -1;
    // only void the target can reach counts: a drop sample past the first block in the way on that side does not
    // (it used to, and the hit was sent into a wall or a pillar with the void behind it)
    const double clear_behind = clear_distance(e.x, y, e.z, dx, dz, 8.5);
    const double clear_minus = clear_distance(e.x, y, e.z, -px, -pz, 8.5);
    const double clear_plus = clear_distance(e.x, y, e.z, px, pz, 8.5);
    for (int k = 0; k < 6; k++) {
        int n4 = dists[k];
        int weight = n4 < 6 ? 2 : 1;
        const double reach_n = (double)n4 - 0.5;   // the sample row starts half a block before its distance
        double bx = e.x + dx * (double)n4;
        double bz = e.z + dz * (double)n4;
        for (int i = -1; i <= 1; ++i) {
            double x = bx + px * (double)i;
            double z = bz + pz * (double)i;
            if (clear_behind < reach_n || ray(x, y, z, x, y - 6.0, z)) continue;
            behind += weight;
        }
        double mx = e.x - px * (double)n4;
        double mz = e.z - pz * (double)n4;
        for (int i = -1; i <= 1; ++i) {
            double x = mx + dx * (double)i;
            double z = mz + dz * (double)i;
            if (clear_minus < reach_n || ray(x, y, z, x, y - 6.0, z)) continue;
            minus_side += weight;
        }
        double qx = e.x + px * (double)n4;
        double qz = e.z + pz * (double)n4;
        for (int i = -1; i <= 1; ++i) {
            double x = qx + dx * (double)i;
            double z = qz + dz * (double)i;
            if (clear_plus < reach_n || ray(x, y, z, x, y - 6.0, z)) continue;
            plus_side += weight;
        }
    }
    if (!tr_end()) return -1;   // a trace failed: no void side known
    if (minus_side == 0 && plus_side == 0) return -1;
    if (behind >= minus_side && behind >= plus_side) return -1;
    if (minus_side == plus_side && previous != -1) return previous;
    return minus_side > plus_side ? 0 : 1;
}

// ---- canDisplace ----
static bool can_displace(Ctx *ctx, jobject entity, bool check_hurt_time, bool check_cooldown) {
    Jvm *jvm = JV(ctx);
    if (!entity || !java_jni_is_instance_of_entity_living_base(jvm, entity)) return false;
    if (check_hurt_time && java_get_entity_living_base_hurt_time(jvm, entity) > HITTABLE_HURT_TIME) return false;
    if (b4d_players_only.value && !java_jni_is_instance_of_entity_player(jvm, entity)) return false;
    int n = knockback_modifier(ctx);
    bool sprinting = java_call_entity_is_sprinting(jvm, ctx->player);
    if (!sprinting && n == 0) return false;
    hit_level = (sprinting ? 1 : 0) + n;
    if (b4d_only_knockback_items.value && n == 0) return false;
    if (check_cooldown) {
        double d = now_ms() - last_at * 1000.0;
        if (d < 0) d = -d;
        if (d < (double)b4d_cooldown.value - 20.0) return false;   // OpenB4: cooldown - 20 ms
    }
    if (b4d_mode.value == 3 && (side = (last_side = drop_side(ctx, entity, last_side))) == -1) return false;
    last_target_id = java_get_entity_entity_id(jvm, entity);
    last_target_set = true;
    clear_exc(ctx);
    return true;
}

// ---- the knockback of a 1.8 hit (EntityLivingBase.knockBack + EntityPlayer.attackTargetEntityWithCurrentItem) ----
// Base: 0.4 horizontally, straight away from the attacker's position (the look does not matter). Extra: 0.5 per level
// (sprint + Knockback enchantment) along the attacker's yaw, the part Displace turns. Turning the extra part by t
// from the away direction gives the push (B + E cos t, E sin t) in (away, side) terms.
static const double KB_BASE = 0.4, KB_EXTRA = 0.5;
static double wrap180(double a) {
    while (a > 180.0) a -= 360.0;
    while (a < -180.0) a += 360.0;
    return a;
}
// Auto: the turn for this hit, in degrees (unsigned)
//   Left / Right / Random: 90 - the most sideways push there is.
//   Void: the whole push straight across the line to the drop side (the side the scan found; it only picks a side
//   when straight away has less drop): with the extra part stronger than the base, t = acos(-B / E) cancels the push
//   away (sprint only 143, Knockback I 114, Knockback II 105); a weaker extra part cannot cancel it, so t =
//   acos(-E / B) bends the push as far sideways as it goes.
static double auto_angle() {
    if (b4d_mode.value != 3) return 90.0;
    double e = KB_EXTRA * (double)(hit_level > 0 ? hit_level : 1);
    double c = e > KB_BASE ? -KB_BASE / e : -e / KB_BASE;
    if (c < -1.0) c = -1.0;
    if (c > 1.0) c = 1.0;
    // acos without the CRT: atan2(sqrt(1 - c^2), c)
    return atan2(sqrt(1.0 - c * c), c) * 180.0 / KD_PI;
}
// the yaw from you to the target (MC yaw: direction (-sin, cos)); false without a target
static bool target_yaw(Ctx *ctx, double *yaw) {
    if (!last_target_set) return false;
    Jvm *jvm = JV(ctx);
    jobject e = java_call_world_get_entity_by_id(jvm, ctx->world, last_target_id);
    clear_exc(ctx);
    if (!e) return false;
    KVec3 t = java_get_entity_pos_x(jvm, e);
    slinky_jni(jvm->env)->DeleteLocalRef(jvm->env, e);
    KVec3 p = java_get_entity_pos_x(jvm, (jobject)ctx->player);
    clear_exc(ctx);
    double dx = t.x - p.x, dz = t.z - p.z;
    if (dx * dx + dz * dz < 1.0e-6) return false;
    *yaw = atan2(-dx, dz) * 180.0 / KD_PI;
    return true;
}

// ---- offset ----
// The side is OpenB4's (Void's scan side, else Left negative / Right positive / Random a coin flip). Manual turns by
// Angle from the camera, as OpenB4. Auto turns by auto_angle() from the line to the target (the base push follows
// that line, not the camera). Both add OpenB4's random +-5.
static float offset(Ctx *ctx) {
    float sign = 1.0f;
    if (side != -1) {
        if (side == 0) sign = -1.0f;
        side = -1;
    } else if (b4d_mode.value == 0 || (b4d_mode.value == 2 && random_bool())) {
        sign = -1.0f;
    }
    Jvm *jvm = JV(ctx);
    KRot cam = slinky_view_rotation(jvm, (jobject)ctx->player);
    double ty;
    bool have_target = target_yaw(ctx, &ty);
    if (!have_target) ty = cam.yaw;
    float f;
    if (b4d_angle_mode.value == 0) f = (float)wrap180(ty + sign * auto_angle() - cam.yaw);
    else f = sign * b4d_angle.value;
    f += random_float(-5.0f, 5.0f);
    // the flight this gives: base along the line to the target, extra along the turned yaw
    double turn = wrap180(cam.yaw + f - ty) * KD_PI / 180.0;
    double e = KB_EXTRA * (double)(hit_level > 0 ? hit_level : 1);
    double away = KB_BASE + e * cos(turn), across = e * sin(turn);
    flight_yaw = (float)(ty + atan2(across, away) * 180.0 / KD_PI);
    return f;
}

// ---- getRotations: camera yaw + offset(), camera pitch, as a server-side rotation (movement fix on) ----
static bool apply_turn(Ctx *ctx) {
    if (!update_rotation_priority_peak(KD_PRIORITY)) return false;   // a higher-priority rotation owns this tick
    Jvm *jvm = JV(ctx);
    KRot cam = slinky_view_rotation(jvm, (jobject)ctx->player);
    KRot r = {cam.yaw + offset(ctx), cam.pitch};
    apply_player_rotation(ctx, true, 1, 0, cam);
    KRot off = get_silent_rotation_offset();
    if (off.yaw != 0.0f || off.pitch != 0.0f) apply_silent_rotation(KRot{-off.yaw, -off.pitch});
    set_entity_rotation(jvm, (jobject)ctx->player, r);
    set_entity_prev_rotation(jvm, (jobject)ctx->player, r);
    clear_exc(ctx);
    rotating = true;
    if (b4d_render_arrow.value && last_target_set) {   // Show direction: where this hit sends the target
        jobject t = java_call_world_get_entity_by_id(jvm, ctx->world, last_target_id);
        clear_exc(ctx);
        if (t) {
            KVec3 pos = java_get_entity_pos_x(jvm, t);
            slinky_jni(jvm->env)->DeleteLocalRef(jvm->env, t);
            dart_x = pos.x; dart_y = pos.y; dart_z = pos.z;
            dart_yaw = flight_yaw;   // where the target goes (base + turned knockback), not just the turned look
            dart_void = b4d_mode.value == 3;   // Void only turns when the scan found a drop on that side
            dart_at = time_now();
        }
    }
    return true;
}

// trigger(0): rotate = true; lastAt = now. The rotation request is answered here (see the header).
static void trigger(Ctx *ctx) {
    rotate = true;
    last_at = time_now();
    if (apply_turn(ctx)) press_queued = true;   // getRotations: KeyUtils.click with the turn
    rotate = false;                             // onPostMotion / the request consumed it
}

static bool auto_clicker_clicking(Ctx *ctx) {   // AutoClickerModule.clicking(): it is pressing for the held button
    if (auto_clicker_module_descriptor[0x14] != 1) return false;
    jobject gs = get_game_settings(JV(ctx), ctx->minecraft);
    jobject attack = gs ? java_get_game_settings_attack_key(JV(ctx), gs) : 0;
    return attack && is_key_down(JV(ctx), attack);
}

// slot 14 (head of clickMouse; priority 1000): onMouse(button 0 down)
extern "C" void knockback_displace_on_attack(void *event) {
    KdAttackEv *e = (KdAttackEv *)event;
    if (!e || e->phase != 1) return;
    if (own_press) { own_press = false; return; }   // KeyUtils.click: no MouseEvent in OpenB4
    if (e->cancel) return;                          // another module took this click
    Ctx *ctx = e->ctx;
    if (!in_world(ctx) || !ctx->in_game) return;
    if (!b4d_auto_clicker.value && auto_clicker_clicking(ctx)) return;
    if (!b4d_manual.value) return;
    Jvm *jvm = JV(ctx);
    JNIEnv *env = jvm->env;
    auto t = slinky_jni(env);
    if (t->PushLocalFrame(env, 32) != 0) { if (t->ExceptionCheck(env)) t->ExceptionClear(env); return; }
    jobject entity = 0;
    jobject mop = java_get_minecraft_object_mouse_over(jvm, ctx->minecraft);
    if (mop && java_get_moving_object_position_type_ordinal(jvm, mop) == 2) entity = java_get_moving_object_position_entity_hit(jvm, mop);
    clear_exc(ctx);
    if (entity) {
        if (can_displace(ctx, entity, true, true)) {
            e->cancel = 1;
            trigger(ctx);
        } else if (b4d_override_attacks.value && can_displace(ctx, entity, false, false)) {
            e->cancel = 1;
        }
    }
    clear_exc(ctx);
    t->PopLocalFrame(env, 0);
}

// slot 18: after this tick's movement packet (it carried the turn): KeyUtils.click(keyBindAttack)
extern "C" void knockback_displace_on_late_tick(void *event) {
    Ctx *ctx = event ? ((Hook *)event)->ctx : nullptr;
    if (!press_queued) { own_press = false; return; }   // an unused press of ours is gone by now
    press_queued = false;
    if (!in_world(ctx)) return;
    jobject gs = get_game_settings(JV(ctx), ctx->minecraft);
    jobject attack = gs ? java_get_game_settings_attack_key(JV(ctx), gs) : 0;
    if (attack) {
        java_increment_key_binding_press_time(JV(ctx), attack);
        own_press = true;
    }
    clear_exc(ctx);
}

// slot 13 (end of the tick, priority -1000 = last): the next request returns null, the camera's look goes out again
extern "C" void knockback_displace_on_rotation_update(void *event) {
    KdRotEv *e = (KdRotEv *)event;
    if (!e || !rotating) return;
    rotating = false;
    e->on = 0;
    e->move_fix = 0;
    e->use_target = 0;
}

// called from slinky_pre_tick_mouse_over (src/logic/block/clutch_assist.cpp) before getMouseOver: a turn that slot 13
// did not release (the tick ended early) gives the camera's look back here
extern "C" void knockback_displace_pre_tick(Jvm *jvm, void *minecraft) {
    if (knockback_displace_module_descriptor.enabled != 1 || !rotating) return;
    if (!jvm || !jvm->ids || !jvm->env || !minecraft) return;
    rotating = false;
    JNIEnv *env = jvm->env;
    auto t = slinky_jni(env);
    if (!t || t->PushLocalFrame(env, 16) < 0) { if (t && t->ExceptionCheck(env)) t->ExceptionClear(env); return; }
    Ctx ctx = {};
    ctx.jvm = jvm;
    ctx.minecraft = minecraft;
    ctx.player = get_local_player(jvm, minecraft);
    if (ctx.player) {
        KRot cam = slinky_view_rotation(jvm, (jobject)ctx.player);
        apply_player_rotation(&ctx, true, 0, 0, cam);
        apply_player_rotation(&ctx, false, 0, 0, cam);
    }
    if (t->ExceptionCheck(env)) t->ExceptionClear(env);
    t->PopLocalFrame(env, 0);
}

// slot 5: onDisable (and a clean start on enable)
extern "C" void knockback_displace_on_toggle(void *event) {
    KdToggleEv *e = (KdToggleEv *)event;
    if (!e || e->desc != (void *)&knockback_displace_module_descriptor) return;
    on_disable();
}

// slot 20: onJoin (the local player joined a new world) -> onDisable
extern "C" void knockback_displace_on_world_change(void *event) {
    if (world_event_is_new_world(event, &world_weak)) on_disable();
}

// ---- onRenderWorld: the arrow (engine state: blending, line smoothing, no texture, no depth test; modelview at the
// camera) ----
template <class T> static inline bool gl_ok(T **cell) { return cell && *cell; }
// Show direction: the Pointers module's dart (the calls pointers_render makes; Void Displace draws it the same way),
// flat on the ground just ahead of the target's feet, tip along the knockback; 1.5 s, the last 0.5 s fading
static void draw_dart(KdRenderEv *ev) {
    if (!b4d_render_arrow.value || dart_at == 0.0) return;
    if (!gl_ok(ptr_to_pGlScalef) || !gl_ok(ptr_to_pGlDrawElements) || !gl_ok(ptr_to_pGlEnableClientState) ||
        !gl_ok(ptr_to_pGlDisableClientState) || !gl_ok(ptr_to_pGlVertexPointer))
        return;
    double age = time_now() - dart_at;
    if (age < 0.0 || age >= 1.5) return;
    float alpha = age > 1.0 ? (float)((1.5 - age) / 0.5) : 1.0f;
    float r = gui_accent_color_setting_field_0x8, g = gui_accent_color_setting_field_0xc, b = gui_accent_color_setting_field_0x10;
    if (dart_void) { r = 0.94f; g = 0.30f; b = 0.30f; }   // toward the void: red
    double rad = dart_yaw * KD_PI / 180.0;
    double cx = dart_x - sin(rad) * 0.75, cz = dart_z + cos(rad) * 0.75;
    (*ptr_to_pGlPushMatrix)();
    (*ptr_to_pGlTranslatef)((float)(cx - ev->cam.x), (float)(dart_y + 0.05 - ev->cam.y), (float)(cz - ev->cam.z));
    // the dart's tip is at -y: lay it on the ground (-y -> -z), then turn -z to the yaw's direction (-sin, cos)
    (*ptr_to_pGlRotatef)(180.0f - dart_yaw, 0.0f, 1.0f, 0.0f);
    (*ptr_to_pGlRotatef)(90.0f, 1.0f, 0.0f, 0.0f);
    (*ptr_to_pGlScalef)(0.4f, 0.4f, 0.4f);
    (*ptr_to_pGlDisable)(0xb44);   // GL_CULL_FACE: seen from above or below
    (*ptr_to_pGlLineWidth)(2.0f);
    if (aero_hud_on()) {
        aero_world_pointer_a(r, g, b, alpha);   // Frutiger Aero: the same gel arrow as Pointers
    } else {
        gl_array_xy_float2();
        (*ptr_to_pGlColor4f)(r, g, b, 0.9f * alpha);
        gl_array_color5();
        (*ptr_to_pGlColor4f)(0.0f, 0.0f, 0.0f, alpha);
        gl_array_color6();
        disable_vertex_array_state();
    }
    (*ptr_to_pGlLineWidth)(1.0f);
    (*ptr_to_pGlEnable)(0xb44);
    (*ptr_to_pGlPopMatrix)();
}

extern "C" void knockback_displace_on_render_world(void *event) {
    KdRenderEv *ev = (KdRenderEv *)event;
    if (!ev || !ev->ctx || !ev->ctx->in_game) return;
    if (gl_ok(ptr_to_pGlPushMatrix) && gl_ok(ptr_to_pGlPopMatrix) && gl_ok(ptr_to_pGlTranslatef) && gl_ok(ptr_to_pGlRotatef) &&
        gl_ok(ptr_to_pGlLineWidth) && gl_ok(ptr_to_pGlColor4f) && gl_ok(ptr_to_pGlEnable) && gl_ok(ptr_to_pGlDisable))
        draw_dart(ev);
}

// getInfo: the mode's name
extern "C" void knockback_displace_status(void *self) {
    static const char *const names[] = {"Left", "Right", "Random", "Void"};
    int m = b4d_mode.value;
    log_fmt(self, 0x20, "%s", names[m >= 0 && m < 4 ? m : 0]);
}
