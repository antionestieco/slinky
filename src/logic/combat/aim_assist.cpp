// Aim Assist - picks a target and turns the view towards a randomised point on it.
//   0x2b5b0 disable: drop the cached global ref   0x2b610 input flags
//   0x2b630 tick: choose / keep the target and its aim point
//   0x2b200 frame: turn towards the interpolated aim point
//   0x2bf40 apply one frame of rotation (deadzone, speed, randomisation, mouse gating)
//   0x2c3b0 test one entity, updating the best-so-far scores
// Changes over the original:
//   - "Not behind blocks" aims around blocks: a blocked aim point is replaced by a visible point of the hitbox
//     (aim_assist_visible_aim); only a target with no visible point is skipped.
//   - Max horizontal / vertical speed snaps that axis like Lock on, in every mode (aim_assist_apply_frame_rotation).
//   - Sort by "Hurt time" ranks by how soon you can actually hit the target: the later of (its damage window opening
//     when a hit sent now reaches the server) and (your aim getting onto it at the current speed), ties by aim angle
//     (no per-tick random flicking between ties).
#include "slinky/engine.h"
#include "slinky/jids.h"
#include "slinky/newmod.h"

typedef float v4f __attribute__((vector_size(16), aligned(16)));
struct Vec3 { double x, y, z; };
struct Rot { float yaw, pitch; };
struct Box { Vec3 lo, hi; };
struct Range { float lo, hi; };
struct FrameEvt { char padding_00[8]; Ctx *ctx; float partial; int padding_14; double dt; };

struct EvHook { char padding_00[8]; Ctx *ctx; void *ev; unsigned char on; };

extern "C" char aim_assist_module_descriptor[];           // Aim Assist module descriptor
extern "C" unsigned char aim_assist_silent_move_correct_value;
extern "C" unsigned char aim_assist_has_target;
extern "C" void *aim_assist_cached_target_ref;            // cached target ref
extern "C" unsigned char aim_assist_aiming;    // aiming
extern "C" Vec3 aim_assist_previous_current_aim_point, aim_assist_previous_current_aim_point_second;    // previous / current aim point
extern "C" float aim_assist_mouse_movement_since_last_tick, aim_assist_mouse_movement_since_last_tick_second;   // mouse movement since the last tick
extern "C" int aim_assist_clicks_wait_before_aiming;              // clicks to wait before aiming
extern "C" char aim_assist_rng_states[], aim_assist_rng_states_second[], aim_assist_rng_states_third[], aim_assist_rng_states_fourth[], aim_assist_rng_states_fifth[];   // RNG states
extern "C" int aim_assist_mode;              // mode (1 clamp, 2 instant, 3 silent)
extern "C" unsigned char aim_assist_lock_on_vertical;    // lock on vertical
extern "C" unsigned char aim_assist_require_mouse_moved;    // require mouse moved
extern "C" unsigned char aim_assist_silent_ignore_manual_aim;    // silent: ignore manual aim
extern "C" unsigned char aim_assist_require_sprint;    // require sprint
extern "C" unsigned char aim_assist_require_mouse_pressed;    // require mouse pressed
extern "C" unsigned char aim_assist_disable_on_block_break;    // disable on block break
extern "C" unsigned char aim_assist_require_weapon;    // require weapon
extern "C" int aim_assist_mode_target;              // re-pick the target every tick
extern "C" unsigned char aim_assist_ignore_invisible;    // ignore invisible
extern "C" unsigned char aim_assist_allow_exceeding_fov;    // allow exceeding the fov
extern "C" unsigned char aim_assist_require_line_sight;    // require line of sight
extern "C" int aim_assist_sort_by_distance_health_hurt;              // sort by: distance, health, hurt time, fov
extern "C" float aim_assist_deadzone;            // deadzone
extern "C" float aim_assist_fov;            // fov
extern "C" float aim_assist_horizontal_vertical_speed, aim_assist_horizontal_vertical_speed_second;   // horizontal / vertical speed
extern "C" float aim_assist_near_distance;            // near distance
extern "C" float aim_assist_range;            // range
extern "C" float aim_assist_predict;            // predict
extern "C" float aim_assist_horizontal_vertical_hitbox_correction, aim_assist_horizontal_vertical_hitbox_correction_second;   // horizontal / vertical hitbox correction
extern "C" float aim_assist_aim_randomisation;            // aim randomisation
extern "C" const float threshold_10_in_aim_assist, chance_0_5_in_aim_assist, random_range_bound_40_in_aim_assist, random_range_bound_120, factor_5_in_aim_assist, half_in_aim_assist_a,
                       random_range_bound_0_9, random_range_bound_1_1, offset_10000, offset_20000;
extern "C" const double walk_period_5, minus_one, walk_period_1_in_aim_assist, walk_period_60, factor_0_1_in_aim_assist_b, tenth_in_aim_assist,
                        aim_assist_speed_divisor, tenth_in_aim_assist_a, factor_0_5_in_aim_assist, factor_0_9;
extern "C" const double aim_assist_jitter_scale[2];
extern "C" const v4f aim_assist_abs_mask;       // abs mask
extern "C" const v4f aim_assist_sign_mask;       // sign mask

