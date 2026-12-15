#!/usr/bin/env python3
"""fabrique-jeu-exemple.py - images et sons du jeu d'exemple « Attrape les étoiles » (sdk/exemples-ressources).

    python3 tools/fabrique-jeu-exemple.py

Dessine les images (PNG avec transparence) dans .../ressources/images/ et synthétise les sons
(WAV) et la musique (MP3, il faut ffmpeg avec libmp3lame) dans .../ressources/sons/.
Il faut cairocffi. Images et sons sont fabriqués ici, pas copiés : ils sont libres comme FarfaOS.
"""
import math, os, random
import cairocffi as cairo

ICI = os.path.dirname(os.path.abspath(__file__))
SORTIE = os.path.join(ICI, '..', 'sdk', 'exemples-ressources', 'attrape-etoiles', 'ressources', 'images')
os.makedirs(SORTIE, exist_ok=True)


def toile(l, h):
    s = cairo.ImageSurface(cairo.FORMAT_ARGB32, l, h)
    return s, cairo.Context(s)


def rvb(h, a=1.0):
    return (int(h[1:3], 16) / 255, int(h[3:5], 16) / 255, int(h[5:7], 16) / 255, a)


def enregistrer(s, nom):
    s.write_to_png(os.path.join(SORTIE, nom))


def fond():
    l, h = 640, 400
    s, c = toile(l, h)
    g = cairo.LinearGradient(0, 0, 0, h)
    g.add_color_stop_rgb(0, *rvb('#0B1030')[:3])
    g.add_color_stop_rgb(0.6, *rvb('#2B2470')[:3])
    g.add_color_stop_rgb(1, *rvb('#6B4C9A')[:3])
    c.set_source(g); c.paint()
    rnd = random.Random(7)
    for _ in range(140):                                   # petites étoiles fixes
        x, y, r = rnd.uniform(0, l), rnd.uniform(0, h * 0.7), rnd.uniform(0.4, 1.4)
        c.set_source_rgba(1, 1, 1, rnd.uniform(0.3, 0.9)); c.arc(x, y, r, 0, 2 * math.pi); c.fill()
    lune = cairo.RadialGradient(520, 80, 0, 520, 80, 90)   # lune et son halo
    lune.add_color_stop_rgba(0, 1, 1, 0.9, 0.35); lune.add_color_stop_rgba(1, 1, 1, 0.9, 0)
    c.set_source(lune); c.arc(520, 80, 90, 0, 2 * math.pi); c.fill()
    c.set_source_rgb(*rvb('#FFF6D5')[:3]); c.arc(520, 80, 30, 0, 2 * math.pi); c.fill()
    c.set_source_rgb(*rvb('#E9DDB0')[:3]); c.arc(510, 72, 6, 0, 2 * math.pi); c.fill(); c.arc(530, 92, 4, 0, 2 * math.pi); c.fill()
    for couleur, base, amp, f, ph in (('#2A1F55', 300, 40, 0.012, 0.0), ('#1C1540', 335, 28, 0.018, 1.7), ('#120E2C', 365, 18, 0.025, 3.1)):
        c.move_to(0, h)
        for x in range(0, l + 8, 8):
            c.line_to(x, base - amp * math.sin(x * f + ph) - amp * 0.4 * math.sin(x * f * 2.3 + ph))
        c.line_to(l, h); c.close_path()
        c.set_source_rgb(*rvb(couleur)[:3]); c.fill()
    rnd = random.Random(3)                                 # sapins sur la dernière colline
    for _ in range(14):
        x = rnd.uniform(10, l - 10); y = 370 - 10 * math.sin(x * 0.025 + 3.1); t = rnd.uniform(16, 30)
        c.move_to(x, y - t); c.line_to(x - t * 0.35, y); c.line_to(x + t * 0.35, y); c.close_path()
        c.set_source_rgb(*rvb('#0A0820')[:3]); c.fill()
    enregistrer(s, 'fond.png')


