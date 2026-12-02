// Anticheat - OpenJade's Anticheat (jade/client/module/other/Anticheat.java + anticheat/AnticheatBlacklist,
// AnticheatMath, AnticheatPlayerState, event/AnticheatFlagEvent), ported 1:1. Watches other players for
// Autoblock, Scaffold, Bridge Assist, Lag Range and KB Displace and says who flagged what.
// category: utility (Jade: other)   implementation: src/logic/utility/anticheat.cpp
#include "slinky/api.h"
#include "slinky/newmod.h"

extern "C" void anticheat_on_frame(void *event);
extern "C" void anticheat_on_packet_received(void *event);
extern "C" void anticheat_on_toggle(void *event);
extern "C" void anticheat_on_player_update(void *event);
extern "C" void anticheat_on_world_change(void *event);
extern "C" void anticheat_on_shutdown(void *event);
extern "C" void slinky_chat_dog_hud_tick(void *event);     // src/logic/chat_prefix.cpp
extern "C" void slinky_chat_dog_hud_render(void *event);

static const char *const anticheat_alert_modes[3] = {"Chat", "Notifications", "Both"};

// Jade names / ranges / steps / defaults
extern "C" NumSetting anticheat_flag_interval = {{}, "Flag interval", "%.0fs", 1.0f, 0, 0.0f, 60.0f, 20.0f, 0};
extern "C" BoolSetting anticheat_ignore_teammates = {{}, "Ignore teammates", 0, {}};
extern "C" BoolSetting anticheat_should_ping = {{}, "Should ping", 1, {}};
extern "C" BoolSetting anticheat_previous_flags = {{}, "Previous flags", 1, {}};   // Jade: part of "Tab Icon"
extern "C" EnumSetting anticheat_alert_mode = {{}, "Alert mode", 3, anticheat_alert_modes, 0, 0, 0, {}};
extern "C" BoolSetting anticheat_autoblock = {{}, "Autoblock", 1, {}};
extern "C" BoolSetting anticheat_scaffold = {{}, "Scaffold", 1, {}};
extern "C" BoolSetting anticheat_bridge_assist = {{}, "Bridge Assist", 1, {}};
extern "C" BoolSetting anticheat_lag_range = {{}, "Lag Range", 1, {}};
extern "C" BoolSetting anticheat_kb_displace = {{}, "KB Displace", 1, {}};
extern "C" BoolSetting anticheat_tab_icon = {{}, "Tab icon", 1, {}};       // Jade "Tab Icon": §6⚠ on blacklisted players
extern "C" BoolSetting anticheat_tab_nicked = {{}, "Nicked players", 1, {}}; // Jade Denick tab star §5*
extern "C" BoolSetting anticheat_tab_lagged = {{}, "Lagged players", 1, {}}; // Lag Range flag -> §b⚡ (ours)

static void anticheat_gui(void *gui, void *window) {
    W_slider(window, gui, &anticheat_flag_interval);
    W_enumw(window, gui, &anticheat_alert_mode);
    W_bool(window, gui, &anticheat_should_ping);
    W_bool(window, gui, &anticheat_previous_flags);
    W_bool(window, gui, &anticheat_ignore_teammates);
    W_label(gui, window, "Tab");
    W_bool(window, gui, &anticheat_tab_icon);
    W_bool(window, gui, &anticheat_tab_nicked);
    W_bool(window, gui, &anticheat_tab_lagged);
    W_label(gui, window, "Checks");
    W_bool(window, gui, &anticheat_autoblock);
    W_bool(window, gui, &anticheat_scaffold);
    W_bool(window, gui, &anticheat_bridge_assist);
    W_bool(window, gui, &anticheat_lag_range);
    W_bool(window, gui, &anticheat_kb_displace);
}

static void anticheat_reg(void *module) {
    R_num(module, "flag_interval", &anticheat_flag_interval);
    R_enum(module, "alert_mode", &anticheat_alert_mode);
    R_bool(module, "should_ping", &anticheat_should_ping);
    R_bool(module, "previous_flags", &anticheat_previous_flags);
    R_bool(module, "ignore_teammates", &anticheat_ignore_teammates);
    R_bool(module, "autoblock", &anticheat_autoblock);
    R_bool(module, "scaffold", &anticheat_scaffold);
    R_bool(module, "bridge_assist", &anticheat_bridge_assist);
    R_bool(module, "lag_range", &anticheat_lag_range);
    R_bool(module, "kb_displace", &anticheat_kb_displace);
    R_bool(module, "tab_icon", &anticheat_tab_icon);
    R_bool(module, "tab_nicked", &anticheat_tab_nicked);
    R_bool(module, "tab_lagged", &anticheat_tab_lagged);
}

extern "C" ModDesc anticheat_module = {
    "Anticheat",
    "Tries to detect cheaters.",
    CAT_UTILITY,
    0,
    {},
    {
        {},                                          // 0
        {anticheat_on_frame, 0},                     // 1  EV_FRAME: chat glyph lease (game thread, GL context)
        {anticheat_on_packet_received, -100001},     // 2  EV_PACKET_RECEIVED (netty): Jade PacketReceiveEvent, after
                                                     //    the other modules decided (Jade: !isCanceled)
        {}, {},                                      // 3..4
        {anticheat_on_toggle, 0},                    // 5  EV_TOGGLE: Jade onDisable
        {}, {}, {},                                  // 6..8
        {slinky_chat_dog_hud_tick, 0},               // 9  EV_HUD_TICK: find the chat lines holding the dog
        {slinky_chat_dog_hud_render, 0},             // 10 EV_HUD_RENDER: draw the dog over its placeholders
        {}, {}, {}, {}, {}, {},                      // 11..16
        {anticheat_on_player_update, 0},             // 17 EV_PLAYER_UPDATE: Jade onUpdate
        {}, {},                                      // 18..19
        {anticheat_on_world_change, 0},              // 20 EV_WORLD_CHANGE: Jade EntityJoinWorldEvent (self)
        {}, {}, {}, {}, {},                          // 21..25
        {anticheat_on_shutdown, 0},                  // 26 EV_SHUTDOWN: give the chat glyph back
    },
    anticheat_gui,
    anticheat_reg,
    nullptr,
};
