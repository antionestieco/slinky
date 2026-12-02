// Held Item Alerts - port of the alerts of OpenJade's Bedwars Utils (jade/client/module/minigames/BedwarsUtils.java:
// handlePlayerEquipment, handleHeldItemChange, handleArmorChange, checkEnchantmentUpgrades, Ht19 / findArmorAlert /
// NHPiYuh, the zkVv7 alert table, scanPlayerEquipment, getPlayerTeamColor / getTeamDisplayName, and
// ScoreboardUtils.getBedWarsBoardType). Matching, timers, keys and message text follow Jade; "Jade" is never printed.
//
// Jade seam                              -> Slinky
//   PacketReceiveEvent (HIGHEST, S04)    -> 2  EV_PACKET_RECEIVED (netty): entity id, slot and a global ref to the
//                                           packet's ItemStack are queued; the game thread handles them at the next
//                                           onUpdate (Jade handled them on arrival). Board type = the one read last tick.
//   onUpdate                             -> 17 EV_PLAYER_UPDATE (board type, queued S04s, the 100-tick scan)
//   onEnable / onDisable / self join     -> 5  EV_TOGGLE / 20 EV_WORLD_CHANGE: resetTrackedState
//   sendJadeMessage("Jade", msg) + ping  -> chat (slinky_chat_print) and / or a Notifications toast ("Alert mode")
//   Item.itemRegistry name               -> the item id of the same vanilla item (iron_sword = 267, ...)
//   EnchantmentHelper.getEnchantments    -> the stack's "ench" tag list is not empty (same set for non-books)
//   ClientUtils.isFriend / isTeammate    -> the Friends list (UUID) / the Teams tag or Jade's display-name test
#include "slinky/newmod.h"
#include "slinky/chat_prefix.h"

extern "C" EnumSetting item_alerts_alert_mode;
extern "C" BoolSetting item_alerts_ping, item_alerts_show_distance, item_alerts_ignore_friends, item_alerts_ignore_teammates,
    item_alerts_chainmail_armor, item_alerts_iron_armor, item_alerts_diamond_armor, item_alerts_iron_sword, item_alerts_diamond_sword,
    item_alerts_diamond_pickaxe, item_alerts_ender_pearl, item_alerts_bridge_egg, item_alerts_milk_bucket, item_alerts_fireball,
    item_alerts_bow, item_alerts_obsidian, item_alerts_tnt, item_alerts_rotationals, item_alerts_sharpness, item_alerts_protection;
extern "C" NumSetting item_alerts_alert_delay;
extern "C" ModDesc item_alerts_module;

FN(double, time_now, ());
FN(jobject, get_minecraft, (Jvm *jvm));
FN(jobject, get_local_player, (Jvm *jvm, void *minecraft));
FN(jobject, get_world, (Jvm *jvm, void *minecraft));
FN(bool, entity_flags_has, (void *jvm, void *entity, int mask));
extern "C" bool world_event_is_new_world(void *event, void **weak_slot);
extern "C" void *friend_set_friend_table;
extern "C" char friend_set_table_meta[];
extern "C" int compare_friend_key(void *, unsigned long long *right, unsigned long long *b);
FN(void *, binary_search, (void *table, int keysz, void *meta, void *key, void *cmp));

typedef const JNINativeInterface_ Tbl;
typedef long long i64;
static inline bool failed(Tbl *t, JNIEnv *env) {
    if (!t->ExceptionCheck(env)) return false;
    t->ExceptionClear(env);
    return true;
}
static inline i64 now_ms() { return (i64)(time_now() * 1000.0); }