FN(unsigned char, update_rotation_priority_peak, (int ms));
FN(unsigned char, is_silent_rotation_active, ());
FN(Rot, get_render_rotation, ());
FN(Rot, get_silent_rotation_offset, ());
FN(Rot, get_entity_rotation, (void *jvm, void *entity));
FN(Rot, rot_add, (Rot a, Rot b));
FN(Rot, rot_sub, (Rot a, Rot b));
FN(Rot, rot_scale, (Rot rotation, float k));
FN(float, rot_length, (Rot rotation));
FN(float, wrap_angle, (float deg));
FN(void, apply_silent_rotation, (Rot rotation));
FN(Vec3, java_get_entity_pos_x, (void *jvm, void *entity));
FN(Vec3, java_get_entity_prev_pos_x, (void *jvm, void *entity));
FN(unsigned char, java_variant, (void *jvm));
FN(Vec3, vec3_add_eye_height, (Vec3 v));
FN(Vec3, vec3_sub, (Vec3 a, Vec3 b));
FN(Vec3, vec3_add, (Vec3 a, Vec3 b));
FN(Vec3, vec3_scale, (Vec3 v, double k));
FN(Vec3, vec3_lerp, (Vec3 a, Vec3 b, double t));
FN(Rot, rot_look_at, (Vec3 from, Vec3 to));
FN(Range, rot_make_floats, (float lo, float hi));
FN(float, walk_update, (void *state, Range r, double d));
FN(float, limit_rotation_delta, (float lo, float hi, float v));
FN(unsigned char, random_chance, (float chance));
FN(unsigned char, java_call_entity_is_sprinting, (void *jvm, void *entity));
FN(unsigned char, vertex_pointer_current, (Ctx *ctx));
FN(void *, java_get_minecraft_object_mouse_over, (void *jvm, void *minecraft));
FN(int, java_get_moving_object_position_type_ordinal, (void *jvm, void *hit));
FN(unsigned char, is_holding_accepted_weapon, (void *jvm, void *object));
FN(void *, java_get_world_player_entities, (void *jvm, void *world));
FN(int, java_call_list_size, (void *jvm, void *list));
FN(void *, java_call_list_get, (void *jvm, void *list, int i));
FN(unsigned char, java_get_entity_is_dead, (void *jvm, void *entity));
FN(unsigned char, java_get_entity_player_sleeping, (void *jvm, void *entity_player));
FN(unsigned char, java_call_entity_player_is_invisible_to_player, (void *jvm, void *entity_player, void *viewer));
FN(unsigned char, entity_flags_has, (void *jvm, void *entity, int checks));
FN(Vec3, java_get_entity_other_player_mp_other_player_mpx, (void *jvm, void *entity_other_player_mp));
FN(void *, java_get_entity_bounding_box, (void *jvm, void *entity));
FN(Box, java_get_axis_aligned_bb_min_x, (void *jvm, void *bounding_box));
FN(Box, aabb_expand, (Box b, double grow));
FN(Vec3, aabb_clamp_point, (Box b, Vec3 p));
FN(double, vec3_distance, (Vec3 a, Vec3 b));
FN(double, lerp_double, (double a, double b, double t));
FN(float, noise_1d, (float x));             // noise
FN(float, java_call_entity_living_base_get_health, (void *jvm, void *entity_living_base));
FN(int, java_get_entity_living_base_hurt_time, (void *jvm, void *entity_living_base));
FN(unsigned char, set_vertex_pointer, (void *jvm, void *world, Vec3 from, Vec3 to));
FN(int, java_get_entity_entity_id, (void *jvm, void *entity));
FN(void *, java_new_vec3_init, (void *jvm, Vec3 v));
FN(void *, java_world_ray_trace_blocks, (void *jvm, void *world, void *from, void *to, bool liquids, bool ignore_no_box, bool last));

typedef unsigned char (*IsSameObject)(void *env, void *a, void *b);
typedef void *(*NewGlobalRef)(void *env, void *o);

static inline __attribute__((always_inline)) float fabs_(float x) {
    x = __builtin_fabsf(x);
    return x;
}
static inline __attribute__((always_inline)) float neg(float x) {
    x = -x;
    return x;
}
static inline __attribute__((always_inline)) Rot wrap(Rot rotation) {
    rotation.yaw = wrap_angle(rotation.yaw);
    return rotation;
}

static unsigned aa_tick;    // aim_assist_tick count (the per-tick caches key on it; starts at 1)

