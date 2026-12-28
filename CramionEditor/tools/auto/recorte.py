# La chapa del coche, de una pieza: una malla regular sobre la superficie suave, cortada por las juntas y los huecos.
#   python recorte.py   (lee superficie.npz y la malla de partida; escribe chapa.npz)
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); from rutas import *
import sys, os, time, numpy as np
from chapa import *; from curvas import *; from lee import lee
from scipy.spatial import Delaunay
t0 = time.time(); log = lambda *a: print(round(time.time() - t0, 1), *a, flush=True)
AQUI = TRABAJO + 'v'; BASE = sys.argv[1] if len(sys.argv) > 1 else DESCARGAS + 'vinish/rear-engine-sports-coupe.glb'
MEDIA = .00325          # media junta, de borde de chapa a eje
# ---------------------------------------------------------------- muestras: simetricas, sin retrovisores, con el faro tapado
Z = np.load(AQUI + '/superficie.npz'); P0, N0, T0, G0 = Z['p'], Z['n'], Z['t'], Z['g']; w0 = pesos(P0, T0); pan = paneles(T0, len(P0)); fuera = np.zeros(pan.max() + 1, bool)
for k in range(pan.max() + 1): q = P0[pan == k]; fuera[k] = np.abs(q[:, 0]).max() > .95 and q[:, 1].min() > .84
ok = (pan >= 0) & ~fuera[pan]; P0, N0, G0, w0 = P0[ok], N0[ok], G0[ok], w0[ok]; m = P0[:, 0] < 0; P0[m] *= [-1, 1, 1]; N0[m] *= [-1, 1, 1]
_, M = lee(BASE); pl, nl, _, tl = M['Body']['Lens']; q, i = soldar(pl); tl = limpia(i[tl]); q, tl = subdividir(q, tl, .012); nl = normales(q, tl); m = q[:, 0] > 0; nl *= np.where(np.sum(nl * [0, .5, -.85], 1).mean() > 0, 1, -1); lente = q[m], nl[m]
# el cristal del faro sobresale o se hunde un poco de la aleta: se le quita ese escalon con una placa delgada
from solidos import placa
c0 = lente[0].mean(0); e3 = norm(lente[1].mean(0)); e1 = norm(np.cross([0, 1, 0], e3)); e2 = np.cross(e3, e1); loc = lambda a: np.stack([(a - c0) @ e1, (a - c0) @ e2, (a - c0) @ e3], 1); L = loc(P0); d = cKDTree(lente[0]).query(P0)[0]; an = (d < .055) & (N0 @ e3 > .5); idx = np.where(an)[0]; idx = idx[np.random.default_rng(1).permutation(len(idx))[:900]]; f = placa(L[idx, :2], L[idx, 2], 2e-5); ql = loc(lente[0]); zz = f(ql[:, :2]); log('faro: la lente difiere de la placa p5/50/95 mm', np.round(np.percentile((ql[:, 2] - zz) * 1000, [5, 50, 95]), 1).tolist(), 'resto de la placa mm', round(float(np.abs(f(L[idx, :2]) - L[idx, 2]).max() * 1000), 2))
h = 1e-3; gx, gy = (f(ql[:, :2] + [h, 0]) - zz) / h, (f(ql[:, :2] + [0, h]) - zz) / h; pf = c0 + ql[:, :1] * e1 + ql[:, 1:2] * e2 + zz[:, None] * e3; nf = norm(e3 - gx[:, None] * e1 - gy[:, None] * e2); lejos = cKDTree(P0).query(pf)[0] > .006; pf, nf = pf[lejos], nf[lejos]
P0 = np.concatenate([P0, pf]); N0 = np.concatenate([N0, nf]); G0 = np.r_[G0, np.full(len(pf), .05)]; w0 = np.r_[w0, np.full(len(pf), 1e-4)]
v = np.floor(P0 / .0075).astype(np.int64); o = np.lexsort((-w0, v[:, 2], v[:, 1], v[:, 0])); vs = v[o]; prim = np.r_[True, (vs[1:] != vs[:-1]).any(1)]; g = np.cumsum(prim) - 1; W = np.bincount(g, w0[o]); i = o[prim]; P0, N0, G0 = P0[i], N0[i], G0[i]; c = P0[:, 0] < .15
SP = np.concatenate([P0, P0[c] * [-1, 1, 1]]); SN = np.concatenate([N0, N0[c] * [-1, 1, 1]]); SG = np.r_[G0, G0[c]]; SW = np.r_[W, W[c]]; S = Superficie(SP, SN, SW); TS = cKDTree(SP); log('muestras', len(SP))
# fuera las muestras torcidas: astillas que quedaron del chaflan de la malla de partida
d, j = TS.query(SP, k=16); co = np.where(d < .035, np.einsum('ijk,ik->ij', SN[j], SN), np.nan); solo = np.nanmean(co > np.cos(np.radians(33)), axis=1) < .5
q, n, _ = S.ajusta(SP, SN, np.maximum(SG, .035), vecinos=200); mal = solo | (np.sum(n * SN, 1) < np.cos(np.radians(11))) | (np.abs(np.sum((q - SP) * SN, 1)) > .0022); log('muestras torcidas', int(mal.sum())); SP, SN, SG, SW = SP[~mal], SN[~mal], SG[~mal], SW[~mal]; S = Superficie(SP, SN, SW); TS = cKDTree(SP); np.savez(AQUI + '/maestra.npz', p=SP, n=SN, g=SG, w=SW)
def radio(q): d, j = TS.query(q, k=8); k = 1 / (d + .004); return np.minimum(np.exp((np.log(SG[j]) * k).sum(1) / k.sum(1)) * .8, .050)
def pega(q, n, veces=2):
    for _ in range(veces): q2, n, e = S.ajusta(q, n, radio(q), vecinos=200); mal = np.linalg.norm(q2 - q, axis=1) > .03; q = np.where(mal[:, None], q, q2)
    return q, n, e
