// Opsec - port of OpenJade's Opsec (jade/client/module/minigames/Opsec.java, Opsec$2/$3/$4, module/minigames/opsec/
// QuickBuySetup(+$1), QuickBuySlotReader, QuickBuyGridUtils, QuickBuyCatalogue, QuickBuyRecoveryPlanner(+$0),
// QuickBuyEditCooldown, WDHhrTSdi, oeqxjyc2; common/OpsecStore(+$0), QuickBuyLayout, ItemNames, ToolNames,
// ScoreboardUtils.getBedWarsBoardType). Settings / editor: src/modules/utility/opsec.cpp.
//
// Anti Quickbuy Identify
//   Setup (Jade QuickBuySetup, "Copy" path): /settings -> Bed Wars Settings -> Edit Quick Buy, index the item catalogue
//   pages, build the preview from the editor's layout (Jade: buildLayout(desired, live grid, catalogue)), save the
//   live layout as a recovery snapshot, place a random derangement of the preview slot by slot, verify, and store
//   {desired = preview, randomized = server layout} per account. Any failure after the first change restores the
//   original layout (QuickBuyRecoveryPlanner); an interrupted run is restored by the next Setup.
//   In a game's "Quick Buy" shop (Jade Opsec.XhWufg / Bxn6 / axClaj): when the live 7x3 grid matches the verified
//   server layout, the client shows the true layout and a click on shown item X is sent to the live slot holding X.
//
// Owner changes / Slinky seams (see the report):
//   * the true layout comes from the editor (no Hypixel API); Empty / duplicate / unavailable editor slots are filled by
//     Setup exactly as Jade fills its preview, written back to the editor, and Setup asks for a second press.
//   * the editor order may change after Setup without a new Setup while it keeps the verified item set.
//   * display: Jade swaps the drawn ItemStack in a GuiContainer mixin. Here the shop's own client-side stacks are
//     permuted at EV_RENDER_2D (the world pass, before GuiScreen.drawScreen) and put back at EV_FRAME (updateDisplay,
//     after the GUI drew). Ticks, packets and every other module only ever see the real contents.
//   * clicks: Jade cancels GuiContainer.handleMouseClick. Here the game-window input handler is chained (as Shop
//     Helper does): a press on a remapped grid slot is swallowed and replayed on EV_FRAME as
//     GuiContainer.handleMouseClick(null, live slot, button, mode) after the real contents are back.
//   * messages: client chat lines with the Slinky dachshund prefix (slinky_chat_print; Jade: "[Jade]").
#include "slinky/newmod.h"
#include "slinky/chat_prefix.h"
#include "slinky/win32.h"
#include "slinky/platform.h"

typedef unsigned long long u64;

extern "C" BoolSetting opsec_anti_quickbuy_identify, opsec_anti_ping_identify;
extern "C" NumSetting opsec_ping_boost;
extern "C" EnumSetting opsec_quickbuy_slots[21];
extern "C" volatile unsigned char opsec_editor_edited;   // the editor grid was edited (Accounts sync)
extern "C" const char *const opsec_catalogue_ids[];
extern "C" const unsigned long long opsec_catalogue_count;
extern "C" ModDesc opsec_module;
// Shop Helper's direct purchase click (Jade passes the remapped click through BedwarsUtils.handleQuickShopSlotClick)
extern "C" ModDesc shop_helper_module;
extern "C" BoolSetting shop_helper_direct_click;

FN(double, time_now, ());
FN(void, java_gui_container_handle_mouse_click, (Jvm *jvm, jobject object, int a, int b, int c));
FN(void, queue_module_toggle, (void *module_manager, void *module, int enabled));
FN(void, set_profile_dirty, (unsigned char v));
FN(int, settings_path, (wchar_t **path));
FN(int, settings_path_append, (wchar_t **path, const char *suffix));
FN(int, settings_path_ensure, (wchar_t **path));
FN(int, read_text_file, (wchar_t **path, char **data));
FN(int, write_text_file, (wchar_t **path, const char *data, bool overwrite));
FN(void, free_path, (wchar_t **path));
FN(void, libc_free, (void *ptr));
typedef BOOL(WINAPI *MoveFileExWF)(const wchar_t *from, const wchar_t *to, DWORD flags);   // kernel32 by name (not in imports/kernel32.def)
static BOOL move_file(const wchar_t *from, const wchar_t *to, DWORD flags) {
    static MoveFileExWF fn;
    if (!fn) {
        HMODULE k = GetModuleHandleA("kernel32");
        if (k) fn = (MoveFileExWF)GetProcAddress(k, "MoveFileExW");
    }
    return fn ? fn(from, to, flags) : 0;
}
extern "C" bool (*input_input_handler_hooked_into_game)(void *event);
extern "C" char *ptr_to_gui_module_descriptor;   // ClickGUI descriptor (+0x14 open)
extern "C" const char str_slinky_in_profiles[];  // ".slinky"

// NanoVG (platform/nvg_names.cpp)
struct OpNvgColor { float r, g, b, a; };
FN(void, nvg_FillColor, (void *nvg, OpNvgColor col));
FN(void, nvg_FontSize, (void *nvg, float size));
FN(void, nvg_TextAlign, (void *nvg, int align));
FN(float, nvg_text, (void *nvg, float x, float y, const char *s, const char *end));
FN(void, set_draw_color, (void *window, unsigned col));

static u64 now_ms() { return (u64)(time_now() * 1000.0); }

// ------------------------------------------------------------------------------------------------------------
// small string helpers (ASCII)
// ------------------------------------------------------------------------------------------------------------
static const int NAME_CAP = 64;
static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
static bool seq(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static bool starts(const char *s, const char *p) { while (*p) if (*s++ != *p++) return false; return true; }
static bool ends(const char *s, const char *p) { int a = slen(s), b = slen(p); return a >= b && seq(s + a - b, p); }
static bool contains(const char *s, const char *p) { for (; *s; s++) if (starts(s, p)) return true; return *p == 0; }
static char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c; }
static bool ieq(const char *a, const char *b) { while (*a && lower(*a) == lower(*b)) { a++; b++; } return lower(*a) == lower(*b); }
static void scopy(char *dst, int cap, const char *src) { int i = 0; for (; src[i] && i < cap - 1; i++) dst[i] = src[i]; dst[i] = 0; }
static void scat(char *dst, int cap, const char *src) { int n = slen(dst); scopy(dst + n, cap - n, src); }
static bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
// QuickBuyLayout.normalizeItemName: trim + lower case
static void normalize(char *dst, const char *src) {
    while (is_space(*src)) src++;
    int n = slen(src);
    while (n > 0 && is_space(src[n - 1])) n--;
    if (n > NAME_CAP - 1) n = NAME_CAP - 1;
    for (int i = 0; i < n; i++) dst[i] = lower(src[i]);
    dst[n] = 0;
}
static void trim_in_place(char *s) {
    int st = 0;
    while (is_space(s[st])) st++;
    int n = slen(s);
    while (n > st && is_space(s[n - 1])) n--;
    int k = 0;
    for (int i = st; i < n; i++) s[k++] = s[i];
    s[k] = 0;
}

// ------------------------------------------------------------------------------------------------------------
// QuickBuyLayout: lists of 21 item names
// ------------------------------------------------------------------------------------------------------------
static const int SLOTS = 21;
struct List { int n; char s[SLOTS][NAME_CAP]; };
static void list_clear(List &l) { l.n = 0; }
static void list_add(List &l, const char *v) { if (l.n < SLOTS) scopy(l.s[l.n++], NAME_CAP, v); }
static bool list_eq(const List &a, const List &b) {
    if (a.n != b.n) return false;
    for (int i = 0; i < a.n; i++) if (!seq(a.s[i], b.s[i])) return false;
    return true;
}
static int list_index(const List &l, const char *name) {   // indexOfItem (normalised)
    char n[NAME_CAP];
    normalize(n, name);
    for (int i = 0; i < l.n; i++) if (seq(l.s[i], n)) return i;
    return -1;
}
static bool list_has(const List &l, const char *v) { for (int i = 0; i < l.n; i++) if (seq(l.s[i], v)) return true; return false; }
// isValidLayout: 21 entries, 21 distinct, no ""
static bool valid_layout(const List &l) {
    if (l.n != SLOTS) return false;
    for (int i = 0; i < SLOTS; i++) {
        if (!l.s[i][0]) return false;
        for (int k = 0; k < i; k++) if (seq(l.s[i], l.s[k])) return false;
    }
    return true;
}
// ywZww: both valid and the same set
static bool same_set(const List &a, const List &b) {
    if (!valid_layout(a) || !valid_layout(b)) return false;
    for (int i = 0; i < SLOTS; i++) if (!list_has(b, a.s[i])) return false;
    return true;
}
static bool is_derangement(const List &a, const List &b) {
    if (!same_set(a, b)) return false;
    for (int i = 0; i < SLOTS; i++) if (seq(a.s[i], b.s[i])) return false;
    return true;
}
// QuickBuyLayout.XouT (fallbacks of buildLayout)
static const char *const DEFAULT_LAYOUT[SLOTS] = {
    "wool", "stone_sword", "wooden_pickaxe", "wooden_axe", "stick_(knockback_i)", "bridge_egg", "ender_pearl",
    "end_stone", "iron_sword", "fireball", "chainmail_boots", "shears", "jump_v_potion_(45_seconds)", "water_bucket",
    "golden_apple", "ladder", "bedbug", "iron_boots", "wood", "speed_ii_potion_(45_seconds)", "magic_milk",
};

// QuickBuyCatalogue / cataloguePageByItem: item -> first catalogue page it was seen on (insertion order)
struct Catalogue { int n; char name[128][NAME_CAP]; int page[128]; };
static int cat_find(const Catalogue &c, const char *v) { for (int i = 0; i < c.n; i++) if (seq(c.name[i], v)) return i; return -1; }

static bool select_allowed(char *out, const char *v, const List &used, const Catalogue *allowed) {
    char n[NAME_CAP];
    normalize(n, v);
    out[0] = 0;
    if (!n[0] || list_has(used, n) || (allowed && cat_find(*allowed, n) < 0)) return false;
    scopy(out, NAME_CAP, n);
    return true;
}
// buildLayout(desired, fallback, allowed)
static void build_layout(List &out, const List &desired, const List &fallback, const Catalogue *allowed) {
    list_clear(out);
    char v[NAME_CAP];
    for (int i = 0; i < SLOTS; i++) {
        bool ok = select_allowed(v, i < desired.n ? desired.s[i] : "", out, allowed);
        if (!ok) ok = select_allowed(v, i < fallback.n ? fallback.s[i] : "", out, allowed);
        for (int k = 0; !ok && k < SLOTS; k++) ok = select_allowed(v, DEFAULT_LAYOUT[k], out, allowed);
        if (!ok) break;
        list_add(out, v);
    }
}

// SecureRandom for the shuffle: RtlGenRandom (advapi32 SystemFunction036), QPC xorshift as a fallback
typedef unsigned char(WINAPI *RtlGenRandomF)(void *, unsigned long);
static u64 random_u64() {
    static RtlGenRandomF gen;
    static bool tried;
    if (!tried) {
        tried = true;
        HMODULE m = LoadLibraryA("advapi32.dll");
        if (m) gen = (RtlGenRandomF)GetProcAddress(m, "SystemFunction036");
    }
    u64 v = 0;
    if (gen && gen(&v, sizeof v)) return v;
    static u64 x;
    long long c;
    QueryPerformanceCounter(&c);
    x ^= (u64)c + 0x9e3779b97f4a7c15ull;
    x ^= x << 13; x ^= x >> 7; x ^= x << 17;
    return x;
}
// shuffleLayout: Collections.shuffle until a derangement
static void shuffle_layout(List &out, const List &in) {
    out = in;
    do {
        for (int i = out.n - 1; i > 0; i--) {
            int j = (int)(random_u64() % (u64)(i + 1));
            char t[NAME_CAP];
            scopy(t, NAME_CAP, out.s[i]);
            scopy(out.s[i], NAME_CAP, out.s[j]);
            scopy(out.s[j], NAME_CAP, t);
        }
    } while (!is_derangement(in, out));
}

// ------------------------------------------------------------------------------------------------------------
// ToolNames.matchesToolName
// ------------------------------------------------------------------------------------------------------------
static void tool_norm(char *dst, const char *src) {   // lower, drop "§x", [^a-z0-9]+ -> "_", trim "_"
    int n = 0;
    bool us = false;
    for (int i = 0; src[i] && n < NAME_CAP - 2; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == 0xa7) { if (src[i + 1]) i++; continue; }
        char l = lower((char)c);
        if ((l >= 'a' && l <= 'z') || (l >= '0' && l <= '9')) {
            dst[n++] = l;
            us = false;
        } else if (!us) {
            dst[n++] = '_';
            us = true;
        }
    }
    dst[n] = 0;
    int st = 0;
    while (dst[st] == '_') st++;
    while (n > st && dst[n - 1] == '_') n--;
    int k = 0;
    for (int i = st; i < n; i++) dst[k++] = dst[i];
    dst[k] = 0;
}
static bool name_variant(const char *s, const char *v) {
    char a[NAME_CAP + 2], b[NAME_CAP + 2], c[NAME_CAP + 4];
    scopy(a, sizeof a, v); scat(a, sizeof a, "_");
    scopy(b, sizeof b, "_"); scat(b, sizeof b, v);
    scopy(c, sizeof c, b); scat(c, sizeof c, "_");
    return seq(s, v) || starts(s, a) || ends(s, b) || contains(s, c);
}
static bool tiered(const char *s, const char *tool, const char *const *tiers, int n) {
    for (int i = 0; i < n; i++) {
        char t[NAME_CAP], tu[NAME_CAP + 1];
        scopy(t, NAME_CAP, tiers[i]); scat(t, NAME_CAP, "_"); scat(t, NAME_CAP, tool);
        scopy(tu, sizeof tu, t); scat(tu, sizeof tu, "_");
        if (seq(s, t) || starts(s, tu)) return true;
    }
    return false;
}
static bool matches_tool_name(const char *display, const char *expected) {
    static const char *const AXE_TIERS[] = {"wooden", "stone", "iron", "diamond"};
    static const char *const PICK_TIERS[] = {"wooden", "iron", "gold", "golden", "diamond"};
    char e[NAME_CAP], v4[NAME_CAP], v5[NAME_CAP];
    normalize(e, expected);
    for (int i = 0; e[i]; i++) if (e[i] == '_' && e[i + 1] == '(') { e[i] = 0; break; }
    tool_norm(v4, e);
    tool_norm(v5, display);
    if (!v4[0] || !v5[0]) return false;
    if (name_variant(v5, v4)) return true;
    if (seq(v4, "wooden_axe") && tiered(v5, "axe", AXE_TIERS, 4)) return true;
    if (seq(v4, "wooden_pickaxe") && tiered(v5, "pickaxe", PICK_TIERS, 5)) return true;
    if (ends(v4, "_boots")) {
        char base[NAME_CAP];
        scopy(base, NAME_CAP, v4);
        base[slen(base) - 6] = 0;
        scat(base, NAME_CAP, "_armor");
        if (name_variant(v5, base)) return true;
    }
    if (ends(v4, "_potion")) {
        char base[NAME_CAP], bu[NAME_CAP + 1];
        scopy(base, NAME_CAP, v4);
        base[slen(base) - 7] = 0;
        scopy(bu, sizeof bu, base); scat(bu, sizeof bu, "_");
        if (seq(v5, base) || starts(v5, bu)) return true;
    }
    return false;
}

// ------------------------------------------------------------------------------------------------------------
// OpsecStore: %USERPROFILE%\.slinky\opsec.txt, one block per account (UUID without dashes); written to .tmp and moved
// Owner change (several accounts): each account block also keeps that account's own true Quick Buy ("layout", what the
// editor shows while it is logged in) and its name. "layouts 1" marks the file as per-account: before it, the single
// editor layout (the quickbuy_N profile settings) is adopted by the first account that loads it. Every change
// re-reads the file first, so two clients on two accounts do not write each other's blocks away.
// ------------------------------------------------------------------------------------------------------------
struct Account {
    char key[33];
    char name[20];
    char source[32];
    List desired, randomized, recovery;
    List layout;        // this account's true Quick Buy: 21 catalogue ids ("" = Empty)
    bool has_layout;    // added under Accounts
    u64 verified_at;
    bool dirty;
};
static const int MAX_ACCOUNTS = 16;
static Account s_acc[MAX_ACCOUNTS];
static int s_acc_n;
static bool s_store_loaded;
static bool s_layouts_on;           // "layouts 1": per-account layouts in use (the old single layout was adopted)
static Account s_load_acc[MAX_ACCOUNTS];
// a layout as editor values: 21 entries, each a catalogue id or "" (unknown ids become Empty, so the editor can
// always show it exactly)
static void canon_layout(List &l) {
    List out;
    list_clear(out);
    for (int i = 0; i < SLOTS; i++) {
        const char *v = i < l.n ? l.s[i] : "";
        bool known = false;
        for (unsigned long long k = 1; v[0] && k < opsec_catalogue_count && !known; k++) known = seq(opsec_catalogue_ids[k], v);
        list_add(out, known ? v : "");
    }
    l = out;
}

