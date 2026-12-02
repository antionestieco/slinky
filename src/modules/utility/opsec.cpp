// Opsec - OpenJade's Opsec (jade/client/module/minigames/Opsec.java + module/minigames/opsec/*, common/OpsecStore*,
// common/QuickBuyLayout, gui/QuickBuyItems), ported with two owner changes:
//   * no Hypixel API: the "true" Quick Buy comes from the editor below (21 slots, 3 rows of 7 = Jade's
//     QuickBuyGridUtils 7x3 grid), not from a fetched player profile (Jade's QuickBuyCopyScreen).
//   * Setup uses the editor's layout directly (Jade's "Copy" path; the "Larp" path needed another player's API data).
// category: utility (Jade: minigames)   implementation: src/logic/utility/opsec.cpp
#include "slinky/api.h"
#include "slinky/newmod.h"
#include "slinky/gui_state.h"

extern "C" void opsec_on_frame(void *event);
extern "C" void opsec_on_packet_in(void *event);
extern "C" void opsec_on_toggle(void *event);
extern "C" void opsec_on_render_2d(void *event);
extern "C" void opsec_on_hud_tick(void *event);
extern "C" void opsec_on_hud_render(void *event);
extern "C" void opsec_on_late_tick(void *event);
extern "C" void opsec_on_shutdown(void *event);
extern "C" void opsec_request_setup();          // logic: Jade's Setup button (runs on the next tick)
extern "C" void opsec_request_reset();          // logic: Reset button - write the editor layout back as the real Quick Buy
extern "C" const char *opsec_status_text();     // logic: setup progress, "" when idle
// logic: Accounts (one true Quick Buy per Minecraft account; the grid shows the logged-in account's)
extern "C" volatile unsigned char opsec_editor_edited;          // a grid pick: saved to the logged-in account
extern "C" int opsec_account_count();
extern "C" const char *opsec_account_label(int i, int *current);
extern "C" int opsec_current_account_state();                   // 0 unreadable, 1 not added, 2 added
extern "C" void opsec_request_add_account();
extern "C" void opsec_request_remove_account(int i);

