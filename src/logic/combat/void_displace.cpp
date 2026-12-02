// Void Displace - Stitch's Knockback Displace, Direction "Void" (stitch/src/base/moduleManager/modules/combat/
// knockRedirect.cpp + knockDisplaceMachine.h + knockVoidSim.h, ported from OpenJade KBDisplace).
//
// The trick: the extra knockback of a 1.8 hit (sprint, Knockback enchantment) goes along the ATTACKER's
// server-side yaw. So the server-side look is turned toward the void around the target for one tick, the attack
// goes out right after that turned movement packet, and the next movement packet restores the look.
//
// Timing in Slinky's tick (the same turn / restore / delayed click as Slinky's own Knockback Displace):
//   EV_ATTACK (clickMouse)      Normal: the click on a player is cancelled and the silent turn is applied at
//                               once, so this tick's movement packet carries it
//   EV_PLACE_TICK               Blatant: every other tick turns while attacking (first event of the entity update,
//                               before the movement packet)
//   EV_MOVEMENT_INPUT           the movement fix's strafe + forward 1 on the turn tick (keeps the sprint without a
//                               Knockback item), the displace side's strafe on the tick after it (Blatant)
//   EV_LATE_TICK                after the movement packet: the look is restored and one attack press is queued;
//                               the next tick's clickMouse sends the attack before the restoring packet
//   EV_ROTATION                 no movement fix from other modules while displacing (as Knockback Displace)
//   EV_RENDER_WORLD             Show direction: the Pointers dart at the target, along the predicted flight, 1.5 s
// The void direction: the hit simulated in 72 looks over the block columns around the target (knockVoidSim.h),
// OpenJade's void scan (any direction, walls respected) when no look drops it with this one hit; cached per target for 4 ticks (Jade's void-scan cache). The world is
// read with World.rayTraceBlocks exactly as Stitch reads it.
// Every Java read happens in these game-thread hooks; no Java reference is kept across ticks (targets are entity
// ids), the scans run inside their own JNI local frames.
#include "slinky/newmod.h"
#include "slinky/aero_theme.h"
extern "C" void aero_world_pointer_a(float r, float g, float b, float alpha);

// ---- settings (src/modules/combat/void_displace.cpp) ----
extern "C" EnumSetting void_displace_mode;
extern "C" NumSetting void_displace_cooldown;
extern "C" NumSetting void_displace_blatant_delay;
extern "C" BoolSetting void_displace_stop_when_breaking;
extern "C" BoolSetting void_displace_only_on_tap;
extern "C" BoolSetting void_displace_has_knockback;
extern "C" BoolSetting void_displace_item_whitelist;
extern "C" BoolSetting void_displace_show_direction;
extern "C" long long void_displace_whitelist_items[3];   // Slinky id vector (item ids), edited by W_items
extern "C" ModDesc void_displace_module;
extern "C" ModDesc knockback_displace_module_descriptor;

// ---- engine types (layouts of the definitions) ----
struct VdRot { float yaw, pitch; };
struct VdVec3 { double x, y, z; };
struct VdBox { VdVec3 lo, hi; };
struct VdAttackHook { char padding_00[8]; Ctx *ctx; unsigned char phase; unsigned char handled; };   // +0x10 / +0x11
struct VdToggleHook { char padding_00[8]; Ctx *ctx; void *descriptor; unsigned char on; };
struct VdMoveHook { char padding_00[8]; Ctx *ctx; float strafe; float forward; float speed; };   // moveFlying args

// ---- engine helpers (exact definition signatures) ----
FN(bool, update_rotation_priority_peak, (unsigned v));
FN(void, apply_silent_rotation, (VdRot rotation));
FN(VdRot, get_silent_rotation_offset, ());
FN(void, set_rotation_active, (void *jvm, void *object, bool render));
FN(void, apply_player_rotation, (Ctx *ctx, bool on, unsigned char moveFix, unsigned char useTarget, VdRot target));
FN(VdRot, get_entity_rotation, (Jvm *jvm, jobject object));
FN(VdRot, rot_add, (VdRot a, VdRot b));
FN(VdRot, rot_sub, (VdRot a, VdRot b));
FN(VdRot, rot_make_floats, (float a, float b));
FN(float, random_rotation, (VdRot rotation));
FN(float, wrap_angle, (float x));
FN(double, time_now, ());
FN(bool, timer_range_is_delay_pending, ());
FN(bool, entity_flags_has, (void *jvm, void *entity, int mask));
FN(jobject, java_get_minecraft_object_mouse_over, (Jvm *jvm, void *minecraft));
FN(jint, java_get_moving_object_position_type_ordinal, (Jvm *jvm, jobject moving_object_position));
FN(jobject, java_get_moving_object_position_entity_hit, (Jvm *jvm, void *moving_object_position));
FN(jobject, java_jni_is_instance_of_entity_other_player_mp, (Jvm *jvm, jobject candidate));
FN(float, java_call_entity_living_base_get_health, (Jvm *jvm, jobject entity_living_base));
FN(bool, java_get_entity_is_dead, (Jvm *jvm, void *entity));
FN(jint, java_get_entity_entity_id, (Jvm *jvm, void *entity));
FN(jint, java_get_entity_ticks_existed, (Jvm *jvm, void *entity));
FN(jint, java_get_entity_living_base_last_attacker_time, (Jvm *jvm, void *entity_living_base));
FN(bool, java_call_entity_is_sprinting, (Jvm *jvm, void *entity));
FN(void, java_call_entity_set_sprinting, (Jvm *jvm, void *entity, bool on));
FN(bool, is_sneaking, (Jvm *jvm, void *entity));
FN(VdVec3, java_get_entity_pos_x, (Jvm *jvm, jobject entity));
FN(jobject, java_get_entity_bounding_box, (Jvm *jvm, void *entity));
FN(VdBox, java_get_axis_aligned_bb_min_x, (Jvm *jvm, jobject axis_aligned_bb));
FN(jobject, java_get_world_player_entities, (Jvm *jvm, void *world));
FN(jint, java_call_list_size, (Jvm *jvm, void *list));
FN(jobject, java_call_list_get, (Jvm *jvm, void *list, int value));
FN(jobject, java_call_world_get_entity_by_id, (Jvm *jvm, void *world, int value));
FN(jobject, get_current_screen, (Jvm *jvm, jobject object));
FN(jobject, get_game_settings, (Jvm *jvm, void *minecraft));
FN(jobject, java_get_game_settings_attack_key, (Jvm *jvm, jobject game_settings));
FN(jobject, java_get_game_settings_forward_key, (Jvm *jvm, jobject game_settings));
FN(jobject, java_get_game_settings_back_key, (Jvm *jvm, jobject game_settings));
FN(jobject, java_get_game_settings_left_key, (Jvm *jvm, jobject game_settings));
FN(jobject, java_get_game_settings_right_key, (Jvm *jvm, jobject game_settings));
FN(bool, is_key_down, (Jvm *jvm, void *key_binding));
FN(void, java_increment_key_binding_press_time, (Jvm *jvm, jobject key_binding));
FN(void, java_set_minecraft_left_click_counter, (Jvm *jvm, void *minecraft, int value));
FN(jobject, java_get_entity_player_inventory, (Jvm *jvm, void *entity_player));
FN(jint, java_get_inventory_player_current_item, (Jvm *jvm, void *inventory_player));
FN(jobject, java_call_iinventory_get_stack_in_slot, (Jvm *jvm, void *i_inventory, int value));
FN(jobject, java_call_item_stack_get_item, (Jvm *jvm, void *item_stack));
FN(jint, java_call_static_item_get_id_from_item, (Jvm *jvm, void *item));
FN(jobject, java_call_item_stack_get_enchantment_tag_list, (Jvm *jvm, void *item_stack));
FN(jint, java_call_nbttag_list_tag_count, (Jvm *jvm, void *nbt_tag_list));
FN(jobject, java_call_nbttag_list_get_compound_tag_at, (Jvm *jvm, void *nbt_tag_list, int value));
FN(jshort, java_jni_call_short_method_nbttag_compound_get_short, (Jvm *jvm, void *nbt_tag_compound, void *value));
FN(jobject, java_new_vec3_init, (Jvm *jvm, VdVec3 v));
FN(jobject, java_world_ray_trace_blocks, (Jvm *jvm, jobject object, void *other_object, void *b, bool c, bool d, bool e));
FN(jobject, java_get_moving_object_position_hit_vec, (Jvm *jvm, void *moving_object_position));
FN(VdVec3, java_get_vec3_x_coord, (Jvm *jvm, jobject vec3));
FN(bool, id_vector_contains, (void *id_vector, int id));
FN(float, libc_roundf, (float v));
extern "C" const unsigned short gl_vertex_state_octant_bytes[8];   // movement fix: octant -> (forward, strafe) bytes
extern "C" const float divisor_45;
FN(double, libc_sin, (double x));
FN(double, libc_atan2, (double y, double x));
FN(double, libc_sqrt, (double x));
FN(double, libc_floor, (double x));
FN(double, libc_fmod, (double x, double y));
FN(void, slinky_logf, (const char *fmt, ...));

// ---- small math ----
static const double VD_PI = 3.14159265358979323846;
static inline double vd_sin(double a) { return libc_sin(a); }
static inline double vd_cos(double a) { return libc_sin(a + VD_PI / 2.0); }
static inline double vd_abs(double v) { return v < 0.0 ? -v : v; }
static inline int vd_floor(double v) { return (int)libc_floor(v); }
static inline bool vd_finite(double v) { return v == v && v < 1e300 && v > -1e300; }
static float vd_wrap(float d) {   // KnockVoidSim::WrapDegrees
    d = (float)libc_fmod((double)d, 360.0);
    if (d >= 180.0f) d -= 360.0f;
    if (d < -180.0f) d += 360.0f;
    return d;
}

// ---- state (game thread only) ----
static const int VD_DAMAGE_WINDOW_TICKS = 10;   // vanilla hurt immunity: maxHurtResistantTime / 2
static const int VD_BLATANT_WINDOW_TICKS = 10;
static const unsigned VD_ROTATION_PRIORITY = 200;   // as Knockback Displace (above Aim Assist 100, below Block In / Clutch)

