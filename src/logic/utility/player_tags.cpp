// Player Tags + Denicker - ports of Mellow (github.com/Roxiun/Mellow, GPL-3.0 reference): community tag lookups and
// nick resolving for the players in your game. Settings: src/modules/utility/player_tags.cpp.
//
// Mellow                                         -> Slinky
//   api/coral/CoralApi (api.urchin.gg v3)        -> Coral: POST /v3/players {"uuids":[...]} for real accounts, GET
//                                                   /v3/player/tags?player=<name> for denicked names; X-API-Key
//   api/xadia/XadiaApi (xadia.club v1/players)   -> Xadia: POST {"players":[...],"verified_only":b}; X-API-Key;
//                                                   [Verified] / [Unverified] report marks as Mellow formats them
//   api/watcher/WatcherApi (Cubelify endpoint)   -> Watcher: GET api.watchertag.com/api/v1/cubelify?key=&uuid=<dashed>
//                                                   one player per request, 60 per minute, a minute off after a 429;
//                                                   tag colour from the Cubelify RGB, the tooltip as the detail
//   util/formatting/FormattingUtils              -> chat lines "<name> is tagged on <Source> for: <tags>" and the
//                                                   "§8[§cH§8]" badges Tab Stats shows after the name
//   feature/nicks/NickUtils + util/skins/SkinUtils-> nicked = profile UUID version 1; skin denick = the profileName in
//                                                   the textures property, unless the skin is one of Hypixel's nick skins
//   feature/nicks/NumberDenicker + api/aurora     -> "X was <nick>'s final #N. FINAL KILL!" / "... was bed #N destroyed
//                                                   by <nick>!" -> bordic.xyz lookup (Aurora key); one exact match on
//                                                   both numbers names the player; close matches listed (fuzzy)
//
// Threading: everything runs on the game thread (EV_LATE_TICK) except the chat packet handler, which only copies
// matching kill / bed lines into a small locked queue. HTTP goes through the shared worker (stats_http.cpp).
#include "slinky/newmod.h"
#include "slinky/chat_prefix.h"
#include "slinky/stats_http.h"
#include "slinky/text_setting.h"

extern "C" ModDesc player_tags_module, denicker_module;
extern "C" BoolSetting player_tags_coral, player_tags_coral_tab, player_tags_xadia, player_tags_xadia_verified, player_tags_xadia_tab,
    player_tags_watcher, player_tags_watcher_tab, player_tags_alerts;
extern "C" TextSetting player_tags_coral_key, player_tags_xadia_key, player_tags_watcher_key;
extern "C" BoolSetting denicker_announce, denicker_skin, denicker_numbers, denicker_fuzzy;
extern "C" TextSetting denicker_aurora_key;
extern "C" NumSetting denicker_min_finals;
extern "C" EnumSetting denicker_finals_range, denicker_beds_range, denicker_max_results;

struct cJSON { cJSON *next, *prev, *child; int type; char *valuestring; int valueint; double valuedouble; char *string; };
FN(cJSON *, cjson_parse, (const char *));
FN(void, cjson_delete, (cJSON *));
FN(cJSON *, cjson_get_object_item, (const cJSON *, const char *));
FN(char *, cjson_get_string_value, (const cJSON *));
FN(double, cjson_get_number_value, (const cJSON *));
FN(double, time_now, ());
FN(int, libc_snprintf, (char *, unsigned long long, const char *, ...));

typedef const JNINativeInterface_ Tbl;
static const char SEC = (char)0xa7;   // one-byte section sign in our strings (Tab Stats cells use the same)

