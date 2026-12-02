// Free Look - descriptor +0x98 / +0x118: swap the camera perspective while
// the key is held and restore the previous one on release.
//
// How it works: on key down the look the player has (the camera look; with another module's silent look out,
// get_silent_rotation) is saved and the engine's silent rotation is kept on every tick (slot 13, rot = the saved
// look). With the silent rotation on, the mouse turns silent_rotation_current (the camera) and the player's
// rotationYaw/Pitch stay the server look: frozen at the saved look unless a module turns it. On release the camera
// goes back to the saved look (set_render_rotation).
//
// True look while freelooking (2026-11-04, owner: Pre Place / On doubleshift Aim aimed where the free camera
// looked): modules that follow "the camera" (is_silent_rotation_active ? get_silent_rotation : rotationYaw) read
// the free camera. free_look_view_rotation() / slinky_view_rotation() answer the saved look instead, so they act
// exactly as with Free Look off (same idea as Stitch's Free Look: the camera reads free angles, every rotation
// feature keeps the player's real look).
// The other direction: with Free Look off, a module's silent look ends by the engine putting the camera look back
// on the player at the tick's end (slot 13 flag off -> apply_player_rotation(false)). Free Look keeps the silent
// rotation on, so that release never came and the server look stayed where the module left it (e.g. Pre Place's
// pitch) for the rest of the freelook. Slot 13 now puts the saved look back on the player on that release tick.
#include "slinky/engine.h"
#include "slinky/jids.h"

extern "C" char free_look_module_descriptor[];                 // owner tag
extern "C" unsigned free_look_target_perspective_value;               // "target_perspective" current value
extern "C" unsigned char free_look_active;          // free-look active
extern "C" void *free_look_saved_camera;                  // saved camera
extern "C" int free_look_saved_perspective;                    // saved perspective

struct LookState { char padding_00[8]; Ctx *ctx; void *tag; unsigned char held; };  // held @ +0x18
struct FlRot { float yaw, pitch; };

FN(bool, is_silent_rotation_active, ());
FN(void *, get_silent_rotation, ());
FN(void *, get_entity_rotation, (void *jvm, void *entity));
FN(void *, get_game_settings, (void *jvm, void *object));
FN(int, java_get_game_settings_third_person_view, (void *jvm, void *game_settings));
FN(void, java_set_game_settings_third_person_view, (void *jvm, void *game_settings, int perspective));
FN(void, set_render_rotation, (void *camera));
FN(float, wrap_angle, (float a));
FN(void, set_entity_rotation, (Jvm *jvm, jobject object, FlRot rotation));
FN(void, set_entity_prev_rotation, (Jvm *jvm, jobject object, FlRot rotation));
FN(void, java_entity_player_sp_render_arm_pitch, (Jvm *jvm, void *entity_player_sp, FlRot value));
FN(void, java_entity_player_sp_prev_render_arm_pitch, (Jvm *jvm, void *entity_player_sp, FlRot value));
FN(void *, get_minecraft, (Jvm *jvm));
FN(void *, get_local_player, (Jvm *jvm, void *minecraft));
struct FlVmFns { void *fn[8]; };
extern "C" FlVmFns **init_javavm;                       // JavaVM*
extern "C" JIds *java_natives_world_cached_jni_ids;

static unsigned char s_module_held;   // a module kept the silent look on at the last slot 13 (before ours)

static inline FlRot as_rot(void *packed) { return __builtin_bit_cast(FlRot, packed); }

// True while Free Look holds the camera: *out = the player's true look (the look saved on key down).
extern "C" bool free_look_view_rotation(FlRot *out) {
    if (free_look_active != 1 || free_look_module_descriptor[0x14] != 1) return false;   // +0x14 ModDesc::enabled
    if (out) *out = as_rot(free_look_saved_camera);
    return true;
}

// The look rotation modules treat as "the camera" (Jade's mc.thePlayer.rotationYaw/Pitch): the true look while
// freelooking, else the camera look (silent rotation on) or the player's rotation.
extern "C" FlRot slinky_view_rotation(void *jvm, void *player) {
    FlRot r;
    if (free_look_view_rotation(&r)) return r;
    return as_rot(is_silent_rotation_active() ? get_silent_rotation() : get_entity_rotation(jvm, player));
}

extern "C" void free_look_on_module_toggle(LookState *s) {
    if (s->tag != (void *)free_look_module_descriptor)
        return;
    Ctx *ctx = s->ctx;
    if (ctx->world == 0) {
        if (s->held == 0) free_look_active = 0;   // released without a world: no stale "active" for the next session
        return;
    }
    if (s->held == 1) {
        free_look_active = 1;
        void *cam;
        bool silent = is_silent_rotation_active();
        if (silent)
            cam = get_silent_rotation();
        else
            cam = get_entity_rotation(ctx->jvm, ctx->player);
        free_look_saved_camera = cam;
        s_module_held = silent ? 1 : 0;   // a module's silent look already out: its release puts the saved look back
    }
    void *game_settings = get_game_settings(ctx->jvm, ctx->minecraft);
    void *jvm = ctx->jvm;
    if (s->held != 0) {
        free_look_saved_perspective = java_get_game_settings_third_person_view(jvm, game_settings);
        void *a2 = ctx->jvm;
        unsigned persp = free_look_target_perspective_value;
        java_set_game_settings_third_person_view(a2, game_settings, persp);
        return;
    }
    s_module_held = 0;
    java_set_game_settings_third_person_view(jvm, game_settings, free_look_saved_perspective);
    if (free_look_active == 1) {
        set_render_rotation(free_look_saved_camera);
        free_look_active = 0;
    }
}

// A module's silent look ended this tick: put the true look back on the player, as the engine's release
// (apply_player_rotation(false)) does with Free Look off. The camera (silent_rotation_current) is not touched.
static void restore_true_look() {
    FlRot saved;
    if (!free_look_view_rotation(&saved) || !init_javavm || !*init_javavm || !java_natives_world_cached_jni_ids) return;
    void *env = nullptr;
    if (((int (*)(void *, void **, int))(*init_javavm)->fn[6])(init_javavm, &env, 0x10008) || !env) return;   // GetEnv
    Jvm jvm = {java_natives_world_cached_jni_ids, (JNIEnv *)env};
    void *mc = get_minecraft(&jvm);
    void *player = mc ? get_local_player(&jvm, mc) : nullptr;
    if (player) {
        FlRot cur = as_rot(get_entity_rotation(&jvm, player));
        FlRot r = {wrap_angle(saved.yaw - cur.yaw) + cur.yaw, saved.pitch};
        if (r.yaw != cur.yaw || r.pitch != cur.pitch) {
            set_entity_rotation(&jvm, (jobject)player, r);
            set_entity_prev_rotation(&jvm, (jobject)player, r);
            java_entity_player_sp_prev_render_arm_pitch(&jvm, player, r);
            java_entity_player_sp_render_arm_pitch(&jvm, player, r);
        }
    }
    JNIEnv *e = (JNIEnv *)env;
    if (slinky_jni(e)->ExceptionCheck(e)) slinky_jni(e)->ExceptionClear(e);
}

// slot 13, runs after every other rotation handler (priority -2000): s[8] = silent look on, +0xc = render target
extern "C" void free_look_on_rotation_update(char *s) {
    bool held = s[8] == 1;
    if (!held && s_module_held) restore_true_look();
    s_module_held = held ? 1 : 0;
    s[8] = 1;
    *(void **)(s + 0xc) = free_look_saved_camera;
}
