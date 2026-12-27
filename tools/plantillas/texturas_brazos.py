# Texturas PBR del guante y de la manga en primera persona a partir de las mascaras de hornea.py.
# python texturas_brazos.py <carpeta de obra> <salida>
import os
import sys

import numpy as np
from PIL import Image
from scipy import ndimage as nd

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from manoguante import Mano, guante, uni  # noqa: E402
from ruido import fbm, paso, ruido  # noqa: E402

O, S = sys.argv[1], sys.argv[2]
os.makedirs(S, exist_ok=True)
mano = Mano(os.path.join(O, 'brazo.json'))


def srgb(r, g, b):
    c = np.array([r, g, b], np.float32) / 255.0
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def mezcla(a, b, t):
    return a * (1 - t[:, None]) + np.asarray(b, np.float32) * t[:, None]


def carga(carpeta):
    c = os.path.join(O, carpeta)
    q = {k: np.load(os.path.join(c, k + '.npy')) for k in ('id', 'pos', 'nor', 'curva', 'ao')}
    q['dens'] = float(open(os.path.join(c, 'densidad.txt')).read())
    q['val'] = q['id'] > 0
    return q


def lleno(x, val):
    iy, ix = nd.distance_transform_edt(~val, return_distances=False, return_indices=True)
    return x[iy, ix]


def suaviza(m, val, s, modo='nearest'):
    w = nd.gaussian_filter(val.astype(np.float32), s, mode=modo)
    return np.where(val, nd.gaussian_filter(np.where(val, m, 0).astype(np.float32), s, mode=modo) / np.maximum(w, 1e-4), 0)


