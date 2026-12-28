# La chapa del coche: de una malla gruesa cortada en paneles a una superficie
# continua y suave. Solo numpy y scipy. Ejes de trabajo: los del motor
# (x derecha, y arriba, z hacia atras), en metros.
import numpy as np
from scipy.spatial import cKDTree
from scipy.sparse import coo_matrix
from scipy.sparse.csgraph import connected_components


def norm(a):
    return a / np.maximum(np.linalg.norm(a, axis=-1, keepdims=True), 1e-15)


def soldar(p, tol=2e-5):
    """(puntos unicos, indice de cada punto original)"""
    k = np.round(p / tol).astype(np.int64)
    _, primero, inv = np.unique(k, axis=0, return_index=True, return_inverse=True)
    return p[primero], inv.reshape(-1)


def limpia(t):
    return t[(t[:, 0] != t[:, 1]) & (t[:, 1] != t[:, 2]) & (t[:, 2] != t[:, 0])]


def caras(p, t):
    """normal unitaria y area de cada triangulo"""
    f = np.cross(p[t[:, 1]] - p[t[:, 0]], p[t[:, 2]] - p[t[:, 0]]); a = np.linalg.norm(f, axis=1)
    return f / np.maximum(a[:, None], 1e-15), a / 2


def aristas(t):
    """(aristas unicas ordenadas, indice de arista por lado de cada triangulo (T,3))"""
    e = np.sort(np.stack([t[:, [0, 1]], t[:, [1, 2]], t[:, [2, 0]]], 1).reshape(-1, 2), axis=1)
    u, inv = np.unique(e, axis=0, return_inverse=True)
    return u, inv.reshape(-1, 3)


def parches(p, t, grados=30.0):
    """etiqueta por triangulo: trozos separados por aristas vivas o por bordes"""
    fn, _ = caras(p, t); u, ie = aristas(t); T = len(t)
    o = np.argsort(ie.reshape(-1), kind='stable'); lado = ie.reshape(-1)[o]; tri = np.repeat(np.arange(T), 3)[o]
    ig = np.where(lado[1:] == lado[:-1])[0]; a, b = tri[ig], tri[ig + 1]
    ok = np.sum(fn[a] * fn[b], axis=1) > np.cos(np.radians(grados)); a, b = a[ok], b[ok]
    return connected_components(coo_matrix((np.ones(len(a)), (a, b)), (T, T)), directed=False)[1]


def anchura(p, t, lab):
    """2*area/perimetro de cada parche: unos milimetros en los chaflanes, decenas en la chapa"""
    _, ar = caras(p, t); n = lab.max() + 1; area = np.bincount(lab, ar, n); per = np.zeros(n)
    for l in range(n):
        s = t[lab == l]; u, ie = aristas(s); c = np.bincount(ie.reshape(-1), minlength=len(u)) == 1
        per[l] = np.linalg.norm(p[u[c, 0]] - p[u[c, 1]], axis=1).sum()
    return 2 * area / np.maximum(per, 1e-9), area


