// Resource Timers - port of Stitch's Emerald Timer (stitch/src/base/moduleManager/modules/visual/emeraldTimer.cpp,
// emeraldTimerPolicy.h, emeraldTimerScoreboard.h). Descriptor: src/modules/visual/resource_timers.cpp.
//
// Detection (EmeraldTimerPolicy, 1:1): the plain sidebar (slot 1, no team-coloured sidebar in slots 3..18, INTEGER
// render type) titled "BED WARS", no "Starting in" / "Waiting" row. The game clock comes from the one event row
// ("Diamond II in m:ss", "Emerald II in", "Diamond III in", "Emerald III in", "Bed(s) Gone in", "Sudden Death in");
// the mode from the full canonical team set (8 teams = solo/doubles, 4 = 3v3v3v3/4v4v4v4, nothing else). From those
// a closed-form schedule gives each generator's spawn count and the seconds to its next spawn:
//   diamonds 30 / 23 / 12 s (Diamond II at 6:00, III at 18:00), emeralds 65 / 50 / 35 s (8 teams) or 55 / 40 / 27 s
//   (4 teams) (Emerald II at 12:00, III at 24:00), first spawn of both at 0:31. "?" when unknown.
//
// Display (EmeraldTimerScoreboard, 1:1): one owned sidebar row "§bD (§f14§b): §715  §aE (§f7§a): §725", score =
// lowest server score - 1 (bottom row), only while the server shows fewer than 15 rows. The entry name must be
// free (no objectives, no team; up to 8 tries with an invisible §x suffix, max 40 chars). Ownership = global refs to
// board, objective, the created Score and the key, plus the score value written. The row is removed only while it
// is still exactly ours (same Score object, same value); a row the server replaced / changed is abandoned, never
// removed. Re-written only when its text changes. Removed on disable, world change, leaving the game, a full or
// replaced sidebar.
//
// Stitch seam                                     -> Slinky
//   GameThreadUpdate (250 ms poll)                -> 18 EV_LATE_TICK (game thread)
//   SetEnabled(false) -> cleanup on next drain    -> 5 EV_TOGGLE (game thread): cleanup at once
//   generation change (StateLeaseService)         -> 20 EV_WORLD_CHANGE (new World object only)
//   OnShutdown bounded wait                       -> none (no unload hook); the row dies with the world
#include "slinky/newmod.h"

extern "C" ModDesc resource_timers_module;
extern "C" bool world_event_is_new_world(void *event, void **weak_slot);   // logic/world_switch.cpp

FN(double, time_now, ());

typedef unsigned long long u64;
static u64 now_ms() { return (u64)(time_now() * 1000.0); }

// ------------------------------------------------------------------------------------------------------------
// EmeraldTimerPolicy
// ------------------------------------------------------------------------------------------------------------
enum Mode { MODE_UNKNOWN, MODE_EIGHT, MODE_FOUR };
struct View { bool visible, estimated; int next, total, elapsed; Mode mode; };
static View empty_view() { return View{false, false, -1, -1, -1, MODE_UNKNOWN}; }

static const int ROW_CAP = 96;
static const int MAX_ROWS = 128;
struct Sidebar { char title[ROW_CAP]; int n; char row[MAX_ROWS][ROW_CAP]; };

static bool starts(const char *s, const char *p) {
    while (*p) if (*s++ != *p++) return false;
    return true;
}
static bool contains(const char *s, const char *p) {
    for (; *s; s++) if (starts(s, p)) return true;
    return *p == 0;
}
static bool equals(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}
static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }

// EmeraldTimerPolicy::Plain: drop section-sign codes and non-ASCII, trim, lowercase
static int plain(const jchar *src, int n, char *out, int cap) {
    int len = 0;
    for (int i = 0; i < n && len < cap - 1; i++) {
        jchar c = src[i];
        if (c == 0xa7) { i++; continue; }
        if (c > 127) continue;
        out[len++] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : (char)c;
    }
    int start = 0;
    while (start < len && (out[start] == ' ' || out[start] == '\t' || out[start] == '\r' || out[start] == '\n')) start++;
    int end = len;
    while (end > start && (out[end - 1] == ' ' || out[end - 1] == '\t' || out[end - 1] == '\r' || out[end - 1] == '\n')) end--;
    int k = 0;
    for (int i = start; i < end; i++) out[k++] = out[i];
    out[k] = 0;
    return k;
}

