"""Generate Slinky's gui_palette.cpp table from Stitch's ThemeTokens::Presets (read-only copies)."""
import re, sys, math

ORIGIN = sys.argv[1]   # origin/main themeTokens.h copy
LOCAL = sys.argv[2]    # the checked-out themeTokens.h (for Slate / Carbon, removed upstream)
OUT = sys.argv[3]
NAMES_OUT = sys.argv[4]

def parse(path):
    src = open(path, encoding='utf-8').read()
    body = src[src.index('kPresets[] = {'):]
    body = body[:body.index('count = static_cast<int>')]
    body = re.sub(r'//[^\n]*', '', body)
    col = r'(Rgb255\(\s*0x[0-9A-Fa-f]+\s*,\s*0x[0-9A-Fa-f]+\s*,\s*0x[0-9A-Fa-f]+\s*\)|\{[^{}]*\})'
    pat = re.compile(r'\{\s*"((?:[^"\\]|\\.)*)"\s*,\s*"((?:[^"\\]|\\.)*)"\s*,\s*' + r'\s*,\s*'.join([col] * 5)
                     + r'\s*,\s*(true|false)\s*,\s*(true|false)\s*,\s*' + col, re.S)
    out = []
    for m in pat.finditer(body):
        def c(s):
            s = s.strip()
            if s.startswith('Rgb255'):
                v = [int(x, 16) for x in re.findall(r'0x([0-9A-Fa-f]+)', s)]
                return [x / 255.0 for x in v]
            v = [float(x.rstrip('f')) for x in re.findall(r'[-0-9.]+f?', s)]
            return v[:3] if v else None
        g = m.groups()
        out.append(dict(name=g[0], bg=c(g[2]), surf=c(g[3]), text=c(g[4]), muted=c(g[5]), border=c(g[6]),
                        light=g[7] == 'true', owns=g[8] == 'true', accent=c(g[9])))
    return out

def clamp(v): return min(1.0, max(0.0, v))
def shift(c, d): return [clamp(x + d) for x in c]
def mix(a, b, t): return [clamp(x + (y - x) * t) for x, y in zip(a, b)]
def lin(ch):
    ch = clamp(ch)
    return ch / 12.92 if ch <= 0.04045 else ((ch + 0.055) / 1.055) ** 2.4
def lum(c): return 0.2126 * lin(c[0]) + 0.7152 * lin(c[1]) + 0.0722 * lin(c[2])
def contrast(a, b):
    la, lb = lum(a), lum(b)
    return (max(la, lb) + 0.05) / (min(la, lb) + 0.05)
def ensure(fg, bg, ratio):
    if contrast(fg, bg) >= ratio: return fg
    tgt = [1, 1, 1] if lum(bg) < 0.18 else [0, 0, 0]
    for s in range(1, 51):
        cand = mix(fg, tgt, s / 50)
        if contrast(cand, bg) >= ratio: return cand
    return tgt
def hexc(h): return [int(h[i:i + 2], 16) / 255.0 for i in (0, 2, 4)]

ON_DARK, ON_LIGHT = hexc('1A120B'), hexc('FFF8F0')
DANGER = {False: hexc('E3806E'), True: hexc('B0452F')}

# Oxblood's pinned reference colours (Stitch kOxbloodPins): shell, cards, selected row, hairline, muted, ink.
OXBLOOD = dict(bg=hexc('1F2022'), card=hexc('282828'), chip=hexc('353535'), line=hexc('3A3937'), muted=hexc('CAC5B6'), text=hexc('F2EFDD'))