def subdividir(p, t, largo, vueltas=9):
    """Parte las aristas mas largas que `largo` hasta que no quede ninguna. Sin grietas:
    la decision es de la arista, asi que los dos triangulos que la comparten coinciden."""
    p = p.copy()
    for _ in range(vueltas):
        u, ie = aristas(t); L = np.linalg.norm(p[u[:, 0]] - p[u[:, 1]], axis=1); parte = largo(p, u, L) if callable(largo) else L > largo
        if not parte.any(): break
        nuevo = np.full(len(u), -1, np.int64); nuevo[parte] = len(p) + np.arange(parte.sum())
        p = np.concatenate([p, (p[u[parte, 0]] + p[u[parte, 1]]) / 2])
        m = nuevo[ie]; c = (m >= 0).sum(1); sal = [t[c == 0]]
        # tres lados: cuatro triangulos
        k = c == 3; a, b, d = t[k].T; ab, bd, da = m[k].T
        sal += [np.stack(q, 1) for q in ((a, ab, da), (ab, b, bd), (da, bd, d), (ab, bd, da))]
        # un lado
        for s in range(3):
            k = (c == 1) & (m[:, s] >= 0); a, b, d = t[k][:, s], t[k][:, (s + 1) % 3], t[k][:, (s + 2) % 3]; x = m[k][:, s]
            sal += [np.stack((a, x, d), 1), np.stack((x, b, d), 1)]
        # dos lados: se queda entero el lado s; la diagonal, la mas corta
        for s in range(3):
            k = (c == 2) & (m[:, s] < 0); a, b, d = t[k][:, s], t[k][:, (s + 1) % 3], t[k][:, (s + 2) % 3]; x, y = m[k][:, (s + 1) % 3], m[k][:, (s + 2) % 3]
            corta = np.linalg.norm(p[a] - p[x], axis=1) < np.linalg.norm(p[b] - p[y], axis=1)
            sal.append(np.stack((y, x, d), 1))
            for z, q in ((corta, ((a, b, x), (a, x, y))), (~corta, ((a, b, y), (b, x, y)))): sal += [np.stack(w, 1)[z] for w in q]
        t = np.concatenate(sal)
    return p, t


def normales(p, t):
    """normal por vertice, pesada por el angulo de cada esquina"""
    fn, _ = caras(p, t); n = np.zeros_like(p)
    for c in range(3):
        a, b = norm(p[t[:, (c + 1) % 3]] - p[t[:, c]]), norm(p[t[:, (c + 2) % 3]] - p[t[:, c]])
        w = np.arccos(np.clip(np.sum(a * b, 1), -1, 1))
        for k in range(3): n[:, k] += np.bincount(t[:, c], w * fn[:, k], len(p))
    return norm(n)


def pesos(p, t):
    """area que toca a cada vertice"""
    _, a = caras(p, t); return np.bincount(t.reshape(-1), np.repeat(a / 3, 3), len(p))


def bordes(t, n):
    """lazos del borde, ordenados y con el sentido de los triangulos: [(indices, cerrado)]"""
    e = np.concatenate([t[:, [0, 1]], t[:, [1, 2]], t[:, [2, 0]]]); k = e[:, 0] * n + e[:, 1]; r = e[:, 1] * n + e[:, 0]
    e = e[~np.isin(k, r)]; sig = {}
    for a, b in e: sig.setdefault(int(a), []).append(int(b))
    out = []
    while sig:
        llegan = {b for v in sig.values() for b in v}; ini = next((a for a in sig if a not in llegan), next(iter(sig))); cad = [ini]; cur = ini
        while cur in sig:
            q = sig[cur].pop()
            if not sig[cur]: del sig[cur]
            cur = q
            if cur == ini: break
            cad.append(cur)
        out.append((np.array(cad), cur == ini))
    return out