// ---- "Not behind blocks": aim at a part of the hitbox the eyes can see ----
// The usual aim point is traced first (World.rayTraceBlocks eyes -> point, the old check's flags: no liquids, blocks
// without a collision box ignored). If a block is in the way, the hitbox is searched for a visible point: first the
// point used for this target last tick (the aim does not hop between points), then a 3 x 3 x 5 grid over the hitbox
// (inset 0.05), each grid point carrying this tick's aim randomisation, in order of angle from the usual aim point.
// The first visible point becomes the aim point; a target with no visible point is skipped, so the aim never goes
// through blocks. Cost: the search runs only when the usual point is blocked, in its own JNI local frame, with two
// Vec3 inputs refilled for every trace (no per-trace allocation); at most AA_TARGET_TRACES search traces per target
// and AA_TICK_TRACES per tick (the usual point's trace is not counted, as before); results are cached per target per
// tick (the kept target and the list scan can test the same entity in one tick).
static const int AA_TARGET_TRACES = 20, AA_TICK_TRACES = 40, AA_GRID = 45;
static const double AA_INSET = 0.05;
struct AaVis {
    int id;
    unsigned tick;              // tick of the cached result
    unsigned last_tick;         // tick the remembered hitbox point was last visible
    unsigned char visible, has_last;
    Vec3 point;                 // cached aim point (valid while tick == aa_tick and visible)
    Vec3 last;                  // remembered hitbox point, as fractions of the inset hitbox
};
static AaVis aa_vis[8];
static int aa_search_traces;    // search traces used this tick

static inline bool aa_finite(double v) { return v - v == 0.0; }

struct AaTrace { void *jvm, *world; jobject from, to; Vec3 eye; };
// true when nothing blocks eyes -> p; any failure counts as blocked
static bool aa_clear(AaTrace *t, Vec3 p) {
    if (!aa_finite(p.x) || !aa_finite(p.y) || !aa_finite(p.z))
        return false;
    Jvm *jvm = (Jvm *)t->jvm;
    JNIEnv *env = jvm->env;
    auto f = slinky_jni(env);
    JIds *ids = jvm->ids;
    // both inputs are refilled every trace: 1.7.10's rayTraceBlocks walks the start vector in place
    f->SetDoubleField(env, t->from, ids->Vec3_xCoord, t->eye.x);
    f->SetDoubleField(env, t->from, ids->Vec3_yCoord, t->eye.y);
    f->SetDoubleField(env, t->from, ids->Vec3_zCoord, t->eye.z);
    f->SetDoubleField(env, t->to, ids->Vec3_xCoord, p.x);
    f->SetDoubleField(env, t->to, ids->Vec3_yCoord, p.y);
    f->SetDoubleField(env, t->to, ids->Vec3_zCoord, p.z);
    jobject r = (jobject)java_world_ray_trace_blocks(t->jvm, t->world, t->from, t->to, false, true, false);
    bool failed = f->ExceptionCheck(env);
    if (failed)
        f->ExceptionClear(env);
    if (r)
        f->DeleteLocalRef(env, r);
    return !failed && !r;
}

// angle-order key of p from the eyes relative to the usual aim point: |P x A|^2 / |P|^2 (= |A|^2 sin^2 of the angle)
static inline double aa_angle_key(Vec3 eye, Vec3 a, Vec3 p) {
    double px = p.x - eye.x, py = p.y - eye.y, pz = p.z - eye.z;
    double ax = a.x - eye.x, ay = a.y - eye.y, az = a.z - eye.z;
    double cx = py * az - pz * ay, cy = pz * ax - px * az, cz = px * ay - py * ax;
    double pp = px * px + py * py + pz * pz;
    double k = pp > 1e-9 ? (cx * cx + cy * cy + cz * cz) / pp : 0.0;
    if (px * ax + py * ay + pz * az < 0.0)
        k += 1e9;                                   // behind the aim direction: last
    return k;
}

// a point of the inset hitbox from fractions, plus the randomisation offset, kept inside the inset hitbox
static inline Vec3 aa_box_point(Box in, double fx, double fy, double fz, Vec3 jitter) {
    Vec3 p = {in.lo.x + (in.hi.x - in.lo.x) * fx + jitter.x, in.lo.y + (in.hi.y - in.lo.y) * fy + jitter.y,
              in.lo.z + (in.hi.z - in.lo.z) * fz + jitter.z};
    return aabb_clamp_point(in, p);
}

