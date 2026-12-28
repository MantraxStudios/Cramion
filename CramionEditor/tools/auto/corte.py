# Aberturas en la chapa: corta la malla por un contorno (visto de frente), quita
# lo de dentro y dobla el borde hacia dentro con un labio redondeado, como la
# chapa o el plastico de verdad. Ademas rejillas de panal y superficies de relleno.
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); from rutas import *
import bpy, bmesh, math, numpy as np
from mathutils import Vector
from mathutils.bvhtree import BVHTree
import malla


def redondear(pts, vueltas=3, cerrado=True):
    """Chaikin: esquinas suaves"""
    p = np.array(pts, float)
    for _ in range(vueltas):
        q = np.roll(p, -1, axis=0)
        if cerrado: p = np.stack([0.8 * p + 0.2 * q, 0.2 * p + 0.8 * q], 1).reshape(-1, 2)
        else: p = np.concatenate([p[:1], np.stack([0.8 * p[:-1] + 0.2 * p[1:], 0.2 * p[:-1] + 0.8 * p[1:]], 1).reshape(-1, 2), p[-1:]])
    return p


def espejo(pts):
    """Media figura (x >= 0, de la linea media a la linea media) -> figura entera"""
    r = list(pts); l = [(-x, z) for x, z in reversed(r)]
    out = r + [q for q in l if abs(q[0]) > 1e-6]
    return out


def area2(p): return 0.5 * np.sum(p[:, 0] * np.roll(p[:, 1], -1) - np.roll(p[:, 0], -1) * p[:, 1])


def dentro(poly, q):
    """punto en poligono, vectorizado: q (N,2)"""
    x, y = q[:, 0], q[:, 1]; c = np.zeros(len(q), bool)
    a, b = poly, np.roll(poly, -1, axis=0)
    for (x1, y1), (x2, y2) in zip(a, b):
        if y1 == y2: continue
        c ^= ((y1 > y) != (y2 > y)) & (x < (x2 - x1) * (y - y1) / (y2 - y1) + x1)
    return c


def distancia(poly, q):
    """distancia de cada punto al contorno"""
    d = np.full(len(q), 1e9)
    for a, b in zip(poly, np.roll(poly, -1, axis=0)):
        ab = b - a; t = np.clip(((q - a) @ ab) / max(ab @ ab, 1e-12), 0, 1)
        d = np.minimum(d, np.linalg.norm(q - a - t[:, None] * ab, axis=1))
    return d


def encoger(poly, d):
    """contorno desplazado hacia dentro (d > 0)"""
    p = np.array(poly, float)
    if area2(p) < 0: p = p[::-1]
    e = np.roll(p, -1, 0) - p; e /= np.maximum(np.linalg.norm(e, axis=1, keepdims=True), 1e-9)
    n = np.stack([-e[:, 1], e[:, 0]], 1); m = n + np.roll(n, 1, 0)
    m /= np.maximum(np.sum(m * m, 1, keepdims=True), 0.5) / 2.0
    return p + m * d


def remuestrear(poly, paso):
    p = np.array(poly, float); q = np.vstack([p, p[:1]]); s = np.r_[0, np.cumsum(np.linalg.norm(np.diff(q, axis=0), axis=1))]
    n = max(int(round(s[-1] / paso)), 12); u = np.linspace(0, s[-1], n, endpoint=False)
    return np.stack([np.interp(u, s, q[:, 0]), np.interp(u, s, q[:, 1])], 1)


def leer_v(o):
    """malla escrita por malla.escribir: v, t, normal por vertice, uv por esquina, material"""
    me = o.data; v = np.empty(len(me.vertices) * 3); me.vertices.foreach_get('co', v); v = v.reshape(-1, 3)
    t = np.empty(len(me.loops), np.int64); me.loops.foreach_get('vertex_index', t); t = t.reshape(-1, 3)
    n = np.empty(len(me.loops) * 3); me.corner_normals.foreach_get('vector', n); n = n.reshape(-1, 3)
    nv = np.zeros((len(v), 3)); np.add.at(nv, t.reshape(-1), n)
    uv = np.empty(len(me.loops) * 2); me.uv_layers[0].data.foreach_get('uv', uv); uv = uv.reshape(-1, 3, 2)
    m = np.empty(len(me.polygons), np.int64); me.polygons.foreach_get('material_index', m)
    return v, t, malla._norm(nv), uv, m


