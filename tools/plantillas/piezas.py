# Piezas de obra que comparten los niveles: puertas, cerca, mastiles de luz, gruas y los edificios de alrededor.
import functools
import math

import numpy as np

from nivel import X, Y, Z


def con(o, nombre):
    """La pieza `nombre` ya con su obra: mastil = con(o, 'mastil')."""
    return functools.partial(globals()[nombre], o)


def puerta(o, x, y, eje, ancho, alto, abre, lado=1, z=0.0, mat='AceroAzul', g=0.3):
    """Marco y hoja abatida `abre` grados; eje: 0 = el muro va en X; 1 = en Y."""
    o.mete((x, y, z), 0 if eje == 0 else 90)
    for s in (-1, 1):
        o.caja('AceroVerde', (s * (ancho / 2 - 0.025), 0, alto / 2), (0.05, g + 0.05, alto), sin='zZ', bisel=0.006)
    o.caja('AceroVerde', (0, 0, alto - 0.025), (ancho, g + 0.05, 0.05), bisel=0.006)
    if abre is not None:
        w, h = ancho - 0.1, alto - 0.07
        o.mete((-lado * (ancho / 2 - 0.055), -g / 2 - 0.03, 0.01), (abre if lado < 0 else -abre))
        o.mete((0, 0, 0), 0, (lado, 1, 1))
        o.caja(mat, (w / 2, 0, h / 2), (w, 0.045, h), bisel=0.004)
        o.caja('AceroGris', (w / 2, 0, 0.12), (w - 0.04, 0.05, 0.2), bisel=0.003)
        for s in (-1, 1):
            o.tubo('AceroGris', [(w - 0.09, s * 0.022, 1.02), (w - 0.09, s * 0.075, 1.02), (w - 0.22, s * 0.075, 1.02)], 0.009, 8)
        o.saca()
        o.saca()
    o.saca()


def nave_lejos(o, x, y, m, giro, mat, plantas, vanos, cub='ChapaCubierta'):
    o.mete((x, y, 0), giro)
    a, b, h = m
    o.caja(mat, (0, 0, h / 2), (a, b, h), sin='zZ', paso=4.0)
    o.caja('HormigonMuro', (0, 0, h + 0.15), (a + 0.4, b + 0.4, 0.3))
    o.cara(cub, (-a / 2, -b / 2, h + 0.31), X, Y, a, b, 5.0)
    hp = h / plantas
    for cara, (w, d) in enumerate(((a, b), (b, a), (a, b), (b, a))):
        o.mete((0, 0, 0), 90 * cara)
        nv = max(1, round(vanos * w / a))
        for i in range(nv):
            xx = -w / 2 + w * (i + 0.5) / nv
            for k in range(plantas):
                z0 = hp * k + hp * 0.30
                ww, hh = w / nv * 0.62, hp * 0.48
                o.cara('VentanaLejos', (xx - ww / 2, -d / 2 - 0.02, z0), X, Z, ww, hh, 9.0)
                o.caja('HormigonMuro', (xx, -d / 2 - 0.05, z0 - 0.08), (ww + 0.3, 0.2, 0.16), sin='Y')
                for t in (0.333, 0.667):
                    o.caja('AceroGris', (xx - ww / 2 + ww * t, -d / 2 - 0.05, z0 + hh / 2), (0.08, 0.05, hh), sin='Y')
                o.caja('AceroGris', (xx, -d / 2 - 0.05, z0 + hh / 2), (ww, 0.05, 0.08), sin='Y')
        o.saca()
    o.saca()


def chimenea(o, x, y, h, r0=1.7, r1=0.95):
    k = 20
    t = np.linspace(0, 2 * math.pi, k + 1)
    for i in range(8):
        z0, z1 = h * i / 8, h * (i + 1) / 8
        a, b = r0 + (r1 - r0) * i / 8, r0 + (r1 - r0) * (i + 1) / 8
        P = np.concatenate([np.stack([x + a * np.cos(t), y + a * np.sin(t), np.full(k + 1, z0)], 1), np.stack([x + b * np.cos(t), y + b * np.sin(t), np.full(k + 1, z1)], 1)])
        N = np.tile(np.stack([np.cos(t), np.sin(t), np.full(k + 1, 0.02)], 1), (2, 1))
        UV = np.concatenate([np.stack([t * 1.4, np.full(k + 1, z0)], 1), np.stack([t * 1.4, np.full(k + 1, z1)], 1)])
        I = np.concatenate([[[j, j + 1, j + k + 2], [j, j + k + 2, j + k + 1]] for j in range(k)])
        o.malla('Ladrillo', P, N, UV, I)
    o.caja('HormigonMuro', (x, y, h), (2.3, 2.3, 0.5), bisel=0.1)


