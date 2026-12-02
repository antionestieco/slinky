// OpenJade fireball features for Slinky's Indicators and Trajectories, drawn the Slinky way.
// Source: JadeClient jade/client/module/render/Indicators.java (fireball time-to-impact on the off-screen arrow,
// fade in the last 0.2 s) and Trajectories.java ("Render fireballs": the straight path of every fireball in flight,
// the impact highlight and the "Collision Timer"; "Projected Fireball": where a player holding a fire charge aims).
// Added: the same straight path for your own held fire charge ("Fire charges" under "Render when holding").
//
// One shared scan per tick (whichever of the two modules ticks first runs it; the second reuses it):
//   pass 1 over loadedEntityList: EntityList id -> fireballs (12 large, 13 small, 19 wither skull)
//   pass 2 (only when there is something to test): collidable entity boxes near the paths
//   Trajectories, per fireball: Jade's step-by-step box sweep (fireball box against block collision boxes from
//     World.getCollisionBoxes, a few steps per query, then against the entity boxes in C)
//   Indicators, per large fireball: Jade's point ray (World.rayTraceBlocks) + your box
// Jade re-runs both every frame from the interpolated position; here they run once per tick from lastTickPos and
// each frame only slides the start along the path (no Java calls or allocations per frame).
// Every tick handler runs inside its own JNI local frame; only label strings are kept, as global refs.
#include "slinky/newmod.h"
#include "slinky/api.h"

struct FbV3 { double x, y, z; };
struct FbBox { FbV3 lo, hi; };
struct FbRot { float yaw, pitch; };

// settings (src/modules/visual/indicators.cpp, src/modules/visual/trajectories.cpp)
extern "C" BoolSetting indicators_fireball_timer;
extern "C" BoolSetting trajectories_fire_charges;
extern "C" BoolSetting trajectories_fireballs;
extern "C" BoolSetting trajectories_projected_fireball;
extern "C" BoolSetting trajectories_collision_timer;
extern "C" BoolSetting trajectories_fireball_highlight;
extern "C" BoolSetting trajectories_blast_radius;
extern "C" NumSetting trajectories_blast_power;
extern "C" NumSetting trajectories_blast_opacity;
struct BlastColorSetting { const char *label; float r, g, b; float saved_r, saved_g, saved_b; };
extern "C" BlastColorSetting trajectories_blast_color;
extern "C" unsigned char indicators_show_kind_10_12_14_second;   // Indicators "Fireballs"
extern "C" float trajectories_line_width;
extern "C" float trajectories_hit_colour, trajectories_hit_colour_second, trajectories_hit_colour_third;
extern "C" float trajectories_miss_colour, trajectories_miss_colour_second, trajectories_miss_colour_third;

extern "C" void (**ptr_to_pGlPushMatrix)();
extern "C" void (**ptr_to_pGlPopMatrix)();
extern "C" void (**ptr_to_pGlTranslatef)(float, float, float);
extern "C" void (**ptr_to_pGlScalef)(float, float, float);
extern "C" void (**ptr_to_pGlRotatef)(float, float, float, float);
extern "C" void (**ptr_to_pGlLineWidth)(float);
extern "C" void (**ptr_to_pGlColor4f)(float, float, float, float);
extern "C" void (**ptr_to_pGlEnable)(unsigned);
extern "C" void (**ptr_to_pGlDisable)(unsigned);
extern "C" void (**ptr_to_pGlEnableClientState)(unsigned);
extern "C" void (**ptr_to_pGlVertexPointer)(int, unsigned, int, const void *);
extern "C" void (**ptr_to_pGlDrawArrays)(unsigned, int, int);

FN(FbV3, java_get_entity_pos_x, (Jvm *jvm, jobject entity));
FN(FbV3, java_get_entity_prev_pos_x, (Jvm *jvm, jobject entity));
FN(FbV3, java_get_entity_motion_x, (Jvm *jvm, jobject entity));
FN(jint, java_get_entity_entity_id, (Jvm *jvm, void *entity));
FN(jint, java_get_entity_ticks_existed, (Jvm *jvm, void *entity));
FN(bool, java_get_entity_is_dead, (Jvm *jvm, void *entity));
FN(jobject, java_get_world_loaded_entity_list, (Jvm *jvm, void *world));
FN(jobject, java_get_world_player_entities, (Jvm *jvm, void *world));
FN(jint, java_call_list_size, (Jvm *jvm, void *list));
FN(jobject, java_call_list_get, (Jvm *jvm, void *list, int value));
FN(jint, java_call_static_entity_list_get_entity_id, (Jvm *jvm, void *entity_list));
FN(jboolean, java_call_entity_can_be_collided_with, (Jvm *jvm, void *entity));
FN(jobject, java_get_entity_bounding_box, (Jvm *jvm, void *entity));
FN(FbBox, java_get_axis_aligned_bb_min_x, (Jvm *jvm, jobject axis_aligned_bb));
FN(jobject, java_new_vec3_init, (Jvm *jvm, FbV3 v));
FN(jobject, java_world_ray_trace_blocks, (Jvm *jvm, jobject object, void *other_object, void *b, bool c, bool d, bool e));
FN(jobject, java_get_moving_object_position_hit_vec, (Jvm *jvm, void *moving_object_position));
FN(FbV3, java_get_vec3_x_coord, (Jvm *jvm, jobject vec3));
FN(FbV3, java_get_moving_object_position_block_x, (Jvm *jvm, jobject moving_object_position));
FN(FbRot, get_entity_rotation, (Jvm *jvm, jobject object));
FN(void *, item_held_hotbar_slot, (Jvm *jvm, void *ent));
FN(jint, java_call_static_item_get_id_from_item, (Jvm *jvm, void *item));
FN(bool, is_sneaking, (Jvm *jvm, void *entity));
FN(unsigned char, is_silent_rotation_active, ());
FN(jobject, get_game_settings, (Jvm *jvm, void *minecraft));
FN(jint, java_get_game_settings_third_person_view, (Jvm *jvm, void *game_settings));
FN(jobject, java_get_minecraft_render_manager, (Jvm *jvm, jobject minecraft));
FN(jobject, java_get_render_manager_text_renderer, (Jvm *jvm, void *render_manager));
FN(jfloat, java_get_render_manager_player_view_x, (Jvm *jvm, void *render_manager));
FN(jfloat, java_get_render_manager_player_view_y, (Jvm *jvm, void *render_manager));
FN(jint, java_call_font_renderer_get_string_width, (Jvm *jvm, void *font_renderer, void *value));
FN(jint, java_font_draw_string, (Jvm *jvm, jobject font, jobject str, float x, float y, unsigned color, unsigned char shadow));
FN(void, gl_bind_texture, (Jvm *jvm));
FN(void, gl_clear_color, (Jvm *jvm));
FN(void, gl_set_color, (Jvm *jvm, float a, float b, float c, float d));
FN(void, gl_array_xyz_float, ());
FN(void, gl_array_color2, ());
FN(void, disable_vertex_array_state, ());
FN(double, time_now, ());
FN(float, libc_sinf, (float x));
FN(float, libc_cosf, (float x));
FN(void, libc_qsort, (void *base, unsigned long long n, unsigned long long size, int (*cmp)(const void *, const void *)));
extern "C" void *pGlBegin, *pGlEnd, *pGlVertex3f, *pGlPushAttrib, *pGlPopAttrib, *pGlDepthFunc, *pGlDepthMask,
    *pGlDepthRange, *pGlGetDoublev, *pGlGetFloatv, *pGlPolygonOffset, *pGlHint, *pGlPointSize, *pGlBlendFunc;

enum { ITEM_FIRE_CHARGE = 385, KIND_LARGE_FIREBALL = 12, KIND_SMALL_FIREBALL = 13, KIND_WITHER_SKULL = 19, KIND_ARMOR_STAND = 30 };
enum { HIT_NONE = 0, HIT_YOU = 1, HIT_ENTITY = 2, HIT_BLOCK = 3 };
static const int MAX_FIREBALLS = 16, MAX_BOXES = 256, MAX_PROJECTED = 8, MAX_KINDS = 2048, MAX_CBOX = 512, MAX_STATES = 32;
static const int FIREBALL_STEPS = 300;            // Jade Trajectories: 300 steps
static const int INDICATOR_STEPS = 200;           // Jade Indicators: 200 steps
static const int SIM_STEPS = FIREBALL_STEPS + 1;  // simulated from lastTickPos, one step before Jade's per-frame start
static const int IND_SIM_STEPS = INDICATOR_STEPS + 1;
static const int PROJECTED_STEPS = 80;            // Jade traceProjectedPath: ceil(80) one-block steps
static const double RAY_CHUNK = 48.0;             // World.rayTraceBlocks walks at most 200 voxels per call
static const double SWEEP_CHUNK = 4.0;            // path length covered by one World.getCollisionBoxes query
static const int QUERY_BUDGET = 1500;             // World.getCollisionBoxes queries per tick, all paths together
static const double AIM_LENGTH = 80.0;            // Jade AIM_VECTOR_LENGTH
static const double BOX_MARGIN = 0.3;             // Jade ENTITY_BOX_EXPANSION
static const double PI_D = 3.14159265358979323846;