// ------------------------------------------------------------------------------------------------------------
// strings (no CRT)
// ------------------------------------------------------------------------------------------------------------
static int slen(const char *s) { int n = 0; while (s && s[n]) n++; return n; }
static char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static bool ieq(const char *a, const char *b) { while (*a && lower(*a) == lower(*b)) { a++; b++; } return *a == *b; }
static bool seq(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static bool starts(const char *s, const char *p) { while (*p) if (*s++ != *p++) return false; return true; }
static bool word_char(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; }
struct Buf {
    char *s; int cap, n;
    void add(const char *p) { while (p && *p && n + 1 < cap) s[n++] = *p++; s[n] = 0; }
    void ch(char c) { if (n + 1 < cap) { s[n++] = c; s[n] = 0; } }
    void code(char c) { if (n + 2 < cap) { s[n++] = SEC; s[n++] = c; s[n] = 0; } }
    void num(long long v) { char t[24]; libc_snprintf(t, sizeof t, "%lld", v); add(t); }
};
static Buf buf(char *s, int cap) { s[0] = 0; return Buf{s, cap, 0}; }
static void scopy(char *d, int cap, const char *s) { Buf b = buf(d, cap); b.add(s); }
// API text -> printable ASCII without formatting codes or control characters (Mellow clean())
static void clean(char *out, int cap, const char *s) {
    Buf b = buf(out, cap);
    bool space = false;
    for (const unsigned char *u = (const unsigned char *)(s ? s : ""); *u; u++) {
        if (*u == 0xc2 && u[1] == 0xa7) { u++; if (u[1]) u++; continue; }   // "§x" in UTF-8
        if (*u == 0xa7) { if (u[1]) u++; continue; }
        if (*u <= 32 || *u == 127) { space = b.n > 0; continue; }
        if (*u >= 128) continue;
        if (space) { b.ch(' '); space = false; }
        b.ch((char)*u);
    }
}
static void url_encode(char *out, int cap, const char *s) {
    static const char hex[] = "0123456789ABCDEF";
    int n = 0;
    for (; *s && n + 4 < cap; s++) {
        unsigned char c = (unsigned char)*s;
        if (word_char((char)c) || c == '-' || c == '.' || c == '~') out[n++] = (char)c;
        else { out[n++] = '%'; out[n++] = hex[c >> 4]; out[n++] = hex[c & 15]; }
    }
    out[n] = 0;
}
// one-byte '§' -> UTF-8 for the chat printer
static void chat(Jvm *jvm, const char *text) {
    char out[1200];
    int n = 0;
    for (const char *p = text; *p && n + 3 < (int)sizeof out; p++) {
        if (*p == SEC) { out[n++] = (char)0xc2; out[n++] = (char)0xa7; }
        else out[n++] = *p;
    }
    out[n] = 0;
    slinky_chat_print(jvm, out);
}

// ------------------------------------------------------------------------------------------------------------
// JSON
// ------------------------------------------------------------------------------------------------------------
static cJSON *get(const cJSON *j, const char *k) { return j ? cjson_get_object_item(j, k) : nullptr; }
static const char *str(const cJSON *j, const char *k) { const char *s = cjson_get_string_value(get(j, k)); return s ? s : ""; }
static int jtype(const cJSON *j) { return j ? (j->type & 255) : 0; }
static bool jtrue(const cJSON *j) { return jtype(j) == 2; }
static double jnum(const cJSON *j, const char *k) { cJSON *v = get(j, k); return jtype(v) == 8 ? cjson_get_number_value(v) : 0; }

// ------------------------------------------------------------------------------------------------------------
// JNI
// ------------------------------------------------------------------------------------------------------------
struct J { Jvm *jvm; JNIEnv *env; Tbl *t; JIds *ids; Ctx *ctx; };
static bool exc(J &j) { if (j.t->ExceptionCheck(j.env)) { j.t->ExceptionClear(j.env); return true; } return false; }
static void del(J &j, jobject o) { if (o) j.t->DeleteLocalRef(j.env, o); }
static int read_string(JNIEnv *env, Tbl *t, jobject s, char *out, int cap) {   // ASCII, formatting codes dropped
    out[0] = 0;
    if (!s) return 0;
    jsize n = t->GetStringLength(env, (jstring)s);
    if (t->ExceptionCheck(env)) { t->ExceptionClear(env); return 0; }
    if (n <= 0) return 0;
    jchar w[512];
    if (n > 512) n = 512;
    t->GetStringRegion(env, (jstring)s, 0, n, w);
    if (t->ExceptionCheck(env)) { t->ExceptionClear(env); return 0; }
    int k = 0;
    for (int i = 0; i < n && k < cap - 1; i++) {
        if (w[i] == 0xa7) { i++; continue; }
        if (w[i] >= 32 && w[i] < 127) out[k++] = (char)w[i];
    }
    out[k] = 0;
    return k;
}

static bool s_looked_up, s_ok;
static jmethodID m_values, m_to_array, m_profile, m_profile_id, m_profile_name;
static jclass c_s02;
static jfieldID f_chat;
static jmethodID m_unformatted;
static volatile unsigned char s_s02_ready;
static void lookup(J &j) {
    if (s_looked_up) return;
    s_looked_up = true;
    Jvm *jvm = j.jvm;
    JIds *ids = j.ids;
    jclass c_map = 0, c_coll = 0, c_profile = 0;
    jmethodID mid;
    ext_class(jvm, &c_map, {"java/util/Map", "java/util/Map", "java/util/Map"});
    ext_class(jvm, &c_coll, {"java/util/Collection", "java/util/Collection", "java/util/Collection"});
    ext_class(jvm, &c_profile, {"com/mojang/authlib/GameProfile", "com/mojang/authlib/GameProfile", "com/mojang/authlib/GameProfile"});
    mid = 0; m_values = ext_method(jvm, &mid, c_map, {"values", "values", "values"}, {"()Ljava/util/Collection;", "()Ljava/util/Collection;", "()Ljava/util/Collection;"}, false);
    mid = 0; m_to_array = ext_method(jvm, &mid, c_coll, {"toArray", "toArray", "toArray"}, {"()[Ljava/lang/Object;", "()[Ljava/lang/Object;", "()[Ljava/lang/Object;"}, false);
    mid = 0; m_profile = ext_method(jvm, &mid, ids->NetworkPlayerInfo, {"a", "getGameProfile", "func_178845_a"},
                                    {"()Lcom/mojang/authlib/GameProfile;", "()Lcom/mojang/authlib/GameProfile;", "()Lcom/mojang/authlib/GameProfile;"}, false);
    mid = 0; m_profile_id = ext_method(jvm, &mid, c_profile, {"getId", "getId", "getId"}, {"()Ljava/util/UUID;", "()Ljava/util/UUID;", "()Ljava/util/UUID;"}, false);
    mid = 0; m_profile_name = ext_method(jvm, &mid, c_profile, {"getName", "getName", "getName"}, {"()Ljava/lang/String;", "()Ljava/lang/String;", "()Ljava/lang/String;"}, false);
    ext_class(jvm, &c_s02, {"fy", "net/minecraft/network/play/server/S02PacketChat", "net/minecraft/network/play/server/S02PacketChat"});
    if (c_s02) ext_field(jvm, &f_chat, c_s02, {"a", "chatComponent", "field_148919_a"}, {"Leu;", "Lnet/minecraft/util/IChatComponent;", "Lnet/minecraft/util/IChatComponent;"}, false);
    if (ids->IChatComponent) ext_method(jvm, &m_unformatted, ids->IChatComponent, {"c", "getUnformattedText", "func_150260_c"}, {"()Ljava/lang/String;", "()Ljava/lang/String;", "()Ljava/lang/String;"}, false);
    exc(j);
    if (c_s02 && f_chat && m_unformatted) __atomic_store_n(&s_s02_ready, 1, __ATOMIC_RELEASE);
    s_ok = m_values && m_to_array && m_profile && m_profile_id && m_profile_name && ids->NetworkPlayerInfo && ids->Minecraft_getNetHandler &&
           ids->NetHandlerPlayClient_playerInfoMap && ids->UUID_getMostSignificantBits && ids->UUID_getLeastSignificantBits;
}
static bool begin(J &j, Ctx *ctx) {
    if (!ctx || !ctx->jvm || !ctx->minecraft) return false;
    j.jvm = (Jvm *)ctx->jvm;
    if (!j.jvm->ids || !j.jvm->env) return false;
    j.env = j.jvm->env;
    j.t = slinky_jni(j.env);
    j.ids = j.jvm->ids;
    j.ctx = ctx;
    if (!j.t || j.ids->variant == 0) return false;   // 1.8.9
    if (j.t->PushLocalFrame(j.env, 64) < 0) { exc(j); return false; }
    lookup(j);
    if (!s_ok) { j.t->PopLocalFrame(j.env, 0); return false; }
    return true;
}
static void end(J &j) { exc(j); j.t->PopLocalFrame(j.env, 0); }

// ------------------------------------------------------------------------------------------------------------
// Hypixel's nick skins (Mellow SkinUtils): a denick by profileName is only trusted for other skins
// ------------------------------------------------------------------------------------------------------------
static const char *const NICK_SKINS[] = {
#include "player_tags_nick_skins.inc"
};
static bool nick_skin(const char *hash) {
    for (const char *s : NICK_SKINS) if (seq(s, hash)) return true;
    return false;
}
static int b64v(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || c == '-') return 62;
    if (c == '/' || c == '_') return 63;
    return -1;
}
static int b64_decode(const char *in, char *out, int cap) {
    int n = 0, bits = 0;
    unsigned acc = 0;
    for (; *in && n + 1 < cap; in++) {
        int v = b64v(*in);
        if (v < 0) continue;
        acc = acc << 6 | (unsigned)v;
        bits += 6;
        if (bits >= 8) { bits -= 8; out[n++] = (char)((acc >> bits) & 255); }
    }
    out[n] = 0;
    return n;
}
// GameProfile.getProperties().get("textures") -> Property.getValue() -> base64 JSON: the profileName, unless the skin
// is a nick skin. Empty when unknown.
static void skin_denick(J &j, jobject profile, const char *nick, char *real, int cap) {
    real[0] = 0;
    jclass pc = j.t->GetObjectClass(j.env, profile);
    jmethodID m_props = pc ? j.t->GetMethodID(j.env, pc, "getProperties", "()Lcom/mojang/authlib/properties/PropertyMap;") : 0;
    if (exc(j) || !m_props) return;
    jobject props = j.t->CallObjectMethod(j.env, profile, m_props);
    if (exc(j) || !props) return;
    jclass mc = j.t->GetObjectClass(j.env, props);
    jmethodID m_get = mc ? j.t->GetMethodID(j.env, mc, "get", "(Ljava/lang/Object;)Ljava/util/Collection;") : 0;
    if (exc(j) || !m_get) return;
    jstring key = j.t->NewStringUTF(j.env, "textures");
    jobject coll = key ? j.t->CallObjectMethod(j.env, props, m_get, key) : 0;
    if (exc(j) || !coll) return;
    jobjectArray arr = (jobjectArray)j.t->CallObjectMethod(j.env, coll, m_to_array);
    if (exc(j) || !arr || j.t->GetArrayLength(j.env, arr) < 1) return;
    jobject prop = j.t->GetObjectArrayElement(j.env, arr, 0);
    if (exc(j) || !prop) return;
    jclass prc = j.t->GetObjectClass(j.env, prop);
    jmethodID m_value = prc ? j.t->GetMethodID(j.env, prc, "getValue", "()Ljava/lang/String;") : 0;
    if (exc(j) || !m_value) return;
    jstring value = (jstring)j.t->CallObjectMethod(j.env, prop, m_value);
    if (exc(j) || !value) return;
    const char *utf = j.t->GetStringUTFChars(j.env, value, nullptr);
    if (!utf) { exc(j); return; }
    static char decoded[4096];
    b64_decode(utf, decoded, sizeof decoded);
    j.t->ReleaseStringUTFChars(j.env, value, utf);
    cJSON *root = cjson_parse(decoded);
    if (!root) return;
    const char *url = str(get(get(root, "textures"), "SKIN"), "url");
    const char *name = str(root, "profileName");
    const char *hash = url;
    int slashes = 0;
    for (const char *p = url; *p; p++) if (*p == '/') { slashes++; hash = p + 1; }
    if (slashes >= 4 && *hash && !nick_skin(hash) && *name && !ieq(name, nick)) clean(real, cap, name);
    cjson_delete(root);
}

