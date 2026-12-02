// Trajectories — Predicts the trajectory of the item in your hand.
// category: visual   descriptor: 0x2f3df0   settings block: 0x2f3fe8
// functions: gui trajectories_gui, register trajectories_register
// implementation: src/logic/visual/trajectories.cpp
#include "slinky/api.h"
#include "slinky/newmod.h"

// OpenJade fireballs (logic/visual/fireballs_jade.cpp)
extern "C" BoolSetting trajectories_fire_charges = {{}, "Fire charges", 1, {}};
extern "C" BoolSetting trajectories_fireballs = {{}, "Incoming", 1, {}};
extern "C" BoolSetting trajectories_projected_fireball = {{}, "Projected", 1, {}};
extern "C" BoolSetting trajectories_collision_timer = {{}, "Collision timer", 1, {}};
extern "C" BoolSetting trajectories_fireball_highlight = {{}, "Highlight", 1, {}};
// fireball blast radius (Stitch "Explosion Radius" port): the surface of the blocks a large fireball's explosion
// breaks where it lands (vanilla Explosion rays), filled and outlined, firming up over the last 3 s before impact
extern "C" BoolSetting trajectories_blast_radius = {{}, "Blast radius", 1, {}};
extern "C" NumSetting trajectories_blast_power = {{}, "Blast power", "%.1f", 0.1f, 0, 0.5f, 6.0f, 3.0f};
// colour setting (W_color / R_key): label, current rgb, remembered rgb (layout of the original colour settings)
struct BlastColorSetting {
    const char *label;
    float r, g, b;
    float saved_r, saved_g, saved_b;
};
static_assert(sizeof(BlastColorSetting) == 0x20, "colour setting");
// Stitch's default blast colour {1, 0.35, 0.1, 0.45}: rgb here, the alpha is the opacity slider
extern "C" BlastColorSetting trajectories_blast_color = {"Blast color", 1.0f, 0.35f, 0.1f, 0.0f, 0.0f, 0.0f};
extern "C" NumSetting trajectories_blast_opacity = {{}, "Blast opacity", "%.2f", 0.05f, 0, 0.05f, 1.0f, 0.45f};

S(str_main_in_trajectories); // "Main"
S(str_render_when_holding); // "Render when holding"
S(str_line_width_in_trajectories); // "line_width"
S(str_color_hit); // "color_hit"
S(str_color_miss); // "color_miss"
S(str_render_throwables); // "render_throwables"
S(str_render_pearls); // "render_pearls"
S(str_render_bow); // "render_bow"
S(str_render_uncharged_bow); // "render_uncharged_bow"

D(trajectories_line_width_setting); // setting num "line_width"
D(trajectories_color_hit_setting); // setting key "color_hit"
D(trajectories_color_miss_setting); // setting key "color_miss"
D(trajectories_render_bow_setting); // setting bool "render_bow"
D(trajectories_render_bow); // current value of setting "render_bow" (+0x18)
D(trajectories_render_uncharged_bow_setting); // setting bool "render_uncharged_bow"
D(trajectories_render_pearls_setting); // setting bool "render_pearls"
D(trajectories_render_throwables_setting); // setting bool "render_throwables"

extern "C" void trajectories_gui(void *gui, void *window) {
    W_label(gui, window, str_main_in_trajectories);
    W_slider(window, gui, trajectories_line_width_setting);
    W_color(window, gui, trajectories_color_hit_setting);
    W_color(window, gui, trajectories_color_miss_setting);
    W_label(gui, window, str_render_when_holding);
    W_bool(window, gui, trajectories_render_throwables_setting);
    W_bool(window, gui, trajectories_render_pearls_setting);
    W_bool(window, gui, trajectories_render_bow_setting);
    if (*(unsigned char *)trajectories_render_bow == 1)
        W_bool(window, gui, trajectories_render_uncharged_bow_setting);
    W_bool(window, gui, &trajectories_fire_charges);
    W_label(gui, window, "Fireballs");
    W_bool(window, gui, &trajectories_fireballs);
    if (trajectories_fireballs.value) W_bool(window, gui, &trajectories_collision_timer);
    W_bool(window, gui, &trajectories_projected_fireball);
    if (trajectories_fireballs.value || trajectories_projected_fireball.value) W_bool(window, gui, &trajectories_fireball_highlight);
    if (trajectories_fireballs.value || trajectories_fire_charges.value) {
        W_bool(window, gui, &trajectories_blast_radius);
        if (trajectories_blast_radius.value) {
            W_slider(window, gui, &trajectories_blast_power);
            W_color(window, gui, &trajectories_blast_color);
            W_slider(window, gui, &trajectories_blast_opacity);
        }
    }
}

extern "C" void trajectories_register(void *module) {
    R_num(module, str_line_width_in_trajectories, trajectories_line_width_setting);
    R_key(module, str_color_hit, trajectories_color_hit_setting);
    R_key(module, str_color_miss, trajectories_color_miss_setting);
    R_bool(module, str_render_throwables, trajectories_render_throwables_setting);
    R_bool(module, str_render_pearls, trajectories_render_pearls_setting);
    R_bool(module, str_render_bow, trajectories_render_bow_setting);
    R_bool(module, str_render_uncharged_bow, trajectories_render_uncharged_bow_setting);
    R_bool(module, "render_fire_charges", &trajectories_fire_charges);
    R_bool(module, "render_fireballs", &trajectories_fireballs);
    R_bool(module, "collision_timer", &trajectories_collision_timer);
    R_bool(module, "fireball_highlight", &trajectories_fireball_highlight);
    R_bool(module, "projected_fireball", &trajectories_projected_fireball);
    R_bool(module, "blast_radius", &trajectories_blast_radius);
    R_num(module, "blast_power", &trajectories_blast_power);
    R_key(module, "blast_color", &trajectories_blast_color);
    R_num(module, "blast_opacity", &trajectories_blast_opacity);
}