static bool store_path(wchar_t **out, const char *file) {
    wchar_t *p = 0;
    if (settings_path(&p)) return false;
    if (settings_path_append(&p, str_slinky_in_profiles) || settings_path_ensure(&p) || settings_path_append(&p, file)) {
        free_path(&p);
        return false;
    }
    *out = p;
    return true;
}
static void parse_list(List &l, const char *s) {   // "<n> a,b,,c"
    list_clear(l);
    int n = 0;
    while (*s >= '0' && *s <= '9') n = n * 10 + (*s++ - '0');
    if (*s == ' ') s++;
    if (n > SLOTS) n = SLOTS;
    for (int i = 0; i < n; i++) {
        char v[NAME_CAP];
        int k = 0;
        while (*s && *s != ',' && *s != '\n' && *s != '\r') { if (k < NAME_CAP - 1) v[k++] = *s; s++; }
        v[k] = 0;
        char nv[NAME_CAP];
        normalize(nv, v);
        list_add(l, nv);
        if (*s == ',') s++;
    }
}
// a failed read keeps what is in memory (a re-read must never empty the store and then write that back)
static void store_load() {
    if (s_store_loaded) return;
    s_store_loaded = true;
    wchar_t *p;
    if (!store_path(&p, "opsec.txt")) return;
    char *data = 0;
    int err = read_text_file(&p, &data);
    free_path(&p);
    if (err || !data) return;
    if (!starts(data, "opsec 1")) { libc_free(data); return; }
    Account *a = 0;
    int load_n = 0;
    bool layouts_on = false;
    for (char *line = data; *line;) {
        char *end = line;
        while (*end && *end != '\n') end++;
        char saved = *end;
        *end = 0;
        int len = slen(line);
        if (len && line[len - 1] == '\r') line[len - 1] = 0;
        if (seq(line, "layouts 1")) layouts_on = true;
        else if (starts(line, "account ")) {
            a = 0;
            if (load_n < MAX_ACCOUNTS) {
                a = &s_load_acc[load_n++];
                __builtin_memset(a, 0, sizeof *a);
                scopy(a->key, sizeof a->key, line + 8);
            }
        } else if (a && starts(line, "name ")) scopy(a->name, sizeof a->name, line + 5);
        else if (a && starts(line, "layout ")) {
            parse_list(a->layout, line + 7);
            canon_layout(a->layout);
            a->has_layout = true;
        } else if (a && starts(line, "source ")) scopy(a->source, sizeof a->source, line + 7);
        else if (a && starts(line, "desired ")) parse_list(a->desired, line + 8);
        else if (a && starts(line, "randomized ")) parse_list(a->randomized, line + 11);
        else if (a && starts(line, "recovery ")) parse_list(a->recovery, line + 9);
        else if (a && starts(line, "dirty ")) a->dirty = line[6] == '1';
        else if (a && starts(line, "verified ")) {
            u64 v = 0;
            for (const char *q = line + 9; *q >= '0' && *q <= '9'; q++) v = v * 10 + (u64)(*q - '0');
            a->verified_at = v;
        }
        *end = saved;
        line = *end ? end + 1 : end;
    }
    libc_free(data);
    for (int i = 0; i < load_n; i++) s_acc[i] = s_load_acc[i];
    s_acc_n = load_n;
    s_layouts_on = layouts_on;
}
// re-read before a change (another client may have written its account since)
static void store_fresh() {
    s_store_loaded = false;
    store_load();
}
static void put_list(char *buf, int cap, const char *tag, const List &l) {
    scat(buf, cap, tag);
    char num[8];
    int n = l.n, k = 0;
    char rev[8];
    do { rev[k++] = (char)('0' + n % 10); n /= 10; } while (n);
    for (int i = 0; i < k; i++) num[i] = rev[k - 1 - i];
    num[k] = 0;
    scat(buf, cap, num);
    scat(buf, cap, " ");
    for (int i = 0; i < l.n; i++) {
        if (i) scat(buf, cap, ",");
        scat(buf, cap, l.s[i]);
    }
    scat(buf, cap, "\n");
}
static bool store_save() {
    static char buf[MAX_ACCOUNTS * 7000 + 64];
    buf[0] = 0;
    scat(buf, sizeof buf, "opsec 1\n");
    if (s_layouts_on) scat(buf, sizeof buf, "layouts 1\n");
    for (int i = 0; i < s_acc_n; i++) {
        const Account &a = s_acc[i];
        scat(buf, sizeof buf, "account "); scat(buf, sizeof buf, a.key); scat(buf, sizeof buf, "\n");
        if (a.name[0]) { scat(buf, sizeof buf, "name "); scat(buf, sizeof buf, a.name); scat(buf, sizeof buf, "\n"); }
        if (a.has_layout) put_list(buf, sizeof buf, "layout ", a.layout);
        scat(buf, sizeof buf, "source "); scat(buf, sizeof buf, a.source); scat(buf, sizeof buf, "\n");
        put_list(buf, sizeof buf, "desired ", a.desired);
        put_list(buf, sizeof buf, "randomized ", a.randomized);
        put_list(buf, sizeof buf, "recovery ", a.recovery);
        scat(buf, sizeof buf, a.dirty ? "dirty 1\n" : "dirty 0\n");
        char num[24];
        u64 v = a.verified_at;
        int k = 0;
        char rev[24];
        do { rev[k++] = (char)('0' + v % 10); v /= 10; } while (v);
        for (int j = 0; j < k; j++) num[j] = rev[k - 1 - j];
        num[k] = 0;
        scat(buf, sizeof buf, "verified "); scat(buf, sizeof buf, num); scat(buf, sizeof buf, "\n");
    }
    wchar_t *tmp, *dst;
    if (!store_path(&tmp, "opsec.txt.tmp")) return false;
    if (!store_path(&dst, "opsec.txt")) { free_path(&tmp); return false; }
    bool ok = write_text_file(&tmp, buf, true) == 0 && move_file(tmp, dst, 1 | 8) != 0;   // REPLACE_EXISTING | WRITE_THROUGH
    free_path(&tmp);
    free_path(&dst);
    return ok;
}
static Account *store_find(const char *key) {
    store_load();
    for (int i = 0; i < s_acc_n; i++) if (seq(s_acc[i].key, key)) return &s_acc[i];
    return 0;
}
// After a failed save (opsec.txt locked / read-only) the per-tick account sync backs off for STORE_RETRY_MS: no
// re-read and no write until then (a 20 Hz read + rename stutter otherwise). One-shot actions (Setup, Reset, Add,
// Remove) still try at once.
static const u64 STORE_RETRY_MS = 4000;
static u64 s_store_retry_at;
static bool store_waiting() { return now_ms() < s_store_retry_at; }
// persistOrRestorePrevious around one change
static bool store_commit(Account *a, const Account &prev, bool existed) {
    if (store_save()) {
        s_store_retry_at = 0;
        return true;
    }
    s_store_retry_at = now_ms() + STORE_RETRY_MS;
    if (existed) *a = prev;
    else s_acc_n--;
    return false;
}
static Account *store_get_or_add(const char *key, bool *existed) {
    Account *a = store_find(key);
    *existed = a != 0;
    if (a) return a;
    if (s_acc_n >= MAX_ACCOUNTS) return 0;
    a = &s_acc[s_acc_n++];
    __builtin_memset(a, 0, sizeof *a);
    scopy(a->key, sizeof a->key, key);
    return a;
}
// OpsecStore.tBxg: recovery snapshot before the first server change
static bool store_mark_dirty(const char *key, const List &original) {
    if (!key[0]) return false;
    store_fresh();
    bool existed;
    Account *a = store_get_or_add(key, &existed);
    if (!a) return false;
    Account prev = *a;
    a->dirty = true;
    a->recovery = original;
    return store_commit(a, prev, existed);
}
// OpsecStore.jeDf6: restored, clear the marker
static bool store_clear_dirty(const char *key) {
    store_fresh();
    Account *a = store_find(key);
    if (!a) return false;
    Account prev = *a;
    a->dirty = false;
    list_clear(a->recovery);
    return store_commit(a, prev, true);
}
// Reset: the account no longer has a randomized server layout, so the shop shows the live Quick Buy as it is
static bool store_forget(const char *key) {
    store_fresh();
    Account *a = store_find(key);
    if (!a) return true;
    Account prev = *a;
    a->source[0] = 0;
    list_clear(a->desired);
    list_clear(a->randomized);
    list_clear(a->recovery);
    a->dirty = false;
    a->verified_at = 0;
    return store_commit(a, prev, true);
}
static u64 wall_ms() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    u64 t = (u64)ft.hi << 32 | ft.lo;
    return t / 10000 - 11644473600000ull;
}
// OpsecStore.markAccountVerified
static bool store_mark_verified(const char *key, const char *source, const List &desired, const List &randomized) {
    if (!key[0]) return false;
    store_fresh();
    bool existed;
    Account *a = store_get_or_add(key, &existed);
    if (!a) return false;
    Account prev = *a;
    scopy(a->source, sizeof a->source, source);
    a->desired = desired;
    a->randomized = randomized;
    a->verified_at = wall_ms();
    a->dirty = false;
    list_clear(a->recovery);
    return store_commit(a, prev, existed);
}
// Accounts: save this account's true Quick Buy (adds the account); `name` "" keeps the stored one. `user`: a button
// press, tried even while the sync backs off
static bool store_set_layout(const char *key, const char *name, const List &layout, bool user = false) {
    if (!key[0] || (!user && store_waiting())) return false;
    store_fresh();
    bool existed;
    Account *a = store_get_or_add(key, &existed);
    if (!a) return false;
    Account prev = *a;
    bool was_on = s_layouts_on;
    a->layout = layout;
    canon_layout(a->layout);
    a->has_layout = true;
    if (name && name[0]) scopy(a->name, sizeof a->name, name);
    s_layouts_on = true;
    if (store_commit(a, prev, existed)) return true;
    s_layouts_on = was_on;
    return false;
}
// Accounts: remove an account's true Quick Buy. Its server-side state (verified layout, a pending recovery) stays, so
// the shop keeps showing the right items and an interrupted Setup can still be restored.
static bool store_remove_layout(const char *key) {
    store_fresh();
    Account *a = store_find(key);
    if (!a || !a->has_layout) return true;
    Account prev = *a;
    a->has_layout = false;
    list_clear(a->layout);
    return store_commit(a, prev, true);
}

// ------------------------------------------------------------------------------------------------------------
// QuickBuyEditCooldown
// ------------------------------------------------------------------------------------------------------------
struct EditCooldown {
    int window = (int)0x80000000;
    u64 until = 0;
    bool observed = false;
    void start(int w, u64 now) { window = w; until = now + 3000; observed = false; }
    bool active(int w, u64 now) const { return window == w && now <= until; }            // JcOu
    void mark_observed(int w, u64 now) { if (active(w, now)) observed = true; }
    bool synced(int w, u64 now) const { return active(w, now) && observed; }             // FvuiK
    void reset() { window = (int)0x80000000; until = 0; observed = false; }
};

// ------------------------------------------------------------------------------------------------------------
// Java
// ------------------------------------------------------------------------------------------------------------
struct J {
    Jvm *jvm;
    JNIEnv *env;
    const JNINativeInterface_ *t;
    JIds *ids;
    Ctx *ctx;
};
static inline bool exc(J &j) {
    if (j.t->ExceptionCheck(j.env)) {
        j.t->ExceptionClear(j.env);
        return true;
    }
    return false;
}
static inline void del(J &j, jobject o) { if (o) j.t->DeleteLocalRef(j.env, o); }

static bool s_looked_up, s_core_ok;
static jfieldID f_gui_left, f_gui_top, f_width, f_height, f_inventory_slots, f_window_id, f_open_container, f_server_ip,
    f_key_drop, f_keys_hotbar;
static jmethodID m_get_size, m_get_name, m_set_slot, m_sub_compound, m_has_key, m_get_string, m_display_name, m_tooltip,
    m_send_chat, m_close_screen, m_display_gui, m_server_data, m_single, m_player_info, m_response_time, m_get_scoreboard,
    m_objective_in_slot, m_sorted_scores, m_players_team, m_obj_display_name, m_score_name, m_format_name, m_coll_to_array,
    m_process_packet, m_get_session, m_session_id, m_session_name;
static jclass c_container, c_container_chest, c_server_data, c_scoreboard, c_objective, c_score, c_collection, c_player_sp, c_packet,
    c_session;
static jobject g_str_extra, g_str_dbname;

static jobject global_string(J &j, const char *s) {
    jobject local = j.t->NewStringUTF(j.env, s);
    if (exc(j) || !local) return 0;
    jobject g = j.t->NewGlobalRef(j.env, local);
    del(j, local);
    return g;
}

static void lookup(J &j) {
    if (s_looked_up) return;
    s_looked_up = true;
    Jvm *jvm = j.jvm;
    JIds *ids = j.ids;
    jfieldID fid;
    jmethodID mid;
    jclass cls;
#define OP_FIELD(dst, owner, n0, n1, n2, s0, s1) fid = 0; dst = ext_field(jvm, &fid, owner, {n0, n1, n2}, {s0, s1, s1}, false)
#define OP_METHOD(dst, owner, n0, n1, n2, s0, s1, st) mid = 0; dst = ext_method(jvm, &mid, owner, {n0, n1, n2}, {s0, s1, s1}, st)
#define OP_CLASS(dst, n0, n1) cls = 0; dst = ext_class(jvm, &cls, {n0, n1, n1})
    OP_FIELD(f_gui_left, ids->GuiContainer, "i", "guiLeft", "field_147003_i", "I", "I");
    OP_FIELD(f_gui_top, ids->GuiContainer, "r", "guiTop", "field_147009_r", "I", "I");
    OP_FIELD(f_width, ids->GuiScreen, "l", "width", "field_146294_l", "I", "I");
    OP_FIELD(f_height, ids->GuiScreen, "m", "height", "field_146295_m", "I", "I");
    OP_FIELD(f_inventory_slots, ids->GuiContainer, "h", "inventorySlots", "field_147002_h", "Lxi;", "Lnet/minecraft/inventory/Container;");
    OP_CLASS(c_container, "xi", "net/minecraft/inventory/Container");
    OP_CLASS(c_container_chest, "xo", "net/minecraft/inventory/ContainerChest");
    OP_FIELD(f_window_id, c_container, "d", "windowId", "field_75152_c", "I", "I");
    OP_FIELD(f_open_container, ids->EntityPlayer, "bk", "openContainer", "field_71070_bA", "Lxi;", "Lnet/minecraft/inventory/Container;");
    OP_METHOD(m_get_size, ids->IInventory, "o_", "getSizeInventory", "func_70302_i_", "()I", "()I", false);
    OP_METHOD(m_get_name, ids->IInventory, "e_", "getName", "func_70005_c_", "()Ljava/lang/String;", "()Ljava/lang/String;", false);
    OP_METHOD(m_set_slot, ids->IInventory, "a", "setInventorySlotContents", "func_70299_a", "(ILzx;)V", "(ILnet/minecraft/item/ItemStack;)V", false);
    OP_METHOD(m_sub_compound, ids->ItemStack, "a", "getSubCompound", "func_179543_a", "(Ljava/lang/String;Z)Ldn;",
              "(Ljava/lang/String;Z)Lnet/minecraft/nbt/NBTTagCompound;", false);
    OP_METHOD(m_has_key, ids->NBTTagCompound, "b", "hasKey", "func_150297_b", "(Ljava/lang/String;I)Z", "(Ljava/lang/String;I)Z", false);
    OP_METHOD(m_get_string, ids->NBTTagCompound, "j", "getString", "func_74779_i", "(Ljava/lang/String;)Ljava/lang/String;",
              "(Ljava/lang/String;)Ljava/lang/String;", false);
    OP_METHOD(m_display_name, ids->ItemStack, "q", "getDisplayName", "func_82833_r", "()Ljava/lang/String;", "()Ljava/lang/String;", false);
    OP_METHOD(m_tooltip, ids->ItemStack, "a", "getTooltip", "func_82840_a", "(Lwn;Z)Ljava/util/List;",
              "(Lnet/minecraft/entity/player/EntityPlayer;Z)Ljava/util/List;", false);
    OP_CLASS(c_player_sp, "bew", "net/minecraft/client/entity/EntityPlayerSP");
    OP_METHOD(m_send_chat, c_player_sp, "e", "sendChatMessage", "func_71165_d", "(Ljava/lang/String;)V", "(Ljava/lang/String;)V", false);
    OP_METHOD(m_close_screen, c_player_sp, "n", "closeScreen", "func_71053_j", "()V", "()V", false);
    OP_METHOD(m_display_gui, ids->Minecraft, "a", "displayGuiScreen", "func_147108_a", "(Laxu;)V", "(Lnet/minecraft/client/gui/GuiScreen;)V", false);
    OP_METHOD(m_server_data, ids->Minecraft, "D", "getCurrentServerData", "func_147104_D", "()Lbde;",
              "()Lnet/minecraft/client/multiplayer/ServerData;", false);
    OP_METHOD(m_single, ids->Minecraft, "F", "isSingleplayer", "func_71356_B", "()Z", "()Z", false);
    OP_CLASS(c_server_data, "bde", "net/minecraft/client/multiplayer/ServerData");
    OP_FIELD(f_server_ip, c_server_data, "b", "serverIP", "field_78845_b", "Ljava/lang/String;", "Ljava/lang/String;");
    OP_METHOD(m_player_info, ids->NetHandlerPlayClient, "a", "getPlayerInfo", "func_175102_a", "(Ljava/util/UUID;)Lbdc;",
              "(Ljava/util/UUID;)Lnet/minecraft/client/network/NetworkPlayerInfo;", false);
    OP_METHOD(m_response_time, ids->NetworkPlayerInfo, "c", "getResponseTime", "func_178853_c", "()I", "()I", false);
    OP_FIELD(f_key_drop, ids->GameSettings, "ah", "keyBindDrop", "field_74316_C", "Lavb;", "Lnet/minecraft/client/settings/KeyBinding;");
    OP_FIELD(f_keys_hotbar, ids->GameSettings, "aw", "keyBindsHotbar", "field_151456_ac", "[Lavb;", "[Lnet/minecraft/client/settings/KeyBinding;");
    // sidebar (ScoreboardUtils.dj854), as Shop Helper reads it
    OP_METHOD(m_get_scoreboard, ids->World, "Z", "getScoreboard", "func_96441_U", "()Lauo;", "()Lnet/minecraft/scoreboard/Scoreboard;", false);
    OP_CLASS(c_scoreboard, "auo", "net/minecraft/scoreboard/Scoreboard");
    OP_CLASS(c_objective, "auk", "net/minecraft/scoreboard/ScoreObjective");
    OP_CLASS(c_score, "aum", "net/minecraft/scoreboard/Score");
    OP_METHOD(m_objective_in_slot, c_scoreboard, "a", "getObjectiveInDisplaySlot", "func_96539_a", "(I)Lauk;",
              "(I)Lnet/minecraft/scoreboard/ScoreObjective;", false);
    OP_METHOD(m_sorted_scores, c_scoreboard, "i", "getSortedScores", "func_96534_i", "(Lauk;)Ljava/util/Collection;",
              "(Lnet/minecraft/scoreboard/ScoreObjective;)Ljava/util/Collection;", false);
    OP_METHOD(m_players_team, c_scoreboard, "h", "getPlayersTeam", "func_96509_i", "(Ljava/lang/String;)Laul;",
              "(Ljava/lang/String;)Lnet/minecraft/scoreboard/ScorePlayerTeam;", false);
    OP_METHOD(m_obj_display_name, c_objective, "d", "getDisplayName", "func_96678_d", "()Ljava/lang/String;", "()Ljava/lang/String;", false);
    OP_METHOD(m_score_name, c_score, "e", "getPlayerName", "func_96653_e", "()Ljava/lang/String;", "()Ljava/lang/String;", false);
    OP_METHOD(m_format_name, ids->ScorePlayerTeam, "a", "formatPlayerName", "func_96667_a", "(Lauq;Ljava/lang/String;)Ljava/lang/String;",
              "(Lnet/minecraft/scoreboard/Team;Ljava/lang/String;)Ljava/lang/String;", true);
    OP_CLASS(c_collection, "java/util/Collection", "java/util/Collection");
    OP_METHOD(m_coll_to_array, c_collection, "toArray", "toArray", "toArray", "()[Ljava/lang/Object;", "()[Ljava/lang/Object;", false);
    // Anti Ping Identify: a held S00PacketKeepAlive is answered later with Packet.processPacket(netHandler), as Stasis
    OP_CLASS(c_packet, "ff", "net/minecraft/network/Packet");
    OP_METHOD(m_process_packet, c_packet, "a", "processPacket", "func_148833_a", "(Lep;)V", "(Lnet/minecraft/network/INetHandler;)V",
              false);
    // per-account Quick Buy: the logged-in account (Minecraft.getSession -> Session.getPlayerID / getUsername)
    OP_METHOD(m_get_session, ids->Minecraft, "L", "getSession", "func_110432_I", "()Lavm;", "()Lnet/minecraft/util/Session;", false);
    OP_CLASS(c_session, "avm", "net/minecraft/util/Session");
    OP_METHOD(m_session_id, c_session, "b", "getPlayerID", "func_148255_b", "()Ljava/lang/String;", "()Ljava/lang/String;", false);
    OP_METHOD(m_session_name, c_session, "c", "getUsername", "func_111285_a", "()Ljava/lang/String;", "()Ljava/lang/String;", false);
#undef OP_FIELD
#undef OP_METHOD
#undef OP_CLASS
    exc(j);
    g_str_extra = global_string(j, "ExtraAttributes");
    g_str_dbname = global_string(j, "databaseName");
    s_core_ok = ids->Minecraft_currentScreen && ids->GuiChest && ids->GuiChest_lowerChestInventory && ids->IInventory_getStackInSlot &&
                ids->ItemStack_getItem && ids->Item_getIdFromItem && ids->GuiContainer_handleMouseClick && ids->List_size && ids->List_get &&
                f_gui_left && f_gui_top && f_width && f_height && f_inventory_slots && f_window_id && f_open_container && c_container_chest &&
                m_get_size && m_get_name && m_set_slot && m_sub_compound && m_has_key && m_get_string && m_display_name && m_tooltip &&
                ids->ItemStack_hasDisplayName && g_str_extra && g_str_dbname &&
                // owners of the lookups above and ids used without a check below (0 on a client = JVM crash)
                ids->GuiContainer && ids->GuiScreen && ids->IInventory && ids->EntityPlayer && ids->Item && ids->ItemStack &&
                ids->NBTTagCompound && c_container;
}