// ------------------------------------------------------------------------------------------------------------
// players in the tab list (refreshed once per second)
// ------------------------------------------------------------------------------------------------------------
struct TabPlayer { char name[20]; char id[36]; bool nicked; };
static TabPlayer s_tab[128];
static int s_tab_n;
static double s_scan_at;

// ---- nicks (Denicker) ----
struct Nick {
    char nick[20], real[20];
    bool seen, skin_done;
    // number denick (NumberDenicker.PotentialNick)
    bool finals_flight, beds_flight, finals_checked, beds_checked, has_finals_fuzzy, has_beds_fuzzy, done;
    char potentials[10][20]; int potential_n;
    char finals_fuzzy[20][20]; int finals_fuzzy_n;
    char beds_fuzzy[20][20]; int beds_fuzzy_n;
    unsigned generation;
};
static Nick s_nicks[48];
static unsigned s_nick_gen = 1;
static Nick *nick_find(const char *name, bool create) {
    Nick *free = nullptr;
    for (Nick &n : s_nicks) {
        if (n.nick[0] && ieq(n.nick, name)) return &n;
        if (!n.nick[0] && !free) free = &n;
    }
    if (!create || !free) return nullptr;
    *free = Nick{};
    scopy(free->nick, sizeof free->nick, name);
    free->generation = s_nick_gen++;
    return free;
}
extern "C" const char *denicker_real_name(const char *nick) {
    if (!denicker_module.enabled || !nick || !*nick) return nullptr;
    Nick *n = nick_find(nick, false);
    return n && n->real[0] ? n->real : nullptr;
}
static void resolve(J &j, Nick &n, const char *real, bool by_skin) {
    if (n.real[0] || !*real || ieq(real, n.nick)) return;
    scopy(n.real, sizeof n.real, real);
    char line[160];
    Buf b = buf(line, sizeof line);
    if (by_skin) { b.code('d'); b.add(n.nick); b.add(" "); b.code('d'); b.add("denicked as "); b.code('a'); b.add(real); }
    else { b.code('6'); b.add(real); b.code('7'); b.add(" might be nicked as "); b.add(n.nick); b.code('7'); b.add("."); slinky_play_ping(j.jvm); }
    chat(j.jvm, line);
}

static void tag_touch(const char *id, const char *name);   // Player Tags: want this player's tags
static void scan(J &j) {
    s_tab_n = 0;
    jobject nh = j.t->CallObjectMethod(j.env, (jobject)j.ctx->minecraft, j.ids->Minecraft_getNetHandler);
    jobject map = (!exc(j) && nh) ? j.t->GetObjectField(j.env, nh, j.ids->NetHandlerPlayClient_playerInfoMap) : 0;
    jobject vals = (!exc(j) && map) ? j.t->CallObjectMethod(j.env, map, m_values) : 0;
    jobjectArray arr = (!exc(j) && vals) ? (jobjectArray)j.t->CallObjectMethod(j.env, vals, m_to_array) : 0;
    if (exc(j)) arr = 0;
    int n = arr ? j.t->GetArrayLength(j.env, arr) : 0;
    if (exc(j) || n < 0) n = 0;
    bool den = denicker_module.enabled;
    for (int i = 0; i < n && s_tab_n < 128; i++) {
        if (j.t->PushLocalFrame(j.env, 32) < 0) { exc(j); break; }
        jobject info = j.t->GetObjectArrayElement(j.env, arr, i);
        jobject prof = (!exc(j) && info) ? j.t->CallObjectMethod(j.env, info, m_profile) : 0;
        jobject uuid = (!exc(j) && prof) ? j.t->CallObjectMethod(j.env, prof, m_profile_id) : 0;
        jobject jname = (!exc(j) && prof) ? j.t->CallObjectMethod(j.env, prof, m_profile_name) : 0;
        TabPlayer &p = s_tab[s_tab_n];
        if (!exc(j) && uuid && jname && read_string(j.env, j.t, jname, p.name, sizeof p.name) > 0) {
            bool ok = true;
            for (int k = 0; p.name[k]; k++) if (!word_char(p.name[k])) ok = false;
            unsigned long long hi = (unsigned long long)j.t->CallLongMethod(j.env, uuid, j.ids->UUID_getMostSignificantBits);
            unsigned long long lo = (unsigned long long)j.t->CallLongMethod(j.env, uuid, j.ids->UUID_getLeastSignificantBits);
            if (exc(j)) ok = false;
            int version = (int)((hi >> 12) & 0xf);
            if (ok && version != 2) {   // version 2: Hypixel's NPCs / fake list entries
                libc_snprintf(p.id, sizeof p.id, "%016llx%016llx", hi, lo);
                p.nicked = version == 1;   // Mellow NickUtils: Hypixel nicks are version 1
                s_tab_n++;
                if (p.nicked && den) {
                    Nick *nk = nick_find(p.name, true);
                    if (nk && !nk->seen) {
                        nk->seen = true;
                        if (denicker_announce.value) {
                            char line[96];
                            Buf b = buf(line, sizeof line);
                            b.code('d'); b.add(p.name); b.add(" "); b.code('d'); b.add("is a nicked player!");
                            chat(j.jvm, line);
                        }
                    }
                    if (nk && !nk->skin_done && denicker_skin.value) {
                        nk->skin_done = true;
                        char real[20];
                        skin_denick(j, prof, p.name, real, sizeof real);
                        if (real[0]) resolve(j, *nk, real, true);
                    }
                }
                if (!p.nicked) tag_touch(p.id, p.name);
                else if (den) {
                    Nick *nk = nick_find(p.name, false);
                    if (nk && nk->real[0]) tag_touch(nullptr, nk->real);   // tags of the denicked account
                }
            }
        }
        exc(j);
        j.t->PopLocalFrame(j.env, 0);
    }
    del(j, arr); del(j, vals); del(j, map); del(j, nh);
}
static bool in_tab(const char *name, bool nicked_only) {
    for (int i = 0; i < s_tab_n; i++) if (seq(s_tab[i].name, name)) return !nicked_only || s_tab[i].nicked;
    return false;
}