// ---- small math ----
static inline FbV3 v3(double x, double y, double z) { FbV3 r = {x, y, z}; return r; }
static inline FbV3 add(FbV3 a, FbV3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static inline FbV3 sub(FbV3 a, FbV3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
static inline FbV3 mul(FbV3 a, double k) { return v3(a.x * k, a.y * k, a.z * k); }
static inline FbV3 lerp(FbV3 a, FbV3 b, double t) { return v3(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t); }
static inline double dot(FbV3 a, FbV3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline double dist2(FbV3 a, FbV3 b) { FbV3 d = sub(a, b); return dot(d, d); }
static inline double len(FbV3 a) { double d = dot(a, a); return d > 0.0 ? __builtin_sqrt(d) : 0.0; }
static inline double dmin(double a, double b) { return a < b ? a : b; }
static inline double dmax(double a, double b) { return a > b ? a : b; }
static inline FbBox grow(FbBox b, double h, double v) {
    FbBox r = {{b.lo.x - h, b.lo.y - v, b.lo.z - h}, {b.hi.x + h, b.hi.y + v, b.hi.z + h}};
    return r;
}
// Jade expandBox(box, half width, height, margin): grown sideways, down by the height, up by the margin only
static inline FbBox expand_jade(FbBox b, double hw, double h, double m) {
    FbBox r = {{b.lo.x - hw - m, b.lo.y - h - m, b.lo.z - hw - m}, {b.hi.x + hw + m, b.hi.y + m, b.hi.z + hw + m}};
    return r;
}
// Jade makeEntityBox: the fireball box with its feet at p
static inline FbBox feet_box(FbV3 p, double w, double h) {
    FbBox r = {{p.x - w * 0.5, p.y, p.z - w * 0.5}, {p.x + w * 0.5, p.y + h, p.z + w * 0.5}};
    return r;
}
static inline FbBox hull(FbBox a, FbBox b) {
    FbBox r = {{dmin(a.lo.x, b.lo.x), dmin(a.lo.y, b.lo.y), dmin(a.lo.z, b.lo.z)}, {dmax(a.hi.x, b.hi.x), dmax(a.hi.y, b.hi.y), dmax(a.hi.z, b.hi.z)}};
    return r;
}
static inline FbV3 centre(FbBox b) { return lerp(b.lo, b.hi, 0.5); }
// AxisAlignedBB.isVecInside / intersectsWith (strict)
static inline bool inside(FbBox b, FbV3 p) {
    return p.x > b.lo.x && p.x < b.hi.x && p.y > b.lo.y && p.y < b.hi.y && p.z > b.lo.z && p.z < b.hi.z;
}
static inline bool overlaps(FbBox a, FbBox b) {
    return a.lo.x < b.hi.x && a.hi.x > b.lo.x && a.lo.y < b.hi.y && a.hi.y > b.lo.y && a.lo.z < b.hi.z && a.hi.z > b.lo.z;
}
// AxisAlignedBB.calculateIntercept(a, a + d) as 1.8.9 does it: the six face planes (skipped when d is ~parallel,
// d^2 < 1e-7), each crossing within the segment and the face, nearest to a. Starting inside gives the exit point.
static bool mc_intercept(FbV3 a, FbV3 d, FbBox b, double *t_out) {
    const double o[3] = {a.x, a.y, a.z}, v[3] = {d.x, d.y, d.z};
    const double lo[3] = {b.lo.x, b.lo.y, b.lo.z}, hi[3] = {b.hi.x, b.hi.y, b.hi.z};
    bool found = false;
    double best = 0.0;
    for (int k = 0; k < 3; k++) {
        if (v[k] * v[k] < 1e-7) continue;
        int k1 = (k + 1) % 3, k2 = (k + 2) % 3;
        for (int s = 0; s < 2; s++) {
            double t = ((s ? hi[k] : lo[k]) - o[k]) / v[k];
            if (!(t >= 0.0 && t <= 1.0)) continue;
            double p1 = o[k1] + v[k1] * t, p2 = o[k2] + v[k2] * t;
            if (p1 < lo[k1] || p1 > hi[k1] || p2 < lo[k2] || p2 > hi[k2]) continue;
            if (!found || t < best) { best = t; found = true; }
        }
    }
    if (found) *t_out = best;
    return found;
}
// first entry fraction of a -> a + d, 0 when a is inside, -1 none (used by the held fire charge)
static double seg_box(FbV3 a, FbV3 d, FbBox b) {
    if (inside(b, a)) return 0.0;
    double t;
    return mc_intercept(a, d, b, &t) ? t : -1.0;
}
// TrajectoryMath.computeSegmentRatio
static inline double seg_ratio(FbV3 a, FbV3 b, FbV3 p) {
    double l2 = dist2(a, b);
    if (l2 <= 1e-7) return 0.0;
    double r = __builtin_sqrt(dist2(a, p) / l2);
    return r < 0.0 ? 0.0 : (r > 1.0 ? 1.0 : r);
}
static FbV3 look_vec(float yaw, float pitch) {
    float y = yaw * (float)(PI_D / 180.0), p = pitch * (float)(PI_D / 180.0);
    float cp = libc_cosf(p);
    return v3(-libc_sinf(y) * cp, -libc_sinf(p), libc_cosf(y) * cp);
}

// ---- Java members the start-up table lacks ----
static jclass c_fireball;
static jfieldID f_accel_x, f_accel_y, f_accel_z, f_shooter;
static jmethodID m_collision_boxes, m_set_bounds, m_selected_bb;
static unsigned char looked_up;
static void lookup(Jvm *jvm) {
    if (looked_up) return;
    looked_up = 1;
    JIds *ids = jvm->ids;
    // World.getCollisionBoxes(AxisAlignedBB): the block collision boxes in a box (no entities)
    ext_method(jvm, &m_collision_boxes, ids->World, {"a", "getCollisionBoxes", "func_147461_a"},
               {"(Laug;)Ljava/util/List;", "(Lnet/minecraft/util/AxisAlignedBB;)Ljava/util/List;",
                "(Lnet/minecraft/util/AxisAlignedBB;)Ljava/util/List;"}, false);
    // Block.setBlockBoundsBasedOnState(IBlockAccess, BlockPos) + Block.getSelectedBoundingBox(World, BlockPos)
    ext_method(jvm, &m_set_bounds, ids->Block, {"a", "setBlockBoundsBasedOnState", "func_180654_a"},
               {"(Ladq;Lcj;)V", "(Lnet/minecraft/world/IBlockAccess;Lnet/minecraft/util/BlockPos;)V",
                "(Lnet/minecraft/world/IBlockAccess;Lnet/minecraft/util/BlockPos;)V"}, false);
    ext_method(jvm, &m_selected_bb, ids->Block, {"b", "getSelectedBoundingBox", "func_180646_a"},
               {"(Ladm;Lcj;)Laug;", "(Lnet/minecraft/world/World;Lnet/minecraft/util/BlockPos;)Lnet/minecraft/util/AxisAlignedBB;",
                "(Lnet/minecraft/world/World;Lnet/minecraft/util/BlockPos;)Lnet/minecraft/util/AxisAlignedBB;"}, false);
    ext_class(jvm, &c_fireball, {"ws", "net/minecraft/entity/projectile/EntityFireball", "net/minecraft/entity/projectile/EntityFireball"});
    if (c_fireball) {
        ext_field(jvm, &f_accel_x, c_fireball, {"b", "accelerationX", "field_70232_b"}, {"D", "D", "D"}, false);
        ext_field(jvm, &f_accel_y, c_fireball, {"c", "accelerationY", "field_70233_c"}, {"D", "D", "D"}, false);
        ext_field(jvm, &f_accel_z, c_fireball, {"d", "accelerationZ", "field_70230_d"}, {"D", "D", "D"}, false);
        ext_field(jvm, &f_shooter, c_fireball, {"a", "shootingEntity", "field_70235_a"},
                  {"Lpr;", "Lnet/minecraft/entity/EntityLivingBase;", "Lnet/minecraft/entity/EntityLivingBase;"}, false);
    }
    auto t = JNI(jvm);
    if (t->ExceptionCheck(jvm->env)) t->ExceptionClear(jvm->env);
}

// ---- shared per-tick state ----
struct Sim {
    int id;                 // entity id of the fireball
    int kind;               // EntityList id
    float w, h;             // entity width / height
    FbV3 prev, pos;         // lastTickPos / pos (feet)
    FbV3 base;              // start of the Trajectories sweep: prev, or pos when Jade does not interpolate
    FbV3 motion;            // motion, or acceleration when the motion is ~0
    double mlen2;
    unsigned char interp;   // Jade getInterpolatedFireballPos lerps (ticksExisted > 1 and moved <= 3 blocks)
    int age, shooter;       // ticksExisted, shooter entity id (-1 none)
    // Trajectories, from base
    unsigned char traj_ok, hit_kind;   // HIT_*
    double ticks;           // steps from base to the impact, -1 none
    FbV3 hit;               // impact point (feet)
    FbBox hbox;             // Jade highlight box: grown entity box, or the block's selected bounds + touched neighbours
    // Indicators, from prev
    unsigned char ind_ok, ind_you;    // ind_you: the first thing hit is your box
    double ind_ticks;       // steps from prev to your box or the first block, -1 none
};
struct Ray {                // a player holding a fire charge (Jade "Projected Fireball")
    FbV3 prev, pos;         // eye position last tick / now
    FbV3 end;
    unsigned char hit_block, hits_you;
    FbBox box;
};
struct Held {               // your own held fire charge
    unsigned char on, hit_block, hit_entity;
    double dist;
    FbBox box;
};
struct EntBox { FbBox box; int id; unsigned char you; };

static Sim sims[MAX_FIREBALLS];
static int sim_count;
static Ray rays[MAX_PROJECTED];
static int ray_count;
static Held held;
static EntBox boxes[MAX_BOXES];
static int box_count;
static FbBox you_box;
static unsigned char you_box_ok;
static unsigned char boxes_for_held;      // this tick's boxes cover the area around the player
static signed char kinds[MAX_KINDS];
static FbBox cbox[MAX_CBOX];              // block collision boxes of the current sweep query
static int cbox_n;
static int query_budget;
static double last_scan;
static void *last_world;
static int last_player_age = -1;
static unsigned char done_parts;          // W_* computed for this tick's scan
enum { W_IND = 1, W_TRAJ = 2, W_HELD = 4 };

struct J { Jvm *jvm; JNIEnv *env; const JNINativeInterface_ *t; };
static bool begin(J &j, Ctx *ctx, int frame) {
    if (!ctx || !ctx->jvm || !ctx->world || !ctx->player || !ctx->in_game) return false;
    j.jvm = (Jvm *)ctx->jvm;
    if (!j.jvm->env || !j.jvm->ids) return false;
    j.env = j.jvm->env;
    j.t = slinky_jni(j.env);
    if (!j.t || j.t->PushLocalFrame(j.env, frame) < 0) {
        if (j.t && j.t->ExceptionCheck(j.env)) j.t->ExceptionClear(j.env);
        return false;
    }
    return true;
}
static inline void end(J &j) { j.t->PopLocalFrame(j.env, nullptr); }
static inline bool exc(J &j) {
    if (!j.t->ExceptionCheck(j.env)) return false;
    j.t->ExceptionClear(j.env);
    return true;
}

// first block hit on a -> b (World.rayTraceBlocks(a, b, false, true, false)), chunked; returns the fraction (0..1)
// or -1, the hit point and the block cell
static double trace_blocks(Jvm *jvm, void *world, FbV3 a, FbV3 b, FbV3 *hit, FbBox *block) {
    FbV3 d = sub(b, a);
    double l = len(d);
    if (l <= 1e-7) return -1.0;
    int n = (int)(l / RAY_CHUNK) + 1;
    auto t = JNI(jvm);
    for (int k = 0; k < n; k++) {
        FbV3 s = add(a, mul(d, (double)k / n)), e = add(a, mul(d, (double)(k + 1) / n));
        jobject from = java_new_vec3_init(jvm, s);
        jobject to = java_new_vec3_init(jvm, e);
        if (!from || !to) {
            if (t->ExceptionCheck(jvm->env)) t->ExceptionClear(jvm->env);
            return -1.0;
        }
        jobject mop = java_world_ray_trace_blocks(jvm, (jobject)world, from, to, false, true, false);
        if (t->ExceptionCheck(jvm->env)) { t->ExceptionClear(jvm->env); mop = nullptr; }
        t->DeleteLocalRef(jvm->env, from);
        t->DeleteLocalRef(jvm->env, to);
        if (!mop) continue;
        jobject hv = java_get_moving_object_position_hit_vec(jvm, mop);
        if (!hv) { t->DeleteLocalRef(jvm->env, mop); continue; }
        *hit = java_get_vec3_x_coord(jvm, hv);
        FbV3 bp = java_get_moving_object_position_block_x(jvm, mop);
        block->lo = bp;
        block->hi = add(bp, v3(1, 1, 1));
        t->DeleteLocalRef(jvm->env, hv);
        t->DeleteLocalRef(jvm->env, mop);
        double f = len(sub(*hit, a)) / l;
        return f > 1.0 ? 1.0 : f;
    }
    return -1.0;
}

// World.getCollisionBoxes(region) -> cbox; returns the count, -1 unavailable / budget used up, -2 more than
// MAX_CBOX boxes (unless `truncate`, then the first MAX_CBOX)
static int query_boxes(J &j, void *world, FbBox q, bool truncate) {
    JIds *ids = j.jvm->ids;
    cbox_n = 0;
    if (!m_collision_boxes || !ids->AxisAlignedBB || !ids->AxisAlignedBB__init_ || !ids->List_size || !ids->List_get) return -1;
    if (query_budget <= 0) return -1;
    query_budget--;
    if (j.t->PushLocalFrame(j.env, 16) < 0) { exc(j); return -1; }
    int r = -1;
    jobject bb = j.t->NewObject(j.env, ids->AxisAlignedBB, ids->AxisAlignedBB__init_, q.lo.x, q.lo.y, q.lo.z, q.hi.x, q.hi.y, q.hi.z);
    jobject list = (exc(j) || !bb) ? nullptr : j.t->CallObjectMethod(j.env, (jobject)world, m_collision_boxes, bb);
    if (exc(j)) list = nullptr;
    if (list) {
        int n = j.t->CallIntMethod(j.env, list, ids->List_size);
        if (exc(j)) n = 0;
        if (n > MAX_CBOX && !truncate) {
            r = -2;
        } else {
            for (int i = 0; i < n && cbox_n < MAX_CBOX; i++) {
                jobject b = j.t->CallObjectMethod(j.env, list, ids->List_get, i);
                if (exc(j) || !b) continue;
                cbox[cbox_n++] = java_get_axis_aligned_bb_min_x(j.jvm, b);
                j.t->DeleteLocalRef(j.env, b);
            }
            r = cbox_n;
        }
    }
    j.t->PopLocalFrame(j.env, nullptr);
    return r;
}

// BlockUtils.getSelectedBounds: setBlockBoundsBasedOnState + getSelectedBoundingBox, a full cube when null
static FbBox selected_bounds(J &j, void *world, int x, int y, int z) {
    FbBox r = {{(double)x, (double)y, (double)z}, {(double)x + 1, (double)y + 1, (double)z + 1}};
    JIds *ids = j.jvm->ids;
    if (!m_selected_bb || !ids->World_getBlockState || !ids->_init__getBlock || !ids->BlockPos || !ids->BlockPos__init_) return r;
    if (j.t->PushLocalFrame(j.env, 8) < 0) { exc(j); return r; }
    jobject pos = j.t->NewObject(j.env, ids->BlockPos, ids->BlockPos__init_, x, y, z);
    jobject state = (exc(j) || !pos) ? nullptr : j.t->CallObjectMethod(j.env, (jobject)world, (jmethodID)ids->World_getBlockState, pos);
    jobject block = (exc(j) || !state) ? nullptr : j.t->CallObjectMethod(j.env, state, ids->_init__getBlock);
    if (exc(j)) block = nullptr;
    if (block) {
        if (m_set_bounds) {
            j.t->CallVoidMethod(j.env, block, m_set_bounds, (jobject)world, pos);
            exc(j);
        }
        jobject bb = j.t->CallObjectMethod(j.env, block, m_selected_bb, (jobject)world, pos);
        if (!exc(j) && bb) r = java_get_axis_aligned_bb_min_x(j.jvm, bb);
    }
    j.t->PopLocalFrame(j.env, nullptr);
    return r;
}
// Jade zuWi / NImOm8: the hit block's selected bounds plus every face neighbour whose bounds (grown 0.08) hold the hit
static FbBox block_highlight(J &j, void *world, int x, int y, int z, FbV3 hit) {
    static const int off[6][3] = {{0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0}};
    FbBox r = selected_bounds(j, world, x, y, z);
    for (int f = 0; f < 6; f++) {
        FbBox n = selected_bounds(j, world, x + off[f][0], y + off[f][1], z + off[f][2]);
        if (inside(grow(n, 0.08, 0.08), hit)) r = hull(r, n);
    }
    return r;
}

// Jade SXdjHn5 / traceProjectedPath step loop: from base, `steps` steps of `m`. Each step sweeps the fireball box
// (feet at the point) against the block collision boxes touching the step (Jade rayTraceBlocksExpanded: boxes grown
// by half the width sideways and the height downwards), then, when `er` is set, against the entity boxes (grown by
// half the width + 0.3 sideways, the height + 0.3 down, 0.3 up) up to the block hit. Nearest hit of the step wins.
struct EntRule { int self, shooter, age0; };
struct SweepHit { unsigned char kind; int ent; double ticks; FbV3 p; int bx, by, bz; };
enum { SW_NONE = 0, SW_BLOCK = 1, SW_ENTITY = 2 };

static void sweep(J &j, void *world, FbV3 base, FbV3 m, int steps, double w, double h, bool stop_below, const EntRule *er, SweepHit *out) {
    out->kind = SW_NONE;
    double ml2 = dot(m, m);
    if (ml2 <= 1e-7 || steps <= 0) return;
    double hw = w * 0.5;
    // no World.getCollisionBoxes: blocks come from one centre-line World.rayTraceBlocks instead
    bool legacy = !m_collision_boxes;
    double legacy_t = -1.0;
    FbV3 legacy_p = {};
    FbBox legacy_cell = {};
    if (legacy) {
        FbV3 mid = v3(0, h * 0.5, 0), a = add(base, mid);
        double f = trace_blocks(j.jvm, world, a, add(a, mul(m, (double)steps)), &legacy_p, &legacy_cell);
        if (f >= 0.0) { legacy_t = f * steps; legacy_p = sub(legacy_p, mid); }
        cbox_n = 0;
    }
    int per = (int)(SWEEP_CHUNK / __builtin_sqrt(ml2));
    if (per < 1) per = 1;
    int chunk_end = 0;
    for (int k = 0; k < steps; k++) {
        FbV3 a = add(base, mul(m, (double)k)), b = add(a, m);
        if (!legacy && k >= chunk_end) {
            int n = per < steps - k ? per : steps - k;
            int r;
            for (;;) {
                FbBox region = hull(feet_box(a, w, h), feet_box(add(base, mul(m, (double)(k + n))), w, h));
                r = query_boxes(j, world, region, n == 1);
                if (r == -2 && n > 1) { n >>= 1; continue; }
                break;
            }
            if (r == -1) return;               // budget used up: no hit beyond this point
            chunk_end = k + n;
        }
        FbBox mask = hull(feet_box(a, w, h), feet_box(b, w, h));
        double floor_y = __builtin_floor(mask.lo.y);
        double best = 1e300;
        int bi = -1;
        FbV3 bp = b;
        for (int i = 0; i < cbox_n; i++) {
            const FbBox &c = cbox[i];
            // Jade scans block layers from floor(minY) and keeps the collision boxes intersecting the step box
            if (c.lo.y < floor_y || !overlaps(c, mask)) continue;
            FbBox e = expand_jade(c, hw, h, 0.0);
            double t;
            if (!mc_intercept(a, m, e, &t)) {
                if (!inside(e, a)) continue;
                t = 0.0;
            }
            FbV3 p = add(a, mul(m, t));
            double d2 = dist2(p, a);
            if (d2 + 1e-7 < best) { best = d2; bi = i; bp = p; }
        }
        if (legacy && legacy_t >= 0.0 && (int)legacy_t == k) {
            bi = 0;
            bp = legacy_p;
            best = dist2(bp, a);
        }
        int ei = -1;
        FbV3 ep = b;
        if (er) {
            FbV3 seg = sub(bp, a);
            for (int i = 0; i < box_count; i++) {
                if (boxes[i].id == er->self) continue;
                if (boxes[i].id == er->shooter && er->age0 + k < 25) continue;   // Jade: shooter immune while age < 25
                FbBox g = expand_jade(boxes[i].box, hw, h, BOX_MARGIN);
                double t;
                if (!mc_intercept(a, seg, g, &t)) {
                    if (!inside(g, a)) continue;
                    t = 0.0;
                }
                FbV3 p = add(a, mul(seg, t));
                double d2 = dist2(p, a);
                if (d2 + 1e-7 < best) { best = d2; ei = i; ep = p; }
            }
        }
        if (ei >= 0) {
            out->kind = SW_ENTITY;
            out->ent = ei;
            out->p = ep;
            out->ticks = k + seg_ratio(a, b, ep);
            return;
        }
        if (bi >= 0) {
            out->kind = SW_BLOCK;
            out->ent = -1;
            out->p = bp;
            FbV3 cell = legacy ? legacy_cell.lo : cbox[bi].lo;
            out->bx = (int)__builtin_floor(cell.x);
            out->by = (int)__builtin_floor(cell.y);
            out->bz = (int)__builtin_floor(cell.z);
            out->ticks = k + seg_ratio(a, b, bp);
            return;
        }
        if (stop_below && b.y < -64.0) return;   // Jade stops once the path drops below y -64
    }
}

// collidable entities (minus armor stands) overlapping `area`; the local player is always added
static void collect_boxes(J &j, Ctx *ctx, jobject list, int n, FbBox area) {
    box_count = 0;
    you_box_ok = 0;
    Jvm *jvm = j.jvm;
    jobject bb = java_get_entity_bounding_box(jvm, ctx->player);
    if (bb) {
        you_box = java_get_axis_aligned_bb_min_x(jvm, bb);
        you_box_ok = 1;
        j.t->DeleteLocalRef(j.env, bb);
        boxes[box_count].box = you_box;
        boxes[box_count].id = java_get_entity_entity_id(jvm, ctx->player);
        boxes[box_count].you = 1;
        box_count++;
    }
    for (int i = 0; i < n && box_count < MAX_BOXES; i++) {
        int kind = i < MAX_KINDS ? kinds[i] : -2;
        if (kind == KIND_ARMOR_STAND) continue;
        jobject e = java_call_list_get(jvm, list, i);
        if (!e) continue;
        if (kind == -2 && java_call_static_entity_list_get_entity_id(jvm, e) == KIND_ARMOR_STAND) {
            j.t->DeleteLocalRef(j.env, e);
            continue;
        }
        // canBeCollidedWith also keeps large fireballs (Jade tests them too); small fireballs / skulls say false
        if (j.t->IsSameObject(j.env, e, (jobject)ctx->player) || !java_call_entity_can_be_collided_with(jvm, e)) {
            j.t->DeleteLocalRef(j.env, e);
            continue;
        }
        jobject b = java_get_entity_bounding_box(jvm, e);
        if (b) {
            FbBox box = java_get_axis_aligned_bb_min_x(jvm, b);
            j.t->DeleteLocalRef(j.env, b);
            if (overlaps(box, area)) {
                boxes[box_count].box = box;
                boxes[box_count].id = java_get_entity_entity_id(jvm, e);
                boxes[box_count].you = 0;
                box_count++;
            }
        }
        j.t->DeleteLocalRef(j.env, e);
    }
}

// ================================================================================================
// Blast radius, ported from Stitch (modules/visual/explosionRadius.cpp, "Explosion Radius"), as close to 1:1 as the
// build allows.
//
// Solve (Stitch SolveBlastChances): 1.8.9 Explosion.doExplosionA casts 1352 rays from the centre (the 16x16x16 grid
// surface), each starting at power * (0.7 + random * 0.6) and losing 0.225 per 0.3 step plus (resistance + 0.3) * 0.3
// in every non-air block. A ray breaks a block when its start exceeds everything spent before and on it, so with the
// start uniform in [0.7, 1.3] * power, P(ray breaks it) = min(1, (1.3 * power - spent) / (0.6 * power)); a block
// survives only if every ray fails. Marched once at the highest factor, where every ray goes furthest. Resistance is
// Stitch's table of 1.8.9 getExplosionResistance() values per block id (blast_block_resistance). Blocks the blast
// breaks with a 50 %+ chance are shown, except open blocks (air, plants and anything else with no blast resistance):
// those are open air to the surface.
//
// Shape (Stitch BuildBlastShape): every active blast merged into one shell: the faces of broken blocks that look onto
// open cells (the air and plants next to them), merged into rectangles per plane, and the lines where that surface
// ends or turns (none inside a flat area). What is buried in the ground is left out. Built on the tick, only when the
// set of solved blasts changes; a frame only draws it.
//
// Draw (Stitch DrawShellWorld): the render-world event runs right before the depth-only clear that precedes the
// first-person hand (render_world_events, glClear(GL_DEPTH_BUFFER_BIT)), which is where Stitch's world depth pass
// draws: depth test on against the world, no depth writes, depth range pulled toward the camera so a face on a block
// face wins. A fill that firms up over the countdown plus the outline (Stitch BlastColors). Faces that look away from
// the camera or lie within a block of it are skipped. With a shader pack (event shader flag) it is drawn on top, as
// Stitch's swap-time fallback.
// ================================================================================================
enum { BLAST_R = 12, BLAST_SIDE = 2 * BLAST_R + 1, BLAST_CELLS = BLAST_SIDE * BLAST_SIDE * BLAST_SIDE,
       MAX_BLAST = 768, MAX_BLAST_OPEN = 1536, BLAST_LOOKUPS = 6000, BLAST_SLOTS = MAX_FIREBALLS + 1 };
struct BlastCell { signed char dx, dy, dz; unsigned char sure; };   // offset from the cube centre; sure: chance 0..255
struct Blast {
    int id; unsigned char used, seen, valid; int kx, ky, kz; float power;
    int cx, cy, cz;          // cube centre block (the offsets are from here)
    unsigned gen;            // bumped on every solve (the shell is rebuilt when a gen it was built from changes)
    int count, open_count;
    BlastCell cells[MAX_BLAST];          // the blocks it breaks
    BlastCell open[MAX_BLAST_OPEN];      // the open cells next to them: the surface looks onto these
};
static Blast blasts[BLAST_SLOTS];               // the last slot is your held fire charge (id -2)
static unsigned blast_gen_counter;
static float blast_dirs[1352][3];
static int blast_dir_n;
static float cell_res[BLAST_CELLS];             // this compute's cells: -1 air, -2 unknown (budget), else resistance
static float cell_surv[BLAST_CELLS];           // chance the block survives (product over the rays)
static unsigned short cell_stamp[BLAST_CELLS], blast_stamp;

// Stitch's constants
static const float BLAST_RAY_FACTOR_MAX = 1.3f;    // Explosion.doExplosionA's ray strength factor at its highest
static const float BLAST_SHOWN_CHANCE = 0.5f;      // shown when the blast breaks it with at least this chance
static const float BLAST_NEAR_SKIP_SQ = 1.0f;      // surface within a block of the eye is left out
static const float BLAST_LINE_WIDTH = 1.25f;
static const double BLAST_FACE_DEPTH_PULL = 4e-6;  // parts of the depth range the faces / lines are pulled forward
static const double BLAST_LINE_DEPTH_PULL = 4e-5;
static const double FIREBALL_LAUNCH_SPEED = 1.6;   // Stitch tuning "fireball_launch_speed" (a held fire charge)
static const float BLAST_COUNTDOWN_BASE = 3.0f;    // the blast firms up over the last 3 s before impact

static inline bool blast_on() { return trajectories_blast_radius.value != 0; }

static void blast_init_dirs() {
    if (blast_dir_n) return;
    // Stitch BlastRays: the same float arithmetic per ray, in the solver's order (x, then y, then z)
    const int steps = 16;
    for (int a = 0; a < steps; a++)
        for (int b = 0; b < steps; b++)
            for (int c = 0; c < steps; c++) {
                if (a != 0 && a != steps - 1 && b != 0 && b != steps - 1 && c != 0 && c != steps - 1) continue;
                float x = (float)a / (float)(steps - 1) * 2.0f - 1.0f;
                float y = (float)b / (float)(steps - 1) * 2.0f - 1.0f;
                float z = (float)c / (float)(steps - 1) * 2.0f - 1.0f;
                float l = __builtin_sqrtf(x * x + y * y + z * z);
                if (l < 1e-4f) continue;
                blast_dirs[blast_dir_n][0] = x / l;
                blast_dirs[blast_dir_n][1] = y / l;
                blast_dirs[blast_dir_n][2] = z / l;
                blast_dir_n++;
            }
}

static inline int ifloor(double v) { int i = (int)v; return (double)i > v ? i - 1 : i; }
static inline int ifloorf(float v) { int i = (int)v; return (float)i > v ? i - 1 : i; }
static inline double dceil(double v) { double f = __builtin_floor(v); return f < v ? f + 1.0 : f; }   // no ceil import

// Stitch ExplosionRadius::GetBlockResistance: Explosion consumes getExplosionResistance() (blockResistance / 5, where
// blockResistance is the larger of resistance x 3 and hardness x 5), not the raw resistance field. Every vanilla 1.8.9
// id, read from the Block registry; not server overrides.
static float blast_block_resistance(int id) {
    switch (id) {
    case 0: case 6: case 31: case 32: case 36: case 37: case 38: case 39: case 40: case 46: case 50: case 51: case 55:
    case 59: case 75: case 76: case 83: case 90: case 93: case 94: case 104: case 105: case 111: case 115: case 131:
    case 132: case 140: case 141: case 142: case 149: case 150: case 165: case 175:
        return 0.0f;   // air, plants, torches, redstone, TNT, slime, ...
    case 78: case 171:
        return 0.1f;   // snow layer, carpet
    case 18: case 26: case 80: case 99: case 100: case 106: case 151: case 161: case 178:
        return 0.2f;   // leaves, bed, snow block, mushroom blocks, vine, daylight detectors
    case 20: case 89: case 95: case 102: case 123: case 124: case 160: case 169:
        return 0.3f;   // glass, glowstone, stained glass, panes, redstone lamps, sea lantern
    case 65: case 81: case 87:
        return 0.4f;   // ladder, cactus, netherrack
    case 3: case 12: case 29: case 33: case 34: case 69: case 70: case 72: case 77: case 79: case 88: case 92: case 117:
    case 143: case 147: case 148: case 170: case 174:
        return 0.5f;   // dirt, sand, pistons, levers, plates, buttons, ice, soul sand, cake, brewing stand, hay
    case 2: case 13: case 19: case 60: case 82: case 110:
        return 0.6f;   // grass, gravel, sponge, farmland, clay, mycelium
    case 27: case 28: case 66: case 157:
        return 0.7f;   // rails
    case 97:
        return 0.75f;  // silverfish block
    case 24: case 25: case 35: case 128: case 155: case 156: case 179: case 180:
        return 0.8f;   // sandstone, note block, wool, quartz, red sandstone
    case 63: case 68: case 86: case 91: case 103: case 144: case 176: case 177:
        return 1.0f;   // signs, pumpkin, jack o'lantern, melon, skull, banners
    case 47:
        return 1.5f;   // bookshelf
    case 17: case 118: case 162:
        return 2.0f;   // logs, cauldron
    case 54: case 58: case 146:
        return 2.5f;   // chests, crafting table
    case 5: case 14: case 15: case 16: case 21: case 22: case 53: case 56: case 64: case 73: case 74: case 85: case 96:
    case 107: case 125: case 126: case 127: case 129: case 134: case 135: case 136: case 138: case 153: case 163:
    case 164: case 183: case 184: case 185: case 186: case 187: case 188: case 189: case 190: case 191: case 192:
    case 193: case 194: case 195: case 196: case 197:
        return 3.0f;   // planks, ores, wooden stairs / doors / fences / slabs, trapdoor, cocoa, beacon
    case 23: case 61: case 62: case 158:
        return 3.5f;   // dispenser, furnaces, dropper
    case 30:
        return 4.0f;   // cobweb
    case 159: case 172:
        return 4.2f;   // stained / hardened clay
    case 154:
        return 4.8f;   // hopper
    case 52: case 71: case 167:
        return 5.0f;   // mob spawner, iron door, iron trapdoor
    case 1: case 4: case 41: case 42: case 43: case 44: case 45: case 48: case 57: case 67: case 84: case 98: case 101:
    case 108: case 109: case 112: case 113: case 114: case 133: case 139: case 152: case 168: case 173: case 181:
    case 182:
        return 6.0f;   // stone, cobble, metal blocks, stone slabs / stairs, bricks, iron bars, walls, prismarine
    case 121: case 122:
        return 9.0f;   // end stone, dragon egg
    case 8: case 9: case 10: case 11:
        return 100.0f; // water, lava
    case 130:
        return 600.0f; // ender chest
    case 49: case 116: case 145:
        return 1200.0f;   // obsidian, enchanting table, anvil
    case 7: case 119: case 120: case 137: case 166:
        return 3600000.0f;   // bedrock, end portal (frame), command block, barrier
    default:
        return 2.5f;   // not a vanilla 1.8.9 id
    }
}

// resistance of the block at x,y,z (-1 air, -2 unknown), one World.getBlockState per cell per compute
static float blast_resistance(J &j, void *world, int x, int y, int z, int *lookups) {
    JIds *ids = j.jvm->ids;
    if (*lookups <= 0) return -2.0f;
    (*lookups)--;
    if (j.t->PushLocalFrame(j.env, 8) < 0) { exc(j); return -2.0f; }
    float r = -2.0f;
    jobject pos = j.t->NewObject(j.env, ids->BlockPos, ids->BlockPos__init_, x, y, z);
    jobject state = (exc(j) || !pos) ? nullptr : j.t->CallObjectMethod(j.env, (jobject)world, (jmethodID)ids->World_getBlockState, pos);
    jobject block = (exc(j) || !state) ? nullptr : j.t->CallObjectMethod(j.env, state, ids->_init__getBlock);
    if (exc(j)) block = nullptr;
    if (block) {
        int id = j.t->CallStaticIntMethod(j.env, (jclass)ids->Block, ids->Block_getIdFromBlock, block);
        if (exc(j)) id = -1;
        if (id == 0) r = -1.0f;
        else if (id > 0) r = blast_block_resistance(id);
    }
    j.t->PopLocalFrame(j.env, nullptr);
    return r;
}

// open to the surface: air, or a block with no blast resistance (Stitch isOpen); unknown counts as solid
static inline bool res_open(float r) { return r == -1.0f || r == 0.0f; }

static void blast_compute(J &j, void *world, FbV3 c, float power, Blast *out) {
    out->count = 0;
    out->open_count = 0;
    out->valid = 1;
    out->gen = ++blast_gen_counter;
    JIds *ids = j.jvm->ids;
    if (!ids->World_getBlockState || !ids->_init__getBlock || !ids->Block_getIdFromBlock ||
        !ids->Block || !ids->BlockPos || !ids->BlockPos__init_) { out->valid = 0; return; }
    blast_init_dirs();
    if (++blast_stamp == 0) {
        __builtin_memset(cell_stamp, 0, sizeof cell_stamp);
        blast_stamp = 1;
    }
    const float cxf = (float)c.x, cyf = (float)c.y, czf = (float)c.z;
    out->cx = ifloorf(cxf); out->cy = ifloorf(cyf); out->cz = ifloorf(czf);
    const int ox = out->cx - BLAST_R, oy = out->cy - BLAST_R, oz = out->cz - BLAST_R;
    int lookups = BLAST_LOOKUPS;
    const float max_energy = power * BLAST_RAY_FACTOR_MAX;
    for (int d = 0; power > 0.0f && d < blast_dir_n; d++) {
        float spent = 0.0f;
        float px = cxf, py = cyf, pz = czf;
        int last = -1;
        while (max_energy - spent > 0.0f) {
            int x = ifloorf(px), y = ifloorf(py), z = ifloorf(pz);
            if (y < 0 || y >= 256) break;                // Stitch: a ray leaving the world ends
            int lx = x - ox, ly = y - oy, lz = z - oz;
            if (lx < 0 || ly < 0 || lz < 0 || lx >= BLAST_SIDE || ly >= BLAST_SIDE || lz >= BLAST_SIDE) break;
            int k = (lx * BLAST_SIDE + ly) * BLAST_SIDE + lz;
            if (cell_stamp[k] != blast_stamp) {
                cell_stamp[k] = blast_stamp;
                cell_surv[k] = 1.0f;
                cell_res[k] = blast_resistance(j, world, x, y, z, &lookups);
            }
            float res = cell_res[k];
            if (res == -2.0f) break;                 // unknown (lookup budget used up): treat as solid
            if (res >= 0.0f) {
                spent += (res + 0.3f) * 0.3f;
                // the first step in a block is this ray's best chance at it
                if (max_energy - spent > 0.0f && k != last) {
                    float chance = (max_energy - spent) / (power * 0.6f);
                    if (chance > 1.0f) chance = 1.0f;
                    cell_surv[k] *= 1.0f - chance;
                }
            }
            last = k;
            spent += 0.225f;
            px += blast_dirs[d][0] * 0.3f;
            py += blast_dirs[d][1] * 0.3f;
            pz += blast_dirs[d][2] * 0.3f;
        }
    }
    for (int lx = 0; lx < BLAST_SIDE; lx++)
        for (int ly = 0; ly < BLAST_SIDE; ly++)
            for (int lz = 0; lz < BLAST_SIDE; lz++) {
                int k = (lx * BLAST_SIDE + ly) * BLAST_SIDE + lz;
                if (cell_stamp[k] != blast_stamp || cell_res[k] < 0.0f || out->count >= MAX_BLAST) continue;
                if (res_open(cell_res[k])) continue;    // plants and the like are open air, not shown
                float chance = 1.0f - cell_surv[k];
                if (chance < BLAST_SHOWN_CHANCE) continue;
                BlastCell *cl = &out->cells[out->count++];
                cl->dx = (signed char)(lx - BLAST_R); cl->dy = (signed char)(ly - BLAST_R); cl->dz = (signed char)(lz - BLAST_R);
                cl->sure = (unsigned char)(chance * 255.0f + 0.5f);
            }
    // the open cells beside the blocks it breaks: the surface is where they meet (read now when no ray reached them)
    static const int nb[6][3] = {{-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}};
    lookups += 2000;
    for (int i = 0; i < out->count; i++) {
        const BlastCell *b = &out->cells[i];
        for (int f = 0; f < 6; f++) {
            int lx = b->dx + BLAST_R + nb[f][0], ly = b->dy + BLAST_R + nb[f][1], lz = b->dz + BLAST_R + nb[f][2];
            if (lx < 0 || ly < 0 || lz < 0 || lx >= BLAST_SIDE || ly >= BLAST_SIDE || lz >= BLAST_SIDE) continue;
            int y = oy + ly;
            if (y < 0 || y >= 256) continue;
            int k = (lx * BLAST_SIDE + ly) * BLAST_SIDE + lz;
            if (cell_stamp[k] != blast_stamp) {
                cell_stamp[k] = blast_stamp;
                cell_surv[k] = 1.0f;
                cell_res[k] = blast_resistance(j, world, ox + lx, y, oz + lz, &lookups);
            }
            if (!res_open(cell_res[k]) || cell_surv[k] < -0.5f) continue;   // solid, or already listed
            if (out->open_count >= MAX_BLAST_OPEN) continue;
            cell_surv[k] = -1.0f;                         // mark listed (an open cell is never a shown block)
            BlastCell *o = &out->open[out->open_count++];
            o->dx = (signed char)(lx - BLAST_R); o->dy = (signed char)(ly - BLAST_R); o->dz = (signed char)(lz - BLAST_R);
            o->sure = 0;
        }
    }
}

static Blast *blast_slot(int id) {
    if (id == -2) return &blasts[BLAST_SLOTS - 1];
    Blast *free_slot = nullptr;
    for (int i = 0; i < BLAST_SLOTS - 1; i++) {
        if (blasts[i].used && blasts[i].id == id) return &blasts[i];
        if (!blasts[i].used && !free_slot) free_slot = &blasts[i];
    }
    return free_slot;
}
// recompute only when the landing spot moved by half a block or the power changed
static void blast_update(J &j, void *world, int id, FbV3 c) {
    Blast *b = blast_slot(id);
    if (!b) return;
    float power = trajectories_blast_power.value;
    int kx = ifloor(c.x * 2.0), ky = ifloor(c.y * 2.0), kz = ifloor(c.z * 2.0);
    bool same = b->used && b->id == id && b->kx == kx && b->ky == ky && b->kz == kz && b->power == power;
    b->used = 1;
    b->seen = 1;
    if (same) return;
    b->id = id;
    b->kx = kx; b->ky = ky; b->kz = kz;
    b->power = power;
    if (j.t->PushLocalFrame(j.env, 16) < 0) { exc(j); b->valid = 0; b->count = 0; b->open_count = 0; return; }
    blast_compute(j, world, c, power, b);
    j.t->PopLocalFrame(j.env, nullptr);
}
static const Blast *blast_find(int id) {
    for (int i = 0; i < BLAST_SLOTS; i++)
        if (blasts[i].used && blasts[i].id == id && blasts[i].valid) return &blasts[i];
    return nullptr;
}
// after a scan: free the slots of fireballs that are gone (the held slot is managed by scan_held)
static void blast_prune() {
    for (int i = 0; i < BLAST_SLOTS - 1; i++) {
        if (blasts[i].used && !blasts[i].seen) blasts[i].used = 0;
        blasts[i].seen = 0;
    }
}

// ---- the shell (Stitch BlastShape / BuildBlastShape) ----
// A face direction: axis * 2 + (1 when it faces +axis): 0 -x, 1 +x, 2 -y, 3 +y, 4 -z, 5 +z.
static const int kDirStep[6][3] = {{-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}};
enum { SHELL_MAX_BLOCKS = 4096, SHELL_MAX_OPEN = 8192, SHELL_MAX_FACES = 4096, SHELL_MAX_EDGES = 8192,
       SHELL_MAX_SEGS = 16384, SHELL_MAX_PARTS = BLAST_SLOTS };
// a rectangle of the surface: neighbouring block faces in one plane, merged (axis = dir / 2; u, v the other two axes)
struct ShellFace { int dir, plane, u0, u1, v0, v1; };
// a line along axis e at fixed coordinates f1 (axis e + 1) and f2 (axis e + 2), from s0 to s1, between faces a < b
struct ShellEdge { int e, f1, f2, s0, s1, dir_a, dir_b; };
struct ShellSeg { int e, f1, f2, dir_a, dir_b, start; };
struct ShellCell { int plane, v, u; };
static ShellFace shell_faces[SHELL_MAX_FACES];
static ShellEdge shell_edges[SHELL_MAX_EDGES];
static int shell_face_n, shell_edge_n;
static ShellSeg shell_segs[SHELL_MAX_SEGS];
static ShellCell shell_cells[SHELL_MAX_BLOCKS];
static int shell_block_xyz[SHELL_MAX_BLOCKS][3];
static int shell_block_n;
// what the shell was built from: (slot, gen) per blast
static int shell_part_slot[SHELL_MAX_PARTS];
static unsigned shell_part_gen[SHELL_MAX_PARTS];
static int shell_part_n;
static float held_travel_ticks = -1.0f;    // your held fire charge: ticks from launch to impact (Stitch impactSeconds)

// open-addressing sets of packed block positions; a slot stays taken after removal (live = 0)
struct PSet { unsigned long long *keys; unsigned char *live; unsigned mask; int count; };
static unsigned long long pset_keys_s[SHELL_MAX_BLOCKS * 2], pset_keys_o[SHELL_MAX_OPEN * 2], pset_keys_l[SHELL_MAX_BLOCKS * 2];
static unsigned char pset_live_s[SHELL_MAX_BLOCKS * 2], pset_live_o[SHELL_MAX_OPEN * 2], pset_live_l[SHELL_MAX_BLOCKS * 2];
static PSet set_s = {pset_keys_s, pset_live_s, SHELL_MAX_BLOCKS * 2 - 1, 0};   // the blocks it breaks
static PSet set_o = {pset_keys_o, pset_live_o, SHELL_MAX_OPEN * 2 - 1, 0};     // the open cells next to them
static PSet set_l = {pset_keys_l, pset_live_l, SHELL_MAX_BLOCKS * 2 - 1, 0};   // greedy rectangles: cells left
static const unsigned long long PSET_EMPTY = ~0ull;

static inline unsigned long long pack_pos(int x, int y, int z) {
    return ((unsigned long long)((unsigned)(x + 0x2000000) & 0x3ffffffu) << 38) |
           ((unsigned long long)((unsigned)(y + 2048) & 0xfffu) << 26) |
           (unsigned long long)((unsigned)(z + 0x2000000) & 0x3ffffffu);
}
static inline unsigned pset_hash(unsigned long long k) {
    k ^= k >> 33; k *= 0xff51afd7ed558ccdull; k ^= k >> 33; k *= 0xc4ceb9fe1a85ec53ull; k ^= k >> 33;
    return (unsigned)k;
}
static void pset_clear(PSet &s) {
    __builtin_memset(s.keys, 0xff, (s.mask + 1) * sizeof(unsigned long long));
    __builtin_memset(s.live, 0, s.mask + 1);
    s.count = 0;
}
// slot of the key, or of the empty slot where it would go
static inline unsigned pset_find(const PSet &s, unsigned long long k) {
    unsigned i = pset_hash(k) & s.mask;
    while (s.keys[i] != PSET_EMPTY && s.keys[i] != k) i = (i + 1) & s.mask;
    return i;
}
static inline bool pset_has(const PSet &s, int x, int y, int z) {
    unsigned i = pset_find(s, pack_pos(x, y, z));
    return s.keys[i] != PSET_EMPTY && s.live[i];
}
static inline bool pset_add(PSet &s, int x, int y, int z) {   // false: full (kept at most half full) or present
    unsigned long long k = pack_pos(x, y, z);
    unsigned i = pset_find(s, k);
    if (s.keys[i] == k) { bool added = !s.live[i]; s.live[i] = 1; return added; }
    if ((unsigned)(s.count + 1) * 2 > s.mask + 1) return false;
    s.keys[i] = k;
    s.live[i] = 1;
    s.count++;
    return true;
}
static inline void pset_remove(PSet &s, int x, int y, int z) {
    unsigned i = pset_find(s, pack_pos(x, y, z));
    if (s.keys[i] != PSET_EMPTY) s.live[i] = 0;
}

static int cmp_cell(const void *pa, const void *pb) {
    const ShellCell *a = (const ShellCell *)pa, *b = (const ShellCell *)pb;
    if (a->plane != b->plane) return a->plane < b->plane ? -1 : 1;
    if (a->v != b->v) return a->v < b->v ? -1 : 1;
    if (a->u != b->u) return a->u < b->u ? -1 : 1;
    return 0;
}
static int cmp_seg(const void *pa, const void *pb) {
    const ShellSeg *a = (const ShellSeg *)pa, *b = (const ShellSeg *)pb;
    const int *x = &a->e, *y = &b->e;
    for (int i = 0; i < 6; i++)
        if (x[i] != y[i]) return x[i] < y[i] ? -1 : 1;
    return 0;
}

// Stitch BuildBlastShape over set_s / set_o (shell_block_xyz lists set_s)
static void shell_build_shape() {
    shell_face_n = 0;
    shell_edge_n = 0;
    int seg_n = 0;
    for (int dir = 0; dir < 6; dir++) {
        const int axis = dir / 2, u = (axis + 1) % 3, v = (axis + 2) % 3;
        const int *n = kDirStep[dir];
        int cell_n = 0;
        for (int bi = 0; bi < shell_block_n; bi++) {
            const int *c = shell_block_xyz[bi];
            const int bx = c[0], by = c[1], bz = c[2];
            if (!pset_has(set_o, bx + n[0], by + n[1], bz + n[2]))
                continue;   // buried (or against a block that stays): not part of the surface
            if (cell_n < SHELL_MAX_BLOCKS) {
                shell_cells[cell_n].plane = c[axis] + (dir & 1);
                shell_cells[cell_n].v = c[v];
                shell_cells[cell_n].u = c[u];
                cell_n++;
            }
            // the face's four sides: a line where the surface does not go on flat onto the next block
            for (int side = 0; side < 6; side++) {
                if (side / 2 == axis) continue;
                const int *t = kDirStep[side];
                const bool next = pset_has(set_s, bx + t[0], by + t[1], bz + t[2]);
                const bool diagonal = pset_has(set_s, bx + t[0] + n[0], by + t[1] + n[1], bz + t[2] + n[2]);
                if (next && !diagonal && pset_has(set_o, bx + t[0] + n[0], by + t[1] + n[1], bz + t[2] + n[2]))
                    continue;   // flat: the next block's face goes on in the same plane
                // outer corner: this block's face toward `side`; inner corner: the face of the block diagonally out,
                // facing back; where the surface just ends the line belongs to this face alone
                const int other = next ? (diagonal ? (side ^ 1) : dir)
                                       : (pset_has(set_o, bx + t[0], by + t[1], bz + t[2]) ? side : dir);
                const int e = 3 - axis - side / 2;
                int fixed[3] = {0, 0, 0};
                fixed[axis] = c[axis] + (dir & 1);
                fixed[side / 2] = c[side / 2] + (side & 1);
                if (seg_n < SHELL_MAX_SEGS) {
                    ShellSeg *s = &shell_segs[seg_n++];
                    s->e = e;
                    s->f1 = fixed[(e + 1) % 3];
                    s->f2 = fixed[(e + 2) % 3];
                    s->dir_a = dir < other ? dir : other;
                    s->dir_b = dir < other ? other : dir;
                    s->start = c[e];
                }
            }
        }
        // greedy rectangles: from each cell left, as far along u as the row goes, then as many rows along v as are whole
        if (cell_n > 1) libc_qsort(shell_cells, (unsigned long long)cell_n, sizeof(ShellCell), cmp_cell);
        pset_clear(set_l);
        for (int i = 0; i < cell_n; i++) pset_add(set_l, shell_cells[i].plane, shell_cells[i].v, shell_cells[i].u);
        for (int i = 0; i < cell_n; i++) {
            const ShellCell cell = shell_cells[i];
            if (!pset_has(set_l, cell.plane, cell.v, cell.u)) continue;
            int u_end = cell.u + 1;
            while (pset_has(set_l, cell.plane, cell.v, u_end)) ++u_end;
            int v_end = cell.v + 1;
            for (;;) {
                bool whole = true;
                for (int uu = cell.u; uu < u_end && whole; ++uu) whole = pset_has(set_l, cell.plane, v_end, uu);
                if (!whole) break;
                ++v_end;
            }
            for (int vv = cell.v; vv < v_end; ++vv)
                for (int uu = cell.u; uu < u_end; ++uu) pset_remove(set_l, cell.plane, vv, uu);
            if (shell_face_n < SHELL_MAX_FACES) {
                ShellFace *f = &shell_faces[shell_face_n++];
                f->dir = dir; f->plane = cell.plane; f->u0 = cell.u; f->u1 = u_end; f->v0 = cell.v; f->v1 = v_end;
            }
        }
    }
    // each line was found from both of its faces: one copy, and straight runs joined into one line
    if (seg_n > 1) libc_qsort(shell_segs, (unsigned long long)seg_n, sizeof(ShellSeg), cmp_seg);
    int uniq = 0;
    for (int i = 0; i < seg_n; i++)
        if (!uniq || cmp_seg(&shell_segs[uniq - 1], &shell_segs[i]) != 0) shell_segs[uniq++] = shell_segs[i];
    for (int i = 0; i < uniq;) {
        const ShellSeg first = shell_segs[i];
        int end_at = first.start + 1;
        int j2 = i + 1;
        while (j2 < uniq && shell_segs[j2].e == first.e && shell_segs[j2].f1 == first.f1 && shell_segs[j2].f2 == first.f2 &&
               shell_segs[j2].dir_a == first.dir_a && shell_segs[j2].dir_b == first.dir_b && shell_segs[j2].start == end_at) {
            ++end_at;
            ++j2;
        }
        if (shell_edge_n < SHELL_MAX_EDGES) {
            ShellEdge *e = &shell_edges[shell_edge_n++];
            e->e = first.e; e->f1 = first.f1; e->f2 = first.f2; e->s0 = first.start; e->s1 = end_at;
            e->dir_a = first.dir_a; e->dir_b = first.dir_b;
        }
        i = j2;
    }
}

static void shell_clear() {
    shell_face_n = shell_edge_n = shell_block_n = 0;
    shell_part_n = 0;
}

// One shell for every active blast (Stitch StageShell's m_shell): the same surface is drawn once however many
// blasts overlap, and its outline does not stack or cross. Rebuilt only when the set of solved blasts changes.
static void shell_refresh(const Blast *const *parts, int count) {
    bool same = count == shell_part_n;
    for (int i = 0; same && i < count; i++)
        same = shell_part_slot[i] == (int)(parts[i] - blasts) && shell_part_gen[i] == parts[i]->gen;
    if (same) return;
    shell_part_n = count;
    for (int i = 0; i < count; i++) {
        shell_part_slot[i] = (int)(parts[i] - blasts);
        shell_part_gen[i] = parts[i]->gen;
    }
    pset_clear(set_s);
    pset_clear(set_o);
    shell_block_n = 0;
    for (int p = 0; p < count; p++) {
        const Blast *b = parts[p];
        for (int i = 0; i < b->count && shell_block_n < SHELL_MAX_BLOCKS; i++) {
            int x = b->cx + b->cells[i].dx, y = b->cy + b->cells[i].dy, z = b->cz + b->cells[i].dz;
            if (!pset_add(set_s, x, y, z)) continue;
            shell_block_xyz[shell_block_n][0] = x;
            shell_block_xyz[shell_block_n][1] = y;
            shell_block_xyz[shell_block_n][2] = z;
            shell_block_n++;
        }
    }
    for (int p = 0; p < count; p++) {
        const Blast *b = parts[p];
        for (int i = 0; i < b->open_count; i++) {
            int x = b->cx + b->open[i].dx, y = b->cy + b->open[i].dy, z = b->cz + b->open[i].dz;
            if (!pset_has(set_s, x, y, z)) pset_add(set_o, x, y, z);   // a cell another blast breaks is not open
        }
    }
    shell_build_shape();
}

// ---- debris (Stitch DebrisParticle): a few sparks thrown up from the blocks the blast breaks ----
struct Debris { float x, y, z, vx, vy, vz, life, max_life, size; };
enum { MAX_DEBRIS = 128 };
static Debris debris[MAX_DEBRIS];
static int debris_n;
static double debris_last_time;
static unsigned debris_rng = 0x9e3779b9u;
static inline float debris_rand() {   // 0..1
    debris_rng = debris_rng * 1664525u + 1013904223u;
    return (float)(debris_rng >> 8) * (1.0f / 16777216.0f);
}
// Stitch Update: per block of each blast, a 1.5 % chance of a spark per pass (a game tick), at most 128 alive
static void debris_spawn(const Blast *const *parts, int count) {
    for (int p = 0; p < count && debris_n < MAX_DEBRIS; p++) {
        const Blast *b = parts[p];
        for (int i = 0; i < b->count && debris_n < MAX_DEBRIS; i++) {
            if (debris_rand() >= 0.015f) continue;
            Debris *d = &debris[debris_n++];
            d->x = (float)(b->cx + b->cells[i].dx) + 0.5f + (debris_rand() - 0.5f) * 0.8f;
            d->y = (float)(b->cy + b->cells[i].dy) + 0.5f + (debris_rand() - 0.5f) * 0.8f;
            d->z = (float)(b->cz + b->cells[i].dz) + 0.5f + (debris_rand() - 0.5f) * 0.8f;
            d->vx = (debris_rand() - 0.5f) * 3.0f;
            d->vy = debris_rand() * 3.5f + 1.0f;
            d->vz = (debris_rand() - 0.5f) * 3.0f;
            d->max_life = 0.4f + debris_rand() * 0.4f;
            d->life = 1.0f;
            d->size = 0.06f + debris_rand() * 0.05f;
        }
    }
}
// Stitch UpdateDebrisParticles: real-time motion with gravity, gone when the life runs out
static void debris_step() {
    double now = time_now();
    float dt = 0.01f;
    if (debris_last_time > 0.0) {
        dt = (float)(now - debris_last_time);
        dt = dt < 0.001f ? 0.001f : (dt > 0.2f ? 0.2f : dt);
    }
    debris_last_time = now;
    int k = 0;
    for (int i = 0; i < debris_n; i++) {
        Debris d = debris[i];
        d.x += d.vx * dt; d.y += d.vy * dt; d.z += d.vz * dt;
        d.vy -= 9.8f * dt;
        d.life -= dt / d.max_life;
        if (d.life > 0.0f) debris[k++] = d;
    }
    debris_n = k;
}

static void blast_clear() {
    for (int i = 0; i < BLAST_SLOTS; i++) blasts[i].used = 0;
    shell_clear();
    debris_n = 0;
    debris_last_time = 0.0;
    held_travel_ticks = -1.0f;
}

// Jade Trajectories SXdjHn5 for one fireball (from base instead of the per-frame position)
static void sim_traj(J &j, Ctx *ctx, Sim *s) {
    s->traj_ok = 1;
    s->ticks = -1.0;
    s->hit_kind = HIT_NONE;
    if (s->mlen2 <= 1e-7) return;
    EntRule er = {s->id, s->shooter, s->age};
    SweepHit h;
    sweep(j, ctx->world, s->base, s->motion, SIM_STEPS, s->w, s->h, true, &er, &h);
    if (h.kind == SW_NONE) return;
    s->ticks = h.ticks;
    s->hit = h.p;
    if (h.kind == SW_ENTITY) {
        s->hit_kind = boxes[h.ent].you ? HIT_YOU : HIT_ENTITY;
        s->hbox = expand_jade(boxes[h.ent].box, s->w * 0.5, s->h, BOX_MARGIN);   // Jade highlights the grown box
    } else {
        s->hit_kind = HIT_BLOCK;
        s->hbox = block_highlight(j, ctx->world, h.bx, h.by, h.bz, h.p);
    }
    // Stitch PredictFireball: onImpact runs before the tick advances pos by motion, so the blast is centred on the
    // fireball's position at the start of the tick it hits in (path[ceil(travel ticks) - 1])
    if (blast_on() && s->kind == KIND_LARGE_FIREBALL) {
        double t = dceil(s->ticks) - 1.0;
        blast_update(j, ctx->world, s->id, add(s->base, mul(s->motion, t < 0.0 ? 0.0 : t)));
    }
}

// Jade Indicators computeFireballImpactTime for one fireball: per step, your box (grown by half the width + 0.3
// sideways, the height + 0.3 down, 0.3 up) or World.rayTraceBlocks(false, true, false) from the feet, whichever first
static void sim_ind(J &j, Ctx *ctx, Sim *s) {
    s->ind_ok = 1;
    s->ind_you = 0;
    s->ind_ticks = -1.0;
    if (s->mlen2 <= 1e-7) return;
    FbV3 a = s->prev, d = mul(s->motion, (double)IND_SIM_STEPS);
    double t_you = -1.0;
    if (you_box_ok) {
        FbBox g = expand_jade(you_box, s->w * 0.5, s->h, BOX_MARGIN);
        double t;
        if (inside(g, a)) t_you = 0.0;
        else if (mc_intercept(a, d, g, &t)) t_you = t * IND_SIM_STEPS;
    }
    double limit = t_you >= 0.0 ? t_you : (double)IND_SIM_STEPS;
    double t_block = -1.0;
    if (limit > 0.0) {
        FbV3 hit;
        FbBox cell;
        double f = trace_blocks(j.jvm, ctx->world, a, add(a, mul(s->motion, limit)), &hit, &cell);
        if (f >= 0.0) t_block = f * limit;
    }
    s->ind_ticks = t_block >= 0.0 ? t_block : t_you;
    s->ind_you = t_block < 0.0 && t_you >= 0.0;
}

static void scan_fireballs(J &j, Ctx *ctx, bool need_entities_anyway, FbBox extra_area) {
    Jvm *jvm = j.jvm;
    lookup(jvm);
    sim_count = 0;
    box_count = 0;
    you_box_ok = 0;
    boxes_for_held = 0;
    query_budget = QUERY_BUDGET;
    jobject list = java_get_world_loaded_entity_list(jvm, ctx->world);
    if (!list) return;
    int n = java_call_list_size(jvm, list);
    jobject fireballs[MAX_FIREBALLS];
    int fb_kind[MAX_FIREBALLS];
    int nf = 0;
    for (int i = 0; i < n; i++) {
        jobject e = java_call_list_get(jvm, list, i);
        if (!e) { if (i < MAX_KINDS) kinds[i] = -1; continue; }
        int kind = java_call_static_entity_list_get_entity_id(jvm, e);
        if (i < MAX_KINDS) kinds[i] = (signed char)(kind >= 0 && kind < 128 ? kind : -1);
        if ((kind == KIND_LARGE_FIREBALL || kind == KIND_SMALL_FIREBALL || kind == KIND_WITHER_SKULL) && nf < MAX_FIREBALLS &&
            !java_get_entity_is_dead(jvm, e)) {
            fb_kind[nf] = kind;
            fireballs[nf++] = e;
            continue;
        }
        j.t->DeleteLocalRef(j.env, e);
    }
    if (!nf && !need_entities_anyway) return;
    // positions + motion first, so the entity pass only reads boxes near the paths
    FbBox area = extra_area;
    bool have_area = need_entities_anyway;
    for (int i = 0; i < nf; i++) {
        Sim *s = &sims[i];
        jobject e = fireballs[i];
        s->kind = fb_kind[i];
        s->id = java_get_entity_entity_id(jvm, e);
        s->w = s->h = s->kind == KIND_LARGE_FIREBALL ? 1.0f : 0.3125f;   // setSize(1, 1) / setSize(0.3125, 0.3125)
        s->pos = java_get_entity_pos_x(jvm, e);
        s->prev = java_get_entity_prev_pos_x(jvm, e);
        FbV3 m = java_get_entity_motion_x(jvm, e);
        if (dot(m, m) <= 1e-7 && f_accel_x && f_accel_y && f_accel_z)
            m = v3(j.t->GetDoubleField(j.env, e, f_accel_x), j.t->GetDoubleField(j.env, e, f_accel_y), j.t->GetDoubleField(j.env, e, f_accel_z));
        s->motion = m;
        s->mlen2 = dot(m, m);
        s->age = java_get_entity_ticks_existed(jvm, e);
        if (s->age < 0) s->age = 0;
        s->interp = s->age > 1 && dist2(s->pos, s->prev) <= 9.0;
        s->base = s->interp ? s->prev : s->pos;
        s->shooter = -1;
        if (f_shooter) {
            jobject sh = j.t->GetObjectField(j.env, e, f_shooter);
            if (sh) { s->shooter = java_get_entity_entity_id(jvm, sh); j.t->DeleteLocalRef(j.env, sh); }
        }
        s->traj_ok = s->ind_ok = 0;
        s->hit_kind = HIT_NONE;
        s->ticks = s->ind_ticks = -1.0;
        FbV3 a = s->base, b = add(s->base, mul(m, (double)SIM_STEPS));
        FbBox seg = grow(hull(feet_box(a, s->w, s->h), feet_box(b, s->w, s->h)), 2.0, 2.0);
        if (!have_area) { area = seg; have_area = true; }
        else area = hull(area, seg);
        j.t->DeleteLocalRef(j.env, e);
    }
    sim_count = nf;
    collect_boxes(j, ctx, list, n, area);
    boxes_for_held = need_entities_anyway;
}

// own held fire charge + players holding one (Jade gfS7 / traceProjectedPath: eye + look * 80 in one-block steps,
// a 1x1 fireball box against block collision boxes)
static void scan_held(J &j, Ctx *ctx) {
    Jvm *jvm = j.jvm;
    held.on = 0;
    ray_count = 0;
    if (trajectories_fire_charges.value && !is_silent_rotation_active() &&
        !java_get_game_settings_third_person_view(jvm, get_game_settings(jvm, ctx->minecraft))) {
        void *item = item_held_hotbar_slot(jvm, ctx->player);
        if (item && java_call_static_item_get_id_from_item(jvm, item) == ITEM_FIRE_CHARGE) {
            FbRot r = get_entity_rotation(jvm, (jobject)ctx->player);
            float yr = r.yaw * (float)(PI_D / 180.0);
            FbV3 p = java_get_entity_pos_x(jvm, (jobject)ctx->player);
            double eye = is_sneaking(jvm, ctx->player) ? 1.54 : 1.62;
            FbV3 a = v3(p.x - libc_cosf(yr) * 0.16f, p.y + eye - 0.1, p.z - libc_sinf(yr) * 0.16f);
            FbV3 d = mul(look_vec(r.yaw, r.pitch), AIM_LENGTH);
            FbV3 hit;
            FbBox block;
            double f = trace_blocks(jvm, ctx->world, a, add(a, d), &hit, &block);
            held.on = 1;
            held.hit_block = f >= 0.0;
            held.hit_entity = 0;
            held.box = block;
            double limit = f >= 0.0 ? f : 1.0;
            for (int i = 0; i < box_count; i++) {
                if (boxes[i].you) continue;
                double g = seg_box(a, d, grow(boxes[i].box, 0.5 + BOX_MARGIN, 0.5 + BOX_MARGIN));
                if (g < 0.0 || g > limit) continue;
                limit = g;
                held.hit_entity = 1;
                held.hit_block = 0;
                held.box = boxes[i].box;
            }
            held.dist = limit * AIM_LENGTH;
            // your own fire charge (Stitch PredictFireball for the held preview): launched along the look at the
            // launch speed, acceleration 0.1 along it, motion = (motion + acceleration) * 0.95 per tick; the blast is
            // centred where the fireball is at the start of the tick it reaches the hit in
            held_travel_ticks = -1.0f;
            if (blast_on() && (held.hit_block || held.hit_entity)) {
                double s0 = 0.0, m = FIREBALL_LAUNCH_SPEED, travel = 0.0, at = 0.0;
                for (int k = 0; k < 300; k++) {
                    if (s0 + m >= held.dist) {
                        travel = k + (m > 1e-9 ? (held.dist - s0) / m : 0.0);
                        break;
                    }
                    s0 += m;
                    m = (m + 0.1) * 0.95;
                    travel = k + 1;
                }
                double impact_tick = dceil(travel) - 1.0;
                if (impact_tick < 0.0) impact_tick = 0.0;
                s0 = 0.0; m = FIREBALL_LAUNCH_SPEED;
                for (int k = 0; k < (int)impact_tick; k++) { s0 += m; m = (m + 0.1) * 0.95; }
                at = s0 < held.dist ? s0 : held.dist;
                held_travel_ticks = (float)travel;
                blast_update(j, ctx->world, -2, add(a, mul(look_vec(r.yaw, r.pitch), at)));
            } else {
                blasts[BLAST_SLOTS - 1].used = 0;
            }
        }
        if (item) j.t->DeleteLocalRef(j.env, (jobject)item);
    }
    if (!trajectories_projected_fireball.value) return;
    jobject players = java_get_world_player_entities(jvm, ctx->world);
    if (!players) return;
    int n = java_call_list_size(jvm, players);
    for (int i = 0; i < n && ray_count < MAX_PROJECTED; i++) {
        jobject e = java_call_list_get(jvm, players, i);
        if (!e) continue;
        if (j.t->IsSameObject(j.env, e, (jobject)ctx->player) || java_get_entity_is_dead(jvm, e)) {
            j.t->DeleteLocalRef(j.env, e);
            continue;
        }
        void *item = item_held_hotbar_slot(jvm, e);
        bool fire = item && java_call_static_item_get_id_from_item(jvm, item) == ITEM_FIRE_CHARGE;
        if (item) j.t->DeleteLocalRef(j.env, (jobject)item);
        if (fire && j.t->PushLocalFrame(j.env, 32) >= 0) {
            Ray *r = &rays[ray_count];
            double eye = is_sneaking(jvm, e) ? 1.54 : 1.62;
            r->pos = add(java_get_entity_pos_x(jvm, e), v3(0, eye, 0));
            r->prev = add(java_get_entity_prev_pos_x(jvm, e), v3(0, eye, 0));
            FbRot rot = get_entity_rotation(jvm, e);
            FbV3 d = mul(look_vec(rot.yaw, rot.pitch), AIM_LENGTH);
            SweepHit h;
            sweep(j, ctx->world, r->pos, mul(d, 1.0 / PROJECTED_STEPS), PROJECTED_STEPS, 1.0, 1.0, false, nullptr, &h);
            r->hit_block = h.kind == SW_BLOCK;
            r->end = r->hit_block ? h.p : add(r->pos, d);
            if (r->hit_block) r->box = block_highlight(j, ctx->world, h.bx, h.by, h.bz, h.p);
            r->hits_you = you_box_ok && seg_box(r->pos, sub(r->end, r->pos), grow(you_box, 0.5 + BOX_MARGIN, 0.5 + BOX_MARGIN)) >= 0.0;
            ray_count++;
            j.t->PopLocalFrame(j.env, nullptr);
        } else if (fire) {
            exc(j);
        }
        j.t->DeleteLocalRef(j.env, e);
    }
}

static FbBox around_player(Jvm *jvm, Ctx *ctx) {
    FbV3 p = java_get_entity_pos_x(jvm, (jobject)ctx->player);
    FbBox b = {{p.x - AIM_LENGTH, p.y - AIM_LENGTH, p.z - AIM_LENGTH}, {p.x + AIM_LENGTH, p.y + AIM_LENGTH, p.z + AIM_LENGTH}};
    return b;
}

// once per tick for both modules (Indicators and Trajectories both tick at the end of the client tick); each module
// asks only for its own parts (W_*), the scan is shared
static void update(Ctx *ctx, int want) {
    J j;
    if (!begin(j, ctx, 128)) {
        sim_count = 0;
        ray_count = 0;
        held.on = 0;
        return;
    }
    double now = time_now();
    int age = java_get_entity_ticks_existed(j.jvm, ctx->player);
    bool fresh = ctx->world == last_world && age == last_player_age && now >= last_scan && now - last_scan < 0.03;
    bool need_boxes = (want & W_HELD) && trajectories_fire_charges.value;
    if (!fresh) {
        FbBox around = {};
        if (need_boxes) around = around_player(j.jvm, ctx);
        scan_fireballs(j, ctx, need_boxes, around);
        done_parts = 0;
        last_scan = now;
        last_world = ctx->world;
        last_player_age = age;
    } else if (need_boxes && !boxes_for_held) {
        // Indicators ran this tick's scan without the boxes around the player: add them (kinds[] is this tick's)
        jobject list = java_get_world_loaded_entity_list(j.jvm, ctx->world);
        FbBox area = around_player(j.jvm, ctx);
        for (int i = 0; i < sim_count; i++) {
            const Sim *s = &sims[i];
            area = hull(area, grow(hull(feet_box(s->base, s->w, s->h), feet_box(add(s->base, mul(s->motion, (double)SIM_STEPS)), s->w, s->h)), 2.0, 2.0));
        }
        if (list) collect_boxes(j, ctx, list, java_call_list_size(j.jvm, list), area);
        boxes_for_held = 1;
    }
    if (!you_box_ok) {
        jobject bb = java_get_entity_bounding_box(j.jvm, ctx->player);
        if (bb) { you_box = java_get_axis_aligned_bb_min_x(j.jvm, bb); you_box_ok = 1; }
    }
    if ((want & W_IND) && !(done_parts & W_IND)) {
        for (int i = 0; i < sim_count; i++) {
            if (sims[i].kind != KIND_LARGE_FIREBALL) continue;     // Indicators only show large fireballs
            if (j.t->PushLocalFrame(j.env, 32) < 0) { exc(j); break; }
            sim_ind(j, ctx, &sims[i]);
            j.t->PopLocalFrame(j.env, nullptr);
        }
        done_parts |= W_IND;
    }
    if ((want & W_TRAJ) && !(done_parts & W_TRAJ)) {
        for (int i = 0; i < sim_count; i++) {
            if (j.t->PushLocalFrame(j.env, 32) < 0) { exc(j); break; }
            sim_traj(j, ctx, &sims[i]);
            j.t->PopLocalFrame(j.env, nullptr);
        }
        if (blast_on()) blast_prune();
        done_parts |= W_TRAJ;
    }
    if (want & W_HELD) scan_held(j, ctx);
    end(j);
}

static const Sim *find_sim(int id) {
    for (int i = 0; i < sim_count; i++)
        if (sims[i].id == id) return &sims[i];
    return nullptr;
}

// ---- text: one cached global-ref string per slot, rebuilt only when the shown text changes ----
struct Label { char text[12]; jobject ref; int width; };
static void label_free(Jvm *jvm, Label *l) {
    if (l->ref && jvm && jvm->env) JNI(jvm)->DeleteGlobalRef(jvm->env, l->ref);
    l->ref = nullptr;
    l->text[0] = 0;
}
static bool label_set(Jvm *jvm, void *font, Label *l, const char *text) {
    if (l->ref && !__builtin_strcmp(l->text, text)) return true;
    label_free(jvm, l);
    auto t = JNI(jvm);
    jstring s = t->NewStringUTF(jvm->env, text);
    if (!s) { if (t->ExceptionCheck(jvm->env)) t->ExceptionClear(jvm->env); return false; }
    l->ref = t->NewGlobalRef(jvm->env, s);
    t->DeleteLocalRef(jvm->env, s);
    if (!l->ref) return false;
    int i = 0;
    for (; text[i] && i < 11; i++) l->text[i] = text[i];
    l->text[i] = 0;
    l->width = java_call_font_renderer_get_string_width(jvm, font, l->ref);
    return true;
}
// IndicatorUtils.formatSeconds (Indicators: whole seconds from 10 s) / Trajectories.formatSeconds (always tenths)
static void format_seconds(char *out, double secs, bool whole_from_ten) {
    int tenths = (int)(secs * 10.0);
    if ((double)tenths < secs * 10.0) tenths++;            // ceil
    if (tenths < 1) tenths = 1;
    int n = 0;
    char tmp[12];
    if (whole_from_ten && tenths >= 100) {
        int s = (int)secs;
        if ((double)s < secs) s++;
        int k = 0;
        do { tmp[k++] = (char)('0' + s % 10); s /= 10; } while (s && k < 6);
        while (k) out[n++] = tmp[--k];
    } else {
        int s = tenths / 10, f = tenths % 10, k = 0;
        do { tmp[k++] = (char)('0' + s % 10); s /= 10; } while (s && k < 6);
        while (k) out[n++] = tmp[--k];
        if (f) { out[n++] = '.'; out[n++] = (char)('0' + f); }
    }
    out[n++] = 's';
    out[n] = 0;
}
// Math.round(255 * x) clamped, as a 0..1 alpha
static inline float round_alpha(double x) {
    double a = __builtin_floor(255.0 * x + 0.5);
    a = a < 0.0 ? 0.0 : (a > 255.0 ? 255.0 : a);
    return (float)(a / 255.0);
}
static inline unsigned text_alpha(float a) {
    unsigned a8 = (unsigned)(a * 255.0f + 0.5f);
    return a8 < 5 ? 5 : (a8 > 255 ? 255 : a8);              // FontRenderer treats alpha < 4 as opaque
}

// ================================================================================================
// Indicators: the time-to-impact next to a fireball's arrow
// ================================================================================================
static int ind_sim_id[10];                 // fireball entity id per indicator slot, -1 none
static Label ind_labels[10];

static inline bool ind_on() { return indicators_fireball_timer.value && indicators_show_kind_10_12_14_second; }

extern "C" void fbj_indicators_tick_begin(Ctx *ctx) {
    for (int i = 0; i < 10; i++) ind_sim_id[i] = -1;
    if (ind_on()) update(ctx, W_IND);
}

extern "C" void fbj_indicators_slot(Ctx *ctx, unsigned long long slot, void *element, int kind) {
    if (slot >= 10 || kind != KIND_LARGE_FIREBALL || !ind_on() || !ctx || !element) return;
    ind_sim_id[slot] = java_get_entity_entity_id((Jvm *)ctx->jvm, element);
}

// Jade: steps from the interpolated position (lastTickPos + partial * (pos - lastTickPos)), at most 200, / 20
static double ind_seconds(unsigned long long slot, float partial, const Sim **out) {
    *out = nullptr;
    if (slot >= 10 || ind_sim_id[slot] < 0 || !ind_on()) return -1.0;
    const Sim *s = find_sim(ind_sim_id[slot]);
    if (!s || !s->ind_ok || s->ind_ticks < 0.0 || s->mlen2 <= 1e-7) return -1.0;
    FbV3 at = lerp(s->prev, s->pos, (double)partial);
    double t = s->ind_ticks - dot(sub(at, s->prev), s->motion) / s->mlen2;
    if (t > (double)INDICATOR_STEPS) return -1.0;
    *out = s;
    return t < 0.0 ? 0.0 : t / 20.0;
}
// Jade getFadeAlpha / IndicatorUtils.computeFadeAlpha(t, 0.2): the whole indicator fades over the last 0.2 s and is
// not drawn at alpha 0
static inline float ind_fade_of(double t) {
    if (t < 0.0 || t >= 0.2) return 1.0f;
    return round_alpha(t / 0.2);
}
extern "C" float fbj_indicators_fade(unsigned long long slot, float partial) {
    const Sim *s;
    return ind_fade_of(ind_seconds(slot, partial, &s));
}

// drawn in the indicator's own matrix (rotated by `angle`, origin = distance label, arrow at y -15 .. -20)
extern "C" void fbj_indicators_label(Ctx *ctx, unsigned long long slot, void *font, float partial, unsigned char shader, float angle) {
    const Sim *s;
    double t = ind_seconds(slot, partial, &s);
    if (t < 0.0 || !font || !ctx) return;
    float fade = ind_fade_of(t);
    if (fade <= 0.0f) return;
    Jvm *jvm = (Jvm *)ctx->jvm;
    char text[12];
    format_seconds(text, t, true);
    Label *l = &ind_labels[slot];
    if (!label_set(jvm, font, l, text)) return;
    unsigned color = (text_alpha(fade) << 24) | (s->ind_you ? 0xff0000u : 0xffffffu);
    (*ptr_to_pGlPushMatrix)();
    (*ptr_to_pGlTranslatef)(0.0f, -29.0f, 0.0f);               // just past the arrow tip
    (*ptr_to_pGlRotatef)(-angle, 0.0f, 0.0f, 1.0f);
    if (shader == 1) {
        gl_bind_texture(jvm);
        gl_set_color(jvm, 1.0f, 1.0f, 1.0f, 1.0f);
    } else {
        (*ptr_to_pGlEnable)(0xde1);
    }
    java_font_draw_string(jvm, (jobject)font, l->ref, (float)(-l->width * 0.5), -4.0f, color, 1);
    if (shader == 1)
        gl_clear_color(jvm);
    else
        (*ptr_to_pGlDisable)(0xde1);
    (*ptr_to_pGlPopMatrix)();
}

extern "C" void fbj_indicators_disable(Ctx *ctx) {
    Jvm *jvm = ctx ? (Jvm *)ctx->jvm : nullptr;
    for (int i = 0; i < 10; i++) { label_free(jvm, &ind_labels[i]); ind_sim_id[i] = -1; }
}

// ================================================================================================
// Trajectories: incoming fireball paths, impact highlight, collision timer, held fire charges
// ================================================================================================
static Label traj_labels[MAX_FIREBALLS];
static float line_pts[6];

// per-fireball render state (Jade Trajectories$3): smoothed start, highlight box + linger frames
struct FbState { int id; unsigned char used, has_pos, has_box, linger; FbV3 smooth; FbBox box; };
static FbState states[MAX_STATES];
// this frame's collision timers (Jade Trajectories$5)
static FbV3 timer_at[MAX_FIREBALLS];
static double timer_left[MAX_FIREBALLS];
static float timer_alpha[MAX_FIREBALLS];
static unsigned char timer_on[MAX_FIREBALLS], timer_you[MAX_FIREBALLS];

static void states_clear() {
    for (int i = 0; i < MAX_STATES; i++) states[i].used = 0;
}
// Jade pruneStaleFireballs: drop fireballs that are gone
static void states_prune() {
    for (int i = 0; i < MAX_STATES; i++)
        if (states[i].used && !find_sim(states[i].id)) states[i].used = 0;
}
static FbState *state_for(int id) {
    FbState *free_slot = nullptr;
    for (int i = 0; i < MAX_STATES; i++) {
        if (states[i].used && states[i].id == id) return &states[i];
        if (!states[i].used && !free_slot) free_slot = &states[i];
    }
    if (!free_slot) return nullptr;
    __builtin_memset(free_slot, 0, sizeof *free_slot);
    free_slot->used = 1;
    free_slot->id = id;
    return free_slot;
}
// Jade smoothFireballPos: lerp 0.45 per frame toward the target, snap when more than 2 blocks away
static FbV3 smooth_pos(FbState *st, FbV3 target) {
    if (!st->has_pos || dist2(st->smooth, target) > 4.0) st->smooth = target;
    else st->smooth = lerp(st->smooth, target, 0.45);
    st->has_pos = 1;
    return st->smooth;
}
// Jade RHayfx: merge with last frame's box when the centres are within 1.5 and the union stays <= 3.25 a side;
// keep a lost box for 3 more frames
static void merge_box(FbState *st, const FbBox *b) {
    if (b) {
        st->linger = 0;
        if (!st->has_box) {
            st->box = *b;
        } else if (dist2(centre(st->box), centre(*b)) <= 2.25) {
            FbBox u = hull(st->box, *b);
            bool small = u.hi.x - u.lo.x <= 3.25 && u.hi.y - u.lo.y <= 3.25 && u.hi.z - u.lo.z <= 3.25;
            st->box = small ? u : *b;
        } else {
            st->box = *b;
        }
        st->has_box = 1;
    } else if (st->has_box && st->linger < 3) {
        st->linger++;
    } else {
        st->has_box = 0;
    }
}

static inline bool traj_any() {
    return trajectories_fireballs.value || trajectories_projected_fireball.value || trajectories_fire_charges.value;
}

// this tick's blasts: incoming large fireballs with an impact, and your held fire charge when it hits something
static int blast_parts(const Blast **parts) {
    int n = 0;
    if (!blast_on()) return 0;
    if (trajectories_fireballs.value)
        for (int i = 0; i < sim_count && n < SHELL_MAX_PARTS; i++) {
            const Sim *s = &sims[i];
            if (s->kind != KIND_LARGE_FIREBALL || !s->traj_ok || s->hit_kind == HIT_NONE) continue;
            const Blast *b = blast_find(s->id);
            if (b && b->count) parts[n++] = b;
        }
    if (held.on && trajectories_fire_charges.value && (held.hit_block || held.hit_entity) && n < SHELL_MAX_PARTS) {
        const Blast *b = blast_find(-2);
        if (b && b->count) parts[n++] = b;
    }
    // in slot order, so the same blasts give the same signature whatever order the fireballs were listed in
    for (int i = 1; i < n; i++)
        for (int k = i; k > 0 && parts[k - 1] > parts[k]; k--) { const Blast *t = parts[k]; parts[k] = parts[k - 1]; parts[k - 1] = t; }
    return n;
}

extern "C" void fbj_trajectories_tick(Ctx *ctx) {
    if (!traj_any()) {
        ray_count = 0;
        held.on = 0;
        shell_clear();
        return;
    }
    bool want_held = trajectories_projected_fireball.value || trajectories_fire_charges.value;
    if (!want_held) {
        ray_count = 0;
        held.on = 0;
    }
    update(ctx, (trajectories_fireballs.value ? W_TRAJ : 0) | (want_held ? W_HELD : 0));
    const Blast *parts[SHELL_MAX_PARTS];
    int n = blast_parts(parts);
    if (!n) {
        shell_clear();
        if (!blast_on()) debris_n = 0;
        return;
    }
    shell_refresh(parts, n);
    debris_spawn(parts, n);
}

struct WorldEvt { char padding_00[8]; FbV3 cam; Ctx *ctx; float partial; unsigned char shader; };

static void set_colour(bool hit, float alpha) {
    if (hit)
        (*ptr_to_pGlColor4f)(trajectories_hit_colour, trajectories_hit_colour_second, trajectories_hit_colour_third, alpha);
    else
        (*ptr_to_pGlColor4f)(trajectories_miss_colour, trajectories_miss_colour_second, trajectories_miss_colour_third, alpha);
}
static void draw_line(FbV3 a, FbV3 b, FbV3 cam) {
    line_pts[0] = (float)(a.x - cam.x); line_pts[1] = (float)(a.y - cam.y); line_pts[2] = (float)(a.z - cam.z);
    line_pts[3] = (float)(b.x - cam.x); line_pts[4] = (float)(b.y - cam.y); line_pts[5] = (float)(b.z - cam.z);
    (*ptr_to_pGlEnableClientState)(0x8074);
    (*ptr_to_pGlVertexPointer)(3, 0x1406, 0, line_pts);
    (*ptr_to_pGlDrawArrays)(3, 0, 2);                       // GL_LINE_STRIP, as the original path
}
// the original Trajectories hit box (unit cube outline scaled to the half extents)
static void draw_box(FbBox b, FbV3 cam) {
    FbV3 mid = lerp(b.lo, b.hi, 0.5), half = sub(b.hi, mid), at = sub(mid, cam);
    (*ptr_to_pGlPushMatrix)();
    (*ptr_to_pGlTranslatef)((float)at.x, (float)at.y, (float)at.z);
    (*ptr_to_pGlScalef)((float)half.x, (float)half.y, (float)half.z);
    gl_array_xyz_float();
    gl_array_color2();
    (*ptr_to_pGlPopMatrix)();
}

// ---- blast shell draw (Stitch DrawShellWorld / EmitShellFill / EmitShellLines) ----
typedef void (*GlU)(unsigned);
typedef void (*GlV)();
typedef void (*GlF)(float);
typedef void (*GlF3)(float, float, float);
typedef void (*GlUB)(unsigned char);
typedef void (*GlD2)(double, double);
typedef void (*GlGetD)(unsigned, double *);
typedef void (*GlGetF)(unsigned, float *);
typedef void (*GlFF)(float, float);
typedef void (*GlUU)(unsigned, unsigned);
struct Eye { float x, y, z; };

// a point with axis a = pa, axis b = pb, axis c = pc
static inline void axis_point(float *out, int a, float pa, int b, float pb, int c, float pc) { out[a] = pa; out[b] = pb; out[c] = pc; }
// a face of direction `dir` through `p` faces the camera
static inline bool faces_camera(int dir, const float *p, Eye eye) {
    const int axis = dir / 2;
    const float to_cam = axis == 0 ? eye.x - p[0] : axis == 1 ? eye.y - p[1] : eye.z - p[2];
    return (dir & 1) ? to_cam > 0.0f : to_cam < 0.0f;
}
// squared distance from the camera to an axis-aligned face or line (lo .. hi)
static inline float box_dist2(const float *lo, const float *hi, Eye eye) {
    const float c[3] = {eye.x, eye.y, eye.z};
    float d2 = 0.0f;
    for (int k = 0; k < 3; k++) {
        float d = c[k] < lo[k] ? lo[k] - c[k] : (c[k] > hi[k] ? c[k] - hi[k] : 0.0f);
        d2 += d * d;
    }
    return d2;
}
static void face_corners(const ShellFace *f, float (*out)[3]) {
    const int axis = f->dir / 2, u = (axis + 1) % 3, v = (axis + 2) % 3;
    const float pl = (float)f->plane;
    axis_point(out[0], axis, pl, u, (float)f->u0, v, (float)f->v0);
    axis_point(out[1], axis, pl, u, (float)f->u1, v, (float)f->v0);
    axis_point(out[2], axis, pl, u, (float)f->u1, v, (float)f->v1);
    axis_point(out[3], axis, pl, u, (float)f->u0, v, (float)f->v1);
}
static void edge_points(const ShellEdge *e, float *a, float *b) {
    const int a1 = (e->e + 1) % 3, a2 = (e->e + 2) % 3;
    axis_point(a, e->e, (float)e->s0, a1, (float)e->f1, a2, (float)e->f2);
    axis_point(b, e->e, (float)e->s1, a1, (float)e->f1, a2, (float)e->f2);
}
static bool face_shown(const float (*c)[3], int dir, Eye eye) {
    if (!faces_camera(dir, c[0], eye)) return false;
    float lo[3] = {c[0][0], c[0][1], c[0][2]}, hi[3] = {c[0][0], c[0][1], c[0][2]};
    for (int i = 1; i < 4; i++)
        for (int k = 0; k < 3; k++) {
            if (c[i][k] < lo[k]) lo[k] = c[i][k];
            if (c[i][k] > hi[k]) hi[k] = c[i][k];
        }
    return box_dist2(lo, hi, eye) >= BLAST_NEAR_SKIP_SQ;
}
static bool edge_shown(const float *a, const float *b, int dir_a, int dir_b, Eye eye) {
    if (!faces_camera(dir_a, a, eye) && !faces_camera(dir_b, a, eye)) return false;
    float lo[3], hi[3];
    for (int k = 0; k < 3; k++) { lo[k] = a[k] < b[k] ? a[k] : b[k]; hi[k] = a[k] < b[k] ? b[k] : a[k]; }
    return box_dist2(lo, hi, eye) >= BLAST_NEAR_SKIP_SQ;
}
// The world camera's position from the model-view matrix (column-major; the rotation's columns may carry a uniform
// scale): the point the matrix sends to the origin, in render space, plus the render origin (Stitch
// CameraFromModelView). Falls back to the render origin when the matrix cannot be read.
static Eye eye_from_modelview(FbV3 origin) {
    Eye eye = {(float)origin.x, (float)origin.y, (float)origin.z};
    if (!pGlGetFloatv) return eye;
    float m[16];
    for (int i = 0; i < 16; i++) m[i] = 0.0f;
    ((GlGetF)pGlGetFloatv)(0x0BA6, m);   // GL_MODELVIEW_MATRIX
    float e[3];
    for (int k = 0; k < 3; k++) {
        const float *c = m + k * 4;
        const float n2 = c[0] * c[0] + c[1] * c[1] + c[2] * c[2];
        e[k] = n2 > 1e-6f ? -(c[0] * m[12] + c[1] * m[13] + c[2] * m[14]) / n2 : 0.0f;
    }
    if (!(e[0] == e[0]) || !(e[1] == e[1]) || !(e[2] == e[2])) return eye;
    eye.x = (float)(origin.x + e[0]); eye.y = (float)(origin.y + e[1]); eye.z = (float)(origin.z + e[2]);
    return eye;
}
// Stitch BlastColors: the fill and line colours of a blast `progress` (0.2 .. 1) of the way to going off: a soft fill
// that firms up with the countdown but shows from the start, and a line that stays readable from the start
static void blast_colours(float progress, float *fill, float *line) {
    const float a = trajectories_blast_opacity.value;
    fill[0] = line[0] = trajectories_blast_color.r;
    fill[1] = line[1] = trajectories_blast_color.g;
    fill[2] = line[2] = trajectories_blast_color.b;
    fill[3] = a * (0.3f + 0.5f * progress);
    float l = a * 2.0f;
    line[3] = (l < 1.0f ? l : 1.0f) * (0.4f + 0.6f * progress);
}
static void emit_shell_fill(FbV3 cam, Eye eye, const float *fill) {
    (*ptr_to_pGlColor4f)(fill[0], fill[1], fill[2], fill[3]);
    ((GlU)pGlBegin)(7);   // GL_QUADS
    for (int i = 0; i < shell_face_n; i++) {
        float c[4][3];
        face_corners(&shell_faces[i], c);
        if (!face_shown(c, shell_faces[i].dir, eye)) continue;
        for (int k = 0; k < 4; k++)
            ((GlF3)pGlVertex3f)((float)(c[k][0] - cam.x), (float)(c[k][1] - cam.y), (float)(c[k][2] - cam.z));
    }
    ((GlV)pGlEnd)();
}
static void emit_shell_lines(FbV3 cam, Eye eye, const float *line) {
    (*ptr_to_pGlColor4f)(line[0], line[1], line[2], line[3]);
    ((GlU)pGlBegin)(1);   // GL_LINES
    for (int i = 0; i < shell_edge_n; i++) {
        float a[3], b[3];
        edge_points(&shell_edges[i], a, b);
        if (!edge_shown(a, b, shell_edges[i].dir_a, shell_edges[i].dir_b, eye)) continue;
        ((GlF3)pGlVertex3f)((float)(a[0] - cam.x), (float)(a[1] - cam.y), (float)(a[2] - cam.z));
        ((GlF3)pGlVertex3f)((float)(b[0] - cam.x), (float)(b[1] - cam.y), (float)(b[2] - cam.z));
    }
    ((GlV)pGlEnd)();
}
// The shell into the render-world event (camera matrices, positions relative to `cam`). Depth tested against the
// world's depth buffer (this event runs before the hand's depth clear) unless `on_top` (a shader pack).
static void draw_shell(FbV3 cam, float progress, bool on_top) {
    if ((!shell_face_n && !shell_edge_n) || !pGlBegin || !pGlEnd || !pGlVertex3f || !pGlPushAttrib || !pGlPopAttrib)
        return;
    float fill[4], line[4];
    blast_colours(progress, fill, line);
    const Eye eye = eye_from_modelview(cam);
    ((GlU)pGlPushAttrib)(0x000FFFFF);   // every defined attribute group
    (*ptr_to_pGlDisable)(0xde1);   // GL_TEXTURE_2D
    (*ptr_to_pGlDisable)(0xb50);   // GL_LIGHTING
    (*ptr_to_pGlDisable)(0xbc0);   // GL_ALPHA_TEST
    (*ptr_to_pGlDisable)(0xb60);   // GL_FOG
    (*ptr_to_pGlDisable)(0xb44);   // GL_CULL_FACE
    (*ptr_to_pGlEnable)(0xbe2);    // GL_BLEND
    if (pGlBlendFunc) ((GlUU)pGlBlendFunc)(0x302, 0x303);
    if (pGlDepthMask) ((GlUB)pGlDepthMask)(0);
    double range[2] = {0.0, 1.0};
    const bool pull = !on_top && pGlDepthRange && pGlGetDoublev;
    if (on_top) {
        (*ptr_to_pGlDisable)(0xb71);   // GL_DEPTH_TEST
    } else {
        (*ptr_to_pGlEnable)(0xb71);
        if (pGlDepthFunc) ((GlU)pGlDepthFunc)(0x203);   // GL_LEQUAL
        if (pGlPolygonOffset) {
            (*ptr_to_pGlEnable)(0x8037);   // GL_POLYGON_OFFSET_FILL: faces exactly on a block face win the depth test
            ((GlFF)pGlPolygonOffset)(-1.0f, -1.0f);
        }
        if (pull) ((GlGetD)pGlGetDoublev)(0x0B70, range);   // GL_DEPTH_RANGE
    }
    const double span = range[1] - range[0];
    (*ptr_to_pGlEnable)(0xb20);    // GL_LINE_SMOOTH
    if (pGlHint) ((GlUU)pGlHint)(0x0C52, 0x1102);   // GL_LINE_SMOOTH_HINT, GL_NICEST
    (*ptr_to_pGlLineWidth)(BLAST_LINE_WIDTH);
    if (pull) ((GlD2)pGlDepthRange)(range[0], range[1] - span * BLAST_FACE_DEPTH_PULL);
    emit_shell_fill(cam, eye, fill);
    if (pull) ((GlD2)pGlDepthRange)(range[0], range[1] - span * BLAST_LINE_DEPTH_PULL);
    emit_shell_lines(cam, eye, line);
    if (pull) ((GlD2)pGlDepthRange)(range[0], range[1]);
    ((GlV)pGlPopAttrib)();
}
// Stitch RenderOverlay's debris: round dots on top of the frame, max(1.5, size * 30 * life) px radius
static void draw_debris(FbV3 cam) {
    if (!debris_n || !pGlBegin || !pGlEnd || !pGlVertex3f || !pGlPointSize || !pGlPushAttrib || !pGlPopAttrib) return;
    ((GlU)pGlPushAttrib)(0x000FFFFF);
    (*ptr_to_pGlDisable)(0xde1);
    (*ptr_to_pGlDisable)(0xb71);
    (*ptr_to_pGlEnable)(0xbe2);
    if (pGlBlendFunc) ((GlUU)pGlBlendFunc)(0x302, 0x303);
    (*ptr_to_pGlEnable)(0x0B10);   // GL_POINT_SMOOTH
    for (int i = 0; i < debris_n; i++) {
        const Debris *d = &debris[i];
        float r = d->size * 30.0f * d->life;
        if (r < 1.5f) r = 1.5f;
        ((GlF)pGlPointSize)(r * 2.0f);
        ((GlU)pGlBegin)(0);   // GL_POINTS
        (*ptr_to_pGlColor4f)(trajectories_blast_color.r, trajectories_blast_color.g, trajectories_blast_color.b, 0.9f * d->life);
        ((GlF3)pGlVertex3f)((float)(d->x - cam.x), (float)(d->y - cam.y), (float)(d->z - cam.z));
        ((GlV)pGlEnd)();
    }
    ((GlV)pGlPopAttrib)();
}
static inline float blast_progress_of(double seconds_left) {
    float p = 1.0f - (float)seconds_left / BLAST_COUNTDOWN_BASE;
    return p < 0.2f ? 0.2f : (p > 1.0f ? 1.0f : p);
}

extern "C" void fbj_trajectories_render(void *event) {
    WorldEvt *h = (WorldEvt *)event;
    bool fireballs = trajectories_fireballs.value && sim_count;
    if (!fireballs) states_clear();             // Jade clears its fireball map when there is nothing to draw
    if (!h || !h->ctx || !h->ctx->player || !traj_any()) return;
    const bool shell = blast_on() && (shell_face_n || shell_edge_n);
    if (blast_on()) debris_step();
    if (!fireballs && !ray_count && !held.on && !shell && !debris_n) return;
    Ctx *ctx = h->ctx;
    Jvm *jvm = (Jvm *)ctx->jvm;
    double pt = h->partial;
    (*ptr_to_pGlEnable)(0xbe2);
    (*ptr_to_pGlLineWidth)(trajectories_line_width);
    bool highlight = trajectories_fireball_highlight.value != 0;
    bool any_timer = false;
    float shell_progress = 0.2f;   // Stitch m_shellProgress: the highest progress of the blasts in the shell
    if (fireballs) {
        states_prune();
        for (int i = 0; i < sim_count; i++) {
            const Sim *s = &sims[i];
            timer_on[i] = 0;
            if (!s->traj_ok) continue;
            FbState *st = state_for(s->id);
            if (!st) continue;
            // Jade getInterpolatedFireballPos + smoothFireballPos: the path starts at the fireball's (smoothed) feet
            FbV3 start = smooth_pos(st, s->interp ? lerp(s->prev, s->pos, pt) : s->pos);
            double left = (double)FIREBALL_STEPS;      // Jade opN: impact ticks from the start, 300 when none
            bool hit = false;
            if (s->hit_kind != HIT_NONE && s->mlen2 > 1e-7) {
                double t = s->ticks - dot(sub(start, s->base), s->motion) / s->mlen2;
                if (t <= (double)FIREBALL_STEPS) {
                    hit = true;
                    left = t < 0.0 ? 0.0 : t;
                }
            }
            if (hit && shell && s->kind == KIND_LARGE_FIREBALL) {
                float p = blast_progress_of(left / 20.0);
                if (p > shell_progress) shell_progress = p;
            }
            float alpha = left >= 4.0 ? 1.0f : left <= 0.0 ? 0.0f : (float)(left / 4.0);   // normalizeAlpha(ticks, 4)
            if (alpha <= 0.0f) continue;
            merge_box(st, hit ? &s->hbox : nullptr);
            if (!st->has_box) continue;                  // Jade draws the line only to a highlight box centre
            FbV3 c = centre(st->box);
            set_colour(hit && s->hit_kind == HIT_YOU, alpha);
            draw_line(start, c, h->cam);
            if (highlight) draw_box(st->box, h->cam);
            if (hit) {
                timer_on[i] = 1;
                timer_at[i] = c;
                timer_left[i] = left;
                timer_alpha[i] = alpha;
                timer_you[i] = s->hit_kind == HIT_YOU;
                any_timer = true;
            }
        }
    }
    if (trajectories_projected_fireball.value) {
        for (int i = 0; i < ray_count; i++) {
            const Ray *r = &rays[i];
            set_colour(r->hits_you, 1.0f);
            FbV3 a = lerp(r->prev, r->pos, pt);
            draw_line(a, r->end, h->cam);
            if (highlight && r->hit_block) {
                draw_box(r->box, h->cam);
            }
        }
    }
    if (held.on && trajectories_fire_charges.value) {
        // redrawn from this frame's position and look, like the original path
        FbRot r = get_entity_rotation(jvm, (jobject)ctx->player);
        float yr = r.yaw * (float)(PI_D / 180.0);
        FbV3 p = lerp(java_get_entity_prev_pos_x(jvm, (jobject)ctx->player), java_get_entity_pos_x(jvm, (jobject)ctx->player), pt);
        double eye = is_sneaking(jvm, ctx->player) ? 1.54 : 1.62;
        FbV3 a = v3(p.x - libc_cosf(yr) * 0.16f, p.y + eye - 0.1, p.z - libc_sinf(yr) * 0.16f);
        FbV3 b = add(a, mul(look_vec(r.yaw, r.pitch), held.dist));
        set_colour(held.hit_entity, 1.0f);
        draw_line(a, b, h->cam);
        if (held.hit_block || held.hit_entity) {
            draw_box(held.box, h->cam);
            if (shell && held_travel_ticks >= 0.0f) {
                float p = blast_progress_of(held_travel_ticks / 20.0);   // held: the whole flight is still ahead
                if (p > shell_progress) shell_progress = p;
            }
        }
    }
    disable_vertex_array_state();
    if (shell) draw_shell(h->cam, shell_progress, h->shader == 1);
    if (blast_on()) draw_debris(h->cam);
    (*ptr_to_pGlColor4f)(1.0f, 1.0f, 1.0f, 1.0f);
    // Jade "Collision Timer": seconds to impact 0.85 above the highlight centre, nametag-style text (no plate)
    if (!any_timer || !trajectories_collision_timer.value) return;
    void *rm = java_get_minecraft_render_manager(jvm, (jobject)ctx->minecraft);
    void *font = java_get_render_manager_text_renderer(jvm, rm);
    if (!font) return;
    float pitch = java_get_render_manager_player_view_x(jvm, rm);
    float yaw = java_get_render_manager_player_view_y(jvm, rm);
    if (h->shader == 1) {
        gl_bind_texture(jvm);
        gl_set_color(jvm, 1.0f, 1.0f, 1.0f, 1.0f);
    } else {
        (*ptr_to_pGlEnable)(0xde1);
    }
    for (int i = 0; i < sim_count && i < MAX_FIREBALLS; i++) {
        if (!timer_on[i]) continue;
        char text[12];
        format_seconds(text, timer_left[i] / 20.0, false);
        Label *l = &traj_labels[i];
        if (!label_set(jvm, font, l, text)) continue;
        FbV3 at = sub(timer_at[i], h->cam);
        double dist = len(at);
        float scale = (float)(dist * 0.0018);
        scale = scale < 0.025f ? 0.025f : scale > 0.075f ? 0.075f : scale;
        unsigned color = (text_alpha(round_alpha(timer_alpha[i])) << 24) | (timer_you[i] ? 0xff0000u : 0xffffffu);
        (*ptr_to_pGlPushMatrix)();
        (*ptr_to_pGlTranslatef)((float)at.x, (float)at.y + 0.85f, (float)at.z);
        (*ptr_to_pGlRotatef)(-yaw, 0.0f, 1.0f, 0.0f);
        (*ptr_to_pGlRotatef)(pitch, 1.0f, 0.0f, 0.0f);
        (*ptr_to_pGlScalef)(-scale, -scale, scale);
        java_font_draw_string(jvm, (jobject)font, l->ref, (float)(-l->width * 0.5), -4.0f, color, 1);
        (*ptr_to_pGlPopMatrix)();
    }
    if (h->shader == 1)
        gl_clear_color(jvm);
    else
        (*ptr_to_pGlDisable)(0xde1);
}

extern "C" void fbj_trajectories_disable(Ctx *ctx) {
    Jvm *jvm = ctx ? (Jvm *)ctx->jvm : nullptr;
    for (int i = 0; i < MAX_FIREBALLS; i++) label_free(jvm, &traj_labels[i]);
    states_clear();
    blast_clear();
    ray_count = 0;
    held.on = 0;
}