static int number(const char *t, int n, int limit) {
    if (n <= 0 || n > 6) return -1;
    int v = 0;
    for (int i = 0; i < n; i++) {
        if (t[i] < '0' || t[i] > '9') return -1;
        v = v * 10 + t[i] - '0';
        if (v > limit) return -1;
    }
    return v;
}
static int countdown(const char *t) {
    int len = slen(t), colon = -1;
    for (int i = 0; i < len; i++) if (t[i] == ':') { colon = i; break; }
    if (colon < 0 || len - colon != 3) return -1;
    int m = number(t, colon, 99), s = number(t + colon + 1, 2, 59);
    return m < 0 || s < 0 ? -1 : m * 60 + s;
}
static int team_label(const char *row) {
    static const char *const labels[] = {"r red:", "b blue:", "g green:", "y yellow:", "a aqua:", "w white:", "p pink:", "s gray:"};
    for (int i = 0; i < 8; i++)
        if (starts(row, labels[i])) return i;
    return starts(row, "s grey:") ? 7 : -1;
}
static Mode team_mode(const Sidebar &sb) {
    // the entire canonical team set, not "Pink absent means fours"
    unsigned mask = 0;
    bool bad = false;
    const char *explicit_mode = nullptr;
    static const char *const unsupported[] = {"dream", "rush", "ultimate", "armed", "lucky", "castle", "voidless", "swap"};
    for (int r = 0; r < sb.n; r++) {
        const char *row = sb.row[r];
        for (const char *u : unsupported)
            if (contains(row, u)) bad = true;
        if (starts(row, "mode: ")) {
            if (explicit_mode && !equals(explicit_mode, row + 6)) bad = true;
            explicit_mode = row + 6;
        }
        int team = team_label(row);
        if (team >= 0) {
            if (mask & (1u << team)) bad = true;
            mask |= 1u << team;
        }
    }
    if (bad) return MODE_UNKNOWN;
    Mode mode = mask == 255 ? MODE_EIGHT : mask == 15 ? MODE_FOUR : MODE_UNKNOWN;
    if (explicit_mode && explicit_mode[0]) {
        bool eight = equals(explicit_mode, "solo") || equals(explicit_mode, "doubles");
        bool four = equals(explicit_mode, "3v3v3v3") || equals(explicit_mode, "4v4v4v4");
        if (!(eight && mode == MODE_EIGHT) && !(four && mode == MODE_FOUR)) return MODE_UNKNOWN;
    }
    return mode;
}
static int elapsed_of(const Sidebar &sb) {
    struct Event { const char *prefix; int deadline, duration; };
    static const Event events[] = {
        {"diamond ii in ", 360, 360}, {"emerald ii in ", 720, 360}, {"diamond iii in ", 1080, 360}, {"emerald iii in ", 1440, 360},
        {"bed gone in ", 1800, 360}, {"beds gone in ", 1800, 360}, {"sudden death in ", 2400, 600}};
    int elapsed = -1, matches = 0;
    for (int r = 0; r < sb.n; r++)
        for (const Event &ev : events) {
            if (!starts(sb.row[r], ev.prefix)) continue;
            ++matches;
            int remaining = countdown(sb.row[r] + slen(ev.prefix));
            if (remaining < 0 || remaining > ev.duration) return -1;
            elapsed = ev.deadline - remaining;
        }
    return matches == 1 ? elapsed : -1;
}
// three spawn phases: phase N runs from st[N] (its first spawn) to en[N] at intervals[N]
static View phased(Mode mode, int elapsed, const int intervals[3], const int st[3], const int en[3]) {
    View v = empty_view();
    v.visible = true;
    v.mode = mode;
    v.elapsed = elapsed;
    if (mode == MODE_UNKNOWN || elapsed < 0 || elapsed > 2400) return v;
    v.total = 0;
    int next = 31;
    for (int phase = 0; phase < 3; phase++) {
        if (elapsed < st[phase]) break;
        int last = elapsed < en[phase] - 1 ? elapsed : en[phase] - 1;
        int count = 1 + (last - st[phase]) / intervals[phase];
        v.total += count;
        next = st[phase] + count * intervals[phase];
        if (phase < 2 && en[phase] < next) next = en[phase];
    }
    v.next = next - elapsed;
    v.estimated = true;
    return v;
}
static View emerald_schedule(Mode mode, int elapsed) {
    const int intervals[] = {mode == MODE_EIGHT ? 65 : 55, mode == MODE_EIGHT ? 50 : 40, mode == MODE_EIGHT ? 35 : 27};
    const int st[] = {31, 720, 1440};
    const int en[] = {720, 1440, 2401};
    return phased(mode, elapsed, intervals, st, en);
}
static View diamond_schedule(Mode mode, int elapsed) {
    const int intervals[] = {30, 23, 12};
    const int st[] = {31, 360, 1080};
    const int en[] = {360, 1080, 2401};
    return phased(mode, elapsed, intervals, st, en);
}


