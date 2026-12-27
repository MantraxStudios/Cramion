# Esqueleto de los brazos en primera persona: pesos, cinematica directa, IK de dos huesos y agarre automatico
# (los dedos se cierran contra la superficie del arma minimizando huecos y cruces). Ejes de Blender.
import numpy as np
from scipy.optimize import minimize
from scipy.sparse import coo_matrix
from scipy.spatial import cKDTree
from scipy.spatial.transform import Rotation as Rot

from manoguante import DEDOS, Mano, paso, uni

ESP = np.diag([-1.0, 1, 1])


def tr(v):
    m = np.eye(4)
    m[:3, 3] = v
    return m


def giro(eje, ang, centro=(0, 0, 0)):
    c = np.asarray(centro, float)
    m = np.eye(4)
    m[:3, :3] = Rot.from_rotvec(np.asarray(eje, float) * ang).as_matrix()
    m[:3, 3] = c - m[:3, :3] @ c
    return m


def marco(x, y, z, o):
    m = np.eye(4)
    m[:3, 0], m[:3, 1], m[:3, 2], m[:3, 3] = x, y, z, o
    return m


def orto(m):
    """Quita la deriva de una rotacion."""
    m = m.copy()
    u, _, v = np.linalg.svd(m[:3, :3])
    m[:3, :3] = u @ v
    return m


class Brazo:
    """Un brazo en reposo. lado: 'd' (derecho) o 'i' (izquierdo, en espejo)."""

    def __init__(self, mano: Mano, lado):
        self.lado = lado
        s = 1.0 if lado == 'd' else -1.0
        self.s = s
        e = np.array([s, 1, 1.0])
        self.muneca, self.codo, self.hombro = mano.muneca * e, mano.codo * e, mano.hombro * e
        self.dedo = {k: v * e for k, v in mano.dedo.items()}
        # Los ejes de giro son pseudovectores: en el espejo cambian de signo.
        self.eje = {k: v * e * s for k, v in mano.eje.items()}
        self.largo, self.dorso, self.lateral = mano.largo * e, mano.dorso * e, mano.lateral * e
        self.abd = {k: self.dorso.copy() * s for k in DEDOS[1:]}  # separar dedos: giro sobre el dorso
        # Pulgar: tres ejes en la base
        q = self.dedo['pulgar']
        f = uni(q[1] - q[0])
        e1 = self.eje['pulgar']
        e1 = uni(e1 - f * np.dot(e1, f))
        self.p_ejes = (e1, uni(np.cross(f, e1)), f)
        # Marco de la mano en reposo (columnas: lateral hacia el pulgar, largo hacia los dedos, dorso)
        self.marco_mano = marco(self.lateral, self.largo, self.dorso, self.muneca)

    def dedos(self, G, ang):
        """Transformaciones globales de cada falange. G: la de la mano (reposo -> pose). ang: dict dedo -> angulos."""
        out = {}
        for k in DEDOS:
            q = self.dedo[k]
            a = ang[k]
            if k == 'pulgar':
                e1, e2, e3 = self.p_ejes
                M = G @ giro(e2, a[1], q[0]) @ giro(e1, a[0], q[0]) @ giro(e3, a[2], q[0])
                A = M
                B = A @ giro(self.eje[k], a[3], q[1])
                C = B @ giro(self.eje[k], a[4], q[2])
            else:
                A = G @ giro(self.abd[k], a[0], q[0]) @ giro(self.eje[k], a[1], q[0])
                B = A @ giro(self.eje[k], a[2], q[1])
                C = B @ giro(self.eje[k], a[3], q[2])
            out[k] = (A, B, C)
        return out

    def brazo(self, G, hombro, codo_hacia, largo_a=None, largo_b=None):
        """IK de dos huesos: G de la mano, posicion del hombro y hacia donde sale el codo. Devuelve G de brazo, antebrazo y giro."""
        w = (G @ np.append(self.muneca, 1))[:3]
        la = np.linalg.norm(self.codo - self.muneca)
        lb = np.linalg.norm(self.hombro - self.codo)
        d = w - hombro
        L = np.linalg.norm(d)
        n = d / L
        L2 = min(L, (la + lb) * 0.998)
        hombro = w - n * L2  # si no llega, el hombro acompana (no se ve)
        x = (lb * lb - la * la + L2 * L2) / (2 * L2)
        h = np.sqrt(max(lb * lb - x * x, 0))
        p = np.asarray(codo_hacia, float)
        p = uni(p - n * np.dot(p, n))
        c = hombro + n * x + p * h
        # Marco en reposo y en pose: eje del hueso y normal del plano del codo
        r_n = uni(np.cross(self.hombro - self.codo, self.muneca - self.codo) + 1e-4 * np.cross(self.largo, self.dorso))
        # En reposo el brazo esta casi recto: el plano del codo lo marca la bisagra (dorso de la mano x eje)
        ab = uni(self.muneca - self.codo)
        bis = uni(np.cross(ab, self.dorso))
        r_n = uni(bis - ab * np.dot(bis, ab))
        p_n = uni(np.cross(hombro - c, w - c))
        # signo: la bisagra en reposo y en pose deben coincidir segun el lado
        p_n = p_n * self.s_bisagra

        def pose(a0, b0, a1, b1, n0, n1):
            f0, f1 = uni(b0 - a0), uni(b1 - a1)
            m0 = uni(n0 - f0 * np.dot(n0, f0))
            m1 = uni(n1 - f1 * np.dot(n1, f1))
            R0 = np.stack([m0, f0, np.cross(m0, f0)], 1)
            R1 = np.stack([m1, f1, np.cross(m1, f1)], 1)
            M = np.eye(4)
            M[:3, :3] = R1 @ R0.T
            M[:3, 3] = a1 - M[:3, :3] @ a0
            return M
        A = pose(self.codo, self.muneca, c, w, r_n, p_n)            # antebrazo
        ab0 = uni(self.codo - self.hombro)
        r_n2 = uni(r_n - ab0 * np.dot(r_n, ab0))
        Bz = pose(self.hombro, self.codo, hombro, c, r_n2, p_n)     # brazo
        # Giro: la torsion de la mano respecto al antebrazo, repartida
        f1 = uni(w - c)
        rel = G[:3, :3] @ A[:3, :3].T
        q = Rot.from_matrix(rel).as_quat()
        t = 2 * np.arctan2(np.dot(q[:3], f1), q[3])
        t = (t + np.pi) % (2 * np.pi) - np.pi
        T = giro(f1, t * 0.8, w) @ A
        return Bz, A, T, c, hombro, t

    s_bisagra = 1.0


