#!/usr/bin/env python3
"""fabrique-exemples.py - fabrique les fichiers d'exemple de exemples/ (images, musique, vidéo, PDF,
textes). Tout est calculé ici (aucun fichier d'un autre auteur) ; les résultats sont dans le dépôt,
ce script ne sert qu'à les refaire. Il faut Python 3 avec numpy, Pillow et reportlab, et ffmpeg
(libmp3lame).
    python3 tools/fabrique-exemples.py"""
import os, subprocess, math, wave, struct
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

R = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'exemples')
DOCS, IMGS, MUS = (os.path.join(R, d) for d in ('Documents/Exemples', 'Images', 'Musique'))
for d in (DOCS, IMGS, MUS):
    os.makedirs(d, exist_ok=True)

# ---------- images ----------
def fractale(path, w=1280, h=800):
    x = np.linspace(-2.2, 0.9, w)[None, :]
    y = np.linspace(-0.97, 0.97, h)[:, None]
    c = x + 1j * y
    z = np.zeros_like(c); n = np.zeros(c.shape); alive = np.ones(c.shape, bool)
    for i in range(160):
        z[alive] = z[alive] ** 2 + c[alive]
        esc = alive & (np.abs(z) > 4)
        n[esc] = i + 1 - np.log2(np.log2(np.abs(z[esc])))
        alive &= ~esc
    t = np.sqrt(np.clip(n / 60, 0, 1))
    r = (0.5 + 0.5 * np.cos(6.28 * (t + 0.00))) * 255
    g = (0.5 + 0.5 * np.cos(6.28 * (t + 0.15))) * 255
    b = (0.5 + 0.5 * np.cos(6.28 * (t + 0.30))) * 255
    img = np.stack([r, g, b], -1)
    img[alive] = (10, 12, 30)
    Image.fromarray(img.astype(np.uint8)).save(path, quality=88)