static void fmt_int(char *out, int v) {
    if (v < 0) { out[0] = '?'; out[1] = 0; return; }
    char tmp[12];
    int n = 0;
    do { tmp[n++] = (char)('0' + v % 10); v /= 10; } while (v && n < 11);
    for (int i = 0; i < n; i++) out[i] = tmp[n - 1 - i];
    out[n] = 0;
}

// EmeraldTimerPolicy::GeneratorLine: "D (14): 15  E (7): 25", letter / brackets / colon in the gem colour (aqua,
// green), count white, seconds grey, ? unknown; one space between the parts if the wide form exceeds 38 units
static const int MAX_GENERATOR_LINE = 38;
static int append(jchar *out, int n, const char *s) {
    while (*s) out[n++] = (jchar)(unsigned char)*s++;
    return n;
}
static int line_part(jchar *out, int n, char colour, char letter, const View &v) {
    char count[12], next[12];
    fmt_int(count, v.total);
    fmt_int(next, v.next);
    out[n++] = 0xa7; out[n++] = (jchar)colour; out[n++] = (jchar)letter;
    n = append(out, n, " (");
    out[n++] = 0xa7; out[n++] = 'f';
    n = append(out, n, count);
    out[n++] = 0xa7; out[n++] = (jchar)colour;
    n = append(out, n, "): ");
    out[n++] = 0xa7; out[n++] = '7';
    return append(out, n, next);
}
static int generator_line(const View &d, const View &e, jchar *out) {
    jchar dp[40], ep[40];
    int dn = line_part(dp, 0, 'b', 'D', d), en = line_part(ep, 0, 'a', 'E', e);
    int gap = dn + 2 + en <= MAX_GENERATOR_LINE ? 2 : 1;
    int n = 0;
    for (int i = 0; i < dn; i++) out[n++] = dp[i];
    for (int i = 0; i < gap; i++) out[n++] = ' ';
    for (int i = 0; i < en; i++) out[n++] = ep[i];
    return n;
}

// ------------------------------------------------------------------------------------------------------------
// status (Stitch StatusText, shown on the settings page)
// ------------------------------------------------------------------------------------------------------------
enum Status { ST_DISABLED, ST_WAITING, ST_ESTIMATED, ST_UNKNOWN_MODE, ST_UNKNOWN_CLOCK, ST_FULL, ST_UNSUPPORTED, ST_CLEANUP_FAILED };
static volatile int g_status = ST_DISABLED;
extern "C" const char *resource_timers_status_text() {
    switch (g_status) {
    case ST_ESTIMATED: return "Status: estimated schedule";
    case ST_UNKNOWN_MODE: return "Status: unknown or unsupported mode";
    case ST_UNKNOWN_CLOCK: return "Status: unknown or ambiguous event clock";
    case ST_FULL: return "Unavailable: sidebar has 15 server rows";
    case ST_UNSUPPORTED: return "Unavailable: scoreboard API or sidebar unsupported";
    case ST_CLEANUP_FAILED: return "Cleanup failed; retrying";
    case ST_WAITING: return "Status: waiting for Bed Wars scoreboard";
    default: return "Status: disabled";
    }
}

// ------------------------------------------------------------------------------------------------------------
// JNI (EmeraldTimerScoreboard::Api)
// ------------------------------------------------------------------------------------------------------------
struct J { Jvm *jvm; JNIEnv *env; const JNINativeInterface_ *t; JIds *ids; Ctx *ctx; };
static inline bool exc(J &j) {
    if (j.t->ExceptionCheck(j.env)) {
        j.t->ExceptionClear(j.env);
        return true;
    }
    return false;
}

