// Slinky chat prefix: the dachshund in chat, client-side chat lines, Notifications toasts and the alert ping.
//
// Placeholder glyphs (technique from Stitch, stitch/src/base/runtime/chatLogoGlyph.h): lease one unused private-use
// Unicode page (0xE0..0xF8) of Minecraft's FontRenderer - every width byte zero and no page texture -, register a
// transparent 512x512 DynamicTexture under "slinky:font/chat_logo", put it into FontRenderer.unicodePageLocations[page]
// and set glyphWidth[page*256 + 0..3] = 0x0f (9 px advance each). The chat line "§7[" + those 4 code points + "§7]"
// then reserves a 36 x 8 px slot: wrapping, hover and copy behave like normal text, and nothing is drawn there by
// the font. No resource-pack change, no class transform. All of it runs on the game thread in updateDisplay
// (EV_FRAME / EV_SHUTDOWN), with Minecraft's GL context current.
//
// The dog is rendered inline by FontRenderer's Unicode-glyph call site, sharing Badlion's real transform,
// color/opacity, clipping and shadow passes. Widths still sum to 22px; one quad spans all cells without gaps.
// If the inline site cannot be verified or the lease cannot be installed, new messages use [Slinky].
#include "slinky/newmod.h"
#include "slinky/chat_prefix.h"
#include "slinky/win32.h"
#define SLINKY_GL_MACROS
#include "slinky/gl_slots.h"

FN(jobject, get_minecraft, (Jvm *jvm));
FN(jobject, get_local_player, (Jvm *jvm, void *minecraft));
FN(jobject, java_new_chat_component_text_init, (Jvm *jvm, void *str));
FN(void, java_call_entity_player_sp_add_chat_message, (Jvm *jvm, void *entity_player_sp, void *msg));
FN(double, time_now, ());

typedef const JNINativeInterface_ Tbl;
static inline bool failed(Tbl *t, JNIEnv *env) {
    if (!t->ExceptionCheck(env)) return false;
    t->ExceptionClear(env);
    return true;
}

// ------------------------------------------------------------------------------------------------------------
// client detection: the inline glyph (FontRenderer call-site rewrite + unicode-page lease + raw GL quad inside
// renderUnicodeChar) is only proven on Badlion. Lunar's FontRenderer is mixin'd Java 17 with its own text pipeline
// and crashed on the dog lines (Held Item Alerts / Anticheat / Opsec messages), so on Lunar the hook is never
// installed, no page is leased and chat lines use the text prefix "§6[Slinky]§r".
// Lunar is recognised by (1) the process command line (Lunar starts com.moonsworth.lunar.genesis.Genesis out of
// ~/.lunarclient), or (2) the class name of the game class loader (com.moonsworth... / Lunar's loaders).
// ------------------------------------------------------------------------------------------------------------
static int g_lunar = -1;   // -1 unknown, 0 no, 1 Lunar
static inline char ascii_lower(unsigned c) { return (char)(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : (c < 0x80 ? c : 0x7f)); }
template <typename C> static bool contains_ci(const C *s, int n, const char *needle) {
    for (int i = 0; n < 0 ? s[i] != 0 : i < n; i++) {
        int k = 0;
        while (needle[k] && (n < 0 || i + k < n) && s[i + k] && ascii_lower((unsigned)s[i + k]) == needle[k]) k++;
        if (!needle[k]) return true;
    }
    return false;
}
static bool lunar_text(const wchar_t *s, int n) {
    return contains_ci(s, n, "moonsworth") || contains_ci(s, n, "lunarclient") || contains_ci(s, n, "lunar-client") ||
           contains_ci(s, n, "lunar client");
}
static bool lunar_text16(const jchar *s, int n) {
    return contains_ci(s, n, "moonsworth") || contains_ci(s, n, "lunarclient") || contains_ci(s, n, "lunar");
}
extern "C" bool slinky_client_is_lunar(Jvm *jvm) {
    if (g_lunar >= 0) return g_lunar == 1;
    bool lunar = false, known = false;
    typedef wchar_t *(WINAPI *GetCommandLineWF)();
    HMODULE k32 = GetModuleHandleA("kernel32");
    GetCommandLineWF cmd = k32 ? (GetCommandLineWF)GetProcAddress(k32, "GetCommandLineW") : nullptr;
    const wchar_t *line = cmd ? cmd() : nullptr;
    if (line) {
        known = true;
        lunar = lunar_text(line, -1);
    }
    if (!lunar && jvm && jvm->env && jvm->ids && jvm->ids->gameClassLoader) {
        JNIEnv *env = jvm->env;
        Tbl *t = slinky_jni(env);
        if (t->PushLocalFrame(env, 8) >= 0) {
            jclass loader_cls = t->GetObjectClass(env, (jobject)jvm->ids->gameClassLoader);
            jclass class_cls = loader_cls && !failed(t, env) ? t->GetObjectClass(env, loader_cls) : nullptr;
            jmethodID get_name = class_cls && !failed(t, env) ? t->GetMethodID(env, class_cls, "getName", "()Ljava/lang/String;") : nullptr;
            if (failed(t, env)) get_name = nullptr;
            jstring name = get_name ? (jstring)t->CallObjectMethod(env, loader_cls, get_name) : nullptr;
            if (!failed(t, env) && name) {
                jchar buf[160];
                jsize n = t->GetStringLength(env, name);
                if (!failed(t, env) && n > 0) {
                    if (n > 160) n = 160;
                    t->GetStringRegion(env, name, 0, n, buf);
                    if (!failed(t, env)) {
                        known = true;
                        lunar = lunar_text16(buf, n);
                    }
                }
            }
            failed(t, env);
            t->PopLocalFrame(env, nullptr);
        } else {
            failed(t, env);
        }
    }
    if (known) g_lunar = lunar ? 1 : 0;
    return lunar;
}

