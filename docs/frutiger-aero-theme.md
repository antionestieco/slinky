# Frutiger Aero GUI option

The GUI module now has a **Theme** selector with **Default** and **Frutiger Aero**. The profile key is `GUI.theme`; Default remains index 0. This changes the click GUI, including module cards, the dock, switches, key-bind buttons, profiles, and modal surfaces. HUD and notification styling stays separate.

The palette/material base is Fusion+ Stitch's `stitch/src/base/menu/themeTokens.h`, `menuTheme.h`, and `menuGlass.h`. It uses the ice/sky colours and navy `#173D50` ink, adapted to OpenSlinky's existing NanoVG renderer. The selected-card and hover treatment follow the Windows 7 aqua selection style.

The panel and cards use true alpha compositing over the live game. They do not draw an opaque ice-blue background or substitute a static screenshot. The panel has a bright inner rim, restrained light rays, a faint aqua-green bounce, and three soft corner bubbles. Cards have a weak, smoothly fading sheen; the dock, switches, and buttons have stronger gloss. Enabled modules receive an aqua gradient and blue edge independently of their switch. Module titles and dock labels have a soft white glow beneath navy text.

The GUI accent is temporarily aqua during a themed draw and restored afterward. The user's saved accent setting is preserved. All theme drawing is scoped to the click GUI; the default paths remain in place.

## Interface polish review

Mode: full. Scope: native NanoVG click GUI implementation. Styling convention: existing widgets/layout/animation timing, no new UI framework. Boundary: source review and compile checks; no Minecraft visual or interaction validation was performed.

| Category | Evidence inspected | Result |
| --- | --- | --- |
| Typography | Scoped text helpers, module-title and dock-title paths | Navy body ink; white title glow; original font and metrics retained |
| Surfaces | Cards, main panel, dock, toggles, bind buttons, profiles and popups | Alpha glass, nested rims, enabled/hover cues, restrained card sheen |
| Animations | Existing opening, tab sliding, switch animation paths | Original timing retained; no added repeating decorative motion |
| Icons | Existing expander marks and profile controls | Existing assets retained; expander line darkened for contrast |
| Performance | Theme helper draw calls and scope guards | Bounded static geometry, one extra blurred text pass only for titles; default path guarded |

| Severity | Location | Before | After | Why |
| --- | --- | --- | --- | --- |
| Medium | `src/engine/gui/gui_cards.cpp`, `aero_theme.cpp` | Cards distinguished enabled modules primarily by switch | Enabled and hovered card gradients with blue structural edges | Scannable static state cues |
| Medium | `src/engine/gui/gui_cards.cpp`, `gui_state.cpp`, `aero_theme.cpp` | Opaque gray surfaces | Live translucent sky/aqua panel and cards | Actual glass material and game visibility |
| Medium | `src/engine/gui/gui_layout.cpp`, `gui_text.cpp` | Light gray text unsuitable for a pale glass option | Scoped navy ink and white glow on titles, navy expander strokes | Legibility and optical weight |
| Low | `src/engine/gui/aero_theme.cpp` | No themed hierarchy in material | Subtle card sheen, stronger dock/control gloss | Prevents repeated hard shine lines across a board |
| Low | `src/engine/gui/gui_text.cpp`, `gui_popups.cpp`, `gui_state.cpp` | Dark utility surfaces alongside glass cards | Matching switches, bind buttons, profile cards, profile creation, toast and modal surfaces | Consistent surface system |
| Low | `src/modules/visual/gui.cpp`, `aero_theme.cpp` | No theme selector | Saved Default/Frutiger Aero enum with scoped palette | Reversible appearance choice |

Considered but rejected: replacing the icon system (the user requested no new icons); constantly animated bubbles/rays (repeated attention and rendering cost); imposing the theme on the HUD (the requested option is for the GUI).

Verification: compiled `aero_theme.cpp`, `gui_cards.cpp`, `gui_text.cpp`, `gui_state.cpp`, `gui_popups.cpp`, `gui_layout.cpp`, and `src/modules/visual/gui.cpp` with the project's clang-cl, `/O2 /GS- /Gy-` and project include paths. All compile checks passed. Preserved `tweaker_module_hidden` and `tweaker_overlay_capture` integrations.

Verdict: source review complete; **not visually verified** in Minecraft. Required runtime checks: theme switching, save/reload, compact/full layouts, expanded modules, hover/selected contrast over bright and dark game scenes, GUI scales, modals, profile controls, and motion at slow speed. This is alpha-composited game glass rather than the Windows desktop compositor; no Windows DWM dependency is added.

Edited-file backups and compile-check objects are in `docs/aero-theme-backups/`.