// ------------------------------------------------------------------------------------------------------------
// the alert table (zkVv7), in Jade's order
// ------------------------------------------------------------------------------------------------------------
enum { HELD = 0, ARMOR = 1 };
struct Alert {
    int category;
    bool by_display_name;   // uSwnu: ItemStack.getDisplayName() equals key
    int item_id;            // registerHeldItemAlert / registerArmorAlert: registry name -> vanilla item id
    const char *display_key;
    const char *display;    // shown text
    BoolSetting *setting;
};
#define SECT "\xc2\xa7"
static const Alert ALERTS[] = {
    {ARMOR, false, 304, nullptr, SECT "fChainmail Armor", &item_alerts_chainmail_armor},   // chainmail_leggings
    {ARMOR, false, 308, nullptr, SECT "fIron Armor", &item_alerts_iron_armor},             // iron_leggings
    {ARMOR, false, 312, nullptr, SECT "bDiamond Armor", &item_alerts_diamond_armor},       // diamond_leggings
    {HELD, false, 267, nullptr, SECT "fIron Sword", &item_alerts_iron_sword},              // iron_sword
    {HELD, false, 276, nullptr, SECT "bDiamond Sword", &item_alerts_diamond_sword},        // diamond_sword
    {HELD, false, 278, nullptr, SECT "bDiamond Pickaxe", &item_alerts_diamond_pickaxe},    // diamond_pickaxe
    {HELD, false, 368, nullptr, SECT "3Ender Pearl", &item_alerts_ender_pearl},            // ender_pearl
    {HELD, false, 344, nullptr, SECT "eBridge Egg", &item_alerts_bridge_egg},              // egg
    {HELD, false, 335, nullptr, SECT "fMilk Bucket", &item_alerts_milk_bucket},            // milk_bucket
    {HELD, false, 385, nullptr, SECT "6Fireball", &item_alerts_fireball},                  // fire_charge
    {HELD, false, 49, nullptr, SECT "5Obsidian", &item_alerts_obsidian},                   // obsidian
    {HELD, false, 46, nullptr, SECT "cT" SECT "fN" SECT "cT", &item_alerts_tnt},           // tnt
    {HELD, true, 0, "Bow", SECT "2Bow", &item_alerts_bow},
    {HELD, false, 409, nullptr, SECT "3Block Zapper", &item_alerts_rotationals},           // prismarine_shard
    {HELD, true, 0, "Speed II Potion (45 seconds)", SECT "bSpeed Potion", &item_alerts_rotationals},
    {HELD, true, 0, "Jump V Potion (45 seconds)", SECT "aJump Boost Potion", &item_alerts_rotationals},
    {HELD, true, 0, "Invisibility Potion (30 seconds)", SECT "fInvisibility Potion", &item_alerts_rotationals},
    {HELD, true, 0, SECT "cDream Defender", SECT "fIron Golem", &item_alerts_rotationals},
    {HELD, true, 0, "Machine Gun Bow", SECT "4Machine Gun Bow", &item_alerts_rotationals},
    {HELD, true, 0, "Charlie the Unicorn", SECT "dCharlie the Unicorn", &item_alerts_rotationals},
    {HELD, true, 0, "Ice Bridge", SECT "bIce Bridge", &item_alerts_rotationals},
    {HELD, true, 0, "Sleeping Dust", SECT "cSleeping Dust", &item_alerts_rotationals},
    {HELD, true, 0, "Unstable Teleportation Device", SECT "eUnstable Teleportation Device", &item_alerts_rotationals},
    {HELD, true, 0, "Devastator Bow", SECT "2Devastator Bow", &item_alerts_rotationals},
    {HELD, true, 0, "Miracle of the Stars", SECT "eMiracle of the Stars", &item_alerts_rotationals},
    {HELD, true, 0, "Mystic Mirror", SECT "dMystic Mirror", &item_alerts_rotationals},
};
static const int ALERT_COUNT = (int)(sizeof ALERTS / sizeof ALERTS[0]);
static const int BOW_ALERT = 12;
static const int ITEM_BOW = 261;
// timer keys: one per alert, plus the bow's ":punch" / ":power" / ":normal"
enum { KEY_PUNCH = ALERT_COUNT, KEY_POWER, KEY_NORMAL, KEY_COUNT };
static bool is_sword_id(int id) { return id == 268 || id == 272 || id == 267 || id == 283 || id == 276; }   // *_sword

// ------------------------------------------------------------------------------------------------------------
// tracked state (resetTrackedState)
// ------------------------------------------------------------------------------------------------------------
struct PState {       // BedwarsUtils$6, keyed by UUID
    bool used;
    unsigned long long hi, lo;
    bool has_timer[KEY_COUNT];
    i64 timer[KEY_COUNT];
    int last_armor;   // lastAlertKey ("" = -1)
};
static const int MAX_PLAYERS = 256;
static PState g_ps[MAX_PLAYERS];
static int g_ps_count;
struct ColorCache { unsigned long long hi, lo; char code; };   // teamColorCache
static ColorCache g_colors[MAX_PLAYERS];
static int g_color_count;
static bool g_upgrade_protection[128], g_upgrade_sharpness[128];   // upgradeAlertKeys by team colour char

static void reset_tracked() {
    __builtin_memset(g_ps, 0, sizeof g_ps);
    g_ps_count = 0;
    g_color_count = 0;
    __builtin_memset(g_upgrade_protection, 0, sizeof g_upgrade_protection);
    __builtin_memset(g_upgrade_sharpness, 0, sizeof g_upgrade_sharpness);
}
static PState *ps_get(unsigned long long hi, unsigned long long lo) {
    for (int i = 0; i < g_ps_count; i++)
        if (g_ps[i].hi == hi && g_ps[i].lo == lo) return &g_ps[i];
    if (g_ps_count >= MAX_PLAYERS) g_ps_count = 0;   // never in a real game
    PState &p = g_ps[g_ps_count++];
    __builtin_memset(&p, 0, sizeof p);
    p.used = true;
    p.hi = hi;
    p.lo = lo;
    p.last_armor = -1;
    return &p;
}

// ------------------------------------------------------------------------------------------------------------
// text
// ------------------------------------------------------------------------------------------------------------
struct Buf { char *p; int cap, len; };
static void put(Buf &b, const char *s) {
    while (*s && b.len < b.cap - 1) b.p[b.len++] = *s++;
    b.p[b.len] = 0;
}
static void put_int(Buf &b, long long v) {
    char tmp[24];
    int n = 0;
    bool neg = v < 0;
    unsigned long long u = neg ? (unsigned long long)(-(v + 1)) + 1 : (unsigned long long)v;
    do { tmp[n++] = (char)('0' + u % 10); u /= 10; } while (u);
    if (neg) tmp[n++] = '-';
    while (n && b.len < b.cap - 1) b.p[b.len++] = tmp[--n];
    b.p[b.len] = 0;
}
// UTF-16 of a Java string (at most cap units)
static int read_units(Tbl *t, JNIEnv *env, jstring s, jchar *out, int cap) {
    if (!s) return 0;
    jsize n = t->GetStringLength(env, s);
    if (failed(t, env) || n <= 0) return 0;
    if (n > cap) n = cap;
    t->GetStringRegion(env, s, 0, n, out);
    return failed(t, env) ? 0 : n;
}
static void put_units(Buf &b, const jchar *u, int n) {
    for (int i = 0; i < n; i++) {
        unsigned c = u[i];
        char e[3];
        int k;
        if (c < 0x80) { e[0] = (char)c; k = 1; }
        else if (c < 0x800) { e[0] = (char)(0xc0 | (c >> 6)); e[1] = (char)(0x80 | (c & 63)); k = 2; }
        else { e[0] = (char)(0xe0 | (c >> 12)); e[1] = (char)(0x80 | ((c >> 6) & 63)); e[2] = (char)(0x80 | (c & 63)); k = 3; }
        if (b.len + k >= b.cap) break;
        for (int j = 0; j < k; j++) b.p[b.len++] = e[j];
    }
    b.p[b.len] = 0;
}
// a Java string equals a UTF-8 literal (ASCII + U+00A7)
static bool units_equal(const jchar *u, int n, const char *lit) {
    const unsigned char *p = (const unsigned char *)lit;
    int i = 0;
    while (*p) {
        unsigned c;
        if (p[0] == 0xc2 && p[1]) { c = p[1]; p += 2; }
        else c = *p++;
        if (i >= n || u[i] != c) return false;
        i++;
    }
    return i == n;
}

