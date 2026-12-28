# El corte del monte delante del mirador, con relieve de verdad (el terreno, a 1.3 m por punto, es una lona pintada) y las piedras del pie.
#   python talud.py Talud.glb
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); from rutas import *
import sys, math, time, numpy as np
from scipy import ndimage as nd; from scipy.spatial import cKDTree
from glb import Glb, normales
T, ALTO, MAR = 2600.0, 420.0, .16; D = TRABAJO + 'terreno/'; R = np.load(D + 'ruta.npz'); P, Z, K, L = R['p'], R['z'], R['k'], float(R['L']); N = len(P); PASO = L / N; t0 = time.time()
tg = np.roll(P, -1, 0) - np.roll(P, 1, 0); tg /= np.linalg.norm(tg, axis=1, keepdims=True); DE = np.stack([-tg[:, 1], tg[:, 0]], 1); S = np.arange(N) * PASO; MS = S[int(np.argmin(np.abs(S - 2620)))]
zz = (np.load(D + 'alturas.npy').astype(np.float64) - MAR) * ALTO; px = T / (zz.shape[0] - 1); alt = lambda x, z: nd.map_coordinates(zz, [(z + T / 2) / px, (x + T / 2) / px], order=1)
rng = np.random.default_rng(21); PS = .16; LARGO, ALTO_T = 64.0, 15.0
s = np.arange(-LARGO, LARGO + .01, PS); a = (MS + s) / PASO; interp = lambda M: np.stack([np.interp(a, np.arange(N), M[:, c]) for c in range(2)], 1); p0, de = interp(P), interp(DE); de /= np.linalg.norm(de, axis=1, keepdims=True)
us = np.arange(5.9, 34, .2); X = p0[:, None, 0] + de[:, None, 0] * us; Zz = p0[:, None, 1] + de[:, None, 1] * us; H = alt(X.ravel(), Zz.ravel()).reshape(X.shape); H = nd.gaussian_filter(H, (3, 2))
arc = np.concatenate([np.zeros((len(s), 1)), np.cumsum(np.hypot(.2, np.diff(H, axis=1)), 1)], 1); ts = np.arange(0, ALTO_T, PS); U = np.stack([np.interp(ts, arc[i], us) for i in range(len(s))]); Y = np.stack([np.interp(U[i], us, H[i]) for i in range(len(s))])
B = np.stack([p0[:, None, 0] + de[:, None, 0] * U, Y, p0[:, None, 1] + de[:, None, 1] * U], -1); ds = np.gradient(B, axis=0); dt = np.gradient(B, axis=1); NN = np.cross(ds, dt); NN /= np.linalg.norm(NN, axis=-1, keepdims=True); NN *= np.sign(NN[..., 1:2].mean()) if NN[..., 1].mean() < 0 else 1
Sg, Tg = np.meshgrid(s, ts, indexing='ij'); q = np.stack([Sg, Tg], -1).reshape(-1, 2)
def ruido(esc, sem, forma=(1, 1)): r = np.random.default_rng(sem).standard_normal(Sg.shape); r = nd.gaussian_filter(r, (esc * forma[0] / PS, esc * forma[1] / PS), mode='reflect'); return r / r.std()
# bloques: cada celda, una cara plana con su inclinacion; los estratos caen unos 14 grados. Tres tamanos.
g = math.radians(14); giro = np.array([[math.cos(g), math.sin(g)], [-math.sin(g), math.cos(g)]]); d = np.zeros(len(q)); grieta = np.zeros(len(q))
tuerce = np.stack([ruido(1.1, 31), ruido(1.1, 32)], -1).reshape(-1, 2) * .16
for tam, amp, incl, prof, sem in ((2.6, .34, .24, .16, 1), (1.05, .13, .30, .07, 2), (.46, .045, .30, .022, 3)):
    e = np.array([1.25, .72]) * tam; w = ((q + tuerce * tam * .6) @ giro.T) / e; lo, hi = w.min(0) - 1, w.max(0) + 1; n = int(np.prod(hi - lo)); r = np.random.default_rng(sem); c = r.uniform(lo, hi, (n, 2)); k = cKDTree(c); dist, i = k.query(w, k=2)
    h = r.normal(0, 1, n) * amp; pl = r.normal(0, incl, (n, 2)); rel = (w - c[i[:, 0]]) * e; d += h[i[:, 0]] + np.sum(rel * pl[i[:, 0]], 1); f = np.exp(-((dist[:, 1] - dist[:, 0]) / .055) ** 2); d -= prof * f; grieta = np.maximum(grieta, f * (prof / .16) ** .5)
