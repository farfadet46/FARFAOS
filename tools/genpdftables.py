#!/usr/bin/env python3
"""genpdftables.py - tables du Lecteur PDF (mod_pdftab.c) : codages de caractères des PDF
(StandardEncoding, WinAnsiEncoding, MacRomanEncoding), noms de glyphes -> Unicode (Adobe Glyph
List, partie utile) et chaînes standard des polices CFF. Tables tirées de fontTools.
    python3 tools/genpdftables.py > mod_pdftab.c"""
from fontTools import agl
from fontTools.encodings.StandardEncoding import StandardEncoding
from fontTools.encodings.MacRoman import MacRoman
from fontTools.cffLib import cffStandardStrings

def cstr(s):
    return '"' + s.replace('\\', '\\\\').replace('"', '\\"') + '"'

def enc_table(name, names):
    out = [f'const char *const {name}[256] = {{']
    row = []
    for i in range(256):
        n = names[i] if i < len(names) else None
        row.append(cstr(n) if n and n != '.notdef' else '0')
        if len(row) == 8:
            out.append('    ' + ', '.join(row) + ',')
            row = []
    out.append('};')
    return out

win = []
for i in range(256):
    try:
        u = bytes([i]).decode('cp1252')
    except UnicodeDecodeError:
        u = None
    if u is None or i < 32:
        win.append(None)
    else:
        n = agl.UV2AGL.get(ord(u))
        win.append(n)
win[0xA0] = 'space'       # espace insécable : glyphe « space » dans les PDF
win[0xAD] = 'hyphen'
for i in (0x7F, 0x81, 0x8D, 0x8F, 0x90, 0x9D):   # codes inutilisés : puce (norme PDF, annexe D)
    win[i] = 'bullet'

pairs = {}
for n, u in agl.AGL2UV.items():
    if u < 0x2800 or 0xFB00 <= u <= 0xFB06:
        pairs[n] = u
for n in StandardEncoding + MacRoman + [w for w in win if w]:
    if n and n != '.notdef' and n not in pairs and n in agl.AGL2UV:
        pairs[n] = agl.AGL2UV[n]
extra = {'nbspace': 0xA0, 'sfthyphen': 0xAD, 'minus': 0x2212, 'fi': 0xFB01, 'fl': 0xFB02, 'ff': 0xFB00,
         'ffi': 0xFB03, 'ffl': 0xFB04, 'dotlessi': 0x131, 'bullet': 0x2022, 'Euro': 0x20AC, 'euro': 0x20AC,
         'quotesingle': 0x27, 'grave': 0x60, 'tilde': 0x7E, 'circumflex': 0x2C6}
pairs.update(extra)
items = sorted(pairs.items())

out = ['/* mod_pdftab.c - produit par tools/genpdftables.py : ne pas modifier */', '#include "ui.h"', '']
out += enc_table('pdf_enc_standard', StandardEncoding)
out += enc_table('pdf_enc_winansi', win)
out += enc_table('pdf_enc_macroman', MacRoman)
out.append(f'const int pdf_agl_n = {len(items)};')
out.append('const char *const pdf_agl_name[] = {')
for i in range(0, len(items), 8):
    out.append('    ' + ', '.join(cstr(n) for n, _ in items[i:i + 8]) + ',')
out.append('};')
out.append('const unsigned short pdf_agl_uv[] = {')
for i in range(0, len(items), 16):
    out.append('    ' + ', '.join('0x%04X' % u for _, u in items[i:i + 16]) + ',')
out.append('};')
out.append(f'const int pdf_cff_nstd = {len(cffStandardStrings)};')
out.append('const char *const pdf_cff_std[] = {')
for i in range(0, len(cffStandardStrings), 8):
    out.append('    ' + ', '.join(cstr(n) for n in cffStandardStrings[i:i + 8]) + ',')
out.append('};')
print('\n'.join(out))
