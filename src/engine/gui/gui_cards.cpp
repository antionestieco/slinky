// GUI: module cards - header, settings body, per-card open/close animation.
#include "slinky/engine.h"
#include "slinky/gui_state.h"
#include "slinky/aero_theme.h"
#include "slinky/search_editor.h"
#include "slinky/gui_palette.h"
#include <nanovg.h>
FN(bool, tweaker_module_hidden,(void *));
FN(void, close_popup, (void *x));
extern "C" void close_popup_now(void *x) { close_popup(x); }
extern "C" void reset_drag_state(GuiState *gui) { gui->input_mode = 0; gui->click_capture = 0; }

struct R16f { float x, y, w, h; };
struct V4f { float x, y, z, w; };
FN(float, libc_powf, (float x, float y));   // powf
FN(void, nvg_GlobalAlpha, (void *nvg, float alpha));
FN(V4f, nvg_rgba_f, (float r, float g, float b, float a));
FN(V4f, nvg_trans_rgba_f, (V4f c, float k));
FN(void, nvg_FillColor, (void *nvg, V4f *c));
FN(R16f, make_rect, (float x, float y, float w, float h));
FN(void, draw_rect_filled, (void *window, R16f *r));
FN(void, nvg_Translate, (void *nvg, float a, float b));
extern "C" const float one_in_gui_cards, five_in_gui_cards, gui_card_header_grey_level, colour_alpha_0_75, gui_card_slide_offset, factor_50;
struct WinA { void *ig; char padding_08[0x10]; float w, h; };
// open/close animation: ease-out alpha, dimmed backdrop, slide offset
extern "C" void card_open_animation(WinA *window, float t) {
    float one = one_in_gui_cards;
    float alpha = one - libc_powf(one - t, five_in_gui_cards);
    void *nvg = window->ig;
    nvg_GlobalAlpha(nvg, alpha);
    const GuiColor &bk = gui_palette()->backdrop;   // Default: gui_card_header_grey_level
    V4f c = nvg_rgba_f(bk.r, bk.g, bk.b, 1.0f);
    V4f c2 = nvg_trans_rgba_f(c, colour_alpha_0_75);
    nvg_FillColor(nvg, &c2);
    R16f r = make_rect(0.0f, 0.0f, window->w, window->h);
    if (aero_enabled()) aero_backdrop(nvg,window->w,window->h);
    else draw_rect_filled(window, &r);
    nvg_Translate(nvg, 0.0f, gui_card_slide_offset);
    nvg_Translate(nvg, 0.0f, alpha * factor_50);
}

// ---- module cards of one category: header (name, bind button, toggle), description, settings ----
struct Reg2 { void **list; unsigned long long n; };
struct Mgr2 { void *mods; unsigned long long count; Reg2 cat[5]; char padding_60[0x308 - 0x60]; void *set308; };
struct ModC { const char *name; const char *desc; char padding_10[4]; unsigned char enabled; char padding_15[3]; unsigned flags;
              int bind; unsigned char hold; char padding_21[7]; char anim[0x10]; float height; char padding_3c[4];
              unsigned char expanded; char padding_41[0x1b7]; void (*settings)(GuiState *gui, void *w); };
FN(void, choose_columns, (GuiState *gui, float w));
FN(R16f, add_cell, (GuiState *gui, float h));
FN(bool, rects_intersect, (const R16f *a, const R16f *b));
FN(bool, mouse_over_rect_r, (GuiState *gui,const R16f *r));
FN(void, draw_rect_rounded, (void *window, const R16f *r, float round));
FN(void, nvg_Scissor, (void *nvg, float x, float y, float w, float h));
FN(void, begin_content, (void *window, GuiState *gui, R16f *r, float pad, float f));
FN(void, pop_layout_row, (GuiState *gui, int n));
FN(float, draw_module_header, (GuiState *gui, void *object, void *other_object, const R16f *r, float fsz, const V4f *col, const V4f *hcol, const char *text));
FN(void, nvg_FontSize, (void *nvg, float size));
FN(float, draw_text, (void *window, R16f r, int align, int col, const char *text));
FN(void, draw_module_description, (GuiState *gui, void *object, void *cbArg, void *target, int key, unsigned char *hold, const R16f *r));
FN(bool, draw_animated_description, (GuiState *gui, void *object, R16f *r, void *anim, unsigned char *val));
FN(void, queue_module_toggle, (void *module_manager, void *module, unsigned char enabled));
FN(float, end_layout_row, (void *window, GuiState *gui));
FN(float, lerp_clamped_float, (float a, float b, float t));
extern "C" const float gui_cards_column_width, gui_card_background_grey_level, row_height_20_in_gui_cards, content_padding_8_in_gui_cards, font_size_16_in_gui_cards, colour_level_0_866667_in_gui_cards, colour_level_1_in_gui_cards_a,
    rect_extent_5_in_gui_cards_a, rect_extent_neg_40, rect_extent_40, colour_level_0_6_in_gui_cards, colour_level_0_733333, offset_9_22337e18;
