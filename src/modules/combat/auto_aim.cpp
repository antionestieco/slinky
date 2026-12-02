// Auto Aim - OpenJade's Auto Aim (jade/client/module/combat/AutoAim.java + combat/autoaim/*), ported 1:1.
// Bow: predicts the target and the arrow, turns (silently) onto the solve and releases the drawn bow when it hits.
// Rod: aims and casts / reels the fishing rod (Manual: while held, Automatic: swaps to it from the sword).
// category: combat   implementation: src/logic/combat/auto_aim.cpp
#include "slinky/api.h"
#include "slinky/newmod.h"

extern "C" void auto_aim_on_tick(void *event);
extern "C" void auto_aim_on_packet_received(void *event);
extern "C" void auto_aim_on_toggle(void *event);
extern "C" void auto_aim_on_render_world(void *event);
extern "C" void auto_aim_rotation_flag(void *event);
extern "C" void auto_aim_on_player_update(void *event);
extern "C" void auto_aim_on_late_tick(void *event);

// Jade names / suffixes / ranges / steps / defaults
static const char *const auto_aim_rod_modes[2] = {"Manual", "Automatic"};
extern "C" BoolSetting auto_aim_bow = {{}, "Bow", 1, {}};                  // "Weapons" (Jade alias "Bows")
extern "C" BoolSetting auto_aim_rod = {{}, "Rod", 1, {}};                  //            (Jade alias "Fishing Rods")
extern "C" NumSetting auto_aim_fov = {{}, "FOV", "%.0f\xc2\xb0", 1.0f, 0, 1.0f, 360.0f, 8.0f, 0};
extern "C" NumSetting auto_aim_range = {{}, "Range", "%.0f blocks", 1.0f, 0, 8.0f, 160.0f, 80.0f, 0};
extern "C" BoolSetting auto_aim_players = {{}, "Players", 1, {}};          // "Targets"
extern "C" BoolSetting auto_aim_teammates = {{}, "Teammates", 0, {}};
extern "C" BoolSetting auto_aim_invisible = {{}, "Invisible", 0, {}};
extern "C" NumSetting auto_aim_bow_flight = {{}, "Bow Flight", "%.1f seconds", 0.1f, 0, 0.2f, 3.5f, 1.5f, 0};
extern "C" NumSetting auto_aim_minimum_confidence = {{}, "Minimum Confidence", "%.0f%%", 5.0f, 0, 20.0f, 95.0f, 40.0f, 0};
extern "C" EnumSetting auto_aim_rod_mode = {{}, "Rod Mode", 2, auto_aim_rod_modes, 0, 0, 0, {}};
extern "C" NumSetting auto_aim_minimum_rod_range = {{}, "Minimum Rod Range", "%.1f blocks", 0.1f, 0, 1.0f, 10.0f, 2.8f, 0};
extern "C" NumSetting auto_aim_maximum_rod_range = {{}, "Maximum Rod Range", "%.1f blocks", 0.1f, 0, 1.0f, 12.0f, 4.5f, 0};
extern "C" NumSetting auto_aim_cooldown = {{}, "Cooldown", "%.2f seconds", 0.05f, 0, 0.05f, 1.5f, 0.5f, 0};
extern "C" BoolSetting auto_aim_not_holding_left = {{}, "Not whilst holding left", 1, {}};   // "Automatic Conditions"
extern "C" BoolSetting auto_aim_not_holding_right = {{}, "Not whilst holding right", 1, {}};
extern "C" BoolSetting auto_aim_holding_weapon = {{}, "Holding weapon", 1, {}};
extern "C" BoolSetting auto_aim_opponent_looking = {{}, "Opponent looking", 1, {}};
extern "C" BoolSetting auto_aim_visualise = {{}, "Visualise", 0, {}};