// ------------------------------------------------------------------------------------------------------------
// placeholders: DOG_CELLS transparent glyphs page*256 + 0.. (advances summing to the art width) reserve the dog's place in
// the chat line; the seamless dog (src/logic/chat_prefix_dog.h) is drawn over them by the overlay at the end
// ------------------------------------------------------------------------------------------------------------
#include "chat_prefix_dog.h"
// glyph advances: full 9 px glyphs (width byte 0x0f) plus one shorter glyph for the rest (advance r: end nibble 2r-3)
static const int DOG_REST = chat_dog::ART_W % 9;
static const int DOG_CELLS = chat_dog::ART_W / 9 + (DOG_REST ? 1 : 0);
static_assert(DOG_REST != 1, "a 1 px glyph advance is impossible (minimum 1.5)");
static inline jbyte cell_width(int c) { return (jbyte)(c < chat_dog::ART_W / 9 ? 0x0f : 2 * DOG_REST - 3); }
static inline int cell_advance(int c) { return c < chat_dog::ART_W / 9 ? 9 : DOG_REST; }

// ------------------------------------------------------------------------------------------------------------
// lease (game thread only)
// ------------------------------------------------------------------------------------------------------------
struct Lease {
    jobject font, location, texture, map;   // global refs
    jbyteArray widths;
    jobjectArray pages;
    int page;
    bool restore_width;
};
static Lease g_lease;
static volatile unsigned g_code_point;   // 0 = text prefix
static bool g_conflict;                  // a pack took the page: keep the text prefix for the session
static unsigned g_inline_ready,g_inline_images[2];
static jmethodID m_inline_original;
static jfieldID f_inline_x,f_inline_y;
static bool inline_images();
static void inline_release_images();
static bool g_given_up;                  // members missing: never retry
static double g_last_poll = -1.0;


static jclass c_font, c_location, c_texture, c_map;
static jfieldID f_font, f_widths, f_pages, f_engine, f_map_objects;
static jmethodID m_char_width, m_location_ctor, m_texture_ctor, m_texture_data, m_update, m_delete, m_get, m_put, m_remove;
static bool s_looked_up, s_ok;
static jclass c_ingame, c_chat, c_line, c_gui_chat;
static jfieldID f_chat_gui, f_update_counter, f_drawn_lines, f_scroll, f_chat_visibility, f_chat_opacity, f_gui_scale, f_hide_gui;
static jmethodID m_line_count, m_chat_scale, m_line_counter, m_line_component, m_unicode;

