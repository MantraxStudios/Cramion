# Objetos hechos por codigo que comparten los niveles: contenedores, cajones, pales, bobinas, bloques, bolardos, mesas de
# control... Sus materiales son los del nivel (por nombre).  python kit.py <salida glb>
import json
import math
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from nivel import X, Y, Z, Obra


def tabla(o, mat, c, m, giro=0.0, r=None, bisel=0.004):
    """Tabla con la veta a lo largo de su lado mayor y un desvio pequeno."""
    if r is not None:
        c = np.asarray(c, float) + r.normal(0, 0.0015, 3)
        giro += r.normal(0, 0.25)
    o.caja(mat, c, m, giro, paso=5.0, bisel=bisel)


def cajon(o, a=1.2, b=1.2, h=1.1, sem=1):
    """Cajon de embalaje de tablas con refuerzos, sobre patines."""
    r = np.random.default_rng(sem)
    o.en('Cajon', 'Madera')
    z0 = 0.1
    for x in (-a / 2 + 0.06, 0, a / 2 - 0.06):
        tabla(o, 'Tablon', (x, 0, z0 / 2), (0.1, b - 0.04, z0), 0, r)
    n = 6
    ht = (h - z0) / n
    for i in range(n):
        z = z0 + ht * (i + 0.5)
        for s in (-1, 1):
            tabla(o, 'Tablon', (0, s * (b / 2 - 0.035), z), (a - 0.07, 0.022, ht - 0.006), 0, r)
            tabla(o, 'Tablon', (s * (a / 2 - 0.035), 0, z), (0.022, b - 0.05, ht - 0.006), 0, r)
    m = 7
    for i in range(m):
        w = (b - 0.02) / m
        tabla(o, 'Tablon', (0, -b / 2 + 0.01 + w * (i + 0.5), h), (a, w - 0.006, 0.022), 0, r)
    for s in (-1, 1):
        for t in (-1, 1):  # montantes de las esquinas
            tabla(o, 'Tablon', (s * (a / 2 - 0.045), t * (b / 2 - 0.012), (z0 + h) / 2), (0.09, 0.024, h - z0 - 0.02), 0, r)
            tabla(o, 'Tablon', (s * (a / 2 - 0.012), t * (b / 2 - 0.07), (z0 + h) / 2), (0.024, 0.09, h - z0 - 0.02), 0, r)
        for z in (z0 + 0.05, h - 0.07):
            tabla(o, 'Tablon', (0, s * (b / 2 - 0.012), z), (a - 0.18, 0.024, 0.09), 0, r)
            tabla(o, 'Tablon', (s * (a / 2 - 0.012), 0, z), (0.024, b - 0.23, 0.09), 0, r)
        # diagonal
        L = math.hypot(a - 0.2, h - z0 - 0.2)
        an = math.atan2(h - z0 - 0.2, a - 0.2)
        d = X * math.cos(an) + Z * math.sin(an)
        c = np.array([0, s * (b / 2 - 0.012), (z0 + h) / 2 - 0.01])
        q = [(-0.012, -0.042), (0.012, -0.042), (0.012, 0.042), (-0.012, 0.042)]
        o.prisma('Tablon', q, c - d * L / 2, c + d * L / 2)
    for s in (-1, 1):  # flejes de acero
        for x in (-a * 0.27, a * 0.27):
            o.caja('AceroOxido', (x, s * (b / 2 + 0.001), h / 2 + 0.02), (0.03, 0.003, h - 0.1), sin='zZ')
    for x in (-a * 0.27, a * 0.27):
        o.caja('AceroOxido', (x, 0, h + 0.0125), (0.03, b, 0.003))


