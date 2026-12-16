#!/usr/bin/env python3
"""test-qemu.py - vérifie que FarfaOS démarre jusqu'au bureau, dans QEMU, sans écran.

    python3 tools/test-qemu.py [bios|uefi] [farfaos.img] [capture.png]

FarfaOS écrit « FARFAOS PRET ... module=1 » sur le port série quand le bureau est prêt
(« FARFAOS PANIQUE : ... » en cas d'arrêt). Le test attend ce message (180 s au plus, réglable
avec DELAI=secondes), vérifie que le module complémentaire est chargé, ouvre la session (Entrée)
et enregistre une capture d'écran en PNG. Code de sortie 0 si tout va bien.
L'image n'est pas modifiée (QEMU travaille sur une copie, -snapshot).
Démarrage UEFI : il faut OVMF (sudo apt install ovmf), cherché aux endroits habituels ou dans OVMF=...
"""
import os, socket, struct, subprocess, sys, tempfile, time, zlib

mode = sys.argv[1] if len(sys.argv) > 1 else 'bios'
image = sys.argv[2] if len(sys.argv) > 2 else 'farfaos.img'
capture = sys.argv[3] if len(sys.argv) > 3 else f'test-{mode}.png'
delai = int(os.environ.get('DELAI', '180'))
if mode not in ('bios', 'uefi') or not os.path.isfile(image):
    sys.exit(__doc__)

tmp = tempfile.mkdtemp()
serie, moniteur = os.path.join(tmp, 'serie.txt'), os.path.join(tmp, 'moniteur')
cmd = ['qemu-system-x86_64', '-m', '512', '-display', 'none', '-snapshot',
       '-drive', f'file={image},format=raw,if=ide', '-serial', f'file:{serie}',
       '-monitor', f'unix:{moniteur},server,nowait', '-accel', 'kvm', '-accel', 'tcg',
       '-netdev', 'user,id=n', '-device', 'e1000,netdev=n', '-device', 'qemu-xhci']
if mode == 'uefi':
    ovmf = os.environ.get('OVMF') or next((p for p in ('/usr/share/ovmf/OVMF.fd', '/usr/share/OVMF/OVMF_CODE.fd',
                                                        '/usr/share/qemu/OVMF.fd', '/tmp/OVMF.fd') if os.path.isfile(p)), None)
    if not ovmf:
        sys.exit('OVMF introuvable : sudo apt install ovmf (ou OVMF=/chemin/OVMF.fd)')
    cmd += ['-machine', 'q35', '-bios', ovmf]
print(f'[{mode}] démarrage de {image}...', flush=True)
q = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)


def journal():
    try:
        return open(serie, 'rb').read().decode('latin-1')
    except OSError:
        return ''


def moniteur_cmd(c):
    s = socket.socket(socket.AF_UNIX)
    s.connect(moniteur)
    s.settimeout(2)
    try:
        s.recv(4096)
    except OSError:
        pass
    s.send((c + '\n').encode())
    time.sleep(0.5)
    s.close()


def png(ppm, sortie):
    """PPM (P6) -> PNG, sans bibliothèque"""
    d = open(ppm, 'rb').read()
    champs, pos = [], 2
    while len(champs) < 3:
        while d[pos:pos + 1].isspace():
            pos += 1
        fin = pos
        while not d[fin:fin + 1].isspace():
            fin += 1
        champs.append(int(d[pos:fin])); pos = fin
    l, h = champs[0], champs[1]
    px = d[pos + 1:]
    lignes = b''.join(b'\0' + px[y * l * 3:(y + 1) * l * 3] for y in range(h))
    def bloc(t, x):
        return struct.pack('>I', len(x)) + t + x + struct.pack('>I', zlib.crc32(t + x) & 0xFFFFFFFF)
    open(sortie, 'wb').write(b'\x89PNG\r\n\x1a\n' + bloc(b'IHDR', struct.pack('>IIBBBBB', l, h, 8, 2, 0, 0, 0))
                             + bloc(b'IDAT', zlib.compress(lignes, 9)) + bloc(b'IEND', b''))


ok, debut = False, time.time()
try:
    while time.time() - debut < delai:
        j = journal()
        if 'FARFAOS PANIQUE' in j:
            print(f'[{mode}] ÉCHEC : ' + j[j.index('FARFAOS PANIQUE'):].splitlines()[0])
            break
        if 'FARFAOS PRET' in j:
            ligne = j[j.index('FARFAOS PRET'):].splitlines()[0]
            print(f'[{mode}] {ligne}  ({time.time() - debut:.0f} s)')
            if 'module=1' not in ligne:
                print(f'[{mode}] ÉCHEC : le module complémentaire n\'est pas chargé')
                break
            if mode == 'uefi' and 'uefi=1' not in ligne:
                print(f'[{mode}] ÉCHEC : FarfaOS n\'a pas démarré en UEFI')
                break
            time.sleep(3)
            moniteur_cmd('sendkey ret')                     # écran de verrouillage -> bureau
            time.sleep(4)
            ppm = os.path.join(tmp, 'ecran.ppm')
            moniteur_cmd(f'screendump {ppm}')
            for _ in range(20):
                if os.path.isfile(ppm) and os.path.getsize(ppm) > 100:
                    break
                time.sleep(0.3)
            time.sleep(0.5)
            png(ppm, capture)
            print(f'[{mode}] capture : {capture}')
            ok = True
            break
        if q.poll() is not None:
            print(f'[{mode}] ÉCHEC : QEMU s\'est arrêté : ' + q.stderr.read().decode(errors='replace')[-500:])
            break
        time.sleep(1)
    else:
        print(f'[{mode}] ÉCHEC : le bureau n\'est pas apparu en {delai} s. Journal série :\n' + journal()[-1000:])
finally:
    q.kill()
    q.wait()
sys.exit(0 if ok else 1)
