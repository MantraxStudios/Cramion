# Piezas solidas del coche con numpy: tornos, barridos, cajas, rellenos, y el refinado
# de las piezas gruesas (triangulos PN, Vlachos 2001). Ejes del motor, en metros.
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); from rutas import *
import math, numpy as np
from scipy.spatial import Delaunay, cKDTree
from scipy.sparse import coo_matrix
from chapa import norm, soldar, limpia, caras


def compactar(p, tri, nv, uv, tol=2e-5, angulo=22.0, m=None):
    """Une vertices de la misma posicion con normales parecidas. uv va por esquina (T,3,2) o por vertice"""
    _, pos = soldar(p, tol); grupo = np.full(len(p), -1, np.int64); sig = 0; lim = math.cos(math.radians(angulo)); orden = np.argsort(pos, kind='stable')
    for _ in range(14):
        libre = orden[grupo[orden] < 0]
        if not len(libre): break
        pid = pos[libre]; cab = np.r_[True, pid[1:] != pid[:-1]]; k = np.cumsum(cab) - 1; lider = libre[cab][k]; ok = np.sum(nv[libre] * nv[lider], axis=1) >= lim; grupo[libre[ok]] = sig + k[ok]; sig += k[-1] + 1
    libre = np.where(grupo < 0)[0]; grupo[libre] = sig + np.arange(len(libre)); _, primero, inv = np.unique(grupo, return_index=True, return_inverse=True); inv = inv.reshape(-1); acc = np.zeros((len(primero), 3)); np.add.at(acc, inv, nv); t = inv[tri]
    ok = (t[:, 0] != t[:, 1]) & (t[:, 1] != t[:, 2]) & (t[:, 2] != t[:, 0]); u = uv[tri] if uv.ndim == 2 else uv
    return p[primero], t[ok], norm(acc), u[ok], (m[ok] if m is not None else None)


def normales_auto(v, t, angulo=32.0):
    """normal por esquina: suave, con arista viva por encima de `angulo` (media por areas)"""
    P = v[t]; fn = np.cross(P[:, 1] - P[:, 0], P[:, 2] - P[:, 0]); u = norm(fn); _, w = soldar(v, 2e-6); T = len(t); ids = w[t].reshape(-1); cara = np.repeat(np.arange(T), 3); o = np.argsort(ids, kind='stable'); s = ids[o]; ini = np.r_[0, np.where(np.diff(s))[0] + 1]; tam = np.diff(np.r_[ini, len(s)])
    out = fn[cara].copy(); lim = math.cos(math.radians(angulo)); gr = np.repeat(np.arange(len(ini)), tam); posi = np.arange(len(s)) - ini[gr]
    for d in range(1, tam.max()):          # cada esquina con la que esta d puestos mas alla en su grupo
        q = posi + d; ok = q < tam[gr]; a, b = o[ok], o[np.where(ok)[0] + d]; sim = np.sum(u[cara[a]] * u[cara[b]], 1) >= lim; np.add.at(out, a[sim], fn[cara[b[sim]]]); np.add.at(out, b[sim], fn[cara[a[sim]]])
    return norm(out).reshape(-1, 3, 3)