# ---------------------------------------------------------------- plantilla: media capsula, con los polos en la rejilla y tras la matricula
Z1, Z2, Y1, Y2, R, H = -1.15, 1.25, .29, .58, .90, .017
centro = lambda z: np.stack([0 * z, Y1 + (Y2 - Y1) * np.clip((z - Z1) / (Z2 - Z1), 0, 1), np.clip(z, Z1, Z2)], -1)
def a_plantilla(p):
    c = centro(p[:, 2]); d = p - c; r = np.linalg.norm(d, axis=1); medio = (p[:, 2] > Z1) & (p[:, 2] < Z2); u = d / r[:, None]; E = u * R; E[:, 2] += np.where(medio, p[:, 2], np.where(p[:, 2] <= Z1, Z1, Z2)); return E, r
ES, RS = a_plantilla(SP[SP[:, 0] > -.03]); TE = cKDTree(ES)
M_ = int(round(np.pi * R / H)); th = np.linspace(0, np.pi, M_ + 1); nz = int(round((Z2 - Z1) / H)); zs = np.linspace(Z1, Z2, nz + 1); A, D_ = np.meshgrid(zs, th, indexing='ij'); dirs = np.stack([np.sin(D_), np.cos(D_), 0 * D_], -1).reshape(-1, 3); cen = np.stack([0 * A, 0 * A, A], -1).reshape(-1, 3); i = np.arange(nz)[:, None] * (M_ + 1) + np.arange(M_)[None]; a, b, c, d = i.ravel(), (i + 1).ravel(), (i + M_ + 1).ravel(), (i + M_ + 2).ravel(); par = (np.arange(nz)[:, None] + np.arange(M_)[None]).ravel() % 2 == 0; T = [np.stack([a, c, d], 1)[par], np.stack([a, d, b], 1)[par], np.stack([a, c, b], 1)[~par], np.stack([b, c, d], 1)[~par]]; n0 = len(dirs)
for sg, base in ((-1, 0), (1, nz * (M_ + 1))):          # casquetes: rejilla en el disco azimutal
    RD = R * np.pi / 2; borde = np.stack([RD * np.sin(th), RD * np.cos(th)], 1); eje = np.stack([0 * (y := np.linspace(-RD, RD, int(2 * RD / H))[1:-1]), y], 1); gy = np.arange(-RD, RD, H * .87); G = np.concatenate([np.stack([np.arange((k % 2) * H / 2, RD, H), np.full(len(np.arange((k % 2) * H / 2, RD, H)), y)], 1) for k, y in enumerate(gy)]); G = G[(np.hypot(*G.T) < RD - .6 * H) & (G[:, 0] > .6 * H)]
    Q = np.concatenate([borde, eje, G]); t = Delaunay(Q).simplices; rho = np.hypot(*Q.T); ph = rho / R; u = np.stack([np.sin(ph) * Q[:, 0] / np.maximum(rho, 1e-9), np.sin(ph) * Q[:, 1] / np.maximum(rho, 1e-9), sg * np.cos(ph)], 1); idx = np.r_[base + np.arange(M_ + 1), n0 + np.arange(len(Q) - M_ - 1)]; dirs = np.concatenate([dirs, u[M_ + 1:]]); cen = np.concatenate([cen, np.tile([0, 0, Z1 if sg < 0 else Z2], (len(Q) - M_ - 1, 1))]); T.append(idx[t]); n0 = len(dirs)