extern "C" const double divisor_0_05_in_gui_cards;
static inline __attribute__((always_inline)) V4f grey12(float k) { return nvg_rgba_f(k, k, k, 1.0f); }
static inline __attribute__((always_inline)) V4f pal4(const GuiColor &c) { return nvg_rgba_f(c.r, c.g, c.b, c.a); }
static inline __attribute__((always_inline)) NVGcolor nvgc(const GuiColor &c, float a) { return nvgRGBAf(c.r, c.g, c.b, a); }
static SearchEditor search_editor={};
static float search_offset;
#define module_query search_editor.text
#include "slinky/module_search.h"
FN(bool,search_modifier,(int));
FN(bool,search_clipboard_copy,(const char *,unsigned));
FN(bool,search_clipboard_paste,(char *,unsigned));
extern "C" bool module_search_input(GuiState *gui,int key,const unsigned char *chars){
 if(gui->input_mode!=4)return false;
 if(key==1||key==0x55||key==0x57){gui->input_mode=0;return key!=1;}
 bool ctrl=search_modifier(0x11),shift=search_modifier(0x10);
 if(ctrl&&(key==28||key==49)){unsigned a=search_editor.begin(),b=search_editor.end();if(b>a&&search_clipboard_copy(module_query+a,b-a)&&key==49)search_editor.erase();}
 else if(ctrl&&key==47){char paste[101];if(search_clipboard_paste(paste,sizeof(paste)))search_editor.insert(paste);}
 else if(ctrl||key==0x53||key==0x5f||key==0x3f||key==0x41||key==0x5b||key==0x5c)search_editor.key(key,ctrl,shift);
 else if(chars&&chars[0]>=32)search_editor.insert((const char *)chars);
 gui->scroll=0;return true;
}
FN(bool, clicked_inside_r_frame, (GuiState *gui, R16f r));
FN(const char *, ss_proof_name_alert, (const void *module));   // screenshare_proof.cpp: red alert after the name
// draws `alert` in red after the module name ending at x (vertical middle `mid`); returns where it ends
static float draw_name_alert(NVGcontext *vg, const char *alert, float x, float mid, float size) {
    nvgSave(vg);
    nvgFontSize(vg, size);
    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
    nvgFillColor(vg, nvgRGBA(255, 64, 64, 255));
    float end = nvgText(vg, x, mid, alert, nullptr);
    nvgRestore(vg);
    return end;
}
extern "C" void draw_module_cards(GuiState *gui, WinA *window, Mgr2 *mgr, unsigned cat, float dt) {
    void *nvg = window->ig;
    choose_columns(gui, 10000.0f);
    R16f search=add_cell(gui,36.0f);
    auto vg=(NVGcontext *)nvg;bool aero=aero_enabled(),focused=gui->input_mode==4;const GuiPalette *pal=gui_palette();
    nvgSave(vg);
    if(aero)aero_surface(nvg,search.x,search.y,search.w,search.h,8.0f,3,focused,mouse_over_rect_r(gui,&search));
    else{nvgBeginPath(vg);nvgRoundedRect(vg,search.x,search.y,search.w,search.h,20);   /* the top bar / module cards radius */nvgFillColor(vg,nvgc(pal->search_bg,pal->search_bg.a));nvgFill(vg);if(focused){nvgStrokeWidth(vg,1);nvgStrokeColor(vg,nvgc(pal->search_focus,pal->search_focus.a));nvgStroke(vg);}}
    R16f clear={search.x+search.w-54,search.y,54,search.h};
    R16f field={search.x+34,search.y,search.w-94,search.h};
    if(module_query[0]&&clicked_inside_r_frame(gui,clear)){search_editor.clear();gui->input_mode=4;gui->scroll=0;}
    else if(clicked_inside_r_frame(gui,search)){gui->input_mode=4;focused=true;nvgFontSize(vg,15);nvgTextAlign(vg,NVG_ALIGN_LEFT|NVG_ALIGN_MIDDLE);float target=gui->mouse_scene.x-field.x+search_offset;unsigned nearest=0;float distance=1e9f;for(unsigned i=0;;i=search_editor.right(i)){float x=nvgTextBounds(vg,0,0,module_query,module_query+i,nullptr);float d=x-target;if(d<0)d=-d;if(d<distance){distance=d;nearest=i;}if(i==search_editor.size())break;}search_editor.move(nearest,search_modifier(0x10));}
    NVGcolor ink=aero?nvgRGB(25,57,76):nvgc(pal->search_ink,1.0f);
    nvgStrokeColor(vg,ink);nvgStrokeWidth(vg,1.5f);nvgBeginPath(vg);nvgCircle(vg,search.x+16,search.y+16,5);nvgMoveTo(vg,search.x+20,search.y+20);nvgLineTo(vg,search.x+24,search.y+24);nvgStroke(vg);
    nvgFontSize(vg,15);nvgTextAlign(vg,NVG_ALIGN_LEFT|NVG_ALIGN_MIDDLE);if(aero)aero_apply_font(vg);
    float caret=nvgTextBounds(vg,0,0,module_query,module_query+search_editor.cursor,nullptr);float offset=caret>field.w-3?caret-field.w+3:0;search_offset=offset;
    nvgIntersectScissor(vg,field.x,field.y,field.w,field.h);
    if(focused&&search_editor.cursor!=search_editor.anchor){float left=nvgTextBounds(vg,0,0,module_query,module_query+search_editor.begin(),nullptr),right=nvgTextBounds(vg,0,0,module_query,module_query+search_editor.end(),nullptr);nvgBeginPath(vg);nvgRect(vg,field.x+left-offset,field.y+7,right-left,22);nvgFillColor(vg,aero?nvgRGBA(57,155,210,100):nvgc(pal->selection,pal->selection.a));nvgFill(vg);}
    nvgFillColor(vg,module_query[0]?ink:(aero?nvgRGBA(25,57,76,155):nvgc(pal->search_ink,150/255.0f)));nvgText(vg,field.x-offset,field.y+field.h*.5f,module_query[0]?module_query:"Search all modules...",nullptr);
    if(focused){nvgBeginPath(vg);nvgRect(vg,field.x+caret-offset,field.y+9,1,18);nvgFillColor(vg,ink);nvgFill(vg);}
    nvgRestore(vg);
    if(module_query[0]){V4f color=aero?nvg_rgba_f(.1f,.22f,.3f,1):pal4(pal->clear_ink);nvg_FillColor(nvg,&color);nvg_FontSize(nvg,13);draw_text(window,clear,1,0,"Clear");}
    choose_columns(gui, gui_cards_column_width);
    unsigned matches=0;
    bool searching=module_query[0]!=0;
    float speed = (float)((double)dt / divisor_0_05_in_gui_cards);
    for(unsigned category=0;category<5;++category) {
    if(!searching && category!=cat) continue;
    Reg2 *list=&mgr->cat[category];
    for (unsigned long long i = 0; i < list->n; i++) {
        ModC *module = (ModC *)list->list[i];
        if (tweaker_module_hidden(module)) continue;
        if(!module_search_contains(module->name,module_query) && !module_search_contains(module->desc,module_query)) continue;
        ++matches;
        AeroCardScope card_text(module->enabled!=0);
        R16f card = add_cell(gui, module->height);
        // the content height grows through the per-card end_layout_row finalizers alone, exactly like the
        // original: a card outside the viewport is only measured once it scrolls into view
        R16f view = make_rect(0.0f, gui->scroll, window->w, window->h);
        if (!rects_intersect(&view, &card)) continue;
        V4f cc;
        const GuiColor &ck = gui_palette()->card;   // Default: gui_card_background_grey_level
        cc.x = ck.r; cc.y = ck.g; cc.z = ck.b;
        cc.w = 1.0f;
        nvg_FillColor(nvg, &cc);
        bool aero_hover=mouse_over_rect_r(gui,&card);
        if(aero_enabled())aero_card_surface(nvg,module,card.x,card.y,card.w,card.h,module->enabled!=0,aero_hover,speed,gui->mouse_scene.x);
        else draw_rect_rounded(window, &card, row_height_20_in_gui_cards);
        R16f inner = card;
        begin_content(window, gui, &inner, content_padding_8_in_gui_cards, 12.0f);
        pop_layout_row(gui, 1);
        void *ig2 = window->ig;
        R16f hdr = add_cell(gui, row_height_20_in_gui_cards);
        float x;
        { AeroTitleScope title;
        if (gui->card_layout_mode == 1) {
            V4f c1 = pal4(gui_palette()->text), c2 = pal4(gui_palette()->text_bright);
            x = draw_module_header(gui, window, module, &hdr, 16.0f, &c1, &c2, module->name);
        } else {
            nvg_FontSize(ig2, font_size_16_in_gui_cards);
            V4f c = pal4(gui_palette()->text);
            nvg_FillColor(ig2, &c);
            x = draw_text(window, hdr, 0, 0, module->name);
        }
        }
        if (const char *alert = ss_proof_name_alert(module))
            x = draw_name_alert((NVGcontext *)ig2, alert, x + 6.0f, hdr.y + hdr.h * 0.5f, 12.0f);
        unsigned f = module->flags;
        if (!(f & 1)) {
            R16f kb = make_rect(x + rect_extent_5_in_gui_cards_a, hdr.y, hdr.w - x + hdr.x, hdr.h);
            draw_module_description(gui, window, mgr->set308, module, module->bind, (module->flags & 8) ? 0 : &module->hold, &kb);
            f = module->flags;
        }
        if (!(f & 2)) {
            R16f tg = make_rect(hdr.x + hdr.w + rect_extent_neg_40, hdr.y, rect_extent_40, hdr.h);
            unsigned char on = module->enabled;
            draw_animated_description(gui, window, &tg, module->anim, &on);
            if (on != module->enabled) queue_module_toggle(mgr, module, on);
        }
        if (gui->card_layout_mode == 0) {
            R16f d = add_cell(gui, row_height_20_in_gui_cards);
            V4f c1 = pal4(gui_palette()->muted), c2 = pal4(gui_palette()->muted_hover);
            draw_module_header(gui, window, module, &d, 14.0f, &c1, &c2, module->desc);
        }
        if (module->expanded == 1 && module->settings) module->settings(gui, window);
        float used = end_layout_row(window, gui);
        long long ia = (long long)used;
        long long ib = (long long)(used - offset_9_22337e18);   // float -> uint64 like the original (no constant pool)
        unsigned long long u = (unsigned long long)((ib & (ia >> 63)) | ia);
        float target = (float)u;
        if (module->height != 0.0f) target = lerp_clamped_float(module->height, target, speed);
        module->height = target;
    }
    }
    if(!matches) {
        choose_columns(gui,10000.0f);
        R16f empty=add_cell(gui,48.0f);
        draw_text(window,empty,1,0,"No modules found. Try a different name or clear the search.");
    }
}
extern "C" unsigned char is_unload_requested(GuiState *gui) { return (unsigned char)gui->unload_requested; }

// is rect r inside the scrolled viewport (0, scroll, width, height)?
extern "C" bool rect_in_viewport(GuiState *gui, WinA *w, const R16f *r) {
    R16f view = make_rect(0.0f, gui->scroll, w->w, w->h);
    R16f rr = *r;
    return rects_intersect(&view, &rr);
}