def derive(p):
    light = p['light']
    d = -1.0 if light else 1.0
    bg, surf, text, muted, border = p['bg'], p['surf'], p['text'], p['muted'], p['border']
    card = surf if light else shift(surf, 0.020)
    chip = shift(card, 0.057 * d)
    line2 = mix(border, muted, 0.15)
    if p['name'] == 'Oxblood':
        bg, card, chip, line2, muted, text = OXBLOOD['bg'], OXBLOOD['card'], OXBLOOD['chip'], OXBLOOD['line'], OXBLOOD['muted'], OXBLOOD['text']
    popup = shift(card, 0.030 * d)
    chip_hover = shift(chip, 0.030 * d)
    control = mix(line2, muted, 0.20) if light else shift(line2, 0.008)
    # an off switch / empty slider track must stay visible on the card (Default: 64 on 20, about 1.6:1)
    if contrast(control, card) < 1.45:
        control = mix(control, text, 0.12)
    control_hover = shift(control, 0.030 * d)
    text = ensure(text, card, 4.5)
    text = ensure(text, chip, 4.5)
    text_bright = [0, 0, 0] if light else [1, 1, 1]
    muted_hover = ensure(muted, card, 4.5)
    muted_c = ensure(mix(muted, bg, 0.175 if light else 0.13), card, 4.5)
    danger = ensure(DANGER[light], card, 4.5)
    danger_hover = shift(danger, 0.06 * d)
    on_danger = ON_DARK if contrast(ON_DARK, danger) >= contrast(ON_LIGHT, danger) else ON_LIGHT
    accent = p['accent'] if p['owns'] else None
    # backdrop: every theme keeps the Default look's dark dim (GUI_DEFAULT_BACKDROP in gui_palette.cpp); a light theme's bg
    # as the dim flashed a white screen when the GUI opened.
    return dict(backdrop=None, panel=card, card=card, popup=popup, control=control, control_hover=control_hover,
                chip=chip, chip_hover=chip_hover, border=line2, knob=card, text=text, text_bright=text_bright,
                muted=muted_c, muted_hover=muted_hover, danger=danger, danger_hover=danger_hover, on_danger=on_danger,
                search_bg=card + [245 / 255.0], search_ink=text, search_focus=text + [95 / 255.0], selection=text + [65 / 255.0],
                clear_ink=muted_hover, field_bg=chip, field_text=text, text_field_bg=chip, text_field_text=text, icon=text,
                accent=accent)

FIELDS = ['backdrop', 'panel', 'card', 'popup', 'control', 'control_hover', 'chip', 'chip_hover', 'border', 'knob',
          'text', 'text_bright', 'muted', 'muted_hover', 'danger', 'danger_hover', 'on_danger',
          'search_bg', 'search_ink', 'search_focus', 'selection', 'clear_ink',
          'field_bg', 'field_text', 'text_field_bg', 'text_field_text', 'icon']

def fmt(c):
    if c is None: return 'GUI_DEFAULT_BACKDROP'
    a = c[3] if len(c) > 3 else 1.0
    return '{%s}' % ','.join('%.6ff' % v for v in (c[0], c[1], c[2], a))

origin = parse(ORIGIN)
local = parse(LOCAL)
assert len(origin) == 56, len(origin)
names = [p['name'] for p in origin]
presets = [p for p in origin if p['name'] != 'Frutiger Aero']   # Slinky already has the full Frutiger Aero look
for p in local:   # themes the checked-out Stitch still has but origin/main dropped
    if p['name'] not in names:
        presets.append(p)
assert len(presets) == 57, [p['name'] for p in presets]

lines = []
lines.append('// GENERATED from Stitch ThemeTokens::Presets (stitch/src/base/menu/themeTokens.h, origin/main 2026-11-25, plus Slate and')
lines.append('// Carbon from the older table) by gen_palettes.py. Field order: GuiPalette in include/slinky/gui_palette.h.')
lines.append('// The palettes recolour the Default look only; "Frutiger Aero" is Slinky\'s own look and is not repeated here.')
lines.append("// backdrop is GUI_DEFAULT_BACKDROP (gui_palette.cpp) in every theme: the Default look's dark dim, never the theme's bg.")
report = []
for p in presets:
    v = derive(p)
    row = ','.join(fmt(v[f]) for f in FIELDS)
    acc = v['accent']
    lines.append('    // %s%s' % (p['name'], ' (light)' if p['light'] else ''))
    lines.append('    {%s,%s,%s},' % (row, 'true' if acc else 'false', fmt(acc) if acc else '{0,0,0,0}'))
    report.append((p['name'], p['light'], contrast(v['text'], v['card']), contrast(v['muted'], v['card']), contrast(v['control'], v['card']),
                   contrast(v['text'], v['chip'])))
open(OUT, 'w', encoding='utf-8', newline='\n').write('\n'.join(lines) + '\n')
esc = lambda s: s.replace('\\', '\\\\').replace('"', '\\"')
open(NAMES_OUT, 'w', encoding='utf-8', newline='\n').write(
    '// GENERATED by gen_palettes.py: the Theme dropdown names of the Stitch palettes, in GuiPalette table order.\n'
    '#define GUI_PALETTE_COUNT %d\n#define GUI_PALETTE_NAMES %s\n' % (len(presets), ','.join('"%s"' % esc(p['name']) for p in presets)))
for r in report:
    print('%-22s %-5s text %.1f muted %.1f track %.2f chip-text %.1f' % (r[0], 'L' if r[1] else 'D', r[2], r[3], r[4], r[5]))
print(len(presets))
