# Brazos con el fusil: clips y GLB. python brazos4.py <carpeta de obra> <carpeta de texturas> <salida.glb>
import os
import pickle
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from clips_fp import *  # noqa: E402,F403

O, TX, SAL = sys.argv[1:4]
mano = Mano(os.path.join(O, 'brazo.json'))
gu, ma, fu = (np.load(os.path.join(O, n + '.npz')) for n in ('guante', 'manga', 'fusil'))
d = pickle.load(open(os.path.join(O, 'agarres.pkl'), 'rb'))
ag = d['res']
M = Montaje(mano, d['W'], gu, ma, hombros={'d': (0.115, -0.36, -0.150), 'i': (-0.225, -0.200, -0.165)}, codos={'d': (0.62, -0.15, -0.78), 'i': (-0.50, -0.05, -0.86)})
MM = 0.001
CG = np.array([0, 69, -40]) * MM
M.arma({'arma': ((0, 0, 0), [(fu, 'Cuerpo', 'Fusil'), (fu, 'Vidrio', 'Vidrio'), (fu, 'Reticula', 'Reticula')]),
        'cargador': (CG, [(fu, 'Cargador', 'Fusil')]), 'cerrojo': (np.array([0, 50, 2]) * MM, [(fu, 'Cerrojo', 'Fusil')]),
        'gatillo': (np.array([0, 5, -33]) * MM, [(fu, 'Gatillo', 'Fusil')]), 'tirador': (np.array([0, -76, 17]) * MM, [(fu, 'Tirador', 'Fusil')])},
       {'boca': (0, 0.500, 0), 'expulsion': (0.019, 0.057, 0.003), 'mira': (0, 0.045, 0.072)})
D, I = M.br['d'], M.br['i']
Gd, ad = ag['d_empunadura']
Gi, ai = ag['i_asa']
Gc, ac = ag['i_cargador']
r = np.radians
ATRAS = tr((0, -0.060, 0))


def angs(a, **cambios):
    b = {k: v.copy() for k, v in a.items()}
    for k, v in cambios.items():
        b[k] = b[k] + r(np.array(v, float))
    return b


def junta_a(a):
    return np.concatenate([a[k] for k in DEDOS])


def parte_a(x):
    return {'pulgar': x[:5], **{k: x[5 + j * 4:9 + j * 4] for j, k in enumerate(DEDOS[1:])}}


abierta = {'pulgar': r(np.array([5., 10, 0, 5, 5])), 'indice': r(np.array([-4., 18, 22, 12])), 'corazon': r(np.array([0., 20, 26, 14])), 'anular': r(np.array([2., 22, 28, 15])), 'menique': r(np.array([5., 24, 28, 15]))}


def gatillo(p):
    """p 0..1: el gatillo gira sobre su eje y el indice cierra."""
    c = np.array([0, 5, -33]) * MM
    return giro((1, 0, 0), -r(11) * p, c)


def cuadro(arma, gi, a_i, disparo=0.0, cerrojo=0.0, extra=None, libres=None, gd=None, a_d=None):
    return {'arma': arma, 'partes': {'gatillo': gatillo(disparo), 'cerrojo': tr((0, -0.060 * cerrojo, 0)), **(extra or {})}, 'libres': libres or {},
            'd': (gd if gd is not None else arma @ Gd, a_d if a_d is not None else angs(ad, indice=(0, 1.5 * disparo, 5 * disparo, 3 * disparo))), 'i': (gi, a_i)}


def n(seg):
    return int(round(seg * FPS)) + 1