def etoile(nom, coul, coul2, taille=40):
    s, c = toile(taille, taille)
    cx = cy = taille / 2
    halo = cairo.RadialGradient(cx, cy, 0, cx, cy, taille / 2)
    halo.add_color_stop_rgba(0, *rvb(coul, 0.55)); halo.add_color_stop_rgba(1, *rvb(coul, 0))
    c.set_source(halo); c.paint()
    R, r = taille * 0.36, taille * 0.15
    for k in range(10):
        a = -math.pi / 2 + k * math.pi / 5
        rr = R if k % 2 == 0 else r
        (c.move_to if k == 0 else c.line_to)(cx + rr * math.cos(a), cy + rr * math.sin(a))
    c.close_path()
    g = cairo.LinearGradient(0, cy - R, 0, cy + R)
    g.add_color_stop_rgb(0, *rvb(coul2)[:3]); g.add_color_stop_rgb(1, *rvb(coul)[:3])
    c.set_source(g); c.fill_preserve()
    c.set_source_rgba(1, 1, 1, 0.8); c.set_line_width(1.2); c.stroke()
    enregistrer(s, nom)


def rocher():
    s, c = toile(40, 40)
    pts = [(8, 26), (12, 12), (22, 6), (33, 12), (36, 25), (29, 35), (15, 36)]
    c.move_to(*pts[0])
    for p in pts[1:]:
        c.line_to(*p)
    c.close_path()
    g = cairo.LinearGradient(10, 6, 32, 36)
    g.add_color_stop_rgb(0, *rvb('#9AA3B5')[:3]); g.add_color_stop_rgb(1, *rvb('#4A5163')[:3])
    c.set_source(g); c.fill_preserve()
    c.set_source_rgb(*rvb('#2E3240')[:3]); c.set_line_width(1.5); c.stroke()
    c.set_source_rgba(1, 1, 1, 0.35); c.arc(17, 15, 3, 0, 2 * math.pi); c.fill()
    for a in range(3):                                     # traînée de feu : le rocher tombe
        c.set_source_rgba(1, 0.55, 0.2, 0.25 - a * 0.07); c.arc(22, 4 - a * 2, 6 - a * 1.5, 0, 2 * math.pi); c.fill()
    enregistrer(s, 'rocher.png')


def farfadet():
    s, c = toile(56, 64)
    # bonnet pointu
    c.move_to(14, 26); c.curve_to(18, 6, 34, 0, 46, 2); c.curve_to(38, 8, 40, 18, 42, 26); c.close_path()
    c.set_source_rgb(*rvb('#2FA36B')[:3]); c.fill()
    c.set_source_rgb(*rvb('#FFD54A')[:3]); c.arc(46, 3, 3.5, 0, 2 * math.pi); c.fill()
    # tête
    c.set_source_rgb(*rvb('#F4C9A0')[:3]); c.arc(28, 32, 12, 0, 2 * math.pi); c.fill()
    c.set_source_rgb(*rvb('#20263A')[:3]); c.arc(23.5, 31, 1.8, 0, 2 * math.pi); c.fill(); c.arc(32.5, 31, 1.8, 0, 2 * math.pi); c.fill()
    c.set_source_rgb(*rvb('#E78B7A')[:3]); c.arc(20, 35, 2.2, 0, 2 * math.pi); c.fill(); c.arc(36, 35, 2.2, 0, 2 * math.pi); c.fill()
    c.set_source_rgb(*rvb('#8A4B2A')[:3]); c.set_line_width(1.4); c.arc(28, 35, 4, 0.2, math.pi - 0.2); c.stroke()
    # bord du bonnet
    c.set_source_rgb(*rvb('#23845A')[:3]); c.rectangle(14, 22, 28, 5); c.fill()
    # corps et panier
    c.set_source_rgb(*rvb('#3B6FD8')[:3]); c.move_to(18, 44); c.line_to(38, 44); c.line_to(42, 58); c.line_to(14, 58); c.close_path(); c.fill()
    c.set_source_rgb(*rvb('#C98A3E')[:3]); c.rectangle(6, 46, 44, 12); c.fill()
    c.set_source_rgb(*rvb('#8F5B22')[:3]); c.set_line_width(1.2)
    for x in range(10, 50, 6):
        c.move_to(x, 46); c.line_to(x, 58); c.stroke()
    c.move_to(6, 52); c.line_to(50, 52); c.stroke()
    c.set_source_rgb(*rvb('#2A2A2A')[:3]); c.rectangle(18, 58, 7, 5); c.fill(); c.rectangle(31, 58, 7, 5); c.fill()
    enregistrer(s, 'farfadet.png')


