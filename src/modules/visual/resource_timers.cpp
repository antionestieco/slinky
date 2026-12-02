// Resource Timers - port of Stitch's Emerald Timer (stitch/src/base/moduleManager/modules/visual/emeraldTimer.cpp,
// emeraldTimerPolicy.h, emeraldTimerScoreboard.h). In a Hypixel Bed Wars game it estimates, from the sidebar's
// event clock ("Diamond II in 4:12", ...) and the team count, how many times each diamond / emerald generator has
// spawned and the seconds to its next spawn, and adds one row to the sidebar: "D (14): 15  E (7): 25".
// category: visual   implementation: src/logic/visual/resource_timers.cpp
#include "slinky/api.h"
#include "slinky/newmod.h"

extern "C" void resource_timers_on_toggle(void *event);
extern "C" void resource_timers_on_late_tick(void *event);
extern "C" void resource_timers_on_world_change(void *event);
extern "C" const char *resource_timers_status_text();

// Stitch: only the toggle (settings::EM_Enabled) plus a status line and help text in its menu
static void resource_timers_gui(void *gui, void *window) {
    W_label(gui, window, resource_timers_status_text());
    W_label(gui, window, "Adds spawn counts and seconds to the next diamond / emerald to the sidebar. ? = unknown.");
}

static void resource_timers_reg(void *) {}

extern "C" ModDesc resource_timers_module = {
    "Resource Timers",
    "Adds diamond and emerald spawn timing to the scoreboard.",
    CAT_VISUAL,
    0,
    {},
    {
        {}, {}, {}, {}, {},                            // 0..4
        {resource_timers_on_toggle, 0},                // 5  EV_TOGGLE: remove our row on disable
        {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {},    // 6..16
        {},                                            // 17
        {resource_timers_on_late_tick, 0},             // 18 EV_LATE_TICK: Stitch GameThreadUpdate (250 ms poll)
        {},                                            // 19
        {resource_timers_on_world_change, 0},          // 20 EV_WORLD_CHANGE: drop our row on a new world
    },
    resource_timers_gui,
    resource_timers_reg,
    nullptr,
};
