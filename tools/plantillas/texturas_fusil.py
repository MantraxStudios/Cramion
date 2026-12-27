# Compone las texturas PBR del fusil (color, normal, ORM) con las mascaras de hornea.py.
# python texturas_fusil.py <carpeta de mascaras> <carpeta de salida> <prefijo> [reduce]
import os
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFont
from scipy import ndimage as nd

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ruido import fbm, paso, ruido  # noqa: E402

masc, sal, pre = sys.argv[1], sys.argv[2], sys.argv[3]
LETRA = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'CramionEditor', 'assets', 'plantillas', 'accion', 'Interfaz', 'Fuentes', 'BarlowCondensed-SemiBold.ttf')
os.makedirs(sal, exist_ok=True)
ident = np.load(os.path.join(masc, 'id.npy'))
pos = np.load(os.path.join(masc, 'pos.npy'))
nor = np.load(os.path.join(masc, 'nor.npy'))
curva = np.load(os.path.join(masc, 'curva.npy')).astype(np.float32)
ao = np.load(os.path.join(masc, 'ao.npy')).astype(np.float32)
mats = open(os.path.join(masc, 'materiales.txt')).read().split()
dens = float(open(os.path.join(masc, 'densidad.txt')).read())
L = ident.shape[0]
val = ident > 0
P = pos[val]
N = nor[val]
I = ident[val]


def lleno(x, valido=val):
    """Rellena fuera de las islas con el valor mas cercano (para que el filtrado no traiga negro)."""
    d, (iy, ix) = nd.distance_transform_edt(~valido, return_indices=True)
    return x[iy, ix]


def suaviza(m, s):
    """Desenfoque que no mezcla con el vacio de fuera de las islas."""
    w = nd.gaussian_filter(val.astype(np.float32), s)
    return np.where(val, nd.gaussian_filter(np.where(val, m, 0), s) / np.maximum(w, 1e-4), 0)


ao = suaviza(ao, 2.0)[val]
curva = suaviza(curva, 0.8)[val]
# Referencia por material: en una cara plana la mitad del hemisferio interior esta tapada.
canto = paso(0.10, 0.48, curva - np.median(curva))  # 0 plano, 1 canto vivo
cav = paso(0.0, 0.55, 1.0 - ao)
print('canto medio', canto.mean(), 'cavidad', cav.mean(), 'densidad', dens)

n1 = fbm(P, 38, 5, 1)
n2 = fbm(P, 160, 4, 2)
n3 = fbm(P, 620, 3, 3)
grano = ruido(P, 1900, 5)
roce = fbm(P, np.array([60, 900, 900], np.float32), 3, 9)      # rayas a lo ancho
roce2 = fbm(P, np.array([900, 55, 700], np.float32), 3, 11)    # rayas a lo largo
color = np.zeros((len(P), 3), np.float32)
rug = np.zeros(len(P), np.float32)
met = np.zeros(len(P), np.float32)
alt = np.zeros(len(P), np.float32)  # relieve en metros


def srgb(r, g, b):
    c = np.array([r, g, b], np.float32) / 255.0
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def pinta(m, nombre):
    return I == (mats.index(nombre) + 1) if nombre in mats else np.zeros(len(P), bool)


def mezcla(a, b, t):
    return a * (1 - t[:, None]) + b * t[:, None]


# --- Aluminio anodizado negro ---
m = pinta(None, 'Aluminio')
c = np.tile(srgb(46, 47, 50), (m.sum(), 1)) * (1 + 0.10 * n1[m] + 0.07 * n2[m])[:, None]
desg = paso(0.42, 0.72, canto[m] * (0.72 + 0.55 * n2[m] + 0.35 * n1[m]))
marca = paso(0.52, 0.60, roce2[m]) * paso(0.05, 0.35, n1[m]) * 0.35
brillo = np.clip(desg + marca * 0.4, 0, 1)
c = mezcla(c, np.tile(srgb(150, 150, 152), (m.sum(), 1)), brillo * 0.62)
polvo = np.clip(cav[m] * (0.8 + 0.6 * n1[m]), 0, 1)
c = mezcla(c, np.tile(srgb(74, 68, 58), (m.sum(), 1)), polvo * 0.30)
color[m] = c
rug[m] = np.clip(0.47 + 0.09 * n1[m] + 0.05 * n3[m] - 0.17 * brillo + 0.22 * polvo - 0.06 * paso(0.2, 0.6, n2[m]), 0.18, 0.95)
met[m] = np.clip(0.92 - 0.55 * polvo * 0.5, 0, 1)
alt[m] = 0.0000035 * grano[m] + 0.000004 * n3[m] - 0.000006 * marca

