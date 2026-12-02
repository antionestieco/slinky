// Building blocks for modules added after the original 66 (OpenJade / Stitch ports).
// A new module is plain C++: one ModDesc, its settings, and its handlers. List the descriptor in
// src/engine/jni/extra_modules.cpp and the module manager, GUI, settings file and profiles pick it up like
// any original module.
#pragma once
#include "slinky/engine.h"
#include "slinky/jids.h"
#include "slinky/jcall.h"

// ---- module descriptor (0x210 bytes, same layout as the original .data descriptors) ----
enum ModCategory { CAT_COMBAT = 0, CAT_MOVE = 1, CAT_VISUAL = 2, CAT_BLOCK = 3, CAT_UTILITY = 4 };
// Event slots (descriptor +0x48 + 16 * slot). Names come from the handlers the original modules put there.
enum ModEvent {
    EV_TICK = 0,              // client tick (Hook: +0x08 Ctx*)
    EV_FRAME = 1,             // every rendered frame
    EV_PACKET_RECEIVED = 2,   // inbound packet (see blink_on_packet_received / velocity_packet_hook_watch)
    EV_PACKET_SENT = 3,       // outbound packet (see blink_on_packet_sent / criticals_on_packet_sent)
    EV_INPUT = 4,             // key / mouse input
    EV_TOGGLE = 5,            // a module was enabled / disabled (ToggleEvent: +0x10 descriptor, +0x18 on)
    EV_RENDER_WORLD = 6,      // 3D world render
    EV_RENDER_2D = 7,         // 2D overlay render
    EV_REACH_QUERY = 8,
    EV_HUD_TICK = 9,
    EV_HUD_RENDER = 10,
    EV_PROFILE = 11,
    EV_ERROR = 12,
    EV_ROTATION = 13,         // rotation override (aim_assist_on_rotation_update, clutch_rotation_override_flag)
    EV_ATTACK = 14,
    EV_ATTACK_POST = 15,
    EV_PLACE_TICK = 16,       // block_in_tick_while_placing
    EV_PLAYER_UPDATE = 17,    // onUpdate of the local player (sprint_on_player_update)
    EV_LATE_TICK = 18,        // end of tick (aim_assist_tick, clutch_on_late_tick, fast_mine_on_late_tick)
    EV_FRIEND = 19,
    EV_WORLD_CHANGE = 20,
    EV_MOVEMENT_INPUT = 21,   // MovementInput update (sprint/strafe/no_slow_on_movement_input)
    EV_MOVE_FLYING = 22,      // moveFlying (strafe_on_move_flying)
    EV_GUI_SCREEN = 23,
    EV_OVERLAY_UNLOAD = 24,
    EV_INVENTORY_TICK = 25,
    EV_SHUTDOWN = 26,
};
typedef void (*ModHandler)(void *event);
struct ModSlot { ModHandler f; long long priority; };   // handlers of one event run by descending priority
struct ModDesc {
    const char *name;           // +0x00 shown in the GUI, key in the settings file
    const char *description;    // +0x08
    unsigned category;          // +0x10 ModCategory
    unsigned char enabled;      // +0x14 written by the manager
    char runtime_15[0x33];      // +0x15 written at run time (bind, ...): leave zero
    ModSlot slot[27];           // +0x48 ModEvent
    void (*gui)(void *gui, void *window);   // +0x1f8 draws the settings page (W_* calls)
    void (*reg)(void *module);              // +0x200 registers settings for save/load (R_* calls)
    void (*status)(void *self);             // +0x208 optional suffix in the mod overlay (log_fmt)
};
static_assert(sizeof(ModDesc) == 0x210, "descriptor layout");

// ---- settings (layouts of the original .data settings) ----
// first bytes are run-time state owned by the GUI/registry: leave zero
struct NumSetting {          // W_slider / R_num
    char runtime[16];
    const char *label;       // +0x10 GUI label
    const char *fmt;         // +0x18 printf format of the shown value, e.g. "%.1f", "%.0f ms"
    float step;              // +0x20 slider step (0 = continuous)
    float display_mult;      // +0x24 shown value = value * mult (0 = shown as is); e.g. 50 shows ticks as ms
    float min, max;          // +0x28 / +0x2c
    float value;             // +0x30 current value (read this in the logic)
    int padding_34;
};
static_assert(sizeof(NumSetting) == 0x38, "num setting");
struct BoolSetting {         // W_bool / R_bool
    char runtime[16];
    const char *label;       // +0x10
    unsigned char value;     // +0x18
    char padding_19[7];
};
static_assert(sizeof(BoolSetting) == 0x20, "bool setting");
struct EnumSetting {         // W_enumw / R_enum
    char runtime[24];
    const char *label;       // +0x18
    long long count;         // +0x20 number of options
    const char *const *options;   // +0x28 option labels
    int value;               // +0x30 selected index
    int saved;               // +0x34 default / fallback (visit_choice_setting "remember"): leave zero
    unsigned char optional;  // +0x38 widget_enum: 1 adds a "none" entry; leave zero
    char padding_39[7];
};
static_assert(sizeof(EnumSetting) == 0x40, "enum setting");   // as the original .data enums (value + saved + optional)
struct RangeSetting {        // W_range / R_rng
    char runtime[24];
    const char *label;       // +0x18
    const char *fmt_single;  // +0x20 format when low == high, e.g. "%.1f blocks"
    const char *fmt_pair;    // +0x28 format of "low - high", e.g. "%.1f - %.1f blocks"
    float step, display_mult, min, max;   // +0x30 .. +0x3c
    float low, high;         // +0x40 / +0x44 current values
    float saved_low, saved_high;   // +0x48 / +0x4c default / fallback (visit_range_setting "remember"): leave zero
};
static_assert(sizeof(RangeSetting) == 0x50, "range setting");

// ---- key-bind setting: the module bind button (draw_module_description) for a key a module stores itself ----
// Looks and behaves like a module's bind: shows the key name, click it -> "PRESS A KEY...", the next key sets it,
// Escape or a left click clears it. While it listens the ClickGUI owns the keyboard, so the key toggles no module.
// Save it with R_num(module, "name", &setting.num): num.value is the client key code (0 = none), num.min/max bound
// a loaded value (0 .. 0x67 covers every key name).
struct KeySetting {
    NumSetting num;              // label in num.label; value = client key code
    bool (*accept)(int key);     // optional filter: false rejects the key (capture ends, the bind stays); 0 = any key
};
extern "C" void W_key(void *window, void *gui, KeySetting *setting);   // src/engine/jni/extra_modules.cpp

// ---- Java members the original ID table does not have ----
// Resolved on first use through the game's class loader and cached for the rest of the session.
// Pass the name per mapping as {obfuscated (Badlion/vanilla 1.8.9 notch), MCP, SRG}; JIds::names picks one
// (class names: SRG uses the MCP name). Returns 0 when the member does not exist: callers must treat 0 as
// "feature unavailable" and skip (the null-safe JNI table also makes calls with a 0 ID do nothing).
struct ExtName { const char *obf, *mcp, *srg; };
extern "C" jclass ext_class(Jvm *jvm, jclass *cache, ExtName name);                     // "a/b/C" form
extern "C" jfieldID ext_field(Jvm *jvm, jfieldID *cache, jclass cls, ExtName name, ExtName sig, bool is_static);
extern "C" jmethodID ext_method(Jvm *jvm, jmethodID *cache, jclass cls, ExtName name, ExtName sig, bool is_static);