clips = {}
# --- Reposo: respiracion leve, cierra en bucle ---
for nombre, atras in (('Reposo', 0), ('ReposoVacio', 1)):
    N_ = n(4.0)
    c = []
    for f in range(N_):
        p = 2 * np.pi * f / (N_ - 1)
        A = rt((0.0006 * np.sin(p), 0.0004 * np.sin(2 * p), 0.0013 * np.sin(p + 0.6)), (0.22 * np.sin(p + 1.2), 0.18 * np.sin(p + 2.0), 0.14 * np.sin(p)), (0, -0.25, 0))
        toque = np.exp(-((f / FPS - 2.6) / 0.16) ** 2) * 6
        c.append(cuadro(A, A @ Gi, angs(ai, indice=(0, -toque * 0.6, -toque, 0)), cerrojo=atras))
    clips[nombre] = c
# --- Disparo: el cerrojo va y vuelve; el retroceso del conjunto lo pone el script ---
for nombre, fin in (('Disparo', 0), ('DisparoUltimo', 1)):
    ida = [0, 0.75, 1.0, 0.35, 0.0, 0.0] if fin == 0 else [0, 0.75, 1.0, 1.0, 1.0, 1.0]
    dis = [1, 1, 0.9, 0.6, 0.3, 0.0]
    golpe = [0, 1.0, 0.75, 0.35, 0.12, 0.0]
    c = []
    for f in range(6):
        A = rt((0, -0.0025 * golpe[f], 0.0006 * golpe[f]), (0.35 * golpe[f], 0.5 * golpe[f], 0), (0, -0.25, 0))
        c.append(cuadro(A, A @ Gi, ai, disparo=dis[f], cerrojo=ida[f]))
    clips[nombre] = c


# --- Recargas ---
def recarga(vacio):
    T = 2.85 if vacio else 2.30
    cen = np.array([0, -0.02, -0.03])
    a0, a1 = np.eye(4), rt((-0.030, -0.030, 0.034), (13, 27, 5), cen)
    a2 = rt((-0.026, -0.024, 0.022), (10, 23, 4), cen)
    a3 = rt((-0.024, -0.026, 0.042), (15, 24, 4), cen)   # golpe al meter el cargador
    fin = [(1.50, a2), (1.60, a3, 'golpe'), (1.76, a1), (T - 0.62, a1), (T - 0.08, a0)] if not vacio else \
        [(1.50, a2), (1.60, a3, 'golpe'), (1.76, a1), (1.98, a1), (2.04, rt((-0.028, -0.036, 0.030), (11, 25, 3), cen), 'golpe'), (2.18, a1), (T - 0.60, a1), (T - 0.08, a0)]
    arma = Pista([(0, a0), (0.06, a0), (0.40, a1), (0.52, a1), (0.60, rt((-0.031, -0.030, 0.026), (11, 28, 5), cen), 'golpe'), (0.78, a1), (1.20, a2)] + fin)
    # Bolsillo del chaleco: fuera de cuadro, abajo a la izquierda
    baja = tr((0, 0.004, -0.150))
    bol = rt((-0.200, -0.190, -0.260), (38, -30, 12), np.array([0, 0.1, -0.12]))
    mete = tr((0, 0.004, -0.115)) @ rt((0, 0, 0), (-7, 0, 0), CG)
    alza = tr((0, 0.0, -0.034))
    # La mano, relativa al arma ('a') o al modelo ('m')
    k = [(0.0, 'a', Gi, ai), (0.08, 'a', Gi, ai), (0.24, 'a', tr((-0.045, -0.075, -0.060)) @ mezcla_m(Gi, Gc, 0.45), abierta), (0.42, 'a', Gc, ac), (0.54, 'a', Gc, ac), (0.70, 'a', baja @ Gc, ac),
         (0.98, 'm', bol @ Gc, ac), (1.12, 'm', bol @ Gc, ac), (1.40, 'a', mete @ Gc, ac), (1.49, 'a', alza @ Gc, ac), (1.60, 'a', Gc, ac)]
    # Tras soltar, la palma da un golpe al culote y vuelve
    if vacio:
        ap = angs(abierta, pulgar=(-6, 8, 0, 0, 0))
        k += [(1.70, 'a', Gc, ac), (1.92, 'a', tr((-0.012, -0.012, 0.050)) @ Gc, ap), (2.02, 'a', tr((0.002, -0.004, 0.056)) @ Gc, ap), (2.10, 'a', tr((-0.004, -0.004, 0.054)) @ Gc, ap),
              (2.32, 'a', tr((-0.040, -0.060, -0.035)) @ mezcla_m(Gc, Gi, 0.55), abierta), (2.56, 'a', Gi, ai)]
    else:
        k += [(1.70, 'a', Gc, ac), (1.86, 'a', tr((-0.040, -0.050, -0.045)) @ mezcla_m(Gc, Gi, 0.5), abierta), (2.08, 'a', Gi, ai)]

    c = []
    N_ = n(T)
    pd = np.append(I.muneca, 1)
    for f in range(N_):
        t = f / FPS
        A = arma(t)
        # interpola en el espacio del modelo, con las claves relativas al arma puestas ya en su sitio
        esp = [(kk[0], (A @ kk[2]) if kk[1] == 'a' else kk[2]) for kk in k]
        g = Pista(esp, I.muneca)(t)
        a = parte_a(Pista([(kk[0], junta_a(kk[3])) for kk in k])(t))
        libres = {}
        ret = np.interp(t, [0.44, 0.50, 0.58, 0.66], [0, 1, 1, 0])  # el indice suelta el cargador
        if 0.54 < t < 1.60:
            libres['cargador'] = g @ np.linalg.inv(Gc)
        cer = 0.0
        if vacio:
            cer = 1.0 if t < 2.02 else 0.0
        a_d = angs(ad, indice=(0, -14 * ret, -46 * ret, -8 * ret))
        c.append(cuadro(A, g, a, cerrojo=cer, libres=libres, a_d=a_d))
    return c


