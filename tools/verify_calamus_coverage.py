"""Calamus coverage of slinky.dll's own Java lookups (OneClient 1.8.9).

On a Calamus game (calamus_active()) every lookup goes out with its Notch name and is renamed by src/engine/jni/calamus.cpp
from the tables in src/engine/jni/calamus/*.inc. This lists every ext_class / ext_method / ext_field triple slinky.dll's
sources use (after the C preprocessor, so the modules' wrapper macros are expanded) plus the 1.8.9 Notch hook table
(hook_tables.inc v1_0) and the slinky.dll-only hook sites (hook_installer.cpp), and checks each one against the tables the
way calamus_member() resolves it (owner, its parents, inherited overrides, SRG/MCP aliases).

  python tools/verify_calamus_coverage.py [-v]

Exit code 1 when a lookup of a Minecraft class or member has no Calamus mapping.
Not covered here: the core JIds table (jni_ids.cpp, names in src/data/rdata.s); the live Calamus smoke test exercises it.
"""
from pathlib import Path
import json
import os
import re
import subprocess
import sys

root = Path(__file__).resolve().parents[1]
tables = root / 'src/engine/jni/calamus'
verbose = '-v' in sys.argv


def rows(name):
    out = []
    for line in (tables / name).read_text(encoding='utf-8').splitlines():
        line = line.strip()
        if line.startswith('{'):
            out.append(json.loads('[' + line.rstrip(',')[1:-1] + ']'))
    return out


classes = {r[0]: (r[1], r[2]) for r in rows('classes.inc')}             # notch -> (live, parent notch)
class_aliases = {r[0]: r[1] for r in rows('class_aliases.inc')}         # source (MCP) name -> notch
member_tables = [{(r[0], r[1], r[2], r[4]): r[3] for r in rows(f)} for f in ('members.inc', 'inherited.inc', 'aliases.inc')]
srg_owner = {}                                                            # SRG name -> [(owner, notch desc, live, field)]
for (owner, name, desc, field), live in member_tables[2].items():
    if name.startswith(('func_', 'field_')):
        srg_owner.setdefault(name, []).append((owner, desc, live, field))
simple_names = {}
for source, notch in class_aliases.items():
    simple_names.setdefault(source.rsplit('/', 1)[-1], set()).add(notch)


def notch_source(name):
    return class_aliases.get(name, name)


def source_desc(desc):
    return re.sub(r'L([^;]+);', lambda m: 'L' + notch_source(m.group(1)) + ';', desc)


def calamus_member(owner, name, desc, field):
    """calamus.cpp calamus_member: (live name, found)"""
    owner, desc = notch_source(owner), source_desc(desc)
    for _ in range(64):
        if not owner:
            break
        for table in member_tables:
            live = table.get((owner, name, desc, 1 if field else 0))
            if live is not None:
                return live, True
        owner = classes.get(owner, (None, None))[1]
    return name, False


def is_minecraft_class(name):
    name = notch_source(name)
    return name in classes or name.startswith('net/minecraft/')


def strings(text):
    return re.findall(r'"((?:[^"\\]|\\.)*)"', text)


def split_args(text):
    args, depth, cur, quote = [], 0, '', False
    i = 0
    while i < len(text):
        c = text[i]
        if quote:
            cur += c
            if c == '\\':
                cur += text[i + 1]
                i += 1
            elif c == '"':
                quote = False
        elif c == '"':
            quote = True
            cur += c
        elif c in '({[':
            depth += 1
            cur += c
        elif c in ')}]':
            depth -= 1
            cur += c
        elif c == ',' and depth == 0:
            args.append(cur.strip())
            cur = ''
        else:
            cur += c
        i += 1
    if cur.strip():
        args.append(cur.strip())
    return args


def calls(text, fn):
    for m in re.finditer(r'\b' + fn + r'\s*\(', text):
        depth, j, quote = 1, m.end(), False
        while j < len(text) and depth:
            c = text[j]
            if quote:
                if c == '\\':
                    j += 1
                elif c == '"':
                    quote = False
            elif c == '"':
                quote = True
            elif c == '(':
                depth += 1
            elif c == ')':
                depth -= 1
            j += 1
        yield m.start(), split_args(text[m.end():j - 1])


def triple(arg):
    """{"a", "b" "c", "d"} -> ['a', 'bc', 'd'] (adjacent literals concatenated, as the compiler does)"""
    if not (arg.startswith('{') and arg.endswith('}')):
        return None
    parts = split_args(arg[1:-1])
    values = [''.join(strings(part)) for part in parts]
    return values if len(values) == 3 and all(re.fullmatch(r'(\s*"(?:[^"\\]|\\.)*"\s*)+', part) for part in parts) else None


