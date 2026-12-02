// Frutiger Aero pieces for the world-space overlays (Name Tags, Pointers). Immediate-mode GL through the client's GL
// slots, called only when GUI > Theme is Frutiger Aero (aero_hud_on). Glass pill = pale sky gradient, white gloss over
// the top half and a deep-aqua outline; the pointer is the same gel look in the pointer's own colour.
#include "slinky/engine.h"
#include "slinky/aero_theme.h"

extern "C" void (**ptr_to_pGlEnable)(unsigned);
extern "C" void (**ptr_to_pGlDisable)(unsigned);
extern "C" void (**ptr_to_pGlBlendFunc)(unsigned, unsigned);
extern "C" void (**ptr_to_pGlBegin)(unsigned);
extern "C" void (**ptr_to_pGlVertex2f)(float, float);
extern "C" void (**ptr_to_pGlEnd)();
extern "C" void (**ptr_to_pGlColor4f)(float, float, float, float);
extern "C" void (**ptr_to_pGlLineWidth)(float);

static const unsigned GL_BLEND_ = 0xbe2, GL_TEXTURE_2D_ = 0xde1;
static const unsigned GL_LINE_LOOP_ = 2, GL_TRIANGLE_FAN_ = 6, GL_TRIANGLE_STRIP_ = 5;

static float g_alpha = 1.0f;   // overall opacity of the current piece (fading arrows)
static void color(float r, float g, float b, float a) { (*ptr_to_pGlColor4f)(r, g, b, a * g_alpha); }
static void vert(float x, float y) { (*ptr_to_pGlVertex2f)(x, y); }
static float lerpf(float a, float b, float t) { return a + (b - a) * t; }

// Outline of x0..x1 / top..bot with corner radius r, walked clockwise from the top edge (no libm needed).
enum { SEG = 4, NPTS = 4 * (SEG + 1) };
static int round_rect(float x0, float top, float x1, float bot, float r, float *px, float *py) {
    static const float S[SEG + 1] = {0.0f, 0.3827f, 0.7071f, 0.9239f, 1.0f};   // sin of 0, 22.5, 45, 67.5, 90 degrees
    const float cx[4] = {x1 - r, x0 + r, x0 + r, x1 - r}, cy[4] = {top + r, top + r, bot - r, bot - r};
    static const int order[4] = {1, 0, 3, 2};   // top-left, top-right, bottom-right, bottom-left = one clockwise loop
    int n = 0;
    for (int oc = 0; oc < 4; oc++)
        for (int i = 0; i <= SEG; i++) {
            const int c = order[oc];
            float s = S[i], co = S[SEG - i], dx, dy;
            switch (c) {
            case 0: dx = s; dy = -co; break;     // top-right corner
            case 1: dx = -co; dy = -s; break;    // top-left
            case 2: dx = -s; dy = co; break;     // bottom-left
            default: dx = co; dy = s; break;     // bottom-right
            }
            px[n] = cx[c] + dx * r;
            py[n] = cy[c] + dy * r;
            n++;
        }
    return n;
}

