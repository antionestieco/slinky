// Numeric persistence shared with the focused profile regression test.
struct FloatSet { char padding_00[0x28]; float min, max, value, saved; };
extern "C" void visit_float_setting(Visit *visitor, const char *name, FloatSet *s) {
    if (visitor->failed) return;
    int mode = visitor->mode;
    if (mode == 0) {
        cJSON *json = cjson_get_object_item(visitor->json, name);
        float r = s->saved, lo = s->min, hi = s->max;
        if (cjson_is_number(json)) {
            float d = (float)cjson_get_number_value(json);
            if (__builtin_isfinite(d)) r = d;
        }
        s->value = r;
    } else {

    if (mode == 1) {
        cJSON *j = visitor->json;

        visitor->failed |= cjson_add_number_to_object(j, name, (double)s->value) == 0;
    } else if (mode == 2) {
        s->saved = s->value;
    } else if (mode == 3) {
        s->value = s->saved;
    }
    }
}
struct Range { float min, max; };
struct RangeSet { char padding_00[0x38]; float lo, hi; Range cur, saved; };
static inline __attribute__((always_inline)) float clampf(float x, float lo, float hi) {
    float r = lo;
    if (!(lo > x)) {
        r = x;
        if (x > hi) r = hi;
    }
    return r;
}
extern "C" void visit_range_setting(Visit *visitor, const char *name, RangeSet *s) {
    if (visitor->failed) return;
    int mode = visitor->mode;
    if (mode == 0) {
        cJSON *json = cjson_get_object_item(visitor->json, name);
        Range r = s->saved;
        float lo = s->lo, hi = s->hi;
        if (cjson_is_object(json)) {
            float mn = (float)cjson_get_number_value(cjson_get_object_item(json, str_min));
            if (__builtin_isfinite(mn)) {
                float mx = (float)cjson_get_number_value(cjson_get_object_item(json, str_max));
                if (__builtin_isfinite(mx)) {
                    float a = mx < mn ? mx : mn;
                    r.min = a;
                    r.max = mx > mn ? mx : mn;
                }
            }
        }
        s->cur = r;
    } else {

    if (mode == 1) {
        cJSON *o = cjson_add_bool_to_object(visitor->json, name);
        if (!o) { visitor->failed = 1; return; }
        visitor->failed |= cjson_add_number_to_object(o, str_min, (double)s->cur.min) == 0;
        visitor->failed |= cjson_add_number_to_object(o, str_max, (double)s->cur.max) == 0;
    } else if (mode == 2) {
        s->saved = s->cur;
    } else if (mode == 3) {
        s->cur = s->saved;
    }
    }
}

