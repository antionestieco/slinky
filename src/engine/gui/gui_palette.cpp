// Default-look colour palettes: the Default palette (today's exact colours) and the Stitch themes.
// Theme selection lives in aero_theme.cpp (gui_theme_setting, aero_scope_enter); this file only holds the tables.
#include "slinky/gui_palette.h"

#define G(v) {v, v, v, 1.0f}
// The dim over the game behind the GUI. Every theme keeps the Default look's dark dim (48/255 grey, drawn at 75 %):
// a theme's own background colour made light themes flash a white screen when the GUI opened.
#define GUI_DEFAULT_BACKDROP G(0.1882352977991104f)
// The Default look's colours, bit-identical to the rdata constants and nvgRGBA bytes the look used before tokens:
// 0.0784313753247261 = 20/255, 0.1882352977991104 = 48/255, 0.250980406999588 = 64/255, 0.3137255012989044 = 80/255,
// 0.6000000238418579 = 153/255, 0.7333333492279053 = 187/255, 0.8666666746139526 = 221/255.
static const GuiPalette default_palette = {
    GUI_DEFAULT_BACKDROP,                                                     // backdrop  (gui_card_header_grey_level)
    G(0.0784313753247261f),                                                   // panel     (gui_panel_grey_level)
    G(0.0784313753247261f),                                                   // card      (gui_card_background_grey_level)
    G(0.0784313753247261f),                                                   // popup     (colour_level_0_0784314_in_gui_popups)
    G(0.250980406999588f),                                                    // control   (gui_toggle_idle_grey_level ...)
    G(0.3137255012989044f),                                                   // control_hover
    G(0.250980406999588f),                                                    // chip      (gui_tab_highlight_grey_level ...)
    G(0.3137255012989044f),                                                   // chip_hover (gui_text_hover_grey_level)
    G(0.250980406999588f),                                                    // border    (colour_level_0_25098)
    G(0.0784313753247261f),                                                   // knob      (gui_text_background_grey_level)
    G(0.8666666746139526f),                                                   // text      (colour_level_0_866667)
    G(1.0f),                                                                  // text_bright
    G(0.6000000238418579f),                                                   // muted     (colour_level_0_6)
    G(0.7333333492279053f),                                                   // muted_hover (colour_level_0_733333)
    {0.8666666746139526f, 0.27843138575553894f, 0.27843138575553894f, 1.0f},  // danger
    {0.9333333373069763f, 0.3450980484485626f, 0.3450980484485626f, 1.0f},    // danger_hover
    G(1.0f),                                                                  // on_danger
    {20 / 255.0f, 20 / 255.0f, 20 / 255.0f, 245 / 255.0f},                    // search_bg    nvgRGBA(20,20,20,245)
    {220 / 255.0f, 220 / 255.0f, 220 / 255.0f, 1.0f},                         // search_ink   nvgRGB(220,220,220)
    {1.0f, 1.0f, 1.0f, 95 / 255.0f},                                          // search_focus nvgRGBA(255,255,255,95)
    {1.0f, 1.0f, 1.0f, 65 / 255.0f},                                          // selection    nvgRGBA(255,255,255,65)
    G(0.7f),                                                                  // clear_ink    grey12(.7f)
    {20 / 255.0f, 31 / 255.0f, 46 / 255.0f, 1.0f},                            // field_bg     nvgRGBA(20,31,46,255)
    {224 / 255.0f, 235 / 255.0f, 1.0f, 1.0f},                                 // field_text   nvgRGB(224,235,255)
    {0.08f, 0.12f, 0.18f, 1.0f},                                              // text_field_bg
    {0.88f, 0.92f, 1.0f, 1.0f},                                               // text_field_text
    G(1.0f),                                                                  // icon (untinted)
    false, {0, 0, 0, 0},
};

static const GuiPalette stitch_palettes[] = {
#include "gui_palettes.inl"
};
#undef GUI_DEFAULT_BACKDROP
#undef G
static_assert(sizeof(stitch_palettes) / sizeof(stitch_palettes[0]) == GUI_PALETTE_COUNT, "palette table and names differ");

extern "C" int gui_palette_index();   // aero_theme.cpp: the active Stitch theme, or -1
extern "C" const GuiPalette *gui_palette_at(int i) { return i >= 0 && i < GUI_PALETTE_COUNT ? &stitch_palettes[i] : nullptr; }
extern "C" const GuiPalette *gui_palette() {
    const GuiPalette *p = gui_palette_at(gui_palette_index());
    return p ? p : &default_palette;
}
extern "C" const GuiPalette *gui_palette_default() { return &default_palette; }
extern "C" bool gui_palette_themed() { return gui_palette_at(gui_palette_index()) != nullptr; }
// string_setting.cpp reaches the palette through this name (a fallback alias keeps its standalone test linking).
extern "C" const GuiPalette *string_setting_palette() { return gui_palette(); }
