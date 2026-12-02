// Shop Helper - port of Stitch's Shop Helper (stitch/src/base/moduleManager/modules/utility/shopHelper.cpp,
// shopHelperPolicy.h, shopHelperHotkeyPolicy.h; Stitch's is a port of GrizzlyClient's ShopHelper.kt).
//
// Acts only in a chest window whose title is a Hypixel Bed Wars shop: "Quick Buy", "Item Shop", "Upgrades & Traps",
// "Team Upgrades" always; the generic category titles ("Blocks", "Melee", "Tools", ...) only while the sidebar shows
// a running Bed Wars game (title "BED WARS" + at least two team rows, no "Starting in" / "Waiting").
//   * Highlight affordable: every priced item you can buy now (and would not duplicate) gets a 30 % square in the
//     price's currency colour (or one picked colour); the hovered item's tooltip is cut out of the squares.
//   * Direct purchase click: a left click on a priced item below the tab row is sent as the shop's middle-click
//     purchase (button 2, mode 3: nothing lands on your cursor), one purchase per physical click.
//   * Hold to spam buy (Frenchify Fast Buy + Quick Buy Turbo, FrenchifyGui4.java quickbuyTick / dllmain.cpp
//     PumpMinecraftClientLogic): a left press (held) on a priced item below the tab row is swallowed and the item is
//     bought with the same middle-click purchase right away, then again every "Spam buy delay" (Frenchify
//     quickbuyDelayMs, 100 ms; upgrades never faster than Frenchify's 300 ms) while the left button stays
//     down and the cursor stays on that item. Stops on release, when the item is no longer affordable (or would be a
//     duplicate), when the item in the slot changes or the window closes / changes.
//   * Prevent duplicates: a left click that would buy a sword / pickaxe / axe / armor / shears / knockback stick you
//     already own at that tier or better (item shop only) is swallowed and a notification says so.
//   * Quick Buy hotkeys: with "Quick Buy" open in a game, a letter key buys the one wool / fireball / golden apple /
//     ender pearl
//     icon of the grid (nothing when the icon is not unique), at most once per "Purchase delay".
//
// Stitch seam                                     -> Slinky
//   GameThreadUpdate (every display update)       -> 1 EV_FRAME (Minecraft.updateDisplay, game thread): window read
//                                                    every 100 ms, every frame for 800 ms after a click / key press,
//                                                    at once when the screen changes or a fresh shop has no items yet;
//                                                    runs a queued purchase click after re-checking the live window.
//   HandleWindowMessage (WndProc)                 -> the client's input handler pointer
//                                                    (input_input_handler_hooked_into_game, called by its game-window
//                                                    procedure): chained once, never unchained; the previous handler
//                                                    runs first, then a left press may be swallowed (and its release).
//   RenderOverlay (ImGui at the buffer swap)      -> 9 / 10 EV_HUD_TICK / EV_HUD_RENDER: the client's NanoVG overlay,
//                                                    composited in updateDisplay after the GUI (and its tooltip).
//   Notifications::Push                           -> the client's notification queue.
//   InventoryTransaction::ServerClick             -> GuiContainer.handleMouseClick(null, slot, 2, 3) on the open screen
//                                                    (= playerController.windowClick(its windowId, slot, 2, 3)).
//
// Crash safety: Java is touched on the game thread only (EV_FRAME / EV_TOGGLE), each handler in its own local frame
// (plus one per slot), every call followed by an exception check; the only ref kept across frames is one global ref
// to the last seen screen (identity check only), released on disable. The input hook and the overlay only read
// plain values published by EV_FRAME. A missing Java member turns the module (or that part) off.
#include "slinky/newmod.h"
#include "slinky/win32.h"
#include "slinky/platform.h"

struct ShopColorSetting { const char *label; float r, g, b; float saved_r, saved_g, saved_b; };
extern "C" BoolSetting shop_helper_direct_click, shop_helper_prevent_duplicates, shop_helper_hotkeys, shop_helper_highlight,
    shop_helper_hold_spam;
extern "C" EnumSetting shop_helper_highlight_color_mode;
extern "C" KeySetting shop_helper_wool_key, shop_helper_fireball_key, shop_helper_golden_apple_key, shop_helper_ender_pearl_key;   // client key codes
extern "C" NumSetting shop_helper_purchase_delay, shop_helper_spam_delay;
extern "C" ShopColorSetting shop_helper_highlight_color;
extern "C" ModDesc shop_helper_module;

FN(double, time_now, ());                                                                   // seconds (files.cpp)
FN(void, java_gui_container_handle_mouse_click, (Jvm *jvm, jobject object, int a, int b, int c));   // jni_player_accessors.cpp
extern "C" bool (*input_input_handler_hooked_into_game)(void *event);                         // protected/input.cpp
extern "C" char *ptr_to_gui_module_descriptor;                                               // ClickGUI descriptor (+0x14 open)

// the client's notification queue (logic/visual/notifications.cpp)
struct ShNote { int kind; char text[0x68]; float age; };
static_assert(sizeof(ShNote) == 0x70, "note");
extern "C" unsigned long long active_notification_count, notifications_head;
extern "C" ShNote notification_queue[10];

// NanoVG (platform/nvg_names.cpp)
struct ShNvgColor { float r, g, b, a; };
FN(void, nvg_BeginPath, (void *nvg));
FN(void, nvg_Rect, (void *nvg, float x, float y, float w, float h));
FN(void, nvg_FillColor, (void *nvg, ShNvgColor col));
FN(void, nvg_Fill, (void *nvg));

typedef unsigned long long u64;

// ------------------------------------------------------------------------------------------------------------
// constants (Stitch shopHelper.cpp / shopHelperPolicy.h)
// ------------------------------------------------------------------------------------------------------------
static const u64 REFRESH_MS = 100;       // window read while a chest is open
static const u64 BURST_MS = 800;         // read every frame this long after a click / key press
static const u64 BURST_STEP_MS = 16;
static const u64 VIEW_FRESH_MS = 400;    // older views are not drawn or clicked
static const u64 REQUEST_MS = 250;       // a purchase click not run by then is dropped
static const u64 NOTICE_MS = 750;
static const u64 SIDEBAR_MS = 1000;      // Bed Wars game check, re-read at most this often
static const u64 SPAM_FIRST_REPEAT_MS = 300;   // a normal click (held ~50-150 ms) buys once: repeats start after this
static const u64 SPAM_UPGRADE_MS = 300;  // Frenchify quickbuyTick: upgrades keep a 300 ms cooldown (no Turbo)
static const int MAX_SHOP_SLOTS = 54;
static const int PLAYER_SLOTS = 36;
static const int TIP_SLOTS = MAX_SHOP_SLOTS + PLAYER_SLOTS;
static const int SLOT_SIZE = 18;
static const int NAV_SLOTS = 9;          // top row: shop category tabs, never a purchase
static const float ALPHA = 0.30f;
enum { KIND_NONE = 0, KIND_ITEMS = 1, KIND_UPGRADES = 2 };
enum { RES_IRON = 0, RES_GOLD = 1, RES_DIAMOND = 2, RES_EMERALD = 3, RES_COUNT = 4 };
static const int RESOURCE_ITEM_IDS[RES_COUNT] = {265, 266, 264, 388};
enum { HOTKEYS = 4 };
static const int HOTKEY_ITEM_IDS[HOTKEYS] = {35, 385, 322, 368};   // wool, fire charge, golden apple, ender pearl
static const int CLIENT_KEY_A = 0x1a;                    // client key codes A..Z = 0x1a..0x33
static const int TITLE_MAX_UNITS = 64;   // Stitch JavaText::Method(.., 64, ..): a longer title is not read
static const int LORE_MAX_LINES = 16;    // Stitch WorldQuery::kLoreMaxLines
static const int LORE_MAX_UNITS = 256;   // Stitch WorldQuery::kItemTextMaxBytes: a longer line reads as empty

static u64 now_ms() { return (u64)(time_now() * 1000.0); }

// ------------------------------------------------------------------------------------------------------------
// published view (written by EV_FRAME, read by the input hook and the overlay; same thread on LWJGL 2)
// ------------------------------------------------------------------------------------------------------------
struct ShCost { int resource, amount; };
static inline bool cost_valid(const ShCost &c) { return c.resource >= 0 && c.amount > 0; }
struct ShSlot { int item_id, meta, count; ShCost cost; bool highlight, duplicate, affordable; };
struct ShTip { unsigned short width; unsigned char lines; bool present; };
struct ShView {
    bool open;
    int kind, window_id, rows;
    int gui_left, gui_top, gui_w, gui_h;   // Minecraft GUI units
    bool click_ready;                      // 3- or 6-row chest
    bool quick_buy;                        // exact "Quick Buy" title, in a game, 54 slots
    u64 at;
    ShSlot slots[MAX_SHOP_SLOTS];
    ShTip tips[TIP_SLOTS];
};
struct ShRequest { u64 id; int window_id, slot, item_id; u64 at; };
// hold to spam buy: started by a left press (input hook), run and stopped by EV_FRAME
struct ShHold { bool active, repeating; int window_id, slot, item_id; u64 next_at; };

