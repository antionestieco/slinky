// Tab Stats - port of OpenJade's Tab Stats (jade/client/module/minigames/TabStats.java + TabStats$4 columns,
// TabStats$5 rows; Overlay.java colour thresholds and the WDkp / TURN star prestiges; common/ScoreboardUtils.java board
// types), drawn in Stitch's Tab Stats layout (fusion-plus tabStats.cpp / tabStatsDraw.cpp / tabStatsPolicy.h).
// Settings: src/modules/visual/tab_stats.cpp.
//
// Jade                                   -> Slinky
//   renderTabStats (replaces the vanilla   -> 18 EV_LATE_TICK builds the rows every 0.25 s (stats, team colour, ping);
//   GuiPlayerTabOverlay.renderPlayerlist)     tab_list_hook.cpp skips GuiIngame's renderPlayerlist call while the
//                                             table is up (tab_stats_hides_vanilla), and keyBindPlayerList.pressed is
//                                             still cleared each tick / frame as a fallback; 9 EV_HUD_TICK checks
//                                             Tab; 10 EV_HUD_RENDER draws the table
//   StatsLookupService (Jade's server)     -> stats_api.cpp (Aurora without a key, Hypixel API with one, or Prism)
//   onDisable statEntryCache.clear()       -> 5 EV_TOGGLE: player_stats_clear()
//
// Shown only in a world with no GUI screen open, in a Bed Wars or SkyWars game (Jade board type 2), while the player
// list key is physically held (Keyboard.isKeyDown(keyBindPlayerList.keyCode); mouse binds are skipped).
// Columns (Stitch, plus Jade's HP): Bed Wars Star, Player, FKDR, Finals, WLR, WS, HP, Ping; SkyWars Star, Player,
// KDR, Kills, WLR, Wins, HP, Ping. HP is the list objective (display slot 0), read without creating a score. Stars carry their prestige symbol (Stitch's table). No panel: the text has the game's shadow, a title row
// with the game and the player count sits above the labels, your own row has an accent mark.
//
// Threading: the rows (all strings, colours and sort keys) are built on the game thread in the tick; the HUD
// handlers run on the same thread during the frame and only read them.
#include "slinky/newmod.h"
#include "slinky/player_stats.h"

extern "C" ModDesc tab_stats_module;
extern "C" EnumSetting tab_stats_bw_sort, tab_stats_sw_sort, tab_stats_direction;
extern "C" NumSetting tab_stats_max_players, tab_stats_scale;
extern "C" BoolSetting tab_stats_background;   // "Background": the vanilla list's dark rectangles (off by default)
extern "C" EnumSetting *stats_provider_setting();
extern "C" void player_tags_badges(const char *id, const char *name, char *out, int cap);   // src/logic/utility/player_tags.cpp
extern "C" const char *denicker_real_name(const char *nick);
FN(void, set_draw_color, (void *window, unsigned i));   // font face slot (gui_layout.cpp)
FN(cJSON *, cjson_get_object_item, (const cJSON *, const char *));
FN(char *, cjson_get_string_value, (const cJSON *));
extern "C" { double floor(double); }

typedef const JNINativeInterface_ Tbl;
static const char SEC = (char)0xa7;   // '§' in the cell strings (one byte)