// ------------------------------------------------------------------------------------------------------------
// Player Tags
// ------------------------------------------------------------------------------------------------------------
enum { CORAL = 0, XADIA = 1, WATCHER = 2, SOURCES = 3 };
enum { T_NONE = 0, T_PENDING = 1, T_DONE = 2, T_FAILED = 3 };
static const char *const SOURCE_NAME[SOURCES] = {"Coral", "Xadia", "Watcher"};
static const char SOURCE_COLOR[SOURCES] = {'5', 'd', 'b'};   // Mellow formatTagSource
struct TagEntry {
    char id[36];        // 32-hex uuid, or "" for a name-only (denicked) entry
    char name[20];
    unsigned char state[SOURCES];
    double fetched[SOURCES], retry[SOURCES];
    char text[SOURCES][400];     // chat detail, ", " between tags
    char badges[SOURCES][96];    // tab badges
    bool announced;
    double used;
    unsigned generation;
};
static TagEntry s_tags[256];
static unsigned s_tag_gen = 1;
static char s_owner;               // HTTP owner token
static double s_next_submit;
static char s_last_keys[SOURCES][101];
static bool s_last_verified;
static bool s_key_note[SOURCES];   // the "key refused" line was printed this session

static bool source_on(int s) {
    if (s == CORAL) return player_tags_coral.value && player_tags_coral_key.value[0];
    if (s == XADIA) return player_tags_xadia.value && player_tags_xadia_key.value[0];
    return player_tags_watcher.value && player_tags_watcher_key.value[0];
}
static const char *source_key(int s) {
    return s == CORAL ? player_tags_coral_key.value : s == XADIA ? player_tags_xadia_key.value : player_tags_watcher_key.value;
}
static bool source_tab(int s) {
    return s == CORAL ? player_tags_coral_tab.value : s == XADIA ? player_tags_xadia_tab.value : player_tags_watcher_tab.value;
}
static void tags_clear() {
    for (TagEntry &e : s_tags) e = TagEntry{};
    for (bool &b : s_key_note) b = false;
}
static TagEntry *tag_find(const char *id, const char *name, bool create) {
    TagEntry *slot = nullptr;
    double oldest = 1e300;
    for (TagEntry &e : s_tags) {
        if (e.name[0] && ((id && *id && seq(e.id, id)) || ((!id || !*id) && !e.id[0] && ieq(e.name, name)))) return &e;
        bool busy = e.state[0] == T_PENDING || e.state[1] == T_PENDING || e.state[2] == T_PENDING;
        if (!busy && (!e.name[0] || e.used < oldest)) { slot = &e; oldest = e.name[0] ? e.used : -1; }
    }
    if (!create || !slot) return nullptr;
    *slot = TagEntry{};
    if (id) scopy(slot->id, sizeof slot->id, id);
    scopy(slot->name, sizeof slot->name, name);
    slot->generation = s_tag_gen++;
    return slot;
}
static void tag_touch(const char *id, const char *name) {
    if (!player_tags_module.enabled) return;
    TagEntry *e = tag_find(id, name, true);
    if (e) e->used = time_now();
}
// Tab Stats: the badges for a row (registers the player for lookups); "" without tags
extern "C" void player_tags_badges(const char *id, const char *name, char *out, int cap) {
    out[0] = 0;
    if (!player_tags_module.enabled || !name || !*name) return;
    TagEntry *e = tag_find(id, name, true);
    if (!e) return;
    e->used = time_now();
    Buf b = buf(out, cap);
    for (int s = 0; s < SOURCES; s++)
        if (e->state[s] == T_DONE && source_on(s) && source_tab(s) && e->badges[s][0]) b.add(e->badges[s]);
}

// ---- formatting (Mellow FormattingUtils) ----
static void tag_label(Buf &b, char color, const char *label) { b.code(color); b.code('l'); b.add(label); b.code('r'); }
static void tag_badge(Buf &b, char color, const char *icon) { b.code('8'); b.ch('['); b.code(color); b.add(icon); b.code('8'); b.ch(']'); b.code('r'); }
static char legacy_color(int rgb) {
    static const int pal[16] = {0x000000, 0x0000AA, 0x00AA00, 0x00AAAA, 0xAA0000, 0xAA00AA, 0xFFAA00, 0xAAAAAA,
                                0x555555, 0x5555FF, 0x55FF55, 0x55FFFF, 0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF};
    int best = 0, dist = 0x7fffffff;
    for (int i = 0; i < 16; i++) {
        int r = ((rgb >> 16) & 255) - ((pal[i] >> 16) & 255), g = ((rgb >> 8) & 255) - ((pal[i] >> 8) & 255), bl = (rgb & 255) - (pal[i] & 255);
        int d = r * r + g * g + bl * bl;
        if (d < dist) { best = i; dist = d; }
    }
    return "0123456789abcdef"[best];
}
static void sep(Buf &b) { if (b.n) { b.code('7'); b.add(", "); } }
static void coral_tag(TagEntry &e, const cJSON *tag) {
    char type[48], reason[200];
    clean(type, sizeof type, str(tag, "tag_type"));
    clean(reason, sizeof reason, str(tag, "reason"));
    if (!reason[0]) scopy(reason, sizeof reason, "No reason provided");
    struct Kind { const char *type, *label; char color; const char *icon; char icon_color; };
    static const Kind kinds[] = {
        {"sniper", "Sniper", '4', "S", '4'}, {"blatant_cheater", "Blatant Cheater", '4', "BC", '4'},
        {"closet_cheater", "Closet Cheater", 'e', "CC", '6'}, {"confirmed_cheater", "Confirmed Cheater", '4', "CC", 'c'},
        {"replays_needed", "Replays Needed", '7', "RN", '7'}, {"caution", "Caution", 'e', "C", 'e'},
        {"possible_sniper", "Possible Sniper", 'e', "PS", 'e'}, {"legit_sniper", "Legit Sniper", 'e', "LS", '3'},
        {"account", "Account", 'e', "", 0}, {"info", "Info", 'f', "", 0},
    };
    const Kind *k = nullptr;
    for (const Kind &x : kinds) if (ieq(type, x.type)) k = &x;
    Buf t = Buf{e.text[CORAL], (int)sizeof e.text[CORAL], slen(e.text[CORAL])};
    sep(t);
    if (k) tag_label(t, k->color, k->label); else t.add(type);
    t.add(" "); t.code('7'); t.ch('('); t.add(reason); t.ch(')');
    if (k && k->icon[0]) { Buf bb = Buf{e.badges[CORAL], (int)sizeof e.badges[CORAL], slen(e.badges[CORAL])}; tag_badge(bb, k->icon_color, k->icon); }
}
static void xadia_tag(TagEntry &e, const cJSON *tag) {
    char type[48], label[64], reason[200];
    clean(type, sizeof type, str(tag, "type"));
    clean(label, sizeof label, str(tag, "label"));
    clean(reason, sizeof reason, str(tag, "reason"));
    char color = 'd';
    const char *icon = label;
    if (seq(type, "hacker")) { color = 'c'; icon = "H"; }
    else if (seq(type, "sniper")) { color = '4'; icon = "S"; }
    else if (seq(type, "legit_sniper")) { color = '3'; icon = "LS"; }
    else if (seq(type, "alt")) { color = 'd'; icon = "A"; }
    else if (seq(type, "caution")) { color = 'e'; icon = "C"; }
    else if (seq(type, "possibly_cheating")) { color = '6'; icon = "R"; scopy(label, sizeof label, "Risky"); }
    Buf t = Buf{e.text[XADIA], (int)sizeof e.text[XADIA], slen(e.text[XADIA])};
    sep(t);
    tag_label(t, color, label);
    cJSON *verified = get(tag, "verified");
    if (jtype(verified) == 1) { t.add(" "); t.code('e'); t.add("[Unverified]"); }
    else if (jtype(verified) == 2) { t.add(" "); t.code('a'); t.add("[Verified]"); }
    if (reason[0]) { t.add(" "); t.code('7'); t.ch('('); t.add(reason); t.ch(')'); }
    Buf bb = Buf{e.badges[XADIA], (int)sizeof e.badges[XADIA], slen(e.badges[XADIA])};
    tag_badge(bb, color, icon);
}
static void watcher_tag(TagEntry &e, const cJSON *tag) {
    char label[64], detail[200], lowered[64];
    clean(label, sizeof label, str(tag, "text"));
    if (!label[0]) return;
    clean(detail, sizeof detail, str(tag, "tooltip"));
    int i = 0;
    for (; label[i] && i < 63; i++) lowered[i] = lower(label[i]);
    lowered[i] = 0;
    const char *icon = label;
    if (seq(lowered, "blatant") || seq(lowered, "bc")) icon = "BC";
    else if (seq(lowered, "closet") || seq(lowered, "cc")) icon = "CC";
    else if (seq(lowered, "boosting") || seq(lowered, "booster")) icon = "B";
    else if (seq(lowered, "sniper")) icon = "S";
    char color = legacy_color((int)jnum(tag, "color"));
    Buf t = Buf{e.text[WATCHER], (int)sizeof e.text[WATCHER], slen(e.text[WATCHER])};
    sep(t);
    tag_label(t, color, label);
    if (detail[0]) { t.add(" "); t.code('7'); t.ch('('); t.add(detail); t.ch(')'); }
    Buf bb = Buf{e.badges[WATCHER], (int)sizeof e.badges[WATCHER], slen(e.badges[WATCHER])};
    tag_badge(bb, color, icon);
}
static void tags_from(TagEntry &e, int s, const cJSON *list) {
    e.text[s][0] = e.badges[s][0] = 0;
    if (jtype(list) != 32) return;
    for (const cJSON *t = list->child; t; t = t->next) {
        if (s == CORAL) coral_tag(e, t);
        else if (s == XADIA) xadia_tag(e, t);
        else watcher_tag(e, t);
    }
}


