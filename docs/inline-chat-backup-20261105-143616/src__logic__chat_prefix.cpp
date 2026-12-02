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
// The dog: the chat overlay (EV_HUD_TICK / EV_HUD_RENDER, the client's NanoVG overlay composited at the end of
// updateDisplay) finds the visible chat lines that hold the placeholders by replaying GuiNewChat.drawChat's layout
// (scroll position, line count, chat scale, fade and opacity, chat-open view, GUI scale) and draws one seamless
// anti-aliased 144 x 32 texel image over each slot - no 1 px glyph spacing through it.
// If the page, any of those Java members or the overlay is missing, the prefix is the text "§6[Slinky]§r ".
#include "slinky/newmod.h"
#include "slinky/chat_prefix.h"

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
    // chat layout (GuiIngame / GuiNewChat / ChatLine / GameSettings), for the overlay
    cls = 0; c_ingame = ext_class(jvm, &cls, {"avo", "net/minecraft/client/gui/GuiIngame", "net/minecraft/client/gui/GuiIngame"});
    cls = 0; c_chat = ext_class(jvm, &cls, {"avt", "net/minecraft/client/gui/GuiNewChat", "net/minecraft/client/gui/GuiNewChat"});
    cls = 0; c_line = ext_class(jvm, &cls, {"ava", "net/minecraft/client/gui/ChatLine", "net/minecraft/client/gui/ChatLine"});
    cls = 0; c_gui_chat = ext_class(jvm, &cls, {"awv", "net/minecraft/client/gui/GuiChat", "net/minecraft/client/gui/GuiChat"});
    fid = 0; f_chat_gui = ext_field(jvm, &fid, c_ingame, {"l", "persistantChatGUI", "field_73840_e"},
                                    {"Lavt;", "Lnet/minecraft/client/gui/GuiNewChat;", "Lnet/minecraft/client/gui/GuiNewChat;"}, false);
    fid = 0; f_update_counter = ext_field(jvm, &fid, c_ingame, {"n", "updateCounter", "field_73837_f"}, {"I", "I", "I"}, false);
    fid = 0; f_drawn_lines = ext_field(jvm, &fid, c_chat, {"i", "drawnChatLines", "field_146253_i"},
                                       {"Ljava/util/List;", "Ljava/util/List;", "Ljava/util/List;"}, false);
    fid = 0; f_scroll = ext_field(jvm, &fid, c_chat, {"j", "scrollPos", "field_146250_j"}, {"I", "I", "I"}, false);
    mid = 0; m_line_count = ext_method(jvm, &mid, c_chat, {"i", "getLineCount", "func_146232_i"}, {"()I", "()I", "()I"}, false);
    mid = 0; m_chat_scale = ext_method(jvm, &mid, c_chat, {"h", "getChatScale", "func_146244_h"}, {"()F", "()F", "()F"}, false);
    mid = 0; m_line_counter = ext_method(jvm, &mid, c_line, {"b", "getUpdatedCounter", "func_74540_b"}, {"()I", "()I", "()I"}, false);
    mid = 0; m_line_component = ext_method(jvm, &mid, c_line, {"a", "getChatComponent", "func_151461_a"},
                                           {"()Leu;", "()Lnet/minecraft/util/IChatComponent;", "()Lnet/minecraft/util/IChatComponent;"}, false);
    fid = 0; f_chat_visibility = ext_field(jvm, &fid, ids->GameSettings, {"m", "chatVisibility", "field_74343_n"},
                                           {"Lwn$b;", "Lnet/minecraft/entity/player/EntityPlayer$EnumChatVisibility;",
                                            "Lnet/minecraft/entity/player/EntityPlayer$EnumChatVisibility;"}, false);
    fid = 0; f_chat_opacity = ext_field(jvm, &fid, ids->GameSettings, {"q", "chatOpacity", "field_74357_r"}, {"F", "F", "F"}, false);
    fid = 0; f_gui_scale = ext_field(jvm, &fid, ids->GameSettings, {"aL", "guiScale", "field_74335_Z"}, {"I", "I", "I"}, false);
    fid = 0; f_hide_gui = ext_field(jvm, &fid, ids->GameSettings, {"aA", "hideGUI", "field_74319_N"}, {"Z", "Z", "Z"}, false);
    mid = 0; m_unicode = ext_method(jvm, &mid, c_font, {"a", "getUnicodeFlag", "func_82883_a"}, {"()Z", "()Z", "()Z"}, false);
    failed(t, jvm->env);
    bool chat_ok = c_ingame && c_chat && c_line && c_gui_chat && f_chat_gui && f_update_counter && f_drawn_lines && f_scroll &&
                   m_line_count && m_chat_scale && m_line_counter && m_line_component && f_chat_visibility && f_chat_opacity &&
                   f_gui_scale && f_hide_gui && m_unicode && ids->Minecraft_ingameGUI && ids->Minecraft_gameSettings &&
                   ids->Minecraft_currentScreen && ids->Minecraft_displayWidth && ids->Minecraft_displayHeight &&
                   ids->FontRenderer_getStringWidth && ids->IChatComponent_getFormattedText && ids->Enum_ordinal && ids->List_get &&
                   ids->List_size;
    s_ok = c_font && f_font && f_widths && f_pages && f_engine && m_char_width && f_map_objects && c_location && c_texture &&
           m_location_ctor && m_texture_ctor && m_texture_data && m_update && m_delete && c_map && m_get && m_put && m_remove && chat_ok;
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
    if (!jvm || !jvm->env || !g_lease.texture) return;
    release(jvm, true);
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
    if (cp) {
        buf[n++] = 0xa7; buf[n++] = '7'; buf[n++] = '[';   // grey brackets, as Hypixel / Stitch prefixes
        buf[n++] = 0xa7; buf[n++] = 'f';
        for (int c = 0; c < DOG_CELLS; c++) buf[n++] = (jchar)(cp + (unsigned)c);
        buf[n++] = 0xa7; buf[n++] = '7'; buf[n++] = ']';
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

// ------------------------------------------------------------------------------------------------------------
// chat overlay: the seamless dog over the placeholder slot of every visible chat line (game thread)
// ------------------------------------------------------------------------------------------------------------
extern "C" {
#include "nanovg.h"
}
struct DogSlot { float x, y, scale, alpha; };   // display pixels (top-left), GUI px -> display px factor, 0..1
static const int MAX_SLOTS = 100;
static DogSlot g_slots[MAX_SLOTS];
static int g_slot_count;
static int g_display_w;
static double g_tick_at = -1.0, g_render_at = -1.0;
static bool g_overlay_drawn;
static NVGcontext *g_image_ctx;
static int g_image, g_detail_image;

struct HudTickEv { int type; int padding_04; void *ctx; unsigned flags; float dt; };
struct HudRenderEv { long long type; void *ctx; void *gui; float dt; };
struct OverlayTarget { void *nvg; double t; int w, h; float sw, sh; float scale; };   // frame_render_target prefix

// GuiNewChat.drawChat layout, replayed: which lines are drawn, where, and how transparent
static void collect_slots(Jvm *jvm, jobject mc) {
    g_slot_count = 0;
    JIds *ids = jvm->ids;
    JNIEnv *env = jvm->env;
    Tbl *t = slinky_jni(env);
    if (t->PushLocalFrame(env, 64) < 0) {
        failed(t, env);
        return;
    }
    do {
        jobject settings = t->GetObjectField(env, mc, ids->Minecraft_gameSettings);
        jobject screen = t->GetObjectField(env, mc, ids->Minecraft_currentScreen);
        jobject ingame = t->GetObjectField(env, mc, ids->Minecraft_ingameGUI);
        jobject font = t->GetObjectField(env, mc, f_font);
        if (failed(t, env) || !settings || !ingame || !font) break;
        bool chat_open = screen && t->IsInstanceOf(env, screen, c_gui_chat);
        // GuiIngame still draws the fading HUD chat behind inventory / pause screens. Only
        // GuiChat changes line count, scroll and opacity; a different screen does not hide it.
        if (!screen && t->GetBooleanField(env, settings, f_hide_gui)) break;   // F1: no HUD
        jobject vis = t->GetObjectField(env, settings, f_chat_visibility);
        if (failed(t, env) || !vis || t->CallIntMethod(env, vis, ids->Enum_ordinal) == 2) break;   // HIDDEN
        jobject chat = t->GetObjectField(env, ingame, f_chat_gui);
        if (failed(t, env) || !chat) break;
        jobject lines = t->GetObjectField(env, chat, f_drawn_lines);
        if (failed(t, env) || !lines) break;
        int size = t->CallIntMethod(env, lines, ids->List_size);
        int scroll = t->GetIntField(env, chat, f_scroll);
        int max_lines = t->CallIntMethod(env, chat, m_line_count);
        float chat_scale = t->CallFloatMethod(env, chat, m_chat_scale);
        int counter = t->GetIntField(env, ingame, f_update_counter);
        float opacity = t->GetFloatField(env, settings, f_chat_opacity) * 0.9f + 0.1f;
        // ScaledResolution
        int dw = t->GetIntField(env, mc, ids->Minecraft_displayWidth), dh = t->GetIntField(env, mc, ids->Minecraft_displayHeight);
        int gs = t->GetIntField(env, settings, f_gui_scale);
        bool unicode = t->CallBooleanMethod(env, font, m_unicode) != 0;
        if (failed(t, env) || size <= 0 || dw <= 0 || dh <= 0) break;
        int sf = 1, limit = gs == 0 ? 1000 : gs;
        while (sf < limit && dw / (sf + 1) >= 320 && dh / (sf + 1) >= 240) sf++;
        if (unicode && sf % 2 != 0 && sf != 1) sf--;
        int scaled_h = (dh + sf - 1) / sf;   // MathHelper.ceiling_double_int(dh / sf)
        g_display_w = dw;
        jchar mark = (jchar)g_code_point;
        for (int i = 0; i + scroll < size && i < max_lines && g_slot_count < MAX_SLOTS; i++) {
            if (t->PushLocalFrame(env, 8) < 0) {
                failed(t, env);
                break;
            }
            do {
                jobject line = t->CallObjectMethod(env, lines, ids->List_get, i + scroll);
                if (failed(t, env) || !line) break;
                int age = counter - t->CallIntMethod(env, line, m_line_counter);
                if (failed(t, env) || (age >= 200 && !chat_open)) break;
                double fade = 1.0 - (double)age / 200.0;
                fade *= 10.0;
                if (fade < 0.0) fade = 0.0;
                if (fade > 1.0) fade = 1.0;
                fade *= fade;
                int alpha = (int)(255.0 * fade);
                if (chat_open) alpha = 255;
                alpha = (int)((float)alpha * opacity);
                if (alpha <= 3) break;
                jobject comp = t->CallObjectMethod(env, line, m_line_component);
                if (failed(t, env) || !comp) break;
                jstring text = (jstring)t->CallObjectMethod(env, comp, ids->IChatComponent_getFormattedText);
                if (failed(t, env) || !text) break;
                jsize n = t->GetStringLength(env, text);
                if (n > 512) n = 512;
                jchar u[512];
                t->GetStringRegion(env, text, 0, n, u);
                if (failed(t, env)) break;
                int at = -1;
                for (int k = 0; k + DOG_CELLS <= n && at < 0; k++) {
                    bool all = true;
                    for (int c = 0; c < DOG_CELLS; c++) all = all && u[k + c] == (jchar)(mark + c);
                    if (all) at = k;
                }
                if (at < 0) break;
                jstring before = t->NewString(env, u, at);
                int text_x = before ? t->CallIntMethod(env, font, ids->FontRenderer_getStringWidth, before) : 0;
                if (failed(t, env)) break;
                // GuiIngame: translate(0, scaledHeight - 48); drawChat: translate(2, 20), scale(chatScale), line i at y = -i*9 - 8
                float gx = 2.0f + (float)text_x * chat_scale;
                float gy = (float)(scaled_h - 48) + 20.0f + (float)(-i * 9 - 8) * chat_scale;
                g_slots[g_slot_count++] = {gx * (float)sf, gy * (float)sf, chat_scale * (float)sf, (float)alpha / 255.0f};
            } while (false);
            failed(t, env);
            t->PopLocalFrame(env, 0);
        }
    } while (false);
    failed(t, env);
    t->PopLocalFrame(env, 0);
}

// EV_HUD_TICK (both modules call it; runs once per frame)
extern "C" void slinky_chat_dog_hud_tick(void *event) {
    HudTickEv *e = (HudTickEv *)event;
    if (!e || !e->ctx) return;
    Ctx *ctx = (Ctx *)e->ctx;
    double now = time_now();
    if (g_tick_at < 0.0 || now - g_tick_at > 0.0005) {
        g_tick_at = now;
        g_slot_count = 0;
        Jvm *jvm = (Jvm *)ctx->jvm;
        if (g_code_point && jvm && jvm->env && jvm->ids && ctx->minecraft && ctx->world && ctx->player) collect_slots(jvm, (jobject)ctx->minecraft);
    }
    if (g_slot_count) {
        e->flags |= 3;   // draw the overlay and repaint it this frame (chat fades / scrolls)
        g_overlay_drawn = true;
    } else if (g_overlay_drawn) {
        e->flags |= 2;   // one clean repaint after the last dog left the screen
        g_overlay_drawn = false;
    }
}

// EV_HUD_RENDER (both modules call it; draws once per frame)
extern "C" void slinky_chat_dog_hud_render(void *event) {
    HudRenderEv *e = (HudRenderEv *)event;
    if (!e || !g_slot_count || g_tick_at == g_render_at) return;
    OverlayTarget *rend = (OverlayTarget *)e->gui;
    if (!rend || !rend->nvg || rend->w <= 0 || rend->h <= 0 || g_display_w <= 0) return;
    g_render_at = g_tick_at;
    NVGcontext *nvg = (NVGcontext *)rend->nvg;
    if (g_image_ctx != nvg || !g_image) {
        static unsigned char rgba[chat_dog::CANVAS_W * chat_dog::CANVAS_H * 4];
        char detail[chat_dog::DH][chat_dog::DW];
        chat_dog::build_detail(detail);
        for (int variant = 0; variant < 2; variant++) {
        for (int y = 0; y < chat_dog::CANVAS_H; y++)
            for (int x = 0; x < chat_dog::CANVAS_W; x++) {
                unsigned p = variant ? chat_dog::detail_texel(detail, x, y) : chat_dog::texel(x, y);
                unsigned char *o = &rgba[(y * chat_dog::CANVAS_W + x) * 4];
                o[0] = (unsigned char)(p >> 16);
                o[1] = (unsigned char)(p >> 8);
                o[2] = (unsigned char)p;
                o[3] = (unsigned char)(p >> 24);
            }
        int image = nvgCreateImageRGBA(nvg, chat_dog::CANVAS_W, chat_dog::CANVAS_H, NVG_IMAGE_NEAREST, rgba);
        if (variant) g_detail_image = image; else g_image = image;
        }   // crisp pixel art
        g_image_ctx = nvg;
        if (!g_image) return;
    }
    float scale = rend->scale > 0.0f ? rend->scale : 1.0f;
    float k = (float)rend->w / (float)g_display_w / scale;   // display px -> overlay units
    for (int i = 0; i < g_slot_count; i++) {
        const DogSlot &s = g_slots[i];
        float x = s.x * k, y = s.y * k;
        float w = (float)chat_dog::ART_W * s.scale * k, h = 8.0f * s.scale * k;
        NVGpaint paint = nvgImagePattern(nvg, x, y, w, h, 0.0f, s.scale >= 2.0f && g_detail_image ? g_detail_image : g_image, s.alpha);
        nvgBeginPath(nvg);
        nvgRect(nvg, x, y, w, h);
        nvgFillPaint(nvg, paint);
        nvgFill(nvg);
    }
}