def refina(v, t, n, uv, nivel=2):
    """Triangulos PN: cada uno en nivel^2, curvados segun sus normales por esquina (T,3,3). Sin grietas en las aristas vivas."""
    P = v[t]; _, w = soldar(v); ids = w[t]; E = [(0, 1), (1, 2), (2, 0)]; cp = {}
    for a, b in E:
        for i, j in ((a, b), (b, a)): d = P[:, j] - P[:, i]; cp[(i, j)] = (2 * P[:, i] + P[:, j]) / 3 - np.sum(d * n[:, i], 1, keepdims=True) * n[:, i] / 3
    T = len(t); cl = list(cp); K = np.concatenate([np.stack([ids[:, i], ids[:, j]], 1) for i, j in cl]); V = np.concatenate([cp[c] for c in cl]); _, inv = np.unique(K, axis=0, return_inverse=True); inv = inv.reshape(-1); acc = np.zeros((inv.max() + 1, 3)); cnt = np.bincount(inv); np.add.at(acc, inv, V); V = (acc / cnt[:, None])[inv]
    for k, c in enumerate(cl): cp[c] = V[k * T:(k + 1) * T]
    b3 = [P[:, 0], P[:, 1], P[:, 2]]; ee = sum(cp.values()) / 6; b111 = ee + (ee - sum(b3) / 3) / 2; nn = {}
    for a, b in E: d = P[:, b] - P[:, a]; q = 2 * np.sum(d * (n[:, a] + n[:, b]), 1, keepdims=True) / np.maximum(np.sum(d * d, 1, keepdims=True), 1e-14); nn[(a, b)] = norm(n[:, a] + n[:, b] - q * d)
    L = nivel; pts = [(i, j) for i in range(L + 1) for j in range(L + 1 - i)]; idx = {p: k for k, p in enumerate(pts)}; oP, oN, oU = [], [], []
    for i, j in pts:
        b, c = i / L, j / L; a = 1 - b - c
        oP.append(b3[0] * a**3 + b3[1] * b**3 + b3[2] * c**3 + 3 * (cp[(0, 1)] * a*a*b + cp[(1, 0)] * a*b*b + cp[(0, 2)] * a*a*c + cp[(1, 2)] * b*b*c + cp[(2, 0)] * a*c*c + cp[(2, 1)] * b*c*c) + 6 * b111 * a*b*c)
        oN.append(norm(n[:, 0] * a*a + n[:, 1] * b*b + n[:, 2] * c*c + nn[(0, 1)] * a*b + nn[(1, 2)] * b*c + nn[(2, 0)] * a*c)); oU.append(uv[:, 0] * a + uv[:, 1] * b + uv[:, 2] * c)
    sub = []
    for i in range(L):
        for j in range(L - i):
            sub.append((idx[(i, j)], idx[(i + 1, j)], idx[(i, j + 1)]))
            if i + j < L - 1: sub.append((idx[(i + 1, j)], idx[(i + 1, j + 1)], idx[(i, j + 1)]))
    q = len(pts); tri = (np.arange(T)[:, None, None] * q + np.array(sub)[None]).reshape(-1, 3); a, b, c, d, _ = compactar(np.stack(oP, 1).reshape(-1, 3), tri, np.stack(oN, 1).reshape(-1, 3), np.stack(oU, 1).reshape(-1, 2), angulo=12); return a, b, c, d


def uv_caja(v, t):
    """UV en metros, proyectada por el eje dominante de cada cara"""
    P = v[t]; fn = norm(np.cross(P[:, 1] - P[:, 0], P[:, 2] - P[:, 0])); a = np.abs(fn).argmax(1); uv = np.empty((len(t), 3, 2)); s = np.sign(fn[np.arange(len(t)), a])[:, None]
    for eje, (iu, iv) in {0: (2, 1), 1: (0, 2), 2: (0, 1)}.items(): k = a == eje; uv[k, :, 0] = P[k][:, :, iu] * s[k]; uv[k, :, 1] = P[k][:, :, iv]
    return uv