static ShView g_view;
static ShRequest g_request;
static ShHold g_hold;
static u64 g_next_request_id;
static bool g_consumed_left;            // a swallowed left press: swallow its release too
static volatile bool g_duplicate_blocked;
static u64 g_last_notice;
static volatile u64 g_burst_until;
static int g_hotkey_pending = -1;       // target 0..HOTKEYS-1, -2 = two targets in one update, -1 none
static u64 g_hotkey_at;
static u64 g_last_hotkey_purchase;
static unsigned char g_letter_down[26];
static bool g_overlay_drawn;            // the overlay showed squares last time: ask for one clean repaint
// game thread only
static u64 g_last_refresh;
static jobject g_last_screen;           // global ref, identity compare only

static void clear_published() {
    g_view.open = false;
    g_view.at = 0;
    g_request.id = 0;
    g_hotkey_pending = -1;
    g_hold.active = false;
}

// ------------------------------------------------------------------------------------------------------------
// text (ShopHelperPolicy::Plain / EmeraldTimerPolicy::Plain on the UTF-16 the JVM hands out)
// ------------------------------------------------------------------------------------------------------------
// lowercase ASCII without formatting codes and surrounding spaces. ascii_only drops other characters (sidebar
// rows, as EmeraldTimerPolicy::Plain), otherwise they become 0x7f (never equal to a letter, as the UTF-8 bytes
// Stitch keeps).
static int plain(const jchar *src, int n, char *out, int cap, bool ascii_only) {
    int len = 0;
    for (int i = 0; i < n && len < cap - 1; i++) {
        jchar c = src[i];
        if (c == 0xa7) { i++; continue; }
        if (c > 127) {
            if (ascii_only) continue;
            out[len++] = 0x7f;
            continue;
        }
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

struct ShShop { int kind; bool distinctive; };
static ShShop classify_title(const char *clean) {
    static const char *const titles[] = {"quick buy", "item shop", "blocks", "melee", "armor", "tools", "ranged", "potions",
                                         "utility", "rotating items", "upgrades & traps", "team upgrades"};
    static const char *const distinctive[] = {"quick buy", "item shop", "upgrades & traps", "team upgrades"};
    ShShop shop = {KIND_NONE, false};
    for (const char *name : titles)
        if (contains(clean, name)) {
            shop.kind = (contains(clean, "upgrade") || contains(clean, "trap")) ? KIND_UPGRADES : KIND_ITEMS;
            break;
        }
    if (shop.kind == KIND_NONE) return shop;
    for (const char *name : distinctive)
        if (contains(clean, name)) shop.distinctive = true;
    return shop;
}

// one lore line: "Cost: 24 Iron" or a tier line "Tier 1: Sharpness, 4 Diamonds" (ShopHelperPolicy::ParseCostLine)
static ShCost parse_cost_line(const char *text, int n) {
    static const char *const words[RES_COUNT] = {"iron", "gold", "diamond", "emerald"};
    for (int at = 0; at < n; at++) {
        int i;
        if (starts(text + at, "cost:")) i = at + 5;
        else if (text[at] == ',') i = at + 1;
        else continue;
        while (i < n && (text[i] == ' ' || text[i] == '\t')) i++;
        int digits = i, amount = 0;
        while (i < n && text[i] >= '0' && text[i] <= '9' && i - digits < 6) amount = amount * 10 + (text[i++] - '0');
        if (i == digits || (i < n && text[i] >= '0' && text[i] <= '9')) continue;
        int gap = i;
        while (i < n && (text[i] == ' ' || text[i] == '\t')) i++;
        if (i == gap) continue;
        for (int r = 0; r < RES_COUNT; r++)
            if (starts(text + i, words[r]) && amount > 0) return ShCost{r, amount};
    }
    return ShCost{-1, 0};
}

// ------------------------------------------------------------------------------------------------------------
// gear rules (ShopHelperPolicy::GearFor / OwnsEqualOrBetter / IsDuplicatePurchase / ShouldHighlight)
// ------------------------------------------------------------------------------------------------------------
enum { GEAR_NONE, GEAR_SWORD, GEAR_PICKAXE, GEAR_AXE, GEAR_ARMOR, GEAR_SHEARS, GEAR_STICK };
struct ShGear { int kind, tier; };
static ShGear gear_for(int id) {
    switch (id) {
    case 268: return {GEAR_SWORD, 1};
    case 272: case 283: return {GEAR_SWORD, 2};
    case 267: return {GEAR_SWORD, 3};
    case 276: return {GEAR_SWORD, 4};
    case 270: return {GEAR_PICKAXE, 1};
    case 257: return {GEAR_PICKAXE, 2};
    case 285: return {GEAR_PICKAXE, 3};
    case 278: return {GEAR_PICKAXE, 4};
    case 271: return {GEAR_AXE, 1};
    case 275: case 286: return {GEAR_AXE, 2};
    case 258: return {GEAR_AXE, 3};
    case 279: return {GEAR_AXE, 4};
    case 300: case 301: return {GEAR_ARMOR, 1};
    case 304: case 305: case 316: case 317: return {GEAR_ARMOR, 2};
    case 308: case 309: return {GEAR_ARMOR, 3};
    case 312: case 313: return {GEAR_ARMOR, 4};
    case 359: return {GEAR_SHEARS, 1};
    case 280: return {GEAR_STICK, 1};
    default: return {GEAR_NONE, 0};
    }
}
static bool owns_equal_or_better(ShGear g, const int *owned, int count) {
    if (g.kind == GEAR_NONE) return false;
    for (int i = 0; i < count; i++) {
        ShGear o = gear_for(owned[i]);
        if (o.kind == g.kind && o.tier >= g.tier) return true;
    }
    return false;
}
static bool is_duplicate(int kind, int slot, int id, const ShCost &cost, const int *owned, int count) {
    return kind == KIND_ITEMS && slot >= NAV_SLOTS && cost_valid(cost) && owns_equal_or_better(gear_for(id), owned, count);
}
static int resource_for(int id) {
    for (int r = 0; r < RES_COUNT; r++)
        if (RESOURCE_ITEM_IDS[r] == id) return r;
    return -1;
}

// ------------------------------------------------------------------------------------------------------------
// geometry (vanilla ContainerChest / GuiChest / GuiScreen.drawHoveringText, GUI units)
// ------------------------------------------------------------------------------------------------------------
static inline int slot_x(int slot) { return 8 + (slot % 9) * SLOT_SIZE; }
static inline int slot_y(int slot) { return 18 + (slot / 9) * SLOT_SIZE; }
static int slot_at(int gx, int gy, int left, int top, int rows) {
    int x = gx - left - 8 + 1, y = gy - top - 18 + 1;
    if (x < 0 || y < 0 || rows <= 0) return -1;
    int col = x / SLOT_SIZE, row = y / SLOT_SIZE;
    if (col >= 9 || row >= rows) return -1;
    return row * 9 + col;
}
static int container_slot_at(int gx, int gy, int left, int top, int rows) {
    int shop = slot_at(gx, gy, left, top, rows);
    if (shop >= 0 || rows <= 0) return shop;
    int x = gx - left - 8 + 1;
    if (x < 0 || x / SLOT_SIZE >= 9) return -1;
    int col = x / SLOT_SIZE;
    int shift = (rows - 4) * SLOT_SIZE;
    int main = gy - top - (103 + shift) + 1;
    if (main >= 0 && main < 3 * SLOT_SIZE) return rows * 9 + (main / SLOT_SIZE) * 9 + col;
    int hotbar = gy - top - (161 + shift) + 1;
    if (hotbar >= 0 && hotbar < SLOT_SIZE) return rows * 9 + 27 + col;
    return -1;
}
struct ShBox { float left, top, right, bottom; };
static inline bool box_empty(const ShBox &b) { return b.right <= b.left || b.bottom <= b.top; }
static ShBox tooltip_box(int mx, int my, int sw, int sh, int text_w, int lines) {
    int x = mx + 12, y = my - 12, h = 8;
    if (lines > 1) h += 2 + (lines - 1) * 10;
    if (x + text_w > sw) x -= 28 + text_w;
    if (y + h + 6 > sh) y = sh - h - 6;
    return ShBox{(float)(x - 4), (float)(y - 4), (float)(x + text_w + 4), (float)(y + h + 4)};
}
static int subtract(const ShBox &sq, const ShBox &cut, ShBox out[4]) {
    if (box_empty(cut) || cut.right <= sq.left || cut.left >= sq.right || cut.bottom <= sq.top || cut.top >= sq.bottom) {
        out[0] = sq;
        return 1;
    }
    int n = 0;
    if (cut.top > sq.top) out[n++] = ShBox{sq.left, sq.top, sq.right, cut.top};
    if (cut.bottom < sq.bottom) out[n++] = ShBox{sq.left, cut.bottom, sq.right, sq.bottom};
    float top = cut.top > sq.top ? cut.top : sq.top;
    float bottom = cut.bottom < sq.bottom ? cut.bottom : sq.bottom;
    if (cut.left > sq.left) out[n++] = ShBox{sq.left, top, cut.left, bottom};
    if (cut.right < sq.right) out[n++] = ShBox{cut.right, top, sq.right, bottom};
    return n;
}

// ------------------------------------------------------------------------------------------------------------
// mouse in the game window (user32 by name: the import table only lists what the engine needs)
// ------------------------------------------------------------------------------------------------------------
struct ShPoint { int x, y; };
struct ShRect { int left, top, right, bottom; };
typedef BOOL(WINAPI *ShGetCursorPos)(ShPoint *);
typedef BOOL(WINAPI *ShScreenToClient)(HWND, ShPoint *);
typedef BOOL(WINAPI *ShGetClientRect)(HWND, ShRect *);
typedef short(WINAPI *ShGetKeyState)(int);
typedef DWORD(WINAPI *ShGetMessagePos)(void);
static ShGetMessagePos p_get_message_pos;
static ShGetCursorPos p_get_cursor_pos;
static ShScreenToClient p_screen_to_client;
static ShGetClientRect p_get_client_rect;
static ShGetKeyState p_get_key_state;
static bool s_user32_tried;
static void resolve_user32() {
    if (s_user32_tried) return;
    s_user32_tried = true;
    HMODULE u = GetModuleHandleA("user32");
    if (!u) return;
    p_get_cursor_pos = (ShGetCursorPos)GetProcAddress(u, "GetCursorPos");
    p_screen_to_client = (ShScreenToClient)GetProcAddress(u, "ScreenToClient");
    p_get_client_rect = (ShGetClientRect)GetProcAddress(u, "GetClientRect");
    p_get_key_state = (ShGetKeyState)GetProcAddress(u, "GetKeyState");
    p_get_message_pos = (ShGetMessagePos)GetProcAddress(u, "GetMessagePos");
}
// cursor in client pixels and the client size of the game window (the foreground window of this process).
// at_message: where the cursor was when the message being handled was posted (GetMessagePos: the click's own
// position, as Stitch's WM_LBUTTONDOWN lParam; LWJGL pumps messages once a frame, the live cursor may have moved
// on by then); otherwise the live cursor.
static bool cursor_in_window(int *x, int *y, int *w, int *h, bool at_message = false) {
    resolve_user32();
    if (!p_get_cursor_pos || !p_screen_to_client || !p_get_client_rect) return false;
    if (at_message && !p_get_message_pos) return false;
    HWND hwnd = GetForegroundWindow();
    if (!hwnd) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid || pid != GetCurrentProcessId()) return false;
    ShRect rc = {};
    ShPoint pt = {};
    if (!p_get_client_rect(hwnd, &rc) || rc.right <= 0 || rc.bottom <= 0) return false;
    if (at_message) {
        DWORD pos = p_get_message_pos();
        pt.x = (short)(pos & 0xffff);
        pt.y = (short)(pos >> 16);
        if (!p_screen_to_client(hwnd, &pt)) return false;
    } else if (!p_get_cursor_pos(&pt) || !p_screen_to_client(hwnd, &pt)) {
        return false;
    }
    *x = pt.x;
    *y = pt.y;
    *w = rc.right;
    *h = rc.bottom;
    return true;
}
static bool shift_down() {
    resolve_user32();
    return p_get_key_state && (p_get_key_state(0x10) & 0x8000) != 0;   // VK_SHIFT
}
// the left button as this thread's message queue last saw it (a safety net for a release the input hook missed)
static bool left_down() {
    resolve_user32();
    return !p_get_key_state || (p_get_key_state(0x01) & 0x8000) != 0;   // VK_LBUTTON
}

// ------------------------------------------------------------------------------------------------------------
// Java members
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
static inline void del(J &j, jobject o) {
    if (o) j.t->DeleteLocalRef(j.env, o);
}

static bool s_looked_up, s_core_ok, s_lore_ok, s_tips_ok, s_sidebar_ok;
static jfieldID f_gui_left, f_gui_top, f_width, f_height, f_inventory_slots, f_window_id, f_armor, f_font, f_advanced;
static jmethodID m_get_size, m_get_name, m_get_tag, m_has_key, m_get_compound, m_get_tag_list, m_get_string_at, m_tooltip,
    m_list_to_array, m_coll_to_array, m_get_scoreboard, m_objective_in_slot, m_obj_display_name, m_sorted_scores, m_score_name,
    m_players_team, m_format_name, m_render_type, m_enum_name;
static jclass c_container, c_list, c_collection, c_scoreboard, c_objective, c_score, c_enum;
static jobject g_str_display, g_str_lore;   // global refs: "display", "Lore"

static jobject global_string(J &j, const char *s) {
    jobject local = j.t->NewStringUTF(j.env, s);
    if (exc(j) || !local) return 0;
    jobject g = j.t->NewGlobalRef(j.env, local);
    del(j, local);
    return g;
}

static void lookup(J &j) {
    if (s_looked_up) return;
    s_looked_up = true;   // one attempt per session: a missing member must not retry (and throw) every frame
    Jvm *jvm = j.jvm;
    JIds *ids = j.ids;
    jfieldID fid;
    jmethodID mid;
    jclass cls;
#define SH_FIELD(dst, owner, n0, n1, n2, s0, s1) fid = 0; dst = ext_field(jvm, &fid, owner, {n0, n1, n2}, {s0, s1, s1}, false)
#define SH_METHOD(dst, owner, n0, n1, n2, s0, s1, st) mid = 0; dst = ext_method(jvm, &mid, owner, {n0, n1, n2}, {s0, s1, s1}, st)
#define SH_CLASS(dst, n0, n1) cls = 0; dst = ext_class(jvm, &cls, {n0, n1, n1})
    // GUI geometry (GuiContainer.guiLeft/guiTop, GuiScreen.width/height) and the open window's id
    SH_FIELD(f_gui_left, ids->GuiContainer, "i", "guiLeft", "field_147003_i", "I", "I");
    SH_FIELD(f_gui_top, ids->GuiContainer, "r", "guiTop", "field_147009_r", "I", "I");
    SH_FIELD(f_width, ids->GuiScreen, "l", "width", "field_146294_l", "I", "I");
    SH_FIELD(f_height, ids->GuiScreen, "m", "height", "field_146295_m", "I", "I");
    SH_FIELD(f_inventory_slots, ids->GuiContainer, "h", "inventorySlots", "field_147002_h", "Lxi;", "Lnet/minecraft/inventory/Container;");
    SH_CLASS(c_container, "xi", "net/minecraft/inventory/Container");
    SH_FIELD(f_window_id, c_container, "d", "windowId", "field_75152_c", "I", "I");
    // the chest inventory: size and title (IWorldNameable.getName)
    SH_METHOD(m_get_size, ids->IInventory, "o_", "getSizeInventory", "func_70302_i_", "()I", "()I", false);
    SH_METHOD(m_get_name, ids->IInventory, "e_", "getName", "func_70005_c_", "()Ljava/lang/String;", "()Ljava/lang/String;", false);
    // the player's armour (main inventory is in the ID table)
    SH_FIELD(f_armor, ids->InventoryPlayer, "b", "armorInventory", "field_70460_b", "[Lzx;", "[Lnet/minecraft/item/ItemStack;");
    // lore: tag.display.Lore
    SH_METHOD(m_get_tag, ids->ItemStack, "o", "getTagCompound", "func_77978_p", "()Ldn;", "()Lnet/minecraft/nbt/NBTTagCompound;", false);
    SH_METHOD(m_has_key, ids->NBTTagCompound, "b", "hasKey", "func_150297_b", "(Ljava/lang/String;I)Z", "(Ljava/lang/String;I)Z", false);
    SH_METHOD(m_get_compound, ids->NBTTagCompound, "m", "getCompoundTag", "func_74775_l", "(Ljava/lang/String;)Ldn;",
              "(Ljava/lang/String;)Lnet/minecraft/nbt/NBTTagCompound;", false);
    SH_METHOD(m_get_tag_list, ids->NBTTagCompound, "c", "getTagList", "func_150295_c", "(Ljava/lang/String;I)Ldu;",
              "(Ljava/lang/String;I)Lnet/minecraft/nbt/NBTTagList;", false);
    SH_METHOD(m_get_string_at, ids->NBTTagList, "f", "getStringTagAt", "func_150307_f", "(I)Ljava/lang/String;", "(I)Ljava/lang/String;", false);
    // tooltip size: ItemStack.getTooltip(player, advanced) measured with Minecraft.fontRendererObj
    SH_METHOD(m_tooltip, ids->ItemStack, "a", "getTooltip", "func_82840_a", "(Lwn;Z)Ljava/util/List;",
              "(Lnet/minecraft/entity/player/EntityPlayer;Z)Ljava/util/List;", false);
    SH_FIELD(f_font, ids->Minecraft, "k", "fontRendererObj", "field_71466_p", "Lavn;", "Lnet/minecraft/client/gui/FontRenderer;");
    SH_FIELD(f_advanced, ids->GameSettings, "y", "advancedItemTooltips", "field_82882_x", "Z", "Z");
    SH_CLASS(c_list, "java/util/List", "java/util/List");
    SH_METHOD(m_list_to_array, c_list, "toArray", "toArray", "toArray", "()[Ljava/lang/Object;", "()[Ljava/lang/Object;", false);
    SH_CLASS(c_collection, "java/util/Collection", "java/util/Collection");
    SH_METHOD(m_coll_to_array, c_collection, "toArray", "toArray", "toArray", "()[Ljava/lang/Object;", "()[Ljava/lang/Object;", false);
    // sidebar (Bed Wars game check)
    SH_METHOD(m_get_scoreboard, ids->World, "Z", "getScoreboard", "func_96441_U", "()Lauo;", "()Lnet/minecraft/scoreboard/Scoreboard;", false);
    SH_CLASS(c_scoreboard, "auo", "net/minecraft/scoreboard/Scoreboard");
    SH_CLASS(c_objective, "auk", "net/minecraft/scoreboard/ScoreObjective");
    SH_CLASS(c_score, "aum", "net/minecraft/scoreboard/Score");
    SH_METHOD(m_objective_in_slot, c_scoreboard, "a", "getObjectiveInDisplaySlot", "func_96539_a", "(I)Lauk;",
              "(I)Lnet/minecraft/scoreboard/ScoreObjective;", false);
    SH_METHOD(m_sorted_scores, c_scoreboard, "i", "getSortedScores", "func_96534_i", "(Lauk;)Ljava/util/Collection;",
              "(Lnet/minecraft/scoreboard/ScoreObjective;)Ljava/util/Collection;", false);
    SH_METHOD(m_players_team, c_scoreboard, "h", "getPlayersTeam", "func_96509_i", "(Ljava/lang/String;)Laul;",
              "(Ljava/lang/String;)Lnet/minecraft/scoreboard/ScorePlayerTeam;", false);
    SH_METHOD(m_obj_display_name, c_objective, "d", "getDisplayName", "func_96678_d", "()Ljava/lang/String;", "()Ljava/lang/String;", false);
    SH_METHOD(m_render_type, c_objective, "e", "getRenderType", "func_178766_e", "()Lauu$a;",
              "()Lnet/minecraft/scoreboard/IScoreObjectiveCriteria$EnumRenderType;", false);
    SH_CLASS(c_enum, "java/lang/Enum", "java/lang/Enum");
    SH_METHOD(m_enum_name, c_enum, "name", "name", "name", "()Ljava/lang/String;", "()Ljava/lang/String;", false);
    SH_METHOD(m_score_name, c_score, "e", "getPlayerName", "func_96653_e", "()Ljava/lang/String;", "()Ljava/lang/String;", false);
    SH_METHOD(m_format_name, ids->ScorePlayerTeam, "a", "formatPlayerName", "func_96667_a", "(Lauq;Ljava/lang/String;)Ljava/lang/String;",
              "(Lnet/minecraft/scoreboard/Team;Ljava/lang/String;)Ljava/lang/String;", true);
#undef SH_FIELD
#undef SH_METHOD
#undef SH_CLASS
    exc(j);
    g_str_display = global_string(j, "display");
    g_str_lore = global_string(j, "Lore");

    s_core_ok = ids->Minecraft_currentScreen && ids->GuiChest && ids->GuiChest_lowerChestInventory && ids->IInventory_getStackInSlot &&
                ids->ItemStack_getItem && ids->Item && ids->Item_getIdFromItem && ids->ItemStack_stackSize && ids->ItemStack_metadata &&
                ids->EntityPlayer_inventory && ids->InventoryPlayer_mainInventory && ids->InventoryPlayer_itemStack &&
                ids->GuiContainer_handleMouseClick && f_gui_left && f_gui_top && f_width && f_height && f_inventory_slots &&
                f_window_id && m_get_size && m_get_name && f_armor;
    s_lore_ok = m_get_tag && m_has_key && m_get_compound && m_get_tag_list && m_get_string_at && ids->NBTTagList_tagCount &&
                g_str_display && g_str_lore;
    s_tips_ok = m_tooltip && f_font && ids->Minecraft_gameSettings && f_advanced && ids->FontRenderer_getStringWidth && m_list_to_array;
    s_sidebar_ok = m_get_scoreboard && m_objective_in_slot && m_obj_display_name && m_sorted_scores && m_score_name && m_players_team &&
                   m_format_name && ids->ScorePlayerTeam && m_coll_to_array && m_render_type && m_enum_name;
    (void)0;
}

static bool begin(J &j, Ctx *ctx, int frame) {
    if (!ctx || !ctx->jvm || !ctx->minecraft || !ctx->player || !ctx->world) return false;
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
    if (!s_core_ok || !s_lore_ok) {
        j.t->PopLocalFrame(j.env, 0);
        return false;
    }
    return true;
}
static void end(J &j) {
    exc(j);
    j.t->PopLocalFrame(j.env, 0);
}

// a Java string as plain text (at most `max` UTF-16 units read; `strict`: a longer string reads as empty, as
// Stitch's bounded JavaText::Copy)
static int read_plain(J &j, jobject s, char *out, int cap, int max, bool ascii_only, bool strict = false) {
    out[0] = 0;
    if (!s) return 0;
    jsize n = j.t->GetStringLength(j.env, (jstring)s);
    if (exc(j) || n <= 0) return 0;
    if (strict && n > max) return 0;
    jchar buf[LORE_MAX_UNITS];
    if (n > max) n = max;
    if (n > LORE_MAX_UNITS) n = LORE_MAX_UNITS;
    j.t->GetStringRegion(j.env, (jstring)s, 0, n, buf);
    if (exc(j)) return 0;
    return plain(buf, n, out, cap, ascii_only);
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

// ------------------------------------------------------------------------------------------------------------
// Bed Wars game check from the sidebar (BedwarsContextPolicy::InGame)
// ------------------------------------------------------------------------------------------------------------
static bool s_in_game;
static u64 s_in_game_at;
static int team_label(const char *row) {
    static const char *const labels[] = {"r red:", "b blue:", "g green:", "y yellow:", "a aqua:", "w white:", "p pink:", "s gray:"};
    for (int i = 0; i < 8; i++)
        if (starts(row, labels[i])) return i;
    return starts(row, "s grey:") ? 7 : -1;
}
static bool read_in_game(J &j) {
    if (!s_sidebar_ok) return false;
    if (j.t->PushLocalFrame(j.env, 64) < 0) {
        exc(j);
        return false;
    }
    bool in_game = false;
    char text[96];
    jobject sb = j.t->CallObjectMethod(j.env, (jobject)j.ctx->world, m_get_scoreboard);
    bool usable = !exc(j) && sb;
    // Stitch EmeraldTimerScoreboard: the plain sidebar (slot 1) only, never with a team-coloured sidebar (slots 3..18)
    // shown, and its objective must render as INTEGER
    for (int slot = 3; usable && slot < 19; slot++) {
        jobject colored = j.t->CallObjectMethod(j.env, sb, m_objective_in_slot, slot);
        if (exc(j) || colored) usable = false;
        del(j, colored);
    }
    jobject obj = usable ? j.t->CallObjectMethod(j.env, sb, m_objective_in_slot, 1) : 0;
    if (usable && !exc(j) && obj) {
        jobject render = j.t->CallObjectMethod(j.env, obj, m_render_type);
        jobject render_name = (!exc(j) && render) ? j.t->CallObjectMethod(j.env, render, m_enum_name) : 0;
        usable = !exc(j) && render_name && read_plain(j, render_name, text, sizeof text, 32, true) && equals(text, "integer");
        del(j, render_name);
        del(j, render);
    }
    jobject title = (usable && !exc(j) && obj) ? j.t->CallObjectMethod(j.env, obj, m_obj_display_name) : 0;
    if (usable && !exc(j) && title && read_plain(j, title, text, sizeof text, 64, true) && equals(text, "bed wars")) {
        jobject coll = j.t->CallObjectMethod(j.env, sb, m_sorted_scores, obj);
        jobjectArray arr = (!exc(j) && coll) ? (jobjectArray)j.t->CallObjectMethod(j.env, coll, m_coll_to_array) : 0;
        jsize n = (!exc(j) && arr) ? j.t->GetArrayLength(j.env, arr) : 0;
        if (exc(j) || n < 0) n = 0;
        if (n > 64) n = 64;
        unsigned teams = 0;
        bool waiting = false;
        for (jsize i = 0; i < n && !waiting; i++) {
            jobject score = j.t->GetObjectArrayElement(j.env, arr, i);
            if (exc(j) || !score) continue;
            jobject name = j.t->CallObjectMethod(j.env, score, m_score_name);
            jobject team = (!exc(j) && name) ? j.t->CallObjectMethod(j.env, sb, m_players_team, name) : 0;
            jobject row = (!exc(j) && name) ? j.t->CallStaticObjectMethod(j.env, j.ids->ScorePlayerTeam, m_format_name, team, name) : 0;
            if (!exc(j) && row && read_plain(j, row, text, sizeof text, 80, true)) {
                if (starts(text, "starting in ") || starts(text, "waiting")) waiting = true;
                int t = team_label(text);
                if (t >= 0) teams |= 1u << t;
            }
            del(j, row);
            del(j, team);
            del(j, name);
            del(j, score);
        }
        int count = 0;
        for (; teams; teams &= teams - 1) count++;
        in_game = !waiting && count >= 2;
    }
    exc(j);
    j.t->PopLocalFrame(j.env, 0);
    return in_game;
}
static bool in_bedwars_game(J &j, u64 now) {
    if (s_in_game_at == 0 || now - s_in_game_at >= SIDEBAR_MS) {
        s_in_game = read_in_game(j);
        s_in_game_at = now;
    }
    return s_in_game;
}

// ------------------------------------------------------------------------------------------------------------
// lore cost (first priced line) and a hash of the lore (tooltip cache key)
// ------------------------------------------------------------------------------------------------------------
static bool read_lore_cost(J &j, jobject stack, ShCost &cost, u64 &hash) {
    cost = ShCost{-1, 0};
    hash = 0;
    jobject tag = j.t->CallObjectMethod(j.env, stack, m_get_tag);
    if (exc(j) || !tag) return false;
    bool read = false;
    jboolean has_display = j.t->CallBooleanMethod(j.env, tag, m_has_key, g_str_display, 10);
    if (exc(j)) has_display = (jboolean)0;
    if (has_display) {
        jobject disp = j.t->CallObjectMethod(j.env, tag, m_get_compound, g_str_display);
        if (!exc(j) && disp) {
            jboolean has_lore = j.t->CallBooleanMethod(j.env, disp, m_has_key, g_str_lore, 9);
            if (exc(j)) has_lore = (jboolean)0;
            if (has_lore) {
                jobject list = j.t->CallObjectMethod(j.env, disp, m_get_tag_list, g_str_lore, 8);
                if (!exc(j) && list) {
                    int n = j.t->CallIntMethod(j.env, list, j.ids->NBTTagList_tagCount);
                    if (exc(j) || n < 0) n = 0;
                    if (n > LORE_MAX_LINES) n = LORE_MAX_LINES;   // Stitch reads the first 16 lines only
                    read = true;
                    hash = 1469598103934665603ull ^ (u64)n;
                    char line[LORE_MAX_UNITS + 1];
                    for (int i = 0; i < n; i++) {
                        jobject s = j.t->CallObjectMethod(j.env, list, m_get_string_at, i);
                        if (exc(j)) break;   // Stitch: a failed line ends the read, the lines before it count
                        int len = read_plain(j, s, line, sizeof line, LORE_MAX_UNITS, false, true);
                        del(j, s);
                        for (int k = 0; k < len; k++) hash = (hash ^ (unsigned char)line[k]) * 1099511628211ull;
                        hash = (hash ^ 0xff) * 1099511628211ull;
                        if (!cost_valid(cost)) cost = parse_cost_line(line, len);
                    }
                    del(j, list);
                }
            }
            del(j, disp);
        }
    }
    del(j, tag);
    exc(j);
    if (!read) cost = ShCost{-1, 0};
    return read;
}

// ------------------------------------------------------------------------------------------------------------
// tooltip size (the overlay cuts the hovered item's tooltip out of the squares)
// ------------------------------------------------------------------------------------------------------------
struct TipKey { int id, meta, count; u64 lore; };
static TipKey g_tip_keys[TIP_SLOTS];
static ShTip g_tip_cache[TIP_SLOTS];
static u64 g_tips_full_at;              // every REFRESH_MS all tooltips are measured again (Stitch g_tipsFullAt)
static int g_tips_window = -1;
static jboolean g_tips_advanced;
static bool g_logged_tip_failed;

struct TipReader { bool ready; jobject player, font; jboolean advanced; };
static void begin_tips(J &j, TipReader &r) {
    r.ready = false;
    r.player = (jobject)j.ctx->player;
    r.font = 0;
    r.advanced = (jboolean)0;
    if (!s_tips_ok) return;
    r.font = j.t->GetObjectField(j.env, (jobject)j.ctx->minecraft, f_font);
    if (exc(j) || !r.font) return;
    jobject gs = j.t->GetObjectField(j.env, (jobject)j.ctx->minecraft, j.ids->Minecraft_gameSettings);
    if (!exc(j) && gs) {
        r.advanced = j.t->GetBooleanField(j.env, gs, f_advanced);
        if (exc(j)) r.advanced = (jboolean)0;
        del(j, gs);
    }
    r.ready = true;
}
// inside the caller's local frame. A failed ask leaves present = true, lines = 0: the squares then draw whole.
static void measure_tip(J &j, const TipReader &r, jobject stack, ShTip &out) {
    out.width = 0;
    out.lines = 0;
    out.present = true;
    if (!r.ready || !stack) return;
    jobject list = j.t->CallObjectMethod(j.env, stack, m_tooltip, r.player, r.advanced);
    bool clean = !exc(j) && list;
    jobjectArray lines = clean ? (jobjectArray)j.t->CallObjectMethod(j.env, list, m_list_to_array) : 0;
    clean = clean && !exc(j) && lines;
    jsize n = clean ? j.t->GetArrayLength(j.env, lines) : 0;
    clean = clean && !exc(j) && n > 0 && n <= 64;
    jint widest = 0;
    for (jsize i = 0; clean && i < n; i++) {
        jobject line = j.t->GetObjectArrayElement(j.env, lines, i);
        clean = !exc(j) && line;
        if (clean) {
            jint w = j.t->CallIntMethod(j.env, r.font, j.ids->FontRenderer_getStringWidth, line);
            clean = !exc(j);
            if (clean && w > widest) widest = w;
        }
        del(j, line);
    }
    del(j, lines);
    del(j, list);
    if (!clean) {
        if (!g_logged_tip_failed) {
            g_logged_tip_failed = true;
            (void)0;
        }
        return;
    }
    out.width = (unsigned short)(widest > 0xffff ? 0xffff : widest);
    out.lines = (unsigned char)n;
}
// the remembered tooltip when `reuse` and the item did not change, else measured now (and remembered)
static void tip_for(J &j, const TipReader &r, jobject stack, const TipKey &key, bool reuse, int index, ShTip &out) {
    if (index < 0 || index >= TIP_SLOTS) return measure_tip(j, r, stack, out);
    const TipKey &k = g_tip_keys[index];
    if (reuse && g_tip_cache[index].present && k.id == key.id && k.meta == key.meta && k.count == key.count && k.lore == key.lore) {
        out = g_tip_cache[index];
        return;
    }
    measure_tip(j, r, stack, out);
    g_tip_cache[index] = out;
    g_tip_keys[index] = key;
}

// ------------------------------------------------------------------------------------------------------------
// window read (ShopHelper ReadShop). Fills `next` when a Bed Wars shop window is open; false otherwise.
// ------------------------------------------------------------------------------------------------------------
static bool read_shop(J &j, ShView &next, bool measure_tips, u64 now) {
    JIds *ids = j.ids;
    next.open = false;
    jobject screen = j.t->GetObjectField(j.env, (jobject)j.ctx->minecraft, ids->Minecraft_currentScreen);
    if (exc(j) || !screen) return false;
    bool chest = j.t->IsInstanceOf(j.env, screen, ids->GuiChest);
    if (exc(j) || !chest) return false;
    jobject lower = j.t->GetObjectField(j.env, screen, ids->GuiChest_lowerChestInventory);
    if (exc(j) || !lower) return false;

    char title[80];
    jobject jtitle = j.t->CallObjectMethod(j.env, lower, m_get_name);
    if (exc(j) || !jtitle) return false;
    int tlen = read_plain(j, jtitle, title, sizeof title, TITLE_MAX_UNITS, false, true);
    del(j, jtitle);
    if (tlen <= 0) return false;
    ShShop shop = classify_title(title);
    if (shop.kind == KIND_NONE) return false;
    bool exact_quick_buy = equals(title, "quick buy");
    bool in_game = false;
    if (!shop.distinctive || exact_quick_buy) in_game = in_bedwars_game(j, now);
    if (!shop.distinctive && !in_game) return false;

    int size = j.t->CallIntMethod(j.env, lower, m_get_size);
    if (exc(j) || size <= 0 || size > MAX_SHOP_SLOTS || size % 9 != 0) return false;
    next.kind = shop.kind;
    next.rows = size / 9;
    next.gui_left = j.t->GetIntField(j.env, screen, f_gui_left);
    next.gui_top = j.t->GetIntField(j.env, screen, f_gui_top);
    next.gui_w = j.t->GetIntField(j.env, screen, f_width);
    next.gui_h = j.t->GetIntField(j.env, screen, f_height);
    if (exc(j)) return false;
    jobject container = j.t->GetObjectField(j.env, screen, f_inventory_slots);
    if (exc(j) || !container) return false;
    next.window_id = j.t->GetIntField(j.env, container, f_window_id);
    del(j, container);
    if (exc(j) || next.gui_w <= 0 || next.gui_h <= 0 || next.window_id < 0) return false;
    next.click_ready = size == 27 || size == 54;
    next.quick_buy = exact_quick_buy && in_game && size == 54;

    // your currencies and every gear item you hold or wear
    int counts[RES_COUNT] = {};
    int owned[40];
    int owned_count = 0;
    jobject inv = j.t->GetObjectField(j.env, (jobject)j.ctx->player, ids->EntityPlayer_inventory);
    if (exc(j) || !inv) return false;
    jobjectArray main_inv = (jobjectArray)j.t->GetObjectField(j.env, inv, ids->InventoryPlayer_mainInventory);
    jobjectArray armor = (jobjectArray)j.t->GetObjectField(j.env, inv, f_armor);
    if (exc(j) || !main_inv) return false;
    jsize main_n = j.t->GetArrayLength(j.env, main_inv);
    jsize armor_n = armor ? j.t->GetArrayLength(j.env, armor) : 0;
    if (exc(j)) return false;
    if (main_n > 36) main_n = 36;
    if (armor_n > 4) armor_n = 4;
    for (jsize i = 0; i < main_n + armor_n && owned_count < 40; i++) {
        jobject st = i < main_n ? j.t->GetObjectArrayElement(j.env, main_inv, i) : j.t->GetObjectArrayElement(j.env, armor, i - main_n);
        if (exc(j)) return false;
        if (!st) continue;
        int id = item_id_of(j, st);
        int n = j.t->GetIntField(j.env, st, ids->ItemStack_stackSize);
        if (exc(j)) n = 0;
        del(j, st);
        if (id <= 0) continue;
        int r = resource_for(id);
        if (r >= 0 && n > 0) counts[r] += n;
        owned[owned_count++] = id;
    }

    TipReader tips = {};
    bool measure = measure_tips && shop_helper_highlight.value;
    if (measure) begin_tips(j, tips);
    // a read within REFRESH_MS of the last full measure reuses the size of every unchanged item (Stitch ReadShop)
    bool reuse_tips = measure && tips.ready && g_tips_full_at != 0 && now - g_tips_full_at < REFRESH_MS &&
                      g_tips_window == next.window_id && g_tips_advanced == tips.advanced;
    if (measure && tips.ready && !reuse_tips) {
        g_tips_full_at = now;
        g_tips_window = next.window_id;
        g_tips_advanced = tips.advanced;
        for (int i = 0; i < TIP_SLOTS; i++) g_tip_cache[i].present = false;
    }
    bool want_identity = shop_helper_hotkeys.value && next.quick_buy;
    for (int slot = 0; slot < size; slot++) {
        if (j.t->PushLocalFrame(j.env, 32) < 0) {
            exc(j);
            return false;
        }
        ShSlot v = {};
        v.cost = ShCost{-1, 0};
        jobject stack = j.t->CallObjectMethod(j.env, lower, ids->IInventory_getStackInSlot, slot);
        if (!exc(j) && stack) {
            v.item_id = item_id_of(j, stack);
            int meta = j.t->GetIntField(j.env, stack, ids->ItemStack_metadata);
            int count = j.t->GetIntField(j.env, stack, ids->ItemStack_stackSize);
            if (exc(j)) meta = count = 0;
            if (v.item_id > 0 && want_identity) {
                v.meta = meta;
                v.count = count;
            }
            u64 lore_hash = 0;
            bool lore_read = v.item_id > 0 && read_lore_cost(j, stack, v.cost, lore_hash);
            int r = v.cost.resource;
            bool affordable = cost_valid(v.cost) && r >= 0 && r < RES_COUNT && counts[r] >= v.cost.amount;
            v.affordable = affordable;
            v.duplicate = is_duplicate(shop.kind, slot, v.item_id, v.cost, owned, owned_count);
            v.highlight = shop.kind != KIND_NONE && affordable && !v.duplicate;
            if (measure && v.item_id > 0) {
                TipKey key = {v.item_id, meta, count, lore_read ? lore_hash : 0};
                tip_for(j, tips, stack, key, reuse_tips, slot, next.tips[slot]);
            }
        }
        bool clean = !exc(j);
        j.t->PopLocalFrame(j.env, 0);
        if (!clean) return false;
        next.slots[slot] = v;
    }
    // your own inventory under the shop: its tooltips cover shop squares too (27 main slots, then the hotbar;
    // the inventory array holds the hotbar first)
    if (measure && tips.ready && main_n >= PLAYER_SLOTS) {
        for (int p = 0; p < PLAYER_SLOTS && size + p < TIP_SLOTS; p++) {
            if (j.t->PushLocalFrame(j.env, 16) < 0) {
                exc(j);
                break;
            }
            jobject st = j.t->GetObjectArrayElement(j.env, main_inv, p < 27 ? 9 + p : p - 27);
            if (!exc(j) && st) {
                int meta = j.t->GetIntField(j.env, st, ids->ItemStack_metadata);
                int count = j.t->GetIntField(j.env, st, ids->ItemStack_stackSize);
                if (exc(j)) meta = count = 0;
                TipKey key = {item_id_of(j, st), meta, count, 0};
                tip_for(j, tips, st, key, reuse_tips, size + p, next.tips[size + p]);
            }
            bool clean = !exc(j);
            j.t->PopLocalFrame(j.env, 0);
            if (!clean) break;
        }
    }
    next.open = true;
    return true;
}

// ------------------------------------------------------------------------------------------------------------
// purchase click: checked against the live window first (InventoryTransaction::Action + ServerClick)
// ------------------------------------------------------------------------------------------------------------
static bool s_logged_purchase, s_logged_refused;
static bool run_purchase(J &j, int window_id, int slot, int item_id, int meta, int count, bool identity) {
    JIds *ids = j.ids;
    bool sent = false;
    if (j.t->PushLocalFrame(j.env, 32) < 0) {
        exc(j);
        return false;
    }
    do {
        jobject screen = j.t->GetObjectField(j.env, (jobject)j.ctx->minecraft, ids->Minecraft_currentScreen);
        if (exc(j) || !screen) break;
        jboolean chest = j.t->IsInstanceOf(j.env, screen, ids->GuiChest);
        if (exc(j) || !chest) break;
        jobject container = j.t->GetObjectField(j.env, screen, f_inventory_slots);
        if (exc(j) || !container) break;
        int wid = j.t->GetIntField(j.env, container, f_window_id);
        if (exc(j) || wid != window_id) break;
        jobject lower = j.t->GetObjectField(j.env, screen, ids->GuiChest_lowerChestInventory);
        if (exc(j) || !lower) break;
        int size = j.t->CallIntMethod(j.env, lower, m_get_size);
        if (exc(j) || slot < 0 || slot >= size) break;
        jobject stack = j.t->CallObjectMethod(j.env, lower, ids->IInventory_getStackInSlot, slot);
        if (exc(j) || !stack || item_id_of(j, stack) != item_id) break;
        int m = j.t->GetIntField(j.env, stack, ids->ItemStack_metadata);
        int c = j.t->GetIntField(j.env, stack, ids->ItemStack_stackSize);
        if (exc(j) || c <= 0) break;   // Stitch Action::Identity: an empty stack is no item
        if (identity && (m != meta || c != count)) break;
        // nothing on the cursor (a middle click never moves items outside creative, the cursor must stay empty)
        jobject inv = j.t->GetObjectField(j.env, (jobject)j.ctx->player, ids->EntityPlayer_inventory);
        if (exc(j) || !inv) break;
        jobject cursor = j.t->GetObjectField(j.env, inv, ids->InventoryPlayer_itemStack);
        if (exc(j) || cursor) break;
        java_gui_container_handle_mouse_click(j.jvm, screen, slot, 2, 3);   // windowClick(windowId, slot, 2, 3)
        sent = !exc(j);
    } while (0);
    exc(j);
    j.t->PopLocalFrame(j.env, 0);
    if (sent && !s_logged_purchase) {
        s_logged_purchase = true;
        (void)0;
    } else if (!sent && !s_logged_refused) {
        s_logged_refused = true;
        (void)0;
    }
    return sent;
}

// Quick Buy grid: the one priced, non-duplicate slot (9..44) showing the target's icon (ShopHelperHotkeyPolicy)
static int unique_purchase_slot(const ShView &v, int target) {
    if (target < 0 || target >= HOTKEYS) return -1;
    int wanted = HOTKEY_ITEM_IDS[target], found = -1;
    for (int s = 0; s < MAX_SHOP_SLOTS; s++) {
        if (v.slots[s].item_id != wanted) continue;
        if (found >= 0) return -1;
        found = s;
    }
    return found >= 9 && found < 45 && cost_valid(v.slots[found].cost) && !v.slots[found].duplicate ? found : -1;
}

// ------------------------------------------------------------------------------------------------------------
// hold to spam buy: one purchase per "Spam buy delay" on the view read this frame (Frenchify quickbuyTick:
// cooldown = quickbuyDelayMs clamped to 0..400, upgrades 300 ms; Fast Buy replays the click on the hovered slot)
// ------------------------------------------------------------------------------------------------------------
static void run_hold(J &j, const ShView &v, u64 now) {
    ShHold h = g_hold;
    if (!h.active) return;
    bool on_slot = false;
    int cx, cy, cw, ch;
    if (v.gui_w > 0 && v.gui_h > 0 && cursor_in_window(&cx, &cy, &cw, &ch)) {
        int gx = cx * v.gui_w / cw, gy = cy * v.gui_h / ch;   // as the input hook maps a click
        on_slot = slot_at(gx, gy, v.gui_left, v.gui_top, v.rows) == h.slot;
    }
    bool ok = on_slot && v.window_id == h.window_id && h.slot >= NAV_SLOTS && h.slot < v.rows * 9 && h.slot < MAX_SHOP_SLOTS;
    if (ok) {
        const ShSlot &s = v.slots[h.slot];
        ok = s.item_id == h.item_id && cost_valid(s.cost) && s.affordable && !(shop_helper_prevent_duplicates.value && s.duplicate);
    }
    // can no longer afford it, another item / window, cursor moved off, or the click was refused: stop
    if (!ok || !run_purchase(j, h.window_id, h.slot, h.item_id, 0, 0, false)) {
        g_hold.active = false;
        return;
    }
    float delay = shop_helper_spam_delay.value;
    if (!(delay >= 50.0f && delay <= 400.0f)) delay = 100.0f;
    u64 wait = (u64)delay;
    if (v.kind == KIND_UPGRADES && wait < SPAM_UPGRADE_MS) wait = SPAM_UPGRADE_MS;
    if (!h.repeating && wait < SPAM_FIRST_REPEAT_MS) wait = SPAM_FIRST_REPEAT_MS;   // first buy: wait for a real hold
    g_hold.repeating = true;
    g_hold.next_at = now + wait;
}

// ------------------------------------------------------------------------------------------------------------
// screen change (one field read + identity compare per frame)
// ------------------------------------------------------------------------------------------------------------
static void release_last_screen(J &j) {
    if (g_last_screen) j.t->DeleteGlobalRef(j.env, g_last_screen);
    g_last_screen = 0;
}
static bool screen_changed(J &j) {
    jobject screen = j.t->GetObjectField(j.env, (jobject)j.ctx->minecraft, j.ids->Minecraft_currentScreen);
    if (exc(j)) return false;
    bool same = (!screen && !g_last_screen) || (screen && g_last_screen && j.t->IsSameObject(j.env, screen, g_last_screen));
    if (!same) {
        release_last_screen(j);
        if (screen) g_last_screen = j.t->NewGlobalRef(j.env, screen);
    }
    del(j, screen);
    exc(j);
    return !same;
}

// ------------------------------------------------------------------------------------------------------------
// notification
// ------------------------------------------------------------------------------------------------------------
static void push_notice(const char *text) {
    unsigned long long head = notifications_head, n = active_notification_count;
    ShNote *note = &notification_queue[(n + head) % 10];
    note->kind = 1;
    note->age = 0;
    int i = 0;
    for (; text[i] && i < (int)sizeof note->text - 1; i++) note->text[i] = text[i];
    note->text[i] = 0;
    if (n == 10) notifications_head = head + 1;
    else active_notification_count = n + 1;
}

// ------------------------------------------------------------------------------------------------------------
// input (Stitch HandleWindowMessage): chained in front of the client's input handler
// ------------------------------------------------------------------------------------------------------------
struct ShInput {
    int type;   // 1 move, 2 key / button, 3 wheel, 4 raw
    union {
        struct { int x, y; } move;
        struct { int code; char text[4]; unsigned char down, synthetic; char pad[2]; } key;
        struct { float delta; } wheel;
    };
};
static bool (*g_prev_input)(void *event);
static bool g_input_installed;

static inline bool module_on() { return shop_helper_module.enabled == 1; }
static inline bool clickgui_open() { return ptr_to_gui_module_descriptor && ptr_to_gui_module_descriptor[0x14] != 0; }
static inline bool view_fresh(u64 now) { return g_view.open && now - g_view.at <= VIEW_FRESH_MS; }

// configured hotkeys as client key codes (0 = none). Stitch ValidBindings: a key that is not a letter, a key used
// twice or the module's own bind makes the whole set invalid -> all 0
static void hotkey_codes(int out[HOTKEYS]) {
    const KeySetting *keys[HOTKEYS] = {&shop_helper_wool_key, &shop_helper_fireball_key, &shop_helper_golden_apple_key, &shop_helper_ender_pearl_key};
    int bind = *(const int *)((const char *)&shop_helper_module + 0x1c);
    for (int i = 0; i < HOTKEYS; i++) {
        float v = keys[i]->num.value;
        out[i] = (v >= 0.0f && v < 256.0f) ? (int)v : -1;
    }
    for (int i = 0; i < HOTKEYS; i++) {
        if (!out[i]) continue;
        bool bad = out[i] < CLIENT_KEY_A || out[i] >= CLIENT_KEY_A + 26 || out[i] == bind;
        for (int k = 0; k < i; k++)
            if (out[k] == out[i]) bad = true;
        if (bad) {
            for (int k = 0; k < HOTKEYS; k++) out[k] = 0;
            return;
        }
    }
}

static void on_letter(int code, bool down, u64 now) {
    int idx = code - CLIENT_KEY_A;
    if (idx < 0 || idx >= 26) return;
    bool was = g_letter_down[idx] != 0;
    g_letter_down[idx] = down ? 1 : 0;
    if (!down || was) return;   // presses only, no auto-repeat
    if (!module_on() || !shop_helper_hotkeys.value || clickgui_open()) return;
    int codes[HOTKEYS];
    hotkey_codes(codes);
    for (int t = 0; t < HOTKEYS; t++) {
        if (!codes[t] || codes[t] != code) continue;
        if (g_hotkey_pending == -1 || now - g_hotkey_at > REQUEST_MS) {
            g_hotkey_pending = t;
            g_hotkey_at = now;
        } else if (g_hotkey_pending != t) {
            g_hotkey_pending = -2;   // two targets in one update: none
        }
    }
}

static bool shop_input(void *event) {
    bool r = g_prev_input ? g_prev_input(event) : false;
    ShInput *e = (ShInput *)event;
    if (!e || e->type != 2) return r;
    int code = e->key.code;
    bool down = e->key.down != 0;
    if (code == 0 || e->key.synthetic) return r;   // character input / auto clicker
    u64 now = now_ms();
    if (down && code != 4 && code != 5 && module_on() && shop_helper_highlight.value) g_burst_until = now + BURST_MS;   // not X1/X2
    if (code >= CLIENT_KEY_A && code < CLIENT_KEY_A + 26) on_letter(code, down, now);
    if (code != 1) return r;
    if (!down) {
        g_hold.active = false;   // Frenchify WM_LBUTTONUP: the held purchase ends with the button
        if (g_consumed_left) {
            g_consumed_left = false;
            return true;
        }
        return r;
    }
    g_consumed_left = false;
    g_hold.active = false;
    if (r) return r;   // the client (ClickGUI) took it
    if (!module_on() || clickgui_open() ||
        (!shop_helper_direct_click.value && !shop_helper_prevent_duplicates.value && !shop_helper_hold_spam.value))
        return r;
    if (!view_fresh(now) || g_view.gui_w <= 0 || g_view.gui_h <= 0) return r;
    int cx, cy, cw, ch;
    if (!cursor_in_window(&cx, &cy, &cw, &ch, true)) return r;
    int gx = cx * g_view.gui_w / cw, gy = cy * g_view.gui_h / ch;
    int slot = slot_at(gx, gy, g_view.gui_left, g_view.gui_top, g_view.rows);
    if (slot < 0 || slot >= MAX_SHOP_SLOTS) return r;
    const ShSlot &target = g_view.slots[slot];
    if (target.item_id <= 0) return r;
    if (shop_helper_prevent_duplicates.value && target.duplicate) {
        g_consumed_left = true;
        g_duplicate_blocked = true;
        return true;
    }
    // hold to spam buy (Frenchify Fast Buy: the left press is swallowed, its release too, and the purchase is sent as
    // windowClick(windowId, slot, 2, 3) from the game thread): a left press on an affordable priced item below
    // the tab row. The first purchase runs on the next frame, the rest every "Spam buy delay" while held.
    if (shop_helper_hold_spam.value && g_view.click_ready && slot >= NAV_SLOTS && slot < g_view.rows * 9 &&
        cost_valid(target.cost) && target.affordable) {   // a blocked duplicate was swallowed above
        g_request.id = 0;
        g_hold.window_id = g_view.window_id;
        g_hold.slot = slot;
        g_hold.item_id = target.item_id;
        g_hold.next_at = now;
        g_hold.repeating = false;
        g_hold.active = true;
        g_consumed_left = true;
        return true;
    }
    // shift-clicks and clicks while an earlier one still waits reach the game untouched: one purchase per click
    if (shop_helper_direct_click.value && !shift_down() && g_view.click_ready && g_request.id == 0 &&
        slot >= NAV_SLOTS && slot < g_view.rows * 9 && cost_valid(target.cost)) {
        g_request.id = ++g_next_request_id;
        g_request.window_id = g_view.window_id;
        g_request.slot = slot;
        g_request.item_id = target.item_id;
        g_request.at = now;
        g_consumed_left = true;
        return true;
    }
    return r;
}

// chain once; never unchained (another handler may have chained after us). Restoring the game window procedure at
// unload takes the whole chain out of the message path.
static void install_input() {
    if (g_input_installed) return;
    bool (*cur)(void *) = input_input_handler_hooked_into_game;
    if (!cur) return;   // the client has not installed its handler yet
    g_prev_input = cur;
    g_input_installed = true;
    input_input_handler_hooked_into_game = shop_input;
    (void)0;
}

// ------------------------------------------------------------------------------------------------------------
// handlers
// ------------------------------------------------------------------------------------------------------------
struct ToggleEv { char padding_00[8]; Ctx *ctx; void *desc; unsigned char on; };
struct FrameEv { char padding_00[8]; Ctx *ctx; };
struct HudTickEv { int type; int padding_04; void *ctx; unsigned flags; float dt; };
struct HudRenderEv { long long type; void *ctx; void *gui; float dt; };
struct ShRend { void *nvg; double t; int w, h; float sw, sh; float scale; };   // frame_render_target prefix

// Stitch GameThreadUpdate
extern "C" void shop_helper_on_frame(void *event) {
    Ctx *ctx = event ? ((FrameEv *)event)->ctx : nullptr;
    install_input();
    J j;
    if (!begin(j, ctx, 128)) return;
    u64 now = now_ms();

    // the duplicate notice (Stitch Update, tick thread)
    if (g_duplicate_blocked) {
        g_duplicate_blocked = false;
        if (g_last_notice == 0 || now - g_last_notice >= NOTICE_MS) {
            g_last_notice = now;
            push_notice("Shop Helper: you already own this or better");
        }
    }

    // one queued direct-purchase click, consumed exactly once, sent or not
    ShRequest request = g_request;
    g_request.id = 0;
    if (request.id != 0 && now - request.at <= REQUEST_MS)
        run_purchase(j, request.window_id, request.slot, request.item_id, 0, 0, false);

    int hotkey = g_hotkey_pending;
    u64 hotkey_at = g_hotkey_at;
    g_hotkey_pending = -1;
    if (hotkey >= 0 && now - hotkey_at > REQUEST_MS) hotkey = -1;
    bool prior_quick_buy = view_fresh(now) && g_view.quick_buy;
    int prior_window = g_view.window_id;

    // hold to spam buy: ends with the left button (checked every frame, no Java), the setting or the ClickGUI
    if (g_hold.active && (!module_on() || !shop_helper_hold_spam.value || clickgui_open() || !left_down()))
        g_hold.active = false;
    bool hold_due = g_hold.active && now >= g_hold.next_at;

    // read now when the screen opens / closes / changes and while a fresh shop has no items yet
    bool changed = screen_changed(j);
    bool awaiting = false;
    if (g_view.open) {
        awaiting = true;
        for (int s = 0; s < g_view.rows * 9 && s < MAX_SHOP_SLOTS; s++)
            if (g_view.slots[s].item_id > 0) {
                awaiting = false;
                break;
            }
    }
    bool burst = now < g_burst_until;
    u64 step = burst ? BURST_STEP_MS : REFRESH_MS;
    if (g_last_refresh != 0 && now - g_last_refresh < step && request.id == 0 && hotkey < 0 && !hold_due && !changed &&
        !awaiting) {
        end(j);
        return;
    }
    g_last_refresh = now;

    static ShView next;
    __builtin_memset(&next, 0, sizeof next);
    bool open = read_shop(j, next, true, now);
    if (!open) {
        g_view.open = false;
        g_view.at = 0;
        g_hold.active = false;   // Frenchify: no screen -> Fast Buy state reset
        end(j);
        return;
    }
    next.at = now;
    g_view = next;

    // not in an update that already ran a direct-click request (one purchase click per frame)
    if (hold_due && request.id == 0) run_hold(j, next, now);

    // Stitch: not in an update that already ran a direct-click request; hotkeys still on and the menu still shut
    if (hotkey >= 0 && request.id == 0 && prior_quick_buy && next.quick_buy && prior_window == next.window_id &&
        shop_helper_hotkeys.value && !clickgui_open()) {
        float delay = shop_helper_purchase_delay.value;
        if (!(delay >= 100.0f && delay <= 500.0f)) delay = 150.0f;
        if (g_last_hotkey_purchase + (u64)delay <= now) {
            int slot = unique_purchase_slot(next, hotkey);
            if (slot >= 0 && run_purchase(j, next.window_id, slot, next.slots[slot].item_id, next.slots[slot].meta,
                                          next.slots[slot].count, true))
                g_last_hotkey_purchase = now;
        }
    }
    end(j);
}

extern "C" void shop_helper_on_toggle(void *event) {
    ToggleEv *e = (ToggleEv *)event;
    if (!e || e->desc != (void *)&shop_helper_module) return;
    clear_published();
    g_duplicate_blocked = false;
    g_last_refresh = 0;
    g_last_hotkey_purchase = 0;
    g_hotkey_at = 0;
    s_in_game_at = 0;
    for (int i = 0; i < 26; i++) g_letter_down[i] = 0;
    if (e->on) {
        install_input();
        return;
    }
    // drop the screen ref (nothing in the game to restore)
    Ctx *ctx = e->ctx;
    if (g_last_screen && ctx && ctx->jvm) {
        Jvm *jvm = (Jvm *)ctx->jvm;
        if (jvm->env) {
            slinky_jni(jvm->env)->DeleteGlobalRef(jvm->env, g_last_screen);
            g_last_screen = 0;
        }
    }
}

extern "C" bool world_event_is_new_world(void *event, void **weak_slot);
static void *g_world_weak;
// slot 20 also fires on every block/chunk change: reset only when the world object really changed
extern "C" void shop_helper_on_world_change(void *event) {
    if (!world_event_is_new_world(event, &g_world_weak)) return;
    clear_published();
    g_last_refresh = 0;
    g_last_hotkey_purchase = 0;   // Stitch OnWorldChange bumps g_hotkeyResetEpoch
    s_in_game_at = 0;
}

// keep the overlay painted while squares show; one clean repaint after they go
extern "C" void shop_helper_on_hud_tick(void *event) {
    HudTickEv *e = (HudTickEv *)event;
    if (!e) return;
    bool show = false;
    if (shop_helper_highlight.value && view_fresh(now_ms()))
        for (int s = 0; s < g_view.rows * 9 && s < MAX_SHOP_SLOTS; s++)
            if (g_view.slots[s].highlight) {
                show = true;
                break;
            }
    if (show) {
        e->flags |= 3;
        g_overlay_drawn = true;
    } else if (g_overlay_drawn) {
        e->flags |= 2;
        g_overlay_drawn = false;
    }
}

// Stitch RenderOverlay: the affordable tint, the hovered item's tooltip left uncovered
extern "C" void shop_helper_on_hud_render(void *event) {
    HudRenderEv *e = (HudRenderEv *)event;
    if (!e || !shop_helper_highlight.value) return;
    u64 now = now_ms();
    if (!view_fresh(now)) return;
    ShRend *rend = (ShRend *)e->gui;
    if (!rend || !rend->nvg || rend->w <= 0 || rend->h <= 0) return;
    const ShView &v = g_view;
    if (v.gui_w <= 0 || v.gui_h <= 0) return;
    float scale = rend->scale > 0.0f ? rend->scale : 1.0f;
    // GUI units -> overlay units (pixels / the overlay's own scale)
    float sx = (float)rend->w / (float)v.gui_w / scale;
    float sy = (float)rend->h / (float)v.gui_h / scale;

    ShBox tooltip = {};
    bool cover = false;
    int cx, cy, cw, ch;
    if (cursor_in_window(&cx, &cy, &cw, &ch)) {
        // as GuiContainer.drawScreen receives the mouse
        int mx = cx * v.gui_w / cw;
        int my = v.gui_h - (ch - 1 - cy) * v.gui_h / ch - 1;
        int slot = container_slot_at(mx, my, v.gui_left, v.gui_top, v.rows);
        if (slot >= 0 && slot < TIP_SLOTS && v.tips[slot].present && v.tips[slot].lines > 0) {
            tooltip = tooltip_box(mx, my, v.gui_w, v.gui_h, v.tips[slot].width, v.tips[slot].lines);
            tooltip.left -= 1.0f;   // the mouse moved a little since the game's frame
            tooltip.top -= 1.0f;
            tooltip.right += 1.0f;
            tooltip.bottom += 1.0f;
            cover = true;
        }
    }
    static const float RES_RGB[RES_COUNT][3] = {
        {242 / 255.0f, 242 / 255.0f, 242 / 255.0f},   // iron
        {255 / 255.0f, 210 / 255.0f, 74 / 255.0f},    // gold
        {85 / 255.0f, 230 / 255.0f, 255 / 255.0f},    // diamond
        {54 / 255.0f, 212 / 255.0f, 107 / 255.0f},    // emerald
    };
    void *nvg = rend->nvg;
    int slots = v.rows * 9;
    for (int s = 0; s < slots && s < MAX_SHOP_SLOTS; s++) {
        const ShSlot &sl = v.slots[s];
        if (!sl.highlight) continue;
        ShNvgColor col;
        if (shop_helper_highlight_color_mode.value == 1) {
            col = ShNvgColor{shop_helper_highlight_color.r, shop_helper_highlight_color.g, shop_helper_highlight_color.b, ALPHA};
        } else {
            int r = sl.cost.resource >= 0 && sl.cost.resource < RES_COUNT ? sl.cost.resource : 0;
            col = ShNvgColor{RES_RGB[r][0], RES_RGB[r][1], RES_RGB[r][2], ALPHA};
        }
        float x = (float)(v.gui_left + slot_x(s)), y = (float)(v.gui_top + slot_y(s));
        ShBox sq = {x, y, x + 16.0f, y + 16.0f};
        ShBox pieces[4];
        int n = cover ? subtract(sq, tooltip, pieces) : (pieces[0] = sq, 1);
        nvg_FillColor(nvg, col);
        for (int i = 0; i < n; i++) {
            nvg_BeginPath(nvg);
            nvg_Rect(nvg, pieces[i].left * sx, pieces[i].top * sy, (pieces[i].right - pieces[i].left) * sx,
                     (pieces[i].bottom - pieces[i].top) * sy);
            nvg_Fill(nvg);
        }
    }
}