// ------------------------------------------------------------------------------------------------------------
// catalogue: every Hypixel Bed Wars shop item. ids = the shop's ExtraAttributes.databaseName (Jade ItemNames /
// QuickBuyItems / QuickBuyLayout); index 0 = Empty. Full names = Jade formatSkyblockName except the owner's names
// (Pickaxe / Axe for the tiered tools, Knockback Stick). "bow_(power_i)" is not in Jade: same naming as
// "bow_(power_i__punch_i)" (a wrong id is caught by Setup's live-catalogue check).
// ------------------------------------------------------------------------------------------------------------
extern "C" const char *const opsec_catalogue_ids[] = {
    "",
    "wool", "hardened_clay", "blast-proof_glass", "end_stone", "ladder", "wood", "obsidian", "packed_ice",
    "stone_sword", "iron_sword", "diamond_sword", "stick_(knockback_i)",
    "chainmail_boots", "iron_boots", "diamond_boots", "shears", "wooden_pickaxe", "wooden_axe",
    "arrow", "bow", "bow_(power_i)", "bow_(power_i__punch_i)",
    "speed_ii_potion_(45_seconds)", "jump_v_potion_(45_seconds)", "invisibility_potion_(30_seconds)",
    "golden_apple", "bedbug", "dream_defender", "fireball", "tnt", "ender_pearl", "water_bucket", "bridge_egg",
    "magic_milk", "sponge", "compact_pop-up_tower",
};
static const char *const opsec_catalogue_names[] = {
    "Empty",
    "Wool", "Hardened Clay", "Blast-Proof Glass", "End Stone", "Ladder", "Oak Wood Planks", "Obsidian", "Packed Ice",
    "Stone Sword", "Iron Sword", "Diamond Sword", "Knockback Stick",
    "Chainmail Armor", "Iron Armor", "Diamond Armor", "Shears", "Pickaxe", "Axe",
    "Arrow", "Bow", "Bow (Power I)", "Bow (Power I, Punch I)",
    "Speed II Potion", "Jump V Potion", "Invisibility Potion",
    "Golden Apple", "Bedbug", "Dream Defender", "Fireball", "TNT", "Ender Pearl", "Water Bucket", "Bridge Egg",
    "Magic Milk", "Sponge", "Compact Pop-up Tower",
};
static const char *const opsec_catalogue_short[] = {
    "-",
    "Wool", "Clay", "Glass", "Endst", "Ladder", "Wood", "Obby", "Ice",
    "S.Swd", "I.Swd", "D.Swd", "KB",
    "Chain", "I.Arm", "D.Arm", "Shears", "Pick", "Axe",
    "Arrow", "Bow", "Bow P", "Bow PP",
    "Speed", "Jump", "Invis",
    "Gap", "Bug", "Golem", "FB", "TNT", "Pearl", "Water", "Egg",
    "Milk", "Sponge", "Tower",
};
// cell tint per shop tab: 0 none, 1 blocks, 2 melee, 3 armor/tools, 4 ranged, 5 potions, 6 utility
static const unsigned char opsec_catalogue_group[] = {
    0,
    1, 1, 1, 1, 1, 1, 1, 1,
    2, 2, 2, 2,
    3, 3, 3, 3, 3, 3,
    4, 4, 4, 4,
    5, 5, 5,
    6, 6, 6, 6, 6, 6, 6, 6,
    6, 6, 6,
};
#define OPSEC_CAT_N (sizeof opsec_catalogue_names / sizeof opsec_catalogue_names[0])
static_assert(sizeof opsec_catalogue_ids / sizeof opsec_catalogue_ids[0] == OPSEC_CAT_N, "catalogue ids");
static_assert(sizeof opsec_catalogue_short / sizeof opsec_catalogue_short[0] == OPSEC_CAT_N, "catalogue short");
static_assert(sizeof opsec_catalogue_group == OPSEC_CAT_N, "catalogue group");
extern "C" const unsigned long long opsec_catalogue_count = OPSEC_CAT_N;

// ------------------------------------------------------------------------------------------------------------
// settings (Jade names / ranges / defaults)
// ------------------------------------------------------------------------------------------------------------
extern "C" BoolSetting opsec_anti_quickbuy_identify = {{}, "Anti Quickbuy Identify", 1, {}};
extern "C" BoolSetting opsec_anti_ping_identify = {{}, "Anti Ping Identify", 0, {}};
extern "C" NumSetting opsec_ping_boost = {{}, "Ping Boost", "%.0f ms", 50.0f, 0, 50.0f, 1000.0f, 100.0f, 0};

// the true Quick Buy: one catalogue choice per slot, saved by item name (R_enum / visit_choice_setting)
#define QB_SLOT(n) {{}, "Slot " #n, (long long)OPSEC_CAT_N, opsec_catalogue_names, 0, 0, 0, {}}
extern "C" EnumSetting opsec_quickbuy_slots[21] = {
    QB_SLOT(1), QB_SLOT(2), QB_SLOT(3), QB_SLOT(4), QB_SLOT(5), QB_SLOT(6), QB_SLOT(7),
    QB_SLOT(8), QB_SLOT(9), QB_SLOT(10), QB_SLOT(11), QB_SLOT(12), QB_SLOT(13), QB_SLOT(14),
    QB_SLOT(15), QB_SLOT(16), QB_SLOT(17), QB_SLOT(18), QB_SLOT(19), QB_SLOT(20), QB_SLOT(21),
};
#undef QB_SLOT
static const char *const opsec_slot_keys[21] = {
    "quickbuy_1", "quickbuy_2", "quickbuy_3", "quickbuy_4", "quickbuy_5", "quickbuy_6", "quickbuy_7",
    "quickbuy_8", "quickbuy_9", "quickbuy_10", "quickbuy_11", "quickbuy_12", "quickbuy_13", "quickbuy_14",
    "quickbuy_15", "quickbuy_16", "quickbuy_17", "quickbuy_18", "quickbuy_19", "quickbuy_20", "quickbuy_21",
};

