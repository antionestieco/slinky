# HUD animation and menu-visibility fixes

Source changes are complete and all five affected translation units compile. These changes have not been injected or visually verified in Minecraft.

## Root causes and fixes

- **Exposed-bed / air-block outline:** `block_esp_on_tick` cleared its extra box cache when `ctx->in_game != 1`. This field is Minecraft's `inGameHasFocus`; inventory and pause menus remove focus while the world and normal Block ESP mesh continue rendering. The added geometry now follows world/player availability, with the existing clear paths for leaving the world, disabling the option/module, and shutdown retained.
- **Alert dog:** `collect_slots` explicitly exited for every `currentScreen` except GuiChat. Vanilla HUD chat remains drawn behind inventory and pause menus. The extra screen rejection is removed; the overlay still respects hidden chat, fade, scroll, GUI scale, F1 behavior, and the detailed >=2x sprite. A world/player guard now prevents stale chat logos on disconnected menus.
- **Lag Detected:** the original toast's -100-unit horizontal slide was inappropriate for a centered anchor. The pill now preserves its horizontal center throughout a restrained 2% scale reveal and six-unit vertical settle, with the existing 0.2-second opacity easing. Fixed digit cells, reserved width, placement settings and connection checks are unchanged.
- **Stasis:** the red raw-GL rectangles were an independent visual style. Progress now draws in the native HUD NanoVG pass: Slinky's notification typeface, rounded dark neutral pill, translucent accent tag, neutral counter and accent progress track. Forward tick changes are eased; a new hold resets promptly. The timer value stays stable during the exit fade. Visual-only listener lingering lets disable fade and clear without changing packet or input-lock logic.

## Verification

`python tests/hud_behavior_test.py` extracts the actual affected production function bodies into focused native harnesses, with JNI, GL and manager boundaries stubbed. It proves the old outline, chat and lag code fails the corresponding checks, and the updated code passes:

- world-overlay cache survives focus loss; missing player, disconnect and disabling still clear it;
- normal HUD, inventory/pause, GuiChat and F1 chat visibility;
- horizontal center invariant at 15 animation/scale combinations;
- Stasis fraction, counter retention, disable fade, one-time clear/relist, existing input-lock lingering and immediate disconnect clearing.

Object-only Ninja compile passed for `lag_detected.cpp`, `stasis.cpp`, its module descriptor, `block_esp.cpp`, and `chat_prefix.cpp`. The root agent owns the full combined link/package.

## Interface polish review

Mode: full; scope: the two native HUD indicators. Existing NanoVG/font/palette helpers are retained. Source and deterministic state/geometry checks only; no visual claims about Minecraft, Badlion chat restyling, or alternative GUI scales.

| Category | Evidence inspected | Result |
| --- | --- | --- |
| Typography | Notification font size and text helpers; Stasis fixed card/counter region | Native font, neutral text, stable card width |
| Surfaces | Notification pill/tag and Stasis pill/track | Existing dark neutral and accent treatment |
| Animations | Lag anchor transform; Stasis HUD state | Center-preserving reveal; restrained 0.2s fades; forward progress smoothing |
| Icons | Existing Lag ! badge and dog texture path | Existing assets preserved |
| Performance | HUD redraw flags and geometry | Bounded NanoVG drawing, no repeating decoration; clean callback removal after fade |

| Severity | Location | Before | After | Why |
| --- | --- | --- | --- | --- |
| Medium | `src/logic/visual/lag_detected.cpp` | Centered pill entered sideways | Centered reveal/fade with small vertical settle | Anchor and motion now agree |
| Medium | `src/logic/move/stasis.cpp`, `src/modules/move/stasis.cpp` | Raw red GL bar | Native Slinky progress pill, accent track and counter | Consistent typography, surface and motion |

Runtime follow-up: open inventory and Escape in front of defended beds; check the alert prefix alongside actual visible chat; trigger lag/recovery at GUI scales; start/end Stasis holds and disable mid-hold. Inventory and pause screenshots supplied by the user support the reported contrast between the regular ESP mesh and the cleared added geometry; no live reproduction was performed here.
