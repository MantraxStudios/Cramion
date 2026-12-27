# Agarres de la pistola: derecha en la empunadura, izquierda de apoyo sobre la derecha y cargador. python pistola_agarres.py <obra>
import os
import pickle
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from agarre import *  # noqa: E402,F403

O = sys.argv[1]
mano = Mano(os.path.join(O, 'brazo.json'))
gu, pi = np.load(os.path.join(O, 'guante.npz')), np.load(os.path.join(O, 'pistola.npz'))
P, N, F = gu['Guante.P'].astype(float), gu['Guante.N'].astype(float), gu['Guante.I']
W = pickle.load(open(os.path.join(O, 'agarres.pkl'), 'rb'))['W']
D, I = Brazo(mano, 'd'), Brazo(mano, 'i')
r = np.radians
que = sys.argv[2] if len(sys.argv) > 2 else 'todo'
cuerpo = [(pi[n + '.P'].astype(float), pi[n + '.I']) for n in ('Marco', 'Corredera', 'GatilloP')]
if que in ('todo', 'manos'):
    sup = Superficie(cuerpo, caja=(np.array([-0.06, -0.12, -0.14]), np.array([0.06, 0.07, 0.03])))
    eje = uni(np.array([0, -22, -94.0]))  # la empunadura cae hacia atras
    fi = r(16)
    L0 = uni(np.cross(np.array([1.0, 0, 0]), eje))
    L0 = L0 if L0[1] > 0 else -L0
    G0 = mano_en(D, -eje, L0 * np.cos(fi) + np.array([1.0, 0, 0]) * np.sin(fi), np.array([0.028, -0.030, -0.052]))
    a0 = {'pulgar': r(np.array([10., 10, 0, 12, 12])), 'indice': r(np.array([0., 25, 45, 25])), 'corazon': r(np.array([0., 58, 72, 40])), 'anular': r(np.array([0., 60, 72, 40])), 'menique': r(np.array([0., 62, 68, 40]))}
    g = Agarre(D, mano, P, N, W, sup)
    qi, qp = D.dedo['indice'], D.dedo['pulgar']
    metas = [('indice', 2, (qi[2] + qi[3]) / 2, np.array([-0.001, 0.0185, -0.036]), 1.2), ('indice', 1, qi[2], np.array([0.0165, 0.020, -0.034]), 0.8),
             ('pulgar', 1, qp[2], np.array([-0.0235, -0.034, -0.022]), 0.8), ('pulgar', 2, qp[3], np.array([-0.0225, -0.006, -0.018]), 0.8)]
    G, a = g.busca(G0, a0, [0.4, 0.0, 1, 1, 1], metas, dice='pistola derecha', previos=('pulgar', 'indice'))
    res = {'d_pistola': (G, a)}
    # La izquierda se cierra sobre los dedos de la derecha y el guardamonte
    M = np.stack([G, G] + [D.dedos(G, a)[k][i] for k in DEDOS for i in range(3)])
    Pd = aplica(M, W, P)
    sup2 = Superficie(cuerpo + [(Pd, F)], caja=(np.array([-0.08, -0.13, -0.16]), np.array([0.08, 0.09, 0.03])))
    fi2 = r(12)
    G1 = mano_en(I, uni(np.array([0.05, 0.42, 0.90])), np.array([np.sin(fi2) + 0.10, 0.90, -0.40]), np.array([-0.034, 0.004, -0.058]))
    b0 = {'pulgar': r(np.array([5., 10, 0, 6, 6])), 'indice': r(np.array([0., 55, 70, 38])), 'corazon': r(np.array([0., 58, 70, 38])), 'anular': r(np.array([0., 60, 70, 38])), 'menique': r(np.array([0., 62, 66, 38]))}
    g2 = Agarre(I, mano, P, N, W, sup2)
    q2 = I.dedo['pulgar']
    G2, a2 = g2.busca(G1, b0, [0.4, 1, 1, 1, 0.9], [('pulgar', 2, q2[3], np.array([-0.026, 0.030, -0.016]), 0.6)], dice='pistola izquierda', previos=('pulgar',))
    res['i_pistola'] = (G2, a2)
    pickle.dump(res, open(os.path.join(O, 'agarres_pistola1.pkl'), 'wb'))
if que in ('todo', 'cargador'):
    # El cargador en su sitio de coordenadas propias (origen en su centro, boca hacia +Z)
    cp = pi['CargadorP.P'].astype(float)
    sup3 = Superficie([(cp, pi['CargadorP.I'])])
    G0 = mano_en(I, uni(np.array([0.0, 0.25, 0.97])), np.array([0.25, 0.95, -0.10]), np.array([-0.028, 0.004, -0.024]))
    a0 = {'pulgar': r(np.array([5., 5, 0, 12, 12])), 'indice': r(np.array([0., 42, 45, 25])), 'corazon': r(np.array([0., 55, 62, 35])), 'anular': r(np.array([0., 62, 75, 40])), 'menique': r(np.array([0., 66, 75, 40]))}
    g3 = Agarre(I, mano, P, N, W, sup3)
    G, a = g3.busca(G0, a0, [0.9, 1, 1, 0.8, 0.5], dice='cargador pistola')
    pickle.dump({'i_cargador_p': (G, a)}, open(os.path.join(O, 'agarres_pistola2.pkl'), 'wb'))