// ------------------------------------------------------------------------------------------------------------
// Java members
// ------------------------------------------------------------------------------------------------------------
static bool s_looked_up, s_ok, s_board_ok;
static volatile bool s_ready;
static jclass c_s04, c_chat, c_scoreboard, c_objective, c_score, c_collection;
static jmethodID m_s04_stack, m_s04_eid, m_s04_slot, m_display_name, m_color_prefix, m_unformatted, m_same_team,
    m_get_scoreboard, m_objective_in_slot, m_sorted_scores, m_players_team, m_format_name, m_obj_display_name, m_score_name, m_to_array;

static void lookup(Jvm *jvm) {
    if (s_looked_up) return;
    s_looked_up = true;
    JIds *ids = jvm->ids;
    jclass cls;
    jmethodID mid;
#define IA_CLASS(dst, o, m) cls = 0; dst = ext_class(jvm, &cls, {o, m, m})
#define IA_METHOD(dst, owner, o, m, s, g0, g1, st) mid = 0; dst = ext_method(jvm, &mid, owner, {o, m, s}, {g0, g1, g1}, st)
    IA_CLASS(c_s04, "hn", "net/minecraft/network/play/server/S04PacketEntityEquipment");
    IA_METHOD(m_s04_stack, c_s04, "a", "getItemStack", "func_149390_c", "()Lzx;", "()Lnet/minecraft/item/ItemStack;", false);
    IA_METHOD(m_s04_eid, c_s04, "b", "getEntityID", "func_149389_d", "()I", "()I", false);
    IA_METHOD(m_s04_slot, c_s04, "c", "getEquipmentSlot", "func_149388_e", "()I", "()I", false);
    IA_METHOD(m_display_name, ids->ItemStack, "q", "getDisplayName", "func_82833_r", "()Ljava/lang/String;", "()Ljava/lang/String;", false);
    IA_METHOD(m_color_prefix, ids->ScorePlayerTeam, "e", "getColorPrefix", "func_96668_e", "()Ljava/lang/String;", "()Ljava/lang/String;", false);
    IA_CLASS(c_chat, "eu", "net/minecraft/util/IChatComponent");
    IA_METHOD(m_unformatted, c_chat, "c", "getUnformattedText", "func_150260_c", "()Ljava/lang/String;", "()Ljava/lang/String;", false);
    IA_METHOD(m_same_team, ids->EntityLivingBase, "c", "isOnSameTeam", "func_142014_c", "(Lpr;)Z", "(Lnet/minecraft/entity/EntityLivingBase;)Z", false);
    // sidebar (ScoreboardUtils)
    IA_METHOD(m_get_scoreboard, ids->World, "Z", "getScoreboard", "func_96441_U", "()Lauo;", "()Lnet/minecraft/scoreboard/Scoreboard;", false);
    IA_CLASS(c_scoreboard, "auo", "net/minecraft/scoreboard/Scoreboard");
    IA_CLASS(c_objective, "auk", "net/minecraft/scoreboard/ScoreObjective");
    IA_CLASS(c_score, "aum", "net/minecraft/scoreboard/Score");
    IA_METHOD(m_objective_in_slot, c_scoreboard, "a", "getObjectiveInDisplaySlot", "func_96539_a", "(I)Lauk;",
              "(I)Lnet/minecraft/scoreboard/ScoreObjective;", false);
    IA_METHOD(m_sorted_scores, c_scoreboard, "i", "getSortedScores", "func_96534_i", "(Lauk;)Ljava/util/Collection;",
              "(Lnet/minecraft/scoreboard/ScoreObjective;)Ljava/util/Collection;", false);
    IA_METHOD(m_players_team, c_scoreboard, "h", "getPlayersTeam", "func_96509_i", "(Ljava/lang/String;)Laul;",
              "(Ljava/lang/String;)Lnet/minecraft/scoreboard/ScorePlayerTeam;", false);
    IA_METHOD(m_obj_display_name, c_objective, "d", "getDisplayName", "func_96678_d", "()Ljava/lang/String;", "()Ljava/lang/String;", false);
    IA_METHOD(m_score_name, c_score, "e", "getPlayerName", "func_96653_e", "()Ljava/lang/String;", "()Ljava/lang/String;", false);
    IA_METHOD(m_format_name, ids->ScorePlayerTeam, "a", "formatPlayerName", "func_96667_a", "(Lauq;Ljava/lang/String;)Ljava/lang/String;",
              "(Lnet/minecraft/scoreboard/Team;Ljava/lang/String;)Ljava/lang/String;", true);
    IA_CLASS(c_collection, "java/util/Collection", "java/util/Collection");
    IA_METHOD(m_to_array, c_collection, "toArray", "toArray", "toArray", "()[Ljava/lang/Object;", "()[Ljava/lang/Object;", false);
#undef IA_CLASS
#undef IA_METHOD
    failed(slinky_jni(jvm->env), jvm->env);
    s_board_ok = m_get_scoreboard && m_objective_in_slot && m_sorted_scores && m_players_team && m_format_name && m_obj_display_name &&
                 m_score_name && m_to_array && ids->ScorePlayerTeam;
    s_ok = s_board_ok && c_s04 && m_s04_stack && m_s04_eid && m_s04_slot && m_display_name && m_color_prefix && m_unformatted &&
           m_same_team && ids->World_getEntityByID && ids->EntityPlayer_getEquipmentInSlot && ids->ItemStack_getItem &&
           ids->Item_getIdFromItem && ids->ItemStack_getEnchantmentTagList && ids->NBTTagList_tagCount && ids->Entity_uniqueId &&
           ids->UUID_getMostSignificantBits && ids->UUID_getLeastSignificantBits && ids->EntityLivingBase_getTeam &&
           ids->Entity_getFormattedCommandSenderName && ids->IChatComponent_getFormattedText && ids->Entity_getCommandSenderName &&
           ids->Entity_isDead &&
           // used below as well: a 0 id passed to JNI kills the JVM (Lunar may miss names Badlion has)
           ids->Item && ids->ItemStack && ids->EntityPlayer && ids->World_playerEntities && ids->List_size && ids->List_get &&
           ids->Entity_ticksExisted && ids->Entity_posX && ids->Entity_posY && ids->Entity_posZ;
    __atomic_store_n(&s_ready, s_ok, __ATOMIC_RELEASE);
}

