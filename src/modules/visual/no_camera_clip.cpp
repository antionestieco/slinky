// No Camera Clip - port of Stitch's No Camera Clip (stitch/src/base/moduleManager/modules/visual/noCameraClip.cpp).
// In third person the camera no longer slides in front of blocks, and its distance is adjustable.
// category: visual   implementation: src/logic/visual/no_camera_clip.cpp
#include "slinky/api.h"
#include "slinky/newmod.h"

// Stitch NCC_Distance: slider 2..12 blocks, 4 is Minecraft's own distance.
extern "C" NumSetting no_camera_clip_distance = {{}, "Camera distance", "%.1f blocks", 0.5f, 0, 2.0f, 12.0f, 4.0f, 0};

static void no_camera_clip_gui(void *gui, void *window) {
    W_slider(window, gui, &no_camera_clip_distance);
}

static void no_camera_clip_reg(void *module) {
    R_num(module, "distance", &no_camera_clip_distance);
}

extern "C" ModDesc no_camera_clip_module = {
    "No Camera Clip",
    "Stops the third-person camera clipping into blocks.",
    CAT_VISUAL,
    0,
    {},
    {},   // no event handlers: the camera hook (hook_orient_camera) calls src/logic/visual/no_camera_clip.cpp
    no_camera_clip_gui,
    no_camera_clip_reg,
    nullptr,
};