class Superficie:
    """Minimos cuadrados moviles: alrededor de cada punto, un polinomio cubico sobre su
    plano tangente ajustado a las muestras cercanas. Cruza las juntas sin notarlas."""
    def __init__(s, p, n, w):
        s.p, s.n, s.w = p, norm(n), w / w.mean(); s.arbol = cKDTree(p)

    def ajusta(s, q, nq, sigma, lote=4000, vecinos=220, mismo=0.35):
        """-> (punto, normal, resto medio) con radio `sigma` (escalar o por punto)"""
        sg = np.broadcast_to(np.asarray(sigma, float), (len(q),)); P, N, E = np.empty_like(q), np.empty_like(q), np.empty(len(q))
        for i in range(0, len(q), lote):
            a = slice(i, i + lote); qa, na, ga = q[a], norm(nq[a]), sg[a]; m = len(qa); k = min(vecinos, len(s.p))
            d, j = s.arbol.query(qa, k=k, workers=8)
            # plano tangente
            h = np.where(np.abs(na[:, :1]) < 0.8, [[1.0, 0, 0]], [[0, 1.0, 0]]); u = norm(np.cross(na, h)); v = np.cross(na, u)
            r = s.p[j] - qa[:, None]; x = np.einsum('mkc,mc->mk', r, u) / ga[:, None]; y = np.einsum('mkc,mc->mk', r, v) / ga[:, None]; z = np.einsum('mkc,mc->mk', r, na)
            co = np.einsum('mkc,mc->mk', s.n[j], na)
            w = s.w[j] * np.exp(-0.5 * (d / ga[:, None]) ** 2) * np.clip((co - mismo) / 0.25, 0, 1)      # solo la misma cara de la chapa
            B = np.stack([np.ones_like(x), x, y, x * x, x * y, y * y, x**3, x * x * y, x * y * y, y**3], -1)
            for vuelta in range(2):
                M = np.einsum('mk,mki,mkj->mij', w, B, B); b = np.einsum('mk,mki,mk->mi', w, B, z)
                tot = np.maximum(w.sum(1), 1e-12); reg = np.array([1e-7, 1e-6, 1e-6] + [2e-3] * 3 + [4e-2] * 4)
                c = np.linalg.solve(M + tot[:, None, None] * np.diag(reg), b[..., None])[..., 0]
                e = z - np.einsum('mki,mi->mk', B, c); rms = np.sqrt((w * e * e).sum(1) / tot)
                if vuelta == 0: w = w / (1 + (e / np.maximum(2.5 * rms[:, None], 2e-4)) ** 2)       # fuera lo que no casa
            P[a] = qa + na * c[:, :1]; N[a] = norm(na - u * (c[:, 1:2] / ga[:, None]) - v * (c[:, 2:3] / ga[:, None])); E[a] = rms
        return P, N, E

    def adapta(s, q, nq, radios=(0.075, 0.050, 0.034, 0.022, 0.014), tope=0.00045, dispersa=0.03):
        """El radio mas grande que explica las muestras: grande donde la chapa es lisa,
        pequeno junto a un pliegue; el paso de uno a otro, gradual."""
        P, N, E = s.ajusta(q, nq, radios[0]); g = np.full(len(q), radios[0]); mal = E > tope
        for r in radios[1:]:
            if not mal.any(): break
            i = np.where(mal)[0]; _, _, e = s.ajusta(q[i], nq[i], r); g[i] = r; mal[i] = e > tope
        # radio suave: media de los vecinos, nunca mas que el minimo local por mucho
        ar = cKDTree(q); d, j = ar.query(q, k=min(40, len(q)), distance_upper_bound=dispersa, workers=8); j = np.where(np.isinf(d), np.arange(len(q))[:, None], j); lg = np.log(g)
        lg = lg[j].min(1)
        for _ in range(4): lg = lg[j].mean(1)
        g = np.exp(lg); P, N, E = s.ajusta(q, nq, g)
        return P, N, E, g


def aclara(p, w, r):
    """Quita muestras a menos de `r` de otra ya elegida (primero las de mas peso); el peso pasa a la que queda."""
    ar = cKDTree(p); vivo = np.ones(len(p), bool); W = w.copy()
    for i in np.argsort(-w):
        if not vivo[i]: continue
        for j in ar.query_ball_point(p[i], r):
            if j != i and vivo[j]: vivo[j] = False; W[i] += w[j]
    return np.where(vivo)[0], W[vivo]


