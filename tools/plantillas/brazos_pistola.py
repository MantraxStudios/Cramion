# Brazos con la pistola: clips y GLB. python brazos_pistola.py <obra> <texturas> <salida.glb>
import os
import pickle
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from clips_fp import *  # noqa: E402,F403

O, TX, SAL = sys.argv[1:4]
mano = Mano(os.path.join(O, 'brazo.json'))
gu, ma = (np.load(os.path.join(O, n + '.npz')) for n in ('guante', 'manga'))
pi = dict(np.load(os.path.join(O, 'pistola.npz')))
W = pickle.load(open(os.path.join(O, 'agarres.pkl'), 'rb'))['W']
ag = {**pickle.load(open(os.path.join(O, 'agarres_pistola1.pkl'), 'rb')), **pickle.load(open(os.path.join(O, 'agarres_pistola2.pkl'), 'rb'))}
# El cargador, metido en la empunadura
b = pi['CargadorP.P']
pie = b[b[:, 2] < b[:, 2].min() + 0.004]
CP = np.array([0, -0.0600 - pie[:, 1].mean(), -0.1145 - b[:, 2].min()])
pi['CargadorP.P'] = b + CP
pi['CargadorPV.P'] = pi['CargadorPV.P'] + CP
M = Montaje(mano, W, gu, ma, hombros={'d': (0.165, -0.50, -0.170), 'i': (-0.200, -0.50, -0.175)}, codos={'d': (0.55, -0.10, -0.82), 'i': (-0.62, -0.10, -0.78)})
M.arma({'arma': ((0, 0, 0), [(pi, 'Marco', 'Pistola')]), 'cargador': (CP, [(pi, 'CargadorP', 'Pistola')]), 'cerrojo': ((0, 0, 0), [(pi, 'Corredera', 'Pistola')]),
        'gatillo': ((0, 0.004, -0.020), [(pi, 'GatilloP', 'Pistola')]), 'martillo': ((0, -0.076, -0.010), [(pi, 'Martillo', 'Pistola')])},
       {'boca': (0, 0.128, 0), 'expulsion': (-0.004, 0.020, 0.014), 'mira': (0, 0.0, 0.018)})
D, I = M.br['d'], M.br['i']
Gd, ad = ag['d_pistola']
Gi, ai = ag['i_pistola']
Gc, ac = ag['i_cargador_p']  # en coordenadas del cargador
r = np.radians
abierta = {'pulgar': r(np.array([5., 10, 0, 5, 5])), 'indice': r(np.array([-4., 18, 22, 12])), 'corazon': r(np.array([0., 20, 26, 14])), 'anular': r(np.array([2., 22, 28, 15])), 'menique': r(np.array([5., 24, 28, 15]))}


def angs(a, **c):
    q = {k: v.copy() for k, v in a.items()}
    for k, v in c.items():
        q[k] = q[k] + r(np.array(v, float))
    return q


def junta_a(a):
    return np.concatenate([a[k] for k in DEDOS])


def parte_a(x):
    return {'pulgar': x[:5], **{k: x[5 + j * 4:9 + j * 4] for j, k in enumerate(DEDOS[1:])}}


def cuadro(arma, gi, a_i, disparo=0.0, atras=0.0, martillo=0.0, libres=None, a_d=None):
    return {'arma': arma, 'partes': {'gatillo': giro((1, 0, 0), -r(13) * disparo, np.array([0, 0.004, -0.020])), 'cerrojo': tr((0, -0.036 * atras, 0)), 'martillo': giro((1, 0, 0), r(38) * martillo, np.array([0, -0.076, -0.010]))},
            'libres': libres or {}, 'd': (arma @ Gd, a_d if a_d is not None else angs(ad, indice=(0, 1.5 * disparo, 6 * disparo, 4 * disparo))), 'i': (gi, a_i)}


def n(seg):
    return int(round(seg * FPS)) + 1


clips = {}
for nombre, atras in (('Reposo', 0), ('ReposoVacio', 1)):
    N_ = n(4.0)
    c = []
    for f in range(N_):
        p = 2 * np.pi * f / (N_ - 1)
        A = rt((0.0007 * np.sin(p), 0.0005 * np.sin(2 * p), 0.0014 * np.sin(p + 0.6)), (0.20 * np.sin(p + 1.2), 0.22 * np.sin(p + 2.0), 0.16 * np.sin(p)), (0, -0.45, 0))
        c.append(cuadro(A, A @ Gi, ai, atras=atras, martillo=atras))
    clips[nombre] = c
for nombre, fin in (('Disparo', 0), ('DisparoUltimo', 1)):
    ida = [0, 0.9, 1.0, 0.45, 0.0, 0.0] if fin == 0 else [0, 0.9, 1.0, 1.0, 1.0, 1.0]
    dis = [1, 1, 0.9, 0.6, 0.3, 0.0]
    golpe = [0, 1.0, 0.8, 0.4, 0.15, 0.0]
    clips[nombre] = [cuadro(*(lambda A: (A, A @ Gi, ai))(rt((0, -0.002 * golpe[f], 0), (0.8 * golpe[f], 0.3 * golpe[f], 0), (0, -0.10, -0.05))), disparo=dis[f], atras=ida[f], martillo=min(1, ida[f] + (0.3 if f else 0))) for f in range(6)]