static bool s_looked_up, s_ok;
static jmethodID m_get_scoreboard, m_display, m_title, m_sorted, m_has, m_get, m_remove, m_objectives, m_team, m_points,
    m_set_points, m_name, m_format_name, m_render_type, m_enum_name, m_coll_to_array, m_map_size;
static jclass c_scoreboard, c_objective, c_score, c_enum, c_collection, c_map;

static void lookup(J &j) {
    if (s_looked_up) return;
    s_looked_up = true;   // one attempt per session
    Jvm *jvm = j.jvm;
    JIds *ids = j.ids;
    jmethodID mid;
    jclass cls;
#define RT_METHOD(dst, owner, n0, n1, n2, s0, s1, st) mid = 0; dst = ext_method(jvm, &mid, owner, {n0, n1, n2}, {s0, s1, s1}, st)
#define RT_CLASS(dst, n0, n1) cls = 0; dst = ext_class(jvm, &cls, {n0, n1, n1})
    RT_CLASS(c_collection, "java/util/Collection", "java/util/Collection");
    RT_METHOD(m_coll_to_array, c_collection, "toArray", "toArray", "toArray", "()[Ljava/lang/Object;", "()[Ljava/lang/Object;", false);
    RT_CLASS(c_map, "java/util/Map", "java/util/Map");
    RT_METHOD(m_map_size, c_map, "size", "size", "size", "()I", "()I", false);
    RT_METHOD(m_get_scoreboard, ids->World, "Z", "getScoreboard", "func_96441_U", "()Lauo;", "()Lnet/minecraft/scoreboard/Scoreboard;", false);
    RT_CLASS(c_scoreboard, "auo", "net/minecraft/scoreboard/Scoreboard");
    RT_CLASS(c_objective, "auk", "net/minecraft/scoreboard/ScoreObjective");
    RT_CLASS(c_score, "aum", "net/minecraft/scoreboard/Score");
    RT_METHOD(m_display, c_scoreboard, "a", "getObjectiveInDisplaySlot", "func_96539_a", "(I)Lauk;",
              "(I)Lnet/minecraft/scoreboard/ScoreObjective;", false);
    RT_METHOD(m_sorted, c_scoreboard, "i", "getSortedScores", "func_96534_i", "(Lauk;)Ljava/util/Collection;",
              "(Lnet/minecraft/scoreboard/ScoreObjective;)Ljava/util/Collection;", false);
    RT_METHOD(m_has, c_scoreboard, "b", "entityHasObjective", "func_178819_b", "(Ljava/lang/String;Lauk;)Z",
              "(Ljava/lang/String;Lnet/minecraft/scoreboard/ScoreObjective;)Z", false);
    RT_METHOD(m_get, c_scoreboard, "c", "getValueFromObjective", "func_96529_a", "(Ljava/lang/String;Lauk;)Laum;",
              "(Ljava/lang/String;Lnet/minecraft/scoreboard/ScoreObjective;)Lnet/minecraft/scoreboard/Score;", false);
    RT_METHOD(m_remove, c_scoreboard, "d", "removeObjectiveFromEntity", "func_178822_d", "(Ljava/lang/String;Lauk;)V",
              "(Ljava/lang/String;Lnet/minecraft/scoreboard/ScoreObjective;)V", false);
    RT_METHOD(m_objectives, c_scoreboard, "c", "getObjectivesForEntity", "func_96510_d", "(Ljava/lang/String;)Ljava/util/Map;",
              "(Ljava/lang/String;)Ljava/util/Map;", false);
    RT_METHOD(m_team, c_scoreboard, "h", "getPlayersTeam", "func_96509_i", "(Ljava/lang/String;)Laul;",
              "(Ljava/lang/String;)Lnet/minecraft/scoreboard/ScorePlayerTeam;", false);
    RT_METHOD(m_title, c_objective, "d", "getDisplayName", "func_96678_d", "()Ljava/lang/String;", "()Ljava/lang/String;", false);
    RT_METHOD(m_render_type, c_objective, "e", "getRenderType", "func_178766_e", "()Lauu$a;",
              "()Lnet/minecraft/scoreboard/IScoreObjectiveCriteria$EnumRenderType;", false);
    RT_CLASS(c_enum, "java/lang/Enum", "java/lang/Enum");
    RT_METHOD(m_enum_name, c_enum, "name", "name", "name", "()Ljava/lang/String;", "()Ljava/lang/String;", false);
    RT_METHOD(m_name, c_score, "e", "getPlayerName", "func_96653_e", "()Ljava/lang/String;", "()Ljava/lang/String;", false);
    RT_METHOD(m_points, c_score, "c", "getScorePoints", "func_96652_c", "()I", "()I", false);
    RT_METHOD(m_set_points, c_score, "c", "setScorePoints", "func_96647_c", "(I)V", "(I)V", false);
    // prefix + name + suffix (Stitch: getColorPrefix() + name + getColorSuffix())
    RT_METHOD(m_format_name, ids->ScorePlayerTeam, "a", "formatPlayerName", "func_96667_a", "(Lauq;Ljava/lang/String;)Ljava/lang/String;",
              "(Lnet/minecraft/scoreboard/Team;Ljava/lang/String;)Ljava/lang/String;", true);
#undef RT_METHOD
#undef RT_CLASS
    exc(j);
    s_ok = m_get_scoreboard && m_display && m_title && m_sorted && m_has && m_get && m_remove && m_objectives && m_team && m_points &&
           m_set_points && m_name && m_format_name && ids->ScorePlayerTeam && m_render_type && m_enum_name && m_coll_to_array && m_map_size;
}