static bool begin(J &j, Ctx *ctx, int frame) {
    if (!ctx || !ctx->jvm || !ctx->minecraft) return false;
    j.jvm = (Jvm *)ctx->jvm;
    if (!j.jvm->ids || !j.jvm->env) return false;
    j.env = j.jvm->env;
    j.t = slinky_jni(j.env);
    j.ids = j.jvm->ids;
    j.ctx = ctx;
    if (!j.t || j.ids->variant == 0) return false;   // 1.8.9 names only
    if (j.t->PushLocalFrame(j.env, frame) < 0) {
        exc(j);
        return false;
    }
    lookup(j);
    if (!s_core_ok) {
        j.t->PopLocalFrame(j.env, 0);
        return false;
    }
    return true;
}
static void end(J &j) {
    exc(j);
    j.t->PopLocalFrame(j.env, 0);
}
static inline bool in_world(J &j) { return j.ctx->player && j.ctx->world; }   // ClientUtils.isInWorld

// a Java string as UTF-16 units -> ASCII text. clean = ClientUtils.AOAtn (StringUtils.stripControlCodes, then only
// characters 21..126); raw keeps "§x" and maps other non-ASCII to '?'.
static int read_string(J &j, jobject s, char *out, int cap, bool clean) {
    out[0] = 0;
    if (!s) return 0;
    jsize n = j.t->GetStringLength(j.env, (jstring)s);
    if (exc(j) || n <= 0) return 0;
    jchar buf[256];
    if (n > 256) n = 256;
    j.t->GetStringRegion(j.env, (jstring)s, 0, n, buf);
    if (exc(j)) return 0;
    int k = 0;
    for (int i = 0; i < n && k < cap - 1; i++) {
        jchar c = buf[i];
        if (clean) {
            if (c == 0xa7 && i + 1 < n) {
                jchar d = buf[i + 1];
                if (d >= 'A' && d <= 'Z') d = (jchar)(d - 'A' + 'a');
                if ((d >= '0' && d <= '9') || (d >= 'a' && d <= 'f') || (d >= 'k' && d <= 'o') || d == 'r') { i++; continue; }
            }
            if (c > 20 && c < 127) out[k++] = (char)c;
        } else {
            out[k++] = c == 0xa7 ? (char)0xa7 : (c < 127 ? (char)c : '?');
        }
    }
    out[k] = 0;
    return k;
}

static int item_id_of(J &j, jobject stack) {
    if (!stack) return 0;
    jobject item = j.t->CallObjectMethod(j.env, stack, j.ids->ItemStack_getItem);
    if (exc(j) || !item) return 0;
    int id = j.t->CallStaticIntMethod(j.env, j.ids->Item, j.ids->Item_getIdFromItem, item);
    if (exc(j)) id = 0;
    del(j, item);
    return id;
}
// ItemNames.getSkyblockId: ExtraAttributes.databaseName, normalised ("" when absent)
static void skyblock_id(J &j, jobject stack, char *out) {
    out[0] = 0;
    if (!stack) return;
    jobject extra = j.t->CallObjectMethod(j.env, stack, m_sub_compound, g_str_extra, (jboolean)0);
    if (exc(j) || !extra) return;
    jboolean has = j.t->CallBooleanMethod(j.env, extra, m_has_key, g_str_dbname, 8);
    if (!exc(j) && has) {
        jobject s = j.t->CallObjectMethod(j.env, extra, m_get_string, g_str_dbname);
        if (!exc(j) && s) {
            char raw[NAME_CAP];
            read_string(j, s, raw, NAME_CAP, false);
            normalize(out, raw);
        }
        del(j, s);
    }
    del(j, extra);
}
// ItemNames.getCleanDisplayName
static void clean_display_name(J &j, jobject stack, char *out, int cap) {
    out[0] = 0;
    if (!stack) return;
    jboolean has = j.t->CallBooleanMethod(j.env, stack, j.ids->ItemStack_hasDisplayName);
    if (exc(j) || !has) return;
    jobject s = j.t->CallObjectMethod(j.env, stack, m_display_name);
    if (!exc(j) && s) read_string(j, s, out, cap, true);
    del(j, s);
    trim_in_place(out);
}
// ItemNames.matchesToolName (stack != null and ToolNames on AOAtn(getDisplayName()))
static bool stack_matches_tool(J &j, jobject stack, const char *expected) {
    if (!stack) return false;
    jobject s = j.t->CallObjectMethod(j.env, stack, m_display_name);
    char name[128];
    name[0] = 0;
    if (!exc(j) && s) read_string(j, s, name, sizeof name, true);
    del(j, s);
    return matches_tool_name(name, expected);
}
// ItemNames.tooltipContains (needle lower case)
static bool tooltip_contains(J &j, jobject stack, const char *needle) {
    if (!stack || !needle[0]) return false;
    bool found = false;
    if (j.t->PushLocalFrame(j.env, 32) < 0) { exc(j); return false; }
    jobject list = j.t->CallObjectMethod(j.env, stack, m_tooltip, (jobject)j.ctx->player, (jboolean)0);
    if (!exc(j) && list) {
        int n = j.t->CallIntMethod(j.env, list, j.ids->List_size);
        if (exc(j)) n = 0;
        if (n > 64) n = 64;
        for (int i = 0; i < n && !found; i++) {
            jobject line = j.t->CallObjectMethod(j.env, list, j.ids->List_get, i);
            if (exc(j)) break;
            char text[256];
            read_string(j, line, text, sizeof text, true);
            for (int k = 0; text[k]; k++) text[k] = lower(text[k]);
            if (contains(text, needle)) found = true;
            del(j, line);
        }
    }
    exc(j);
    j.t->PopLocalFrame(j.env, 0);
    return found;
}

// ------------------------------------------------------------------------------------------------------------
// the open chest (mc.currentScreen instanceof GuiChest && thePlayer.openContainer instanceof ContainerChest)
// ------------------------------------------------------------------------------------------------------------
struct Chest { jobject screen, lower, container; int window_id, size; };
static bool open_chest(J &j, Chest &c) {
    c = Chest{};
    if (!in_world(j)) return false;
    jobject screen = j.t->GetObjectField(j.env, (jobject)j.ctx->minecraft, j.ids->Minecraft_currentScreen);
    if (exc(j) || !screen) return false;
    if (!j.t->IsInstanceOf(j.env, screen, j.ids->GuiChest) || exc(j)) return false;
    jobject cont = j.t->GetObjectField(j.env, (jobject)j.ctx->player, f_open_container);
    if (exc(j) || !cont || !j.t->IsInstanceOf(j.env, cont, c_container_chest) || exc(j)) return false;
    jobject lower = j.t->GetObjectField(j.env, screen, j.ids->GuiChest_lowerChestInventory);
    if (exc(j) || !lower) return false;
    int size = j.t->CallIntMethod(j.env, lower, m_get_size);
    int wid = j.t->GetIntField(j.env, cont, f_window_id);
    if (exc(j) || size <= 0 || size > 90) return false;
    c.screen = screen;
    c.lower = lower;
    c.container = cont;
    c.window_id = wid;
    c.size = size;
    return true;
}
static jobject stack_at(J &j, const Chest &c, int slot) {
    if (slot < 0 || slot >= c.size) return 0;
    jobject s = j.t->CallObjectMethod(j.env, c.lower, j.ids->IInventory_getStackInSlot, slot);
    if (exc(j)) return 0;
    return s;
}
// InventoryPlayer.itemStack (the stack on the mouse cursor) is null; true when it cannot be read
static bool cursor_empty(J &j) {
    if (!j.ctx->player || !j.ids->EntityPlayer_inventory || !j.ids->InventoryPlayer_itemStack) return true;
    jobject inv = j.t->GetObjectField(j.env, (jobject)j.ctx->player, j.ids->EntityPlayer_inventory);
    if (exc(j) || !inv) return true;
    jobject held = j.t->GetObjectField(j.env, inv, j.ids->InventoryPlayer_itemStack);
    bool empty = exc(j) || !held;
    del(j, held);
    del(j, inv);
    return empty;
}
static bool open_container_is_inventory(J &j) {
    if (!j.ctx->player || !j.ids->EntityPlayer_inventoryContainer) return false;
    jobject cont = j.t->GetObjectField(j.env, (jobject)j.ctx->player, f_open_container);
    jobject inv = j.t->GetObjectField(j.env, (jobject)j.ctx->player, j.ids->EntityPlayer_inventoryContainer);
    bool same = !exc(j) && j.t->IsSameObject(j.env, cont, inv);
    del(j, cont);
    del(j, inv);
    return same;
}

// ------------------------------------------------------------------------------------------------------------
// QuickBuyGridUtils / QuickBuySlotReader
// ------------------------------------------------------------------------------------------------------------
struct Grid { int n; int slot[SLOTS]; };
// computeGridSlotIndices: rows 2..4, columns 2..8 of a chest larger than 43 slots
static void compute_grid(Grid &g, int size) {
    g.n = 0;
    if (size <= 43) return;
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 7; c++) g.slot[g.n++] = 19 + r * 9 + c;
}
// findQuickBuyGridSlots: slots whose tooltip says "this is a quick buy slot", accepted only as 3 rows of 7, 9 apart
static void find_grid(J &j, const Chest *c, Grid &g) {
    g.n = 0;
    if (!c) return;
    int found[96], n = 0;
    for (int s = 0; s < c->size && s < 96; s++) {
        if (j.t->PushLocalFrame(j.env, 16) < 0) { exc(j); return; }
        jobject st = stack_at(j, *c, s);
        bool yes = tooltip_contains(j, st, "this is a quick buy slot");
        j.t->PopLocalFrame(j.env, 0);
        if (yes) found[n++] = s;
    }
    if (n != SLOTS) return;
    for (int r = 0; r < 3; r++) {
        int first = found[r * 7];
        for (int k = 0; k < 7; k++) if (found[r * 7 + k] != first + k) return;
        if (r > 0 && first != found[(r - 1) * 7] + 9) return;
    }
    for (int i = 0; i < SLOTS; i++) g.slot[i] = found[i];
    g.n = SLOTS;
}
// readItemNamesAt (21 slots, "" for non-shop items)
static void read_names_at(J &j, const Chest *c, const Grid &g, List &out) {
    list_clear(out);
    if (!c || g.n != SLOTS) return;
    for (int i = 0; i < SLOTS; i++) {
        if (g.slot[i] < 0 || g.slot[i] >= c->size) { list_clear(out); return; }
        if (j.t->PushLocalFrame(j.env, 16) < 0) { exc(j); list_clear(out); return; }
        char id[NAME_CAP];
        skyblock_id(j, stack_at(j, *c, g.slot[i]), id);
        j.t->PopLocalFrame(j.env, 0);
        list_add(out, id);
    }
}
// readLayoutItemNames: ids, a tool upgraded in place counts as the expected name; any empty -> empty list
static void read_layout_names(J &j, const Chest *c, const Grid &g, const List &expected, List &out) {
    list_clear(out);
    if (!c || g.n != expected.n) return;
    for (int i = 0; i < g.n; i++) {
        if (g.slot[i] < 0 || g.slot[i] >= c->size) { list_clear(out); return; }
        if (j.t->PushLocalFrame(j.env, 16) < 0) { exc(j); list_clear(out); return; }
        jobject st = stack_at(j, *c, g.slot[i]);
        char id[NAME_CAP], exp[NAME_CAP];
        skyblock_id(j, st, id);
        normalize(exp, expected.s[i]);
        if (!seq(exp, id) && stack_matches_tool(j, st, exp)) scopy(id, NAME_CAP, exp);
        j.t->PopLocalFrame(j.env, 0);
        if (!id[0]) { list_clear(out); return; }
        list_add(out, id);
    }
}
// isSlotItemMatchingName
static bool slot_matches(const List &names, int i, const char *name) {
    if (i < 0 || i >= names.n) return false;
    char a[NAME_CAP], b[NAME_CAP];
    normalize(a, name);
    normalize(b, names.s[i]);
    return seq(a, b);
}