static void auto_aim_gui(void *gui, void *window) {
    W_label(gui, window, "Weapons");
    W_bool(window, gui, &auto_aim_bow);
    W_bool(window, gui, &auto_aim_rod);
    W_slider(window, gui, &auto_aim_fov);
    W_slider(window, gui, &auto_aim_range);
    W_label(gui, window, "Targets");
    W_bool(window, gui, &auto_aim_players);
    W_bool(window, gui, &auto_aim_teammates);
    W_bool(window, gui, &auto_aim_invisible);
    W_slider(window, gui, &auto_aim_bow_flight);
    W_slider(window, gui, &auto_aim_minimum_confidence);
    W_enumw(window, gui, &auto_aim_rod_mode);
    // Jade guiUpdate: rod ranges and the automatic conditions only with Rod on and Rod Mode Automatic
    bool automatic = auto_aim_rod.value && auto_aim_rod_mode.value == 1;
    if (automatic) {
        W_slider(window, gui, &auto_aim_minimum_rod_range);
        W_slider(window, gui, &auto_aim_maximum_rod_range);
    }
    W_slider(window, gui, &auto_aim_cooldown);
    if (automatic) {
        W_label(gui, window, "Automatic Conditions");
        W_bool(window, gui, &auto_aim_not_holding_left);
        W_bool(window, gui, &auto_aim_not_holding_right);
        W_bool(window, gui, &auto_aim_holding_weapon);
        W_bool(window, gui, &auto_aim_opponent_looking);
    }
    W_bool(window, gui, &auto_aim_visualise);
}

static void auto_aim_reg(void *module) {
    R_bool(module, "bow", &auto_aim_bow);
    R_bool(module, "rod", &auto_aim_rod);
    R_num(module, "fov", &auto_aim_fov);
    R_num(module, "range", &auto_aim_range);
    R_bool(module, "players", &auto_aim_players);
    R_bool(module, "teammates", &auto_aim_teammates);
    R_bool(module, "invisible", &auto_aim_invisible);
    R_num(module, "bow_flight", &auto_aim_bow_flight);
    R_num(module, "minimum_confidence", &auto_aim_minimum_confidence);
    R_enum(module, "rod_mode", &auto_aim_rod_mode);
    R_num(module, "minimum_rod_range", &auto_aim_minimum_rod_range);
    R_num(module, "maximum_rod_range", &auto_aim_maximum_rod_range);
    R_num(module, "cooldown", &auto_aim_cooldown);
    R_bool(module, "not_whilst_holding_left", &auto_aim_not_holding_left);
    R_bool(module, "not_whilst_holding_right", &auto_aim_not_holding_right);
    R_bool(module, "holding_weapon", &auto_aim_holding_weapon);
    R_bool(module, "opponent_looking", &auto_aim_opponent_looking);
    R_bool(module, "visualise", &auto_aim_visualise);
}

extern "C" ModDesc auto_aim_module = {
    "Auto Aim",
    "Aims your bow and rod.",
    CAT_COMBAT,
    0,
    {},
    {
        {auto_aim_on_tick, 0},                       // 0  EV_TICK: runTick, right after getMouseOver: Jade TickStart + RotationEvent
        {},                                          // 1
        {auto_aim_on_packet_received, 1000},         // 2  EV_PACKET_RECEIVED (netty thread): EntityPositionTracker
        {}, {},                                      // 3..4
        {auto_aim_on_toggle, 0},                     // 5  EV_TOGGLE: onEnable / onDisable reset
        {auto_aim_on_render_world, 0},               // 6  EV_RENDER_WORLD: Visualise
        {}, {}, {}, {}, {}, {},                      // 7..12
        {auto_aim_rotation_flag, 0},                 // 13 EV_ROTATION: keep the silent look (+ movement fix) on
        {}, {},                                      // 14..15
        {},                                          // 16
        {auto_aim_on_player_update, 0},              // 17 EV_PLAYER_UPDATE: Jade PreUpdate (release / cast / reel)
        {auto_aim_on_late_tick, 0},                  // 18 EV_LATE_TICK: the look this tick's C03 carried (lastSentRotation)
    },
    auto_aim_gui,
    auto_aim_reg,
    nullptr,
};