T = np.concatenate(T); E = dirs * R + cen; d, j = TE.query(E, k=6); k = 1 / (d + .003) ** 2; r = (RS[j] * k).sum(1) / k.sum(1); c = centro(cen[:, 2]); p = c + dirs * r[:, None]; f = np.sum(np.cross(p[T[:, 1]] - p[T[:, 0]], p[T[:, 2]] - p[T[:, 0]]) * dirs[T].sum(1), 1) < 0; T[f] = T[f][:, ::-1]
n = SN[TS.query(p)[1]]; p, n, _ = pega(p, n, 2); vale = TS.query(p)[0] < .030; T = T[vale[T].all(1)]; p, T_ = compacta(p, T); n = n[np.unique(T)]; T = T_; log('plantilla', len(p), len(T))
# ---------------------------------------------------------------- campos
V = Vista(S, radio); HJ, HH = {}, huecos(); LIN = {}
for k, (v, q) in JUNTAS.items():
    a, _ = V.punto(v, q) if v == '3' else V.punto(v, suaviza(q, .008, .0008)); c = suaviza(a, .004, .0005); c, _ = V.punto('3', c, 2); LIN[k] = c = suaviza(c, .0004, .00025); HJ[k] = cKDTree(c)
EJES = Vista.EJES
def smin(a, b, k): h = np.clip(k - np.abs(a - b), 0, None) / k; return np.minimum(a, b) - h * h * k / 4
def con_signo(poly, q, cerca=.08):
    j = cKDTree(poly).query(q)[1]; m = len(poly); d = np.full(len(q), 9.0)
    for a, b in ((j - 1, j), (j, (j + 1) % m)): u = poly[b] - poly[a]; k = np.clip(np.sum((q - poly[a]) * u, 1) / np.maximum(np.sum(u * u, 1), 1e-14), 0, 1); d = np.minimum(d, np.linalg.norm(q - poly[a] - u * k[:, None], axis=1))
    return np.where(dentro(poly, q), -d, d)
def campo(p, n=None, cual=None):
    """> 0 donde hay chapa; el valor, metros hasta el corte"""
    F = np.full(len(p), 1.0); lado = p[:, 0] > .33; frente = p[:, 2] < -1.45; tras = p[:, 2] > 1.55
    for k, ar in HJ.items(): F = smin(F, ar.query(p, distance_upper_bound=.2)[0].clip(0, .2) - MEDIA, .006)
    for k, (v, poly) in HH.items():
        u, w, _ = EJES[v]; zona = {'l': lado & (p[:, 1] > .4), 'a': p[:, 1] > .5, 'f': (frente if 'frente' in k else tras), 'b': tras}[v]
        if zona.any(): i = np.where(zona)[0]; d = con_signo(poly, p[i][:, [u, w]]); d = np.maximum(d, 1.862 - p[i, 2]) if k == 'pilotos' else d; F[i] = smin(F[i], d, .004)
    for cz, cy, r in ((-1.24, .335, .374), (1.22, .345, .389)): i = np.where((p[:, 0] > .50) & (np.abs(p[:, 2] - cz) < .5))[0]; F[i] = smin(F[i], np.hypot(p[i, 2] - cz, p[i, 1] - cy) - r, .006)
    # luneta y parabrisas: el hueco entre el techo y el capo, y entre el techo y la tapa
    i = np.where((p[:, 1] > .80) & (p[:, 0] < .75))[0]; F[i] = smin(F[i], con_signo(PARABRISAS, p[i][:, [0, 2]]), .010); F[i] = smin(F[i], con_signo(LUNETA, p[i][:, [0, 2]]), .010)
    x, z = p[:, 0], p[:, 2]; yb = np.where(z < -1.45, .197 - .006 * np.clip(x / .82, 0, 1), np.where(z > 1.45, np.interp(x, [0, .6, .75, .84], [.228, .228, .216, .199]), .178)); return smin(F, p[:, 1] - yb, .004)