def alisar(p, t, largo=0.016, radios=(0.090, 0.064, 0.045, 0.032, 0.022, 0.015), tope=0.0012, segundo=0.055, registro=print):
    """Chapa gruesa -> malla fina sobre una superficie suave. Devuelve p, n, t, radio usado, cuanto se movio"""
    w = pesos(p, t); n0 = normales(p, t); us = np.unique(t); i, wi = aclara(p[us], w[us], 0.011); S = Superficie(p[us][i], n0[us][i], wi)
    # radio en las muestras (pocas): el mayor que las explica
    q, nq = S.p, S.n; g = np.full(len(q), radios[0]); _, _, E = S.ajusta(q, nq, radios[0]); mal = E > tope
    for r in radios[1:]:
        if not mal.any(): break
        k = np.where(mal)[0]; _, _, e = S.ajusta(q[k], nq[k], r); g[k] = r; mal[k] = e > tope
    ar = cKDTree(q); d, j = ar.query(q, k=14); lg = np.log(g); lg = np.minimum(lg, np.partition(lg[j], 2, axis=1)[:, 2] + 0.3)
    for _ in range(3): lg = 0.5 * lg + 0.5 * lg[j].mean(1)
    idx = np.full(len(p), -1); idx[us] = np.arange(len(us)); q, tq = subdividir(p[us], idx[t], largo); nq = normales(q, tq)
    d, j = ar.query(q, k=8); k = 1 / (d + 0.004); gq = np.exp((lg[j] * k).sum(1) / k.sum(1))
    P, N, E = S.ajusta(q, nq, gq, vecinos=160); mv = np.sum((P - q) * nq, 1); loco = np.abs(mv) > 0.02
    if loco.any(): P[loco] = q[loco]; N[loco] = nq[loco]
    registro('  alisar: %d -> %d vertices, resto p50/99 %.2f/%.2f mm, mueve p1/50/99 %.2f/%.2f/%.2f mm, locos %d, radio p5/50 %.0f/%.0f mm' % (len(us), len(q), *np.percentile(E * 1000, [50, 99]), *np.percentile(mv * 1000, [1, 50, 99]), loco.sum(), *np.percentile(gq * 1000, [5, 50])))
    S2 = Superficie(P, N, pesos(P, tq)); P2, N2, E2 = S2.ajusta(P, N, np.minimum(gq * 0.8, segundo), vecinos=240); mv2 = np.abs(np.sum((P2 - P) * N, 1)); loco = mv2 > 0.01
    if loco.any(): P2[loco] = P[loco]; N2[loco] = N[loco]
    return P2, norm(N2), tq, gq, np.sum((P2 - q) * nq, 1)


# ---------------------------------------------------------------- contornos
def suaviza_curva(c, s, sig):
    """regresion cuadratica local a lo largo del arco `s` (con radio por punto)"""
    out = np.empty_like(c)
    for i in range(len(c)):
        g = sig[i]; k = np.abs(s - s[i]) < 3 * g; u = (s[k] - s[i]) / g; w = np.exp(-0.5 * u * u); B = np.stack([np.ones_like(u), u, u * u], 1)
        M = (B * w[:, None]).T @ B + np.diag([1e-9, 1e-5, 2e-3]) * w.sum(); out[i] = np.linalg.solve(M, (B * w[:, None]).T @ c[k])[0]
    return out


def esquinas(c, cerrado, brazo=0.014, grados=30.0):
    """indices de los vertices donde el contorno dobla de verdad"""
    n = len(c); d = np.linalg.norm(np.diff(np.vstack([c, c[:1]]), axis=0), axis=1); s = np.r_[0, np.cumsum(d)]; L = s[-1] if cerrado else s[-2]; a = np.zeros(n)
    q = np.vstack([c, c[:1]]) if cerrado else c; sq = s if cerrado else s[:-1]
    en = lambda x: np.stack([np.interp(x % L if cerrado else np.clip(x, 0, L), sq, q[:, k]) for k in range(3)], -1)
    x = s[:-1]; u, v = norm(c - en(x - brazo)), norm(en(x + brazo) - c); a = np.degrees(np.arccos(np.clip(np.sum(u * v, 1), -1, 1)))
    if not cerrado: a[(x < brazo) | (x > L - brazo)] = 0
    out = []
    for i in np.argsort(-a):
        if a[i] < grados: break
        if all(min(abs(x[i] - x[j]), (L - abs(x[i] - x[j])) if cerrado else 9) > brazo * 1.2 for j in out): out.append(int(i))
    return sorted(out), a