// ------------------------------------------------------------------------------------------------------------
// chat (ClientUtils.sendJadeMessage), commands, screens
// ------------------------------------------------------------------------------------------------------------
static void chat(J &j, const char *amp) {
    if (!j.ctx->player) return;
    char buf[512];
    int n = 0;
    for (const char *p = amp; *p && n < (int)sizeof buf - 3; p++) {
        if (*p == '&' && p[1]) {
            buf[n++] = (char)0xc2;
            buf[n++] = (char)0xa7;
        } else {
            buf[n++] = *p;
        }
    }
    buf[n] = 0;
    slinky_chat_print(j.jvm, buf);   // dachshund prefix (src/logic/chat_prefix.cpp)
}
static void send_chat(J &j, const char *text) {
    if (!m_send_chat || !j.ctx->player) return;
    jobject s = j.t->NewStringUTF(j.env, text);
    if (!exc(j) && s) j.t->CallVoidMethod(j.env, (jobject)j.ctx->player, m_send_chat, s);
    exc(j);
    del(j, s);
}
static void display_null(J &j) {
    if (m_display_gui) j.t->CallVoidMethod(j.env, (jobject)j.ctx->minecraft, m_display_gui, (jobject)0);
    exc(j);
}
// QuickBuySetup.Oljt: close an open container, else display no screen
static void close_screen(J &j) {
    if (in_world(j) && !open_container_is_inventory(j) && m_close_screen) {
        j.t->CallVoidMethod(j.env, (jobject)j.ctx->player, m_close_screen);
        exc(j);
    } else {
        display_null(j);
    }
}
// UUID of the local player, 32 lower-case hex digits (OpsecStore.hdGtt)
static void entity_uuid_key(J &j, char *out) {
    out[0] = 0;
    if (!in_world(j) || !j.ids->Entity_uniqueId || !j.ids->UUID_getMostSignificantBits || !j.ids->UUID_getLeastSignificantBits) return;
    jobject uuid = j.t->GetObjectField(j.env, (jobject)j.ctx->player, j.ids->Entity_uniqueId);
    if (exc(j) || !uuid) return;
    jlong hi = j.t->CallLongMethod(j.env, uuid, j.ids->UUID_getMostSignificantBits);
    jlong lo = j.t->CallLongMethod(j.env, uuid, j.ids->UUID_getLeastSignificantBits);
    del(j, uuid);
    if (exc(j)) return;
    static const char *hex = "0123456789abcdef";
    for (int i = 0; i < 16; i++) out[i] = hex[((u64)hi >> (60 - 4 * i)) & 15];
    for (int i = 0; i < 16; i++) out[16 + i] = hex[((u64)lo >> (60 - 4 * i)) & 15];
    out[32] = 0;
}
// The logged-in account: the store key (OpsecStore, one block per account) and the name shown under Accounts.
// key = the session UUID (32 lower-case hex digits, the same value as the player entity's UUID the store was keyed by
// before), else "name:" + the lower-case username (offline / unreadable UUID), else the entity UUID. The username comes
// first among the fallbacks so the key cannot flip between the menu (no entity) and a world.
static const int ACCT_NAME_CAP = 20;
static void account_ident(J &j, char *key, char *name) {
    key[0] = 0;
    if (name) name[0] = 0;
    char id[64], user[ACCT_NAME_CAP];
    id[0] = user[0] = 0;
    if (m_get_session && m_session_id && m_session_name) {
        jobject ses = j.t->CallObjectMethod(j.env, (jobject)j.ctx->minecraft, m_get_session);
        if (!exc(j) && ses) {
            jobject s = j.t->CallObjectMethod(j.env, ses, m_session_id);
            if (!exc(j) && s) read_string(j, s, id, sizeof id, false);
            del(j, s);
            s = j.t->CallObjectMethod(j.env, ses, m_session_name);
            if (!exc(j) && s) read_string(j, s, user, sizeof user, false);
            del(j, s);
        }
        del(j, ses);
    }
    // session UUID, dashes dropped
    char hex[33];
    int n = 0;
    bool ok = true;
    for (const char *p = id; *p && ok; p++) {
        char c = lower(*p);
        if (c == '-') continue;
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')) || n >= 32) ok = false;
        else hex[n++] = c;
    }
    hex[n] = 0;
    bool user_ok = user[0] != 0;
    for (const char *p = user; *p; p++) {
        char c = *p;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) user_ok = false;
    }
    if (ok && n == 32) {
        scopy(key, 33, hex);
    } else if (user_ok) {
        scopy(key, 33, "name:");
        int k = slen(key);
        for (const char *p = user; *p && k < 32; p++) key[k++] = lower(*p);
        key[k] = 0;
    } else {
        entity_uuid_key(j, key);
    }
    if (name && user_ok) scopy(name, ACCT_NAME_CAP, user);
}
static void player_key(J &j, char *out) { account_ident(j, out, nullptr); }
static jobject net_handler(J &j) {
    if (!j.ids->Minecraft_getNetHandler) return 0;
    jobject nh = j.t->CallObjectMethod(j.env, (jobject)j.ctx->minecraft, j.ids->Minecraft_getNetHandler);
    if (exc(j)) return 0;
    return nh;
}
// Opsec.getOwnPing: NetworkPlayerInfo.getResponseTime of the local player
static long long own_ping(J &j) {
    if (!in_world(j) || !m_player_info || !m_response_time || !j.ids->Entity_uniqueId || !j.ids->NetHandlerPlayClient) return 0;
    jobject nh = net_handler(j);
    if (!nh) return 0;
    jobject uuid = j.t->GetObjectField(j.env, (jobject)j.ctx->player, j.ids->Entity_uniqueId);
    jobject info = (!exc(j) && uuid) ? j.t->CallObjectMethod(j.env, nh, m_player_info, uuid) : 0;
    long long ping = 0;
    if (!exc(j) && info) {
        int r = j.t->CallIntMethod(j.env, info, m_response_time);
        if (!exc(j)) ping = r > 0 ? r : 0;
    }
    del(j, info);
    del(j, uuid);
    del(j, nh);
    return ping;
}
// GameStateUtils.isOnHypixel
static bool on_hypixel(J &j) {
    if (!m_server_data || !m_single || !f_server_ip) return false;
    jboolean single = j.t->CallBooleanMethod(j.env, (jobject)j.ctx->minecraft, m_single);
    if (exc(j) || single) return false;
    jobject sd = j.t->CallObjectMethod(j.env, (jobject)j.ctx->minecraft, m_server_data);
    if (exc(j) || !sd) return false;
    jobject ip = j.t->GetObjectField(j.env, sd, f_server_ip);
    char text[128];
    text[0] = 0;
    if (!exc(j) && ip) read_string(j, ip, text, sizeof text, false);
    del(j, ip);
    del(j, sd);
    return contains(text, "hypixel.net");
}

// ------------------------------------------------------------------------------------------------------------
// sidebar: ScoreboardUtils.dj854 lines (title first, then rows top to bottom), each IwugSbg-cleaned
// ------------------------------------------------------------------------------------------------------------
struct Sidebar { int n; char line[16][96]; };
static void read_sidebar(J &j, Sidebar &sb) {
    sb.n = 0;
    if (!in_world(j) || !m_get_scoreboard || !m_objective_in_slot || !m_sorted_scores || !m_score_name || !m_players_team ||
        !m_format_name || !m_obj_display_name || !m_coll_to_array || !j.ids->ScorePlayerTeam)
        return;
    if (j.t->PushLocalFrame(j.env, 128) < 0) { exc(j); return; }
    jobject board = j.t->CallObjectMethod(j.env, (jobject)j.ctx->world, m_get_scoreboard);
    jobject obj = (!exc(j) && board) ? j.t->CallObjectMethod(j.env, board, m_objective_in_slot, 1) : 0;
    if (!exc(j) && obj) {
        jobject coll = j.t->CallObjectMethod(j.env, board, m_sorted_scores, obj);
        jobjectArray arr = (!exc(j) && coll) ? (jobjectArray)j.t->CallObjectMethod(j.env, coll, m_coll_to_array) : 0;
        jsize n = (!exc(j) && arr) ? j.t->GetArrayLength(j.env, arr) : 0;
        if (exc(j) || n < 0) n = 0;
        if (n > 256) n = 256;
        // keep names not starting with '#', the last 15 of them (ascending score order)
        static char rows[256][96];
        int kept = 0;
        for (jsize i = 0; i < n; i++) {
            jobject score = j.t->GetObjectArrayElement(j.env, arr, i);
            if (exc(j) || !score) continue;
            jobject name = j.t->CallObjectMethod(j.env, score, m_score_name);
            char raw[96];
            raw[0] = 0;
            if (!exc(j) && name) read_string(j, name, raw, sizeof raw, false);
            if (name && raw[0] != '#') {
                jobject team = j.t->CallObjectMethod(j.env, board, m_players_team, name);
                jobject row = !exc(j) ? j.t->CallStaticObjectMethod(j.env, j.ids->ScorePlayerTeam, m_format_name, team, name) : 0;
                rows[kept][0] = 0;
                if (!exc(j) && row) read_string(j, row, rows[kept], 96, true);
                kept++;
                del(j, row);
                del(j, team);
            }
            del(j, name);
            del(j, score);
        }
        int from = kept > 15 ? kept - 15 : 0;
        if (kept > 0) {
            jobject title = j.t->CallObjectMethod(j.env, obj, m_obj_display_name);
            sb.line[0][0] = 0;
            if (!exc(j) && title) read_string(j, title, sb.line[0], 96, true);
            sb.n = 1;
            for (int i = kept - 1; i >= from && sb.n < 16; i--) scopy(sb.line[sb.n++], 96, rows[i]);
        }
    }
    exc(j);
    j.t->PopLocalFrame(j.env, 0);
}
static bool sidebar_title(J &j, char *out, int cap) {   // the sidebar objective's display name (cleaned)
    out[0] = 0;
    if (!in_world(j) || !m_get_scoreboard || !m_objective_in_slot || !m_obj_display_name) return false;
    jobject board = j.t->CallObjectMethod(j.env, (jobject)j.ctx->world, m_get_scoreboard);
    jobject obj = (!exc(j) && board) ? j.t->CallObjectMethod(j.env, board, m_objective_in_slot, 1) : 0;
    jobject title = (!exc(j) && obj) ? j.t->CallObjectMethod(j.env, obj, m_obj_display_name) : 0;
    bool ok = !exc(j) && title;
    if (ok) read_string(j, title, out, cap, true);
    del(j, title);
    del(j, obj);
    del(j, board);
    return ok;
}
// ScoreboardUtils.getBedWarsBoardType: 0 lobby, 1 waiting, 2 game, -1 other
static int board_type(J &j) {
    char title[96];
    if (!sidebar_title(j, title, sizeof title) || !contains(title, "BED WARS")) return -1;
    static Sidebar sb;
    read_sidebar(j, sb);
    for (int i = 0; i < sb.n; i++) {
        const char *s = sb.line[i];
        // String.split("  "): more than one part when something non-empty follows the first double space
        const char *d = 0;
        for (const char *p = s; *p; p++) if (p[0] == ' ' && p[1] == ' ') { d = p; break; }
        bool multi = false;
        const char *second = 0;
        if (d) {
            for (const char *p = d + 2; *p; p++) if (*p != ' ') { multi = true; break; }
            // a run of spaces after the delimiter still splits on each "  "; parts[1] starts right after the first one
            second = d + 2;
        }
        if (!multi) {
            if (seq(s, "Waiting...") || starts(s, "Starting in")) return 1;
            if (starts(s, "R Red:") || starts(s, "B Blue:")) return 2;
            continue;
        }
        if (second && second[0] == 'L') return 0;
    }
    return -1;
}
// ScoreboardUtils.ATIk (practice / replay)
static bool practice_or_replay(J &j) {
    char title[96];
    if (!sidebar_title(j, title, sizeof title)) return false;
    return contains(title, "BED WARS PRACTICE") || contains(title, "REPLAY");
}

// ------------------------------------------------------------------------------------------------------------
// module state
// ------------------------------------------------------------------------------------------------------------
static inline bool module_on() { return opsec_module.enabled == 1; }
static inline bool clickgui_open() { return ptr_to_gui_module_descriptor && ptr_to_gui_module_descriptor[0x14] != 0; }

static int s_board = -1;                 // getBedWarsBoardType, refreshed every tick
static volatile bool s_in_lobby;         // Opsec.inBedwarsLobby
static volatile bool s_gate;             // Opsec.GNCBpp != null (the packet gate is registered)
static volatile int s_boost_ms;
static int s_warned_window = (int)0x80000000;   // XkYyfU
static int s_last_window = (int)0x80000000;     // lastWindowId
static u64 s_window_opened;                      // windowOpenedAtMillis
static EditCooldown s_cooldown;
static long long s_ping;                         // own ping, refreshed every tick

static void send_failure(J &j, const char *msg);
static void on_setup_verified(J &j);
static void drop_snapshot(J *j);
static void open_review(J &j, const List &layout, const char *msg);
static void write_editor(J &j, const List &layout, const char *msg, bool close);
static long long boost_now() { return s_gate ? (s_boost_ms > 0 ? s_boost_ms : 0) : 0; }   // Opsec.KZsT

// ------------------------------------------------------------------------------------------------------------
// QuickBuySetup
// ------------------------------------------------------------------------------------------------------------
enum SetupState {
    IDLE, WAIT_SETTINGS, WAIT_BEDWARS_SETTINGS, WAIT_INITIAL_GRID, WAIT_PREFLIGHT_CATALOGUE, CRAWL_CATALOGUE, WAIT_PREFLIGHT_GRID,
    PLACE_AT_GRID, WAIT_PLACE_CATALOGUE, NAVIGATE_CATALOGUE, WAIT_PLACED_GRID, WAIT_FINAL_CATALOGUE, WAIT_FINAL_GRID
};
static const char *const STATE_LABEL[] = {
    "idle", "waiting for Settings", "opening Bed Wars Settings", "opening Edit Quick Buy", "opening the item catalogue",
    "indexing the item catalogue", "returning to the editor", "selecting a destination", "opening a destination catalogue",
    "navigating the item catalogue", "verifying a replacement", "reopening the catalogue for final verification",
    "verifying the complete Quick Buy layout",
};
static const int ITEM_NETHER_STAR = 399;

struct Setup {
    SetupState state = IDLE;
    char target_name[32] = {};
    List desired{}, preview{}, target{}, original{};
    Grid grid{};
    Catalogue catalogue{};
    u64 deadline = 0, next_click = 0, confirm_at = 0;
    bool awaiting = false;
    int clicked_window = 0;
    u64 clicked_sig = 0;
    // the container as last seen while awaiting a click's answer: the answer counts once it stopped changing
    int seen_window = 0;
    u64 seen_sig = 0, seen_at = 0;
    u64 miss_at = 0;   // first time this state's item / replacement was not there (grace before "not found")
    int catalogue_page = 0, slot_index = 0, pages_left = 0;
    bool created = false, restoring = false, reopen_after_restore = false;
    bool reset_only = false;   // the Reset button: write the editor layout back, leave no randomized setup behind
    bool scan_mode = false;    // the item was not in the pre-crawled catalogue: search the pages for it instead
    char restore_message[160] = {};
};
static Setup S;

static bool setup_active() { return S.state != IDLE; }

static long long clamp5000(long long v) { return v < 0 ? 0 : (v > 5000 ? 5000 : v); }
static u64 latency() { return (u64)(clamp5000(s_ping) + clamp5000(boost_now())); }
static u64 confirm_wait() { u64 v = latency() + 750; return v > 1000 ? v : 1000; }   // getClickConfirmWaitMillis
static u64 state_timeout() { return 8000 + latency() * 4; }                         // getStateTimeoutMillis

static void enter(SetupState st) {
    S.state = st;
    S.deadline = now_ms() + state_timeout();
    S.miss_at = 0;
}
// a lookup came up empty: true once it stayed empty for the click-confirm wait (late S2F / S30 updates still land)
static bool miss_confirmed(u64 now) {
    if (!S.miss_at) S.miss_at = now;
    return now - S.miss_at >= confirm_wait();
}
static void reset_to_idle() {
    S.state = IDLE;
    S.awaiting = false;
    S.confirm_at = 0;
    S.next_click = 0;
    S.catalogue.n = 0;
    S.created = false;
    S.restoring = false;
    S.reopen_after_restore = false;
    S.reset_only = false;
    S.scan_mode = false;
}
// container signature (uagrk): window id + every slot's id and display name, hashed; `filled` = non-empty slots
static u64 signature(J &j, const Chest *c, int *filled = nullptr) {
    if (filled) *filled = 0;
    if (!c) return 0;
    u64 h = 1469598103934665603ull ^ (u64)(unsigned)c->window_id;
    for (int s = 0; s < c->size; s++) {
        if (j.t->PushLocalFrame(j.env, 16) < 0) { exc(j); break; }
        jobject st = stack_at(j, *c, s);
        if (st && filled) (*filled)++;
        char id[NAME_CAP], name[128];
        skyblock_id(j, st, id);
        clean_display_name(j, st, name, sizeof name);
        j.t->PopLocalFrame(j.env, 0);
        for (int k = 0; id[k]; k++) h = (h ^ (unsigned char)id[k]) * 1099511628211ull;
        h = (h ^ ':') * 1099511628211ull;
        for (int k = 0; name[k]; k++) h = (h ^ (unsigned char)name[k]) * 1099511628211ull;
        h = (h ^ ';') * 1099511628211ull;
    }
    return h;
}
static bool click_slot(J &j, const Chest *c, int slot, int button) {
    u64 now = now_ms();
    if (!c || now < S.next_click || slot < 0 || slot >= c->size) return false;
    S.clicked_window = c->window_id;
    S.clicked_sig = signature(j, c);
    S.seen_window = S.clicked_window;
    S.seen_sig = S.clicked_sig;
    S.seen_at = now;
    S.awaiting = true;
    S.confirm_at = now + confirm_wait();
    java_gui_container_handle_mouse_click(j.jvm, c->screen, slot, button, 0);   // windowClick(windowId, slot, button, 0)
    exc(j);
    S.next_click = now + 175;
    return true;
}
static int find_slot_by_name(J &j, const Chest *c, const char *name, int item_id) {
    if (!c) return -1;
    for (int s = 0; s < c->size; s++) {
        if (j.t->PushLocalFrame(j.env, 16) < 0) { exc(j); return -1; }
        jobject st = stack_at(j, *c, s);
        bool hit = false;
        if (st) {
            char dn[128];
            clean_display_name(j, st, dn, sizeof dn);
            hit = (item_id == 0 || item_id_of(j, st) == item_id) && ieq(dn, name);   // QuickBuyGridUtils.BebK
        }
        j.t->PopLocalFrame(j.env, 0);
        if (hit) return s;
    }
    return -1;
}
static int find_slot_by_lore(J &j, const Chest *c, const char *needle) {
    if (!c) return -1;
    for (int s = 0; s < c->size; s++) {
        if (j.t->PushLocalFrame(j.env, 16) < 0) { exc(j); return -1; }
        bool hit = tooltip_contains(j, stack_at(j, *c, s), needle);
        j.t->PopLocalFrame(j.env, 0);
        if (hit) return s;
    }
    return -1;
}
static const char *const ADD_LORE = "click to add this item to your quick";
static int find_catalogue_slot(J &j, const Chest *c, const char *name) {
    if (!c) return -1;
    for (int s = 0; s < c->size; s++) {
        if (j.t->PushLocalFrame(j.env, 16) < 0) { exc(j); return -1; }
        jobject st = stack_at(j, *c, s);
        bool hit = false;
        if (tooltip_contains(j, st, ADD_LORE)) {
            char id[NAME_CAP];
            skyblock_id(j, st, id);
            hit = seq(name, id);
        }
        j.t->PopLocalFrame(j.env, 0);
        if (hit) return s;
    }
    return -1;
}
static void index_catalogue_page(J &j, const Chest *c, int page) {   // QuickBuyCatalogue.XQxM
    if (!c || page < 0) return;
    for (int s = 0; s < c->size; s++) {
        if (j.t->PushLocalFrame(j.env, 16) < 0) { exc(j); return; }
        jobject st = stack_at(j, *c, s);
        char id[NAME_CAP];
        id[0] = 0;
        if (tooltip_contains(j, st, ADD_LORE)) skyblock_id(j, st, id);
        j.t->PopLocalFrame(j.env, 0);
        if (id[0] && cat_find(S.catalogue, id) < 0 && S.catalogue.n < 128) {
            scopy(S.catalogue.name[S.catalogue.n], NAME_CAP, id);
            S.catalogue.page[S.catalogue.n] = page;
            S.catalogue.n++;
        }
    }
}
static bool is_catalogue(J &j, const Chest *c) { return find_slot_by_lore(j, c, ADD_LORE) >= 0; }   // VkEa