// ---- requests: tag = generation (21 bits) | index (8 bits) | kind (3 bits) ----
enum { K_CORAL_BATCH = 0, K_XADIA_BATCH = 1, K_CORAL_ONE = 2, K_WATCHER_ONE = 3, K_FINALS = 4, K_BEDS = 5 };
static unsigned make_tag(unsigned gen, unsigned index, unsigned kind) { return (gen & 0x1fffff) << 11 | (index & 255) << 3 | kind; }
struct Batch { int source; unsigned short entry[60]; unsigned gen[60]; int n; bool used; double sent; unsigned seq; };
static Batch s_batches[8];
static unsigned s_batch_seq;
static double s_watcher_window[60];   // send times within the last minute (Watcher allows 60 per minute per key)
static double s_watcher_retry;        // after a 429: a minute off
static double s_one_sent[256][SOURCES];   // single requests: when they went out (30 s timeout)
static bool watcher_reserve(double now) {
    if (now < s_watcher_retry) return false;
    int recent = 0, oldest = 0;
    for (int i = 0; i < 60; i++) {
        if (now - s_watcher_window[i] < 60.0) recent++;
        if (s_watcher_window[i] < s_watcher_window[oldest]) oldest = i;
    }
    if (recent >= 60) return false;
    s_watcher_window[oldest] = now;
    return true;
}
static void key_refused(Jvm *jvm, int s, int status) {
    if (s_key_note[s] || (status != 401 && status != 403)) return;
    s_key_note[s] = true;
    char line[128];
    Buf b = buf(line, sizeof line);
    b.code(SOURCE_COLOR[s]); b.add(SOURCE_NAME[s]); b.code('c'); b.add(" refused the API key (");
    b.num(status); b.add("). Check it in Player Tags.");
    chat(jvm, line);
}
static void mark_failed(TagEntry &e, int s, double now) {
    e.state[s] = T_FAILED;
    e.retry[s] = now + (s == WATCHER ? 60.0 : 30.0);
}
static void mark_done(TagEntry &e, int s, double now) {
    e.state[s] = T_DONE;
    e.fetched[s] = now;
}
static bool wanted(const TagEntry &e, int s, double now) {
    if (!e.name[0] || now - e.used > 10.0 || !source_on(s)) return false;
    if (e.state[s] == T_PENDING) return false;
    if (e.state[s] == T_FAILED) return now >= e.retry[s];
    if (e.state[s] == T_DONE) return now - e.fetched[s] >= 300.0;   // Mellow TagRequests: 5 minute freshness
    return true;
}
static bool submit_batch(Jvm *jvm, int source, double now) {
    int bi = -1;
    for (int i = 0; i < 8; i++) if (!s_batches[i].used) { bi = i; break; }
    if (bi < 0) return false;
    Batch &bt = s_batches[bi];
    bt = Batch{};
    bt.source = source;
    static char body[4096];
    Buf b = buf(body, sizeof body);
    b.add(source == XADIA ? "{\"players\":[" : "{\"uuids\":[");
    for (int i = 0; i < 256 && bt.n < 60; i++) {
        TagEntry &e = s_tags[i];
        if (!wanted(e, source, now) || (source == CORAL && !e.id[0])) continue;   // Coral's batch takes UUIDs only
        if (bt.n) b.ch(',');
        b.ch('"'); b.add(e.id[0] ? e.id : e.name); b.ch('"');
        bt.entry[bt.n] = (unsigned short)i;
        bt.gen[bt.n] = e.generation;
        bt.n++;
    }
    if (!bt.n) return false;
    b.ch(']');
    if (source == XADIA) b.add(player_tags_xadia_verified.value ? ",\"verified_only\":true}" : ",\"verified_only\":false}");
    else b.ch('}');
    bt.seq = ++s_batch_seq & 0x1fffff;
    unsigned tag = make_tag(bt.seq, (unsigned)bi, source == XADIA ? K_XADIA_BATCH : K_CORAL_BATCH);
    const char *url = source == XADIA ? "https://xadia.club/v1/players" : "https://api.urchin.gg/v3/players";
    if (!stats_http_post(jvm, &s_owner, tag, url, "X-API-Key", source_key(source), body)) return false;
    bt.used = true;
    bt.sent = now;
    for (int i = 0; i < bt.n; i++) s_tags[bt.entry[i]].state[source] = T_PENDING;
    s_next_submit = now + 0.1;
    return true;
}
static bool submit_one(Jvm *jvm, int source, double now) {   // Watcher, and Coral for name-only (denicked) entries
    for (int i = 0; i < 256; i++) {
        TagEntry &e = s_tags[i];
        if (!wanted(e, source, now) || (source == CORAL && e.id[0])) continue;
        if (source == WATCHER && !watcher_reserve(now)) return false;
        char key[320], url[768], ident[48];
        if (e.id[0]) libc_snprintf(ident, sizeof ident, "%.8s-%.4s-%.4s-%.4s-%.12s", e.id, e.id + 8, e.id + 12, e.id + 16, e.id + 20);
        else scopy(ident, sizeof ident, e.name);
        bool ok;
        if (source == WATCHER) {   // Watcher returns nothing for compact UUIDs: the dashed form
            url_encode(key, sizeof key, source_key(source));
            libc_snprintf(url, sizeof url, "https://api.watchertag.com/api/v1/cubelify?key=%s&%s=%s", key, e.id[0] ? "uuid" : "ign", ident);
            ok = stats_http_request(jvm, &s_owner, make_tag(e.generation, (unsigned)i, K_WATCHER_ONE), url, "", "");
        } else {
            libc_snprintf(url, sizeof url, "https://api.urchin.gg/v3/player/tags?player=%s", ident);
            ok = stats_http_request(jvm, &s_owner, make_tag(e.generation, (unsigned)i, K_CORAL_ONE), url, "X-API-Key", source_key(source));
        }
        if (!ok) return false;
        e.state[source] = T_PENDING;
        s_one_sent[i][source] = now;
        s_next_submit = now + 0.1;
        return true;
    }
    return false;
}

