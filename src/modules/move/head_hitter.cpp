// Head Hitter - Stitch's Head Hitter (stitch/.../modules/utility/headHitter.cpp, itself a port of OpenJade's
// jade/client/module/player/HeadHitter.java). Turning it on builds once: a roof block ahead of you (on a short
// pillar beside your path when nothing is there to rest it on), jumping you into it; then it turns itself off.
// With Extend and the bind still held it keeps adding roof blocks behind you while you jump on.
// category: utility (Stitch: Utility)   implementation: src/logic/move/head_hitter.cpp
#include "slinky/api.h"
#include "slinky/newmod.h"

extern "C" void head_hitter_on_toggle(void *event);
extern "C" void head_hitter_rotation_flag(void *event);
extern "C" void head_hitter_on_place_tick(void *event);
extern "C" void head_hitter_on_player_update(void *event);
extern "C" void head_hitter_on_late_tick(void *event);

// Stitch names / ranges / defaults (settings.h HH_*, settingsSchema.generated.h)
extern "C" BoolSetting head_hitter_extend = {{}, "Extend", 0, {}};
extern "C" NumSetting head_hitter_turn_speed = {{}, "Turn speed", "%.0f\xc2\xb0/tick", 1.0f, 0, 5.0f, 180.0f, 45.0f, 0};
extern "C" BoolSetting head_hitter_auto_jump = {{}, "Auto jump", 1, {}};
extern "C" NumSetting head_hitter_randomization = {{}, "Randomization", "%.0f%%", 1.0f, 0, 0.0f, 100.0f, 0.0f, 0};

static void head_hitter_gui(void *gui, void *window) {
    W_bool(window, gui, &head_hitter_extend);
    W_slider(window, gui, &head_hitter_turn_speed);
    W_bool(window, gui, &head_hitter_auto_jump);
    W_slider(window, gui, &head_hitter_randomization);
}

static void head_hitter_reg(void *module) {
    R_bool(module, "extend", &head_hitter_extend);
    R_num(module, "turn_speed", &head_hitter_turn_speed);
    R_bool(module, "auto_jump", &head_hitter_auto_jump);
    R_num(module, "randomization", &head_hitter_randomization);
}

extern "C" ModDesc head_hitter_module = {
    "Head Hitter",
    "Builds a roof to head hit.",
    CAT_UTILITY,
    0,
    {},
    {
        {}, {}, {}, {}, {},                          // 0..4
        {head_hitter_on_toggle, 0},                  // 5  EV_TOGGLE: arm the one build / give the hotbar slot back
        {}, {}, {}, {}, {}, {}, {},                  // 6..12
        {head_hitter_rotation_flag, -1000},          // 13 EV_ROTATION: keep the silent look (+ movement fix) on; runs last
        {},                                          // 14
        {},                                          // 15
        {head_hitter_on_place_tick, 0},              // 16 EV_PLACE_TICK: Stitch OnPreMotion (slot, attack key, place)
        {head_hitter_on_player_update, 0},           // 17 EV_PLAYER_UPDATE: Stitch's movementInput.jump (the jump itself)
        {head_hitter_on_late_tick, 0},               // 18 EV_LATE_TICK: Stitch's rotation event (plan + aim)
        {},                                          // 19
        {},                                          // 20 EV_WORLD_CHANGE is the block feed (every block set): not used;
                                                     //    a real world change is seen by the handlers (world object)
    },
    head_hitter_gui,
    head_hitter_reg,
    nullptr,
};
