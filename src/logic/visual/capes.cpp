// Capes - port of OpenJade's Cape (jade/client/module/render/Cape.java). Settings: src/modules/visual/capes.cpp.
//
// Jade returns its texture from AbstractClientPlayer.getLocationCape (a mixin). Slinky has no hook there, so the
// cape goes where that method reads it: your NetworkPlayerInfo.locationCape. getLocationCape() returns the field
// when it is set (NetworkPlayerInfo.getLocationCape only downloads when it is null), and vanilla's LayerCape, Lunar
// and Badlion draw it whenever you have no client cosmetic cape on. OptiFine (bundled in Badlion) reads its own
// AbstractClientPlayer.locationOfCape first, so an account with an OptiFine cape showed that one: that field is
// written too when it exists. Both are written every tick (a skin or OptiFine cape download can overwrite them);
// the values they had are put back when the module is turned off.
//
// Textures (Jade loadCapeTextures): the PNG bytes are in the DLL (capes_data.inc). ImageIO.read -> BufferedImage,
// a strip taller than 2:1 whose height is a multiple of half its width is split into frames (getSubimage), each
// frame is a DynamicTexture registered with TextureManager.getDynamicTextureLocation. Frame animation: 67 ms per
// frame, as Jade. "Jade" (Jade createJadeCapeTexture / updateJadeCapeAnimation): the bright pixels are darkened
// and then tinted every 100 ms with a colour that moves across the cape (Jade uses its theme colour; here a hue
// sweep), written into the texture's int[] and uploaded with updateDynamicTexture.
// "Custom": %USERPROFILE%\.slinky\cape.png through ImageIO.read(File), loaded again each time it is picked.
// Everything runs on the game thread inside the client tick, where the GL context is current.
#include "slinky/newmod.h"

struct CapePng { const unsigned char *data; int size; };
struct CapeDef { const char *name; int first, count; };
#include "capes_data.inc"

extern "C" ModDesc capes_module;
extern "C" EnumSetting capes_cape;
extern "C" const int capes_name_count;
FN(double, time_now, ());
FN(void *, libc_malloc, (unsigned long long n));
FN(void, libc_free, (void *ptr));