static int read_plain(J &j, jobject s, char *out, int cap, int max) {
    out[0] = 0;
    if (!s) return 0;
    jsize n = j.t->GetStringLength(j.env, (jstring)s);
    if (exc(j) || n <= 0) return 0;
    jchar buf[256];
    if (n > max) n = max;
    if (n > 256) n = 256;
    j.t->GetStringRegion(j.env, (jstring)s, 0, n, buf);
    if (exc(j)) return 0;
    return plain(buf, n, out, cap);
}
static jchar first_unit(J &j, jobject s) {
    jsize n = j.t->GetStringLength(j.env, (jstring)s);
    if (exc(j) || n <= 0) return 0;
    jchar c = 0;
    j.t->GetStringRegion(j.env, (jstring)s, 0, 1, &c);
    return exc(j) ? 0 : c;
}

// ------------------------------------------------------------------------------------------------------------
// EmeraldTimerScoreboard::Owned (global refs; game thread only)
// ------------------------------------------------------------------------------------------------------------
struct Owned {
    jobject board, objective, score, key;
    int value;
    jchar text[48];
    int text_len;
    bool uncertain;
};
static Owned g_owned;
static bool owned_empty() { return !g_owned.board; }
static void owned_release(J &j) {
    jobject refs[4] = {g_owned.board, g_owned.objective, g_owned.score, g_owned.key};
    for (jobject r : refs)
        if (r) j.t->DeleteGlobalRef(j.env, r);
    g_owned = Owned{};
}
// remove our row when it is still exactly ours; false = could not decide (ownership kept, retried)
static bool owned_clear(J &j) {
    if (owned_empty()) return true;
    bool exists = j.t->CallBooleanMethod(j.env, g_owned.board, m_has, g_owned.key, g_owned.objective) != 0;
    if (exc(j)) return false;
    if (exists) {
        if (g_owned.uncertain || !g_owned.score) return false;
        jobject current = j.t->CallObjectMethod(j.env, g_owned.board, m_get, g_owned.key, g_owned.objective);
        if (exc(j) || !current) return false;
        bool ours = j.t->IsSameObject(j.env, current, g_owned.score) != 0;
        int value = j.t->CallIntMethod(j.env, current, m_points);
        j.t->DeleteLocalRef(j.env, current);
        if (exc(j)) return false;
        // taken over by the server / something else: abandon, never remove theirs
        if (ours && value == g_owned.value) {
            j.t->CallVoidMethod(j.env, g_owned.board, m_remove, g_owned.key, g_owned.objective);
            if (exc(j)) return false;
        }
    }
    owned_release(j);
    return true;
}
static bool owned_verify(J &j) {
    if (owned_empty()) return true;
    bool exists = j.t->CallBooleanMethod(j.env, g_owned.board, m_has, g_owned.key, g_owned.objective) != 0;
    if (exc(j)) return false;
    if (!exists) { owned_release(j); return true; }
    if (g_owned.uncertain || !g_owned.score) return false;
    jobject current = j.t->CallObjectMethod(j.env, g_owned.board, m_get, g_owned.key, g_owned.objective);
    if (exc(j) || !current) return false;
    int value = j.t->CallIntMethod(j.env, current, m_points);
    bool ours = j.t->IsSameObject(j.env, current, g_owned.score) && value == g_owned.value;
    j.t->DeleteLocalRef(j.env, current);
    if (exc(j)) return false;
    if (!ours) owned_release(j);   // absent / replaced / modified entries are never removed
    return true;
}