static void lookup(Jvm *jvm) {
    if (s_looked_up) return;
    s_looked_up = true;
    JIds *ids = jvm->ids;
    Tbl *t = slinky_jni(jvm->env);
    jclass cls;
    jfieldID fid;
    jmethodID mid;
    c_font = ids->FontRenderer;
    fid = 0; f_font = ext_field(jvm, &fid, ids->Minecraft, {"k", "fontRendererObj", "field_71466_p"},
                                {"Lavn;", "Lnet/minecraft/client/gui/FontRenderer;", "Lnet/minecraft/client/gui/FontRenderer;"}, false);
    fid = 0; f_widths = ext_field(jvm, &fid, c_font, {"e", "glyphWidth", "field_78287_e"}, {"[B", "[B", "[B"}, false);
    fid = 0; f_pages = ext_field(jvm, &fid, c_font, {"c", "unicodePageLocations", "field_111274_c"},
                                 {"[Ljy;", "[Lnet/minecraft/util/ResourceLocation;", "[Lnet/minecraft/util/ResourceLocation;"}, true);
    fid = 0; f_engine = ext_field(jvm, &fid, c_font, {"h", "renderEngine", "field_78298_i"},
                                  {"Lbmj;", "Lnet/minecraft/client/renderer/texture/TextureManager;",
                                   "Lnet/minecraft/client/renderer/texture/TextureManager;"}, false);
    mid = 0; m_char_width = ext_method(jvm, &mid, c_font, {"a", "getCharWidth", "func_78263_a"}, {"(C)I", "(C)I", "(C)I"}, false);
    cls = 0; jclass c_manager = ext_class(jvm, &cls, {"bmj", "net/minecraft/client/renderer/texture/TextureManager",
                                                      "net/minecraft/client/renderer/texture/TextureManager"});
    fid = 0; f_map_objects = ext_field(jvm, &fid, c_manager, {"b", "mapTextureObjects", "field_110585_a"},
                                       {"Ljava/util/Map;", "Ljava/util/Map;", "Ljava/util/Map;"}, false);
    cls = 0; c_location = ext_class(jvm, &cls, {"jy", "net/minecraft/util/ResourceLocation", "net/minecraft/util/ResourceLocation"});
    cls = 0; c_texture = ext_class(jvm, &cls, {"blz", "net/minecraft/client/renderer/texture/DynamicTexture",
                                               "net/minecraft/client/renderer/texture/DynamicTexture"});
    mid = 0; m_location_ctor = ext_method(jvm, &mid, c_location, {"<init>", "<init>", "<init>"},
                                          {"(Ljava/lang/String;)V", "(Ljava/lang/String;)V", "(Ljava/lang/String;)V"}, false);
    mid = 0; m_texture_ctor = ext_method(jvm, &mid, c_texture, {"<init>", "<init>", "<init>"}, {"(II)V", "(II)V", "(II)V"}, false);
    mid = 0; m_texture_data = ext_method(jvm, &mid, c_texture, {"e", "getTextureData", "func_110565_c"}, {"()[I", "()[I", "()[I"}, false);
    mid = 0; m_update = ext_method(jvm, &mid, c_texture, {"d", "updateDynamicTexture", "func_110564_a"}, {"()V", "()V", "()V"}, false);
    mid = 0; m_delete = ext_method(jvm, &mid, c_texture, {"c", "deleteGlTexture", "func_147631_c"}, {"()V", "()V", "()V"}, false);
    c_map = ids->Map;
    m_get = ids->Map_get;
    if (c_map) {
        m_put = t->GetMethodID(jvm->env, c_map, "put", "(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;");
        if (failed(t, jvm->env)) m_put = 0;
        m_remove = t->GetMethodID(jvm->env, c_map, "remove", "(Ljava/lang/Object;)Ljava/lang/Object;");
        if (failed(t, jvm->env)) m_remove = 0;
    }
    s_ok = c_font && f_font && f_widths && f_pages && f_engine && m_char_width && f_map_objects && c_location && c_texture &&
           m_location_ctor && m_texture_ctor && m_texture_data && m_update && m_delete && c_map && m_get && m_put && m_remove;

}

static void drop_refs(Tbl *t, JNIEnv *env, Lease &s) {
    jobject refs[6] = {s.font, s.location, s.texture, s.map, (jobject)s.widths, (jobject)s.pages};
    for (jobject r : refs)
        if (r) t->DeleteGlobalRef(env, r);
    s = Lease{};
}