static void fail_setup(J &j, const char *msg) {
    reset_to_idle();
    close_screen(j);
    send_failure(j, msg);
}
// qfyaX9: switch to restoring the original layout
static void begin_rollback(J &j, const char *msg) {
    if (!S.restoring && S.original.n == SLOTS) {
        S.restoring = true;
        scopy(S.restore_message, sizeof S.restore_message, msg);
        S.target = S.original;
        S.slot_index = 0;
        S.created = true;
        S.awaiting = false;
        close_screen(j);
        if (in_world(j) && s_board == 0) {
            send_chat(j, "/settings");
            enter(WAIT_SETTINGS);
        } else {
            fail_setup(j, "Could not restore now; recovery remains pending for the next Setup.");
        }
    } else {
        fail_setup(j, msg);
    }
}
// QuickBuyRecoveryPlanner.decideFailureAction
static void handle_failure(J &j, const char *msg) {
    bool lobby = in_world(j) && s_board == 0;
    char text[256];
    if (!S.restoring && (!S.created || lobby)) {
        if (S.created) {   // RESTORE
            scopy(text, sizeof text, msg);
            scat(text, sizeof text, " The original layout was restored.");
            begin_rollback(j, text);
        } else {           // STOP
            reset_to_idle();
            close_screen(j);
            send_failure(j, msg);
        }
    } else {               // KEEP_RECOVERY
        scopy(text, sizeof text, S.reset_only ? "Reset failed: " : (S.restoring ? "Rollback failed: " : ""));
        scat(text, sizeof text, msg);
        if (!S.reset_only) scat(text, sizeof text, " Recovery remains pending.");
        fail_setup(j, text);
    }
}

static void begin_setup(J &j, const List &desired) {
    if (setup_active()) return;
    S.target_name[0] = 0;
    S.desired = desired;
    S.preview = desired;
    list_clear(S.target);
    list_clear(S.original);
    S.grid.n = 0;
    S.catalogue.n = 0;
    S.catalogue_page = 0;
    S.slot_index = 0;
    S.created = false;
    S.restoring = false;
    S.reopen_after_restore = false;
    S.reset_only = false;
    S.restore_message[0] = 0;
    display_null(j);
    send_chat(j, "/settings");
    enter(WAIT_SETTINGS);
}
// Reset: the same walk as a recovery restore (Settings > Bed Wars Settings > Edit Quick Buy, place every slot, verify),
// but the goal is the editor layout, and nothing is left to recover afterwards.
static void begin_reset(J &j, const List &layout) {
    if (setup_active()) return;
    S.target_name[0] = 0;
    S.desired = layout;
    S.preview = layout;
    S.target = layout;
    S.original = layout;
    S.grid.n = 0;
    S.catalogue.n = 0;
    S.catalogue_page = 0;
    S.slot_index = 0;
    S.created = true;
    S.restoring = true;
    S.reopen_after_restore = false;
    S.reset_only = true;
    S.scan_mode = false;
    scopy(S.restore_message, sizeof S.restore_message, "Quick Buy reset to your setup.");
    display_null(j);
    send_chat(j, "/settings");
    enter(WAIT_SETTINGS);
}
static void begin_restore_setup(J &j, const List &desired, const List &recovery) {
    if (setup_active()) return;
    S.target_name[0] = 0;
    S.desired = desired;
    S.preview = desired;
    S.target = recovery;
    S.original = recovery;
    S.grid.n = 0;
    S.catalogue.n = 0;
    S.catalogue_page = 0;
    S.slot_index = 0;
    S.created = true;
    S.restoring = true;
    S.reopen_after_restore = true;
    S.reset_only = false;
    scopy(S.restore_message, sizeof S.restore_message, "Interrupted Quick Buy restored. Review the editor and press Setup again.");
    display_null(j);
    send_chat(j, "/settings");
    enter(WAIT_SETTINGS);
}

static void click_menu_entry(J &j, const Chest *c, const char *name, int item, SetupState next) {
    int s = find_slot_by_name(j, c, name, item);
    if (s >= 0 && click_slot(j, c, s, 0)) enter(next);
}
// TRp2: walk back to the editor grid from wherever the menus are
static void return_to_grid(J &j, const Chest *c) {
    if (!c) return;
    if (is_catalogue(j, c)) {
        int s = find_slot_by_name(j, c, "Go Back", 0);
        if (s >= 0) click_slot(j, c, s, 0);
        return;
    }
    int s = find_slot_by_name(j, c, "Edit Quick Buy", ITEM_NETHER_STAR);
    if (s >= 0) { click_slot(j, c, s, 0); return; }
    s = find_slot_by_name(j, c, "Bed Wars Settings", 0);   // Item.getItemFromBlock(Blocks.bed) is null: name only
    if (s >= 0) click_slot(j, c, s, 0);
}

static void handle_initial_grid(J &j, const Chest *c) {
    Grid g;
    find_grid(j, c, g);
    if (g.n != SLOTS) return;
    S.grid = g;
    List names;
    read_names_at(j, c, S.grid, names);
    if (names.n != SLOTS) return;
    if (S.restoring && S.catalogue.n > 0) {
        S.target = S.original;
        S.slot_index = 0;
        enter(PLACE_AT_GRID);
        return;
    }
    if (!S.restoring) S.original = names;
    if (click_slot(j, c, S.grid.slot[0], 0)) enter(WAIT_PREFLIGHT_CATALOGUE);
}
static void handle_preflight_catalogue(J &j, const Chest *c) {
    if (!is_catalogue(j, c)) return;
    int first = find_slot_by_lore(j, c, "right-click for first page");
    S.catalogue.n = 0;
    S.catalogue_page = 0;
    if (first >= 0) {
        if (click_slot(j, c, first, 1)) enter(CRAWL_CATALOGUE);
    } else {
        enter(CRAWL_CATALOGUE);
    }
}
static void handle_catalogue_crawl(J &j, const Chest *c) {
    if (!is_catalogue(j, c)) return;
    int back = find_slot_by_name(j, c, "Go Back", 0);
    if (back < 0) return;
    index_catalogue_page(j, c, S.catalogue_page);
    int next = find_slot_by_lore(j, c, "left-click for next page");
    if (next >= 0) {
        bool clicked = click_slot(j, c, next, 0);
        if (clicked) S.catalogue_page++;   // incrementPageIf
        if (clicked) enter(CRAWL_CATALOGUE);
    } else if (click_slot(j, c, back, 0)) {
        enter(WAIT_PREFLIGHT_GRID);
    }
}
static void handle_preflight_grid(J &j, const Chest *c) {
    Grid g;
    find_grid(j, c, g);
    if (g.n != SLOTS) {
        return_to_grid(j, c);
        return;
    }
    S.grid = g;
    List live;
    read_names_at(j, c, S.grid, live);
    if (S.restoring) {
        S.target = S.original;
        S.slot_index = 0;
        enter(PLACE_AT_GRID);
        return;
    }
    // The pre-scan of the item list can come back short (a page that did not load, a slow connection). Fewer than 21
    // items cannot make a layout, so do not filter by it: items are then searched for page by page when placed.
    const bool scan_complete = S.catalogue.n >= SLOTS;
    if (!scan_complete && !S.restoring) {
        char info[96];
        scopy(info, sizeof info, "&eItem list scan found only ");
        char num[8];
        int n = S.catalogue.n, k = 0;
        char rev[8];
        do { rev[k++] = (char)('0' + n % 10); n /= 10; } while (n);
        for (int i = 0; i < k; i++) num[i] = rev[k - 1 - i];
        num[k] = 0;
        scat(info, sizeof info, num);
        scat(info, sizeof info, " items; searching page by page instead.");
        chat(j, info);
    }
    List built;
    build_layout(built, S.desired, live, scan_complete ? &S.catalogue : nullptr);
    if (!valid_layout(built)) {
        handle_failure(j, "The live editor did not contain 21 usable unique Quick Buy items.");
        return;
    }
    if (!list_eq(built, S.desired)) {
        // owner change (Jade stops here for a review): keep the filled layout as the true one, show it in the
        // editor and carry on into the shuffle in this same run
        write_editor(j, built, "Empty or unavailable slots were filled from your Quick Buy.", false);
        S.desired = built;
    }
    S.preview = built;
    shuffle_layout(S.target, S.preview);   // Copy mode (Larp mode needs another player's layout: not ported)
    char key[33];
    player_key(j, key);
    if (!store_mark_dirty(key, S.original)) {
        handle_failure(j, "Could not persist the recovery snapshot; no server-side changes were made.");
        return;
    }
    S.created = true;
    S.slot_index = 0;
    enter(PLACE_AT_GRID);
}
static void handle_place_at_grid(J &j, const Chest *c) {
    Grid g;
    find_grid(j, c, g);
    if (g.n != SLOTS) return;
    S.grid = g;
    List live;
    read_names_at(j, c, S.grid, live);
    if (live.n != SLOTS) return;
    while (S.slot_index < SLOTS && seq(S.target.s[S.slot_index], live.s[S.slot_index])) S.slot_index++;
    if (S.slot_index >= SLOTS) {
        if (click_slot(j, c, S.grid.slot[0], 0)) enter(WAIT_FINAL_CATALOGUE);
        return;
    }
    const char *want = S.target.s[S.slot_index];
    int dest = S.grid.slot[S.slot_index];
    if (!want[0]) {
        if (click_slot(j, c, dest, 1)) enter(WAIT_PLACED_GRID);   // right click empties the slot
    } else if (click_slot(j, c, dest, 0)) {
        // an item missing from the pre-crawled index (a page that did not load in time) is searched for page by page
        // (handle_place_catalogue); only that search, over the live pages, decides that Hypixel does not offer it
        enter(WAIT_PLACE_CATALOGUE);
    }
}
static void handle_place_catalogue(J &j, const Chest *c) {
    if (!is_catalogue(j, c)) return;
    int ci = cat_find(S.catalogue, S.target.s[S.slot_index]);
    S.pages_left = ci >= 0 ? S.catalogue.page[ci] : 0;
    S.scan_mode = ci < 0;   // not in the index (a Reset, or a short crawl): look through the pages from the first one
    int first = find_slot_by_lore(j, c, "right-click for first page");
    if (first >= 0) {
        if (click_slot(j, c, first, 1)) enter(NAVIGATE_CATALOGUE);
    } else {
        enter(NAVIGATE_CATALOGUE);
    }
}
static void handle_catalogue_navigation(J &j, const Chest *c) {
    if (!is_catalogue(j, c)) return;
    if (find_slot_by_name(j, c, "Go Back", 0) < 0) return;
    if (S.pages_left > 0) {
        int next = find_slot_by_lore(j, c, "left-click for next page");
        if (next >= 0) {
            bool clicked = click_slot(j, c, next, 0);
            if (clicked && S.pages_left > 0) S.pages_left--;   // decrementPageIf
            if (clicked) enter(NAVIGATE_CATALOGUE);
        }
    } else {
        int s = find_catalogue_slot(j, c, S.target.s[S.slot_index]);
        if (s >= 0) {
            if (click_slot(j, c, s, 0)) enter(WAIT_PLACED_GRID);
        } else if (S.scan_mode) {
            int next = find_slot_by_lore(j, c, "left-click for next page");
            if (next >= 0) {
                if (click_slot(j, c, next, 0)) enter(NAVIGATE_CATALOGUE);
            } else if (miss_confirmed(now_ms())) {   // the last page, and it stayed without the item
                char msg[160];
                scopy(msg, sizeof msg, "Hypixel does not offer ");
                scat(msg, sizeof msg, S.target.s[S.slot_index]);
                scat(msg, sizeof msg, " in the item list right now.");
                handle_failure(j, msg);
            }
        } else if (miss_confirmed(now_ms())) {
            // not on the page the index named (Hypixel moved it, or the crawl indexed a page late): search every page
            // from the first one instead of timing out here
            S.scan_mode = true;
            S.pages_left = 0;
            int first = find_slot_by_lore(j, c, "right-click for first page");
            if (first >= 0) {
                if (click_slot(j, c, first, 1)) enter(NAVIGATE_CATALOGUE);
            } else {
                enter(NAVIGATE_CATALOGUE);   // already on the first page: this page is searched again, then the next
            }
        }
    }
}
static void handle_placed_grid(J &j, const Chest *c) {
    Grid g;
    find_grid(j, c, g);
    if (g.n != SLOTS) return;
    S.grid = g;
    List live;
    read_names_at(j, c, S.grid, live);
    if (live.n != SLOTS) return;
    if (!slot_matches(live, S.slot_index, S.target.s[S.slot_index])) {
        if (!miss_confirmed(now_ms())) return;   // the editor can come back before the replaced slot is updated
        char msg[128];
        scopy(msg, sizeof msg, "Hypixel did not confirm the replacement for Quick Buy position ");
        char num[4] = {0, 0, 0, 0};
        int p = S.slot_index + 1;
        if (p >= 10) { num[0] = (char)('0' + p / 10); num[1] = (char)('0' + p % 10); } else num[0] = (char)('0' + p);
        scat(msg, sizeof msg, num);
        scat(msg, sizeof msg, ".");
        handle_failure(j, msg);
    } else {
        S.slot_index++;
        enter(PLACE_AT_GRID);
    }
}
static void handle_final_catalogue(J &j, const Chest *c) {
    if (!is_catalogue(j, c)) return;
    int back = find_slot_by_name(j, c, "Go Back", 0);
    if (back >= 0 && click_slot(j, c, back, 0)) enter(WAIT_FINAL_GRID);
}
static void verify_final_layout(J &j, const List &live) {
    if (!list_eq(live, S.target)) {
        handle_failure(j, "Final Quick Buy verification did not match the requested layout.");
        return;
    }
    char key[33];
    player_key(j, key);
    if (S.restoring && S.reset_only) {
        if (!store_forget(key)) {
            fail_setup(j, "Quick Buy was reset, but the saved setup could not be updated.");
            return;
        }
        reset_to_idle();
        close_screen(j);
        drop_snapshot(&j);
        s_cooldown.reset();
        chat(j, "&aQuick Buy reset to your setup.");
        return;
    }
    if (S.restoring) {
        if (!store_clear_dirty(key)) {
            fail_setup(j, "Quick Buy was restored, but its recovery marker could not be cleared.");
            return;
        }
        char msg[160];
        scopy(msg, sizeof msg, S.restore_message[0] ? S.restore_message : "Setup cancelled and restored.");
        bool reopen = S.reopen_after_restore;
        List desired = S.desired;
        reset_to_idle();
        if (reopen) {
            open_review(j, desired, msg);
        } else {
            close_screen(j);
            send_failure(j, msg);
        }
        return;
    }
    if (!is_derangement(S.preview, S.target)) {
        handle_failure(j, "Generated Quick Buy was not a complete derangement.");
    } else if (!store_mark_verified(key, S.target_name, S.preview, S.target)) {
        fail_setup(j, "Quick Buy was changed, but verified state could not be saved; recovery remains pending.");
    } else {
        reset_to_idle();
        close_screen(j);
        on_setup_verified(j);
    }
}
static void handle_final_grid(J &j, const Chest *c) {
    Grid g;
    find_grid(j, c, g);
    if (g.n != SLOTS) {
        return_to_grid(j, c);
        return;
    }
    S.grid = g;
    List live;
    read_names_at(j, c, S.grid, live);
    verify_final_layout(j, live);
}

