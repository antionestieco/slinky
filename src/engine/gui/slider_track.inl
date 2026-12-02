// Shared by the GUI and the focused numeric-input regression test.
// ---- slider: drag along the track or type a value (after a double click), rounded to step, clamped ----
struct R16g { float x, y, w, h; };
FN(unsigned char, clicked_inside_r_frame, (GuiState *gui, R16g r));
FN(void, start_dragging_item_b, (GuiState *gui, void *item, void *other_object));
FN(bool, dragged_item_is, (GuiState *gui, void *item));
FN(const char *, take_dragged_item, (GuiState *gui));
FN(void, numeric_text_filter, (char *buf, char character));
FN(float, libc_roundf, (float x));   // roundf
extern "C" const float tenth_b;
extern "C" const double factor_0_1_in_gui_controls;
extern "C" unsigned char draw_slider_track(GuiState *gui, const R16g *track, const R16g *hit, float lo, float hi, float step,
                                  float scale, unsigned char *active, float *val) {
    if (clicked_inside_r_frame(gui, *hit)) {
        *active = 1;
        if (gui->numeric_drag_enabled == 1) start_dragging_item_b(gui, (void *)numeric_text_filter, val);
    } else if (gui->click_capture == 0 && !dragged_item_is(gui, val)) {
        *active = 0;
    }
    unsigned char a = *active;
    if (a != 1) return a;
    float v;
    bool typed = dragged_item_is(gui, val);
    if (typed) {
        const char *s = take_dragged_item(gui);
        if (!s) return a;
        int neg = *s == '-';
        const char *p = s + neg;
        int sign = -neg | 1;
        double ip = 0;
        char c = *p;
        while ((unsigned)(c - '0') <= 9) {
            ip = ip * 10 + (c - '0');
            c = *++p;
        }
        if ((unsigned char)(c | 2) == '.') {
            float f = 0.0f;
            float m = tenth_b;
            ++p;
            for (int d; (unsigned)(d = *p - '0') < 10; p++) {
                f += (float)d * m;
                m = (float)((double)m * factor_0_1_in_gui_controls);
            }
            v = ((float)ip + f) * (float)sign;
        } else {
            v = (float)(ip * sign);
        }
        if (scale != 0.0f) v /= scale;
    } else {
        float t = (gui->mouse_scene.x - track->x) / track->w;
        v = (hi - lo) * t + lo;
    }
    if (step != 0.0f) v = libc_roundf(v / step) * step;
    if (!__builtin_isfinite(v)) return a;
    *val = v;
    if (!typed) {
        if (lo >= v) *val = lo;
        else if (!(v < hi)) *val = hi;
    }
    return a;
}

