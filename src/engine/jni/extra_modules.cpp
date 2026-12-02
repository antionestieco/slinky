#include "slinky/calamus.h"
// Modules added after the original 66, and the lazy Java member lookup they use (slinky/newmod.h).
#include "slinky/newmod.h"

// Weak references: a module that is not linked in is simply skipped (the manager drops null entries).
extern "C" __attribute__((weak)) ModDesc clutch_assist_module;    // src/modules/block/clutch_assist.cpp   (OpenJade Clutch Assist)
// Stitch Void Displace is not a module of its own: it is Knockback Displace's "Void" direction (logic/combat/kd_void.cpp)
// OpenJade dynamic speed mine is part of Fast Mine (logic/block/fast_mine_dynamic.cpp)
extern "C" __attribute__((weak)) ModDesc stasis_module;           // src/modules/move/stasis.cpp           (OpenJade Stasis)
extern "C" __attribute__((weak)) ModDesc head_hitter_module;      // src/modules/move/head_hitter.cpp      (Stitch Head Hitter)
extern "C" __attribute__((weak)) ModDesc shop_helper_module;      // src/modules/utility/shop_helper.cpp   (Stitch Shop Helper)
extern "C" __attribute__((weak)) ModDesc opsec_module;            // src/modules/utility/opsec.cpp         (OpenJade Opsec, quick-buy editor)
extern "C" __attribute__((weak)) ModDesc anticheat_module;        // src/modules/utility/anticheat.cpp     (OpenJade Anticheat)
extern "C" __attribute__((weak)) ModDesc item_alerts_module;      // src/modules/utility/item_alerts.cpp   (OpenJade Held Item Alerts)
extern "C" __attribute__((weak)) ModDesc auto_aim_module;         // src/modules/combat/auto_aim.cpp       (OpenJade Auto Aim, bow and rod)
extern "C" __attribute__((weak)) ModDesc lag_detected_module;     // src/modules/visual/lag_detected.cpp   (OpenJade Lag Detect, Slinky look)
extern "C" __attribute__((weak)) ModDesc resource_timers_module;  // src/modules/visual/resource_timers.cpp (Stitch Emerald Timer, HUD panel)
extern "C" __attribute__((weak)) ModDesc capes_module;            // src/modules/visual/capes.cpp           (OpenJade Cape)
extern "C" __attribute__((weak)) ModDesc nick_bot_module;         // src/modules/utility/nick_bot.cpp       (OpenJade Nick Bot)
extern "C" __attribute__((weak)) ModDesc screenshare_proof_module; // src/modules/utility/screenshare_proof.cpp (Stitch capture-safe overlay)
extern "C" __attribute__((weak)) ModDesc tab_stats_module;         // src/modules/visual/tab_stats.cpp       (OpenJade Tab Stats)
extern "C" __attribute__((weak)) ModDesc pearl_interceptor_module; // src/modules/combat/pearl_interceptor.cpp (PInterceptor script)
extern "C" __attribute__((weak)) ModDesc freeze_module;            // src/modules/utility/freeze.cpp         (OpenB4 Freeze)
extern "C" __attribute__((weak)) ModDesc fisherman_module;         // src/modules/combat/fisherman.cpp       (Knockback Displace, always pulls)
extern "C" __attribute__((weak)) ModDesc player_tags_module;       // src/modules/utility/player_tags.cpp    (Mellow Coral / Xadia / Watcher tags)
extern "C" __attribute__((weak)) ModDesc denicker_module;          // src/modules/utility/player_tags.cpp    (Mellow skin + finals / beds denick)

extern "C" ModDesc hud_editor_module, auto_ladder_module, bed_plates_module, no_camera_clip_module;
// slinky.dll: the Slinky modules added after the original 66
extern "C" ModDesc *const slinky_extra_modules[] = {
    &hud_editor_module,
    &auto_ladder_module,
    &bed_plates_module,
    &no_camera_clip_module,
    &clutch_assist_module,
    &stasis_module,
    &head_hitter_module,
    &shop_helper_module,
    &opsec_module,
    &anticheat_module,
    &item_alerts_module,
    &auto_aim_module,
    &lag_detected_module,
    &resource_timers_module,
    &capes_module,
    &nick_bot_module,
    &screenshare_proof_module,
    &tab_stats_module,
    &pearl_interceptor_module,
    &freeze_module,
    &fisherman_module,
    &player_tags_module,
    &denicker_module,
};
extern "C" const unsigned long long slinky_extra_module_count = sizeof slinky_extra_modules / sizeof slinky_extra_modules[0];

// ---- lazy Java lookups ----
static const char *pick(Jvm *jvm, ExtName n, bool is_class) {
    int m = jvm->ids->names;
    if (m == 1) return n.mcp;
    if (m == 2) return is_class ? n.mcp : n.srg;
    return n.obf;
}