// "Not behind blocks": true when *aim (or a visible point of the hitbox written to *aim) can be seen from *eye
static bool aim_assist_visible_aim(Ctx *c, void *e, Vec3 *eye, Box bb, Vec3 jitter, Vec3 *aim) {
    Jvm *jvm = (Jvm *)c->jvm;
    JIds *ids = jvm->ids;
    if (!ids->Vec3 || !ids->Vec3__init_ || !ids->Vec3_xCoord || !ids->Vec3_yCoord || !ids->Vec3_zCoord || !ids->World_rayTraceBlocks)
        return set_vertex_pointer(c->jvm, c->world, *eye, *aim);   // members missing: the original single check
    int id = java_get_entity_entity_id(c->jvm, e);
    AaVis *v = nullptr;
    for (int i = 0; i < 8; i++)
        if (aa_vis[i].id == id && aa_vis[i].tick) {
            v = &aa_vis[i];
            break;
        }
    if (v && v->tick == aa_tick) {                  // tested already this tick
        if (v->visible)
            *aim = v->point;
        return v->visible;
    }
    if (!v) {                                       // take the entry unused for longest
        v = &aa_vis[0];
        for (int i = 1; i < 8; i++)
            if (aa_vis[i].tick < v->tick)
                v = &aa_vis[i];
        v->id = id;
        v->has_last = 0;
    }
    v->tick = aa_tick;
    v->visible = 0;

    JNIEnv *env = jvm->env;
    auto f = slinky_jni(env);
    if (f->PushLocalFrame(env, 8) < 0) {
        f->ExceptionClear(env);
        return false;
    }
    AaTrace t;
    t.jvm = c->jvm;
    t.world = c->world;
    t.eye = *eye;
    t.from = (jobject)java_new_vec3_init(c->jvm, *eye);
    t.to = t.from ? (jobject)java_new_vec3_init(c->jvm, *aim) : nullptr;
    if (f->ExceptionCheck(env)) {
        f->ExceptionClear(env);
        t.to = nullptr;
    }
    bool found = false;
    Vec3 best = *aim;
    if (t.to) {
        if (aa_clear(&t, *aim)) {                   // the usual point: no search
            found = true;
            v->has_last = 0;
        } else {
            Box in = {{bb.lo.x + AA_INSET, bb.lo.y + AA_INSET, bb.lo.z + AA_INSET},
                      {bb.hi.x - AA_INSET, bb.hi.y - AA_INSET, bb.hi.z - AA_INSET}};
            int left = AA_TARGET_TRACES;
            if (v->has_last && aa_tick - v->last_tick <= 10 && left > 0 && aa_search_traces < AA_TICK_TRACES) {
                left--;
                aa_search_traces++;
                Vec3 p = aa_box_point(in, v->last.x, v->last.y, v->last.z, jitter);
                if (aa_clear(&t, p)) {
                    found = true;
                    best = p;
                }
            }
            if (!found) {
                static const double gxz[3] = {0.0, 0.5, 1.0};
                static const double gy[5] = {0.0, 0.25, 0.5, 0.75, 1.0};
                Vec3 pts[AA_GRID];
                double key[AA_GRID];
                unsigned char order[AA_GRID];
                for (int i = 0; i < AA_GRID; i++) {
                    pts[i] = aa_box_point(in, gxz[i % 3], gy[i / 9], gxz[i / 3 % 3], jitter);
                    key[i] = aa_angle_key(*eye, *aim, pts[i]);
                    unsigned char k = (unsigned char)i;
                    int j = i;
                    while (j > 0 && key[order[j - 1]] > key[i]) {
                        order[j] = order[j - 1];
                        j--;
                    }
                    order[j] = k;
                }
                for (int n = 0; n < AA_GRID && left > 0 && aa_search_traces < AA_TICK_TRACES; n++) {
                    int i = order[n];
                    left--;
                    aa_search_traces++;
                    if (aa_clear(&t, pts[i])) {
                        found = true;
                        best = pts[i];
                        v->has_last = 1;
                        v->last = Vec3{gxz[i % 3], gy[i / 9], gxz[i / 3 % 3]};
                        break;
                    }
                }
            }
            if (found)
                v->last_tick = aa_tick;
            else
                v->has_last = 0;
        }
    }
    if (f->ExceptionCheck(env))
        f->ExceptionClear(env);
    f->PopLocalFrame(env, nullptr);
    v->visible = found;
    v->point = best;
    if (found)
        *aim = best;
    return found;
}

// ---- Sort by "Hurt time": when the target's damage window opens at the moment a hit sent now lands ----
// Hit Select's server-time model: hurtTime = 10 is the client seeing the server's hit; the server lets the target be
// damaged again 10 ticks after that hit (hurtResistantTime 20 -> 10), and counting from the hit, a hit sent now
// arrives after (10 - hurtTime) + one-way down + one-way up = (10 - hurtTime) + ping. Ticks still to wait on arrival =
// max(0, hurtTime - latency in ticks). Latency = NetworkPlayerInfo.getResponseTime of your own tab entry (a round
// trip, ms), read once a second while this sort is in use; Hypixel often reports 0 / stale there, so an unknown ping
// counts as 1 tick (a typical 50 ms round trip). The target ranks by max(that wait, the ticks your aim needs to get
// onto it), so a hittable target 90 degrees away no longer beats one in front of you that opens a tick later.
static jmethodID aa_m_player_info, aa_m_response_time;
static unsigned char aa_ping_looked_up;
static int aa_ping_ms;              // smoothed round trip, ms (0 = unknown)
static unsigned aa_ping_tick;       // tick of the last read (0 = never)