// ------------------------------------------------------------------------------------------------------------
// small string helpers (no CRT)
// ------------------------------------------------------------------------------------------------------------
static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
static char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static char upper(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }
static bool starts(const char *s, const char *p) { while (*p) if (*s++ != *p++) return false; return true; }
static bool contains(const char *s, const char *p) { for (; *s; s++) if (starts(s, p)) return true; return *p == 0; }
static bool seq(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static int icmp(const char *a, const char *b) {   // String.compareToIgnoreCase (ASCII)
    while (*a && lower(*a) == lower(*b)) { a++; b++; }
    return (int)(unsigned char)lower(*a) - (int)(unsigned char)lower(*b);
}
static int scmp(const char *a, const char *b) {   // String.compareTo (ASCII)
    while (*a && *a == *b) { a++; b++; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}
struct Buf {
    char *s; int cap, n;
    void add(const char *p) { while (*p && n + 1 < cap) s[n++] = *p++; s[n] = 0; }
    void ch(char c) { if (n + 1 < cap) { s[n++] = c; s[n] = 0; } }
    void code(char c) { if (n + 2 < cap) { s[n++] = SEC; s[n++] = c; s[n] = 0; } }
};
static Buf buf(char *s, int cap) { s[0] = 0; return Buf{s, cap, 0}; }
static void scopy(char *d, int cap, const char *s) { Buf b = buf(d, cap); b.add(s); }
static bool isfinite_(double v) { return v == v && v < 1.0e308 && v > -1.0e308; }

// Overlay.formatStatNumber: decimals 0 = floor as a long, else "%.<d>f"; non-finite = "-"
static void stat_number(Buf &b, double v, int decimals) {
    if (!isfinite_(v)) { b.add("-"); return; }
    char t[48];
    if (decimals == 0) libc_snprintf(t, sizeof t, "%lld", (long long)floor(v));
    else libc_snprintf(t, sizeof t, "%.2f", v);
    b.add(t);
}
// Overlay format*Value: nine thresholds high to low -> §5 §d §4 §c §6 §e §2 §a §f, else §7
static void thresholds(Buf &b, double v, int decimals, const double *t) {
    if (!isfinite_(v)) { b.add("-"); return; }
    static const char codes[] = "5d4c6e2af";
    char c = '7';
    for (int i = 0; i < 9; i++) if (v >= t[i]) { c = codes[i]; break; }
    b.code(c);
    stat_number(b, v, decimals);
}
static const double T_FKDR[9] = {100, 50, 30, 20, 10, 7, 5, 3, 1};                          // formatFkdrValue
static const double T_WS[9] = {500, 250, 100, 75, 50, 40, 25, 15, 5};                        // formatWinstreakValue
static const double T_WLR[9] = {30, 15, 9, 6, 3, 2.1, 1.5, 0.9, 0.3};                        // formatWlrValue
static const double T_FINALS[9] = {100000, 50000, 25000, 15000, 7500, 5000, 2500, 1000, 500};  // formatFinalsValue
static const double T_SW_KDR[9] = {50, 25, 15, 10, 5, 3.5, 2.5, 1.5, 0.5};                   // UThNqd
static const double T_SW_WLR[9] = {10, 5, 3, 2, 1, 0.7, 0.5, 0.3, 0.1};                      // SUSe
static const double T_SW_KILLS[9] = {100000, 50000, 25000, 15000, 10000, 5000, 2500, 1000, 500};  // Stitch kSkyWarsKills
static const double T_SW_WINS[9] = {50000, 25000, 15000, 10000, 5000, 2500, 1000, 500, 100};      // Stitch kWins

// Overlay.TURN: per hundred stars (0..5000) the opening colour, closing colour, the digit colours (one code, or
// four interleaved per digit) and the star's colour. The star symbol per prestige is Stitch's (tabStatsPolicy.h):
// U+272B to 1099, U+272A to 2099, U+269D to 3099, U+2725 from 3100 (UTF-8 in the cell; drawn with Segoe UI Symbol).
struct Tier { const char *open, *close, *level; char star; };
static const Tier TIERS[51] = {
    {"7", "7", "7", '7'}, {"f", "f", "f", 'f'}, {"6", "6", "6", '6'}, {"b", "b", "b", 'b'}, {"2", "2", "2", '2'},
    {"3", "3", "3", '3'}, {"c", "c", "c", 'c'}, {"d", "d", "d", 'd'}, {"9", "9", "9", '9'}, {"5", "5", "5", '5'},
    {"c", "5", "6eab", 'd'}, {"8", "8", "f", '7'}, {"8", "8", "e", '6'}, {"8", "8", "b", '3'}, {"8", "8", "a", '2'},
    {"8", "8", "3", '9'}, {"8", "8", "c", '4'}, {"8", "8", "d", '5'}, {"8", "8", "9", '1'}, {"8", "7", "5", '8'},
    {"8", "8", "7ff7", '7'}, {"7", "6", "7ee6", '6'}, {"7", "3", "7333", '3'}, {"5", "e", "5d6e", 'e'},
    {"b", "8", "bf88", '8'}, {"7", "2", "7a22", '2'}, {"4", "5", "4cd5", '5'}, {"6", "8", "6788", '8'},
    {"a", "e", "a26e", 'e'}, {"b", "1", "b391", '1'}, {"e", "4", "e6c4", '4'}, {"9", "e", "936e", '6'},
    {"c", "c", "4774", 'c'}, {"9", "4", "9dcc", '4'}, {"2", "2", "add5", '5'}, {"c", "a", "442a", 'a'},
    {"a", "1", "ab99", '1'}, {"4", "3", "4cb3", '3'}, {"1", "1", "955d", 'd'}, {"c", "9", "ca39", '9'},
    {"5", "e", "5c6e", 'e'}, {"5", "5", "6cdd", 'd'}, {"1", "7", "93bf", '7'}, {"8", "8", "5775", '5'},
    {"2", "8", "ae65", '5'}, {"f", "3", "fbb3", '3'}, {"3", "5", "be66", '5'}, {"f", "9", "4c99", '1'},
    {"5", "3", "c6eb", 'b'}, {"2", "2", "affa", 'a'}, {"4", "1", "5991", '1'},
};
static const char *star_glyph(long long level) {
    if (level < 1100) return "\xe2\x9c\xab";   // U+272B
    if (level < 2100) return "\xe2\x9c\xaa";   // U+272A
    if (level < 3100) return "\xe2\x9a\x9d";   // U+269D
    return "\xe2\x9c\xa5";                     // U+2725
}
// Overlay.WDkp (Bed Wars star) + interleaveStarColors, with the prestige's symbol
static void bedwars_star(Buf &b, double level) {
    if (!isfinite_(level)) { b.add("-"); return; }
    long long lv = (long long)floor(level);
    long long tier = lv / 100 * 100;
    if (tier < 0) tier = 0;
    if (tier > 5000) tier = 5000;
    const Tier &t = TIERS[tier / 100];
    char digits[24];
    libc_snprintf(digits, sizeof digits, "%lld", lv);
    b.code(t.open[0]);
    b.ch('[');
    int nc = slen(t.level);
    if (nc <= 1) {
        b.code(t.level[0]);
        b.add(digits);
    } else {
        for (int i = 0; digits[i]; i++) {
            b.code(t.level[i < nc - 1 ? i : nc - 1]);
            b.ch(digits[i]);
        }
    }
    b.code(t.star);
    b.add(star_glyph(lv));
    b.code(t.close[0]);
    b.ch(']');
}
// a UTF-8 sequence of 2..4 bytes at u (not the section sign): its length, else 0
static int utf8_len(const unsigned char *u) {
    int n = u[0] >= 0xf0 ? 4 : u[0] >= 0xe0 ? 3 : u[0] >= 0xc2 ? 2 : 0;
    for (int i = 1; i < n; i++) if ((u[i] & 0xc0) != 0x80) return 0;
    return n;
}
// SkyWars star (Stitch tabStatsPolicy.h): Hypixel's stats.SkyWars.levelFormattedWithBrackets, else levelFormatted
// put in brackets in the colour it opens with, symbols kept; else the grey fallback "[level*]"
static void skywars_star(Buf &b, PlayerStats *p, double level) {
    const char *lf = 0;
    bool brackets = false;
    if (p && p->player) {
        cJSON *stats = cjson_get_object_item(p->player, "stats");
        cJSON *sw = stats ? cjson_get_object_item(stats, "SkyWars") : 0;
        cJSON *v = sw ? cjson_get_object_item(sw, "levelFormattedWithBrackets") : 0;
        lf = v ? cjson_get_string_value(v) : 0;
        brackets = lf && *lf;
        if (!brackets) {
            v = sw ? cjson_get_object_item(sw, "levelFormatted") : 0;
            lf = v ? cjson_get_string_value(v) : 0;
        }
    }
    if (lf && *lf) {
        char t[64];
        Buf tb = buf(t, sizeof t);
        const unsigned char *u = (const unsigned char *)lf;
        for (int i = 0; u[i]; i++) {
            if (u[i] == 0xc2 && u[i + 1] == 0xa7 && u[i + 2]) { tb.code((char)u[i + 2]); i += 2; continue; }
            if (u[i] >= 0x80) {   // a symbol: kept whole (drawn with the symbol face)
                int n = utf8_len(u + i);
                if (n > 0 && tb.n + n < tb.cap) { for (int k = 0; k < n; k++) tb.s[tb.n++] = (char)u[i + k]; tb.s[tb.n] = 0; }
                if (n > 0) i += n - 1;
                continue;
            }
            if (u[i] >= 32 && u[i] < 127) tb.ch((char)u[i]);
        }
        if (brackets) { b.add(t); return; }
        int lead = 0;
        while (t[lead] == SEC && t[lead + 1]) lead += 2;
        bool has_digit = false;
        for (int i = lead; t[i]; i++) if (t[i] >= '0' && t[i] <= '9') has_digit = true;
        if (has_digit) {
            char pre[16];
            int pn = lead < 15 ? lead : 14;
            for (int i = 0; i < pn; i++) pre[i] = t[i];
            pre[pn] = 0;
            b.add(pre);
            b.ch('[');
            b.add(t + lead);
            b.add(pre);
            b.ch(']');
            return;
        }
    }
    if (!isfinite_(level)) { b.add("-"); return; }
    b.code('7');
    b.ch('[');
    char d[32];
    if (level > -9.0e15 && level < 9.0e15 && (double)(long long)level == level) libc_snprintf(d, sizeof d, "%lld", (long long)level);
    else libc_snprintf(d, sizeof d, "%.2f", level);
    b.add(d);
    b.add("\xe2\x8b\x86");   // U+22C6
    b.ch(']');
}

// ------------------------------------------------------------------------------------------------------------
// JNI
// ------------------------------------------------------------------------------------------------------------
struct J { Jvm *jvm; JNIEnv *env; Tbl *t; JIds *ids; Ctx *ctx; };
static inline bool exc(J &j) {
    if (j.t->ExceptionCheck(j.env)) { j.t->ExceptionClear(j.env); return true; }
    return false;
}
static inline void del(J &j, jobject o) { if (o) j.t->DeleteLocalRef(j.env, o); }

static bool s_looked_up, s_ok, s_ok_board, s_ok_hp, s_ok_footer, s_ok_vanilla;
static jfieldID f_font;
static jmethodID m_draw_shadow, m_draw_rect;
static jclass c_gui;
// skin heads (GuiPlayerTabOverlay: bindTexture(getLocationSkin), the 8x8 face and the hat layer at 64x64)
static jmethodID m_skin_loc, m_tex_mgr, m_bind_tex, m_get_tex, m_gl_id, m_draw_scaled, m_gl_color, m_gl_alpha, m_gl_blend,
    m_gl_blend_func;
static jclass c_glsm;
static bool s_ok_heads, s_ok_head_ids;
extern "C" JIds *java_natives_world_cached_jni_ids;   // the draw from tab_list_hook.cpp builds its own Jvm / Minecraft
static jfieldID f_key_tab, f_footer;
static jmethodID m_values, m_to_array, m_profile, m_profile_id, m_profile_name, m_team_prefix, m_team_name,
    m_get_scoreboard, m_objective_in_slot, m_sorted_scores, m_players_team, m_format_name, m_obj_display_name, m_score_name,
    m_tab_list, m_ping, m_player_info, m_objectives_for, m_score_points;

static void lookup(J &j) {
    if (s_looked_up) return;
    s_looked_up = true;
    Jvm *jvm = j.jvm;
    JIds *ids = j.ids;
    jfieldID fid;
    jmethodID mid;
    jclass cls;
#define TS_FIELD(dst, owner, n0, n1, n2, s0, s1) fid = 0; dst = ext_field(jvm, &fid, owner, {n0, n1, n2}, {s0, s1, s1}, false)
#define TS_METHOD(dst, owner, n0, n1, n2, s0, s1, st) mid = 0; dst = ext_method(jvm, &mid, owner, {n0, n1, n2}, {s0, s1, s1}, st)
#define TS_CLASS(dst, n0, n1) cls = 0; dst = ext_class(jvm, &cls, {n0, n1, n1})
    jclass c_map, c_coll, c_profile, c_scoreboard, c_objective, c_score, c_ingame, c_overlay;
    TS_CLASS(c_map, "java/util/Map", "java/util/Map");
    TS_CLASS(c_coll, "java/util/Collection", "java/util/Collection");
    TS_CLASS(c_profile, "com/mojang/authlib/GameProfile", "com/mojang/authlib/GameProfile");
    TS_METHOD(m_values, c_map, "values", "values", "values", "()Ljava/util/Collection;", "()Ljava/util/Collection;", false);
    TS_METHOD(m_to_array, c_coll, "toArray", "toArray", "toArray", "()[Ljava/lang/Object;", "()[Ljava/lang/Object;", false);
    TS_METHOD(m_profile, ids->NetworkPlayerInfo, "a", "getGameProfile", "func_178845_a", "()Lcom/mojang/authlib/GameProfile;",
              "()Lcom/mojang/authlib/GameProfile;", false);
    TS_METHOD(m_profile_id, c_profile, "getId", "getId", "getId", "()Ljava/util/UUID;", "()Ljava/util/UUID;", false);
    TS_METHOD(m_profile_name, c_profile, "getName", "getName", "getName", "()Ljava/lang/String;", "()Ljava/lang/String;", false);
    TS_METHOD(m_team_prefix, ids->ScorePlayerTeam, "e", "getColorPrefix", "func_96668_e", "()Ljava/lang/String;", "()Ljava/lang/String;", false);
    TS_METHOD(m_team_name, ids->ScorePlayerTeam, "b", "getRegisteredName", "func_96661_b", "()Ljava/lang/String;", "()Ljava/lang/String;", false);
    // sidebar (ScoreboardUtils.dj854) and the list objective (display slot 0)
    TS_METHOD(m_get_scoreboard, ids->World, "Z", "getScoreboard", "func_96441_U", "()Lauo;", "()Lnet/minecraft/scoreboard/Scoreboard;", false);
    TS_CLASS(c_scoreboard, "auo", "net/minecraft/scoreboard/Scoreboard");
    TS_CLASS(c_objective, "auk", "net/minecraft/scoreboard/ScoreObjective");
    TS_CLASS(c_score, "aum", "net/minecraft/scoreboard/Score");
    TS_METHOD(m_objective_in_slot, c_scoreboard, "a", "getObjectiveInDisplaySlot", "func_96539_a", "(I)Lauk;",
              "(I)Lnet/minecraft/scoreboard/ScoreObjective;", false);
    TS_METHOD(m_sorted_scores, c_scoreboard, "i", "getSortedScores", "func_96534_i", "(Lauk;)Ljava/util/Collection;",
              "(Lnet/minecraft/scoreboard/ScoreObjective;)Ljava/util/Collection;", false);
    TS_METHOD(m_players_team, c_scoreboard, "h", "getPlayersTeam", "func_96509_i", "(Ljava/lang/String;)Laul;",
              "(Ljava/lang/String;)Lnet/minecraft/scoreboard/ScorePlayerTeam;", false);
    TS_METHOD(m_format_name, ids->ScorePlayerTeam, "a", "formatPlayerName", "func_96667_a", "(Lauq;Ljava/lang/String;)Ljava/lang/String;",
              "(Lnet/minecraft/scoreboard/Team;Ljava/lang/String;)Ljava/lang/String;", true);
    TS_METHOD(m_obj_display_name, c_objective, "d", "getDisplayName", "func_96678_d", "()Ljava/lang/String;", "()Ljava/lang/String;", false);
    TS_METHOD(m_score_name, c_score, "e", "getPlayerName", "func_96653_e", "()Ljava/lang/String;", "()Ljava/lang/String;", false);
    TS_METHOD(m_objectives_for, c_scoreboard, "c", "getObjectivesForEntity", "func_96510_d", "(Ljava/lang/String;)Ljava/util/Map;",
              "(Ljava/lang/String;)Ljava/util/Map;", false);
    TS_METHOD(m_score_points, c_score, "c", "getScorePoints", "func_96652_c", "()I", "()I", false);
    // the vanilla look: Minecraft.fontRendererObj, FontRenderer.drawStringWithShadow, Gui.drawRect
    TS_FIELD(f_font, ids->Minecraft, "k", "fontRendererObj", "field_71466_p", "Lavn;", "Lnet/minecraft/client/gui/FontRenderer;");
    TS_CLASS(c_gui, "avp", "net/minecraft/client/gui/Gui");
    if (c_gui) {
        TS_METHOD(m_draw_rect, c_gui, "a", "drawRect", "func_73734_a", "(IIIII)V", "(IIIII)V", true);
    }
    if (ids->FontRenderer) {
        TS_METHOD(m_draw_shadow, ids->FontRenderer, "a", "drawStringWithShadow", "func_175063_a", "(Ljava/lang/String;FFI)I",
                  "(Ljava/lang/String;FFI)I", false);
    }
    // NetworkPlayerInfo.getResponseTime (the ping column) and AbstractClientPlayer.getPlayerInfo (your row)
    TS_METHOD(m_ping, ids->NetworkPlayerInfo, "c", "getResponseTime", "func_178853_c", "()I", "()I", false);
    jclass c_acp;
    TS_CLASS(c_acp, "bet", "net/minecraft/client/entity/AbstractClientPlayer");
    if (c_acp) {
        TS_METHOD(m_player_info, c_acp, "b", "getPlayerInfo", "func_175155_b", "()Lbdc;", "()Lnet/minecraft/client/network/NetworkPlayerInfo;", false);
    }
    // skin heads: NetworkPlayerInfo.getLocationSkin, Minecraft.getTextureManager, TextureManager.bindTexture / getTexture,
    // ITextureObject.getGlTextureId, Gui.drawScaledCustomSizeModalRect, GlStateManager.color / enableAlpha / enableBlend /
    // tryBlendFuncSeparate
    TS_METHOD(m_skin_loc, ids->NetworkPlayerInfo, "g", "getLocationSkin", "func_178837_g", "()Ljy;", "()Lnet/minecraft/util/ResourceLocation;", false);
    TS_METHOD(m_tex_mgr, ids->Minecraft, "P", "getTextureManager", "func_110434_K", "()Lbmj;",
              "()Lnet/minecraft/client/renderer/texture/TextureManager;", false);
    jclass c_tm, c_tex;
    TS_CLASS(c_tm, "bmj", "net/minecraft/client/renderer/texture/TextureManager");
    TS_CLASS(c_tex, "bmk", "net/minecraft/client/renderer/texture/ITextureObject");
    TS_CLASS(c_glsm, "bfl", "net/minecraft/client/renderer/GlStateManager");
    if (c_tm) {
        TS_METHOD(m_bind_tex, c_tm, "a", "bindTexture", "func_110577_a", "(Ljy;)V", "(Lnet/minecraft/util/ResourceLocation;)V", false);
        TS_METHOD(m_get_tex, c_tm, "b", "getTexture", "func_110581_b", "(Ljy;)Lbmk;",
                  "(Lnet/minecraft/util/ResourceLocation;)Lnet/minecraft/client/renderer/texture/ITextureObject;", false);
    }
    if (c_tex) {
        TS_METHOD(m_gl_id, c_tex, "b", "getGlTextureId", "func_110552_b", "()I", "()I", false);
    }
    if (c_glsm) {
        TS_METHOD(m_gl_color, c_glsm, "c", "color", "func_179131_c", "(FFFF)V", "(FFFF)V", true);
        TS_METHOD(m_gl_alpha, c_glsm, "d", "enableAlpha", "func_179141_d", "()V", "()V", true);
        TS_METHOD(m_gl_blend, c_glsm, "l", "enableBlend", "func_179147_l", "()V", "()V", true);
        TS_METHOD(m_gl_blend_func, c_glsm, "a", "tryBlendFuncSeparate", "func_179120_a", "(IIII)V", "(IIII)V", true);
    }
    if (c_gui) {
        TS_METHOD(m_draw_scaled, c_gui, "a", "drawScaledCustomSizeModalRect", "func_152125_a", "(IIFFIIIIFF)V", "(IIFFIIIIFF)V", true);
    }
    // GameSettings.keyBindPlayerList
    TS_FIELD(f_key_tab, ids->GameSettings, "al", "keyBindPlayerList", "field_74321_H", "Lavb;", "Lnet/minecraft/client/settings/KeyBinding;");
    // GuiIngame.getTabList().footer
    TS_CLASS(c_ingame, "avo", "net/minecraft/client/gui/GuiIngame");
    TS_CLASS(c_overlay, "awh", "net/minecraft/client/gui/GuiPlayerTabOverlay");
    TS_METHOD(m_tab_list, c_ingame, "h", "getTabList", "func_175181_h", "()Lawh;", "()Lnet/minecraft/client/gui/GuiPlayerTabOverlay;", false);
    TS_FIELD(f_footer, c_overlay, "h", "footer", "field_175255_h", "Leu;", "Lnet/minecraft/util/IChatComponent;");
#undef TS_FIELD
#undef TS_METHOD
#undef TS_CLASS
    exc(j);
    s_ok = m_values && m_to_array && m_profile && m_profile_id && m_profile_name && f_key_tab && ids->NetworkPlayerInfo &&
           ids->ScorePlayerTeam && ids->NetworkPlayerInfo_getPlayerTeam && ids->Minecraft_getNetHandler &&
           ids->NetHandlerPlayClient_playerInfoMap && ids->UUID_getMostSignificantBits && ids->UUID_getLeastSignificantBits &&
           ids->Minecraft_currentScreen && ids->Minecraft_gameSettings && ids->KeyBinding_pressed && ids->KeyBinding_keyCode &&
           ids->Keyboard && ids->Keyboard_isKeyDown && ids->GameSettings && ids->World;
    s_ok_board = m_get_scoreboard && m_objective_in_slot && m_sorted_scores && m_players_team && m_format_name &&
                 m_obj_display_name && m_score_name && m_to_array;
    s_ok_hp = m_get_scoreboard && m_objective_in_slot && m_objectives_for && m_score_points && ids->Map && ids->Map_get;
    s_ok_vanilla = f_font && c_gui && m_draw_rect && m_draw_shadow && ids->FontRenderer_getStringWidth;
    s_ok_head_ids = m_skin_loc && m_tex_mgr && m_bind_tex && m_get_tex && m_gl_id;
    s_ok_heads = s_ok_head_ids && m_draw_scaled && c_glsm && m_gl_color && m_gl_alpha && m_gl_blend && m_gl_blend_func;
    s_ok_footer = m_tab_list && f_footer && ids->Minecraft_ingameGUI && ids->IChatComponent && ids->IChatComponent_getFormattedText;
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
    if (j.t->PushLocalFrame(j.env, frame) < 0) { exc(j); return false; }
    lookup(j);
    if (!s_ok) { j.t->PopLocalFrame(j.env, 0); return false; }
    return true;
}
static void end(J &j) {
    exc(j);
    j.t->PopLocalFrame(j.env, 0);
}

// a Java string -> bytes: '§' kept as one byte (raw) or dropped with its code (clean = ScoreboardUtils.IwugSbg:
// stripControlCodes, then only characters 21..126); other non-ASCII characters are dropped
static int read_string(J &j, jobject s, char *out, int cap, bool clean) {
    out[0] = 0;
    if (!s) return 0;
    jsize n = j.t->GetStringLength(j.env, (jstring)s);
    if (exc(j) || n <= 0) return 0;
    static jchar w[2048];
    if (n > 2048) n = 2048;
    j.t->GetStringRegion(j.env, (jstring)s, 0, n, w);
    if (exc(j)) return 0;
    int k = 0;
    for (int i = 0; i < n && k < cap - 1; i++) {
        jchar c = w[i];
        if (c == 0xa7) {
            if (clean) {
                if (i + 1 < n) {
                    jchar d = w[i + 1];
                    if (d >= 'A' && d <= 'Z') d = (jchar)(d + 32);
                    if ((d >= '0' && d <= '9') || (d >= 'a' && d <= 'f') || (d >= 'k' && d <= 'o') || d == 'r') i++;
                }
                continue;
            }
            out[k++] = SEC;
            continue;
        }
        if (c == '\n' && !clean) { out[k++] = '\n'; continue; }
        if (c > 20 && c < 127) out[k++] = (char)c;
    }
    out[k] = 0;
    return k;
}

// ------------------------------------------------------------------------------------------------------------
// ScoreboardUtils: sidebar lines (title first, then rows top to bottom, IwugSbg-cleaned) and the board types
// ------------------------------------------------------------------------------------------------------------
struct Sidebar { int n; char line[16][96]; };
static void read_sidebar(J &j, Sidebar &sb) {
    sb.n = 0;
    if (!s_ok_board || !j.ctx->world) return;
    if (j.t->PushLocalFrame(j.env, 128) < 0) { exc(j); return; }
    jobject board = j.t->CallObjectMethod(j.env, (jobject)j.ctx->world, m_get_scoreboard);
    jobject obj = (!exc(j) && board) ? j.t->CallObjectMethod(j.env, board, m_objective_in_slot, 1) : 0;
    if (!exc(j) && obj) {
        jobject coll = j.t->CallObjectMethod(j.env, board, m_sorted_scores, obj);
        jobjectArray arr = (!exc(j) && coll) ? (jobjectArray)j.t->CallObjectMethod(j.env, coll, m_to_array) : 0;
        jsize n = (!exc(j) && arr) ? j.t->GetArrayLength(j.env, arr) : 0;
        if (exc(j) || n < 0) n = 0;
        if (n > 256) n = 256;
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
// getBedWarsBoardType: 0 lobby, 1 waiting, 2 game, -1 other
static int bedwars_board(const Sidebar &sb) {
    if (sb.n <= 0 || !contains(sb.line[0], "BED WARS")) return -1;
    for (int i = 0; i < sb.n; i++) {
        const char *s = sb.line[i];
        const char *d = 0;
        for (const char *p = s; *p; p++) if (p[0] == ' ' && p[1] == ' ') { d = p; break; }
        bool multi = false;
        if (d) for (const char *p = d + 2; *p; p++) if (*p != ' ') { multi = true; break; }
        if (!multi) {
            if (seq(s, "Waiting...") || starts(s, "Starting in")) return 1;
            if (starts(s, "R Red:") || starts(s, "B Blue:")) return 2;
            continue;
        }
        if (d[2] == 'L') return 0;
    }
    return -1;
}
// normalizeLine(...).toLowerCase(): trim + whitespace runs collapsed to one space
static void norm_lower(char *out, int cap, const char *s) {
    int k = 0;
    bool space = false;
    for (; *s; s++) {
        if (*s == ' ' || *s == '\t') { space = k > 0; continue; }
        if (space && k < cap - 1) out[k++] = ' ';
        space = false;
        if (k < cap - 1) out[k++] = lower(*s);
    }
    out[k] = 0;
}
// getSkyWarsBoardType: 2 game ("players left", or a line starting "next event" / "kills:"), 1 waiting, 0 other
static int skywars_board(const Sidebar &sb) {
    if (sb.n <= 0) return -1;
    char letters[96];
    int k = 0;
    for (const char *p = sb.line[0]; *p && k < 95; p++) {
        char c = upper(*p);
        if (c >= 'A' && c <= 'Z') letters[k++] = c;
    }
    letters[k] = 0;
    if (!contains(letters, "SKYWARS")) return -1;
    char l[16][96];
    for (int i = 0; i < sb.n; i++) norm_lower(l[i], 96, sb.line[i]);
    for (int i = 0; i < sb.n; i++) if (contains(l[i], "players left")) return 2;
    for (int i = 0; i < sb.n; i++) if (starts(l[i], "next event") || starts(l[i], "kills:")) return 2;
    for (int i = 0; i < sb.n; i++) if (starts(l[i], "players") && contains(l[i], "/")) return 1;
    return 0;
}

// ------------------------------------------------------------------------------------------------------------
// rows (TabStats$5) and their cells
// ------------------------------------------------------------------------------------------------------------
enum { MODE_NONE = 0, MODE_BW = 1, MODE_SW = 2 };
static const int COLS = 8, MAX_ROWS = 160, CELL = 128;
// Stitch's columns (tabStats.cpp): Star, Player, the four stats, Ping
static const char *const BW_LABELS[COLS] = {"Star", "Player", "FKDR", "Finals", "WLR", "WS", "HP", "Ping"};
static const char *const SW_LABELS[COLS] = {"Star", "Player", "KDR", "Kills", "WLR", "Wins", "HP", "Ping"};
struct Row {
    char name[24], team[48];
    char cell[COLS][CELL];
    float hp;               // the list objective's score (NaN = none)
    int ping;               // NetworkPlayerInfo.getResponseTime, ms (0 = not measured yet)
    bool you;               // your own row
    jobject skin;           // NetworkPlayerInfo.getLocationSkin (a global ref in s_skin_refs; 0 = none)
    unsigned tex;           // its GL texture (the NanoVG table; 0 = not loaded)
    double value[10];       // sort values by option index (-inf without stats)
};
static Row s_rows[MAX_ROWS];
static jobject s_skin_refs[MAX_ROWS];   // the rows' skin locations, freed at the next refresh
static int s_skin_ref_n;
static int s_row_n;
static int s_mode;                    // board of the last refresh
static char s_footer[2][128];         // Jade footer summary (Bed Wars) + our stats status line
static int s_footer_n;
static double s_refresh_at, s_tick_at;
static bool s_eligible;               // in a game, no screen, rows to show (tick)
static int s_keycode;                 // keyBindPlayerList.keyCode
static bool s_hid;                    // we cleared keyBindPlayerList.pressed last tick
static bool s_show, s_drawn;          // HUD

static double dninf() { return -__builtin_inf(); }

// Double.compare (NaN above everything, equal to itself; -0.0 below 0.0)
static int dcompare(double a, double b) {
    if (a < b) return -1;
    if (a > b) return 1;
    bool an = a != a, bn = b != b;
    if (an || bn) return an == bn ? 0 : (an ? 1 : -1);
    long long x = __builtin_bit_cast(long long, a), y = __builtin_bit_cast(long long, b);
    return x == y ? 0 : (x < y ? -1 : 1);
}

// TabStats.meoZ comparator; option 0 ("Tab order") = the vanilla list order: team name, then name
static int sort_option() { return s_mode == MODE_SW ? tab_stats_sw_sort.value : tab_stats_bw_sort.value; }
static int compare_rows(const Row &a, const Row &b, int opt) {
    if (opt == 0) {
        int c = scmp(a.team, b.team);
        return c ? c : scmp(a.name, b.name);
    }
    int c;
    if (opt == 1) c = icmp(a.name, b.name);
    else if (s_mode == MODE_BW && opt == 8) c = icmp(a.team, b.team);
    else c = dcompare(b.value[opt], a.value[opt]);
    if (tab_stats_direction.value == 1) c = -c;
    return c == 0 ? icmp(a.name, b.name) : c;
}
static void sort_rows() {
    int opt = sort_option();
    static Row tmp;
    for (int i = 1; i < s_row_n; i++) {   // stable insertion sort (Collections.sort is stable)
        if (compare_rows(s_rows[i - 1], s_rows[i], opt) <= 0) continue;
        tmp = s_rows[i];
        int k = i - 1;
        while (k >= 0 && compare_rows(s_rows[k], tmp, opt) > 0) { s_rows[k + 1] = s_rows[k]; k--; }
        s_rows[k + 1] = tmp;
    }
}

static int s_status_key, s_status_rate;   // rows waiting on a key / rate limited (this refresh)

// cells and sort values of one row from the stats cache
static void fill_stats(Row &r, PlayerStats *p, bool nick) {
    for (int i = 0; i < 10; i++) r.value[i] = dninf();
    r.value[7] = r.hp == r.hp ? (double)r.hp : dninf();   // HP (both games: option 7)
    double ping = r.ping > 0 ? (double)r.ping : dninf();   // Ping: Bed Wars option 9 (8 is Team), SkyWars option 8
    if (s_mode == MODE_SW) r.value[8] = ping; else r.value[9] = ping;
    bool ready = p && p->ready;
    bool nicked = nick || (p && p->nicked && !p->ready);
    if (!ready) {
        if (p && !nicked && p->status == 429) s_status_rate++;
        if (p && !nicked && (p->status == 401 || p->status == 403)) s_status_key++;
        bool failed = p && !nicked && p->phase == 0 && p->updated > 0;
        const char *v = nicked || failed ? "-" : "...";
        for (int c = 0; c < COLS; c++) {
            if (c == 1 || c == 6 || c == 7) continue;   // name, HP, ping
            Buf b = buf(r.cell[c], CELL);
            if (c == 0 && nicked) { b.code('5'); b.add("NICK"); }
            else b.add(v);
        }
        return;
    }
    Buf b0 = buf(r.cell[0], CELL), b2 = buf(r.cell[2], CELL), b3 = buf(r.cell[3], CELL), b4 = buf(r.cell[4], CELL),
        b5 = buf(r.cell[5], CELL);
    if (s_mode == MODE_SW) {   // KDR, Kills, WLR, Wins
        PlayerStatValues s = player_stats_values(p, "SkyWars", "");
        skywars_star(b0, p, s.level);
        thresholds(b2, s.kdr, 2, T_SW_KDR);
        thresholds(b3, s.kills, 0, T_SW_KILLS);
        thresholds(b4, s.wlr, 2, T_SW_WLR);
        thresholds(b5, s.wins, 0, T_SW_WINS);
        r.value[2] = s.level; r.value[3] = s.kdr; r.value[4] = s.wlr; r.value[5] = s.kills; r.value[6] = s.wins;
    } else {                   // FKDR, Finals, WLR, WS
        PlayerStatValues s = player_stats_values(p, "Bedwars", "");
        bedwars_star(b0, s.level);
        thresholds(b2, s.fkdr, 2, T_FKDR);
        thresholds(b3, s.finals, 0, T_FINALS);
        thresholds(b4, s.wlr, 2, T_WLR);
        thresholds(b5, s.winstreak, 0, T_WS);
        r.value[2] = s.level; r.value[3] = s.winstreak; r.value[4] = s.fkdr; r.value[5] = s.finals; r.value[6] = s.wlr;
    }
}

// TabStats.getTabFooterSummary: "Kills: a  Final Kills: b  Beds Broken: c" out of the tab footer
static bool ieq_at(const char *s, const char *p) { while (*p) { if (lower(*s) != lower(*p)) return false; s++; p++; } return true; }
static const char *skip_ws(const char *s) { while (*s == ' ' || *s == '\t') s++; return s; }
static bool word(const char *&s, char *out, int cap) {   // ([^ ]+)
    int k = 0;
    while (*s && *s != ' ' && k < cap - 1) out[k++] = *s++;
    out[k] = 0;
    while (*s && *s != ' ') s++;
    return k > 0;
}
// (?i)Kills:\s*([^ ]+)\s+Final Kills:\s*([^ ]+)\s+Beds Broken:\s*([^ ]+), tried at each start (Matcher.find)
static bool match_summary(const char *line, char *a, char *b, char *c) {
    for (const char *st = line; *st; st++) {
        const char *s = st;
        if (!ieq_at(s, "kills:")) continue;
        s = skip_ws(s + 6);
        if (!word(s, a, 24)) continue;
        if (*s != ' ' && *s != '\t') continue;
        s = skip_ws(s);
        if (!ieq_at(s, "final kills:")) continue;
        s = skip_ws(s + 12);
        if (!word(s, b, 24)) continue;
        if (*s != ' ' && *s != '\t') continue;
        s = skip_ws(s);
        if (!ieq_at(s, "beds broken:")) continue;
        s = skip_ws(s + 12);
        if (!word(s, c, 24)) continue;
        return true;
    }
    return false;
}
static void read_footer_summary(J &j, char *out, int cap) {
    out[0] = 0;
    if (!s_ok_footer) return;
    jobject gui = j.t->GetObjectField(j.env, (jobject)j.ctx->minecraft, j.ids->Minecraft_ingameGUI);
    jobject tab = (!exc(j) && gui) ? j.t->CallObjectMethod(j.env, gui, m_tab_list) : 0;
    jobject footer = (!exc(j) && tab) ? j.t->GetObjectField(j.env, tab, f_footer) : 0;
    jobject text = (!exc(j) && footer) ? j.t->CallObjectMethod(j.env, footer, j.ids->IChatComponent_getFormattedText) : 0;
    static char raw[2048];
    raw[0] = 0;
    if (!exc(j) && text) read_string(j, text, raw, sizeof raw, false);
    del(j, text);
    del(j, footer);
    del(j, tab);
    del(j, gui);
    // .replace("\\r", "") (the two characters '\' 'r'), split on '\n', each line without formatting codes
    char *s = raw;
    while (*s) {
        char line[512];
        int k = 0;
        for (; *s && *s != '\n'; s++) {
            if (s[0] == '\\' && s[1] == 'r') { s++; continue; }
            if (*s == SEC) { if (s[1]) s++; continue; }
            if (k < 511) line[k++] = *s;
        }
        line[k] = 0;
        if (*s == '\n') s++;
        if (!(contains(line, "Kills:") && contains(line, "Final Kills:") && contains(line, "Beds Broken:"))) continue;
        char a[24], b[24], c[24];
        if (!match_summary(line, a, b, c)) continue;
        Buf o = buf(out, cap);
        o.code('b'); o.add("Kills: "); o.code('e'); o.add(a);
        o.add("  "); o.code('b'); o.add("Final Kills: "); o.code('e'); o.add(b);
        o.add("  "); o.code('b'); o.add("Beds Broken: "); o.code('e'); o.add(c);
        return;
    }
}

// buildStatRows: NetHandlerPlayClient.playerInfoMap values -> rows; then stats, sort, footer
static void build_rows(J &j) {
    for (int i = 0; i < s_skin_ref_n; i++) if (s_skin_refs[i]) j.t->DeleteGlobalRef(j.env, s_skin_refs[i]);
    s_skin_ref_n = 0;
    s_row_n = 0;
    jobject tm = s_ok_head_ids ? j.t->CallObjectMethod(j.env, (jobject)j.ctx->minecraft, m_tex_mgr) : 0;
    if (exc(j)) tm = 0;
    s_status_key = s_status_rate = 0;
    jobject nh = j.t->CallObjectMethod(j.env, (jobject)j.ctx->minecraft, j.ids->Minecraft_getNetHandler);
    jobject map = (!exc(j) && nh) ? j.t->GetObjectField(j.env, nh, j.ids->NetHandlerPlayClient_playerInfoMap) : 0;
    jobject vals = (!exc(j) && map) ? j.t->CallObjectMethod(j.env, map, m_values) : 0;
    jobjectArray arr = (!exc(j) && vals) ? (jobjectArray)j.t->CallObjectMethod(j.env, vals, m_to_array) : 0;
    if (exc(j)) arr = 0;
    // the list objective (Jade: renderPlayerlist's ScoreObjective = display slot 0)
    jobject board = 0, list_obj = 0;
    if (s_ok_hp && j.ctx->world) {
        board = j.t->CallObjectMethod(j.env, (jobject)j.ctx->world, m_get_scoreboard);
        if (exc(j)) board = 0;
        list_obj = board ? j.t->CallObjectMethod(j.env, board, m_objective_in_slot, 0) : 0;
        if (exc(j)) list_obj = 0;
    }
    // your own entry (AbstractClientPlayer.getPlayerInfo), for the marker on your row
    jobject mine = (m_player_info && j.ctx->player) ? j.t->CallObjectMethod(j.env, (jobject)j.ctx->player, m_player_info) : 0;
    if (exc(j)) mine = 0;
    int n = arr ? j.t->GetArrayLength(j.env, arr) : 0;
    if (exc(j) || n < 0) n = 0;
    for (int i = 0; i < n && s_row_n < MAX_ROWS; i++) {
        if (j.t->PushLocalFrame(j.env, 24) < 0) { exc(j); break; }
        jobject info = j.t->GetObjectArrayElement(j.env, arr, i);
        jobject prof = (!exc(j) && info) ? j.t->CallObjectMethod(j.env, info, m_profile) : 0;
        jobject uuid = (!exc(j) && prof) ? j.t->CallObjectMethod(j.env, prof, m_profile_id) : 0;
        jobject jname = (!exc(j) && prof) ? j.t->CallObjectMethod(j.env, prof, m_profile_name) : 0;
        Row &r = s_rows[s_row_n];
        char name[24];
        if (!exc(j) && uuid && jname && read_string(j, jname, name, sizeof name, true) > 0) {
            bool blank = true;
            for (int k = 0; name[k]; k++) if (name[k] != ' ') blank = false;
            if (!blank) {
                unsigned long long hi = (unsigned long long)j.t->CallLongMethod(j.env, uuid, j.ids->UUID_getMostSignificantBits);
                unsigned long long lo = (unsigned long long)j.t->CallLongMethod(j.env, uuid, j.ids->UUID_getLeastSignificantBits);
                if (exc(j)) { hi = lo = 0; }
                scopy(r.name, sizeof r.name, name);
                // team colour prefix (getColoredName) and registered name (YPlE, "-" without a team)
                char prefix[48];
                prefix[0] = 0;
                scopy(r.team, sizeof r.team, "-");
                jobject team = j.t->CallObjectMethod(j.env, info, j.ids->NetworkPlayerInfo_getPlayerTeam);
                if (exc(j)) team = 0;
                if (team) {
                    jobject pf = m_team_prefix ? j.t->CallObjectMethod(j.env, team, m_team_prefix) : 0;
                    if (!exc(j) && pf) read_string(j, pf, prefix, sizeof prefix, false);
                    jobject tn = m_team_name ? j.t->CallObjectMethod(j.env, team, m_team_name) : 0;
                    if (!exc(j) && tn) {
                        char t[48];
                        if (read_string(j, tn, t, sizeof t, false) > 0) scopy(r.team, sizeof r.team, t);
                    }
                }
                Buf nb = buf(r.cell[1], CELL);
                nb.add(prefix);
                nb.add(name);
                // Denicker: the account behind a nick; Player Tags: "[H]" badges (the denicked account's for a nick)
                bool real_id = ((hi >> 12) & 0xf) == 4;
                const char *real = real_id ? nullptr : denicker_real_name(name);
                if (real) { nb.add(" "); nb.code('7'); nb.ch('('); nb.add(real); nb.ch(')'); }
                if (real_id || real) {
                    char tid[40], badges[100];
                    libc_snprintf(tid, sizeof tid, "%016llx%016llx", hi, lo);
                    player_tags_badges(real_id ? tid : nullptr, real ? real : name, badges, sizeof badges);
                    if (badges[0]) { nb.add(" "); nb.add(badges); }
                }
                r.you = mine && j.t->IsSameObject(j.env, info, mine);
                // the skin (Steve / Alex until the download is in) and its texture, loaded as the vanilla list would
                r.skin = 0;
                r.tex = 0;
                jobject loc = tm ? j.t->CallObjectMethod(j.env, info, m_skin_loc) : 0;
                if (!exc(j) && loc && s_skin_ref_n < MAX_ROWS) {
                    jobject tex = j.t->CallObjectMethod(j.env, tm, m_get_tex, loc);
                    if (exc(j)) tex = 0;
                    if (!tex) {
                        j.t->CallVoidMethod(j.env, tm, m_bind_tex, loc);
                        tex = exc(j) ? 0 : j.t->CallObjectMethod(j.env, tm, m_get_tex, loc);
                        if (exc(j)) tex = 0;
                    }
                    int id = tex ? j.t->CallIntMethod(j.env, tex, m_gl_id) : 0;
                    if (!exc(j) && id > 0) r.tex = (unsigned)id;
                    r.skin = j.t->NewGlobalRef(j.env, loc);
                    if (r.skin) s_skin_refs[s_skin_ref_n++] = r.skin;
                }
                // getScoreboardHealth: the list objective's score, read without creating one
                r.hp = __builtin_nanf("");
                if (board && list_obj) {
                    jobject m = j.t->CallObjectMethod(j.env, board, m_objectives_for, jname);
                    jobject sc = (!exc(j) && m) ? j.t->CallObjectMethod(j.env, m, j.ids->Map_get, list_obj) : 0;
                    if (!exc(j) && sc) {
                        int pts = j.t->CallIntMethod(j.env, sc, m_score_points);
                        if (!exc(j)) r.hp = (float)pts;
                    }
                }
                Buf hb = buf(r.cell[6], CELL);
                if (r.hp != r.hp) hb.add("-");
                else {
                    long long v = (long long)floor((double)r.hp + 0.5);
                    char t[24];
                    libc_snprintf(t, sizeof t, "%lld", v < 0 ? 0 : v);
                    hb.add(t);
                }
                // the game's ping for this entry (often 0 or stale on Hypixel): the fallback when Aurora has none
                r.ping = m_ping ? j.t->CallIntMethod(j.env, info, m_ping) : 0;
                if (exc(j) || r.ping < 0) r.ping = 0;
                // stats: version-4 profile ids are real accounts; others (Hypixel nicks are version 1) are shown as nicked
                bool nick = ((hi >> 12) & 0xf) != 4;
                PlayerStats *p = 0;
                if (!nick) {
                    char id[40];
                    libc_snprintf(id, sizeof id, "%016llx%016llx", hi, lo);
                    p = player_stats_lookup(j.jvm, r.name, id);
                } else if (real) {   // denicked: the real account's stats
                    p = player_stats_lookup(j.jvm, real, nullptr);
                    nick = false;
                }
                // ping: Aurora's recorded Hypixel ping (newest day's average, stats_api.cpp), else the game's;
                // Stitch's colours: green to 80 ms, yellow to 160, red above; "-" with neither
                if (p && p->ping_ms > 0) r.ping = p->ping_ms;
                Buf pb = buf(r.cell[7], CELL);
                if (r.ping <= 0) { pb.code('7'); pb.add("-"); }
                else {
                    char t[24];
                    libc_snprintf(t, sizeof t, "%d", r.ping);
                    pb.code(r.ping <= 80 ? 'a' : r.ping <= 160 ? 'e' : 'c');
                    pb.add(t);
                }
                fill_stats(r, p, nick);
                s_row_n++;
            }
        }
        exc(j);
        j.t->PopLocalFrame(j.env, 0);
    }
    del(j, tm);
    del(j, mine);
    del(j, list_obj);
    del(j, board);
    del(j, arr);
    del(j, vals);
    del(j, map);
    del(j, nh);
    sort_rows();
    // footer: Jade's summary (Bed Wars), then the stats status
    s_footer_n = 0;
    if (s_mode == MODE_BW) {
        read_footer_summary(j, s_footer[0], sizeof s_footer[0]);
        if (s_footer[0][0]) s_footer_n = 1;
    }
    if (s_status_key || s_status_rate) {
        Buf b = buf(s_footer[s_footer_n], sizeof s_footer[0]);
        int prov = stats_provider_setting()->value;
        if (s_status_key) {
            b.code('c');
            b.add(prov == 1 ? "Add a Prism user ID in Tab Stats" : prov == 2 ? "Aurora refused the stats request" : "Add a Hypixel API key in Tab Stats");
        } else {
            b.code('e');
            b.add("Rate limited, stats will retry");
        }
        s_footer_n++;
    }
}

// ------------------------------------------------------------------------------------------------------------
// handlers
// ------------------------------------------------------------------------------------------------------------
struct TsToggle { char padding_00[8]; Ctx *ctx; void *desc; unsigned char on; };
struct TsHudTick { int type; int padding_04; void *ctx; unsigned flags; float dt; };
struct TsUi { void *nvg; double t; int w, h; float sw, sh, scale; };
struct TsHudRender { long long type; void *ctx; TsUi *ui; float dt; };

static void clear_rows() {
    s_row_n = 0;
    s_footer_n = 0;
    s_mode = MODE_NONE;
    s_eligible = false;
    s_show = false;
    s_refresh_at = 0;
}

// put the vanilla list key back when we stop hiding it while the key is still held
static void unhide(J &j, jobject kb, bool held) {
    if (!s_hid) return;
    s_hid = false;
    if (kb && held) { j.t->SetBooleanField(j.env, kb, j.ids->KeyBinding_pressed, 1); exc(j); }
}

extern "C" void tab_stats_on_toggle(void *event) {
    TsToggle *e = (TsToggle *)event;
    if (!e || e->desc != (void *)&tab_stats_module) return;
    if (!e->on) {   // onDisable: statEntryCache.clear()
        J j;
        if (s_hid && begin(j, e->ctx, 16)) {
            jobject gs = j.t->GetObjectField(j.env, (jobject)e->ctx->minecraft, j.ids->Minecraft_gameSettings);
            jobject kb = (!exc(j) && gs) ? j.t->GetObjectField(j.env, gs, f_key_tab) : 0;
            bool held = false;
            if (!exc(j) && kb && s_keycode > 0 && s_keycode < 256) {
                held = j.t->CallStaticBooleanMethod(j.env, j.ids->Keyboard, j.ids->Keyboard_isKeyDown, s_keycode) != 0;
                if (exc(j)) held = false;
            }
            unhide(j, kb, held);
            end(j);
        }
        s_hid = false;
        player_stats_clear();
    }
    clear_rows();
}

extern "C" void tab_stats_on_late_tick(void *event) {
    Ctx *ctx = event ? ((Hook *)event)->ctx : nullptr;
    if (!tab_stats_module.enabled) return;
    J j;
    if (!begin(j, ctx, 64)) return;
    player_stats_pump(j.jvm);
    double now = time_now();
    s_tick_at = now;
    bool in_world = ctx->player && ctx->world;
    jobject screen = in_world ? j.t->GetObjectField(j.env, (jobject)ctx->minecraft, j.ids->Minecraft_currentScreen) : 0;
    if (exc(j)) screen = 0;
    if (!in_world) {
        s_row_n = 0;
        s_footer_n = 0;
        s_mode = MODE_NONE;
    } else if (now - s_refresh_at >= 0.25 || now < s_refresh_at) {
        s_refresh_at = now;
        static Sidebar sb;
        read_sidebar(j, sb);
        int sw = skywars_board(sb), bw = bedwars_board(sb);
        s_mode = sw == 2 ? MODE_SW : (bw == 2 ? MODE_BW : MODE_NONE);
        if (s_mode != MODE_NONE) build_rows(j);
        else { s_row_n = 0; s_footer_n = 0; }
    }
    // the player list key: physical state, and keep the vanilla list hidden while ours is up
    jobject gs = j.t->GetObjectField(j.env, (jobject)ctx->minecraft, j.ids->Minecraft_gameSettings);
    jobject kb = (!exc(j) && gs) ? j.t->GetObjectField(j.env, gs, f_key_tab) : 0;
    int code = 0;
    if (!exc(j) && kb) { code = j.t->GetIntField(j.env, kb, j.ids->KeyBinding_keyCode); if (exc(j)) code = 0; }
    s_keycode = code;
    bool held = false;
    if (code > 0 && code < 256) {   // keyboard keys only (mouse binds are negative)
        held = j.t->CallStaticBooleanMethod(j.env, j.ids->Keyboard, j.ids->Keyboard_isKeyDown, code) != 0;
        if (exc(j)) held = false;
    }
    s_eligible = in_world && !screen && s_mode != MODE_NONE && s_row_n > 0;
    if (s_eligible && held && kb) {
        j.t->SetBooleanField(j.env, kb, j.ids->KeyBinding_pressed, 0);
        exc(j);
        s_hid = true;
    } else {
        unhide(j, kb, held);
    }
    end(j);
}

// every frame, after the world and before the HUD (render_world_events): Lunar / Badlion refresh key states per
// frame, so clearing keyBindPlayerList.pressed once a tick is not enough to keep the vanilla list from drawing
struct TsWorldEvt { char padding_00[8]; double cam[3]; Ctx *ctx; float partial; };
extern "C" void tab_stats_on_render_world(void *event) {
    TsWorldEvt *e = (TsWorldEvt *)event;
    if (!e || !tab_stats_module.enabled || !s_hid || !s_eligible || !e->ctx || !e->ctx->minecraft) return;
    J j;
    if (!begin(j, e->ctx, 16)) return;
    jobject gs = j.t->GetObjectField(j.env, (jobject)e->ctx->minecraft, j.ids->Minecraft_gameSettings);
    jobject kb = (!exc(j) && gs) ? j.t->GetObjectField(j.env, gs, f_key_tab) : 0;
    if (!exc(j) && kb) { j.t->SetBooleanField(j.env, kb, j.ids->KeyBinding_pressed, 0); exc(j); }
    end(j);
}

extern "C" void tab_stats_on_hud_tick(void *event) {
    TsHudTick *e = (TsHudTick *)event;
    if (!e) return;
    bool show = false;
    if (tab_stats_module.enabled && s_eligible && s_keycode > 0 && s_keycode < 256 && time_now() - s_tick_at < 0.5) {
        Ctx *ctx = (Ctx *)e->ctx;
        Jvm *jvm = ctx ? (Jvm *)ctx->jvm : nullptr;
        if (jvm && jvm->ids && jvm->env && jvm->ids->variant != 0 && jvm->ids->Keyboard && jvm->ids->Keyboard_isKeyDown) {
            Tbl *t = slinky_jni(jvm->env);
            if (t) {
                show = t->CallStaticBooleanMethod(jvm->env, jvm->ids->Keyboard, jvm->ids->Keyboard_isKeyDown, s_keycode) != 0;
                if (t->ExceptionCheck(jvm->env)) { t->ExceptionClear(jvm->env); show = false; }
            }
        }
    }
    s_show = show;
    if (show) {
        e->flags |= 3;
        s_drawn = true;
    } else if (s_drawn) {
        e->flags |= 2;   // one more frame to clear
        s_drawn = false;
    }
}

// src/engine/jni/tab_list_hook.cpp: GuiIngame's renderPlayerlist call is skipped while this is true, so the game's
// own list never draws under the table (Badlion / Lunar set the list key's pressed state again every frame)
extern "C" bool tab_stats_hides_vanilla() {
    return tab_stats_module.enabled && s_eligible && s_keycode > 0 && s_keycode < 256 && time_now() - s_tick_at < 0.5;
}

extern "C" void tab_stats_on_shutdown(void *event) {
    (void)event;
    player_stats_clear();
    clear_rows();
    s_hid = false;
}

// ------------------------------------------------------------------------------------------------------------
// drawing (fallback, see tab_stats_draw_list): Stitch's Tab Stats layout (tabStatsDraw.cpp: a title row with the game and the player count, column
// labels with a line under them, the rows, stats right-aligned, ping coloured) with no panel behind it, in place of
// the game's list (tab_list_hook.cpp keeps that one from drawing)
// ------------------------------------------------------------------------------------------------------------
static const unsigned PALETTE[16] = {0x000000, 0x0000AA, 0x00AA00, 0x00AAAA, 0xAA0000, 0xAA00AA, 0xFFAA00, 0xAAAAAA,
                                     0x555555, 0x5555FF, 0x55FF55, 0x55FFFF, 0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF};
static const unsigned TEXT_RGB = 0xFFFFFF;    // names / plain values (the game's list draws them white)
static const unsigned LABEL_RGB = 0xBDBDBD;   // title, column labels, footer
static const float FONT = 18.0f, LABEL_FONT = 14.0f, TITLE = 24.0f, HEAD = 26.0f, ROW = 26.0f, GAP = 22.0f;
static const float FACE = 16.0f, FACE_GAP = 6.0f;   // skin face before the name
struct TsColor { float r, g, b, a; };
FN(TsColor, get_speed_pair, ());              // the accent colour (Notifications / Lag Detected read it the same way)

// The star symbols (U+272B and friends) are not in the HUD face: Segoe UI Symbol, loaded once per NanoVG context
// (the GUI and the HUD may draw through different ones); a context where it fails to load is not retried.
struct SymSlot { void *ctx; int id; };
static SymSlot s_sym[8];
static int sym_font(NVGcontext *vg) {
    for (SymSlot &f : s_sym) if (f.ctx == vg) return f.id;
    for (SymSlot &f : s_sym)
        if (!f.ctx) {
            f.ctx = vg;
            f.id = nvgCreateFont(vg, "slinky-tab-symbols", "C:/Windows/Fonts/seguisym.ttf");
            return f.id;
        }
    return -1;
}

static int code_index(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    c = lower(c);
    if (c >= 'a' && c <= 'f') return 10 + c - 'a';
    return -1;
}
static NVGcolor rgb(unsigned v, unsigned char a = 255) { return nvgRGBA((v >> 16) & 255, (v >> 8) & 255, v & 255, a); }

// § strings as Minecraft's FontRenderer draws them: §0-§f colour (and clear the styles), §l bold (drawn twice, one
// "pixel" apart, each glyph one pixel wider), §o italic, §n underline, §m strikethrough, §r back to the base colour
// with no styles; §k (obfuscated) is drawn as plain text. One "pixel" = the font size / 9 (Minecraft's 9 px line).
// UTF-8 symbols are drawn with the symbol face; a § byte is only a code where it does not sit inside one.
struct Style { unsigned col; bool bold, italic, under, strike; };
static void apply_code(Style &st, char k, unsigned base) {
    int idx = code_index(k);
    k = lower(k);
    if (idx >= 0) { st = Style{PALETTE[idx], false, false, false, false}; return; }
    if (k == 'r') { st = Style{base, false, false, false, false}; return; }
    if (k == 'l') st.bold = true;
    else if (k == 'o') st.italic = true;
    else if (k == 'n') st.under = true;
    else if (k == 'm') st.strike = true;
}
static int glyphs(const char *a, const char *b) {   // characters in a UTF-8 run
    int n = 0;
    for (; a < b; a++) if (((unsigned char)*a & 0xC0) != 0x80) n++;
    return n;
}
static float px_size(NVGcontext *vg) {
    float a, d, lh;
    nvgTextMetrics(vg, &a, &d, &lh);
    float f = (a - d) / 9.0f;   // ascender - descender ~ the font size
    return f > 0.5f ? f : 0.5f;
}
// the end of the next segment of [a, b): plain bytes, or one UTF-8 symbol (*sym = true)
static const char *segment(const char *a, const char *b, bool *sym) {
    int n = utf8_len((const unsigned char *)a);
    if (n > 0 && a + n <= b) { *sym = true; return a + n; }
    *sym = false;
    const char *p = a + 1;
    while (p < b && utf8_len((const unsigned char *)p) == 0) p++;
    return p;
}
// advance of [a, b) (drawn at (x, y) when draw is set), symbols in the symbol face
static float run_text(NVGcontext *vg, float x, float y, const char *a, const char *b, bool draw) {
    float adv = 0;
    int sf = -2;
    while (a < b) {
        bool sym;
        const char *e = segment(a, b, &sym);
        float bnd[4];
        if (sym) {
            if (sf == -2) sf = sym_font(vg);
            if (sf >= 0) {
                nvgSave(vg);
                nvgFontFaceId(vg, sf);
                adv += draw ? nvgText(vg, x + adv, y, a, e) - (x + adv) : nvgTextBounds(vg, 0, 0, a, e, bnd);
                nvgRestore(vg);
            }
        } else {
            adv += draw ? nvgText(vg, x + adv, y, a, e) - (x + adv) : nvgTextBounds(vg, 0, 0, a, e, bnd);
        }
        a = e;
    }
    return adv;
}
// the next § code at or after p (outside symbols), or the end of the string
static const char *next_code(const char *p) {
    while (*p && *p != SEC) {
        int n = utf8_len((const unsigned char *)p);
        p += n > 0 ? n : 1;
    }
    return p;
}
// width of a § string (codes take no space; bold adds a pixel per glyph)
static float text_width(NVGcontext *vg, const char *s) {
    float w = 0, px = px_size(vg);
    Style st = Style{0, false, false, false, false};
    const char *run = s;
    for (;;) {
        const char *p = next_code(run);
        if (p > run) {
            w += run_text(vg, 0, 0, run, p, false);
            if (st.bold) w += px * (float)glyphs(run, p);
        }
        if (!*p) break;
        if (p[1]) { apply_code(st, p[1], 0); p++; }
        run = p + 1;
    }
    return w;
}
// one run at (x, middle y) in the current fill colour; returns its advance
static float draw_run(NVGcontext *vg, float x, float y, const char *a, const char *b, const Style &st, float px) {
    float adv;
    if (st.italic) {
        nvgSave(vg);
        nvgTranslate(vg, x, y);
        nvgSkewX(vg, -0.25f);
        adv = run_text(vg, 0, 0, a, b, true);
        if (st.bold) run_text(vg, px, 0, a, b, true);
        nvgRestore(vg);
    } else {
        adv = run_text(vg, x, y, a, b, true);
        if (st.bold) run_text(vg, x + px, y, a, b, true);
    }
    if (st.bold) adv += px * (float)glyphs(a, b);
    if (st.under || st.strike) {
        float a_, d_, lh;
        nvgTextMetrics(vg, &a_, &d_, &lh);
        nvgBeginPath(vg);
        if (st.under) nvgRect(vg, x, y + (a_ + d_) * 0.5f - d_ * 0.2f, adv, px);
        if (st.strike) nvgRect(vg, x, y - px * 0.5f, adv, px);
        nvgFill(vg);
    }
    return adv;
}
// draw a § string from (x, middle y) with the game's text shadow (there is no panel behind it)
static void draw_text(NVGcontext *vg, float x, float y, const char *s, unsigned base) {
    float px = px_size(vg);
    for (int pass = 0; pass < 2; pass++) {
        float off = pass == 0 ? px : 0.0f, cx = x;
        Style st = Style{base, false, false, false, false};
        const char *run = s;
        for (;;) {
            const char *p = next_code(run);
            if (p > run) {
                unsigned c = pass == 0 ? ((st.col & 0xFCFCFC) >> 2) : st.col;   // FontRenderer shadow colour
                nvgFillColor(vg, rgb(c));
                cx += draw_run(vg, cx + off, y + off, run, p, st, px);
            }
            if (!*p) break;
            if (p[1]) { apply_code(st, p[1], base); p++; }
            run = p + 1;
        }
    }
}

// TabStats.getHealthColor
static unsigned health_rgb(float hp) {
    if (hp != hp) return 0xAAAAAA;
    if (hp >= 20.0f) return 0x00AA00;
    if (hp >= 15.0f) return 0x55FF55;
    if (hp >= 10.0f) return 0xFFFF55;
    return hp >= 5.0f ? 0xFFAA00 : 0xFF5555;
}

// ------------------------------------------------------------------------------------------------------------
// the vanilla look: drawn by tab_list_hook.cpp in place of GuiIngame's renderPlayerlist call, with the game's own
// FontRenderer (drawStringWithShadow, white, 9 px rows) and, with Background on, the list's own rectangles
// (Gui.drawRect 0x80000000 behind it all, 0x20FFFFFF behind each row), at the same GUI scale as the vanilla list.
// The NanoVG table further down is the fallback for a client where that call is never made.
// ------------------------------------------------------------------------------------------------------------
extern "C" void (**ptr_to_pGlPushMatrix)();
extern "C" void (**ptr_to_pGlPopMatrix)();
extern "C" void (**ptr_to_pGlTranslatef)(float, float, float);
extern "C" void (**ptr_to_pGlScalef)(float, float, float);
static double s_list_drawn_at;   // time_now() of the last vanilla-look draw (the NanoVG table stays off meanwhile)

// a cell (one byte '§', UTF-8 symbols) -> a Java string
static jstring jstr(J &j, const char *s) {
    jchar w[160];
    int n = 0;
    const unsigned char *u = (const unsigned char *)s;
    while (*u && n < 159) {
        int k = utf8_len(u);
        if (k == 2) { w[n++] = (jchar)((u[0] & 0x1f) << 6 | (u[1] & 0x3f)); u += 2; continue; }
        if (k == 3) { w[n++] = (jchar)((u[0] & 0x0f) << 12 | (u[1] & 0x3f) << 6 | (u[2] & 0x3f)); u += 3; continue; }
        if (k == 4) { u += 4; continue; }   // outside the BMP: not in the game's font
        w[n++] = (jchar)*u++;               // ASCII, or the one-byte section sign 0xA7
    }
    jstring r = j.t->NewString(j.env, w, n);
    if (exc(j)) return 0;
    return r;
}

extern "C" bool tab_stats_draw_list(JNIEnv *env, int width) {
    if (!tab_stats_module.enabled || !s_eligible || s_row_n <= 0 || !java_natives_world_cached_jni_ids || !s_ok_vanilla) return false;
    if (time_now() - s_tick_at >= 0.5) return false;
    // a separate native call from the tick: the tick's Jvm (a stack variable there) and its Minecraft local ref are gone
    Jvm jvm = {java_natives_world_cached_jni_ids, env};
    J j;
    j.jvm = &jvm;
    j.env = env;
    j.t = slinky_jni(env);
    j.ids = jvm.ids;
    j.ctx = 0;
    if (!j.t || !j.ids) return false;
    int max_rows = (int)tab_stats_max_players.value;
    if (max_rows < 1) max_rows = 1;
    if (max_rows > MAX_ROWS) max_rows = MAX_ROWS;
    int n = s_row_n < max_rows ? s_row_n : max_rows;
    if (j.t->PushLocalFrame(j.env, n * COLS + COLS + 16) < 0) { exc(j); return false; }
    jobject mc = j.ids->Minecraft && j.ids->Minecraft_theMinecraft
                     ? j.t->GetStaticObjectField(j.env, j.ids->Minecraft, j.ids->Minecraft_theMinecraft) : 0;
    if (exc(j) || !mc) { j.t->PopLocalFrame(j.env, 0); return false; }
    jobject font = j.t->GetObjectField(j.env, mc, f_font);
    if (exc(j) || !font) { j.t->PopLocalFrame(j.env, 0); return false; }
    const char *const *labels = s_mode == MODE_SW ? SW_LABELS : BW_LABELS;
    static jobject str[MAX_ROWS + 1][COLS];
    static int sw_[MAX_ROWS + 1][COLS];
    int cw[COLS];
    for (int c = 0; c < COLS; c++) {
        cw[c] = 0;
        for (int r = 0; r <= n; r++) {
            char lab[24];
            const char *text = s_rows[r > 0 ? r - 1 : 0].cell[c];
            if (r == 0) { Buf b = buf(lab, sizeof lab); b.code('7'); b.add(labels[c]); text = lab; }
            str[r][c] = jstr(j, text);
            sw_[r][c] = str[r][c] ? j.t->CallIntMethod(j.env, font, j.ids->FontRenderer_getStringWidth, str[r][c]) : 0;
            if (exc(j)) sw_[r][c] = 0;
            if (sw_[r][c] > cw[c]) cw[c] = sw_[r][c];
        }
    }
    const int GAP_PX = 10, ROW_PX = 9, FACE_PX = 9;   // the vanilla list: an 8 px face and 1 px before the name
    jobject tm = s_ok_heads ? j.t->CallObjectMethod(j.env, mc, m_tex_mgr) : 0;
    if (exc(j)) tm = 0;
    if (tm) cw[1] += FACE_PX;
    int total = 0;
    for (int c = 0; c < COLS; c++) total += cw[c] + (c == COLS - 1 ? 0 : GAP_PX);
    jobject foot[2] = {0, 0};
    int fw[2] = {0, 0};
    for (int f = 0; f < s_footer_n && f < 2; f++) {
        foot[f] = jstr(j, s_footer[f]);
        fw[f] = foot[f] ? j.t->CallIntMethod(j.env, font, j.ids->FontRenderer_getStringWidth, foot[f]) : 0;
        if (exc(j)) fw[f] = 0;
        if (fw[f] > total) total = fw[f];
    }
    float k = tab_stats_scale.value;
    if (k < 0.5f) k = 0.5f;
    if (k > 2.0f) k = 2.0f;
    bool scaled = k != 1.0f && ptr_to_pGlPushMatrix && *ptr_to_pGlPushMatrix && ptr_to_pGlPopMatrix && *ptr_to_pGlPopMatrix &&
                  ptr_to_pGlTranslatef && *ptr_to_pGlTranslatef && ptr_to_pGlScalef && *ptr_to_pGlScalef;
    if (scaled) {   // about the list's top centre, as the vanilla list sits
        (*ptr_to_pGlPushMatrix)();
        (*ptr_to_pGlTranslatef)((float)width * 0.5f, 10.0f, 0.0f);
        (*ptr_to_pGlScalef)(k, k, 1.0f);
        (*ptr_to_pGlTranslatef)(-(float)width * 0.5f, -10.0f, 0.0f);
    }
    int x0 = width / 2 - total / 2, y0 = 10;
    int rows_end = y0 + (n + 1) * ROW_PX;
    int end = rows_end + (s_footer_n ? 1 + ROW_PX * (s_footer_n < 2 ? s_footer_n : 2) : 0);
    if (tab_stats_background.value) {   // GuiPlayerTabOverlay: Integer.MIN_VALUE behind it all, 553648127 behind each row
        j.t->CallStaticVoidMethod(j.env, c_gui, m_draw_rect, x0 - 1, y0 - 1, x0 + total + 1, end, (jint)0x80000000);
        for (int r = 1; r <= n; r++)
            j.t->CallStaticVoidMethod(j.env, c_gui, m_draw_rect, x0, y0 + r * ROW_PX, x0 + total, y0 + r * ROW_PX + 8, (jint)0x20FFFFFF);
        exc(j);
    }
    for (int r = 0; r <= n; r++) {
        int x = x0, y = y0 + r * ROW_PX;
        jobject skin = r > 0 ? s_rows[r - 1].skin : 0;
        if (tm && skin) {   // GuiPlayerTabOverlay: bindTexture, the face (8, 8) and the hat (40, 8) of the 64x64 skin
            int hx = x + cw[0] + GAP_PX;
            j.t->CallVoidMethod(j.env, tm, m_bind_tex, skin);
            if (!exc(j)) {
                j.t->CallStaticVoidMethod(j.env, c_glsm, m_gl_alpha);
                j.t->CallStaticVoidMethod(j.env, c_glsm, m_gl_blend);
                j.t->CallStaticVoidMethod(j.env, c_glsm, m_gl_blend_func, 770, 771, 1, 0);
                j.t->CallStaticVoidMethod(j.env, c_glsm, m_gl_color, 1.0f, 1.0f, 1.0f, 1.0f);
                j.t->CallStaticVoidMethod(j.env, c_gui, m_draw_scaled, hx, y, 8.0f, 8.0f, 8, 8, 8, 8, 64.0f, 64.0f);
                j.t->CallStaticVoidMethod(j.env, c_gui, m_draw_scaled, hx, y, 40.0f, 8.0f, 8, 8, 8, 8, 64.0f, 64.0f);
            }
            exc(j);
        }
        for (int c = 0; c < COLS; c++) {
            if (str[r][c]) {
                int tx = c >= 2 ? x + cw[c] - sw_[r][c] : (c == 1 && r > 0 && tm) ? x + FACE_PX : x;
                unsigned col = (r > 0 && c == 6) ? health_rgb(s_rows[r - 1].hp) : 0xFFFFFF;
                j.t->CallIntMethod(j.env, font, m_draw_shadow, str[r][c], (jfloat)tx, (jfloat)y, (jint)(0xFF000000u | col));
                exc(j);
            }
            x += cw[c] + GAP_PX;
        }
    }
    for (int f = 0; f < 2; f++)
        if (foot[f]) {
            j.t->CallIntMethod(j.env, font, m_draw_shadow, foot[f], (jfloat)(width / 2 - fw[f] / 2), (jfloat)(rows_end + 1 + f * ROW_PX), (jint)-1);
            exc(j);
        }
    if (scaled) (*ptr_to_pGlPopMatrix)();
    j.t->PopLocalFrame(j.env, 0);
    s_list_drawn_at = time_now();
    return true;
}

// skin faces in the NanoVG table: the game's own skin texture (same GL context), wrapped once per texture
extern "C" int nvglCreateImageFromHandleGL3(NVGcontext *, unsigned, int, int, int);
struct FaceImage { unsigned tex; int img; };
static FaceImage s_faces[MAX_ROWS + 32];
static int s_face_n, s_face_next;
static void *s_face_ctx;
static int face_image(NVGcontext *vg, unsigned tex) {
    if (s_face_ctx != vg) { s_face_ctx = vg; s_face_n = s_face_next = 0; }   // images of an old context are gone with it
    for (int i = 0; i < s_face_n; i++) if (s_faces[i].tex == tex) return s_faces[i].img;
    int img = nvglCreateImageFromHandleGL3(vg, tex, 64, 64, (1 << 16) /* NVG_IMAGE_NODELETE (nanovg_gl.h) */ | NVG_IMAGE_NEAREST);
    if (!img) return 0;
    const int cap = (int)(sizeof s_faces / sizeof s_faces[0]);
    int slot;
    if (s_face_n < cap) slot = s_face_n++;
    else {   // more textures than rows ever show: drop the oldest wrapper (the GL texture stays, NODELETE)
        slot = s_face_next++ % cap;
        nvgDeleteImage(vg, s_faces[slot].img);
    }
    s_faces[slot].tex = tex;
    s_faces[slot].img = img;
    return img;
}
static void draw_face(NVGcontext *vg, unsigned tex, float x, float y, float size) {
    int img = face_image(vg, tex);
    if (!img) return;
    float k = size / 8.0f;
    nvgShapeAntiAlias(vg, 0);   // no fringe: it would sample the skin around the face
    for (int layer = 0; layer < 2; layer++) {   // face (8, 8), then the hat (40, 8)
        nvgBeginPath(vg);
        nvgRect(vg, x, y, size, size);
        nvgFillPaint(vg, nvgImagePattern(vg, x - (layer ? 40.0f : 8.0f) * k, y - 8.0f * k, 64.0f * k, 64.0f * k, 0, img, 1.0f));
        nvgFill(vg);
    }
    nvgShapeAntiAlias(vg, 1);
}

extern "C" void tab_stats_on_hud_render(void *event) {
    TsHudRender *e = (TsHudRender *)event;
    if (!e || !s_show || !e->ui || s_row_n <= 0) return;
    if (time_now() - s_list_drawn_at < 0.25) return;   // drawn in the game's own look this frame (tab_list_hook.cpp)
    TsUi *ui = e->ui;
    NVGcontext *vg = (NVGcontext *)ui->nvg;
    if (!vg || ui->w <= 0 || ui->h <= 0) return;
    float os = ui->scale > 0.0f ? ui->scale : 1.0f;
    float sw = (float)ui->w / os, sh = (float)ui->h / os;
    int max_rows = (int)tab_stats_max_players.value;
    if (max_rows < 1) max_rows = 1;
    int n = s_row_n < max_rows ? s_row_n : max_rows;
    const char *const *labels = s_mode == MODE_SW ? SW_LABELS : BW_LABELS;
    const char *title = s_mode == MODE_SW ? "SkyWars" : "Bed Wars";
    char count[32];
    libc_snprintf(count, sizeof count, s_row_n == 1 ? "%d player" : "%d players", s_row_n);

    nvgSave(vg);
    set_draw_color(ui, 0);
    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
    // column widths: the widest of the label (label size) and the cells (body size)
    float cw[COLS];
    float width = 0;
    for (int c = 0; c < COLS; c++) {
        nvgFontSize(vg, LABEL_FONT);
        cw[c] = text_width(vg, labels[c]);
        nvgFontSize(vg, FONT);
        for (int r = 0; r < n; r++) {
            float w = text_width(vg, s_rows[r].cell[c]);
            if (w > cw[c]) cw[c] = w;
        }
        if (c == 1 && s_ok_head_ids) cw[c] += FACE + FACE_GAP;
        width += cw[c] + (c == COLS - 1 ? 0 : GAP);
    }
    nvgFontSize(vg, LABEL_FONT);
    float title_w = text_width(vg, title) + GAP + text_width(vg, count);
    if (title_w > width) width = title_w;
    for (int f = 0; f < s_footer_n; f++) {
        float w = text_width(vg, s_footer[f]);
        if (w > width) width = w;
    }
    float footer_h = s_footer_n ? 8.0f + 20.0f * (float)s_footer_n : 0.0f;
    float height = TITLE + HEAD + ROW * (float)n + 4.0f + footer_h;
    float k = tab_stats_scale.value;
    if (k < 0.5f) k = 0.5f;
    if (k > 2.0f) k = 2.0f;
    float fit_w = (sw - 32.0f) / (width > 1 ? width : 1), fit_h = (sh - 16.0f) / (height > 1 ? height : 1);
    if (fit_w < k) k = fit_w;
    if (fit_h < k) k = fit_h;
    if (k <= 0.05f) { nvgRestore(vg); return; }
    float x = (sw / k - width) * 0.5f, y = 8.0f / k;
    nvgScale(vg, k, k);
    TsColor acc = get_speed_pair();
    if (tab_stats_background.value) {   // the vanilla list's dark backdrop (0x80000000)
        nvgBeginPath(vg);
        nvgRect(vg, x - 8.0f, y - 4.0f, width + 16.0f, height + 8.0f);
        nvgFillColor(vg, nvgRGBA(0, 0, 0, 128));
        nvgFill(vg);
    }

    // title row: the game on the left, the player count on the right
    nvgFontSize(vg, LABEL_FONT);
    draw_text(vg, x, y + TITLE * 0.5f, title, LABEL_RGB);
    draw_text(vg, x + width - text_width(vg, count), y + TITLE * 0.5f, count, LABEL_RGB);
    // column labels, numbers right-aligned over their columns, one accent line under them
    float hy = y + TITLE;
    float cx = x;
    for (int c = 0; c < COLS; c++) {
        bool right = c >= 2;
        float lx = right ? cx + cw[c] - text_width(vg, labels[c]) : cx;
        draw_text(vg, lx, hy + HEAD * 0.5f, labels[c], LABEL_RGB);
        cx += cw[c] + GAP;
    }
    nvgBeginPath(vg);
    nvgRect(vg, x, hy + HEAD - 2.0f, width, 1.5f);
    nvgFillColor(vg, nvgRGBAf(acc.r, acc.g, acc.b, 0.9f));
    nvgFill(vg);
    // rows (your own one marked with an accent bar at its left)
    nvgFontSize(vg, FONT);
    float top = hy + HEAD + 2.0f;
    for (int r = 0; r < n; r++) {
        float ry = top + (float)r * ROW;
        if (s_rows[r].you) {
            nvgBeginPath(vg);
            nvgRoundedRect(vg, x - 9.0f, ry + 5.0f, 3.0f, ROW - 10.0f, 1.5f);
            nvgFillColor(vg, nvgRGBAf(acc.r, acc.g, acc.b, 1.0f));
            nvgFill(vg);
        }
        cx = x;
        for (int c = 0; c < COLS; c++) {
            const char *cell = s_rows[r].cell[c];
            float tx = c >= 2 ? cx + cw[c] - text_width(vg, cell) : (c == 1 && s_ok_head_ids) ? cx + FACE + FACE_GAP : cx;
            if (c == 1 && s_rows[r].tex) draw_face(vg, s_rows[r].tex, cx, ry + (ROW - FACE) * 0.5f, FACE);
            draw_text(vg, tx, ry + ROW * 0.5f, cell, c == 6 ? health_rgb(s_rows[r].hp) : TEXT_RGB);
            cx += cw[c] + GAP;
        }
    }
    // footer (Jade's Bed Wars summary, the stats status): centred lines under the rows
    if (s_footer_n) {
        float fy = top + ROW * (float)n + 4.0f;
        nvgFontSize(vg, LABEL_FONT);
        for (int f = 0; f < s_footer_n; f++) {
            float w = text_width(vg, s_footer[f]);
            draw_text(vg, x + (width - w) * 0.5f, fy + 4.0f + 20.0f * ((float)f + 0.5f), s_footer[f], LABEL_RGB);
        }
    }
    nvgRestore(vg);
}
