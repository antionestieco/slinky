// Held Item Alerts - the alerts of OpenJade's Bedwars Utils (jade/client/module/minigames/BedwarsUtils.java, $1 $4
// $5 $6), ported 1:1: in a Bed Wars game, says when an enemy holds a listed item, buys better armor, or their team
// buys Sharpness / Protection. The rest of Bedwars Utils (quick shop, timers, build limit, final kills, dragons)
// is not part of this module.
// category: utility (Jade: minigames)   implementation: src/logic/utility/item_alerts.cpp
#include "slinky/api.h"
#include "slinky/newmod.h"

extern "C" void item_alerts_on_frame(void *event);
extern "C" void item_alerts_on_packet_received(void *event);
extern "C" void item_alerts_on_toggle(void *event);
extern "C" void item_alerts_on_player_update(void *event);
extern "C" void item_alerts_on_world_change(void *event);
extern "C" void item_alerts_on_shutdown(void *event);
extern "C" void slinky_chat_dog_hud_tick(void *event);     // src/logic/chat_prefix.cpp
extern "C" void slinky_chat_dog_hud_render(void *event);

static const char *const item_alerts_modes[3] = {"Chat", "Notifications", "Both"};

// Jade names / ranges / steps / defaults
extern "C" EnumSetting item_alerts_alert_mode = {{}, "Alert mode", 3, item_alerts_modes, 0, 0, 0, {}};
extern "C" BoolSetting item_alerts_ping = {{}, "Ping", 1, {}};
extern "C" BoolSetting item_alerts_show_distance = {{}, "Show distance", 1, {}};
extern "C" BoolSetting item_alerts_ignore_friends = {{}, "Ignore friends", 1, {}};
extern "C" BoolSetting item_alerts_ignore_teammates = {{}, "Ignore teammates", 1, {}};
extern "C" NumSetting item_alerts_alert_delay = {{}, "Alert delay", "%.0fs", 1.0f, 0, 0.0f, 60.0f, 15.0f, 0};
extern "C" BoolSetting item_alerts_chainmail_armor = {{}, "Chainmail Armor", 1, {}};
extern "C" BoolSetting item_alerts_iron_armor = {{}, "Iron Armor", 1, {}};
extern "C" BoolSetting item_alerts_diamond_armor = {{}, "Diamond Armor", 1, {}};
extern "C" BoolSetting item_alerts_iron_sword = {{}, "Iron Sword", 1, {}};
extern "C" BoolSetting item_alerts_diamond_sword = {{}, "Diamond Sword", 1, {}};
extern "C" BoolSetting item_alerts_diamond_pickaxe = {{}, "Diamond Pickaxe", 1, {}};
extern "C" BoolSetting item_alerts_ender_pearl = {{}, "Ender Pearl", 1, {}};
extern "C" BoolSetting item_alerts_bridge_egg = {{}, "Bridge Egg", 1, {}};
extern "C" BoolSetting item_alerts_milk_bucket = {{}, "Milk Bucket", 1, {}};
extern "C" BoolSetting item_alerts_fireball = {{}, "Fireball", 1, {}};
extern "C" BoolSetting item_alerts_bow = {{}, "Bow", 1, {}};
extern "C" BoolSetting item_alerts_obsidian = {{}, "Obsidian", 1, {}};
extern "C" BoolSetting item_alerts_tnt = {{}, "TNT", 1, {}};
extern "C" BoolSetting item_alerts_rotationals = {{}, "Rotationals", 1, {}};
extern "C" BoolSetting item_alerts_sharpness = {{}, "Sharpness", 1, {}};
extern "C" BoolSetting item_alerts_protection = {{}, "Protection", 1, {}};

