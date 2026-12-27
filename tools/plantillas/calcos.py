# Calcomanias, rotulos, marcas de bala y pantallas de las plantillas de accion. Todo dibujado aqui (sin fotos).
#   python -I calcos.py <fuentes> <salida accion/Texturas> [nombre...]
# fuentes: carpeta con las letras OFL (barlowcondensed, allertastencil, sharetechmono).
import math
import os
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont
from scipy import ndimage as nd

F, S = sys.argv[1:3]
BAR = os.path.join(F, 'barlowcondensed', 'BarlowCondensed-Bold.ttf')
BARM = os.path.join(F, 'barlowcondensed', 'BarlowCondensed-SemiBold.ttf')
PLA = os.path.join(F, 'allertastencil', 'AllertaStencil-Regular.ttf')
MONO = os.path.join(F, 'sharetechmono', 'ShareTechMono-Regular.ttf')


def rng(s):
    return np.random.default_rng(s)


def ruido(h, w, celda, sem, oct=4, caida=0.5):
    """fbm 0..1 de valor suave; celda = tamano en pixeles de la mancha mas grande."""
    s, a, t = np.zeros((h, w), np.float32), 1.0, 0.0
    for o in range(oct):
        c = max(celda / 2 ** o, 1.5)
        n = rng(sem * 101 + o).random((int(h / c) + 4, int(w / c) + 4)).astype(np.float32)
        y, x = np.mgrid[0:h, 0:w].astype(np.float32)
        s += a * nd.map_coordinates(n, [y / c + 1, x / c + 1], order=3, mode='nearest')
        t += a
        a *= caida
    s /= t
    lo, hi = np.percentile(s, 1), np.percentile(s, 99)
    return np.clip((s - lo) / (hi - lo), 0, 1)


