# Texturas de la plantilla: las de Poly Haven (CC0) preparadas y las dibujadas aqui.
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); from rutas import *
import numpy as np, math, os, sys
from PIL import Image, ImageDraw, ImageFont, ImageFilter
from scipy import ndimage as nd
D = DESCARGAS + 'texturas/'; S = ASSETS + 'Texturas/'; F = LETRA
os.makedirs(S, exist_ok=True); rng = np.random.default_rng(7); que = sys.argv[1:]
def quiere(n): return not que or n in que
def lee(p, m='RGB'): return np.asarray(Image.open(p).convert(m), np.float32) / 255
def guarda(a, n, q=92):
    a = np.clip(a * 255 + 0.5, 0, 255).astype(np.uint8); Image.fromarray(a).save(S + n, **({'quality': q, 'subsampling': 0} if n.endswith('jpg') else {'optimize': True})); print(n, a.shape, os.path.getsize(S + n) // 1024, 'KB')
def normal_de(h, px_m, envolver=(True, True)):
    """mapa de normales (OpenGL) de una altura en metros"""
    m = ['wrap' if e else 'nearest' for e in envolver]; gx = nd.correlate1d(h, [-0.5, 0, 0.5], axis=1, mode=m[1]) * px_m; gy = nd.correlate1d(h, [-0.5, 0, 0.5], axis=0, mode=m[0]) * px_m; n = np.stack([-gx, gy, np.ones_like(h)], -1); return n / np.linalg.norm(n, axis=-1, keepdims=True)
def cod(n): return n * 0.5 + 0.5
def dec(a): n = a * 2 - 1; n[..., 2] = np.sqrt(np.clip(1 - n[..., 0] ** 2 - n[..., 1] ** 2, 0.02, 1)); return n
def mezcla(a, b): n = np.stack([a[..., 0] + b[..., 0], a[..., 1] + b[..., 1], a[..., 2] * b[..., 2]], -1); return n / np.linalg.norm(n, axis=-1, keepdims=True)
def gris(a): return a @ np.array([0.2126, 0.7152, 0.0722], np.float32)
def ruido(h, w, s, sem): r = np.random.default_rng(sem).standard_normal((h, w)).astype(np.float32); r = nd.gaussian_filter(r, s, mode='wrap'); return r / r.std()

if quiere('cuero'):
    n = dec(lee(D + 'leather_white/nor_gl.jpg')); r = lee(D + 'leather_white/Rough.jpg', 'L'); c = gris(lee(D + 'leather_white/Diffuse.jpg')); r = (r - r.mean()) / r.std()
    guarda(cod(n), 'Cuero_Normal.jpg', 94); guarda(np.clip(0.80 + r * 0.055, 0.45, 1), 'Cuero_Rugosidad.jpg', 90)
    # perforado: agujeros de 1.2 mm al tresbolillo cada 5 mm
    N = 2048; px = N / 0.30; yy, xx = np.mgrid[0:N, 0:N] / px; fy = 0.30 / 70; fila = np.floor(yy / fy).astype(int); dx = (xx + (fila % 2) * 0.0025) % 0.005 - 0.0025; dy = yy - (fila + 0.5) * fy; d = np.hypot(dx, dy); h = -0.0007 * (1 - np.clip((d - 0.00050) / 0.00030, 0, 1) ** 1) - 0.00008 * np.exp(-((d - 0.0009) / 0.0004) ** 2); hueco = np.clip((d - 0.00048) / 0.00016, 0, 1)
    guarda(cod(mezcla(n, normal_de(h.astype(np.float32), px))), 'CueroPerforado_Normal.jpg', 93); guarda(np.repeat((0.06 + 0.94 * hueco)[..., None], 3, 2) , 'CueroPerforado_Color.jpg', 90); guarda(np.clip(0.80 + r * 0.055, 0.45, 1) * hueco + (1 - hueco), 'CueroPerforado_Rugosidad.jpg', 90)
if quiere('telas'):
    n = dec(lee(D + 'scuba_suede/nor_gl.jpg')); c = gris(lee(D + 'scuba_suede/Diffuse.jpg')); c = c / nd.gaussian_filter(c, 60, mode='wrap'); mechas = ruido(*c.shape, (2.0, 5.0), 3) * 0.035 + ruido(*c.shape, 26, 4) * 0.03
    guarda(cod(n), 'Microfibra_Normal.jpg', 92); guarda(np.repeat(np.clip(0.80 * c + mechas, 0.4, 1)[..., None], 3, 2), 'Microfibra_Color.jpg', 90)
    n = dec(lee(D + 'dirty_carpet/nor_gl.jpg')); ao = lee(D + 'dirty_carpet/AO.jpg', 'L'); c = gris(lee(D + 'dirty_carpet/Diffuse.jpg')); c = c / nd.gaussian_filter(c, 40, mode='wrap'); guarda(cod(n), 'Alfombra_Normal.jpg', 90); guarda(np.repeat(np.clip(c * 0.72 * (0.45 + 0.55 * ao), 0, 1)[..., None], 3, 2), 'Alfombra_Color.jpg', 88)
if quiere('flanco'):
    # flanco del neumatico: 2.41 m de vuelta x 85 mm; arriba, el hombro
    W, H = 8192, 512; k = 2; mm = W / 2412.0; alt = np.zeros((H, W), np.float32)
    def fila(txt, tam, y, us, alto, fuerza=1.0, sep=0.0):
        """texto en relieve, a y mm del hombro, repetido en us (vueltas)"""
        f = ImageFont.truetype(F, int(tam / 0.72 * mm * k)); anc = [f.getlength(c) + sep * mm * k for c in txt]; w = int(sum(anc)) + 40; im = Image.new('L', (w, int(tam * mm * k * 1.8)), 0); d = ImageDraw.Draw(im); x = 20
        for c, a in zip(txt, anc): d.text((x, im.size[1] / 2), c, font=f, fill=255, anchor='lm'); x += a
        im = im.resize((w // k, im.size[1] // k), Image.LANCZOS); a = np.asarray(im, np.float32) / 255
        for u in us:
            x0 = int(u * W - a.shape[1] / 2); y0 = int(y * mm - a.shape[0] / 2); ix = np.arange(x0, x0 + a.shape[1]) % W; iy = np.arange(y0, y0 + a.shape[0]); ok = (iy >= 0) & (iy < H); alt[np.ix_(iy[ok], ix)] = np.maximum(alt[np.ix_(iy[ok], ix)], a[ok] * alto)
    esc = H / (85.0 * mm)
    # el alto de la tira son 85 mm: se dibuja en mm de verdad y se estira al final
    HH = int(85 * mm); alt = np.zeros((HH, W), np.float32); H = HH
    y, x = np.mgrid[0:H, 0:W].astype(np.float32); ymm = y / mm; umm = x / mm
    fila('CRAMION', 15.5, 33.5, (0.13, 0.63), 0.75, sep=5.0); fila('SPORT  GT', 9.5, 33.5, (0.335, 0.835), 0.65, sep=3.0)
    fila('255/35 ZR 20  (97Y)', 6.2, 50.5, (0.02, 0.52), 0.55, sep=0.8); fila('TUBELESS   RADIAL   EXTRA LOAD', 3.4, 51.0, (0.27, 0.77), 0.45, sep=0.6); fila('TREADWEAR 200   TRACTION AA   TEMPERATURE A', 2.6, 57.2, (0.16, 0.66), 0.40, sep=0.4); fila('MAX LOAD 730 KG AT 340 KPA (50 PSI) COLD', 2.6, 57.2, (0.40, 0.90), 0.40, sep=0.4)
    fila('OUTSIDE', 3.4, 20.5, (0.25, 0.75), 0.40, sep=1.0); fila('ROTATION', 3.0, 20.5, (0.48, 0.98), 0.40, sep=1.0)
    letra = alt.copy()
    # banda de estrias finas detras del nombre y dos cordones
    def banda(a, b, s=0.8): return np.clip((ymm - a) / s, 0, 1) * np.clip((b - ymm) / s, 0, 1)
    est = 0.5 + 0.5 * np.sign(np.sin(umm * 2 * np.pi / 2.01)); est = nd.gaussian_filter1d(est, 0.8, axis=1, mode='wrap'); mascara = banda(23.5, 43.5, 0.4) * np.clip(1 - nd.gaussian_filter((nd.grey_dilation(letra, size=(9, 13)) > 0.05).astype(np.float32), 1.0), 0, 1); alt += est * 0.28 * mascara
    for c, w, a in ((22.6, 0.55, 0.45), (44.6, 0.55, 0.45), (62.5, 0.9, 0.5), (12.0, 0.4, 0.3), (68.5, 0.7, 0.4)): alt += a * np.exp(-((ymm - c) / w) ** 4)
    ran = np.clip(np.cos(umm * 2 * np.pi / (2412.0 / 136)) * 6 - 4.6, 0, 1); alt += 0.45 * ran * banda(3.5, 10.8, 0.6)      # tacos del hombro
    alt = nd.gaussian_filter(alt, (0.7, 0.7), mode=('nearest', 'wrap')); grano = ruido(H, W, 0.8, 11) * 0.010 + ruido(H, W, 5, 12) * 0.012
    n = normal_de((alt + grano) / 1000, mm * 1000, (False, True)); n = Image.fromarray(np.clip(cod(n) * 255 + 0.5, 0, 255).astype(np.uint8)).resize((4096, 512), Image.LANCZOS); n.save(S + 'Flanco_Normal.jpg', quality=93, subsampling=0); r = 0.86 + ruido(H, W, 9, 13) * 0.02 - 0.12 * np.clip(letra, 0, 1); im = Image.fromarray(np.clip(r * 255, 0, 255).astype(np.uint8)).resize((W // 2, 256), Image.LANCZOS); im.save(S + 'Flanco_Rugosidad.jpg', quality=88); print('flanco', H, W, os.path.getsize(S + 'Flanco_Normal.jpg') // 1024)
if quiere('disco'):
    # disco carboceramico: grumos de fibra y surcos circulares del roce. u = vuelta, v = radio (0.128..0.208 de 0..1)
    W, H = 2048, 1024; a = ruido(H, W, (1.6, 3.2), 21) * 0.55 + ruido(H, W, (4, 9), 22) * 0.35; a = np.clip(a, -2.2, 2.2); sur = nd.gaussian_filter1d(np.random.default_rng(5).standard_normal((H, 1)), 1.0, axis=0); sur = np.repeat(sur / sur.std(), W, 1); c = 0.62 + a * 0.075 + sur * 0.02
    guarda(np.stack([c, c, c * 1.01], -1), 'Disco_Color.jpg', 90); guarda(np.clip(0.80 - a * 0.10 + sur * 0.05, 0.3, 1), 'Disco_Rugosidad.jpg', 88)
if quiere('luces'):
    # tela de las cajas de luz: el brillo se apaga hacia los bordes sin que se vea donde acaba (en la pintura, una linea limpia)
    # fondo infinito: la luz del fondo nace en el suelo y sube por la curva y la pared. v = altura (7.6 m).
    # En la junta de suelo y curva las dos valen lo mismo (UNION): no hay linea de horizonte.
    UNION = 0.62; H = 1024; z = np.clip((np.linspace(1, 0, H)[:, None] - 0.06) / 0.9, 0, 1) * 7.6; g = np.where(z < 1.0, UNION + (1 - UNION) * np.sin(np.clip(z / 1.0, 0, 1) * np.pi / 2) ** 1.0, np.exp(-((z - 1.0) / 2.3) ** 2)); g = np.clip(g, 0, 1) ** (1 / 2.2); g = np.repeat(g, 64, 1) + rng.uniform(-0.5, 0.5, (H, 64)) / 255; guarda(np.repeat(g[..., None], 3, 2), 'FondoLuz.png')
    N = 1024; y, x = np.mgrid[0:N, 0:N].astype(np.float32); r = np.hypot(x - (N - 1) / 2, y - (N - 1) / 2) / ((N - 1) / 2) * 9.8; k = np.clip((r - 3.05) / (9.8 - 3.05), 0, 1); g = UNION * (1 - (1 - k) ** 2.0) ** 1.3; g = np.clip(g, 0, 1) ** (1 / 2.2) + rng.uniform(-0.5, 0.5, (N, N)) / 255; guarda(np.repeat(g[..., None], 3, 2), 'SueloLuz.png')
if quiere('cuadro'):
    W, H = 2048, 664; k = 2; im = Image.new('RGB', (W * k, H * k), (3, 4, 6)); d = ImageDraw.Draw(im); f = lambda t: ImageFont.truetype(F, int(t * k)); gc = (150, 160, 172); bl = (232, 236, 242); rj = (235, 40, 28)
    def arco(cx, cy, r, a0, a1, w, col): d.arc([(cx - r) * k, (cy - r) * k, (cx + r) * k, (cy + r) * k], a0, a1, fill=col, width=int(w * k))
    cx, cy, r = 1024, 392, 292; arco(cx, cy, r, 150, 390, 3, (70, 76, 86)); arco(cx, cy, r, 150 + 240 * 8 / 9, 390, 9, rj)
    for i in range(46):    # de 0 a 9000; la aguja, la velocidad y la marcha las pone Instrumentos.cpp
        a = math.radians(150 + 240 * i / 45); m = i % 5 == 0; r0 = r - (30 if m else 15); c = rj if i >= 40 else (bl if m else gc); d.line([(cx + r * math.cos(a)) * k, (cy + r * math.sin(a)) * k, (cx + r0 * math.cos(a)) * k, (cy + r0 * math.sin(a)) * k], fill=c, width=int((5 if m else 2) * k))
        if m: d.text(((cx + (r - 62) * math.cos(a)) * k, (cy + (r - 62) * math.sin(a)) * k), str(i // 5), font=f(30), fill=c, anchor='mm')
    d.text((cx * k, 566 * k), 'x1000 rpm', font=f(17), fill=gc, anchor='mm'); d.text((cx * k, 470 * k), 'km/h', font=f(22), fill=gc, anchor='mm')
    # izquierda: temperaturas y neumaticos; derecha: autonomia, reparto de par y modo
    def barra(x, y, w, t, v, tx, col=bl): d.text((x * k, (y - 30) * k), t, font=f(17), fill=gc, anchor='lm'); d.text(((x + w) * k, (y - 30) * k), tx, font=f(19), fill=bl, anchor='rm'); d.rounded_rectangle([x * k, y * k, (x + w) * k, (y + 9) * k], 4 * k, fill=(34, 38, 45)); d.rounded_rectangle([x * k, y * k, (x + w * v) * k, (y + 9) * k], 4 * k, fill=col)
    for i, q in enumerate((('AGUA', 0.52, '88 °C'), ('ACEITE', 0.58, '102 °C'), ('COMBUSTIBLE', 0.74, '52 L'), ('TURBO', 0.06, '0.1 bar'))): barra(150, 170 + i * 108, 430, *q)
    x0, y0 = 1690, 350; d.rounded_rectangle([(x0 - 62) * k, (y0 - 150) * k, (x0 + 62) * k, (y0 + 150) * k], 44 * k, outline=(92, 100, 112), width=3 * k); d.rounded_rectangle([(x0 - 44) * k, (y0 - 58) * k, (x0 + 44) * k, (y0 + 62) * k], 24 * k, outline=(92, 100, 112), width=2 * k)
    for sx in (-1, 1):
        for sy, p in ((-1, '2.3'), (1, '2.1')): d.rounded_rectangle([(x0 + sx * 74 - 11) * k, (y0 + sy * 92 - 30) * k, (x0 + sx * 74 + 11) * k, (y0 + sy * 92 + 30) * k], 7 * k, fill=(74, 190, 120)); d.text(((x0 + sx * 132) * k, (y0 + sy * 92) * k), p, font=f(25), fill=bl, anchor='mm')
    d.text((x0 * k, 556 * k), 'PRESIÓN  bar', font=f(17), fill=gc, anchor='mm'); d.text((150 * k, 92 * k), 'SPORT', font=f(27), fill=rj, anchor='lm'); d.text((1898 * k, 92 * k), '14 °C', font=f(22), fill=gc, anchor='rm'); im = im.resize((W, H), Image.LANCZOS); im.save(S + 'Cuadro.png', optimize=True); print('cuadro', os.path.getsize(S + 'Cuadro.png') // 1024)

if quiere('carretera'):
    def lin(a): return np.clip(a, 0, 1) ** 2.2
    def srgb(a): return np.clip(a, 0, 1) ** (1 / 2.2)
    def lee2k(p, m='RGB'): return np.asarray(Image.open(p).convert(m).resize((2048, 2048), Image.LANCZOS), np.float32) / 255
    # asfalto con anos de sol: el de la foto es casi negro (recien echado); el arido asoma y aclara
    c = lin(lee2k(D + 'asphalt_track/Diffuse.jpg')); g = gris(c); g = g / nd.gaussian_filter(g, 90, mode='wrap'); al = lee2k(D + 'asphalt_track/Displacement.' + ('jpg' if os.path.exists(D + 'asphalt_track/Displacement.jpg') else 'png'), 'L'); al = (al - al.mean()) / al.std(); ao = lee2k(D + 'asphalt_track/AO.jpg', 'L')
    v = 0.118 * (0.45 + 0.55 * np.clip(g, 0.2, 3.0)) * (1 + 0.10 * np.clip(al, -2, 2)) * (0.55 + 0.45 * ao); v = v * 0.118 / v.mean(); guarda(srgb(v[..., None] * np.array([1.03, 1.0, 0.955])), 'Asfalto_Color.jpg', 90)
    n = Image.open(D + 'asphalt_track/nor_gl.jpg').convert('RGB').resize((2048, 2048), Image.LANCZOS); n.save(S + 'Asfalto_Normal.jpg', quality=91, subsampling=0); r = lee2k(D + 'asphalt_track/Rough.jpg', 'L'); guarda(np.clip(0.88 + (r - r.mean()) * 0.5, 0.55, 1), 'Asfalto_Rugosidad.jpg', 85)
    for o, d, m, v_ in (('stone_wall', 'Piedra', 0.26, 0.42), ('concrete_floor_worn_001', 'Hormigon', 0.30, 0.8)):    # m: reflectancia media; v_: cuanto color queda
        c = lin(lee2k(D + o + '/Diffuse.jpg')); c = c * (0.6 + 0.4 * lee2k(D + o + '/AO.jpg', 'L'))[..., None]; c = gris(c)[..., None] * (1 - v_) + c * v_; c = c * m / gris(c).mean(); guarda(srgb(c), d + '_Color.jpg', 88); Image.open(D + o + '/nor_gl.jpg').convert('RGB').save(S + d + '_Normal.jpg', quality=90, subsampling=0); r = lee2k(D + o + '/Rough.jpg', 'L'); guarda(np.clip(r, 0.3, 1), d + '_Rugosidad.jpg', 84)
    # panel de curva: chevron blanco sobre azul, hacia la derecha
    k = 4; W = 512; im = Image.new('RGB', (W * k, W * k), (236, 238, 236)); d = ImageDraw.Draw(im); d.rounded_rectangle([14 * k, 14 * k, 498 * k, 498 * k], 26 * k, fill=(14, 62, 138)); d.polygon([(130 * k, 80 * k), (262 * k, 80 * k), (400 * k, 256 * k), (262 * k, 432 * k), (130 * k, 432 * k), (268 * k, 256 * k)], fill=(238, 240, 238)); im.resize((W, W), Image.LANCZOS).save(S + 'PanelCurva.png', optimize=True)