esp = lambda q: np.concatenate([np.array(q, float) * [-1, 1], np.array(q, float)[::-1]])
_pb = [(0., -.017), (.15, -.0185), (.30, -.024), (.42, -.033), (.49, -.041), (.513, -.047), (.525, -.060)]; _pi = [(.534, -.075), (.5455, -.105), (.5585, -.135), (.569, -.165), (.5805, -.195), (.5915, -.225), (.6015, -.255), (.611, -.285), (.6198, -.315), (.6278, -.345), (.635, -.375), (.6412, -.405), (.6468, -.435), (.652, -.465), (.657, -.495), (.6618, -.525), (.6665, -.555), (.672, -.585), (.680, -.615)]; _co = [(.686, -.638), (.66, -.6545), (.55, -.705), (.46, -.742), (.37, -.771), (.28, -.797), (.20, -.812), (.10, -.8235), (0., -.827)]
PARABRISAS = cerrada(esp(_pb + _pi + _co)[:-1])
LUNETA = cerrada(esp([(0., .597), (.15, .598), (.30, .6025), (.42, .610), (.455, .617), (.462, .635), (.448, .685), (.43, .74), (.41, .80), (.399, .85), (.396, .93), (.396, 1.03), (.39, 1.20), (.381, 1.262), (.388, 1.300), (.375, 1.3195), (.30, 1.334), (.22, 1.345), (.10, 1.3545), (0., 1.357)])[:-1])
if '--plano' in sys.argv: np.savez(AQUI + '/lineas.npz', **LIN, PARABRISAS=PARABRISAS, LUNETA=LUNETA, **{'h_' + k: q for k, (v, q) in HH.items()}); log('lineas'); raise SystemExit

# ---------------------------------------------------------------- malla: mas fina donde dobla y junto a los cortes
for vuelta in range(5):
    F = campo(p); m0 = len(p)
    def parte(q, u, L): a, b = u.T; cerca = np.minimum(np.abs(F[a]), np.abs(F[b])) < .010 + .5 * L; g = np.degrees(np.arccos(np.clip(np.sum(n[a] * n[b], 1), -1, 1))); return (L > .021) | (cerca & (L > .0058)) | ((g > 6.5) & (L > .0080)) & ((F[a] > -.004) | (F[b] > -.004))
    p, T = subdividir(p, T, parte, vueltas=1)
    if len(p) == m0: break
    nu = np.arange(m0, len(p)); n = np.concatenate([n, SN[TS.query(p[nu])[1]]]); q, nn, _ = pega(p[nu], n[nu], 1); p[nu], n[nu] = q, nn