def recarga(vacio):
    T = 2.25 if vacio else 1.85
    cen = np.array([0, -0.06, -0.05])
    a0 = np.eye(4)
    a1 = rt((-0.012, -0.040, 0.030), (17, 14, 9), cen)
    a2 = rt((-0.010, -0.036, 0.022), (14, 12, 8), cen)
    a3 = rt((-0.010, -0.038, 0.040), (18, 13, 8), cen)
    fin = [(1.02, a2), (1.10, a3, 'golpe'), (1.24, a1), (T - 0.55, a1), (T - 0.05, a0)] if not vacio else \
        [(1.02, a2), (1.10, a3, 'golpe'), (1.24, a1), (1.46, a1), (1.51, rt((-0.012, -0.045, 0.026), (12, 13, 8), cen), 'golpe'), (1.64, a1), (T - 0.50, a1), (T - 0.05, a0)]
    arma = Pista([(0, a0), (0.05, a0), (0.30, a1), (0.78, a1)] + fin)
    eje = uni(np.array([0, -0.024, -0.094]))  # por donde sale el cargador
    bol = rt((-0.170, -0.150, -0.300), (30, -24, 14))
    bajo = tr(CP + eje * 0.150) @ rt((0, 0, 0), (-9, 0, 0))
    boca = tr(CP + eje * 0.060)
    mp = Pista([(0.40, bol), (0.62, bol), (0.88, 'bajo', 'suave'), (0.98, 'boca'), (1.10, 'dentro', 'golpe')]) if False else None  # noqa: F841
    c = []
    pal = angs(abierta, pulgar=(-6, 8, 0, 0, 0))
    for f in range(n(T)):
        t = f / FPS
        A = arma(t)
        mag = Pista([(0.62, bol), (0.88, A @ bajo), (0.98, A @ boca), (1.10, A @ tr(CP), 'golpe')])(t)
        ini = tr((-0.070, -0.050, -0.070)) @ mezcla_m(Gi, tr(CP) @ Gc, 0.4)
        dentro = tr(CP) @ Gc
        k = [(0.0, A @ Gi, ai), (0.08, A @ Gi, ai), (0.26, A @ ini, abierta), (0.50, bol @ Gc, ac), (0.62, bol @ Gc, ac)]
        k2 = [(1.10, A @ dentro, ac), (1.24, A @ dentro, ac), (1.42, A @ tr((-0.050, -0.010, -0.035)) @ mezcla_m(dentro, Gi, 0.5), pal), (T - 0.28 if not vacio else T - 0.36, A @ Gi, ai)]
        if t < 0.62:
            g = Pista([(q[0], q[1]) for q in k], I.muneca)(t)
            a = parte_a(Pista([(q[0], junta_a(q[2])) for q in k])(t))
        elif t < 1.10:
            g, a = mag @ Gc, ac
        else:
            g = Pista([(q[0], q[1]) for q in k2], I.muneca)(t)
            a = parte_a(Pista([(q[0], junta_a(q[2])) for q in k2])(t))
        libres = {}
        if 0.24 <= t < 0.62:  # el vacio cae por su peso
            s = t - 0.24
            libres['cargador'] = A @ tr(eje * (0.10 * s + 4.9 * s * s)) if s < 0.12 else tr((0, 0, -(4.9 * (s - 0.12) ** 2) * 1.2 - (s - 0.12) * 0.9)) @ A @ tr(eje * (0.10 * 0.12 + 4.9 * 0.0144)) @ rt((0, 0, 0), (-60 * (s - 0.12), 0, 30 * (s - 0.12)), CP)
        elif 0.62 <= t < 1.10:
            libres['cargador'] = mag @ tr(-CP)
        at = (1.0 if t < 1.50 else 0.0) if vacio else 0.0
        sue = np.interp(t, [0.14, 0.20, 0.30, 0.42], [0, 1, 1, 0]) + (np.interp(t, [1.38, 1.46, 1.54, 1.64], [0, 1, 1, 0]) if vacio else 0)
        a_d = angs(ad, pulgar=(8 * sue, 6 * sue, 0, 10 * sue, 6 * sue), indice=(0, -16 * min(1, t / 0.2) * (t < T - 0.3), -30 * min(1, t / 0.2) * (t < T - 0.3), 0) if t < T - 0.3 else (0, -16 * (T - t) / 0.3, -30 * (T - t) / 0.3, 0))
        c.append(cuadro(A, g, a, atras=at, martillo=1.0 if vacio else 0.0, libres=libres, a_d=a_d))
    return c


clips['Recarga'] = recarga(False)
clips['RecargaVacia'] = recarga(True)
lejos = rt((0.02, -0.06, -0.30), (-52, 14, 10), np.array([0, -0.3, 0]))
casi = rt((-0.002, 0.006, 0.010), (3.0, -2, -1), np.array([0, -0.3, 0]))
sac = Pista([(0, lejos), (0.32, casi, 'frena'), (0.50, np.eye(4))])
mi = Pista([(0, tr((-0.09, -0.10, -0.06)) @ Gi), (0.14, tr((-0.07, -0.08, -0.05)) @ Gi), (0.36, Gi)], I.muneca)
di = Pista([(0, junta_a(abierta)), (0.20, junta_a(abierta)), (0.38, junta_a(ai))])
clips['Sacar'] = [cuadro(sac(f / FPS), sac(f / FPS) @ mi(f / FPS), parte_a(di(f / FPS))) for f in range(n(0.50))]
gua = Pista([(0, np.eye(4)), (0.28, lejos, 'golpe')])
clips['Guardar'] = [cuadro(gua(f / FPS), gua(f / FPS) @ mezcla_m(Gi, tr((-0.05, -0.06, -0.04)) @ Gi, suave(f / FPS / 0.26)), ai) for f in range(n(0.28))]
mats = {'Pistola': dict(pre=os.path.join(TX, 'pistola')), 'Guante': dict(pre=os.path.join(TX, 'guante')), 'Manga': dict(pre=os.path.join(TX, 'manga'))}
if __name__ == '__main__':
    M.glb(SAL, mats, clips, 'BrazosPistola', reposo=clips['Reposo'][0])
    print('cargador en', CP.round(4))