clips['Recarga'] = recarga(False)
clips['RecargaVacia'] = recarga(True)
# --- Sacar y guardar ---
lejos = rt((0.05, -0.10, -0.34), (-48, 32, 18), np.array([0, -0.2, 0]))
casi = rt((-0.004, 0.004, 0.012), (3.5, -4, -1), np.array([0, -0.2, 0]))
sac = Pista([(0, lejos), (0.40, casi, 'frena'), (0.62, np.eye(4))])
mi = Pista([(0, tr((-0.10, -0.12, -0.10)) @ Gi), (0.16, tr((-0.08, -0.10, -0.08)) @ Gi), (0.44, Gi)], I.muneca)
di = Pista([(0, junta_a(abierta)), (0.24, junta_a(abierta)), (0.46, junta_a(ai))])
clips['Sacar'] = [cuadro(sac(f / FPS), sac(f / FPS) @ mi(f / FPS), parte_a(di(f / FPS))) for f in range(n(0.62))]
gua = Pista([(0, np.eye(4)), (0.32, lejos, 'golpe')])
clips['Guardar'] = [cuadro(gua(f / FPS), gua(f / FPS) @ mezcla_m(Gi, tr((-0.05, -0.06, -0.05)) @ Gi, suave(f / FPS / 0.3)), ai) for f in range(n(0.32))]

mats = {'Fusil': dict(pre=os.path.join(TX, 'fusil')), 'Guante': dict(pre=os.path.join(TX, 'guante')), 'Manga': dict(pre=os.path.join(TX, 'manga')),
        'Vidrio': dict(color=(0.30, 0.42, 0.46, 0.035), rug=0.35, alfa='BLEND'), 'Reticula': dict(color=(1, 0.05, 0.02, 1), rug=0.6, emision=(6.0, 0.30, 0.08))}
if __name__ == '__main__':
    M.glb(SAL, mats, clips, 'BrazosFusil', reposo=clips['Reposo'][0])
    pickle.dump({k: [M.pose(q) for q in v] for k, v in clips.items()}, open(os.path.join(O, 'poses_fusil.pkl'), 'wb'))
