// Anticheat - port of OpenJade's Anticheat (jade/client/module/other/Anticheat.java, Anticheat$1..$5,
// anticheat/AnticheatBlacklist(+$1), AnticheatMath, AnticheatPlayerState, event/AnticheatFlagEvent).
// Every check, constant and message branch follows Jade; the Java maps keyed by UUID are one record per player.
//
// Jade seam                          -> Slinky
//   PacketReceiveEvent (netty)       -> 2  EV_PACKET_RECEIVED. Jade reads the entity and the local player on the netty
//                                       thread; here the netty handler reads exactly those values (entity position /
//                                       yaw / speed amplifier, local ticksExisted / position, arrival time) and queues
//                                       them; the game thread runs Jade's packet code on the copy at the next
//                                       onUpdate, before the per-player pass. No module state is touched off-thread.
//   onUpdate                         -> 17 EV_PLAYER_UPDATE (runPendingFlagTasks, then every other player)
//   EntityJoinWorldEvent (self)      -> 20 EV_WORLD_CHANGE gated by world_event_is_new_world
//   onDisable                        -> 5  EV_TOGGLE (off)
//   announceFlag / AnticheatFlagEvent-> chat line (slinky_chat_print) and / or a Notifications toast ("Alert mode";
//                                       the toast keeps Jade Notifications' 10 s cooldown per player and check)
//   ClientUtils.isFriend             -> the Friends list (UUID)
//   ClientUtils.isTeammate           -> the Teams module tag, or Jade's display-name test (isOnSameTeam / same
//                                       2-char display-name prefix)
//   AntiBot.shouldHideEntity         -> the Anti Bot tag (set only while Anti Bot is on, as Jade's isEnabled gate)
//   Timer.isEnabled (mIlmsF)         -> Timer module enabled
//   other lag modules                -> Blink / Fake Lag enabled, Lag Range holding, Backtrack active
//   AnticheatBlacklist               -> %USERPROFILE%\.slinky\anticheat_blacklist.json (same JSON layout)
// Dropped: "Add cheaters as enemy" (no enemy list in Slinky) and the tab-list icon (no tab hook). Jade's
// "previously flagged" chat line, gated by "Tab Icon" in Jade, is its own toggle "Previous flags".
#include "slinky/newmod.h"
#include "slinky/win32.h"
#include "slinky/chat_prefix.h"

extern "C" NumSetting anticheat_flag_interval;
extern "C" BoolSetting anticheat_ignore_teammates, anticheat_should_ping, anticheat_previous_flags, anticheat_autoblock,
    anticheat_scaffold, anticheat_bridge_assist, anticheat_lag_range, anticheat_kb_displace;
extern "C" EnumSetting anticheat_alert_mode;
extern "C" ModDesc anticheat_module;

FN(double, time_now, ());
FN(jobject, get_minecraft, (Jvm *jvm));
FN(jobject, get_local_player, (Jvm *jvm, void *minecraft));
FN(jobject, get_world, (Jvm *jvm, void *minecraft));
FN(bool, entity_flags_has, (void *jvm, void *entity, int mask));
extern "C" bool world_event_is_new_world(void *event, void **weak_slot);
// other modules (descriptor +0x14 = enabled)
extern "C" char timer_module_descriptor[], blink_module_descriptor[], fake_lag_module_descriptor[];
extern "C" unsigned char lag_range_hold_active, backtrack_active;
// friends list (engine/modlib/friend_set.cpp)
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
// Java int arithmetic (wraps)
static inline int wsub(int a, int b) { return (int)((unsigned)a - (unsigned)b); }
static inline int wadd(int a, int b) { return (int)((unsigned)a + (unsigned)b); }
static const int INT_MIN_ = (int)0x80000000u;
static inline i64 labs64(i64 v) { return v < 0 ? -v : v; }

// MathHelper.wrapAngleTo180_float
static float wrap180f(float v) {
    v = __builtin_fmodf(v, 360.0f);
    if (v >= 180.0f) v -= 360.0f;
    if (v < -180.0f) v += 360.0f;
    return v;
}

// ------------------------------------------------------------------------------------------------------------
// checks
// ------------------------------------------------------------------------------------------------------------
enum { CK_AUTOBLOCK = 0, CK_SCAFFOLD = 1, CK_BRIDGE = 2, CK_LAG_RANGE = 3, CK_KB_DISPLACE = 4, CK_COUNT = 5 };
static const char *const CHECK_NAMES[CK_COUNT] = {"Autoblock", "Scaffold", "Bridge Assist", "Lag Range", "KB Displace"};

// ------------------------------------------------------------------------------------------------------------
// per-player record (all of Jade's UUID maps; absent map entries = the defaults Jade's getOrDefault uses)
// ------------------------------------------------------------------------------------------------------------
struct LagSample {            // Anticheat$4
    double start_x, start_y, start_z;
    i64 started_at;
    int start_tick;
    int sample_count;
};
struct AimSnap {              // Anticheat$5
    bool has_yaw_sample;
    float last_yaw_offset;
    int snap_start_tick, align_tick;
    bool awaiting_align, align_detected;
};
struct PS {
    bool used;
    unsigned long long hi, lo;
    // AnticheatPlayerState (the fields that feed a check)
    double dx, dy, dz;
    int autoblock_ticks;
    // flags
    bool has_last_flag[CK_COUNT];
    i64 last_flag[CK_COUNT];
    int flag_count[CK_COUNT];
    bool announced;           // pb3
    bool lag_marked;          // tab: flagged by Lag Range this world (ours)
    // Bridge Assist
    int sneak_start;          // OGh (default 0)
    int last_unsneak;         // lastUnsneakTick (0)
    int last_counted_sneak;   // lastCountedSneakTick (MIN)
    bool sneaking;            // sneakingStates (false)
    int last_swing;           // lastSwingTicks (MIN)
    int pair_count;           // VQhIua (0)
    int last_pair_tick;       // lastScaffoldPairTick (0)
    // Scaffold
    double sample_y[4];       // XYIl (posY of the last 4 samples)
    int samples;
    int streak;               // Vs63 (0)
    int last_type;            // WwuL ("" = 0, tower = 1, horizontal = 2)
    int last_type_tick;       // lastScaffoldTypeTick (0)
    // Lag Range / KB Displace
    int last_anim_tick;       // FMuIxt (MIN)
    bool has_pending;         // pendingLagRangeWindows
    int pending_start, pending_end;
    bool has_sample;          // lagRangeSamples
    LagSample sample;
    int velocity_until;       // velocityIgnoreUntilTick (MIN)
    bool has_aim;             // aimSnapStates
    AimSnap aim;
    // Notifications cooldown (Jade Notifications.alertCooldowns)
    i64 notify_at[CK_COUNT];
};
static const int MAX_PLAYERS = 512;
static PS g_ps[MAX_PLAYERS];

static void ps_init(PS &p, unsigned long long hi, unsigned long long lo) {
    __builtin_memset(&p, 0, sizeof p);
    p.used = true;
    p.hi = hi;
    p.lo = lo;
    p.last_counted_sneak = INT_MIN_;
    p.last_swing = INT_MIN_;
    p.last_anim_tick = INT_MIN_;
    p.velocity_until = INT_MIN_;
}
static PS *ps_find(unsigned long long hi, unsigned long long lo) {
    for (int i = 0; i < MAX_PLAYERS; i++)
        if (g_ps[i].used && g_ps[i].hi == hi && g_ps[i].lo == lo) return &g_ps[i];
    return nullptr;
}
static PS *ps_get(unsigned long long hi, unsigned long long lo) {
    PS *p = ps_find(hi, lo);
    if (p) return p;
    for (int i = 0; i < MAX_PLAYERS; i++)
        if (!g_ps[i].used) {
            ps_init(g_ps[i], hi, lo);
            return &g_ps[i];
        }
    // full (never in a real lobby): start over
    __builtin_memset(g_ps, 0, sizeof g_ps);
    ps_init(g_ps[0], hi, lo);
    return &g_ps[0];
}

// recentLagRangeFlags (Anticheat$1)
struct LagFlag { unsigned long long hi, lo; int tick; bool flagged; };
static const int MAX_LAG_FLAGS = 256;
static LagFlag g_lag_flags[MAX_LAG_FLAGS];
static int g_lag_flag_count;

static i64 g_last_ping_at;
static i64 g_suppress_until;

// pending flag tasks (KaTp)
struct Task {
    char text[768];       // chat line (after the prefix)
    char notice[160];     // toast text
    bool ping;
    bool notify;
};
static const int MAX_TASKS = 32;
static Task g_tasks[MAX_TASKS];
static int g_task_count;

static void reset_all() {   // Jade: playerStates / lastFlagTimes / flagCounts / pb3 / KaTp + resetTracking()
    __builtin_memset(g_ps, 0, sizeof g_ps);
    g_lag_flag_count = 0;
    g_task_count = 0;
    g_suppress_until = 0;
}