def paso(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def borra(a, r):
    return nd.gaussian_filter(a.astype(np.float32), r)


def rgba(rgb, alfa):
    h, w = alfa.shape
    c = np.broadcast_to(np.asarray(rgb, np.float32), (h, w, 3))
    return np.dstack([np.clip(c, 0, 1), np.clip(alfa, 0, 1)])


def guarda(carpeta, n, a, colores=None):
    d = os.path.join(S, carpeta)
    os.makedirs(d, exist_ok=True)
    im = Image.fromarray((np.clip(a, 0, 1) * 255 + 0.5).astype(np.uint8))
    if n.endswith('.jpg'):
        im.convert('RGB').save(os.path.join(d, n), quality=86)
        return
    if a.ndim == 3 and a.shape[2] == 4:  # el color de lo transparente, el de al lado (sin halos con los mipmaps)
        m = a[..., 3] > 0.01
        if m.any():
            i = nd.distance_transform_edt(~m, return_distances=False, return_indices=True)
            c = np.dstack([a[..., k][i[0], i[1]] for k in range(3)] + [a[..., 3]])
            im = Image.fromarray((np.clip(c, 0, 1) * 255 + 0.5).astype(np.uint8))
    if colores:
        im = im.quantize(colores, method=Image.Quantize.FASTOCTREE)
    im.save(os.path.join(d, n), optimize=True)


def normal(h, fuerza):
    gy, gx = np.gradient(h.astype(np.float32))
    n = np.dstack([-gx * fuerza, gy * fuerza, np.ones_like(h)])
    n /= np.linalg.norm(n, axis=2, keepdims=True)
    return n * 0.5 + 0.5


def radial(h, w):
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    return np.hypot((x - w / 2 + 0.5) / (w / 2), (y - h / 2 + 0.5) / (h / 2)), np.arctan2(y - h / 2, x - w / 2)


# --- Manchas ---------------------------------------------------------------
def aceite(k):
    L = 512
    d, _ = radial(L, L)
    n = ruido(L, L, 190, 10 + k, 5)
    f = d + (n - 0.5) * (0.85 if k != 2 else 1.2)
    a = 1 - paso(0.42, 0.56, f)
    a = a * (0.72 + 0.28 * ruido(L, L, 60, 40 + k))
    r = rng(60 + k)
    y, x = np.mgrid[0:L, 0:L]
    for _ in range(26):
        t, rr = r.uniform(0, 2 * math.pi), r.uniform(0.35, 0.92) * L / 2
        g = r.uniform(1.5, 9) * (1.2 - rr / L)
        a = np.maximum(a, 0.85 * (1 - paso(g - 1.4, g + 1.0, np.hypot(x - L / 2 - rr * math.cos(t), y - L / 2 - rr * math.sin(t)))))
    a *= 1 - paso(0.90, 0.99, d)
    c = np.array([0.045, 0.036, 0.028]) * (0.7 + 0.6 * ruido(L, L, 90, 80 + k))[..., None]
    guarda('Calcos', f'aceite_{k}.png', rgba(c, a * 0.86))


def suciedad(k):
    L = 512
    d, _ = radial(L, L)
    a = paso(0.42, 0.85, ruido(L, L, 150, 100 + k, 6)) * (1 - paso(0.45, 0.98, d + 0.25 * (ruido(L, L, 90, 120 + k) - 0.5)))
    c = np.array([[0.17, 0.145, 0.115], [0.10, 0.092, 0.08], [0.24, 0.215, 0.175]][k - 1]) * (0.8 + 0.4 * ruido(L, L, 30, 130 + k))[..., None]
    guarda('Calcos', f'suciedad_{k}.png', rgba(c, a * 0.8))


def humedad(k):
    """Mancha de agua seca: cerco mas oscuro en el borde."""
    L = 512
    d, _ = radial(L, L)
    f = d + (ruido(L, L, 170, 200 + k, 5) - 0.5) * 0.8
    dentro = 1 - paso(0.50, 0.56, f)
    cerco = np.exp(-((f - 0.51) / 0.022) ** 2) + 0.5 * np.exp(-((f - 0.40) / 0.03) ** 2)
    a = np.clip(dentro * 0.30 + cerco * 0.55, 0, 1) * (0.5 + 0.5 * ruido(L, L, 40, 220 + k))
    guarda('Calcos', f'humedad_{k}.png', rgba([0.20, 0.155, 0.10], a * 0.8 * (1 - paso(0.9, 0.99, d))))


def chorreo(k):
    H, W = 1024, 384
    r = rng(300 + k)
    y, x = np.mgrid[0:H, 0:W].astype(np.float32)
    a = np.zeros((H, W), np.float32)
    v = y / H
    for _ in range(34):
        x0 = r.normal(W / 2, W * 0.20)
        an = r.uniform(1.5, 14) * (1 if r.random() < 0.75 else 2.2)
        la = r.uniform(0.25, 1.0)
        tuerce = (ruido(H, 1, 260, int(r.integers(1, 9999)), 3)[:, :1] - 0.5) * 14
        an2 = an * (1.0 - 0.45 * v / la)
        t = np.clip(1 - v / la, 0, 1) ** r.uniform(0.6, 1.6)
        a = 1 - (1 - a) * (1 - r.uniform(0.18, 0.6) * t * np.exp(-((x - x0 - tuerce) / np.maximum(an2, 0.8)) ** 2))
    a *= 0.55 + 0.45 * ruido(H, W, 70, 330 + k)
    a *= paso(0.0, 0.015, v) * (1 - paso(0.86, 0.99, np.abs(x - W / 2) / (W / 2)))
    c = [[0.20, 0.10, 0.045], [0.07, 0.06, 0.05], [0.26, 0.13, 0.05], [0.10, 0.10, 0.075]][k - 1]
    guarda('Calcos', f'chorreo_{k}.png', rgba(np.array(c) * (0.75 + 0.5 * ruido(H, W, 50, 340 + k))[..., None], a * 0.92))


def grieta(k):
    L = 1024
    im = Image.new('L', (L * 2, L * 2), 0)
    d = ImageDraw.Draw(im)
    r = rng(400 + k)

    def rama(x, y, t, g, n):
        for _ in range(n):
            t += r.normal(0, 0.28)
            x2, y2 = x + math.cos(t) * 26, y + math.sin(t) * 26
            d.line([x, y, x2, y2], fill=int(150 + 105 * min(1, g / 5)), width=max(1, round(g)))
            x, y = x2, y2
            g *= 0.985
            if r.random() < 0.075 and g > 1.6:
                rama(x, y, t + r.choice([-1, 1]) * r.uniform(0.5, 1.1), g * 0.6, int(n * 0.5))
            if not (60 < x < L * 2 - 60 and 60 < y < L * 2 - 60):
                return
    if k == 1:
        rama(100, L * 1.1, 0.0, 6.5, 80)
    else:
        for t in np.linspace(0, 2 * math.pi, 7)[:-1]:
            rama(L, L, t + r.normal(0, 0.3), 5.5, 34)
    a = np.asarray(im.resize((L, L), Image.LANCZOS), np.float32) / 255
    h = 1 - borra(a, 1.2)
    guarda('Calcos', f'grieta_{k}.png', rgba([0.045, 0.040, 0.034], np.clip(a * 1.1 + borra(a, 4) * 0.5, 0, 1) * 0.92), 64)
    guarda('Calcos', f'grieta_{k}_n.jpg', normal(h, 3.0))


def rodada(k):
    H, W = 1024, 256
    y, x = np.mgrid[0:H, 0:W].astype(np.float32)
    u = (x - W / 2) / (W / 2)
    ancho = 1 - paso(0.62, 0.74, np.abs(u))
    if k == 1:
        t = np.abs(((y / 26 + np.abs(u) * 1.6) % 1) - 0.5) * 2
        dib = paso(0.28, 0.42, t) * (1 - np.exp(-((np.abs(u) - 0.18) / 0.03) ** 2)) * (1 - np.exp(-((np.abs(u) - 0.44) / 0.02) ** 2))
    else:
        dib = 0.8 + 0.2 * np.sin(x * 0.9)
    a = ancho * dib * (0.25 + 0.75 * paso(0.3, 0.8, ruido(H, W, 160, 500 + k))) * paso(0, 0.12, y / H) * (1 - paso(0.86, 1.0, y / H))
    guarda('Calcos', f'rodada_{k}.png', rgba([0.035, 0.033, 0.032], a * (0.55 if k == 1 else 0.8)), 128)


# --- Rotulos ---------------------------------------------------------------
def desgaste(h, w, sem, cuanto=0.5):
    n = ruido(h, w, 60, sem, 5) * 0.65 + ruido(h, w, 9, sem + 1, 2) * 0.35
    return 1 - paso(1 - cuanto, 1 - cuanto + 0.16, n) * 0.95


def letras(d, xy, t, f, tam, col, ancla='mm', sep=0):
    ff = ImageFont.truetype(f, tam)
    if not sep:
        d.text(xy, t, font=ff, fill=col, anchor=ancla)
        return
    w = sum(d.textlength(c, font=ff) + sep for c in t) - sep
    x = xy[0] - w / 2
    for c in t:
        d.text((x, xy[1]), c, font=ff, fill=col, anchor='lm')
        x += d.textlength(c, font=ff) + sep


def plantilla(n, w, h, dibuja, color, sem, cuanto=0.42, op=0.92):
    """Pintura a plantilla: `dibuja` pinta en blanco sobre negro."""
    im = Image.new('L', (w * 2, h * 2), 0)
    dibuja(ImageDraw.Draw(im), w * 2, h * 2)
    a = np.asarray(im.resize((w, h), Image.LANCZOS), np.float32) / 255
    bruma = borra(a, 2.5) * 0.12
    a = np.clip(a + bruma, 0, 1) * desgaste(h, w, sem, cuanto)
    c = np.array(color) * (0.86 + 0.28 * ruido(h, w, 40, sem + 5))[..., None]
    guarda('Calcos', n, rgba(c, a * op), 128)


def numero7(d, w, h):
    letras(d, (w * 0.5, h * 0.53), '7', PLA, int(h * 1.02), 255)


def nave7(d, w, h):
    letras(d, (w * 0.5, h * 0.5), 'NAVE 7', PLA, int(h * 0.82), 255, sep=int(w * 0.012))


def flecha(d, w, h):
    d.rectangle([w * 0.40, h * 0.36, w * 0.60, h * 0.97], fill=255)
    d.polygon([(w * 0.5, h * 0.03), (w * 0.93, h * 0.40), (w * 0.07, h * 0.40)], fill=255)


def carga(d, w, h):
    letras(d, (w / 2, h * 0.30), 'ZONA DE', PLA, int(h * 0.40), 255)
    letras(d, (w / 2, h * 0.72), 'CARGA', PLA, int(h * 0.56), 255)


def contenedor(cod, tipo):
    def f(d, w, h):
        letras(d, (w * 0.5, h * 0.27), cod, BAR, int(h * 0.44), 255, sep=int(w * 0.008))
        letras(d, (w * 0.80, h * 0.74), tipo, BAR, int(h * 0.36), 255, sep=int(w * 0.008))
    return f


def cinco_t(d, w, h):
    letras(d, (w * 0.5, h * 0.52), 'CARGA MÁX. 5 t', BAR, int(h * 0.92), 255, sep=int(w * 0.008))


def no_fumar_suelo(d, w, h):
    letras(d, (w / 2, h / 2), 'NO APARCAR', PLA, int(h * 0.78), 255, sep=int(w * 0.01))


def linea(n, color, sem, w=1024, h=96, cuanto=0.45):
    a = np.zeros((h, w), np.float32)
    a[int(h * 0.12):int(h * 0.88)] = 1
    a = borra(a, 1.0) * desgaste(h, w, sem, cuanto)
    u = np.linspace(0, 1, w)
    a *= (paso(0, 0.012, u) * (1 - paso(0.988, 1, u)))[None]
    c = np.array(color) * (0.8 + 0.35 * ruido(h, w, 40, sem + 3))[..., None]
    guarda('Calcos', n, rgba(c, a * 0.9), 128)


def franjas(n='franjas.png', w=1024, h=160):
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    t = ((x + y) / 160) % 1
    am = paso(0.0, 0.01, t) - paso(0.5, 0.51, t)
    c = np.array([0.72, 0.47, 0.035]) * am[..., None] + np.array([0.03, 0.03, 0.03]) * (1 - am)[..., None]
    a = desgaste(h, w, 71, 0.36)
    a[:3] = a[-3:] = 0
    guarda('Calcos', n, rgba(c * (0.82 + 0.3 * ruido(h, w, 50, 73))[..., None], a * 0.93), 128)


def senal(n, w, h, fondo, dibuja, sem, borde=(0.80, 0.80, 0.78)):
    """Chapa atornillada: opaca, con mugre, aranazos y tornillos."""
    im = Image.new('RGBA', (w * 2, h * 2), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    r = int(min(w, h) * 0.12)
    q = lambda c: tuple(int(v * 255) for v in c) + (255,)  # noqa: E731
    d.rounded_rectangle([2, 2, w * 2 - 3, h * 2 - 3], r, fill=q(borde))
    m = int(min(w, h) * 0.045)
    d.rounded_rectangle([m, m, w * 2 - m, h * 2 - m], r - m // 2, fill=q(fondo))
    dibuja(d, w * 2, h * 2)
    for x in (0.055, 0.945):
        for y in (0.5,) if w > h * 2.4 else (0.09, 0.91):
            g = min(w, h) * 0.045
            cx, cy = w * 2 * x, h * 2 * y
            d.ellipse([cx - g, cy - g, cx + g, cy + g], fill=(120, 118, 112, 255), outline=(60, 58, 54, 255), width=3)
    a = np.asarray(im.resize((w, h), Image.LANCZOS), np.float32) / 255
    s = 0.10 + 0.55 * paso(0.45, 0.95, ruido(h, w, 80, sem, 6))
    y = np.linspace(0, 1, h)[:, None]
    s = np.clip(s + 0.35 * paso(0.75, 1.0, y) * ruido(h, w, 30, sem + 2), 0, 0.85)
    ar = np.zeros((h, w), np.float32)
    rr = rng(sem + 9)
    ai = Image.new('L', (w, h), 0)
    ad = ImageDraw.Draw(ai)
    for _ in range(26):
        x0, y0, t, L = rr.uniform(0, w), rr.uniform(0, h), rr.uniform(-0.5, 0.5), rr.uniform(8, 70)
        ad.line([x0, y0, x0 + math.cos(t) * L, y0 + math.sin(t) * L], fill=int(rr.uniform(60, 190)))
    ar = np.asarray(ai, np.float32) / 255
    c = a[..., :3] * (1 - s[..., None] * 0.62) + np.array([0.16, 0.12, 0.08]) * s[..., None] * 0.42
    c = c * (1 - ar[..., None] * 0.6) + 0.55 * ar[..., None] * 0.6
    guarda('Calcos', n, np.dstack([c, a[..., 3]]), 256)


BLA, NEG, ROJ, AZU, AMA, VER = (245, 245, 240, 255), (18, 18, 18, 255), (190, 24, 24, 255), (14, 70, 140, 255), (240, 180, 8, 255), (8, 120, 66, 255)


def s_salida(d, w, h):
    letras(d, (w * 0.66, h * 0.52), 'SALIDA', BAR, int(h * 0.62), BLA)
    d.rectangle([w * 0.15, h * 0.42, w * 0.31, h * 0.60], fill=BLA)
    d.polygon([(w * 0.06, h * 0.51), (w * 0.18, h * 0.22), (w * 0.18, h * 0.80)], fill=BLA)


def s_tension(d, w, h):
    c = [(w * 0.5, h * 0.08), (w * 0.90, h * 0.66), (w * 0.10, h * 0.66)]
    d.polygon(c, fill=NEG)
    d.polygon([(w * 0.5, h * 0.145), (w * 0.845, h * 0.632), (w * 0.155, h * 0.632)], fill=AMA)
    d.polygon([(w * 0.535, h * 0.24), (w * 0.42, h * 0.46), (w * 0.50, h * 0.46), (w * 0.455, h * 0.62), (w * 0.60, h * 0.40), (w * 0.515, h * 0.40), (w * 0.58, h * 0.24)], fill=NEG)
    letras(d, (w * 0.5, h * 0.755), 'PELIGRO', BAR, int(h * 0.115), NEG)
    letras(d, (w * 0.5, h * 0.87), 'ALTA TENSIÓN', BAR, int(h * 0.105), NEG)


def s_fumar(d, w, h):
    c, R = (w * 0.5, h * 0.40), w * 0.36
    d.ellipse([c[0] - R, c[1] - R, c[0] + R, c[1] + R], outline=ROJ, width=int(R * 0.20))
    d.rectangle([c[0] - R * 0.55, c[1] - R * 0.09, c[0] + R * 0.35, c[1] + R * 0.09], fill=NEG)
    d.rectangle([c[0] + R * 0.39, c[1] - R * 0.09, c[0] + R * 0.52, c[1] + R * 0.09], fill=(200, 90, 20, 255))
    k = R * 0.62
    d.line([c[0] - k, c[1] - k, c[0] + k, c[1] + k], fill=ROJ, width=int(R * 0.18))
    letras(d, (w * 0.5, h * 0.80), 'PROHIBIDO', BAR, int(h * 0.105), NEG)
    letras(d, (w * 0.5, h * 0.90), 'FUMAR', BAR, int(h * 0.105), NEG)


def s_casco(d, w, h):
    c, R = (w * 0.5, h * 0.39), w * 0.37
    d.ellipse([c[0] - R, c[1] - R, c[0] + R, c[1] + R], fill=AZU)
    d.ellipse([c[0] - R * 0.36, c[1] - R * 0.30, c[0] + R * 0.36, c[1] + R * 0.62], fill=BLA)
    d.pieslice([c[0] - R * 0.52, c[1] - R * 0.72, c[0] + R * 0.52, c[1] + R * 0.36], 180, 360, fill=BLA)
    d.rectangle([c[0] - R * 0.60, c[1] - R * 0.21, c[0] + R * 0.60, c[1] - R * 0.10], fill=BLA)
    d.rectangle([c[0] - R * 0.50, c[1] - R * 0.10, c[0] + R * 0.50, c[1] - R * 0.02], fill=AZU)
    letras(d, (w * 0.5, h * 0.80), 'USO OBLIGATORIO', BAR, int(h * 0.088), NEG)
    letras(d, (w * 0.5, h * 0.90), 'DE CASCO', BAR, int(h * 0.10), NEG)


def s_extintor(d, w, h):
    d.rounded_rectangle([w * 0.36, h * 0.24, w * 0.60, h * 0.72], int(w * 0.07), fill=BLA)
    d.rectangle([w * 0.43, h * 0.13, w * 0.53, h * 0.26], fill=BLA)
    d.line([(w * 0.53, h * 0.16), (w * 0.72, h * 0.22), (w * 0.72, h * 0.46)], fill=BLA, width=int(w * 0.04))
    letras(d, (w * 0.5, h * 0.86), 'EXTINTOR', BAR, int(h * 0.14), BLA)


def cartel(t, tam=0.6, col=NEG):
    def f(d, w, h):
        q = int(h * tam)
        while d.textlength(t, font=ImageFont.truetype(BAR, q)) + len(t) * h * 0.02 > w * 0.84:
            q -= 2
        letras(d, (w * 0.5, h * 0.52), t, BAR, q, col, sep=int(h * 0.02))
    return f


def evacuacion():
    W, H = 768, 512
    im = Image.new('RGB', (W * 2, H * 2), (236, 234, 224))
    d = ImageDraw.Draw(im)
    s = 2
    d.rectangle([0, 0, W * s, 62 * s], fill=(8, 120, 66))
    letras(d, (W * s / 2, 32 * s), 'PLANO DE EVACUACIÓN · NAVE 7', BAR, 40 * s, (245, 245, 240))
    # planta: nave y anexo
    e = 9.6 * s
    ox, oy = 60 * s, 440 * s
    p = lambda x, y: (ox + (x + 16) * e, oy - (y - 22) * e)  # noqa: E731
    def caja(x0, y0, x1, y1, g=5, col=(30, 30, 30), f=None):
        a, b = p(x0, y1), p(x1, y0)
        d.rectangle([*a, *b], outline=col, width=g, fill=f)
    caja(-16, 22, 14, 46, 10, f=(250, 249, 242))
    caja(14, 22, 21, 46, 10, f=(244, 243, 236))
    for y in (30, 38):
        d.line([p(14, y), p(21, y)], fill=(30, 30, 30), width=6)
    caja(9.6, 27.9, 14, 46, 3, (120, 120, 120), (232, 232, 226))
    for x, y in ((2, 34.2), (6.3, 35)):
        caja(x - 0.4, y - 4.6, x + 0.4, y + 4.6, 3, (150, 150, 150), (214, 214, 208))
    for x0, y0, x1, y1 in ((-8, 22, -4, 22), (8.5, 22, 9.6, 22), (-16, 41.4, -16, 42.6), (17, 22, 18.1, 22)):
        d.line([p(x0, y0), p(x1, y1)], fill=(250, 249, 242), width=16)
        d.line([p(x0, y0), p(x1, y1)], fill=(8, 140, 70), width=7)
    for r in (((-1, 42), (-1, 26), (-6, 24.5), (-6, 20.5)), ((10.6, 40), (8.0, 38), (8.0, 25), (9.05, 20.5)), ((17.5, 34), (15.6, 30), (17.5, 26), (17.5, 20.5)), ((-10, 40), (-14, 42), (-18.6, 42))):
        q = [p(*a) for a in r]
        d.line(q, fill=(8, 140, 70), width=8, joint='curve')
        (x0, y0), (x1, y1) = q[-2:]
        t = math.atan2(y1 - y0, x1 - x0)
        d.polygon([(x1 + 16 * math.cos(t), y1 + 16 * math.sin(t)), (x1 + 15 * math.cos(t + 2.3), y1 + 15 * math.sin(t + 2.3)), (x1 + 15 * math.cos(t - 2.3), y1 + 15 * math.sin(t - 2.3))], fill=(8, 140, 70))
    x, y = p(-13.5, 31)
    d.ellipse([x - 12, y - 12, x + 12, y + 12], fill=(190, 24, 24))
    lx = 500 * s
    for i, (c, t) in enumerate((((8, 140, 70), 'Recorrido de evacuación'), ((190, 24, 24), 'Usted está aquí'), ((120, 120, 120), 'Entreplanta'))):
        yy = (150 + 44 * i) * s
        d.rectangle([lx, yy - 9 * s, lx + 26 * s, yy + 9 * s], fill=c)
        letras(d, (lx + 40 * s, yy), t, BARM, 25 * s, (30, 30, 30), 'lm')
    for i, t in enumerate(('Mantenga la calma.', 'No use la grúa.', 'Punto de reunión: patio.')):
        letras(d, (lx, (320 + 32 * i) * s), t, BARM, 24 * s, (30, 30, 30), 'lm')
    c = np.asarray(im.resize((W, H), Image.LANCZOS), np.float32) / 255
    s2 = ruido(H, W, 160, 91, 5)
    c = c * (0.72 + 0.26 * s2)[..., None] * np.array([1.0, 0.965, 0.88])
    a = np.ones((H, W), np.float32)
    guarda('Calcos', 'evacuacion.png', np.dstack([c, a]), 256)


def tablon():
    W, H = 768, 512
    im = Image.new('RGB', (W * 2, H * 2), (58, 40, 24))
    d = ImageDraw.Draw(im)
    d.rectangle([24, 24, W * 2 - 24, H * 2 - 24], fill=(120, 86, 52))
    r = rng(17)
    for i in range(11):
        w, h = [(190, 268), (240, 170), (150, 212)][int(r.integers(0, 3))]
        w, h = int(w * 1.15), int(h * 1.15)
        pa = Image.new('RGBA', (w, h), (0, 0, 0, 0))
        q = ImageDraw.Draw(pa)
        base = [(238, 236, 226), (232, 226, 200), (222, 230, 234), (240, 214, 120)][int(r.choice(4, p=[0.55, 0.2, 0.15, 0.1]))]
        q.rectangle([0, 0, w, h], fill=base + (255,))
        if r.random() < 0.6:
            letras(q, (w / 2, 26), ['TURNOS', 'AVISO', 'NORMAS', 'INVENTARIO', 'REVISIÓN'][i % 5], BAR, 34, (40, 40, 44, 255))
        for y in range(56, h - 16, 13):
            q.line([14, y, 14 + (w - 28) * r.uniform(0.5, 1.0), y], fill=(90, 92, 98, 255), width=3)
        if r.random() < 0.35:
            q.rectangle([20, h * 0.55, w - 20, h - 20], fill=(120, 130, 140, 255))
        pa = pa.rotate(r.normal(0, 3.5), expand=True, resample=Image.BICUBIC)
        x, y = int(r.uniform(50, W * 2 - w - 60)), int(r.uniform(40, H * 2 - h - 50))
        so = Image.new('RGBA', pa.size, (0, 0, 0, 0))
        so.putalpha(pa.getchannel('A').point(lambda v: v // 3))
        im.paste(so, (x + 6, y + 8), so)
        im.paste(pa, (x, y), pa)
        cx, cy = x + pa.width // 2, y + 16
        d.ellipse([cx - 9, cy - 9, cx + 9, cy + 9], fill=[(200, 30, 30), (30, 80, 170), (230, 200, 40)][int(r.integers(0, 3))])
    c = np.asarray(im.resize((W, H), Image.LANCZOS), np.float32) / 255
    c = c * (0.74 + 0.26 * ruido(H, W, 120, 92, 5))[..., None] * np.array([1.0, 0.97, 0.90])
    guarda('Calcos', 'tablon.png', np.dstack([c, np.ones((H, W), np.float32)]), 256)


# --- Balas, sangre y quemado -------------------------------------------------
def bala(n, sem, R, color_borde, color_dentro, picos, halo, astilla=0.0, chapa=False):
    L = 192
    d, t = radial(L, L)
    r = rng(sem)
    per = np.zeros_like(t)
    for k in range(3, 15):
        per += r.normal(0, 1) * np.cos(k * t + r.uniform(0, 6.28)) / k ** 0.8
    per *= picos
    if astilla:  # madera: se abre a lo largo de la veta (vertical)
        y, x = np.mgrid[0:L, 0:L].astype(np.float32)
        d = np.hypot((x - L / 2) / (L / 2) * (1 + astilla), (y - L / 2) / (L / 2))
    crater = 1 - paso(R * 0.88, R * 1.10, d + per * R)
    hueco = 1 - paso(0.075, 0.115, d + 0.02 * per)
    det = ruido(L, L, 26, sem + 1, 4)
    aro = (1 - paso(R * 1.0, R * (1.0 + halo), d + per * R * 0.6)) * 0.5 * (0.5 + 0.5 * det)
    a = np.clip(np.maximum(crater, aro), 0, 1)
    a = np.maximum(a, hueco)
    c = np.array(color_borde)[None, None] * (0.62 + 0.76 * det)[..., None]
    c = c * (1 - hueco[..., None]) + np.array(color_dentro) * hueco[..., None]
    sombra = np.exp(-((d - 0.13) / 0.05) ** 2)[..., None]
    c = c * (1 - 0.55 * sombra)
    if chapa:  # abolladura: la pintura salta en un anillo y se ve el metal
        an = np.exp(-((d + per * 0.03 - 0.20) / 0.055) ** 2)
        c = c * (1 - an[..., None]) + np.array([0.50, 0.49, 0.47]) * an[..., None] * (0.7 + 0.5 * det)[..., None]
        a = np.maximum(a, an * 0.95)
    a *= 1 - paso(0.90, 0.99, d)
    if chapa:
        h = 1 - 0.9 * np.exp(-(d / 0.24) ** 2) + 0.25 * np.exp(-((d - 0.26) / 0.06) ** 2)
    else:
        h = 1 - crater * (0.55 + 0.25 * det) * (1 - paso(0, R, d) * 0.55) - 0.5 * hueco
    guarda('Calcos', f'bala_{n}.png', rgba(c, a))
    guarda('Calcos', f'bala_{n}_n.png', normal(borra(h, 1.1), 7.0))


def bala_cristal():
    L = 384
    im = Image.new('L', (L * 2, L * 2), 0)
    d = ImageDraw.Draw(im)
    r = rng(808)
    c = L
    rayos = np.sort(r.uniform(0, 2 * math.pi, 17))
    ps = []
    for t in rayos:
        x, y, g, p = c + 10 * math.cos(t), c + 10 * math.sin(t), t, [(10, t)]
        R = r.uniform(0.35, 0.93) * L
        q = 10
        while q < R:
            q += 14
            g += r.normal(0, 0.05)
            x2, y2 = x + 14 * math.cos(g), y + 14 * math.sin(g)
            d.line([x, y, x2, y2], fill=int(235 * (1 - 0.6 * q / L)), width=2)
            x, y = x2, y2
            p.append((q, math.atan2(y - c, x - c)))
        ps.append(p)
    for R in (26, 46, 78, 120, 180):
        for i in range(len(ps)):
            if r.random() < 0.72 - R / 500:
                a, b = ps[i], ps[(i + 1) % len(ps)]
                j = int(R / 14)
                if j < len(a) and j < len(b):
                    (ra, ta), (rb, tb) = a[j], b[j]
                    d.line([c + ra * math.cos(ta), c + ra * math.sin(ta), c + rb * math.cos(tb), c + rb * math.sin(tb)], fill=200, width=2)
    a = np.asarray(im.resize((L, L), Image.LANCZOS), np.float32) / 255
    q, _ = radial(L, L)
    a = np.clip(a * 1.2 + borra(a, 3) * 0.6 + 0.75 * (1 - paso(0.03, 0.10, q)) * (0.6 + 0.4 * ruido(L, L, 8, 3)), 0, 1)
    c = np.full((L, L, 3), 0.86) * (1 - 0.9 * (1 - paso(0.018, 0.034, q)))[..., None]
    guarda('Calcos', 'bala_cristal.png', rgba(c, np.maximum(a, 1 - paso(0.018, 0.034, q))), 64)


def sangre(k):
    L = 512
    r = rng(900 + k)
    y, x = np.mgrid[0:L, 0:L].astype(np.float32)
    f = np.zeros((L, L), np.float32)
    d, _ = radial(L, L)
    c0 = (L * 0.5, L * 0.5)
    ang = r.uniform(0, 6.28)
    for i in range(170):
        t = ang + r.normal(0, 0.8 if k < 3 else 3)
        R = abs(r.normal(0, 0.24)) * L
        g = r.uniform(1.0, 5.5) * (1 + 3.2 * math.exp(-R / 45))
        px, py = c0[0] + R * math.cos(t), c0[1] + R * math.sin(t)
        e = 1 + min(R / 70, 2.6)
        dx, dy = x - px, y - py
        u, v = dx * math.cos(t) + dy * math.sin(t), -dx * math.sin(t) + dy * math.cos(t)
        f = np.maximum(f, 1 - paso(g * 0.75, g * 1.15, np.hypot(u / e, v)))
    a = np.clip(f, 0, 1) * (1 - paso(0.92, 0.99, d)) * (0.72 + 0.28 * ruido(L, L, 24, 930 + k))
    col = np.array([0.165, 0.012, 0.010]) * (0.65 + 0.7 * ruido(L, L, 60, 940 + k))[..., None]
    guarda('Calcos', f'sangre_{k}.png', rgba(col, a * 0.94), 128)


def charco_sangre():
    L = 512
    d, _ = radial(L, L)
    f = d + (ruido(L, L, 200, 950, 3) - 0.5) * 0.5
    a = 1 - paso(0.56, 0.60, f)
    col = np.array([0.12, 0.007, 0.006]) * (1.35 - 0.7 * (1 - paso(0.30, 0.58, f)))[..., None]
    guarda('Calcos', 'charco_sangre.png', rgba(col, a * 0.97 * (1 - paso(0.92, 0.99, d))), 64)


def quemado():
    L = 512
    d, t = radial(L, L)
    r = rng(960)
    per = sum(r.normal(0, 1) * np.cos(k * t + r.uniform(0, 6.28)) / k for k in range(3, 24)) * 0.07
    a = (1 - paso(0.10, 0.95, d + per + 0.35 * (ruido(L, L, 70, 961, 5) - 0.5))) ** 1.3
    guarda('Calcos', 'quemado.png', rgba([0.022, 0.020, 0.018], a * 0.95))


# --- Pantallas ----------------------------------------------------------------
def pantalla(k):
    W, H = 512, 270
    im = Image.new('RGB', (W * 2, H * 2), (4, 8, 8))
    d = ImageDraw.Draw(im)
    s = 2
    v, vv, az, am = (70, 240, 150), (24, 110, 66), (90, 190, 255), (255, 170, 50)
    r = rng(1000 + k)
    if k == 1:  # sinoptico
        letras(d, (14 * s, 16 * s), 'NAVE 7 · SINÓPTICO', MONO, 17 * s, v, 'lm')
        letras(d, (W * s - 14 * s, 16 * s), '18:42:07', MONO, 17 * s, v, 'rm')
        d.line([0, 30 * s, W * s, 30 * s], fill=vv, width=2)
        for i, (x, t, q) in enumerate(((40, 'T-01', 0.72), (150, 'T-02', 0.44), (260, 'T-03', 0.86))):
            x0, y0, x1, y1 = x * s, 70 * s, (x + 62) * s, 178 * s
            d.rounded_rectangle([x0, y0, x1, y1], 12, outline=v, width=3)
            d.rectangle([x0 + 7, y1 - 7 - (y1 - y0 - 14) * q, x1 - 7, y1 - 7], fill=vv)
            letras(d, ((x0 + x1) / 2, y0 - 12 * s), t, MONO, 15 * s, v)
            letras(d, ((x0 + x1) / 2, (y0 + y1) / 2), f'{int(q * 100)}%', MONO, 19 * s, (210, 255, 230))
            d.line([(x0 + x1) / 2, y1, (x0 + x1) / 2, 214 * s], fill=v, width=4)
        d.line([71 * s, 214 * s, 470 * s, 214 * s], fill=v, width=4)
        d.ellipse([372 * s, 190 * s, 420 * s, 238 * s], fill=(4, 8, 8), outline=v, width=4)
        d.polygon([(386 * s, 200 * s), (386 * s, 228 * s), (412 * s, 214 * s)], fill=v)
        for i, (t, q) in enumerate((('PRES', '6.2 bar'), ('TEMP', '71 °C'), ('CAUD', '118 l/m'), ('GRÚA', 'PARADA'))):
            letras(d, (366 * s, (60 + 26 * i) * s), t, MONO, 16 * s, vv if i < 3 else am, 'lm')
            letras(d, (498 * s, (60 + 26 * i) * s), q, MONO, 16 * s, v if i < 3 else am, 'rm')
        letras(d, (14 * s, 254 * s), 'F1 AYUDA  F2 ALARMAS  F3 TENDENCIAS', MONO, 13 * s, vv, 'lm')
    elif k == 2:  # tendencias
        letras(d, (14 * s, 16 * s), 'TENDENCIAS 24 H', MONO, 17 * s, az, 'lm')
        for y in range(44, 236, 32):
            d.line([44 * s, y * s, 500 * s, y * s], fill=(16, 40, 58), width=2)
            letras(d, (38 * s, y * s), str(int((236 - y) / 2)), MONO, 12 * s, (60, 120, 160), 'rm')
        for x in range(44, 501, 57):
            d.line([x * s, 44 * s, x * s, 236 * s], fill=(16, 40, 58), width=2)
        for j, c in enumerate((az, (120, 255, 190), am)):
            q = nd.gaussian_filter1d(np.cumsum(r.normal(0, 1, 230)), 3)
            q = (q - q.min()) / np.ptp(q) * 90 + 60 + 34 * j
            d.line([((44 + 2 * i) * s, (260 - y) * s) for i, y in enumerate(q)], fill=c, width=3)
        letras(d, (44 * s, 254 * s), 'L1  L2  L3', MONO, 13 * s, (60, 120, 160), 'lm')
    else:  # alarmas
        d.rectangle([0, 0, W * s, 30 * s], fill=(120, 60, 6))
        letras(d, (14 * s, 16 * s), 'ALARMAS ACTIVAS (7)', MONO, 17 * s, (255, 236, 200), 'lm')
        for i, t in enumerate(('18:41  ACCESO PATIO       FORZADO', '18:40  PORTÓN 1           ABIERTO', '18:38  CÁMARA 3           SIN SEÑAL', '18:22  FLUORESCENTE P1-3  AVERÍA', '17:57  GRÚA               BLOQUEADA', '16:03  COMPRESOR          PRES. BAJA', '09:12  PUERTA OESTE       ABIERTA')):
            y = (52 + 27 * i) * s
            if i < 3:
                d.rectangle([8 * s, y - 11 * s, (W - 8) * s, y + 11 * s], fill=(70, 34, 4))
            letras(d, (16 * s, y), t, MONO, 16 * s, am if i > 2 else (255, 214, 130), 'lm')
        letras(d, (14 * s, 254 * s), 'ENTER RECONOCER', MONO, 13 * s, (150, 90, 20), 'lm')
    a = np.asarray(im.resize((W, H), Image.LANCZOS), np.float32) / 255
    a = a + np.dstack([borra(a[..., i], 3) for i in range(3)]) * 0.35
    a *= (0.90 + 0.10 * np.sin(np.arange(H) * math.pi))[:, None, None]
    guarda('Nivel', f'pantalla{k}.jpg', a)


def ordenador():
    """La pantalla del terminal: descarga de datos."""
    W, H = 512, 320
    im = Image.new('RGB', (W * 2, H * 2), (6, 14, 20))
    d = ImageDraw.Draw(im)
    s = 2
    az = (130, 215, 255)
    d.rectangle([0, 0, W * s, 34 * s], fill=(18, 52, 74))
    letras(d, (16 * s, 18 * s), 'REGISTRO DE ENVÍOS', BAR, 24 * s, (225, 244, 255), 'lm')
    r = rng(77)
    for i in range(9):
        y = (56 + 22 * i) * s
        letras(d, (16 * s, y), f'{r.integers(1000, 9999)}-{chr(65 + i)}   {r.integers(10, 30)}/{r.integers(10, 12)}   {["RUTA NORTE", "MUELLE 4", "ALMACEN 2", "DEVUELTO"][i % 4]:<12}{r.integers(100, 980):>5} kg', MONO, 16 * s, az if i % 3 else (240, 200, 110), 'lm')
    d.rectangle([16 * s, 274 * s, (W - 16) * s, 300 * s], outline=az, width=3)
    letras(d, (W * s / 2, 287 * s), 'ACCESO RESTRINGIDO', BAR, 20 * s, az)
    a = np.asarray(im.resize((W, H), Image.LANCZOS), np.float32) / 255
    guarda('Nivel', 'pantalla_terminal.jpg', a + np.dstack([borra(a[..., i], 2.5) for i in range(3)]) * 0.25)


HAZ = {}
for i in (1, 2, 3):
    HAZ[f'aceite_{i}'] = lambda i=i: aceite(i)
    HAZ[f'suciedad_{i}'] = lambda i=i: suciedad(i)
    HAZ[f'sangre_{i}'] = lambda i=i: sangre(i)
    HAZ[f'pantalla{i}'] = lambda i=i: pantalla(i)
for i in (1, 2):
    HAZ[f'humedad_{i}'] = lambda i=i: humedad(i)
    HAZ[f'grieta_{i}'] = lambda i=i: grieta(i)
    HAZ[f'rodada_{i}'] = lambda i=i: rodada(i)
for i in (1, 2, 3, 4):
    HAZ[f'chorreo_{i}'] = lambda i=i: chorreo(i)
HAZ.update({
    'siete': lambda: plantilla('siete.png', 512, 512, numero7, (0.78, 0.76, 0.70), 21, 0.40),
    'nave7': lambda: plantilla('nave7.png', 1024, 256, nave7, (0.80, 0.78, 0.72), 22, 0.38),
    'flecha': lambda: plantilla('flecha.png', 256, 512, flecha, (0.72, 0.70, 0.64), 23, 0.52),
    'carga': lambda: plantilla('carga.png', 512, 256, carga, (0.74, 0.72, 0.65), 24, 0.38),
    'no_aparcar': lambda: plantilla('no_aparcar.png', 1024, 160, no_fumar_suelo, (0.75, 0.50, 0.06), 25, 0.34),
    'cont_1': lambda: plantilla('cont_1.png', 768, 256, contenedor('NRDU 407192 6', '22G1'), (0.86, 0.86, 0.84), 26, 0.22),
    'cont_2': lambda: plantilla('cont_2.png', 768, 256, contenedor('OSTU 118830 4', '22G1'), (0.86, 0.86, 0.84), 27, 0.24),
    'cont_3': lambda: plantilla('cont_3.png', 768, 256, contenedor('VALU 650274 1', '22G1'), (0.10, 0.10, 0.11), 28, 0.24),
    'cinco_t': lambda: plantilla('cinco_t.png', 768, 96, cinco_t, (0.82, 0.80, 0.74), 29, 0.24),
    'linea_amarilla': lambda: linea('linea_amarilla.png', (0.66, 0.43, 0.04), 51),
    'linea_blanca': lambda: linea('linea_blanca.png', (0.66, 0.65, 0.60), 54, cuanto=0.55),
    'franjas': franjas,
    's_salida': lambda: senal('s_salida.png', 512, 176, (0.03, 0.44, 0.24), s_salida, 61),
    's_tension': lambda: senal('s_tension.png', 320, 416, (0.93, 0.70, 0.06), s_tension, 62),
    's_fumar': lambda: senal('s_fumar.png', 320, 416, (0.92, 0.92, 0.89), s_fumar, 63),
    's_casco': lambda: senal('s_casco.png', 320, 416, (0.92, 0.92, 0.89), s_casco, 64),
    's_extintor': lambda: senal('s_extintor.png', 256, 320, (0.70, 0.07, 0.07), s_extintor, 65),
    's_control': lambda: senal('s_control.png', 512, 128, (0.90, 0.90, 0.87), cartel('SALA DE CONTROL', 0.62), 66),
    's_vestuario': lambda: senal('s_vestuario.png', 384, 128, (0.90, 0.90, 0.87), cartel('VESTUARIO', 0.66), 67),
    's_almacen': lambda: senal('s_almacen.png', 384, 128, (0.90, 0.90, 0.87), cartel('ALMACÉN', 0.66), 68),
    's_cuadros': lambda: senal('s_cuadros.png', 512, 128, (0.90, 0.90, 0.87), cartel('CUADROS ELÉCTRICOS', 0.56), 69),
    'evacuacion': evacuacion,
    'tablon': tablon,
    'bala_hormigon': lambda: bala('hormigon', 701, 0.40, (0.56, 0.54, 0.50), (0.05, 0.05, 0.045), 0.16, 0.55),
    'bala_yeso': lambda: bala('yeso', 702, 0.52, (0.74, 0.71, 0.65), (0.09, 0.08, 0.07), 0.20, 0.45),
    'bala_metal': lambda: bala('metal', 703, 0.12, (0.30, 0.30, 0.29), (0.006, 0.006, 0.006), 0.06, 0.4, chapa=True),
    'bala_madera': lambda: bala('madera', 704, 0.36, (0.52, 0.36, 0.20), (0.03, 0.02, 0.012), 0.22, 0.35, astilla=0.9),
    'bala_tierra': lambda: bala('tierra', 705, 0.44, (0.10, 0.085, 0.07), (0.03, 0.026, 0.022), 0.14, 0.7),
    'bala_goma': lambda: bala('goma', 706, 0.12, (0.05, 0.05, 0.05), (0.008, 0.008, 0.008), 0.05, 0.5),
    'bala_cristal': bala_cristal,
    'charco_sangre': charco_sangre,
    'quemado': quemado,
    'pantalla_terminal': ordenador,
})

if __name__ == '__main__':
    for n in sys.argv[3:] or HAZ:
        HAZ[n]()
    for c in ('Calcos',):
        d = os.path.join(S, c)
        print(c, len(os.listdir(d)), sum(os.path.getsize(os.path.join(d, f)) for f in os.listdir(d)) // 1024, 'KB')