class Piezas:
    """nombre de nodo -> trozos (v, t, n por vertice, uv por esquina, material)"""
    def __init__(s): s.d = {}
    def anade(s, nodo, mat, v, t, n, uv=None):
        t = np.asarray(t, np.int64)
        if len(t): s.d.setdefault(nodo, []).append((np.asarray(v, float), t, np.asarray(n, float), uv_caja(v, t) if uv is None else uv, mat))
    def solido(s, nodo, mat, v, t, angulo=32.0, uv=None, nivel=1):
        v = np.asarray(v, float); t = limpia(np.asarray(t, np.int64))
        if uv is None: uv = uv_caja(v, t)
        n = normales_auto(v, t, angulo)
        if nivel > 1: a, b, c, d = refina(v, t, n, uv, nivel); s.anade(nodo, mat, a, b, c, d); return
        a, b, c, d, _ = compactar(v[t].reshape(-1, 3), np.arange(len(t) * 3).reshape(-1, 3), n.reshape(-1, 3), uv.reshape(-1, 2), angulo=4.0); s.anade(nodo, mat, a, b, c, d)
    def glb(s, G, pivotes={}):
        """a un GLB: un nodo por pieza, una primitiva por material (los vertices se parten donde cambia la UV)"""
        tot = {}
        for nodo, tz in s.d.items():
            por = {}
            for v, t, n, uv, m in tz: por.setdefault(m, []).append((v, t, n, uv))
            prim = []; piv = np.array(pivotes.get(nodo, (0, 0, 0)), float)
            for m, q in por.items():
                V, T, N, U = [], [], [], []; b = 0
                for v, t, n, uv in q:
                    k = np.concatenate([t.reshape(-1, 1).astype(float), np.round(uv.reshape(-1, 2) * 1e5)], 1); _, pr, inv = np.unique(k, axis=0, return_index=True, return_inverse=True); inv = inv.reshape(-1); i = t.reshape(-1)[pr]; V.append(v[i] - piv); N.append(n[i]); U.append(uv.reshape(-1, 2)[pr]); T.append(inv.reshape(-1, 3) + b); b += len(i)
                V, T, N, U = map(np.concatenate, (V, T, N, U)); prim.append((V, T, N, U * [1, -1], m, None)); tot[nodo] = tot.get(nodo, 0) + len(T)
            G.nodo(nodo, G.malla(prim), piv)
        return tot


# ---------------------------------------------------------------- formas
def fuera(v, t, centro=None):
    P = v[t]; fn = np.cross(P[:, 1] - P[:, 0], P[:, 2] - P[:, 0]); c = P.mean(1) - (v.mean(0) if centro is None else np.asarray(centro)); return t[:, ::-1] if np.sum(fn * c) < 0 else t


def rect(w, h, r=0.001, n=3):
    a = np.linspace(0, math.pi / 2, n + 1); o = []
    for cx, cy, s in ((w / 2 - r, h / 2 - r, 0), (-w / 2 + r, h / 2 - r, 1), (-w / 2 + r, -h / 2 + r, 2), (w / 2 - r, -h / 2 + r, 3)): o += [(cx + r * math.cos(x + s * math.pi / 2), cy + r * math.sin(x + s * math.pi / 2)) for x in a]
    return np.array(o)


def circulo(r, n=12, r2=None): a = np.linspace(0, 2 * math.pi, n, endpoint=False); return np.stack([r * np.cos(a), (r2 or r) * np.sin(a)], 1)


def torno(perfil, seg=48, eje=1, centro=(0, 0, 0), sentido=1.0, cerrado=False):
    """revolucion de (radio, avance) alrededor de `eje`"""
    q = np.array(perfil, float); a = np.linspace(0, 2 * math.pi, seg, endpoint=False); M = len(q); u = [k for k in range(3) if k != eje]; v = np.zeros((seg, M, 3)); v[..., u[0]] = q[None, :, 0] * np.cos(a)[:, None]; v[..., u[1]] = q[None, :, 0] * np.sin(a)[:, None]; v[..., eje] = q[None, :, 1] * sentido
    i = np.arange(seg)[:, None]; k = np.arange(M if cerrado else M - 1)[None]; j = (i + 1) % seg; r = (k + 1) % M; A, B, C, D = i * M + k, j * M + k, j * M + r, i * M + r
    return v.reshape(-1, 3) + np.array(centro), np.concatenate([np.stack([A, B, C], -1).reshape(-1, 3), np.stack([A, C, D], -1).reshape(-1, 3)])