static void aim_assist_read_ping(Ctx *ctx) {
    Jvm *jvm = (Jvm *)ctx->jvm;
    JIds *ids = jvm->ids;
    if (!ids || ids->variant == 0 || !ids->Minecraft_getNetHandler || !ids->Entity_uniqueId)
        return;                                     // 1.8 API only
    JNIEnv *env = jvm->env;
    auto t = slinky_jni(env);
    if (!aa_ping_looked_up) {
        aa_ping_looked_up = 1;
        if (ids->NetHandlerPlayClient)
            ext_method(jvm, &aa_m_player_info, ids->NetHandlerPlayClient, {"a", "getPlayerInfo", "func_175102_a"},
                       {"(Ljava/util/UUID;)Lbdc;", "(Ljava/util/UUID;)Lnet/minecraft/client/network/NetworkPlayerInfo;",
                        "(Ljava/util/UUID;)Lnet/minecraft/client/network/NetworkPlayerInfo;"}, false);
        if (ids->NetworkPlayerInfo)
            ext_method(jvm, &aa_m_response_time, ids->NetworkPlayerInfo, {"c", "getResponseTime", "func_178853_c"},
                       {"()I", "()I", "()I"}, false);
        if (t->ExceptionCheck(env))
            t->ExceptionClear(env);
    }
    if (!aa_m_player_info || !aa_m_response_time)
        return;
    if (t->PushLocalFrame(env, 8) < 0) {
        t->ExceptionClear(env);
        return;
    }
    jobject nh = t->CallObjectMethod(env, (jobject)ctx->minecraft, ids->Minecraft_getNetHandler);
    if (t->ExceptionCheck(env)) {
        t->ExceptionClear(env);
        nh = nullptr;
    }
    jobject uuid = nh ? t->GetObjectField(env, (jobject)ctx->player, ids->Entity_uniqueId) : nullptr;
    if (t->ExceptionCheck(env)) {
        t->ExceptionClear(env);
        uuid = nullptr;
    }
    jobject info = uuid ? t->CallObjectMethod(env, nh, aa_m_player_info, uuid) : nullptr;
    if (t->ExceptionCheck(env)) {
        t->ExceptionClear(env);
        info = nullptr;
    }
    if (info) {
        int rt = t->CallIntMethod(env, info, aa_m_response_time);
        if (t->ExceptionCheck(env)) {
            t->ExceptionClear(env);
            rt = -1;
        }
        if (rt >= 0) {
            if (rt > 1000)
                rt = 1000;
            aa_ping_ms = aa_ping_ms ? (aa_ping_ms * 3 + rt) / 4 : rt;
        }
    }
    t->PopLocalFrame(env, nullptr);
}

// ticks until the target can take damage when a hit sent now reaches the server (0 = hittable on arrival)
static inline int aa_hurt_wait(int hurt) {
    int ping_ticks = aa_ping_ms > 0 ? (aa_ping_ms + 25) / 50 : 1;
    int w = hurt - ping_ticks;
    return w > 0 ? w : 0;
}

// ticks your aim needs to turn `off` degrees of yaw onto the target at the current Aim Assist speed (the model
// aim_assist_apply_frame_rotation uses: Linear turns (hs/2)^2 * 5 degrees a second; Regular / Silent close
// (hs/2)^2 of the remaining angle a second; Lock on snaps). Within 3 degrees counts as on target.
static int aa_turn_ticks(float off) {
    const float on_target = 3.0f;
    if (!(off > on_target)) return 0;
    if (aim_assist_mode == 2) return 0;
    float hs = aim_assist_horizontal_vertical_speed;
    if (aim_assist_mode == 3 && hs < 5.0f) hs = 5.0f;
    const float rate = 0.25f * hs * hs;             // (hs/2)^2
    if (!(rate > 0.0001f)) return 40;               // no speed: never gets there (2 s cap)
    float seconds;
    if (aim_assist_mode == 1) {
        seconds = (off - on_target) / (rate * 5.0f);
    } else {
        // ln(off / on_target) without the CRT: whole halvings plus a linear fit inside the last octave
        float x = off / on_target;
        int n = 0;
        while (x >= 2.0f && n < 16) { x *= 0.5f; ++n; }
        seconds = ((float)n + (x - 1.0f)) * 0.6931472f / rate;
    }
    float ticks = seconds * 20.0f;
    if (ticks > 40.0f) ticks = 40.0f;
    int t = (int)ticks;
    return (float)t < ticks ? t + 1 : t;            // round up: a partial tick still costs the tick
}

extern "C" unsigned char aim_assist_test_entity_updating(Ctx *ctx, void *entity, Vec3 *eye, Rot rot, unsigned char sticky, double *range,
                                     float *best_hp, int *best_hurt, float *best_tie, float *fov,
                                     Vec3 *aim_out, unsigned char *far_out);
extern "C" void aim_assist_apply_frame_rotation(Rot d, float dt);
extern "C" void aim_assist_disable(EvHook *hook) {
    if (hook->ev == aim_assist_module_descriptor && !hook->on) {
        void *ref = aim_assist_cached_target_ref;
        if (ref) {
            JNIEnv *env = ((Jvm *)hook->ctx->jvm)->env;
            slinky_jni(env)->DeleteGlobalRef(env, ref);
        }
        aim_assist_cached_target_ref = nullptr;
        aim_assist_has_target = 0;
    }


    SHARED_EPILOG();
}

extern "C" void aim_assist_on_rotation_update(char *h) {
    if (aim_assist_aiming == 1) {
        h[8] = 1;
        if (aim_assist_silent_move_correct_value == 1)
            h[9] = 1;
    }
}