// ------------------------------------------------------------------------------------------------------------
// netty -> game thread (S04PacketEntityEquipment)
// ------------------------------------------------------------------------------------------------------------
struct Ev { int eid, slot; jobject stack; };   // stack: global ref or 0
static const int QCAP = 512;
static Ev g_q[QCAP];
static int g_q_head, g_q_count;
static volatile long g_q_lock;
static volatile bool g_active;
static volatile int g_board_type = -1;   // getBedWarsBoardType of the last update
static inline void q_lock() { while (__atomic_exchange_n(&g_q_lock, 1, __ATOMIC_ACQUIRE)) __builtin_ia32_pause(); }
static inline void q_unlock() { __atomic_store_n(&g_q_lock, 0, __ATOMIC_RELEASE); }
static bool q_pop(Ev &e) {
    q_lock();
    bool ok = g_q_count > 0;
    if (ok) {
        e = g_q[g_q_head];
        g_q_head = (g_q_head + 1) % QCAP;
        g_q_count--;
    }
    q_unlock();
    return ok;
}
static void q_clear(Jvm *jvm) {   // game thread
    Ev e;
    while (q_pop(e))
        if (e.stack && jvm && jvm->env) slinky_jni(jvm->env)->DeleteGlobalRef(jvm->env, e.stack);
}

struct PktEv { int type; int padding_04; Jvm *jvm; jobject pkt; long long time; int id; int verdict; };

extern "C" void item_alerts_on_packet_received(void *event) {
    PktEv *pe = (PktEv *)event;
    if (!pe || !pe->jvm || !pe->pkt || !pe->jvm->ids || !pe->jvm->env || pe->time != 0) return;
    if (!__atomic_load_n(&g_active, __ATOMIC_ACQUIRE) || !__atomic_load_n(&s_ready, __ATOMIC_ACQUIRE)) return;
    if (__atomic_load_n(&g_board_type, __ATOMIC_ACQUIRE) != 2) return;   // isInWorld && getBedWarsBoardType() == 2
    Jvm *j = pe->jvm;
    JNIEnv *env = j->env;
    Tbl *t = slinky_jni(env);
    if (!t->IsInstanceOf(env, pe->pkt, c_s04)) {
        failed(t, env);
        return;
    }
    Ev e = {};
    e.eid = t->CallIntMethod(env, pe->pkt, m_s04_eid);
    e.slot = t->CallIntMethod(env, pe->pkt, m_s04_slot);
    jobject stack = t->CallObjectMethod(env, pe->pkt, m_s04_stack);
    if (failed(t, env)) return;
    if (!stack) return;   // handlePlayerEquipment does nothing without a stack
    e.stack = t->NewGlobalRef(env, stack);
    t->DeleteLocalRef(env, stack);
    if (failed(t, env) || !e.stack) return;
    q_lock();
    bool pushed = g_q_count < QCAP;
    if (pushed) {
        g_q[(g_q_head + g_q_count) % QCAP] = e;
        g_q_count++;
    }
    q_unlock();
    if (!pushed) t->DeleteGlobalRef(env, e.stack);
}

// ------------------------------------------------------------------------------------------------------------
// game thread
// ------------------------------------------------------------------------------------------------------------
struct G {
    Jvm *jvm;
    JNIEnv *env;
    Tbl *t;
    JIds *ids;
    jobject mc, world, self;
};