static void normalize_id(const char *in, char *out, int cap) {   // lower case, no dashes
    int n = 0;
    for (; *in && n + 1 < cap; in++) if (*in != '-') out[n++] = lower(*in);
    out[n] = 0;
}
static bool entry_matches(const TagEntry &e, const char *query) {
    char q[48];
    normalize_id(query, q, sizeof q);
    return e.id[0] ? seq(e.id, q) : ieq(e.name, q);
}

// ------------------------------------------------------------------------------------------------------------
// Denicker: finals / beds numbers (NumberDenicker)
// ------------------------------------------------------------------------------------------------------------
static const int RANGES[5] = {0, 50, 100, 200, 500};
static const int LIMITS[3] = {5, 10, 20};
static int pick(const int *t, int n, int i) { return t[i < 0 ? 0 : i >= n ? n - 1 : i]; }
struct ChatLine { char text[256]; };
static ChatLine s_lines[16];
static unsigned s_line_head, s_line_n;
static unsigned char s_line_lock;
static bool s_aurora_note;

// "<victim> was <nick>'s final #<N>. FINAL KILL!"
static bool parse_final(const char *s, char *nick, int cap, long long *number) {
    const char *p = s;
    while (word_char(*p)) p++;
    if (p == s || !starts(p, " was ")) return false;
    p += 5;
    const char *a = p;
    while (word_char(*p) || *p == '-') p++;
    if (p == a || !starts(p, "'s final #")) return false;
    int n = 0;
    for (const char *q = a; q < p && n + 1 < cap; q++) nick[n++] = *q;
    nick[n] = 0;
    p += 10;
    long long v = 0;
    bool digit = false;
    for (; (*p >= '0' && *p <= '9') || *p == ','; p++) if (*p != ',') { v = v * 10 + (*p - '0'); digit = true; }
    if (!digit || !seq(p, ". FINAL KILL!")) return false;
    *number = v;
    return true;
}
// "[BED DESTRUCTION > ]<Team> Bed|bed was bed #<N> destroyed by <nick>!"
static bool parse_bed(const char *s, char *nick, int cap, long long *number) {
    const char *p = s;
    if (starts(p, "BED DESTRUCTION > ")) p += 18;
    const char *a = p;
    while (word_char(*p)) p++;
    if (p == a || !(starts(p, " Bed was bed #") || starts(p, " bed was bed #"))) return false;
    p += 14;
    long long v = 0;
    bool digit = false;
    for (; (*p >= '0' && *p <= '9') || *p == ','; p++) if (*p != ',') { v = v * 10 + (*p - '0'); digit = true; }
    if (!digit || !starts(p, " destroyed by ")) return false;
    p += 14;
    a = p;
    while (word_char(*p) || *p == '-') p++;
    if (p == a || !seq(p, "!")) return false;
    int n = 0;
    for (const char *q = a; q < p && n + 1 < cap; q++) nick[n++] = *q;
    nick[n] = 0;
    *number = v;
    return true;
}
static void denick_query(J &j, Nick &n, bool finals, long long number) {
    if (!denicker_aurora_key.value[0]) {
        if (!s_aurora_note) {
            s_aurora_note = true;
            char line[128];
            Buf b = buf(line, sizeof line);
            b.code('c'); b.add("Denicker: add an Aurora API key for finals / beds denicking.");
            chat(j.jvm, line);
        }
        return;
    }
    int range = pick(RANGES, 5, finals ? denicker_finals_range.value : denicker_beds_range.value);
    int max = pick(LIMITS, 3, denicker_max_results.value);
    char key[320], url[768];
    url_encode(key, sizeof key, denicker_aurora_key.value);
    libc_snprintf(url, sizeof url, "https://bordic.xyz/api/v2/resources/lookup/%s?key=%s&value=%lld&range=%d&max=%d",
                  finals ? "finals" : "beds", key, number, range, max);
    unsigned index = (unsigned)(&n - s_nicks);
    if (!stats_http_request(j.jvm, &s_owner, make_tag(n.generation, index, finals ? K_FINALS : K_BEDS), url, "", "")) return;
    if (finals) n.finals_flight = true; else n.beds_flight = true;
    char line[128];
    Buf b = buf(line, sizeof line);
    b.code('a'); b.add("Attempting to denick "); b.add(n.nick); b.add(" with "); b.num(number); b.add(finals ? " finals" : " beds");
    chat(j.jvm, line);
}
static void denick_line(J &j, const char *text) {
    char nick[20];
    long long number = 0;
    bool finals = parse_final(text, nick, sizeof nick, &number);
    if (!finals && !parse_bed(text, nick, sizeof nick, &number)) return;
    if (!in_tab(nick, true)) return;   // nicked (version 1) and still in the game
    Nick *n = nick_find(nick, true);
    if (!n || n->real[0]) return;
    if (finals) {
        if ((double)number < denicker_min_finals.value || n->finals_flight || (n->finals_checked && n->has_finals_fuzzy)) return;
    } else if (n->beds_flight || (n->beds_checked && n->has_beds_fuzzy)) return;
    denick_query(j, *n, finals, number);
}
static void list_add(char (*list)[20], int *count, int cap, const char *name) {
    for (int i = 0; i < *count; i++) if (ieq(list[i], name)) return;
    if (*count < cap) scopy(list[(*count)++], 20, name);
}
static bool list_has(char (*list)[20], int count, const char *name) {
    for (int i = 0; i < count; i++) if (ieq(list[i], name)) return true;
    return false;
}
static void denick_reply(J &j, Nick &n, bool finals, const StatsHttpResult &r) {
    if (finals) n.finals_flight = false; else n.beds_flight = false;
    if (n.real[0]) return;
    cJSON *root = r.status == 200 && r.body ? cjson_parse(r.body) : nullptr;
    char line[1024];
    Buf b = buf(line, sizeof line);
    if (!root || !jtrue(get(root, "success"))) {
        if (root) cjson_delete(root);
        b.code('c'); b.add("Error fetching data from Aurora API");
        if (r.status == 401 || r.status == 403) { b.add(" (key refused, "); b.num(r.status); b.ch(')'); }
        b.ch('.');
        chat(j.jvm, line);
        return;
    }
    int range = pick(RANGES, 5, finals ? denicker_finals_range.value : denicker_beds_range.value);
    cJSON *data = get(root, "data");
    char (*fuzzy)[20] = finals ? n.finals_fuzzy : n.beds_fuzzy;
    int *fuzzy_n = finals ? &n.finals_fuzzy_n : &n.beds_fuzzy_n;
    *fuzzy_n = 0;
    char exact[20][20];
    int exact_n = 0;
    b.code('a'); b.add("Found potential "); b.add(finals ? "finals" : "beds"); b.add(" players: ");
    bool any = false;
    for (cJSON *p = jtype(data) == 32 ? data->child : nullptr; p; p = p->next) {
        char name[20];
        clean(name, sizeof name, str(p, "name"));
        int distance = (int)jnum(p, "distance");
        if (!name[0] || distance > range) continue;
        list_add(fuzzy, fuzzy_n, 20, name);
        if (distance == 0) list_add(exact, &exact_n, 20, name);
        if (any) { b.code('7'); b.add(", "); }
        b.code('a'); b.add(name); b.add(" "); b.code('7'); b.add("(distance: "); b.num(distance); b.ch(')');
        any = true;
    }
    cjson_delete(root);
    if (denicker_fuzzy.value) { if (!any) { b.code('7'); b.add("none"); } chat(j.jvm, line); }
    if (finals) n.has_finals_fuzzy = true; else n.has_beds_fuzzy = true;
    if (n.has_finals_fuzzy && n.has_beds_fuzzy && denicker_fuzzy.value) {
        b = buf(line, sizeof line);
        int hits = 0;
        for (int i = 0; i < n.finals_fuzzy_n; i++)
            if (list_has(n.beds_fuzzy, n.beds_fuzzy_n, n.finals_fuzzy[i])) {
                if (!hits) { b.code('a'); b.add("Found fuzzy matches for "); b.add(n.nick); b.add(": "); }
                else b.add(", ");
                b.add(n.finals_fuzzy[i]);
                hits++;
            }
        if (!hits) { b.code('c'); b.add("No fuzzy match found for "); b.add(n.nick); }
        chat(j.jvm, line);
    }
    // exact matches (PotentialNick.recordMatches): the first list seeds, the second one filters
    if (!n.finals_checked && !n.beds_checked) {
        for (int i = 0; i < exact_n; i++) list_add(n.potentials, &n.potential_n, 10, exact[i]);
    } else {
        int k = 0;
        for (int i = 0; i < n.potential_n; i++)
            if (list_has(exact, exact_n, n.potentials[i])) { if (k != i) scopy(n.potentials[k], 20, n.potentials[i]); k++; }
        n.potential_n = k;
    }
    if (finals) n.finals_checked = true; else n.beds_checked = true;
    if (n.finals_checked && n.beds_checked) {
        if (n.potential_n == 1) resolve(j, n, n.potentials[0], false);
        else {
            b = buf(line, sizeof line);
            b.code('c'); b.add("No definitive name found for "); b.add(n.nick);
            chat(j.jvm, line);
        }
    }
}