static int vd_tick;                       // game ticks (the Blatant step, EV_PLACE_TICK)
static int vd_attack_press_tick = -1;     // the last attack click (onMouse)
static unsigned char vd_turned_this_tick; // the silent turn is applied this tick
static unsigned char vd_turned_last_tick;
static unsigned char vd_press_pending;    // our delayed attack press is queued; the next attack event is ours
static VdRot vd_before;                   // rotation before the turn
static double vd_cooldown_until;          // Normal: clicks pass through until then (time_now seconds)
static int vd_prev_mode = -1;
static unsigned vd_turns;
// machine (knockDisplaceMachine.h)
static bool vd_displacing, vd_clicking, vd_strafe_queued, vd_em1, vd_holds_kb, vd_left = true;
// hurt-window clock (SyncAttackClock)
static bool vd_clock_synced, vd_clock_known, vd_has_window_attack;
static int vd_clock_tick, vd_clock_attacker_time, vd_window_attack_time;
// Sprint refresh (Stitch 2026-11-02, as Knockback Displace's own directions): without a Knockback item the push
// comes from the sprint, and a 1.8 server clears the attacker's sprint after every sprint hit that lands; the
// client re-sprints in the same tick, so no START_SPRINTING reaches the server and the next displace has no
// knockback to turn. When no START went out since the last window attack, the turn tick drops the sprint (STOP
// with the turned packet), the next tick keeps the turn and restarts it (START), and the press follows.
static int vd_refresh_stage;              // 0 none, 1 this turn tick drops the sprint, 2 this turn tick restarts it
static float vd_turn_yaw;                 // the turned yaw (the refresh's second tick repeats it)
static bool vd_server_sprint_fresh = true;   // a START went out since the last window attack
static bool vd_last_tick_sprint;          // the sprint flag at the previous late tick
// Blatant per-target click window (EhhY)
struct VdBlatantEntry { int id; int tick; unsigned char used; };
static VdBlatantEntry vd_blatant[16];
// Jade's void-scan cache (shouldAbortVoidDisplacement / canReuseVoidScan)
static struct {
    bool valid; int entity_id; int tick; double x, y, z;
    bool abort, scan_succeeded, displace_left, available; float yaw;
    double me_x, me_z;   // the attacker then: the hit's 0.4 push goes away from it, so a move turns the flight
    float jit_lo, jit_hi;   // Normal's jitter room around yaw
} vd_void_cache = {false, 0, -4, 0, 0, 0, false, false, false, false, 0.0f, 0, 0, 10.0f, 10.0f};
// held item (per tick)
static int vd_held_tick = -0x7fffffff;
static int vd_held_kb_level, vd_held_item_id = -1;
static jobject vd_str_id, vd_str_lvl;     // global refs "id" / "lvl" (NBT keys), made once

static void vd_reset_void_cache() {
    vd_void_cache.valid = false;
    vd_void_cache.tick = -4;
}

static void vd_reset() {   // Machine::Reset
    vd_reset_void_cache();
    vd_displacing = vd_clicking = vd_strafe_queued = vd_em1 = vd_holds_kb = false;
    vd_left = true;
    vd_attack_press_tick = -1;
    vd_cooldown_until = 0.0;
    vd_clock_synced = vd_clock_known = vd_has_window_attack = false;
    for (int i = 0; i < 16; i++) vd_blatant[i].used = 0;
    vd_refresh_stage = 0;   // a turn still out restores and presses in its late tick
    vd_prev_mode = void_displace_mode.value;
}

static inline bool vd_blatant_mode() { return void_displace_mode.value == 1; }
static inline Jvm *J(Ctx *ctx) { return (Jvm *)ctx->jvm; }
static inline bool vd_ctx_ok(Ctx *ctx) {
    return ctx && ctx->jvm && ((Jvm *)ctx->jvm)->env && ((Jvm *)ctx->jvm)->ids && ctx->minecraft && ctx->world && ctx->player;
}
static void vd_clear_exception(Ctx *ctx) {
    JNIEnv *env = J(ctx)->env;
    auto t = slinky_jni(env);
    if (t->ExceptionCheck(env)) t->ExceptionClear(env);
}

// ---- game answers (GameEnv) ----
static bool vd_screen_open(Ctx *ctx) { return get_current_screen(J(ctx), (jobject)ctx->minecraft) != 0; }

static bool vd_key(Ctx *ctx, int which) {   // 0 attack, 1 forward, 2 back, 3 left, 4 right
    jobject gs = get_game_settings(J(ctx), ctx->minecraft);
    if (!gs) return false;
    jobject kb = 0;
    switch (which) {
    case 0: kb = java_get_game_settings_attack_key(J(ctx), gs); break;
    case 1: kb = java_get_game_settings_forward_key(J(ctx), gs); break;
    case 2: kb = java_get_game_settings_back_key(J(ctx), gs); break;
    case 3: kb = java_get_game_settings_left_key(J(ctx), gs); break;
    default: kb = java_get_game_settings_right_key(J(ctx), gs); break;
    }
    return kb && is_key_down(J(ctx), kb);
}
static bool vd_movement_key_held(Ctx *ctx) { return vd_key(ctx, 1) || vd_key(ctx, 2) || vd_key(ctx, 3) || vd_key(ctx, 4); }
static bool vd_attack_key_held(Ctx *ctx) { return vd_key(ctx, 0); }

// ClientUtils.isMiningBlock: attack held on a block under the crosshair
static bool vd_breaking_block(Ctx *ctx) {
    if (!vd_attack_key_held(ctx)) return false;
    jobject mop = java_get_minecraft_object_mouse_over(J(ctx), ctx->minecraft);
    return mop && java_get_moving_object_position_type_ordinal(J(ctx), mop) == 1;
}

// held item: Knockback enchantment level (id 19) and item id, read once per tick
static void vd_load_held(Ctx *ctx) {
    if (vd_held_tick == vd_tick) return;
    vd_held_tick = vd_tick;
    vd_held_kb_level = 0;
    vd_held_item_id = -1;
    Jvm *jvm = J(ctx);
    JNIEnv *env = jvm->env;
    auto t = slinky_jni(env);
    if (!vd_str_id) {
        jobject s = t->NewStringUTF(env, "id");
        if (s) { vd_str_id = t->NewGlobalRef(env, s); t->DeleteLocalRef(env, s); }
    }
    if (!vd_str_lvl) {
        jobject s = t->NewStringUTF(env, "lvl");
        if (s) { vd_str_lvl = t->NewGlobalRef(env, s); t->DeleteLocalRef(env, s); }
    }
    if (t->ExceptionCheck(env)) t->ExceptionClear(env);
    if (t->PushLocalFrame(env, 32) != 0) { if (t->ExceptionCheck(env)) t->ExceptionClear(env); return; }
    jobject inv = java_get_entity_player_inventory(jvm, ctx->player);
    int slot = inv ? java_get_inventory_player_current_item(jvm, inv) : -1;
    jobject stack = slot >= 0 && slot <= 8 ? java_call_iinventory_get_stack_in_slot(jvm, inv, slot) : 0;
    if (stack) {
        jobject item = java_call_item_stack_get_item(jvm, stack);
        if (item) vd_held_item_id = java_call_static_item_get_id_from_item(jvm, item);
        jobject list = java_call_item_stack_get_enchantment_tag_list(jvm, stack);
        if (list && vd_str_id && vd_str_lvl) {
            int n = java_call_nbttag_list_tag_count(jvm, list);
            for (int i = 0; i < n && i < 64; i++) {
                jobject tag = java_call_nbttag_list_get_compound_tag_at(jvm, list, i);
                if (!tag) continue;
                if (java_jni_call_short_method_nbttag_compound_get_short(jvm, tag, vd_str_id) == 19) {
                    int lvl = java_jni_call_short_method_nbttag_compound_get_short(jvm, tag, vd_str_lvl);
                    if (lvl > vd_held_kb_level) vd_held_kb_level = lvl;
                }
                t->DeleteLocalRef(env, tag);
            }
        }
    }
    if (t->ExceptionCheck(env)) { t->ExceptionClear(env); vd_held_kb_level = 0; }
    t->PopLocalFrame(env, 0);
}
static bool vd_holds_knockback_item(Ctx *ctx) { vd_load_held(ctx); return vd_held_kb_level > 0; }
static bool vd_holds_knockback_stick(Ctx *ctx) { vd_load_held(ctx); return vd_held_item_id == 280 && vd_held_kb_level > 0; }
// Has knockback (Stitch's item whitelist is not part of this port)
// Jade's areItemConditionsMet as Stitch keeps it (KnockRedirectItemPolicy::Allowed): with neither condition ticked
// any item; otherwise an item passing any ticked condition (a Knockback item / a listed item)
static bool vd_item_conditions_met(Ctx *ctx) {
    const bool require_knockback = void_displace_has_knockback.value != 0;
    const bool use_whitelist = void_displace_item_whitelist.value != 0;
    if (!require_knockback && !use_whitelist) return true;
    if (require_knockback && vd_holds_knockback_item(ctx)) return true;
    if (use_whitelist) {
        vd_load_held(ctx);
        if (vd_held_item_id > 0 && id_vector_contains(void_displace_whitelist_items, vd_held_item_id)) return true;
    }
    return false;
}
static bool vd_sprinting(Ctx *ctx) { return java_call_entity_is_sprinting(J(ctx), ctx->player); }
// Stitch NeedsSprintRefresh: the turn's push would come from the sprint alone, and the server has none left
static bool vd_needs_sprint_refresh(Ctx *ctx, bool knockback_item) {
    return !knockback_item && !vd_server_sprint_fresh && vd_key(ctx, 1) && vd_sprinting(ctx);
}

// a valid enemy player (TargetSelector.isValidTarget): another player, not a friend / teammate / bot, alive
static bool vd_valid_target(Ctx *ctx, jobject ent) {
    if (!ent) return false;
    Jvm *jvm = J(ctx);
    if (!java_jni_is_instance_of_entity_other_player_mp(jvm, ent)) return false;
    JNIEnv *env = jvm->env;
    if (slinky_jni(env)->IsSameObject(env, ent, (jobject)ctx->player)) return false;
    if (entity_flags_has(jvm, ent, 7)) return false;
    if (java_get_entity_is_dead(jvm, ent)) return false;
    return java_call_entity_living_base_get_health(jvm, ent) > 0.0f;
}

// the crosshair's player (the player this click lands on)
static jobject vd_crosshair_target(Ctx *ctx) {
    jobject mop = java_get_minecraft_object_mouse_over(J(ctx), ctx->minecraft);
    if (!mop || java_get_moving_object_position_type_ordinal(J(ctx), mop) != 2) return 0;
    jobject ent = java_get_moving_object_position_entity_hit(J(ctx), mop);
    return vd_valid_target(ctx, ent) ? ent : 0;
}

// feet of an entity: on the alternate (1.7) mappings the local player's posY is its eye height
static VdVec3 vd_feet(Ctx *ctx, jobject ent, bool self) {
    VdVec3 p = java_get_entity_pos_x(J(ctx), ent);
    if (self && J(ctx)->ids->variant == 0) p.y -= 1.62;
    return p;
}

// TargetSelector.findNearestTarget(9.0): eye to the hitbox grown by the collision border (0.1), squared <= 9.
// Called inside a local frame by the caller (it walks the world's player list).
static jobject vd_nearest_target(Ctx *ctx) {
    Jvm *jvm = J(ctx);
    VdVec3 eye = vd_feet(ctx, (jobject)ctx->player, true);
    eye.y += 1.62;
    jobject list = java_get_world_player_entities(jvm, ctx->world);
    if (!list) return 0;
    int n = java_call_list_size(jvm, list);
    jobject best = 0;
    double best_d = 9.0;
    JNIEnv *env = jvm->env;
    for (int i = 0; i < n && i < 256; i++) {
        jobject e = java_call_list_get(jvm, list, i);
        if (!vd_valid_target(ctx, e)) { if (e) slinky_jni(env)->DeleteLocalRef(env, e); continue; }
        jobject bbo = java_get_entity_bounding_box(jvm, e);
        if (!bbo) { slinky_jni(env)->DeleteLocalRef(env, e); continue; }
        VdBox bb = java_get_axis_aligned_bb_min_x(jvm, bbo);
        slinky_jni(env)->DeleteLocalRef(env, bbo);
        const double g = 0.1;
        double cx = eye.x < bb.lo.x - g ? bb.lo.x - g : (eye.x > bb.hi.x + g ? bb.hi.x + g : eye.x);
        double cy = eye.y < bb.lo.y - g ? bb.lo.y - g : (eye.y > bb.hi.y + g ? bb.hi.y + g : eye.y);
        double cz = eye.z < bb.lo.z - g ? bb.lo.z - g : (eye.z > bb.hi.z + g ? bb.hi.z + g : eye.z);
        double d = (eye.x - cx) * (eye.x - cx) + (eye.y - cy) * (eye.y - cy) + (eye.z - cz) * (eye.z - cz);
        if (!vd_finite(d) || d > best_d) { slinky_jni(env)->DeleteLocalRef(env, e); continue; }
        if (best) slinky_jni(env)->DeleteLocalRef(env, best);
        best = e;
        best_d = d;
    }
    return best;
}

