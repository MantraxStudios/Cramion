# La chapa de la malla de partida, sin costuras ni chaflanes y alisada -> trabajo/v/superficie.npz (poco mas de un minuto)
#   python superficie.py base.glb
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); from rutas import *
import sys, os, time, numpy as np
from chapa import *; from lee import lee
AQUI = TRABAJO + 'v'
t0 = time.time(); log = lambda *a: print(round(time.time() - t0, 1), *a, flush=True)
p0, _, _, t = lee(sys.argv[1])[1]['Body']['Paint_Green']; p, i = soldar(p0); t = limpia(i[t])
K = paneles(t, len(p))[t[:, 0]]; _, a = caras(p, t); tam = np.bincount(K, a); mn = np.array([p[t[K == k]].reshape(-1, 3).min(0) for k in range(K.max() + 1)]); hoja = (mn[:, 2] > 1.75) & (mn[:, 1] > .87)
print('piezas dm2', np.round(np.sort(tam)[::-1] * 100, 1).tolist()); t = t[(tam[K] > .07) & ~hoja[K]]; p, t = compacta(p, t)
b0 = sum(len(i) for i, _ in bordes(t, len(p))); p, t = sella(p, t); p, t = compacta(p, t); log('costuras: borde', b0, '->', sum(len(i) for i, _ in bordes(t, len(p))), 'triangulos', len(t))
lab = parches(p, t, 30); an, ar = anchura(p, t, lab); fn, fa = caras(p, t); grande = (an > .012) & (ar > .004); g = grande[lab]
# normal de la chapa cercana: el chaflan esta girado unos 45 grados; una astilla, no
c = p[t].mean(1); d, j = cKDTree(c[g]).query(c, k=6); m = norm((fn[g][j] * fa[g][j][..., None]).sum(1)); cs = np.clip(np.sum(fn * m, 1), -1, 1); giro = np.degrees(np.arccos(np.bincount(lab, cs * fa) / np.maximum(np.bincount(lab, fa), 1e-15)))
quita = ~grande & (giro > 24) & (an > .0006); piel = ~quita[lab]; log('parches', len(an), 'chaflanes y retornos', int(quita.sum()), 'astillas que se quedan', int((~grande & ~quita).sum()))
ts = t[piel]; K = paneles(ts, len(p))[ts[:, 0]]; tam = np.bincount(K, caras(p, ts)[1]); ts = ts[tam[K] > .003]; n0 = len(bordes(ts, len(p)))
for _ in range(2): ts = tapa_rendijas(p, ts); p, ts = sella(p, ts)
log('lazos', n0, '->', len(bordes(ts, len(p))))
P, N, T, g, mv = alisar(p, ts, registro=log); np.savez(AQUI + '/superficie.npz', p=P, n=N, t=T, g=g, mv=mv); log('superficie', len(P), len(T))