// Restore only what is still ours; keep the refs for a retry if Java cleanup fails (Stitch Release)
static bool release(Jvm *jvm, bool restore_width) {
    g_code_point = 0;
    Lease &s = g_lease;
    if (!s.texture) return true;
    s.restore_width = s.restore_width && restore_width;
    JNIEnv *env = jvm->env;
    Tbl *t = slinky_jni(env);
    if (t->PushLocalFrame(env, 16) < 0) {
        failed(t, env);
        return false;
    }
    bool ok = true;
    jbyte width = 0;
    for (int c = 0; c < DOG_CELLS; c++) {
        t->GetByteArrayRegion(env, s.widths, s.page * 256 + c, 1, &width);
        if (failed(t, env)) ok = false;
        else if (s.restore_width && width == cell_width(c)) {
            const jbyte zero = 0;
            t->SetByteArrayRegion(env, s.widths, s.page * 256 + c, 1, &zero);
            if (failed(t, env)) ok = false;
        }
    }
    jobject current_page = t->GetObjectArrayElement(env, s.pages, s.page);
    if (failed(t, env)) ok = false;
    else if (t->IsSameObject(env, current_page, s.location)) {
        t->SetObjectArrayElement(env, s.pages, s.page, 0);   // the slot was empty when leased
        if (failed(t, env)) ok = false;
    }
    jobject current_texture = t->CallObjectMethod(env, s.map, m_get, s.location);
    if (failed(t, env)) ok = false;
    else if (t->IsSameObject(env, current_texture, s.texture)) {
        t->CallObjectMethod(env, s.map, m_remove, s.location);
        if (failed(t, env)) ok = false;
    }
    t->CallVoidMethod(env, s.texture, m_delete);
    if (failed(t, env)) ok = false;
    jobject page_after = t->GetObjectArrayElement(env, s.pages, s.page);
    jobject texture_after = t->CallObjectMethod(env, s.map, m_get, s.location);
    bool width_left = false;
    for (int c = 0; c < DOG_CELLS; c++) {
        t->GetByteArrayRegion(env, s.widths, s.page * 256 + c, 1, &width);
        width_left |= s.restore_width && width == cell_width(c);
    }
    if (failed(t, env) || t->IsSameObject(env, page_after, s.location) || t->IsSameObject(env, texture_after, s.texture) || width_left)
        ok = false;
    t->PopLocalFrame(env, 0);
    if (!ok) return false;
    drop_refs(t, env, s);
    return true;
}

static bool install(Jvm *jvm) {
    JNIEnv *env = jvm->env;
    Tbl *t = slinky_jni(env);
    if (t->PushLocalFrame(env, 48) < 0) {
        failed(t, env);
        return false;
    }
    bool result = false;
    do {
        jobject mc = get_minecraft(jvm);
        if (failed(t, env) || !mc) break;
        jobject font = t->GetObjectField(env, mc, f_font);
        if (failed(t, env) || !font) break;
        jbyteArray widths = (jbyteArray)t->GetObjectField(env, font, f_widths);
        jobjectArray pages = (jobjectArray)t->GetStaticObjectField(env, c_font, f_pages);
        jobject engine = t->GetObjectField(env, font, f_engine);
        if (failed(t, env) || !widths || !pages || !engine) break;
        if (t->GetArrayLength(env, widths) != 65536 || t->GetArrayLength(env, pages) != 256 || failed(t, env)) break;
        int page = 0;
        bool error = false;
        for (int candidate = 0xe0; candidate <= 0xf8 && !page; candidate++) {
            jbyte row[256];
            t->GetByteArrayRegion(env, widths, candidate * 256, 256, row);
            if (failed(t, env)) { error = true; break; }
            bool used = false;
            for (int i = 0; i < 256; i++)
                if (row[i]) { used = true; break; }
            if (used) continue;
            jobject old = t->GetObjectArrayElement(env, pages, candidate);
            if (failed(t, env)) { error = true; break; }
            if (!old) page = candidate;
            else t->DeleteLocalRef(env, old);
        }
        if (error || !page) break;   // no free page: leave the font alone
        jobject map = t->GetObjectField(env, engine, f_map_objects);
        if (failed(t, env) || !map) break;
        jstring name = t->NewStringUTF(env, "slinky:font/chat_logo");
        jobject location = name ? t->NewObject(env, c_location, m_location_ctor, name) : 0;
        if (failed(t, env) || !location) break;
        jobject existing = t->CallObjectMethod(env, map, m_get, location);
        if (failed(t, env) || existing) break;
        jobject texture = t->NewObject(env, c_texture, m_texture_ctor, 512, 512);
        if (failed(t, env) || !texture) break;
        jintArray pixels = (jintArray)t->CallObjectMethod(env, texture, m_texture_data);
        bool ok = !failed(t, env) && pixels && t->GetArrayLength(env, pixels) == 512 * 512;
        // the placeholders stay fully transparent (DynamicTexture starts zeroed): they only reserve the dog's width;
        // the dog itself is drawn over them by the chat overlay below
        if (ok) {
            t->CallVoidMethod(env, texture, m_update);
            ok = !failed(t, env);
        }
        Lease next = {};
        if (ok) {
            next.font = t->NewGlobalRef(env, font);
            next.widths = (jbyteArray)t->NewGlobalRef(env, widths);
            next.pages = (jobjectArray)t->NewGlobalRef(env, pages);
            next.location = t->NewGlobalRef(env, location);
            next.texture = t->NewGlobalRef(env, texture);
            next.map = t->NewGlobalRef(env, map);
            ok = !failed(t, env) && next.font && next.widths && next.pages && next.location && next.texture && next.map;
        }
        if (!ok) {
            drop_refs(t, env, next);
            t->CallVoidMethod(env, texture, m_delete);
            failed(t, env);
            break;
        }
        next.page = page;
        next.restore_width = true;
        g_lease = next;   // from here release() owns every change, including a failed install
        t->CallObjectMethod(env, map, m_put, location, texture);
        if (failed(t, env)) { release(jvm, true); break; }
        t->SetObjectArrayElement(env, pages, page, location);
        if (failed(t, env)) { release(jvm, true); break; }
        jbyte widths_row[DOG_CELLS];
        for (int c = 0; c < DOG_CELLS; c++) widths_row[c] = cell_width(c);
        t->SetByteArrayRegion(env, widths, page * 256, DOG_CELLS, widths_row);
        if (failed(t, env)) { release(jvm, true); break; }
        bool advance_ok = true;
        for (int c = 0; c < DOG_CELLS; c++) {
            jint advance = t->CallIntMethod(env, font, m_char_width, (jchar)(page * 256 + c));
            if (failed(t, env) || advance != cell_advance(c)) advance_ok = false;
        }
        if (!advance_ok) { release(jvm, true); break; }
        g_code_point = (unsigned)(page * 256);
        result = true;
    } while (false);
    t->PopLocalFrame(env, 0);
    return result;
}

