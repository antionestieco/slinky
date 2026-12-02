// 0x21000: class-hook installer (JVMTI) and the table of native hook bodies
// Defines SlinkyHooks13 in the game's class loader, registers its natives and rewrites the nine hooked game classes
// through the ClassFileLoadHook (class_file_load_hook, see classfile_hooks.cpp). The tables of what gets rewritten are data
// (hook_tables.inc, generated from the image by tools/gen_hooks.py): the original assembled them on its stack.
#include "slinky/engine.h"
#include "slinky/jnienv.h"
#include "slinky/jids.h"
#include "slinky/calamus.h"
FN(void *, libc_memcpy_alt, (void *dest, const void *src, unsigned long long n));
extern "C" void slinky_logf(const char *fmt, ...);
static inline const char *cs(const void *p) { return p ? (const char *)p : "?"; }
extern "C" char hook_native_pointer_table[];
// Copies the 23 native pointers to hook_native_pointer_table (the original installer read them back from there; this
// implementation takes them from kNatives, so nothing calls this any more)
extern "C" void *copies_23_native_pointers_data(const void *natives) { return libc_memcpy_alt(hook_native_pointer_table, natives, 0xb8); }

// ---- run-time layouts shared with the ClassFileLoadHook code (classfile_hooks.cpp, classfile_patch_helpers.cpp) ----
struct MHook { const char *name, *desc; unsigned short ref; };                       // a native of SlinkyHooks13; ref = its Methodref
struct HookEnt { const char *owner, *name, *desc; long long kind; unsigned short *ref; };   // instruction to replace
struct MethodPat { const char *name, *desc; HookEnt *ents; unsigned long long n; };   // method to rewrite (-1, -1 = all)
struct HookRec { jclass cls; MHook *natives; unsigned long long nnat; MethodPat *pats; unsigned long long npats; };

// ---- compile-time description of the hooks ----
enum { INVOKE_VIRTUAL = 1, INVOKE_STATIC = 2, GETFIELD = 3, GETSTATIC = 4, PUTFIELD = 5, PUTSTATIC = 6 };
#define ANY nullptr
struct NativeRef { const char *name, *desc; };
struct Site { const char *owner, *name, *desc; int kind; int native; };   // `native` indexes the class's NativeRef list
struct Method { const char *name, *desc; const Site *sites; int nsites; };
struct HookedClass { jclass JIds::*cls; const NativeRef *natives; int nnatives; const Method *methods; int nmethods; };
#include "hook_tables.inc"
#include "hook_bridge_class_slinky.h"   // SlinkyHooks14: Slinky's natives
extern "C" const char slinky_hook_bridge_name[]="SlinkyHooks14";
extern "C" bool slinky_chat_inline_prepare(Jvm *);
extern "C" void slinky_chat_inline_hook_state(bool);
extern "C" HookRec hooked_class_font_renderer;
extern "C" HookRec hooked_class_gui_ingame[2];   // GuiIngame / GuiIngameForge: renderPlayerlist call sites (tab_list_hook.cpp)
extern "C" int tab_list_hook_prepare(Jvm *, jclass out[2]);

// ---- JVMTI (function table indices) ----
struct JvmtiTable { void *fn[160]; };
typedef int (*SetEventMode)(JvmtiTable **, int mode, int event, void *thread);
typedef int (*AddCaps)(JvmtiTable **, const void *caps);
typedef int (*SetCallbacks)(JvmtiTable **, const void *callbacks, int size);
typedef int (*Retransform)(JvmtiTable **, int count, jclass *classes);
#define JVMTI(env, idx, T) ((T)(*(env))->fn[idx])
enum { JVMTI_DISABLE = 0, JVMTI_ENABLE = 1, EV_CLASS_FILE_LOAD_HOOK = 0x36 };
enum { SET_EVENT_NOTIFICATION_MODE = 1, SET_EVENT_CALLBACKS = 121, ADD_CAPABILITIES = 141, RETRANSFORM_CLASSES = 151 };
enum { JVMTI_ERROR_BASE = 12000 };   // client error code = 12000 + jvmtiError