def pale(o, sem=1):
    """Pale europeo de 1200 x 800."""
    r = np.random.default_rng(sem)
    o.en('Pale', 'Madera')
    for y in (-0.35, 0, 0.35):
        tabla(o, 'Tablon', (0, y, 0.011), (1.2, 0.1 if y else 0.145, 0.022), 0, r)
        for x in (-0.54, 0, 0.54):
            tabla(o, 'Tablon', (x, y, 0.061), (0.1 if x else 0.145, 0.1 if y else 0.145, 0.078), 0, r)
    for x in (-0.54, 0, 0.54):
        tabla(o, 'Tablon', (x, 0, 0.111), (0.145, 0.8, 0.022), 0, r)
    for y, w in ((-0.33, 0.145), (-0.165, 0.1), (0, 0.145), (0.165, 0.1), (0.33, 0.145)):
        tabla(o, 'Tablon', (0, y, 0.133), (1.2, w, 0.022), 0, r)


def bobina(o, R=0.75, ancho=0.86, r=0.42, sem=3):
    """Carrete de cable de madera, de pie sobre sus discos (eje a lo largo de X)."""
    g = np.random.default_rng(sem)
    o.en('Bobina', 'Madera')
    L = 36
    for s in (-1, 1):
        x = s * (ancho / 2 - 0.035)
        ang = np.linspace(0, 2 * math.pi, L + 1)
        # disco: dos capas de tablas (la de fuera, horizontal)
        n = 9
        w = 2 * R / n
        for i in range(n):
            y0, y1 = -R + w * i + 0.004, -R + w * (i + 1) - 0.004
            ym = max(abs(y0), abs(y1))
            hh = math.sqrt(max(R * R - ym * ym, 0.0)) + 0.02
            tabla(o, 'Tablon', (x + s * 0.018, (y0 + y1) / 2, R), (0.034, y1 - y0, 2 * min(hh, R)), 0, g, 0.003)
        q = [(R * 0.985 * math.cos(a), R * 0.985 * math.sin(a)) for a in ang[:-1]]
        o.prisma('Tablon', q, (x - s * 0.018 - 0.017, 0, R), (x - s * 0.018 + 0.017, 0, R))
        # llanta de acero
        P, N, UV, I = [], [], [], []
        for k, a in enumerate(ang):
            n_ = np.array([0, math.cos(a), math.sin(a)])
            for j, dx in enumerate((-0.036, 0.036)):
                P.append(np.array([x + dx, 0, R]) + n_ * R), N.append(n_), UV.append([dx, a * R])
            if k < L:
                b = k * 2
                I += [[b, b + 1, b + 3], [b, b + 3, b + 2]]
        P, N, I = np.array(P), np.array(N), np.array(I)
        c = np.cross(P[I[:, 1]] - P[I[:, 0]], P[I[:, 2]] - P[I[:, 0]])
        m = np.einsum('ij,ij->i', c, N[I[:, 0]]) < 0
        I[m] = I[m][:, ::-1]
        o.malla('AceroOxido', P, N, UV, I)
        o.prisma('AceroOxido', [(0.07 * math.cos(k * math.pi / 6), 0.07 * math.sin(k * math.pi / 6)) for k in range(12)], (x + s * 0.03, 0, R), (x + s * 0.045, 0, R))
    # el cable: vueltas como un toro acanalado
    nv = 15
    d = (ancho - 0.15) / nv
    ang = np.linspace(0, 2 * math.pi, 29)
    for i in range(nv):
        xc = -(ancho - 0.15) / 2 + d * (i + 0.5)
        P, N, UV, I = [], [], [], []
        se = np.linspace(0, math.pi, 5)
        for k, a in enumerate(ang):
            e = np.array([0, math.cos(a), math.sin(a)])
            for t in se:
                n_ = X * -math.cos(t) + e * math.sin(t)
                P.append(np.array([xc, 0, R]) + e * r + n_ * d / 2), N.append(n_), UV.append([t * 0.03, a * r])
            if k < len(ang) - 1:
                for j in range(len(se) - 1):
                    b = k * len(se) + j
                    I += [[b, b + 1, b + len(se) + 1], [b, b + len(se) + 1, b + len(se)]]
        P, N, I = np.array(P), np.array(N), np.array(I)
        c = np.cross(P[I[:, 1]] - P[I[:, 0]], P[I[:, 2]] - P[I[:, 0]])
        m = np.einsum('ij,ij->i', c, N[I[:, 0]]) < 0
        I[m] = I[m][:, ::-1]
        o.malla('Goma', P, N, UV, I)
    for s in (-1, 1):  # calzos
        q = [(0, 0), (0.22, 0), (0, 0.13)]
        o.prisma('Tablon', q if s > 0 else [(-a, b) for a, b in q], (-0.3, s * 0.30, 0.0), (0.3, s * 0.30, 0.0))