extern "C" void slinky_chat_glyph_refresh(Jvm *jvm) {
    if (!jvm || !jvm->env || !jvm->ids || jvm->ids->variant == 0 || g_given_up || g_conflict) return;
    if (slinky_client_is_lunar(jvm)) {   // never on Lunar: text prefix only (see slinky_client_is_lunar)
        g_code_point = 0;
        if (g_lease.texture) release(jvm, true);
        return;
    }
    if(!__atomic_load_n(&g_inline_ready,__ATOMIC_ACQUIRE) || !inline_images()){
        // The inline hook is not (or no longer) verified: never leave transparent glyph cells in new chat lines.
        if(g_lease.texture)release(jvm,true);
        return;
    }
    double now = time_now();
    if (g_last_poll >= 0.0 && now - g_last_poll < 1.0) return;
    g_last_poll = now;
    lookup(jvm);
    if (!s_ok) {
        g_given_up = true;
        return;
    }
    if (!g_lease.texture) {
        install(jvm);
        return;
    }
    // still ours? (a resource reload re-reads glyph_sizes.bin and clears the width byte; a pack may take the page)
    JNIEnv *env = jvm->env;
    Tbl *t = slinky_jni(env);
    if (t->PushLocalFrame(env, 16) < 0) {
        failed(t, env);
        return;
    }
    Lease &s = g_lease;
    do {
        jobject mc = get_minecraft(jvm);
        if (failed(t, env) || !mc) break;
        jobject font = t->GetObjectField(env, mc, f_font);
        if (failed(t, env) || !font) break;
        jobject widths = t->GetObjectField(env, font, f_widths);
        jobject page = t->GetObjectArrayElement(env, s.pages, s.page);
        jobject texture = t->CallObjectMethod(env, s.map, m_get, s.location);
        jbyte row[256];
        t->GetByteArrayRegion(env, s.widths, s.page * 256, 256, row);
        if (failed(t, env)) break;
        bool rest_empty = true, ours_ok = true, any_cleared = false;
        for (int i = DOG_CELLS; i < 256; i++)
            if (row[i]) { rest_empty = false; break; }
        for (int i = 0; i < DOG_CELLS; i++) {
            ours_ok &= row[i] == 0 || row[i] == cell_width(i);
            any_cleared |= row[i] == 0;
        }
        bool owned = t->IsSameObject(env, font, s.font) && t->IsSameObject(env, widths, s.widths) &&
                     t->IsSameObject(env, page, s.location) && t->IsSameObject(env, texture, s.texture) && ours_ok && rest_empty;
        if (!owned) {
            g_conflict = true;
            g_code_point = 0;
            t->PopLocalFrame(env, 0);
            release(jvm, rest_empty);   // a pack that now owns the page keeps its widths
            return;
        }
        if (any_cleared) {   // resource reload re-read glyph_sizes.bin
            jbyte widths_row[DOG_CELLS];
            for (int c = 0; c < DOG_CELLS; c++) widths_row[c] = cell_width(c);
            t->SetByteArrayRegion(env, s.widths, s.page * 256, DOG_CELLS, widths_row);
            failed(t, env);
        }
    } while (false);
    t->PopLocalFrame(env, 0);
}

