// Auto Ladder settings from SlinkyTweaker; placement transport uses independent native clutch state.
#include "slinky/api.h"
#include "slinky/newmod.h"

extern "C" void auto_ladder_on_toggle(void *event);
extern "C" void auto_ladder_rotation_flag(void *event);
extern "C" void auto_ladder_on_attack(void *event);
extern "C" void auto_ladder_on_tick_start(void *event);
extern "C" void auto_ladder_on_late_tick(void *event);
extern "C" void auto_ladder_on_player_update(void *event);
extern "C" void auto_ladder_on_packet_send(void *event);

// Jade names / suffixes / ranges / steps / defaults
extern "C" NumSetting auto_ladder_randomisation = {{}, "Randomisation", "%.0f%%", 1.0f, 0, 0.0f, 100.0f, 0.0f, 0};
extern "C" NumSetting auto_ladder_fov = {{}, "FOV", "%.0f\xc2\xb0", 1.0f, 0, 1.0f, 180.0f, 180.0f, 0};
extern "C" NumSetting auto_ladder_max_rotation_speed = {{}, "Max Rotation Speed", "%.0f\xc2\xb0", 1.0f, 0, 1.0f, 180.0f, 180.0f, 0};
extern "C" NumSetting auto_ladder_max_clutch_length = {{}, "Max clutch length", "%.0f", 1.0f, 0, 1.0f, 50.0f, 10.0f, 0};
extern "C" NumSetting auto_ladder_minimum_fall = {{}, "Minimum fall distance", "%.1f blocks", .5f, 0, 5.0f, 40.0f, 5.0f, 0};
// labels = Jade's setting aliases ("Action": Use ladder / Swap slot, "Conditions": ...)
extern "C" BoolSetting auto_ladder_ladder = {{}, "Use ladder", 1, {}};
extern "C" BoolSetting auto_ladder_swap_slot = {{}, "Swap slot", 1, {}};
extern "C" BoolSetting auto_ladder_holding_blocks = {{}, "Holding blocks", 1, {}};
extern "C" BoolSetting auto_ladder_damaged = {{}, "Damaged", 0, {}};
extern "C" BoolSetting auto_ladder_in_air = {{}, "In air", 1, {}};
extern "C" BoolSetting auto_ladder_holding_right_click = {{}, "Right mouse held", 0, {}};

extern "C" BoolSetting auto_ladder_only_holding={{},"Only while holding ladder",1,{}};
static void auto_ladder_gui(void *g,void *w) { W_slider(w,g,&auto_ladder_minimum_fall); W_bool(w,g,&auto_ladder_only_holding); }
static void auto_ladder_reg(void *v) { R_num(v,"min_fall",&auto_ladder_minimum_fall); R_bool(v,"only_holding_ladder",&auto_ladder_only_holding); }

extern "C" ModDesc auto_ladder_module = {
    "Auto Ladder",
    "Places a ladder to catch your fall.",
    CAT_BLOCK,
    0,
    {},
    {
        {}, {}, {}, {}, {},                          // 0..4
        {auto_ladder_on_toggle, 0},                // 5  EV_TOGGLE: reset / restore the hotbar slot
        {}, {}, {}, {}, {}, {}, {},                  // 6..12
        {auto_ladder_rotation_flag, 0},            // 13 EV_ROTATION: keep the silent rotation on until the next tick
        {auto_ladder_on_attack, 0},                // 14 EV_ATTACK: left input off in the air, hotbar pin
        {},                                          // 15
        {auto_ladder_on_tick_start, 0},            // 16 EV_PLACE_TICK: hotbar pin after the input block
        {auto_ladder_on_player_update, 0},         // 17 EV_PLAYER_UPDATE: arm the onUpdateWalkingPlayer point
        {auto_ladder_on_late_tick, 0},             // 18 EV_LATE_TICK: onUpdateWalkingPlayer fallback (aim: slinky_pre_tick_mouse_over)
        {}, {}, {}, {},                              // 19..22
        {auto_ladder_on_packet_send, 0},           // 23 outbound packet (0x17, addToSendQueue): Jade onUpdateWalkingPlayer
    },
    auto_ladder_gui,
    auto_ladder_reg,
    nullptr,
};
