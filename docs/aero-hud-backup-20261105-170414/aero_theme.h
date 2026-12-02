#pragma once
// Native NanoVG theme. Scoped to the click GUI so HUD and notification colours remain independent.
extern "C" bool aero_enabled();
extern "C" bool aero_title_active();
extern "C" void aero_scope_enter();
extern "C" void aero_scope_leave();
extern "C" void aero_title_enter();
extern "C" void aero_title_leave();
extern "C" void aero_prepare_text(void *nvg,float x,float y,const char *text,const char *end);
extern "C" void aero_surface(void *nvg,float x,float y,float w,float h,float radius,int kind,bool enabled,bool hovered);
extern "C" void aero_panel(void *nvg,float x,float y,float w,float h);
extern "C" void aero_backdrop(void *nvg,float width,float height);
extern "C" void aero_apply_font(void *nvg);   // Segoe UI (the Windows 7 UI face) when the system has it
// Animated module card: hover and enabled fade like Windows 7 list items; the hover light follows the cursor.
extern "C" void aero_card_surface(void *nvg,const void *key,float x,float y,float w,float h,bool enabled,bool hovered,float speed,float mouse_x);
extern "C" void aero_switch(void *nvg,float x,float y,float w,float h,float progress,bool hovered);
struct AeroGuiScope { AeroGuiScope(){aero_scope_enter();} ~AeroGuiScope(){aero_scope_leave();} };
struct AeroTitleScope { AeroTitleScope(){aero_title_enter();} ~AeroTitleScope(){aero_title_leave();} };

extern "C" void aero_card_enter(bool on);
extern "C" void aero_card_leave();
struct AeroCardScope { AeroCardScope(bool on){aero_card_enter(on);} ~AeroCardScope(){aero_card_leave();} };