def barrido(camino, seccion, arriba=(0, 1, 0), cerrado=False, tapas=True):
    """seccion (M,2) = (lateral, arriba) a lo largo de camino (N,3); `seccion` puede ser (N,M,2)"""
    P = np.array(camino, float); S = np.array(seccion, float); N = len(P); S = np.broadcast_to(S, (N, *S.shape)) if S.ndim == 2 else S; M = S.shape[1]
    tg = norm((np.roll(P, -1, 0) - np.roll(P, 1, 0)) if cerrado else np.vstack([P[1] - P[0], P[2:] - P[:-2], P[-1] - P[-2]])); up = np.array(arriba, float); up = np.tile(up, (N, 1)) if up.ndim == 1 else up; lat = norm(np.cross(tg, up)); u2 = norm(np.cross(lat, tg))
    v = (P[:, None] + lat[:, None] * S[..., :1] + u2[:, None] * S[..., 1:]).reshape(-1, 3); i = np.arange(N if cerrado else N - 1)[:, None]; k = np.arange(M)[None]; j = (i + 1) % N; q = (k + 1) % M; A, B, C, D = i * M + k, i * M + q, j * M + q, j * M + k; t = [np.stack([A, B, C], -1).reshape(-1, 3), np.stack([A, C, D], -1).reshape(-1, 3)]
    if tapas and not cerrado: k = np.arange(1, M - 1); z = np.zeros_like(k); t += [np.stack([z, k + 1, k], 1), np.stack([z, k, k + 1], 1) + (N - 1) * M]
    t = np.concatenate(t); vol = np.sum(np.cross(v[t[:, 0]] - P.mean(0), v[t[:, 1]] - P.mean(0)) * (v[t[:, 2]] - P.mean(0))); return v, (t[:, ::-1] if vol < 0 else t)


def loft(secs, tapas=True):
    """secciones (N, M, 3) cerradas"""
    S = np.array(secs); N, M = S.shape[:2]; v = S.reshape(-1, 3); i = np.arange(N - 1)[:, None]; k = np.arange(M)[None]; q = (k + 1) % M; A, B, C, D = i * M + k, i * M + q, (i + 1) * M + q, (i + 1) * M + k; t = [np.stack([A, B, C], -1).reshape(-1, 3), np.stack([A, C, D], -1).reshape(-1, 3)]
    if tapas: k = np.arange(1, M - 1); z = np.zeros_like(k); t += [np.stack([z, k + 1, k], 1), np.stack([z, k, k + 1], 1) + (N - 1) * M]
    t = np.concatenate(t); c = v.mean(0); vol = np.sum(np.cross(v[t[:, 0]] - c, v[t[:, 1]] - c) * (v[t[:, 2]] - c)); return v, (t[:, ::-1] if vol < 0 else t)


def giro(ax=0.0, ay=0.0, az=0.0):
    ax, ay, az = map(math.radians, (ax, ay, az)); X = np.array([[1, 0, 0], [0, math.cos(ax), -math.sin(ax)], [0, math.sin(ax), math.cos(ax)]]); Y = np.array([[math.cos(ay), 0, math.sin(ay)], [0, 1, 0], [-math.sin(ay), 0, math.cos(ay)]]); Z = np.array([[math.cos(az), -math.sin(az), 0], [math.sin(az), math.cos(az), 0], [0, 0, 1]]); return Y @ X @ Z


def caja(tam, r=0.002, n=2):
    """caja centrada con los cantos redondeados"""
    h = np.array(tam, float) / 2; r = min(r, h.min() * 0.98); s = np.r_[-1, 1]; a = np.linspace(-1, 1, 2)
    # malla de cada cara con las filas del canto, proyectada a la caja redondeada
    g = lambda L: np.unique(np.r_[np.linspace(-L, -L + r, n + 1), np.linspace(L - r, L, n + 1)]); V, T = [], []; b = 0
    for e in range(3):
        u, w = [k for k in range(3) if k != e]; gu, gw = g(h[u]), g(h[w]); U, W = np.meshgrid(gu, gw, indexing='ij'); nu, nw = U.shape
        for sg in (-1, 1):
            q = np.zeros((nu * nw, 3)); q[:, u] = U.ravel(); q[:, w] = W.ravel(); q[:, e] = sg * h[e]; i = np.arange(nu - 1)[:, None] * nw; k = np.arange(nw - 1)[None]; A = (i + k).ravel(); t = np.concatenate([np.stack([A, A + nw, A + nw + 1], 1), np.stack([A, A + nw + 1, A + 1], 1)]); V.append(q); T.append(t + b); b += len(q)
    v = np.concatenate(V); t = np.concatenate(T); c = np.clip(v, -(h - r), h - r); v = c + norm(v - c) * r; P = v[t]; fn = np.cross(P[:, 1] - P[:, 0], P[:, 2] - P[:, 0]); mal = np.sum(fn * P.mean(1), 1) < 0; t[mal] = t[mal][:, ::-1]; return v, t