// ------------------------------------------------------------------------------------------------------------
// Resolve + Read (EmeraldTimerScoreboard::Api::Resolve / Read)
// ------------------------------------------------------------------------------------------------------------
struct Api { jobject board, objective; };
static bool resolve(J &j, Api &api) {
    api.board = j.t->CallObjectMethod(j.env, (jobject)j.ctx->world, m_get_scoreboard);
    if (exc(j) || !api.board) return false;
    // a colour-specific sidebar may supersede slot 1: never write an inactive objective
    for (int slot = 3; slot < 19; slot++) {
        jobject colored = j.t->CallObjectMethod(j.env, api.board, m_display, slot);
        if (exc(j) || colored) return false;
    }
    api.objective = j.t->CallObjectMethod(j.env, api.board, m_display, 1);
    if (exc(j) || !api.objective) return false;
    char text[32];
    jobject render = j.t->CallObjectMethod(j.env, api.objective, m_render_type);
    if (exc(j) || !render) return false;
    jobject render_name = j.t->CallObjectMethod(j.env, render, m_enum_name);
    return !exc(j) && render_name && read_plain(j, render_name, text, sizeof text, 32) && equals(text, "integer");
}

struct Snapshot { Sidebar sb; int rows, minimum; };
static Snapshot s_snap;   // large: keep off the stack
static bool read_snapshot(J &j, const Api &api, Snapshot &out) {
    out.sb.n = 0;
    out.sb.title[0] = 0;
    out.rows = 0;
    out.minimum = 0;
    jobject title = j.t->CallObjectMethod(j.env, api.objective, m_title);
    if (exc(j) || !title) return false;
    read_plain(j, title, out.sb.title, ROW_CAP, 256);
    jobject coll = j.t->CallObjectMethod(j.env, api.board, m_sorted, api.objective);
    if (exc(j) || !coll) return false;
    jobjectArray arr = (jobjectArray)j.t->CallObjectMethod(j.env, coll, m_coll_to_array);
    if (exc(j) || !arr) return false;
    jsize n = j.t->GetArrayLength(j.env, arr);
    if (exc(j) || n < 0 || n > MAX_ROWS) return false;
    for (jsize i = 0; i < n; i++) {
        if (j.t->PushLocalFrame(j.env, 16) < 0) { exc(j); return false; }
        bool valid = false;
        jobject score = j.t->GetObjectArrayElement(j.env, arr, i);
        if (!exc(j) && score) {
            if (g_owned.score && j.t->IsSameObject(j.env, score, g_owned.score)) valid = true;   // our row
            else {
                jobject name = j.t->CallObjectMethod(j.env, score, m_name);
                if (!exc(j) && name) {
                    jchar c0 = first_unit(j, name);
                    if (c0 == 0 || c0 == '#') valid = true;   // vanilla-hidden entries
                    else {
                        int value = j.t->CallIntMethod(j.env, score, m_points);
                        jobject team = !exc(j) ? j.t->CallObjectMethod(j.env, api.board, m_team, name) : 0;
                        jobject row = !exc(j) ? j.t->CallStaticObjectMethod(j.env, j.ids->ScorePlayerTeam, m_format_name, team, name) : 0;
                        if (!exc(j) && row) {
                            if (value < out.minimum) out.minimum = value;
                            read_plain(j, row, out.sb.row[out.sb.n], ROW_CAP, 256);
                            out.sb.n++;
                            out.rows++;
                            valid = true;
                        }
                    }
                }
            }
        }
        exc(j);
        j.t->PopLocalFrame(j.env, 0);
        if (!valid) return false;
    }
    return true;
}