def bloque(o, a=1.6, b=0.8, h=0.8):
    """Bloque de hormigon apilable con sus tetones."""
    o.en('Bloque', 'Hormigon')
    o.caja('HormigonMuro', (0, 0, h / 2), (a, b, h), paso=0.4, bisel=0.03)
    for x in (-a / 4, a / 4):
        for y in ((-b / 4, b / 4) if b > 0.6 else (0,)):
            q = [(0.11 * math.cos(k * math.pi / 4 + math.pi / 8), 0.11 * math.sin(k * math.pi / 4 + math.pi / 8)) for k in range(8)]
            o.prisma('HormigonMuro', q, (x, y, h - 0.002), (x, y, h + 0.05), X)
    for s in (-1, 1):  # gancho de izar
        o.tubo('AceroOxido', [(s * 0.12, 0, h - 0.02), (s * 0.1, 0, h + 0.045), (0, 0, h + 0.06)], 0.009, 6)


def bolardo(o, h=1.0):
    o.en('Bolardo', 'Metal')
    o.tubo('PinturaAmarilla', [(0, 0, 0.0), (0, 0, h)], 0.075, 16)
    o.caja('AceroOxido', (0, 0, 0.008), (0.24, 0.24, 0.016), sin='z')
    for z in (0.45, 0.72):
        o.tubo('Goma', [(0, 0, z), (0, 0, z + 0.12)], 0.0765, 16, tapas=False)


