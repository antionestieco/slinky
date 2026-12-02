// Stasis - OpenJade's Stasis (jade.client.module.movement.Stasis), ported 1:1.
// Freezes the local player in place (client and server side). "Hypixel Mode" additionally holds every inbound
// packet from the moment knockback arrives (S12 for us / S27 with motion) for up to 280 ticks / 14 s, letting world,
// entity, chat, scoreboard and sound packets through, and releases them in order when the hold ends.
// category: move   implementation: src/logic/move/stasis.cpp
#include "slinky/api.h"
#include "slinky/newmod.h"

extern "C" void stasis_on_toggle(void *event);
extern "C" void stasis_on_packet_received(void *event);
extern "C" void stasis_on_packet_sent(void *event);
extern "C" void stasis_on_hud_tick(void *event);
extern "C" void stasis_on_hud_render(void *event);
extern "C" void stasis_on_right_click(void *event);
extern "C" void stasis_on_pre_update(void *event);
extern "C" void stasis_on_post_update(void *event);
extern "C" void stasis_on_move_flying(void *event);
extern "C" void stasis_on_shutdown(void *event);

// Jade settings (names / defaults)
extern "C" BoolSetting stasis_hypixel_mode = {{}, "Hypixel Mode", 0, {}};
extern "C" BoolSetting stasis_shift_place = {{}, "Shift place through walls", 0, {}};
// Jade's ProgressBar module has a per-source "Stasis" toggle (default on); Slinky has no ProgressBar module, so
// the bar is the module's own and this is its switch.
extern "C" BoolSetting stasis_progress_bar = {{}, "Progress bar", 1, {}};

static void stasis_gui(void *gui, void *window) {
    W_label(gui, window, "Main");
    W_bool(window, gui, &stasis_hypixel_mode);
    if (stasis_hypixel_mode.value)        // Jade guiUpdate(): visible only with Hypixel Mode
        W_bool(window, gui, &stasis_shift_place);
    W_bool(window, gui, &stasis_progress_bar);
}

static void stasis_reg(void *module) {
    R_bool(module, "hypixel_mode", &stasis_hypixel_mode);
    R_bool(module, "shift_place_through_walls", &stasis_shift_place);
    R_bool(module, "progress_bar", &stasis_progress_bar);
}

static void stasis_status(void *self) {
    log_fmt(self, 0x20, "%s", stasis_hypixel_mode.value ? "Hypixel" : "");
}

// Packet handlers run last (lowest priority) so their hold / pass-through verdicts are the final ones, as Jade's
// HIGHEST-priority receive handler cancels the packet before anything else sees it. The pre-update handler runs
// last too (its input clear must stick), the post-update one first (puts the keys back before anyone reads them).
extern "C" ModDesc stasis_module = {
    "Stasis",
    "Freezes you in place.",
    CAT_MOVE,
    0,
    {},
    {
        {},                                       // 0  EV_TICK
        {},                                       // 1  EV_FRAME
        {stasis_on_packet_received, -100000},     // 2  EV_PACKET_RECEIVED (netty thread)
        {stasis_on_packet_sent, -100000},         // 3  EV_PACKET_SENT (netty thread)
        {},                                       // 4  EV_INPUT
        {stasis_on_toggle, 0},                    // 5  EV_TOGGLE
        {},                                       // 6  EV_RENDER_WORLD
        {},                                       // 7  EV_RENDER_2D
        {},                                       // 8
        {stasis_on_hud_tick, 0},                  // 9 native HUD progress state / repaint
        {stasis_on_hud_render, 0},                // 10 native Slinky progress pill
        {}, {}, {},                               // 11..13
        {stasis_on_right_click, 0},               // 14 EV_ATTACK (rightClickMouse: flag 0)
        {},                                       // 15 EV_ATTACK_POST
        {},                                       // 16 EV_PLACE_TICK
        {stasis_on_pre_update, -10000},           // 17 EV_PLAYER_UPDATE (before the player's onUpdate)
        {stasis_on_post_update, 10000},           // 18 EV_LATE_TICK (after the player's onUpdate)
        {}, {},
        {stasis_on_move_flying, 0},               // 21 EV_MOVEMENT_INPUT (moveFlying strafe / forward)
        {}, {}, {}, {},                           // 22..25
        {stasis_on_shutdown, 0},                  // 26 EV_SHUTDOWN
    },
    stasis_gui,
    stasis_reg,
    stasis_status,
};
