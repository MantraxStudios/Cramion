# Utilidades de malla del coche (Blender + numpy): refinado con triangulos PN
# (Vlachos 2001), suavizado del campo de normales, cortes con labio redondeado.
import bpy, bmesh, math, numpy as np, mathutils
from mathutils import Vector


def leer(obj):
    """(posiciones de mundo, triangulos, normales por esquina, uv por esquina, material por triangulo)"""
    me = obj.data
    me.calc_loop_triangles()
    nv, nt, nl = len(me.vertices), len(me.loop_triangles), len(me.loops)
    v = np.empty(nv * 3); me.vertices.foreach_get('co', v); v = v.reshape(-1, 3)
    M = np.array(obj.matrix_world)
    v = v @ M[:3, :3].T + M[:3, 3]
    t = np.empty(nt * 3, np.int64); me.loop_triangles.foreach_get('vertices', t); t = t.reshape(-1, 3)
    tl = np.empty(nt * 3, np.int64); me.loop_triangles.foreach_get('loops', tl); tl = tl.reshape(-1, 3)
    n = np.empty(nl * 3); me.corner_normals.foreach_get('vector', n); n = n.reshape(-1, 3)
    n = n @ np.linalg.inv(M[:3, :3])
    n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)
    uv = np.zeros((nl, 2))
    if me.uv_layers:
        u = np.empty(nl * 2); me.uv_layers[0].data.foreach_get('uv', u); uv = u.reshape(-1, 2)
    m = np.empty(nt, np.int64); me.loop_triangles.foreach_get('material_index', m)
    if np.linalg.det(M[:3, :3]) < 0:
        t = t[:, ::-1]; tl = tl[:, ::-1]
    return v, t, n[tl], uv[tl], m


def soldar(p, tol=1e-5):
    """indice unico por posicion"""
    k = np.round(p / tol).astype(np.int64)
    _, first, inv = np.unique(k, axis=0, return_index=True, return_inverse=True)
    return first, inv.reshape(-1)


def _norm(a):
    return a / np.maximum(np.linalg.norm(a, axis=-1, keepdims=True), 1e-12)


def refinar(v, t, n, uv, m, nivel=2):
    """Subdivide cada triangulo en nivel^2 siguiendo la curva que dicen sus normales."""
    v0, t0, n0, uv, m = compactar(v[t].reshape(-1, 3), np.arange(len(t) * 3).reshape(-1, 3), n.reshape(-1, 3), uv.reshape(-1, 2), m)
    v, t, n = v0, t0, n0[t0]
    first, w = soldar(v)
    P = v[t]                                   # T,3,3
    ids = w[t]
    # Puntos de control de las aristas: p1 + (p2-p1)/3 proyectado al plano de la normal.
    E = [(0, 1), (1, 2), (2, 0)]
    cp = {}
    for a, b in E:
        for i, j in ((a, b), (b, a)):
            d = P[:, j] - P[:, i]
            c = (2 * P[:, i] + P[:, j]) / 3
            cp[(i, j)] = c - np.sum(d * n[:, i], axis=1, keepdims=True) * n[:, i] / 3
    # La misma arista vista desde dos triangulos con normales distintas (arista
    # viva): la media, para que no se abra una grieta.
    T = len(t)
    keys, vals, slot = [], [], []
    for (i, j), c in cp.items():
        keys.append(np.stack([ids[:, i], ids[:, j]], 1)); vals.append(c); slot.append((i, j))
    K = np.concatenate(keys); V = np.concatenate(vals)
    _, inv = np.unique(K, axis=0, return_inverse=True); inv = inv.reshape(-1)
    acc = np.zeros((inv.max() + 1, 3)); cnt = np.zeros(inv.max() + 1)
    np.add.at(acc, inv, V); np.add.at(cnt, inv, 1)
    V = (acc / cnt[:, None])[inv]
    for k, s in enumerate(slot): cp[s] = V[k * T:(k + 1) * T]
    b300, b030, b003 = P[:, 0], P[:, 1], P[:, 2]
    b210, b120, b021, b012, b102, b201 = cp[(0, 1)], cp[(1, 0)], cp[(1, 2)], cp[(2, 1)], cp[(2, 0)], cp[(0, 2)]
    ee = (b210 + b120 + b021 + b012 + b102 + b201) / 6; vv = (b300 + b030 + b003) / 3
    b111 = ee + (ee - vv) / 2
    # Normales cuadraticas.
    nn = {}
    for a, b in E:
        d = P[:, b] - P[:, a]
        vij = 2 * np.sum(d * (n[:, a] + n[:, b]), axis=1, keepdims=True) / np.maximum(np.sum(d * d, axis=1, keepdims=True), 1e-14)
        nn[(a, b)] = _norm(n[:, a] + n[:, b] - vij * d)
    L = nivel
    pts = [(i, j) for i in range(L + 1) for j in range(L + 1 - i)]
    idx = {p: k for k, p in enumerate(pts)}
    outP, outN, outU = [], [], []
    for i, j in pts:
        u_, v_ = i / L, j / L; w_ = 1 - u_ - v_      # pesos: w_ -> 0, u_ -> 1, v_ -> 2
        a, b, c = w_, u_, v_
        outP.append(b300 * a**3 + b030 * b**3 + b003 * c**3 + 3 * (b210 * a*a*b + b120 * a*b*b + b201 * a*a*c + b021 * b*b*c + b102 * a*c*c + b012 * b*c*c) + 6 * b111 * a*b*c)
        outN.append(_norm(n[:, 0] * a*a + n[:, 1] * b*b + n[:, 2] * c*c + nn[(0, 1)] * a*b + nn[(1, 2)] * b*c + nn[(2, 0)] * a*c))
        outU.append(uv[:, 0] * a + uv[:, 1] * b + uv[:, 2] * c)
    Pn, Nn, Un = np.stack(outP, 1), np.stack(outN, 1), np.stack(outU, 1)
    sub = []
    for i in range(L):
        for j in range(L - i):
            sub.append((idx[(i, j)], idx[(i + 1, j)], idx[(i, j + 1)]))
            if i + j < L - 1: sub.append((idx[(i + 1, j)], idx[(i + 1, j + 1)], idx[(i, j + 1)]))
    sub = np.array(sub)
    q = len(pts)
    tri = (np.arange(T)[:, None, None] * q + sub[None]).reshape(-1, 3)
    return compactar(Pn.reshape(-1, 3), tri, Nn.reshape(-1, 3), Un.reshape(-1, 2), np.repeat(m, len(sub)))