// ------------------------------------------------------------------------------------------------------------
// Quick Buy editor widget: 3 x 7 cells (the shop's grid); a click opens the client's searchable item list
// (open_list_popup, as W_enumw's long lists), the hovered cell's full name shows under the grid.
// ------------------------------------------------------------------------------------------------------------
struct OqRect { float x, y, w, h; };
struct OqColor { float r, g, b, a; };
struct OqWindow { void *nvg; double t; };
FN(OqRect, add_cell, (void *gui, float h));
FN(float, draw_text, (void *window, OqRect r, int align, int col, const char *text));
FN(void, nvg_FontSize, (void *nvg, float size));
FN(void, nvg_FillColor, (void *nvg, OqColor col));
FN(void, nvg_StrokeColor, (void *nvg, OqColor col));
FN(void, nvg_StrokeWidth, (void *nvg, float w));
FN(void, draw_rect_rounded, (void *window, const OqRect *r, float round));
FN(void, draw_rect_stroked, (void *window, const OqRect *r, float round));
FN(bool, mouse_over_rect_r, (GuiState *gui, const OqRect *r));
FN(bool, clicked_inside_r_frame, (GuiState *gui, OqRect r));
FN(void, open_list_popup, (GuiState *gui, const char *title, void *context, void *filter, void *pick, const char *const *items,
                           unsigned long long n));
FN(void, text_filter_alnum, (char *buf, char character));
FN(bool, draw_icon_button, (GuiState *gui, void *window, const char *text, bool selectable, const OqRect *rect));
FN(void, set_profile_dirty, (unsigned char v));
extern "C" const float gui_label_text_grey_level, font_size_15_in_gui_text;
extern "C" const float colour_level_0_25098_in_gui_controls_a, stroke_width_2_in_gui_controls_a, corner_radius_10_in_gui_controls_a,
    colour_level_1_in_gui_controls_a, colour_level_0_866667_in_gui_controls_a, colour_level_0_6_in_gui_controls;   // gui_controls.cpp (dropdown)

// list popup pick: (context, index into the list, picked name)
static void opsec_pick(void *context, unsigned long long idx, const char *name) {
    if (!context || !name || idx >= OPSEC_CAT_N) return;
    *(int *)context = (int)idx;
    set_profile_dirty(1);
    opsec_editor_edited = 1;
}

static OqColor group_tint(int g) {
    switch (g) {
    case 1: return OqColor{0.80f, 0.62f, 0.38f, 1.0f};
    case 2: return OqColor{0.90f, 0.40f, 0.40f, 1.0f};
    case 3: return OqColor{0.45f, 0.65f, 0.95f, 1.0f};
    case 4: return OqColor{0.45f, 0.85f, 0.50f, 1.0f};
    case 5: return OqColor{0.75f, 0.50f, 0.95f, 1.0f};
    case 6: return OqColor{0.95f, 0.75f, 0.35f, 1.0f};
    default: return OqColor{0.30f, 0.30f, 0.30f, 1.0f};
    }
}

