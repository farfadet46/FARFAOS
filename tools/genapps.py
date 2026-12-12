#!/usr/bin/env python3
"""genapps.py - range les paquets des applications intégrées dans le module (mod_apps_data.c)."""
import sys
out = ['/* mod_apps_data.c - produit par tools/genapps.py (build.sh) : ne pas modifier */', '#include "ui.h"']
names = []
for k, path in enumerate(sorted(sys.argv[1:])):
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
