// Tab Stats - port of OpenJade's Tab Stats (jade/client/module/minigames/TabStats.java) in Stitch's layout: while Tab
// is held in a Bed Wars or SkyWars game, the player list is replaced by a stat table (star, player, FKDR / finals /
// WLR / winstreak or KDR / kills / WLR / wins, ping), coloured with Jade's Overlay thresholds, sortable like Jade.
// Jade fetched stats from its own (now gone) server; here they come from the shared stats cache
// (stats_api.cpp: Aurora without a key, or the Hypixel API with your key, or Prism).
// category: visual (Jade: minigames)   implementation: src/logic/visual/tab_stats.cpp
#include "slinky/api.h"
#include "slinky/newmod.h"
#include "slinky/text_setting.h"

extern "C" void tab_stats_on_toggle(void *event);
extern "C" void tab_stats_on_hud_tick(void *event);
extern "C" void tab_stats_on_render_world(void *event);
extern "C" void tab_stats_on_hud_render(void *event);
extern "C" void tab_stats_on_late_tick(void *event);
extern "C" void tab_stats_on_shutdown(void *event);
extern "C" EnumSetting *stats_provider_setting();
extern "C" TextSetting *stats_key_setting();
extern "C" TextSetting *stats_prism_setting();

// Jade: SliderSetting("BedWars sort", 0, BEDWARS_SORT_OPTIONS) etc. (M.FKDR / Sniper Score came from Jade's server
// and are not in the public stats; WLR / Kills take their place)
static const char *const tab_stats_bw_sorts[] = {"Tab order", "Name", "Star", "Winstreak", "FKDR", "Finals", "WLR", "HP", "Team", "Ping"};
static const char *const tab_stats_sw_sorts[] = {"Tab order", "Name", "Star", "KDR", "WLR", "Kills", "Wins", "HP", "Ping"};
static const char *const tab_stats_dirs[] = {"Descending", "Ascending"};
extern "C" EnumSetting tab_stats_bw_sort = {{}, "Bed Wars sort", 10, tab_stats_bw_sorts, 0, 0, 0, {}};
extern "C" EnumSetting tab_stats_sw_sort = {{}, "SkyWars sort", 9, tab_stats_sw_sorts, 0, 0, 0, {}};
extern "C" EnumSetting tab_stats_direction = {{}, "Direction", 2, tab_stats_dirs, 0, 0, 0, {}};
extern "C" NumSetting tab_stats_max_players = {{}, "Max players", "%.0f", 1.0f, 0, 1.0f, 80.0f, 24.0f, 0};
extern "C" BoolSetting tab_stats_background = {{}, "Background", 0, {}};
extern "C" NumSetting tab_stats_scale = {{}, "Scale", "%.2fx", 0.05f, 0, 0.5f, 2.0f, 1.0f, 0};

static void tab_stats_gui(void *gui, void *window) {
    W_enumw(window, gui, &tab_stats_bw_sort);
    W_enumw(window, gui, &tab_stats_sw_sort);
    W_enumw(window, gui, &tab_stats_direction);
    W_slider(window, gui, &tab_stats_max_players);
    W_slider(window, gui, &tab_stats_scale);
    W_bool(window, gui, &tab_stats_background);
    W_label(gui, window, "Stats source");
    EnumSetting *provider = stats_provider_setting();
    W_enumw(window, gui, provider);
    if (provider->value == 0) W_text(window, gui, stats_key_setting());
    if (provider->value == 1) W_text(window, gui, stats_prism_setting());
}

static void tab_stats_reg(void *module) {
    R_enum(module, "bedwars_sort", &tab_stats_bw_sort);
    R_enum(module, "skywars_sort", &tab_stats_sw_sort);
    R_enum(module, "direction", &tab_stats_direction);
    R_num(module, "max_players", &tab_stats_max_players);
    R_num(module, "scale", &tab_stats_scale);
    R_bool(module, "background", &tab_stats_background);
    R_enum(module, "provider", stats_provider_setting());
    R_text(module, "hypixel_key", stats_key_setting());
    R_text(module, "prism_user_id", stats_prism_setting());
}

extern "C" ModDesc tab_stats_module = {
    "Tab Stats",
    "Shows player stats in the tab list in Bed Wars and SkyWars.",
    CAT_VISUAL,
    0,
    {},
    {
        {}, {}, {}, {}, {},                           // 0..4
        {tab_stats_on_toggle, 0},                     // 5  EV_TOGGLE: onDisable clears the rows
        {tab_stats_on_render_world, 0},               // 6  EV_RENDER_WORLD: keep the vanilla list key released per frame
        {}, {},                                       // 7..8
        {tab_stats_on_hud_tick, 0},                   // 9  EV_HUD_TICK: redraw while shown
        {tab_stats_on_hud_render, 0},                 // 10 EV_HUD_RENDER: the table (Jade renderTabStats)
        {}, {}, {}, {}, {}, {}, {},                   // 11..17
        {tab_stats_on_late_tick, 0},                  // 18 EV_LATE_TICK: rows, stats, hide the vanilla list
        {}, {}, {}, {}, {}, {}, {},                   // 19..25
        {tab_stats_on_shutdown, 0},                   // 26 EV_SHUTDOWN
    },
    tab_stats_gui,
    tab_stats_reg,
    nullptr,
};
