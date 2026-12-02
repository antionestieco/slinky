// Lag Detected - port of OpenJade's Lag Detect (jade/client/module/other/LagDetect.java, alias "Latency Alerts").
// Shows a pill when no packet has arrived from the server for "High latency" seconds, with how long it has lasted.
// category: visual   implementation: src/logic/visual/lag_detected.cpp
#include "slinky/api.h"
#include "slinky/newmod.h"

extern "C" void lag_detected_on_packet_received(void *event);
extern "C" void lag_detected_on_toggle(void *event);
extern "C" void lag_detected_on_late_tick(void *event);
extern "C" void lag_detected_on_hud_tick(void *event);
extern "C" void lag_detected_on_hud_render(void *event);

// Jade: SliderSetting("High latency", " second", 0.5, 0.1, 5.0, 0.1), BooleanSetting("Ignore limbo", true),
// SliderSetting("Font scale", 1.0, 0.5, 2.0, 0.1); position fractions default 0.5 / 0.08 (HUD editor in Jade).
extern "C" NumSetting lag_detected_high_latency = {{}, "High latency", "%.1f s", 0.1f, 0, 0.1f, 5.0f, 0.5f, 0};
extern "C" BoolSetting lag_detected_ignore_limbo = {{}, "Ignore limbo", 1, {}};
extern "C" NumSetting lag_detected_scale = {{}, "Scale", "%.1fx", 0.1f, 0, 0.5f, 2.0f, 1.0f, 0};
extern "C" NumSetting lag_detected_pos_x = {{}, "Position X", "%.0f%%", 1.0f, 0, 0.0f, 100.0f, 50.0f, 0};
extern "C" NumSetting lag_detected_pos_y = {{}, "Position Y", "%.0f%%", 1.0f, 0, 0.0f, 100.0f, 0.0f, 0};

static void lag_detected_gui(void *gui, void *window) {
    W_slider(window, gui, &lag_detected_high_latency);
    W_bool(window, gui, &lag_detected_ignore_limbo);
    W_slider(window, gui, &lag_detected_scale);
    W_slider(window, gui, &lag_detected_pos_x);
    W_slider(window, gui, &lag_detected_pos_y);
}

static void lag_detected_reg(void *module) {
    R_num(module, "high_latency", &lag_detected_high_latency);
    R_bool(module, "ignore_limbo", &lag_detected_ignore_limbo);
    R_num(module, "scale", &lag_detected_scale);
    R_num(module, "pos_x", &lag_detected_pos_x);
    R_num(module, "pos_y", &lag_detected_pos_y);
}

extern "C" ModDesc lag_detected_module = {
    "Lag Detected",
    "Warns when the server stops sending packets.",
    CAT_VISUAL,
    0,
    {},
    {
        {}, {},                                       // 0..1
        {lag_detected_on_packet_received, -100002},   // 2  EV_PACKET_RECEIVED (netty): Jade PacketReceiveEvent
        {}, {},                                       // 3..4
        {lag_detected_on_toggle, 0},                  // 5  EV_TOGGLE: onEnable / onDisable
        {}, {}, {},                                   // 6..8
        {lag_detected_on_hud_tick, 0},                // 9  EV_HUD_TICK: Jade onRenderTick (state + redraw request)
        {lag_detected_on_hud_render, 0},              // 10 EV_HUD_RENDER: the pill
        {}, {}, {}, {}, {}, {}, {},                   // 11..17
        {lag_detected_on_late_tick, 0},               // 18 EV_LATE_TICK: Jade onUpdate (+ world / limbo reads)
    },
    lag_detected_gui,
    lag_detected_reg,
    nullptr,
};
