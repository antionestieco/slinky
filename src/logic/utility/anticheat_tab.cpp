// Anticheat tab markers - OpenJade MixinGuiPlayerTabOverlay.getPlayerName (RETURN) + Denick.getTabMarker, ported
// without a class hook: the tab overlay prints NetworkPlayerInfo.displayName when it is set, otherwise
// ScorePlayerTeam.formatPlayerName(getPlayerTeam(), profile name). For a marked entry we set displayName to
// ChatComponentText(<that same string> + marker), recomputed every tick, and put the server's own value back
// when the marker goes away / the module turns off. A displayName the server set is wrapped, never lost.
//   Jade order: Denick marker, then Anticheat " §6⚠§r". Lag Range has no Jade tab marker; " §b⚡§r" is ours.
//   Nicked  (Denick.vUpo70 + cleanNick/isValidPlayerName): profile UUID version 1 -> " §5*§r"
//   Flagged (Anticheat.WfMt): AnticheatBlacklist.isBlacklisted(uuid, profile name) -> " §6⚠§r"
//   Lagged  (ours): flagged by Lag Range this world -> " §b⚡§r"
// Game thread only (EV_PLAYER_UPDATE / EV_TOGGLE / EV_SHUTDOWN).
#include "slinky/newmod.h"

static bool same_chars(const jchar *a, const jchar *b, int n) {   // no memcmp import
    for (int i = 0; i < n; i++) if (a[i] != b[i]) return false;
    return true;
}
extern "C" BoolSetting anticheat_tab_icon, anticheat_tab_nicked, anticheat_tab_lagged;
extern "C" bool anticheat_tab_flagged(unsigned long long hi, unsigned long long lo, const char *name);
extern "C" bool anticheat_tab_lag_marked(unsigned long long hi, unsigned long long lo);

typedef const JNINativeInterface_ Tbl;

static inline bool failed(Tbl *t, JNIEnv *env) {
    if (!t->ExceptionCheck(env)) return false;
    t->ExceptionClear(env);
    return true;
}

static bool s_looked_up, s_ok;
static jclass c_profile;
static jmethodID m_values, m_to_array, m_profile, m_profile_id, m_profile_name, m_format_name;

static void lookup(Jvm *jvm) {
    if (s_looked_up) return;
    s_looked_up = true;
    JIds *ids = jvm->ids;
    jclass cls;
    jmethodID mid;
    cls = 0;
    jclass c_map = ext_class(jvm, &cls, {"java/util/Map", "java/util/Map", "java/util/Map"});
    cls = 0;
    jclass c_coll = ext_class(jvm, &cls, {"java/util/Collection", "java/util/Collection", "java/util/Collection"});
    cls = 0;
    c_profile = ext_class(jvm, &cls, {"com/mojang/authlib/GameProfile", "com/mojang/authlib/GameProfile", "com/mojang/authlib/GameProfile"});
    mid = 0;
    m_values = ext_method(jvm, &mid, c_map, {"values", "values", "values"}, {"()Ljava/util/Collection;", "()Ljava/util/Collection;", "()Ljava/util/Collection;"}, false);
    mid = 0;
    m_to_array = ext_method(jvm, &mid, c_coll, {"toArray", "toArray", "toArray"}, {"()[Ljava/lang/Object;", "()[Ljava/lang/Object;", "()[Ljava/lang/Object;"}, false);
    mid = 0;
    m_profile = ext_method(jvm, &mid, ids->NetworkPlayerInfo, {"a", "getGameProfile", "func_178845_a"},
                           {"()Lcom/mojang/authlib/GameProfile;", "()Lcom/mojang/authlib/GameProfile;", "()Lcom/mojang/authlib/GameProfile;"}, false);
    mid = 0;
    m_profile_id = ext_method(jvm, &mid, c_profile, {"getId", "getId", "getId"}, {"()Ljava/util/UUID;", "()Ljava/util/UUID;", "()Ljava/util/UUID;"}, false);
    mid = 0;
    m_profile_name = ext_method(jvm, &mid, c_profile, {"getName", "getName", "getName"}, {"()Ljava/lang/String;", "()Ljava/lang/String;", "()Ljava/lang/String;"}, false);
    mid = 0;
    m_format_name = ext_method(jvm, &mid, ids->ScorePlayerTeam, {"a", "formatPlayerName", "func_96667_a"},
                               {"(Lauq;Ljava/lang/String;)Ljava/lang/String;", "(Lnet/minecraft/scoreboard/Team;Ljava/lang/String;)Ljava/lang/String;",
                                "(Lnet/minecraft/scoreboard/Team;Ljava/lang/String;)Ljava/lang/String;"}, true);
    failed(slinky_jni(jvm->env), jvm->env);
    s_ok = m_values && m_to_array && m_profile && m_profile_id && m_profile_name && m_format_name && ids->NetworkPlayerInfo &&
           ids->NetworkPlayerInfo_displayName && ids->NetworkPlayerInfo_getPlayerTeam && ids->ScorePlayerTeam && ids->ChatComponentText &&
           ids->ChatComponentText__init_ && ids->IChatComponent_getFormattedText && ids->Minecraft_getNetHandler &&
           ids->NetHandlerPlayClient_playerInfoMap && ids->UUID_getMostSignificantBits && ids->UUID_getLeastSignificantBits;
}