// ------------------------------------------------------------------------------------------------------------
// text helpers
// ------------------------------------------------------------------------------------------------------------
struct Buf {
    char *p;
    int cap, len;
};
static void put(Buf &b, const char *s) {
    while (*s && b.len < b.cap - 1) b.p[b.len++] = *s++;
    b.p[b.len] = 0;
}
static void put_int(Buf &b, i64 v) {
    char tmp[24];
    int n = 0;
    bool neg = v < 0;
    unsigned long long u = neg ? (unsigned long long)(-(v + 1)) + 1 : (unsigned long long)v;
    do { tmp[n++] = (char)('0' + u % 10); u /= 10; } while (u);
    if (neg) tmp[n++] = '-';
    while (n && b.len < b.cap - 1) b.p[b.len++] = tmp[--n];
    b.p[b.len] = 0;
}
// a Java string appended as UTF-8
static void put_jstring(Buf &b, Tbl *t, JNIEnv *env, jstring s) {
    if (!s) return;
    jsize n = t->GetStringLength(env, s);
    if (failed(t, env) || n <= 0) return;
    if (n > 256) n = 256;
    jchar u[256];
    t->GetStringRegion(env, s, 0, n, u);
    if (failed(t, env)) return;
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
static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c; }

// ------------------------------------------------------------------------------------------------------------
// AnticheatBlacklist (local JSON file; only Autoblock >= 3, Scaffold >= 5, Bridge Assist >= 5 are kept)
// ------------------------------------------------------------------------------------------------------------
struct BlEntry {
    unsigned long long hi, lo;
    char name[40];
    unsigned char flags[3];   // check ids in insertion order (LinkedHashSet)
    unsigned char flag_count;
};
static const int MAX_BL = 4096;
static BlEntry g_bl[MAX_BL];
static int g_bl_count;
static bool g_bl_loaded;

static int bl_threshold(int check) {   // ugc5
    if (check == CK_AUTOBLOCK) return 3;
    if (check == CK_SCAFFOLD) return 5;
    return check == CK_BRIDGE ? 5 : 0x7fffffff;
}
static int canonical_check(const char *s, int n) {   // canonicalizeCheckName (trim + case-insensitive)
    while (n > 0 && (*s == ' ' || *s == '\t')) { s++; n--; }
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t')) n--;
    static const char *const names[3] = {"autoblock", "scaffold", "bridge assist"};
    for (int c = 0; c < 3; c++) {
        const char *m = names[c];
        int k = 0;
        while (k < n && m[k] && lower(s[k]) == m[k]) k++;
        if (k == n && !m[k]) return c;
    }
    return -1;
}
static bool blacklist_path(wchar_t *out, int cap, bool make_dir) {
    const wchar_t *home = _wgetenv(L"USERPROFILE");
    if (!home || !home[0]) return false;
    int n = 0;
    for (; home[n] && n < cap - 1; n++) out[n] = home[n];
    const wchar_t *dir = L"\\.slinky";
    for (int i = 0; dir[i] && n < cap - 1; i++) out[n++] = dir[i];
    out[n] = 0;
    if (make_dir) CreateDirectoryW(out, nullptr);
    const wchar_t *file = L"\\anticheat_blacklist.json";
    for (int i = 0; file[i]; i++) {
        if (n >= cap - 1) return false;
        out[n++] = file[i];
    }
    out[n] = 0;
    return true;
}
static int hexv(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    c = lower(c);
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}
static bool parse_uuid(const char *s, int n, unsigned long long &hi, unsigned long long &lo) {   // UUID.fromString (canonical)
    unsigned long long v[2] = {0, 0};
    int digits = 0;
    for (int i = 0; i < n; i++) {
        if (s[i] == '-') continue;
        int h = hexv(s[i]);
        if (h < 0 || digits >= 32) return false;
        v[digits / 16] = (v[digits / 16] << 4) | (unsigned)h;
        digits++;
    }
    if (digits != 32) return false;
    hi = v[0];
    lo = v[1];
    return true;
}
static void put_uuid(Buf &b, unsigned long long hi, unsigned long long lo) {
    static const char *hex = "0123456789abcdef";
    char s[37];
    int k = 0;
    for (int i = 0; i < 32; i++) {
        unsigned long long w = i < 16 ? hi : lo;
        int shift = (15 - (i % 16)) * 4;
        if (i == 8 || i == 12 || i == 16 || i == 20) s[k++] = '-';
        s[k++] = hex[(w >> shift) & 15];
    }
    s[k] = 0;
    put(b, s);
}
// the value of "key": "..." inside [s, e); returns its length (escapes \" and \\ resolved), -1 if absent
static int json_string(const char *s, const char *e, const char *key, char *out, int cap) {
    int kl = 0;
    while (key[kl]) kl++;
    for (const char *p = s; p + kl + 2 < e; p++) {
        if (p[0] != '"') continue;
        bool same = true;
        for (int i = 0; i < kl; i++)
            if (p[1 + i] != key[i]) { same = false; break; }
        if (!same || p[1 + kl] != '"') continue;
        const char *q = p + 2 + kl;
        while (q < e && (*q == ' ' || *q == ':' || *q == '\t' || *q == '\r' || *q == '\n')) q++;
        if (q >= e || *q != '"') return -1;
        q++;
        int n = 0;
        while (q < e && *q != '"') {
            char c = *q++;
            if (c == '\\' && q < e) c = *q++;
            if (n < cap - 1) out[n++] = c;
        }
        out[n] = 0;
        return n;
    }
    return -1;
}
static void bl_load() {
    if (g_bl_loaded) return;
    g_bl_loaded = true;
    wchar_t path[600];
    if (!blacklist_path(path, 600, false)) return;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE) return;
    static char data[1 << 20];
    DWORD size = GetFileSize(h, nullptr);
    DWORD got = 0;
    bool ok = size != INVALID_FILE_SIZE && size < sizeof data - 1 && ReadFile(h, data, size, &got, nullptr) && got == size;
    CloseHandle(h);
    if (!ok) return;
    data[got] = 0;
    // {"players": [ {"uuid": "...", "name": "...", "flags": ["Autoblock", ...]}, ... ]}
    const char *p = data, *end = data + got;
    const char *arr = nullptr;
    for (const char *q = p; q + 9 < end; q++)
        if (q[0] == '"' && q[1] == 'p' && q[2] == 'l' && q[3] == 'a' && q[4] == 'y' && q[5] == 'e' && q[6] == 'r' && q[7] == 's' && q[8] == '"') {
            arr = q + 9;
            break;
        }
    if (!arr) return;
    while (arr < end && *arr != '[') arr++;
    if (arr >= end) return;
    const char *q = arr + 1;
    while (q < end && g_bl_count < MAX_BL) {
        while (q < end && *q != '{' && *q != ']') q++;
        if (q >= end || *q == ']') break;
        const char *os = q + 1, *oe = os;
        bool in_str = false;
        while (oe < end && (in_str || *oe != '}')) {
            if (*oe == '\\' && in_str) oe++;
            else if (*oe == '"') in_str = !in_str;
            oe++;
        }
        if (oe >= end) { g_bl_count = 0; return; }   // Jade: a broken file reads as empty
        char uuid[64], name[64];
        BlEntry e = {};
        if (json_string(os, oe, "uuid", uuid, sizeof uuid) < 0 || !parse_uuid(uuid, (int)__builtin_strlen(uuid), e.hi, e.lo)) {
            g_bl_count = 0;
            return;
        }
        if (json_string(os, oe, "name", name, sizeof name) >= 0) {   // sanitizeName = trim
            int s = 0, n = (int)__builtin_strlen(name);
            while (s < n && name[s] == ' ') s++;
            while (n > s && name[n - 1] == ' ') n--;
            int k = 0;
            for (int i = s; i < n && k < (int)sizeof e.name - 1; i++) e.name[k++] = name[i];
            e.name[k] = 0;
        }
        // "flags": [ "...", ... ]
        for (const char *f = os; f + 7 < oe; f++) {
            if (!(f[0] == '"' && f[1] == 'f' && f[2] == 'l' && f[3] == 'a' && f[4] == 'g' && f[5] == 's' && f[6] == '"')) continue;
            const char *a = f + 7;
            while (a < oe && *a != '[') a++;
            while (a < oe && *a != ']') {
                if (*a == '"') {
                    const char *v = ++a;
                    while (a < oe && *a != '"') a++;
                    int c = canonical_check(v, (int)(a - v));
                    bool dup = false;
                    for (int i = 0; i < e.flag_count; i++) dup |= e.flags[i] == c;
                    if (c >= 0 && !dup && e.flag_count < 3) e.flags[e.flag_count++] = (unsigned char)c;
                }
                a++;
            }
            break;
        }
        if (e.flag_count) {
            int at = -1;
            for (int i = 0; i < g_bl_count; i++)
                if (g_bl[i].hi == e.hi && g_bl[i].lo == e.lo) at = i;
            if (at >= 0) g_bl[at] = e;   // LinkedHashMap.put: later entry replaces
            else g_bl[g_bl_count++] = e;
        }
        q = oe + 1;
    }
}
static void bl_save() {
    wchar_t path[600];
    if (!blacklist_path(path, 600, true)) return;
    static char text[1 << 20];
    Buf b = {text, (int)sizeof text, 0};
    put(b, "{\n  \"players\": [");
    for (int i = 0; i < g_bl_count; i++) {
        const BlEntry &e = g_bl[i];
        put(b, i ? ",\n    {\n" : "\n    {\n");
        put(b, "      \"uuid\": \"");
        put_uuid(b, e.hi, e.lo);
        put(b, "\",\n      \"name\": \"");
        for (const char *s = e.name; *s; s++) {
            if (*s == '"' || *s == '\\') put(b, "\\");
            char one[2] = {*s, 0};
            put(b, one);
        }
        put(b, "\",\n      \"flags\": [");
        for (int f = 0; f < e.flag_count; f++) {
            put(b, f ? ",\n        \"" : "\n        \"");
            put(b, CHECK_NAMES[e.flags[f]]);
            put(b, "\"");
        }
        put(b, "\n      ]\n    }");
    }
    put(b, g_bl_count ? "\n  ]\n}" : "]\n}");
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE) return;
    DWORD done = 0;
    WriteFile(h, text, (DWORD)b.len, &done, nullptr);
    CloseHandle(h);
}
static void copy_name(char *dst, int cap, const char *src) {
    int s = 0, n = (int)__builtin_strlen(src);
    while (s < n && src[s] == ' ') s++;
    while (n > s && src[n - 1] == ' ') n--;
    int k = 0;
    for (int i = s; i < n && k < cap - 1; i++) dst[k++] = src[i];
    dst[k] = 0;
}
// recordFlag: true when the check was newly added to the player's entry
static bool bl_record(unsigned long long hi, unsigned long long lo, const char *name, int check, int count) {
    if (bl_threshold(check) == 0x7fffffff || count < bl_threshold(check)) return false;
    bl_load();
    BlEntry *e = nullptr;
    for (int i = 0; i < g_bl_count; i++)
        if (g_bl[i].hi == hi && g_bl[i].lo == lo) e = &g_bl[i];
    char clean[40];
    copy_name(clean, sizeof clean, name);
    if (!e) {
        if (g_bl_count >= MAX_BL) return false;
        e = &g_bl[g_bl_count++];
        __builtin_memset(e, 0, sizeof *e);
        e->hi = hi;
        e->lo = lo;
        copy_name(e->name, sizeof e->name, clean);
    } else if (clean[0]) {
        copy_name(e->name, sizeof e->name, clean);
    }
    for (int i = 0; i < e->flag_count; i++)
        if (e->flags[i] == check) return false;
    if (e->flag_count >= 3) return false;
    e->flags[e->flag_count++] = (unsigned char)check;
    bl_save();
    return true;
}
static const BlEntry *bl_find(unsigned long long hi, unsigned long long lo, const char *name) {
    bl_load();
    for (int i = 0; i < g_bl_count; i++)
        if (g_bl[i].hi == hi && g_bl[i].lo == lo) return &g_bl[i];
    char clean[40];
    copy_name(clean, sizeof clean, name);
    if (!clean[0]) return nullptr;
    for (int i = 0; i < g_bl_count; i++) {
        const char *a = g_bl[i].name, *b = clean;
        while (*a && *b && lower(*a) == lower(*b)) { a++; b++; }
        if (!*a && !*b) return &g_bl[i];
    }
    return nullptr;
}

