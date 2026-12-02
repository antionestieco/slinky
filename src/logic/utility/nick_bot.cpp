// Nick Bot - port of OpenJade's Nick Bot (jade/client/module/other/NickBot.java). Settings: src/modules/utility/nick_bot.cpp.
//
// Jade, step by step:
//   enable: load the rules, send "/nick reuse" and wait (5 s at most) for "You are now nicked as <nick>." to learn the
//           current nick (never claimed again); the replies are hidden.
//   every tick in a world (Jade onPreUpdate):
//     a nick book is open (GuiScreenBook): read the generated nick (the line after "you:"); a wanted nick is claimed
//       with "/nick actuallyset <nick>" (Auto claim) or announced, and the module turns off; any other nick is counted
//       and the book is closed.
//     in limbo (the dimension "The End"): "/l <random lobby>" every 5 s.
//     in a lobby (a trapped chest in hotbar slot 5): every "Nick interval" ticks "/nick help setrandom"; with "Lobby
//       change every" set (1..99), after that many nicks the lobby selector (hotbar slot 9) is opened and the first
//       green "Lobby #" entry is clicked.
//   Wanted: 4 letters | a tripled vowel | "_" at either end | custom rules (exact names, starts / ends / contains),
//   never the current nick.
// Slinky seams: chat replies are read from S02PacketChat on the netty thread (dropped there, the Jade cancel); client
// messages use the Slinky chat prefix; the rules file is %USERPROFILE%\.slinky\nickbot.json (Jade: its data folder).
#include "slinky/newmod.h"
#include "slinky/chat_prefix.h"
#include "slinky/cjson.h"

extern "C" ModDesc nick_bot_module;
extern "C" NumSetting nick_bot_interval, nick_bot_reset;
extern "C" BoolSetting nick_bot_auto_claim, nick_bot_vowels, nick_bot_four, nick_bot_underscore, nick_bot_custom;
extern "C" const char str_slinky_in_profiles[];   // ".slinky"

FN(double, time_now, ());
FN(void, queue_module_toggle, (void *module_manager, void *module, int enabled));
FN(void, java_call_minecraft_right_click_mouse, (Jvm *jvm, void *minecraft));
FN(int, settings_path, (wchar_t **path));
FN(int, settings_path_append, (wchar_t **path, const char *suffix));
FN(int, settings_path_ensure, (wchar_t **path));
FN(int, read_text_file, (wchar_t **path, char **data));
FN(int, write_text_file, (wchar_t **path, const char *data, bool overwrite));
FN(void, free_path, (wchar_t **path));
FN(void, libc_free, (void *ptr));
FN(cJSON *, cjson_parse, (const char *text));
FN(void, cjson_delete, (cJSON *object));
FN(cJSON *, cjson_get_object_item, (const cJSON *object, const char *name));

typedef unsigned long long u64;
static u64 now_ms() { return (u64)(time_now() * 1000.0); }