extern "C" unsigned char aim_assist_test_entity_updating(Ctx *c, void *e, Vec3 *eye, Rot rot, unsigned char sticky, double *range,
                                     float *best_hp, int *best_hurt, float *best_tie, float *fov,
                                     Vec3 *aim_out, unsigned char *far_out) {
    if (java_get_entity_is_dead(c->jvm, e) || java_get_entity_player_sleeping(c->jvm, e))
        return 0;
    if (aim_assist_ignore_invisible == 1 && java_call_entity_player_is_invisible_to_player(c->jvm, e, c->player))
        return 0;
    if (entity_flags_has(c->jvm, e, 7))
        return 0;
    Vec3 pos = java_get_entity_pos_x(c->jvm, e);
    if (aim_assist_predict > 0.0f)
        pos = vec3_lerp(pos, java_get_entity_other_player_mp_other_player_mpx(c->jvm, e), aim_assist_predict);
    Box bb = aabb_expand(java_get_axis_aligned_bb_min_x(c->jvm, java_get_entity_bounding_box(c->jvm, e)), tenth_in_aim_assist);
    Vec3 near = aabb_clamp_point(bb, *eye);
    double dist = vec3_distance(*eye, near);
    unsigned char far = !((double)aim_assist_near_distance > dist);
    if (dist > *range)
        return 0;
    Vec3 base = vec3_add_eye_height(pos);
    double ax, az;
    float hc = aim_assist_horizontal_vertical_hitbox_correction;
    if (hc > 0.0f) {
        if (aim_assist_speed_divisor > dist)
            hc = (float)(hc * (dist / aim_assist_speed_divisor));
        Vec3 p = vec3_lerp(base, near, hc);
        ax = p.x;
        az = p.z;
    } else {
        ax = base.x;
        az = base.z;
    }
    double ay = lerp_double(base.y, near.y, aim_assist_horizontal_vertical_hitbox_correction_second);
    float seed = (float)((eye->x + eye->y + eye->z + ax + ay + az) * tenth_in_aim_assist_a);
    float s1 = offset_10000 + seed, s2 = offset_20000 + seed;
    float n1 = noise_1d(seed), n2 = noise_1d(s1);
    double n3 = (double)noise_1d(s2) * factor_0_5_in_aim_assist;
    float rnd = aim_assist_aim_randomisation;
    if (aim_assist_speed_divisor > dist)
        rnd = (float)(rnd * (dist / aim_assist_speed_divisor * factor_0_9 + tenth_in_aim_assist_a));
    Vec3 jitter = vec3_scale(Vec3{(double)n1 * aim_assist_jitter_scale[0], (double)n2 * aim_assist_jitter_scale[1], n3}, rnd);
    Vec3 aim = vec3_add(Vec3{ax, ay, az}, jitter);
    float off = fabs_(wrap_angle(rot_sub(rot_look_at(*eye, aim), rot).yaw));
    if (off > *fov) {
        if (!sticky)
            return 0;
        far = aim_assist_allow_exceeding_fov;
    }
    float health = java_call_entity_living_base_get_health(c->jvm, e);
    if (health > *best_hp)
        return 0;
    int hurt = aa_hurt_wait(java_get_entity_living_base_hurt_time(c->jvm, e));
    if (hurt > *best_hurt)                          // the turn can only add to it: skip before the visibility traces
        return 0;
    if (aim_assist_require_line_sight == 1) {
        Vec3 usual = aim;
        if (!aim_assist_visible_aim(c, e, eye, bb, jitter, &aim))
            return 0;
        if (aim.x != usual.x || aim.y != usual.y || aim.z != usual.z) {   // aiming around a block: the new point's angle
            off = fabs_(wrap_angle(rot_sub(rot_look_at(*eye, aim), rot).yaw));
            if (off > *fov) {                       // same FOV / best-angle test as the usual point
                if (!sticky)
                    return 0;
                far = aim_assist_allow_exceeding_fov;
            }
        }
    }
    if (!aim_assist_mode_target) {
        *fov = off;
    } else {
        switch (aim_assist_sort_by_distance_health_hurt) {
        case 0:
            *range = dist;
            break;
        case 1:
            *best_hp = health;
            break;
        case 2: {                                   // soonest actual hit (damage window vs your turn), ties: smallest angle
            const int turn = aa_turn_ticks(off);
            if (turn > hurt)
                hurt = turn;
            if (hurt > *best_hurt || (hurt == *best_hurt && !(off < *best_tie)))
                return 0;
            *best_hurt = hurt;
            *best_tie = off;
            break;
        }
        case 3:
            *fov = off;
            break;
        }
    }
    *aim_out = aim;
    *far_out = far;
    return 1;
}