def compactar(p, tri, nv, uv, m, tol=2e-5, angulo=22.0):
    """Une los vertices de la misma posicion cuyas normales difieren menos de `angulo`
    (los demas son aristas vivas). Devuelve v, t, normal por VERTICE, uv por esquina, material"""
    _, pos = soldar(p, tol)
    grupo = np.full(len(p), -1, np.int64); siguiente = 0; lim = math.cos(math.radians(angulo))
    orden = np.argsort(pos, kind='stable')
    for _ in range(12):
        libre = orden[grupo[orden] < 0]
        if not len(libre): break
        pid = pos[libre]; cab = np.r_[True, pid[1:] != pid[:-1]]
        k = np.cumsum(cab) - 1; lider = libre[cab][k]          # primer vertice libre de cada posicion
        ok = np.sum(nv[libre] * nv[lider], axis=1) >= lim
        grupo[libre[ok]] = siguiente + k[ok]; siguiente += k[-1] + 1
    libre = np.where(grupo < 0)[0]; grupo[libre] = siguiente + np.arange(len(libre))
    _, first, inv = np.unique(grupo, return_index=True, return_inverse=True); inv = inv.reshape(-1)
    acc = np.zeros((len(first), 3)); np.add.at(acc, inv, nv)
    t = inv[tri]
    good = (t[:, 0] != t[:, 1]) & (t[:, 1] != t[:, 2]) & (t[:, 2] != t[:, 0])
    return p[first], t[good], _norm(acc), uv[tri][good], m[good]


def suavizar_normales(v, t, n, vueltas=60, fuerza=0.85, angulo=12.0):
    """Difusion bilateral del campo de normales con pesos de valor medio (Floater
    2003): positivos y exactos en lo lineal, asi no lo arrastra el sentido de las
    diagonales. Borra las ondulaciones pequenas y respeta las lineas de caracter
    (los vecinos que giran mucho mas que `angulo` casi no pesan). Los bordes de la
    pieza (juntas entre paneles, aristas vivas) no se mueven: casan con la de al lado."""
    N = len(v)
    e = np.concatenate([t[:, [0, 1]], t[:, [1, 2]], t[:, [2, 0]]])
    es = np.sort(e, axis=1); uq, cnt = np.unique(es, axis=0, return_counts=True)
    fijo = np.zeros(N, bool); fijo[uq[cnt == 1].reshape(-1)] = True
    I, J, W = [], [], []
    for c in range(3):
        i, j, k = t[:, c], t[:, (c + 1) % 3], t[:, (c + 2) % 3]
        a, b = v[j] - v[i], v[k] - v[i]
        la, lb = np.maximum(np.linalg.norm(a, axis=1), 1e-7), np.maximum(np.linalg.norm(b, axis=1), 1e-7)
        cos = np.clip(np.sum(a * b, axis=1) / (la * lb), -0.9999, 0.9999)
        tan = np.sqrt((1 - cos) / (1 + cos))
        I += [i, i]; J += [j, k]; W += [tan / la, tan / lb]
    I, J, W = np.concatenate(I), np.concatenate(J), np.concatenate(W)
    k = 1.0 / (2.0 * (1.0 - math.cos(math.radians(angulo))))
    n = n.copy()
    for it in range(vueltas):
        if it % 6 == 0: w = W * np.exp(-(1.0 - np.sum(n[I] * n[J], axis=1)) * 2.0 * k)
        tot = np.maximum(np.bincount(I, w, N), 1e-12)
        s = np.stack([np.bincount(I, w * n[J, c], N) for c in range(3)], 1) / tot[:, None]
        n = np.where(fijo[:, None], n, _norm(n * (1 - fuerza) + s * fuerza))
    return n


def escribir(nombre, v, t, n, uv, m=None, mats=(), coleccion=None):
    """Objeto nuevo con normales propias (por vertice) y UV por esquina."""
    me = bpy.data.meshes.new(nombre)
    me.vertices.add(len(v)); me.vertices.foreach_set('co', v.astype(np.float32).reshape(-1))
    me.loops.add(len(t) * 3); me.loops.foreach_set('vertex_index', t.astype(np.int32).reshape(-1))
    me.polygons.add(len(t)); me.polygons.foreach_set('loop_start', np.arange(0, len(t) * 3, 3, dtype=np.int32))
    if m is not None: me.polygons.foreach_set('material_index', m.astype(np.int32))
    me.update(calc_edges=True)
    ul = me.uv_layers.new(name='UVMap'); ul.data.foreach_set('uv', uv.astype(np.float32).reshape(-1))
    for x in mats: me.materials.append(x)
    me.polygons.foreach_set('use_smooth', np.ones(len(t), bool))
    if n is not None: me.normals_split_custom_set_from_vertices(n.astype(np.float32).tolist())
    o = bpy.data.objects.new(nombre, me); (coleccion or bpy.context.scene.collection).objects.link(o)
    return o
