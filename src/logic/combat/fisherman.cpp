// Fisherman - based on knockback_displace.cpp (src/logic/combat/knockback_displace.cpp, the OpenB4 Displace port).
// A separate copy (Knockback Displace keeps its own state and stays exactly as it is), trimmed to what Fisherman
// needs: the timing, the hits it acts on, the cooldown, the conditions, the turn as a server-side rotation with the
// movement fix, the restore and the delayed attack press are Knockback Displace's, line for line. Only the turn
// differs: it is always 180 degrees from the line to the target, so the hit's extra knockback (sprint, Knockback
// enchantment, along the attacker's yaw on a 1.8 server) points back at you and pulls the target in.
//
// Events (one game tick), as in Knockback Displace:
//   slot 14 EV_ATTACK (head of clickMouse, priority 1000): the click on a target is cancelled and the turn applied,
//                     so this tick's movement packet carries it
//   slot 18 EV_LATE_TICK (after the movement packet): one attack press, handled by the next clickMouse, before the
//                     packet that turns the look back
//   slot 13 EV_ROTATION (end of the tick, last): the turn is released (no rotation next tick)
//   pre-tick (slinky_pre_tick_mouse_over, src/logic/block/clutch_assist.cpp): a turn slot 13 did not release
//   slot 6  EV_RENDER_WORLD: Render arrow, the Pointers dart at the target along the predicted flight
//   slot 5 / 20: onDisable
// Dropped from Knockback Displace: the void scan (drop side, ray traces), Left / Right / Random sides, Auto / Manual
// angle. Fisherman stands down while Knockback Displace is on: both would take the same click and each one's
// delayed attack press would be taken by the other.
#include "slinky/newmod.h"

// ---- settings (src/modules/combat/fisherman.cpp) ----
extern "C" NumSetting fisherman_cooldown;             // "Cooldown" 0..1000 ms step 10, 500
extern "C" BoolSetting fisherman_only_knockback_items;
extern "C" BoolSetting fisherman_override_attacks;
extern "C" BoolSetting fisherman_players_only;
extern "C" BoolSetting fisherman_render_arrow;
extern "C" BoolSetting fisherman_manual;
extern "C" BoolSetting fisherman_auto_clicker;
extern "C" ModDesc fisherman_module;
extern "C" ModDesc knockback_displace_module_descriptor;
extern "C" char auto_clicker_module_descriptor[];   // enabled flag at +0x14

// ---- engine types / helpers (as knockback_displace.cpp) ----
struct FmRot { float yaw, pitch; };
struct FmVec3 { double x, y, z; };
struct FmToggleEv { char padding_00[8]; Ctx *ctx; void *desc; unsigned char on; };
struct FmAttackEv { char padding_00[8]; Ctx *ctx; unsigned char phase; unsigned char cancel; };   // phase 1 = clickMouse
struct FmRotEv { int type; int padding_04; unsigned char on, move_fix, use_target, e; FmRot rot; };  // event 0xd
struct FmRenderEv { long long type; FmVec3 cam; Ctx *ctx; float partial; };

FN(bool, update_rotation_priority_peak, (unsigned v));
FN(void, apply_silent_rotation, (FmRot rotation));
FN(FmRot, get_silent_rotation_offset, ());
FN(void, apply_player_rotation, (Ctx *ctx, bool on, unsigned char moveFix, unsigned char useTarget, FmRot target));
FN(void, set_entity_rotation, (Jvm *jvm, jobject object, FmRot rotation));
FN(void, set_entity_prev_rotation, (Jvm *jvm, jobject object, FmRot rotation));
FN(FmRot, slinky_view_rotation, (Jvm *jvm, jobject player));
FN(double, time_now, ());
FN(jint, java_get_entity_entity_id, (Jvm *jvm, void *entity));
FN(FmVec3, java_get_entity_pos_x, (Jvm *jvm, jobject entity));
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
FN(jobject, java_get_minecraft_object_mouse_over, (Jvm *jvm, void *minecraft));
FN(jint, java_get_moving_object_position_type_ordinal, (Jvm *jvm, jobject moving_object_position));
FN(jobject, java_get_moving_object_position_entity_hit, (Jvm *jvm, void *moving_object_position));
FN(void *, java_jni_is_instance_of_entity_living_base, (Jvm *jvm, void *ent));
FN(void *, java_jni_is_instance_of_entity_player, (void *jvm, void *candidate));
FN(int, java_get_entity_living_base_hurt_time, (void *jvm, void *entity_living_base));
FN(bool, java_call_entity_is_sprinting, (Jvm *jvm, void *entity));
FN(jobject, get_local_player, (Jvm *jvm, void *minecraft));
extern "C" bool world_event_is_new_world(void *event, void **weak_slot);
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
}

