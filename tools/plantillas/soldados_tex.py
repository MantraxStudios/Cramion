# Texturas de los soldados (Microsoft Rocketbox, MIT): sin banderas, insignias ni nombres, con otra ropa,
# y los mapas PBR a partir de color y especular. python soldados_tex.py <carpeta Professions> <salida>
import os
import sys

import numpy as np
from PIL import Image, ImageDraw
from scipy import ndimage as nd

E, S = sys.argv[1], sys.argv[2]
os.makedirs(S, exist_ok=True)

# Zonas con insignias (pixeles de la textura de 2048).
MANGA_1_4 = [[(321, 1092), (406, 1117), (394, 1164), (311, 1140)], [(317, 1170), (364, 1176), (357, 1224), (309, 1215)], [(289, 1222), (385, 1242), (381, 1262), (286, 1242)],
             [(1667, 1107), (1715, 1096), (1728, 1142), (1679, 1154)], [(1672, 1174), (1729, 1162), (1736, 1181), (1677, 1196)],
             [(1684, 1192), (1734, 1188), (1735, 1220), (1722, 1253), (1700, 1241), (1684, 1212)], [(971, 737), (1072, 737), (1072, 762), (971, 762)]]
MANGA_3 = [[(350, 1028), (426, 1070), (406, 1111), (328, 1072)], [(341, 1104), (388, 1122), (372, 1168), (325, 1149)], [(296, 1154), (387, 1187), (380, 1208), (290, 1174)],
           [(1636, 1061), (1685, 1042), (1700, 1086), (1655, 1105)], [(1650, 1132), (1709, 1109), (1715, 1125), (1657, 1149)],
           [(1668, 1145), (1712, 1129), (1728, 1165), (1726, 1180), (1717, 1196), (1695, 1188), (1679, 1170)], [(971, 731), (1072, 731), (1072, 756), (971, 756)]]
CASCO = [[(1247, 1172), (1355, 1126), (1368, 1159), (1256, 1206)]]

RAMPAS = {
    'heroe': [(0, (13, 12, 10)), (.25, (54, 50, 37)), (.45, (94, 86, 63)), (.65, (138, 126, 97)), (.85, (180, 167, 137)), (1, (212, 203, 180))],
    'oscuro': [(0, (8, 8, 9)), (.25, (31, 32, 34)), (.45, (53, 54, 57)), (.65, (82, 82, 84)), (.85, (116, 114, 112)), (1, (156, 153, 149))],
    'verde': [(0, (9, 10, 8)), (.25, (36, 39, 31)), (.45, (61, 64, 50)), (.65, (92, 94, 76)), (.85, (128, 127, 108)), (1, (170, 166, 148))],
}


def lee(f):
    return np.asarray(Image.open(f).convert('RGB'), np.float32) / 255.0


def mascara(pol, forma, dilata=2.5):
    im = Image.new('L', (forma[1], forma[0]), 0)
    d = ImageDraw.Draw(im)
    for p in pol:
        d.polygon([tuple(q) for q in p], fill=255)
    m = nd.binary_dilation(np.asarray(im) > 0, iterations=int(dilata))
    return m


def tapa(c, pol, semilla=3):
    """Rellena las insignias con el tono del velcro de alrededor y un grano de tejido."""
    if not pol:
        return c
    m = mascara(pol, c.shape[:2])
    aro = nd.binary_dilation(m, iterations=9) & ~nd.binary_dilation(m, iterations=1)
    w = nd.gaussian_filter(aro.astype(np.float32), 14)
    f = np.stack([nd.gaussian_filter(np.where(aro, c[..., k], 0), 14) / np.maximum(w, 1e-4) for k in range(3)], -1)
    rs = np.random.RandomState(semilla)
    g = nd.gaussian_filter(rs.normal(size=c.shape[:2]).astype(np.float32), 0.8)
    g = g / g.std()
    y, x = np.mgrid[0:c.shape[0], 0:c.shape[1]]
    hilo = np.sin(y * 1.9) * 0.5 + np.sin(x * 2.1 + y * 0.4) * 0.35
    f = f * (0.92 + 0.045 * g + 0.05 * hilo)[..., None]
    a = nd.gaussian_filter(m.astype(np.float32), 0.8)[..., None]
    return c * (1 - a) + f * a


def rampa(Y, pasos):
    xs = [p[0] for p in pasos]
    return np.stack([np.interp(Y, xs, [p[1][k] / 255 for p in pasos]) for k in range(3)], -1).astype(np.float32)


def viste(c, nombre, contraste=0.8, botas=True):
    """Cambia el color de la tela y el equipo conservando su detalle; la piel no se toca."""
    mx, mn = c.max(-1), c.min(-1)
    sat = (mx - mn) / np.maximum(mx, 1e-3)
    calido = (c[..., 0] > c[..., 1]) & (c[..., 1] > c[..., 2])
    piel = np.clip((sat - 0.36) / 0.10, 0, 1) * calido
    piel = nd.gaussian_filter(nd.grey_opening(piel, size=(7, 7)), 2)
    Y = c @ np.array([0.30, 0.59, 0.11], np.float32)
    lo = nd.gaussian_filter(Y, 10)
    Y2 = np.clip(lo + (Y - lo) * contraste, 0, 1)
    n = rampa(Y2, RAMPAS[nombre])
    if not botas:  # las botas claras se quedan
        b = np.clip((sat - 0.17) / 0.06, 0, 1) * calido * np.clip((Y - 0.35) / 0.15, 0, 1)
        piel = np.maximum(piel, nd.gaussian_filter(b, 2) * 0.8)
    return c * piel[..., None] + n * (1 - piel[..., None]), piel


