// Screenshare Proof - keeps the client out of recordings and screenshares: the menu, HUD, notifications and every
// world visual (ESP, trajectories, nametags, Chams through walls, ...) are shown in a window over the game that
// Windows leaves out of captures. Port of Stitch's capture-safe overlay idea (fusion-plus).
// category: utility   implementation: src/engine/gui/ss_proof.cpp
#include "slinky/api.h"
#include "slinky/newmod.h"
#include "slinky/chat_prefix.h"

extern "C" void ss_proof_set(bool on);
extern "C" bool ss_proof_failed();
extern "C" void ss_proof_shutdown();
FN(void, queue_module_toggle, (void *module_manager, void *module, int enabled));
extern "C" ModDesc screenshare_proof_module;

struct SspToggle { char padding_00[8]; Ctx *ctx; void *desc; unsigned char on; };
static void ssp_on_toggle(void *event) {
    SspToggle *e = (SspToggle *)event;
    if (!e || e->desc != (void *)&screenshare_proof_module) return;
    ss_proof_set(e->on != 0);
}
static bool ssp_reported;
static void ssp_on_late_tick(void *event) {
    Ctx *ctx = event ? ((Hook *)event)->ctx : nullptr;
    if (!screenshare_proof_module.enabled || !ctx) return;
    if (!ss_proof_failed()) { ssp_reported = false; return; }
    if (ssp_reported) return;
    ssp_reported = true;
    if (ctx->jvm && ctx->player)
        slinky_chat_print((Jvm *)ctx->jvm, "\xc2\xa7" "cScreenshare Proof turned itself off: its window could not be shown (needs Windows 10 2004 or newer; details in .slinky\\screenshare_proof.txt). Recordings show the client again.");
    queue_module_toggle(ctx->module_manager, &screenshare_proof_module, 0);
}
static void ssp_on_shutdown(void *) { ss_proof_shutdown(); }

// The click GUI's red alert next to the module name: with Screenshare Proof on, Name Tags' own tags are hidden from
// recordings, and with its "Hide vanilla" on the recording shows no name tags at all (looks odd on a screenshare).
// Turning "Hide vanilla" off in Name Tags clears it.
extern "C" char name_tags_module_descriptor[];   // Name Tags descriptor (+0x14 enabled)
extern "C" BoolSetting name_tags_hide_vanilla;   // src/modules/visual/name_tags.cpp
extern "C" const char *ss_proof_name_alert(const void *module) {
    if (module != (const void *)&screenshare_proof_module || !screenshare_proof_module.enabled) return nullptr;
    if (!name_tags_module_descriptor[0x14] || !name_tags_hide_vanilla.value) return nullptr;
    return "*VANILLA NAMETAGS IS OFF*";
}

static void ssp_gui(void *, void *) {}
static void ssp_reg(void *) {}

extern "C" ModDesc screenshare_proof_module = {
    "Screenshare Proof",
    "Hides the menu, HUD and visuals from OBS, Discord and other recordings.",
    CAT_UTILITY,
    0,
    {},
    {
        {}, {}, {}, {}, {},                           // 0..4
        {ssp_on_toggle, 0},                           // 5  EV_TOGGLE: start / stop the protected window
        {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, // 6..17
        {ssp_on_late_tick, 0},                        // 18 EV_LATE_TICK: report a failed start, turn off
        {}, {}, {}, {}, {}, {}, {},                   // 19..25
        {ssp_on_shutdown, 0},                         // 26 EV_SHUTDOWN: close the window, free the GL objects
    },
    ssp_gui,
    ssp_reg,
    nullptr,
};
