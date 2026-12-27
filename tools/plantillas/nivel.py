# Geometria y descripcion de los niveles de las plantillas de accion (solo numpy).
#   Obra    muros con huecos, losas, perfiles de acero, cerchas, escaleras, barandillas, ventanas y contenedores,
#           agrupados en trozos (un nodo del GLB por trozo y superficie, para el recorte y para saber que se pisa o se dispara).
#   Nivel   lo que no es obra: objetos, luces, calcomanias, coberturas, rutas... en nivel.json (ya en los ejes del motor).
# Se trabaja en los ejes de Blender: x este, y norte, z arriba, metros. Las UV van en metros (el .crmat pone el tamano).
import json
import math
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from glb import Glb

X, Y, Z = np.eye(3)


def ruido2(p, escala, semilla=0):
    """Ruido de valor suave en 3D (0..1) para manchas grandes."""
    q = np.asarray(p, float) / escala + 1000.0 + semilla * 17.13
    i = np.floor(q).astype(np.int64)
    f = q - i
    f = f * f * (3 - 2 * f)

    def h(a):
        n = (a[:, 0] * 73856093) ^ (a[:, 1] * 19349663) ^ (a[:, 2] * 83492791) ^ (semilla * 2654435761)
        n = (n ^ (n >> 13)) * 1274126177
        return ((n ^ (n >> 16)) & 0xFFFF) / 65535.0
    s = 0
    for a in (0, 1):
        for b in (0, 1):
            for c in (0, 1):
                w = (f[:, 0] if a else 1 - f[:, 0]) * (f[:, 1] if b else 1 - f[:, 1]) * (f[:, 2] if c else 1 - f[:, 2])
                s = s + w * h(i + np.array([a, b, c]))
    return s


def giro_z(g):
    c, s = math.cos(math.radians(g)), math.sin(math.radians(g))
    return np.array([[c, -s, 0], [s, c, 0], [0, 0, 1.0]])