// ScoreboardUtils.IwugSbg: stripControlCodes, then only chars 21..126
static int clean_line(const jchar *u, int n, char *out, int cap) {
    int k = 0;
    for (int i = 0; i < n; i++) {
        jchar c = u[i];
        if (c == 0xa7 && i + 1 < n) {
            jchar d = u[i + 1];
            if (d >= 'A' && d <= 'Z') d = (jchar)(d - 'A' + 'a');
            if ((d >= '0' && d <= '9') || (d >= 'a' && d <= 'f') || (d >= 'k' && d <= 'o') || d == 'r') {
                i++;
                continue;
            }
        }
        if (c > 20 && c < 127 && k < cap - 1) out[k++] = (char)c;
    }
    out[k] = 0;
    return k;
}
static bool starts(const char *s, const char *p) {
    while (*p)
        if (*s++ != *p++) return false;
    return true;
}
// one sidebar line of getBedWarsBoardType: 1 / 2 / 0 = return that, -2 = continue
static int board_line(const char *line) {
    // String.split("  ") with trailing empty strings removed
    const char *parts[16];
    int lens[16];
    int count = 0;
    const char *s = line;
    for (;;) {
        const char *sep = nullptr;
        for (const char *q = s; q[0]; q++)
            if (q[0] == ' ' && q[1] == ' ') { sep = q; break; }
        if (count < 16) {
            parts[count] = s;
            lens[count] = sep ? (int)(sep - s) : (int)__builtin_strlen(s);
            count++;
        }
        if (!sep) break;
        s = sep + 2;
    }
    while (count > 0 && lens[count - 1] == 0) count--;
    if (line[0] == 0) count = 1;   // "".split -> [""]
    if (count <= 1) {
        if ((starts(line, "Waiting...") && line[10] == 0) || starts(line, "Starting in")) return 1;
        if (starts(line, "R Red:") || starts(line, "B Blue:")) return 2;
        return -2;
    }
    return lens[1] > 0 && parts[1][0] == 'L' ? 0 : -2;
}
static int bedwars_board_type(G &g) {   // ScoreboardUtils.getBedWarsBoardType
    if (!s_board_ok) return -1;
    Tbl *t = g.t;
    JNIEnv *env = g.env;
    if (t->PushLocalFrame(env, 64) < 0) {
        failed(t, env);
        return -1;
    }
    int result = -1;
    do {
        jobject sb = t->CallObjectMethod(env, g.world, m_get_scoreboard);
        if (failed(t, env) || !sb) break;
        jobject obj = t->CallObjectMethod(env, sb, m_objective_in_slot, 1);
        if (failed(t, env) || !obj) break;
        jchar u[256];
        char line[256];
        jstring title = (jstring)t->CallObjectMethod(env, obj, m_obj_display_name);
        if (failed(t, env)) break;
        int n = read_units(t, env, title, u, 256);
        clean_line(u, n, line, sizeof line);
        bool bed_wars = false;
        for (const char *q = line; *q && !bed_wars; q++) bed_wars = starts(q, "BED WARS");
        if (!bed_wars) break;
        jobject coll = t->CallObjectMethod(env, sb, m_sorted_scores, obj);
        if (failed(t, env) || !coll) break;
        jobjectArray arr = (jobjectArray)t->CallObjectMethod(env, coll, m_to_array);
        if (failed(t, env) || !arr) break;
        int total = t->GetArrayLength(env, arr);
        // scores not starting with '#', the last 15 of them
        static jobject names[64];
        int kept = 0;
        for (int i = 0; i < total && kept < 64; i++) {
            jobject score = t->GetObjectArrayElement(env, arr, i);
            if (failed(t, env) || !score) continue;
            jstring name = (jstring)t->CallObjectMethod(env, score, m_score_name);
            t->DeleteLocalRef(env, score);
            if (failed(t, env) || !name) continue;
            jchar first = 0;
            if (t->GetStringLength(env, name) > 0) t->GetStringRegion(env, name, 0, 1, &first);
            if (failed(t, env) || first == '#') {
                t->DeleteLocalRef(env, name);
                continue;
            }
            names[kept++] = name;
        }
        int from = kept > 15 ? kept - 15 : 0;
        // reversed: the title first (never a match), then the lines top to bottom
        result = -1;
        for (int i = kept - 1; i >= from; i--) {
            jobject team = t->CallObjectMethod(env, sb, m_players_team, names[i]);
            if (failed(t, env)) continue;
            jstring formatted = (jstring)t->CallStaticObjectMethod(env, g.ids->ScorePlayerTeam, m_format_name, team, names[i]);
            if (team) t->DeleteLocalRef(env, team);
            if (failed(t, env) || !formatted) continue;
            n = read_units(t, env, formatted, u, 256);
            t->DeleteLocalRef(env, formatted);
            clean_line(u, n, line, sizeof line);
            int r = board_line(line);
            if (r != -2) {
                result = r;
                break;
            }
        }
    } while (false);
    failed(t, env);
    t->PopLocalFrame(env, 0);
    return result;
}

static bool read_uuid(G &g, jobject e, unsigned long long &hi, unsigned long long &lo) {
    jobject u = g.t->GetObjectField(g.env, e, g.ids->Entity_uniqueId);
    if (failed(g.t, g.env) || !u) return false;
    hi = (unsigned long long)g.t->CallLongMethod(g.env, u, g.ids->UUID_getMostSignificantBits);
    lo = (unsigned long long)g.t->CallLongMethod(g.env, u, g.ids->UUID_getLeastSignificantBits);
    g.t->DeleteLocalRef(g.env, u);
    return !failed(g.t, g.env);
}
static bool is_friend(unsigned long long hi, unsigned long long lo) {
    alignas(16) unsigned long long k[4] = {hi, lo, 0, 0};
    return friend_set_friend_table && binary_search(friend_set_friend_table, 0x20, friend_set_table_meta, k, (void *)compare_friend_key) != nullptr;
}
static int unformatted_name(G &g, jobject e, jchar *out, int cap) {
    jobject comp = g.t->CallObjectMethod(g.env, e, g.ids->Entity_getFormattedCommandSenderName);
    if (failed(g.t, g.env) || !comp) return -1;
    jstring s = (jstring)g.t->CallObjectMethod(g.env, comp, m_unformatted);
    g.t->DeleteLocalRef(g.env, comp);
    if (failed(g.t, g.env) || !s) return -1;
    int n = read_units(g.t, g.env, s, out, cap);
    g.t->DeleteLocalRef(g.env, s);
    return n;
}
static bool is_teammate(G &g, jobject e) {   // Teams tag, or Jade TeamUtils.isTeammateByDisplayName
    if (entity_flags_has(g.jvm, e, 1)) return true;
    if (g.t->CallBooleanMethod(g.env, g.self, m_same_team, e)) {
        failed(g.t, g.env);
        return true;
    }
    if (failed(g.t, g.env)) return false;
    jchar theirs[64], mine[64];
    int tn = unformatted_name(g, e, theirs, 64);
    if (tn < 2) return false;
    int mn = unformatted_name(g, g.self, mine, 64);
    return mn >= 2 && mine[0] == theirs[0] && mine[1] == theirs[1];
}

