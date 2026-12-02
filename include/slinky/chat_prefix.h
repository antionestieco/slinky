// Slinky chat prefix (src/logic/chat_prefix.cpp): client-side chat lines that start with the Slinky dachshund
// glyph, the notification queue and the alert ping, shared by Anticheat and Held Item Alerts.
//
// The glyph works like Stitch's chat logo (stitch/src/base/runtime/chatLogoGlyph.h): one unused private-use Unicode
// page of Minecraft's FontRenderer is leased, a DynamicTexture with the dog pixels is registered for it and the page's
// first glyph width byte is set. No resource-pack change, no class transform. When the lease fails the prefix is the
// text "§6[Slinky]§r ".
// On Lunar (slinky_client_is_lunar) the glyph is never used: no FontRenderer hook, no lease, always the text prefix.
#pragma once
#include "slinky/jids.h"

// Game thread with Minecraft's GL context current (EV_FRAME / updateDisplay). Polls at most once per second:
// installs the glyph, keeps its width byte after a resource reload, gives the page back if a pack takes it.
extern "C" void slinky_chat_glyph_refresh(Jvm *jvm);
// Game thread, GL context current (EV_SHUTDOWN runs in updateDisplay): gives the page / texture back.
extern "C" void slinky_chat_glyph_release(Jvm *jvm);
// Game thread. Prints "<dog> §7" + formatted_text (UTF-8, § codes) as a client-side chat line.
extern "C" void slinky_chat_print(Jvm *jvm, const char *formatted_text);
// Game thread. Pushes one toast to the Notifications module (formatting codes stripped; the box says SLINKY).
extern "C" void slinky_notify(const char *formatted_text);
// Game thread. thePlayer.playSound("note.pling", 1, 1).
extern "C" void slinky_play_ping(Jvm *jvm);

// Compatibility callbacks; inline font rendering now draws the seamless dog in the chat pass.
extern "C" void slinky_chat_dog_hud_tick(void *event);
extern "C" void slinky_chat_dog_hud_render(void *event);

// Alert mode setting shared by both modules
enum { SLINKY_ALERT_CHAT = 0, SLINKY_ALERT_NOTIFICATIONS = 1, SLINKY_ALERT_BOTH = 2 };

// true on Lunar Client (process command line / game class loader name); cached once known. Any thread with a JNIEnv.
extern "C" bool slinky_client_is_lunar(Jvm *jvm);
