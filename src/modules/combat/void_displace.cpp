// Void Displace - the settings of Knockback Displace's "Void" direction (Stitch Knockback Displace, Direction: Void).
// The extra knockback of a 1.8 hit (sprint, Knockback enchantment) goes along the attacker's server-side yaw, so
// the hit is sent from a look turned toward the nearest void around the target (found by simulating the hit's
// flight over the blocks around the target, OpenJade's void scan as the fallback).
// Source: fusion-plus stitch/src/base/moduleManager/modules/combat/{knockRedirect.cpp, knockDisplaceMachine.h,
// knockVoidSim.h} (itself OpenJade KBDisplace). Implementation: src/logic/combat/void_displace.cpp; Knockback
// Displace draws and registers these (src/modules/combat/knockback_displace.cpp kd_void_gui, "void_*" keys) and
// switches its event slots to the void handlers (src/logic/combat/kd_void.cpp).
#include "slinky/newmod.h"

// ---- settings (Stitch Knockback Displace page with Direction Void; names and defaults as Stitch's settings.h) ----
static const char *const void_displace_modes[] = {"Normal", "Blatant"};
extern "C" EnumSetting void_displace_mode = {{}, "Mode", 2, void_displace_modes, 0, 0};
// Normal: after a redirected hit, clicks in this time hit normally (Stitch "Cooldown", KR_DelayMs 100..2000 step 50)
extern "C" NumSetting void_displace_cooldown = {{}, "Cooldown", "%.0f ms", 50.0f, 0.0f, 100.0f, 2000.0f, 100.0f, 0};
// Blatant: the shortest time between turns on the same player (Stitch "Blatant delay", 0..500 step 50)
extern "C" NumSetting void_displace_blatant_delay = {{}, "Blatant delay", "%.0f ms", 50.0f, 0.0f, 0.0f, 500.0f, 0.0f, 0};
// Draws an arrow (the Pointers dart) on the ground at the enemy, pointing where each redirected hit sends them
// (red when they go over the void edge; Stitch KR_ShowPath, on by default)
extern "C" BoolSetting void_displace_show_direction = {{}, "Show direction", 1, {}};
// Conditions
extern "C" BoolSetting void_displace_stop_when_breaking = {{}, "Not while breaking blocks", 0, {}};
extern "C" BoolSetting void_displace_only_on_tap = {{}, "Only on tap", 0, {}};          // Blatant only
extern "C" BoolSetting void_displace_has_knockback = {{}, "Has knockback", 0, {}};
extern "C" BoolSetting void_displace_item_whitelist = {{}, "Item whitelist", 0, {}};

// ---- the whitelisted items (Stitch KR_ItemWhitelist, empty by default) ----
// Slinky's item-list setting (the layout of weapons_extra_items_setting / auto_soup_allowed_items_setting in
// src/data/data.s): label, search hint, search-box append, flag, the id vector and its accessors, the item-name
// catalogue, then run-time state. The vector holds item ids (sorted, heap-backed by the engine); empty at start.
extern "C" void key_name_append(char *buf, char character);
extern "C" int id_vector_count(void *id_vector);
extern "C" void *id_vector_get(void *id_vector, void *key);
extern "C" bool id_vector_insert(void *id_vector, void *key);
extern "C" void *id_vector_remove(void *id_vector, void *key);
extern "C" void id_vector_clear(void *id_vector);
extern "C" void default_name_list(void **p, unsigned long long *n);
struct VdItemListSetting {
    const char *label;                         // +0x00
    const char *hint;                          // +0x08
    void (*append)(char *, char);              // +0x10
    long long flag;                            // +0x18
    void *set;                                 // +0x20 id vector
    int (*count)(void *);                      // +0x28
    void *(*get)(void *, void *);              // +0x30
    void *unused_38;                           // +0x38
    bool (*insert)(void *, void *);            // +0x40
    void *(*remove)(void *, void *);           // +0x48
    void (*clear)(void *);                     // +0x50
    void (*names)(void **, unsigned long long *);   // +0x58
    long long runtime[2];                      // +0x60
};
static_assert(sizeof(VdItemListSetting) == 0x70, "item list setting");
extern "C" long long void_displace_whitelist_items[3] = {0, 0, 0};
extern "C" VdItemListSetting void_displace_whitelist = {
    "Whitelisted items", "Search item", key_name_append, 0, void_displace_whitelist_items,
    id_vector_count, id_vector_get, nullptr, id_vector_insert, id_vector_remove, id_vector_clear, default_name_list, {0, 0},
};

// ---- handlers (src/logic/combat/void_displace.cpp) ----
extern "C" void void_displace_on_toggle(void *event);
extern "C" void void_displace_on_rotation(void *event);
extern "C" void void_displace_on_attack(void *event);
extern "C" void void_displace_on_player_update(void *event);
extern "C" void void_displace_on_late_tick(void *event);
extern "C" void void_displace_on_world_change(void *event);
extern "C" void void_displace_on_movement_input(void *event);
extern "C" void void_displace_on_render_world(void *event);

