# Aero readability revision

Full source review of native NanoVG theme against the supplied Stitch mockup and in-game screenshot. The existing font, layout, input handling, and Default theme remain.

| Category | Evidence | Result |
| --- | --- | --- |
| Typography | aero_prepare_text, module description rows | Navy titles, quieter slate descriptions at 13px, reduced glow; calculated contrast exceeds 4.5:1 across black/white game extremes for normal card bottoms |
| Surfaces | aero_surface, aero_panel | 8px card corners, 14px panel corners, pale near-opaque readable cards, muted blue panel, fine state borders |
| Animations | Existing GUI animation paths | No new motion; panel height follows measured content. In-game switching/scroll not verified |
| Icons | Description expand and binding controls | Removed repeated glossy plus tiles from Aero description rows; full row still expands. Unbound badges appear on hover; existing key capture remains |
| Performance | Surface decoration | Large diagonal rays removed; subtle corner decoration retained; no new renderer or shader |

| Severity | Location | Before | After | Why |
| --- | --- | --- | --- | --- |
| High | aero_theme.cpp | World geometry strongly visible under text | Stabilized pale card/panel compositing | Consistent contrast |
| Medium | aero_theme.cpp | Large round cards, multiple shines/rays and broad text glow | Small corners, faint sheen, no text-crossing rays, restrained glow | Reduces visual competition |
| Medium | gui_text.cpp | Repeated NONE badges and glossy plus tiles | Hover-only unbound binding affordance and clickable plain description | Cleaner scanning |
| Low | gui_state.cpp | Full-height empty glass below short content | Panel fits measured content when shorter than viewport | Reduces empty visual mass |

Rejected: adding icons/search (outside this readability fix), completely opaque flat panels (retained slight depth), extra animated decoration (would compete with text).

Verification: client CMake build passed; calculated source-token contrast passed. Not verified: actual Minecraft appearance over bright/dark scenes, scrolling, expanded modules, hover/capture at all scales, and theme switching. Verdict: source fixes complete; runtime visual validation outstanding.
