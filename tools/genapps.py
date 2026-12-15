#!/usr/bin/env python3
"""genapps.py - range les paquets des applications intégrées dans le module (mod_apps_data.c).
genapps.py [--icone-lua icone.png] [--exemples-lua dossier] paquet.fapp...
(l'icône sert aux programmes Lua qui n'en ont pas ; les exemples vont dans le menu Exemples de l'Atelier Lua)"""
import os, re, sys
out = ['/* mod_apps_data.c - produit par tools/genapps.py (build.sh) : ne pas modifier */', '#include "ui.h"']
names = []
args = sys.argv[1:]
if args[:1] == ['--icone-lua']:
    ic = open(args[1], 'rb').read()
    args = args[2:]
    out.append(f'const u8 lua_icon_png[{len(ic)}] = {{')
    for i in range(0, len(ic), 24):
        out.append('  ' + ','.join(str(b) for b in ic[i:i + 24]) + ',')
    out.append('};')
    out.append(f'const u32 lua_icon_png_len = {len(ic)};')
def c_string(b):
    out, line = [], ''
    for c in b:
        if c == 10:
            line += '\\n'; out.append('"' + line + '"'); line = ''
        elif c in (34, 92):
            line += '\\' + chr(c)
        elif 32 <= c < 127 and not (c == 63 and line.endswith('?')):
            line += chr(c)
        else:
            line += '\\%03o' % c
    if line:
        out.append('"' + line + '"')
    return '\n  '.join(out) or '""'
if args[:1] == ['--exemples-lua']:
    d = args[1]
    args = args[2:]
    files = sorted(f for f in os.listdir(d) if f.endswith('.lua'))
    noms, textes = [], []
    for f in files:
        b = open(os.path.join(d, f), 'rb').read()
        m = re.search(rb'^--\s*@nom:\s*(.*)$', b, re.M)
        noms.append(c_string(m.group(1).strip() if m else f.encode()))
        textes.append(c_string(b))
    out.append('const char *const lua_example_names[] = {' + ', '.join(noms) + '};')
    out.append('const char *const lua_example_files[] = {' + ', '.join('"%s"' % f[f.index('-') + 1:] if '-' in f else '"%s"' % f for f in files) + '};')
    out.append('const char *const lua_examples[] = {\n  ' + ',\n  '.join(textes) + '};')
    out.append(f'const int lua_nexamples = {len(files)};')
for k, path in enumerate(sorted(args)):
    data = open(path, 'rb').read()
    out.append(f'/* {path} */')
    out.append(f'static const u8 pkg{k}[{len(data)}] = {{')
    for i in range(0, len(data), 24):
        out.append('  ' + ','.join(str(b) for b in data[i:i + 24]) + ',')
    out.append('};')
    names.append((f'pkg{k}', len(data)))
out.append('const struct xapp_pkg xapp_builtin[] = {' + ', '.join(f'{{ {n}, {l} }}' for n, l in names) + (' { 0, 0 } ' if not names else '') + '};')
out.append(f'const int xapp_nbuiltin = {len(names)};')
print('\n'.join(out))
