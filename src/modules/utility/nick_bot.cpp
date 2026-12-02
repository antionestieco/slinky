// Nick Bot - port of OpenJade's Nick Bot (jade/client/module/other/NickBot.java): on Hypixel, asks for random
// nicks (/nick help setrandom) until one matches what you want, then claims it (/nick actuallyset).
// Custom rules: %USERPROFILE%\.slinky\nickbot.json (names, startsWith, endsWith, contains, lobbies), read on enable.
// category: utility (Jade: other)   implementation: src/logic/utility/nick_bot.cpp
#include "slinky/api.h"
#include "slinky/newmod.h"

extern "C" void nick_bot_on_packet_received(void *event);
extern "C" void nick_bot_on_toggle(void *event);
extern "C" void nick_bot_on_late_tick(void *event);

// Jade: SliderSetting("Nick Interval", "ticks", 20, 1, 50, 1), SliderSetting("Reset Interval", 0, 0, 100, 1) (0 / 100
// = off), BooleanSetting("Auto Claim", true), MultiSelectSetting("Wanted Nicks", 4 booleans, all on)
extern "C" NumSetting nick_bot_interval = {{}, "Nick interval", "%.0f ticks", 1.0f, 0, 1.0f, 50.0f, 20.0f, 0};
extern "C" NumSetting nick_bot_reset = {{}, "Lobby change every", "%.0f nicks", 1.0f, 0, 0.0f, 100.0f, 0.0f, 0};
extern "C" BoolSetting nick_bot_auto_claim = {{}, "Auto claim", 1, {}};
extern "C" BoolSetting nick_bot_vowels = {{}, "Vowel repeats (aaa)", 1, {}};
extern "C" BoolSetting nick_bot_four = {{}, "4 letters", 1, {}};
extern "C" BoolSetting nick_bot_underscore = {{}, "Underscore at an end", 1, {}};
extern "C" BoolSetting nick_bot_custom = {{}, "Custom rules (nickbot.json)", 1, {}};

static void nick_bot_gui(void *gui, void *window) {
    W_slider(window, gui, &nick_bot_interval);
    W_slider(window, gui, &nick_bot_reset);
    W_bool(window, gui, &nick_bot_auto_claim);
    W_label(gui, window, "Wanted nicks");
    W_bool(window, gui, &nick_bot_vowels);
    W_bool(window, gui, &nick_bot_four);
    W_bool(window, gui, &nick_bot_underscore);
    W_bool(window, gui, &nick_bot_custom);
}

static void nick_bot_reg(void *module) {
    R_num(module, "nick_interval", &nick_bot_interval);
    R_num(module, "reset_interval", &nick_bot_reset);
    R_bool(module, "auto_claim", &nick_bot_auto_claim);
    R_bool(module, "vowel_repeaters", &nick_bot_vowels);
    R_bool(module, "four_letters", &nick_bot_four);
    R_bool(module, "underscore_edges", &nick_bot_underscore);
    R_bool(module, "custom_checks", &nick_bot_custom);
}

extern "C" ModDesc nick_bot_module = {
    "Nick Bot",
    "Rerolls your Hypixel nick until it gets one you want.",
    CAT_UTILITY,
    0,
    {},
    {
        {}, {},                                       // 0..1
        {nick_bot_on_packet_received, 0},             // 2  EV_PACKET_RECEIVED (netty): the /nick replies
        {}, {},                                       // 3..4
        {nick_bot_on_toggle, 0},                      // 5  EV_TOGGLE: onEnable / onDisable
        {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, // 6..17
        {nick_bot_on_late_tick, 0},                   // 18 EV_LATE_TICK: Jade onPreUpdate
    },
    nick_bot_gui,
    nick_bot_reg,
    nullptr,
};