// ------------------------------------------------------------------------------------------------------------
// Java members
// ------------------------------------------------------------------------------------------------------------
static bool s_looked_up, s_ok;
static volatile bool s_ready;   // read by the netty thread
static jclass c_item_block, c_item_sword, c_s0b, c_s19_head;
static jfieldID f_last_x, f_last_y, f_last_z, f_swing_in_progress, f_swing_progress, f_prev_swing_progress, f_head_eid, f_move_speed;
static jmethodID m_is_blocking, m_is_riding, m_s14_rotating, m_s0b_eid, m_s0b_type, m_head_yaw, m_status_opcode, m_amplifier,
    m_unformatted, m_same_team, m_single_player;
static jobject g_move_speed;   // global ref: Potion.moveSpeed

static void lookup(Jvm *jvm) {
    if (s_looked_up) return;
    s_looked_up = true;
    JIds *ids = jvm->ids;
    Tbl *t = slinky_jni(jvm->env);
    jclass cls;
    jfieldID fid;
    jmethodID mid;
#define AC_CLASS(dst, o, m) cls = 0; dst = ext_class(jvm, &cls, {o, m, m})
#define AC_FIELD(dst, owner, o, m, s, g0, g1, st) fid = 0; dst = ext_field(jvm, &fid, owner, {o, m, s}, {g0, g1, g1}, st)
#define AC_METHOD(dst, owner, o, m, s, g0, g1) mid = 0; dst = ext_method(jvm, &mid, owner, {o, m, s}, {g0, g1, g1}, false)
    AC_CLASS(c_item_block, "yo", "net/minecraft/item/ItemBlock");
    AC_CLASS(c_item_sword, "aay", "net/minecraft/item/ItemSword");
    AC_CLASS(c_s0b, "fq", "net/minecraft/network/play/server/S0BPacketAnimation");
    AC_CLASS(c_s19_head, "hf", "net/minecraft/network/play/server/S19PacketEntityHeadLook");
    AC_FIELD(f_last_x, ids->Entity, "P", "lastTickPosX", "field_70142_S", "D", "D", false);
    AC_FIELD(f_last_y, ids->Entity, "Q", "lastTickPosY", "field_70137_T", "D", "D", false);
    AC_FIELD(f_last_z, ids->Entity, "R", "lastTickPosZ", "field_70136_U", "D", "D", false);
    AC_FIELD(f_swing_in_progress, ids->EntityLivingBase, "ar", "isSwingInProgress", "field_82175_bq", "Z", "Z", false);
    AC_FIELD(f_swing_progress, ids->EntityLivingBase, "az", "swingProgress", "field_70733_aJ", "F", "F", false);
    AC_FIELD(f_prev_swing_progress, ids->EntityLivingBase, "ay", "prevSwingProgress", "field_70732_aI", "F", "F", false);
    AC_FIELD(f_head_eid, c_s19_head, "a", "entityId", "field_149384_a", "I", "I", false);
    cls = 0;
    jclass c_potion = ext_class(jvm, &cls, {"pe", "net/minecraft/potion/Potion", "net/minecraft/potion/Potion"});
    AC_FIELD(f_move_speed, c_potion, "c", "moveSpeed", "field_76424_c", "Lpe;", "Lnet/minecraft/potion/Potion;", true);
    cls = 0;
    jclass c_effect = ext_class(jvm, &cls, {"pf", "net/minecraft/potion/PotionEffect", "net/minecraft/potion/PotionEffect"});
    cls = 0;
    jclass c_chat = ext_class(jvm, &cls, {"eu", "net/minecraft/util/IChatComponent", "net/minecraft/util/IChatComponent"});
    AC_METHOD(m_is_blocking, ids->EntityPlayer, "bW", "isBlocking", "func_70632_aY", "()Z", "()Z");
    AC_METHOD(m_is_riding, ids->Entity, "au", "isRiding", "func_70115_ae", "()Z", "()Z");
    AC_METHOD(m_s14_rotating, ids->S14PacketEntity, "f", "func_149060_h", "func_149060_h", "()Z", "()Z");
    AC_METHOD(m_s0b_eid, c_s0b, "a", "getEntityID", "func_148978_c", "()I", "()I");
    AC_METHOD(m_s0b_type, c_s0b, "b", "getAnimationType", "func_148977_d", "()I", "()I");
    AC_METHOD(m_head_yaw, c_s19_head, "a", "getYaw", "func_149380_c", "()B", "()B");
    AC_METHOD(m_status_opcode, ids->S19PacketEntityStatus, "a", "getOpCode", "func_149160_c", "()B", "()B");
    AC_METHOD(m_amplifier, c_effect, "c", "getAmplifier", "func_76458_c", "()I", "()I");
    AC_METHOD(m_unformatted, c_chat, "c", "getUnformattedText", "func_150260_c", "()Ljava/lang/String;", "()Ljava/lang/String;");
    AC_METHOD(m_same_team, ids->EntityLivingBase, "c", "isOnSameTeam", "func_142014_c", "(Lpr;)Z", "(Lnet/minecraft/entity/EntityLivingBase;)Z");
    AC_METHOD(m_single_player, ids->Minecraft, "F", "isSingleplayer", "func_71356_B", "()Z", "()Z");
#undef AC_CLASS
#undef AC_FIELD
#undef AC_METHOD
    failed(t, jvm->env);
    if (c_potion && f_move_speed) {
        jobject local = t->GetStaticObjectField(jvm->env, c_potion, f_move_speed);
        if (!failed(t, jvm->env) && local) {
            g_move_speed = t->NewGlobalRef(jvm->env, local);
            t->DeleteLocalRef(jvm->env, local);
        }
    }
    s_ok = c_item_block && c_item_sword && c_s0b && c_s19_head && f_last_x && f_last_y && f_last_z && f_swing_in_progress &&
           f_swing_progress && f_prev_swing_progress && f_head_eid && g_move_speed && m_is_blocking && m_is_riding &&
           m_s14_rotating && m_s0b_eid && m_s0b_type && m_head_yaw && m_status_opcode && m_amplifier && m_unformatted &&
           m_same_team && m_single_player && ids->World_getEntityByID && ids->EntityPlayer_getEquipmentInSlot &&
           ids->EntityLivingBase_getActivePotionEffect && ids->Entity_uniqueId && ids->UUID_getMostSignificantBits &&
           ids->UUID_getLeastSignificantBits && ids->S14PacketEntity && ids->S18PacketEntityTeleport && ids->S12PacketEntityVelocity &&
           ids->S19PacketEntityStatus && ids->Entity_getFormattedCommandSenderName && ids->IChatComponent_getFormattedText &&
           ids->Entity_getCommandSenderName && ids->Minecraft_getNetHandler && ids->NetHandlerPlayClient_playerInfoMap && ids->Map_get &&
           // every other id used below (packet side and per-player update): a 0 id passed to JNI kills the JVM
           ids->EntityPlayer && ids->ItemStack_getItem && ids->World_playerEntities && ids->List_size && ids->List_get &&
           ids->Entity_posX && ids->Entity_posY && ids->Entity_posZ && ids->Entity_rotationYaw && ids->Entity_rotationPitch &&
           ids->Entity_ticksExisted && ids->Entity_isSneaking && ids->Entity_onGround && ids->EntityLivingBase_hurtTime &&
           ids->S14PacketEntity_entityId && ids->S14PacketEntity_posX && ids->S14PacketEntity_posY && ids->S14PacketEntity_posZ &&
           ids->S14PacketEntity_yaw && ids->S18PacketEntityTeleport_entityId && ids->S18PacketEntityTeleport_posX &&
           ids->S18PacketEntityTeleport_posY && ids->S18PacketEntityTeleport_posZ && ids->S18PacketEntityTeleport_yaw &&
           ids->S19PacketEntityStatus_entityId && ids->S12PacketEntityVelocity_entityID;
    __atomic_store_n(&s_ready, s_ok, __ATOMIC_RELEASE);
}

