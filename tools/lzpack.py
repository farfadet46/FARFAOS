"""Compression LZ simple (style LZ4) pour les données incluses dans le noyau.
Format : suite de séquences [jeton][longueur littéraux étendue][littéraux][décalage 16 bits][longueur copie étendue].
Jeton : 4 bits de poids fort = littéraux, 4 bits de poids faible = longueur de copie - 4.
La décompression s'arrête quand la taille attendue est atteinte."""


def _ext(out, n):
    while n >= 255:
        out.append(255); n -= 255
    out.append(n)


def compress(data):
    data = bytes(data)
    n = len(data)
    out = bytearray()
    table = {}
    i = anchor = 0
    while i < n:
        best_len = best_off = 0
        if i + 4 <= n:
            key = data[i:i + 4]
            cands = table.get(key)
            if cands:
                for p in reversed(cands[-16:]):
                    off = i - p
                    if off > 65535: continue
                    l = 4
                    while i + l < n and data[p + l] == data[i + l] and l < 65535: l += 1
                    if l > best_len: best_len, best_off = l, off
                    if l > 200: break
            table.setdefault(key, []).append(i)
        if best_len >= 4:
            lit = data[anchor:i]
            L, M = len(lit), best_len - 4
            out.append((min(L, 15) << 4) | min(M, 15))
            if L >= 15: _ext(out, L - 15)
            out += lit
            out += bytes((best_off & 255, best_off >> 8))
            if M >= 15: _ext(out, M - 15)
            for k in range(i + 1, min(i + best_len, n - 3)):
                table.setdefault(data[k:k + 4], []).append(k)
            i += best_len
            anchor = i
        else:
            i += 1
    lit = data[anchor:]
    if lit:
        L = len(lit)
        out.append(min(L, 15) << 4)
        if L >= 15: _ext(out, L - 15)
        out += lit
    return bytes(out)


def decompress(src, size):
    out = bytearray(); i = 0
    while len(out) < size:
        t = src[i]; i += 1
        L = t >> 4
        if L == 15:
            while True:
                b = src[i]; i += 1; L += b
                if b != 255: break
        out += src[i:i + L]; i += L
        if len(out) >= size: break
        off = src[i] | (src[i + 1] << 8); i += 2
        M = (t & 15)
        if M == 15:
            while True:
                b = src[i]; i += 1; M += b
                if b != 255: break
        M += 4
        for _ in range(M): out.append(out[-off])
    return bytes(out)


def c_array(name, blob):
    lines = [f'static const unsigned char {name}[{len(blob)}] = {{']
    for k in range(0, len(blob), 32):
        lines.append('  ' + ','.join(str(b) for b in blob[k:k + 32]) + ',')
    lines.append('};')
    return lines