static void tick_setup(J &j) {
    if (!setup_active()) return;
    u64 now = now_ms();
    if (!in_world(j)) {
        fail_setup(j, "Setup interrupted by disconnect; recovery is still required.");
        return;
    }
    if (now > S.deadline) {
        char msg[128];
        scopy(msg, sizeof msg, "Timed out while ");
        scat(msg, sizeof msg, STATE_LABEL[S.state]);
        scat(msg, sizeof msg, ".");
        handle_failure(j, msg);
        return;
    }
    Chest chest;
    const Chest *c = open_chest(j, chest) ? &chest : nullptr;
    if (S.awaiting) {
        if (!c) return;
        // QPc3 waited for any change after the click. GuiContainer.handleMouseClick runs the client's own slotClick
        // first, so the clicked stack jumps to the cursor at once: that local change passed for Hypixel's answer
        // and the step ran on the old menu (crawl: the "next page" arrow was on the cursor, so the page walk ended
        // early, the item index came back short and Setup later said an item was not offered / no longer in the
        // catalogue; scan: the old page was searched and the walk ran off its end). The answer now counts only
        // when the server took the cursor back (Hypixel cancels every menu click), the window has contents and
        // it has stopped changing for a tick (S2D before S30, slot updates spread over ticks).
        int filled = 0;
        u64 sig = signature(j, c, &filled);
        bool moved = c->window_id != S.seen_window || sig != S.seen_sig;
        if (moved) {
            S.seen_window = c->window_id;
            S.seen_sig = sig;
            S.seen_at = now;
        }
        bool settled = !moved && now - S.seen_at >= 40;
        bool cursor_back = cursor_empty(j) || now >= S.confirm_at;
        bool changed = c->window_id != S.clicked_window || sig != S.clicked_sig;
        bool grid_state = S.state == WAIT_PREFLIGHT_GRID || S.state == WAIT_FINAL_GRID;
        bool answered = changed && filled > 0 && settled && cursor_back;
        if (!(answered || (grid_state && now >= S.confirm_at && cursor_back))) return;
        S.awaiting = false;
    }
    switch (S.state) {
    case WAIT_SETTINGS: click_menu_entry(j, c, "Bed Wars Settings", 0, WAIT_BEDWARS_SETTINGS); break;
    case WAIT_BEDWARS_SETTINGS: click_menu_entry(j, c, "Edit Quick Buy", ITEM_NETHER_STAR, WAIT_INITIAL_GRID); break;
    case WAIT_INITIAL_GRID: handle_initial_grid(j, c); break;
    case WAIT_PREFLIGHT_CATALOGUE: handle_preflight_catalogue(j, c); break;
    case CRAWL_CATALOGUE: handle_catalogue_crawl(j, c); break;
    case WAIT_PREFLIGHT_GRID: handle_preflight_grid(j, c); break;
    case PLACE_AT_GRID: handle_place_at_grid(j, c); break;
    case WAIT_PLACE_CATALOGUE: handle_place_catalogue(j, c); break;
    case NAVIGATE_CATALOGUE: handle_catalogue_navigation(j, c); break;
    case WAIT_PLACED_GRID: handle_placed_grid(j, c); break;
    case WAIT_FINAL_CATALOGUE: handle_final_catalogue(j, c); break;
    case WAIT_FINAL_GRID: handle_final_grid(j, c); break;
    case IDLE: break;
    }
}
// QuickBuySetup.cancelSetup (Escape in a container while Setup runs)
static void cancel_setup(J &j) {
    if (!setup_active()) return;
    if (S.restoring) return;   // KEEP_RECOVERY: keep going
    if (S.created) {
        begin_rollback(j, "Setup cancelled; the original Quick Buy was restored.");
    } else {
        reset_to_idle();
        close_screen(j);
        send_failure(j, "Setup cancelled before any changes were made.");
    }
}
// QuickBuySetup.yflom9 (module disabled / Anti Quickbuy Identify off)
static void stop_setup(J &j) {
    if (!setup_active()) return;
    fail_setup(j, S.created ? "Setup stopped because the module was disabled; recovery remains pending."
                            : "Setup cancelled before any server-side changes were made.");
}

// progress text (getProgressText), published for the overlay / the settings button
static char s_status[64];
static void update_status() {
    if (!setup_active()) { s_status[0] = 0; return; }
    int n = S.slot_index + 1 < SLOTS ? S.slot_index + 1 : SLOTS;
    char num[4] = {0, 0, 0, 0};
    if (n >= 10) { num[0] = (char)('0' + n / 10); num[1] = (char)('0' + n % 10); } else num[0] = (char)('0' + n);
    if (S.restoring || S.created) {
        scopy(s_status, sizeof s_status, S.restoring ? "Restoring... (" : "Setting up... (");
        scat(s_status, sizeof s_status, num);
        scat(s_status, sizeof s_status, "/21)");
    } else {
        scopy(s_status, sizeof s_status, "Finding Quick Buy...");
    }
}
extern "C" const char *opsec_status_text() { return s_status; }

// ------------------------------------------------------------------------------------------------------------
// the editor (the true layout)
// ------------------------------------------------------------------------------------------------------------
static void editor_layout(List &out) {
    list_clear(out);
    for (int i = 0; i < SLOTS; i++) {
        int v = opsec_quickbuy_slots[i].value;
        if (v < 0 || (unsigned long long)v >= opsec_catalogue_count) v = 0;
        list_add(out, opsec_catalogue_ids[v]);
    }
}
// Jade "hasValidStoredLayout" (the player's API favourites are a usable layout) -> the editor holds one
static bool editor_valid() {
    List l;
    editor_layout(l);
    return valid_layout(l);
}
// Opsec.openQuickBuyCopyWithMessage: close the container, put the layout in the editor for review, tell the user
static void write_editor(J &j, const List &layout, const char *msg, bool close) {
    if (close && in_world(j) && !open_container_is_inventory(j)) close_screen(j);
    for (int i = 0; i < SLOTS && i < layout.n; i++) {
        int found = 0;
        for (unsigned long long k = 1; k < opsec_catalogue_count; k++)
            if (seq(opsec_catalogue_ids[k], layout.s[i])) { found = (int)k; break; }
        if (!found && layout.s[i][0]) {
            char m[160];
            scopy(m, sizeof m, "&7Slot item not in the editor list: &f");
            scat(m, sizeof m, layout.s[i]);
            chat(j, m);
        }
        opsec_quickbuy_slots[i].value = found;
    }
    set_profile_dirty(1);
    opsec_editor_edited = 1;   // saved as this account's layout (sync_accounts)
    char m[200];
    scopy(m, sizeof m, "&e");
    scat(m, sizeof m, msg);
    chat(j, m);
}

static void open_review(J &j, const List &layout, const char *msg) { write_editor(j, layout, msg, true); }

// ------------------------------------------------------------------------------------------------------------
// Accounts (owner change: one true Quick Buy per Minecraft account). The editor grid always shows the layout of the
// logged-in account when that account was added; picks in the grid (opsec_pick) and Setup's fills are saved to it.
// Anything else that changes the quickbuy_N settings (a profile load) is undone from the account's saved layout, so
// one account's Quick Buy never ends up in another's.
// ------------------------------------------------------------------------------------------------------------
extern "C" { volatile unsigned char opsec_editor_edited = 0; }   // set by the editor grid (modules/utility/opsec.cpp)
static char s_acct_key[33], s_acct_name[ACCT_NAME_CAP];      // logged-in account, refreshed every late tick
static char s_editor_key[33];                                // account whose layout the editor grid holds
// published for the settings page (the GUI draws on the game thread, but only reads these copies)
struct AcctRow { char key[33]; char label[48]; unsigned char current; };
static AcctRow s_ui_rows[MAX_ACCOUNTS];
static volatile int s_ui_n;
static volatile int s_ui_state;                              // 0 no account readable, 1 not added, 2 added
static char s_ui_current[48];
static volatile bool s_add_requested;
static volatile bool s_remove_requested;
static char s_remove_key[33];

static bool editor_apply(const List &layout) {   // the editor grid := layout; true when a value changed
    bool changed = false;
    for (int i = 0; i < SLOTS && i < layout.n; i++) {
        int v = 0;
        for (unsigned long long k = 1; layout.s[i][0] && k < opsec_catalogue_count; k++)
            if (seq(opsec_catalogue_ids[k], layout.s[i])) { v = (int)k; break; }
        if (opsec_quickbuy_slots[i].value != v) {
            opsec_quickbuy_slots[i].value = v;
            changed = true;
        }
    }
    if (changed) set_profile_dirty(1);
    return changed;
}
static Account *added_account(const char *key) {
    Account *a = key[0] ? store_find(key) : 0;
    return a && a->has_layout ? a : 0;
}
static bool current_account_added() { return added_account(s_acct_key) != 0; }
static void account_label(char *out, int cap, const Account &a) {
    if (a.name[0]) scopy(out, cap, a.name);
    else if (starts(a.key, "name:")) scopy(out, cap, a.key + 5);
    else {
        scopy(out, cap, "Account ");
        char k[9];
        scopy(k, sizeof k, a.key);
        scat(out, cap, k);
    }
}
static void publish_accounts() {
    int n = 0;
    for (int i = 0; i < s_acc_n && n < MAX_ACCOUNTS; i++) {
        const Account &a = s_acc[i];
        if (!a.has_layout) continue;
        AcctRow &r = s_ui_rows[n++];
        scopy(r.key, sizeof r.key, a.key);
        account_label(r.label, sizeof r.label, a);
        r.current = s_acct_key[0] && seq(a.key, s_acct_key);
    }
    s_ui_n = n;
    if (s_acct_name[0]) scopy(s_ui_current, sizeof s_ui_current, s_acct_name);
    else scopy(s_ui_current, sizeof s_ui_current, starts(s_acct_key, "name:") ? s_acct_key + 5 : "this account");
    s_ui_state = !s_acct_key[0] ? 0 : (current_account_added() ? 2 : 1);
}

// late tick, before the Setup / Reset requests: keep the editor and the logged-in account's saved layout together
static void sync_accounts(J &j) {
    account_ident(j, s_acct_key, s_acct_name);
    store_load();
    const char *key = s_acct_key;
    bool edited = __atomic_exchange_n(&opsec_editor_edited, (unsigned char)0, __ATOMIC_SEQ_CST) != 0;
    if (key[0]) {
        // first run with per-account layouts: the one editor layout of before becomes this account's
        if (!s_layouts_on && !store_waiting()) {
            store_fresh();
            if (!s_layouts_on) {
                List ed;
                editor_layout(ed);
                if (store_set_layout(key, s_acct_name, ed)) {
                    scopy(s_editor_key, sizeof s_editor_key, key);
                    chat(j, "&7Opsec: your Quick Buy layout is now saved for this account.");
                }
            }
        }
        if (s_remove_requested) {
            s_remove_requested = false;
            if (store_remove_layout(s_remove_key) && seq(s_remove_key, s_editor_key)) s_editor_key[0] = 0;
        }
        if (s_add_requested) {
            s_add_requested = false;
            if (!added_account(key)) {
                List ed;
                editor_layout(ed);   // the grid as it is now becomes this account's layout
                if (store_set_layout(key, s_acct_name, ed, true)) {
                    scopy(s_editor_key, sizeof s_editor_key, key);
                    edited = false;
                } else {
                    chat(j, "&cOpsec: could not save this account's Quick Buy.");
                }
            }
        }
        // an edit made while the grid still held another account's layout belongs to that account
        if (edited && s_editor_key[0] && !seq(s_editor_key, key) && added_account(s_editor_key)) {
            List ed;
            editor_layout(ed);
            store_set_layout(s_editor_key, "", ed);
            edited = false;
        }
        Account *a = added_account(key);
        if (a) {
            List ed;
            editor_layout(ed);
            if (!list_eq(ed, a->layout)) {
                // (no owner recorded yet: the first sync after start / enable, edits made while Opsec was off)
                if (edited && (!s_editor_key[0] || seq(s_editor_key, key))) {
                    if (!store_set_layout(key, s_acct_name, ed)) opsec_editor_edited = 1;   // try again next tick
                } else {
                    List l = a->layout;
                    editor_apply(l);
                }
            } else if (s_acct_name[0] && !seq(a->name, s_acct_name)) {
                List l = a->layout;
                store_set_layout(key, s_acct_name, l);   // renamed account (same UUID)
            }
            scopy(s_editor_key, sizeof s_editor_key, key);
        }
    } else {
        s_add_requested = s_remove_requested = false;
    }
    publish_accounts();
}
extern "C" int opsec_account_count() { return s_ui_n; }
extern "C" const char *opsec_account_label(int i, int *current) {
    if (i < 0 || i >= s_ui_n) return "";
    if (current) *current = s_ui_rows[i].current;
    return s_ui_rows[i].label;
}
extern "C" int opsec_current_account_state() { return s_ui_state; }
extern "C" const char *opsec_current_account_name() { return s_ui_current; }
extern "C" void opsec_request_add_account() { s_add_requested = true; }
extern "C" void opsec_request_remove_account(int i) {
    if (i < 0 || i >= s_ui_n || s_remove_requested) return;
    scopy(s_remove_key, sizeof s_remove_key, s_ui_rows[i].key);
    s_remove_requested = true;
}
// ------------------------------------------------------------------------------------------------------------
// Opsec: messages, setup start
// ------------------------------------------------------------------------------------------------------------
struct Snapshot;
static void drop_snapshot(J *j);
static void send_failure(J &j, const char *msg) {
    drop_snapshot(&j);
    s_cooldown.reset();
    char m[300];
    scopy(m, sizeof m, "&c");
    scat(m, sizeof m, msg);
    chat(j, m);
}
static void on_setup_verified(J &j) {
    drop_snapshot(&j);
    s_cooldown.reset();
    chat(j, "&aAnti Quickbuy Identify setup verified.");
}
// OYrRt: in a Bed Wars lobby, no setup running, no container open
static bool can_setup(J &j) { return in_world(j) && s_board == 0 && !setup_active() && open_container_is_inventory(j); }

static bool require_added_account(J &j) {
    if (current_account_added()) return true;
    chat(j, s_acct_key[0] ? "&cAdd this account under Opsec > Accounts first (Add current account)."
                          : "&cOpsec could not read the logged-in account.");
    return false;
}
static void start_setup(J &j) {
    if (!can_setup(j)) {
        chat(j, "&cPlease go to a Bed Wars lobby!");
        return;
    }
    if (!require_added_account(j)) return;
    drop_snapshot(&j);
    s_cooldown.reset();
    if (clickgui_open()) queue_module_toggle(j.ctx->module_manager, ptr_to_gui_module_descriptor, 0);
    List desired;
    editor_layout(desired);
    char key[33];
    player_key(j, key);
    Account *a = store_find(key);
    if (a && a->dirty) {
        if (a->recovery.n != SLOTS) {
            send_failure(j, "Interrupted setup has no valid recovery snapshot.");
            return;
        }
        begin_restore_setup(j, desired, a->recovery);
        return;
    }
    begin_setup(j, desired);
}
static void start_reset(J &j) {
    if (!can_setup(j)) {
        chat(j, "&cPlease go to a Bed Wars lobby!");
        return;
    }
    if (!require_added_account(j)) return;
    List layout;
    editor_layout(layout);
    if (!valid_layout(layout)) {
        send_failure(j, "Fill all 21 Quick Buy slots (no duplicates) before resetting.");
        return;
    }
    drop_snapshot(&j);
    s_cooldown.reset();
    if (clickgui_open()) queue_module_toggle(j.ctx->module_manager, ptr_to_gui_module_descriptor, 0);
    begin_reset(j, layout);
}
static volatile bool s_setup_requested, s_reset_requested;
extern "C" void opsec_request_setup() { s_setup_requested = true; }
extern "C" void opsec_request_reset() { s_reset_requested = true; }

// ------------------------------------------------------------------------------------------------------------
// Anti Ping Identify (Opsec.updateAntiPingGate / detectGameState): in a Bed Wars lobby the ping the server measures
// (tab list) is raised by Ping Boost ms.
// Owner change from Jade, which held every packet in both directions: actions lagged, and with Ping Fix on (verdict
// 3 for keepalives at priority -1000, after this hook) the keepalives were the only packets NOT held, so the ping
// never moved. Now only the server's KeepAlive is held: the netty thread takes each S00PacketKeepAlive out of the
// pipeline (verdict 2, a global ref here) and the game thread answers it with Packet.processPacket(netHandler)
// (handleKeepAlive -> C00 with the same id) once it is Ping Boost ms old, in arrival order. The server times
// S00 -> C00, so that is the latency it reports; movement, clicks, C0F transactions and every other packet are
// untouched. Not the engine's own hold queue (verdict 1): it releases in order, so one held keepalive would hold
// up every packet behind it.
// Every held keepalive is answered: on the boost, as soon as the gate closes (module / setting off, out of the
// lobby, no world), on a world change, on disable and on shutdown; a hold never exceeds KA_MAX_HOLD_MS. They are
// only dropped when there is no net handler left to answer on (disconnected: that connection is gone).
// ------------------------------------------------------------------------------------------------------------
static const int KA_CAP = 64;
static const long long KA_MAX_HOLD_MS = 5000;      // hard cap, far below the ~30 s keepalive timeout
// the game thread stopped pumping (loading, frozen, disconnected): hold nothing new. Short, so a keepalive of a new
// connection cannot be queued before the first pump on it has checked the handler (ka_pump drops a changed one's)
static const long long KA_PUMP_STALE_MS = 250;
struct KaHeld { jobject ref; u64 at; };
static volatile long s_ka_lock;                    // guards s_ka_q / s_ka_n; never held across a Java call
static KaHeld s_ka_q[KA_CAP];                      // arrival order
static int s_ka_n;
static volatile bool s_ka_ready;                   // Packet.processPacket resolved: nothing is held before that
static volatile bool s_ka_shutdown;
static volatile u64 s_ka_pump_at;                  // last game-thread pump (ms)
static jweak s_ka_world;                           // world at the last late tick (game thread)
// the NetHandlerPlayClient the queued keepalives were held under (game thread). The netty thread only holds within
// KA_PUMP_STALE_MS of a pump, and every pump checks the handler first, so a queued entry always belongs to it.
static jweak s_ka_handler;

