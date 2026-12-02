// Freeze - OpenB4's Freeze (xyz.daikirai.module.network.FreezeModule), ported onto the Slinky engine.
// While it is on, every inbound play packet is held and the whole queue is replayed in arrival order when it turns
// off. "Activate on hit" waits for your own knockback (S12) or the Bed Wars hit slowness (S1D) before freezing.
// category: utility   implementation: src/logic/utility/freeze.cpp
#include "slinky/api.h"
#include "slinky/newmod.h"

extern "C" void freeze_on_toggle(void *event);
extern "C" void freeze_on_packet_received(void *event);
extern "C" void freeze_on_packet_sent(void *event);
extern "C" void freeze_on_hud_tick(void *event);
extern "C" void freeze_on_hud_render(void *event);
extern "C" void freeze_on_late_tick(void *event);
extern "C" void freeze_on_shutdown(void *event);

// OpenB4 clickgui/modules.json "Freeze": labels, defaults, min / max / step
extern "C" NumSetting freeze_auto_disable = {{}, "Auto-disable", "%.1f seconds", 0.2f, 0, 0.0f, 15.0f, 0.0f, 0};
extern "C" BoolSetting freeze_activate_on_hit = {{}, "Activate on hit", 0, {}};
extern "C" BoolSetting freeze_disable_on_bed_break = {{}, "Disable on bed break", 0, {}};
extern "C" BoolSetting freeze_disable_on_interact = {{}, "Disable on interact", 0, {}};
extern "C" BoolSetting freeze_show_freeze_ticks = {{}, "Show freeze ticks", 1, {}};
extern "C" BoolSetting freeze_show_knockback_direction = {{}, "Show knockback direction", 1, {}};
extern "C" BoolSetting freeze_update_chat_messages = {{}, "Update chat messages", 1, {}};
extern "C" BoolSetting freeze_update_block_changes = {{}, "Update block changes", 1, {}};
extern "C" BoolSetting freeze_update_player_health = {{}, "Update player health", 1, {}};
extern "C" BoolSetting freeze_update_player_positions = {{}, "Update player positions", 1, {}};
extern "C" BoolSetting freeze_update_scoreboard = {{}, "Update scoreboard", 1, {}};
extern "C" BoolSetting freeze_update_sound_effects = {{}, "Update sound effects", 1, {}};

static void freeze_gui(void *gui, void *window) {
    // OpenB4's slider labels: 0 = "Never", 1 = "1 second", otherwise "<n> seconds"
    float v = freeze_auto_disable.value;
    freeze_auto_disable.fmt = v <= 0.0f ? "Never" : (v > 0.99f && v < 1.01f) ? "%.0f second" : "%.1f seconds";
    W_slider(window, gui, &freeze_auto_disable);
    W_bool(window, gui, &freeze_activate_on_hit);
    W_bool(window, gui, &freeze_disable_on_bed_break);
    W_bool(window, gui, &freeze_disable_on_interact);
    W_bool(window, gui, &freeze_show_freeze_ticks);
    W_bool(window, gui, &freeze_show_knockback_direction);
    W_bool(window, gui, &freeze_update_chat_messages);
    W_bool(window, gui, &freeze_update_block_changes);
    W_bool(window, gui, &freeze_update_player_health);
    W_bool(window, gui, &freeze_update_player_positions);
    W_bool(window, gui, &freeze_update_scoreboard);
    W_bool(window, gui, &freeze_update_sound_effects);
}

static void freeze_reg(void *module) {
    R_num(module, "auto_disable", &freeze_auto_disable);
    R_bool(module, "activate_on_hit", &freeze_activate_on_hit);
    R_bool(module, "disable_on_bed_break", &freeze_disable_on_bed_break);
    R_bool(module, "disable_on_interact", &freeze_disable_on_interact);
    R_bool(module, "show_freeze_ticks", &freeze_show_freeze_ticks);
    R_bool(module, "show_knockback_direction", &freeze_show_knockback_direction);
    R_bool(module, "update_chat_messages", &freeze_update_chat_messages);
    R_bool(module, "update_block_changes", &freeze_update_block_changes);
    R_bool(module, "update_player_health", &freeze_update_player_health);
    R_bool(module, "update_player_positions", &freeze_update_player_positions);
    R_bool(module, "update_scoreboard", &freeze_update_scoreboard);
    R_bool(module, "update_sound_effects", &freeze_update_sound_effects);
}

extern "C" int freeze_info_ticks();   // logic: OpenB4 getInfo (ticks > 0 ? ticks : "Idle")
static void freeze_status(void *self) {
    int t = freeze_info_ticks();
    if (t > 0) log_fmt(self, 0x20, "%d", t);
    else log_fmt(self, 0x20, "%s", "Idle");
}

// The receive handler runs late (after Velocity, Knockback Delay, Backtrack, Blink, Fake Lag set their verdicts) so
// its hold is final, but before Stasis (-100000), which skips a packet another module took.
extern "C" ModDesc freeze_module = {
    "Freeze",
    "Freeze inbound packets.",
    CAT_UTILITY,
    0,
    {},
    {
        {},                                       // 0  EV_TICK
        {},                                       // 1  EV_FRAME
        {freeze_on_packet_received, -90000},      // 2  EV_PACKET_RECEIVED (netty thread)
        {freeze_on_packet_sent, 0},               // 3  EV_PACKET_SENT (netty thread, observe only)
        {},                                       // 4  EV_INPUT
        {freeze_on_toggle, 0},                    // 5  EV_TOGGLE
        {},                                       // 6  EV_RENDER_WORLD
        {},                                       // 7  EV_RENDER_2D
        {},                                       // 8
        {freeze_on_hud_tick, 0},                  // 9  EV_HUD_TICK (fade state, disable requests, world checks)
        {freeze_on_hud_render, 0},                // 10 EV_HUD_RENDER (countdown + knockback arrow)
        {}, {}, {}, {}, {}, {}, {},               // 11..17
        {freeze_on_late_tick, 0},                 // 18 EV_LATE_TICK (OpenB4 onUpdate)
        {}, {}, {}, {}, {}, {}, {},               // 19..25
        {freeze_on_shutdown, 0},                  // 26 EV_SHUTDOWN
    },
    freeze_gui,
    freeze_reg,
    freeze_status,
};
