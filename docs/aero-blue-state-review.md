# Frutiger Aero: blue enabled-state revision

Studied CARI https://cari.institute/aesthetics/frutiger-aero and University of Waterloo https://uwaterloo.ca/computer-museum/exhibits/frutiger-aero-future-2000s for glass, gloss, humanist typography, blue/green nature motifs. Compared actual Fusion+ Stitch menuTheme.h AeroCard/AeroGloss/AeroSky code.

The prior nearly-white selected fill lost the strong blue state the owner wanted. Enabled module cards now use C2EAFC -> 72BCE6, a saturated sky-blue gradient, blue structural rim, white inner edge and subtle aqua lower reflection. Inactive cards stay pale. Enabled descriptions use navy instead of muted ink, scoped to each card. On switches get matching blue gel while text-bearing active controls remain light enough for readable labels. Frosted panel and restrained green corner light remain.

Full native NanoVG review: typography (scoped navy), surfaces (clear off/hover/on distinction), motion (existing timing retained), icons (unchanged), performance (no additional captures or animation). Build passed. Worst-case black-world alpha-composited contrast checks exceed 4.5:1 for inactive, enabled, hover and active text controls. Enabled/off saturation separation exceeds 0.35. No in-game visual verification performed; actual shader rendering, scales and hover/capture/scroll still need checking.

Rejected: whitening enabled cards to preserve old muted text (weakens state), white text on medium blue (weaker small-text contrast), extra animated flares (distraction).