// hurt-window clock: the local player's ticksExisted and lastAttackerTime
static bool vd_attack_clock(Ctx *ctx, int &tick, int &attacker_time) {
    tick = java_get_entity_ticks_existed(J(ctx), ctx->player);
    attacker_time = java_get_entity_living_base_last_attacker_time(J(ctx), ctx->player);
    return tick > 0;
}
static void vd_sync_attack_clock(Ctx *ctx) {   // Machine::SyncAttackClock
    int tick = 0, attacker_time = 0;
    if (!vd_attack_clock(ctx, tick, attacker_time)) { vd_clock_known = false; return; }
    vd_clock_known = true;
    if (!vd_clock_synced || tick < vd_clock_tick) {
        vd_clock_synced = true;
        vd_clock_attacker_time = attacker_time;
        vd_has_window_attack = attacker_time > 0 && attacker_time <= tick && tick - attacker_time < VD_DAMAGE_WINDOW_TICKS;
        vd_window_attack_time = attacker_time;
    }
    vd_clock_tick = tick;
    if (attacker_time != vd_clock_attacker_time) {
        vd_clock_attacker_time = attacker_time;
        if (!vd_has_window_attack || attacker_time - vd_window_attack_time >= VD_DAMAGE_WINDOW_TICKS || attacker_time < vd_window_attack_time) {
            vd_window_attack_time = attacker_time;
            vd_has_window_attack = true;
            vd_server_sprint_fresh = false;   // a landed sprint hit clears the attacker's sprint on the server
        }
    }
}
static bool vd_damage_window_open() {   // a click decided now hits next tick: >= 9 ticks after the window attack
    return !vd_clock_known || !vd_has_window_attack || vd_clock_tick - vd_window_attack_time >= VD_DAMAGE_WINDOW_TICKS - 1;
}

// =====================================================================================================
// The world as Stitch reads it: World.rayTraceBlocks, with the same arguments and points as knockRedirect.cpp
// (TraceBlocks: no liquids, every block that can be hit; TraceColumnTop: blocks with a collision box only, down
// the column's middle), so leaves, slabs, fences, carpets, ... count exactly as in Stitch. The two Vec3 inputs are
// made once per scan and refilled for every trace (Stitch's RayTraceBlocksReusingInputs); the scan runs in its
// own JNI local frame and every trace result is released at once. The column tops of the hit simulation are
// cached per scan (Stitch's ColumnTops).
// =====================================================================================================
static const int VD_COLS = 2048;
struct VdCol { int bx, bz; unsigned gen; unsigned char has, ceil_state; double top, ceil; };   // ceil_state: 0 unread, 1 none, 2 ceil = block bottom above
static VdCol vd_cols[VD_COLS];
static unsigned vd_gen;
static int vd_col_count;
static struct {
    Ctx *ctx; jobject from, to; double feet; int traces, tops, scan_tick; bool failed, open;
} vd_scan;
static const int VD_MAX_TRACES = 6000;   // the sim (~700) and the line scan (~2100) can both run in one scan now

static bool vd_scan_begin(Ctx *ctx, double feet) {
    if (vd_scan.open) return false;
    Jvm *jvm = J(ctx);
    JNIEnv *env = jvm->env;
    auto t = slinky_jni(env);
    if (t->PushLocalFrame(env, 16) != 0) { if (t->ExceptionCheck(env)) t->ExceptionClear(env); return false; }
    vd_scan.open = true;
    vd_scan.ctx = ctx;
    vd_scan.from = java_new_vec3_init(jvm, VdVec3{0.0, 0.0, 0.0});
    vd_scan.to = java_new_vec3_init(jvm, VdVec3{0.0, 0.0, 0.0});
    if (t->ExceptionCheck(env)) t->ExceptionClear(env);
    // same target position in the same tick: keep the column tops traced for it (VoidBehindTarget, AbortVoid, direction)
    if (!(vd_scan.scan_tick == vd_tick && vd_abs(vd_scan.feet - feet) < 1e-9 && vd_gen != 0)) {
        vd_gen++;
        if (vd_gen == 0) vd_gen = 1;
        vd_col_count = 0;
        vd_scan.traces = vd_scan.tops = 0;
        vd_scan.failed = false;
    }
    if (!vd_scan.from || !vd_scan.to) vd_scan.failed = true;
    vd_scan.scan_tick = vd_tick;
    vd_scan.feet = feet;
    return true;
}
static void vd_scan_end() {
    if (!vd_scan.open) return;
    Ctx *ctx = vd_scan.ctx;
    JNIEnv *env = J(ctx)->env;
    auto t = slinky_jni(env);
    if (t->ExceptionCheck(env)) t->ExceptionClear(env);
    t->PopLocalFrame(env, 0);
    vd_scan.from = vd_scan.to = 0;
    vd_scan.open = false;
}

static inline double vd_f(double v) { return (double)(float)v; }   // Stitch passes float Vector3s

// World.rayTraceBlocks(from, to, false, ignoreNoBox, false): true on a block hit, `hit` = its hit vector
static bool vd_trace(double ax, double ay, double az, double bx, double by, double bz, bool ignore_no_box, VdVec3 *hit) {
    if (!vd_finite(ax) || !vd_finite(ay) || !vd_finite(az) || !vd_finite(bx) || !vd_finite(by) || !vd_finite(bz)) return false;
    if (vd_scan.failed || !vd_scan.open) return false;
    if (++vd_scan.traces > VD_MAX_TRACES) { vd_scan.failed = true; return false; }
    Ctx *ctx = vd_scan.ctx;
    Jvm *jvm = J(ctx);
    JNIEnv *env = jvm->env;
    auto t = slinky_jni(env);
    JIds *ids = jvm->ids;
    t->SetDoubleField(env, vd_scan.from, ids->Vec3_xCoord, vd_f(ax));
    t->SetDoubleField(env, vd_scan.from, ids->Vec3_yCoord, vd_f(ay));
    t->SetDoubleField(env, vd_scan.from, ids->Vec3_zCoord, vd_f(az));
    t->SetDoubleField(env, vd_scan.to, ids->Vec3_xCoord, vd_f(bx));
    t->SetDoubleField(env, vd_scan.to, ids->Vec3_yCoord, vd_f(by));
    t->SetDoubleField(env, vd_scan.to, ids->Vec3_zCoord, vd_f(bz));
    jobject r = java_world_ray_trace_blocks(jvm, (jobject)ctx->world, vd_scan.from, vd_scan.to, false, ignore_no_box, false);
    if (t->ExceptionCheck(env)) {
        t->ExceptionClear(env);
        vd_scan.failed = true;
        if (r) t->DeleteLocalRef(env, r);
        return false;
    }
    if (!r) return false;
    if (hit) {
        jobject hv = java_get_moving_object_position_hit_vec(jvm, r);
        *hit = hv ? java_get_vec3_x_coord(jvm, hv) : VdVec3{bx, by, bz};
        if (hv) t->DeleteLocalRef(env, hv);
        if (t->ExceptionCheck(env)) { t->ExceptionClear(env); vd_scan.failed = true; }
    }
    t->DeleteLocalRef(env, r);
    return true;
}

// TraceColumnTop through the band from 2.5 above the target's feet to 20 below them, once per column per scan
static bool vd_column_top(int bx, int bz, double &out) {
    unsigned h = ((unsigned)bx * 73856093u) ^ ((unsigned)bz * 19349663u);
    VdCol *c = 0;
    for (int k = 0; k < VD_COLS; k++) {
        VdCol *e = &vd_cols[(h + (unsigned)k) & (VD_COLS - 1)];
        if (e->gen != vd_gen) {
            if (vd_col_count >= VD_COLS * 3 / 4) break;
            vd_col_count++;
            e->gen = vd_gen;
            e->bx = bx;
            e->bz = bz;
            ++vd_scan.tops;
            const double x = (double)(float)((float)bx + 0.5f), z = (double)(float)((float)bz + 0.5f);
            VdVec3 hit = {0, 0, 0};
            e->has = vd_trace(x, vd_scan.feet + 2.5, z, x, vd_scan.feet - 20.0, z, true, &hit) && vd_finite(hit.y);
            e->top = hit.y;
            e->ceil_state = 0;
            c = e;
            break;
        }
        if (e->bx == bx && e->bz == bz) { c = e; break; }
    }
    if (!c) { vd_scan.failed = true; return false; }   // too many columns: the scan is not trusted
    if (!c->has) return false;
    out = c->top;
    return true;
}

// The lowest block bottom above head height in a column (a head hitter / roof), read once per column per scan.
// Starts just under the band top (feet + 1.85) and looks up past the jump peak (0.46 jump ~1.48 + 1.8 body).
// The column top band (from feet + 2.5) already treats a roof at feet + 2 as a wall; this catches the roofs the
// band misses (bottom at feet + 2.5 .. 3.4), which a knocked target bonks into and falls back from early.
static bool vd_column_ceiling(int bx, int bz, double &out) {
    double top_unused;
    vd_column_top(bx, bz, top_unused);   // makes sure the entry exists
    if (vd_scan.failed) return false;
    unsigned h = ((unsigned)bx * 73856093u) ^ ((unsigned)bz * 19349663u);
    VdCol *c = 0;
    for (int k = 0; k < VD_COLS; k++) {
        VdCol *e = &vd_cols[(h + (unsigned)k) & (VD_COLS - 1)];
        if (e->gen != vd_gen) break;
        if (e->bx == bx && e->bz == bz) { c = e; break; }
    }
    if (!c) return false;
    if (c->ceil_state == 0) {
        const double x = (double)(float)((float)bx + 0.5f), z = (double)(float)((float)bz + 0.5f);
        VdVec3 hit = {0, 0, 0};
        const bool has = vd_trace(x, vd_scan.feet + 1.85, z, x, vd_scan.feet + 3.4, z, true, &hit) && vd_finite(hit.y);
        c->ceil_state = has ? 2 : 1;
        c->ceil = hit.y;
    }
    if (c->ceil_state != 2) return false;
    out = c->ceil;
    return true;
}

// GroundBelow: a block within 20 straight down from (x, y, z)
static bool vd_ground_below(double x, double y, double z) { return vd_trace(x, y, z, x, y - 20.0, z, false, 0); }

