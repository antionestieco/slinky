// The Slinky chat mark, as hand-placed pixel art at the chat's native size (8 px tall): flat colours, a 1 px dark
// outline, exaggerated features - smooth shading turned into a brown smear at real chat size. Used by
// src/logic/chat_prefix.cpp (overlay image over the placeholder glyphs) and by the preview tool.
// Each art pixel is 4 x 4 texels, so the image stays crisp at every GUI scale.
#pragma once

namespace chat_dog {

struct Art { int w; const char *rows[8]; };
// O outline  T coat (warm tan)  E ear  K eye  N nose  . clear
// A: whole dachshund, 22 px - big head, pointy snout, one floppy ear, raised tail, 4 separated legs
static const Art ART_A = {22, {
    ".O.............OOOO...",
    "..O...........OTTTKO..",
    "...OOOOOOOOOOOEETTTTOO",
    "...OTTTTTTTTTOEETTTTTN",
    "...OTTTTTTTTTTTEEOOOO.",
    "...OOTOOTOOOTOTOEO....",
    "....OTOOTO.OTOTO......",
    "....OOOOOO.OOOOO......",
}};
// B: dachshund head in profile, 10 px
static const Art ART_B = {10, {
    "..OOOOO...",
    ".OTTTTTO..",
    "OEETTKTTOO",
    "OEETTTTTTN",
    "OEETTTTOOO",
    "OEEOTTTO..",
    ".OEOOOO...",
    "..O.......",
}};
// C: paw print, 9 px
static const Art ART_C = {9, {
    "..OO.OO..",
    ".OTTOTTO.",
    "OTOOOOOTO",
    "OOOTTTOOO",
    ".OTTTTTO.",
    ".OTTTTTO.",
    "..OOOOO..",
    ".........",
}};

static const Art &ART = ART_A;           // the one shown in chat
static const int ART_W = 22;             // = ART.w (compile-time, for the placeholder glyph widths)
static const int CANVAS_W = ART_W * 4, CANVAS_H = 32;


static inline unsigned colour(char c) {   // ARGB
    switch (c) {
    case 'O': return 0xff2a1406u;   // outline
    case 'T': return 0xfff0a04bu;   // coat (A, 1x)
    case 'C': return 0xffe8953fu;   // coat
    case 'B': return 0xffb8682au;   // back / top of head
    case 'L': return 0xfff7c27au;   // belly / chest / muzzle
    case 'P': return 0xfff5c98fu;   // paws
    case 'E': return 0xff8a4216u;   // ear
    case 'e': return 0xff5c2a0cu;   // ear shade
    case 'K': return 0xff0e0a08u;   // eye
    case 'W': return 0xffffffffu;   // eye highlight
    case 'N': return 0xff101010u;   // nose
    case 'H': return 0xff8c8c8cu;   // nose highlight
    case 'R': return 0xffc8283au;   // collar
    case 'Y': return 0xfff2c632u;   // tag
    case 'D': return 0xff3a1c08u;   // tail tip
    default: return 0u;
    }
}
static inline unsigned texel_of(const Art &a, int tx, int ty) { return colour(a.rows[ty / 4][tx / 4]); }   // 4x4 per px
static inline unsigned texel(int tx, int ty) { return texel_of(ART, tx, ty); }

// ---- detailed A for GUI scale >= 2: A's silhouette at 2x (44 x 16 art px, 2 x 2 texels each) with
// thinned outlines, 3-tone coat, shaded ear, eye / nose highlights, mouth, collar + tag, light paws, dark tail tip
static const int DW = 44, DH = 16;
static inline char a_at(int x, int y) {   // A pixel or '.' outside
    return x < 0 || y < 0 || x >= ART_W || y >= 8 ? '.' : ART_A.rows[y][x];
}
static inline int blk(int v) { return v < 0 ? -1 : v / 2; }   // texel -> A pixel (floor)
static inline void build_detail(char d[DH][DW]) {
    for (int y = 0; y < DH; y++)
        for (int x = 0; x < DW; x++) {
            int ax = x / 2, ay = y / 2;
            char c = a_at(ax, ay);
            if (c == 'T') c = 'C';
            if (c == 'O') {
                // an outline block next to the outside keeps only its outer texels; a separator (no outside next
                // to it: between legs, around the ear) stays solid
                bool block_outer = a_at(ax - 1, ay) == '.' || a_at(ax + 1, ay) == '.' || a_at(ax, ay - 1) == '.' || a_at(ax, ay + 1) == '.';
                bool texel_outer = a_at(blk(x - 1), ay) == '.' || a_at(blk(x + 1), ay) == '.' ||
                                   a_at(ax, blk(y - 1)) == '.' || a_at(ax, blk(y + 1)) == '.';
                if (block_outer && !texel_outer) {
                    char n = '.';   // take the region of an inner neighbour
                    const int dx[4] = {-1, 1, 0, 0}, dy[4] = {0, 0, -1, 1};
                    for (int k = 0; k < 4 && n == '.'; k++) {
                        char m = a_at(ax + dx[k], ay + dy[k]);
                        if (m == 'T' || m == 'E') n = m == 'T' ? 'C' : 'E';
                    }
                    c = n == '.' ? 'O' : n;
                }
            }
            d[y][x] = c;
        }
    // tail (A (1,0) and (2,1)): darker shaft, black-brown tip
    for (int y = 0; y < 4; y++)
        for (int x = 2; x < 6; x++)
            if (d[y][x] == 'O') d[y][x] = y < 2 ? 'D' : 'B';
    // coat shading: top row of each fill run darker (back, top of head), bottom fill row of body lighter (belly)
    for (int x = 0; x < DW; x++)
        for (int y = 1; y < DH - 1; y++) {
            if (d[y][x] != 'C') continue;
            char up = d[y - 1][x], down = d[y + 1][x];
            if (up == 'O' || up == '.' || up == 'D') d[y][x] = 'B';
            else if ((down == 'O' || down == '.') && x < 30) d[y][x] = 'L';
        }
    // chest / muzzle lighter
    for (int y = 6; y < 10; y++)
        for (int x = 24; x < 30; x++)
            if (d[y][x] == 'C' && y >= 8) d[y][x] = 'L';
    for (int x = 36; x < 42; x++)
        if (d[7][x] == 'C' || d[7][x] == 'B') d[7][x] = 'L';
    // paws: the lowest fill texel of each leg
    for (int x = 0; x < DW; x++)
        for (int y = 11; y < DH - 1; y++)
            if ((d[y][x] == 'C' || d[y][x] == 'L' || d[y][x] == 'B') && d[y + 1][x] == 'O') d[y][x] = 'P';
    // ear shade: the lower / back edge of the ear
    for (int y = 0; y < DH; y++)
        for (int x = 0; x < DW; x++)
            if (d[y][x] == 'E' && (y + 1 >= DH || d[y + 1][x] != 'E' || (x > 0 && d[y][x - 1] != 'E'))) d[y][x] = 'e';
    // eye (A (18,1) -> texels 36..37, 2..3) with a highlight; nose (A (21,3) -> 42..43, 6..7) with a highlight
    d[2][37] = 'W';
    d[6][42] = 'H';
    // mouth line under the snout
    for (int x = 38; x < 42; x++) d[7][x] = x == 38 ? 'O' : (x < 41 ? 'O' : d[7][x]);
    // collar across the neck (x 26..27) with a gold tag hanging below it
    for (int y = 5; y < 10; y++)
        for (int x = 26; x < 28; x++)
            if (d[y][x] != '.' && d[y][x] != 'O' && d[y][x] != 'e' && d[y][x] != 'E') d[y][x] = 'R';
    d[10][26] = 'Y';
    d[10][27] = 'Y';
}
static inline unsigned detail_texel(const char d[DH][DW], int tx, int ty) { return colour(d[ty / 2][tx / 2]); }   // 2x2 per px

}   // namespace chat_dog