# ---------------------------------------------------------------- contornos planos
def area2(p): return 0.5 * np.sum(p[:, 0] * np.roll(p[:, 1], -1) - np.roll(p[:, 0], -1) * p[:, 1])


def redondea(pts, r=0.01, n=5):
    """poligono con las esquinas redondeadas con radio `r` (uno o por vertice)"""
    p = np.array(pts, float); N = len(p); R = np.broadcast_to(r, (N,)); o = []
    for i in range(N):
        a, b, c = p[i - 1], p[i], p[(i + 1) % N]; u, v = a - b, c - b; lu, lv = np.linalg.norm(u), np.linalg.norm(v); u, v = u / lu, v / lv; ang = math.acos(np.clip(u @ v, -1, 1)); d = min(R[i] / math.tan(ang / 2), lu * .48, lv * .48); rr = d * math.tan(ang / 2)
        if rr < 1e-5 or ang > 3.1: o.append(b); continue
        ce = b + norm(u + v) * rr / math.sin(ang / 2); s, e = b + u * d - ce, b + v * d - ce; f = math.atan2(s[0] * e[1] - s[1] * e[0], s @ e)
        for k in np.linspace(0, f, n + 1): o.append(ce + np.array([s[0] * math.cos(k) - s[1] * math.sin(k), s[0] * math.sin(k) + s[1] * math.cos(k)]))
    return np.array(o)


def dentro(poly, q):
    x, y = q[:, 0], q[:, 1]; c = np.zeros(len(q), bool)
    for (x1, y1), (x2, y2) in zip(poly, np.roll(poly, -1, axis=0)):
        if y1 != y2: c ^= ((y1 > y) != (y2 > y)) & (x < (x2 - x1) * (y - y1) / (y2 - y1) + x1)
    return c


def distancia(poly, q, cerrado=True):
    d = np.full(len(q), 1e9); fin = np.roll(poly, -1, axis=0) if cerrado else poly[1:]
    for a, b in zip(poly, fin): ab = b - a; t = np.clip(((q - a) @ ab) / max(ab @ ab, 1e-14), 0, 1); d = np.minimum(d, np.linalg.norm(q - a - t[:, None] * ab, axis=1))
    return d


def remuestrea(poly, paso, cerrado=True):
    p = np.array(poly, float); q = np.vstack([p, p[:1]]) if cerrado else p; s = np.r_[0, np.cumsum(np.linalg.norm(np.diff(q, axis=0), axis=1))]; n = max(int(round(s[-1] / paso)), 8); u = np.linspace(0, s[-1], n, endpoint=not cerrado); return np.stack([np.interp(u, s, q[:, k]) for k in range(q.shape[1])], 1)


def encoge(poly, d):
    """contorno desplazado hacia dentro (d > 0)"""
    p = np.array(poly, float); s = 1 if area2(p) > 0 else -1; e = norm(np.roll(p, -1, 0) - p); n = np.stack([-e[:, 1], e[:, 0]], 1) * s; m = n + np.roll(n, 1, 0); m /= np.maximum(np.sum(m * m, 1, keepdims=True), 0.5) / 2.0; return p + m * d


def triangula(poly, paso=0.012, huecos=()):
    """relleno plano de un contorno (con agujeros): puntos (N,2) y triangulos; los primeros puntos son el contorno"""
    P = np.array(poly, float); L = [P, *[np.array(h, float) for h in huecos]]; lo, hi = P.min(0), P.max(0); fil = np.arange(lo[1], hi[1] + paso, paso * .866); G = np.concatenate([np.stack([np.arange(lo[0] + (k % 2) * paso / 2, hi[0] + paso, paso), np.full(len(np.arange(lo[0] + (k % 2) * paso / 2, hi[0] + paso, paso)), y)], 1) for k, y in enumerate(fil)])
    ok = dentro(P, G)
    for q in L: ok &= distancia(q, G) > paso * .5
    for h in L[1:]: ok &= ~dentro(h, G)
    Q = np.concatenate([*L, G[ok]]); t = Delaunay(Q).simplices; c = Q[t].mean(1); k = dentro(P, c)
    for h in L[1:]: k &= ~dentro(h, c)
    t = t[k]; a = Q[t]; ar = (a[:, 1, 0] - a[:, 0, 0]) * (a[:, 2, 1] - a[:, 0, 1]) - (a[:, 1, 1] - a[:, 0, 1]) * (a[:, 2, 0] - a[:, 0, 0]); t[ar < 0] = t[ar < 0][:, ::-1]; return Q, t[np.abs(ar) > 1e-12]