def consola(o, n=3):
    """Pupitre de control de chapa con pantallas y mandos; el operario al sur (-Y)."""
    o.en('Consola', 'Metal')
    w = 0.8
    for i in range(n):
        x = (i - (n - 1) / 2) * w
        # cuerpo: perfil de pupitre a lo largo de x
        q = [(-0.36, 0.0), (0.36, 0.0), (0.36, 1.12), (0.20, 1.18), (0.05, 0.86), (-0.36, 0.74)]
        for k, (a, b) in enumerate(zip(q, q[1:] + q[:1])):
            pass
        P = [np.array([0, s, t]) for s, t in q]
        for a, b in zip(P, P[1:] + P[:1]):
            e = b - a
            L = np.linalg.norm(e)
            o.cara('AceroGris', np.array([x + w / 2 - 0.004, 0, 0]) + a, -X, e / L, w - 0.008, L, 2.0) if False else o.cara('AceroGris', np.array([x - w / 2 + 0.004, 0, 0]) + a, X, e / L, w - 0.008, L, 2.0)
        for s in (-1, 1):
            Q = np.array([[x + s * (w / 2 - 0.004), a, b] for a, b in q])
            T = [[0, 1, 5], [1, 4, 5], [1, 2, 4], [2, 3, 4]]
            nn = X * s
            T = np.array(T)
            if np.cross(Q[T[0, 1]] - Q[T[0, 0]], Q[T[0, 2]] - Q[T[0, 0]]) @ nn < 0:
                T = T[:, ::-1]
            o.malla('AceroGris', Q, np.tile(nn, (6, 1)), Q[:, 1:], T)
        # pantalla empotrada en el frente inclinado
        a, b = np.array([0, 0.05, 0.86]), np.array([0, 0.20, 1.18])
        e = (b - a) / np.linalg.norm(b - a)
        nn = np.cross(X, e)
        L = np.linalg.norm(b - a)
        o.cara(f'Pantalla{i % 3 + 1}', np.array([x - 0.24, 0, 0]) + a + e * 0.05 + nn * 0.002, X, e, 0.48, L - 0.1, 5.0, uv=(0, 0))
        for d0, d1, l0, l1 in ((-0.27, 0.27, 0.025, 0.05), (-0.27, 0.27, L - 0.05, L - 0.025), (-0.27, -0.24, 0.05, L - 0.05), (0.24, 0.27, 0.05, L - 0.05)):
            c = np.array([x + (d0 + d1) / 2, 0, 0]) + a + e * (l0 + l1) / 2 + nn * 0.006
            q4 = [(-(d1 - d0) / 2, -(l1 - l0) / 2), ((d1 - d0) / 2, -(l1 - l0) / 2), ((d1 - d0) / 2, (l1 - l0) / 2), (-(d1 - d0) / 2, (l1 - l0) / 2)]
            o.prisma('PlasticoNegro', q4, c - nn * 0.006, c + nn * 0.006, e)
        # mandos en el tablero
        a, b = np.array([0, -0.36, 0.74]), np.array([0, 0.05, 0.86])
        e = (b - a) / np.linalg.norm(b - a)
        nn = np.cross(X, e)
        r = np.random.default_rng(i + 5)
        for f in range(3):
            for c in range(7):
                p = np.array([x - 0.3 + c * 0.1, 0, 0]) + a + e * (0.09 + f * 0.11)
                t = r.integers(0, 4)
                if t == 0:
                    o.prisma('PlasticoNegro', [(0.017 * math.cos(k * math.pi / 5), 0.017 * math.sin(k * math.pi / 5)) for k in range(10)], p, p + nn * 0.02, e)
                elif t < 3:
                    m = ('PilotoVerde', 'PilotoRojo', 'PilotoAmbar', 'PlasticoNegro', 'PlasticoNegro')[r.integers(0, 5)]
                    q4 = [(-0.013, -0.013), (0.013, -0.013), (0.013, 0.013), (-0.013, 0.013)]
                    o.prisma(m, q4, p, p + nn * 0.009, e)
                else:
                    o.tubo('AceroOxido', [p, p + nn * 0.03 + e * 0.008], 0.004, 5)
        o.caja('PlasticoNegro', (x, 0.372, 0.5), (0.5, 0.02, 0.5), bisel=0.004)


def taquilla(o, n=3):
    """Taquillas metalicas: n puertas de 0.4 x 1.8, el frente al sur."""
    o.en('Taquilla', 'Metal')
    w, d, h = 0.4, 0.5, 1.82
    o.caja('AceroVerde', (0, 0, 0.05), (w * n - 0.02, d - 0.04, 0.1), sin='z')
    o.caja('AceroVerde', (0, 0.008, 0.1 + (h - 0.1) / 2), (w * n, d - 0.016, h - 0.1), bisel=0.004)
    r = np.random.default_rng(2)
    for i in range(n):
        x = (i - (n - 1) / 2) * w
        abre = 38.0 if i == n - 1 and n > 2 else 0.0
        o.mete((x - w / 2 + 0.01, -d / 2 + 0.006, 0), -abre)
        o.caja('AceroVerde', (w / 2 - 0.01, 0, 0.1 + (h - 0.1) / 2), (w - 0.012, 0.018, h - 0.12), bisel=0.004)
        for k in range(5):
            o.caja('PlasticoNegro', (w / 2 - 0.01, -0.0085, h - 0.2 - k * 0.028), (0.18, 0.003, 0.008))
        o.caja('AceroGris', (w - 0.06, -0.02, 0.98), (0.022, 0.024, 0.1), bisel=0.004)
        o.saca()


def carretilla_gas(o):
    pass