def cortar(v, t, n, uv, m, poly, eje=1, lado=-1, prof=(-9, 9)):
    """Abre `poly` (en el plano perpendicular a `eje`) en la parte de la malla cuya
    coordenada `eje` esta en `prof`. Devuelve la malla sin lo de dentro y los lazos
    del borde (listas de indices de vertice, ordenadas)."""
    ax = [a for a in range(3) if a != eje]
    P = np.array(poly, float)
    bm = bmesh.new()
    ln = bm.verts.layers.float_vector.new('n'); lu = bm.loops.layers.uv.new('u')
    bv = [bm.verts.new(p) for p in v]
    for b, q in zip(bv, n): b[ln] = q
    for k, (a, b, c) in enumerate(t):
        try: f = bm.faces.new((bv[a], bv[b], bv[c]))
        except ValueError: continue
        f.material_index = int(m[k])
        for l, u in zip(f.loops, uv[k]): l[lu].uv = u
    bm.verts.index_update(); bm.faces.ensure_lookup_table()
    lo2, hi2 = P.min(0) - 0.02, P.max(0) + 0.02
    def cerca():
        return [f for f in bm.faces if prof[0] < f.calc_center_median()[eje] < prof[1]
                and max(q.co[ax[0]] for q in f.verts) > lo2[0] and min(q.co[ax[0]] for q in f.verts) < hi2[0]
                and max(q.co[ax[1]] for q in f.verts) > lo2[1] and min(q.co[ax[1]] for q in f.verts) < hi2[1]]
    zona = set(cerca())
    for a, b in zip(P, np.roll(P, -1, axis=0)):
        d = b - a; L = np.linalg.norm(d)
        if L < 1e-7: continue
        nn = np.array([d[1], -d[0]]) / L
        pn = [0, 0, 0]; pn[ax[0]], pn[ax[1]] = nn
        pc = [0, 0, 0]; pc[ax[0]], pc[ax[1]] = a
        # solo las caras que toca este tramo (con su margen), no la recta entera
        x0, x1 = min(a[0], b[0]) - 1e-4, max(a[0], b[0]) + 1e-4; y0, y1 = min(a[1], b[1]) - 1e-4, max(a[1], b[1]) + 1e-4
        fs = []
        for f in zona:
            if not f.is_valid: continue
            xs = [q.co[ax[0]] for q in f.verts]; ys = [q.co[ax[1]] for q in f.verts]
            if max(xs) < x0 or min(xs) > x1 or max(ys) < y0 or min(ys) > y1: continue
            s = [(xx - a[0]) * nn[0] + (yy - a[1]) * nn[1] for xx, yy in zip(xs, ys)]
            if min(s) < -1e-7 and max(s) > 1e-7: fs.append(f)
        if not fs: continue
        geom = list({e for f in fs for e in f.edges}) + fs + list({q for f in fs for q in f.verts})
        r = bmesh.ops.bisect_plane(bm, geom=geom, dist=1e-6, plane_co=pc, plane_no=pn)
        zona = {f for f in zona if f.is_valid} | {g for g in r['geom'] if isinstance(g, bmesh.types.BMFace)}
    zona = [f for f in zona if f.is_valid]
    c = np.array([[f.calc_center_median()[ax[0]], f.calc_center_median()[ax[1]]] for f in zona]).reshape(-1, 2)
    quita = [f for f, k in zip(zona, dentro(P, c)) if k]
    bmesh.ops.delete(bm, geom=quita, context='FACES')
    bmesh.ops.triangulate(bm, faces=[f for f in bm.faces if len(f.verts) > 3])
    # lazos del borde de la abertura
    bs = [e for e in bm.edges if e.is_boundary and prof[0] < (e.verts[0].co[eje] + e.verts[1].co[eje]) / 2 < prof[1]]
    if bs:
        q = np.array([[(e.verts[0].co[a] + e.verts[1].co[a]) / 2 for a in ax] for e in bs])
        bs = [e for e, k in zip(bs, distancia(P, q)) if k < 4e-4]
    bm.verts.index_update()
    ady = {}
    for e in bs:
        a, b = e.verts; ady.setdefault(a.index, []).append(b.index); ady.setdefault(b.index, []).append(a.index)
    lazos, visto = [], set()
    for s in sorted(ady, key=lambda k: len(ady[k])):
        if s in visto: continue
        cad = [s]; visto.add(s); cur = s
        while True:
            sig = [k for k in ady[cur] if k not in visto]
            if not sig: break
            cur = sig[0]; visto.add(cur); cad.append(cur)
        lazos.append((cad, len(cad) > 2 and s in ady[cad[-1]]))
    V = np.array([b.co for b in bm.verts]); N = malla._norm(np.array([b[ln] for b in bm.verts]))
    T = np.array([[q.index for q in f.verts] for f in bm.faces]); M = np.array([f.material_index for f in bm.faces])
    U = np.array([[tuple(l[lu].uv) for l in f.loops] for f in bm.faces])
    bm.free()
    return V, T, N, U, M, lazos