extern "C" void slinky_chat_glyph_release(Jvm *jvm) {
    g_code_point = 0;
    if (!jvm || !jvm->env) return;
    if(g_lease.texture)release(jvm, true);
    // The two dog textures are deliberately not deleted here: shutdown handlers are not guaranteed to run on the thread that
    // owns the GL context, and a GL call without one can crash the driver. Two small textures are left to the process.
}

// ------------------------------------------------------------------------------------------------------------
// chat line
// ------------------------------------------------------------------------------------------------------------
// UTF-8 (1..3 byte sequences) -> UTF-16; returns the number of units written
static int utf8_to_utf16(const char *s, jchar *out, int cap) {
    int n = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p && n < cap) {
        unsigned c = *p;
        if (c < 0x80) {
            out[n++] = (jchar)c;
            p++;
        } else if ((c & 0xe0) == 0xc0 && (p[1] & 0xc0) == 0x80) {
            out[n++] = (jchar)(((c & 0x1f) << 6) | (p[1] & 0x3f));
            p += 2;
        } else if ((c & 0xf0) == 0xe0 && (p[1] & 0xc0) == 0x80 && (p[2] & 0xc0) == 0x80) {
            out[n++] = (jchar)(((c & 0x0f) << 12) | ((p[1] & 0x3f) << 6) | (p[2] & 0x3f));
            p += 3;
        } else {
            out[n++] = (jchar)'?';
            p++;
        }
    }
    return n;
}

extern "C" void slinky_chat_print(Jvm *jvm, const char *formatted_text) {
    if (!jvm || !jvm->env || !jvm->ids || !formatted_text) return;
    JNIEnv *env = jvm->env;
    Tbl *t = slinky_jni(env);
    if (!jvm->ids->ChatComponentText || !jvm->ids->ChatComponentText__init_ || !jvm->ids->EntityPlayerSP_addChatMessage) return;
    if (t->PushLocalFrame(env, 8) < 0) {
        failed(t, env);
        return;
    }
    static jchar buf[1024];
    int n = 0;
    unsigned cp = g_code_point;
    if (cp && (!g_lease.texture || slinky_client_is_lunar(jvm))) cp = 0;   // the glyph only with a live lease, never on Lunar
    if (cp) {
        buf[n++] = 0xa7; buf[n++] = 'f';   // just the dog, no brackets
        for (int c = 0; c < DOG_CELLS; c++) buf[n++] = (jchar)(cp + (unsigned)c);
        buf[n++] = 0xa7; buf[n++] = 'r';
        buf[n++] = ' ';
        buf[n++] = 0xa7; buf[n++] = '7';
    } else {
        n += utf8_to_utf16("\xc2\xa7" "6[Slinky]\xc2\xa7r \xc2\xa7" "7", buf + n, 64);
    }
    n += utf8_to_utf16(formatted_text, buf + n, (int)(sizeof buf / sizeof buf[0]) - n);
    jobject mc = get_minecraft(jvm);
    jobject player = mc && !failed(t, env) ? get_local_player(jvm, mc) : 0;
    if (!failed(t, env) && player) {
        jstring str = t->NewString(env, buf, n);
        if (!failed(t, env) && str) {
            jobject component = java_new_chat_component_text_init(jvm, str);
            if (!failed(t, env) && component) {
                java_call_entity_player_sp_add_chat_message(jvm, player, component);
                failed(t, env);
            }
        }
    }
    t->PopLocalFrame(env, 0);
}

// ------------------------------------------------------------------------------------------------------------
// Notifications (logic/visual/notifications.cpp ring buffer; same push as Shop Helper's)
// ------------------------------------------------------------------------------------------------------------
struct SlNote { int kind; char text[0x68]; float age; };
static_assert(sizeof(SlNote) == 0x70, "note");
extern "C" unsigned long long active_notification_count, notifications_head;
extern "C" SlNote notification_queue[10];