def coeur():
    s, c = toile(20, 18)
    c.move_to(10, 17); c.curve_to(0, 10, 0, 1, 6, 1); c.curve_to(8, 1, 10, 3, 10, 5)
    c.curve_to(10, 3, 12, 1, 14, 1); c.curve_to(20, 1, 20, 10, 10, 17); c.close_path()
    c.set_source_rgb(*rvb('#FF4D6D')[:3]); c.fill()
    c.set_source_rgba(1, 1, 1, 0.5); c.arc(6, 5, 2, 0, 2 * math.pi); c.fill()
    enregistrer(s, 'coeur.png')


def icone():
    """icône de l'application (64 x 64), à côté du programme : pas dans les ressources"""
    s, c = toile(64, 64)
    g = cairo.LinearGradient(0, 0, 0, 64)
    g.add_color_stop_rgb(0, *rvb('#1A1F55')[:3]); g.add_color_stop_rgb(1, *rvb('#5B3F99')[:3])
    r = 14
    c.move_to(r, 0); c.arc(64 - r, r, r, -math.pi / 2, 0); c.arc(64 - r, 64 - r, r, 0, math.pi / 2)
    c.arc(r, 64 - r, r, math.pi / 2, math.pi); c.arc(r, r, r, math.pi, 3 * math.pi / 2); c.close_path()
    c.set_source(g); c.fill()
    cx, cy, R, rr = 32, 33, 22, 9
    for k in range(10):
        a = -math.pi / 2 + k * math.pi / 5
        d = R if k % 2 == 0 else rr
        (c.move_to if k == 0 else c.line_to)(cx + d * math.cos(a), cy + d * math.sin(a))
    c.close_path()
    g2 = cairo.LinearGradient(0, 10, 0, 56)
    g2.add_color_stop_rgb(0, *rvb('#FFF3B0')[:3]); g2.add_color_stop_rgb(1, *rvb('#FFB020')[:3])
    c.set_source(g2); c.fill()
    for x, y, t in ((12, 12, 1.6), (52, 16, 1.2), (50, 50, 1.4), (14, 52, 1.0)):
        c.set_source_rgba(1, 1, 1, 0.8); c.arc(x, y, t, 0, 2 * math.pi); c.fill()
    s.write_to_png(os.path.join(SORTIE, '..', '..', 'icone.png'))


icone()
fond()
etoile('etoile.png', '#FFC83D', '#FFF3B0')
etoile('etoile-bleue.png', '#5BC0FF', '#E0F6FF')
rocher()
farfadet()
coeur()
print('images écrites dans', os.path.normpath(SORTIE))


# ---------------------------------------------------------------- sons
import struct, subprocess, tempfile, wave
SONS = os.path.join(SORTIE, '..', 'sons')
os.makedirs(SONS, exist_ok=True)
SR = 22050


def note(f, d, amp=0.5, decay=6.0, harm=(1.0, 0.25, 0.1)):
    n = int(SR * d)
    out = []
    for i in range(n):
        t = i / SR
        env = min(1.0, t * 300) * math.exp(-decay * t)
        v = sum(a * math.sin(2 * math.pi * f * (k + 1) * t) for k, a in enumerate(harm))
        out.append(v * env * amp)
    return out


def mix(*pistes):
    n = max(len(p) + o for p, o in pistes)
    r = [0.0] * n
    for p, o in pistes:
        for i, v in enumerate(p):
            r[i + o] += v
    return r