static inline void ka_lock() { while (__atomic_exchange_n(&s_ka_lock, 1, __ATOMIC_ACQUIRE)) __builtin_ia32_pause(); }
static inline void ka_unlock() { __atomic_store_n(&s_ka_lock, 0, __ATOMIC_RELEASE); }
// PacketReleaseGate.shouldRelease inverted: module on, Anti Ping on, in the lobby, gate registered
static inline bool ka_gate_open() { return s_gate && module_on() && opsec_anti_ping_identify.value && s_in_lobby; }
static long long ka_hold_ms() {
    long long b = s_boost_ms;
    return b < 0 ? 0 : (b > KA_MAX_HOLD_MS ? KA_MAX_HOLD_MS : b);
}
static int ka_count() {
    ka_lock();
    int n = s_ka_n;
    ka_unlock();
    return n;
}

// take every queued keepalive and free it unanswered (its connection is gone)
static void ka_drop_all(J &j) {
    for (;;) {
        jobject g = 0;
        ka_lock();
        if (s_ka_n > 0) g = s_ka_q[--s_ka_n].ref;
        ka_unlock();
        if (!g) break;
        j.t->DeleteGlobalRef(j.env, g);
    }
}
// game thread: answer the held keepalives that are due (all of them with `all`), oldest first.
// Never on another connection: after a disconnect no frame / tick runs, so entries (and an open gate) can outlive the
// connection they came from; a C00 with the old server's id on the next server gets the player kicked ("Timed
// out" on 1.12+ / Paper / ViaVersion). Entries held under another handler are dropped unanswered.
static void ka_pump(J &j, bool all) {
    u64 now = now_ms();
    if (!s_ka_ready && c_packet && m_process_packet && j.ids->S00PacketKeepAlive) s_ka_ready = true;
    jobject nh = net_handler(j);
    if (!nh || !s_ka_handler || !j.t->IsSameObject(j.env, nh, s_ka_handler)) {
        if (!nh) {   // no connection: close the gate until update_anti_ping_gate sees a lobby on a live one
            s_gate = false;
            s_in_lobby = false;
        }
        ka_drop_all(j);
        if (s_ka_handler) j.t->DeleteWeakGlobalRef(j.env, s_ka_handler);
        s_ka_handler = nh ? j.t->NewWeakGlobalRef(j.env, nh) : 0;
        exc(j);
    }
    // published after the handler check: the netty thread holds nothing until this pump has adopted the handler
    __atomic_store_n(&s_ka_pump_at, now, __ATOMIC_RELEASE);
    if (!ka_gate_open()) all = true;
    if (!nh || ka_count() == 0) {
        del(j, nh);
        return;
    }
    KaHeld work[KA_CAP];
    int n = 0;
    long long hold = ka_hold_ms();
    ka_lock();
    while (n < s_ka_n && (all || (long long)(now - s_ka_q[n].at) >= hold)) {
        work[n] = s_ka_q[n];
        n++;
    }
    for (int i = n; i < s_ka_n; i++) s_ka_q[i - n] = s_ka_q[i];
    s_ka_n -= n;
    ka_unlock();
    for (int i = 0; i < n; i++) {   // nh is the handler these were held under (checked above)
        if (m_process_packet) {
            j.t->CallVoidMethod(j.env, work[i].ref, m_process_packet, nh);   // handleKeepAlive -> addToSendQueue(C00)
            exc(j);
        }
        j.t->DeleteGlobalRef(j.env, work[i].ref);
    }
    del(j, nh);
}
// no usable game-thread frame (toggle without begin): nothing can be answered, free the references
static void ka_discard(Jvm *jvm) {
    for (;;) {
        jobject g = 0;
        ka_lock();
        if (s_ka_n > 0) g = s_ka_q[--s_ka_n].ref;
        ka_unlock();
        if (!g) break;
        if (jvm && jvm->env) slinky_jni(jvm->env)->DeleteGlobalRef(jvm->env, g);
    }
}
// late tick: a new world object (server switch on the same connection) -> answer everything now
static bool ka_world_changed(J &j) {
    jobject w = (jobject)j.ctx->world;
    if (!w) return false;
    if (s_ka_world && j.t->IsSameObject(j.env, w, s_ka_world)) return false;
    bool had = s_ka_world != 0;
    if (s_ka_world) j.t->DeleteWeakGlobalRef(j.env, s_ka_world);
    s_ka_world = j.t->NewWeakGlobalRef(j.env, w);
    exc(j);
    return had;
}

static void update_anti_ping_gate(J &j) {
    if (module_on() && opsec_anti_ping_identify.value) {
        bool lobby = false;
        if (in_world(j) && on_hypixel(j) && !practice_or_replay(j)) lobby = s_board == 0;   // BEDWARS_LOBBY
        s_in_lobby = lobby;
        jobject nh = lobby ? net_handler(j) : 0;
        s_gate = lobby && nh;
        del(j, nh);
    } else {
        s_in_lobby = false;
        s_gate = false;
    }
    s_boost_ms = (int)opsec_ping_boost.value;
}
// netty thread (inbound): take an arriving S00PacketKeepAlive; every other packet is left exactly as it is
struct PktEv { int type; int padding_04; Jvm *jvm; void *pkt; long long time; int id; int result; };
enum { PKT_DROP = 2 };
extern "C" void opsec_on_packet_in(void *event) {
    PktEv *e = (PktEv *)event;
    // arrivals only (time 0; later calls are the engine re-checking its own queue), not one another module dropped
    if (!e || !e->jvm || !e->pkt || e->time != 0 || e->result == PKT_DROP) return;
    if (!s_ka_ready || s_ka_shutdown || !ka_gate_open() || ka_hold_ms() <= 0) return;
    u64 now = now_ms();
    if ((long long)(now - __atomic_load_n(&s_ka_pump_at, __ATOMIC_ACQUIRE)) > KA_PUMP_STALE_MS) return;
    Jvm *jvm = e->jvm;
    if (!jvm->ids || !jvm->env || !jvm->ids->S00PacketKeepAlive) return;
    JNIEnv *env = jvm->env;
    const JNINativeInterface_ *t = slinky_jni(env);
    if (!t) return;
    jboolean ka = t->IsInstanceOf(env, (jobject)e->pkt, jvm->ids->S00PacketKeepAlive);
    if (t->ExceptionCheck(env)) { t->ExceptionClear(env); return; }
    if (!ka) return;
    jobject g = t->NewGlobalRef(env, (jobject)e->pkt);
    if (t->ExceptionCheck(env)) t->ExceptionClear(env);
    if (!g) return;
    bool held = false;
    ka_lock();
    // re-checked under the lock: once a drain (gate closed / disable / shutdown) has run, nothing new is pushed
    if (!s_ka_shutdown && ka_gate_open() && s_ka_n < KA_CAP) {
        s_ka_q[s_ka_n].ref = g;
        s_ka_q[s_ka_n].at = now;
        s_ka_n++;
        held = true;
    }
    ka_unlock();
    if (held) e->result = PKT_DROP;   // overrides Ping Fix's pass-through (3); answered by ka_pump
    else t->DeleteGlobalRef(env, g);  // not held: processed normally
}

// ------------------------------------------------------------------------------------------------------------
// the shop: Opsec$4 snapshot (XhWufg), the display permutation and the click redirect
// ------------------------------------------------------------------------------------------------------------
struct Snapshot {
    bool valid;
    jobject lower;          // global ref: the chest inventory (identity)
    int window_id;
    Grid live_grid;
    List desired, live_names;
    u64 at;
};
static Snapshot s_snap;
static void drop_snapshot(J *j) {
    if (s_snap.lower && j) j->t->DeleteGlobalRef(j->env, s_snap.lower);
    if (j || !s_snap.lower) s_snap.lower = 0;
    s_snap.valid = false;
}
// The shop warnings come from compute_snapshot, i.e. from inside the EV_RENDER_2D world pass. The chat line is
// printed at the next EV_LATE_TICK instead (outside rendering): no addChatMessage / chat re-layout in the middle of
// a render pass (Lunar's chat and font renderer are mixin'd).
static char s_pending_warn[200];
static volatile bool s_pending_warn_set;
static void warn_once(J &j, int window, const char *msg) {   // ejhu
    (void)j;
    if (s_warned_window == window) return;
    s_warned_window = window;
    scopy(s_pending_warn, sizeof s_pending_warn, "&cAnti Quickbuy Identify inactive: &7");
    scat(s_pending_warn, sizeof s_pending_warn, msg);
    s_pending_warn_set = true;
}
static void flush_pending_warn(J &j) {
    if (!s_pending_warn_set) return;
    s_pending_warn_set = false;
    if (in_world(j)) chat(j, s_pending_warn);
}
// anything for the shop to do at all? Without a usable verified setup (store) and without a filled editor (for the
// "Setup is missing" hint) Opsec leaves the shop completely alone: no chest read, no slot write.
static bool store_has_usable_account() {
    store_load();
    for (int i = 0; i < s_acc_n; i++) {
        const Account &a = s_acc[i];
        if (!a.dirty && valid_layout(a.desired) && valid_layout(a.randomized)) return true;
    }
    return false;
}
static void warn_if_setup_exists(J &j, int window, const char *msg) { if (editor_valid()) warn_once(j, window, msg); }
static void warn_late(J &j, int window, const char *msg) {   // AXLa: not in the first 500 ms of the window
    if (now_ms() - s_window_opened >= 500) warn_if_setup_exists(j, window, msg);
}
// the true layout to show: the account's own layout (the editor, while it is logged in) while it is a permutation of
// the verified set, else the verified desired one
static void true_layout(const Account &a, List &out) {
    out = a.has_layout && same_set(a.layout, a.randomized) ? a.layout : a.desired;
}
// grid slots holding a stack
static int grid_filled(J &j, const Chest *c, const Grid &g) {
    int n = 0;
    for (int i = 0; c && i < g.n; i++) {
        jobject st = stack_at(j, *c, g.slot[i]);
        if (st) n++;
        del(j, st);
    }
    return n;
}
static bool compute_snapshot(J &j, const Chest *c, u64 now) {
    if (!(module_on() && opsec_anti_quickbuy_identify.value && !setup_active() && in_world(j) && s_board == 2 && c &&
          c->size > 0 && c->size <= 90)) {
        drop_snapshot(&j);
        s_cooldown.reset();
        return false;
    }
    char title[96];
    jobject jt = j.t->CallObjectMethod(j.env, c->lower, m_get_name);
    title[0] = 0;
    if (!exc(j) && jt) read_string(j, jt, title, sizeof title, true);
    del(j, jt);
    trim_in_place(title);
    if (!seq(title, "Quick Buy")) {
        drop_snapshot(&j);
        s_cooldown.reset();
        return false;
    }
    if (s_last_window != c->window_id) {
        s_last_window = c->window_id;
        s_window_opened = now;
        s_warned_window = (int)0x80000000;
        s_cooldown.reset();
    }
    if (s_snap.valid && s_snap.window_id == c->window_id && j.t->IsSameObject(j.env, s_snap.lower, c->lower)) {
        if (now - s_snap.at < 50) return true;
        s_snap.at = now;
        List names;
        read_layout_names(j, c, s_snap.live_grid, s_snap.live_names, names);
        if (list_eq(names, s_snap.live_names)) {
            if (s_cooldown.synced(c->window_id, now)) s_cooldown.reset();
            return true;
        }
        if (s_cooldown.active(c->window_id, now)) {
            s_cooldown.mark_observed(c->window_id, now);
            return true;
        }
    }
    char key[33];
    player_key(j, key);
    Account *a = store_find(key);
    if (!a) {
        drop_snapshot(&j);
        if (editor_valid()) warn_once(j, c->window_id, "Setup is missing.");
        return false;
    }
    if (a->dirty || !valid_layout(a->desired) || !valid_layout(a->randomized)) {
        drop_snapshot(&j);
        warn_if_setup_exists(j, c->window_id, "Setup is interrupted or invalid.");
        return false;
    }
    Grid grid;
    compute_grid(grid, c->size);
    List names;
    read_layout_names(j, c, grid, a->randomized, names);
    if (grid.n != SLOTS) {
        drop_snapshot(&j);
        warn_late(j, c->window_id, "The recorded 7x3 live Quick Buy grid is unavailable.");
        return false;
    }
    if (!list_eq(names, a->randomized)) {
        drop_snapshot(&j);
        // retried every frame; a shop whose grid items have not all arrived yet (slow S30 / per-slot updates) is not
        // a mismatch, so the warning waits for a full grid (or 2 s)
        if (grid_filled(j, c, grid) == SLOTS || now - s_window_opened >= 2000)
            warn_late(j, c->window_id, "The live shop items do not match the verified server-side layout.");
        return false;
    }
    List desired;
    true_layout(*a, desired);
    if (!same_set(desired, names)) {
        drop_snapshot(&j);
        warn_late(j, c->window_id, "The verified layout does not preserve the desired item set.");
        return false;
    }
    drop_snapshot(&j);
    s_snap.lower = j.t->NewGlobalRef(j.env, c->lower);
    s_snap.window_id = c->window_id;
    s_snap.live_grid = grid;
    s_snap.desired = desired;
    s_snap.live_names = names;
    s_snap.at = now;
    s_snap.valid = s_snap.lower != 0;
    s_cooldown.reset();
    return s_snap.valid;
}

// the permutation in place between EV_RENDER_2D and EV_FRAME
struct Swap {
    bool on;
    jobject lower;                 // global
    int slot[SLOTS];               // grid slot written
    jobject real[SLOTS];           // global: what the slot held
    jobject placed[SLOTS];         // global: what we wrote (0 = untouched)
};
static Swap s_swap;
// published for the input hook (game thread, LWJGL message pump)
struct View {
    int window_id, gui_left, gui_top, gui_w, gui_h, rows;
    int grid[SLOTS];
    u64 at;                         // last frame the true layout was shown
};
static View s_view;
static volatile bool s_screen_open;   // any GuiScreen (Setup input block)
static inline bool view_fresh(u64 now) { return s_view.at != 0 && now - s_view.at <= 250; }

static void restore_swap(J &j) {
    if (!s_swap.on) return;
    for (int i = 0; i < SLOTS; i++) {
        if (s_swap.placed[i]) {
            jobject cur = j.t->CallObjectMethod(j.env, s_swap.lower, j.ids->IInventory_getStackInSlot, s_swap.slot[i]);
            bool ours = !exc(j) && j.t->IsSameObject(j.env, cur, s_swap.placed[i]);
            del(j, cur);
            if (ours) {
                j.t->CallVoidMethod(j.env, s_swap.lower, m_set_slot, s_swap.slot[i], s_swap.real[i]);
                exc(j);
            }
            j.t->DeleteGlobalRef(j.env, s_swap.placed[i]);
        }
        if (s_swap.real[i]) j.t->DeleteGlobalRef(j.env, s_swap.real[i]);
        s_swap.placed[i] = s_swap.real[i] = 0;
    }
    if (s_swap.lower) j.t->DeleteGlobalRef(j.env, s_swap.lower);
    s_swap.lower = 0;
    s_swap.on = false;
}
// Bxn6: slot liveGrid[i] shows the live stack of desired[i]
static void apply_swap(J &j, const Chest &c) {
    if (s_swap.on || !s_snap.valid || !m_set_slot || !c.lower) return;
    // only a complete snapshot of this very window: 21 grid slots inside the chest, 21 names on each side
    if (s_snap.live_grid.n != SLOTS || s_snap.live_names.n != SLOTS || s_snap.desired.n != SLOTS || c.window_id != s_snap.window_id)
        return;
    for (int i = 0; i < SLOTS; i++)
        if (s_snap.live_grid.slot[i] < 0 || s_snap.live_grid.slot[i] >= c.size) return;
    jobject real[SLOTS];
    bool ok = true;
    for (int i = 0; i < SLOTS; i++) {
        jobject st = ok ? stack_at(j, c, s_snap.live_grid.slot[i]) : 0;
        real[i] = st ? j.t->NewGlobalRef(j.env, st) : 0;
        del(j, st);
        if (exc(j)) ok = false;
    }
    jobject lower = ok ? j.t->NewGlobalRef(j.env, c.lower) : 0;
    if (exc(j) || !lower) {
        for (int i = 0; i < SLOTS; i++) if (real[i]) j.t->DeleteGlobalRef(j.env, real[i]);
        if (lower) j.t->DeleteGlobalRef(j.env, lower);
        return;
    }
    s_swap.lower = lower;
    s_swap.on = true;
    for (int i = 0; i < SLOTS; i++) {
        s_swap.slot[i] = s_snap.live_grid.slot[i];
        s_swap.real[i] = real[i];
        s_swap.placed[i] = 0;
    }
    for (int i = 0; i < SLOTS; i++) {
        int pos = list_index(s_snap.live_names, s_snap.desired.s[i]);
        if (pos < 0 || pos == i || !real[pos]) continue;   // no live stack: the original stays
        j.t->CallVoidMethod(j.env, c.lower, m_set_slot, s_swap.slot[i], real[pos]);
        if (exc(j)) continue;
        s_swap.placed[i] = j.t->NewGlobalRef(j.env, real[pos]);
    }
}