def pesos_guante(mano: Mano, P, F):
    """Pesos del guante (brazo derecho en reposo) sobre: 0 giro, 1 mano, 2.. dedos x3."""
    n = len(P)
    dedo, tramo, t, dist, ang = mano.coord(P)
    W = np.zeros((n, 2 + 15))
    L = np.array([np.linalg.norm(np.diff(mano.dedo[k], axis=0), axis=1) * 1000 for k in DEDOS])
    for j in range(5):
        for i in range(3):
            q = (dedo == j) & (tramo == i)
            if not q.any():
                continue
            ini = t[q] * L[j, i]
            fin = (1 - t[q]) * L[j, i]
            r0 = 6.5 if i else (13.0 if j else 16.0)
            prev = 0.5 * (1 - np.clip(ini / r0, -1, 1))
            sig = 0.5 * (1 - np.clip(fin / 6.5, -1, 1)) if i < 2 else np.zeros(q.sum())
            prev = prev * prev * (3 - 2 * prev)
            sig = sig * sig * (3 - 2 * sig)
            yo = np.clip(1 - prev - sig, 0, 1)
            if j == 0 and i == 0:  # el metacarpo del pulgar mueve la base solo cerca de su eje
                cerca = paso(0.030, 0.013, dist[q])
                sig *= cerca
                yo *= cerca
                prev = 1 - yo - sig
            idx = np.where(q)[0]
            W[idx, 2 + j * 3 + i] += yo
            W[idx, (2 + j * 3 + i - 1) if i else 1] += prev
            if i < 2:
                W[idx, 2 + j * 3 + i + 1] += sig
    h = (P - mano.muneca) @ mano.largo * 1000
    gi = paso(12, -16, h)
    W *= (1 - gi)[:, None]
    W[:, 0] += gi
    return suaviza(W, F, P, 10)