// EmeraldTimerScoreboard::Insert
static u64 g_serial;
static bool insert(J &j, const Api &api, const Snapshot &snap, const jchar *text, int len) {
    if (!(snap.rows < 15 && snap.minimum > (int)0x80000000)) return owned_clear(j);
    if (!owned_verify(j)) return false;
    if (!owned_empty() && g_owned.text_len == len && j.t->IsSameObject(j.env, api.board, g_owned.board) &&
        j.t->IsSameObject(j.env, api.objective, g_owned.objective)) {
        bool same = true;
        for (int i = 0; i < len; i++) same &= g_owned.text[i] == text[i];
        if (same) return true;
    }
    jchar key_text[48];
    int key_len = 0;
    jstring key = 0;
    bool available = false;
    for (int attempt = 0; attempt < 8; attempt++) {
        // an invisible trailing colour code keeps the entry name unique against the server's rows
        for (key_len = 0; key_len < len; key_len++) key_text[key_len] = text[key_len];
        u64 id = ++g_serial;
        if (attempt > 0) {
            key_text[key_len++] = 0xa7;
            key_text[key_len++] = (jchar)"0123456789abcdef"[id & 15];
        }
        if (key_len > 40) return false;
        key = j.t->NewString(j.env, key_text, key_len);
        if (exc(j) || !key) return false;
        jobject map = j.t->CallObjectMethod(j.env, api.board, m_objectives, key);
        if (exc(j) || !map) return false;
        int size = j.t->CallIntMethod(j.env, map, m_map_size);
        if (exc(j)) return false;
        jobject team = j.t->CallObjectMethod(j.env, api.board, m_team, key);
        if (exc(j)) return false;
        if (size == 0 && !team) { available = true; break; }
    }
    if (!available || !owned_clear(j)) return false;
    // retained refs first, before any score exists
    Owned next = {};
    next.board = j.t->NewGlobalRef(j.env, api.board);
    next.objective = j.t->NewGlobalRef(j.env, api.objective);
    next.key = j.t->NewGlobalRef(j.env, key);
    next.value = snap.minimum - 1;
    for (int i = 0; i < len; i++) next.text[i] = text[i];
    next.text_len = len;
    if (exc(j) || !next.board || !next.objective || !next.key) {
        g_owned = next;
        owned_release(j);
        return false;
    }
    jobject score = j.t->CallObjectMethod(j.env, api.board, m_get, key, api.objective);
    if (exc(j) || !score) { next.uncertain = true; g_owned = next; return false; }
    next.score = j.t->NewGlobalRef(j.env, score);
    if (exc(j) || !next.score) {
        j.t->CallVoidMethod(j.env, api.board, m_remove, key, api.objective);
        if (exc(j)) { next.uncertain = true; g_owned = next; return false; }
        g_owned = next;
        owned_release(j);
        return false;
    }
    j.t->CallVoidMethod(j.env, score, m_set_points, next.value);
    bool success = !exc(j);
    if (!success) {
        next.value = j.t->CallIntMethod(j.env, score, m_points);
        if (exc(j)) next.uncertain = true;
    }
    g_owned = next;   // keep ownership even on a write error so cleanup can retry
    return success;
}

// ------------------------------------------------------------------------------------------------------------
// handlers
// ------------------------------------------------------------------------------------------------------------
struct ToggleEv { char padding_00[8]; Ctx *ctx; void *desc; unsigned char on; };
struct WorldEv { long long type; Jvm *jvm; };

static bool attach(J &j, Jvm *jvm) {
    if (!jvm || !jvm->ids || !jvm->env) return false;
    j.jvm = jvm;
    j.env = jvm->env;
    j.t = slinky_jni(j.env);
    j.ids = jvm->ids;
    j.ctx = nullptr;
    if (!j.t || j.ids->variant == 0) return false;   // 1.8.9 names only
    lookup(j);
    return s_ok;
}
static u64 g_last_poll;
static void *g_world_weak;

// cleanup outside a poll (disable / world change): its own local frame
static void cleanup(Jvm *jvm) {
    g_last_poll = 0;
    if (owned_empty()) return;
    J j;
    if (!attach(j, jvm)) return;
    if (j.t->PushLocalFrame(j.env, 32) < 0) { exc(j); return; }
    if (!owned_clear(j)) g_status = ST_CLEANUP_FAILED;
    exc(j);
    j.t->PopLocalFrame(j.env, 0);
}