// the horizontal distance from the target clear of blocks at height y, out to `reach` (TraceBlocks hit distance).
// The target is 0.6 wide, not a line: a ray along each side of its hitbox too (0.28 out, just inside the 0.3
// half-width so a target pressed against a wall does not start a ray inside it), so a pillar, a fence post or a
// block corner that only the side of the body runs into ends the clear stretch as well.
static double vd_clear_distance(double x, double z, double y, double c, double s, double reach) {
    static const double sides[3] = {0.0, 0.28, -0.28};
    double best = reach;
    for (int k = 0; k < 3; ++k) {
        const double ox = x - s * sides[k], oz = z + c * sides[k];
        VdVec3 hit;
        if (vd_trace(ox, y, oz, ox + c * reach, y, oz + s * reach, false, &hit)) {
            const double d = libc_sqrt((hit.x - ox) * (hit.x - ox) + (hit.z - oz) * (hit.z - oz));
            if (d < best) best = d;
        }
        if (vd_scan.failed) break;
    }
    return best;
}

// =====================================================================================================
// knockVoidSim.h
// =====================================================================================================
static const int VD_SIM_STEPS = 72;
static const int VD_SIM_ROBUST = 2;
static const int VD_SIM_MAX_TICKS = 80;
static const double VD_SIM_SUBSTEP = 0.5;
static const double VD_SIM_VOID_DEPTH = 20.0;
static const double VD_SIM_GROUND_DRAG = 0.546;
static const double VD_SIM_HALF_WIDTH = 0.299;
static const double VD_SIM_STEP_HEIGHT = 0.6;
static const double VD_SIM_WEAK = 0.8;
// Walls: the flight is checked with the hitbox widened sideways by this much. The real flight drifts off the
// modelled line (the target's strafe, the look jitter, ping), so a flight that only just clears a pillar or a wall
// edge in the sim clips it for real and stops short of the void. Not on the first half block (a target standing
// beside a wall is not "in" it when it flies away from it).
static const double VD_SIM_WALL_PAD = 0.2;

struct VdSimInput {
    double x, y, z, motion_x, motion_z, away_x, away_z;
    int knockback_level;
    float look_yaw;
    double strength;
};

// One flight, for Show direction: the feet at the start, where the flight ends (the landing point on the block top,
// the stop against a wall, the fall past everything scanned) and how it ends (knockVoidSim.h Trace).
enum VdOutcome { VD_OUT_NONE, VD_OUT_LANDS, VD_OUT_WALL, VD_OUT_VOID };
struct VdTrace {
    int count;
    float x0, y0, z0, x1, y1, z1;   // first / last point
    int outcome;
    void add(double px, double py, double pz) {
        if (count == 0) { x0 = (float)px; y0 = (float)py; z0 = (float)pz; }
        x1 = (float)px; y1 = (float)py; z1 = (float)pz;
        ++count;
    }
};

// How safe a flight is, besides whether it drops: where the hitbox first has no ground under it (void starts
// closest = small `leave`), and whether ground shows up under it again after that (it passes over a lower platform /
// a parallel bridge it overshoots in the sim, and a shorter real flight - the target holding back, strafing, a weaker
// hit than modelled - lands on).
struct VdFlight { bool left; bool over_ground; double leave; };

static bool vd_drops_into_void(const VdSimInput &in, float yaw, VdTrace *trace = 0, VdFlight *flight = 0) {
    if (trace) {
        __builtin_memset(trace, 0, sizeof *trace);
        trace->add(in.x, in.y, in.z);
    }
    if (flight) { flight->left = false; flight->over_ground = false; flight->leave = 1e9; }
    const double r = yaw * VD_PI / 180.0;
    const double extra = 0.5 * in.knockback_level;
    double vx = in.motion_x * 0.5 + (in.away_x * 0.4 - vd_sin(r) * extra) * in.strength;
    double vz = in.motion_z * 0.5 + (in.away_z * 0.4 + vd_cos(r) * extra) * in.strength;
    double vy = 0.46;
    double x = in.x, y = in.y, z = in.z;
    for (int tick = 0; tick < VD_SIM_MAX_TICKS; ++tick) {
        if (vd_scan.failed) return false;
        double ceil_cap = 1e9;   // the lowest roof bottom over the hitbox this tick (head hitter)
        const double move = libc_sqrt(vx * vx + vz * vz);
        int parts = (int)(move / VD_SIM_SUBSTEP);
        if ((double)parts * VD_SIM_SUBSTEP < move) parts++;
        if (parts < 1) parts = 1;
        if (parts > 64) parts = 64;
        for (int part = 1; part <= parts; ++part) {
            const double f = (double)part / parts;
            const double px = x + vx * f, py = y + vy * f, pz = z + vz * f;
            const double before = y + vy * (part - 1) / parts;
            bool ground = false;
            double highest = -1e9;
            const double cxs[2] = {px - VD_SIM_HALF_WIDTH, px + VD_SIM_HALF_WIDTH};
            const double czs[2] = {pz - VD_SIM_HALF_WIDTH, pz + VD_SIM_HALF_WIDTH};
            for (int a = 0; a < 2; a++)
                for (int b = 0; b < 2; b++) {
                    double top = 0;
                    if (vd_column_top(vd_floor(cxs[a]), vd_floor(czs[b]), top)) {
                        ground = true;
                        if (top > highest) highest = top;
                    }
                    double ceil = 0;
                    if (vy > 0 && vd_column_ceiling(vd_floor(cxs[a]), vd_floor(czs[b]), ceil) && ceil < ceil_cap)
                        ceil_cap = ceil;
                }
            if (flight) {
                if (!ground) {
                    if (!flight->left) {
                        flight->left = true;
                        flight->leave = libc_sqrt((px - in.x) * (px - in.x) + (pz - in.z) * (pz - in.z));
                    }
                } else if (flight->left) {
                    flight->over_ground = true;
                }
            }
            // the widened sideways check: columns beside the flight line that the drifting real flight would clip
            bool side_wall = false;
            if (move > 1e-6 && (px - in.x) * (px - in.x) + (pz - in.z) * (pz - in.z) > 0.25) {
                const double ux = vx / move, uz = vz / move;   // flight direction; (-uz, ux) is its side
                const double w = VD_SIM_HALF_WIDTH + VD_SIM_WALL_PAD;
                for (int a = -1; a <= 1; a += 2)
                    for (int b = -1; b <= 1; b += 2) {
                        const double sx = px + ux * VD_SIM_HALF_WIDTH * b - uz * w * a;
                        const double sz = pz + uz * VD_SIM_HALF_WIDTH * b + ux * w * a;
                        double top = 0;
                        if (vd_column_top(vd_floor(sx), vd_floor(sz), top) && top > before + VD_SIM_STEP_HEIGHT && top > py)
                            side_wall = true;
                    }
            }
            if (side_wall || (ground && highest > before + VD_SIM_STEP_HEIGHT && highest > py)) {   // against a wall
                if (trace) {
                    const double g = (double)(part - 1) / parts;
                    trace->add(x + vx * g, before, z + vz * g);
                    trace->outcome = VD_OUT_WALL;
                }
                return false;
            }
            if (ground && vy < 0 && py <= highest) {   // lands
                if (trace) {
                    trace->add(px, highest, pz);
                    trace->outcome = VD_OUT_LANDS;
                }
                return false;
            }
        }
        x += vx; z += vz;
        if (vy > 0 && y + vy + 1.8 > ceil_cap) {   // head hits the roof: vanilla stops the rise (motionY = 0)
            const double capped = ceil_cap - 1.8;
            if (capped > y) y = capped;
            vy = 0;
        } else {
            y += vy;
        }
        if (trace) trace->add(x, y, z);
        if (y < in.y - VD_SIM_VOID_DEPTH) {   // fell past everything scanned
            if (trace) trace->outcome = VD_OUT_VOID;
            return true;
        }
        const double drag = tick == 0 ? VD_SIM_GROUND_DRAG : 0.91;
        vy = (vy - 0.08) * 0.98;
        vx *= drag;
        vz *= drag;
    }
    return false;
}

// The sim is an upper bound on the real flight: the target's air control held against the hit takes ~1.2 blocks off
// a ~4 block flight, its tick-0 ground input more, so a real hit lands anywhere down to ~0.5-0.7 of the modelled
// distance. A look is only as safe as the weakest hit that still drops it.
static const double VD_SIM_MARGINS[3] = {VD_SIM_WEAK, 0.65, 0.5};

// jit_lo / jit_hi: how far (degrees, 0..10) Normal's jitter may move the look below / above `yaw` and still drop
// the target (see vd_find_void_yaw)
struct VdSimResult { bool found, robust; float yaw; int dropping; float jit_lo, jit_hi; };
static const float VD_JITTER = 10.0f;   // Normal's angle jitter (OpenJade applyAngleJitter, Stitch Jitter)
static VdSimResult vd_find_void_yaw(const VdSimInput &in) {
    // tier: 0 = the full hit does not drop the target; 1 = only the full hit does; +1 for every weaker hit
    // (VD_SIM_MARGINS, in order) that still drops it. Weaker hits fly the same way, only shorter, so they read no
    // new columns (no extra traces).
    unsigned char tier[VD_SIM_STEPS];
    bool over_ground[VD_SIM_STEPS];
    float leave[VD_SIM_STEPS];
    VdSimResult result = {false, false, 0.0f, 0, VD_JITTER, VD_JITTER};
    int best_k = -1, best_wmin = 0;
    VdSimInput weak = in;
    // any look that drops the target with the full hit counts (OpenJade turns as far as it takes, up to 180 degrees);
    // the margin, the ground under the flight and the neighbours only rank the dropping looks
    for (int k = 0; k < VD_SIM_STEPS; ++k) {
        const float yaw = (float)(k * 5 - 180);
        VdFlight f;
        const bool drops = vd_drops_into_void(in, yaw, 0, &f);
        tier[k] = drops ? 1 : 0;
        over_ground[k] = drops && f.over_ground;
        leave[k] = drops && f.left ? (float)f.leave : 1e9f;
        if (!drops) continue;
        ++result.dropping;
        for (int m = 0; m < 3; ++m) {
            weak.strength = in.strength * VD_SIM_MARGINS[m];
            if (!vd_drops_into_void(weak, yaw)) break;
            ++tier[k];
        }
    }
    if (result.dropping == 0 || vd_scan.failed) { result.dropping = 0; return result; }
    // Ranking, most important first:
    //  1. margin: the weakest tier over the look and its neighbours out to +-10 degrees (Normal's jitter, the
    //     target's strafe), one tier less when this look or one beside it passes over ground after leaving the
    //     target's block (a platform under the flight that a shorter real flight lands on)
    //  2. no ground under the flight (on an equal margin)
    //  3. the look's own tier (ground under it costs one)
    //  4. the void starts closest (half-block steps)
    //  5. nearest a 90 degree turn
    int best_score = -1, best_own = -1, best_leave = 0x7fffffff;
    float best_turn = 1e9f;
    for (int k = 0; k < VD_SIM_STEPS; ++k) {
        if (!tier[k]) continue;
        int wmin = tier[k];
        for (int n = 1; n <= VD_SIM_ROBUST; ++n) {
            const int a = tier[(k + n) % VD_SIM_STEPS], b = tier[(k - n + VD_SIM_STEPS) % VD_SIM_STEPS];
            if (a < wmin) wmin = a;
            if (b < wmin) wmin = b;
        }
        const bool og = over_ground[k] || over_ground[(k + 1) % VD_SIM_STEPS] || over_ground[(k - 1 + VD_SIM_STEPS) % VD_SIM_STEPS];
        int margin = wmin - (og ? 1 : 0);
        if (margin < 0) margin = 0;
        const int score = margin * 2 + (og ? 0 : 1);
        const int own = (int)tier[k] - (over_ground[k] ? 1 : 0);
        const int leave_q = leave[k] < 1e8f ? (int)(leave[k] * 2.0f) : 0x7ffffffe;
        const float yaw = (float)(k * 5 - 180);
        const float turn = (float)vd_abs(vd_abs(vd_wrap(yaw - in.look_yaw)) - 90.0f);
        bool better = false;
        if (score != best_score) better = score > best_score;
        else if (own != best_own) better = own > best_own;
        else if (leave_q != best_leave) better = leave_q < best_leave;
        else better = turn < best_turn;
        if (better) {
            best_score = score;
            best_own = own;
            best_leave = leave_q;
            best_turn = turn;
            result.yaw = yaw;
            result.found = true;
            result.robust = wmin > 0;
            best_k = k;
            best_wmin = wmin;
        }
    }
    // Normal's +-10 degree jitter: a robust look (every look within 10 degrees drops the target) keeps the full
    // jitter, as Stitch. A narrow cone - the usual first hit, the target still well inside the edge, where only the
    // full hit in a few looks drops it - had the jitter carry the look out of it, so the hit landed straight; the
    // jitter now stays inside the sampled looks that drop it (5 degree steps, nothing past the last one that does).
    if (best_k >= 0) {
        const int need = best_wmin > 1 ? best_wmin : 1;
        float hi = 0.0f, lo = 0.0f;
        for (int n = 1; n <= VD_SIM_ROBUST && tier[(best_k + n) % VD_SIM_STEPS] >= need; ++n) hi = (float)(n * 5);
        for (int n = 1; n <= VD_SIM_ROBUST && tier[(best_k - n + VD_SIM_STEPS) % VD_SIM_STEPS] >= need; ++n) lo = (float)(n * 5);
        result.jit_lo = lo < VD_JITTER ? lo : VD_JITTER;
        result.jit_hi = hi < VD_JITTER ? hi : VD_JITTER;
    }
    return result;
}