def contorno_suave(c, cerrado, tope=0.0009, radios=(0.110, 0.075, 0.050, 0.032, 0.020, 0.012)):
    """Contorno de poligonal a curva; las esquinas se quedan donde estan. Devuelve la nueva posicion de cada vertice"""
    es, _ = esquinas(c, cerrado); n = len(c); out = c.copy()
    if cerrado and not es: tramos = [np.arange(-n, 2 * n)]
    elif cerrado: tramos = [np.arange(a, b + 1) for a, b in zip(es, es[1:] + [es[0] + n])]
    else: k = sorted({0, n - 1, *es}); tramos = [np.arange(a, b + 1) for a, b in zip(k[:-1], k[1:])]
    for tr in tramos:
        q = c[tr % n]; s = np.r_[0, np.cumsum(np.linalg.norm(np.diff(q, axis=0), axis=1))]
        if len(tr) < 4 or s[-1] < 0.006: continue
        vuelta = cerrado and not es; g = np.full(len(q), min(radios[0], max(s[-1] / 3, 0.006))); r = suaviza_curva(q, s, g); mal = np.linalg.norm(r - q, axis=1) > tope
        for rr in radios[1:]:
            if not mal.any(): break
            if rr >= g.max(): continue
            zona = np.array([mal[np.abs(s - x) < 2 * rr].any() for x in s]); g[zona] = np.minimum(g[zona], rr); r = suaviza_curva(q, s, g); mal = np.linalg.norm(r - q, axis=1) > tope
        lg = np.log(g)
        for _ in range(3): lg = np.array([lg[np.abs(s - x) < 0.03].mean() for x in s])
        r = suaviza_curva(q, s, np.minimum(np.exp(lg), g * 1.6))
        if vuelta: out[:] = r[n:2 * n]
        else:       # extremos quietos
            f = np.clip(np.minimum(s, s[-1] - s) / 0.012, 0, 1)[:, None]; r = q + (r - q) * f; out[tr % n] = r
    return out


# ---------------------------------------------------------------- costuras, juntas y labios
def compacta(p, t):
    us, inv = np.unique(t, return_inverse=True); return p[us], inv.reshape(-1, 3)


def sella(p, t, tol=0.00035, vueltas=6):
    """Cose las grietas: une los vertices de borde casi iguales y parte las aristas sobre las que cae otro vertice."""
    for _ in range(vueltas):
        e = np.concatenate([t[:, [0, 1]], t[:, [1, 2]], t[:, [2, 0]]]); dueno = np.tile(np.arange(len(t)), 3); n = len(p); k = e[:, 0] * n + e[:, 1]; b = ~np.isin(k, e[:, 1] * n + e[:, 0]); eb, db = e[b], dueno[b]
        vb = np.unique(eb); ar = cKDTree(p[vb]); par = ar.query_pairs(tol, output_type='ndarray')
        if len(par):
            lab = connected_components(coo_matrix((np.ones(len(par)), (par[:, 0], par[:, 1])), (len(vb), len(vb))), directed=False)[1]; prim = np.full(lab.max() + 1, -1)
            for i in range(len(vb) - 1, -1, -1): prim[lab[i]] = vb[i]
            m = np.arange(n); m[vb] = prim[lab]; t2 = limpia(m[t])
            if len(np.unique(t2)) < len(np.unique(t)): t = t2; continue
        # vertices sobre aristas ajenas
        a, d = p[eb[:, 0]], p[eb[:, 1]] - p[eb[:, 0]]; L = np.linalg.norm(d, axis=1); corte = {}
        for i, cand in enumerate(ar.query_ball_point(a + d / 2, L / 2 + tol)):
            for c in cand:
                v = vb[c]
                if v == eb[i, 0] or v == eb[i, 1]: continue
                s = np.dot(p[v] - a[i], d[i]) / max(L[i] ** 2, 1e-18)
                if tol < s * L[i] < L[i] - tol and np.linalg.norm(p[v] - a[i] - d[i] * s) < tol: corte.setdefault(int(db[i]), []).append((int(eb[i, 0]), int(eb[i, 1]), s, int(v)))
        if not corte: break
        quita = np.zeros(len(t), bool); mas = []
        for tr, cs in corte.items():
            x, y = cs[0][:2]; q = [c for c in cs if c[0] == x and c[1] == y]; z = [w for w in t[tr] if w != x and w != y][0]; quita[tr] = True; cad = [x] + [c[3] for c in sorted(q, key=lambda c: c[2])] + [y]
            mas += [(u, w, z) for u, w in zip(cad[:-1], cad[1:])]
        t = limpia(np.concatenate([t[~quita], np.array(mas, np.int64)]))
    return p, t