static void item_alerts_gui(void *gui, void *window) {
    W_enumw(window, gui, &item_alerts_alert_mode);
    W_bool(window, gui, &item_alerts_ping);
    W_bool(window, gui, &item_alerts_show_distance);
    W_bool(window, gui, &item_alerts_ignore_friends);
    W_bool(window, gui, &item_alerts_ignore_teammates);
    W_slider(window, gui, &item_alerts_alert_delay);
    W_label(gui, window, "Armor");
    W_bool(window, gui, &item_alerts_chainmail_armor);
    W_bool(window, gui, &item_alerts_iron_armor);
    W_bool(window, gui, &item_alerts_diamond_armor);
    W_label(gui, window, "Items");
    W_bool(window, gui, &item_alerts_iron_sword);
    W_bool(window, gui, &item_alerts_diamond_sword);
    W_bool(window, gui, &item_alerts_diamond_pickaxe);
    W_bool(window, gui, &item_alerts_ender_pearl);
    W_bool(window, gui, &item_alerts_bridge_egg);
    W_bool(window, gui, &item_alerts_milk_bucket);
    W_bool(window, gui, &item_alerts_fireball);
    W_bool(window, gui, &item_alerts_bow);
    W_bool(window, gui, &item_alerts_obsidian);
    W_bool(window, gui, &item_alerts_tnt);
    W_bool(window, gui, &item_alerts_rotationals);
    W_label(gui, window, "Upgrades");
    W_bool(window, gui, &item_alerts_sharpness);
    W_bool(window, gui, &item_alerts_protection);
}

static void item_alerts_reg(void *module) {
    R_enum(module, "alert_mode", &item_alerts_alert_mode);
    R_bool(module, "ping", &item_alerts_ping);
    R_bool(module, "show_distance", &item_alerts_show_distance);
    R_bool(module, "ignore_friends", &item_alerts_ignore_friends);
    R_bool(module, "ignore_teammates", &item_alerts_ignore_teammates);
    R_num(module, "alert_delay", &item_alerts_alert_delay);
    R_bool(module, "chainmail_armor", &item_alerts_chainmail_armor);
    R_bool(module, "iron_armor", &item_alerts_iron_armor);
    R_bool(module, "diamond_armor", &item_alerts_diamond_armor);
    R_bool(module, "iron_sword", &item_alerts_iron_sword);
    R_bool(module, "diamond_sword", &item_alerts_diamond_sword);
    R_bool(module, "diamond_pickaxe", &item_alerts_diamond_pickaxe);
    R_bool(module, "ender_pearl", &item_alerts_ender_pearl);
    R_bool(module, "bridge_egg", &item_alerts_bridge_egg);
    R_bool(module, "milk_bucket", &item_alerts_milk_bucket);
    R_bool(module, "fireball", &item_alerts_fireball);
    R_bool(module, "bow", &item_alerts_bow);
    R_bool(module, "obsidian", &item_alerts_obsidian);
    R_bool(module, "tnt", &item_alerts_tnt);
    R_bool(module, "rotationals", &item_alerts_rotationals);
    R_bool(module, "sharpness", &item_alerts_sharpness);
    R_bool(module, "protection", &item_alerts_protection);
}

extern "C" ModDesc item_alerts_module = {
    "Held Item Alerts",
    "Alerts when enemies get items.",
    CAT_UTILITY,
    0,
    {},
    {
        {},                                          // 0
        {item_alerts_on_frame, 0},                   // 1  EV_FRAME: chat glyph lease (game thread, GL context)
        {item_alerts_on_packet_received, 100000},    // 2  EV_PACKET_RECEIVED (netty): S04PacketEntityEquipment (Jade HIGHEST)
        {}, {},                                      // 3..4
        {item_alerts_on_toggle, 0},                  // 5  EV_TOGGLE: Jade onEnable / onDisable
        {}, {}, {},                                  // 6..8
        {slinky_chat_dog_hud_tick, 0},               // 9  EV_HUD_TICK: find the chat lines holding the dog
        {slinky_chat_dog_hud_render, 0},             // 10 EV_HUD_RENDER: draw the dog over its placeholders
        {}, {}, {}, {}, {}, {},                      // 11..16
        {item_alerts_on_player_update, 0},           // 17 EV_PLAYER_UPDATE: Jade onUpdate
        {}, {},                                      // 18..19
        {item_alerts_on_world_change, 0},            // 20 EV_WORLD_CHANGE: Jade EntityJoinWorldEvent (self)
        {}, {}, {}, {}, {},                          // 21..25
        {item_alerts_on_shutdown, 0},                // 26 EV_SHUTDOWN: give the chat glyph back
    },
    item_alerts_gui,
    item_alerts_reg,
    nullptr,
};
