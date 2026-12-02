// Clutch Assist - OpenJade's Clutch Assist (jade/client/module/player/ClutchAssist.java), ported 1:1.
// While falling, aims at the best face to clutch on (or a wall to put a ladder on) and places the block.
// category: block   implementation: src/logic/block/clutch_assist.cpp
#include "slinky/api.h"
#include "slinky/newmod.h"

extern "C" void clutch_assist_on_toggle(void *event);
extern "C" void clutch_assist_rotation_flag(void *event);
extern "C" void clutch_assist_on_attack(void *event);
extern "C" void clutch_assist_on_tick_start(void *event);
extern "C" void clutch_assist_on_late_tick(void *event);
extern "C" void clutch_assist_on_player_update(void *event);
extern "C" void clutch_assist_on_packet_send(void *event);

// Jade names / suffixes / ranges / steps / defaults
extern "C" NumSetting clutch_assist_randomisation = {{}, "Randomisation", "%.0f%%", 1.0f, 0, 0.0f, 100.0f, 0.0f, 0};
extern "C" NumSetting clutch_assist_fov = {{}, "FOV", "%.0f\xc2\xb0", 1.0f, 0, 1.0f, 180.0f, 180.0f, 0};
extern "C" NumSetting clutch_assist_max_rotation_speed = {{}, "Max Rotation Speed", "%.0f\xc2\xb0", 1.0f, 0, 1.0f, 180.0f, 180.0f, 0};
extern "C" NumSetting clutch_assist_max_clutch_length = {{}, "Max clutch length", "%.0f", 1.0f, 0, 1.0f, 50.0f, 10.0f, 0};
extern "C" NumSetting clutch_assist_minimum_fall = {{}, "Minimum Fall", "%.0f blocks", 1.0f, 0, 1.0f, 20.0f, 4.0f, 0};
// labels = Jade's setting aliases ("Action": Use ladder / Swap slot, "Conditions": ...)
extern "C" BoolSetting clutch_assist_ladder = {{}, "Use ladder", 0, {}};
extern "C" BoolSetting clutch_assist_swap_slot = {{}, "Swap slot", 1, {}};
extern "C" BoolSetting clutch_assist_holding_blocks = {{}, "Holding blocks", 1, {}};
extern "C" BoolSetting clutch_assist_damaged = {{}, "Damaged", 0, {}};
extern "C" BoolSetting clutch_assist_in_air = {{}, "In air", 1, {}};
extern "C" BoolSetting clutch_assist_holding_right_click = {{}, "Right mouse held", 0, {}};
extern "C" BoolSetting clutch_assist_not_holding_ladder = {{}, "Not while holding ladder", 0, {}};   // ours, not Jade

static void clutch_assist_gui(void *gui, void *window) {
    W_slider(window, gui, &clutch_assist_randomisation);
    W_slider(window, gui, &clutch_assist_fov);
    W_slider(window, gui, &clutch_assist_max_rotation_speed);
    W_slider(window, gui, &clutch_assist_max_clutch_length);
    W_slider(window, gui, &clutch_assist_minimum_fall);
    W_label(gui, window, "Action");
    W_bool(window, gui, &clutch_assist_ladder);
    W_bool(window, gui, &clutch_assist_swap_slot);
    W_label(gui, window, "Conditions");
    if (!clutch_assist_swap_slot.value)          // Jade guiUpdate: "Holding blocks" only without Swap slot
        W_bool(window, gui, &clutch_assist_holding_blocks);
    W_bool(window, gui, &clutch_assist_damaged);
    W_bool(window, gui, &clutch_assist_in_air);
    W_bool(window, gui, &clutch_assist_holding_right_click);
    W_bool(window, gui, &clutch_assist_not_holding_ladder);
}

static void clutch_assist_reg(void *module) {
    R_num(module, "randomisation", &clutch_assist_randomisation);
    R_num(module, "fov", &clutch_assist_fov);
    R_num(module, "max_rotation_speed", &clutch_assist_max_rotation_speed);
    R_num(module, "max_clutch_length", &clutch_assist_max_clutch_length);
    R_num(module, "minimum_fall", &clutch_assist_minimum_fall);
    R_bool(module, "ladder", &clutch_assist_ladder);
    R_bool(module, "swap_slot", &clutch_assist_swap_slot);
    R_bool(module, "holding_blocks", &clutch_assist_holding_blocks);
    R_bool(module, "damaged", &clutch_assist_damaged);
    R_bool(module, "in_air", &clutch_assist_in_air);
    R_bool(module, "holding_right_click", &clutch_assist_holding_right_click);
    R_bool(module, "not_holding_ladder", &clutch_assist_not_holding_ladder);
}

extern "C" ModDesc clutch_assist_module = {
    "Clutch Assist",
    "Helps you clutch when falling.",
    CAT_BLOCK,
    0,
    {},
    {
        {}, {}, {}, {}, {},                          // 0..4
        {clutch_assist_on_toggle, 0},                // 5  EV_TOGGLE: reset / restore the hotbar slot
        {}, {}, {}, {}, {}, {}, {},                  // 6..12
        {clutch_assist_rotation_flag, 0},            // 13 EV_ROTATION: keep the silent rotation on until the next tick
        {clutch_assist_on_attack, 0},                // 14 EV_ATTACK: left input off in the air, hotbar pin
        {},                                          // 15
        {clutch_assist_on_tick_start, 0},            // 16 EV_PLACE_TICK: hotbar pin after the input block
        {clutch_assist_on_player_update, 0},         // 17 EV_PLAYER_UPDATE: arm the onUpdateWalkingPlayer point
        {clutch_assist_on_late_tick, 0},             // 18 EV_LATE_TICK: onUpdateWalkingPlayer fallback (aim: slinky_pre_tick_mouse_over)
        {}, {}, {}, {},                              // 19..22
        {clutch_assist_on_packet_send, 0},           // 23 outbound packet (0x17, addToSendQueue): Jade onUpdateWalkingPlayer
    },
    clutch_assist_gui,
    clutch_assist_reg,
    nullptr,
};