def cerca(o, tramos, alto=3.1):
    """Albardilla y alambre de espino sobre la tapia de cada tramo (a, b)."""
    o.en('Tapia', 'Hormigon')
    for a, b in tramos:
        a, b = np.array(a, float), np.array(b, float)
        c, m = (a + b) / 2, np.abs(b - a)
        o.caja('HormigonMuro', (c[0], c[1], alto + 0.03), (max(m[0], 0.32), max(m[1], 0.32), 0.08), bisel=0.012)
    o.en('Alambre', '')
    for a, b in tramos:
        a, b = np.array([*a, alto + 0.07]), np.array([*b, alto + 0.07])
        L = np.linalg.norm(b - a)
        k = max(1, round(L / 2.6))
        for i in range(k + 1):
            p = a + (b - a) * i / k
            o.angular('AceroOxido', p, p + Z * 0.5, 0.035, 0.005, X)
    o.en('Espino', '')
    for a, b in tramos:
        a, b = np.array([*a, alto + 0.09]), np.array([*b, alto + 0.09])
        L = np.linalg.norm(b - a)
        o.cara('Espino', a, (b - a) / L, Z, L, 0.5, paso=8.0, uv=(0, 0))


def mastil(o, x, y, h, giros, z=0.0, enciende=True):
    """Mastil de acero con un proyector por giro (grados: hacia donde alumbra, 0 = +Y). Devuelve donde va cada luz."""
    o.en('Mastiles', 'Metal')
    o.caja('HormigonMuro', (x, y, z + 0.14), (0.62, 0.62, 0.28), sin='z', bisel=0.03)
    o.caja('AceroGris', (x, y, z + 0.295), (0.36, 0.36, 0.03), bisel=0.004)
    for sx in (-1, 1):
        for sy in (-1, 1):
            o.tubo('AceroOxido', [(x + sx * 0.14, y + sy * 0.14, z + 0.28), (x + sx * 0.14, y + sy * 0.14, z + 0.35)], 0.014, 6)
    o.tubo('AceroGris', [(x, y, z + 0.3), (x, y, z + h * 0.45)], 0.085, 14)
    o.tubo('AceroGris', [(x, y, z + h * 0.45), (x, y, z + h)], 0.062, 14)
    o.caja('AceroGris', (x + 0.10, y, z + 1.25), (0.05, 0.13, 0.34), bisel=0.006)
    luces = []
    for g in giros:
        o.mete((x, y, z + h), g)
        o.tubo('AceroGris', [(0, 0, -0.12), (0, 0.34, -0.02), (0, 0.55, -0.02)], 0.024, 8)
        o.saca()
        w = math.radians(g)
        d = np.array([-math.sin(w), math.cos(w), 0.0])
        c = np.array([x, y, z + h - 0.05]) + d * 0.62
        o.mete(c, g)
        # Caja del proyector, inclinada 38 grados hacia el suelo.
        i = math.radians(38)
        u, v = np.array([0, math.cos(i), -math.sin(i)]), np.array([0, math.sin(i), math.cos(i)])
        q = [(-0.17, -0.11), (0.17, -0.11), (0.17, 0.11), (-0.17, 0.11)]
        o.prisma('AceroGris', q, -u * 0.05, u * 0.05, arriba=v)
        o.cara('FocoVapor' if enciende else 'VidrioApagado', u * 0.054 + v * 0.09 + X * 0.145, -X, -v, 0.29, 0.18, 1.0)
        o.saca()
        luces.append((c + np.array([-math.sin(w) * 0.1, math.cos(w) * 0.1, -0.06]), d))
    return luces