static int display_name_units(G &g, jobject e, jchar *out, int cap) {   // getDisplayName().getFormattedText()
    jobject comp = g.t->CallObjectMethod(g.env, e, g.ids->Entity_getFormattedCommandSenderName);
    if (failed(g.t, g.env) || !comp) return 0;
    jstring s = (jstring)g.t->CallObjectMethod(g.env, comp, g.ids->IChatComponent_getFormattedText);
    g.t->DeleteLocalRef(g.env, comp);
    if (failed(g.t, g.env) || !s) return 0;
    int n = read_units(g.t, g.env, s, out, cap);
    g.t->DeleteLocalRef(g.env, s);
    return n;
}
static bool team_code(jchar c) { return c == 'c' || c == '9' || c == 'a' || c == 'e' || c == 'b' || c == 'f' || c == 'd' || c == '8'; }
static char extract_color(const jchar *u, int n) {   // extractColorCode
    for (int i = 0; i + 1 < n; i++)
        if (u[i] == 0xa7) {
            jchar c = u[i + 1];
            if (c >= 'A' && c <= 'Z') c = (jchar)(c - 'A' + 'a');
            if (team_code(c)) return (char)c;
            i++;
        }
    return 0;
}
static char player_team_color(G &g, jobject e) {   // getPlayerTeamColor
    jchar u[256];
    jobject team = g.t->CallObjectMethod(g.env, e, g.ids->EntityLivingBase_getTeam);
    if (!failed(g.t, g.env) && team) {
        if (g.t->IsInstanceOf(g.env, team, g.ids->ScorePlayerTeam)) {
            jstring prefix = (jstring)g.t->CallObjectMethod(g.env, team, m_color_prefix);
            if (!failed(g.t, g.env) && prefix) {
                char c = extract_color(u, read_units(g.t, g.env, prefix, u, 256));
                g.t->DeleteLocalRef(g.env, prefix);
                if (c) {
                    g.t->DeleteLocalRef(g.env, team);
                    return c;
                }
            }
        }
        g.t->DeleteLocalRef(g.env, team);
    }
    return extract_color(u, display_name_units(g, e, u, 256));
}
static char cached_team_color(G &g, jobject e, unsigned long long hi, unsigned long long lo) {   // getOrCacheTeamColor
    char c = player_team_color(g, e);
    int at = -1;
    for (int i = 0; i < g_color_count; i++)
        if (g_colors[i].hi == hi && g_colors[i].lo == lo) at = i;
    if (c) {
        if (at < 0 && g_color_count < MAX_PLAYERS) at = g_color_count++;
        if (at >= 0) g_colors[at] = {hi, lo, c};
        return c;
    }
    return at >= 0 ? g_colors[at].code : 0;
}
static void put_player_name(G &g, Buf &b, jobject e) {   // EXjVmn
    char c = player_team_color(g, e);
    jchar u[256];
    if (!c) {
        put(b, SECT "r");
        put_units(b, u, display_name_units(g, e, u, 256));
        return;
    }
    char code[4] = {(char)0xc2, (char)0xa7, c, 0};
    put(b, SECT "r");
    put(b, code);
    jstring name = (jstring)g.t->CallObjectMethod(g.env, e, g.ids->Entity_getCommandSenderName);
    if (!failed(g.t, g.env) && name) {
        put_units(b, u, read_units(g.t, g.env, name, u, 256));
        g.t->DeleteLocalRef(g.env, name);
    }
}
static void put_team_name(G &g, Buf &b, jobject e) {   // getTeamDisplayName
    switch (player_team_color(g, e)) {
    case 'c': put(b, SECT "cRed Team" SECT "r"); return;
    case '9': put(b, SECT "9Blue Team" SECT "r"); return;
    case 'a': put(b, SECT "aGreen Team" SECT "r"); return;
    case 'e': put(b, SECT "eYellow Team" SECT "r"); return;
    case 'b': put(b, SECT "bAqua Team" SECT "r"); return;
    case 'f': put(b, SECT "fWhite Team" SECT "r"); return;
    case 'd': put(b, SECT "dPink Team" SECT "r"); return;
    case '8': put(b, SECT "8Gray Team" SECT "r"); return;
    default: put_player_name(g, b, e); return;
    }
}
static void put_distance(G &g, Buf &b, jobject e) {   // HZECi: Math.round(getDistanceToEntity)
    if (!item_alerts_show_distance.value) return;
    JIds *ids = g.ids;
    float dx = (float)(g.t->GetDoubleField(g.env, g.self, ids->Entity_posX) - g.t->GetDoubleField(g.env, e, ids->Entity_posX));
    float dy = (float)(g.t->GetDoubleField(g.env, g.self, ids->Entity_posY) - g.t->GetDoubleField(g.env, e, ids->Entity_posY));
    float dz = (float)(g.t->GetDoubleField(g.env, g.self, ids->Entity_posZ) - g.t->GetDoubleField(g.env, e, ids->Entity_posZ));
    float d = __builtin_sqrtf(dx * dx + dy * dy + dz * dz);
    put(b, " " SECT "7(" SECT "f");
    put_int(b, (long long)__builtin_floorf(d + 0.5f));
    put(b, "m" SECT "7)");
}

static void alert(G &g, const char *text) {   // TRwZ + playAlertSound
    int mode = item_alerts_alert_mode.value;
    if (mode != SLINKY_ALERT_NOTIFICATIONS) slinky_chat_print(g.jvm, text);
    if (mode != SLINKY_ALERT_CHAT) slinky_notify(text);
    if (item_alerts_ping.value) slinky_play_ping(g.jvm);
}