def paneles(t, n):
    """numero de panel por vertice (-1 si no se usa)"""
    c = connected_components(coo_matrix((np.ones(len(t) * 2), (np.r_[t[:, 0], t[:, 0]], np.r_[t[:, 1], t[:, 2]])), (n, n)), directed=False)[1]; us = np.zeros(n, bool); us[t] = True
    k = np.full(n, -1); u, inv = np.unique(c[us], return_inverse=True); k[us] = inv; return k


def mueve_borde(p, t, ids, des, alcance=0.045):
    """Lleva el desplazamiento de los vertices de borde `ids` hacia el interior, apagandolo con la distancia."""
    pan = paneles(t, len(p)); q = p.copy(); todos = np.unique(t)
    for k in np.unique(pan[ids]):
        m = pan[ids] == k; v = todos[pan[todos] == k]; ar = cKDTree(p[ids[m]]); d, j = ar.query(p[v], k=min(6, m.sum())); d = d.reshape(len(v), -1); j = j.reshape(len(v), -1)
        w = 1 / (d + 1e-5) ** 2; dd = (des[m][j] * w[..., None]).sum(1) / w.sum(1)[:, None]; f = np.clip(1 - d[:, 0] / alcance, 0, 1); q[v] = p[v] + dd * (f * f * (3 - 2 * f))[:, None]
    q[ids] = p[ids] + des; return q


def iguala_juntas(p, n, t, objetivo=0.0065, hasta=0.026, sigma=0.022):
    """Los bordes de dos paneles enfrentados, a la misma distancia en toda la junta"""
    pan = paneles(t, len(p)); L = bordes(t, len(p)); I = np.concatenate([i for i, _ in L]); K = pan[I]; Q = p[I]; des = np.zeros((len(I), 3)); val = np.zeros(len(I), bool)
    for k in np.unique(K):
        m = K == k; o = np.where(~m)[0]; d, j = cKDTree(Q[o]).query(Q[m]); mira = norm(Q[o][j] - Q[m]); w = np.where(m)[0]
        ok = (d < hasta) & (np.sum(n[I[w]] * n[I[o][j]], 1) > 0.6); des[w[ok]] = mira[ok] * ((d[ok] - objetivo) / 2)[:, None]; val[w[ok]] = True
    a = 0; out = np.zeros_like(des)
    for i, cerr in L:       # suave a lo largo del borde
        s = slice(a, a + len(i)); q = Q[s]; x = np.r_[0, np.cumsum(np.linalg.norm(np.diff(q, axis=0), axis=1))]; Lt = x[-1] + np.linalg.norm(q[0] - q[-1]); dx = np.abs(x[:, None] - x[None]); dx = np.minimum(dx, Lt - dx) if cerr else dx
        w = np.exp(-0.5 * (dx / sigma) ** 2) * np.where(val[s], 1.0, 0.25)[None]; g = w @ np.where(val[s][:, None], des[s], 0) / np.maximum(w.sum(1), 1e-9)[:, None]; out[s] = g; a += len(i)
    out -= n[I] * np.sum(out * n[I], 1, keepdims=True); return I, out, val


