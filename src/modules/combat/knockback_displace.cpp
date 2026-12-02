// Knockback Displace - OpenB4's Displace (xyz/daikirai/module/combat/DisplaceModule.java), ported 1:1.
// "Redirects target knockback.": a click on a target is cancelled, the next movement packet carries the camera yaw
// turned by Angle (+-5), and the attack goes out on the next tick, before the packet that turns the look back, so
// the hit's extra knockback (sprint, Knockback enchantment), which a 1.8 server applies along the attacker's yaw,
// goes sideways.
// category: combat   implementation: src/logic/combat/knockback_displace.cpp
// The module keeps its name (the config section and keybind stay); its settings are OpenB4's, under new keys.
// Not ported (Slinky has no counterpart): the "KillAura" activation (no Kill Aura), Aim Assist's silent target as the
// click target, and "Hide rotations" (OpenB4 PacketQueue blink, off by default).
#include "slinky/api.h"
#include "slinky/newmod.h"

extern "C" void knockback_displace_on_toggle(void *event);
extern "C" void knockback_displace_on_render_world(void *event);
extern "C" void knockback_displace_on_rotation_update(void *event);
extern "C" void knockback_displace_on_attack(void *event);
extern "C" void knockback_displace_on_late_tick(void *event);
extern "C" void knockback_displace_on_world_change(void *event);
extern "C" void knockback_displace_status(void *self);

// ---- OpenB4's settings (assets/clickgui/modules.json): names, ranges, steps, defaults ----
static const char *const b4d_modes[] = {"Left", "Right", "Random", "Void"};
extern "C" EnumSetting b4d_mode = {{}, "Mode", 4, b4d_modes, 0, 0, 0, {}};
// Slinky: "Auto" works the turn out per hit from your sprint + the held item's Knockback level (and in Void aims the
// whole push at the drop); "Manual" uses the Angle slider as OpenB4 did
static const char *const b4d_angle_modes[] = {"Auto", "Manual"};
extern "C" EnumSetting b4d_angle_mode = {{}, "Angle mode", 2, b4d_angle_modes, 0, 0, 0, {}};
extern "C" NumSetting b4d_angle = {{}, "Angle", "%.0f\xc2\xb0", 5.0f, 0.0f, 10.0f, 180.0f, 100.0f, 0};
extern "C" NumSetting b4d_cooldown = {{}, "Cooldown", "%.0f ms", 10.0f, 0.0f, 0.0f, 1000.0f, 500.0f, 0};   // Slinky: ms (OpenB4: 0.2..8 s)
extern "C" BoolSetting b4d_only_knockback_items = {{}, "Only knockback items", 1, {}};
extern "C" BoolSetting b4d_override_attacks = {{}, "Override attacks", 1, {}};
extern "C" BoolSetting b4d_players_only = {{}, "Players only", 0, {}};
// Slinky: the Pointers dart on the ground at the target, pointing where the redirected hit sends them (red in Void);
// replaces OpenB4's floating arrow under the same name and key
extern "C" BoolSetting b4d_render_arrow = {{}, "Render arrow", 1, {}};
extern "C" BoolSetting b4d_manual = {{}, "Manual", 1, {}};
extern "C" BoolSetting b4d_auto_clicker = {{}, "AutoClicker", 1, {}};

static void knockback_displace_gui(void *gui, void *window) {
    W_enumw(window, gui, &b4d_mode);
    W_enumw(window, gui, &b4d_angle_mode);
    if (b4d_angle_mode.value == 1) W_slider(window, gui, &b4d_angle);
    W_slider(window, gui, &b4d_cooldown);
    W_bool(window, gui, &b4d_only_knockback_items);
    W_bool(window, gui, &b4d_override_attacks);
    W_bool(window, gui, &b4d_players_only);
    W_bool(window, gui, &b4d_render_arrow);
    W_label(gui, window, "Activate with");
    W_bool(window, gui, &b4d_manual);
    W_bool(window, gui, &b4d_auto_clicker);
}

static void knockback_displace_register(void *module) {
    R_enum(module, "b4_mode", &b4d_mode);
    R_enum(module, "b4_angle_mode", &b4d_angle_mode);
    R_num(module, "b4_angle", &b4d_angle);
    R_num(module, "b4_cooldown_ms", &b4d_cooldown);   // new key: the old one held seconds
    R_bool(module, "b4_only_knockback_items", &b4d_only_knockback_items);
    R_bool(module, "b4_override_attacks", &b4d_override_attacks);
    R_bool(module, "b4_players_only", &b4d_players_only);
    R_bool(module, "b4_render_arrow", &b4d_render_arrow);
    R_bool(module, "b4_manual", &b4d_manual);
    R_bool(module, "b4_auto_clicker", &b4d_auto_clicker);
}

extern "C" ModDesc knockback_displace_module_descriptor = {
    "Knockback Displace",
    "Redirects target knockback.",
    CAT_COMBAT,
    0,
    {},
    {
        {}, {}, {}, {}, {},                             // 0..4
        {knockback_displace_on_toggle, 0},              // 5  EV_TOGGLE: onDisable
        {knockback_displace_on_render_world, 0},        // 6  EV_RENDER_WORLD: Render arrow
        {}, {}, {}, {}, {}, {},                         // 7..12
        {knockback_displace_on_rotation_update, -1000}, // 13 EV_ROTATION (end of tick, last): getRotations returns null
        {knockback_displace_on_attack, 1000},           // 14 EV_ATTACK: onMouse (button 0 down) + the turn
        {}, {}, {},                                     // 15..17
        {knockback_displace_on_late_tick, 0},           // 18 EV_LATE_TICK: KeyUtils.click after the turned packet
        {},                                             // 19
        {knockback_displace_on_world_change, 0},        // 20 EV_WORLD_CHANGE: onJoin -> onDisable
    },
    knockback_displace_gui,
    knockback_displace_register,
    knockback_displace_status,
};