// ------------------------------------------------------------------------------------------------------------
// netty -> game thread queue
// ------------------------------------------------------------------------------------------------------------
enum { K_S14 = 1, K_S18, K_S12, K_HEAD, K_ANIM, K_STATUS };
struct Ev {
    int kind;
    int eid;
    unsigned long long hi, lo;          // entity UUID
    double ex, ey, ez;                  // entity position on arrival
    float eyaw;                         // entity rotationYaw on arrival
    double nx, ny, nz;                  // packet position (S14: posX + delta / 32, S18: absolute / 32)
    float packet_yaw;                   // packetYawToDegrees
    bool rotating;                      // S14 func_149060_h
    int amp;                            // speed amplifier on arrival
    int self_ticks;                     // mc.thePlayer.ticksExisted on arrival
    double px, py, pz;                  // local player position on arrival
    i64 ms;                             // System.currentTimeMillis on arrival
};
static const int QCAP = 1024;
static Ev g_q[QCAP];
static int g_q_head, g_q_count;
static volatile long g_q_lock;
static volatile bool g_active;
static inline void q_lock() { while (__atomic_exchange_n(&g_q_lock, 1, __ATOMIC_ACQUIRE)) __builtin_ia32_pause(); }
static inline void q_unlock() { __atomic_store_n(&g_q_lock, 0, __ATOMIC_RELEASE); }
static void q_push(const Ev &e) {
    q_lock();
    if (g_q_count < QCAP) {
        g_q[(g_q_head + g_q_count) % QCAP] = e;
        g_q_count++;
    }
    q_unlock();
}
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
static void q_clear() {
    q_lock();
    g_q_head = 0;
    g_q_count = 0;
    q_unlock();
}

static void read_pos(Tbl *t, JNIEnv *env, JIds *ids, jobject e, double &x, double &y, double &z) {
    x = t->GetDoubleField(env, e, ids->Entity_posX);
    y = t->GetDoubleField(env, e, ids->Entity_posY);
    z = t->GetDoubleField(env, e, ids->Entity_posZ);
}
static bool read_uuid(Tbl *t, JNIEnv *env, JIds *ids, jobject e, unsigned long long &hi, unsigned long long &lo) {
    jobject u = t->GetObjectField(env, e, ids->Entity_uniqueId);
    if (failed(t, env) || !u) return false;
    hi = (unsigned long long)t->CallLongMethod(env, u, ids->UUID_getMostSignificantBits);
    lo = (unsigned long long)t->CallLongMethod(env, u, ids->UUID_getLeastSignificantBits);
    t->DeleteLocalRef(env, u);
    return !failed(t, env);
}
static int speed_amplifier(Tbl *t, JNIEnv *env, JIds *ids, jobject e) {   // getSpeedAmplifier
    jobject effect = t->CallObjectMethod(env, e, ids->EntityLivingBase_getActivePotionEffect, g_move_speed);
    if (failed(t, env) || !effect) return 0;
    int amp = t->CallIntMethod(env, effect, m_amplifier);
    t->DeleteLocalRef(env, effect);
    return failed(t, env) ? 0 : amp + 1;
}

struct PktEv { int type; int padding_04; Jvm *jvm; jobject pkt; long long time; int id; int verdict; };

extern "C" void anticheat_on_packet_received(void *event) {
    PktEv *pe = (PktEv *)event;
    if (!pe || !pe->jvm || !pe->pkt || !pe->jvm->ids || !pe->jvm->env) return;
    if (pe->time != 0 || pe->verdict == 2) return;   // only a packet's arrival; Jade: !isCanceled()
    if (!__atomic_load_n(&g_active, __ATOMIC_ACQUIRE) || !__atomic_load_n(&s_ready, __ATOMIC_ACQUIRE)) return;
    Jvm *j = pe->jvm;
    JIds *ids = j->ids;
    JNIEnv *env = j->env;
    Tbl *t = slinky_jni(env);
    jobject p = pe->pkt;
    int kind = 0;
    if (t->IsInstanceOf(env, p, ids->S14PacketEntity)) kind = K_S14;
    else if (t->IsInstanceOf(env, p, ids->S18PacketEntityTeleport)) kind = K_S18;
    else if (t->IsInstanceOf(env, p, c_s19_head)) kind = K_HEAD;
    else if (t->IsInstanceOf(env, p, c_s0b)) kind = K_ANIM;
    else if (t->IsInstanceOf(env, p, ids->S19PacketEntityStatus)) kind = K_STATUS;
    else if (t->IsInstanceOf(env, p, ids->S12PacketEntityVelocity)) kind = K_S12;
    if (failed(t, env) || !kind) return;
    if (t->PushLocalFrame(env, 16) < 0) {
        failed(t, env);
        return;
    }
    do {
        jobject mc = get_minecraft(j);
        if (failed(t, env) || !mc) break;
        jobject world = get_world(j, mc);
        jobject self = get_local_player(j, mc);
        if (failed(t, env) || !world || !self) break;   // ClientUtils.isInWorld / mc.theWorld && mc.thePlayer
        Ev e = {};
        e.kind = kind;
        e.ms = (i64)(time_now() * 1000.0);
        switch (kind) {
        case K_S14: e.eid = t->GetIntField(env, p, ids->S14PacketEntity_entityId); break;
        case K_S18: e.eid = t->GetIntField(env, p, ids->S18PacketEntityTeleport_entityId); break;
        case K_HEAD: e.eid = t->GetIntField(env, p, f_head_eid); break;
        case K_ANIM:
            if (t->CallIntMethod(env, p, m_s0b_type) != 0) kind = 0;   // swing only
            e.eid = t->CallIntMethod(env, p, m_s0b_eid);
            break;
        case K_STATUS:
            if (t->CallByteMethod(env, p, m_status_opcode) != 2) kind = 0;
            e.eid = t->GetIntField(env, p, ids->S19PacketEntityStatus_entityId);
            break;
        case K_S12: e.eid = t->GetIntField(env, p, ids->S12PacketEntityVelocity_entityID); break;
        }
        if (failed(t, env) || !kind) break;
        jobject ent = t->CallObjectMethod(env, world, ids->World_getEntityByID, e.eid);
        if (failed(t, env) || !ent) break;
        e.self_ticks = t->GetIntField(env, self, ids->Entity_ticksExisted);
        read_pos(t, env, ids, self, e.px, e.py, e.pz);
        if (kind == K_STATUS) {
            if (!t->IsSameObject(env, ent, self)) break;   // our own hurt animation
            if (failed(t, env)) break;
            q_push(e);
            break;
        }
        // instanceof EntityPlayer, not us, not hidden by Anti Bot
        if (!t->IsInstanceOf(env, ent, ids->EntityPlayer) || t->IsSameObject(env, ent, self) || entity_flags_has(j, ent, 2)) break;
        if (!read_uuid(t, env, ids, ent, e.hi, e.lo)) break;
        read_pos(t, env, ids, ent, e.ex, e.ey, e.ez);
        e.eyaw = t->GetFloatField(env, ent, ids->Entity_rotationYaw);
        if (kind == K_S14) {
            e.nx = e.ex + (double)t->GetByteField(env, p, ids->S14PacketEntity_posX) / 32.0;
            e.ny = e.ey + (double)t->GetByteField(env, p, ids->S14PacketEntity_posY) / 32.0;
            e.nz = e.ez + (double)t->GetByteField(env, p, ids->S14PacketEntity_posZ) / 32.0;
            e.packet_yaw = (float)t->GetByteField(env, p, ids->S14PacketEntity_yaw) * 360.0f / 256.0f;
            e.rotating = t->CallBooleanMethod(env, p, m_s14_rotating) != 0;
            e.amp = speed_amplifier(t, env, ids, ent);
        } else if (kind == K_S18) {
            e.nx = (double)t->GetIntField(env, p, ids->S18PacketEntityTeleport_posX) / 32.0;
            e.ny = (double)t->GetIntField(env, p, ids->S18PacketEntityTeleport_posY) / 32.0;
            e.nz = (double)t->GetIntField(env, p, ids->S18PacketEntityTeleport_posZ) / 32.0;
            e.packet_yaw = (float)t->GetByteField(env, p, ids->S18PacketEntityTeleport_yaw) * 360.0f / 256.0f;
            e.amp = speed_amplifier(t, env, ids, ent);
        } else if (kind == K_HEAD) {
            e.packet_yaw = (float)t->CallByteMethod(env, p, m_head_yaw) * 360.0f / 256.0f;
        }
        if (failed(t, env)) break;
        q_push(e);
    } while (false);
    failed(t, env);
    t->PopLocalFrame(env, 0);
}