def ecrire_wav(nom, data, sr=SR):
    with wave.open(os.path.join(SONS, nom), 'wb') as w:
        w.setnchannels(1); w.setsampwidth(2); w.setframerate(sr)
        w.writeframes(b''.join(struct.pack('<h', max(-32767, min(32767, int(v * 32767)))) for v in data))


def ms(t):
    return int(SR * t)


ecrire_wav('attrape.wav', mix((note(1046.5, 0.25, 0.35, 14), 0), (note(1568, 0.3, 0.3, 12), ms(0.05))))
ecrire_wav('bonus.wav', mix(*[(note(f, 0.35, 0.28, 9), ms(i * 0.06)) for i, f in enumerate((1046.5, 1318.5, 1568, 2093))]))
rnd = random.Random(5)
bruit, b = [], 0.0
for i in range(ms(0.35)):                           # choc : bruit filtré + note grave qui descend
    b = b * 0.85 + rnd.uniform(-1, 1) * 0.15
    t = i / SR
    bruit.append((b * 2.2 + 0.6 * math.sin(2 * math.pi * (110 - 140 * t) * t)) * math.exp(-9 * t) * 0.8)
ecrire_wav('choc.wav', bruit)
ecrire_wav('niveau.wav', mix(*[(note(f, 0.5, 0.25, 5), ms(i * 0.11)) for i, f in enumerate((523.3, 659.3, 784, 1046.5))]))
ecrire_wav('perdu.wav', mix(*[(note(f, 0.6, 0.28, 4, (1, 0.4, 0.2)), ms(i * 0.18)) for i, f in enumerate((587.3, 523.3, 440, 349.2))]))

# musique : 16 mesures douces en boucle (basse, accords arpégés, mélodie), 96 battements par minute
bpm, mes = 96, 8
temps = 60 / bpm
accords = [(261.6, 329.6, 392.0), (220.0, 261.6, 329.6), (174.6, 220.0, 261.6), (196.0, 246.9, 293.7)]
melodie = [784, 659, 698, 784, 880, 784, 659, 587, 659, 523, 587, 659, 698, 659, 587, 494]
duree = mes * 4 * temps
N = int(SR * duree)
musique = [0.0] * (N + SR)
def ajoute(p, o):
    for i, v in enumerate(p):
        if o + i < len(musique):
            musique[o + i] += v
for m in range(mes):
    a = accords[m % 4]
    t0 = m * 4 * temps
    ajoute(note(a[0] / 2, 4 * temps, 0.22, 1.2, (1, 0.3, 0.05)), int(t0 * SR))
    for k in range(8):                              # arpège en croches
        ajoute(note(a[k % 3] * (2 if k >= 3 else 1), temps * 0.9, 0.09, 3.5), int((t0 + k * temps / 2) * SR))
    for k in range(2):                              # mélodie en blanches
        f = melodie[(m * 2 + k) % len(melodie)]
        ajoute(note(f, 2 * temps, 0.11, 1.6, (1, 0.15, 0.05)), int((t0 + k * 2 * temps) * SR))
queue = musique[N:]                                 # la fin déborde sur le début : boucle sans coupure
musique = musique[:N]
for i, v in enumerate(queue):
    musique[i] += v
pic = max(abs(v) for v in musique)
musique = [v / pic * 0.7 for v in musique]
tmp = os.path.join(tempfile.mkdtemp(), 'm.wav')
with wave.open(tmp, 'wb') as w:
    w.setnchannels(1); w.setsampwidth(2); w.setframerate(SR)
    w.writeframes(b''.join(struct.pack('<h', int(v * 32767)) for v in musique))
subprocess.run(['ffmpeg', '-loglevel', 'error', '-y', '-i', tmp, '-ac', '1', '-ar', '22050', '-c:a', 'libmp3lame',
                '-b:a', '64k', '-map_metadata', '-1', '-fflags', '+bitexact', '-flags:a', '+bitexact',
                os.path.join(SONS, 'musique.mp3')], check=True)
print('sons écrits dans', os.path.normpath(SONS))