// a swallowed press on a remapped slot, replayed on the next EV_FRAME (axClaj)
struct Request { bool pending; int window_id, index, button, mode; u64 at; };
static Request s_request;
static volatile bool s_edit_blocked;       // a disallowed click mode was swallowed
static volatile bool s_cancel_requested;   // Escape while Setup runs

static void run_request(J &j, u64 now) {
    Request r = s_request;
    s_request.pending = false;
    if (!r.pending || now - r.at > 250 || !s_snap.valid) return;
    Chest c;
    if (!open_chest(j, c) || c.window_id != r.window_id || c.window_id != s_snap.window_id) return;
    if (r.index < 0 || r.index >= SLOTS) return;
    int mode = r.mode == 6 ? 0 : r.mode;   // WDHhrTSdi.normalizeClickMode
    int live = list_index(s_snap.live_names, s_snap.desired.s[r.index]);
    if (live < 0) return;
    int slot = s_snap.live_grid.slot[live];
    s_cooldown.start(s_snap.window_id, now);
    int button = r.button;
    // BedwarsUtils.handleQuickShopSlotClick -> Shop Helper's direct purchase (left click -> middle-click purchase)
    if (shop_helper_module.enabled == 1 && shop_helper_direct_click.value &&
        button == 0 && mode == 0) {
        button = 2;
        mode = 3;
    }
    java_gui_container_handle_mouse_click(j.jvm, c.screen, slot, button, mode);
    exc(j);
}

// ------------------------------------------------------------------------------------------------------------
// input (chained in front of the client's input handler, as Shop Helper)
// ------------------------------------------------------------------------------------------------------------
struct OpMove { int x, y; };
struct OpKey { int code; char text[4]; unsigned char down, synthetic; char pad[2]; };
struct OpWheel { float delta; };
struct OpInput {
    int type;
    union {
        OpMove move;
        OpKey key;
        OpWheel wheel;
    };
};
struct OpPoint { int x, y; };
struct OpRect { int left, top, right, bottom; };
typedef BOOL(WINAPI *OpGetCursorPos)(OpPoint *);
typedef BOOL(WINAPI *OpScreenToClient)(HWND, OpPoint *);
typedef BOOL(WINAPI *OpGetClientRect)(HWND, OpRect *);
typedef short(WINAPI *OpGetKeyState)(int);
static OpGetCursorPos p_cursor;
static OpScreenToClient p_to_client;
static OpGetClientRect p_client_rect;
static OpGetKeyState p_key_state;
static void resolve_user32() {
    static bool tried;
    if (tried) return;
    tried = true;
    HMODULE u = GetModuleHandleA("user32");
    if (!u) return;
    p_cursor = (OpGetCursorPos)GetProcAddress(u, "GetCursorPos");
    p_to_client = (OpScreenToClient)GetProcAddress(u, "ScreenToClient");
    p_client_rect = (OpGetClientRect)GetProcAddress(u, "GetClientRect");
    p_key_state = (OpGetKeyState)GetProcAddress(u, "GetKeyState");
}
static bool cursor_in_window(int *x, int *y, int *w, int *h) {
    resolve_user32();
    if (!p_cursor || !p_to_client || !p_client_rect) return false;
    HWND hwnd = GetForegroundWindow();
    if (!hwnd) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid || pid != GetCurrentProcessId()) return false;
    OpRect rc = {};
    OpPoint pt = {};
    if (!p_client_rect(hwnd, &rc) || rc.right <= 0 || rc.bottom <= 0) return false;
    if (!p_cursor(&pt) || !p_to_client(hwnd, &pt)) return false;
    *x = pt.x; *y = pt.y; *w = rc.right; *h = rc.bottom;
    return true;
}
static bool shift_down() { resolve_user32(); return p_key_state && (p_key_state(0x10) & 0x8000) != 0; }
// the remapped grid index under the cursor (-1: none). GuiContainer slot hit box: 16x16 at (8 + 18c, 18 + 18r)
static int hovered_index() {
    int cx, cy, cw, ch;
    if (s_view.gui_w <= 0 || s_view.gui_h <= 0 || !cursor_in_window(&cx, &cy, &cw, &ch)) return -1;
    int mx = cx * s_view.gui_w / cw;
    int my = s_view.gui_h - (ch - 1 - cy) * s_view.gui_h / ch - 1;   // as GuiContainer.drawScreen gets it
    int x = mx - s_view.gui_left, y = my - s_view.gui_top;
    for (int i = 0; i < SLOTS; i++) {
        int s = s_view.grid[i];
        int sx = 8 + (s % 9) * 18, sy = 18 + (s / 9) * 18;
        if (x >= sx - 1 && x < sx + 17 && y >= sy - 1 && y < sy + 17) return i;
    }
    return -1;
}
// key bindings as client key codes (LWJGL -> client: digits, letters, F-keys)
static volatile int s_key_hotbar[9], s_key_drop;
static int lwjgl_to_client(int k) {
    if (k >= 2 && k <= 10) return 0x07 + (k - 2);   // 1..9
    if (k == 11) return 0x06;                        // 0
    static const struct { int code; char letter; } L[] = {
        {16, 'Q'}, {17, 'W'}, {18, 'E'}, {19, 'R'}, {20, 'T'}, {21, 'Y'}, {22, 'U'}, {23, 'I'}, {24, 'O'}, {25, 'P'},
        {30, 'A'}, {31, 'S'}, {32, 'D'}, {33, 'F'}, {34, 'G'}, {35, 'H'}, {36, 'J'}, {37, 'K'}, {38, 'L'},
        {44, 'Z'}, {45, 'X'}, {46, 'C'}, {47, 'V'}, {48, 'B'}, {49, 'N'}, {50, 'M'},
    };
    for (auto &e : L) if (e.code == k) return 0x1a + (e.letter - 'A');
    if (k >= 59 && k <= 68) return 0x43 + (k - 59);  // F1..F10
    if (k == 87) return 0x4d;                        // F11
    if (k == 88) return 0x4e;                        // F12
    return 0;
}
static void read_keys(J &j) {
    if (!j.ids->Minecraft_gameSettings || !j.ids->KeyBinding_keyCode || !f_key_drop || !f_keys_hotbar) return;
    jobject gs = j.t->GetObjectField(j.env, (jobject)j.ctx->minecraft, j.ids->Minecraft_gameSettings);
    if (exc(j) || !gs) return;
    jobject drop = j.t->GetObjectField(j.env, gs, f_key_drop);
    if (!exc(j) && drop) {
        int k = j.t->GetIntField(j.env, drop, j.ids->KeyBinding_keyCode);
        if (!exc(j)) s_key_drop = lwjgl_to_client(k);
    }
    del(j, drop);
    jobjectArray hot = (jobjectArray)j.t->GetObjectField(j.env, gs, f_keys_hotbar);
    if (!exc(j) && hot) {
        jsize n = j.t->GetArrayLength(j.env, hot);
        for (jsize i = 0; i < n && i < 9 && !exc(j); i++) {
            jobject kb = j.t->GetObjectArrayElement(j.env, hot, i);
            if (exc(j) || !kb) continue;
            int k = j.t->GetIntField(j.env, kb, j.ids->KeyBinding_keyCode);
            if (!exc(j)) s_key_hotbar[i] = lwjgl_to_client(k);
            del(j, kb);
        }
    }
    del(j, hot);
    del(j, gs);
}

static bool (*g_prev_input)(void *event);
static bool g_input_installed;
static unsigned char g_swallowed[0x70];   // a press we took: take its release too

static bool opsec_input(void *event) {
    OpInput *e = (OpInput *)event;
    if (!e || e->type != 2 || e->key.synthetic || e->key.code <= 0 || e->key.code >= 0x70)
        return g_prev_input ? g_prev_input(event) : false;
    int code = e->key.code;
    bool down = e->key.down != 0;
    if (!down) {
        if (g_swallowed[code]) {
            g_swallowed[code] = 0;
            return true;
        }
        return g_prev_input ? g_prev_input(event) : false;
    }
    if (module_on() && !clickgui_open()) {
        // Setup owns the open container: Escape cancels (RwheD27), mouse input is blocked
        if (setup_active() && s_screen_open) {
            if (code == 0x57) {
                s_cancel_requested = true;
                g_swallowed[code] = 1;
                return true;
            }
            if (code >= 1 && code <= 3) {
                g_swallowed[code] = 1;
                return true;
            }
        }
        u64 now = now_ms();
        if (view_fresh(now)) {
            int button = -1, mode = 0;
            if (code == 1 || code == 2) { button = code - 1; mode = shift_down() ? 1 : 0; }
            else if (code == 3) { button = 2; mode = 3; }
            else if (code == s_key_drop) { button = 0; mode = 4; }
            else for (int k = 0; k < 9; k++) if (s_key_hotbar[k] && code == s_key_hotbar[k]) { button = k; mode = 2; break; }
            if (button >= 0) {
                int idx = hovered_index();
                if (idx >= 0) {
                    int m = mode == 6 ? 0 : mode;
                    if (!(m == 0 || m == 2 || m == 3)) {   // isAllowedEditClickMode
                        s_edit_blocked = true;
                    } else if (!s_request.pending) {
                        s_request = Request{true, s_view.window_id, idx, button, mode, now};
                    }
                    g_swallowed[code] = 1;
                    return true;
                }
            }
        }
    }
    return g_prev_input ? g_prev_input(event) : false;
}
static void install_input() {
    if (g_input_installed) return;
    bool (*cur)(void *) = input_input_handler_hooked_into_game;
    if (!cur) return;
    g_prev_input = cur;
    g_input_installed = true;
    input_input_handler_hooked_into_game = opsec_input;
}

// ------------------------------------------------------------------------------------------------------------
// handlers
// ------------------------------------------------------------------------------------------------------------
struct FrameEv { char padding_00[8]; Ctx *ctx; };
struct ToggleEv { char padding_00[8]; Ctx *ctx; void *desc; unsigned char on; };
struct R2DEv { long long type; double cam[3]; Ctx *ctx; };
struct HudTickEv { int type; int padding_04; void *ctx; unsigned flags; float dt; };
struct HudRenderEv { long long type; void *ctx; void *gui; float dt; };
struct OpRend { void *nvg; double t; int w, h; float sw, sh; float scale; };

// EV_RENDER_2D: world pass, before the GUI draws
extern "C" void opsec_on_render_2d(void *event) {
    Ctx *ctx = event ? ((R2DEv *)event)->ctx : nullptr;
    J j;
    if (!begin(j, ctx, 256)) return;
    // nothing set up (no verified setup stored, editor not filled): leave the shop alone, read nothing
    bool armed = module_on() && opsec_anti_quickbuy_identify.value && !setup_active() && in_world(j) && s_board == 2 &&
                 (store_has_usable_account() || editor_valid());
    if (!armed) {
        if (s_snap.valid || s_snap.lower) {
            drop_snapshot(&j);
            s_cooldown.reset();
        }
    } else if (!s_swap.on) {
        u64 now = now_ms();
        Chest c;
        bool chest = open_chest(j, c);
        if (compute_snapshot(j, chest ? &c : nullptr, now)) {
            apply_swap(j, c);
            if (s_swap.on) {
                View v = {};
                v.window_id = c.window_id;
                v.gui_left = j.t->GetIntField(j.env, c.screen, f_gui_left);
                v.gui_top = j.t->GetIntField(j.env, c.screen, f_gui_top);
                v.gui_w = j.t->GetIntField(j.env, c.screen, f_width);
                v.gui_h = j.t->GetIntField(j.env, c.screen, f_height);
                v.rows = c.size / 9;
                for (int i = 0; i < SLOTS; i++) v.grid[i] = s_snap.live_grid.slot[i];
                v.at = now;
                if (!exc(j)) s_view = v;
            }
        }
    }
    end(j);
}

// EV_FRAME (updateDisplay, after the GUI drew): real contents back, then the replayed click
extern "C" void opsec_on_frame(void *event) {
    Ctx *ctx = event ? ((FrameEv *)event)->ctx : nullptr;
    install_input();
    J j;
    if (!begin(j, ctx, 128)) return;
    restore_swap(j);
    slinky_chat_glyph_refresh(j.jvm);
    u64 now = now_ms();
    if (s_edit_blocked) {
        s_edit_blocked = false;
        // sendWindowMessageOnce
        Chest c;
        int w = open_chest(j, c) ? c.window_id : (int)0x80000000;
        if (s_warned_window != w) {
            s_warned_window = w;
            chat(j, "&cYou cannot edit whilst Opsec is enabled!");
        }
    }
    if (s_request.pending) run_request(j, now);
    if (!view_fresh(now)) s_view.at = 0;
    ka_pump(j, false);
    end(j);
}

static bool s_prev_anti_qb = true;
static volatile int s_screen_gui_w;   // GuiScreen.width of the open screen
// EV_LATE_TICK: Jade onTickEnd(END)
extern "C" void opsec_on_late_tick(void *event) {
    Ctx *ctx = event ? ((Hook *)event)->ctx : nullptr;
    J j;
    if (!begin(j, ctx, 256)) return;
    s_board = in_world(j) ? board_type(j) : -1;
    s_ping = own_ping(j);
    jobject screen = j.t->GetObjectField(j.env, (jobject)j.ctx->minecraft, j.ids->Minecraft_currentScreen);
    s_screen_open = !exc(j) && screen;
    if (s_screen_open) { int gw = j.t->GetIntField(j.env, screen, f_width); if (!exc(j) && gw > 0) s_screen_gui_w = gw; }
    del(j, screen);
    static int key_tick;
    if (key_tick-- <= 0) {
        key_tick = 20;
        read_keys(j);
    }
    // guiButtonToggled(Anti Quickbuy Identify -> off)
    bool anti_qb = opsec_anti_quickbuy_identify.value != 0;
    if (s_prev_anti_qb && !anti_qb) {
        drop_snapshot(&j);
        s_cooldown.reset();
        stop_setup(j);
    }
    s_prev_anti_qb = anti_qb;
    sync_accounts(j);
    if (s_cancel_requested) {
        s_cancel_requested = false;
        cancel_setup(j);
    }
    if (s_setup_requested) {
        s_setup_requested = false;
        start_setup(j);
    }
    if (s_reset_requested) {
        s_reset_requested = false;
        start_reset(j);
    }
    tick_setup(j);
    update_status();
    update_anti_ping_gate(j);
    ka_pump(j, ka_world_changed(j));   // a closed gate or a new world answers every held keepalive now
    flush_pending_warn(j);
    end(j);
}

extern "C" void opsec_on_toggle(void *event) {
    ToggleEv *e = (ToggleEv *)event;
    if (!e || e->desc != (void *)&opsec_module) return;
    if (e->on) {
        install_input();
        return;
    }
    // onDisable
    s_in_lobby = false;
    s_gate = false;   // before the drain: the netty thread holds nothing new from here on
    s_request.pending = false;
    s_view.at = 0;
    J j;
    if (begin(j, e->ctx, 64)) {
        ka_pump(j, true);   // answer every held keepalive now
        restore_swap(j);
        drop_snapshot(&j);
        s_cooldown.reset();
        stop_setup(j);
        update_status();
        end(j);
    } else {
        ka_discard(e->ctx ? (Jvm *)e->ctx->jvm : nullptr);
        s_snap.valid = false;
        s_cooldown.reset();
    }
}

// EV_SHUTDOWN: stop holding, answer every held keepalive, drop the world reference
extern "C" void opsec_on_shutdown(void *event) {
    Ctx *ctx = event ? ((Hook *)event)->ctx : nullptr;
    s_ka_shutdown = true;
    s_gate = false;
    s_in_lobby = false;
    J j;
    if (begin(j, ctx, 32)) {
        ka_pump(j, true);
        if (s_ka_world) j.t->DeleteWeakGlobalRef(j.env, s_ka_world);
        s_ka_world = 0;
        if (s_ka_handler) j.t->DeleteWeakGlobalRef(j.env, s_ka_handler);
        s_ka_handler = 0;
        end(j);
    } else {
        ka_discard(ctx ? (Jvm *)ctx->jvm : nullptr);
    }
}

// overlay: Jade drawQuickBuySetupText (centred at the top of the screen while Setup runs)
static bool s_overlay_drawn;
extern "C" void opsec_on_hud_tick(void *event) {
    HudTickEv *e = (HudTickEv *)event;
    if (!e) return;
    if (s_status[0] && s_screen_open) {
        e->flags |= 3;
        s_overlay_drawn = true;
    } else if (s_overlay_drawn) {
        e->flags |= 2;
        s_overlay_drawn = false;
    }
}
extern "C" void opsec_on_hud_render(void *event) {
    HudRenderEv *e = (HudRenderEv *)event;
    if (!e || !s_status[0] || !s_screen_open) return;
    OpRend *r = (OpRend *)e->gui;
    if (!r || !r->nvg || r->w <= 0) return;
    float scale = r->scale > 0.0f ? r->scale : 1.0f;
    float w = (float)r->w / scale;
    float unit = s_screen_gui_w > 0 ? (float)r->w / (float)s_screen_gui_w / scale : 2.0f;   // one GUI unit
    void *nvg = r->nvg;
    set_draw_color(e->gui, 0);
    nvg_FontSize(nvg, 10.0f * unit);
    nvg_TextAlign(nvg, 2 | 8);   // centre / top
    nvg_FillColor(nvg, OpNvgColor{0.0f, 0.0f, 0.0f, 0.6f});
    nvg_text(nvg, w * 0.5f + unit, 8.0f * unit + unit, s_status, nullptr);
    nvg_FillColor(nvg, OpNvgColor{1.0f, 1.0f, 1.0f, 1.0f});
    nvg_text(nvg, w * 0.5f, 8.0f * unit, s_status, nullptr);
    nvg_TextAlign(nvg, 1 | 8);
}
