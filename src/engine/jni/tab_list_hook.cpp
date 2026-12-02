// GuiIngame's call of GuiPlayerTabOverlay.renderPlayerlist goes through SlinkyHooks14.renderPlayerlist
// (hook_installer.cpp builds the call-site rewrite; classfile_hooks.cpp patches the class). While Tab Stats shows its
// table the call is skipped, so the game's own list is not drawn under it. This works whatever way the client decides
// that the list key is down (Badlion and Lunar refresh KeyBinding.pressed themselves every frame, so clearing it is
// not enough there). Any other time the original call runs unchanged.
#include "slinky/newmod.h"

extern "C" JIds *java_natives_world_cached_jni_ids;
extern "C" unsigned char java_natives_frame_client_shutting_down_natives_check;
extern "C" bool tab_stats_hides_vanilla();                  // src/logic/visual/tab_stats.cpp
extern "C" bool tab_stats_draw_list(JNIEnv *env, int width);   // the table in the game's look, in the list's place

static jmethodID render_tab;

// The classes whose renderPlayerlist calls are rewritten (GuiIngame, and GuiIngameForge on Forge); 0 when the
// method is missing (1.7: no GuiPlayerTabOverlay).
extern "C" int tab_list_hook_prepare(Jvm *j, jclass out[2]) {
    if (!j || !j->ids || j->ids->variant == 0) return 0;
    static jclass gui, forge, tab;
    ext_class(j, &gui, {"avo", "net/minecraft/client/gui/GuiIngame", "net/minecraft/client/gui/GuiIngame"});
    ext_class(j, &tab, {"awh", "net/minecraft/client/gui/GuiPlayerTabOverlay", "net/minecraft/client/gui/GuiPlayerTabOverlay"});
    if (!gui || !tab) return 0;
    ext_method(j, &render_tab, tab, {"a", "renderPlayerlist", "func_175249_a"},
               {"(ILauo;Lauk;)V", "(ILnet/minecraft/scoreboard/Scoreboard;Lnet/minecraft/scoreboard/ScoreObjective;)V",
                "(ILnet/minecraft/scoreboard/Scoreboard;Lnet/minecraft/scoreboard/ScoreObjective;)V"},
               false);
    const JNINativeInterface_ *t = slinky_jni(j->env);
    if (t->ExceptionCheck(j->env)) t->ExceptionClear(j->env);
    if (!render_tab) return 0;
    int n = 0;
    out[n++] = gui;
    ext_class(j, &forge, {"net/minecraftforge/client/GuiIngameForge", "net/minecraftforge/client/GuiIngameForge",
                          "net/minecraftforge/client/GuiIngameForge"});
    if (t->ExceptionCheck(j->env)) t->ExceptionClear(j->env);
    if (forge) out[n++] = forge;
    return n;
}

extern "C" void hook_render_playerlist(JNIEnv *env, jclass, jobject tab, jint width, jobject board, jobject objective) {
    if (!java_natives_frame_client_shutting_down_natives_check && (tab_stats_draw_list(env, width) || tab_stats_hides_vanilla())) return;
    if (render_tab && tab) slinky_jni(env)->CallVoidMethod(env, tab, render_tab, width, board, objective);
}