def labio(V, N, lazo, cerrado, P, eje=1, hacia=1.0, radio=0.004, fondo=0.03, pasos=4, estrecha=0.0):
    """Tira que sigue el borde de la abertura: cuarto de circulo y pared hacia dentro.
    `hacia`: sentido del eje que va al interior del coche."""
    ax = [a for a in range(3) if a != eje]
    p = V[lazo]; n = N[lazo]; k = len(p)
    if cerrado: ant, sig = np.roll(p, 1, 0), np.roll(p, -1, 0)
    else: ant, sig = np.vstack([p[:1], p[:-1]]), np.vstack([p[1:], p[-1:]])
    tg = malla._norm(sig - ant); T = np.cross(n, tg)
    # T hacia dentro de la abertura
    q = p + T * 0.002; s = np.where(dentro(np.array(P), q[:, ax]), 1.0, -1.0)
    if np.sum(s) < 0: T = -T
    T = malla._norm(T)
    D = np.zeros(3); D[eje] = hacia
    ang = np.linspace(0, math.pi / 2, pasos + 1)
    filas, nor = [], []
    for a in ang:
        filas.append(p - n * radio + n * radio * math.cos(a) + T * radio * math.sin(a)); nor.append(malla._norm(n * math.cos(a) + T * math.sin(a)))
    ult = filas[-1]
    inwards = malla._norm(-n * 0.35 + D)          # la pared entra mas bien recta hacia dentro
    for f in (0.35, 1.0):
        filas.append(ult + inwards * fondo * f + T * estrecha * f); nor.append(T)
    F = np.concatenate(filas); G = np.concatenate(nor)
    tri = []
    m = k if cerrado else k - 1
    for r in range(len(filas) - 1):
        for i in range(m):
            a, b = r * k + i, r * k + (i + 1) % k; c, d = a + k, b + k
            tri += [(a, b, d), (a, d, c)]
    tri = np.array(tri)
    # orientacion: que miren como sus normales
    fn = np.cross(F[tri[:, 1]] - F[tri[:, 0]], F[tri[:, 2]] - F[tri[:, 0]]); g = G[tri].sum(1)
    mal = np.sum(fn * g, 1) < 0; tri[mal] = tri[mal][:, ::-1]
    s = np.r_[0, np.cumsum(np.linalg.norm(np.diff(p, axis=0), axis=1))]
    uvv = np.stack([np.tile(s, len(filas)), np.repeat(np.arange(len(filas)) * radio, k)], 1)
    return F, tri, G, uvv[tri], filas[-1]


def placa_delgada(pts, val, reg=1e-6):
    """Superficie de placa delgada val(x, z) que pasa por los puntos: f(q) -> valores y gradiente"""
    pts = np.array(pts, float); c = pts.mean(0); e = max(np.ptp(pts, axis=0).max(), 1e-6); X = (pts - c) / e
    r = np.linalg.norm(X[:, None] - X[None], axis=2); K = np.where(r > 0, r * r * np.log(np.maximum(r, 1e-12)), 0)
    n = len(X); A = np.zeros((n + 3, n + 3)); A[:n, :n] = K + np.eye(n) * reg; A[:n, n] = 1; A[:n, n + 1:] = X; A[n, :n] = 1; A[n + 1:, :n] = X.T
    w = np.linalg.solve(A, np.r_[val, 0, 0, 0])
    def f(q):
        Y = (np.atleast_2d(q) - c) / e; R = np.linalg.norm(Y[:, None] - X[None], axis=2)
        return np.where(R > 0, R * R * np.log(np.maximum(R, 1e-12)), 0) @ w[:n] + w[n] + Y @ w[n + 1:]
    return f


def rejilla_hex(poly, celda, y, espesor=0.006, pared=0.17, margen=0.0):
    """Panal: celdas de `celda` m (entre caras) con agujero de verdad. y(x, z) da la profundidad."""
    P = np.array(poly); lo, hi = P.min(0) - celda, P.max(0) + celda
    dx, dz = celda, celda * math.sqrt(3) / 2
    cs = []
    for j in range(int((hi[1] - lo[1]) / dz) + 2):
        for i in range(int((hi[0] - lo[0]) / dx) + 2): cs.append((lo[0] + (i + 0.5 * (j % 2)) * dx, lo[1] + j * dz))
    cs = np.array(cs); d = distancia(P, cs); ok = dentro(P, cs) | (d < margen); cs = cs[ok]
    R = celda / math.sqrt(3); a = np.radians(np.arange(6) * 60 + 30); hx = np.stack([np.cos(a), np.sin(a)], 1)
    vs, ts, ns = [], [], []
    ext = cs[:, None] + hx[None] * R; med = cs[:, None] + hx[None] * R * (1 - pared * 0.55); inn = cs[:, None] + hx[None] * R * (1 - pared)
    ye = y(ext.reshape(-1, 2)).reshape(-1, 6); yc = y(cs)
    n = len(cs); base = 0
    for q, dy in ((ext, 0.0), (med, 0.0003), (inn, 0.0016), (inn, espesor)):
        vs.append(np.stack([q[..., 0], ye + dy, q[..., 1]], -1).reshape(-1, 3))
    V = np.concatenate(vs); k = n * 6
    i = np.arange(n)[:, None] * 6; c = np.arange(6)[None]; A = (i + c).reshape(-1); B = (i + (c + 1) % 6).reshape(-1)
    for r in range(3): ts += [np.stack([A + r * k, B + r * k, B + (r + 1) * k], 1), np.stack([A + r * k, B + (r + 1) * k, A + (r + 1) * k], 1)]
    T = np.concatenate(ts)
    return V, T