def named_triples(text, expression):
    """ExtName constants and arrays the call passes by name: NAME, NAMES[i], table[i].name"""
    m = re.match(r'([A-Za-z_]\w*)', expression)
    if not m:
        return []
    found = re.search(r'\b' + m.group(1) + r'\s*(\[[^\]]*\])?\s*=\s*\{', text)
    if not found:
        return []
    depth, j = 1, found.end()
    while j < len(text) and depth:
        depth += {'{': 1, '}': -1}.get(text[j], 0)
        j += 1
    body = '{' + text[found.end():j]
    return [t for t in (triple(g) for g in re.findall(r'\{\s*"[^{}]*\}', body)) if t]


# ---- the sources slinky.dll is built from (CMakeLists.txt SLINKY_SRC), preprocessed ----
sources = [p for d in ('engine', 'logic', 'modules') for p in (root / 'src' / d).rglob('*.cpp')]
sources += list((root / 'src/platform').glob('*.cpp')) + list((root / 'src/platform/win').glob('*.cpp'))
clang = Path(os.environ.get('USERPROFILE', '')) / 'slinky_build_tools/bin/clang-cl.exe'
lookups, unparsed = [], []
for path in sorted(set(sources)):
    raw = path.read_text(encoding='utf-8', errors='replace')
    if not re.search(r'\bext_(class|method|field)\b', raw):
        continue
    result = subprocess.run([str(clang), '/nologo', '/E', '/std:c++17', '/Iinclude', '/Ithird_party/nanovg/src', '/Ithird_party/gl',
                             '/DAPIENTRY=', '-Wno-everything', str(path)],
                            cwd=root, capture_output=True, text=True, encoding='utf-8', errors='replace')
    if result.returncode:
        sys.exit(f'preprocessing {path} failed:\n{result.stderr[:2000]}')
    text = result.stdout
    rel = path.relative_to(root).as_posix()
    known = {}   # jclass variable / cache -> notch class, from ext_class(jvm, &cache, {...}) and X = ext_class(...)
    for at, args in calls(text, 'ext_class'):
        t = triple(args[2]) if len(args) == 3 else None
        if not t:
            if len(args) == 3 and args[2] != 'ExtName name':
                named = named_triples(text, args[2])
                for n in named:
                    lookups.append((rel, 'class', None, n, None))
                if not named:
                    unparsed.append((rel, 'ext_class', args[2]))
            continue
        lookups.append((rel, 'class', None, t, None))
        cache = args[1].lstrip('&').strip()
        known[cache] = t[0]
        before = text[max(0, at - 120):at]
        m = re.search(r'([A-Za-z_][\w.>-]*)\s*=\s*(\([^()]*\)\s*)?$', before)
        if m:
            known[m.group(1)] = t[0]
    for fn in ('ext_method', 'ext_field'):
        for at, args in calls(text, fn):
            if len(args) != 6:
                continue
            name, sig = triple(args[3]), triple(args[4])
            if not name or not sig:
                if 'ExtName' not in args[3]:
                    unparsed.append((rel, fn, args[3] + ' ' + args[4]))
                continue
            owner = None
            cls = args[2]
            m = re.search(r'ids->(\w+)$', cls)
            if m and len(simple_names.get(m.group(1), ())) == 1:
                owner = next(iter(simple_names[m.group(1)]))
            elif cls in known:
                owner = known[cls]
            lookups.append((rel, 'field' if fn == 'ext_field' else 'method', owner, name, sig[0]))

# ---- hook sites: hook_tables.inc v1_0 (1.8.9 Notch, the table a Calamus game uses) + slinky.dll-only sites ----
kinds = {'INVOKE_VIRTUAL': 'method', 'INVOKE_STATIC': 'method', 7: 'method', 'GETFIELD': 'field', 'GETSTATIC': 'field',
         'PUTFIELD': 'field', 'PUTSTATIC': 'field'}
hooks = (root / 'src/engine/jni/hook_tables.inc').read_text(encoding='utf-8')
section = hooks[hooks.index('// ---- Minecraft 1.8.9, obfuscated names ----'):hooks.index('// ---- Minecraft 1.8.9, MCP names ----')]
hooked = {}
for m in re.finditer(r'\{&JIds::(\w+), \w+, \w+, (v1_0_\w+), \w+\}', section):
    hooked[m.group(2)] = next(iter(simple_names[m.group(1)]))
