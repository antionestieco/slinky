#pragma once
// Colour tokens of the Default ClickGUI look. Every Default-look colour site reads gui_palette(); the Default palette holds
// the exact values the look always drew, the Stitch themes (Theme dropdown, after the built-in looks) recolour the same
// shapes. The Frutiger Aero look never reads it. Palettes are constant-initialised (no CRT, no static constructors).
#include "slinky/gui_state.h"
#include "slinky/gui_palette_names.h"

struct GuiPalette {
    GuiColor backdrop;        // dim over the game behind the GUI (drawn at 75 %)
    GuiColor panel;           // tab bar
    GuiColor card;            // module cards, profile rows
    GuiColor popup;           // modal popups
    GuiColor control;         // switch track (off), slider tracks
    GuiColor control_hover;   // the same, hovered; hovered swatch outlines
    GuiColor chip;            // selected tab, expander box, toast, icon buttons
    GuiColor chip_hover;      // expander box, hovered
    GuiColor border;          // outlines and dividers
    GuiColor knob;            // switch knob
    GuiColor text;            // names, labels, values
    GuiColor text_bright;     // hovered text, typed text
    GuiColor muted;           // descriptions, section labels, unbound keys
    GuiColor muted_hover;     // the same, hovered
    GuiColor danger;          // "Unload" tab, confirm button
    GuiColor danger_hover;    // the same hovered, remove crosses
    GuiColor on_danger;       // label on the confirm button
    GuiColor search_bg;       // module search field (with its alpha)
    GuiColor search_ink;      // search text, icon and caret
    GuiColor search_focus;    // focused search outline (with its alpha)
    GuiColor selection;       // selected search text (with its alpha)
    GuiColor clear_ink;       // search "Clear"
    GuiColor field_bg;        // string setting field
    GuiColor field_text;
    GuiColor text_field_bg;   // text setting field
    GuiColor text_field_text;
    GuiColor icon;            // tint of the profile icons (white = untinted)
    bool owns_accent;         // the theme sets the accent while the GUI draws (the saved accent setting is untouched)
    GuiColor accent;
};

extern "C" const GuiPalette *gui_palette();          // the active theme's palette (the Default palette outside a theme)
extern "C" bool gui_palette_themed();                // a Stitch theme is active (not the Default palette)
extern "C" const GuiPalette *gui_palette_at(int i);  // table entry i (0 .. GUI_PALETTE_COUNT - 1), or null
extern "C" const GuiPalette *gui_palette_default();  // the Default palette, whatever theme is active

// Theme picker (the list popup of GUI > Theme): `items` is the popup's option list. gui_theme_preview fills the
// swatches of option i (its accent, panel and text colours: its own palette, not the active theme's) and whether it is
// a light theme (panel brighter than text); false when `items` is not the Theme setting's list.
extern "C" bool gui_theme_list(const void *items);
extern "C" bool gui_theme_preview(const void *items, unsigned long long i, GuiColor swatch[3], bool *light);
extern "C" bool popup_theme_list_open(GuiState *gui);   // gui_popups.cpp: the open popup is the Theme picker