// y0 / y1 = the two horizontal edges in the caller's units (name tags use 0 and -12, so either order is accepted)
// shader = the renderer keeps GlStateManager as the state owner (Badlion / shader packs): no direct state calls then,
// the caller has already disabled the texture through GlStateManager.
extern "C" void aero_world_tag_pill(float x0, float x1, float y0, float y1, bool shader) {
    const float top = y1 < y0 ? y1 : y0, bot = y1 < y0 ? y0 : y1;
    const float h = bot - top, r = h * 0.34f;
    float px[NPTS], py[NPTS];
    const int n = round_rect(x0, top, x1, bot, r, px, py);
    const float mx = (x0 + x1) * 0.5f, my = (top + bot) * 0.5f;
    if (!shader) {
        (*ptr_to_pGlDisable)(GL_TEXTURE_2D_);
        (*ptr_to_pGlEnable)(GL_BLEND_);
        (*ptr_to_pGlBlendFunc)(0x302, 0x303);
    }
    // soft drop shadow
    color(0.04f, 0.23f, 0.32f, 0.20f);
    (*ptr_to_pGlBegin)(GL_TRIANGLE_FAN_);
    vert(mx, my + 0.9f);
    for (int i = 0; i <= n; i++) { int j = (n - i) % n; vert(px[j], py[j] + 0.9f); }   // same winding as the plain plate (face culling)
    (*ptr_to_pGlEnd)();
    // body: ice at the top, clear aqua at the foot
    (*ptr_to_pGlBegin)(GL_TRIANGLE_FAN_);
    color(0.84f, 0.95f, 1.0f, 0.88f);
    vert(mx, my);
    for (int i = 0; i <= n; i++) {
        int j = (n - i) % n;
        float t = (py[j] - top) / h;
        color(lerpf(0.94f, 0.66f, t), lerpf(0.98f, 0.85f, t), lerpf(1.0f, 0.95f, t), 0.88f);
        vert(px[j], py[j]);
    }
    (*ptr_to_pGlEnd)();
    // gloss: white over the top half, fading out at the middle
    const float gx0 = x0 + r * 0.6f, gx1 = x1 - r * 0.6f, gy0 = top + h * 0.08f, gy1 = top + h * 0.5f;
    (*ptr_to_pGlBegin)(GL_TRIANGLE_STRIP_);
    color(1, 1, 1, 0.12f); vert(gx0, gy1); vert(gx1, gy1);
    color(1, 1, 1, 0.65f); vert(gx0, gy0); vert(gx1, gy0);
    (*ptr_to_pGlEnd)();
    // outline: deep aqua
    (*ptr_to_pGlLineWidth)(1.0f);
    color(0.09f, 0.41f, 0.55f, 0.95f);
    (*ptr_to_pGlBegin)(GL_LINE_LOOP_);
    for (int i = 0; i < n; i++) vert(px[i], py[i]);
    (*ptr_to_pGlEnd)();
}

// The pointer arrow (the engine's chevron: tip (0,-1), wings (-1,1)/(1,1), notch (0,0.5)) in gel style.
extern "C" void aero_world_pointer_a(float r, float g, float b, float alpha);
extern "C" void aero_world_pointer(float r, float g, float b) { aero_world_pointer_a(r, g, b, 1.0f); }
extern "C" void aero_world_pointer_a(float r, float g, float b, float alpha) {
    g_alpha = alpha;
    const float lr = r + (1.0f - r) * 0.72f, lg = g + (1.0f - g) * 0.72f, lb = b + (1.0f - b) * 0.72f;   // glossy tip
    const float dr = r * 0.60f, dg = g * 0.60f, db = b * 0.60f;                                          // deep notch
    (*ptr_to_pGlEnable)(GL_BLEND_);
    (*ptr_to_pGlBlendFunc)(0x302, 0x303);
    (*ptr_to_pGlBegin)(GL_TRIANGLE_FAN_);
    color(lr, lg, lb, 1);  vert(0.0f, -1.0f);
    color(r, g, b, 1);     vert(-1.0f, 1.0f);
    color(dr, dg, db, 1);  vert(0.0f, 0.5f);
    color(r, g, b, 1);     vert(1.0f, 1.0f);
    (*ptr_to_pGlEnd)();
    // gloss on the upper half
    (*ptr_to_pGlBegin)(GL_TRIANGLE_FAN_);
    color(1, 1, 1, 0.70f); vert(0.0f, -0.92f);
    color(1, 1, 1, 0.18f); vert(-0.62f, 0.52f);
    color(1, 1, 1, 0.02f); vert(0.0f, 0.12f);
    color(1, 1, 1, 0.18f); vert(0.62f, 0.52f);
    (*ptr_to_pGlEnd)();
    (*ptr_to_pGlLineWidth)(1.5f);
    color(dr * 0.6f, dg * 0.6f, db * 0.6f + 0.05f, 1);
    (*ptr_to_pGlBegin)(GL_LINE_LOOP_);
    vert(0.0f, -1.0f); vert(-1.0f, 1.0f); vert(0.0f, 0.5f); vert(1.0f, 1.0f);
    (*ptr_to_pGlEnd)();
    color(1, 1, 1, 0.85f);
    (*ptr_to_pGlLineWidth)(1.0f);
    (*ptr_to_pGlBegin)(GL_LINE_LOOP_);
    vert(0.0f, -0.80f); vert(-0.80f, 0.86f); vert(0.0f, 0.42f); vert(0.80f, 0.86f);
    (*ptr_to_pGlEnd)();
    g_alpha = 1.0f;
}
