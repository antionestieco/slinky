// Player Tags + Denicker - ports of Mellow (github.com/Roxiun/Mellow, GPL-3.0 reference).
// Player Tags: Coral (Urchin), Xadia and Watcher community tags in chat and as Tab Stats badges.
// Denicker: nicked-player alerts, skin denick and finals / beds number denick (Aurora).
// category: utility   implementation: src/logic/utility/player_tags.cpp
#include "slinky/api.h"
#include "slinky/newmod.h"
#include "slinky/text_setting.h"

extern "C" void player_tags_on_late_tick(void *event);
extern "C" void denicker_on_late_tick(void *event);
extern "C" void denicker_on_packet_received(void *event);

// ---- Player Tags ----
extern "C" BoolSetting player_tags_coral = {{}, "Coral", 1, {}};
extern "C" TextSetting player_tags_coral_key = {"Coral API key"};
extern "C" BoolSetting player_tags_coral_tab = {{}, "Coral badges in tab", 1, {}};
extern "C" BoolSetting player_tags_xadia = {{}, "Xadia", 1, {}};
extern "C" TextSetting player_tags_xadia_key = {"Xadia API key"};
extern "C" BoolSetting player_tags_xadia_verified = {{}, "Verified reports only", 0, {}};
extern "C" BoolSetting player_tags_xadia_tab = {{}, "Xadia badges in tab", 1, {}};
extern "C" BoolSetting player_tags_watcher = {{}, "Watcher", 1, {}};
extern "C" TextSetting player_tags_watcher_key = {"Watcher API key"};
extern "C" BoolSetting player_tags_watcher_tab = {{}, "Watcher badges in tab", 1, {}};
extern "C" BoolSetting player_tags_alerts = {{}, "Chat alerts", 1, {}};

static void player_tags_gui(void *gui, void *window) {
    W_label(gui, window, "Coral");
    W_bool(window, gui, &player_tags_coral);
    W_text(window, gui, &player_tags_coral_key);
    W_bool(window, gui, &player_tags_coral_tab);
    W_label(gui, window, "Xadia");
    W_bool(window, gui, &player_tags_xadia);
    W_text(window, gui, &player_tags_xadia_key);
    W_bool(window, gui, &player_tags_xadia_verified);
    W_bool(window, gui, &player_tags_xadia_tab);
    W_label(gui, window, "Watcher");
    W_bool(window, gui, &player_tags_watcher);
    W_text(window, gui, &player_tags_watcher_key);
    W_bool(window, gui, &player_tags_watcher_tab);
    W_label(gui, window, "Alerts");
    W_bool(window, gui, &player_tags_alerts);
    W_label(gui, window, "Badges show in Tab Stats. API keys are stored with your local profile.");
}
static void player_tags_reg(void *m) {
    R_bool(m, "coral", &player_tags_coral);
    R_text(m, "coral_key", &player_tags_coral_key);
    R_bool(m, "coral_tab", &player_tags_coral_tab);
    R_bool(m, "xadia", &player_tags_xadia);
    R_text(m, "xadia_key", &player_tags_xadia_key);
    R_bool(m, "xadia_verified_only", &player_tags_xadia_verified);
    R_bool(m, "xadia_tab", &player_tags_xadia_tab);
    R_bool(m, "watcher", &player_tags_watcher);
    R_text(m, "watcher_key", &player_tags_watcher_key);
    R_bool(m, "watcher_tab", &player_tags_watcher_tab);
    R_bool(m, "chat_alerts", &player_tags_alerts);
}
extern "C" ModDesc player_tags_module = {
    "Player Tags",
    "Shows Coral, Xadia and Watcher tags for the players in your game.",
    CAT_UTILITY,
    0,
    {},
    {
        {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {},   // 0..17
        {player_tags_on_late_tick, 0},                                          // 18 EV_LATE_TICK (game thread)
        {}, {}, {}, {}, {}, {}, {}, {},                                         // 19..26
    },
    player_tags_gui,
    player_tags_reg,
    nullptr,
};

// ---- Denicker ----
static const char *const denicker_ranges[5] = {"0", "50", "100", "200", "500"};
static const char *const denicker_limits[3] = {"5", "10", "20"};
extern "C" BoolSetting denicker_announce = {{}, "Announce nicked players", 1, {}};
extern "C" BoolSetting denicker_skin = {{}, "Skin denick", 1, {}};
extern "C" BoolSetting denicker_numbers = {{}, "Finals / beds denick", 0, {}};
extern "C" TextSetting denicker_aurora_key = {"Aurora API key"};
extern "C" BoolSetting denicker_fuzzy = {{}, "Show close matches", 1, {}};
extern "C" NumSetting denicker_min_finals = {{}, "Minimum finals", "%.0f", 500.0f, 0, 0.0f, 50000.0f, 15000.0f, 0};
extern "C" EnumSetting denicker_finals_range = {{}, "Finals range", 5, denicker_ranges, 3, 0, 0, {}};
extern "C" EnumSetting denicker_beds_range = {{}, "Beds range", 5, denicker_ranges, 1, 0, 0, {}};
extern "C" EnumSetting denicker_max_results = {{}, "Max results", 3, denicker_limits, 0, 0, 0, {}};

static void denicker_gui(void *gui, void *window) {
    W_bool(window, gui, &denicker_announce);
    W_bool(window, gui, &denicker_skin);
    W_label(gui, window, "Finals / beds");
    W_bool(window, gui, &denicker_numbers);
    W_text(window, gui, &denicker_aurora_key);
    W_bool(window, gui, &denicker_fuzzy);
    W_slider(window, gui, &denicker_min_finals);
    W_enumw(window, gui, &denicker_finals_range);
    W_enumw(window, gui, &denicker_beds_range);
    W_enumw(window, gui, &denicker_max_results);
}
static void denicker_reg(void *m) {
    R_bool(m, "announce", &denicker_announce);
    R_bool(m, "skin", &denicker_skin);
    R_bool(m, "numbers", &denicker_numbers);
    R_text(m, "aurora_key", &denicker_aurora_key);
    R_bool(m, "fuzzy", &denicker_fuzzy);
    R_num(m, "min_finals", &denicker_min_finals);
    R_enum(m, "finals_range", &denicker_finals_range);
    R_enum(m, "beds_range", &denicker_beds_range);
    R_enum(m, "max_results", &denicker_max_results);
}
extern "C" ModDesc denicker_module = {
    "Denicker",
    "Finds nicked players and who they really are.",
    CAT_UTILITY,
    0,
    {},
    {
        {}, {},                                                                 // 0..1
        {denicker_on_packet_received, 0},                                       // 2  EV_PACKET_RECEIVED (netty)
        {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {},             // 3..17
        {denicker_on_late_tick, 0},                                             // 18 EV_LATE_TICK (game thread)
        {}, {}, {}, {}, {}, {}, {}, {},                                         // 19..26
    },
    denicker_gui,
    denicker_reg,
    nullptr,
};
