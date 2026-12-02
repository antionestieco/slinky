# Stitch-matched Aero

Reference: Fusion+ Stitch menu/themeTokens.h and menuTheme.h (AeroSky, AeroCard, AeroGloss), plus the supplied mockup. Native NanoVG implementation uses Stitch C5E5F0 shell, E0F2F9 surfaces, 173D50 title ink, 0099C5 accent and 83ACBF borders. Muted ink starts from Stitch 45677B and is darkened slightly to 3D5E72 for contrast on selected cards. Selected tints are composited over the resting card as in Stitch. Sky uses E2F7FF to 34A4E0. Cards have quiet sheen; controls and dock retain gel gloss.

A shared GPU capture is low-pass filtered inside the shell, beneath a stable readable tint. Existing bold font is used for titles; descriptions are smaller with overflow ellipsis and preserved click-to-expand. Default paths remain. No new icons/framework.

Full source polish scope: typography, surfaces, existing motion, existing expansion/bind affordances, capture cost. Calculated title/description contrast passes 4.5:1 on rest, selected and hovered card bottoms. Build passed. Not verified: live Minecraft appearance, launcher/shader compatibility, all scales, transitions, scrolling, and GPU performance. Stitch refraction shader and ImGui layout are adapted rather than copied wholesale.

Rejected raw translucent cards, oversized glow, animated decoration, unrelated icon/search additions.