def salida(pre, val, color, alto, ao, rug, met, dx, dy, q=(88, 90, 88), modo='nearest'):
    L = val.shape[0]
    C = np.zeros((L, L, 3), np.float32)
    C[val] = np.clip(color, 0, 1)
    C = lleno(C, val)
    C = np.where(C <= 0.0031308, C * 12.92, 1.055 * np.power(np.maximum(C, 1e-8), 1 / 2.4) - 0.055)
    A = np.zeros((L, L), np.float32)
    A[val] = alto
    A = lleno(A, val)
    gx = nd.sobel(A, axis=1, mode=modo) / 8.0 * dx
    gy = nd.sobel(A, axis=0, mode=modo) / 8.0 * dy
    if not val.all():
        b = nd.binary_erosion(val, iterations=2)
        gx[~b] = 0
        gy[~b] = 0
    nz = 1.0 / np.sqrt(1 + gx * gx + gy * gy)
    Nn = np.stack([-gx * nz, gy * nz, nz], -1) * 0.5 + 0.5
    R = np.zeros((L, L, 3), np.float32)
    R[val] = np.stack([ao, np.clip(rug, 0.05, 1), met], -1)
    R = lleno(R, val)
    for x, n, k in ((C, 'color', q[0]), (Nn, 'normal', q[1]), (R, 'orm', q[2])):
        f = os.path.join(S, f'{pre}_{n}.jpg')
        Image.fromarray((np.clip(x, 0, 1) * 255 + 0.5).astype(np.uint8)).save(f, quality=k, subsampling=0 if n == 'normal' else 2)
        print(f, os.path.getsize(f) // 1024, 'KB')


# --- Guante ---
m = carga('masc_guante')
v = m['val']
P = m['pos'][v].astype(np.float32)
N = uni(m['nor'][v]).astype(np.float32)
f = guante(mano, P.astype(np.float64), N.astype(np.float64))
f = {k: x.astype(np.float32) for k, x in f.items()}
ao = suaviza(m['ao'], v, 1.5)[v]
cu = suaviza(m['curva'], v, 1.0)[v]
canto = paso(0.05, 0.35, cu - np.median(cu))
n1, n2, n3 = fbm(P, 45, 4, 1), fbm(P, 190, 3, 2), fbm(P, 800, 2, 3)
cav = np.clip(1 - ao, 0, 1)
en = f['en_dedo'] > 0.5
u = np.where(en, f['arco'], f['h_t'])
w = np.where(en, f['av'], f['h_l'])
# punto de la tela elastica del dorso
p = 2 * np.pi / 0.95
tela = np.sin(u * p) * np.sin(w * p) * 0.5 + 0.35 * np.sin((u + w) * p * 0.5)
# palma de ante con grano
ante = 0.6 * n3 + 0.5 * ruido(P, 1700, 8)
pal, pro, cos, pun, ref, cor, rib = (f[k] for k in ('palma', 'prot', 'costura', 'puntada', 'refuerzo', 'correa', 'ribete'))
pal = np.maximum(pal, ref)
color = np.tile(srgb(84, 76, 62), (len(P), 1)) * (1 + 0.10 * n1 + 0.06 * n2 + 0.10 * tela)[:, None]
color = mezcla(color, srgb(66, 57, 46), pal)
color *= (1 + pal * (0.10 * ante + 0.05 * n1))[:, None]
goma = np.clip(pro, 0, 1)
color = mezcla(color, srgb(40, 39, 38), goma)
color = mezcla(color, srgb(46, 43, 38), np.clip(cor, 0, 1))
color = mezcla(color, srgb(58, 53, 45), np.clip(rib, 0, 1) * 0.8)
color = mezcla(color, srgb(46, 40, 33), np.clip(cos, 0, 1) * 0.55 * (1 - goma))
color = mezcla(color, srgb(122, 110, 88), np.clip(pun, 0, 1) * 0.55 * (1 - goma) * (1 - cor))
# desgaste: yemas y nudillos claros, polvo en los huecos
usado = np.clip(ref * 0.5 + pal * paso(0.1, 0.6, n1) * 0.35, 0, 1)
color = mezcla(color, srgb(104, 92, 74), usado * 0.35)
polvo = np.clip(cav * 1.1 * (0.7 + 0.6 * n1), 0, 1)
color = mezcla(color, srgb(50, 43, 34), polvo * 0.42 * (1 - goma))
color = mezcla(color, srgb(104, 97, 84), np.clip(goma * (paso(0.05, 0.6, n2) * 0.16 + canto * 0.18), 0, 1))
rug = 0.86 + 0.05 * n1
rug = rug * (1 - goma) + goma * (0.56 + 0.08 * n2 + 0.05 * n3)
rug = rug * (1 - usado * 0.18)
micro = tela * 0.000030 * (1 - pal) * (1 - goma) * (1 - cor) + ante * 0.000022 * pal * (1 - goma) + n3 * 0.000008 * goma
trama = np.sin(f['h_t'] * 2 * np.pi / 1.5) * np.sin(f['h_l'] * 2 * np.pi / 1.1) * 0.00005 * cor
nerv = np.sin(f['h_t'] * 2 * np.pi / 2.6) * 0.00010 * rib
salida('guante', v, color, f['alto'] * 0.55 + micro + trama + nerv + pun * 0.00008, np.clip(0.2 + 0.8 * paso(0, 0.9, ao), 0, 1), rug, np.zeros(len(P)), m['dens'], m['dens'])

# --- Manga: el UV es el propio patron (u alrededor, v a lo largo desde el puno) ---
m = carga('masc_manga')
v = m['val']
L = v.shape[0]
fila, colu = np.mgrid[0:L, 0:L]
U = ((colu + 0.5) / L)[v].astype(np.float32)
V = (1 - (fila + 0.5) / L)[v].astype(np.float32)
largo = 0.345 * 1000
P = m['pos'][v].astype(np.float32)
ao = suaviza(m['ao'], v, 3, 'wrap')[v]
cu = suaviza(m['curva'], v, 4, 'wrap')[v]
lomo = paso(0.02, 0.22, cu - np.median(cu))
hondo = np.clip((np.median(ao) - ao) * 2.2, 0, 1)
circ = 300.0
x, y = U * circ, V * largo
n1, n2, n3 = fbm(P, 30, 4, 21), fbm(P, 150, 3, 22), fbm(P, 700, 2, 23)
hilo = 2 * np.pi * np.round(circ / 0.62) / circ
hv = 2 * np.pi / 0.62
urd = np.cos(x * hilo)
tra = np.cos(y * hv)
damero = np.sign(np.sin(x * hilo / 2) * np.sin(y * hv / 2))
trama = np.where(damero > 0, np.abs(urd), np.abs(tra))
paso_r = circ / np.round(circ / 5.4)
rip = np.maximum(paso(0.42, 0.30, np.abs((x / paso_r) % 1 - 0.5) * 0 + np.minimum((x % paso_r), paso_r - (x % paso_r))), paso(0.42, 0.30, np.minimum(y % 5.4, 5.4 - y % 5.4)))
color = np.tile(srgb(104, 100, 80), (len(U), 1)) * (1 + 0.09 * n1 + 0.05 * n2 + 0.04 * n3 + 0.07 * (trama - 0.6) + 0.06 * rip)[:, None]
alto = trama * 0.000016 + rip * 0.000028
# hacia donde mira el codo en U
dir_c = np.array([0.35, -1.0, 0.0])
ref = uni(np.cross(uni(mano.codo - mano.muneca), mano.dorso))
d = uni(mano.codo - mano.muneca)
xx = uni(ref - d * np.dot(ref, d))
yy = np.cross(d, xx)
uc = (np.arctan2(dir_c @ yy, dir_c @ xx) / (2 * np.pi)) % 1


def sd_rect(cu_, cv, au, av, r):
    dx = (U - cu_ + 0.5) % 1 - 0.5
    qx = np.abs(dx * circ) - au + r
    qy = np.abs((V - cv) * largo) - av + r
    return np.minimum(np.maximum(qx, qy), 0) + np.hypot(np.maximum(qx, 0), np.maximum(qy, 0)) - r


def pespunte(sd, a, largo_p=3.0, fase=None):
    fase = (x + y) if fase is None else fase
    linea = np.exp(-((sd - a) / 0.32) ** 2)
    return linea, linea * (np.sin(fase * 2 * np.pi / largo_p) > -0.35)


hilos = np.zeros(len(U), np.float32)
surcos = np.zeros(len(U), np.float32)
# codera de tejido fuerte
sd = sd_rect(uc, 0.66, 52, 62, 16)
cod = paso(0.5, -0.3, sd)
cor = np.sin(x * 2 * np.pi / 1.05) * np.sin(y * 2 * np.pi / 1.05)
color = mezcla(color, srgb(84, 80, 64) * 1.0, cod * 0.85)
color *= (1 + cod * 0.10 * cor)[:, None]
alto = alto * (1 - cod) + cod * (0.00055 + cor * 0.00004)
for a in (-2.2, -8.0):
    li, pu = pespunte(sd, a)
    hilos = np.maximum(hilos, pu)
    surcos = np.maximum(surcos, li)
# costura larga por debajo del brazo
us = (uc + 0.42) % 1
dx = ((U - us + 0.5) % 1 - 0.5) * circ
cos = paso(5.4, 4.6, np.abs(dx))
alto += cos * 0.0005
for a in (-3.6, 3.6):
    li, pu = pespunte(dx, a, fase=y)
    hilos = np.maximum(hilos, pu)
    surcos = np.maximum(surcos, li)
# dobladillo del puno
hem = paso(13.6, 13.0, y)
alto += hem * 0.0004
for a in (2.4, 11.0):
    li, pu = pespunte(y, a, fase=x)
    hilos = np.maximum(hilos, pu)
    surcos = np.maximum(surcos, li)
# trabilla con velcro en el puno
sd = sd_rect((uc + 0.62) % 1, 0.055, 27, 11, 4)
tab = paso(0.4, -0.3, sd)
color = mezcla(color, srgb(92, 88, 70), tab)
alto += tab * 0.0008
for a in (-1.8,):
    li, pu = pespunte(sd, a)
    hilos = np.maximum(hilos, pu)
    surcos = np.maximum(surcos, li)
alto = alto - surcos * 0.00022 + hilos * 0.00026
color = mezcla(color, srgb(62, 58, 46), surcos * 0.35)
color = mezcla(color, srgb(132, 126, 104), hilos * 0.6)
# uso: lomos de los pliegues aclarados, huecos sucios, polvo en puno y codo
color = mezcla(color, srgb(138, 132, 110), np.clip(lomo * (0.55 + 0.5 * n2), 0, 1) * 0.30)
color = mezcla(color, srgb(66, 60, 46), np.clip(hondo * 0.9, 0, 1) * 0.55)
suc = np.clip(paso(60, 0, y) * (0.5 + 0.7 * n1) + cod * paso(-0.1, 0.6, n1) * 0.6 + paso(0.25, 0.7, n1) * 0.35, 0, 1)
color = mezcla(color, srgb(92, 78, 56), suc * 0.42)
manchas = paso(0.32, 0.55, fbm(P, 60, 3, 31))
color = mezcla(color, srgb(58, 50, 38), manchas * 0.28)
rug = 0.90 + 0.05 * n1 - 0.05 * lomo
salida('manga', v, color, alto, np.clip(0.25 + 0.75 * paso(0, 0.95, ao), 0, 1), rug, np.zeros(len(U)), L / (circ / 1000), L / (largo / 1000), q=(84, 86, 80))