// ---- constants (Knockback Displace's) ----
static const double FM_PI = 3.141592653589793;
static const unsigned FM_PRIORITY = 200;      // rotation priority: above Aim Assist 100, below Bridge Assist / Clutch
static const int HITTABLE_HURT_TIME = 3;      // OpenB4 SettingsModule "Hittable hurt time" default

// ---- state (Knockback Displace's fields without the side choice) ----
static double last_at;              // the last turn (seconds; 0 = never)
static int last_target_id;          // the target of the last accepted click (entity id)
static bool last_target_set;
static double dart_at;              // Render arrow: seconds; 0 = none
static double dart_x, dart_y, dart_z;
static float dart_yaw;              // the yaw the target flies along (base + turned knockback together)
static int hit_level;               // sprint (1) + the held item's Knockback level
static float flight_yaw;            // the predicted flight direction of this hit
static bool rotating;               // the turned look is on the player this tick (released in slot 13)
static bool press_queued;           // the attack press is due after this tick's movement packet
static bool own_press;              // the next clickMouse is our press: let it through untouched
static unsigned long long rng_state;
static void *world_weak;

static inline Jvm *JV(Ctx *ctx) { return (Jvm *)ctx->jvm; }
static inline bool in_world(Ctx *ctx) {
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
static float random_float(float lo, float hi) { return lo + (hi - lo) * (float)random_unit(); }
static inline double now_ms() { return time_now() * 1000.0; }

static void on_disable() {
    dart_at = 0.0;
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

// ---- canDisplace (Knockback Displace's, without the void scan) ----
static bool can_pull(Ctx *ctx, jobject entity, bool check_hurt_time, bool check_cooldown) {
    Jvm *jvm = JV(ctx);
    if (!entity || !java_jni_is_instance_of_entity_living_base(jvm, entity)) return false;
    if (check_hurt_time && java_get_entity_living_base_hurt_time(jvm, entity) > HITTABLE_HURT_TIME) return false;
    if (fisherman_players_only.value && !java_jni_is_instance_of_entity_player(jvm, entity)) return false;
    int n = knockback_modifier(ctx);
    bool sprinting = java_call_entity_is_sprinting(jvm, ctx->player);
    if (!sprinting && n == 0) return false;   // no extra knockback: nothing to turn
    hit_level = (sprinting ? 1 : 0) + n;
    if (fisherman_only_knockback_items.value && n == 0) return false;
    if (check_cooldown) {
        double d = now_ms() - last_at * 1000.0;
        if (d < 0) d = -d;
        if (d < (double)fisherman_cooldown.value - 20.0) return false;   // OpenB4: cooldown - 20 ms
    }
    last_target_id = java_get_entity_entity_id(jvm, entity);
    last_target_set = true;
    clear_exc(ctx);
    return true;
}

// ---- the knockback of a 1.8 hit (EntityLivingBase.knockBack + EntityPlayer.attackTargetEntityWithCurrentItem) ----
// Base: 0.4 horizontally, straight away from the attacker's position (the look does not matter). Extra: 0.5 per level
// (sprint + Knockback enchantment) along the attacker's yaw. Turned 180 from the away direction, the net push is
// E - B toward you: sprint only 0.1, Knockback I 0.1, Knockback I + sprint 0.6, Knockback II + sprint 1.1.
static const double KB_BASE = 0.4, KB_EXTRA = 0.5;
static double wrap180(double a) {
    while (a > 180.0) a -= 360.0;
    while (a < -180.0) a += 360.0;
    return a;
}
// the yaw from you to the target (MC yaw: direction (-sin, cos)); false without a target
static bool target_yaw(Ctx *ctx, double *yaw) {
    if (!last_target_set) return false;
    Jvm *jvm = JV(ctx);
    jobject e = java_call_world_get_entity_by_id(jvm, ctx->world, last_target_id);
    clear_exc(ctx);
    if (!e) return false;
    FmVec3 t = java_get_entity_pos_x(jvm, e);
    slinky_jni(jvm->env)->DeleteLocalRef(jvm->env, e);
    FmVec3 p = java_get_entity_pos_x(jvm, (jobject)ctx->player);
    clear_exc(ctx);
    double dx = t.x - p.x, dz = t.z - p.z;
    if (dx * dx + dz * dz < 1.0e-6) return false;
    *yaw = atan2(-dx, dz) * 180.0 / FM_PI;
    return true;
}

// ---- offset: the turn from the camera yaw ----
// The yaw that pushes the target straight away is the line from you to the target (ty); the pull yaw is ty + 180.
// The offset is that minus the camera yaw, wrapped to -180..180 (so the sent yaw stays next to the camera's), plus
// Knockback Displace's random +-5. Without a target position the line is the camera's own yaw.
static float offset(Ctx *ctx) {
    Jvm *jvm = JV(ctx);
    FmRot cam = slinky_view_rotation(jvm, (jobject)ctx->player);
    double ty;
    if (!target_yaw(ctx, &ty)) ty = cam.yaw;
    float f = (float)wrap180(ty + 180.0 - cam.yaw);
    f += random_float(-5.0f, 5.0f);
    // the flight this gives: base along the line to the target, extra along the turned yaw
    double turn = wrap180(cam.yaw + f - ty) * FM_PI / 180.0;
    double e = KB_EXTRA * (double)(hit_level > 0 ? hit_level : 1);
    double away = KB_BASE + e * cos(turn), across = e * sin(turn);
    flight_yaw = (float)(ty + atan2(across, away) * 180.0 / FM_PI);
    return f;
}

// ---- the turn: camera yaw + offset(), camera pitch, as a server-side rotation (movement fix on) ----
static bool apply_turn(Ctx *ctx) {
    if (!update_rotation_priority_peak(FM_PRIORITY)) return false;   // a higher-priority rotation owns this tick
    Jvm *jvm = JV(ctx);
    FmRot cam = slinky_view_rotation(jvm, (jobject)ctx->player);
    FmRot r = {cam.yaw + offset(ctx), cam.pitch};
    apply_player_rotation(ctx, true, 1, 0, cam);
    FmRot off = get_silent_rotation_offset();
    if (off.yaw != 0.0f || off.pitch != 0.0f) apply_silent_rotation(FmRot{-off.yaw, -off.pitch});
    set_entity_rotation(jvm, (jobject)ctx->player, r);
    set_entity_prev_rotation(jvm, (jobject)ctx->player, r);
    clear_exc(ctx);
    rotating = true;
    if (fisherman_render_arrow.value && last_target_set) {   // where this hit sends the target
        jobject t = java_call_world_get_entity_by_id(jvm, ctx->world, last_target_id);
        clear_exc(ctx);
        if (t) {
            FmVec3 pos = java_get_entity_pos_x(jvm, t);
            slinky_jni(jvm->env)->DeleteLocalRef(jvm->env, t);
            dart_x = pos.x; dart_y = pos.y; dart_z = pos.z;
            dart_yaw = flight_yaw;
            dart_at = time_now();
        }
    }
    return true;
}

static void trigger(Ctx *ctx) {
    last_at = time_now();
    if (apply_turn(ctx)) press_queued = true;   // the attack press goes out with the turn
}

static bool auto_clicker_clicking(Ctx *ctx) {   // Auto Clicker is pressing for the held button
    if (auto_clicker_module_descriptor[0x14] != 1) return false;
    jobject gs = get_game_settings(JV(ctx), ctx->minecraft);
    jobject attack = gs ? java_get_game_settings_attack_key(JV(ctx), gs) : 0;
    return attack && is_key_down(JV(ctx), attack);
}

// slot 14 (head of clickMouse; priority 1000): the click (button 0 down)
extern "C" void fisherman_on_attack(void *event) {
    FmAttackEv *e = (FmAttackEv *)event;
    if (!e || e->phase != 1) return;
    if (own_press) { own_press = false; return; }   // our own press: no second turn
    if (e->cancel) return;                          // another module took this click
    if (knockback_displace_module_descriptor.enabled == 1) return;   // Knockback Displace owns the hit-time turn
    Ctx *ctx = e->ctx;
    if (!in_world(ctx) || !ctx->in_game) return;
    if (!fisherman_auto_clicker.value && auto_clicker_clicking(ctx)) return;
    if (!fisherman_manual.value) return;
    Jvm *jvm = JV(ctx);
    JNIEnv *env = jvm->env;
    auto t = slinky_jni(env);
    if (t->PushLocalFrame(env, 32) != 0) { if (t->ExceptionCheck(env)) t->ExceptionClear(env); return; }
    jobject entity = 0;
    jobject mop = java_get_minecraft_object_mouse_over(jvm, ctx->minecraft);
    if (mop && java_get_moving_object_position_type_ordinal(jvm, mop) == 2) entity = java_get_moving_object_position_entity_hit(jvm, mop);
    clear_exc(ctx);
    if (entity) {
        if (can_pull(ctx, entity, true, true)) {
            e->cancel = 1;
            trigger(ctx);
        } else if (fisherman_override_attacks.value && can_pull(ctx, entity, false, false)) {
            e->cancel = 1;
        }
    }
    clear_exc(ctx);
    t->PopLocalFrame(env, 0);
}

// slot 18: after this tick's movement packet (it carried the turn): one attack press
extern "C" void fisherman_on_late_tick(void *event) {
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

// slot 13 (end of the tick, priority -1000 = last): no rotation next tick, the camera's look goes out again
extern "C" void fisherman_on_rotation_update(void *event) {
    FmRotEv *e = (FmRotEv *)event;
    if (!e || !rotating) return;
    rotating = false;
    e->on = 0;
    e->move_fix = 0;
    e->use_target = 0;
}

// called from slinky_pre_tick_mouse_over (src/logic/block/clutch_assist.cpp) before getMouseOver: a turn that slot 13
// did not release (the tick ended early) gives the camera's look back here
extern "C" void fisherman_pre_tick(Jvm *jvm, void *minecraft) {
    if (fisherman_module.enabled != 1 || !rotating) return;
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
        FmRot cam = slinky_view_rotation(jvm, (jobject)ctx.player);
        apply_player_rotation(&ctx, true, 0, 0, cam);
        apply_player_rotation(&ctx, false, 0, 0, cam);
    }
    if (t->ExceptionCheck(env)) t->ExceptionClear(env);
    t->PopLocalFrame(env, 0);
}

// slot 5: onDisable (and a clean start on enable)
extern "C" void fisherman_on_toggle(void *event) {
    FmToggleEv *e = (FmToggleEv *)event;
    if (!e || e->desc != (void *)&fisherman_module) return;
    on_disable();
}

// slot 20: the local player joined a new world -> onDisable
extern "C" void fisherman_on_world_change(void *event) {
    if (world_event_is_new_world(event, &world_weak)) on_disable();
}

// ---- Render arrow: Knockback Displace's dart (the Pointers module's), flat on the ground just ahead of the
// target's feet, tip along the predicted flight; 1.5 s, the last 0.5 s fading; the accent colour ----
template <class T> static inline bool gl_ok(T **cell) { return cell && *cell; }
static void draw_dart(FmRenderEv *ev) {
    if (!fisherman_render_arrow.value || dart_at == 0.0) return;
    if (!gl_ok(ptr_to_pGlScalef) || !gl_ok(ptr_to_pGlDrawElements) || !gl_ok(ptr_to_pGlEnableClientState) ||
        !gl_ok(ptr_to_pGlDisableClientState) || !gl_ok(ptr_to_pGlVertexPointer))
        return;
    double age = time_now() - dart_at;
    if (age < 0.0 || age >= 1.5) return;
    float alpha = age > 1.0 ? (float)((1.5 - age) / 0.5) : 1.0f;
    float r = gui_accent_color_setting_field_0x8, g = gui_accent_color_setting_field_0xc, b = gui_accent_color_setting_field_0x10;
    double rad = dart_yaw * FM_PI / 180.0;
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
        aero_world_pointer_a(r, g, b, alpha);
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

extern "C" void fisherman_on_render_world(void *event) {
    FmRenderEv *ev = (FmRenderEv *)event;
    if (!ev || !ev->ctx || !ev->ctx->in_game) return;
    if (gl_ok(ptr_to_pGlPushMatrix) && gl_ok(ptr_to_pGlPopMatrix) && gl_ok(ptr_to_pGlTranslatef) && gl_ok(ptr_to_pGlRotatef) &&
        gl_ok(ptr_to_pGlLineWidth) && gl_ok(ptr_to_pGlColor4f) && gl_ok(ptr_to_pGlEnable) && gl_ok(ptr_to_pGlDisable))
        draw_dart(ev);
}
