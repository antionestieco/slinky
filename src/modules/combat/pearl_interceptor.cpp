// Pearl Interceptor - port of Stitch's Anti Pearl (fusion-plus stitch/src/base/moduleManager/modules/utility/antiPearl.cpp,
// antiPearlPolicy.h, pearlSighting.h, lookStepPolicy.h): meets an enemy ender pearl in mid-air with a fireball from a
// hotbar fire charge, so the thrower comes down short of where they aimed (into the void when it is over it).
// Settings are Stitch's (settings.h APRL_*), same defaults and ranges.
// category: combat   implementation: src/logic/combat/pearl_interceptor.cpp
#include "slinky/api.h"
#include "slinky/newmod.h"

extern "C" void pearl_interceptor_on_tick(void *event);
extern "C" void pearl_interceptor_on_toggle(void *event);
extern "C" void pearl_interceptor_on_render_world(void *event);
extern "C" void pearl_interceptor_rotation_flag(void *event);
extern "C" void pearl_interceptor_on_right_click(void *event);
extern "C" void pearl_interceptor_on_packet_send(void *event);
extern "C" void pearl_interceptor_on_shutdown(void *event);

// Stitch: APRL_Range 30 (8..60), APRL_Silent on, APRL_OnlyIncoming off, APRL_Shots 2 (1..3), APRL_Render off
extern "C" NumSetting pi_range = {{}, "Range", "%.0f blocks", 1.0f, 0, 8.0f, 60.0f, 30.0f, 0};
extern "C" BoolSetting pi_silent = {{}, "Silent rotation", 1, {}};
extern "C" BoolSetting pi_only_incoming = {{}, "Only pearls coming toward you", 0, {}};
extern "C" NumSetting pi_shots = {{}, "Shots", "%.0f", 1.0f, 0, 1.0f, 3.0f, 2.0f, 0};
extern "C" BoolSetting pi_render = {{}, "Show prediction", 0, {}};

static void pearl_interceptor_gui(void *gui, void *window) {
    W_slider(window, gui, &pi_range);      // how far from you the meeting point may be; shorter is more accurate
    W_bool(window, gui, &pi_silent);       // on: only the shot is aimed, the camera stays; off: visibly turns
    W_label(gui, window, "Conditions");
    W_bool(window, gui, &pi_only_incoming);   // off also shoots pearls flying past you
    W_label(gui, window, "Advanced");
    W_slider(window, gui, &pi_shots);      // most fire charges used on one pearl
    W_bool(window, gui, &pi_render);       // the pearl's path and the fireball's planned line
}

static void pearl_interceptor_reg(void *module) {
    R_num(module, "aprl_range", &pi_range);
    R_bool(module, "aprl_silent", &pi_silent);
    R_bool(module, "aprl_only_incoming", &pi_only_incoming);
    R_num(module, "aprl_shots", &pi_shots);
    R_bool(module, "aprl_render", &pi_render);
}

extern "C" ModDesc pearl_interceptor_module = {
    "Pearl Interceptor",
    "Meets enemy ender pearls in mid-air with a fireball.",
    CAT_COMBAT,
    0,
    {},
    {
        {pearl_interceptor_on_tick, 0},              // 0  EV_TICK (tick head): Stitch Update + the tick-head use
        {},                                          // 1
        {},                                          // 2
        {}, {},                                      // 3..4
        {pearl_interceptor_on_toggle, 0},            // 5  EV_TOGGLE: OnEnable / OnDisable
        {pearl_interceptor_on_render_world, 0},      // 6  EV_RENDER_WORLD: RenderOverlay
        {}, {},                                      // 7..8
        {}, {},                                      // 9..10
        {}, {},                                      // 11..12
        {pearl_interceptor_rotation_flag, 0},        // 13 EV_ROTATION: keep the silent look on
        {pearl_interceptor_on_right_click, 0},       // 14 rightClickMouse: the use key is released while engaged
        {}, {},                                      // 15..16
        {}, {},                                      // 17..18
        {}, {},                                      // 19..20
        {},                                          // 21
        {},                                          // 22
        {pearl_interceptor_on_packet_send, 0},       // 23 outbound packet: the sent look (SentRotationLedger)
        {}, {},                                      // 24..25
        {pearl_interceptor_on_shutdown, 0},          // 26 EV_SHUTDOWN
    },
    pearl_interceptor_gui,
    pearl_interceptor_reg,
    nullptr,
};
