// Head Hitter - port of Stitch's Head Hitter (stitch/src/base/moduleManager/modules/utility/headHitter.cpp, a port of
// OpenJade's jade/client/module/player/HeadHitter.java + HeadHitter$1/$2).
//
// One action: turning it on builds once (once no screen is open), then it turns itself off. From your own column
// outward it looks for a spot that needs less than a pillar (a roof cell that already holds a block, or an open one
// with a block next to it to rest on), else it builds a 3-block pillar beside your path (never on your walking line;
// with no side column that has floor it does nothing) and the roof block on top of it. It jumps while the pillar
// goes up, and at the roof once your head would reach it within 2 ticks of walking. Extend + the bind still held:
// it keeps putting roof blocks behind you while you jump on.
//
// Stitch seam                                   -> Slinky slot (WorldClient.updateEntities hook, game thread)
//   OnMovementInput (plan, silent look, jump)   -> 18 EV_LATE_TICK: after this tick's physics, i.e. the same player
//                                                  state Stitch's next-tick movement-input callback reads. The look
//                                                  goes into the engine's silent rotation (slot 13 keeps it on, with
//                                                  the movement fix); the jump decision is stored for slot 17.
//   movementInput.jump = true                   -> 17 EV_PLAYER_UPDATE (next tick, right before EntityPlayerSP.onUpdate):
//                                                  keyBindJump pressed for one tick, so vanilla's own jump branch jumps
//                                                  (sprint state, yaw and jumpTicks all vanilla's).
//   OnPreMotion (slot switch, attack key, place)-> 16 EV_PLACE_TICK (next tick, before the player update and so before
//                                                  this tick's C03): the C08 goes out before the C03 carrying the
//                                                  new look, as in Stitch.
//   "our look won" (published.owner)            -> 13: the silent offset is still the one this module set.
//
// Crash safety: every handler runs in its own JNI local frame; no local ref survives a handler; every Java call is
// followed by an exception check; missing members make the module do nothing.
#include "slinky/newmod.h"
#include "slinky/platform.h"

extern "C" BoolSetting head_hitter_extend;        // "Extend"         false
extern "C" NumSetting head_hitter_turn_speed;     // "Turn speed"     deg/tick 5..180, 45
extern "C" BoolSetting head_hitter_auto_jump;     // "Auto jump"      true
extern "C" NumSetting head_hitter_randomization;  // "Randomization"  %  0..100, 0
extern "C" ModDesc head_hitter_module;

struct HhRot { float yaw, pitch; };
FN(HhRot, get_entity_rotation, (Jvm *jvm, jobject object));          // jni_entity_rotation.cpp
FN(HhRot, get_silent_rotation_offset, ());                           // silent_rotation_and_chat_colors.cpp
FN(HhRot, get_silent_rotation, ());
FN(HhRot, slinky_view_rotation, (Jvm *jvm, jobject player));          // free_look.cpp: true look (Free Look aware)
FN(unsigned char, is_silent_rotation_active, ());
FN(void, apply_silent_rotation, (HhRot rotation));
FN(bool, update_rotation_priority_peak, (unsigned v));
FN(bool, java_call_entity_is_sprinting, (Jvm *jvm, void *entity));   // jni_entity_rotation.cpp
FN(bool, java_get_key_binding_key_code, (Jvm *jvm, jobject key_binding));   // physical key / button down
FN(bool, queue_module_toggle, (void *module_manager, void *module, unsigned char enabled));   // module_manager.cpp
FN(double, time_now, ());                                            // seconds (files.cpp)
FN(bool, claim_release_hotbar_module, (void *owner));                // rotation_and_hotbar_ticks.cpp: the hotbar owner
FN(void, release_owner, (void *owner));                              //   (Auto Tool / Weapon / Rod / Pot / Soup ask first)
extern "C" float mouse_sensitivity_step;                             // engine: degrees per mouse count (data.s)

extern "C" {
double sin(double);
double cos(double);
double atan2(double, double);
double sqrt(double);
double floor(double);
float fmodf(float, float);
}

typedef unsigned long long u64;

// ------------------------------------------------------------------------------------------------------------
// constants (Stitch headHitter.cpp)
// ------------------------------------------------------------------------------------------------------------
static const double REACH = 4.5;                 // REACH_DISTANCE
static const u64 TARGET_TIMEOUT_MS = 500;        // a cell that is not placed in this long is skipped
static const u64 NO_PROGRESS_MS = 2000;          // a build that places nothing for this long gives up
static const double JUMP_LEAD_TICKS = 2.0;
static const double MIN_SPEED = 0.2, MAX_SPEED = 0.7;
static const double REACH_SLACK = 1.0;
static const int SCAN_AHEAD = 4;
static const int MAX_PILLAR_AHEAD = 5;
static const double PATH_BEYOND = 3.0;
static const double AWAY_SPEED = 0.05;
static const double APPROACH_SPEED = 0.03;
static const double COLUMN_SLACK = 0.3;
static const int GROUND_WINDOW = 4;
static const int NO_GROUND = -100000;
static const unsigned ROTATION_PRIORITY = 1000;  // placement, like Clutch Assist
static const double PI = 3.14159265358979323846;

// the six faces in OpenJade's search order (DOWN, UP, NORTH, SOUTH, EAST, WEST); id = EnumFacing ordinal,
// (x, y, z) = its direction; the support block is the target minus the direction
struct Face { int id, x, y, z; };
static const Face FACES[6] = {{0, 0, -1, 0}, {1, 0, 1, 0}, {2, 0, 0, -1}, {3, 0, 0, 1}, {5, 1, 0, 0}, {4, -1, 0, 0}};
static const Face *face_by_id(int id) {
    for (int i = 0; i < 6; i++)
        if (FACES[i].id == id) return &FACES[i];
    return nullptr;
}