def torno(o, mat, perfil, k=36, mos=1.0):
    """Superficie de revolucion sobre el eje X: perfil [(x, radio)...] con lo de fuera a la izquierda al avanzar en +X."""
    q = np.array(perfil, float)
    d = np.diff(q, axis=0)
    nn = np.stack([-d[:, 1], d[:, 0]], 1) / np.linalg.norm(d, axis=1, keepdims=True)
    t = np.linspace(0, 2 * math.pi, k + 1)
    largo = np.concatenate([[0], np.cumsum(np.linalg.norm(d, axis=1))])
    for i in range(len(d)):
        P, N, UV = [], [], []
        for j, v in ((i, i - 1), (i + 1, i + 1)):
            n = nn[i]
            if 0 <= v < len(nn) and nn[i] @ nn[v] > 0.76:  # codo suave
                n = nn[i] + nn[v]
                n = n / np.linalg.norm(n)
            x, r = q[j]
            P.append(np.stack([np.full(k + 1, x), r * np.cos(t), r * np.sin(t)], 1))
            N.append(np.stack([np.full(k + 1, n[0]), n[1] * np.cos(t), n[1] * np.sin(t)], 1))
            UV.append(np.stack([t * max(q[i][1], q[i + 1][1]) / mos, np.full(k + 1, largo[j])], 1))
        a = np.arange(k)
        I = np.concatenate([np.stack([a, a + 1, a + k + 1], 1), np.stack([a + 1, a + k + 2, a + k + 1], 1)])
        o.malla(mat, np.concatenate(P), np.concatenate(N), np.concatenate(UV), I)


def rueda(o, c, giro):
    """Neumatico de grua con sus surcos, la llanta hundida y las tuercas; el eje es X y mira hacia +X (girada)."""
    o.mete(c, giro)
    p = [(0.05, 0.30), (0.05, 0.455), (0.062, 0.50), (0.085, 0.532), (0.115, 0.55)]
    for x in (0.145, 0.205, 0.265, 0.325):
        p += [(x, 0.55), (x + 0.004, 0.532), (x + 0.016, 0.532), (x + 0.020, 0.55)]
    p += [(0.365, 0.545), (0.392, 0.525), (0.410, 0.49), (0.418, 0.44), (0.414, 0.385), (0.398, 0.345), (0.385, 0.335)]
    torno(o, 'Goma', p, 44)
    torno(o, 'AceroGris', [(0.385, 0.335), (0.402, 0.330), (0.404, 0.316), (0.390, 0.305), (0.335, 0.295), (0.305, 0.27), (0.300, 0.21), (0.318, 0.165), (0.318, 0.115),
                           (0.375, 0.105), (0.388, 0.090), (0.390, 0.0)], 44)
    for i in range(10):
        a = i * math.pi / 5
        y, z = 0.19 * math.cos(a), 0.19 * math.sin(a)
        o.tubo('AceroOxido', [(0.298, y, z), (0.332, y, z)], 0.0135, 6)
    o.saca()