def guarda(x, f, lado, q):
    im = Image.fromarray((np.clip(x, 0, 1) * 255 + 0.5).astype(np.uint8))
    if im.size[0] > lado:
        im = im.resize((lado, lado * im.size[1] // im.size[0]), Image.LANCZOS)
    im.save(f, quality=q, subsampling=0 if 'normal' in f else 2)


def orm(e, piel, base, k):
    y = e.mean(-1)
    r = np.clip(base - k * y, 0.28, 0.96)
    if piel is not None:
        r = r * (1 - piel) + np.clip(0.60 - 0.55 * y, 0.32, 0.8) * piel
    return np.stack([np.ones_like(r), r, np.zeros_like(r)], -1)


def pasamontanas(c, n, ojos, tono, hasta=None):
    """Tela oscura sobre la cara salvo la franja de los ojos. ojos: (cx, cy, ax, ay) de la abertura; hasta: solo por debajo de esa fila."""
    h, w = c.shape[:2]
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    cx, cy, ax, ay = ojos
    d = (np.abs((x - cx) / ax) ** 3.2 + np.abs((y - cy) / ay) ** 3.2) ** (1 / 3.2)
    m = np.clip((d - 1.0) / 0.035, 0, 1)
    borde = np.exp(-((d - 1.07) / 0.03) ** 2)
    if hasta is not None:
        linea = hasta + 26 * ((x - cx) / 330) ** 2 - 10 * np.cos((x - cx) / 90)
        m = np.clip((y - linea) / 5, 0, 1)
        borde = np.exp(-((y - linea - 10) / 7) ** 2)
    m = nd.gaussian_filter(m, 0.8)
    m[1180:, :720] = 0  # ojos, boca y gafas van en la misma textura
    m[1500:] = 0
    borde = borde * (m > 0)
    Y = c @ np.array([0.30, 0.59, 0.11], np.float32)
    som = nd.gaussian_filter(Y, 14)
    punto = 0.5 + 0.5 * np.sin(x * 2 * np.pi / 5) * np.sin(y * 2 * np.pi / 4)
    rs = np.random.RandomState(4)
    g = nd.gaussian_filter(rs.normal(size=(h, w)).astype(np.float32), 1.0)
    t = np.array(tono, np.float32) / 255 * (0.72 + 0.55 * som / max(som[m > 0.5].mean(), 1e-3) + 0.16 * (punto - 0.5) + 0.05 * g / g.std() + 0.35 * borde)[..., None]
    c = c * (1 - m[..., None]) + t * m[..., None]
    # la tela tapa poros, labios y barba: normal suavizada mas el punto
    sua = np.stack([nd.gaussian_filter(n[..., k], 9) for k in range(3)], -1)
    dx = np.cos(x * 2 * np.pi / 5) * np.sin(y * 2 * np.pi / 4) * 0.05
    dy = np.sin(x * 2 * np.pi / 5) * np.cos(y * 2 * np.pi / 4) * 0.05
    sua[..., 0] += dx
    sua[..., 1] += dy
    n = n * (1 - m[..., None]) + sua * m[..., None]
    return c, n, m


def soldado(pre, num, sm, tela, cara=None, botas=True, lados=(2048, 1024, 1024, 1024), contraste=0.8):
    D = os.path.join(E, f'Military_Male_{num}', 'Textures')
    f = lambda n: os.path.join(D, n)  # noqa: E731
    for parte, color, lado in (('body', f'sm{sm}_body_color_acu.tga', lados[0]), ('helmet', f'sm{sm}_helmet_color_acu.tga', lados[1]), ('equipment', f'sm{sm}_equipment_color_acu.tga', lados[2]), ('head', f'sm{sm}_head_color.tga', lados[3])):
        c, n, e = lee(f(color)), lee(f(f'sm{sm}_{parte}_normal.tga')), lee(f(f'sm{sm}_{parte}_specular.tga'))
        piel = None
        if parte == 'head':
            piel = np.ones(c.shape[:2], np.float32)
            if cara:
                c, n, m = pasamontanas(c, n, **cara)
                piel = 1 - m
            o = orm(e, piel, 0.9, 0.5)
        else:
            c = tapa(c, {'body': MANGA_3 if num == '03' else MANGA_1_4, 'helmet': CASCO}.get(parte))
            c, piel = viste(c, tela, contraste, botas)
            o = orm(e, piel, 0.90, 0.95)
        v = n * 2 - 1
        v /= np.maximum(np.linalg.norm(v, axis=-1, keepdims=True), 1e-4)
        guarda(c, os.path.join(S, f'{pre}_{parte}_color.jpg'), lado, 88)
        guarda(v * 0.5 + 0.5, os.path.join(S, f'{pre}_{parte}_normal.jpg'), lado, 90)
        guarda(o, os.path.join(S, f'{pre}_{parte}_orm.jpg'), lado, 84)
    print(pre, sum(os.path.getsize(os.path.join(S, x)) for x in os.listdir(S) if x.startswith(pre + '_')) // 1024, 'KB')


D4 = os.path.join(E, 'Military_Male_04', 'Textures', 'sm005_head_normal.tga')
q = lee(D4)
print('verde bajo la nariz', q[728:745, 1000:1050, 1].mean().round(3), 'sobre el labio', q[790:800, 960:1080, 1].mean().round(3))
soldado('heroe', '01', '002', 'heroe', botas=False, lados=(2048, 1024, 1024, 2048))
soldado('enemigo1', '04', '005', 'oscuro', cara=dict(ojos=(1020, 548, 330, 96), tono=(30, 30, 32)))
soldado('enemigo2', '03', '004', 'verde', cara=dict(ojos=(1020, 548, 330, 96), tono=(44, 46, 36), hasta=690))