// Stitch GameThreadUpdate
extern "C" void resource_timers_on_late_tick(void *event) {
    Ctx *ctx = event ? ((Hook *)event)->ctx : nullptr;
    u64 now = now_ms();
    if (now >= g_last_poll && now - g_last_poll < 250) return;
    g_last_poll = now;
    J j;
    if (!ctx || !attach(j, (Jvm *)ctx->jvm)) {
        g_status = ST_UNSUPPORTED;
        return;
    }
    j.ctx = ctx;
    if (j.t->PushLocalFrame(j.env, 256) < 0) { exc(j); return; }
    struct Frame { J &j; ~Frame() { exc(j); j.t->PopLocalFrame(j.env, 0); } } frame{j};
    if (!ctx->world || !ctx->player) {
        if (owned_clear(j)) g_status = ST_WAITING;
        return;
    }
    Api api = {};
    if (!resolve(j, api)) {
        exc(j);
        if (owned_clear(j)) g_status = ST_UNSUPPORTED;
        return;
    }
    // the sidebar board / objective changed under our row
    if (!owned_empty() && (!j.t->IsSameObject(j.env, g_owned.board, api.board) || !j.t->IsSameObject(j.env, g_owned.objective, api.objective)))
        if (!owned_clear(j)) { g_status = ST_CLEANUP_FAILED; return; }
    if (!owned_verify(j)) { g_status = ST_CLEANUP_FAILED; return; }
    if (!read_snapshot(j, api, s_snap)) {
        exc(j);
        if (owned_clear(j)) g_status = ST_UNSUPPORTED;
        return;
    }
    // EmeraldTimerPolicy::Read
    bool visible = equals(s_snap.sb.title, "bed wars");
    for (int r = 0; visible && r < s_snap.sb.n; r++)
        if (starts(s_snap.sb.row[r], "starting in ") || starts(s_snap.sb.row[r], "waiting")) visible = false;
    if (!visible) {
        if (owned_clear(j)) g_status = ST_WAITING;
        return;
    }
    if (!(s_snap.rows < 15 && s_snap.minimum > (int)0x80000000)) {
        if (owned_clear(j)) g_status = ST_FULL;
        return;
    }
    int elapsed = elapsed_of(s_snap.sb);
    Mode mode = team_mode(s_snap.sb);
    View emerald = emerald_schedule(mode, elapsed), diamond = diamond_schedule(mode, elapsed);
    jchar line[48];
    int len = generator_line(diamond, emerald, line);
    if (!insert(j, api, s_snap, line, len)) {
        g_status = ST_UNSUPPORTED;
        return;
    }
    g_status = emerald.estimated ? ST_ESTIMATED : mode == MODE_UNKNOWN ? ST_UNKNOWN_MODE : ST_UNKNOWN_CLOCK;
}

extern "C" void resource_timers_on_toggle(void *event) {
    ToggleEv *e = (ToggleEv *)event;
    if (!e || e->desc != (void *)&resource_timers_module) return;
    g_status = e->on ? ST_WAITING : ST_DISABLED;
    if (!e->on && e->ctx) cleanup((Jvm *)e->ctx->jvm);
}

extern "C" void resource_timers_on_world_change(void *event) {
    if (!world_event_is_new_world(event, &g_world_weak)) return;
    cleanup(((WorldEv *)event)->jvm);
}

// Shared read-only Bed Wars detection for Bed Plates. No scoreboard mutations.
extern "C" bool tweaker_bedwars_game(Ctx *ctx) {
    if(!ctx || !ctx->world || !ctx->player)return false;
    J j; if(!attach(j,(Jvm *)ctx->jvm))return false;j.ctx=ctx;
    if(j.t->PushLocalFrame(j.env,256)<0){exc(j);return false;}
    Api api={};Snapshot snap={};bool game=resolve(j,api)&&read_snapshot(j,api,snap)&&equals(snap.sb.title,"bed wars");
    for(int i=0;game && i<snap.sb.n;i++)if(starts(snap.sb.row[i],"starting in")||starts(snap.sb.row[i],"waiting")||starts(snap.sb.row[i],"level:"))game=false;
    exc(j);j.t->PopLocalFrame(j.env,0);return game;
}


