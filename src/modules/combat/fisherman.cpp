// Fisherman - based on knockback_displace.cpp (src/modules/combat/knockback_displace.cpp, OpenB4's Displace).
// The same hit-time turn as Knockback Displace (cancelled click, turned movement packet, attack on the next tick
// before the packet that turns the look back), but the turn is always 180 degrees from the line to the target, so
// the hit's extra knockback (sprint, Knockback enchantment), which a 1.8 server applies along the attacker's yaw,
// pulls the target toward you instead of pushing them away or sideways.
// category: combat   implementation: src/logic/combat/fisherman.cpp
// Dropped from Knockback Displace: Mode (Left / Right / Random / Void), Angle mode and Angle (the turn is fixed).
#include "slinky/api.h"
#include "slinky/newmod.h"

extern "C" void fisherman_on_toggle(void *event);
extern "C" void fisherman_on_render_world(void *event);
extern "C" void fisherman_on_rotation_update(void *event);
extern "C" void fisherman_on_attack(void *event);
extern "C" void fisherman_on_late_tick(void *event);
extern "C" void fisherman_on_world_change(void *event);

// Knockback Displace's remaining settings: names, ranges, steps, defaults
extern "C" NumSetting fisherman_cooldown = {{}, "Cooldown", "%.0f ms", 10.0f, 0.0f, 0.0f, 1000.0f, 500.0f, 0};
extern "C" BoolSetting fisherman_only_knockback_items = {{}, "Only knockback items", 1, {}};
extern "C" BoolSetting fisherman_override_attacks = {{}, "Override attacks", 1, {}};
extern "C" BoolSetting fisherman_players_only = {{}, "Players only", 0, {}};
extern "C" BoolSetting fisherman_render_arrow = {{}, "Render arrow", 1, {}};
extern "C" BoolSetting fisherman_manual = {{}, "Manual", 1, {}};
extern "C" BoolSetting fisherman_auto_clicker = {{}, "AutoClicker", 1, {}};

static void fisherman_gui(void *gui, void *window) {
    W_slider(window, gui, &fisherman_cooldown);
    W_bool(window, gui, &fisherman_only_knockback_items);
    W_bool(window, gui, &fisherman_override_attacks);
    W_bool(window, gui, &fisherman_players_only);
    W_bool(window, gui, &fisherman_render_arrow);
    W_label(gui, window, "Activate with");
    W_bool(window, gui, &fisherman_manual);
    W_bool(window, gui, &fisherman_auto_clicker);
}

static void fisherman_register(void *module) {
    R_num(module, "cooldown_ms", &fisherman_cooldown);
    R_bool(module, "only_knockback_items", &fisherman_only_knockback_items);
    R_bool(module, "override_attacks", &fisherman_override_attacks);
    R_bool(module, "players_only", &fisherman_players_only);
    R_bool(module, "render_arrow", &fisherman_render_arrow);
    R_bool(module, "manual", &fisherman_manual);
    R_bool(module, "auto_clicker", &fisherman_auto_clicker);
}

extern "C" ModDesc fisherman_module = {
    "Fisherman",
    "Hits knock enemies toward you.",
    CAT_COMBAT,
    0,
    {},
    {
        {}, {}, {}, {}, {},                     // 0..4
        {fisherman_on_toggle, 0},               // 5  EV_TOGGLE: onDisable
        {fisherman_on_render_world, 0},         // 6  EV_RENDER_WORLD: Render arrow
        {}, {}, {}, {}, {}, {},                 // 7..12
        {fisherman_on_rotation_update, -1000},  // 13 EV_ROTATION (end of tick, last): the turn is released
        {fisherman_on_attack, 1000},            // 14 EV_ATTACK: the click (button 0 down) + the turn
        {}, {}, {},                             // 15..17
        {fisherman_on_late_tick, 0},            // 18 EV_LATE_TICK: the attack press after the turned packet
        {},                                     // 19
        {fisherman_on_world_change, 0},         // 20 EV_WORLD_CHANGE: onDisable
    },
    fisherman_gui,
    fisherman_register,
    nullptr,
};