// "slinky_cape_<cape>_<tag><n>" (no printf in this image)
static void tex_name(char *out, int cape, const char *tag, int n) {
    const char *pre = "slinky_cape_";
    int k = 0;
    for (const char *p = pre; *p; p++) out[k++] = *p;
    char d[12];
    int m = 0;
    unsigned v = (unsigned)cape;
    do { d[m++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (m) out[k++] = d[--m];
    out[k++] = '_';
    for (const char *p = tag; *p; p++) out[k++] = *p;
    if (n >= 0) {
        v = (unsigned)n;
        do { d[m++] = (char)('0' + v % 10); v /= 10; } while (v);
        while (m) out[k++] = d[--m];
    }
    out[k] = 0;
}

enum { MAX_FRAMES = 64, CUSTOM = CAPE_DEF_COUNT, SLOT_COUNT = CAPE_DEF_COUNT + 1 };

struct J { Jvm *jvm; JNIEnv *env; const JNINativeInterface_ *t; JIds *ids; Ctx *ctx; };
static inline bool exc(J &j) {
    if (!j.t->ExceptionCheck(j.env)) return false;
    j.t->ExceptionClear(j.env);
    return true;
}
static inline void del(J &j, jobject o) { if (o) j.t->DeleteLocalRef(j.env, o); }

// ---- Java members ----
static bool looked_up, java_ok;
static jclass c_imageio, c_bais, c_image, c_dyn, c_tex_mgr, c_acp, c_file, c_system;
static jmethodID m_read_stream, m_read_file, m_bais_init, m_img_w, m_img_h, m_sub, m_dyn_init, m_dyn_data, m_dyn_upload,
    m_dyn_loc, m_get_tex_mgr, m_player_info, m_file_init, m_get_property;
static jfieldID f_cape;
static jfieldID f_of_cape;   // OptiFine's AbstractClientPlayer.locationOfCape (Badlion bundles OptiFine), when present

static void lookup(J &j) {
    if (looked_up) return;
    looked_up = true;
    Jvm *jvm = j.jvm;
    JIds *ids = j.ids;
    ext_class(jvm, &c_imageio, {"javax/imageio/ImageIO", "javax/imageio/ImageIO", "javax/imageio/ImageIO"});
    ext_class(jvm, &c_bais, {"java/io/ByteArrayInputStream", "java/io/ByteArrayInputStream", "java/io/ByteArrayInputStream"});
    ext_class(jvm, &c_image, {"java/awt/image/BufferedImage", "java/awt/image/BufferedImage", "java/awt/image/BufferedImage"});
    ext_class(jvm, &c_file, {"java/io/File", "java/io/File", "java/io/File"});
    ext_class(jvm, &c_system, {"java/lang/System", "java/lang/System", "java/lang/System"});
    ext_class(jvm, &c_dyn, {"blz", "net/minecraft/client/renderer/texture/DynamicTexture", "net/minecraft/client/renderer/texture/DynamicTexture"});
    ext_class(jvm, &c_tex_mgr, {"bmj", "net/minecraft/client/renderer/texture/TextureManager", "net/minecraft/client/renderer/texture/TextureManager"});
    ext_class(jvm, &c_acp, {"bet", "net/minecraft/client/entity/AbstractClientPlayer", "net/minecraft/client/entity/AbstractClientPlayer"});
    if (c_imageio) {
        ext_method(jvm, &m_read_stream, c_imageio, {"read", "read", "read"},
                   {"(Ljava/io/InputStream;)Ljava/awt/image/BufferedImage;", "(Ljava/io/InputStream;)Ljava/awt/image/BufferedImage;",
                    "(Ljava/io/InputStream;)Ljava/awt/image/BufferedImage;"}, true);
        ext_method(jvm, &m_read_file, c_imageio, {"read", "read", "read"},
                   {"(Ljava/io/File;)Ljava/awt/image/BufferedImage;", "(Ljava/io/File;)Ljava/awt/image/BufferedImage;",
                    "(Ljava/io/File;)Ljava/awt/image/BufferedImage;"}, true);
    }
    if (c_bais) ext_method(jvm, &m_bais_init, c_bais, {"<init>", "<init>", "<init>"}, {"([B)V", "([B)V", "([B)V"}, false);
    if (c_file) ext_method(jvm, &m_file_init, c_file, {"<init>", "<init>", "<init>"},
                           {"(Ljava/lang/String;Ljava/lang/String;)V", "(Ljava/lang/String;Ljava/lang/String;)V", "(Ljava/lang/String;Ljava/lang/String;)V"}, false);
    if (c_system) ext_method(jvm, &m_get_property, c_system, {"getProperty", "getProperty", "getProperty"},
                             {"(Ljava/lang/String;)Ljava/lang/String;", "(Ljava/lang/String;)Ljava/lang/String;", "(Ljava/lang/String;)Ljava/lang/String;"}, true);
    if (c_image) {
        ext_method(jvm, &m_img_w, c_image, {"getWidth", "getWidth", "getWidth"}, {"()I", "()I", "()I"}, false);
        ext_method(jvm, &m_img_h, c_image, {"getHeight", "getHeight", "getHeight"}, {"()I", "()I", "()I"}, false);
        ext_method(jvm, &m_sub, c_image, {"getSubimage", "getSubimage", "getSubimage"},
                   {"(IIII)Ljava/awt/image/BufferedImage;", "(IIII)Ljava/awt/image/BufferedImage;", "(IIII)Ljava/awt/image/BufferedImage;"}, false);
    }
    if (c_dyn) {
        ext_method(jvm, &m_dyn_init, c_dyn, {"<init>", "<init>", "<init>"},
                   {"(Ljava/awt/image/BufferedImage;)V", "(Ljava/awt/image/BufferedImage;)V", "(Ljava/awt/image/BufferedImage;)V"}, false);
        ext_method(jvm, &m_dyn_data, c_dyn, {"e", "getTextureData", "func_110565_c"}, {"()[I", "()[I", "()[I"}, false);
        ext_method(jvm, &m_dyn_upload, c_dyn, {"d", "updateDynamicTexture", "func_110564_a"}, {"()V", "()V", "()V"}, false);
    }
    if (c_tex_mgr)
        ext_method(jvm, &m_dyn_loc, c_tex_mgr, {"a", "getDynamicTextureLocation", "func_110578_a"},
                   {"(Ljava/lang/String;Lblz;)Ljy;",
                    "(Ljava/lang/String;Lnet/minecraft/client/renderer/texture/DynamicTexture;)Lnet/minecraft/util/ResourceLocation;",
                    "(Ljava/lang/String;Lnet/minecraft/client/renderer/texture/DynamicTexture;)Lnet/minecraft/util/ResourceLocation;"}, false);
    ext_method(jvm, &m_get_tex_mgr, ids->Minecraft, {"P", "getTextureManager", "func_110434_K"},
               {"()Lbmj;", "()Lnet/minecraft/client/renderer/texture/TextureManager;", "()Lnet/minecraft/client/renderer/texture/TextureManager;"}, false);
    if (c_acp)
        ext_method(jvm, &m_player_info, c_acp, {"b", "getPlayerInfo", "func_175155_b"},
                   {"()Lbdc;", "()Lnet/minecraft/client/network/NetworkPlayerInfo;", "()Lnet/minecraft/client/network/NetworkPlayerInfo;"}, false);
    if (ids->NetworkPlayerInfo)
        ext_field(jvm, &f_cape, ids->NetworkPlayerInfo, {"f", "locationCape", "field_178862_f"},
                  {"Ljy;", "Lnet/minecraft/util/ResourceLocation;", "Lnet/minecraft/util/ResourceLocation;"}, false);
    exc(j);
    // OptiFine: getLocationCape() returns locationOfCape (the OptiFine cape) before it reads the player-list entry,
    // so an account with an OptiFine cape never showed ours. Its own field, not obfuscated.
    if (c_acp)
        ext_field(jvm, &f_of_cape, c_acp, {"locationOfCape", "locationOfCape", "locationOfCape"},
                  {"Ljy;", "Lnet/minecraft/util/ResourceLocation;", "Lnet/minecraft/util/ResourceLocation;"}, false);
    exc(j);
    java_ok = c_imageio && m_read_stream && c_bais && m_bais_init && c_image && m_img_w && m_img_h && m_sub && c_dyn && m_dyn_init &&
              m_dyn_loc && m_get_tex_mgr && m_player_info && f_cape && c_acp;
}

// ---- textures ----
struct Slot {
    unsigned char tried;       // loaded (or failed) once
    int frames;
    jobject loc[MAX_FRAMES];   // global ResourceLocations
};
static Slot slots[SLOT_COUNT];
// the Jade cape's colour shift (Jade createJadeCapeTexture): base pixels, the tinted ones and their weights
static jobject jade_tex;           // global DynamicTexture
static int *jade_base, *jade_idx, *jade_w, jade_n, jade_width, jade_len;
static double jade_last;

static void slot_free(J *j, Slot *s) {
    for (int i = 0; i < s->frames; i++)
        if (s->loc[i] && j) j->t->DeleteGlobalRef(j->env, s->loc[i]);
    s->frames = 0;
    s->tried = 0;
}
static void jade_free(J *j) {
    if (jade_tex && j) j->t->DeleteGlobalRef(j->env, jade_tex);
    jade_tex = nullptr;
    libc_free(jade_base); libc_free(jade_idx); libc_free(jade_w);
    jade_base = jade_idx = jade_w = nullptr;
    jade_n = jade_width = jade_len = 0;
}

// DynamicTexture(image) -> TextureManager.getDynamicTextureLocation(name, texture) -> global ResourceLocation
static jobject register_texture(J &j, jobject tex_mgr, jobject image, const char *name, jobject *texture_out) {
    jobject tex = j.t->NewObject(j.env, c_dyn, m_dyn_init, image);
    if (exc(j) || !tex) return nullptr;
    jobject n = j.t->NewStringUTF(j.env, name);
    jobject loc = (exc(j) || !n) ? nullptr : j.t->CallObjectMethod(j.env, tex_mgr, m_dyn_loc, n, tex);
    if (exc(j)) loc = nullptr;
    del(j, n);
    jobject g = loc ? j.t->NewGlobalRef(j.env, loc) : nullptr;
    del(j, loc);
    if (texture_out && g) *texture_out = j.t->NewGlobalRef(j.env, tex);
    del(j, tex);
    return g;
}

static jobject read_png(J &j, const CapePng &png) {
    jbyteArray arr = j.t->NewByteArray(j.env, png.size);
    if (exc(j) || !arr) return nullptr;
    j.t->SetByteArrayRegion(j.env, arr, 0, png.size, (const jbyte *)png.data);
    jobject in = exc(j) ? nullptr : j.t->NewObject(j.env, c_bais, m_bais_init, arr);
    jobject img = (exc(j) || !in) ? nullptr : j.t->CallStaticObjectMethod(j.env, c_imageio, m_read_stream, in);
    if (exc(j)) img = nullptr;
    del(j, in);
    del(j, arr);
    return img;
}
static jobject read_custom(J &j) {
    if (!c_file || !m_file_init || !m_read_file || !c_system || !m_get_property) return nullptr;
    jobject key = j.t->NewStringUTF(j.env, "user.home");
    jobject home = (exc(j) || !key) ? nullptr : j.t->CallStaticObjectMethod(j.env, c_system, m_get_property, key);
    jobject rel = exc(j) ? nullptr : j.t->NewStringUTF(j.env, ".slinky/cape.png");
    jobject file = (exc(j) || !home || !rel) ? nullptr : j.t->NewObject(j.env, c_file, m_file_init, home, rel);
    jobject img = (exc(j) || !file) ? nullptr : j.t->CallStaticObjectMethod(j.env, c_imageio, m_read_file, file);
    if (exc(j)) img = nullptr;   // missing or unreadable file: no cape
    del(j, key); del(j, home); del(j, rel); del(j, file);
    return img;
}

// Jade createJadeCapeTexture: pixels with alpha and max(r,g,b) > 26 become 0x181818 (alpha kept) and get a tint
// weight (max - 24) * 255 / 231
static void jade_prepare(J &j, jobject tex) {
    if (!m_dyn_data || !m_dyn_upload) return;
    jintArray data = (jintArray)j.t->CallObjectMethod(j.env, tex, m_dyn_data);
    if (exc(j) || !data) return;
    int len = j.t->GetArrayLength(j.env, data);
    if (len <= 0 || len > 1 << 20) { del(j, data); return; }
    jade_base = (int *)libc_malloc((unsigned long long)len * sizeof(int));
    jade_idx = (int *)libc_malloc((unsigned long long)len * sizeof(int));
    jade_w = (int *)libc_malloc((unsigned long long)len * sizeof(int));
    if (!jade_base || !jade_idx || !jade_w) { jade_free(&j); return; }
    j.t->GetIntArrayRegion(j.env, data, 0, len, (jint *)jade_base);
    del(j, data);
    if (exc(j)) { jade_free(&j); return; }
    jade_n = 0;
    for (int i = 0; i < len; i++) {
        unsigned p = (unsigned)jade_base[i];
        int a = p >> 24 & 0xff, r = p >> 16 & 0xff, g = p >> 8 & 0xff, b = p & 0xff;
        int m = r > g ? (r > b ? r : b) : (g > b ? g : b);
        if (a > 0 && m > 26) {
            int w = (m - 24) * 255 / 231;
            jade_idx[jade_n] = i;
            jade_w[jade_n] = w < 0 ? 0 : (w > 255 ? 255 : w);
            jade_n++;
            jade_base[i] = (int)((unsigned)a << 24 | 0x181818u);
        }
    }
    jade_len = len;
    jade_tex = j.t->NewGlobalRef(j.env, tex);
}
static unsigned hue_rgb(double h) {
    h -= (double)(long long)h;
    if (h < 0) h += 1.0;
    double s = 0.65, v = 1.0, f = h * 6.0;
    int i = (int)f;
    double fr = f - i, p = v * (1 - s), q = v * (1 - s * fr), t = v * (1 - s * (1 - fr));
    double r, g, b;
    switch (i % 6) {
        case 0: r = v; g = t; b = p; break;
        case 1: r = q; g = v; b = p; break;
        case 2: r = p; g = v; b = t; break;
        case 3: r = p; g = q; b = v; break;
        case 4: r = t; g = p; b = v; break;
        default: r = v; g = p; b = q; break;
    }
    return (unsigned)(r * 255) << 16 | (unsigned)(g * 255) << 8 | (unsigned)(b * 255);
}
// Jade updateJadeCapeAnimation: every 100 ms, blend each tinted pixel toward colour(x * 0.175) by its weight
static void jade_animate(J &j) {
    if (!jade_tex || !jade_n || jade_width <= 0) return;
    double now = time_now();
    if (now - jade_last < 0.1 && now >= jade_last) return;
    jade_last = now;
    jintArray data = (jintArray)j.t->CallObjectMethod(j.env, jade_tex, m_dyn_data);
    if (exc(j) || !data) return;
    if (j.t->GetArrayLength(j.env, data) != jade_len) { del(j, data); return; }
    jint *px = (jint *)j.t->GetPrimitiveArrayCritical(j.env, data, nullptr);
    if (px) {
        double phase = now * 0.25;
        for (int k = 0; k < jade_n; k++) {
            int i = jade_idx[k], w = jade_w[k], iw = 255 - w;
            unsigned base = (unsigned)jade_base[i];
            unsigned c = hue_rgb(phase + (i % jade_width) * 0.175 / 24.0);
            unsigned r = ((base >> 16 & 0xff) * iw + (c >> 16 & 0xff) * w) / 255;
            unsigned g = ((base >> 8 & 0xff) * iw + (c >> 8 & 0xff) * w) / 255;
            unsigned b = ((base & 0xff) * iw + (c & 0xff) * w) / 255;
            px[i] = (jint)((base & 0xff000000u) | r << 16 | g << 8 | b);
        }
        j.t->ReleasePrimitiveArrayCritical(j.env, data, px, 0);
    }
    del(j, data);
    j.t->CallVoidMethod(j.env, jade_tex, m_dyn_upload);
    exc(j);
}

static void add_frames(J &j, jobject tex_mgr, jobject img, int cape, Slot *s, bool jade) {
    int w = j.t->CallIntMethod(j.env, img, m_img_w);
    int h = j.t->CallIntMethod(j.env, img, m_img_h);
    if (exc(j) || w <= 0 || h <= 0) return;
    int fh = w / 2 > 0 ? w / 2 : 1;
    char name[48];
    if (jade) {
        jobject tex = nullptr;
        tex_name(name, cape, "jade", -1);
        jobject loc = register_texture(j, tex_mgr, img, name, &tex);
        if (loc && s->frames < MAX_FRAMES) s->loc[s->frames++] = loc;
        if (tex) {
            jade_width = w;
            jade_prepare(j, tex);
            j.t->DeleteGlobalRef(j.env, tex);
        }
        return;
    }
    if (h > fh && h % fh == 0) {   // Jade: a vertical strip of 2:1 frames
        for (int f = 0; f < h / fh && s->frames < MAX_FRAMES; f++) {
            jobject sub = j.t->CallObjectMethod(j.env, img, m_sub, 0, f * fh, w, fh);
            if (exc(j) || !sub) continue;
            tex_name(name, cape, "f", f);
            jobject loc = register_texture(j, tex_mgr, sub, name, nullptr);
            if (loc) s->loc[s->frames++] = loc;
            del(j, sub);
        }
        return;
    }
    tex_name(name, cape, "", s->frames);
    jobject loc = register_texture(j, tex_mgr, img, name, nullptr);
    if (loc && s->frames < MAX_FRAMES) s->loc[s->frames++] = loc;
}

static void load_slot(J &j, int cape) {
    Slot *s = &slots[cape];
    if (s->tried) return;
    s->tried = 1;
    if (j.t->PushLocalFrame(j.env, 64) < 0) { exc(j); return; }
    jobject tex_mgr = j.t->CallObjectMethod(j.env, (jobject)j.ctx->minecraft, m_get_tex_mgr);
    if (!exc(j) && tex_mgr) {
        if (cape == CUSTOM) {
            jobject img = read_custom(j);
            if (img) add_frames(j, tex_mgr, img, cape, s, false);
        } else {
            const CapeDef &d = cape_defs[cape];
            bool jade = d.count == 1 && __builtin_strcmp(d.name, "Jade") == 0;
            if (jade && jade_tex) jade_free(&j);
            for (int k = 0; k < d.count; k++) {
                if (j.t->PushLocalFrame(j.env, 16) < 0) { exc(j); break; }
                jobject img = read_png(j, cape_pngs[d.first + k]);
                if (img) add_frames(j, tex_mgr, img, cape, s, jade);
                j.t->PopLocalFrame(j.env, nullptr);
            }
        }
    }
    exc(j);
    j.t->PopLocalFrame(j.env, nullptr);
}

// ---- the fields the cape is read from: your player-list entry's locationCape, and OptiFine's locationOfCape on your
// player entity. Each keeps the object written, the value it had (put back on disable) and the value we wrote ----
struct CapeField {
    jfieldID *field;
    jobject owner;     // global ref of the object whose field we replaced
    jobject saved;     // global ref of the value it had (may be null)
    jobject shown;     // the ResourceLocation we last wrote (not owned)
};
static CapeField f_info = {&f_cape, nullptr, nullptr, nullptr};
static CapeField f_optifine = {&f_of_cape, nullptr, nullptr, nullptr};
static int last_choice = -1;

static void field_restore(J *j, CapeField &c) {
    if (c.owner && j && *c.field) {
        jobject now = j->t->GetObjectField(j->env, c.owner, *c.field);
        bool ours = !exc(*j) && now && c.shown && j->t->IsSameObject(j->env, now, c.shown);
        del(*j, now);
        if (ours) {
            j->t->SetObjectField(j->env, c.owner, *c.field, c.saved);
            exc(*j);
        }
    }
    if (j) {
        if (c.owner) j->t->DeleteGlobalRef(j->env, c.owner);
        if (c.saved) j->t->DeleteGlobalRef(j->env, c.saved);
    }
    c.owner = c.saved = nullptr;
    c.shown = nullptr;
}
static void restore(J *j) {
    field_restore(j, f_info);
    field_restore(j, f_optifine);
}

// write `want` into owner's field each tick (no texture loaded: the saved value); a value the game sets later (a skin
// or OptiFine cape download finishing) becomes the one to put back
static void field_apply(J &j, CapeField &c, jobject owner, jobject want) {
    if (!*c.field || !owner) return;
    if (!c.owner || !j.t->IsSameObject(j.env, owner, c.owner)) {
        // a new object (world / server change, respawn): keep its own cape to put back later
        field_restore(&j, c);
        c.owner = j.t->NewGlobalRef(j.env, owner);
        jobject own = j.t->GetObjectField(j.env, owner, *c.field);
        c.saved = (!exc(j) && own) ? j.t->NewGlobalRef(j.env, own) : nullptr;
        del(j, own);
        c.shown = nullptr;
    }
    jobject now = j.t->GetObjectField(j.env, owner, *c.field);
    if (!exc(j)) {
        bool ours = now && c.shown && j.t->IsSameObject(j.env, now, c.shown);
        if (!ours && now && !(c.saved && j.t->IsSameObject(j.env, now, c.saved))) {
            if (c.saved) j.t->DeleteGlobalRef(j.env, c.saved);
            c.saved = j.t->NewGlobalRef(j.env, now);
        }
        jobject target = want ? want : c.saved;
        if (!(now && target && j.t->IsSameObject(j.env, now, target)) && (now || target)) {
            j.t->SetObjectField(j.env, owner, *c.field, target);
            exc(j);
        }
        c.shown = want;
    }
    del(j, now);
}

static bool begin(J &j, Ctx *ctx) {
    if (!ctx || !ctx->jvm || !ctx->minecraft) return false;
    j.jvm = (Jvm *)ctx->jvm;
    if (!j.jvm->env || !j.jvm->ids || j.jvm->ids->variant == 0) return false;
    j.env = j.jvm->env;
    j.t = slinky_jni(j.env);
    j.ids = j.jvm->ids;
    j.ctx = ctx;
    if (!j.t || j.t->PushLocalFrame(j.env, 32) < 0) {
        if (j.t) exc(j);
        return false;
    }
    lookup(j);
    if (!java_ok) {
        j.t->PopLocalFrame(j.env, nullptr);
        return false;
    }
    return true;
}
static inline void end(J &j) {
    exc(j);
    j.t->PopLocalFrame(j.env, nullptr);
}

extern "C" void capes_on_late_tick(void *event) {
    Ctx *ctx = event ? ((Hook *)event)->ctx : nullptr;
    if (!capes_module.enabled || !ctx || !ctx->player || !ctx->world) return;
    J j;
    if (!begin(j, ctx)) return;
    int choice = capes_cape.value;
    if (choice < 0 || choice >= SLOT_COUNT) choice = 0;
    if (choice != last_choice) {
        if (choice == CUSTOM) slot_free(&j, &slots[CUSTOM]);   // pick up a new cape.png each time Custom is picked
        last_choice = choice;
    }
    load_slot(j, choice);
    Slot *s = &slots[choice];
    jobject want = nullptr;
    if (s->frames == 1) want = s->loc[0];
    else if (s->frames > 1) want = s->loc[(long long)(time_now() * 1000.0 / 67.0) % s->frames];   // Jade: 67 ms a frame
    if (choice < CAPE_DEF_COUNT && s->frames == 1 && jade_tex && __builtin_strcmp(cape_defs[choice].name, "Jade") == 0) jade_animate(j);

    jobject info = j.t->CallObjectMethod(j.env, (jobject)ctx->player, m_player_info);
    if (exc(j)) info = nullptr;
    if (info) field_apply(j, f_info, info, want);
    del(j, info);
    field_apply(j, f_optifine, (jobject)ctx->player, want);   // OptiFine (Badlion): read before the list entry
    end(j);
}

struct CapesToggle { char padding_00[8]; Ctx *ctx; void *desc; unsigned char on; };
extern "C" void capes_on_toggle(void *event) {
    CapesToggle *e = (CapesToggle *)event;
    if (!e || e->desc != (void *)&capes_module || e->on) return;
    J j;
    if (!begin(j, e->ctx)) return;
    restore(&j);
    end(j);
}

extern "C" void capes_on_shutdown(void *event) {
    Ctx *ctx = event ? ((Hook *)event)->ctx : nullptr;
    J j;
    if (!begin(j, ctx)) return;
    restore(&j);
    for (int i = 0; i < SLOT_COUNT; i++) slot_free(&j, &slots[i]);
    jade_free(&j);
    last_choice = -1;
    end(j);
}