// ------------------------------------------------------------------------------------------------------------
// game thread context
// ------------------------------------------------------------------------------------------------------------
struct G {
    Jvm *jvm;
    JNIEnv *env;
    Tbl *t;
    JIds *ids;
    jobject mc, world, self;
};

static bool module_on(const char *descriptor) { return descriptor && ((const unsigned char *)descriptor)[0x14] != 0; }
static bool timer_on() { return module_on(timer_module_descriptor); }   // mIlmsF

static bool other_lag_module_active() {   // isOtherLagModuleActive
    i64 now = now_ms();
    if (now >= g_suppress_until && !timer_on()) {
        bool lag = module_on(blink_module_descriptor) || module_on(fake_lag_module_descriptor) || lag_range_hold_active == 1 ||
                   backtrack_active == 1;
        if (lag) g_suppress_until = now + 400;
        return lag;
    }
    return true;
}

static void prune_lag_flags(int tick) {   // Wdzu1
    for (int i = g_lag_flag_count - 1; i >= 0; i--)
        if (wsub(tick, g_lag_flags[i].tick) > 4) {
            for (int k = i; k + 1 < g_lag_flag_count; k++) g_lag_flags[k] = g_lag_flags[k + 1];
            g_lag_flag_count--;
        }
}
static int distinct_flagged(int from, int to, bool ranged) {
    unsigned long long seen[MAX_LAG_FLAGS][2];
    int n = 0;
    for (int i = 0; i < g_lag_flag_count; i++) {
        const LagFlag &f = g_lag_flags[i];
        if (!f.flagged) continue;
        if (ranged && !(f.tick >= wsub(from, 4) && f.tick <= to)) continue;
        bool dup = false;
        for (int k = 0; k < n; k++) dup |= seen[k][0] == f.hi && seen[k][1] == f.lo;
        if (!dup) {
            seen[n][0] = f.hi;
            seen[n][1] = f.lo;
            n++;
        }
    }
    return n;
}
static bool multiple_lag_flags(int from, int to) { return distinct_flagged(from, to, true) >= 2; }   // hasMultipleLagRangeFlags
static void clear_pending_windows() {
    for (int i = 0; i < MAX_PLAYERS; i++) g_ps[i].has_pending = false;
}
static void record_lag_flag(const PS &p, int tick, bool flagged) {   // recordLagRangeFlag
    prune_lag_flags(tick);
    if (g_lag_flag_count >= MAX_LAG_FLAGS) {
        for (int k = 0; k + 1 < g_lag_flag_count; k++) g_lag_flags[k] = g_lag_flags[k + 1];
        g_lag_flag_count--;
    }
    g_lag_flags[g_lag_flag_count++] = {p.hi, p.lo, tick, flagged};
    if (flagged && distinct_flagged(0, 0, false) >= 2) {
        g_suppress_until = now_ms() + 400;
        clear_pending_windows();
    }
}
static bool velocity_window(const PS &p, int tick) { return tick <= p.velocity_until; }   // isWithinVelocityIgnoreWindow

static bool lag_range_hit(PS &p, int tick) {   // AEQUGyc
    if (other_lag_module_active()) {
        p.has_pending = false;
        return false;
    }
    if (velocity_window(p, tick)) {
        p.has_pending = false;
        return false;
    }
    if (!p.has_pending) return false;
    p.has_pending = false;
    return tick <= p.pending_end && !multiple_lag_flags(p.pending_start, tick);
}

static jobject entity_by_id(G &g, int id) {
    jobject e = g.t->CallObjectMethod(g.env, g.world, g.ids->World_getEntityByID, id);
    if (failed(g.t, g.env)) return 0;
    return e;
}
static jobject held_item(G &g, jobject e) {
    jobject stack = g.t->CallObjectMethod(g.env, e, g.ids->EntityPlayer_getEquipmentInSlot, 0);
    if (failed(g.t, g.env) || !stack) return 0;
    jobject item = g.t->CallObjectMethod(g.env, stack, g.ids->ItemStack_getItem);
    g.t->DeleteLocalRef(g.env, stack);
    if (failed(g.t, g.env)) return 0;
    return item;
}
static bool holds(G &g, jobject e, jclass cls) {
    jobject item = held_item(g, e);
    if (!item) return false;
    bool r = g.t->IsInstanceOf(g.env, item, cls) != 0;
    g.t->DeleteLocalRef(g.env, item);
    return r;
}
static bool ignored(G &g, jobject e) { return !e || entity_flags_has(g.jvm, e, 2); }   // isIgnoredEntity

static bool is_friend(unsigned long long hi, unsigned long long lo) {
    alignas(16) unsigned long long k[4] = {hi, lo, 0, 0};
    return friend_set_friend_table && binary_search(friend_set_friend_table, 0x20, friend_set_table_meta, k, (void *)compare_friend_key) != nullptr;
}
// Jade TeamUtils.isTeammateByDisplayName, plus the Teams module's tag
static bool unformatted_name(G &g, jobject e, jchar *out, int cap, int &n) {
    n = 0;
    jobject comp = g.t->CallObjectMethod(g.env, e, g.ids->Entity_getFormattedCommandSenderName);
    if (failed(g.t, g.env) || !comp) return false;
    jstring s = (jstring)g.t->CallObjectMethod(g.env, comp, m_unformatted);
    g.t->DeleteLocalRef(g.env, comp);
    if (failed(g.t, g.env) || !s) return false;
    n = g.t->GetStringLength(g.env, s);
    if (n > cap) n = cap;
    g.t->GetStringRegion(g.env, s, 0, n, out);
    g.t->DeleteLocalRef(g.env, s);
    return !failed(g.t, g.env);
}
static bool is_teammate(G &g, jobject e) {
    if (entity_flags_has(g.jvm, e, 1)) return true;
    if (g.t->CallBooleanMethod(g.env, g.self, m_same_team, e)) {
        failed(g.t, g.env);
        return true;
    }
    if (failed(g.t, g.env)) return false;
    jchar theirs[64], mine[64];
    int tn, mn;
    if (!unformatted_name(g, e, theirs, 64, tn) || tn < 2) return false;   // substring(0, 2) throws -> false
    if (!unformatted_name(g, g.self, mine, 64, mn)) return false;
    return mn >= 2 && mine[0] == theirs[0] && mine[1] == theirs[1];
}
static bool real_player(G &g, jobject uuid_owner) {   // isRealPlayer: listed in the tab list
    jobject nh = g.t->CallObjectMethod(g.env, g.mc, g.ids->Minecraft_getNetHandler);
    if (failed(g.t, g.env) || !nh) return false;
    jobject map = g.t->GetObjectField(g.env, nh, g.ids->NetHandlerPlayClient_playerInfoMap);
    jobject uuid = g.t->GetObjectField(g.env, uuid_owner, g.ids->Entity_uniqueId);
    bool r = false;
    if (!failed(g.t, g.env) && map && uuid) {
        jobject info = g.t->CallObjectMethod(g.env, map, g.ids->Map_get, uuid);
        r = !failed(g.t, g.env) && info;
        if (info) g.t->DeleteLocalRef(g.env, info);
    }
    if (uuid) g.t->DeleteLocalRef(g.env, uuid);
    if (map) g.t->DeleteLocalRef(g.env, map);
    g.t->DeleteLocalRef(g.env, nh);
    return r;
}
static void put_display_name(G &g, Buf &b, jobject e) {   // getDisplayName().getFormattedText()
    jobject comp = g.t->CallObjectMethod(g.env, e, g.ids->Entity_getFormattedCommandSenderName);
    if (failed(g.t, g.env) || !comp) return;
    jstring s = (jstring)g.t->CallObjectMethod(g.env, comp, g.ids->IChatComponent_getFormattedText);
    if (!failed(g.t, g.env) && s) {
        put_jstring(b, g.t, g.env, s);
        g.t->DeleteLocalRef(g.env, s);
    }
    g.t->DeleteLocalRef(g.env, comp);
}
static void put_name(G &g, Buf &b, jobject e) {   // getName()
    jstring s = (jstring)g.t->CallObjectMethod(g.env, e, g.ids->Entity_getCommandSenderName);
    if (!failed(g.t, g.env) && s) {
        put_jstring(b, g.t, g.env, s);
        g.t->DeleteLocalRef(g.env, s);
    }
}