def placa(pts, val, reg=1e-6):
    """superficie de placa delgada val(u, v) que pasa por los puntos"""
    pts = np.array(pts, float); c = pts.mean(0); e = max(np.ptp(pts, axis=0).max(), 1e-6); X = (pts - c) / e; k = lambda r: np.where(r > 0, r * r * np.log(np.maximum(r, 1e-12)), 0); K = k(np.linalg.norm(X[:, None] - X[None], axis=2)); n = len(X); A = np.zeros((n + 3, n + 3)); A[:n, :n] = K + np.eye(n) * reg; A[:n, n] = 1; A[:n, n + 1:] = X; A[n, :n] = 1; A[n + 1:, :n] = X.T; w = np.linalg.solve(A, np.r_[val, 0, 0, 0])
    def f(q):
        Y = (np.atleast_2d(q) - c) / e; return np.concatenate([k(np.linalg.norm(y[:, None] - X[None], axis=2)) @ w[:n] + w[n] + y @ w[n + 1:] for y in np.array_split(Y, max(1, len(Y) // 4000))])
    return f


def panal(poly, celda, z, fondo=0.008, pared=0.17, hacia=1.0):
    """rejilla de panal de verdad en el plano xy; z(q) da la superficie y `hacia` el sentido del hondo"""
    P = np.array(poly); lo, hi = P.min(0) - celda, P.max(0) + celda; dx, dy = celda, celda * math.sqrt(3) / 2; j, i = np.meshgrid(np.arange(int((hi[1] - lo[1]) / dy) + 2), np.arange(int((hi[0] - lo[0]) / dx) + 2), indexing='ij'); cs = np.stack([lo[0] + (i + 0.5 * (j % 2)) * dx, lo[1] + j * dy], -1).reshape(-1, 2); cs = cs[dentro(P, cs)]
    R = celda / math.sqrt(3); a = np.radians(np.arange(6) * 60 + 30); hx = np.stack([np.cos(a), np.sin(a)], 1); n = len(cs); vs = []
    for esc, d in ((1, .0006), (1 - pared * .45, 0), (1 - pared, .0012), (1 - pared, fondo)):
        q = cs[:, None] + hx[None] * R * esc; vs.append(np.concatenate([q.reshape(-1, 2), (z((cs[:, None] + hx[None] * R).reshape(-1, 2)) + d * hacia)[:, None]], 1))
    V = np.concatenate(vs); k = n * 6; A = (np.arange(n)[:, None] * 6 + np.arange(6)[None]).ravel(); B = (np.arange(n)[:, None] * 6 + (np.arange(6)[None] + 1) % 6).ravel(); T = np.concatenate([np.concatenate([np.stack([A + r * k, B + r * k, B + (r + 1) * k], 1), np.stack([A + r * k, B + (r + 1) * k, A + (r + 1) * k], 1)]) for r in range(3)])
    f = np.cross(V[T[:, 1]] - V[T[:, 0]], V[T[:, 2]] - V[T[:, 0]]); c = np.repeat(np.tile(np.repeat(np.arange(n), 6), 2)[None], 3, 0).ravel(); ce = np.c_[cs[c], np.full(len(c), 0.0)]; m = V[T].mean(1); g = ce - m; g[:, 2] = 0; g = norm(g) * .3; g[:, 2] = -hacia; mal = np.sum(f * g, 1) < 0; T[mal] = T[mal][:, ::-1]; return V, T