log('refinada', len(p), len(T))
F = campo(p); u, ie = aristas(T); a, b = u.T; cr = np.where((F[a] > 0) != (F[b] > 0))[0]; ea, eb = a[cr], b[cr]; s = F[ea] / (F[ea] - F[eb]); lo, hi, flo, fhi = np.zeros(len(cr)), np.ones(len(cr)), F[ea].copy(), F[eb].copy()
for _ in range(5): x = p[ea] + (p[eb] - p[ea]) * s[:, None]; fx = campo(x); mismo = (fx > 0) == (flo > 0); lo = np.where(mismo, s, lo); flo = np.where(mismo, fx, flo); hi = np.where(mismo, hi, s); fhi = np.where(mismo, fhi, fx); s = np.clip(lo + (hi - lo) * flo / np.where(np.abs(flo - fhi) < 1e-12, 1e-12, flo - fhi), lo, hi)
# los vertices a un paso del corte se llevan a el: ninguna astilla
L = np.linalg.norm(p[eb] - p[ea], axis=1); ve = np.r_[ea[s < .26], eb[s > .74]]; de = np.r_[(s * L)[s < .26], ((1 - s) * L)[s > .74]]; xe = p[ea] + (p[eb] - p[ea]) * s[:, None]; xe = np.concatenate([xe[s < .26], xe[s > .74]]); o = np.lexsort((de, ve)); pr = np.r_[True, ve[o][1:] != ve[o][:-1]]; p[ve[o][pr]] = xe[o][pr]; F[ve[o][pr]] = 0
cruza = np.full(len(u), -1, np.int64); k = (F[a] * F[b] < 0); e = np.where(k)[0]; pos = np.full(len(u), -1); pos[cr] = np.arange(len(cr)); assert (pos[e] >= 0).all(); x = p[u[e, 0]] * 0; se = s[pos[e]]
A0, B0 = p[u[e, 0]], p[u[e, 1]]; fa, fb = F[u[e, 0]], F[u[e, 1]]; r = fa / (fa - fb); lo, hi, flo, fhi = np.zeros(len(e)), np.ones(len(e)), fa.copy(), fb.copy()
for _ in range(5): x = A0 + (B0 - A0) * r[:, None]; fx = campo(x); mismo = (fx > 0) == (flo > 0); lo = np.where(mismo, r, lo); flo = np.where(mismo, fx, flo); hi = np.where(mismo, hi, r); fhi = np.where(mismo, fhi, fx); r = np.clip(lo + (hi - lo) * flo / np.where(np.abs(flo - fhi) < 1e-12, 1e-12, flo - fhi), lo, hi)
x = A0 + (B0 - A0) * r[:, None]; cruza[e] = len(p) + np.arange(len(e)); nn = norm(n[u[e, 0]] * (1 - r)[:, None] + n[u[e, 1]] * r[:, None]); p = np.concatenate([p, x]); n = np.concatenate([n, nn]); F = np.r_[F, np.zeros(len(e))]
f = F[T]; pos, neg, cero = (f > 0).sum(1), (f < 0).sum(1), (f == 0).sum(1); cen = p[T].mean(1); sal = [T[(neg == 0) & (pos > 0)]]; z3 = (cero == 3); sal.append(T[z3][campo(cen[z3]) > 0] if z3.any() else T[:0]); C = cruza[ie]
def gira(m, donde): k = donde[m].argmax(1); i = np.arange(len(k)); q = T[m]; c = C[m]; return [q[i, (k + d) % 3] for d in range(3)], [c[i, (k + d) % 3] for d in range(3)]      # c[d]: arista del vertice d al d+1
m = (pos == 1) & (neg == 2); (v0, v1, v2), (c0, c1, c2) = gira(m, f > 0); sal.append(np.stack([v0, c0, c2], 1))
m = (pos == 2) & (neg == 1); (v0, v1, v2), (c0, c1, c2) = gira(m, f < 0); corta = np.linalg.norm(p[c0] - p[v2], axis=1) < np.linalg.norm(p[c2] - p[v1], axis=1); sal += [np.stack([c0, v1, v2], 1)[corta], np.stack([c0, v2, c2], 1)[corta], np.stack([c0, v1, c2], 1)[~corta], np.stack([v1, v2, c2], 1)[~corta]]
m = (pos == 1) & (neg == 1) & (cero == 1); (v0, v1, v2), (c0, c1, c2) = gira(m, f == 0); pv1 = F[v1] > 0; sal += [np.stack([v0, v1, c1], 1)[pv1], np.stack([v0, c1, v2], 1)[~pv1]]
T = limpia(np.concatenate(sal)); assert (T >= 0).all(); us = np.unique(T); p, T = compacta(p, T); n = n[us]; q, n, _ = pega(p, n, 1); q[np.abs(p[:, 0]) < 1e-4, 0] = 0; p = q
# ---------------------------------------------------------------- las dos mitades
eje = np.abs(p[:, 0]) < 1e-6; n[eje, 0] = 0; n = norm(n); idx = np.where(eje, np.arange(len(p)), len(p) + np.cumsum(~eje) - 1); p = np.concatenate([p, p[~eje] * [-1, 1, 1]]); n = np.concatenate([n, n[~eje] * [-1, 1, 1]]); T = np.concatenate([T, idx[T][:, ::-1]]); fn, ar = caras(p, T); fl = np.sum(fn * n[T].sum(1), 1) < 0; log('caras del reves', int(fl.sum()))
K = paneles(T, len(p)); tam = np.bincount(K[T[:, 0]], ar); T = T[tam[K[T[:, 0]]] > 2e-4]; us = np.unique(T); p, T = compacta(p, T); n = n[us]; K = paneles(T, len(p)); _, ar = caras(p, T); log('paneles', K.max() + 1, 'area dm2', np.round(np.sort(np.bincount(K[T[:, 0]], ar))[::-1] * 100, 1).tolist())
B = bordes(T, len(p)); log('lazos', len(B), 'abiertos', sum(not c for _, c in B)); np.savez(AQUI + '/chapa.npz', p=p, n=n, t=T, k=K); q = p[T]; e = np.stack([np.linalg.norm(q[:, i] - q[:, (i + 1) % 3], axis=1) for i in range(3)], 1); log('chapa', len(p), len(T), 'calidad minima p1 %.3f' % np.percentile(4 * np.sqrt(3) * ar / (e * e).sum(1), 1))