// ------------------------------------------------------------------------------------------------------------
// flagging
// ------------------------------------------------------------------------------------------------------------
static void flag_if_threshold(G &g, jobject e, PS &p, int check, int threshold) {   // flagCheatIfThreshold
    if (timer_on()) return;
    if (is_friend(p.hi, p.lo) || (anticheat_ignore_teammates.value && is_teammate(g, e))) return;
    // addCheatersAsEnemy: dropped (no enemy list)
    i64 now = now_ms();
    int count = ++p.flag_count[check];   // incrementFlagCount
    char name[40];
    Buf nb = {name, (int)sizeof name, 0};
    name[0] = 0;
    put_name(g, nb, e);
    if (bl_record(p.hi, p.lo, name, check, count)) p.announced = true;
    if (count < threshold) return;
    if (check == CK_LAG_RANGE) p.lag_marked = true;   // tab marker (before the interval gate)
    if (anticheat_flag_interval.value > 0.0f) {
        if (p.has_last_flag[check] && (double)labs64(now - p.last_flag[check]) <= (double)anticheat_flag_interval.value * 1000.0) return;
        p.has_last_flag[check] = true;
        p.last_flag[check] = now;
    }
    if (g_task_count >= MAX_TASKS) return;
    Task &task = g_tasks[g_task_count];
    __builtin_memset(&task, 0, sizeof task);
    // Jade: <prefix> &r <display name>&7 flagged &f<check> &7&ox<n>&r
    Buf b = {task.text, (int)sizeof task.text, 0};
    put(b, "\xc2\xa7r");
    put_display_name(g, b, e);
    put(b, "\xc2\xa7" "7 flagged \xc2\xa7" "f");
    put(b, CHECK_NAMES[check]);
    put(b, " \xc2\xa7" "7\xc2\xa7" "ox");
    put_int(b, count);
    put(b, "\xc2\xa7r");
    bool ping = anticheat_should_ping.value && labs64(now - g_last_ping_at) >= 1500;
    if (ping) g_last_ping_at = now;
    task.ping = ping;
    // AnticheatFlagEvent -> Notifications: "<name> is cheating! <check> x<n>", 10 s per player and check
    if (p.notify_at[check] == 0 || now - p.notify_at[check] >= 10000) {
        p.notify_at[check] = now;
        task.notify = true;
        Buf n = {task.notice, (int)sizeof task.notice, 0};
        put_display_name(g, n, e);
        put(n, " is cheating! ");
        put(n, CHECK_NAMES[check]);
        put(n, " x");
        put_int(n, count < 1 ? 1 : count);
    }
    g_task_count++;
}
static void flag(G &g, jobject e, PS &p, int check) { flag_if_threshold(g, e, p, check, 1); }

// tab markers (anticheat_tab.cpp)
extern "C" bool anticheat_tab_flagged(unsigned long long hi, unsigned long long lo, const char *name) { return bl_find(hi, lo, name) != nullptr; }
extern "C" bool anticheat_tab_lag_marked(unsigned long long hi, unsigned long long lo) {
    const PS *p = ps_find(hi, lo);
    return p && p->lag_marked;
}
extern "C" void anticheat_tab_tick(Jvm *jvm, jobject mc);
extern "C" void anticheat_tab_restore_all(Jvm *jvm);

static void run_pending_tasks(G &g) {   // runPendingFlagTasks (mc.thePlayer != null)
    int n = g_task_count;
    g_task_count = 0;
    int mode = anticheat_alert_mode.value;
    for (int i = 0; i < n; i++) {
        Task &task = g_tasks[i];
        if (mode != SLINKY_ALERT_NOTIFICATIONS) slinky_chat_print(g.jvm, task.text);
        if (mode != SLINKY_ALERT_CHAT && task.notify) slinky_notify(task.notice);
        if (task.ping) slinky_play_ping(g.jvm);
    }
}

// ------------------------------------------------------------------------------------------------------------
// Lag Range / KB Displace (packet side)
// ------------------------------------------------------------------------------------------------------------
static void check_lag_range(G &g, PS &p, const Ev &e) {   // checkLagRange
    int tick = e.self_ticks;
    if (other_lag_module_active()) {
        p.has_pending = false;
        p.has_sample = false;
        prune_lag_flags(tick);
        return;
    }
    if (velocity_window(p, tick)) {
        p.has_pending = false;
        p.has_sample = false;
        return;
    }
    i64 now = e.ms;
    LagSample &s = p.sample;
    if (!p.has_sample || now - s.started_at > 120 || wsub(tick, s.start_tick) > 4) {
        s.start_x = e.ex;
        s.start_y = e.ey;
        s.start_z = e.ez;
        s.started_at = now;
        s.start_tick = tick;
        s.sample_count = 0;
        p.has_sample = true;
    }
    s.sample_count++;
    double step = __builtin_hypot(e.nx - e.ex, e.nz - e.ez);
    double travel = __builtin_hypot(e.nx - s.start_x, e.nz - s.start_z);
    double rise = __builtin_fabs(e.ny - s.start_y);
    i64 elapsed = now - s.started_at;
    int amp = e.amp;
    int need_fast = amp > 0 ? 4 : 3;
    int need_slow = amp > 0 ? 5 : 4;
    double base = 0.75 + (double)amp * 0.15;
    bool jump = step > 0.9 + (double)amp * 0.15;
    bool fast = s.sample_count >= need_fast && elapsed <= 80 && travel >= base;
    bool slow = s.sample_count >= need_slow && elapsed <= 120 && travel >= base + 0.1;
    bool hit = jump || fast || slow;
    record_lag_flag(p, tick, hit);
    if (!hit) return;
    if (multiple_lag_flags(wsub(tick, 4), tick)) {
        g_suppress_until = now_ms() + 400;
        clear_pending_windows();
        return;
    }
    double fx = s.start_x - e.px, fy = s.start_y - e.py, fz = s.start_z - e.pz;
    double from = __builtin_sqrt(fx * fx + fy * fy + fz * fz);
    double tx = e.nx - e.px, ty = e.ny - e.py, tz = e.nz - e.pz;
    double to = __builtin_sqrt(tx * tx + ty * ty + tz * tz);
    double gain = from - to;
    if (rise <= 1.2 && (jump || step <= 0.75 + (double)amp * 0.1) && from > 3.6 && to <= 3.2 && gain >= 0.55) {
        p.has_pending = true;
        p.pending_start = tick;
        p.pending_end = wadd(tick, 8);
        if (wsub(tick, p.last_anim_tick) <= 2 && lag_range_hit(p, tick)) {
            jobject ent = entity_by_id(g, e.eid);
            if (ent) {
                flag(g, ent, p, CK_LAG_RANGE);
                g.t->DeleteLocalRef(g.env, ent);
            }
        }
    }
}