static void opsec_quickbuy_grid(void *guip, void *window) {
    GuiState *gui = (GuiState *)guip;
    void *nvg = ((OqWindow *)window)->nvg;
    const float gap = 4.0f, cell_h = 26.0f;
    OqRect r = add_cell(gui, cell_h * 3.0f + gap * 2.0f);
    float cell_w = (r.w - gap * 6.0f) / 7.0f;
    if (cell_w < 8.0f) return;
    float font = cell_w / 3.6f;
    if (font > 13.0f) font = 13.0f;
    if (font < 8.0f) font = 8.0f;
    int hovered = -1;
    for (int i = 0; i < 21; i++) {
        EnumSetting &s = opsec_quickbuy_slots[i];
        int v = (s.value >= 0 && (unsigned long long)s.value < OPSEC_CAT_N) ? s.value : 0;
        OqRect c = {r.x + (float)(i % 7) * (cell_w + gap), r.y + (float)(i / 7) * (cell_h + gap), cell_w, cell_h};
        bool hov = mouse_over_rect_r(gui, &c);
        if (hov) hovered = i;
        // the client's dropdown box (Inventory Manager's slot rows, draw_dropdown_row): 2 px grey outline, 10 px
        // rounding, accent outline on hover; a thin tint dot marks the shop tab
        float ol = colour_level_0_25098_in_gui_controls_a;
        nvg_StrokeColor(nvg, hov ? OqColor{gui->accent_color.r, gui->accent_color.g, gui->accent_color.b, 1.0f}
                                 : OqColor{ol, ol, ol, 1.0f});
        nvg_StrokeWidth(nvg, stroke_width_2_in_gui_controls_a);
        draw_rect_stroked(window, &c, cell_h * 0.5f < corner_radius_10_in_gui_controls_a ? cell_h * 0.5f : corner_radius_10_in_gui_controls_a);
        if (v) {
            OqColor tint = group_tint(opsec_catalogue_group[v]);
            OqRect dot = {c.x + c.w * 0.5f - 6.0f, c.y + c.h - 5.0f, 12.0f, 2.0f};
            nvg_FillColor(nvg, tint);
            draw_rect_rounded(window, &dot, 1.0f);
        }
        float tk = v ? (hov ? colour_level_1_in_gui_controls_a : colour_level_0_866667_in_gui_controls_a) : colour_level_0_6_in_gui_controls;
        nvg_FillColor(nvg, OqColor{tk, tk, tk, 1.0f});
        nvg_FontSize(nvg, font);
        draw_text(window, c, 1, 0, opsec_catalogue_short[v]);
        if (clicked_inside_r_frame(gui, c))
            open_list_popup(gui, "Pick item", &s.value, (void *)text_filter_alnum,
                            (void *)opsec_pick, opsec_catalogue_names, OPSEC_CAT_N);
    }
    // hovered cell: its slot and full item name
    OqRect line = add_cell(gui, 16.0f);
    if (hovered >= 0) {
        static char text[64];
        int v = opsec_quickbuy_slots[hovered].value;
        if (v < 0 || (unsigned long long)v >= OPSEC_CAT_N) v = 0;
        const char *name = opsec_catalogue_names[v];
        int n = 0;
        const char *pre = "Slot ";
        while (*pre) text[n++] = *pre++;
        int num = hovered + 1;
        if (num >= 10) text[n++] = (char)('0' + num / 10);
        text[n++] = (char)('0' + num % 10);
        text[n++] = ':';
        text[n++] = ' ';
        while (*name && n < (int)sizeof text - 1) text[n++] = *name++;
        text[n] = 0;
        float g = gui_label_text_grey_level;
        nvg_FillColor(nvg, OqColor{g, g, g, 1.0f});
        nvg_FontSize(nvg, 12.0f);
        draw_text(window, line, 0, 0, text);
    }
}