class Obra:
    def __init__(self):
        self.trozos = {}
        self.clave = ('Obra', 'Hormigon', 0.0)
        self.rampas = []  # escaleras: (abajo, arriba, ancho); ver Nivel.rampa
        self.M = np.eye(4)
        self.pila = []
        self.muros = []  # tramos (ax, ay, bx, by, z0) para oscurecer el suelo junto a ellos

    # --- Estado ---
    def en(self, trozo, superficie, suelo=0.0):
        """Los siguientes van a este trozo; `superficie` es la etiqueta (sonido, impactos); `suelo` su cota (suciedad)."""
        self.clave = (trozo, superficie, float(suelo))
        return self

    def mete(self, T=(0, 0, 0), giro=0.0, S=(1, 1, 1)):
        M = np.eye(4)
        M[:3, :3] = giro_z(giro) * np.asarray(S, float)
        M[:3, 3] = T
        self.pila.append(self.M)
        self.M = self.M @ M

    def saca(self):
        self.M = self.pila.pop()

    # --- Piezas ---
    def malla(self, mat, P, N, UV, I, C=None):
        P, N, UV, I = np.asarray(P, float), np.asarray(N, float), np.asarray(UV, float), np.asarray(I, np.int64).reshape(-1, 3)
        R = self.M[:3, :3]
        P = P @ R.T + self.M[:3, 3]
        N = N @ np.linalg.inv(R)
        N /= np.maximum(np.linalg.norm(N, axis=1, keepdims=True), 1e-9)
        if np.linalg.det(R) < 0:
            I = I[:, ::-1]
        d = self.trozos.setdefault(self.clave, {}).setdefault(mat, {'P': [], 'N': [], 'UV': [], 'I': [], 'C': [], 'n': 0})
        d['P'].append(P), d['N'].append(N), d['UV'].append(UV), d['I'].append(I + d['n'])
        d['C'].append(np.ones((len(P), 1)) if C is None else np.asarray(C, float).reshape(-1, 1))
        d['n'] += len(P)

    def cara(self, mat, o, u, v, lu, lv, paso=1.0, uv=None, C=None):
        """Rectangulo desde `o` hacia `u` (lu metros) y `v` (lv); su normal es u x v. UV en metros, seguidas en el mundo."""
        if lu <= 1e-5 or lv <= 1e-5:
            return
        o, u, v = np.asarray(o, float), np.asarray(u, float), np.asarray(v, float)

        def corte(ini, largo):
            # Cortes en una rejilla del mundo: las piezas vecinas comparten vertices.
            a = np.arange(math.floor(ini / paso) + 1, math.ceil((ini + largo) / paso)) * paso - ini
            return np.unique(np.round(np.concatenate([[0], a[(a > 1e-3) & (a < largo - 1e-3)], [largo]]), 5))
        a, b = corte(o @ u, lu), corte(o @ v, lv)
        ga, gb = np.meshgrid(a, b, indexing='ij')
        P = o + ga.reshape(-1, 1) * u + gb.reshape(-1, 1) * v
        W = P @ self.M[:3, :3].T + self.M[:3, 3] if uv == 'mundo' else P
        UV = np.stack([W @ u, W @ v], 1) if uv is None or uv == 'mundo' else np.asarray(uv, float) + np.stack([ga.ravel(), gb.ravel()], 1)
        n = np.cross(u, v)
        k = np.arange(len(a) * len(b)).reshape(len(a), len(b))
        q = np.stack([k[:-1, :-1], k[1:, :-1], k[1:, 1:], k[:-1, 1:]], -1).reshape(-1, 4)
        I = np.concatenate([q[:, [0, 1, 2]], q[:, [0, 2, 3]]])
        self.malla(mat, P, np.tile(n, (len(P), 1)), UV, I, C)

    def caja(self, mat, c, m, giro=0.0, paso=2.0, sin='', bisel=0.0):
        """Caja de centro c y medidas m. `sin`: caras que no se hacen (x X y Y z Z: minuscula = lado negativo)."""
        self.mete(c, giro)
        a, b, h = np.asarray(m, float) / 2
        w = min(bisel, a * 0.9, b * 0.9, h * 0.9)
        A, B, H = a - w, b - w, h - w
        if 'Z' not in sin:
            self.cara(mat, (-A, -B, h), X, Y, 2 * A, 2 * B, paso)
        if 'z' not in sin:
            self.cara(mat, (-A, B, -h), X, -Y, 2 * A, 2 * B, paso)
        if 'y' not in sin:
            self.cara(mat, (-A, -b, -H), X, Z, 2 * A, 2 * H, paso)
        if 'Y' not in sin:
            self.cara(mat, (A, b, -H), -X, Z, 2 * A, 2 * H, paso)
        if 'X' not in sin:
            self.cara(mat, (a, -B, -H), Y, Z, 2 * B, 2 * H, paso)
        if 'x' not in sin:
            self.cara(mat, (-a, B, -H), -Y, Z, 2 * B, 2 * H, paso)
        if w > 0:
            self._biseles(mat, a, b, h, w)
        self.saca()

    def _biseles(self, mat, a, b, h, w):
        s = np.array([a, b, h])
        for e in range(3):  # aristas paralelas al eje e
            f, g = (e + 1) % 3, (e + 2) % 3
            for i in (-1, 1):
                for j in (-1, 1):
                    n = np.zeros(3)
                    n[f], n[g] = i, j
                    L = s[e] - w
                    p = np.zeros((4, 3))
                    p[:, e] = [-L, L, L, -L]
                    p[:2, f], p[:2, g] = i * s[f], j * (s[g] - w)
                    p[2:, f], p[2:, g] = i * (s[f] - w), j * s[g]
                    if np.dot(np.cross(p[1] - p[0], p[2] - p[0]), n) < 0:
                        p = p[::-1]
                    uv = np.stack([p[:, e], p[:, f] * 0.7 + p[:, g] * 0.7], 1)
                    self.malla(mat, p, np.tile(n / math.sqrt(2), (4, 1)), uv, [[0, 1, 2], [0, 2, 3]])
        for i in (-1, 1):
            for j in (-1, 1):
                for k in (-1, 1):
                    q = np.array([i, j, k], float)
                    p = np.array([[i * a, j * (b - w), k * (h - w)], [i * (a - w), j * b, k * (h - w)], [i * (a - w), j * (b - w), k * h]])
                    if np.dot(np.cross(p[1] - p[0], p[2] - p[0]), q) < 0:
                        p = p[::-1]
                    self.malla(mat, p, np.tile(q / math.sqrt(3), (3, 1)), p[:, :2], [[0, 1, 2]])

    def muro(self, a, b, z0, z1, g, izq, der, huecos=(), canto=None, paso=0.5, tapa=True, borde=True):
        """Muro de a a b (puntos x, y) entre z0 y z1, de grueso g centrado en la linea. `izq` y `der`: material de cada cara
        (mirando de a hacia b) o lista [(z hasta, material)...]; huecos [(d0, d1, z0, z1)] a lo largo; canto: material de los huecos."""
        a, b = np.array([a[0], a[1], 0.0]), np.array([b[0], b[1], 0.0])
        L = np.linalg.norm(b - a)
        u = (b - a) / L
        n = np.array([-u[1], u[0], 0.0])  # izquierda
        canto = canto or (izq if isinstance(izq, str) else izq[0][1])
        franjas = lambda m: [(z1, m)] if isinstance(m, str) else m  # noqa: E731
        for lado, m in ((1, izq), (-1, der)):
            if m is None:
                continue
            cortes_z = sorted({z0, z1} | {h[2] for h in huecos} | {h[3] for h in huecos} | {f[0] for f in franjas(m) if z0 < f[0] < z1})
            cortes_u = sorted({0.0, L} | {h[0] for h in huecos} | {h[1] for h in huecos})
            cortes_z = [z for z in cortes_z if z0 <= z <= z1]
            cortes_u = [d for d in cortes_u if 0 <= d <= L]
            for d0, d1 in zip(cortes_u, cortes_u[1:]):
                for h0, h1 in zip(cortes_z, cortes_z[1:]):
                    dc, hc = (d0 + d1) / 2, (h0 + h1) / 2
                    if any(h[0] < dc < h[1] and h[2] < hc < h[3] for h in huecos):
                        continue
                    mat = next(f[1] for f in franjas(m) if hc <= f[0] + 1e-6)
                    if lado > 0:
                        self.cara(mat, a + u * d1 + n * g / 2 + Z * h0, -u, Z, d1 - d0, h1 - h0, paso)
                    else:
                        self.cara(mat, a + u * d0 - n * g / 2 + Z * h0, u, Z, d1 - d0, h1 - h0, paso)
        for d0, d1, h0, h1 in huecos:  # jambas, dintel y umbral
            p = a + u * d0 - n * g / 2 + Z * h0
            self.cara(canto, p + n * g, -n, Z, g, h1 - h0, paso)
            q = a + u * d1 - n * g / 2 + Z * h0
            self.cara(canto, q, n, Z, g, h1 - h0, paso)
            if h1 < z1 - 1e-4:
                self.cara(canto, p + Z * (h1 - h0) + n * g, u, -n, d1 - d0, g, paso)
            if h0 > z0 + 1e-4:
                self.cara(canto, p, u, n, d1 - d0, g, paso)
        if tapa:
            self.cara(canto, a - n * g / 2 + Z * z1, u, n, L, g, paso)
        if borde:
            self.cara(canto, a + n * g / 2 + Z * z0, -n, Z, g, z1 - z0, paso)
            self.cara(canto, b - n * g / 2 + Z * z0, n, Z, g, z1 - z0, paso)
        self.muros.append((a[0], a[1], b[0], b[1], z0))

    def losa(self, mat, x0, y0, x1, y1, z, paso=0.5, huecos=(), canto=None, grueso=0.0, techo=None):
        """Suelo a la cota z. huecos [(x0, y0, x1, y1)]; con grueso, sus cantos y (techo) la cara de abajo."""
        xs = sorted({x0, x1} | {h[0] for h in huecos} | {h[2] for h in huecos})
        ys = sorted({y0, y1} | {h[1] for h in huecos} | {h[3] for h in huecos})
        for a, b in zip(xs, xs[1:]):
            for c, d in zip(ys, ys[1:]):
                m = ((a + b) / 2, (c + d) / 2)
                if any(h[0] < m[0] < h[2] and h[1] < m[1] < h[3] for h in huecos):
                    continue
                self.cara(mat, (a, c, z), X, Y, b - a, d - c, paso)
                if techo:
                    self.cara(techo, (a, d, z - grueso), X, -Y, b - a, d - c, paso)
        if grueso > 0:
            k = canto or mat
            for q, fuera in [((x0, y0, x1, y1), True)] + [(h, False) for h in huecos]:
                e = [((q[0], q[1]), X, q[2] - q[0]), ((q[2], q[1]), Y, q[3] - q[1]), ((q[2], q[3]), -X, q[2] - q[0]), ((q[0], q[3]), -Y, q[3] - q[1])]
                for (px, py), u, l in e:
                    o = np.array([px, py, z - grueso])
                    if fuera:
                        self.cara(k, o, u, Z, l, grueso, 2.0)
                    else:
                        self.cara(k, o + u * l, -u, Z, l, grueso, 2.0)

    def prisma(self, mat, perfil, a, b, arriba=Z, tapas=True, suave=False, largo_uv=0.0):
        """Extruye un perfil cerrado (lista de (s, t), antihorario visto desde b hacia a) de a a b; t va hacia `arriba`."""
        a, b = np.asarray(a, float), np.asarray(b, float)
        d = b - a
        L = np.linalg.norm(d)
        d = d / L
        s = np.cross(d, arriba)
        s /= np.linalg.norm(s)
        t = np.cross(s, d)
        q = np.asarray(perfil, float)
        n = len(q)
        area = 0.5 * np.sum(q[:, 0] * np.roll(q[:, 1], -1) - np.roll(q[:, 0], -1) * q[:, 1])
        if area < 0:
            q = q[::-1]
        # Con s = d x arriba, (s, t, -d) es derecha: antihorario visto desde a.
        lon = np.concatenate([[0], np.cumsum(np.linalg.norm(np.roll(q, -1, 0) - q, axis=1))])
        P, N, UV, I = [], [], [], []
        k = 0
        nl = []
        for i in range(n):
            e = q[(i + 1) % n] - q[i]
            nl.append(np.array([e[1], -e[0]]) / max(np.linalg.norm(e), 1e-9))
        for i in range(n):
            j = (i + 1) % n
            pi, pj = s * q[i][0] + t * q[i][1], s * q[j][0] + t * q[j][1]
            ni, nj = nl[i], nl[i]
            if suave:
                ni, nj = nl[i - 1] + nl[i], nl[i] + nl[j]
            Ni, Nj = s * ni[0] + t * ni[1], s * nj[0] + t * nj[1]
            P += [a + pi, a + pj, b + pj, b + pi]
            N += [Ni, Nj, Nj, Ni]
            UV += [[lon[i], largo_uv], [lon[i + 1], largo_uv], [lon[i + 1], largo_uv + L], [lon[i], largo_uv + L]]
            I += [[k, k + 2, k + 1], [k, k + 3, k + 2]]
            k += 4
        P, N = np.array(P), np.array(N)
        I = np.array(I)
        # Orientacion: la normal de cada triangulo hacia fuera.
        g = np.cross(P[I[:, 1]] - P[I[:, 0]], P[I[:, 2]] - P[I[:, 0]])
        m = np.einsum('ij,ij->i', g, N[I[:, 0]]) < 0
        I[m] = I[m][:, ::-1]
        self.malla(mat, P, N, UV, I)
        if tapas and self._convexo(q):
            for p0, nn in ((a, -d), (b, d)):
                Q = np.array([p0 + s * c[0] + t * c[1] for c in q])
                T = np.array([[0, i, i + 1] for i in range(1, n - 1)])
                g = np.cross(Q[T[0, 1]] - Q[0], Q[T[0, 2]] - Q[0])
                if g @ nn < 0:
                    T = T[:, ::-1]
                self.malla(mat, Q, np.tile(nn, (n, 1)), q, T)

    @staticmethod
    def _convexo(q):
        e = np.roll(q, -1, 0) - q
        f = np.roll(e, -1, 0)
        c = e[:, 0] * f[:, 1] - e[:, 1] * f[:, 0]
        return (c >= -1e-9).all() or (c <= 1e-9).all()

    def viga(self, mat, a, b, alto=0.3, ancho=0.2, alma=0.012, ala=0.018, arriba=Z):
        """Perfil doble T (HEB/IPE)."""
        h, w, r, f = alto / 2, ancho / 2, alma / 2, ala
        q = [(-w, -h), (w, -h), (w, -h + f), (r, -h + f), (r, h - f), (w, h - f), (w, h), (-w, h), (-w, h - f), (-r, h - f), (-r, -h + f), (-w, -h + f)]
        self.prisma(mat, q, a, b, arriba, tapas=False)

    def angular(self, mat, a, b, lado=0.06, g=0.007, arriba=Z):
        q = [(0, 0), (lado, 0), (lado, g), (g, g), (g, lado), (0, lado)]
        self.prisma(mat, q, a, b, arriba, tapas=False)

    def canal(self, mat, a, b, alto=0.2, ancho=0.08, g=0.008, arriba=Z):
        h = alto / 2
        q = [(0, -h), (ancho, -h), (ancho, -h + g), (g, -h + g), (g, h - g), (ancho, h - g), (ancho, h), (0, h)]
        self.prisma(mat, q, a, b, arriba, tapas=False)

    def tubo(self, mat, puntos, r, lados=10, tapas=True):
        """Tubo por una linea de puntos, con los codos a inglete."""
        p = [np.asarray(q, float) for q in puntos]
        d = [(p[i + 1] - p[i]) / np.linalg.norm(p[i + 1] - p[i]) for i in range(len(p) - 1)]
        up = Z if abs(d[0] @ Z) < 0.95 else X
        s = np.cross(d[0], up)
        s /= np.linalg.norm(s)
        t = np.cross(s, d[0])
        ang = np.linspace(0, 2 * math.pi, lados + 1)
        P, N, UV, I = [], [], [], []
        lon = 0.0
        for i, c in enumerate(p):
            dn = d[min(i, len(d) - 1)]
            if 0 < i < len(p) - 1:
                m = d[i - 1] + d[i]
                m /= np.linalg.norm(m)
            else:
                m = dn
            if i > 0:
                lon += np.linalg.norm(p[i] - p[i - 1])
                # transporta la base al nuevo tramo
            base = []
            dp = d[max(i - 1, 0)]
            for a in ang:
                e = s * math.cos(a) + t * math.sin(a)
                k = -(e @ m) / (dp @ m)  # corta el tramo con el plano del inglete
                base.append(c + r * (e + dp * k))
                N.append(e)
                UV.append([a / (2 * math.pi) * 2 * math.pi * r, lon])
            P += base
            if 0 < i < len(p) - 1:
                # gira la base al tramo siguiente
                eje = np.cross(d[i - 1], d[i])
                sn = np.linalg.norm(eje)
                if sn > 1e-6:
                    eje /= sn
                    c0 = d[i - 1] @ d[i]
                    R = np.eye(3) * c0 + sn * np.array([[0, -eje[2], eje[1]], [eje[2], 0, -eje[0]], [-eje[1], eje[0], 0]]) + (1 - c0) * np.outer(eje, eje)
                    s, t = R @ s, R @ t
        n = lados + 1
        for i in range(len(p) - 1):
            for k in range(lados):
                a, b = i * n + k, (i + 1) * n + k
                I += [[a, b, a + 1], [a + 1, b, b + 1]]
        P, N, I = np.array(P), np.array(N), np.array(I)
        g = np.cross(P[I[:, 1]] - P[I[:, 0]], P[I[:, 2]] - P[I[:, 0]])
        m = np.einsum('ij,ij->i', g, N[I[:, 0]]) < 0
        I[m] = I[m][:, ::-1]
        self.malla(mat, P, N, UV, I)
        if tapas:
            for k, nn in ((0, -d[0]), (len(p) - 1, d[-1])):
                Q = P[k * n:k * n + lados]
                T = np.array([[0, i, i + 1] for i in range(1, lados - 1)])
                if np.cross(Q[1] - Q[0], Q[2] - Q[0]) @ nn < 0:
                    T = T[:, ::-1]
                self.malla(mat, Q, np.tile(nn, (lados, 1)), Q[:, :2], T)

    # --- Conjuntos ---
    def pilar(self, mat, x, y, z0, z1, alto=0.3, ancho=0.3, eje=X, placa=True, base=None):
        self.viga(mat, (x, y, z0), (x, y, z1), alto, ancho, 0.014, 0.022, eje)
        if placa:
            self.caja(mat, (x, y, z0 + 0.012), (0.46, 0.46, 0.024), sin='z')
            for i in (-0.18, 0.18):
                for j in (-0.18, 0.18):
                    self.prisma(mat, [(0.018 * math.cos(k * math.pi / 3), 0.018 * math.sin(k * math.pi / 3)) for k in range(6)], (x + i, y + j, z0 + 0.024), (x + i, y + j, z0 + 0.05), X)
        if base:
            self.caja(base, (x, y, z0 + 0.0), (0.7, 0.7, 0.16), sin='z', bisel=0.02)

    def cercha(self, mat, a, b, za, zb, zc, xm, canto=1.0, vanos=8):
        """Cercha de cubierta de a a b (x, y): faldones de za y zb a la cumbrera zc en la fraccion xm; cordon inferior plano."""
        a, b = np.array([*a, 0.0]), np.array([*b, 0.0])
        zi = min(za, zb) - canto
        sup = lambda f: (za + (zc - za) * f / xm if f <= xm else zc + (zb - zc) * (f - xm) / (1 - xm))  # noqa: E731
        p = lambda f, z: a + (b - a) * f + Z * z  # noqa: E731
        self.viga(mat, p(0, zi), p(1, zi), 0.16, 0.14, 0.008, 0.012)
        self.viga(mat, p(0, za), p(xm, zc), 0.18, 0.15, 0.008, 0.012)
        self.viga(mat, p(xm, zc), p(1, zb), 0.18, 0.15, 0.008, 0.012)
        fs = np.linspace(0, 1, vanos + 1)
        for i, f in enumerate(fs):
            if 0 < i < vanos:
                self._doble(mat, p(f, zi), p(f, sup(f)))
        for i in range(vanos):
            f0, f1 = fs[i], fs[i + 1]
            if (f0 + f1) / 2 < xm:
                self._doble(mat, p(f0, sup(f0)), p(f1, zi))
            else:
                self._doble(mat, p(f1, sup(f1)), p(f0, zi))

    def _doble(self, mat, a, b, l=0.065):
        d = np.asarray(b) - np.asarray(a)
        o = np.cross(d / np.linalg.norm(d), Z)
        o = o / np.linalg.norm(o) * 0.012 if np.linalg.norm(o) > 0.05 else Y * 0.012
        ar = np.cross(o, d)
        ar /= np.linalg.norm(ar)
        self.angular(mat, a + o, b + o, l, 0.008, ar)
        self.angular(mat, b - o, a - o, l, 0.008, ar)

    def barandilla(self, mat, puntos, alto=1.05, paso=1.2, zocalo=True, r=0.021):
        """Barandilla de tubo por los puntos (x, y, z del suelo)."""
        p = [np.asarray(q, float) for q in puntos]
        for h in (alto, alto * 0.52):
            self.tubo(mat, [q + Z * h for q in p], r if h == alto else r * 0.8, 8)
        for a, b in zip(p, p[1:]):
            L = np.linalg.norm(b - a)
            n = max(1, round(L / paso))
            for i in range(n + 1):
                q = a + (b - a) * i / n
                self.tubo(mat, [q, q + Z * alto], r, 8, tapas=False)
                self.caja(mat, q + Z * 0.004, (0.1, 0.1, 0.008), sin='z')
            if zocalo and abs((b - a) @ Z) < 0.01:
                d = (b - a) / L
                g = math.degrees(math.atan2(d[1], d[0]))
                self.caja(mat, (a + b) / 2 + Z * 0.06, (L, 0.006, 0.12), g)

    def escalera(self, mat_paso, mat, base, dire, ancho, z0, z1, huella=0.27, contra=0.18, baranda=(True, True), r=0.021):
        """Escalera recta de acero. base: centro (x, y) del arranque; dire: hacia donde sube (x, y). Devuelve el largo en planta."""
        n = max(2, round((z1 - z0) / contra))
        h = (z1 - z0) / n
        d = np.array([dire[0], dire[1], 0.0]) / np.hypot(*dire)
        s = np.array([-d[1], d[0], 0.0])
        o = np.array([base[0], base[1], z0])
        g = math.degrees(math.atan2(d[1], d[0]))
        for i in range(1, n):
            c = o + d * (huella * (i - 0.5)) + Z * (h * i - 0.02)
            self.caja(mat_paso, c, (huella + 0.02, ancho - 0.02, 0.04), g, paso=0.5)
        L = huella * (n - 1)
        self.rampas.append((o - d * huella, o + d * L + Z * (z1 - z0), ancho))
        for k in (-1, 1):
            a = o + s * k * (ancho / 2 + 0.005) + d * 0.02
            b = a + d * L + Z * (z1 - z0 - h)
            q = [(-0.006, -0.12), (0.006, -0.12), (0.006, 0.12), (-0.006, 0.12)]
            # Sin asomar por encima de los peldanos: quien sube pegado al lado se quedaria enganchado en el canto.
            alza = Z * (h - 0.135)
            self.prisma(mat, q, a + alza, b + alza + (b - a) / np.linalg.norm(b - a) * 0.12)
        for k, si in zip((-1, 1), baranda):
            if not si:
                continue
            a = o + s * k * (ancho / 2 + 0.005) + d * huella * 0.5 + Z * h
            b = a + d * (L - huella * 0.5) + Z * (z1 - z0 - h * 1.5)
            for alto, rr in ((0.98, r), (0.52, r * 0.8)):
                self.tubo(mat, [a + Z * alto, b + Z * alto], rr, 8)
            m = max(2, round(np.linalg.norm(b - a) / 1.1))
            for i in range(m + 1):
                q = a + (b - a) * i / m
                self.tubo(mat, [q - Z * 0.1, q + Z * 0.98], r, 8, tapas=False)
        return L

    def ventana(self, marco, vidrio, a, b, z0, z1, g=0.05, nx=4, nz=2, faltan=(), clave_vidrio=None):
        """Carpinteria de acero de a a b (x, y) entre z0 y z1 con nx por nz vidrios; `faltan`: indices sin vidrio."""
        a, b = np.array([*a, 0.0]), np.array([*b, 0.0])
        L = np.linalg.norm(b - a)
        u = (b - a) / L
        ang = math.degrees(math.atan2(u[1], u[0]))
        k = self.clave
        for z in (z0 + g / 2, z1 - g / 2):
            self.caja(marco, (a + b) / 2 + Z * z, (L, g * 1.4, g), ang)
        for d in (g / 2, L - g / 2):
            self.caja(marco, a + u * d + Z * (z0 + z1) / 2, (g, g * 1.4, z1 - z0 - 2 * g), ang, sin='zZ')
        for i in range(1, nx):
            self.caja(marco, a + u * L * i / nx + Z * (z0 + z1) / 2, (0.028, 0.04, z1 - z0 - 2 * g), ang, sin='zZ')
        for j in range(1, nz):
            self.caja(marco, (a + b) / 2 + Z * (z0 + (z1 - z0) * j / nz), (L - 2 * g, 0.036, 0.028), ang, sin='xX')
        if vidrio:
            if clave_vidrio:
                self.en(clave_vidrio, 'Cristal', k[2])
            for i in range(nx):
                for j in range(nz):
                    if i + j * nx in faltan:
                        continue
                    o = a + u * (L * i / nx) + Z * (z0 + (z1 - z0) * j / nz)
                    self.cara(vidrio, o, u, Z, L / nx, (z1 - z0) / nz, 5.0)
            self.clave = k

    def chapa(self, mat, o, u, v, lu, lv, onda=0.25, fondo=0.036, plano=0.35):
        """Chapa grecada de verdad (perfil trapecial a lo largo de u, liso a lo largo de v) con su normal u x v."""
        o, u, v = (np.asarray(q, float) for q in (o, u, v))
        n = np.cross(u, v)
        x, h = [0.0], [0.0]
        c = 0.0
        while c < lu - 1e-6:
            for dx, y in ((onda * plano, 0.0), (onda * (0.5 - plano), -fondo), (onda * plano, -fondo), (onda * (0.5 - plano), 0.0)):
                c = min(c + dx, lu)
                x.append(c), h.append(y)
                if c >= lu:
                    break
        x, h = np.array(x), np.array(h)
        P, N, UV, I = [], [], [], []
        for i in range(len(x) - 1):
            e = np.array([x[i + 1] - x[i], h[i + 1] - h[i]])
            if np.linalg.norm(e) < 1e-6:
                continue
            nn = u * (-e[1]) + n * e[0]
            nn /= np.linalg.norm(nn)
            k = len(P)
            for a, b in ((i, 0), (i + 1, 0), (i + 1, lv), (i, lv)):
                q = o + u * x[a] + n * h[a] + v * b
                P.append(q), N.append(nn), UV.append([q @ u, q @ v])
            I += [[k, k + 1, k + 2], [k, k + 2, k + 3]]
        self.malla(mat, P, N, UV, I)

    def contenedor(self, pintura, madera, acero, largo=6.058, ancho=2.438, alto=2.591, puertas=(0.0, 0.0), suelo=True):
        """Contenedor maritimo de 20 pies con el origen en el centro de la base y las puertas en -Y. `puertas`: grados que
        abre cada hoja (0 = cerrada)."""
        a, b, h = ancho / 2, largo / 2, alto
        c = 0.15  # poste
        zb, zt = 0.16, h - 0.12
        for sx in (-1, 1):
            for sy in (-1, 1):
                self.caja(pintura, (sx * (a - 0.075), sy * (b - 0.075), h / 2), (c, c, h - 0.24), sin='zZ', bisel=0.012)
                for z in (0.06, h - 0.06):  # cantoneras
                    self.caja(acero, (sx * (a - 0.081), sy * (b - 0.089), z), (0.162, 0.178, 0.118), bisel=0.012)
            self.caja(pintura, (sx * (a - 0.05), 0, 0.08), (0.1, largo - 0.35, 0.16), bisel=0.008)
            self.caja(pintura, (sx * (a - 0.03), 0, h - 0.05), (0.06, largo - 0.35, 0.1), bisel=0.008)
        for sy in (-1, 1):
            self.caja(pintura, (0, sy * (b - 0.05), 0.08), (ancho - 0.32, 0.1, 0.16), bisel=0.008)
            self.caja(pintura, (0, sy * (b - 0.04), h - 0.06), (ancho - 0.32, 0.08, 0.12), bisel=0.008)
        L = largo - 0.3
        for d in (0, 1):  # por fuera y por dentro
            e = 0.02 + d * 0.004
            if d == 0:
                self.chapa(pintura, (a - e, -L / 2, zb), Y, Z, L, zt - zb + 0.02)
                self.chapa(pintura, (-a + e, L / 2, zb), -Y, Z, L, zt - zb + 0.02)
                self.chapa(pintura, (a - 0.15, b - 0.03, zb), -X, Z, ancho - 0.3, zt - zb + 0.02)
                self.chapa(pintura, (-a + 0.05, -L / 2, h - 0.03), X, Y, ancho - 0.1, L, onda=0.28, fondo=0.02)
            else:
                self.chapa(pintura, (a - e, L / 2, zb), -Y, Z, L, zt - zb + 0.02, fondo=-0.036)
                self.chapa(pintura, (-a + e, -L / 2, zb), Y, Z, L, zt - zb + 0.02, fondo=-0.036)
                self.chapa(pintura, (-a + 0.15, b - 0.034, zb), X, Z, ancho - 0.3, zt - zb + 0.02, fondo=-0.036)
                self.chapa(pintura, (a - 0.05, -L / 2, h - 0.034), -X, Y, ancho - 0.1, L, onda=0.28, fondo=-0.02)
        if suelo:
            self.cara(madera, (-a + 0.06, -b + 0.06, 0.17), X, Y, ancho - 0.12, largo - 0.1, 1.0)
        self.cara(acero, (-a + 0.06, b - 0.05, 0.05), X, -Y, ancho - 0.12, largo - 0.1, 3.0)
        w = (ancho - 0.32) / 2
        for k, s in enumerate((-1, 1)):
            g = puertas[k]
            bis = np.array([s * (a - 0.16), -b + 0.03, 0.0])
            self.mete(bis, s * g)
            self.mete((0, 0, 0), 0, (-s, 1, 1))  # hoja hacia el centro
            z0, z1 = 0.17, h - 0.13
            self.caja(pintura, (w / 2, 0, (z0 + z1) / 2), (w - 0.012, 0.03, z1 - z0), bisel=0.004)
            for z in (z0 + 0.06, z1 - 0.06, (z0 + z1) / 2):
                self.caja(pintura, (w / 2, -0.022, z), (w - 0.03, 0.016, 0.1), bisel=0.004)
            for x in (0.05, w - 0.05):
                self.caja(pintura, (x, -0.022, (z0 + z1) / 2), (0.08, 0.016, z1 - z0 - 0.02), bisel=0.004)
            for x in (0.24, w - 0.24):  # barras de cierre
                self.tubo(acero, [(x, -0.06, 0.09), (x, -0.06, h - 0.06)], 0.017, 8)
                for z in (0.42, 0.95, 1.6, h - 0.45):
                    self.caja(acero, (x, -0.045, z), (0.09, 0.05, 0.05), bisel=0.004)
                self.tubo(acero, [(x, -0.075, 1.12), (x + 0.26 * (1 if x < w / 2 else -1), -0.09, 1.12)], 0.011, 6)
            for z in (0.4, 0.95, 1.55, h - 0.4):  # bisagras
                self.caja(acero, (0.0, -0.025, z), (0.09, 0.05, 0.12), bisel=0.004)
            self.saca()
            self.saca()

    # --- Salida ---
    def manchas(self, P, N, suelo, semilla=3):
        """Color por vertice: manchas grandes, mugre al pie de los muros y en el borde del suelo."""
        g = 0.86 + 0.14 * ruido2(P, 3.1, semilla) + 0.08 * (ruido2(P, 0.9, semilla + 5) - 0.5) - 0.10 * np.clip(ruido2(P, 6.5, semilla + 9) - 0.55, 0, 1)
        h = P[:, 2] - suelo
        pared = np.abs(N[:, 2]) < 0.4
        pie = np.exp(-np.clip(h, 0, None) / 0.22) * (0.75 + 0.5 * ruido2(P, 0.5, semilla + 2))
        g = np.where(pared, g * (1 - 0.34 * np.clip(pie, 0, 1)), g)
        sue = N[:, 2] > 0.8
        if sue.any() and self.muros:
            Q = P[sue][:, :2]
            d = np.full(len(Q), 9.0)
            for ax, ay, bx, by, z0 in self.muros:
                if abs(z0 - suelo) > 0.6:
                    continue
                e = np.array([bx - ax, by - ay])
                t = np.clip(((Q - [ax, ay]) @ e) / max(e @ e, 1e-9), 0, 1)
                d = np.minimum(d, np.hypot(*(Q - np.array([ax, ay]) - t[:, None] * e).T))
            f = np.exp(-np.clip(d - 0.1, 0, None) / 0.35)
            g[sue] *= 1 - 0.30 * f * (0.7 + 0.6 * ruido2(P[sue], 0.7, semilla + 4))
        return np.clip(g, 0.25, 1.0)

    def guarda(self, f, limite=60000):
        """Un GLB con un nodo por trozo y superficie. Devuelve {nodo: (superficie, [materiales])}."""
        g = Glb()
        mats = sorted({m for t in self.trozos.values() for m in t})
        ids = {m: g.material(m) for m in mats}
        fuera = {}
        tri = 0
        for (trozo, sup, suelo), t in sorted(self.trozos.items()):
            partes = []
            for m in sorted(t):
                d = t[m]
                P, N, UV, I, C = (np.concatenate(d[k]) for k in ('P', 'N', 'UV', 'I', 'C'))
                c = self.manchas(P, N, suelo)[:, None] * C
                partes.append({'P': P, 'N': N, 'UV': UV, 'I': I, 'mat': ids[m], 'C': np.concatenate([np.repeat(c, 3, 1), np.ones((len(P), 1))], 1)})
                tri += len(I)
            nombre = trozo if sup in ('', None) else f'{trozo}@{sup}'
            g.nodo(nombre, malla=g.malla(nombre, partes))
            fuera[nombre] = (sup, sorted(t))
        g.guarda(f)
        print(f, len(fuera), 'nodos', tri, 'triangulos')
        return fuera


