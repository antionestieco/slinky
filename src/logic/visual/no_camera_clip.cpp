// No Camera Clip (Stitch). Stitch rewrites the third-person glTranslatef(0,0,-d) inside orientCamera with
// -distance, which also ignores vanilla's block probe that pulls the camera in. Here the same result is made around
// the orientCamera hook, without a GL hook:
//   1. vanilla orientCamera has run: modelview M = T(0,0,-d) * B   (d = the distance vanilla used, shortened by blocks)
//   2. orientCamera is run once more in first person (perspective 0) = T(0,0,-0.1) * B, so d = M1.z - M.z + 0.1
//   3. the modelview becomes T(0,0,-(wanted - d)) * M, i.e. the camera sits exactly `wanted` blocks back.
// Only the back view (perspective 1) is handled; the front view and first person stay vanilla.
#include "slinky/engine.h"
#include "slinky/jids.h"
#include "slinky/gl_slots.h"
#include "slinky/newmod.h"

extern "C" ModDesc no_camera_clip_module;
extern "C" NumSetting no_camera_clip_distance;

FN(void, call_orient_camera, (Jvm *jvm, void *object, float t));
FN(void *, get_minecraft, (Jvm *jvm));
FN(void *, get_game_settings, (void *jvm, void *object));
FN(int, java_get_game_settings_third_person_view, (void *jvm, void *game_settings));
FN(void, java_set_game_settings_third_person_view, (void *jvm, void *game_settings, int perspective));

static const unsigned MODELVIEW_MATRIX = 0x0ba6;

static void read_modelview(float *m) { ((void (*)(unsigned, float *))pGlGetFloatv)(MODELVIEW_MATRIX, m); }

// Before orientCamera: true when the camera needs the correction (module on, back view, modelview still identity).
extern "C" bool no_camera_clip_begin(Jvm *jvm) {
    if (no_camera_clip_module.enabled != 1) return false;
    if (!pGlGetFloatv || !pGlLoadIdentity || !pGlTranslatef || !pGlMultMatrixf) return false;
    void *mc = get_minecraft(jvm);
    void *settings = mc ? get_game_settings(jvm, mc) : nullptr;
    if (!settings || java_get_game_settings_third_person_view(jvm, settings) != 1) return false;
    float m[16];
    read_modelview(m);
    for (int i = 0; i < 16; i++) {
        float want = (i % 5 == 0) ? 1.0f : 0.0f;
        float d = m[i] - want;
        if (d > 1e-4f || d < -1e-4f) return false;
    }
    return true;
}

// After orientCamera (same silent-rotation state as the first call).
extern "C" void no_camera_clip_end(Jvm *jvm, void *renderer, float t) {
    void *mc = get_minecraft(jvm);
    void *settings = mc ? get_game_settings(jvm, mc) : nullptr;
    if (!settings) return;
    float m[16], m1[16];
    read_modelview(m);
    ((void (*)())pGlLoadIdentity)();
    java_set_game_settings_third_person_view(jvm, settings, 0);
    call_orient_camera(jvm, renderer, t);
    java_set_game_settings_third_person_view(jvm, settings, 1);
    read_modelview(m1);
    float used = m1[14] - m[14] + 0.1f;
    float wanted = no_camera_clip_distance.value;
    if (wanted < 2.0f) wanted = 2.0f;
    if (wanted > 12.0f) wanted = 12.0f;
    ((void (*)())pGlLoadIdentity)();
    if (used > 0.2f && used < 16.0f) ((void (*)(float, float, float))pGlTranslatef)(0.0f, 0.0f, -(wanted - used));
    ((void (*)(const float *))pGlMultMatrixf)(m);
}