extern "C" unsigned char classfile_hooks_1_while_hooks_are_installed;   // 1 while the hooks are installed
extern "C" jobject classfile_hooks_global_ref_transformer_class;          // global ref of SlinkyHooks13
extern "C" int classfile_hooks_first_error;              // first error seen by the ClassFileLoadHook (sticky)
extern "C" HookRec hooked_class_minecraft[9];       // the hooked classes, read by the ClassFileLoadHook
extern "C" const char str_slinkyhooks13[];    // "SlinkyHooks13"
extern "C" const char ptr_to_hook_installer_class_file_slinkyhooks13[];    // jvmtiCapabilities: can_retransform_classes
extern "C" const char ptr_to_class_file_load_hook[];    // jvmtiEventCallbacks (0x138 bytes): ClassFileLoadHook = class_file_load_hook
extern "C" const jbyte hook_installer_class_file_slinkyhooks13[];   // class file of SlinkyHooks13
extern "C" const int hook_installer_its_length;       // its length
FN(int, define_class_with_natives, (JNIEnv *env, const char *name, jobject loader, const jbyte *buf, jsize len, const JNINativeMethod *methods, jint n,
               jclass *out));

// static storage for the records of the chosen mapping (the ClassFileLoadHook reads them for as long as the hooks
// are installed)
static MHook g_natives[12][8];
static MethodPat g_pats[12][6];   // up to 4 hooked methods per class + the Calamus MixinExtras bridge pattern
static HookEnt g_ents[128];
static unsigned long long g_nents;

// Calamus (Fabric/Ornithe, OneClient 1.8.9): MixinExtras' @WrapOperation moves a wrapped call out of the hooked method into
// a synthetic "mixinextras$bridge$<name>$<n>" method of the same class (OneClient wraps Minecraft.updateDisplay's
// Display.update this way, so the updateDisplay pattern alone finds no call). This extra pattern, name/desc = -2 (matched
// by prefix in match_method, classfile_hooks.cpp), applies all of the class's call sites to those bridge methods. Added
// after calamus_remap_hook (it must not see the -2 marker), only while calamus_active().
static void add_mixin_bridge_pattern(int c) {
    HookRec &rec = hooked_class_minecraft[c];
    const unsigned long long slots = sizeof(g_pats[0]) / sizeof(g_pats[0][0]);
    if (!rec.cls || rec.pats != g_pats[c] || !rec.npats || rec.npats >= slots) return;
    unsigned long long total = 0;
    for (unsigned long long i = 0; i < rec.npats; i++) {
        if (rec.pats[i].name == (const char *)-1 || rec.pats[i].name == (const char *)-2) return;   // already matches every method
        total += rec.pats[i].n;
    }
    if (!total || g_nents + total > sizeof(g_ents) / sizeof(g_ents[0])) return;
    HookEnt *first = &g_ents[g_nents];
    for (unsigned long long i = 0; i < rec.npats; i++)
        for (unsigned long long s = 0; s < rec.pats[i].n; s++) g_ents[g_nents++] = rec.pats[i].ents[s];
    rec.pats[rec.npats++] = MethodPat{(const char *)-2, (const char *)-2, first, total};
}

// The original installer assembled parts of this table at run time from the JIds method name /
// signature slots (RendererLivingEntity/RenderPlayer doRender + canRenderName): tools/gen_hooks.py
// could not recover those values statically, because dump_hooks.py had filled every JIds pointer
// with a fake 0x10000000+offset when it decoded the table - the generated table therefore carries
// "BAD@<ids offset>" placeholders. Resolve them against the live JIds exactly like the original.
static const char *hook_string(JIds *ids, const char *s) {
    if (!s || s[0] != 'B' || s[1] != 'A' || s[2] != 'D' || s[3] != '@') return s;
    unsigned long long off = 0;
    for (const char *p = s + 4; *p; p++)
        off = off * 16 + (unsigned long long)(*p <= '9' ? *p - '0' : (*p | 0x20) - 'a' + 10);
    // The dump tool wrote "BAD@10000968" = fake base 0x10000000 + the real JIds offset 0x968. Reading at the
    // full value went 256 MB past the struct: zeros on a lucky run, garbage (and an access violation) otherwise.
    off &= 0x0fffffffULL;
    if (off + sizeof(void *) > sizeof(JIds)) return nullptr;
    return *(const char **)((char *)ids + off);
}