// netty thread: copy kill / bed lines for the game thread
extern "C" void denicker_on_packet_received(void *event) {
    struct Pkt { int type; int padding_04; Jvm *jvm; jobject pkt; long long time; int id; int verdict; };
    Pkt *e = (Pkt *)event;
    if (!e || !e->jvm || !e->pkt || e->time != 0 || e->verdict == 2) return;
    if (!denicker_module.enabled || !denicker_numbers.value || !__atomic_load_n(&s_s02_ready, __ATOMIC_ACQUIRE)) return;
    JNIEnv *env = e->jvm->env;
    if (!env) return;
    Tbl *t = slinky_jni(env);
    if (!t || !t->IsInstanceOf(env, e->pkt, c_s02)) { if (t && t->ExceptionCheck(env)) t->ExceptionClear(env); return; }
    if (t->PushLocalFrame(env, 8) < 0) { if (t->ExceptionCheck(env)) t->ExceptionClear(env); return; }
    jobject comp = t->GetObjectField(env, e->pkt, f_chat);
    jobject text = (t->ExceptionCheck(env) || !comp) ? nullptr : t->CallObjectMethod(env, comp, m_unformatted);
    if (t->ExceptionCheck(env)) { t->ExceptionClear(env); text = nullptr; }
    ChatLine line;
    read_string(env, t, text, line.text, sizeof line.text);
    t->PopLocalFrame(env, nullptr);
    int n = slen(line.text);
    while (n && line.text[n - 1] == ' ') line.text[--n] = 0;
    const char *s = line.text;
    while (*s == ' ') s++;
    bool want = false;
    for (const char *p = s; *p; p++) if (starts(p, "FINAL KILL!") || starts(p, " destroyed by ")) { want = true; break; }
    if (!want) return;
    if (s != line.text) { char tmp[256]; scopy(tmp, sizeof tmp, s); scopy(line.text, sizeof line.text, tmp); }
    while (__atomic_test_and_set(&s_line_lock, __ATOMIC_ACQUIRE)) {}
    if (s_line_n == 16) { s_line_head = (s_line_head + 1) % 16; s_line_n--; }
    s_lines[(s_line_head + s_line_n++) % 16] = line;
    __atomic_clear(&s_line_lock, __ATOMIC_RELEASE);
}
static bool pop_line(ChatLine *out) {
    while (__atomic_test_and_set(&s_line_lock, __ATOMIC_ACQUIRE)) {}
    bool have = s_line_n != 0;
    if (have) { *out = s_lines[s_line_head]; s_line_head = (s_line_head + 1) % 16; s_line_n--; }
    __atomic_clear(&s_line_lock, __ATOMIC_RELEASE);
    return have;
}