// =====================================================================================================
// The void scans of knockRedirect.cpp GameEnv
// =====================================================================================================
struct VdTarget { int id; double x, y, z, eye_height; };
struct VdSelf { double x, z; float look_yaw; };

static double vd_perpendicular_yaw_radians(const VdSelf &me) { return me.look_yaw * VD_PI / 180.0 + VD_PI / 2.0; }

static int vd_count_void_samples_along_angle(const VdTarget &t, double angle, double range) {
    const double eye_y = t.y + t.eye_height;
    const double mid_y = t.y + 1.25;
    const double c = vd_cos(angle), s = vd_sin(angle);
    const double reach = range < 12.0 ? range : 12.0;
    double clear = vd_clear_distance(t.x, t.z, eye_y, c, s, reach);
    double clear2 = vd_clear_distance(t.x, t.z, mid_y, c, s, reach);
    if (clear2 < clear) clear = clear2;
    double clear3 = vd_clear_distance(t.x, t.z, t.y + 0.6, c, s, reach);   // a 1-high block at the feet stops the target too
    if (clear3 < clear) clear = clear3;
    // only the first stretch of void counts: ground after it is a platform the target lands on, so the void past it
    // does not make this side any better (it used to, and a side with a lower platform could outscore pure void)
    int count = 0;
    for (int i = 1; i <= 24; ++i) {
        const double d = i * 0.5;
        if (d > clear || d > range) break;
        if (!vd_ground_below(t.x + c * d, eye_y, t.z + s * d)) ++count;
        else if (count > 0) break;
    }
    return count;
}

static void vd_apply_void_angle(const VdTarget &t, const VdSelf &me, double angle, bool &left, bool &available, float &yaw) {
    const double c = vd_cos(angle), s = vd_sin(angle);
    yaw = (float)(libc_atan2(-c, s) * 180.0 / VD_PI);
    available = true;
    const double dx = t.x - me.x, dz = t.z - me.z;
    left = dx * s - dz * c > 0.0;
}

// kmzP: true = no ground under the target and none in any direction (already falling); with no ground under it,
// also takes the direction with the most void as the void angle
static bool vd_target_surrounded_by_void(const VdTarget &t, const VdSelf &me, bool &left, bool &available, float &yaw) {
    const double eye_y = t.y + t.eye_height;
    if (vd_ground_below(t.x, eye_y, t.z)) return false;
    bool all_void = true;
    int best_count = 0, best_degrees = -1;
    for (int degrees = 0; degrees < 360; degrees += 10) {
        const double a = degrees * VD_PI / 180.0;
        const double c = vd_cos(a), s = vd_sin(a);
        int count = 0;
        for (int step = 1; step <= 4; ++step) {
            const double d = step * 0.5;
            if (!vd_ground_below(t.x + c * d, eye_y, t.z + s * d)) ++count;
            else all_void = false;
        }
        if (count > best_count) { best_count = count; best_degrees = degrees; }
    }
    if (best_count > 0 && best_degrees >= 0) {
        const double a = best_degrees * VD_PI / 180.0;
        if (vd_clear_distance(t.x, t.z, eye_y, vd_cos(a), vd_sin(a), 2.0) >= 2.0)
            vd_apply_void_angle(t, me, a, left, available, yaw);
    }
    return all_void;
}

static bool vd_sim_input(Ctx *ctx, const VdTarget &t, const VdSelf &me, VdSimInput &in) {
    vd_load_held(ctx);
    in.x = t.x; in.y = t.y; in.z = t.z;
    in.motion_x = in.motion_z = 0.0;
    in.look_yaw = me.look_yaw;
    in.strength = 1.0;
    const double dx = t.x - me.x, dz = t.z - me.z;
    const double length = libc_sqrt(dx * dx + dz * dz);
    if (length > 1e-3) {
        in.away_x = dx / length;
        in.away_z = dz / length;
    } else {
        const double r = in.look_yaw * VD_PI / 180.0;
        in.away_x = -vd_sin(r);
        in.away_z = vd_cos(r);
    }
    // sprint adds one level (the turn keeps a sprint going with forward 1, it cannot start one)
    in.knockback_level = vd_held_kb_level + (vd_sprinting(ctx) ? 1 : 0);
    return true;
}

static bool vd_sim_ran;   // the sim ran this scan
// the jitter room of the void yaw vd_abort_void last gave out (full +-10 unless the sim found a narrow cone)
static float vd_jit_lo = VD_JITTER, vd_jit_hi = VD_JITTER;

// the hit simulated in every look direction: any look that drops the target into the void (up to a 180 degree
// turn), ranked by margin (the weaker hit drops too, the looks beside it drop too), then nearest a 90 degree turn
static bool vd_simulated_void_yaw(Ctx *ctx, const VdTarget &t, const VdSelf &me, bool &left, bool &available, float &yaw) {
    // (Blatant without a Knockback item used to skip this and send the void yaw turned around, OpenJade's +180. Here
    // the queued attack goes out before the restoring packet, so the server still has the turned look and the sprint
    // knockback follows it like an enchantment's: the +180 sent the target to the far side, away from the void.)
    VdSimInput in;
    if (!vd_sim_input(ctx, t, me, in)) return false;
    if (in.knockback_level <= 0) return false;
    vd_sim_ran = true;
    const VdSimResult result = vd_find_void_yaw(in);
    if (!result.found || vd_scan.failed) return false;
    vd_jit_lo = result.jit_lo;
    vd_jit_hi = result.jit_hi;
    const double r = result.yaw * VD_PI / 180.0;
    const double c = -vd_sin(r), s = vd_cos(r);
    const double dx = t.x - me.x, dz = t.z - me.z;
    yaw = result.yaw;
    available = true;
    left = dx * s - dz * c > 0.0;
    return true;
}

// findBestPerpendicularAngle (NaN as "none" -> returns false)
static bool vd_find_best_perpendicular_angle(const VdTarget &t, const VdSelf &me, double &out, int *out_count = 0) {
    const double base = vd_perpendicular_yaw_radians(me);
    for (int spread = 0; spread <= 5; ++spread) {
        bool have = false;
        double best = 0.0;
        int best_count = 0;
        const int offsets[2] = {-spread, spread};
        const int n = spread == 0 ? 1 : 2;
        for (int k = 0; k < n; ++k) {
            const int offset = spread == 0 ? 0 : offsets[k];
            const double turn = (90.0 + offset) * VD_PI / 180.0;
            const double minus = base - turn, plus = base + turn;
            const int minus_count = vd_count_void_samples_along_angle(t, minus, 12.0);
            const int plus_count = vd_count_void_samples_along_angle(t, plus, 12.0);
            if (minus_count > 0 && plus_count > 0) {
                const int most = minus_count > plus_count ? minus_count : plus_count;
                if (most > best_count) {
                    best_count = most;
                    best = minus_count >= plus_count ? minus : plus;
                    have = true;
                }
            }
        }
        if (have) { out = best; if (out_count) *out_count = best_count; return true; }
    }
    return false;
}

