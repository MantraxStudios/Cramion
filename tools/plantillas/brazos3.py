# Brazos en primera persona, paso 3: agarres sobre el fusil. python brazos3.py <carpeta de obra>
import os
import pickle
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from agarre import *  # noqa: E402,F403

O = sys.argv[1]
mano = Mano(os.path.join(O, 'brazo.json'))
gu = np.load(os.path.join(O, 'guante.npz'))
fu = np.load(os.path.join(O, 'fusil.npz'))
P, N, F = gu['Guante.P'].astype(float), gu['Guante.N'].astype(float), gu['Guante.I']
W = pesos_guante(mano, P, F)
D, I = Brazo(mano, 'd'), Brazo(mano, 'i')
for n in ('Gatillo', 'Cargador', 'Cuerpo'):
    print(n, (fu[n + '.P'].min(0) * 1000).round(1), (fu[n + '.P'].max(0) * 1000).round(1))
r = np.radians
print('radios guante', {k: round(float(np.median(mano.coord(P)[3][mano.coord(P)[0] == j]) * 1000), 1) for j, k in enumerate(DEDOS)})


def yema(b, k, frac=0.55, fondo=0.0088):
    q = b.dedo[k]
    f = uni(q[3] - q[2])
    return q[2] + (q[3] - q[2]) * frac + uni(np.cross(b.eje[k], f)) * fondo


partes = [(fu['Cuerpo.P'].astype(float), fu['Cuerpo.I']), (fu['Gatillo.P'].astype(float), fu['Gatillo.I'])]
res = {}
# --- Mano derecha en la empunadura ---
sup = Superficie(partes, caja=(np.array([-0.06, -0.12, -0.17]), np.array([0.06, 0.07, 0.035])))
eje = uni(np.array([0, -29, -94.0]))
fi = r(20)
L0 = uni(np.cross(np.array([1.0, 0, 0]), eje))
L0 = L0 if L0[1] > 0 else -L0
G0 = mano_en(D, -eje, L0 * np.cos(fi) + np.array([1.0, 0, 0]) * np.sin(fi), np.array([0.031, -0.012, -0.062]))
a0 = {'pulgar': r(np.array([10., 10, 0, 15, 20])), 'indice': r(np.array([0., 25, 45, 25])), 'corazon': r(np.array([0., 55, 70, 40])), 'anular': r(np.array([0., 58, 70, 40])), 'menique': r(np.array([0., 60, 65, 40]))}
g = Agarre(D, mano, P, N, W, sup)
qi, qp = D.dedo['indice'], D.dedo['pulgar']
metas = [('indice', 2, (qi[2] + qi[3]) / 2, np.array([-0.001, 0.0235, -0.0475]), 1.2), ('indice', 1, qi[2], np.array([0.0165, 0.026, -0.0475]), 0.8),
         ('pulgar', 1, qp[2], np.array([-0.0235, -0.030, -0.037]), 0.8), ('pulgar', 2, qp[3], np.array([-0.0215, -0.005, -0.035]), 0.8)]
G, a = g.busca(G0, a0, [0.5, 0.0, 1, 1, 1], metas, dice='derecha', previos=('pulgar', 'indice'))
res['d_empunadura'] = (G, a)
# --- Mano izquierda en la empunadura delantera ---
sup2 = Superficie(partes[:1], caja=(np.array([-0.07, 0.17, -0.11]), np.array([0.07, 0.40, 0.045])))
fi = r(20)
G0 = mano_en(I, np.array([0, 0.10, 1.0]), np.array([-np.sin(fi), np.cos(fi), 0]), np.array([-0.030, 0.285, -0.045]))
a0 = {'pulgar': r(np.array([5., 0, 0, 10, 10])), 'indice': r(np.array([0., 45, 60, 35])), 'corazon': r(np.array([0., 55, 70, 40])), 'anular': r(np.array([0., 58, 70, 40])), 'menique': r(np.array([0., 60, 65, 40]))}
g2 = Agarre(I, mano, P, N, W, sup2)
G, a = g2.busca(G0, a0, [0.7, 1, 1, 1, 0.8], dice='izquierda')
res['i_asa'] = (G, a)
# --- Mano izquierda en el cargador ---
sup3 = Superficie([(fu['Cargador.P'].astype(float), fu['Cargador.I'])], caja=(np.array([-0.07, 0.0, -0.22]), np.array([0.07, 0.2, -0.052])))
fi = r(24)
G0 = mano_en(I, np.array([0, 0.20, 1.0]), np.array([-np.sin(fi), np.cos(fi), -0.05]), np.array([-0.029, 0.128, -0.135]))
a0 = {'pulgar': r(np.array([5., 10, 20, 20, 20])), 'indice': r(np.array([0., 50, 55, 30])), 'corazon': r(np.array([0., 50, 60, 35])), 'anular': r(np.array([0., 52, 60, 35])), 'menique': r(np.array([0., 55, 60, 35]))}
g3 = Agarre(I, mano, P, N, W, sup3)
G, a = g3.busca(G0, a0, [0.8, 1, 1, 1, 0.8], dice='cargador')
res['i_cargador'] = (G, a)
pickle.dump(dict(W=W, res=res), open(os.path.join(O, 'agarres.pkl'), 'wb'))
