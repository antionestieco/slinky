// Capes - port of OpenJade's Cape (jade/client/module/render/Cape.java): wear one of Jade's capes (Heart's frames
// are animated) or your own PNG (%USERPROFILE%\.slinky\cape.png).
// Seen by you only (third person, inventory). Clients draw your cape from your player-list entry
// (NetworkPlayerInfo.locationCape) when you have no client cape on, so the logic sets that field every tick.
// category: visual   implementation: src/logic/visual/capes.cpp   textures: src/logic/visual/capes_data.inc
#include "slinky/api.h"
#include "slinky/newmod.h"

extern "C" void capes_on_late_tick(void *event);
extern "C" void capes_on_toggle(void *event);
extern "C" void capes_on_shutdown(void *event);

// tools/capes/gen_capes.py order (capes.txt), then your own file
static const char *const capes_names[] = {"2011 Minecon", "2012 Minecon", "2013 Minecon", "2015 Minecon", "2016 Minecon", "Black", "Cobalt", "Duck", "Heart",
                                          "MCC", "MCE", "Realms", "Custom"};
extern "C" const int capes_name_count = sizeof capes_names / sizeof capes_names[0];
extern "C" EnumSetting capes_cape = {{}, "Cape", sizeof capes_names / sizeof capes_names[0], capes_names, 8, 0, 0, {}};   // Heart

static void capes_gui(void *gui, void *window) {
    W_enumw(window, gui, &capes_cape);
}

static void capes_reg(void *module) {
    R_enum(module, "cape", &capes_cape);
}

extern "C" ModDesc capes_module = {
    "Capes",
    "Wear a cape that only you can see.",
    CAT_VISUAL,
    0,
    {},
    {
        {}, {}, {}, {}, {},                           // 0..4
        {capes_on_toggle, 0},                         // 5  EV_TOGGLE: put your own cape back when turned off
        {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, // 6..17
        {capes_on_late_tick, 0},                      // 18 EV_LATE_TICK: load the textures, set the cape
        {},                                           // 19
        {},                                           // 20
        {}, {}, {}, {}, {},                           // 21..25
        {capes_on_shutdown, 0},                       // 26 EV_SHUTDOWN: put your own cape back, free the textures
    },
    capes_gui,
    capes_reg,
    nullptr,
};