// ---- strings ----
static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
static bool starts(const char *s, const char *p) { while (*p) if (*s++ != *p++) return false; return true; }
static bool ends(const char *s, const char *p) { int a = slen(s), b = slen(p); if (a < b) return false; s += a - b; while (*p) if (*s++ != *p++) return false; return true; }
static bool contains(const char *s, const char *p) { if (!*p) return true; for (; *s; s++) if (starts(s, p)) return true; return false; }
static char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c; }
static bool seq(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static void scopy(char *d, int cap, const char *s) { int i = 0; for (; s[i] && i < cap - 1; i++) d[i] = s[i]; d[i] = 0; }
static void scat(char *d, int cap, const char *s) { int n = slen(d); scopy(d + n, cap - n, s); }
static void lower_in_place(char *s) { for (; *s; s++) *s = lower(*s); }
static void trim_in_place(char *s) {
    int n = slen(s), a = 0;
    while (a < n && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) a++;
    while (n > a && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) n--;
    int k = 0;
    for (int i = a; i < n; i++) s[k++] = s[i];
    s[k] = 0;
}
static void fmt_int(char *out, int v) {
    char d[12];
    int m = 0;
    unsigned u = v < 0 ? 0u : (unsigned)v;
    do { d[m++] = (char)('0' + u % 10); u /= 10; } while (u);
    int k = 0;
    while (m) out[k++] = d[--m];
    out[k] = 0;
}

// ---- rules (nickbot.json) ----
enum { RULES = 64, RULE_CAP = 32 };
struct Rules { int n; char s[RULES][RULE_CAP]; };
static Rules r_names, r_starts, r_ends, r_contains, r_lobbies;
static const char *const DEFAULT_LOBBIES[] = {"mw", "blitz", "sw", "bw", "mm", "bb", "duels", "s", "classic", "arcade", "uhc", "tnt", "ww", "prototype"};
static const int DEFAULT_LOBBY_N = sizeof DEFAULT_LOBBIES / sizeof DEFAULT_LOBBIES[0];
static const char DEFAULT_JSON[] =
    "{\n"
    "  \"_instructions\": [\n"
    "    \"Turn Nick Bot off and on again after saving to load the changes.\",\n"
    "    \"names: exact nicknames to claim, not case sensitive\",\n"
    "    \"startsWith, endsWith, contains: parts of a nickname to claim, not case sensitive\",\n"
    "    \"lobbies: the /l lobbies to go to from limbo\",\n"
    "    \"turn on Custom rules in Nick Bot's settings\"\n"
    "  ],\n"
    "  \"names\": [],\n"
    "  \"startsWith\": [],\n"
    "  \"endsWith\": [],\n"
    "  \"contains\": [],\n"
    "  \"lobbies\": [\"mw\", \"blitz\", \"sw\", \"bw\", \"mm\", \"bb\", \"duels\", \"s\", \"classic\", \"arcade\", \"uhc\", \"tnt\", \"ww\", \"prototype\"]\n"
    "}\n";

static bool rules_path(wchar_t **out) {
    wchar_t *p = 0;
    if (settings_path(&p)) return false;
    if (settings_path_append(&p, str_slinky_in_profiles) || settings_path_ensure(&p) || settings_path_append(&p, "nickbot.json")) {
        free_path(&p);
        return false;
    }
    *out = p;
    return true;
}
static void read_list(cJSON *root, const char *key, Rules &out) {
    out.n = 0;
    cJSON *arr = cjson_get_object_item(root, key);
    if (!arr) return;
    for (cJSON *it = arr->child; it && out.n < RULES; it = it->next) {
        if (!it->valuestring) continue;
        char v[RULE_CAP];
        scopy(v, RULE_CAP, it->valuestring);
        trim_in_place(v);
        lower_in_place(v);
        if (!v[0]) continue;
        bool dup = false;
        for (int i = 0; i < out.n && !dup; i++) dup = seq(out.s[i], v);
        if (!dup) scopy(out.s[out.n++], RULE_CAP, v);
    }
}
// Jade loadCustomChecks: create the default file when missing, then read the lists (lobbies: defaults when empty)
static bool load_rules() {
    r_names.n = r_starts.n = r_ends.n = r_contains.n = r_lobbies.n = 0;
    wchar_t *p;
    if (!rules_path(&p)) return false;
    char *data = 0;
    if (read_text_file(&p, &data) || !data) {
        write_text_file(&p, DEFAULT_JSON, false);
        free_path(&p);
        return true;
    }
    free_path(&p);
    cJSON *root = cjson_parse(data);
    libc_free(data);
    if (!root) return false;
    read_list(root, "names", r_names);
    read_list(root, "startsWith", r_starts);
    read_list(root, "endsWith", r_ends);
    read_list(root, "contains", r_contains);
    read_list(root, "lobbies", r_lobbies);
    cjson_delete(root);
    return true;
}

// ---- state (game thread unless noted) ----
static volatile unsigned char s_running;     // Jade lzL
static volatile unsigned char s_awaiting;    // awaitingNickResponse (written on netty too)
static volatile unsigned char s_nick_ready;  // netty -> game: s_current_nick was set ("You are now nicked as")
static char s_current_nick[32];              // xm8 (written on netty before s_nick_ready)
static bool s_selector;                      // mmat
static int s_ticks, s_last_nick_tick, s_attempts, s_generated;
static u64 s_last_lobby_cmd, s_selector_opened, s_request_start;
static u64 s_rng = 0x9e3779b97f4a7c15ull;

static void reset_state() {
    __atomic_store_n(&s_running, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&s_awaiting, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&s_nick_ready, 0, __ATOMIC_RELEASE);
    s_current_nick[0] = 0;
    s_selector = false;
    s_ticks = s_last_nick_tick = s_attempts = s_generated = 0;
    s_last_lobby_cmd = s_selector_opened = s_request_start = 0;
}
static int random_int(int n) {
    s_rng ^= now_ms() * 0x2545f4914f6cdd1dull;
    s_rng ^= s_rng << 13; s_rng ^= s_rng >> 7; s_rng ^= s_rng << 17;
    return n > 0 ? (int)(s_rng % (u64)n) : 0;
}

// ---- Java ----
struct J { Jvm *jvm; JNIEnv *env; const JNINativeInterface_ *t; JIds *ids; Ctx *ctx; };
static inline bool exc(J &j) {
    if (!j.t->ExceptionCheck(j.env)) return false;
    j.t->ExceptionClear(j.env);
    return true;
}
static inline void del(J &j, jobject o) { if (o) j.t->DeleteLocalRef(j.env, o); }

static bool looked_up, core_ok;
static jclass c_s02, c_book, c_player_sp, c_container, c_container_chest, c_tag_list, c_provider;
static jfieldID f_chat, f_book_lines, f_book_pages, f_provider, f_open_container, f_window_id;
static jmethodID m_unformatted, m_send_chat, m_close_screen, m_dim_name, m_get_name, m_get_size, m_display_name, m_window_click,
    m_tag_count, m_tag_string;
static volatile unsigned char s02_ready;   // c_s02 / f_chat / m_unformatted resolved (read on netty)

static void lookup(J &j) {
    if (looked_up) return;
    looked_up = true;
    Jvm *jvm = j.jvm;
    JIds *ids = j.ids;
    ext_class(jvm, &c_s02, {"fy", "net/minecraft/network/play/server/S02PacketChat", "net/minecraft/network/play/server/S02PacketChat"});
    if (c_s02) ext_field(jvm, &f_chat, c_s02, {"a", "chatComponent", "field_148919_a"}, {"Leu;", "Lnet/minecraft/util/IChatComponent;", "Lnet/minecraft/util/IChatComponent;"}, false);
    if (ids->IChatComponent) ext_method(jvm, &m_unformatted, ids->IChatComponent, {"c", "getUnformattedText", "func_150260_c"}, {"()Ljava/lang/String;", "()Ljava/lang/String;", "()Ljava/lang/String;"}, false);
    ext_class(jvm, &c_book, {"ayo", "net/minecraft/client/gui/GuiScreenBook", "net/minecraft/client/gui/GuiScreenBook"});
    if (c_book) {
        ext_field(jvm, &f_book_lines, c_book, {"A", "field_175386_A", "field_175386_A"}, {"Ljava/util/List;", "Ljava/util/List;", "Ljava/util/List;"}, false);
        ext_field(jvm, &f_book_pages, c_book, {"y", "bookPages", "field_146483_y"}, {"Ldu;", "Lnet/minecraft/nbt/NBTTagList;", "Lnet/minecraft/nbt/NBTTagList;"}, false);
    }
    ext_class(jvm, &c_tag_list, {"du", "net/minecraft/nbt/NBTTagList", "net/minecraft/nbt/NBTTagList"});
    if (c_tag_list) {
        ext_method(jvm, &m_tag_count, c_tag_list, {"c", "tagCount", "func_74745_c"}, {"()I", "()I", "()I"}, false);
        ext_method(jvm, &m_tag_string, c_tag_list, {"f", "getStringTagAt", "func_150307_f"}, {"(I)Ljava/lang/String;", "(I)Ljava/lang/String;", "(I)Ljava/lang/String;"}, false);
    }
    ext_class(jvm, &c_player_sp, {"bew", "net/minecraft/client/entity/EntityPlayerSP", "net/minecraft/client/entity/EntityPlayerSP"});
    if (c_player_sp) {
        ext_method(jvm, &m_send_chat, c_player_sp, {"e", "sendChatMessage", "func_71165_d"}, {"(Ljava/lang/String;)V", "(Ljava/lang/String;)V", "(Ljava/lang/String;)V"}, false);
        ext_method(jvm, &m_close_screen, c_player_sp, {"n", "closeScreen", "func_71053_j"}, {"()V", "()V", "()V"}, false);
    }
    ext_field(jvm, &f_provider, ids->World, {"t", "provider", "field_73011_w"}, {"Lanm;", "Lnet/minecraft/world/WorldProvider;", "Lnet/minecraft/world/WorldProvider;"}, false);
    ext_class(jvm, &c_provider, {"anm", "net/minecraft/world/WorldProvider", "net/minecraft/world/WorldProvider"});
    if (c_provider) ext_method(jvm, &m_dim_name, c_provider, {"k", "getDimensionName", "func_80007_l"}, {"()Ljava/lang/String;", "()Ljava/lang/String;", "()Ljava/lang/String;"}, false);
    ext_class(jvm, &c_container, {"xi", "net/minecraft/inventory/Container", "net/minecraft/inventory/Container"});
    ext_class(jvm, &c_container_chest, {"xo", "net/minecraft/inventory/ContainerChest", "net/minecraft/inventory/ContainerChest"});
    if (c_container) ext_field(jvm, &f_window_id, c_container, {"d", "windowId", "field_75152_c"}, {"I", "I", "I"}, false);
    ext_field(jvm, &f_open_container, ids->EntityPlayer, {"bk", "openContainer", "field_71070_bA"}, {"Lxi;", "Lnet/minecraft/inventory/Container;", "Lnet/minecraft/inventory/Container;"}, false);
    if (ids->IInventory) {
        ext_method(jvm, &m_get_name, ids->IInventory, {"e_", "getName", "func_70005_c_"}, {"()Ljava/lang/String;", "()Ljava/lang/String;", "()Ljava/lang/String;"}, false);
        ext_method(jvm, &m_get_size, ids->IInventory, {"o_", "getSizeInventory", "func_70302_i_"}, {"()I", "()I", "()I"}, false);
    }
    if (ids->ItemStack) ext_method(jvm, &m_display_name, ids->ItemStack, {"q", "getDisplayName", "func_82833_r"}, {"()Ljava/lang/String;", "()Ljava/lang/String;", "()Ljava/lang/String;"}, false);
    if (ids->PlayerControllerMP)
        ext_method(jvm, &m_window_click, ids->PlayerControllerMP, {"a", "windowClick", "func_78753_a"},
                   {"(IIIILwn;)Lzx;", "(IIIILnet/minecraft/entity/player/EntityPlayer;)Lnet/minecraft/item/ItemStack;",
                    "(IIIILnet/minecraft/entity/player/EntityPlayer;)Lnet/minecraft/item/ItemStack;"}, false);
    exc(j);
    if (c_s02 && f_chat && m_unformatted) __atomic_store_n(&s02_ready, 1, __ATOMIC_RELEASE);
    core_ok = m_send_chat && m_unformatted && ids->Minecraft_currentScreen && ids->EntityPlayer_inventory && ids->InventoryPlayer_currentItem &&
              ids->IInventory_getStackInSlot && ids->ItemStack_getItem && ids->Item_getIdFromItem && ids->Item && ids->List_size && ids->List_get;
}

static bool begin(J &j, Ctx *ctx, int frame) {
    if (!ctx || !ctx->jvm || !ctx->minecraft) return false;
    j.jvm = (Jvm *)ctx->jvm;
    if (!j.jvm->ids || !j.jvm->env || j.jvm->ids->variant == 0) return false;   // 1.8.9 names only
    j.env = j.jvm->env;
    j.t = slinky_jni(j.env);
    j.ids = j.jvm->ids;
    j.ctx = ctx;
    if (!j.t || j.t->PushLocalFrame(j.env, frame) < 0) {
        if (j.t) exc(j);
        return false;
    }
    lookup(j);
    if (!core_ok) {
        j.t->PopLocalFrame(j.env, nullptr);
        return false;
    }
    return true;
}
static inline void end(J &j) {
    exc(j);
    j.t->PopLocalFrame(j.env, nullptr);
}
static inline bool in_world(J &j) { return j.ctx->player && j.ctx->world; }

// a Java string -> ASCII; clean drops "§x" codes and anything outside 21..126 (Jade ClientUtils.zaUnpz)
static int read_string(JNIEnv *env, const JNINativeInterface_ *t, jobject s, char *out, int cap, bool clean) {
    out[0] = 0;
    if (!s) return 0;
    jsize n = t->GetStringLength(env, (jstring)s);
    if (t->ExceptionCheck(env)) { t->ExceptionClear(env); return 0; }
    if (n <= 0) return 0;
    jchar buf[256];
    if (n > 256) n = 256;
    t->GetStringRegion(env, (jstring)s, 0, n, buf);
    if (t->ExceptionCheck(env)) { t->ExceptionClear(env); return 0; }
    int k = 0;
    for (int i = 0; i < n && k < cap - 1; i++) {
        jchar c = buf[i];
        if (c == 0xa7) {
            if (clean) { i++; continue; }
            out[k++] = (char)0xa7;
            continue;
        }
        if (c > 20 && c < 127) out[k++] = (char)c;
        else if (!clean) out[k++] = '?';
    }
    out[k] = 0;
    return k;
}
static int jread(J &j, jobject s, char *out, int cap, bool clean) { return read_string(j.env, j.t, s, out, cap, clean); }

static void chat(J &j, const char *amp) {   // ClientUtils.sendJadeMessage("Nick Bot", ...)
    if (!j.ctx->player) return;
    char buf[256];
    int n = 0;
    const char *head = "&dNick Bot&7: ";
    for (int pass = 0; pass < 2; pass++)
        for (const char *p = pass ? amp : head; *p && n < (int)sizeof buf - 3; p++) {
            if (*p == '&' && p[1]) { buf[n++] = (char)0xc2; buf[n++] = (char)0xa7; }
            else buf[n++] = *p;
        }
    buf[n] = 0;
    slinky_chat_print(j.jvm, buf);
}
static void send_chat(J &j, const char *text) {
    if (!j.ctx->player) return;
    jobject s = j.t->NewStringUTF(j.env, text);
    if (!exc(j) && s) j.t->CallVoidMethod(j.env, (jobject)j.ctx->player, m_send_chat, s);
    exc(j);
    del(j, s);
}

// ---- wanted (Jade isWantedNick) ----
static bool list_has(const Rules &r, const char *v) { for (int i = 0; i < r.n; i++) if (seq(r.s[i], v)) return true; return false; }
static bool is_wanted(const char *nick) {
    if (!nick[0]) return false;
    char lo[32];
    scopy(lo, sizeof lo, nick);
    lower_in_place(lo);
    char cur[32];
    scopy(cur, sizeof cur, s_current_nick);
    lower_in_place(cur);
    if (cur[0] && seq(cur, lo)) return false;
    if (nick_bot_four.value && slen(nick) == 4) return true;
    if (nick_bot_vowels.value) {
        static const char *const triples[] = {"aaa", "eee", "iii", "ooo", "uuu"};
        for (int i = 0; i < 5; i++) if (contains(lo, triples[i])) return true;
    }
    if (nick_bot_underscore.value && (nick[0] == '_' || nick[slen(nick) - 1] == '_')) return true;
    if (!nick_bot_custom.value) return false;
    if (list_has(r_names, lo)) return true;
    for (int i = 0; i < r_starts.n; i++) if (starts(lo, r_starts.s[i])) return true;
    for (int i = 0; i < r_ends.n; i++) if (ends(lo, r_ends.s[i])) return true;
    for (int i = 0; i < r_contains.n; i++) if (contains(lo, r_contains.s[i])) return true;
    return false;
}

// ---- the nick book (Jade handleBookScreen / readNickFromBook) ----
static bool valid_nick_char(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; }
static void read_book_nick(J &j, jobject screen, char *out, int cap) {
    out[0] = 0;
    // Jade: the page's wrapped lines (GuiScreenBook.field_175386_A, built when the page is drawn); the nick is the line
    // after "you:" within the first 128 / 9 lines
    if (f_book_lines) {
        jobject lines = j.t->GetObjectField(j.env, screen, f_book_lines);
        if (!exc(j) && lines) {
            int n = j.t->CallIntMethod(j.env, lines, j.ids->List_size);
            if (exc(j)) n = 0;
            if (n > 128 / 9) n = 128 / 9;
            for (int i = 0; i + 1 < n && !out[0]; i++) {
                jobject line = j.t->CallObjectMethod(j.env, lines, j.ids->List_get, i);
                jobject text = (exc(j) || !line) ? nullptr : j.t->CallObjectMethod(j.env, line, m_unformatted);
                char s[64];
                jread(j, exc(j) ? nullptr : text, s, sizeof s, true);
                del(j, text);
                del(j, line);
                trim_in_place(s);
                lower_in_place(s);
                if (!seq(s, "you:")) continue;
                jobject next = j.t->CallObjectMethod(j.env, lines, j.ids->List_get, i + 1);
                jobject ntext = (exc(j) || !next) ? nullptr : j.t->CallObjectMethod(j.env, next, m_unformatted);
                jread(j, exc(j) ? nullptr : ntext, out, cap, true);
                del(j, ntext);
                del(j, next);
                trim_in_place(out);
            }
            del(j, lines);
        }
    }
    if (out[0] || !f_book_pages || !m_tag_count || !m_tag_string) return;
    // the page has not been drawn yet: the claim command in the first page's JSON ("/nick actuallyset <nick>")
    jobject pages = j.t->GetObjectField(j.env, screen, f_book_pages);
    if (exc(j) || !pages) return;
    int count = j.t->CallIntMethod(j.env, pages, m_tag_count);
    if (!exc(j) && count > 0) {
        jobject page = j.t->CallObjectMethod(j.env, pages, m_tag_string, 0);
        if (!exc(j) && page) {
            jsize n = j.t->GetStringLength(j.env, (jstring)page);
            const jchar *raw = exc(j) ? nullptr : j.t->GetStringChars(j.env, (jstring)page, nullptr);
            if (raw) {
                static const char key[] = "actuallyset ";
                for (jsize i = 0; i + 12 < n && !out[0]; i++) {
                    int k = 0;
                    while (k < 12 && raw[i + k] == (jchar)key[k]) k++;
                    if (k < 12) continue;
                    int m = 0;
                    for (jsize p = i + 12; p < n && m < cap - 1 && raw[p] < 127 && valid_nick_char((char)raw[p]); p++) out[m++] = (char)raw[p];
                    out[m] = 0;
                }
                j.t->ReleaseStringChars(j.env, (jstring)page, raw);
            }
        }
        del(j, page);
    }
    del(j, pages);
}
static void turn_off(J &j) {
    queue_module_toggle(j.ctx->module_manager, &nick_bot_module, 0);
}
static bool handle_book(J &j) {
    jobject screen = j.t->GetObjectField(j.env, (jobject)j.ctx->minecraft, j.ids->Minecraft_currentScreen);
    if (exc(j) || !screen) return false;
    bool book = c_book && j.t->IsInstanceOf(j.env, screen, c_book) && !exc(j);
    if (!book) { del(j, screen); return false; }
    char nick[32];
    read_book_nick(j, screen, nick, sizeof nick);
    del(j, screen);
    if (!nick[0]) return false;
    char msg[128];
    if (is_wanted(nick)) {
        if (nick_bot_auto_claim.value) {
            char cmd[64] = "/nick actuallyset ";
            scat(cmd, sizeof cmd, nick);
            send_chat(j, cmd);
            scopy(msg, sizeof msg, "&7claimed nick &f");
        } else {
            scopy(msg, sizeof msg, "&7found wanted nick &f");
        }
        scat(msg, sizeof msg, nick);
        scat(msg, sizeof msg, "&7.");
        chat(j, msg);
        turn_off(j);
        return true;
    }
    s_generated++;
    char num[12];
    fmt_int(num, s_generated);
    scopy(msg, sizeof msg, "&7new nick #");
    scat(msg, sizeof msg, num);
    scat(msg, sizeof msg, ": &f");
    scat(msg, sizeof msg, nick);
    scat(msg, sizeof msg, "&7.");
    chat(j, msg);
    if (m_close_screen) j.t->CallVoidMethod(j.env, (jobject)j.ctx->player, m_close_screen);
    exc(j);
    return true;
}

// ---- where we are (Jade LemhnP): 1 lobby (trapped chest in hotbar slot 5), 0 limbo ("The End"), -1 else ----
enum { ITEM_TRAPPED_CHEST = 146 };
static int place(J &j) {
    jobject inv = j.t->GetObjectField(j.env, (jobject)j.ctx->player, j.ids->EntityPlayer_inventory);
    if (!exc(j) && inv) {
        jobject stack = j.t->CallObjectMethod(j.env, inv, j.ids->IInventory_getStackInSlot, 4);
        jobject item = (exc(j) || !stack) ? nullptr : j.t->CallObjectMethod(j.env, stack, j.ids->ItemStack_getItem);
        int id = (exc(j) || !item) ? 0 : j.t->CallStaticIntMethod(j.env, j.ids->Item, j.ids->Item_getIdFromItem, item);
        exc(j);
        del(j, item);
        del(j, stack);
        del(j, inv);
        if (id == ITEM_TRAPPED_CHEST) return 1;
    }
    if (!f_provider || !m_dim_name) return -1;
    jobject provider = j.t->GetObjectField(j.env, (jobject)j.ctx->world, f_provider);
    jobject name = (exc(j) || !provider) ? nullptr : j.t->CallObjectMethod(j.env, provider, m_dim_name);
    char s[32];
    jread(j, exc(j) ? nullptr : name, s, sizeof s, false);
    del(j, name);
    del(j, provider);
    return seq(s, "The End") ? 0 : -1;
}

// ---- the lobby selector (Jade openLobbySelector / Lbpboe) ----
static void open_selector(J &j) {
    jobject inv = j.t->GetObjectField(j.env, (jobject)j.ctx->player, j.ids->EntityPlayer_inventory);
    if (!exc(j) && inv) {
        if (j.t->GetIntField(j.env, inv, j.ids->InventoryPlayer_currentItem) != 8) j.t->SetIntField(j.env, inv, j.ids->InventoryPlayer_currentItem, 8);
        exc(j);
        del(j, inv);
    }
    java_call_minecraft_right_click_mouse(j.jvm, j.ctx->minecraft);
    exc(j);
    s_selector_opened = now_ms();
    s_selector = true;
}
// true while waiting on the selector (no nick request this tick)
static bool selector_step(J &j) {
    if (!s_selector) return false;
    if (now_ms() - s_selector_opened > 5000) { s_selector = false; return false; }
    if (!j.ids->GuiChest || !j.ids->GuiChest_lowerChestInventory || !c_container_chest || !f_open_container || !f_window_id ||
        !m_get_name || !m_get_size || !m_display_name || !m_window_click || !j.ids->Minecraft_playerController || !j.ids->ItemStack_hasDisplayName)
        return true;
    jobject screen = j.t->GetObjectField(j.env, (jobject)j.ctx->minecraft, j.ids->Minecraft_currentScreen);
    if (exc(j) || !screen || !j.t->IsInstanceOf(j.env, screen, j.ids->GuiChest) || exc(j)) { del(j, screen); return true; }
    jobject cont = j.t->GetObjectField(j.env, (jobject)j.ctx->player, f_open_container);
    if (exc(j) || !cont || !j.t->IsInstanceOf(j.env, cont, c_container_chest) || exc(j)) { del(j, cont); del(j, screen); return true; }
    jobject lower_inv = j.t->GetObjectField(j.env, screen, j.ids->GuiChest_lowerChestInventory);
    jobject title = (exc(j) || !lower_inv) ? nullptr : j.t->CallObjectMethod(j.env, lower_inv, m_get_name);
    char name[64];
    jread(j, exc(j) ? nullptr : title, name, sizeof name, false);
    del(j, title);
    if (lower_inv && ends(name, "Lobby Selector")) {
        int size = j.t->CallIntMethod(j.env, lower_inv, m_get_size);
        int window = j.t->GetIntField(j.env, cont, f_window_id);
        if (exc(j)) size = 0;
        for (int i = (size > 90 ? 90 : size) - 1; i >= 0; i--) {
            jobject stack = j.t->CallObjectMethod(j.env, lower_inv, j.ids->IInventory_getStackInSlot, i);
            if (exc(j) || !stack) continue;
            bool named = j.t->CallBooleanMethod(j.env, stack, j.ids->ItemStack_hasDisplayName) && !exc(j);
            if (named) {
                jobject dn = j.t->CallObjectMethod(j.env, stack, m_display_name);
                char raw[96], clean[96];
                jread(j, exc(j) ? nullptr : dn, raw, sizeof raw, false);
                jread(j, dn, clean, sizeof clean, true);
                del(j, dn);
                // Jade: the name starts with "§a" (green: a lobby you can join) and says "Lobby #"
                if ((unsigned char)raw[0] == 0xa7 && raw[1] == 'a' && contains(clean, "Lobby #")) {
                    jobject pc = j.t->GetObjectField(j.env, (jobject)j.ctx->minecraft, j.ids->Minecraft_playerController);
                    if (!exc(j) && pc) {
                        jobject r = j.t->CallObjectMethod(j.env, pc, m_window_click, window, i, 0, 0, (jobject)j.ctx->player);
                        exc(j);
                        del(j, r);
                    }
                    del(j, pc);
                    del(j, stack);
                    s_selector = false;
                    break;
                }
            }
            del(j, stack);
        }
    }
    del(j, lower_inv);
    del(j, cont);
    del(j, screen);
    return true;
}

// ---- events ----
struct NbToggle { char padding_00[8]; Ctx *ctx; void *desc; unsigned char on; };
extern "C" void nick_bot_on_toggle(void *event) {
    NbToggle *e = (NbToggle *)event;
    if (!e || e->desc != (void *)&nick_bot_module) return;
    J j;
    if (!begin(j, e->ctx, 32)) {
        reset_state();
        return;
    }
    if (e->on) {
        reset_state();
        if (!load_rules()) chat(j, "&cfailed to load nickbot.json. Using defaults.");
        __atomic_store_n(&s_awaiting, 1, __ATOMIC_RELEASE);
        s_request_start = now_ms();
        if (in_world(j)) send_chat(j, "/nick reuse");
        chat(j, "&7fetching current nick.");
    } else {
        bool was = s_running || s_awaiting || s_selector;
        reset_state();
        if (was && in_world(j)) chat(j, "&7disabled.");
    }
    end(j);
}

extern "C" void nick_bot_on_late_tick(void *event) {
    Ctx *ctx = event ? ((Hook *)event)->ctx : nullptr;
    if (!nick_bot_module.enabled || !ctx || !ctx->player || !ctx->world) return;
    J j;
    if (!begin(j, ctx, 64)) return;
    if (__atomic_exchange_n(&s_nick_ready, 0, __ATOMIC_ACQ_REL)) {
        char msg[96] = "&7current nick: &f";
        scat(msg, sizeof msg, s_current_nick);
        scat(msg, sizeof msg, "&7.");
        chat(j, msg);
        chat(j, "&7enabled.");
    }
    if (!s_running) {
        if (!s_awaiting || now_ms() - s_request_start <= 5000) { end(j); return; }
        __atomic_store_n(&s_awaiting, 0, __ATOMIC_RELEASE);
        __atomic_store_n(&s_running, 1, __ATOMIC_RELEASE);
        chat(j, "&7enabled without a current nick response.");
    }
    s_ticks++;
    if (!handle_book(j)) {
        int where = place(j);
        if (where != 1) {
            if (where == 0 && now_ms() - s_last_lobby_cmd > 5000) {
                char cmd[48] = "/l ";
                scat(cmd, sizeof cmd, r_lobbies.n ? r_lobbies.s[random_int(r_lobbies.n)] : DEFAULT_LOBBIES[random_int(DEFAULT_LOBBY_N)]);
                send_chat(j, cmd);
                s_last_lobby_cmd = now_ms();
            }
        } else if (!selector_step(j)) {
            int interval = (int)nick_bot_interval.value;
            if (interval < 1) interval = 1;
            if (s_ticks - s_last_nick_tick >= interval) {
                s_last_nick_tick = s_ticks;
                int reset = (int)nick_bot_reset.value;
                if (reset > 0 && reset < 100 && ++s_attempts > reset) {
                    open_selector(j);
                    s_attempts = 0;
                } else {
                    send_chat(j, "/nick help setrandom");
                }
            }
        }
    }
    end(j);
}

// Jade onChatReceived (netty thread here): learn the current nick, hide the /nick status lines
struct NbPkt { int type; int padding_04; Jvm *jvm; jobject pkt; long long time; int id; int verdict; };
enum { V_DROP = 2 };
extern "C" void nick_bot_on_packet_received(void *event) {
    NbPkt *e = (NbPkt *)event;
    if (!e || !e->jvm || !e->pkt || e->time != 0 || e->verdict == V_DROP) return;
    bool running = __atomic_load_n(&s_running, __ATOMIC_ACQUIRE), awaiting = __atomic_load_n(&s_awaiting, __ATOMIC_ACQUIRE);
    if (!nick_bot_module.enabled || (!running && !awaiting) || !__atomic_load_n(&s02_ready, __ATOMIC_ACQUIRE)) return;
    JNIEnv *env = e->jvm->env;
    if (!env) return;
    const JNINativeInterface_ *t = slinky_jni(env);
    if (!t || !t->IsInstanceOf(env, e->pkt, c_s02)) {
        if (t && t->ExceptionCheck(env)) t->ExceptionClear(env);
        return;
    }
    if (t->PushLocalFrame(env, 8) < 0) { if (t->ExceptionCheck(env)) t->ExceptionClear(env); return; }
    jobject comp = t->GetObjectField(env, e->pkt, f_chat);
    jobject text = (t->ExceptionCheck(env) || !comp) ? nullptr : t->CallObjectMethod(env, comp, m_unformatted);
    if (t->ExceptionCheck(env)) { t->ExceptionClear(env); text = nullptr; }
    char s[128];
    read_string(env, t, text, s, sizeof s, true);
    t->PopLocalFrame(env, nullptr);
    static const char nicked[] = "You are now nicked as ";
    if (awaiting && starts(s, nicked)) {
        char nick[32];
        scopy(nick, sizeof nick, s + sizeof nicked - 1);
        int n = slen(nick);
        if (n && nick[n - 1] == '.') nick[n - 1] = 0;
        scopy(s_current_nick, sizeof s_current_nick, nick);
        __atomic_store_n(&s_awaiting, 0, __ATOMIC_RELEASE);
        __atomic_store_n(&s_running, 1, __ATOMIC_RELEASE);
        __atomic_store_n(&s_nick_ready, 1, __ATOMIC_RELEASE);
        e->verdict = V_DROP;
    } else if (awaiting && seq(s, "Processing request. Please wait...")) {
        e->verdict = V_DROP;
    } else if (running && seq(s, "Generating a unique random name. Please wait...")) {
        e->verdict = V_DROP;
    }
}