// one tab entry we changed
struct Entry {
    bool used, seen;
    jobject info;    // global: the NetworkPlayerInfo
    jobject orig;    // global or 0: the displayName we found (server's)
    jobject ours;    // global: the ChatComponentText we set
    jchar text[200]; // what ours prints
    int text_len;
};
static const int MAX_ENTRIES = 256;
static Entry g_e[MAX_ENTRIES];

static void free_entry(Tbl *t, JNIEnv *env, Entry &e) {
    if (e.info) t->DeleteGlobalRef(env, e.info);
    if (e.orig) t->DeleteGlobalRef(env, e.orig);
    if (e.ours) t->DeleteGlobalRef(env, e.ours);
    __builtin_memset(&e, 0, sizeof e);
}
// put the server's displayName back if the field still holds ours
static void restore_entry(Tbl *t, JNIEnv *env, JIds *ids, Entry &e) {
    jobject cur = t->GetObjectField(env, e.info, ids->NetworkPlayerInfo_displayName);
    if (!failed(t, env) && e.ours && t->IsSameObject(env, cur, e.ours)) {
        t->SetObjectField(env, e.info, ids->NetworkPlayerInfo_displayName, e.orig);
        failed(t, env);
    }
    if (cur) t->DeleteLocalRef(env, cur);
}

extern "C" void anticheat_tab_restore_all(Jvm *jvm) {
    if (!jvm || !jvm->env || !jvm->ids) return;
    JNIEnv *env = jvm->env;
    Tbl *t = slinky_jni(env);
    for (int i = 0; i < MAX_ENTRIES; i++) {
        if (!g_e[i].used) continue;
        restore_entry(t, env, jvm->ids, g_e[i]);
        free_entry(t, env, g_e[i]);
    }
}