// ------------------------------------------------------------------------------------------------------------
// replies
// ------------------------------------------------------------------------------------------------------------
static void tag_reply(J &j, unsigned kind, unsigned index, unsigned gen, const StatsHttpResult &r, double now) {
    if (kind == K_CORAL_BATCH || kind == K_XADIA_BATCH) {
        if (index >= 8 || !s_batches[index].used || s_batches[index].seq != gen) return;
        Batch &bt = s_batches[index];
        bt.used = false;
        int s = bt.source;
        cJSON *root = r.status == 200 && r.body ? cjson_parse(r.body) : nullptr;
        cJSON *list = root ? get(root, s == XADIA ? "results" : "players") : nullptr;
        for (int i = 0; i < bt.n; i++) {
            TagEntry &e = s_tags[bt.entry[i]];
            if (e.generation != bt.gen[i] || e.state[s] != T_PENDING) continue;
            if (!list) { mark_failed(e, s, now); continue; }
            const cJSON *tags = nullptr;
            bool found = false;
            for (cJSON *p = list->child; p && !found; p = p->next) {
                if (s == XADIA) {
                    if (!entry_matches(e, str(p, "query"))) continue;
                    found = true;
                    if (jtrue(get(p, "found"))) tags = get(p, "tags");
                } else if (p->string && entry_matches(e, p->string)) {
                    found = true;
                    tags = jtype(p) == 32 ? p : get(p, "tags");
                }
            }
            tags_from(e, s, tags);   // a player missing from the reply has no tags
            mark_done(e, s, now);
        }
        if (root) cjson_delete(root);
        if (!list) key_refused(j.jvm, s, r.status);
        return;
    }
    if (index >= 256) return;
    TagEntry &e = s_tags[index];
    int s = kind == K_WATCHER_ONE ? WATCHER : CORAL;
    if ((e.generation & 0x1fffff) != gen || e.state[s] != T_PENDING) return;
    if (s == WATCHER && r.status == 429) s_watcher_retry = now + 60.0;
    cJSON *root = r.status == 200 && r.body ? cjson_parse(r.body) : nullptr;
    bool bad = !root;
    if (root && s == WATCHER) {   // Cubelify: "error" absent / null / false on success
        cJSON *err = get(root, "error");
        int t = jtype(err);
        if (err && t != 4 && t != 1 && !(t == 16 && seq(str(root, "error"), "false"))) bad = true;   // Mellow WatcherApi.error
    }
    if (bad) { mark_failed(e, s, now); key_refused(j.jvm, s, r.status); }
    else { tags_from(e, s, get(root, "tags")); mark_done(e, s, now); }
    if (root) cjson_delete(root);
}
static void pump(J *j, double now) {
    StatsHttpResult r;
    while (stats_http_poll(&s_owner, &r)) {
        unsigned kind = r.tag & 7, index = (r.tag >> 3) & 255, gen = r.tag >> 11;
        if (j) {
            if (kind == K_FINALS || kind == K_BEDS) {
                if (index < 48 && s_nicks[index].nick[0] && (s_nicks[index].generation & 0x1fffff) == gen)
                    denick_reply(*j, s_nicks[index], kind == K_FINALS, r);
            } else tag_reply(*j, kind, index, gen, r, now);
        }
        stats_http_release(&r);
    }
    // requests the worker never answered (30 s): free them for a retry
    for (int i = 0; i < 8; i++)
        if (s_batches[i].used && now - s_batches[i].sent > 30.0) {
            Batch &bt = s_batches[i];
            bt.used = false;
            for (int k = 0; k < bt.n; k++) {
                TagEntry &e = s_tags[bt.entry[k]];
                if (e.generation == bt.gen[k] && e.state[bt.source] == T_PENDING) mark_failed(e, bt.source, now);
            }
        }
    for (int i = 0; i < 256; i++) {
        TagEntry &e = s_tags[i];
        if (e.state[WATCHER] == T_PENDING && now - s_one_sent[i][WATCHER] > 30.0) mark_failed(e, WATCHER, now);
        if (!e.id[0] && e.state[CORAL] == T_PENDING && now - s_one_sent[i][CORAL] > 30.0) mark_failed(e, CORAL, now);
    }
}

// "<name> is tagged on <Source> for: <tags>" once per player per world (Mellow StatsChecker / PregameStats)
static void announce(J &j, double now) {
    if (!player_tags_alerts.value) return;
    for (TagEntry &e : s_tags) {
        if (!e.name[0] || e.announced || now - e.used > 10.0) continue;
        bool waiting = false, any = false;
        for (int s = 0; s < SOURCES; s++) {
            if (!source_on(s)) continue;
            if (e.state[s] == T_NONE || e.state[s] == T_PENDING) waiting = true;
            if (e.state[s] == T_DONE && e.text[s][0]) any = true;
        }
        if (waiting) continue;
        e.announced = true;
        if (!any) continue;
        for (int s = 0; s < SOURCES; s++) {
            if (!source_on(s) || e.state[s] != T_DONE || !e.text[s][0]) continue;
            char line[640];
            Buf b = buf(line, sizeof line);
            b.code('c'); b.add(e.name); b.add(" is tagged on "); b.code(SOURCE_COLOR[s]); b.add(SOURCE_NAME[s]); b.code('c'); b.add(" for: ");
            b.add(e.text[s]);
            chat(j.jvm, line);
        }
    }
}

// ------------------------------------------------------------------------------------------------------------
// handlers
// ------------------------------------------------------------------------------------------------------------
static jobject s_world;   // weak global ref: the world the per-game state belongs to
static double s_shared_at;
static int s_submit_turn;
static void reset_world() {
    s_tab_n = 0;
    s_scan_at = 0;
    for (Nick &n : s_nicks) n = Nick{};
    for (TagEntry &e : s_tags) e.announced = false;
    ChatLine dump;
    while (pop_line(&dump)) {}
}
static void shared_tick(Ctx *ctx) {
    double now = time_now();
    if (now - s_shared_at < 0.03) return;   // both modules' late ticks: once per game tick
    s_shared_at = now;
    bool tags_on = player_tags_module.enabled, den_on = denicker_module.enabled;
    J j;
    if (!tags_on && !den_on) { pump(nullptr, now); return; }   // both off: only drain replies, no JNI
    if (!begin(j, ctx)) { pump(nullptr, now); return; }
    // settings: a changed key or filter starts the tag cache over
    bool changed = s_last_verified != (player_tags_xadia_verified.value != 0);
    for (int s = 0; s < SOURCES; s++) if (!seq(s_last_keys[s], source_key(s))) changed = true;
    if (changed) {
        tags_clear();
        for (int s = 0; s < SOURCES; s++) scopy(s_last_keys[s], 101, source_key(s));
        s_last_verified = player_tags_xadia_verified.value != 0;
    }
    pump(&j, now);
    if (!ctx->world || !ctx->player) {
        if (!ctx->world && s_world) { j.t->DeleteWeakGlobalRef(j.env, (jweak)s_world); s_world = 0; reset_world(); }
        end(j);
        return;
    }
    if (!s_world || !j.t->IsSameObject(j.env, s_world, (jobject)ctx->world)) {
        if (s_world) j.t->DeleteWeakGlobalRef(j.env, (jweak)s_world);
        s_world = j.t->NewWeakGlobalRef(j.env, (jobject)ctx->world);
        reset_world();
    }
    if (now - s_scan_at >= 1.0) { s_scan_at = now; scan(j); }
    if (den_on) {
        ChatLine line;
        while (pop_line(&line)) if (denicker_numbers.value) denick_line(j, line.text);
    }
    if (tags_on && now >= s_next_submit) {
        // one request per tick, round robin: Xadia batch, Coral batch, Coral single, Watcher single
        for (int k = 0; k < 4; k++) {
            int turn = (s_submit_turn + k) % 4;
            bool sent = turn == 0 ? submit_batch(j.jvm, XADIA, now) : turn == 1 ? submit_batch(j.jvm, CORAL, now)
                      : turn == 2 ? submit_one(j.jvm, CORAL, now) : submit_one(j.jvm, WATCHER, now);
            if (sent) { s_submit_turn = turn + 1; break; }
        }
    }
    if (tags_on) announce(j, now);
    end(j);
}
extern "C" void player_tags_on_late_tick(void *event) { shared_tick(event ? ((Hook *)event)->ctx : nullptr); }
extern "C" void denicker_on_late_tick(void *event) { shared_tick(event ? ((Hook *)event)->ctx : nullptr); }