static void build_records(JIds *ids, const HookedClass *tab) {
    g_nents = 0;
    for (int c = 0; c < 9; c++) {
        const HookedClass &hc = tab[c];
        HookRec &rec = hooked_class_minecraft[c];
        for (int i = 0; i < hc.nnatives; i++) g_natives[c][i] = MHook{hook_string(ids, hc.natives[i].name), hook_string(ids, hc.natives[i].desc), 0};
        for (int m = 0; m < hc.nmethods; m++) {
            const Method &meth = hc.methods[m];
            HookEnt *first = &g_ents[g_nents];
            for (int s = 0; s < meth.nsites; s++) {
                const Site &site = meth.sites[s];
                g_ents[g_nents++] = HookEnt{hook_string(ids, site.owner), hook_string(ids, site.name), hook_string(ids, site.desc), site.kind, &g_natives[c][site.native].ref};
            }
            const char *any = (const char *)-1;
            g_pats[c][m] = MethodPat{meth.name ? hook_string(ids, meth.name) : any, meth.desc ? hook_string(ids, meth.desc) : any, first,
                                     (unsigned long long)meth.nsites};
        }
        rec = HookRec{ids->*hc.cls, g_natives[c], (unsigned long long)hc.nnatives, g_pats[c], (unsigned long long)hc.nmethods};
    }
}