// The page and registration Knockback Displace uses for its Void direction (called from knockback_displace.cpp)
extern "C" void void_displace_draw_settings(void *gui, void *window) {
    W_enumw(window, gui, &void_displace_mode);
    if (void_displace_mode.value == 1)
        W_slider(window, gui, &void_displace_blatant_delay);
    else
        W_slider(window, gui, &void_displace_cooldown);
    W_bool(window, gui, &void_displace_show_direction);
    W_label(gui, window, "Conditions");
    W_bool(window, gui, &void_displace_stop_when_breaking);
    if (void_displace_mode.value == 1)
        W_bool(window, gui, &void_displace_only_on_tap);
    W_bool(window, gui, &void_displace_has_knockback);
    W_bool(window, gui, &void_displace_item_whitelist);
    if (void_displace_item_whitelist.value)
        W_items(window, gui, &void_displace_whitelist);
}
extern "C" void void_displace_register_settings(void *module, bool prefixed) {
    R_enum(module, prefixed ? "void_mode" : "mode", &void_displace_mode);
    R_num(module, prefixed ? "void_cooldown" : "cooldown", &void_displace_cooldown);
    R_num(module, prefixed ? "void_blatant_delay" : "blatant_delay", &void_displace_blatant_delay);
    R_bool(module, prefixed ? "void_show_direction" : "show_direction", &void_displace_show_direction);
    R_bool(module, prefixed ? "void_stop_when_breaking" : "stop_when_breaking", &void_displace_stop_when_breaking);
    R_bool(module, prefixed ? "void_only_on_tap" : "only_on_tap", &void_displace_only_on_tap);
    R_bool(module, prefixed ? "void_has_knockback" : "has_knockback", &void_displace_has_knockback);
    R_bool(module, prefixed ? "void_item_whitelist" : "item_whitelist", &void_displace_item_whitelist);
    R_kind2(module, prefixed ? "void_whitelisted_items" : "whitelisted_items", &void_displace_whitelist);
}

// ---- the standalone descriptor (not in the module list any more; kept so it can be listed again) ----
static void void_displace_gui(void *gui, void *window) {
    W_label(gui, window, "Main");
    void_displace_draw_settings(gui, window);
}
static void void_displace_register(void *module) { void_displace_register_settings(module, false); }
static void void_displace_status(void *self) {
    log_fmt(self, 0x20, "%s", void_displace_mode.value == 1 ? "Blatant" : "Normal");
}

extern "C" ModDesc void_displace_module = {
    "Void Displace",
    "Turns your hits so players get knocked toward the void.",
    CAT_COMBAT,
    0,
    {},
    {
        {},                                        // 0  EV_TICK
        {},                                        // 1  EV_FRAME
        {},                                        // 2  EV_PACKET_RECEIVED
        {},                                        // 3  EV_PACKET_SENT
        {},                                        // 4  EV_INPUT
        {void_displace_on_toggle, 0},              // 5  EV_TOGGLE
        {void_displace_on_render_world, 0},        // 6  EV_RENDER_WORLD (Show direction)
        {},                                        // 7  EV_RENDER_2D
        {},                                        // 8  EV_REACH_QUERY
        {},                                        // 9  EV_HUD_TICK
        {},                                        // 10 EV_HUD_RENDER
        {},                                        // 11 EV_PROFILE
        {},                                        // 12 EV_ERROR
        {void_displace_on_rotation, -1000},        // 13 EV_ROTATION (as Knockback Displace)
        {void_displace_on_attack, 1000},           // 14 EV_ATTACK (as Knockback Displace)
        {},                                        // 15 EV_ATTACK_POST
        {void_displace_on_player_update, 0},       // 16 EV_PLACE_TICK (Blatant turns, before the movement fix and packet)
        {},                                        // 17 EV_PLAYER_UPDATE
        {void_displace_on_late_tick, 1000},        // 18 EV_LATE_TICK (restore + delayed click)
        {},                                        // 19 EV_FRIEND
        {void_displace_on_world_change, 0},        // 20 EV_WORLD_CHANGE
        {void_displace_on_movement_input, 0},      // 21 EV_MOVEMENT_INPUT (forward / strafe while displacing)
        {},                                        // 22 EV_MOVE_FLYING
        {},                                        // 23 EV_GUI_SCREEN
        {},                                        // 24 EV_OVERLAY_UNLOAD
        {},                                        // 25 EV_INVENTORY_TICK
        {},                                        // 26 EV_SHUTDOWN
    },
    void_displace_gui,
    void_displace_register,
    void_displace_status,
};