static unsigned char ext_class_lock;
static jclass ext_owned_classes[1024];static unsigned ext_owned_count;
extern "C" void ext_release_classes(JNIEnv *env){
 while(__atomic_test_and_set(&ext_class_lock,__ATOMIC_ACQUIRE)){}
 for(unsigned i=0;i<ext_owned_count;++i)slinky_jni(env)->DeleteGlobalRef(env,ext_owned_classes[i]);
 ext_owned_count=0;__atomic_clear(&ext_class_lock,__ATOMIC_RELEASE);
}
extern "C" jclass ext_class(Jvm *jvm, jclass *cache, ExtName name) {
    jclass cached=__atomic_load_n(cache,__ATOMIC_ACQUIRE);if(cached)return cached;
    const char *s = pick(jvm, name, true);
    if(calamus_active()&&s)s=calamus_class(s);
    if (!s) return 0;
    JNIEnv *env = jvm->env;
    auto t = slinky_jni(env);
    char dotted[256];
    int i = 0;
    for (; s[i] && i < 255; i++) dotted[i] = s[i] == '/' ? '.' : s[i];
    dotted[i] = 0;
    jobject str = t->NewStringUTF(env, dotted);
    jobject local = t->CallObjectMethod(env, (jobject)jvm->ids->gameClassLoader, (jmethodID)jvm->ids->gameClassLoaderLoadClass, str);
    if (t->ExceptionCheck(env)) t->ExceptionClear(env);   // ClassNotFoundException: feature unavailable
    t->DeleteLocalRef(env, str);
    if (!local) return 0;
    jclass global = (jclass)t->NewGlobalRef(env, local);
    t->DeleteLocalRef(env, local);
    if(!global)return nullptr;
    while(__atomic_test_and_set(&ext_class_lock,__ATOMIC_ACQUIRE)){}
    if(ext_owned_count>=1024){__atomic_clear(&ext_class_lock,__ATOMIC_RELEASE);t->DeleteGlobalRef(env,global);return nullptr;}
    ext_owned_classes[ext_owned_count++]=global;
    __atomic_store_n(cache,global,__ATOMIC_RELEASE);
    __atomic_clear(&ext_class_lock,__ATOMIC_RELEASE);
    return global;
}

extern "C" jfieldID ext_field(Jvm *jvm, jfieldID *cache, jclass cls, ExtName name, ExtName sig, bool is_static) {
    if (*cache || !cls) return *cache;
    const char *n = pick(jvm, name, false), *g = pick(jvm, sig, true);
    if (!n || !g) return 0;
    JNIEnv *env = jvm->env;
    auto t = slinky_jni(env);
    jfieldID id = is_static ? t->GetStaticFieldID(env, cls, n, g) : t->GetFieldID(env, cls, n, g);
    if (t->ExceptionCheck(env)) { t->ExceptionClear(env); id = 0; }   // NoSuchFieldError
    *cache = id;
    return id;
}

extern "C" jmethodID ext_method(Jvm *jvm, jmethodID *cache, jclass cls, ExtName name, ExtName sig, bool is_static) {
    if (*cache || !cls) return *cache;
    const char *n = pick(jvm, name, false), *g = pick(jvm, sig, true);
    if (!n || !g) return 0;
    JNIEnv *env = jvm->env;
    auto t = slinky_jni(env);
    jmethodID id = is_static ? t->GetStaticMethodID(env, cls, n, g) : t->GetMethodID(env, cls, n, g);
    if (t->ExceptionCheck(env)) { t->ExceptionClear(env); id = 0; }   // NoSuchMethodError
    *cache = id;
    return id;
}

// ---- key-bind setting (slinky/newmod.h KeySetting): a label, then the module bind button ----
// The button, its "PRESS A KEY..." capture and the key names are the module header's own (draw_module_description,
// gui_text.cpp; mouse_button_name); only the callback differs: the captured key goes into the setting instead of the
// module bind map. Layout as the module card header: the button right after the label text.
struct WkRect { float x, y, w, h; };
struct WkColor { float r, g, b, a; };
FN(WkRect, add_cell, (void *gui, float h));                                                        // gui_layout.cpp
FN(float, draw_text, (void *window, WkRect r, int align, int col, const char *text));              // gui_layout.cpp
FN(void, nvg_FontSize, (void *nvg, float size));                                                  // nvg_names.cpp
FN(void, nvg_FillColor, (void *nvg, WkColor col));                                                // nvg_names.cpp
FN(void, draw_module_description, (void *gui, void *window, void *cbArg, void *target, int key, unsigned char *hold, const WkRect *r));
FN(void, set_profile_dirty, (unsigned char v));
extern "C" const float row_height_20_in_gui_text, gui_label_text_grey_level, font_size_15_in_gui_text, rect_extent_5_in_gui_cards_a;
static const int KEY_NAME_COUNT = 0x68;   // mouse_button_name / text_width_cache cover key codes 0 .. 0x67

// called by the GUI input handler with the next key (0 for Escape or a left click: clear)
static void key_setting_captured(void *target, int key) {
    KeySetting *s = (KeySetting *)target;
    if (key < 0 || key >= KEY_NAME_COUNT) return;
    if (key && s->accept && !s->accept(key)) return;   // rejected: the old key stays
    s->num.value = (float)key;
    set_profile_dirty(1);
}

FN(bool, drag_owner_is, (void *gui, void *target));          // gui_layout.cpp
FN(bool, mouse_over_rect_r, (void *gui, const WkRect *r));
extern "C" void W_key(void *window, void *gui, KeySetting *s) {
    void *nvg = *(void **)window;
    WkRect r = add_cell(gui, row_height_20_in_gui_text);
    float k = gui_label_text_grey_level;
    nvg_FillColor(nvg, WkColor{k, k, k, 1.0f});
    nvg_FontSize(nvg, font_size_15_in_gui_text);
    float x = draw_text(window, r, 0, 0, s->num.label);
    int key = (int)s->num.value;
    if (key < 0 || key >= KEY_NAME_COUNT) key = 0;
    WkRect kb = {x + rect_extent_5_in_gui_cards_a, r.y, r.w - x + r.x, r.h};
    draw_module_description(gui, window, (void *)key_setting_captured, s, key, nullptr, &kb);
}