def adyacencia(F, P):
    """Laplaciano sobre vertices soldados por posicion (el atlas parte la malla)."""
    _, inv = np.unique(np.round(P * 1e5).astype(np.int64), axis=0, return_inverse=True)
    inv = inv.reshape(-1)
    e = np.concatenate([F[:, [0, 1]], F[:, [1, 2]], F[:, [2, 0]]])
    a, b = inv[e[:, 0]], inv[e[:, 1]]
    m = inv.max() + 1
    A = coo_matrix((np.ones(len(a) * 2), (np.concatenate([a, b]), np.concatenate([b, a]))), (m, m)).tocsr()
    A.data[:] = 1
    g = np.asarray(A.sum(1)).ravel()
    return A, g, inv


def suaviza(W, F, P, vueltas, lam=0.5):
    A, g, inv = adyacencia(F, P)
    m = A.shape[0]
    X = np.zeros((m, W.shape[1]))
    c = np.bincount(inv, minlength=m)
    np.add.at(X, inv, W)
    X /= c[:, None]
    for _ in range(vueltas):
        X = X * (1 - lam) + lam * (A @ X) / np.maximum(g, 1)[:, None]
    X = X[inv]
    return X / X.sum(1, keepdims=True)


def cuatro(W, ids):
    """Los cuatro pesos mayores: indices de hueso (ids) y pesos."""
    o = np.argsort(-W, axis=1)[:, :4]
    w = np.take_along_axis(W, o, 1)
    w = np.where(w < 0.004, 0, w)
    w /= w.sum(1, keepdims=True)
    return np.asarray(ids)[o], w


class Superficie:
    """Distancia con signo aproximada a una malla (muestras con normal)."""

    def __init__(self, partes, paso_m=0.0011, caja=None):
        S, K = [], []
        rs = np.random.RandomState(1)
        for P, I in partes:
            a, b, c = P[I[:, 0]], P[I[:, 1]], P[I[:, 2]]
            n = np.cross(b - a, c - a)
            ar = np.linalg.norm(n, axis=1) / 2
            ok = ar > 1e-12
            a, b, c, n, ar = a[ok], b[ok], c[ok], n[ok], ar[ok]
            n = n / (2 * ar[:, None])
            k = np.maximum(1, np.round(ar / paso_m ** 2 + rs.rand(len(ar)) - 0.5)).astype(int)
            i = np.repeat(np.arange(len(ar)), k)
            u = rs.rand(len(i), 2)
            f = u.sum(1) > 1
            u[f] = 1 - u[f]
            S.append(a[i] + (b - a)[i] * u[:, :1] + (c - a)[i] * u[:, 1:])
            K.append(n[i])
        S, K = np.concatenate(S), np.concatenate(K)
        if caja is not None:
            q = ((S > caja[0]) & (S < caja[1])).all(1)
            S, K = S[q], K[q]
        self.S, self.K = S, K
        self.t = cKDTree(S)

    def sd(self, X):
        d, i = self.t.query(X, k=6)
        r = X[:, None] - self.S[i]
        s = (r * self.K[i]).sum(2)
        # vota con los vecinos: dentro si la mayoria ve el punto por detras
        dentro = (s < 0).sum(1) >= 4
        return np.where(dentro, -d[:, 0], d[:, 0]), self.K[i[:, 0]]


def aplica(M, W, P):
    """LBS: M (k,4,4), W (n,k), P (n,3)."""
    T = np.tensordot(W, M, (1, 0))
    return np.einsum('nij,nj->ni', T[:, :3, :3], P) + T[:, :3, 3]