def portico(o, x0, x1, y0, y1, h, carro=0.5, color='PinturaAmarilla', cuelga=None):
    """Grua portico sobre ruedas: dos patas por lado, dos vigas cajon, carro y, si `cuelga` (z), los cables hasta ahi."""
    o.en('Grua', 'Metal')
    for x in (x0, x1):
        for y in (y0, y1):
            o.prisma(color, [(-0.24, -0.3), (0.24, -0.3), (0.24, 0.3), (-0.24, 0.3)], (x, y, 1.1), (x, y, h), arriba=Y)
        o.prisma(color, [(-0.22, -0.28), (0.22, -0.28), (0.22, 0.28), (-0.22, 0.28)], (x, y0 - 0.9, 1.25), (x, y1 + 0.9, 1.25))
        o.prisma(color, [(-0.16, -0.2), (0.16, -0.2), (0.16, 0.2), (-0.16, 0.2)], (x, y0, h * 0.62), (x, y1, h * 0.62))
        for a, b in ((y0, y1), (y1, y0)):  # cruz entre las patas
            o.tubo(color, [(x, a, h * 0.62), (x, b, h - 0.4)], 0.07, 8)
        for y in (y0 - 0.55, y1 + 0.55, y0 + 0.55, y1 - 0.55):  # ruedas
            o.tubo('AceroOxido', [(x - 0.3, y, 0.55), (x + 0.3, y, 0.55)], 0.09, 12)
            for g in (0, 180):
                rueda(o, (x, y, 0.55), g)
        for s in (-1, 1):  # franjas de aviso
            o.caja('AceroAmarillo', (x, y0 if s < 0 else y1, 1.72), (0.50, 0.62, 0.5), bisel=0.01)
    for y in (y0, y1):
        o.prisma(color, [(-0.32, -0.55), (0.32, -0.55), (0.32, 0.55), (-0.32, 0.55)], (x0 - 1.4, y, h + 0.45), (x1 + 1.4, y, h + 0.45))
        o.caja('AceroOxido', ((x0 + x1) / 2, y, h + 1.03), (x1 - x0 + 2.6, 0.09, 0.08))
        o.barandilla(color, [(x0 - 1.3, y + (0.5 if y > (y0 + y1) / 2 else -0.5), h + 1.0), (x1 + 1.3, y + (0.5 if y > (y0 + y1) / 2 else -0.5), h + 1.0)], 1.0, 2.4, zocalo=False)
    for x in (x0 - 1.4, x1 + 1.4):
        o.prisma(color, [(-0.2, -0.3), (0.2, -0.3), (0.2, 0.3), (-0.2, 0.3)], (x, y0, h + 0.4), (x, y1, h + 0.4))
    xc, yc = x0 + (x1 - x0) * carro, (y0 + y1) / 2
    o.caja('AceroGris', (xc, yc, h + 1.32), (3.0, y1 - y0 + 0.6, 0.42), bisel=0.03)
    o.caja('ChapaGris', (xc - 0.5, yc, h + 1.95), (1.5, 1.7, 0.95), bisel=0.03)
    o.tubo('AceroOxido', [(xc + 0.75, yc - 0.8, h + 1.75), (xc + 0.75, yc + 0.8, h + 1.75)], 0.28, 16)
    o.caja(color, (xc + 1.9, yc - 0.9, h - 0.8), (1.5, 1.6, 1.9), sin='Y', bisel=0.03)  # cabina
    o.cara('VentanaLejos', (xc + 1.25, yc - 1.71, h - 1.3), X, Z, 1.3, 1.2, 1.0)
    # escalera de mano por una pata
    for s in (-0.22, 0.22):
        o.tubo('AceroGris', [(x0 - 0.42, y0 + s, 1.4), (x0 - 0.42, y0 + s, h + 1.0)], 0.018, 6)
    for k in range(int((h - 1.6) / 0.3)):
        o.tubo('AceroGris', [(x0 - 0.42, y0 - 0.22, 1.6 + 0.3 * k), (x0 - 0.42, y0 + 0.22, 1.6 + 0.3 * k)], 0.012, 5)
    if cuelga is not None:
        for sx in (-1, 1):
            for sy in (-1, 1):
                o.tubo('AceroOxido', [(xc + sx * 1.1, yc + sy * 0.6, h + 1.2), (xc + sx * 2.2, yc + sy * 0.8, cuelga + 0.36)], 0.014, 5, tapas=False)
        o.caja(color, (xc, yc, cuelga + 0.24), (5.9, 0.5, 0.26), bisel=0.02)
        for sx in (-1, 1):
            o.caja(color, (xc + sx * 2.9, yc, cuelga + 0.16), (0.22, 2.36, 0.2), bisel=0.02)
    return xc, yc


def grua_muelle(o, x, y, giro, e=1.0, color='PinturaRoja'):
    """Grua de muelle lejana (la silueta): cuatro patas, pluma y tirantes."""
    o.mete((x, y, 0), giro)
    s = [(-0.8 * e, -0.8 * e), (0.8 * e, -0.8 * e), (0.8 * e, 0.8 * e), (-0.8 * e, 0.8 * e)]
    f = [(-0.5 * e, -0.7 * e), (0.5 * e, -0.7 * e), (0.5 * e, 0.7 * e), (-0.5 * e, 0.7 * e)]
    for sx in (-1, 1):
        for sy in (-1, 1):
            o.prisma(color, s, (sx * 9 * e, sy * 9 * e, 0), (sx * 7 * e, sy * 8 * e, 34 * e), arriba=Y)
        o.prisma(color, f, (sx * 8.4 * e, -9 * e, 13 * e), (sx * 8.4 * e, 9 * e, 13 * e))
        o.prisma(color, f, (sx * 7 * e, -26 * e, 34 * e), (sx * 7 * e, 48 * e, 34 * e))
        o.prisma(color, f, (sx * 7 * e, 8 * e, 34 * e), (sx * 2 * e, 5 * e, 56 * e), arriba=Y)
        for yy in (24, 44):
            o.tubo(color, [(sx * 2 * e, 5 * e, 56 * e), (sx * 7 * e, yy * e, 34.6 * e)], 0.22 * e, 6, tapas=False)
        o.tubo(color, [(sx * 2 * e, 5 * e, 56 * e), (sx * 7 * e, -24 * e, 34.6 * e)], 0.22 * e, 6, tapas=False)
    for yy in (-26, -8, 8, 26, 48):
        o.prisma(color, f, (-7 * e, yy * e, 34 * e), (7 * e, yy * e, 34 * e), arriba=Z)
    o.caja('ChapaGris', (0, -16 * e, 37.5 * e), (9 * e, 12 * e, 6 * e))
    o.caja('AceroGris', (0, 16 * e, 32 * e), (3 * e, 3 * e, 3 * e))
    o.saca()