extern "C" void aim_assist_apply_frame_rotation(Rot d, float dt) {
    float y = d.yaw, pitch = d.pitch;
    const float dead = aim_assist_deadzone;
    if (y > 0.0f) {
        y -= dead;
        y = y > 0.0f ? y : 0.0f;
    } else {
        y += dead;
        y = y < 0.0f ? y : 0.0f;
    }
    if (pitch > 0.0f) {
        pitch -= dead;
        pitch = pitch > 0.0f ? pitch : 0.0f;
    } else {
        pitch += dead;
        pitch = pitch < 0.0f ? pitch : 0.0f;
    }
    if (aim_assist_mode == 2) {
        if (!aim_assist_lock_on_vertical)
            pitch = 0.0f;
    } else {
        // pitch follows less while the yaw error is large
        float r = walk_update(aim_assist_rng_states, rot_make_floats(random_range_bound_40_in_aim_assist, random_range_bound_120), walk_period_5);
        float k = (float)(minus_one / (double)r * (double)fabs_(y) + walk_period_1_in_aim_assist);
        pitch *= k > 0.0f ? k : 0.0f;
        float hs = aim_assist_horizontal_vertical_speed, vs = aim_assist_horizontal_vertical_speed_second;
        if (aim_assist_mode == 3) {
            const float m = factor_5_in_aim_assist;
            hs = m > hs ? m : hs;
            vs = m > vs ? m : vs;
        }
        hs *= half_in_aim_assist_a;
        vs *= half_in_aim_assist_a;
        float ry = walk_update(aim_assist_rng_states_third, rot_make_floats(random_range_bound_0_9, random_range_bound_1_1), walk_period_1_in_aim_assist) * (hs * hs);
        float rp = walk_update(aim_assist_rng_states_fourth, rot_make_floats(random_range_bound_0_9, random_range_bound_1_1), walk_period_1_in_aim_assist) * (vs * vs);
        float rs = walk_update(aim_assist_rng_states_fifth, Range{0.95f, 1.05f}, walk_period_60);
        if (aim_assist_mode == 1) {
            float ly = ry * factor_5_in_aim_assist * rs * dt;
            y = limit_rotation_delta(neg(ly), ly, y);
            float lp = rp * factor_5_in_aim_assist * rs * dt;
            pitch = limit_rotation_delta(neg(lp), lp, pitch);
        } else {
            Rot step = rot_scale(rot_scale(Rot{ry * y, rp * pitch}, rs), dt);
            if (!(fabs_(step.yaw) > fabs_(y)))
                y = step.yaw;
            if (!(fabs_(step.pitch) > fabs_(pitch)))
                pitch = step.pitch;
        }
        if (aim_assist_mode != 2) {
            float j = (float)((double)fabs_(y) * factor_0_1_in_aim_assist_b);
            pitch += walk_update(aim_assist_rng_states_second, rot_make_floats(neg(j), j), walk_period_1_in_aim_assist);
        }
    }
    if (aim_assist_require_mouse_moved == 1) {                     // never turn faster than the mouse moved
        float ay = fabs_(y), ap = fabs_(pitch);
        float mx = fabs_(aim_assist_mouse_movement_since_last_tick), my = fabs_(aim_assist_mouse_movement_since_last_tick_second);
        bool cut_y = mx < ay && y != 0.0f;
        float ny = mx / ay * y;
        if (my < ap && pitch != 0.0f)
            pitch *= my / ap;
        aim_assist_mouse_movement_since_last_tick = 0.0f;
        aim_assist_mouse_movement_since_last_tick_second = 0.0f;
        if (cut_y)
            y = ny;
    }
    apply_silent_rotation(Rot{y, pitch});
}

extern "C" void aim_assist_frame(FrameEvt *h) {
    Ctx *ctx = h->ctx;
    if (ctx->in_game != 1)
        return;
    if (!aim_assist_has_target) {
        if (aim_assist_aiming != 1)
            return;
        if (!is_silent_rotation_active() || !update_rotation_priority_peak(100)) {
            aim_assist_aiming = 0;
            return;
        }
        Rot cur = rot_add(get_entity_rotation(ctx->jvm, ctx->player), get_silent_rotation_offset());
        Rot d = wrap(rot_sub(get_render_rotation(), cur));  // hand the silent rotation back
        if (threshold_10_in_aim_assist > rot_length(d))
            aim_assist_aiming = 0;
        aim_assist_apply_frame_rotation(d, (float)h->dt);
        return;
    }
    if (!update_rotation_priority_peak(100))
        return;
    if (!aim_assist_aiming && aim_assist_mode == 3)
        aim_assist_aiming = 1;
    if (aim_assist_aiming && !is_silent_rotation_active())
        return;
    float partial = h->partial;
    Vec3 prev = java_get_entity_prev_pos_x(ctx->jvm, ctx->player);
    Vec3 pos = java_get_entity_pos_x(ctx->jvm, ctx->player);
    Vec3 eye = vec3_add(prev, vec3_scale(vec3_sub(pos, prev), partial));
    if (!java_variant(ctx->jvm))
        eye = vec3_add_eye_height(eye);
    Vec3 aim = vec3_lerp(aim_assist_previous_current_aim_point, aim_assist_previous_current_aim_point_second, h->partial);
    Rot want = rot_look_at(eye, aim);
    Rot cur = rot_add(get_entity_rotation(ctx->jvm, ctx->player), get_silent_rotation_offset());
    Rot d = wrap(rot_sub(want, cur));
    if (aim_assist_mode == 3 && !aim_assist_silent_ignore_manual_aim) {
        Rot back = wrap(rot_sub(get_render_rotation(), cur));
        Rot rest = wrap(rot_sub(want, get_render_rotation()));
        if (threshold_10_in_aim_assist > rot_length(back) && rot_length(d) > rot_length(rest)) {
            apply_silent_rotation(back);
            return;
        }
    }
    aim_assist_apply_frame_rotation(d, (float)h->dt);
}

