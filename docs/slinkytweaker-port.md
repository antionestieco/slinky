# SlinkyTweaker feature port

Reference: https://github.com/Tewxx/SlinkyTweaker at `48222ff0870e6f68ab12d464553719099debc6f4`.
Implemented directly in OpenSlinky. The upstream runtime scanner/patcher and commercial-client downloader are not needed by this source build.

| Feature | Where to use it |
| --- | --- |
| Auto Ladder | Block > Auto Ladder. Minimum fall distance and Only while holding ladder. Needs ladders and a suitable full block in the hotbar. Predicts landing, uses an existing wall or builds support, places a ladder, restores the hotbar. Clutch Assist and Block In take precedence. |
| Bed Plates | Visual > Bed Plates. Bedwars only, Whitelist own bed, Defense layers, Scale, Blur background, Highlight bed. Scans loaded chunks incrementally within 100 blocks and displays actual block items and protection status. |
| Displace arrow | Combat > Knockback Displace > Render arrow. Held-target preview, quarter-second fades, hit nudge, no misleading random-direction preview. Existing Void-direction visuals remain separate. |
| HUD editor | Visual > HUD Editor > Edit HUD. Drag Mod Overlay and Notifications; Escape returns to the GUI. Normalized positions save with settings. Numeric position controls are available too. |
| Hide Modules | Visual > HUD Editor > Module visibility. Choose a category and check cards to hide. Hiding does not disable a module. GUI and HUD Editor remain accessible. |
| Mod Overlay styling | Visual > Mod Overlay. Gradient and gradient color, Blur, Bloom, Background opacity. Native GPU box-filter blur and soft glow; no CPU screenshot readback. |
| Custom Notification Name | Visual > Notifications > Notification name. Click the title field, type up to 20 ASCII characters, Enter to save. Empty stored names use SLINKY. The tag/box expands for longer names. |
| Timer reset on input | Utility > Timer > Reset on input. Resets speed on attack/use mouse input or a different hotbar slot's bound key, including rebound keys. |
| Slider limits | Type a number using the native numeric-edit gesture. Typed finite numbers may exceed the displayed range; pointer dragging stays bounded. Numeric values and ranges survive load/save/remember/restore. |
| Loader animations | Updated injector includes all 67 normal/error upstream JSON variants, with their frame rates, loop points, and custom bars. One normal/error variant is picked per run. `--no-anim` still works. |

## Native integration details

Auto Ladder uses independent placement state and OpenSlinky's existing JNI/rotation/slot transport. Bed Plates' ring traversal and material normalization come from Tweaker; rendering uses the native Minecraft item renderer. New gameplay modules target the existing Minecraft 1.8 world API (1.8.9); they do not enable unsupported 1.7 world/member lookups. Blur/bloom use OpenSlinky's renderer rather than adding the upstream secondary renderer.

The GUI has a separate optional **Theme > Frutiger Aero** choice, adapted from Fusion+ Stitch. See [frutiger-aero-theme.md](frutiger-aero-theme.md).

## Validation

- Combined client DLL and injector builds.
- `tests/run-tweaker-tests.ps1`: Bed Plates' bare/protected/exposed/gapped defenses, layer material order, metadata, four orientations, bounds; real GUI slider input including huge-number rejection, scale/step handling, typed versus drag behavior; real numeric visitors' persistence, finite fallback, reversed range normalization.
- Injector `--help` smoke check.
- Final package is extracted and executable/DLL hashes compared with build outputs.

In-game validation is still needed: JNI lookups on the user's launcher, shader/renderer compatibility, GUI interaction and visual appearance, Auto Ladder timing, and world/server changes. Successful compilation is not an in-game test.