def tuberias(o, L=5.8, n=(5, 4, 3), r=0.11):
    """Pila de tubos de acero sobre durmientes, a lo largo de X."""
    o.en('Tubos', 'Metal')
    for x in (-L * 0.32, L * 0.32):
        o.caja('Tablon', (x, 0, 0.05), (0.14, 2 * r * n[0] + 0.3, 0.1), bisel=0.006)
        for s in (-1, 1):
            o.caja('Tablon', (x, s * (r * n[0] + 0.05), 0.16), (0.12, 0.08, 0.14), bisel=0.006)
    g = np.random.default_rng(6)
    for f, m in enumerate(n):
        z = 0.1 + r + f * r * 1.735
        for i in range(m):
            y = (i - (m - 1) / 2) * 2 * r
            d = g.uniform(-0.12, 0.12)
            a, b = np.array([-L / 2 + d, y, z]), np.array([L / 2 + d, y, z])
            o.tubo('AceroOxido', [a, b], r, 18, tapas=False)
            for p, s in ((a, 1), (b, -1)):  # boca hueca
                k = 18
                P, N, UV, I = [], [], [], []
                for q in range(k + 1):
                    t = 2 * math.pi * q / k
                    e = np.array([0, math.cos(t), math.sin(t)])
                    P += [p + e * r, p + e * (r - 0.008), p + e * (r - 0.008), p + e * (r - 0.008) + X * s * 0.5]
                    N += [-X * s, -X * s, -e, -e]
                    UV += [[t * r, 0], [t * r, 0.01], [t * r, 0.01], [t * r, 0.5]]
                    if q < k:
                        b0 = q * 4
                        I += [[b0, b0 + 1, b0 + 5], [b0, b0 + 5, b0 + 4], [b0 + 2, b0 + 3, b0 + 7], [b0 + 2, b0 + 7, b0 + 6]]
                P, N, I = np.array(P), np.array(N), np.array(I)
                c = np.cross(P[I[:, 1]] - P[I[:, 0]], P[I[:, 2]] - P[I[:, 0]])
                mk = np.einsum('ij,ij->i', c, N[I[:, 0]]) < 0
                I[mk] = I[mk][:, ::-1]
                o.malla('AceroOxido', P, N, UV, I)
                o.cara('Negro', p + X * s * 0.5 + np.array([0, -r, -r]), Y if s < 0 else -Y, Z, 2 * r, 2 * r, 5.0) if s < 0 else o.cara('Negro', p + X * s * 0.5 + np.array([0, r, -r]), -Y, Z, 2 * r, 2 * r, 5.0)


KIT = {
    'Contenedor': lambda o: (o.en('Contenedor', 'Metal'), o.contenedor('Pintura', 'Tablon', 'AceroOxido')),
    'ContenedorAbierto': lambda o: (o.en('Contenedor', 'Metal'), o.contenedor('Pintura', 'Tablon', 'AceroOxido', puertas=(118.0, 95.0))),
    'Cajon': lambda o: cajon(o), 'CajonBajo': lambda o: cajon(o, 1.5, 0.9, 0.75, 5), 'Pale': pale, 'Bobina': bobina, 'Bloque': bloque, 'Bolardo': bolardo,
    'Consola': consola, 'Taquilla': taquilla, 'Tubos': tuberias,
}

if __name__ == '__main__':
    S = sys.argv[1]
    d = {}
    for n in sys.argv[2:] or KIT:
        o = Obra()
        o.manchas = lambda P, N, s, semilla=3: np.clip(0.93 + 0.07 * np.exp(0 * P[:, 0]) - 0.22 * np.exp(-np.clip(P[:, 2], 0, None) / 0.12), 0.3, 1)
        KIT[n](o)
        d[n] = o.guarda(os.path.join(S, 'Kit_' + n + '.glb'))
        for t in o.trozos.values():
            P = np.concatenate([np.concatenate(q['P']) for q in t.values()])
            print('  ', P.min(0).round(2), P.max(0).round(2))