# --- Acero fosfatado ---
m = pinta(None, 'Acero')
c = np.tile(srgb(58, 57, 56), (m.sum(), 1)) * (1 + 0.12 * n1[m] + 0.08 * n2[m])[:, None]
desg = paso(0.36, 0.66, canto[m] * (0.75 + 0.6 * n2[m]))
quem = paso(0.440, 0.500, P[m][:, 1])  # la bocacha, quemada
c = mezcla(c, np.tile(srgb(176, 172, 166), (m.sum(), 1)), desg * 0.6)
c = mezcla(c, np.tile(srgb(40, 33, 28), (m.sum(), 1)), quem * 0.45)
polvo = np.clip(cav[m] * (0.8 + 0.6 * n1[m]), 0, 1)
c = mezcla(c, np.tile(srgb(70, 58, 46), (m.sum(), 1)), polvo * 0.35)
color[m] = c
rug[m] = np.clip(0.40 + 0.10 * n1[m] + 0.06 * n3[m] - 0.14 * desg + 0.2 * polvo + 0.18 * quem, 0.16, 0.95)
met[m] = 1.0 - 0.35 * polvo
alt[m] = 0.000004 * n3[m] + 0.000003 * grano[m]

# --- Polimero (arena) con textura de fundicion y zonas punteadas ---
m = pinta(None, 'Polimero')
pm = P[m]
c = np.tile(srgb(128, 113, 88), (m.sum(), 1)) * (1 + 0.07 * n1[m] + 0.05 * n2[m])[:, None]
polvo = np.clip(cav[m] * (0.85 + 0.6 * n1[m]), 0, 1)
desg = paso(0.40, 0.75, canto[m] * (0.72 + 0.55 * n2[m]))
c = mezcla(c, np.tile(srgb(160, 146, 118), (m.sum(), 1)), desg * 0.45)
c = mezcla(c, np.tile(srgb(66, 55, 42), (m.sum(), 1)), polvo * 0.55)
suc = paso(0.05, 0.55, n1[m] * 0.7 + n2[m] * 0.4) * 0.22
c = mezcla(c, np.tile(srgb(84, 72, 54), (m.sum(), 1)), suc)
color[m] = c
rug[m] = np.clip(0.60 + 0.07 * n1[m] + 0.05 * n3[m] - 0.10 * desg + 0.12 * polvo - 0.06 * suc, 0.3, 0.95)
met[m] = 0.0
# Punteado en la empunadura (lados y espalda) y en el pomo.
zona = ((pm[:, 1] < 0.004) & (pm[:, 1] > -0.085) & (pm[:, 2] < -0.050) & (pm[:, 2] > -0.120))
celda = 0.0021
u = np.where(np.abs(N[m][:, 0]) > 0.55, pm[:, 1] + pm[:, 2] * 0.27, pm[:, 0])
v = pm[:, 2]
fu = (u / celda + 0.5 * (np.floor(v / (celda * 0.87)) % 2)) % 1.0 - 0.5
fv = (v / (celda * 0.87)) % 1.0 - 0.5
punto = paso(0.40, 0.20, np.sqrt(fu ** 2 + (fv * 0.87) ** 2)) * zona
alt[m] = 0.000011 * n3[m] + 0.000008 * grano[m] + 0.00016 * punto
rug[m] += 0.10 * zona

# --- Goma ---
m = pinta(None, 'Goma')
c = np.tile(srgb(34, 34, 35), (m.sum(), 1)) * (1 + 0.12 * n1[m] + 0.1 * n2[m])[:, None]
polvo = np.clip(cav[m] + 0.35 * paso(0, 0.6, n1[m]), 0, 1)
c = mezcla(c, np.tile(srgb(86, 80, 70), (m.sum(), 1)), polvo * 0.35)
color[m] = c
rug[m] = np.clip(0.82 + 0.06 * n2[m], 0, 1)
alt[m] = 0.00001 * n3[m]