// Denick.cleanNick (drop &x / §x pairs, cut at the first space, trim) + isValidPlayerName
static bool valid_nick(const jchar *s, int n) {
    jchar b[64];
    int m = 0;
    for (int i = 0; i < n && m < 64; i++) {
        jchar c = s[i];
        if ((c == '&' || c == 0xa7) && i + 1 < n) { i++; continue; }
        b[m++] = c;
    }
    int lo = 0, hi = m;   // String.trim
    while (lo < hi && b[lo] <= ' ') lo++;
    while (hi > lo && b[hi - 1] <= ' ') hi--;
    for (int i = lo; i < hi; i++)
        if (b[i] == ' ') { hi = i; break; }
    while (hi > lo && b[hi - 1] <= ' ') hi--;
    int len = hi - lo;
    if (len < 3 || len > 16) return false;
    for (int i = lo; i < hi; i++) {
        jchar c = b[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c > 0x7f;   // isLetterOrDigit (non-ASCII: accepted)
        if (!ok) return false;
    }
    return true;
}

static void append(jchar *out, int &n, int cap, const jchar *s, int len) {
    for (int i = 0; i < len && n < cap; i++) out[n++] = s[i];
}

static void tab_entry(Tbl *t, JNIEnv *env, JIds *ids, jobject info) {
    Entry *e = nullptr;
    for (int i = 0; i < MAX_ENTRIES && !e; i++)
        if (g_e[i].used && t->IsSameObject(env, g_e[i].info, info)) e = &g_e[i];
    if (e) e->seen = true;   // kept (not dropped unrestored) even if a call below fails
    jobject prof = t->CallObjectMethod(env, info, m_profile);
    if (failed(t, env) || !prof) return;
    jobject uuid = t->CallObjectMethod(env, prof, m_profile_id);
    jstring name = (jstring)t->CallObjectMethod(env, prof, m_profile_name);
    if (failed(t, env)) return;
    // marker (Jade: denick marker, then the Anticheat icon)
    static const jchar NICK[] = {' ', 0xa7, '5', '*', 0xa7, 'r'};
    static const jchar WARN[] = {' ', 0xa7, '6', 0x26a0, 0xa7, 'r'};
    static const jchar LAG[] = {' ', 0xa7, 'b', 0x26a1, 0xa7, 'r'};
    jchar marker[24];
    int mn = 0;
    if (uuid && name) {
        unsigned long long hi = (unsigned long long)t->CallLongMethod(env, uuid, ids->UUID_getMostSignificantBits);
        unsigned long long lo = (unsigned long long)t->CallLongMethod(env, uuid, ids->UUID_getLeastSignificantBits);
        if (failed(t, env)) return;
        jchar nm[64];
        int nn = t->GetStringLength(env, name);
        if (nn > 64) nn = 64;
        t->GetStringRegion(env, name, 0, nn, nm);
        if (failed(t, env)) return;
        if (anticheat_tab_nicked.value && ((hi >> 12) & 0xf) == 1 && valid_nick(nm, nn)) append(marker, mn, 24, NICK, 6);
        if (anticheat_tab_icon.value) {
            char an[40];
            int k = 0;
            for (int i = 0; i < nn && k < 39; i++) an[k++] = nm[i] < 0x80 ? (char)nm[i] : '?';
            an[k] = 0;
            if (anticheat_tab_flagged(hi, lo, an)) append(marker, mn, 24, WARN, 6);
        }
        if (anticheat_tab_lagged.value && anticheat_tab_lag_marked(hi, lo)) append(marker, mn, 24, LAG, 6);
    }

    if (!mn && !e) return;

    jobject cur = t->GetObjectField(env, info, ids->NetworkPlayerInfo_displayName);
    if (failed(t, env)) return;
    bool ours_live = e && e->ours && t->IsSameObject(env, cur, e->ours);
    if (!mn) {   // unmarked: give the server's value back
        if (ours_live) {
            t->SetObjectField(env, info, ids->NetworkPlayerInfo_displayName, e->orig);
            failed(t, env);
        }
        free_entry(t, env, *e);
        return;
    }
    if (!e) {
        for (int i = 0; i < MAX_ENTRIES && !e; i++)
            if (!g_e[i].used) e = &g_e[i];
        if (!e) return;
        e->used = e->seen = true;
        e->info = t->NewGlobalRef(env, info);
    }
    if (!ours_live) {   // first time, or the server replaced displayName since: that is the new original
        if (e->orig) t->DeleteGlobalRef(env, e->orig);
        e->orig = cur ? t->NewGlobalRef(env, cur) : nullptr;
        if (e->ours) t->DeleteGlobalRef(env, e->ours);
        e->ours = nullptr;
        e->text_len = -1;
    }
    // GuiPlayerTabOverlay.getPlayerName
    jstring base;
    if (e->orig) {
        base = (jstring)t->CallObjectMethod(env, e->orig, ids->IChatComponent_getFormattedText);
    } else {
        jobject team = t->CallObjectMethod(env, info, ids->NetworkPlayerInfo_getPlayerTeam);
        if (failed(t, env)) return;
        base = (jstring)t->CallStaticObjectMethod(env, (jclass)ids->ScorePlayerTeam, m_format_name, team, name);
    }
    if (failed(t, env) || !base) return;
    jchar text[200];
    int bn = t->GetStringLength(env, base);
    if (bn > 200 - mn) bn = 200 - mn;
    t->GetStringRegion(env, base, 0, bn, text);
    if (failed(t, env)) return;
    int tn = bn;
    append(text, tn, 200, marker, mn);
    if (e->ours && e->text_len == tn && same_chars(e->text, text, tn)) return;   // unchanged
    jstring js = t->NewString(env, text, tn);
    if (failed(t, env) || !js) return;
    jobject comp = t->NewObject(env, (jclass)ids->ChatComponentText, ids->ChatComponentText__init_, js);
    if (failed(t, env) || !comp) return;
    t->SetObjectField(env, info, ids->NetworkPlayerInfo_displayName, comp);
    if (failed(t, env)) return;
    if (e->ours) t->DeleteGlobalRef(env, e->ours);
    e->ours = t->NewGlobalRef(env, comp);
    __builtin_memcpy(e->text, text, tn * sizeof(jchar));
    e->text_len = tn;
}

// once per tick while Anticheat is on (game thread)
extern "C" void anticheat_tab_tick(Jvm *jvm, jobject mc) {
    if (!jvm || !jvm->env || !jvm->ids || !mc) return;
    JNIEnv *env = jvm->env;
    Tbl *t = slinky_jni(env);
    JIds *ids = jvm->ids;
    lookup(jvm);
    if (!s_ok) return;
    bool any = anticheat_tab_icon.value || anticheat_tab_nicked.value || anticheat_tab_lagged.value;
    bool tracked = false;
    for (int i = 0; i < MAX_ENTRIES; i++) {
        g_e[i].seen = false;
        tracked |= g_e[i].used;
    }
    if (!any && !tracked) return;
    if (t->PushLocalFrame(env, 64) < 0) {
        failed(t, env);
        return;
    }
    jobject nh = t->CallObjectMethod(env, mc, ids->Minecraft_getNetHandler);
    jobject map = (!failed(t, env) && nh) ? t->GetObjectField(env, nh, ids->NetHandlerPlayClient_playerInfoMap) : nullptr;
    jobject vals = (!failed(t, env) && map) ? t->CallObjectMethod(env, map, m_values) : nullptr;
    jobjectArray arr = (!failed(t, env) && vals) ? (jobjectArray)t->CallObjectMethod(env, vals, m_to_array) : nullptr;
    if (!failed(t, env) && arr) {
        int n = t->GetArrayLength(env, arr);
        for (int i = 0; i < n; i++) {
            if (t->PushLocalFrame(env, 32) < 0) {
                failed(t, env);
                break;
            }
            jobject info = t->GetObjectArrayElement(env, arr, i);
            if (!failed(t, env) && info) tab_entry(t, env, ids, info);
            failed(t, env);
            t->PopLocalFrame(env, nullptr);
        }
    }
    // entries no longer in the tab list: the server dropped them, nothing to put back
    for (int i = 0; i < MAX_ENTRIES; i++)
        if (g_e[i].used && !g_e[i].seen) free_entry(t, env, g_e[i]);
    failed(t, env);
    t->PopLocalFrame(env, nullptr);
}