static void opsec_gui(void *gui, void *window) {
    W_bool(window, gui, &opsec_anti_quickbuy_identify);
    W_bool(window, gui, &opsec_anti_ping_identify);
    if (opsec_anti_ping_identify.value) W_slider(window, gui, &opsec_ping_boost);   // Jade guiUpdate: visible with Anti Ping
    W_label(gui, window, "Quick Buy");
    opsec_quickbuy_grid(gui, window);
    OqRect b = add_cell(gui, 22.0f);
    const char *status = opsec_status_text();
    bool busy = status && status[0];
    if (draw_icon_button((GuiState *)gui, window, busy ? status : "Setup", !busy, &b)) opsec_request_setup();
    if (!busy) {
        OqRect rb = add_cell(gui, 22.0f);
        if (draw_icon_button((GuiState *)gui, window, "Reset to my setup", true, &rb)) opsec_request_reset();
    }
    // Accounts: every added account keeps its own Quick Buy; the grid above is the logged-in account's
    W_label(gui, window, "Accounts");
    void *nvg = ((OqWindow *)window)->nvg;
    int n = opsec_account_count();
    for (int i = 0; i < n; i++) {
        int current = 0;
        const char *name = opsec_account_label(i, &current);
        static char text[72];
        int k = 0;
        while (*name && k < 47) text[k++] = *name++;
        const char *tag = current ? "  (this account)" : "";
        while (*tag && k < (int)sizeof text - 1) text[k++] = *tag++;
        text[k] = 0;
        OqRect row = add_cell(gui, 22.0f);
        const float bw = 64.0f;
        OqRect lr = {row.x, row.y, row.w - bw - 4.0f, row.h};
        OqRect br = {row.x + row.w - bw, row.y, bw, row.h};
        float tk = current ? colour_level_1_in_gui_controls_a : colour_level_0_866667_in_gui_controls_a;
        nvg_FillColor(nvg, OqColor{tk, tk, tk, 1.0f});
        nvg_FontSize(nvg, 13.0f);
        draw_text(window, lr, 0, 0, text);
        if (!busy && draw_icon_button((GuiState *)gui, window, "Remove", true, &br)) opsec_request_remove_account(i);
    }
    int state = opsec_current_account_state();
    if (state == 1 && !busy) {
        OqRect ab = add_cell(gui, 22.0f);
        if (draw_icon_button((GuiState *)gui, window, "Add current account", true, &ab)) opsec_request_add_account();
    } else if (state == 0 || n == 0) {
        OqRect line = add_cell(gui, 16.0f);
        float g = gui_label_text_grey_level;
        nvg_FillColor(nvg, OqColor{g, g, g, 1.0f});
        nvg_FontSize(nvg, 12.0f);
        draw_text(window, line, 0, 0, state == 0 ? "Turn on the module to save this account's Quick Buy." : "No accounts yet.");
    }
}

static void opsec_reg(void *module) {
    R_bool(module, "anti_quickbuy_identify", &opsec_anti_quickbuy_identify);
    R_bool(module, "anti_ping_identify", &opsec_anti_ping_identify);
    R_num(module, "ping_boost", &opsec_ping_boost);
    for (int i = 0; i < 21; i++) R_enum(module, opsec_slot_keys[i], &opsec_quickbuy_slots[i]);
}

extern "C" ModDesc opsec_module = {
    "Opsec",
    "Hides your quick buy and ping.",
    CAT_UTILITY,
    0,
    {},
    {
        {},                                          // 0
        {opsec_on_frame, 0x40000000},                // 1  EV_FRAME: put the real shop stacks back (before Shop Helper reads), run a redirected click
        // 2 EV_PACKET_RECEIVED (netty): Anti Ping Identify takes S00PacketKeepAlive out and answers it Ping Boost ms
        // later on the game thread. Runs after Ping Fix (-1000, which passes keepalives straight through) so the hold
        // is the final verdict, and before Stasis (-100000), which leaves a taken packet alone. Nothing else is held.
        {opsec_on_packet_in, -50000},
        {},                                          // 3  EV_PACKET_SENT: not used (outbound packets are never held)
        {},                                          // 4
        {opsec_on_toggle, 0},                        // 5  EV_TOGGLE: Jade onEnable / onDisable
        {},                                          // 6
        {opsec_on_render_2d, 0},                     // 7  EV_RENDER_2D: before the GUI draws: show the true layout
        {},                                          // 8
        {opsec_on_hud_tick, 0},                      // 9  EV_HUD_TICK: overlay while Setup runs
        {opsec_on_hud_render, 0},                    // 10 EV_HUD_RENDER: Jade drawQuickBuySetupText
        {}, {}, {}, {}, {}, {}, {},                  // 11..17
        {opsec_on_late_tick, 0},                     // 18 EV_LATE_TICK: Jade onTickEnd(END): setup step, ping gate
        {}, {}, {}, {}, {}, {}, {},                  // 19..25
        {opsec_on_shutdown, 0},                      // 26 EV_SHUTDOWN: answer every held keepalive
    },
    opsec_gui,
    opsec_reg,
    nullptr,
};
