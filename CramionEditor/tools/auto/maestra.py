# La superficie maestra del coche (la que escribe recorte.py) para lo que tiene que quedar enrasado con ella
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); from rutas import *
import os, numpy as np
from scipy.spatial import cKDTree
from chapa import Superficie, norm
from curvas import Vista, huecos
from solidos import triangula, encoge, remuestrea
AQUI = TRABAJO + 'v'
_z = np.load(AQUI + '/maestra.npz'); SP, SN, SG = _z['p'], _z['n'], _z['g']; S = Superficie(SP, SN, _z['w']); TS = cKDTree(SP)
def radio(q): d, j = TS.query(q, k=8); k = 1 / (d + .004); return np.minimum(np.exp((np.log(SG[j]) * k).sum(1) / k.sum(1)) * .8, .050)
VISTA = Vista(S, lambda q: np.maximum(radio(q), .040)); HUECOS = huecos()
def tapa(vista, contorno, paso=.008, borde=.004, huecos=()):
    """la superficie del coche dentro de un contorno de esa vista: (puntos, normales, triangulos, cuantos son del borde)"""
    c = remuestrea(contorno, borde); q, t = triangula(c, paso, [remuestrea(h, borde) for h in huecos]); P, N = VISTA.punto(vista, q); f = np.cross(P[t[:, 1]] - P[t[:, 0]], P[t[:, 2]] - P[t[:, 0]]); mal = np.sum(f * N[t].sum(1), 1) < 0; t[mal] = t[mal][:, ::-1]; return P, N, t, len(c)