extern "C" void slinky_notify(const char *formatted_text) {
    if (!formatted_text) return;
    unsigned long long head = notifications_head, n = active_notification_count;
    SlNote *note = &notification_queue[(n + head) % 10];
    note->kind = 1;
    note->age = 0;
    int k = 0;
    const unsigned char *p = (const unsigned char *)formatted_text;
    while (*p && k < (int)sizeof note->text - 4) {
        if (p[0] == 0xc2 && p[1] == 0xa7) {   // formatting code: drop it and its letter
            p += 2;
            if (*p) p++;
            continue;
        }
        note->text[k++] = (char)*p++;
    }
    // never end inside a UTF-8 sequence
    while (k > 0 && ((unsigned char)note->text[k - 1] & 0xc0) == 0x80) {
        int start = k - 1;
        while (start > 0 && ((unsigned char)note->text[start] & 0xc0) == 0x80) start--;
        unsigned lead = (unsigned char)note->text[start];
        int need = (lead & 0xe0) == 0xc0 ? 2 : (lead & 0xf0) == 0xe0 ? 3 : (lead & 0xf8) == 0xf0 ? 4 : 1;
        if (k - start >= need) break;
        k = start;
    }
    note->text[k] = 0;
    if (n == 10) notifications_head = head + 1;
    else active_notification_count = n + 1;
}

// ------------------------------------------------------------------------------------------------------------
// ping
// ------------------------------------------------------------------------------------------------------------
static jmethodID m_play_sound;
static bool s_sound_looked_up;
extern "C" void slinky_play_ping(Jvm *jvm) {
    if (!jvm || !jvm->env || !jvm->ids || jvm->ids->variant == 0) return;
    JNIEnv *env = jvm->env;
    Tbl *t = slinky_jni(env);
    if (!s_sound_looked_up) {
        s_sound_looked_up = true;
        jmethodID mid = 0;
        m_play_sound = ext_method(jvm, &mid, jvm->ids->Entity, {"a", "playSound", "func_85030_a"},
                                  {"(Ljava/lang/String;FF)V", "(Ljava/lang/String;FF)V", "(Ljava/lang/String;FF)V"}, false);
    }
    if (!m_play_sound) return;
    if (t->PushLocalFrame(env, 4) < 0) {
        failed(t, env);
        return;
    }
    jobject mc = get_minecraft(jvm);
    jobject player = mc && !failed(t, env) ? get_local_player(jvm, mc) : 0;
    if (!failed(t, env) && player) {
        jstring s = t->NewStringUTF(env, "note.pling");
        if (!failed(t, env) && s) {
            t->CallVoidMethod(env, player, m_play_sound, s, 1.0, 1.0);   // float varargs are passed as double
            failed(t, env);
        }
    }
    t->PopLocalFrame(env, 0);
}