extern "C" void aim_assist_tick(Hook *hook) {
    *(unsigned long long *)&aim_assist_mouse_movement_since_last_tick = 0;
    Ctx *ctx = hook->ctx;
    JNIEnv *env;
    void *best = nullptr;
    Vec3 eye, aim;
    Rot rot;
    double range;
    unsigned char far;
    struct { float fov, hp; int hurt; float tie; } s;
    if (++aa_tick == 0)
        aa_tick = 1;
    aa_search_traces = 0;
    if (ctx->in_game != 1)
        goto clear;
    if (aim_assist_mode_target == 1 && aim_assist_sort_by_distance_health_hurt == 2 &&
        (!aa_ping_tick || aa_tick - aa_ping_tick >= 20)) {
        aa_ping_tick = aa_tick;
        aim_assist_read_ping(ctx);
    }
    if (aim_assist_require_sprint == 1 && aim_assist_mode != 3 && !java_call_entity_is_sprinting(ctx->jvm, ctx->player))
        goto lost;
    {
        unsigned char pressed = vertex_pointer_current(ctx);
        if (aim_assist_require_mouse_pressed == 1) {
            if (!pressed) {
                aim_assist_clicks_wait_before_aiming = random_chance(chance_0_5_in_aim_assist) + 1;
                goto clear;
            }
            if ((unsigned)aim_assist_mode < 2 && aim_assist_clicks_wait_before_aiming) {
                aim_assist_clicks_wait_before_aiming -= 1;
                goto clear;
            }
        }
        if ((pressed & aim_assist_disable_on_block_break) == 1) {
            void *hit = java_get_minecraft_object_mouse_over(ctx->jvm, ctx->minecraft);
            if (hit && java_get_moving_object_position_type_ordinal(ctx->jvm, hit) == 1)
                goto lost;                      // breaking a block
        }
    }
    if (aim_assist_require_weapon == 1 && !is_holding_accepted_weapon(ctx->jvm, ctx->player))
        goto clear;
    eye = java_get_entity_pos_x(ctx->jvm, ctx->player);
    if (!java_variant(ctx->jvm))
        eye = vec3_add_eye_height(eye);
    rot = is_silent_rotation_active() ? get_render_rotation() : get_entity_rotation(ctx->jvm, ctx->player);
    range = aim_assist_range;
    s.fov = aim_assist_fov;
    *(unsigned *)&s.hp = 0x7f7fffff;            // FLT_MAX
    s.hurt = 0x7fffffff;
    *(unsigned *)&s.tie = 0x7f7fffff;            // FLT_MAX
    if (!aim_assist_mode_target && aim_assist_cached_target_ref) {          // keep the current target while it stays valid
        double r = range;
        struct { float fov, hp; int hurt; float tie; } k;
        k.fov = aim_assist_fov;
        *(unsigned *)&k.hp = 0x7f7fffff;
        k.hurt = 0x7fffffff;
        *(unsigned *)&k.tie = 0x7f7fffff;
        if (aim_assist_test_entity_updating(ctx, aim_assist_cached_target_ref, &eye, rot, 1, &r, &k.hp, &k.hurt, &k.tie, &k.fov, &aim, &aim_assist_has_target)) {
            aim_assist_previous_current_aim_point = aim_assist_previous_current_aim_point_second;
            aim_assist_previous_current_aim_point_second = aim;
            return;
        }
        env = ((Jvm *)ctx->jvm)->env;
        slinky_jni(env)->DeleteGlobalRef(env, aim_assist_cached_target_ref);
        aim_assist_cached_target_ref = nullptr;
        aim_assist_has_target = 0;
    }
    {
        void *list = java_get_world_player_entities(ctx->jvm, ctx->world);
        for (int i = 0; i < java_call_list_size(ctx->jvm, list); i++) {
            void *element = java_call_list_get(ctx->jvm, list, i);
            env = ((Jvm *)ctx->jvm)->env;
            if (slinky_jni(env)->IsSameObject(env, ctx->player, element))
                continue;
            if (aim_assist_test_entity_updating(ctx, element, &eye, rot, 0, &range, &s.hp, &s.hurt, &s.tie, &s.fov, &aim, &far))
                best = element;
        }
    }
    if (!best)
        goto clear;
    env = ((Jvm *)ctx->jvm)->env;
    if (slinky_jni(env)->IsSameObject(env, aim_assist_cached_target_ref, best)) {
        aim_assist_previous_current_aim_point = aim_assist_previous_current_aim_point_second;
        aim_assist_previous_current_aim_point_second = aim;
    } else {
        aim_assist_previous_current_aim_point_second = aim;
        aim_assist_previous_current_aim_point = aim;
    }
    aim_assist_has_target = far;
    if (aim_assist_cached_target_ref)
        slinky_jni(env)->DeleteGlobalRef(env, aim_assist_cached_target_ref);
    if (void *ref = slinky_jni(env)->NewGlobalRef(env, best))
        aim_assist_cached_target_ref = ref;
    return;
clear:
    if (aim_assist_cached_target_ref) {
        env = ((Jvm *)ctx->jvm)->env;
        slinky_jni(env)->DeleteGlobalRef(env, aim_assist_cached_target_ref);
    }
    aim_assist_cached_target_ref = nullptr;
lost:
    aim_assist_has_target = 0;
}