def labio(p, n, lazo, cerrado, radio=0.0015, pared=0.006, pasos=4, vuelo=0.0, abre=0.0):
    """Borde doblado de la chapa: cuarto de circulo y pared hacia dentro; `vuelo` añade una pestana que pasa
    por debajo del panel vecino. Devuelve (v, t, n, fila de cada triangulo): filas < pasos+1 van pintadas."""
    q, m = p[lazo], norm(n[lazo]); k = len(q); ant, sig = (np.roll(q, 1, 0), np.roll(q, -1, 0)) if cerrado else (np.vstack([q[:1], q[:-1]]), np.vstack([q[1:], q[-1:]]))
    e1, e2 = norm(q - ant), norm(sig - q)
    if not cerrado: e1[0] = e2[0]; e2[-1] = e1[-1]
    f1, f2 = norm(np.cross(e1, m)), norm(np.cross(e2, m)); T = norm(f1 + f2); T = norm(T - m * np.sum(T * m, 1, keepdims=True)); ing = 1 / np.clip(np.sum(T * f1, 1), 0.5, 1)      # hacia fuera del panel (borde en sentido de los triangulos)
    ang = np.linspace(0, np.pi / 2, pasos + 1); F, G = [], []
    for a in ang: F.append(q - m * radio * (1 - np.cos(a)) + T * (radio * np.sin(a) * ing)[:, None]); G.append(norm(m * np.cos(a) + T * np.sin(a)))
    u = F[-1]; F.append(u - m * pared * 0.45 + T * abre * 0.45); G.append(T); F.append(u - m * pared + T * abre); G.append(T)
    if vuelo > 0: F += [F[-1].copy(), F[-1] + T * vuelo * ing[:, None] - m * 0.0006]; G += [m, m]
    V, NN = np.concatenate(F), np.concatenate(G); r = len(F); c = k if cerrado else k - 1; i = np.arange(c); j = (i + 1) % k; t, fila = [], []
    for a in range(r - 1):
        if vuelo > 0 and a == r - 3: continue
        A, B, C, D = a * k + i, a * k + j, (a + 1) * k + j, (a + 1) * k + i; t += [np.stack([A, D, C], 1), np.stack([A, C, B], 1)]; fila += [np.full(2 * c, a)]
    t = np.concatenate(t); fn, ar = caras(V, t); mal = np.sum(fn * NN[t].sum(1), 1) < 0; t[mal] = t[mal][:, ::-1]; ok = ar > 1e-13
    return V, t[ok], NN, np.concatenate(fila)[ok]


def tapa_lazo(p, lz):
    """Triangula un lazo pequeno (o una rendija sin anchura) con el menor area y las diagonales mas cortas"""
    n = len(lz); q = p[lz]; D = np.linalg.norm(q[:, None] - q[None], axis=2)
    coste = np.zeros((n, n)); elige = np.zeros((n, n), int)
    for h in range(2, n):
        for i in range(n - h):
            j = i + h; k = np.arange(i + 1, j); a = np.linalg.norm(np.cross(q[k] - q[i], q[j] - q[i]), axis=1) / 2; c = coste[i, k] + coste[k, j] + a + 0.002 * (D[i, k] + D[k, j]); b = int(np.argmin(c)); coste[i, j] = c[b]; elige[i, j] = k[b]
    out = []; pila = [(0, n - 1)]
    while pila:
        i, j = pila.pop()
        if j - i < 2: continue
        k = elige[i, j]; out.append((lz[j], lz[k], lz[i])); pila += [(i, k), (k, j)]
    return np.array(out, np.int64)          # sentido contrario al del borde: igual que los triangulos vecinos


def tapa_rendijas(p, t, largo=0.25, ancho=0.003):
    """Cierra los agujeros pequenos y las rendijas; los huecos de verdad (faros, tomas) se quedan"""
    mas = []
    for i, cerr in bordes(t, len(p)):
        if not cerr or len(i) < 3: continue
        q = p[i]; l = np.linalg.norm(q - np.roll(q, -1, 0), axis=1).sum(); a = np.linalg.norm(np.cross(q - q[0], np.roll(q, -1, 0) - q[0]).sum(0)) / 2
        if len(i) < 90 and (l < largo or 2 * a / l < ancho): mas.append(tapa_lazo(p, i))
    return limpia(np.concatenate([t] + mas)) if mas else t