// ------------------------------------------------------------------------------------------------------------
// math
// ------------------------------------------------------------------------------------------------------------
static inline double dabs(double v) { return v < 0 ? -v : v; }
static inline double dmin(double a, double b) { return a < b ? a : b; }
static inline double dmax(double a, double b) { return a > b ? a : b; }
static inline double dclamp(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }
static inline float fclamp(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
static inline double dceil(double v) { return -floor(-v); }
static inline int ifloor(double v) { return (int)floor(v); }
static inline int iround(double v) { return (int)floor(v + 0.5); }
static inline bool finite_d(double v) { return v == v && v - v == 0.0; }
static inline bool finite_f(float v) { return v == v && v - v == 0.0f; }
static inline float wrap180(float v) {
    v = fmodf(v, 360.0f);
    if (v >= 180.0f) v -= 360.0f;
    if (v < -180.0f) v += 360.0f;
    return v;
}
static u64 now_ms() { return (u64)(time_now() * 1000.0); }

static unsigned long long s_rng;
static float rnd01() {
    if (!s_rng) s_rng = __builtin_ia32_rdtsc() | 1;
    s_rng ^= s_rng >> 12;
    s_rng ^= s_rng << 25;
    s_rng ^= s_rng >> 27;
    return (float)((double)((s_rng * 2685821657736338717ull) >> 11) * (1.0 / 9007199254740992.0));
}

static float turn_speed() {
    float v = head_hitter_turn_speed.value;
    return finite_f(v) ? fclamp(v, 5.0f, 180.0f) : 45.0f;
}
static float randomization() {
    float v = head_hitter_randomization.value;
    return finite_f(v) ? fclamp(v, 0.0f, 100.0f) / 100.0f : 0.0f;
}
// slow turns get their game-tick budget on top of the cell / give-up windows
static u64 turn_allowance_ms() {
    double step = turn_speed();
    if (step >= 180.0) return 0;
    return (u64)dmax(0.0, dceil(255.0 / step) - 1.0) * 50;
}

// 1.8.9 block ids (a block item has its block's id): ClientUtils.isPassableBlock (clutchAssistMath.h)
static bool interactive_id(int id) {
    switch (id) {
    case 96: case 167: case 64: case 71: case 193: case 194: case 195: case 196: case 197:
    case 23: case 25: case 26: case 36: case 52: case 54: case 58: case 61: case 62: case 84:
    case 116: case 117: case 119: case 130: case 137: case 138: case 140: case 144: case 145:
    case 146: case 151: case 154: case 158: case 176: case 177: case 178: case 63: case 68:
    case 107: case 183: case 184: case 185: case 186: case 187:
        return true;
    default:
        return false;
    }
}
static bool solid_block_item_id(int id) {
    if (id <= 0 || id >= 256 || interactive_id(id)) return false;
    switch (id) {
    case 78: case 30: case 6: case 151: case 178: case 138: case 176: case 177: case 120: case 119:
    case 69: case 77: case 143: case 144: case 8: case 9: case 10: case 11: case 81: case 175:
    case 111: case 171: case 132: case 131: case 31: case 37: case 38: case 140: case 63: case 68:
    case 65: case 50: case 75: case 76:
    case 53: case 67: case 108: case 109: case 114: case 128: case 134: case 135: case 136:
    case 156: case 163: case 164: case 180:
    case 43: case 44: case 125: case 126: case 181: case 182:
    case 85: case 113: case 188: case 189: case 190: case 191: case 192:
    case 101: case 102: case 160:
    case 13: case 82: case 12: case 88:
    case 27: case 28: case 66: case 157:
        return false;
    default:
        return true;
    }
}

// RotationUtils.smoothAngles: at most stepDegrees along the straight line to the target; 180 or more snaps
static void smooth(float from_yaw, float from_pitch, float *yaw, float *pitch, float step) {
    if (step <= 0.0f) {
        *yaw = from_yaw;
        *pitch = fclamp(from_pitch, -90.0f, 90.0f);
        return;
    }
    if (step >= 180.0f) {
        *pitch = fclamp(*pitch, -90.0f, 90.0f);
        return;
    }
    float dyaw = wrap180(*yaw - from_yaw), dpitch = *pitch - from_pitch;
    float length = (float)sqrt((double)(dyaw * dyaw + dpitch * dpitch));
    if (length < 0.001f) {
        *pitch = fclamp(*pitch, -90.0f, 90.0f);
        return;
    }
    float part = (step < length ? step : length) / length;
    *yaw = from_yaw + dyaw * part;
    *pitch = fclamp(from_pitch + dpitch * part, -90.0f, 90.0f);
}

// ------------------------------------------------------------------------------------------------------------
// Java members the start-up table lacks (looked up once per session)
// ------------------------------------------------------------------------------------------------------------
static unsigned char s_looked_up;
static jmethodID m_is_replaceable, m_can_place, m_right_click, m_sync_item, m_get_front;
static jclass c_item_block, c_facing;
static jobject g_facing[6];
static unsigned char s_facings_ok;

struct J {
    Jvm *jvm;
    JNIEnv *env;
    const JNINativeInterface_ *t;
    JIds *ids;
    jobject mc, world, player, pos, eye_obj;
    Ctx *ctx;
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
    jclass cls = 0;
    m_is_replaceable = ext_method(jvm, &mid, ids->Block, {"a", "isReplaceable", "func_176200_f"},
                                  {"(Ladm;Lcj;)Z", "(Lnet/minecraft/world/World;Lnet/minecraft/util/BlockPos;)Z",
                                   "(Lnet/minecraft/world/World;Lnet/minecraft/util/BlockPos;)Z"}, false);
    c_item_block = ext_class(jvm, &cls, {"yo", "net/minecraft/item/ItemBlock", "net/minecraft/item/ItemBlock"});
    mid = 0;
    m_can_place = ext_method(jvm, &mid, c_item_block, {"a", "canPlaceBlockOnSide", "func_179222_a"},
                             {"(Ladm;Lcj;Lcq;Lwn;Lzx;)Z",
                              "(Lnet/minecraft/world/World;Lnet/minecraft/util/BlockPos;Lnet/minecraft/util/EnumFacing;Lnet/minecraft/entity/player/EntityPlayer;Lnet/minecraft/item/ItemStack;)Z",
                              "(Lnet/minecraft/world/World;Lnet/minecraft/util/BlockPos;Lnet/minecraft/util/EnumFacing;Lnet/minecraft/entity/player/EntityPlayer;Lnet/minecraft/item/ItemStack;)Z"},
                             false);
    mid = 0;
    m_right_click = ext_method(jvm, &mid, ids->PlayerControllerMP, {"a", "onPlayerRightClick", "func_178890_a"},
                               {"(Lbew;Lbdb;Lzx;Lcj;Lcq;Laui;)Z",
                                "(Lnet/minecraft/client/entity/EntityPlayerSP;Lnet/minecraft/client/multiplayer/WorldClient;Lnet/minecraft/item/ItemStack;Lnet/minecraft/util/BlockPos;Lnet/minecraft/util/EnumFacing;Lnet/minecraft/util/Vec3;)Z",
                                "(Lnet/minecraft/client/entity/EntityPlayerSP;Lnet/minecraft/client/multiplayer/WorldClient;Lnet/minecraft/item/ItemStack;Lnet/minecraft/util/BlockPos;Lnet/minecraft/util/EnumFacing;Lnet/minecraft/util/Vec3;)Z"},
                               false);
    mid = 0;
    m_sync_item = ext_method(jvm, &mid, ids->PlayerControllerMP, {"n", "syncCurrentPlayItem", "func_78750_j"}, {"()V", "()V", "()V"}, false);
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
    exc(j);
    (void)0;
}

// ---- handler frame ----
static bool begin(J &j, Ctx *ctx, bool need_eye) {
    if (!ctx || !ctx->jvm || !ctx->player || !ctx->world || !ctx->minecraft) return false;
    j.jvm = (Jvm *)ctx->jvm;
    if (!j.jvm->ids || !j.jvm->env) return false;
    j.env = j.jvm->env;
    j.t = slinky_jni(j.env);
    j.ids = j.jvm->ids;
    j.ctx = ctx;
    if (!j.t || j.ids->variant == 0) return false;   // 1.8 world API (BlockPos / IBlockState) only
    if (j.t->PushLocalFrame(j.env, 64) < 0) {
        exc(j);
        return false;
    }
    lookup(j);
    JIds *ids = j.ids;
    if (!m_is_replaceable || !c_item_block || !m_can_place || !m_right_click || !s_facings_ok || !ids->World_getBlockState ||
        !ids->_init__getBlock || !ids->World_rayTraceBlocks || !ids->Vec3__init_ || !ids->BlockPos__init_ ||
        !ids->EntityLivingBase_getPosition || !ids->MovingObjectPosition_sideHit || !ids->MovingObjectPosition_blockPos ||
        !ids->Item_getIdFromItem || !ids->Item) {
        static bool logged;
        if (!logged) {
            logged = true;
            (void)0;
        }
        j.t->PopLocalFrame(j.env, 0);
        return false;
    }
    j.mc = (jobject)ctx->minecraft;
    j.world = (jobject)ctx->world;
    j.player = (jobject)ctx->player;
    j.pos = 0;
    j.eye_obj = 0;
    if (need_eye) {
        j.pos = j.t->NewObject(j.env, ids->BlockPos, ids->BlockPos__init_, 0, 0, 0);   // mutable query position
        if (exc(j) || !j.pos) {
            j.t->PopLocalFrame(j.env, 0);
            return false;
        }
        j.eye_obj = j.t->CallObjectMethod(j.env, j.player, ids->EntityLivingBase_getPosition, 1.0);   // getPositionEyes(1F)
        if (exc(j) || !j.eye_obj) {
            j.t->PopLocalFrame(j.env, 0);
            return false;
        }
    }
    return true;
}
static void end(J &j) {
    exc(j);
    j.t->PopLocalFrame(j.env, 0);
}

// GameSettings.keyBindings[i] (0 = attack, 6 = jump); a local ref
static jobject key_binding(J &j, int i) {
    jobject gs = j.t->GetObjectField(j.env, j.mc, j.ids->Minecraft_gameSettings);
    jobject arr = gs ? j.t->GetObjectField(j.env, gs, j.ids->GameSettings_keyBindings) : 0;
    jobject kb = 0;
    if (arr && j.t->GetArrayLength(j.env, (jarray)arr) > i) kb = j.t->GetObjectArrayElement(j.env, (jobjectArray)arr, i);
    if (exc(j)) kb = 0;
    del(j, arr);
    del(j, gs);
    return kb;
}

static bool screen_closed(J &j) {
    if (!j.ctx->in_game) return false;   // Slinky's own GUI open, or not in a world
    jobject scr = j.t->GetObjectField(j.env, j.mc, j.ids->Minecraft_currentScreen);
    bool closed = !scr && !exc(j);
    del(j, scr);
    return closed;
}

// the module's own bind still held (key-state table: one byte per key code, bit 0 = down)
static bool bind_held(Ctx *ctx) {
    if (!ctx || !ctx->key_state_table) return false;
    int key = *(int *)((char *)&head_hitter_module + 0x1c);
    if (key <= 0 || key >= 0x100) return false;
    return (((unsigned char *)ctx->key_state_table)[key] & 1) != 0;
}

// ---- hotbar ----
struct Hotbar { int id[9]; int count[9]; int current; bool valid; };

static jobject inventory(J &j) { return j.t->GetObjectField(j.env, j.player, j.ids->EntityPlayer_inventory); }

static void read_hotbar(J &j, Hotbar *h) {
    JIds *ids = j.ids;
    h->valid = false;
    h->current = -1;
    for (int i = 0; i < 9; i++) { h->id[i] = -1; h->count[i] = 0; }
    jobject inv = inventory(j);
    if (!inv) return;
    h->current = j.t->GetIntField(j.env, inv, ids->InventoryPlayer_currentItem);
    jobject arr = j.t->GetObjectField(j.env, inv, ids->InventoryPlayer_mainInventory);
    del(j, inv);
    if (exc(j) || !arr) {
        del(j, arr);
        return;
    }
    int len = j.t->GetArrayLength(j.env, (jarray)arr);
    for (int i = 0; i < 9 && i < len; i++) {
        jobject st = j.t->GetObjectArrayElement(j.env, (jobjectArray)arr, i);
        if (exc(j) || !st) continue;
        int size = j.t->GetIntField(j.env, st, ids->ItemStack_stackSize);
        jobject item = j.t->CallObjectMethod(j.env, st, ids->ItemStack_getItem);
        if (exc(j)) item = 0;
        int id = item ? j.t->CallStaticIntMethod(j.env, ids->Item, ids->Item_getIdFromItem, item) : -1;
        if (exc(j)) id = -1;
        if (size > 0 && id > 0) {
            h->id[i] = id;
            h->count[i] = size;
        }
        del(j, item);
        del(j, st);
    }
    del(j, arr);
    h->valid = !exc(j) && h->current >= 0 && h->current <= 8;
}
static int held_id(const Hotbar &h) { return h.valid ? h.id[h.current] : -1; }
// HeadHitter.DBWRo: the fullest solid block stack, slots 8 down to 0 (a tie keeps the higher slot)
static int find_solid_block_slot(const Hotbar &h) {
    int slot = -1, size = -1;
    for (int i = 8; i >= 0; i--)
        if (solid_block_item_id(h.id[i]) && h.count[i] > size) { size = h.count[i]; slot = i; }
    return slot;
}
static void set_hotbar_slot(J &j, int slot) {
    if (slot < 0 || slot > 8) return;
    jobject inv = inventory(j);
    if (!inv) return;
    j.t->SetIntField(j.env, inv, j.ids->InventoryPlayer_currentItem, slot);
    del(j, inv);
    if (m_sync_item) {
        jobject pc = j.t->GetObjectField(j.env, j.mc, j.ids->Minecraft_playerController);
        if (pc) {
            j.t->CallVoidMethod(j.env, pc, m_sync_item);
            exc(j);
            del(j, pc);
        }
    }
}
// the held stack (local ref) when it is an ItemBlock, else 0
static jobject held_block_stack(J &j) {
    jobject inv = inventory(j);
    if (!inv) return 0;
    int cur = j.t->GetIntField(j.env, inv, j.ids->InventoryPlayer_currentItem);
    jobject arr = j.t->GetObjectField(j.env, inv, j.ids->InventoryPlayer_mainInventory);
    del(j, inv);
    jobject st = 0;
    if (arr && cur >= 0 && cur <= 8 && j.t->GetArrayLength(j.env, (jarray)arr) > cur) st = j.t->GetObjectArrayElement(j.env, (jobjectArray)arr, cur);
    if (exc(j)) st = 0;
    del(j, arr);
    if (!st) return 0;
    jobject item = j.t->CallObjectMethod(j.env, st, j.ids->ItemStack_getItem);
    if (exc(j)) item = 0;
    bool block = item && j.t->IsInstanceOf(j.env, item, c_item_block);
    del(j, item);
    if (!block) {
        del(j, st);
        return 0;
    }
    return st;
}

// ------------------------------------------------------------------------------------------------------------
// module state (Stitch HeadHitter fields)
// ------------------------------------------------------------------------------------------------------------
struct Cell { int x, y, z; };
static inline bool same(const Cell &a, const Cell &b) { return a.x == b.x && a.y == b.y && a.z == b.z; }
enum { ST_IDLE, ST_HEAD_HITTER, ST_EXTEND_APPROACH, ST_EXTEND_GROUND, ST_EXTEND_AIR };
struct Pending { bool valid; Cell support; int face; double hit[3]; };
enum { MAX_TARGETS = 16 };

static int s_state = ST_IDLE;
static bool s_has_targets;
static Cell s_targets[MAX_TARGETS];
static int s_ntargets;
static bool s_has_current;
static Cell s_current;
static u64 s_target_since_ms, s_progress_ms, s_last_place_tick_ms;
static bool s_has_approach, s_pillar_plan;
static Cell s_approach;
static float s_heading;
static double s_fx, s_fz;
static int s_step_x, s_step_z;
static int s_ground_y;
static Pending s_pending;
static float s_noise_yaw, s_noise_pitch;
static double s_vel_x, s_vel_z, s_last_x, s_last_z;
static unsigned s_last_pos_tick;
static bool s_has_last_pos;
static bool s_key_was_down, s_prime_key = true, s_start_pending, s_ran;
static bool s_aimed;
static bool s_release_attack;
static int s_previous_slot = -1;
static bool s_slot_changed;
static int s_switch_slot = -1;
static bool s_restore_pending;
static unsigned s_tick;
static bool s_jump_due;          // decided at the late tick, written at the next player update
static bool s_jump_pressed;      // keyBindJump is held by us until the next late tick
static unsigned char s_rotating; // slot 13 flag for this tick
static HhRot s_expected_offset;  // the silent offset right after our apply
static bool s_ours;              // this tick's packet carries our look
// Stitch HotbarOwnership (owner "HeadHitter"): the block slot is claimed while it builds, so Auto Tool / Auto Weapon /
// Auto Rod do not switch away mid-build; a switch or the switch back waits while another module holds the hotbar.
static void *const HH_OWNER = (void *)&head_hitter_module;
static int s_hold_slot = -1;     // the block slot it builds with (claimed at the place tick)
static bool s_holding;
static int s_restore_tries;      // place ticks the switch back waited for the hotbar
static bool s_logged_place;

static void erase_target(int i) {
    if (i < 0 || i >= s_ntargets) return;
    for (int k = i + 1; k < s_ntargets; k++) s_targets[k - 1] = s_targets[k];
    s_ntargets--;
}
static void push_target(Cell c) {
    if (s_ntargets < MAX_TARGETS) s_targets[s_ntargets++] = c;
}

static void reset_state() {
    s_state = ST_IDLE;
    s_has_targets = false;
    s_ntargets = 0;
    s_has_current = false;
    s_has_approach = false;
    s_pillar_plan = false;
    s_pending = {};
    s_release_attack = false;
    s_previous_slot = -1;
    s_slot_changed = false;
    s_switch_slot = -1;
    s_restore_pending = false;
    s_has_last_pos = false;
    s_last_place_tick_ms = 0;
    s_jump_due = false;
    s_rotating = 0;
    s_ours = false;
    s_aimed = false;
    if (s_holding) release_owner(HH_OWNER);
    s_holding = false;
    s_hold_slot = -1;
    s_restore_tries = 0;
}

// HeadHitter.resetToIdle from the plan: the slot write waits for the place tick
static void reset_to_idle_deferred() {
    s_state = ST_IDLE;
    s_has_targets = false;
    s_ntargets = 0;
    s_has_current = false;
    s_has_approach = false;
    s_pillar_plan = false;
    s_pending = {};
    s_switch_slot = -1;
    if (s_slot_changed || s_previous_slot != -1) s_restore_pending = true;
}

// HeadHitter.restoreHotbarSlot (Stitch RestoreSlotNow): the old slot back when it switched and you are not on it,
// only as the hotbar's owner. While another module holds the hotbar it waits for a later place tick (may_wait, up to
// 20), then lets go without writing; the claim is let go after it.
static void restore_slot_now(J &j, bool may_wait) {
    const int RESTORE_TRIES = 20;
    if (s_slot_changed && s_previous_slot != -1) {
        Hotbar h;
        read_hotbar(j, &h);
        if (h.valid && h.current != s_previous_slot) {
            bool mine = claim_release_hotbar_module(HH_OWNER);
            if (!mine && may_wait && ++s_restore_tries < RESTORE_TRIES) return;   // still pending: next place tick
            if (mine) set_hotbar_slot(j, s_previous_slot);
        }
    }
    s_restore_pending = false;
    s_restore_tries = 0;
    s_slot_changed = false;
    s_previous_slot = -1;
    release_owner(HH_OWNER);
    s_holding = false;
    s_hold_slot = -1;
}

// keyBindJump back to the physical key once our one-tick press is over
static void release_jump(J &j) {
    if (!s_jump_pressed) return;
    s_jump_pressed = false;
    jobject kb = key_binding(j, 6);
    if (!kb) return;
    bool down = java_get_key_binding_key_code(j.jvm, kb);
    exc(j);
    j.t->SetBooleanField(j.env, kb, j.ids->KeyBinding_pressed, down ? 1 : 0);
    del(j, kb);
}

// ------------------------------------------------------------------------------------------------------------
// one plan's world reads (Stitch HeadHitter::Pass): the player, and each block read once
// ------------------------------------------------------------------------------------------------------------
struct CacheEntry { int x, y, z; unsigned gen; signed char repl; };
enum { CACHE_SIZE = 2048 };
static CacheEntry s_cache[CACHE_SIZE];
static unsigned s_gen;

struct Pass {
    J *j;
    u64 now;
    double x, y, z, eye_y;
    float yaw, pitch;   // camera
    bool on_ground, screen_closed, refused;
    jobject stack;      // held ItemBlock stack (local ref of the frame) or 0
};

// Block.isReplaceable at the cell: 1 / 0, -1 when the read failed (sets refused; never counted as air)
static int repl_uncached(J &j, int x, int y, int z) {
    JIds *ids = j.ids;
    j.t->SetIntField(j.env, j.pos, ids->BlockPos_a, x);
    j.t->SetIntField(j.env, j.pos, ids->BlockPos_c, y);
    j.t->SetIntField(j.env, j.pos, ids->BlockPos_d, z);
    jobject state = j.t->CallObjectMethod(j.env, j.world, (jmethodID)ids->World_getBlockState, j.pos);
    if (exc(j) || !state) {
        del(j, state);
        return -1;
    }
    jobject block = j.t->CallObjectMethod(j.env, state, ids->_init__getBlock);
    del(j, state);
    if (exc(j) || !block) {
        del(j, block);
        return -1;
    }
    bool r = j.t->CallBooleanMethod(j.env, block, m_is_replaceable, j.world, j.pos) != 0;
    del(j, block);
    if (exc(j)) return -1;
    return r ? 1 : 0;
}
static int replaceable(Pass &p, int x, int y, int z) {
    if (y < 0 || y > 255) return 1;
    unsigned h = ((unsigned)x * 73856093u) ^ ((unsigned)y * 19349663u) ^ ((unsigned)z * 83492791u);
    int r;
    for (int probe = 0; probe < 8; probe++) {
        CacheEntry &e = s_cache[(h + probe) & (CACHE_SIZE - 1)];
        if (e.gen == s_gen) {
            if (e.x == x && e.y == y && e.z == z) return e.repl;
            continue;
        }
        r = repl_uncached(*p.j, x, y, z);
        if (r < 0) {
            p.refused = true;
            return -1;
        }
        e.x = x; e.y = y; e.z = z; e.gen = s_gen; e.repl = (signed char)r;
        return r;
    }
    r = repl_uncached(*p.j, x, y, z);
    if (r < 0) p.refused = true;
    return r;
}

// ItemBlock.canPlaceBlockOnSide for the held block on that face of the cell: 1 / 0, -1 refused
static int can_place(Pass &p, int x, int y, int z, int face) {
    J &j = *p.j;
    if (!p.stack || face < 0 || face > 5) return 0;   // an empty hand or a non-block item places nothing
    JIds *ids = j.ids;
    jobject item = j.t->CallObjectMethod(j.env, p.stack, ids->ItemStack_getItem);
    if (exc(j) || !item) {
        del(j, item);
        p.refused = true;
        return -1;
    }
    j.t->SetIntField(j.env, j.pos, ids->BlockPos_a, x);
    j.t->SetIntField(j.env, j.pos, ids->BlockPos_c, y);
    j.t->SetIntField(j.env, j.pos, ids->BlockPos_d, z);
    bool r = j.t->CallBooleanMethod(j.env, item, m_can_place, j.world, j.pos, g_facing[face], j.player, p.stack) != 0;
    del(j, item);
    if (exc(j)) {
        p.refused = true;
        return -1;
    }
    return r ? 1 : 0;
}

// the first block with ground under it, from the feet down; NO_GROUND when refused
static int ground_y(Pass &p, int bx, int bz) {
    int gy = ifloor(p.y);
    while (gy > 0) {
        int open = replaceable(p, bx, gy - 1, bz);
        if (open < 0) return NO_GROUND;
        if (!open) break;
        --gy;
    }
    return gy;
}

// feet level of a column near from_y (Stitch Pass::FeetLevel)
static int feet_level(Pass &p, int bx, int bz, int from_y, int up, int down) {
    int here = replaceable(p, bx, from_y, bz);
    if (here < 0) return NO_GROUND;
    if (!here) {
        for (int cy = from_y + 1; cy <= from_y + up; cy++) {
            int open = replaceable(p, bx, cy, bz);
            if (open < 0) return NO_GROUND;
            if (open) return cy;
        }
        return NO_GROUND;
    }
    for (int cy = from_y; cy >= from_y - down; cy--) {
        int below = replaceable(p, bx, cy - 1, bz);
        if (below < 0) return NO_GROUND;
        if (!below) return cy;
    }
    return NO_GROUND;
}

struct Support { Cell cell; const Face *face; };

// HeadHitter.swXu (reach) / canPlaceAgainstAnySide (no reach)
static bool find_support(Pass &p, const Cell &t, bool reach, Support *out) {
    int open = replaceable(p, t.x, t.y, t.z);
    if (open <= 0) return false;
    for (int i = 0; i < 6; i++) {
        const Face &f = FACES[i];
        Cell s = {t.x - f.x, t.y - f.y, t.z - f.z};
        int air = replaceable(p, s.x, s.y, s.z);
        if (air < 0) return false;
        if (air) continue;
        int can = can_place(p, s.x, s.y, s.z, f.id);
        if (can < 0) return false;
        if (!can) continue;
        double dx = s.x + 0.5 + f.x * 0.499 - p.x;
        double dy = s.y + 0.5 + f.y * 0.499 - p.eye_y;
        double dz = s.z + 0.5 + f.z * 0.499 - p.z;
        if (!reach || sqrt(dx * dx + dy * dy + dz * dz) <= REACH) {
            out->cell = s;
            out->face = &f;
            return true;
        }
    }
    return false;
}

// a block already stands next to the cell with a face centre within `reach`: 1 / 0, -1 refused
static int has_solid_neighbour(Pass &p, const Cell &t, double reach) {
    for (int i = 0; i < 6; i++) {
        const Face &f = FACES[i];
        Cell s = {t.x - f.x, t.y - f.y, t.z - f.z};
        int open = replaceable(p, s.x, s.y, s.z);
        if (open < 0) return -1;
        if (open) continue;
        double dx = s.x + 0.5 + f.x * 0.499 - p.x;
        double dy = s.y + 0.5 + f.y * 0.499 - p.eye_y;
        double dz = s.z + 0.5 + f.z * 0.499 - p.z;
        if (sqrt(dx * dx + dy * dy + dz * dz) <= reach) return 1;
    }
    return 0;
}

// RotationUtils.CUcKq: 0.45 into the block, half a block toward the face, from the feet x/z and the eyes' y
static void angles_to(const Pass &p, const Support &s, float *out_yaw, float *out_pitch) {
    double dx = s.cell.x + 0.45 + s.face->x * 0.5 - p.x;
    double dy = s.cell.y + 0.45 + s.face->y * 0.5 - p.eye_y;
    double dz = s.cell.z + 0.45 + s.face->z * 0.5 - p.z;
    const double deg = 180.0 / PI;
    *out_yaw = p.yaw + wrap180((float)(atan2(dz, dx) * deg) - 90.0f - p.yaw);
    float target = (float)(-atan2(dy, sqrt(dx * dx + dz * dz)) * deg);
    *out_pitch = fclamp(p.pitch + wrap180(target - p.pitch), -90.0f, 90.0f);
}

// RotationUtils.traceBlockHit: World.rayTraceBlocks(eye, eye + look * 4.5, false, false, false); when it lands on
// that face of the support block, `out` is the placement (block, face, the ray's hit point)
static void trace_to(Pass &p, const Support &s, float look_yaw, float look_pitch, Pending *out) {
    J &j = *p.j;
    JIds *ids = j.ids;
    const float k = 0.017453292f;
    float f = (float)cos((double)(-look_yaw * k - 3.1415927f));
    float f1 = (float)sin((double)(-look_yaw * k - 3.1415927f));
    float f2 = (float)-cos((double)(-look_pitch * k));
    float f3 = (float)sin((double)(-look_pitch * k));
    double lx = (double)(f1 * f2), ly = (double)f3, lz = (double)(f * f2);
    double ex = p.x, ez = p.z;
    jobject to = j.t->NewObject(j.env, ids->Vec3, ids->Vec3__init_, ex + lx * REACH, p.eye_y + ly * REACH, ez + lz * REACH);
    if (exc(j) || !to) {
        del(j, to);
        return;
    }
    jobject mop = j.t->CallObjectMethod(j.env, j.world, ids->World_rayTraceBlocks, j.eye_obj, to, 0, 0, 0);
    del(j, to);
    if (exc(j) || !mop) {
        del(j, mop);
        return;
    }
    jobject type = j.t->GetObjectField(j.env, mop, ids->MovingObjectPosition_typeOfHit);
    int type_id = type ? j.t->CallIntMethod(j.env, type, ids->Enum_ordinal) : -1;
    if (exc(j)) type_id = -1;
    del(j, type);
    jobject bp = type_id == 1 ? j.t->GetObjectField(j.env, mop, ids->MovingObjectPosition_blockPos) : 0;
    jobject side = type_id == 1 ? j.t->GetObjectField(j.env, mop, (jfieldID)ids->MovingObjectPosition_sideHit) : 0;
    jobject hv = type_id == 1 ? j.t->GetObjectField(j.env, mop, ids->MovingObjectPosition_hitVec) : 0;
    if (exc(j) || !bp || !side || !hv) {
        del(j, hv);
        del(j, side);
        del(j, bp);
        del(j, mop);
        return;
    }
    int bx = j.t->GetIntField(j.env, bp, ids->BlockPos_a);
    int by = j.t->GetIntField(j.env, bp, ids->BlockPos_c);
    int bz = j.t->GetIntField(j.env, bp, ids->BlockPos_d);
    int face = j.t->CallIntMethod(j.env, side, ids->Enum_ordinal);
    double hx = j.t->GetDoubleField(j.env, hv, ids->Vec3_xCoord);
    double hy = j.t->GetDoubleField(j.env, hv, ids->Vec3_yCoord);
    double hz = j.t->GetDoubleField(j.env, hv, ids->Vec3_zCoord);
    bool bad = exc(j);
    del(j, hv);
    del(j, side);
    del(j, bp);
    del(j, mop);
    if (bad || face != s.face->id || bx != s.cell.x || by != s.cell.y || bz != s.cell.z) return;
    if (!finite_d(hx) || !finite_d(hy) || !finite_d(hz)) return;
    out->valid = true;
    out->support = s.cell;
    out->face = s.face->id;
    out->hit[0] = hx;
    out->hit[1] = hy;
    out->hit[2] = hz;
}

// ------------------------------------------------------------------------------------------------------------
// Stitch HeadHitter logic
// ------------------------------------------------------------------------------------------------------------
static void set_heading(float yaw) {
    const double r = PI / 180.0;
    s_heading = yaw;
    s_fx = -sin(yaw * r);
    s_fz = cos(yaw * r);
    s_step_x = iround(s_fx);
    s_step_z = iround(s_fz);
}

// a silent look for this tick's movement packet (keys stay relative to the screen: movement fix on, slot 13)
static void rotate(Pass &p, float yaw, float pitch) {
    J &j = *p.j;
    s_aimed = true;
    if (!finite_f(yaw) || !finite_f(pitch)) return;
    if (!update_rotation_priority_peak(ROTATION_PRIORITY)) return;
    HhRot er = get_entity_rotation(j.jvm, j.player);
    HhRot off = get_silent_rotation_offset();
    float cy = er.yaw + off.yaw, cp = er.pitch + off.pitch;
    float dy = wrap180(yaw - cy), dp = fclamp(pitch, -90.0f, 90.0f) - cp;
    // Stitch SilentRotationGrid::Snap: the turn from the last sent look is rounded to the NEAREST whole mouse step.
    // The engine applies the offset in whole steps by truncation (set_rotation_active), so round here first and
    // nudge 1/1000 step against the truncation (as Clutch Assist's quantize); without the rounding the sent look
    // fell short of the target by up to a whole step. The step is the engine's own (mouse_sensitivity_step, the
    // value its truncation divides by); recomputed from the sensitivity only before the engine has set it.
    float step = mouse_sensitivity_step;
    if (!finite_f(step) || !(step > 1.0e-4f)) {
        jobject gs = j.t->GetObjectField(j.env, j.mc, j.ids->Minecraft_gameSettings);
        float sens = gs ? j.t->GetFloatField(j.env, gs, j.ids->GameSettings_mouseSensitivity) : 0.5f;
        del(j, gs);
        if (exc(j) || !finite_f(sens)) sens = 0.5f;
        float f = sens * 0.6f + 0.2f;
        step = f * f * f * 8.0f * 0.15f;
    }
    if (finite_f(step) && step > 1.0e-4f) {
        double ny = floor((double)dy / step + 0.5), np = floor((double)dp / step + 0.5);
        if (cp + np * step > 90.0) np -= 1.0;    // never past straight down / up
        if (cp + np * step < -90.0) np += 1.0;
        dy = (float)(ny * step);
        dp = (float)(np * step);
    }
    if (dy != 0.0f) dy += (dy > 0.0f ? 1.0f : -1.0f) * step * 0.001f;
    if (dp != 0.0f) dp += (dp > 0.0f ? 1.0f : -1.0f) * step * 0.001f;
    apply_silent_rotation(HhRot{dy, dp});
    s_expected_offset = get_silent_rotation_offset();
    s_rotating = 1;
}

// RotationUtils.lastSentRotation: the player's rotation (= the server one while a silent look runs) plus what
// other modules already queued this tick
static void last_sent(J &j, float *yaw, float *pitch) {
    HhRot er = get_entity_rotation(j.jvm, j.player);
    HhRot off = get_silent_rotation_offset();
    *yaw = er.yaw + off.yaw;
    *pitch = er.pitch + off.pitch;
}

// Randomization: up to 40 % turn speed variation and a slowly drifting aim offset (1.5 / 1 degrees) at 100 %
static float turn_step(float *yaw, float *pitch) {
    float base = turn_speed();
    float r = randomization();
    if (r <= 0.0f) {
        s_noise_yaw = s_noise_pitch = 0.0f;
        return base;
    }
    s_noise_yaw = fclamp(s_noise_yaw + (rnd01() - 0.5f) * 0.8f * r, -1.5f * r, 1.5f * r);
    s_noise_pitch = fclamp(s_noise_pitch + (rnd01() - 0.5f) * 0.5f * r, -1.0f * r, 1.0f * r);
    *yaw += s_noise_yaw;
    *pitch += s_noise_pitch;
    if (base >= 180.0f) return base;
    float v = base * (1.0f + (rnd01() * 2.0f - 1.0f) * 0.4f * r);
    return v > 1.0f ? v : 1.0f;
}

static void select_extend_state(const Pass &p) { s_state = p.on_ground ? ST_EXTEND_GROUND : ST_EXTEND_AIR; }
static double approach_ahead(const Pass &p) { return (s_approach.x + 0.5 - p.x) * s_fx + (s_approach.z + 0.5 - p.z) * s_fz; }
static double roof_reach() { return 0.8 * (dabs(s_fx) + dabs(s_fz)); }
static bool past_roof(const Pass &p) { return approach_ahead(p) < -roof_reach(); }
static double roof_side(const Pass &p) { return (p.x - (s_approach.x + 0.5)) * -s_fz + (p.z - (s_approach.z + 0.5)) * s_fx; }

// you left the roof before reaching it: backing off, out of its column, or strafing out of it
static bool left_roof(const Pass &p) {
    if (!s_has_approach) return false;
    double along = s_vel_x * s_fx + s_vel_z * s_fz;
    if (along < -AWAY_SPEED) return true;
    double side = roof_side(p);
    if (dabs(side) > roof_reach() + COLUMN_SLACK) return true;
    double side_vel = s_vel_x * -s_fz + s_vel_z * s_fx;
    return dabs(side) > roof_reach() * 0.5 && side * side_vel > 0.0 && dabs(side_vel) > AWAY_SPEED;
}

static bool roof_ready(Pass &p) {
    if (!s_has_approach) return false;
    return replaceable(p, s_approach.x, s_approach.y, s_approach.z) == 0;
}

// jump while building only when the head would reach the roof (Stitch JumpDue)
static bool jump_due(Pass &p) {
    if (!head_hitter_auto_jump.value) return s_pillar_plan && !roof_ready(p) && !past_roof(p) && !left_roof(p);
    double along = s_vel_x * s_fx + s_vel_z * s_fz;
    if (past_roof(p) || left_roof(p)) return false;
    bool roof = roof_ready(p);
    if (s_pillar_plan && !roof) return true;
    if (!roof) return false;
    // the movement line against the roof footprint grown by the player's half width
    double ahead = 0.0, exit = 1.0e9;
    struct Clip {
        double *ahead, *exit;
        bool operator()(double pos, double dir, double lo, double hi) const {
            if (dabs(dir) < 1.0e-9) return pos >= lo && pos <= hi;
            double a = (lo - pos) / dir, b = (hi - pos) / dir;
            if (a > b) { double t = a; a = b; b = t; }
            *ahead = dmax(*ahead, a);
            *exit = dmin(*exit, b);
            return *ahead <= *exit;
        }
    } clip = {&ahead, &exit};
    if (!clip(p.x, s_fx, s_approach.x - 0.3, s_approach.x + 1.3) || !clip(p.z, s_fz, s_approach.z - 0.3, s_approach.z + 1.3)) return false;
    if (ahead <= 0.0) return true;   // your head is under it
    if (along < APPROACH_SPEED) return false;
    double speed = dclamp(along, MIN_SPEED, MAX_SPEED);
    return ahead <= speed * JUMP_LEAD_TICKS;
}

// body (0.3 half width) sweep from s along e crosses cell c (Stitch BuildTargets `crosses`)
static bool crosses(double sx, double sz, double ex, double ez, int cx, int cz) {
    double t0 = 0.0, t1 = 1.0;
    double pos[2] = {sx, sz}, dir[2] = {ex, ez}, lo[2] = {cx - 0.3, cz - 0.3}, hi[2] = {cx + 1.3, cz + 1.3};
    for (int i = 0; i < 2; i++) {
        if (dabs(dir[i]) < 1.0e-9) {
            if (!(pos[i] > lo[i] && pos[i] < hi[i])) return false;
            continue;
        }
        double a = (lo[i] - pos[i]) / dir[i], b = (hi[i] - pos[i]) / dir[i];
        if (a > b) { double t = a; a = b; b = t; }
        t0 = dmax(t0, a);
        t1 = dmin(t1, b);
        if (!(t0 < t1)) return false;
    }
    return true;
}

// HeadHitter.buildHeadHitterTargets with Stitch's rules (ready-made spots first, pillar never on your line)
static bool build_targets(Pass &p) {
    J &j = *p.j;
    int bx = ifloor(p.x), bz = ifloor(p.z);
    int ground = ground_y(p, bx, bz);
    if (ground == NO_GROUND) return false;
    set_heading(p.yaw);

    double along = s_vel_x * s_fx + s_vel_z * s_fz;
    double mx = j.t->GetDoubleField(j.env, j.player, j.ids->Entity_motionX);
    double mz = j.t->GetDoubleField(j.env, j.player, j.ids->Entity_motionZ);
    // the motion after this tick's physics is the step after friction: scaled back to a step
    if (!exc(j) && finite_d(mx) && finite_d(mz)) along = dmax(along, (mx * s_fx + mz * s_fz) / (p.on_ground ? 0.546 : 0.91));
    along = dclamp(along, 0.0, MAX_SPEED);
    double turn_ticks = dceil(90.0 / turn_speed());
    double one_block_ticks = turn_ticks + 1.0;
    double pillar_ticks = turn_ticks + 5.0;
    bool sprinting = java_call_entity_is_sprinting(j.jvm, j.player);
    exc(j);
    double pillar_speed = along + (p.on_ground && sprinting ? 0.2 : 0.0);
    int distance = (int)dceil(pillar_speed * pillar_ticks + roof_reach());
    if (distance < 2) distance = 2;
    if (distance > MAX_PILLAR_AHEAD) distance = MAX_PILLAR_AHEAD;
    int scan_ahead = distance > SCAN_AHEAD ? distance : SCAN_AHEAD;

    const double r = PI / 180.0;
    double side = (p.yaw + 90.0) * r;
    int side_x = dabs(sin(side)) >= dabs(cos(side)) ? -iround(sin(side)) : 0;
    int side_z = side_x == 0 ? iround(cos(side)) : 0;
    double lean = (p.x - (bx + 0.5)) * side_x + (p.z - (bz + 0.5)) * side_z;
    int sign = lean > 0.0 ? -1 : 1;
    int gy = ground;

    // a spot that needs less than the whole pillar, nearest first from your own column
    bool walking = along >= APPROACH_SPEED;
    for (int d = 0; d <= scan_ahead; d++) {
        int cx = ifloor(p.x + s_fx * d), cz = ifloor(p.z + s_fz * d);
        int cg = feet_level(p, cx, cz, gy, GROUND_WINDOW, 0);
        if (p.refused) return false;
        if (cg == NO_GROUND) cg = gy;
        int feet = replaceable(p, cx, cg, cz);
        int head = replaceable(p, cx, cg + 1, cz);
        int roof = replaceable(p, cx, cg + 2, cz);
        if (feet < 0 || head < 0 || roof < 0) return false;
        if (!feet || !head) continue;   // a wall, not a way through
        double ahead = (cx + 0.5 - p.x) * s_fx + (cz + 0.5 - p.z) * s_fz;
        double lead = ahead - along * (roof ? one_block_ticks : 1.0);
        double min_lead = walking ? (p.on_ground || !roof ? 0.0 : roof_reach()) : -roof_reach();
        if (lead < min_lead) continue;
        if (roof) {
            int rests = has_solid_neighbour(p, Cell{cx, cg + 2, cz}, REACH + REACH_SLACK);
            if (rests < 0) return false;
            if (!rests) continue;
        }
        s_approach = Cell{cx, cg + 2, cz};
        s_has_approach = true;
        s_ntargets = 0;
        s_pillar_plan = false;
        if (roof) push_target(s_approach);
        s_has_targets = true;
        return true;
    }

    // the roof column and the ground there (raised ground only)
    int rx = ifloor(p.x + s_fx * distance), rz = ifloor(p.z + s_fz * distance);
    int ga = feet_level(p, rx, rz, gy, GROUND_WINDOW, 0);
    if (p.refused) return false;
    if (ga == NO_GROUND) ga = gy;
    int roof_y = ga + 2;

    struct SideC { int x, z; };
    int ahead_x = s_fx > 0.0 ? 1 : -1, ahead_z = s_fz > 0.0 ? 1 : -1;
    bool x_first = dabs(s_fx) <= dabs(s_fz);
    SideC sides[4] = {{side_x * sign, side_z * sign}, {-side_x * sign, -side_z * sign},
                      x_first ? SideC{ahead_x, 0} : SideC{0, ahead_z}, x_first ? SideC{0, ahead_z} : SideC{ahead_x, 0}};
    int chosen_x = 0, chosen_z = 0, base = ga;
    bool found = false;
    double mxr = rx + 0.5, mzr = rz + 0.5;
    for (int i = 0; i < 4; i++) {
        const SideC &c = sides[i];
        if ((c.x == 0) == (c.z == 0)) continue;
        int px = rx + c.x, pz = rz + c.z;
        // never on your walking line: up to the roof, and PATH_BEYOND past its centre
        if (crosses(p.x, p.z, mxr - p.x, mzr - p.z, px, pz) || crosses(mxr, mzr, s_fx * PATH_BEYOND, s_fz * PATH_BEYOND, px, pz)) continue;
        // the side column's own floor (or blocks already there) carries the pillar
        int b = ga;
        bool ok = false;
        int open = replaceable(p, px, ga, pz);
        if (open < 0) return false;
        if (!open) {
            int top = feet_level(p, px, pz, ga, roof_y - ga + 1, 0);
            if (p.refused) return false;
            b = top == NO_GROUND ? roof_y + 1 : top;
            ok = true;
        } else {
            int below = replaceable(p, px, ga - 1, pz);
            if (below < 0) return false;
            if (!below) {
                b = ga;
                ok = true;
            }
        }
        if (ok) {
            chosen_x = c.x;
            chosen_z = c.z;
            base = b;
            found = true;
            break;
        }
    }
    if (!found) return false;   // no side column carries a pillar (1-wide bridge): nothing at all
    int px = rx + chosen_x, pz = rz + chosen_z;
    s_approach = Cell{rx, roof_y, rz};
    s_has_approach = true;
    s_ntargets = 0;
    for (int cy = base; cy <= roof_y; cy++) push_target(Cell{px, cy, pz});
    push_target(s_approach);
    s_pillar_plan = true;
    s_has_targets = true;
    return true;
}

// HeadHitter.beginExtend
static void begin_extend(Pass &p) {
    int ground = ground_y(p, ifloor(p.x), ifloor(p.z));
    if (ground == NO_GROUND) return;   // tried again next tick
    s_ground_y = ground;
    s_pending = {};
    if (s_has_approach && approach_ahead(p) <= -1.5) {
        select_extend_state(p);
        return;
    }
    s_state = ST_EXTEND_APPROACH;
}

// the block slot: false when this tick does nothing else (switch pending, or no blocks: idle)
static bool ensure_block_slot(Pass &p, const Hotbar &h) {
    if (solid_block_item_id(held_id(h))) return true;
    int slot = find_solid_block_slot(h);
    if (slot == -1) {
        reset_to_idle_deferred();
        return false;
    }
    if (s_previous_slot == -1) s_previous_slot = h.current;
    if (slot != h.current) {
        s_switch_slot = slot;   // lands at the place tick, so this tick does nothing else
        s_slot_changed = true;
        return false;
    }
    return true;
}

// HeadHitter.tickHeadHitter
static void tick_head_hitter(Pass &p) {
    if (!s_has_targets) return;
    u64 limit = NO_PROGRESS_MS + turn_allowance_ms();
    if (p.now - s_progress_ms > limit) {
        (void)0;
        reset_to_idle_deferred();
        return;
    }
    for (int i = 0; i < s_ntargets;) {   // drop the cells that are filled
        int open = replaceable(p, s_targets[i].x, s_targets[i].y, s_targets[i].z);
        if (open < 0) return;
        if (open) i++;
        else erase_target(i);
    }
    if (s_ntargets == 0) {
        // the roof stands: stay (the jump is timed to it) until you are past it; leaving it ends it now
        if (p.screen_closed && roof_ready(p) && !past_roof(p)) {
            s_pending = {};
            if (left_roof(p)) {
                (void)0;
                reset_to_idle_deferred();
            }
            return;
        }
        if (bind_held(p.j->ctx) && p.screen_closed && head_hitter_extend.value)
            begin_extend(p);
        else
            reset_to_idle_deferred();
        s_pending = {};
        return;
    }
    s_pending = {};

    Hotbar h;
    read_hotbar(*p.j, &h);
    if (!h.valid) return;
    if (!ensure_block_slot(p, h)) return;
    s_hold_slot = h.current;   // the block slot it builds with: claimed at the place tick

    Cell t = s_targets[0];
    if (!s_has_current || !same(t, s_current)) {
        s_current = t;
        s_has_current = true;
        s_target_since_ms = p.now;
    }
    Support support;
    bool have = find_support(p, t, true, &support);
    if (p.refused) return;
    if (!have) {
        Support any;
        bool some = find_support(p, t, false, &any);
        if (p.refused) return;
        if (!some) {   // nothing to place against: skip the cell
            erase_target(0);
            s_has_current = false;
        }
    } else if (p.now - s_target_since_ms > TARGET_TIMEOUT_MS + turn_allowance_ms()) {
        erase_target(0);
        s_has_current = false;
    } else {
        float from_yaw, from_pitch;
        last_sent(*p.j, &from_yaw, &from_pitch);
        float yaw, pitch;
        angles_to(p, support, &yaw, &pitch);
        float step = turn_step(&yaw, &pitch);
        smooth(from_yaw, from_pitch, &yaw, &pitch, step);
        trace_to(p, support, yaw, pitch, &s_pending);   // placed only if this look hits the face
        rotate(p, yaw, pitch);
    }
}

// HeadHitter.tickApproach
static void tick_approach(Pass &p) {
    if (!s_has_approach || approach_ahead(p) <= -1.5) select_extend_state(p);
}

// HeadHitter.MhYq (Extend, on the ground): heading and ground follow you
static void tick_ground(Pass &p) {
    set_heading(p.yaw);
    int ground = ground_y(p, ifloor(p.x), ifloor(p.z));
    if (ground == NO_GROUND) return;
    s_ground_y = ground;
    if (!p.on_ground) {
        s_state = ST_EXTEND_AIR;
        s_pending = {};
    }
}

// HeadHitter.OORQ (Extend, in the air): the first open roof cell behind you; look back and slightly down when none
static void tick_air(Pass &p) {
    if (p.on_ground) {
        s_state = ST_EXTEND_GROUND;
        s_pending = {};
        tick_ground(p);
        return;
    }
    float yaw = s_heading + 180.0f, pitch = 5.0f;
    int bx = ifloor(p.x), bz = ifloor(p.z);
    s_pending = {};
    Hotbar h;
    read_hotbar(*p.j, &h);
    if (!h.valid) return;
    if (!ensure_block_slot(p, h)) return;
    s_hold_slot = h.current;
    Support placement;
    bool have = false;
    for (int i = 0; i <= 4; i++) {
        Cell t = {bx - s_step_x * i, s_ground_y + 2, bz - s_step_z * i};
        Support s;
        bool ok = find_support(p, t, true, &s);
        if (p.refused) return;
        if (!ok) continue;
        angles_to(p, s, &yaw, &pitch);
        placement = s;
        have = true;
        break;
    }
    yaw += (rnd01() - 0.5f) * 2.0f;
    pitch += (rnd01() - 0.5f) * 1.0f;
    float sent_yaw, sent_pitch;
    last_sent(*p.j, &sent_yaw, &sent_pitch);
    float step = turn_step(&yaw, &pitch);
    smooth(sent_yaw, sent_pitch, &yaw, &pitch, step);
    if (have) trace_to(p, placement, yaw, pitch, &s_pending);
    rotate(p, yaw, pitch);
}

// ------------------------------------------------------------------------------------------------------------
// handlers
// ------------------------------------------------------------------------------------------------------------
struct ToggleEv { char padding_00[8]; Ctx *ctx; void *desc; unsigned char on; };
struct RotFlagEv { char padding_00[8]; unsigned char on, move_fix; };

// onEnable: one build once no screen is open / onDisable: the old slot back, the jump key released
extern "C" void head_hitter_on_toggle(void *event) {
    ToggleEv *e = (ToggleEv *)event;
    if (!e || e->desc != (void *)&head_hitter_module) return;
    if (!e->on && (s_jump_pressed || (s_slot_changed && s_previous_slot != -1))) {
        J j;
        if (begin(j, e->ctx, false)) {
            release_jump(j);
            if (s_slot_changed && s_previous_slot != -1) restore_slot_now(j, false);   // the manager lets go of the hotbar after this
            end(j);
        }
    }
    reset_state();
    s_prime_key = true;
    s_key_was_down = false;
    s_start_pending = e->on != 0;
    s_ran = false;
}

// Stitch OnWorldChange: the plan goes when the world object changes (another server / dimension). Not slot 20:
// EV_WORLD_CHANGE is this engine's block feed (Block ESP's), fired by the World.setBlockState hook for every block
// set (our own placement, the server's block-change echo of it, anyone's block nearby) and by chunk loads / unloads.
// Resetting there wiped the plan right after a placement: "only places 2 blocks / none". Same check as Stasis'
// LoadWorldEvent; the jump key is put back at the next late tick.
static jweak s_world_ref;
static void track_world(J &j) {
    if (s_world_ref && j.t->IsSameObject(j.env, s_world_ref, j.world)) return;
    bool had = s_world_ref != 0;
    if (s_world_ref) j.t->DeleteWeakGlobalRef(j.env, s_world_ref);
    s_world_ref = j.t->NewWeakGlobalRef(j.env, j.world);
    exc(j);
    if (had) {
        reset_state();
        s_prime_key = true;
    }
}

// slot 13 (runs after every late-tick handler): keep the silent look (with movement fix) on while this tick's look
// is set, and note whether it is still the one this tick's packet carries
extern "C" void head_hitter_rotation_flag(void *event) {
    s_ours = false;
    if (s_rotating != 1 || !event) return;
    HhRot off = get_silent_rotation_offset();
    float dy = off.yaw - s_expected_offset.yaw, dp = off.pitch - s_expected_offset.pitch;
    s_ours = dy > -1.0e-3f && dy < 1.0e-3f && dp > -1.0e-3f && dp < 1.0e-3f;
    RotFlagEv *r = (RotFlagEv *)event;
    r->on = 1;
    r->move_fix = 1;
}

// Stitch OnPreMotion: the hotbar slot, the attack key release, the placement
extern "C" void head_hitter_on_place_tick(void *event) {
    Ctx *ctx = event ? ((Hook *)event)->ctx : nullptr;
    J j;
    if (!begin(j, ctx, false)) return;
    track_world(j);   // a new world: no stale placement from the old one
    if (s_switch_slot >= 0) {
        int slot = s_switch_slot;
        s_switch_slot = -1;
        // through the hotbar owner (Stitch HotbarOwnership::Begin): another module holding it makes it wait; the
        // next plan asks again
        if (s_state != ST_IDLE && claim_release_hotbar_module(HH_OWNER)) {
            set_hotbar_slot(j, slot);
            s_hold_slot = slot;
            s_holding = true;
        }
    }
    if (s_restore_pending) restore_slot_now(j, true);
    // keep the hotbar while it builds, so nobody switches away mid-build; let go once idle
    if (s_state != ST_IDLE && s_hold_slot >= 0) {
        if (claim_release_hotbar_module(HH_OWNER)) s_holding = true;
    } else if (s_holding && !s_restore_pending) {
        release_owner(HH_OWNER);
        s_holding = false;
        s_hold_slot = -1;
    }
    if (s_release_attack) {
        s_release_attack = false;
        jobject attack = key_binding(j, 0);
        if (attack && j.t->GetBooleanField(j.env, attack, j.ids->KeyBinding_pressed)) j.t->SetBooleanField(j.env, attack, j.ids->KeyBinding_pressed, 0);
        exc(j);
        del(j, attack);
    }
    // while another module's look wins, the cell's 500 ms clock (and the give-up clock) stop
    u64 now = now_ms();
    bool ours = s_ours;
    if (s_state == ST_HEAD_HITTER && s_has_current && s_aimed && !ours && s_last_place_tick_ms != 0 && now > s_last_place_tick_ms) {
        u64 d = now - s_last_place_tick_ms;
        s_target_since_ms = s_target_since_ms + d < now ? s_target_since_ms + d : now;
        s_progress_ms = s_progress_ms + d < now ? s_progress_ms + d : now;
    }
    s_last_place_tick_ms = now;
    // the place packet's face and hit point come from our look: only when that look is the one going out
    if (s_pending.valid) {
        Pending p = s_pending;
        s_pending = {};
        if (ours && p.face >= 0 && p.face <= 5) {
            Hotbar h;
            read_hotbar(j, &h);
            if (h.valid && !solid_block_item_id(held_id(h))) {
                reset_to_idle_deferred();
                restore_slot_now(j, true);
            } else if (h.valid) {
                jobject st = held_block_stack(j);
                jobject pc = j.t->GetObjectField(j.env, j.mc, j.ids->Minecraft_playerController);
                bool placed = false;
                if (st && pc) {
                    // fresh BlockPos / Vec3: the C08 keeps the BlockPos until netty writes it
                    jobject bp = j.t->NewObject(j.env, j.ids->BlockPos, j.ids->BlockPos__init_, p.support.x, p.support.y, p.support.z);
                    if (exc(j)) bp = 0;
                    jobject hv = j.t->NewObject(j.env, j.ids->Vec3, j.ids->Vec3__init_, p.hit[0], p.hit[1], p.hit[2]);
                    if (exc(j)) hv = 0;
                    if (bp && hv) {
                        placed = j.t->CallBooleanMethod(j.env, pc, m_right_click, j.player, j.world, st, bp, g_facing[p.face], hv) != 0;
                        if (exc(j)) placed = false;
                        if (placed) {
                            j.t->CallVoidMethod(j.env, j.player, j.ids->EntityLivingBase_swingItem);
                            exc(j);
                        }
                    }
                    del(j, hv);
                    del(j, bp);
                }
                del(j, pc);
                del(j, st);
                const Face *f = face_by_id(p.face);
                if (placed && f) {
                    Cell c = {p.support.x + f->x, p.support.y + f->y, p.support.z + f->z};
                    s_progress_ms = now_ms();
                    if (!s_logged_place) {
                        s_logged_place = true;
                        (void)0;
                    }
                    if (s_state == ST_HEAD_HITTER && s_has_targets) {
                        for (int i = 0; i < s_ntargets; i++)
                            if (same(s_targets[i], c)) {
                                erase_target(i);
                                if (s_has_current && same(s_current, c)) s_has_current = false;
                                break;
                            }
                    }
                }
            }
        }
    }
    end(j);
}

// Stitch's MoveInputEvent jump (movementInput.jump = true after the game sampled the keys, so the jump belongs to
// this tick's movement whatever the keys say). The pillar's top block and the roof can only be clicked with the eyes
// above the pillar's second block (its top face is 0.38 above standing eye height), so without this jump Head Hitter
// builds the two lower blocks and gives up on the rest.
// This client has no seam between the key sample and the jump branch (slot 21 is moveFlying, after it), so the jump
// is keyBindJump.pressed for one tick, written here (slot 17, inside WorldClient.updateEntities after the keyboard
// events and the movement fix's WASD remap, right before EntityPlayerSP.onUpdate). updatePlayerMoveState samples it
// into movementInput.jump and vanilla's onLivingUpdate jumps: same as Velocity's Jump reset (slot 17 key press).
// 2026-11-03: this used to call EntityLivingBase.jump() directly here and set jumpTicks. That ran BEFORE
// EntityPlayerSP.onLivingUpdate's sprint check, so it used last tick's sprint state: with the movement fix the
// remapped input often has moveForward < 0.8 (the silent look faces the pillar beside / behind you), vanilla then
// stops sprinting this tick and sends STOP_SPRINTING before this tick's C03, but the motion already had the 0.2
// sprint-jump push along the silent yaw. Watchdog predicts a non-sprint jump and sets you back. (The "key press did
// not jump" note behind that path dates from the slot-20 plan reset, see track_world.) The key is released at the
// next late tick (release_jump), back to the physical key.
extern "C" void head_hitter_on_player_update(void *event) {
    Ctx *ctx = event ? ((Hook *)event)->ctx : nullptr;
    if (!s_jump_due) return;
    s_jump_due = false;
    J j;
    if (!begin(j, ctx, false)) return;
    if (screen_closed(j)) {
        bool ground = j.t->GetBooleanField(j.env, j.player, j.ids->Entity_onGround) != 0;
        if (exc(j)) ground = false;
        jobject kb = ground ? key_binding(j, 6) : 0;   // already in the air: nothing to jump
        if (kb) {
            j.t->SetBooleanField(j.env, kb, j.ids->KeyBinding_pressed, 1);
            if (!exc(j)) s_jump_pressed = true;
            del(j, kb);
        }
    }
    end(j);
}

// Stitch's rotation event (OpenJade RotationEvent + its PreUpdate key edge + the MoveInputEvent jump decision)
extern "C" void head_hitter_on_late_tick(void *event) {
    s_rotating = 0;
    s_tick++;
    Ctx *ctx = event ? ((Hook *)event)->ctx : nullptr;
    J j;
    if (!begin(j, ctx, true)) return;
    track_world(j);
    release_jump(j);
    s_pending = {};
    s_release_attack = false;
    s_jump_due = false;
    s_aimed = false;
    if (++s_gen == 0) ++s_gen;   // invalidate the block cache

    Pass p;
    p.j = &j;
    p.now = now_ms();
    p.refused = false;
    p.stack = 0;
    JIds *ids = j.ids;
    p.x = j.t->GetDoubleField(j.env, j.player, ids->Entity_posX);
    p.y = j.t->GetDoubleField(j.env, j.player, ids->Entity_posY);
    p.z = j.t->GetDoubleField(j.env, j.player, ids->Entity_posZ);
    p.eye_y = j.t->GetDoubleField(j.env, j.eye_obj, ids->Vec3_yCoord);
    p.on_ground = j.t->GetBooleanField(j.env, j.player, ids->Entity_onGround) != 0;
    HhRot cam = slinky_view_rotation(j.jvm, j.player);   // camera look; the true look while Free Look holds the camera
    p.yaw = cam.yaw;
    p.pitch = cam.pitch;
    if (exc(j) || !finite_d(p.x) || !finite_d(p.y) || !finite_d(p.z) || !finite_d(p.eye_y) || !finite_f(p.yaw) || !finite_f(p.pitch)) {
        end(j);
        return;
    }
    p.screen_closed = screen_closed(j);
    p.stack = held_block_stack(j);

    // walking speed: the move since the last tick
    s_vel_x = s_vel_z = 0.0;
    if (s_has_last_pos && s_tick > s_last_pos_tick && s_tick - s_last_pos_tick <= 3) {
        double dt = (double)(s_tick - s_last_pos_tick);
        s_vel_x = (p.x - s_last_x) / dt;
        s_vel_z = (p.z - s_last_z) / dt;
    }
    s_last_x = p.x;
    s_last_z = p.z;
    s_last_pos_tick = s_tick;
    s_has_last_pos = true;

    // 1. the rotation step
    if (p.screen_closed) {
        switch (s_state) {
        case ST_HEAD_HITTER: tick_head_hitter(p); break;
        case ST_EXTEND_APPROACH: tick_approach(p); break;
        case ST_EXTEND_GROUND: tick_ground(p); break;
        case ST_EXTEND_AIR: tick_air(p); break;
        default: break;
        }
    }

    // 2. the start (once after it was turned on, with no screen open); the bind let go ends Extend
    bool down = p.screen_closed && bind_held(ctx);
    if (s_prime_key) {
        s_key_was_down = down;
        s_prime_key = false;
    }
    bool released = !down && s_key_was_down;
    s_key_was_down = down;
    bool finished = false;
    if (s_start_pending && p.screen_closed && s_state == ST_IDLE) {
        s_start_pending = false;
        p.refused = false;
        if (build_targets(p)) {
            s_has_current = false;
            s_pending = {};
            s_progress_ms = p.now;
            s_state = ST_HEAD_HITTER;
            s_ran = true;
            (void)0;
        } else {
            finished = true;   // nowhere to build: off again
            (void)0;
        }
    }
    bool extending = s_state == ST_EXTEND_APPROACH || s_state == ST_EXTEND_GROUND || s_state == ST_EXTEND_AIR;
    if (released && extending) reset_to_idle_deferred();
    // built, stopped or let go: the action is over (the disable gives the slot back)
    if (!s_start_pending && s_state == ST_IDLE && (finished || s_ran)) {
        s_ran = false;
        if (ctx->module_manager) queue_module_toggle(ctx->module_manager, &head_hitter_module, 0);
    }
    // the attack key stays released while it works (written at the place tick)
    s_release_attack = s_state != ST_IDLE && s_state != ST_EXTEND_APPROACH && p.screen_closed;

    // 3. jump while on the ground: written at the next player update, before the player reads its keys
    if (p.on_ground && p.screen_closed && ((s_state == ST_HEAD_HITTER && jump_due(p)) || s_state == ST_EXTEND_GROUND)) s_jump_due = true;

    del(j, p.stack);
    end(j);
}