# --- Laton ---
m = pinta(None, 'Laton')
c = np.tile(srgb(205, 160, 88), (m.sum(), 1)) * (1 + 0.09 * n1[m] + 0.07 * n2[m])[:, None]
c = mezcla(c, np.tile(srgb(150, 92, 60), (m.sum(), 1)), paso(0.0410, 0.0440, P[m][:, 1] * 1.0) * 0.0)
c = mezcla(c, np.tile(srgb(92, 62, 34), (m.sum(), 1)), np.clip(cav[m] * 0.8 + 0.25 * paso(0.1, 0.6, n2[m]), 0, 1) * 0.5)
color[m] = c
rug[m] = np.clip(0.27 + 0.10 * n1[m] + 0.05 * n3[m], 0.12, 0.8)
met[m] = 1.0

# --- Marcas: pintura blanca y grabados, proyectados desde los lados ---
W, H = 1600, 700
esc = 0.00025  # metros por pixel del cartel


def cartel(lado):
    im = Image.new('L', (W, H), 0)
    d = ImageDraw.Draw(im)

    def f(t):
        return ImageFont.truetype(LETRA, t)

    def pon(y, z, texto, t, ancla='mm'):  # y, z en mm
        px = (y + 90) * MM / esc if lado > 0 else W - (y + 90) * MM / esc
        d.text((px, H / 2 - (z + 10) * MM / esc), texto, fill=255, font=f(t), anchor=ancla)
    if lado > 0:
        pon(-34, -15.5, '1', 13)
        pon(-24, -31.5, '0', 13)
    else:
        pon(68, -34, 'FA-7  CAL. 5,56 x 45', 16)
        pon(68, -41, 'SERIE 04-1187', 14)
        pon(-34, -15.0, 'AUTO', 11)
        pon(-22, -29.5, 'SEG', 11)
        pon(-46, -29.5, 'SEMI', 11)
    return np.asarray(im, np.float32) / 255.0


MM = 0.001
for lado in (1, -1):
    im = cartel(lado)
    q = (N[:, 0] * lado > 0.8) & (P[:, 1] < 0.12) & (P[:, 2] < 0.0) & (np.abs(P[:, 0]) < 0.0165) & pinta(None, 'Aluminio')
    y = P[q][:, 1] / MM
    z = P[q][:, 2] / MM
    px = (y + 90) * MM / esc if lado > 0 else W - (y + 90) * MM / esc
    py = H / 2 - (z + 10) * MM / esc
    a = nd.map_coordinates(im, [py, px], order=1, mode='constant') * (0.75 + 0.35 * n3[q]).clip(0, 1)
    color[q] = mezcla(color[q], np.tile(srgb(196, 196, 190), (q.sum(), 1)), a * 0.85)
    met[q] *= 1 - a * 0.8
    rug[q] = rug[q] * (1 - a) + 0.6 * a
    alt[q] -= 0.00004 * a

# --- Salida ---
A = np.zeros((L, L), np.float32)
A[val] = alt
A = lleno(A)
# Relieve a normal tangente (convenio OpenGL: verde hacia arriba). El eje V crece hacia arriba.
gx = nd.sobel(A, axis=1) / 8.0 * dens
gy = nd.sobel(A, axis=0) / 8.0 * dens
borde = nd.binary_erosion(val, iterations=2)
gx[~borde] = 0
gy[~borde] = 0
nz = 1.0 / np.sqrt(1 + gx * gx + gy * gy)
normal = np.stack([-gx * nz, gy * nz, nz], -1)


def guarda(x, nombre, q):
    reduce = int(sys.argv[4]) if len(sys.argv) > 4 else 1
    im = Image.fromarray((np.clip(x, 0, 1) * 255 + 0.5).astype(np.uint8))
    im.save(os.path.join(sal, nombre + '.jpg'), quality=q, subsampling=0)
    if reduce > 1:
        im.resize((L // reduce, L // reduce), Image.LANCZOS).save(os.path.join(sal, nombre + '_medio.jpg'), quality=q, subsampling=0)


C = np.zeros((L, L, 3), np.float32)
C[val] = np.clip(color, 0, 1)
C = lleno(C)
C = np.where(C <= 0.0031308, C * 12.92, 1.055 * np.power(np.maximum(C, 1e-8), 1 / 2.4) - 0.055)
guarda(C, pre + '_color', 90)
guarda(normal * 0.5 + 0.5, pre + '_normal', 92)
O = np.zeros((L, L, 3), np.float32)
O[val] = np.stack([np.clip(0.25 + 0.75 * paso(0.0, 0.85, ao), 0, 1), rug, met], -1)
guarda(lleno(O), pre + '_orm', 90)
print({f: os.path.getsize(os.path.join(sal, f)) for f in os.listdir(sal) if f.startswith(pre)})
