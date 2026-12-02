// Shop Helper - Stitch's Shop Helper (stitch/.../modules/utility/shopHelper.cpp, shopHelperPolicy.h,
// shopHelperHotkeyPolicy.h; itself ported from GrizzlyClient's ShopHelper.kt). In a Hypixel Bed Wars item or
// upgrades shop it tints every item you can afford, can turn a left click into the shop's one-click (middle-click)
// purchase, keeps buying an item while you hold left click on it (Frenchify's Fast Buy / Quick Buy Turbo),
// blocks buying gear you already own at that tier or better, and can buy wool / fireballs / golden apples / ender pearls from Quick
// Buy with one letter key.
// category: utility (Stitch: Utility)   implementation: src/logic/utility/shop_helper.cpp
#include "slinky/api.h"
#include "slinky/newmod.h"

extern "C" void shop_helper_on_frame(void *event);
extern "C" void shop_helper_on_toggle(void *event);
extern "C" void shop_helper_on_hud_tick(void *event);
extern "C" void shop_helper_on_hud_render(void *event);
extern "C" void shop_helper_on_world_change(void *event);

// colour setting (W_color / R_key): label, current rgb, remembered rgb (layout of the original colour settings)
struct ShopColorSetting {
    const char *label;
    float r, g, b;
    float saved_r, saved_g, saved_b;
};
static_assert(sizeof(ShopColorSetting) == 0x20, "colour setting");

// Stitch ShopHelperHotkeyPolicy::ValidBindings: letter keys only (client key codes A..Z = 0x1a..0x33); any other key
// is refused by the bind button
static bool shop_helper_letter_key(int key) { return key >= 0x1a && key <= 0x33; }
static const char *const shop_helper_color_modes[2] = {"Currency", "One color"};

// Stitch names / defaults (settings.h SHOP_*, moduleTuning.h "purchase_delay_ms")
extern "C" BoolSetting shop_helper_direct_click = {{}, "Direct purchase click", 0, {}};
extern "C" BoolSetting shop_helper_prevent_duplicates = {{}, "Prevent duplicates", 1, {}};
// Frenchify (FrenchifyGui4.java quickbuyDelayMs = 100, cycleQuickbuyDelay 100..400 in steps of 50)
extern "C" BoolSetting shop_helper_hold_spam = {{}, "Hold to spam buy", 1, {}};
extern "C" NumSetting shop_helper_spam_delay = {{}, "Spam buy delay", "%.0f ms", 50.0f, 0, 50.0f, 400.0f, 100.0f, 0};
extern "C" BoolSetting shop_helper_hotkeys = {{}, "Quick Buy hotkeys", 0, {}};
// key binds (W_key, the module bind button): value = client key code, 0 = none (Stitch SHOP_WoolKey .. = 0)
extern "C" KeySetting shop_helper_wool_key = {{{}, "Wool", "%.0f", 1.0f, 0, 0, 103.0f, 0, 0}, shop_helper_letter_key};
extern "C" KeySetting shop_helper_fireball_key = {{{}, "Fireball", "%.0f", 1.0f, 0, 0, 103.0f, 0, 0}, shop_helper_letter_key};
extern "C" KeySetting shop_helper_golden_apple_key = {{{}, "Golden apple", "%.0f", 1.0f, 0, 0, 103.0f, 0, 0}, shop_helper_letter_key};
extern "C" KeySetting shop_helper_ender_pearl_key = {{{}, "Ender pearl", "%.0f", 1.0f, 0, 0, 103.0f, 0, 0}, shop_helper_letter_key};
extern "C" NumSetting shop_helper_purchase_delay = {{}, "Purchase delay", "%.0f ms", 10.0f, 0, 100.0f, 500.0f, 150.0f, 0};
extern "C" BoolSetting shop_helper_highlight = {{}, "Highlight affordable", 1, {}};
extern "C" EnumSetting shop_helper_highlight_color_mode = {{}, "Highlight color", 2, shop_helper_color_modes, 0, 0, 0, {}};
extern "C" ShopColorSetting shop_helper_highlight_color = {"Color", 0.33f, 0.90f, 0.42f, 0.0f, 0.0f, 0.0f};

static void shop_helper_gui(void *gui, void *window) {
    W_label(gui, window, "Purchase");
    W_bool(window, gui, &shop_helper_direct_click);
    W_bool(window, gui, &shop_helper_prevent_duplicates);
    W_bool(window, gui, &shop_helper_hold_spam);
    if (shop_helper_hold_spam.value) W_slider(window, gui, &shop_helper_spam_delay);
    W_label(gui, window, "Hotkeys");
    W_bool(window, gui, &shop_helper_hotkeys);
    if (shop_helper_hotkeys.value) {
        W_key(window, gui, &shop_helper_wool_key);
        W_key(window, gui, &shop_helper_fireball_key);
        W_key(window, gui, &shop_helper_golden_apple_key);
        W_key(window, gui, &shop_helper_ender_pearl_key);
        W_slider(window, gui, &shop_helper_purchase_delay);
    }
    W_label(gui, window, "Highlight");
    W_bool(window, gui, &shop_helper_highlight);
    if (shop_helper_highlight.value) {
        W_enumw(window, gui, &shop_helper_highlight_color_mode);
        if (shop_helper_highlight_color_mode.value == 1) W_color(window, gui, &shop_helper_highlight_color);
    }
}

static void shop_helper_reg(void *module) {
    R_bool(module, "direct_click", &shop_helper_direct_click);
    R_bool(module, "prevent_duplicates", &shop_helper_prevent_duplicates);
    R_bool(module, "hold_spam_buy", &shop_helper_hold_spam);
    R_num(module, "spam_buy_delay", &shop_helper_spam_delay);
    R_bool(module, "hotkeys", &shop_helper_hotkeys);
    R_num(module, "wool_key", &shop_helper_wool_key.num);   // the key code
    R_num(module, "fireball_key", &shop_helper_fireball_key.num);
    R_num(module, "golden_apple_key", &shop_helper_golden_apple_key.num);
    R_num(module, "ender_pearl_key", &shop_helper_ender_pearl_key.num);
    R_num(module, "purchase_delay", &shop_helper_purchase_delay);
    R_bool(module, "highlight", &shop_helper_highlight);
    R_enum(module, "highlight_color_mode", &shop_helper_highlight_color_mode);
    R_key(module, "highlight_color", &shop_helper_highlight_color);
}

extern "C" ModDesc shop_helper_module = {
    "Shop Helper",
    "Helps you buy in shops.",
    CAT_UTILITY,
    0,
    {},
    {
        {},                                          // 0
        {shop_helper_on_frame, 0},                   // 1  EV_FRAME: Stitch GameThreadUpdate (window read, purchase clicks)
        {}, {}, {},                                  // 2..4
        {shop_helper_on_toggle, 0},                  // 5  EV_TOGGLE: drop the view / pending clicks
        {}, {}, {},                                  // 6..8
        {shop_helper_on_hud_tick, 0},                // 9  EV_HUD_TICK: ask for the overlay while a shop is tinted
        {shop_helper_on_hud_render, 0},              // 10 EV_HUD_RENDER: Stitch RenderOverlay (affordable tint)
        {}, {}, {}, {}, {}, {}, {}, {}, {},          // 11..19
        {shop_helper_on_world_change, 0},            // 20 EV_WORLD_CHANGE: drop the view / pending clicks
    },
    shop_helper_gui,
    shop_helper_reg,
    nullptr,
};