// findBestVoidAngle
static bool vd_find_best_void_angle(const VdTarget &t, const VdSelf &me, bool &left, bool &available, float &yaw) {
    const double eye_y = t.y + t.eye_height;
    const double mid_y = t.y + 1.25;
    int best_direct = 0, best_direct_degrees = -1;
    double best_direct_first = 1e9;
    bool any_void = false;
    double clear_by_direction[36];
    for (int degrees = 0; degrees < 360; degrees += 10) {
        const double a = degrees * VD_PI / 180.0;
        const double c = vd_cos(a), s = vd_sin(a);
        const double reach = 12.0;
        double clear = vd_clear_distance(t.x, t.z, eye_y, c, s, reach);
        double clear2 = vd_clear_distance(t.x, t.z, mid_y, c, s, reach);
        if (clear2 < clear) clear = clear2;
        double clear3 = vd_clear_distance(t.x, t.z, t.y + 0.6, c, s, reach);   // a 1-high block at the feet stops the target too
        if (clear3 < clear) clear = clear3;
        clear_by_direction[degrees / 10] = clear;
        // direct: the first stretch of void in front of the first wall; ground after it (a lower platform, a parallel
        // bridge) ends the count, the void beyond it is where the target would only get after landing and living
        int direct = 0;
        bool run_over = false;
        double first_void = -1.0;
        for (int step = 1; step <= 24; ++step) {
            const double d = step * 0.5;
            if (!vd_ground_below(t.x + c * d, eye_y, t.z + s * d)) {
                if (d <= clear && !run_over) ++direct;
                if (first_void < 0.0) first_void = d;
            } else if (direct > 0) {
                run_over = true;
            }
        }
        if (first_void > 0.0) {
            any_void = true;
            // equal counts: the side where the void starts closer
            if (direct > best_direct || (direct > 0 && direct == best_direct && first_void < best_direct_first)) {
                best_direct = direct;
                best_direct_degrees = degrees;
                best_direct_first = first_void;
            }
        }
        if (vd_scan.failed) return false;
    }
    if (!any_void) return false;
    int chosen;
    if (best_direct > 0) {
        chosen = best_direct_degrees;
    } else {
        // no void in a clear line: the walkable spot (up to 4 blocks out) with the most void around it
        int best_around = 0, best_around_degrees = -1;
        for (int degrees = 0; degrees < 360; degrees += 10) {
            const double clear = clear_by_direction[degrees / 10];
            if (clear < 1.0) continue;
            const double a = degrees * VD_PI / 180.0;
            const double reach = clear < 4.0 ? clear : 4.0;
            const double px = t.x + vd_cos(a) * reach, pz = t.z + vd_sin(a) * reach;
            int around = 0;
            for (int ring = 0; ring < 360; ring += 45) {
                const double r = ring * VD_PI / 180.0;
                for (int step = 1; step <= 4; ++step)
                    if (!vd_ground_below(px + vd_cos(r) * step, eye_y, pz + vd_sin(r) * step)) ++around;
            }
            if (around > best_around) { best_around = around; best_around_degrees = degrees; }
            if (vd_scan.failed) return false;
        }
        // OpenJade then takes the nearest void even behind a wall; that turns the hit into the wall, so not here
        if (best_around <= 0) return false;
        chosen = best_around_degrees;
    }
    double angle = chosen * VD_PI / 180.0;
    if (best_direct > 0) {
        // OpenJade prefers a sideways hit, but only where it is as good as the best line: a perpendicular with less
        // void (a platform part way out) no longer replaces the pure-void direction
        double perpendicular;
        int perpendicular_count = 0;
        if (vd_find_best_perpendicular_angle(t, me, perpendicular, &perpendicular_count) && perpendicular_count >= best_direct)
            angle = perpendicular;
    }
    if (vd_scan.failed) return false;
    vd_apply_void_angle(t, me, angle, left, available, yaw);
    return true;
}

static bool vd_target_info(Ctx *ctx, jobject ent, VdTarget &t) {
    VdVec3 p = vd_feet(ctx, ent, false);
    if (!vd_finite(p.x) || !vd_finite(p.y) || !vd_finite(p.z)) return false;
    t.id = java_get_entity_entity_id(J(ctx), ent);
    t.x = p.x; t.y = p.y; t.z = p.z;
    t.eye_height = is_sneaking(J(ctx), ent) ? 1.54 : 1.62;
    return true;
}
static bool vd_self_info(Ctx *ctx, VdSelf &me) {
    VdVec3 p = vd_feet(ctx, (jobject)ctx->player, true);
    if (!vd_finite(p.x) || !vd_finite(p.z)) return false;
    me.x = p.x; me.z = p.z;
    me.look_yaw = get_entity_rotation(J(ctx), (jobject)ctx->player).yaw;
    return vd_finite(me.look_yaw);
}

// YJSUvq: void along your look within 2 blocks of the target (4: Knockback stick) -> it goes in anyway
static bool vd_void_behind_target(Ctx *ctx, jobject ent) {
    VdTarget t; VdSelf me;
    if (!vd_target_info(ctx, ent, t) || !vd_self_info(ctx, me)) return false;
    const double range = vd_holds_knockback_stick(ctx) ? 4.0 : 2.0;
    if (!vd_scan_begin(ctx, t.y)) return false;
    bool r = vd_count_void_samples_along_angle(t, vd_perpendicular_yaw_radians(me), range) > 0;
    if (vd_scan.failed) r = false;
    vd_scan_end();
    return r;
}

// shouldAbortVoidDisplacement with its 4-tick cache: true = do not displace; sets the three outputs like Jade's
// fields (they persist between calls otherwise)
static bool vd_abort_void(Ctx *ctx, jobject ent, bool &left, bool &available, float &yaw) {
    VdTarget t; VdSelf me;
    if (!vd_target_info(ctx, ent, t) || !vd_self_info(ctx, me)) return false;
    if (vd_void_cache.valid && t.id == vd_void_cache.entity_id && vd_tick - vd_void_cache.tick <= 4) {
        const double dx = t.x - vd_void_cache.x, dy = t.y - vd_void_cache.y, dz = t.z - vd_void_cache.z;
        const double mx = me.x - vd_void_cache.me_x, mz = me.z - vd_void_cache.me_z;
        if (dx * dx + dy * dy + dz * dz <= 0.12249999999999998 && mx * mx + mz * mz <= 0.25) {
            left = vd_void_cache.displace_left;
            available = vd_void_cache.available;
            yaw = vd_void_cache.yaw;
            vd_jit_lo = vd_void_cache.jit_lo;
            vd_jit_hi = vd_void_cache.jit_hi;
            if (!vd_void_cache.scan_succeeded && !vd_void_cache.abort) left = true;
            return vd_void_cache.abort;
        }
    }
    if (!vd_scan_begin(ctx, t.y)) return true;   // cannot scan: no displace this time
    vd_jit_lo = vd_jit_hi = VD_JITTER;   // the line scans' yaws keep the full jitter; the sim narrows it
    bool abort = vd_target_surrounded_by_void(t, me, left, available, yaw);
    bool scanned = false;
    if (!abort && !vd_scan.failed) {
        // the hit simulated first (walls, roofs and the landing are in it): a look that drops the target with this
        // one hit wins. Otherwise OpenJade's line scan: the direction (any, up to a 180 degree turn) with the most
        // void within 12 blocks before a wall at feet / mid / eye height, so the hits keep pushing the target to a
        // void that is too far for one hit. Its void only counts in front of the first wall, and its fallback only
        // aims at an open spot, so it never turns the hit into blocks.
        const bool had_angle = available;   // no ground under the target: its open side was already picked
        vd_sim_ran = false;
        scanned = vd_simulated_void_yaw(ctx, t, me, left, available, yaw);
        if (!scanned && !vd_scan.failed) scanned = vd_find_best_void_angle(t, me, left, available, yaw);
        if (!scanned) {
            left = true;
            // nothing found a clear way to the void: no blind 90 degree turn into whatever is beside the target
            if (!had_angle) { available = false; abort = true; }
        }
    }
    const bool failed = vd_scan.failed;
    const int columns = vd_col_count, tops = vd_scan.tops, reads = vd_scan.traces;
    vd_scan_end();
    if (failed) {   // the world could not be read well enough: no displace, nothing cached
        available = false;
        static int failed_logs;
        if (failed_logs++ < 5) (void)0;
        return true;
    }
    static int scan_logs;
    if (scan_logs++ < 12)
        (void)0;
    vd_void_cache.valid = true;
    vd_void_cache.entity_id = t.id;
    vd_void_cache.tick = vd_tick;
    vd_void_cache.x = t.x; vd_void_cache.y = t.y; vd_void_cache.z = t.z;
    vd_void_cache.me_x = me.x; vd_void_cache.me_z = me.z;
    vd_void_cache.abort = abort;
    vd_void_cache.scan_succeeded = scanned;
    vd_void_cache.displace_left = left;
    vd_void_cache.available = available;
    vd_void_cache.yaw = yaw;
    vd_void_cache.jit_lo = vd_jit_lo;
    vd_void_cache.jit_hi = vd_jit_hi;
    return abort;
}

// CanStartDisplacing (with a found target)
static bool vd_can_start_displacing(Ctx *ctx, jobject target) {
    if (vd_screen_open(ctx)) return false;
    if (!vd_item_conditions_met(ctx) || (void_displace_stop_when_breaking.value && vd_breaking_block(ctx))) return false;
    if (vd_void_behind_target(ctx, target)) return false;
    // a turn only helps a hit with knockback: a Knockback item, or a sprint
    return vd_holds_knockback_item(ctx) || (vd_movement_key_held(ctx) && vd_sprinting(ctx));
}

// the silent turn to `yaw` (only the yaw: the pitch stays the player's own), sent with this tick's movement packet
static bool vd_turn(Ctx *ctx, float yaw) {
    if (!vd_finite(yaw) || !update_rotation_priority_peak(VD_ROTATION_PRIORITY)) return false;
    VdRot cur = get_entity_rotation(J(ctx), (jobject)ctx->player);
    if (!vd_finite(cur.yaw) || !vd_finite(cur.pitch)) return false;
    vd_before = cur;
    apply_player_rotation(ctx, true, 0, 0, cur);
    apply_silent_rotation(VdRot{wrap_angle(yaw - cur.yaw), 0.0f});
    set_rotation_active(ctx->jvm, ctx->player, false);
    vd_turned_this_tick = 1;
    vd_turn_yaw = yaw;
    vd_refresh_stage = 0;
    if (vd_turns++ < 3)
        (void)0;
    return true;
}

// ---- Show direction: the last redirected hit's predicted direction, shown for 1.5 s, fading over the last 0.5 s ----
static const double VD_DIR_SHOW = 1.5, VD_DIR_FADE = 0.5;
static struct {
    float x, y, z;   // the target's feet when hit
    float yaw;       // the flight's horizontal direction, Minecraft yaw degrees
    bool into_void;
} vd_dir;
static double vd_dir_time;   // time_now() when published; 0 = none

// PredictPath: the target's flight for the look just sent (its hit follows next tick), same simulation as the scan
static void vd_publish_direction(Ctx *ctx, jobject target, float yaw) {
    if (!void_displace_show_direction.value || !target) return;
    VdTarget t; VdSelf me;
    if (!vd_target_info(ctx, target, t) || !vd_self_info(ctx, me)) return;
    me.look_yaw = vd_before.yaw;   // the last sent look before the turn
    if (!vd_scan_begin(ctx, t.y)) return;
    VdSimInput in;
    VdTrace trace;
    __builtin_memset(&trace, 0, sizeof trace);
    if (vd_sim_input(ctx, t, me, in)) vd_drops_into_void(in, yaw, &trace);
    const bool failed = vd_scan.failed;
    vd_scan_end();
    if (failed || trace.count <= 0) return;
    // the way the flight goes; a flight too short to tell (a wall right behind) points along the turned look
    const double dx = (double)trace.x1 - trace.x0, dz = (double)trace.z1 - trace.z0;
    float dir = yaw;
    if (dx * dx + dz * dz > 0.05 * 0.05) dir = (float)(libc_atan2(-dx, dz) * 180.0 / VD_PI);
    if (!vd_finite(dir) || !vd_finite(trace.x0) || !vd_finite(trace.y0) || !vd_finite(trace.z0)) return;
    vd_dir.x = trace.x0; vd_dir.y = trace.y0; vd_dir.z = trace.z0;
    vd_dir.yaw = dir;
    vd_dir.into_void = trace.outcome == VD_OUT_VOID;
    vd_dir_time = time_now();
}

// =====================================================================================================
// handlers
// =====================================================================================================
// the look back to where it was before the turn (sent with the next movement packet)
static void vd_restore(Ctx *ctx) {
    if (!update_rotation_priority_peak(VD_ROTATION_PRIORITY)) return;
    VdRot now = get_entity_rotation(J(ctx), (jobject)ctx->player);
    VdRot d = rot_add(now, get_silent_rotation_offset());
    apply_silent_rotation(rot_sub(vd_before, d));
    set_rotation_active(ctx->jvm, ctx->player, false);
}