// Inline rendering: called by FontRenderer at the real glyph draw site, with its current GL transform/color.
// The first leased cell paints the whole dog; the remaining transparent cells only advance the text cursor.
extern "C" void slinky_chat_inline_hook_state(bool ready);
extern "C" bool slinky_chat_inline_prepare(Jvm *jvm){
    if(!jvm||!jvm->env||!jvm->ids||!jvm->ids->variant)return false;
    // Lunar: no FontRenderer retransform at all (its mixin'd Java 17 FontRenderer and own text renderer are not
    // proven safe for the call-site rewrite / raw GL quad); the chat prefix stays text there.
    if(slinky_client_is_lunar(jvm)){slinky_chat_inline_hook_state(false);return false;}
    c_font=jvm->ids->FontRenderer;
    if(!c_font)return false;
    m_inline_original=ext_method(jvm,&m_inline_original,c_font,{"b","renderUnicodeChar","func_78277_a"},{"(CZ)F","(CZ)F","(CZ)F"},false);
    f_inline_x=ext_field(jvm,&f_inline_x,c_font,{"i","posX","field_78295_j"},{"F","F","F"},false);
    f_inline_y=ext_field(jvm,&f_inline_y,c_font,{"j","posY","field_78296_k"},{"F","F","F"},false);
    return c_font&&m_inline_original&&f_inline_x&&f_inline_y;
}
extern "C" void slinky_chat_inline_hook_state(bool ready){__atomic_store_n(&g_inline_ready,(unsigned)ready,__ATOMIC_RELEASE);}
static bool inline_images(){
    if(g_inline_images[0]&&g_inline_images[1])return true;
    if(!pGlGenTextures||!pGlBindTexture||!pGlTexImage2D||!pGlTexParameteri||!pGlGetIntegerv||!pGlGetFloatv||!pGlColor4f||!pGlBegin||!pGlEnd||!pGlTexCoord2f||!pGlVertex2f)return false;
    int old;glGetIntegerv(GL_TEXTURE_BINDING_2D,&old);
    char detail[chat_dog::DH][chat_dog::DW];chat_dog::build_detail(detail);
    static unsigned char rgba[chat_dog::CANVAS_W*chat_dog::CANVAS_H*4];
    glGenTextures(2,g_inline_images);
    for(int variant=0;variant<2;variant++){
        glBindTexture(GL_TEXTURE_2D,g_inline_images[variant]);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
        for(int y=0;y<chat_dog::CANVAS_H;y++)for(int x=0;x<chat_dog::CANVAS_W;x++){
            unsigned argb=variant?chat_dog::detail_texel(detail,x,y):chat_dog::texel(x,y);
            int i=(y*chat_dog::CANVAS_W+x)*4;rgba[i]=argb>>16;rgba[i+1]=argb>>8;rgba[i+2]=argb;rgba[i+3]=argb>>24;
        }
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,chat_dog::CANVAS_W,chat_dog::CANVAS_H,0,GL_RGBA,GL_UNSIGNED_BYTE,rgba);
    }
    glBindTexture(GL_TEXTURE_2D,old);return g_inline_images[0]&&g_inline_images[1];
}
static void inline_release_images(){
    if(pGlDeleteTextures && (g_inline_images[0]||g_inline_images[1]))glDeleteTextures(2,g_inline_images);
    g_inline_images[0]=g_inline_images[1]=0;
}
extern "C" float hook_render_unicode_char(JNIEnv *env,jclass,jobject font,jchar ch,jboolean italic){
    auto t=slinky_jni(env);unsigned mark=g_code_point;
    if(!m_inline_original)return 0.0f;   // never installed without it; no null jmethodID to JNI
    if(!mark||ch<mark||ch>=mark+DOG_CELLS||!g_inline_images[0]||!g_inline_images[1]||!t->IsSameObject(env,font,g_lease.font))
        return t->CallFloatMethod(env,font,m_inline_original,ch,(int)italic);
    int cell=(int)ch-(int)mark;
    if(cell==0){
        float x=t->GetFloatField(env,font,f_inline_x),y=t->GetFloatField(env,font,f_inline_y);
        if(t->ExceptionCheck(env))return 0; // preserve Java's pending exception
        float colour[4],matrix[16];glGetFloatv(0x0b00,colour);glGetFloatv(0x0ba6,matrix);
        float scale2=matrix[0]*matrix[0]+matrix[1]*matrix[1];
        int texture;glGetIntegerv(GL_TEXTURE_BINDING_2D,&texture);
        glBindTexture(GL_TEXTURE_2D,g_inline_images[scale2>=3.0f?1:0]);
        // The prefix is grey (2/3 white). Preserve the real shadow pass and opacity, with the asset's own colors.
        float light=colour[0];if(colour[1]>light)light=colour[1];if(colour[2]>light)light=colour[2];light*=1.5f;if(light>1)light=1;
        ((void (*)(float,float,float,float))pGlColor4f)(light,light,light,colour[3]);
        float skew=italic?1.0f:0.0f;
        auto vertex=[&](float u,float v,float px,float py){((void (*)(float,float))pGlTexCoord2f)(u,v);((void (*)(float,float))pGlVertex2f)(px,py);};
        ((void (*)(unsigned))pGlBegin)(5);
        vertex(0,0,x+skew,y);vertex(0,1,x-skew,y+8);
        vertex(1,0,x+chat_dog::ART_W+skew,y);vertex(1,1,x+chat_dog::ART_W-skew,y+8);
        ((void (*)())pGlEnd)();
        glBindTexture(GL_TEXTURE_2D,texture);
        ((void (*)(float,float,float,float))pGlColor4f)(colour[0],colour[1],colour[2],colour[3]);
    }
    return (float)cell_advance(cell);
}
// Kept as no-ops for the existing module event descriptors. There is no second-pass dog overlay.
extern "C" void slinky_chat_dog_hud_tick(void *){}
extern "C" void slinky_chat_dog_hud_render(void *){}