def paysage(path, w=1280, h=800):
    rng = np.random.default_rng(7)
    y = np.arange(h)[:, None] / h
    sky = np.zeros((h, w, 3))
    top, bot = np.array([40, 30, 110]), np.array([255, 150, 90])
    sky[:] = top + (bot - top) * np.clip(y * 1.6, 0, 1)[..., None]
    im = Image.fromarray(sky.astype(np.uint8))
    d = ImageDraw.Draw(im)
    d.ellipse((w * 0.62 - 70, h * 0.48 - 70, w * 0.62 + 70, h * 0.48 + 70), fill=(255, 220, 150))
    im = im.filter(ImageFilter.GaussianBlur(2))
    d = ImageDraw.Draw(im)
    cols = [(120, 70, 120), (85, 50, 100), (55, 35, 75), (30, 22, 45)]
    for k, col in enumerate(cols):                  # montagnes : bruit à plusieurs échelles
        base = h * (0.52 + k * 0.1)
        xs = np.arange(0, w + 8, 8)
        prof = np.zeros(len(xs))
        for o, amp in ((240, 70), (90, 30), (30, 10)):
            pts = rng.uniform(-1, 1, len(xs) // max(1, o // 8) + 3)
            prof += np.interp(xs / o, np.arange(len(pts)), pts) * amp / (k + 1) ** 0.3
        d.polygon([(0, h)] + [(int(x), int(base + p)) for x, p in zip(xs, prof)] + [(w, h)], fill=col)
    for _ in range(60):                             # oiseaux
        x0, y0 = rng.uniform(0.15, 0.5) * w, rng.uniform(0.15, 0.35) * h
        if rng.random() < 0.15:
            d.line([(x0 - 6, y0 - 3), (x0, y0), (x0 + 6, y0 - 3)], fill=(40, 30, 60), width=2)
    im.save(path, quality=88)

def motif(path, w=1024, h=1024):
    im = Image.new('RGB', (w, h), (245, 245, 250))
    d = ImageDraw.Draw(im)
    for i in range(18, 0, -1):
        r = i * 28
        a = i / 18
        col = (int(30 + 200 * a), int(100 + 120 * (1 - a)), int(230 - 100 * a))
        d.regular_polygon((w / 2, h / 2, r), 6, rotation=i * 7, fill=col)
    im.save(path, quality=90)

fractale(os.path.join(IMGS, 'Fractale.jpg'))
paysage(os.path.join(IMGS, 'Coucher de soleil.jpg'))
motif(os.path.join(IMGS, 'Hexagones.jpg'))

# ---------- musique : « Au clair de la lune » (air traditionnel) ----------
SR = 44100
notes = 'C4 C4 C4 D4 E4- D4- C4 E4 D4 D4 C4-- C4 C4 C4 D4 E4- D4- C4 E4 D4 D4 C4-- D4 D4 D4 D4 A3- A3- D4 C4 B3 A3 G3-- C4 C4 C4 D4 E4- D4- C4 E4 D4 D4 C4--'.split()
def freq(n):
    names = {'C': -9, 'D': -7, 'E': -5, 'F': -4, 'G': -2, 'A': 0, 'B': 2}
    return 440 * 2 ** ((names[n[0]] + 12 * (int(n[1]) - 4)) / 12)
beat = 0.42
out = np.zeros(int(SR * beat * 64 + SR * 3))
t0 = 0.0
for n in notes:
    dur = beat * (1 + n.count('-'))
    f = freq(n.rstrip('-'))
    t = np.arange(int(SR * (dur + 1.2))) / SR
    env = np.minimum(1, t * 60) * np.exp(-t * 2.6)
    s = sum(a * np.sin(2 * np.pi * f * k * t) for k, a in ((1, 1), (2, 0.35), (3, 0.12), (4, 0.06))) * env
    i = int(t0 * SR)
    out[i:i + len(s)] += s[:len(out) - i] * 0.25
    t0 += dur
bass = np.zeros_like(out)                           # accompagnement doux
for k in range(int(t0 / (beat * 4))):
    f = [65.4, 65.4, 73.4, 65.4][k % 4]
    t = np.arange(int(SR * beat * 4)) / SR
    s = np.sin(2 * np.pi * f * t) * np.exp(-t * 1.2) * 0.25
    i = int(k * beat * 4 * SR)
    bass[i:i + len(s)] += s[:len(bass) - i]
mix = out + bass
echo = np.zeros_like(mix); dly = int(0.18 * SR); echo[dly:] = mix[:-dly] * 0.3
mix = (mix + echo)[:int((t0 + 1.5) * SR)]
mix = mix / np.max(np.abs(mix)) * 0.8
pcm = (mix * 32767).astype('<i2')
with wave.open('/tmp/melodie.wav', 'wb') as w:
    w.setnchannels(1); w.setsampwidth(2); w.setframerate(SR); w.writeframes(pcm.tobytes())
subprocess.run(['ffmpeg', '-y', '-loglevel', 'error', '-i', '/tmp/melodie.wav', '-c:a', 'libmp3lame', '-b:a', '96k',
                '-map_metadata', '-1', '-metadata', 'title=Au clair de la lune', '-metadata', 'artist=FarfaOS',
                os.path.join(MUS, 'Au clair de la lune.mp3')], check=True)

# ---------- documents ----------
open(os.path.join(DOCS, 'Recette des crêpes.txt'), 'w', encoding='utf-8').write(
    'Recette des crêpes (pour 15 crêpes environ)\n\n'
    'Ingrédients\n- 250 g de farine\n- 4 œufs\n- 50 cl de lait\n- 1 pincée de sel\n- 2 cuillères à soupe de sucre\n'
    '- 50 g de beurre fondu\n\n'
    'Préparation\n1. Mettre la farine dans un saladier, creuser un puits.\n2. Ajouter les œufs, le sel et le sucre, mélanger.\n'
    '3. Verser le lait petit à petit en fouettant pour éviter les grumeaux.\n4. Ajouter le beurre fondu. Laisser reposer une heure.\n'
    '5. Cuire dans une poêle chaude légèrement beurrée, une minute de chaque côté.\n\n'
    'Bon appétit !\n')
open(os.path.join(DOCS, 'Page web.html'), 'w', encoding='utf-8').write(
    '<!DOCTYPE html>\n<html lang="fr"><head><meta charset="utf-8"><title>Page d\'exemple</title></head>\n<body>\n'
    '<h1>Une page web enregistrée</h1>\n<p>Ce fichier s\'ouvre dans le <b>Navigateur</b> de FarfaOS. Il montre des titres, '
    'des listes, un tableau et un lien.</p>\n<h2>Ce que sait faire FarfaOS</h2>\n<ul><li>Naviguer sur le web (HTTPS)</li>'
    '<li>Lire des PDF, des images, de la musique et des vidéos</li><li>Écrire des applications en Lua</li></ul>\n'
    '<table border="1" cellpadding="4"><tr><th>Application</th><th>Catégorie</th></tr><tr><td>Lecteur PDF</td><td>Bureautique</td></tr>'
    '<tr><td>Atelier Lua</td><td>Système</td></tr><tr><td>Paint</td><td>Multimédia</td></tr></table>\n'
    '<p><a href="https://github.com/farfadet46/FARFAOS">Le dépôt de FarfaOS sur GitHub</a></p>\n</body></html>\n')

# un PDF de présentation : polices standard (non incluses), police TrueType incluse, dessins, dégradé, image
from reportlab.lib.pagesizes import A4
from reportlab.pdfgen import canvas
from reportlab.pdfbase import pdfmetrics
from reportlab.pdfbase.ttfonts import TTFont
from reportlab.lib.colors import HexColor, Color
pdfmetrics.registerFont(TTFont('DejaVu', '/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf'))
p = os.path.join(DOCS, 'Bienvenue dans FarfaOS.pdf')
c = canvas.Canvas(p, pagesize=A4, invariant=1)
c.setTitle('Bienvenue dans FarfaOS'); c.setAuthor('farfadet')
W, H = A4
c.saveState(); band = c.beginPath(); band.rect(0, H - 200, W, 200); c.clipPath(band, stroke=0, fill=0)
c.linearGradient(0, H - 210, W, H, (HexColor('#3A6FF7'), HexColor('#8E5CF7')), extend=True)
c.restoreState()
c.setFillColor(HexColor('#FFFFFF')); c.setFont('Helvetica-Bold', 34); c.drawString(50, H - 110, 'Bienvenue dans FarfaOS')
c.setFont('Helvetica', 15); c.drawString(52, H - 140, 'Un petit système d\'exploitation, écrit pour apprendre.')
c.setFillColor(HexColor('#1B1F24')); c.setFont('Helvetica-Bold', 18); c.drawString(50, H - 260, 'Ce document est un exemple')
c.setFont('Times-Roman', 13)
y = H - 290
for line in ('Il est affiché par le Lecteur PDF de FarfaOS. Essayez :',
             '• la molette pour faire défiler, Ctrl + molette pour zoomer ;',
             '• « Page entière » et « Tourner » dans la barre d\'outils ;',
             '• Édition > Copier le texte de la page (Ctrl+C), puis collez-le dans le Bloc-notes ;',
             '• Édition > Rechercher (Ctrl+F) : par exemple « Lua ».'):
    c.drawString(50, y, line); y -= 20
c.setFont('DejaVu', 12); c.drawString(50, y - 10, 'Cette ligne utilise une police incluse dans le fichier (DejaVu Sans) : àéèùç € œ.')
for i in range(6):                                 # dessins vectoriels
    c.setFillColor(Color(0.2 + i * 0.13, 0.45, 0.9 - i * 0.12, alpha=0.85))
    c.circle(90 + i * 85, 330, 34, stroke=0, fill=1)
c.setStrokeColor(HexColor('#E5484D')); c.setLineWidth(3); c.setDash(8, 5)
c.bezier(50, 250, 200, 360, 350, 140, 540, 250)
c.setDash()
c.drawImage(os.path.join(IMGS, 'Fractale.jpg'), 50, 60, width=220, height=137)
c.setFillColor(HexColor('#5F6B7A')); c.setFont('Helvetica-Oblique', 10); c.drawString(290, 120, 'Une image JPEG dans le PDF (Images/Fractale.jpg).')
c.showPage()
c.setFont('Helvetica-Bold', 20); c.setFillColor(HexColor('#0067C0')); c.drawString(50, H - 80, 'Les fichiers d\'exemple')
c.setFont('Helvetica', 12); c.setFillColor(HexColor('#1B1F24'))
y = H - 115
for a, b in (('Documents/Exemples', 'ce PDF, le tutoriel « Créer une application », une recette, une page web,'),
             ('', 'et six programmes Lua à ouvrir dans l\'Atelier Lua (double-clic).'),
             ('Images', 'trois images à ouvrir dans Photos ou Paint.'),
             ('Musique', '« Au clair de la lune », à écouter dans le Lecteur multimédia.')):
    c.setFont('Helvetica-Bold', 12); c.drawString(50, y, a); c.setFont('Helvetica', 12); c.drawString(190, y, b); y -= 22
c.setFont('Courier', 11)
c.drawString(50, y - 20, 'local f = fenetre.ouvrir("Bonjour", 300, 120)   -- un programme Lua')
c.save()
print('ok')