// sprint refresh, second tick: the same turned yaw again (the pitch stays where it is)
static void vd_reapply_turn(Ctx *ctx) {
    if (!update_rotation_priority_peak(VD_ROTATION_PRIORITY)) return;
    VdRot now = get_entity_rotation(J(ctx), (jobject)ctx->player);
    VdRot d = rot_add(now, get_silent_rotation_offset());
    if (!vd_finite(d.yaw)) return;
    apply_silent_rotation(VdRot{wrap_angle(vd_turn_yaw - d.yaw), 0.0f});
    set_rotation_active(ctx->jvm, ctx->player, false);
}

// kd_void.cpp: a turn applied this tick still waits for its restore (late tick)
extern "C" bool void_displace_turn_outstanding() { return vd_turned_this_tick != 0; }
// kd_void.cpp: Void is selected again; forget the per-tick state left from when it was last selected
// (an outstanding turn is kept: its restore still runs)
extern "C" void void_displace_on_selected() {
    vd_reset();
    vd_turned_last_tick = vd_press_pending = 0;
    vd_server_sprint_fresh = true;
    vd_last_tick_sprint = false;
    vd_held_tick = -0x7fffffff;
}

extern "C" void void_displace_on_toggle(void *event) {
    VdToggleHook *hook = (VdToggleHook *)event;
    // Void is a Direction of Knockback Displace (kd_void.cpp); the standalone descriptor is kept for reference
    if (!hook || (hook->descriptor != (void *)&void_displace_module && hook->descriptor != (void *)&knockback_displace_module_descriptor)) return;
    // switched off with a turn still out (its late tick will not run): put the look back now
    if (vd_turned_this_tick && vd_ctx_ok(hook->ctx) && hook->ctx->in_game) {
        vd_restore(hook->ctx);
        vd_clear_exception(hook->ctx);
    }
    vd_reset();
    vd_turned_this_tick = vd_turned_last_tick = vd_press_pending = 0;
    vd_server_sprint_fresh = true;
    vd_last_tick_sprint = false;
    vd_dir_time = 0.0;
}

extern "C" void void_displace_reset_world();
extern "C" bool world_event_is_new_world(void *event, void **weak_slot);
static void *vd_world_weak;
// slot 20 also fires on every block/chunk change: reset only when the world object really changed
extern "C" void void_displace_on_world_change(void *event) {
    if (world_event_is_new_world(event, &vd_world_weak)) void_displace_reset_world();
}

extern "C" void void_displace_reset_world() {
    vd_reset();
    vd_turned_this_tick = vd_turned_last_tick = vd_press_pending = 0;
    vd_server_sprint_fresh = true;
    vd_last_tick_sprint = false;
    vd_held_tick = -0x7fffffff;
    vd_dir_time = 0.0;
}

// no movement fix while the turn is out (the keys keep moving along the turned look, as OpenJade's turn does)
extern "C" void void_displace_on_rotation(void *event) {
    char *h = (char *)event;
    if (!h) return;
    if (vd_turned_this_tick || vd_turned_last_tick) h[9] = 0;
}

// every attack decision (manual presses, Auto Clicker): Normal mode turns the hit toward the void
extern "C" void void_displace_on_attack(void *event) {
    VdAttackHook *hook = (VdAttackHook *)event;
    if (!hook || hook->phase != 1) return;
    Ctx *ctx = hook->ctx;
    if (!vd_ctx_ok(ctx) || !ctx->in_game) return;
    if (hook->handled) return;                     // another module took this click
    vd_held_tick = -0x7fffffff;                    // read the held item again for this decision
    vd_attack_press_tick = vd_tick;                // onMouse: button 0 down
    if (vd_press_pending) { vd_press_pending = 0; return; }   // our delayed click: it goes out as is
    if (vd_turned_this_tick) { hook->handled = 1; return; }  // one click per turn
    if (vd_blatant_mode()) {
        // Stitch OnClickMouse (Blatant): Blatant presses its own hits on the turned look. Another click (a manual
        // press, Auto Clicker) while it displaces and the target can take a hit would land on the unturned look
        // first, so it is held back then; inside the target's hurt immunity it passes (it cannot land anyway).
        if (vd_prev_mode != void_displace_mode.value) return;   // the machine state is from the other mode
        vd_sync_attack_clock(ctx);
        if (vd_displacing && vd_damage_window_open()) hook->handled = 1;
        return;
    }
    // Normal: the tick our held-back click is pressed, other clicks are cancelled (Stitch: a click in the
    // simulated-click tick is cancelled), so one attack goes out per turn
    if (vd_turned_last_tick) { hook->handled = 1; return; }
    if (vd_prev_mode != void_displace_mode.value) vd_reset();
    if (time_now() < vd_cooldown_until) return;
    vd_sync_attack_clock(ctx);
    if (!vd_damage_window_open() || timer_range_is_delay_pending()) return;   // the server would drop the hit
    JNIEnv *env = J(ctx)->env;
    auto t = slinky_jni(env);
    if (t->PushLocalFrame(env, 32) != 0) { if (t->ExceptionCheck(env)) t->ExceptionClear(env); return; }
    jobject target = vd_crosshair_target(ctx);
    bool turned = false;
    if (target && vd_can_start_displacing(ctx, target)) {
        bool left = vd_left, available = false;
        float void_yaw = 0.0f;
        if (!vd_abort_void(ctx, target, left, available, void_yaw)) {
            vd_left = left;
            vd_holds_kb = vd_holds_knockback_item(ctx);
            const float look = get_entity_rotation(J(ctx), (jobject)ctx->player).yaw;
            float yaw = available ? void_yaw : look + (left ? -90.0f : 90.0f);
            // Jitter: +-10, kept inside the looks that still drop the target (vd_find_void_yaw)
            const float jit_lo = available ? vd_jit_lo : VD_JITTER, jit_hi = available ? vd_jit_hi : VD_JITTER;
            yaw += random_rotation(rot_make_floats(-jit_lo, jit_hi));
            if (vd_turn(ctx, yaw)) {
                turned = true;
                if (vd_needs_sprint_refresh(ctx, vd_holds_kb)) vd_refresh_stage = 1;
                vd_publish_direction(ctx, target, yaw);
                vd_displacing = vd_clicking = true;
                vd_strafe_queued = false;
                const float delay_ms = void_displace_cooldown.value > 0.0f ? void_displace_cooldown.value : 0.0f;
                vd_cooldown_until = time_now() + (double)delay_ms / 1000.0;
            }
        }
    }
    if (t->ExceptionCheck(env)) t->ExceptionClear(env);
    t->PopLocalFrame(env, 0);
    if (turned) hook->handled = 1;                 // held back: it goes out after the turned movement packet
}

// one machine step per game tick, before the movement packet: Blatant turns every other tick while attacking
extern "C" void void_displace_on_player_update(void *event) {
    Hook *hook = (Hook *)event;
    if (!hook) return;
    Ctx *ctx = hook->ctx;
    ++vd_tick;
    vd_held_tick = -0x7fffffff;
    if (!vd_ctx_ok(ctx) || !ctx->in_game) {
        vd_displacing = vd_clicking = vd_strafe_queued = vd_em1 = false;
        return;
    }
    if (vd_prev_mode != void_displace_mode.value) vd_reset();
    vd_sync_attack_clock(ctx);
    if (!vd_blatant_mode()) {
        // Normal: the turn (if any) was applied by this tick's click
        if (!vd_turned_this_tick) vd_displacing = vd_clicking = vd_em1 = false;
        return;
    }
    if (vd_turned_this_tick) return;   // a turn is already out this tick
    JNIEnv *env = J(ctx)->env;
    auto t = slinky_jni(env);
    if (t->PushLocalFrame(env, 64) != 0) { if (t->ExceptionCheck(env)) t->ExceptionClear(env); return; }
    do {
        if (!vd_item_conditions_met(ctx) || (void_displace_stop_when_breaking.value && vd_breaking_block(ctx))) {
            vd_displacing = vd_clicking = vd_strafe_queued = vd_em1 = false;
            break;
        }
        const bool tapped = vd_attack_press_tick >= vd_tick - 1;
        const bool attacking = !vd_screen_open(ctx) && (void_displace_only_on_tap.value ? tapped : (vd_attack_key_held(ctx) || tapped));
        jobject target = 0;
        if (attacking && !timer_range_is_delay_pending()) {
            target = vd_crosshair_target(ctx);
            if (!target) target = vd_nearest_target(ctx);
        }
        const bool knockback_item = vd_holds_knockback_item(ctx);
        vd_displacing = target && (knockback_item || (vd_movement_key_held(ctx) && vd_sprinting(ctx)));
        if (!vd_displacing) {
            vd_clicking = vd_strafe_queued = vd_em1 = false;
            break;
        }
        bool left = vd_left, available = false;
        float void_yaw = 0.0f;
        if (vd_abort_void(ctx, target, left, available, void_yaw)) {
            vd_displacing = vd_clicking = vd_strafe_queued = vd_em1 = false;
            break;
        }
        vd_left = left;
        vd_holds_kb = knockback_item;
        // XKIVa: forget targets that left, died or are dying
        for (int i = 0; i < 16; i++) {
            if (!vd_blatant[i].used) continue;
            jobject e = java_call_world_get_entity_by_id(J(ctx), ctx->world, vd_blatant[i].id);
            bool alive = e && !java_get_entity_is_dead(J(ctx), e) && java_call_entity_living_base_get_health(J(ctx), e) > 0.0f;
            if (e) t->DeleteLocalRef(env, e);
            if (!alive) vd_blatant[i].used = 0;
        }
        vd_clicking = !vd_clicking;
        if (vd_clicking) {
            // EhhY: the per-target click window (10 ticks from the first click)
            const int id = java_get_entity_entity_id(J(ctx), target);
            int slot = -1, free_slot = -1;
            for (int i = 0; i < 16; i++) {
                if (vd_blatant[i].used && vd_blatant[i].id == id) { slot = i; break; }
                if (!vd_blatant[i].used && free_slot < 0) free_slot = i;
            }
            bool allows = true;
            if (slot >= 0 && vd_tick - vd_blatant[slot].tick < VD_BLATANT_WINDOW_TICKS) {
                const int delay_ms = (int)void_displace_blatant_delay.value;
                const int delay_ticks = (delay_ms + 49) / 50;
                if (delay_ticks > 0) allows = vd_tick - vd_blatant[slot].tick >= delay_ticks;
            } else {
                if (slot < 0) slot = free_slot >= 0 ? free_slot : 0;
                vd_blatant[slot].used = 1;
                vd_blatant[slot].id = id;
                vd_blatant[slot].tick = vd_tick;
            }
            if (!allows) {
                vd_clicking = vd_strafe_queued = vd_em1 = false;
                break;
            }
        }
        vd_em1 = vd_clicking;
        if (!vd_clicking) break;   // the strafe tick (the click of the last turn went out this tick)
        const float look = get_entity_rotation(J(ctx), (jobject)ctx->player).yaw;
        // the attack queued in the late tick goes out before the restoring packet, i.e. with this turned look, and
        // a sprint's knockback follows the look exactly like the enchantment's: no turning around without the item
        const float yaw = available ? void_yaw : look + (left ? -90.0f : 90.0f);
        if (!vd_turn(ctx, yaw)) {
            vd_clicking = vd_em1 = false;
        } else {
            // sprint refresh: this turn stays out one more tick (the next step is skipped while it is out)
            if (vd_needs_sprint_refresh(ctx, knockback_item)) vd_refresh_stage = 1;
            vd_publish_direction(ctx, target, yaw);
        }
    } while (false);
    if (t->ExceptionCheck(env)) t->ExceptionClear(env);
    t->PopLocalFrame(env, 0);
}