static void track_aim_snap(PS &p, float yaw, int tick, const Ev &e) {   // trackAimSnap
    if (!p.has_aim) {
        __builtin_memset(&p.aim, 0, sizeof p.aim);
        p.has_aim = true;
    }
    AimSnap &a = p.aim;
    // getYawToPlayer
    float to_player = (float)(__builtin_atan2(e.pz - e.ez, e.px - e.ex) * 180.0 / 3.141592653589793) - 90.0f;
    float off = __builtin_fabsf(wrap180f(yaw - to_player));
    float prev = a.has_yaw_sample ? a.last_yaw_offset : __builtin_fabsf(wrap180f(e.eyaw - to_player));
    bool aligned = off <= 35.0f;
    bool snapped = off >= 70.0f && prev <= 35.0f;
    if (snapped) {
        a.snap_start_tick = tick;
        a.awaiting_align = true;
        a.align_detected = false;
    } else if (a.awaiting_align && aligned && wsub(tick, a.snap_start_tick) <= 5) {
        a.align_tick = tick;
        a.awaiting_align = false;
        a.align_detected = true;
    }
    if (a.awaiting_align && wsub(tick, a.snap_start_tick) > 5) a.awaiting_align = false;
    if (a.align_detected && wsub(tick, a.align_tick) > 5) a.align_detected = false;
    a.last_yaw_offset = off;
    a.has_yaw_sample = true;
}

static bool player_within_radius(G &g, jobject e, float radius) {   // isPlayerWithinRadius
    float r2 = radius * radius;
    jobject list = g.t->GetObjectField(g.env, g.world, g.ids->World_playerEntities);
    if (failed(g.t, g.env) || !list) return false;
    double x, y, z;
    read_pos(g.t, g.env, g.ids, e, x, y, z);
    int n = g.t->CallIntMethod(g.env, list, g.ids->List_size);
    bool found = false;
    for (int i = 0; i < n && !failed(g.t, g.env) && !found; i++) {
        jobject o = g.t->CallObjectMethod(g.env, list, g.ids->List_get, i);
        if (failed(g.t, g.env) || !o) continue;
        if (!g.t->IsSameObject(g.env, o, e) && !ignored(g, o)) {
            double ox, oy, oz;
            read_pos(g.t, g.env, g.ids, o, ox, oy, oz);
            double dx = x - ox, dy = y - oy, dz = z - oz;
            if (dx * dx + dy * dy + dz * dz <= (double)r2) found = true;
        }
        g.t->DeleteLocalRef(g.env, o);
    }
    g.t->DeleteLocalRef(g.env, list);
    return found;
}

static bool killaura_snap(G &g, jobject e, PS &p, int tick) {   // isKillauraSnap
    if (!p.has_aim || !p.aim.align_detected) return false;
    AimSnap &a = p.aim;
    int anim = p.last_anim_tick;
    bool swung = anim >= a.snap_start_tick && wsub(tick, anim) <= 7;
    bool near = player_within_radius(g, e, 4.2f);
    bool sword = holds(g, e, c_item_sword);
    bool snap = wsub(tick, a.align_tick) <= 7 && swung && near && sword;
    if (snap || wsub(tick, a.align_tick) > 5) a.align_detected = false;
    return snap;
}

static void handle_event(G &g, const Ev &e) {
    if (e.kind == K_STATUS) {   // LUOXsuM: our hurt animation
        if (!anticheat_lag_range.value && !anticheat_kb_displace.value) return;
        int tick = e.self_ticks;
        jobject list = g.t->GetObjectField(g.env, g.world, g.ids->World_playerEntities);
        if (failed(g.t, g.env) || !list) return;
        int n = g.t->CallIntMethod(g.env, list, g.ids->List_size);
        for (int i = 0; i < n && !failed(g.t, g.env); i++) {
            jobject o = g.t->CallObjectMethod(g.env, list, g.ids->List_get, i);
            if (failed(g.t, g.env) || !o) continue;
            bool done = false;
            unsigned long long hi, lo;
            if (!g.t->IsSameObject(g.env, o, g.self) && !ignored(g, o) && read_uuid(g.t, g.env, g.ids, o, hi, lo)) {
                PS &p = *ps_get(hi, lo);
                if (anticheat_kb_displace.value && killaura_snap(g, o, p, tick)) {
                    flag(g, o, p, CK_KB_DISPLACE);
                    done = true;
                } else if (anticheat_lag_range.value && lag_range_hit(p, tick)) {
                    flag(g, o, p, CK_LAG_RANGE);
                    done = true;
                }
            }
            g.t->DeleteLocalRef(g.env, o);
            if (done) break;
        }
        g.t->DeleteLocalRef(g.env, list);
        return;
    }
    PS &p = *ps_get(e.hi, e.lo);
    int tick = e.self_ticks;
    switch (e.kind) {
    case K_S14:
        if (anticheat_lag_range.value) check_lag_range(g, p, e);
        if (anticheat_kb_displace.value && e.rotating) track_aim_snap(p, e.packet_yaw, tick, e);
        break;
    case K_S18:
        if (anticheat_lag_range.value) check_lag_range(g, p, e);
        if (anticheat_kb_displace.value) track_aim_snap(p, e.packet_yaw, tick, e);
        break;
    case K_S12:
        p.velocity_until = wadd(tick, 12);   // markVelocityPacket
        break;
    case K_HEAD:
        if (anticheat_kb_displace.value) track_aim_snap(p, e.packet_yaw, tick, e);
        break;
    case K_ANIM: {   // onAnimationPacket
        p.last_anim_tick = tick;
        bool lag = anticheat_lag_range.value && lag_range_hit(p, tick);
        jobject ent = (lag || (anticheat_kb_displace.value && p.has_aim && p.aim.align_detected)) ? entity_by_id(g, e.eid) : 0;
        if (lag && ent) flag(g, ent, p, CK_LAG_RANGE);
        if (anticheat_kb_displace.value && ent && killaura_snap(g, ent, p, tick)) flag(g, ent, p, CK_KB_DISPLACE);
        if (ent) g.t->DeleteLocalRef(g.env, ent);
        break;
    }
    }
}

// ------------------------------------------------------------------------------------------------------------
// per-player checks (onUpdate)
// ------------------------------------------------------------------------------------------------------------
static double movement_yaw_offset(double dx, double dz, float yaw) {   // getMovementYawOffset
    if (__builtin_fabs(dx) < 1.0E-5 && __builtin_fabs(dz) < 1.0E-5) return 0.0;
    double move = __builtin_atan2(dz, dx) * (180.0 / 3.141592653589793) - 90.0;
    double off = __builtin_fmod(move - (double)yaw, 360.0);
    if (off < -180.0) off += 360.0;
    else if (off > 180.0) off -= 360.0;
    return off;
}

struct Snap {   // what the per-player pass reads from the entity
    int ticks;
    bool sneaking, swing_in_progress, on_ground, riding, holds_block;
    float swing, prev_swing, pitch, yaw;
    int hurt_time;
};

static void clear_scaffold_streak(PS &p, int tick) {   // clearScaffoldStreak
    if (wsub(tick, p.last_type_tick) > 60) p.streak = 0;
}
static bool scaffolding(PS &p, const Snap &s) {   // isScaffolding
    if (s.riding || s.hurt_time > 0) return false;
    if (!(s.swing_in_progress && s.holds_block)) {
        clear_scaffold_streak(p, s.ticks);
        return false;
    }
    if (p.samples < 4) return false;
    double y0 = p.sample_y[0], y1 = p.sample_y[1], y2 = p.sample_y[2], y3 = p.sample_y[3];
    double pitch = s.pitch;
    double vx = p.dx * 20.0, vz = p.dz * 20.0;
    double speed2 = vx * vx + vz * vz;
    double vy = (y3 - y2) * 20.0;
    double accel = 50.0 * (y0 - y1 - y2 + y3);
    double off = __builtin_fabs(movement_yaw_offset(p.dx, p.dz, s.yaw));
    if (!(pitch <= 50.0) && !(speed2 <= 9.0) && !(speed2 >= 100.0) && !(off <= 165.0) && !(__builtin_fabs(accel) < 0.001)) {
        int type = 0;
        if (vy >= 4.0 && vy <= 15.0 && accel > -25.0) type = 1;   // tower
        else if (vy >= -1.0 && vy <= 4.0 && __builtin_fabs(vy) > 0.005 && speed2 > 25.0) type = 2;   // horizontal
        if (type == 0) {
            clear_scaffold_streak(p, s.ticks);
            return false;
        }
        int streak = p.last_type == type && wsub(s.ticks, p.last_type_tick) < 40 ? p.streak + 1 : 0;
        p.streak = streak;
        p.last_type = type;
        p.last_type_tick = s.ticks;
        return streak >= 1 || type == 1;
    }
    clear_scaffold_streak(p, s.ticks);
    return false;
}