NOMBRES_DEDO = [f'{k}{i + 1}' for k in DEDOS for i in range(3)]


class Agarre:
    """Busca la pose de la mano y los dedos contra una superficie."""

    def __init__(self, brazo: Brazo, mano: Mano, P, N, W, sup: Superficie, semilla=0):
        """P, N, W: guante derecho en reposo (se refleja si hace falta)."""
        self.b, self.sup = brazo, sup
        dedo, tramo, t, dist, ang = mano.coord(P)
        self.dorsal = (N @ mano.dorso)
        palma = np.where((dedo >= 0) & (W[:, 2:].max(1) > 0.5), np.abs(ang) > 1.9, (N @ mano.dorso) < -0.35)
        rs = np.random.RandomState(semilla)
        q = np.where(W[:, 0] < 0.3)[0]
        q = rs.choice(q, 1100, replace=False)
        e = np.array([brazo.s, 1, 1])
        self.P, self.W = P[q] * e, W[q]
        self.palma = palma[q]
        self.dedo = np.where(W[q, 2:].max(1) > 0.5, W[q, 2:].argmax(1) // 3, -1)
        self.tramo = W[q, 2:].argmax(1) % 3

    def abre(self, x):
        """Vector de parametros -> G de la mano y angulos."""
        G = marco_a_g(self.G0, x[:6], self.b.muneca)
        a = {'pulgar': x[6:11]}
        for j, k in enumerate(DEDOS[1:]):
            a[k] = x[11 + j * 4:15 + j * 4]
        return G, a

    def mats(self, G, a):
        d = self.b.dedos(G, a)
        return np.stack([G, G] + [d[k][i] for k in DEDOS for i in range(3)])

    def energia(self, x, usa, meta, atrae=1.0):
        G, a = self.abre(x)
        M = self.mats(G, a)
        X = aplica(M, self.W, self.P)
        sd, _ = self.sup.sd(X)
        mm = sd * 1000
        pen = np.clip(-mm - 0.3, 0, 12)
        E = 3.0 * self.k_pen * (pen ** 2).sum() / 40
        w = usa[self.dedo] * self.palma
        c = np.clip(mm, 0, 22)
        E += atrae * (w * c ** 1.4).sum() / 60
        for (k, i, off, obj, peso) in meta:  # punto del guante pegado a una falange que debe tocar un sitio
            p = (M[2 + DEDOS.index(k) * 3 + i] @ np.append(off, 1))[:3]
            E += peso * ((p - obj) * 1000 @ ((p - obj) * 1000)) / 10
        # Naturalidad: angulos dentro de su rango y coordinados
        for j, k in enumerate(DEDOS[1:]):
            q = np.degrees(a[k])
            E += 0.010 * (q[3] - 0.62 * q[2]) ** 2 + 0.02 * q[0] ** 2
            E += 0.05 * (np.clip(-q[1] - 8, 0, None) ** 2 + np.clip(q[1] - 88, 0, None) ** 2 + np.clip(-q[2], 0, None) ** 2 + np.clip(q[2] - 105, 0, None) ** 2 + np.clip(-q[3], 0, None) ** 2 + np.clip(q[3] - 75, 0, None) ** 2)
        for j in range(3):  # dedos vecinos parecidos
            q0, q1 = np.degrees(a[DEDOS[1 + j]]), np.degrees(a[DEDOS[2 + j]])
            if usa[1 + j] > 0 and usa[2 + j] > 0:
                E += 0.0035 * ((q0[1:] - q1[1:]) ** 2).sum()
        q = np.degrees(a['pulgar'])
        E += 0.004 * (q[0] ** 2 + q[1] ** 2) + 0.012 * q[2] ** 2 + 0.05 * (np.clip(-q[3] - 5, 0, None) ** 2 + np.clip(q[3] - 60, 0, None) ** 2 + np.clip(-q[4] - 10, 0, None) ** 2 + np.clip(q[4] - 75, 0, None) ** 2)
        # sitio de la muneca: no lejos de la propuesta
        E += self.k_pos * ((x[:3] * 1000) ** 2).sum() + self.k_rot * (np.degrees(x[3:6]) ** 2).sum()
        return E

    k_pen = 1.0

    def busca(self, G0, a0, usa, meta=(), k_pos=0.02, k_rot=0.02, vueltas=3, atrae=1.0, dice='', previos=()):
        """previos: dedos que primero se llevan a su meta sin mirar los cruces."""
        self.G0, self.k_pos, self.k_rot = G0, k_pos, k_rot
        usa = np.append(np.asarray(usa, float), 1.0 if usa is not None else 0)  # el ultimo: la palma (-1)
        x = np.concatenate([np.zeros(6), a0['pulgar']] + [a0[k] for k in DEDOS[1:]])
        esc = np.concatenate([[0.01] * 3, [0.12] * 3, [0.3] * (len(x) - 6)])
        f = lambda y: self.energia(x0 + y * esc, usa, meta, atrae)  # noqa: E731
        for k in previos:
            j = DEDOS.index(k)
            qi = np.arange(6, 11) if j == 0 else np.arange(7 + j * 4, 11 + j * 4)
            mk = [m for m in meta if m[0] == k]

            def g(y, x=x):
                z = x.copy()
                z[qi] += y
                G, a = self.abre(z)
                Mz = self.mats(G, a)
                e = 0.0
                for (kk, i, off, obj, peso) in mk:
                    p = (Mz[2 + DEDOS.index(kk) * 3 + i] @ np.append(off, 1))[:3]
                    e += peso * (((p - obj) * 1000) ** 2).sum()
                ang = np.degrees(z[qi])
                e += 0.002 * (ang ** 2).sum() + (0.2 * (np.clip(-ang[-3:], 0, None) ** 2).sum())
                return e
            mejor = min((minimize(g, y0, method='Powell', options={'maxiter': 40}) for y0 in (np.zeros(len(qi)), np.full(len(qi), 0.4), np.full(len(qi), -0.4))), key=lambda r: r.fun)
            x[qi] += mejor.x
            print('   previo', k, round(mejor.fun, 2), np.degrees(x[qi]).round(0))
        for v in range(vueltas):
            x0 = x
            r = minimize(f, np.zeros(len(x)), method='L-BFGS-B', options={'maxiter': 60, 'eps': 0.02 if v == 0 else 0.006, 'maxfun': 4000})
            x = x0 + r.x * esc
        print('AGARRE', dice, 'E', round(r.fun, 2), 'mueve mm', (x[:3] * 1000).round(1), 'gira', np.degrees(x[3:6]).round(1))
        G, a = self.abre(x)
        for k in DEDOS:
            print('   ', k, np.degrees(a[k]).round(0))
        return G, a


def marco_a_g(G0, d, muneca):
    """Mueve G0 (4x4) con un desplazamiento y un giro alrededor de la muneca ya puesta."""
    w = (G0 @ np.append(muneca, 1))[:3]
    R = np.eye(4)
    R[:3, :3] = Rot.from_rotvec(d[3:6]).as_matrix()
    return tr(w + d[:3]) @ R @ tr(-w) @ G0


def mano_en(brazo, lateral, largo, mcp_corazon):
    """G de la mano con el pulgar hacia `lateral`, los dedos hacia `largo` y el nudillo del corazon en un punto."""
    T = uni(np.asarray(lateral, float))
    L = np.asarray(largo, float)
    L = uni(L - T * np.dot(L, T))
    D = np.cross(L, T) if brazo.lado == 'd' else np.cross(T, L)
    r = brazo.marco_mano
    R = np.stack([T, L, D], 1) @ np.linalg.inv(np.stack([brazo.lateral, uni(brazo.largo - brazo.lateral * np.dot(brazo.largo, brazo.lateral)), brazo.dorso], 1))
    u, _, v = np.linalg.svd(R)
    G = np.eye(4)
    G[:3, :3] = u @ v
    G[:3, 3] = np.asarray(mcp_corazon, float) - G[:3, :3] @ brazo.dedo['corazon'][0]
    return G