static int item_id(G &g, jobject stack) {
    jobject item = g.t->CallObjectMethod(g.env, stack, g.ids->ItemStack_getItem);
    if (failed(g.t, g.env) || !item) return -1;
    int id = g.t->CallStaticIntMethod(g.env, g.ids->Item, g.ids->Item_getIdFromItem, item);
    g.t->DeleteLocalRef(g.env, item);
    return failed(g.t, g.env) ? -1 : id;
}
static int enchant_count(G &g, jobject stack) {   // getEnchantmentTagList() == null ? 0 : tagCount()
    jobject list = g.t->CallObjectMethod(g.env, stack, g.ids->ItemStack_getEnchantmentTagList);
    if (failed(g.t, g.env) || !list) return 0;
    int n = g.t->CallIntMethod(g.env, list, g.ids->NBTTagList_tagCount);
    g.t->DeleteLocalRef(g.env, list);
    return failed(g.t, g.env) ? 0 : n;
}

static bool matches(const Alert &a, int id, const jchar *name, int name_len) {   // matchesItemStack
    return a.by_display_name ? units_equal(name, name_len, a.display_key) : a.item_id == id;
}
static int find_held_alert(int id, const jchar *name, int name_len) {   // Ht19
    int bow = -1;
    for (int i = 0; i < ALERT_COUNT; i++) {
        const Alert &a = ALERTS[i];
        if (a.category != HELD || !a.by_display_name) continue;
        if (a.setting == &item_alerts_bow) bow = i;
        else if (matches(a, id, name, name_len)) return a.setting->value ? i : -1;
    }
    if (bow >= 0 && ALERTS[bow].setting->value && id == ITEM_BOW) return bow;
    for (int i = 0; i < ALERT_COUNT; i++) {
        const Alert &a = ALERTS[i];
        if (a.category == HELD && !a.by_display_name && a.setting->value && matches(a, id, name, name_len)) return i;
    }
    return -1;
}
static int find_armor_alert(int id, const jchar *name, int name_len) {   // findArmorAlert
    for (int i = 0; i < ALERT_COUNT; i++) {
        const Alert &a = ALERTS[i];
        if (a.category == ARMOR && a.setting->value && matches(a, id, name, name_len)) return i;
    }
    return -1;
}

static void handle_equipment(G &g, jobject e, jobject stack, int slot) {   // handlePlayerEquipment
    if (g.t->IsSameObject(g.env, e, g.self)) return;
    if (g.t->GetBooleanField(g.env, e, g.ids->Entity_isDead)) return;
    unsigned long long hi, lo;
    if (!read_uuid(g, e, hi, lo)) return;
    if ((item_alerts_ignore_friends.value && is_friend(hi, lo)) || (item_alerts_ignore_teammates.value && is_teammate(g, e))) return;
    PState &p = *ps_get(hi, lo);
    if (!stack) return;
    int id = item_id(g, stack);
    if (id < 0) return;   // getItem() == null
    char text[768];
    Buf b = {text, (int)sizeof text, 0};
    text[0] = 0;
    // checkEnchantmentUpgrades
    if (enchant_count(g, stack) > 0) {
        char c = cached_team_color(g, e, hi, lo);
        if (c) {
            bool sword = is_sword_id(id);
            unsigned char k = (unsigned char)c & 127;
            if (!(slot == 2 && item_alerts_protection.value && g_upgrade_protection[k]) &&
                !(slot == 0 && sword && item_alerts_sharpness.value && g_upgrade_sharpness[k])) {
                if (slot == 2 && item_alerts_protection.value) {
                    g_upgrade_protection[k] = true;
                    put_team_name(g, b, e);
                    put(b, " " SECT "7purchased " SECT "bReinforced Armor");
                    alert(g, text);
                } else if (slot == 0 && sword && item_alerts_sharpness.value) {
                    g_upgrade_sharpness[k] = true;
                    put_team_name(g, b, e);
                    put(b, " " SECT "7purchased " SECT "bSharpened Swords");
                    alert(g, text);
                }
            }
        }
    }
    if (slot != 0 && slot != 2) return;
    jchar name[256];
    int name_len = 0;
    jstring display = (jstring)g.t->CallObjectMethod(g.env, stack, m_display_name);
    if (!failed(g.t, g.env) && display) {
        name_len = read_units(g.t, g.env, display, name, 256);
        g.t->DeleteLocalRef(g.env, display);
    }
    b.len = 0;
    text[0] = 0;
    if (slot == 0) {   // handleHeldItemChange
        int a = find_held_alert(id, name, name_len);
        if (a < 0) return;
        int key = a;
        const char *shown = ALERTS[a].display;
        if (a == BOW_ALERT && id == ITEM_BOW) {   // NHPiYuh
            int ench = enchant_count(g, stack);
            if (ench >= 2) { key = KEY_PUNCH; shown = SECT "6Punch Bow"; }
            else if (ench == 1) { key = KEY_POWER; shown = SECT "dPower Bow"; }
            else key = KEY_NORMAL;
        }
        i64 now = now_ms();
        if (!p.has_timer[key] || now > p.timer[key]) {
            p.has_timer[key] = true;
            p.timer[key] = now + (i64)((double)item_alerts_alert_delay.value * 1000.0);
            put_player_name(g, b, e);   // announceHeldItem
            put(b, " " SECT "7is holding " SECT "r");
            put(b, shown);
            put_distance(g, b, e);
            alert(g, text);
        }
    } else {   // handleArmorChange
        int a = find_armor_alert(id, name, name_len);
        if (a < 0 || a == p.last_armor) return;
        p.last_armor = a;
        put_player_name(g, b, e);   // hXiaC
        put(b, " " SECT "7purchased " SECT "r");
        put(b, ALERTS[a].display);
        put_distance(g, b, e);
        alert(g, text);
    }
}