static void reset_pair(PS &p, int tick) {   // kYbxJ
    if (wsub(tick, p.last_pair_tick) > 15) p.pair_count = 0;
}
static bool bridge_assist(PS &p, const Snap &s) {   // tLnqZ
    int tick = s.ticks;
    bool sneak = s.sneaking, was = p.sneaking;
    if (sneak && !was) p.sneak_start = tick;
    if (!sneak && was) p.last_unsneak = tick;
    p.sneaking = sneak;
    if (s.swing_in_progress && s.prev_swing != s.swing) p.last_swing = tick;
    int start = p.sneak_start, unsneak = p.last_unsneak, swing = p.last_swing;
    int held = wsub(unsneak, start);
    bool fresh = !sneak && unsneak > 0 && wsub(tick, unsneak) <= 3 && p.last_counted_sneak != unsneak;
    bool block = s.holds_block;
    bool down = s.pitch >= 70.0f;
    bool short_sneak = held >= 1 && held <= 2;
    bool swing_near = swing >= wsub(unsneak, 1) && swing <= wadd(unsneak, 1);
    if (down && block && s.on_ground) {
        if (fresh && short_sneak && swing_near) {
            p.last_counted_sneak = unsneak;
            int pairs = p.pair_count;
            if (wsub(tick, p.last_pair_tick) > 15) pairs = 0;
            pairs++;
            p.last_pair_tick = tick;
            p.pair_count = pairs;
            if (pairs >= 2) {
                p.pair_count = 0;
                return true;
            }
        } else {
            if (fresh && swing == tick && unsneak >= wsub(tick, 1) && start == wsub(unsneak, 1)) {
                p.last_counted_sneak = unsneak;
                p.pair_count = 0;
                return true;
            }
            reset_pair(p, tick);
        }
        return false;
    }
    reset_pair(p, tick);
    return false;
}

static void announce_previous_flags(G &g, jobject e, PS &p) {   // announcePreviousFlags
    if (!anticheat_previous_flags.value || p.announced || !real_player(g, e)) return;
    char name[40];
    Buf nb = {name, (int)sizeof name, 0};
    name[0] = 0;
    put_name(g, nb, e);
    const BlEntry *entry = bl_find(p.hi, p.lo, name);
    if (!entry || !entry->flag_count) return;
    p.announced = true;
    char text[768];
    Buf b = {text, (int)sizeof text, 0};
    text[0] = 0;
    put(b, "\xc2\xa7r");
    put_display_name(g, b, e);
    put(b, "\xc2\xa7" "7 previously flagged: \xc2\xa7" "f");
    for (int i = 0; i < entry->flag_count; i++) {
        if (i) put(b, ", ");
        put(b, CHECK_NAMES[entry->flags[i]]);
    }
    int mode = anticheat_alert_mode.value;
    if (mode != SLINKY_ALERT_NOTIFICATIONS) slinky_chat_print(g.jvm, text);
    if (mode != SLINKY_ALERT_CHAT) {
        char notice[160];
        Buf n = {notice, (int)sizeof notice, 0};
        notice[0] = 0;
        put_display_name(g, n, e);
        put(n, " previously flagged: ");
        for (int i = 0; i < entry->flag_count; i++) {
            if (i) put(n, ", ");
            put(n, CHECK_NAMES[entry->flags[i]]);
        }
        slinky_notify(notice);
    }
}

static void update_player(G &g, jobject e) {
    Tbl *t = g.t;
    JNIEnv *env = g.env;
    JIds *ids = g.ids;
    unsigned long long hi, lo;
    if (!read_uuid(t, env, ids, e, hi, lo)) return;
    PS &p = *ps_get(hi, lo);
    announce_previous_flags(g, e, p);
    Snap s = {};
    double x, y, z;
    read_pos(t, env, ids, e, x, y, z);
    double lx = t->GetDoubleField(env, e, f_last_x), ly = t->GetDoubleField(env, e, f_last_y), lz = t->GetDoubleField(env, e, f_last_z);
    s.ticks = t->GetIntField(env, e, ids->Entity_ticksExisted);
    s.sneaking = t->CallBooleanMethod(env, e, ids->Entity_isSneaking) != 0;
    s.swing_in_progress = t->GetBooleanField(env, e, f_swing_in_progress) != 0;
    s.swing = t->GetFloatField(env, e, f_swing_progress);
    s.prev_swing = t->GetFloatField(env, e, f_prev_swing_progress);
    s.pitch = t->GetFloatField(env, e, ids->Entity_rotationPitch);
    s.yaw = t->GetFloatField(env, e, ids->Entity_rotationYaw);
    s.on_ground = t->GetBooleanField(env, e, ids->Entity_onGround) != 0;
    s.hurt_time = t->GetIntField(env, e, ids->EntityLivingBase_hurtTime);
    s.riding = t->CallBooleanMethod(env, e, m_is_riding) != 0;
    bool blocking = t->CallBooleanMethod(env, e, m_is_blocking) != 0;
    if (failed(t, env)) return;
    s.holds_block = holds(g, e, c_item_block);
    // AnticheatPlayerState.updateFromPlayer (movement delta + autoblock streak)
    p.dx = x - lx;
    p.dy = y - ly;
    p.dz = z - lz;
    p.autoblock_ticks = s.swing_in_progress && blocking ? p.autoblock_ticks + 1 : 0;
    // recordPositionSample (last 4)
    if (p.samples == 4) {
        for (int i = 0; i < 3; i++) p.sample_y[i] = p.sample_y[i + 1];
        p.samples = 3;
    }
    p.sample_y[p.samples++] = y;
    // runCheckDetectors
    if (anticheat_autoblock.value && p.autoblock_ticks >= 10) flag(g, e, p, CK_AUTOBLOCK);
    else if (anticheat_bridge_assist.value && bridge_assist(p, s)) flag_if_threshold(g, e, p, CK_BRIDGE, 3);
    else if (anticheat_scaffold.value && scaffolding(p, s)) flag(g, e, p, CK_SCAFFOLD);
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

extern "C" void anticheat_on_player_update(void *event) {
    CtxEv *ev = (CtxEv *)event;
    if (!ev) return;
    __atomic_store_n(&g_active, true, __ATOMIC_RELEASE);
    G g;
    if (!begin(g, ev->ctx, 64)) return;
    if (!g.mc || !g.world || !g.self) {
        q_clear();
        end(g);
        return;
    }
    // packets that arrived since the last update (Jade ran these on arrival)
    Ev e;
    for (int guard = 0; guard < QCAP && q_pop(e); guard++) {
        if (g.t->PushLocalFrame(g.env, 32) < 0) {
            failed(g.t, g.env);
            break;
        }
        handle_event(g, e);
        failed(g.t, g.env);
        g.t->PopLocalFrame(g.env, 0);
    }
    run_pending_tasks(g);
    anticheat_tab_tick(g.jvm, g.mc);
    bool single = g.t->CallBooleanMethod(g.env, g.mc, m_single_player) != 0;
    if (!failed(g.t, g.env) && !single) {
        jobject list = g.t->GetObjectField(g.env, g.world, g.ids->World_playerEntities);
        if (!failed(g.t, g.env) && list) {
            // new ArrayList(playerEntities): snapshot the size, read each element once
            int n = g.t->CallIntMethod(g.env, list, g.ids->List_size);
            for (int i = 0; i < n && !failed(g.t, g.env); i++) {
                if (g.t->PushLocalFrame(g.env, 32) < 0) {
                    failed(g.t, g.env);
                    break;
                }
                jobject o = g.t->CallObjectMethod(g.env, list, g.ids->List_get, i);
                if (!failed(g.t, g.env) && o && !g.t->IsSameObject(g.env, o, g.self) && !ignored(g, o)) update_player(g, o);
                failed(g.t, g.env);
                g.t->PopLocalFrame(g.env, 0);
            }
        }
    }
    end(g);
}

extern "C" void anticheat_on_toggle(void *event) {
    ToggleEv *e = (ToggleEv *)event;
    if (!e || e->desc != (void *)&anticheat_module) return;
    __atomic_store_n(&g_active, e->on != 0, __ATOMIC_RELEASE);
    q_clear();
    if (!e->on) {   // onDisable
        if (e->ctx && e->ctx->jvm) anticheat_tab_restore_all((Jvm *)e->ctx->jvm);
        reset_all();
        g_last_ping_at = 0;
    }
}

static void *g_world_weak;
extern "C" void anticheat_on_world_change(void *event) {
    if (!world_event_is_new_world(event, &g_world_weak)) return;
    q_clear();
    reset_all();
}

extern "C" void anticheat_on_frame(void *event) {
    CtxEv *ev = (CtxEv *)event;
    if (ev && ev->ctx && ev->ctx->jvm) slinky_chat_glyph_refresh((Jvm *)ev->ctx->jvm);
}

extern "C" void anticheat_on_shutdown(void *event) {
    __atomic_store_n(&g_active, false, __ATOMIC_RELEASE);
    CtxEv *ev = (CtxEv *)event;
    if (ev && ev->ctx && ev->ctx->jvm) anticheat_tab_restore_all((Jvm *)ev->ctx->jvm);
    if (ev && ev->ctx && ev->ctx->jvm) slinky_chat_glyph_release((Jvm *)ev->ctx->jvm);
}