def motor(p):
    """Punto de Blender a los ejes del motor."""
    return [round(float(p[0]), 4), round(float(p[2]), 4), round(-float(p[1]), 4)]


class Nivel:
    """nivel.json: lo que lee TemplateShooter.cpp. Todo en los ejes del motor; los giros en grados (yaw antihorario desde arriba)."""

    def __init__(self):
        self.d = {'ambiente': [], 'props': [], 'luces': [], 'cajas': [], 'calcos': [], 'sondas': [], 'coberturas': [], 'puntos': [], 'rutas': [], 'sonidos': [], 'materiales': {}, 'obra': []}

    def prop(self, m, p, giro=0.0, esc=1.0, c='caja', sup='Metal', n=None, inc=None, **k):
        """Un modelo de Modelos/Props. c: caja, malla, convexo, no. inc: (cabeceo, alabeo) en grados."""
        q = {'m': m, 'p': motor(p), 'r': [float(inc[0]) if inc else 0.0, round(float(giro), 2), float(inc[1]) if inc else 0.0], 'c': c, 'sup': sup}
        if esc != 1.0:
            q['s'] = [esc] * 3 if np.isscalar(esc) else [esc[0], esc[2], esc[1]]
        if n:
            q['n'] = n
        q.update(k)
        self.d['props'].append(q)
        return q

    def luz(self, tipo, p, color, fuerza, alcance, hacia=None, angulos=(30, 50), sombra=True, radio=0.05, n=None, **k):
        q = {'t': tipo, 'p': motor(p), 'color': list(color), 'i': fuerza, 'a': alcance, 'sombra': sombra, 'radio': radio}
        if hacia is not None:
            d = np.asarray(hacia, float) - np.asarray(p, float)
            q['d'] = motor(d / np.linalg.norm(d))
            q['ang'] = list(angulos)
        if n:
            q['n'] = n
        q.update(k)
        self.d['luces'].append(q)

    def caja(self, c, m, giro=0.0, sup='Hormigon', n=None, capa=0, sube=0.0):
        self.d['cajas'].append({'p': motor(c), 'm': [m[0], m[2], m[1]], 'r': giro, 'i': sube, 'sup': sup, 'n': n or 'Tope', 'capa': capa})

    def rampa(self, a, b, ancho, grueso=0.1):
        """Rampa invisible sobre los cantos de una escalera: por ella se sube liso y sin engancharse. Va en la capa "Ignore Raycast":
        ni las balas, ni la camara, ni los pies (que se apoyan en los peldanos de verdad) la ven."""
        a, b = np.asarray(a, float), np.asarray(b, float)
        d = b - a
        L, plano = np.linalg.norm(d), np.hypot(d[0], d[1])
        arriba = np.array([-d[0] * d[2], -d[1] * d[2], plano * plano]) / (L * plano)
        self.caja((a + b) / 2 - arriba * grueso / 2, (ancho, L, grueso), math.degrees(math.atan2(-d[0], d[1])), 'Metal', 'Rampa', 2, math.degrees(math.atan2(d[2], plano)))

    def calco(self, tex, p, medidas, normal=(0, 0, 1), giro=0.0, color=(1, 1, 1), op=1.0, rug=None, met=0.0, hondo=0.3, relieve=None, **k):
        """Calcomania: medidas (ancho, alto) sobre la superficie de `normal`; giro alrededor de ella (0 = el alto hacia arriba o el norte)."""
        ruta = lambda t: t if '/' in t or not t else f'Texturas/Calcos/{t}' + ('' if '.' in t else '.png')  # noqa: E731
        q = {'t': ruta(tex), 'p': motor(p), 'n': motor(normal), 'm': list(medidas), 'g': giro, 'color': list(color), 'op': op, 'h': hondo, 'met': met}
        if rug is not None:
            q['rug'] = rug
        if relieve:
            q['normal'] = ruta(relieve)
        q.update(k)
        self.d['calcos'].append(q)

    def sonda(self, c, m, n, prioridad=0, mezcla=0.8, **k):
        self.d['sondas'].append({'p': motor(c), 'm': [m[0], m[2], m[1]], 'n': n, 'pri': prioridad, 'mez': mezcla, **k})

    def cobertura(self, p, hacia, alto=False, zona=''):
        """Sitio para cubrirse; hacia: direccion (x, y) del peligro del que tapa; alto: se esta de pie (se asoma de lado)."""
        d = np.array([hacia[0], hacia[1], 0.0])
        self.d['coberturas'].append({'p': motor(p), 'd': motor(d / np.linalg.norm(d)), 'alto': bool(alto), 'zona': zona})

    def punto(self, n, p, giro=0.0, **k):
        self.d['puntos'].append({'n': n, 'p': motor(p), 'r': giro, **k})

    def ruta(self, n, puntos, **k):
        self.d['rutas'].append({'n': n, 'puntos': [motor(q) for q in puntos], **k})

    def sonido(self, clip, p, vol, cerca, lejos, n=None):
        self.d['sonidos'].append({'clip': clip, 'p': motor(p), 'v': vol, 'min': cerca, 'max': lejos, 'n': n or 'Ambiente'})

    def cama(self, clip, n, centro, medida, dentro, fuera):
        """Sonido de fondo de una zona: volumen dentro y fuera de la caja."""
        self.d['sonidos'].append({'clip': clip, 'n': n, 'v': dentro,
                                  'zona': {'p': motor(centro), 'm': [medida[0], medida[2], medida[1]], 'fuera': fuera}})

    def eco(self, n, p, cerca, lejos, sala, apaga, nivel):
        self.d.setdefault('eco', []).append({'n': n, 'p': motor(p), 'cerca': cerca, 'lejos': lejos, 'sala': sala, 'apaga': apaga, 'nivel': nivel})

    def ambiente(self, n, p=None, r=None, **c):
        """Una entidad con componentes tal cual (los campos del Inspector): sol, cielo, volumenes de post-proceso."""
        q = {'n': n, 'c': c}
        if p is not None:
            q['p'] = motor(p)
        if r is not None:
            q['r'] = list(r)
        self.d['ambiente'].append(q)

    def material(self, n, **k):
        self.d['materiales'][n] = k

    def guarda(self, f):
        # Lo compartido que usa (modelos y texturas), para copiar solo eso al proyecto.
        cosas = {{'botiquin': 'medical_box', 'municion': 'ammo_box'}[q['cosa']] for q in self.d['puntos'] if 'cosa' in q}  # los recogibles
        self.d['usa'] = {'props': sorted({q['m'] for q in self.d['props']} | cosas), 'texturas': sorted({v for m in self.d['materiales'].values() for k, v in m.items() if k in ('color_t', 'normal', 'rug_t', 'metal_t', 'ao', 'emi_t')}),
                         'calcos': sorted({q['t'] for q in self.d['calcos'] if q['t']} | {q['normal'] for q in self.d['calcos'] if q.get('normal')})}
        s = json.dumps(self.d, ensure_ascii=False, separators=(',', ':'))
        for k in ('ambiente', 'props', 'luces', 'cajas', 'calcos', 'sondas', 'coberturas', 'puntos', 'rutas', 'sonidos', 'materiales', 'obra'):
            s = s.replace(f'"{k}":[{{', f'\n"{k}":[\n{{').replace(f'"{k}":{{"', f'\n"{k}":{{\n"')
        s = s.replace('},{', '},\n{')
        open(f, 'w', encoding='utf-8', newline='\n').write(s + '\n')
        print(f, {k: len(v) for k, v in self.d.items()})