d = d.reshape(Sg.shape); grieta = grieta.reshape(Sg.shape); d = d + .20 * ruido(2.2, 5) + .035 * ruido(.35, 6)
baja = np.clip(Tg / 1.6, 0, 1); d = .50 + d * (.35 + .65 * baja); d = nd.gaussian_filter(d, .55)
borde = np.minimum.reduce([np.clip((LARGO - np.abs(Sg) - .2 + ruido(2.0, 8) * 1.2) / 5.0, 0, 1), np.clip((ALTO_T - Tg - .3 + ruido(1.6, 9) * .5) / 1.6, 0, 1), np.clip(Tg / .55, 0, 1)]); borde = borde * borde * (3 - 2 * borde); d = d * borde - .55 * (1 - borde)
V = (B + NN * d[..., None]); O = np.array([p0[len(s) // 2, 0], float(Y[len(s) // 2, 0]), p0[len(s) // 2, 1]]); v = V.reshape(-1, 3) - O; Q = len(ts); i = (np.arange(len(s) - 1)[:, None] * Q + np.arange(Q - 1)[None]).ravel(); t = np.concatenate([np.stack([i, i + Q, i + Q + 1], 1), np.stack([i, i + Q + 1, i + 1], 1)])
f = np.cross(v[t[:, 1]] - v[t[:, 0]], v[t[:, 2]] - v[t[:, 0]]); t = t if np.sum(f * np.repeat(NN.reshape(-1, 3)[t[:, 0]][None], 1, 0)[0]) > 0 else t[:, ::-1]; fuera = (borde.reshape(-1)[t] <= 0).all(1); t = t[~fuera]; nn = normales(v, t); G = Glb()
# el color de vertice: r = grieta (tierra en las juntas), g = altura sobre el pie
col = np.stack([grieta, np.clip(Tg / ALTO_T, 0, 1), 0 * Tg, 0 * Tg + 1], -1).reshape(-1, 4)
G.nodo('Talud', G.malla([(v, t, nn, np.stack([Sg, Tg], -1).reshape(-1, 2), 'RocaTalud', col)]), O); print('talud', len(t), 'triangulos', round(time.time() - t0, 1), 's; origen', O.round(2).tolist())
# piedras caidas: icosaedros partidos y cortados por planos
def ico():
    f = (1 + 5 ** .5) / 2; v = np.array([(-1, f, 0), (1, f, 0), (-1, -f, 0), (1, -f, 0), (0, -1, f), (0, 1, f), (0, -1, -f), (0, 1, -f), (f, 0, -1), (f, 0, 1), (-f, 0, -1), (-f, 0, 1)], float); t = np.array([(0, 11, 5), (0, 5, 1), (0, 1, 7), (0, 7, 10), (0, 10, 11), (1, 5, 9), (5, 11, 4), (11, 10, 2), (10, 7, 6), (7, 1, 8), (3, 9, 4), (3, 4, 2), (3, 2, 6), (3, 6, 8), (3, 8, 9), (4, 9, 5), (2, 4, 11), (6, 2, 10), (8, 6, 7), (9, 8, 1)])
    for _ in range(2):
        e = np.sort(np.concatenate([t[:, [0, 1]], t[:, [1, 2]], t[:, [2, 0]]]), 1); u, inv = np.unique(e, axis=0, return_inverse=True); inv = inv.reshape(3, -1) + len(v); m = (v[u[:, 0]] + v[u[:, 1]]) / 2; v = np.concatenate([v / np.linalg.norm(v, axis=1, keepdims=True), m / np.linalg.norm(m, axis=1, keepdims=True)]); ab, bc, ca = inv; t = np.concatenate([np.stack([t[:, 0], ab, ca], 1), np.stack([ab, t[:, 1], bc], 1), np.stack([ca, bc, t[:, 2]], 1), np.stack([ab, bc, ca], 1)])
    return v / np.linalg.norm(v, axis=1, keepdims=True), t
iv, it = ico(); VV, TT, NNN, UU = [], [], [], []; b = 0
for k in range(420):
    tam = .035 * (1 / rng.uniform(.045, 1)) ** .78; ss = rng.uniform(-58, 58); uu = 5.75 + abs(rng.normal(0, .55)) + tam * .4 if tam > .10 else 5.1 + abs(rng.normal(0, .9)); w = iv.copy()
    for _ in range(9): n_ = rng.normal(size=3); n_ /= np.linalg.norm(n_); h = rng.uniform(.55, .88); e = w @ n_ - h; w -= np.maximum(e, 0)[:, None] * n_
    w *= rng.uniform([.8, .55, .7], [1.35, .85, 1.1]) * tam; an = rng.uniform(0, 6.28); c_, s_ = math.cos(an), math.sin(an); w = np.stack([w[:, 0] * c_ + w[:, 2] * s_, w[:, 1], -w[:, 0] * s_ + w[:, 2] * c_], 1); j = np.interp(ss, s, np.arange(len(s))); j0 = int(j); c = p0[j0] + de[j0] * uu; y = alt(np.array([c[0]]), np.array([c[1]]))[0]; w += [c[0], y + tam * .28, c[1]]; w -= O
    P3 = w[it]; fn = np.cross(P3[:, 1] - P3[:, 0], P3[:, 2] - P3[:, 0]); fn /= np.maximum(np.linalg.norm(fn, axis=1, keepdims=True), 1e-12); ok = np.linalg.norm(np.cross(P3[:, 1] - P3[:, 0], P3[:, 2] - P3[:, 0]), axis=1) > 1e-9; P3, fn = P3[ok], fn[ok]; eje = np.abs(fn).argmax(1); uv = np.stack([np.where(eje[:, None] == 0, P3[..., 2], P3[..., 0]), np.where(eje[:, None] == 1, P3[..., 2], P3[..., 1])], -1) + rng.uniform(0, 3, 2); VV.append(P3.reshape(-1, 3)); NNN.append(np.repeat(fn, 3, 0)); UU.append(uv.reshape(-1, 2)); TT.append(np.arange(len(P3) * 3).reshape(-1, 3) + b); b += len(P3) * 3
G.nodo('Piedras', G.malla([(np.concatenate(VV), np.concatenate(TT), np.concatenate(NNN), np.concatenate(UU), 'RocaSuelta', None)]), O); G.guarda(sys.argv[1]); print('piedras', b // 3, 'triangulos')