// onMoveStateUpdate: forward 1 on the turn tick without a Knockback item (keeps the sprint), then the displace
// side's strafe on the next tick (Blatant)
// the strafe Slinky's movement fix (pack_flags) gives the held keys for the turned look
static float vd_fixed_strafe(Ctx *ctx) {
    int fwd = (vd_key(ctx, 1) ? 1 : 0) - (vd_key(ctx, 2) ? 1 : 0);
    int str = (vd_key(ctx, 3) ? 1 : 0) - (vd_key(ctx, 4) ? 1 : 0);
    if (fwd == 0 && str == 0) return 0.0f;
    int dir;
    if (fwd == 0) dir = str == 1 ? 2 : (str == -1 ? 6 : 0);
    else if (fwd == -1) dir = 5 - (str + 1);
    else if (str == 0) dir = 0;
    else dir = str == 1 ? 1 : (str == -1 ? 7 : 0);
    const float delta = wrap_angle(get_entity_rotation(J(ctx), (jobject)ctx->player).yaw - vd_before.yaw);
    if (!vd_finite(delta)) return 0.0f;
    const unsigned short mv = gl_vertex_state_octant_bytes[((int)libc_roundf(delta / divisor_45) + dir) & 7];
    const unsigned hi = mv >> 8;
    return hi == 1 ? 1.0f : (hi == 0xff ? -1.0f : 0.0f);
}

extern "C" void void_displace_on_movement_input(void *event) {
    VdMoveHook *hook = (VdMoveHook *)event;
    if (!hook) return;
    Ctx *ctx = hook->ctx;
    if (!vd_ctx_ok(ctx)) return;
    // sprint refresh (this hook is moveFlying: after onLivingUpdate's sprint checks, before the movement packet, so
    // the flag set here is what the packet reports), as Knockback Displace's own directions
    if (vd_turned_this_tick && vd_refresh_stage == 1) {
        if (vd_sprinting(ctx)) java_call_entity_set_sprinting(J(ctx), ctx->player, false);   // STOP with the turned packet
        hook->forward = 0.0f;   // Stitch: no forward on the stop tick
        if (vd_movement_key_held(ctx)) hook->strafe = vd_fixed_strafe(ctx) * 0.98f;
        vd_strafe_queued = false;
        return;
    }
    if (vd_turned_this_tick && vd_refresh_stage == 2 && !vd_sprinting(ctx) && vd_key(ctx, 1))
        java_call_entity_set_sprinting(J(ctx), ctx->player, true);                            // START with the turned packet
    if (!vd_displacing) {
        vd_strafe_queued = false;
    } else if (vd_strafe_queued && !vd_clicking) {
        vd_strafe_queued = false;
        hook->strafe = vd_left ? -0.98f : 0.98f;
    } else if (vd_clicking && !vd_holds_kb && vd_movement_key_held(ctx)) {
        // Stitch: the shared movement fix maps the held keys onto the turned look (its strafe stays), then
        // forward 1 on top. The forward key itself is left alone so the sprint survives onLivingUpdate, as
        // Stitch's forward 1 (written before the sprint check) keeps it.
        hook->strafe = vd_fixed_strafe(ctx) * 0.98f;
        hook->forward = 0.98f;
        vd_strafe_queued = true;
    }
}

// after the movement packet: restore the look and queue the attack press; the next tick's clickMouse sends the
// attack before the packet that restores the look on the server
extern "C" void void_displace_on_late_tick(void *event) {
    Hook *hook = (Hook *)event;
    if (!hook) return;
    Ctx *ctx = hook->ctx;
    vd_press_pending = 0;
    const bool live = vd_ctx_ok(ctx) && ctx->in_game;
    if (live) {
        // the sprint flag a tick ends with is what its movement packet told the server: off then on = a fresh START
        const bool sprint_now = vd_sprinting(ctx);
        if (sprint_now && !vd_last_tick_sprint) vd_server_sprint_fresh = true;
        vd_last_tick_sprint = sprint_now;
    }
    if (vd_turned_this_tick && live && vd_refresh_stage == 1) {
        // sprint refresh: the STOP went out with the turn; keep the turn one more tick for the START, press after it
        vd_refresh_stage = 2;
        vd_reapply_turn(ctx);
        vd_clear_exception(ctx);
        return;
    }
    vd_refresh_stage = 0;
    if (vd_turned_this_tick && live) {
        vd_restore(ctx);
        if (!vd_screen_open(ctx)) {
            jobject gs = get_game_settings(J(ctx), ctx->minecraft);
            jobject attack = gs ? java_get_game_settings_attack_key(J(ctx), gs) : 0;
            if (attack) {
                java_set_minecraft_left_click_counter(J(ctx), ctx->minecraft, 0);
                java_increment_key_binding_press_time(J(ctx), attack);
                vd_press_pending = 1;
            }
        }
        vd_clear_exception(ctx);
    }
    vd_turned_last_tick = vd_turned_this_tick;
    vd_turned_this_tick = 0;
}

// ---- Show direction drawing (EV_RENDER_WORLD; the engine has set up blending, line smoothing, no texture, no depth
// test; the modelview is at the camera) ----
// The Pointers module's dart (gl_array_xy_float2 + gl_array_color5 fill + gl_array_color6 black outline, the same
// calls pointers_render makes), laid flat on the ground just ahead of the target's feet, tip along the flight.
struct VdRenderEvt { long long type; VdVec3 cam; Ctx *ctx; float partial; };
extern "C" void (**ptr_to_pGlPushMatrix)();
extern "C" void (**ptr_to_pGlPopMatrix)();
extern "C" void (**ptr_to_pGlTranslatef)(float, float, float);
extern "C" void (**ptr_to_pGlRotatef)(float, float, float, float);
extern "C" void (**ptr_to_pGlScalef)(float, float, float);
extern "C" void (**ptr_to_pGlLineWidth)(float);
extern "C" void (**ptr_to_pGlColor4f)(float, float, float, float);
extern "C" void (**ptr_to_pGlEnable)(unsigned);
extern "C" void (**ptr_to_pGlDisable)(unsigned);
extern "C" void (**ptr_to_pGlVertexPointer)(int, unsigned, int, const void *);
extern "C" void (**ptr_to_pGlEnableClientState)(unsigned);
extern "C" void (**ptr_to_pGlDisableClientState)(unsigned);
extern "C" void (**ptr_to_pGlDrawElements)(int, int, int, const void *);
extern "C" float gui_accent_color_setting_field_0x8, gui_accent_color_setting_field_0xc, gui_accent_color_setting_field_0x10;
FN(void, gl_array_xy_float2, ());
FN(void, gl_array_color5, ());
FN(void, gl_array_color6, ());
FN(void, disable_vertex_array_state, ());

static const float VD_DIR_LIFT = 0.05f;    // just above the block top
static const float VD_DIR_SIZE = 0.4f;     // the dart is 2 x 2 units: 0.8 blocks long and wide
static const float VD_DIR_AHEAD = 0.75f;   // its centre this far from the feet along the flight

template <class T> static inline bool vd_gl_ok(T **cell) { return cell && *cell; }

extern "C" void void_displace_on_render_world(void *event) {
    VdRenderEvt *e = (VdRenderEvt *)event;
    if (!e || !void_displace_show_direction.value || vd_dir_time == 0.0) return;
    if (!vd_gl_ok(ptr_to_pGlPushMatrix) || !vd_gl_ok(ptr_to_pGlPopMatrix) || !vd_gl_ok(ptr_to_pGlTranslatef) ||
        !vd_gl_ok(ptr_to_pGlRotatef) || !vd_gl_ok(ptr_to_pGlScalef) || !vd_gl_ok(ptr_to_pGlLineWidth) ||
        !vd_gl_ok(ptr_to_pGlColor4f) || !vd_gl_ok(ptr_to_pGlEnable) || !vd_gl_ok(ptr_to_pGlDisable) ||
        !vd_gl_ok(ptr_to_pGlVertexPointer) || !vd_gl_ok(ptr_to_pGlEnableClientState) ||
        !vd_gl_ok(ptr_to_pGlDisableClientState) || !vd_gl_ok(ptr_to_pGlDrawElements))
        return;
    const double age = time_now() - vd_dir_time;
    if (age < 0.0 || age >= VD_DIR_SHOW) return;
    float alpha = 1.0f;
    if (age > VD_DIR_SHOW - VD_DIR_FADE) alpha = (float)((VD_DIR_SHOW - age) / VD_DIR_FADE);
    if (alpha <= 0.0f) return;
    const VdVec3 cam = e->cam;
    if (!vd_finite(cam.x) || !vd_finite(cam.y) || !vd_finite(cam.z)) return;
    float r = gui_accent_color_setting_field_0x8, g = gui_accent_color_setting_field_0xc, b = gui_accent_color_setting_field_0x10;
    if (vd_dir.into_void) { r = 0.94f; g = 0.30f; b = 0.30f; }   // over the void edge: the theme's negative red

    const double rad = vd_dir.yaw * VD_PI / 180.0;
    const double cx = vd_dir.x - vd_sin(rad) * VD_DIR_AHEAD, cz = vd_dir.z + vd_cos(rad) * VD_DIR_AHEAD;
    (*ptr_to_pGlPushMatrix)();
    (*ptr_to_pGlTranslatef)((float)(cx - cam.x), (float)(vd_dir.y + VD_DIR_LIFT - cam.y), (float)(cz - cam.z));
    // the dart's tip is at -y: lay it on the ground (-y -> -z), then turn -z to the yaw's direction (-sin, cos)
    (*ptr_to_pGlRotatef)(180.0f - vd_dir.yaw, 0.0f, 1.0f, 0.0f);
    (*ptr_to_pGlRotatef)(90.0f, 1.0f, 0.0f, 0.0f);
    (*ptr_to_pGlScalef)(VD_DIR_SIZE, VD_DIR_SIZE, VD_DIR_SIZE);
    (*ptr_to_pGlDisable)(0xb44);   // GL_CULL_FACE: seen from above or below (the engine re-enables it after the 3D pass)
    (*ptr_to_pGlLineWidth)(2.0f);
    if (aero_hud_on()) {
        aero_world_pointer_a(r, g, b, alpha);   // Frutiger Aero: the same glossy gel arrow as Pointers
    } else {
    gl_array_xy_float2();
    (*ptr_to_pGlColor4f)(r, g, b, 0.9f * alpha);
    gl_array_color5();
    (*ptr_to_pGlColor4f)(0.0f, 0.0f, 0.0f, alpha);
    gl_array_color6();
    disable_vertex_array_state();
    }
    (*ptr_to_pGlLineWidth)(1.0f);
    (*ptr_to_pGlPopMatrix)();
}