// Install the hooks: 0 or an error (JNI/loader errors as the client defines them, 12000 + jvmtiError)
extern "C" int install_class_hooks(Jvm *jvm, JvmtiTable **jvmti) {
    if (!jvm || !jvm->ids) {
        (void)0;
        return 0x7d0;
    }
    (void)0;
    if (classfile_hooks_1_while_hooks_are_installed) return 0;
    JNIEnv *env = jvm->env;
    JIds *ids = jvm->ids;

    const int native_count=sizeof(kNatives)/sizeof(kNatives[0]);
    JNINativeMethod natives[sizeof(kNatives)/sizeof(kNatives[0])];
    for (int i = 0; i < native_count; i++) natives[i] = JNINativeMethod{(char *)kNatives[i].name, (char *)kNatives[i].desc, kNatives[i].fn};
    jclass cls;
    int err = define_class_with_natives(env, slinky_hook_bridge_name, (jobject)((char *)ids + 0x10 /* game loader + loadClass */), (const jbyte *)slinky_hook_bridge_class,
                      sizeof(slinky_hook_bridge_class), natives, native_count, &cls);
    if (err) return err;
    classfile_hooks_global_ref_transformer_class = slinky_jni(env)->NewGlobalRef(env, cls);

    if ((err = JVMTI(jvmti, ADD_CAPABILITIES, AddCaps)(jvmti, ptr_to_hook_installer_class_file_slinkyhooks13))) return JVMTI_ERROR_BASE + err;
    char callbacks[0x138];
    __builtin_memcpy(callbacks, ptr_to_class_file_load_hook, sizeof callbacks);
    if ((err = JVMTI(jvmti, SET_EVENT_CALLBACKS, SetCallbacks)(jvmti, callbacks, sizeof callbacks)))
        return JVMTI_ERROR_BASE + err;
    if ((err = JVMTI(jvmti, SET_EVENT_NOTIFICATION_MODE, SetEventMode)(jvmti, JVMTI_ENABLE, EV_CLASS_FILE_LOAD_HOOK, 0)))
        return JVMTI_ERROR_BASE + err;

    build_records(ids, kHooks[ids->variant][ids->names]);
    if(slinky_chat_inline_prepare(jvm)){   // FontRenderer.renderUnicodeChar call sites: the inline chat prefix glyph
        static const char *owners[]={"avn","net/minecraft/client/gui/FontRenderer","net/minecraft/client/gui/FontRenderer"};
        static const char *names[]={"b","renderUnicodeChar","func_78277_a"};
        int mapping=ids->names;
        g_natives[9][0]=MHook{"renderUnicodeChar","(Ljava/lang/Object;CZ)F",0};
        g_ents[g_nents]=HookEnt{owners[mapping],names[mapping],"(CZ)F",INVOKE_VIRTUAL,&g_natives[9][0].ref};
        g_pats[9][0]=MethodPat{(const char *)-1,(const char *)-1,&g_ents[g_nents++],1};
        hooked_class_font_renderer=HookRec{ids->FontRenderer,g_natives[9],1,g_pats[9],1};
    }
    {   // GuiIngame (and Forge's GuiIngameForge): its GuiPlayerTabOverlay.renderPlayerlist call goes through hook_render_playerlist,
        // which skips it while Tab Stats is shown. A class that fails to patch only loses that (no sticky error).
        jclass owners_found[2]={};int found=tab_list_hook_prepare(jvm,owners_found);
        static const char *owners[]={"awh","net/minecraft/client/gui/GuiPlayerTabOverlay","net/minecraft/client/gui/GuiPlayerTabOverlay"};
        static const char *names[]={"a","renderPlayerlist","func_175249_a"};
        static const char *sigs[]={"(ILauo;Lauk;)V","(ILnet/minecraft/scoreboard/Scoreboard;Lnet/minecraft/scoreboard/ScoreObjective;)V","(ILnet/minecraft/scoreboard/Scoreboard;Lnet/minecraft/scoreboard/ScoreObjective;)V"};
        int mapping=ids->names;
        for(int i=0;i<found&&i<2;++i){
            g_natives[10+i][0]=MHook{"renderPlayerlist","(Ljava/lang/Object;ILjava/lang/Object;Ljava/lang/Object;)V",0};
            HookEnt *site=&g_ents[g_nents++];*site=HookEnt{owners[mapping],names[mapping],sigs[mapping],INVOKE_VIRTUAL,&g_natives[10+i][0].ref};
            g_pats[10+i][0]=MethodPat{(const char *)-1,(const char *)-1,site,1};
            hooked_class_gui_ingame[i]=HookRec{owners_found[i],g_natives[10+i],1,g_pats[10+i],1};
        }
    }

    (void)0;
    if(calamus_active()){   // Calamus (Ornithe / OneClient 1.8.9): the tables carry Notch names, remap them to the game's
        for(int c=0;c<9;++c)calamus_remap_hook(env,&hooked_class_minecraft[c]);
        if(hooked_class_font_renderer.cls)calamus_remap_hook(env,&hooked_class_font_renderer);
        for(int c=0;c<2;++c)if(hooked_class_gui_ingame[c].cls)calamus_remap_hook(env,&hooked_class_gui_ingame[c]);
        for(int c=0;c<9;++c)add_mixin_bridge_pattern(c);
    }
    for (unsigned long long k = 0; k < g_nents; k++)
        (void)0;
    __atomic_exchange_n(&classfile_hooks_first_error, 0, __ATOMIC_SEQ_CST);
    // Retransform one class at a time: classes the game has not loaded yet make the
    // all-at-once call fail, and they will be patched later by the still-enabled
    // ClassFileLoadHook when the game loads them (RenderPlayer/WorldClient on world join).
    for (int i = 0; i < 9; i++) {
        jclass one = hooked_class_minecraft[i].cls;
        (void)0;
        if (!one) continue;
        err = JVMTI(jvmti, RETRANSFORM_CLASSES, Retransform)(jvmti, 1, &one);
        (void)0;
        if (err) __sync_val_compare_and_swap(&classfile_hooks_first_error, 0, JVMTI_ERROR_BASE + err);
    }
    if(hooked_class_font_renderer.cls){
        jclass one=hooked_class_font_renderer.cls;
        if(JVMTI(jvmti, RETRANSFORM_CLASSES, Retransform)(jvmti,1,&one))slinky_chat_inline_hook_state(false);
    }
    for(int i=0;i<2;++i){jclass one=hooked_class_gui_ingame[i].cls;if(one)(void)JVMTI(jvmti, RETRANSFORM_CLASSES, Retransform)(jvmti,1,&one);}
    __atomic_exchange_n(&classfile_hooks_1_while_hooks_are_installed, 1, __ATOMIC_SEQ_CST);
    // Keep the ClassFileLoadHook enabled: classes that were not loaded yet (RenderPlayer,
    // WorldClient, ...) are only retransformed when the game loads them after joining a world.
    (void)0;
    return classfile_hooks_first_error;
}