for m in re.finditer(r'static const Method (v1_0_\w+)\[\] = \{(.*?)\n\};', section, re.S):
    owner = hooked.get(m.group(1))
    for row in re.finditer(r'\{"([^"]+)", "([^"]+)", v1_0_', m.group(2)):
        if not row.group(1).startswith('BAD@') and row.group(1) != 'runInputTick':   # runInputTick: not a vanilla method
            lookups.append(('hook_tables.inc', 'method', owner, [row.group(1)] * 3, row.group(2)))
for m in re.finditer(r'\{"([^"]+)", ?"([^"]+)", ?"([^"]+)", ?(\w+), ?\d+\}', section):
    if not m.group(2).startswith('BAD@'):
        lookups.append(('hook_tables.inc', kinds[m.group(4)], notch_source(m.group(1)), [m.group(2)] * 3, m.group(3)))
lookups.append(('hook_installer.cpp', 'method', 'avn', ['b', 'renderUnicodeChar', 'func_78277_a'], '(CZ)F'))           # inline chat
lookups.append(('hook_installer.cpp', 'method', 'awh', ['a', 'renderPlayerlist', 'func_175249_a'], '(ILauo;Lauk;)V'))  # Tab Stats

# ---- check ----
OPTIONAL = {('bet', 'locationOfCape'): 'OptiFine field, looked up only when present'}
gaps, identity, interface, seen = [], [], [], {}
for where, kind, owner, names, desc in lookups:
    key = (kind, owner, tuple(names), desc)
    seen.setdefault(key, []).append(where)
for (kind, owner, names, desc), wheres in seen.items():
    where = ', '.join(sorted(set(wheres)))
    notch = names[0]
    if notch in ('<init>', '<clinit>'):   # constructors keep their names
        continue
    if kind == 'class':
        name = notch_source(notch)
        if name in classes:
            if verbose:
                print(f'ok    class {notch} -> {classes[name][0]}  ({where})')
        elif is_minecraft_class(notch):
            gaps.append(f'class {notch}  ({where})')
        else:
            identity.append(f'class {notch}  ({where})')
        continue
    field = kind == 'field'
    if owner is None and names[2] in srg_owner:   # the SRG name gives the declaring class
        candidates = [c for c in srg_owner[names[2]] if c[3] == (1 if field else 0)]
        if candidates:
            owner = candidates[0][0]
    if owner is None:   # owner unknown: any class with this Notch name and descriptor
        hits = {table[k] for table in member_tables for k in table if k[1] == notch and k[2] == source_desc(desc) and k[3] == (1 if field else 0)}
        if hits:
            if verbose:
                print(f'ok    {kind} ?.{notch}{desc} -> {"/".join(sorted(hits))}  ({where})')
        elif names[0] == names[1] == names[2]:
            identity.append(f'{kind} ?.{notch}{desc}  ({where})')
        else:
            gaps.append(f'{kind} ?.{notch} {desc} {names}  ({where})')
        continue
    if (owner, notch) in OPTIONAL:
        identity.append(f'{kind} {owner}.{notch}{desc}: {OPTIONAL[(owner, notch)]}  ({where})')
        continue
    live, found = calamus_member(owner, notch, desc, field)
    if found:
        if verbose:
            print(f'ok    {kind} {owner}.{notch}{desc} -> {live}  ({where})')
    elif not is_minecraft_class(owner):
        identity.append(f'{kind} {owner}.{notch}{desc}  ({where})')
    else:
        # declared in an interface of owner (the tables follow superclasses only): calamus_jni_member's interface walk
        declared = [c for c in srg_owner.get(names[2], []) if c[3] == (1 if field else 0) and c[0] != owner]
        if declared and all(calamus_member(c[0], notch, desc, field)[0] == declared[0][2] for c in declared):
            owners = sorted({c[0] for c in declared}, key=len)[:3]
            interface.append(f'{kind} {owner}.{notch}{desc} -> {declared[0][2]} (also in {", ".join(owners)})  ({where})')
        else:
            gaps.append(f'{kind} {owner}.{notch} {desc} {list(names)}  ({where})')

print(f'{len(seen)} distinct lookups checked ({len(lookups)} call sites), {len(identity)} non-Minecraft (names kept), '
      f'{len(interface)} through an interface, {len(gaps)} without a Calamus mapping')
for i in interface:
    print('IFACE', i)
for u in unparsed:
    print('NOTE  not checked (not a literal triple):', *u)
if verbose:
    for i in identity:
        print('kept ', i)
for g in gaps:
    print('GAP  ', g)
sys.exit(1 if gaps else 0)