static void scan_equipment(G &g) {   // scanPlayerEquipment
    jobject list = g.t->GetObjectField(g.env, g.world, g.ids->World_playerEntities);
    if (failed(g.t, g.env) || !list) return;
    int n = g.t->CallIntMethod(g.env, list, g.ids->List_size);
    for (int i = 0; i < n && !failed(g.t, g.env); i++) {
        if (g.t->PushLocalFrame(g.env, 32) < 0) {
            failed(g.t, g.env);
            break;
        }
        jobject o = g.t->CallObjectMethod(g.env, list, g.ids->List_get, i);
        if (!failed(g.t, g.env) && o && !g.t->IsSameObject(g.env, o, g.self)) {
            jobject held = g.t->CallObjectMethod(g.env, o, g.ids->EntityPlayer_getEquipmentInSlot, 0);
            if (!failed(g.t, g.env)) handle_equipment(g, o, held, 0);
            jobject legs = g.t->CallObjectMethod(g.env, o, g.ids->EntityPlayer_getEquipmentInSlot, 2);   // armorInventory[1]
            if (!failed(g.t, g.env)) handle_equipment(g, o, legs, 2);
        }
        failed(g.t, g.env);
        g.t->PopLocalFrame(g.env, 0);
    }
    g.t->DeleteLocalRef(g.env, list);
}

// ------------------------------------------------------------------------------------------------------------
// handlers
// ------------------------------------------------------------------------------------------------------------
struct CtxEv { long long type; Ctx *ctx; };
struct ToggleEv { char padding_00[8]; Ctx *ctx; void *desc; unsigned char on; };

static bool begin(G &g, Ctx *ctx, int frame) {
    if (!ctx || !ctx->jvm) return false;
    g.jvm = (Jvm *)ctx->jvm;
    if (!g.jvm->ids || !g.jvm->env || g.jvm->ids->variant == 0) return false;
    g.env = g.jvm->env;
    g.t = slinky_jni(g.env);
    g.ids = g.jvm->ids;
    if (g.t->PushLocalFrame(g.env, frame) < 0) {
        failed(g.t, g.env);
        return false;
    }
    lookup(g.jvm);
    if (!s_ok) {
        g.t->PopLocalFrame(g.env, 0);
        return false;
    }
    g.mc = (jobject)ctx->minecraft;
    g.world = (jobject)ctx->world;
    g.self = (jobject)ctx->player;
    return true;
}
static void end(G &g) {
    failed(g.t, g.env);
    g.t->PopLocalFrame(g.env, 0);
}

extern "C" void item_alerts_on_player_update(void *event) {
    CtxEv *ev = (CtxEv *)event;
    if (!ev) return;
    __atomic_store_n(&g_active, true, __ATOMIC_RELEASE);
    G g;
    if (!begin(g, ev->ctx, 64)) return;
    if (!g.world || !g.self) {   // !isInWorld
        __atomic_store_n(&g_board_type, -1, __ATOMIC_RELEASE);
        q_clear(g.jvm);
        end(g);
        return;
    }
    int board = bedwars_board_type(g);
    // S04s that arrived since the last update (Jade: on arrival, board type 2)
    Ev e;
    for (int guard = 0; guard < QCAP && q_pop(e); guard++) {
        if (g.t->PushLocalFrame(g.env, 32) >= 0) {
            jobject ent = g.t->CallObjectMethod(g.env, g.world, g.ids->World_getEntityByID, e.eid);
            if (!failed(g.t, g.env) && ent && g.t->IsInstanceOf(g.env, ent, g.ids->EntityPlayer)) handle_equipment(g, ent, e.stack, e.slot);
            failed(g.t, g.env);
            g.t->PopLocalFrame(g.env, 0);
        } else {
            failed(g.t, g.env);
        }
        g.t->DeleteGlobalRef(g.env, e.stack);
    }
    __atomic_store_n(&g_board_type, board, __ATOMIC_RELEASE);
    if (board == 2) {
        int ticks = g.t->GetIntField(g.env, g.self, g.ids->Entity_ticksExisted);
        if (!failed(g.t, g.env) && ticks % 100 == 0) scan_equipment(g);
    } else if (g_ps_count) {
        reset_tracked();
    }
    end(g);
}

extern "C" void item_alerts_on_toggle(void *event) {
    ToggleEv *e = (ToggleEv *)event;
    if (!e || e->desc != (void *)&item_alerts_module) return;
    __atomic_store_n(&g_active, e->on != 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_board_type, -1, __ATOMIC_RELEASE);
    q_clear(e->ctx ? (Jvm *)e->ctx->jvm : nullptr);
    reset_tracked();   // onEnable / onDisable
}

static void *g_world_weak;
extern "C" void item_alerts_on_world_change(void *event) {
    if (!world_event_is_new_world(event, &g_world_weak)) return;
    reset_tracked();
}

extern "C" void item_alerts_on_frame(void *event) {
    CtxEv *ev = (CtxEv *)event;
    if (ev && ev->ctx && ev->ctx->jvm) slinky_chat_glyph_refresh((Jvm *)ev->ctx->jvm);
}

extern "C" void item_alerts_on_shutdown(void *event) {
    __atomic_store_n(&g_active, false, __ATOMIC_RELEASE);
    CtxEv *ev = (CtxEv *)event;
    Jvm *jvm = ev && ev->ctx ? (Jvm *)ev->ctx->jvm : nullptr;
    q_clear(jvm);
    if (jvm) slinky_chat_glyph_release(jvm);
}
