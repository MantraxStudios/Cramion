# El nivel de la plantilla FPS, "Nave 7": un patio de carga, una nave con puente grua y un anexo de dos plantas.
#   python -P nivel_fps.py <carpeta glb> <nivel.json>
# Planta (x este, y norte): patio x -21..21, y 0..22; nave x -16..14, y 22..46; anexo x 14..21, y 22..46.
import json
import math
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from materiales_nivel import materiales  # noqa: E402
from nivel import Nivel, Obra, X, Y, Z  # noqa: E402
import piezas  # noqa: E402

G, J = sys.argv[1:3]
o, n = Obra(), Nivel()
materiales(n)
r = np.random.default_rng(7)
puerta, nave_lejos, chimenea, cerca, mastil = (piezas.con(o, f) for f in ('puerta', 'nave_lejos', 'chimenea', 'cerca', 'mastil'))

# --- Cotas ---
E = 8.5  # alero
C = 10.6  # cumbrera
XM = -1.0  # x de la cumbrera
P1 = 3.6  # planta alta y entreplanta
GM = 0.3
filas = [22.3, 28.0, 34.0, 40.0, 45.7]


def tejado(x):
    return E + (C - E) * ((x + 16) / (XM + 16) if x <= XM else (14 - x) / (14 - XM))


# === Suelos ===================================================================
o.en('Patio', 'Hormigon')
o.losa('Asfalto', -21, 0, 21, 22, 0.0, 0.5)
o.en('PatioOeste', 'Hormigon')
o.losa('Asfalto', -21, 22, -16.15, 46, 0.0, 0.5)
for k, (y0, y1) in enumerate(((22.15, 34), (34, 45.85))):
    o.en(f'SueloNave{k}', 'Hormigon')
    o.losa('HormigonSuelo', -15.85, y0, -1, y1, 0.0, 0.5)
    o.losa('HormigonSuelo', -1, y0, 13.85, y1, 0.0, 0.5)
o.en('SueloAnexo', 'Hormigon')
o.losa('Baldosa', 14.15, 22.15, 20.85, 45.85, 0.0, 0.5)
# umbrales de las puertas de la nave y del anexo
o.en('SueloNave0', 'Hormigon')
for x0, x1 in ((-8, -4), (8.5, 9.6)):
    o.losa('HormigonSuelo', x0, 21.85, x1, 22.15, 0.0, 0.5)
o.losa('HormigonSuelo', 17.0, 21.85, 18.1, 22.15, 0.0, 0.5)
o.en('SueloNave1', 'Hormigon')
o.losa('HormigonSuelo', -16.15, 41.4, -15.85, 42.6, 0.0, 0.5)
for y0, y1 in ((25.0, 26.2), (36.6, 37.8)):
    o.losa('HormigonSuelo', 13.85, y0, 14.15, y1, 0.0, 0.5)
# rampa de carga delante del porton
o.en('Patio', 'Hormigon')
o.caja('HormigonMuro', (-9.0, 20.9, 0.06), (0.3, 1.9, 0.12), sin='z', bisel=0.02)
o.caja('HormigonMuro', (-3.0, 20.9, 0.06), (0.3, 1.9, 0.12), sin='z', bisel=0.02)

# === Nave: muros ==============================================================
ventS = [(1.0, 6.0, 4.7, 7.2), (14.2, 19.2, 4.7, 7.2), (21.4, 26.4, 4.7, 7.2)]
fuera = [(3.4, 'Ladrillo'), (3.62, 'HormigonMuro'), (E, 'ChapaVerde')]
dentro = [(3.4, 'LadrilloPintado'), (3.62, 'HormigonMuro'), (E, 'ChapaGris')]
o.en('MuroSur', 'Hormigon')
o.muro((-16.15, 22), (14, 22), 0, E, GM, dentro, fuera, [(8.15, 12.15, 0, 4.2), (24.65, 25.75, 0, 2.25)] + [(a + 0.15, b + 0.15, c, d) for a, b, c, d in ventS], canto='HormigonMuro')
o.en('MuroOeste', 'Hormigon')
ventO = [(0.9, 5.3, 4.7, 7.2), (6.8, 11.2, 4.7, 7.2), (12.8, 17.2, 4.7, 7.2), (18.8, 23.2, 4.7, 7.2)]
o.muro((-16, 46), (-16, 22), 0, E, GM, dentro, fuera, [(3.4, 4.6, 0, 2.25)] + [(24 - b, 24 - a, c, d) for a, b, c, d in ventO], canto='HormigonMuro')
o.en('MuroNorte', 'Hormigon')
o.muro((21.15, 46), (-16.15, 46), 0, E, GM, dentro, fuera, [(9.0, 14.0, 4.7, 7.2), (16.0, 21.0, 4.7, 7.2), (31.0, 36.0, 4.7, 7.2)], canto='HormigonMuro')
o.en('MuroEste', 'Hormigon')
dentroE = [(3.4, 'YesoRoto'), (E, 'YesoPintado')]
puertasE = [(3.0, 4.2, 0, 2.25), (14.6, 15.8, 0, 2.25), (22.2, 23.3, P1, P1 + 2.2), (9.4, 14.6, P1 + 1.05, P1 + 2.75), (15.4, 20.6, P1 + 1.05, P1 + 2.75)]
o.muro((14, 22), (14, 46), 0, E, GM, dentro, dentroE, puertasE, canto='HormigonMuro')
# hastiales
for y, s in ((22, -1), (46, 1)):
    o.en('MuroSur' if s < 0 else 'MuroNorte', 'Metal')
    q = [(-16.15, E), (14.15, E), (XM, C)]
    for m, a, b in (('ChapaVerde', y + s * 0.02, y + s * 0.15), ('ChapaGris', y - s * 0.15, y - s * 0.02)):
        tri = [(px * (1 if s > 0 else 1), pz) for px, pz in q]
        o.prisma(m, [(-px, pz) for px, pz in tri] if s < 0 else tri, (0, a if s < 0 else b, 0), (0, b if s < 0 else a, 0)) if False else None
        P = np.array([[px, (y + s * 0.15) if m == 'ChapaVerde' else (y - s * 0.15), pz] for px, pz in q])
        nn = Y * s * (1 if m == 'ChapaVerde' else -1)
        T = np.array([[0, 1, 2]])
        if np.cross(P[1] - P[0], P[2] - P[0]) @ nn < 0:
            T = T[:, ::-1]
        o.malla(m, P, np.tile(nn, (3, 1)), P[:, [0, 2]], T)

# ventanas de la nave
clave = 'VidriosNave'
o.en('CarpinteriaNave', 'Metal')
for i, (a, b, c, d) in enumerate(ventS):
    o.ventana('AceroVerde', 'VidrioSucio', (-16 + a, 22), (-16 + b, 22), c, d, 0.06, 6, 3, set(r.choice(18, 5, False)), clave)
for i, (a, b, c, d) in enumerate(ventO):
    o.ventana('AceroVerde', 'VidrioSucio', (-16, 46 - a), (-16, 46 - b), c, d, 0.06, 6, 3, set(r.choice(18, 6, False)), clave)
for a, b, c, d in [(9.0, 14.0, 4.7, 7.2), (16.0, 21.0, 4.7, 7.2), (31.0, 36.0, 4.7, 7.2)]:
    o.ventana('AceroVerde', 'VidrioSucio', (21.15 - a, 46), (21.15 - b, 46), c, d, 0.06, 6, 3, set(r.choice(18, 4, False)), clave)
# ventanas de la sala de control
for a, b, c, d in puertasE[3:]:
    o.ventana('AceroGris', 'Vidrio', (14, 22 + a), (14, 22 + b), c, d, 0.05, 4, 1, (), 'VidriosControl')

# cubierta con lucernarios
o.en('Cubierta', 'Metal')
largo = [math.hypot(XM + 16, C - E), math.hypot(14 - XM, C - E)]
luc = [(23.6, 26.6), (29.6, 32.6), (35.6, 38.6), (41.6, 44.6)]
for lado in (0, 1):
    x0 = -16.35 if lado == 0 else 14.35
    pie = np.array([x0, 0, tejado(-16 if lado == 0 else 14) - 0.05])
    cu = np.array([XM, 0, C])
    v = cu - pie
    L = np.linalg.norm(v)
    v /= L
    f0, f1 = 0.30, 0.78
    tramos = [(21.6, 46.4, 0.0, f0), (21.6, 46.4, f1, 1.0)]
    ys = [21.6] + [q for t in luc for q in t] + [46.4]
    tramos += [(ys[i], ys[i + 1], f0, f1) for i in range(0, len(ys), 2)]
    for y0, y1, a, b in tramos:
        for dz, mat, haz in ((0.10, 'ChapaCubierta', 1), (0.0, 'ChapaGris', -1)):
            p = pie + v * L * a + Z * dz
            if (lado == 0) == (haz > 0):  # u x v hacia arriba en el faldon oeste: u = -Y
                o.cara(mat, p + Y * y1, -Y, v, y1 - y0, L * (b - a), 1.5)
            else:
                o.cara(mat, p + Y * y0, Y, v, y1 - y0, L * (b - a), 1.5)
    for y0, y1 in luc:  # marco y placas de los lucernarios
        o.en('Cubierta', 'Metal')
        for t in (f0, f1):
            p = pie + v * L * t
            o.caja('AceroVerde', (p[0], (y0 + y1) / 2, p[2] + 0.05), (0.08, y1 - y0, 0.14))
        for yy in (y0, (y0 + y1) / 2, y1):
            o.prisma('AceroVerde', [(-0.03, -0.05), (0.03, -0.05), (0.03, 0.09), (-0.03, 0.09)], pie + v * L * f0 + Y * yy, pie + v * L * f1 + Y * yy)
        o.en('Placas', '')
        nn = 5
        for k in range(nn):
            for h in range(2):
                if r.random() < 0.34:
                    continue
                a = f0 + (f1 - f0) * k / nn
                ya = y0 + (y1 - y0) * h / 2
                p = pie + v * L * a + Z * 0.06
                o.cara('Policarbonato', p + Y * ya, Y, v, (y1 - y0) / 2, L * (f1 - f0) / nn, 5.0)
        o.en('Cubierta', 'Metal')
    # correas
    for t in np.linspace(0.02, 0.98, 9):
        p = pie + v * L * t - Z * 0.02
        o.canal('AceroVerde', p + Y * 22.0, p + Y * 46.0, 0.16, 0.06, 0.006)
o.caja('ChapaCubierta', (XM, 34, C + 0.12), (0.5, 24.9, 0.05))

# === Estructura ==============================================================
o.en('Estructura', 'Metal')
for y in filas:
    o.pilar('AceroVerde', -15.68, y, 0, 8.4, 0.3, 0.3)
    o.pilar('AceroVerde', 13.68, y, 0, 8.4, 0.3, 0.3)
    o.pilar('AceroVerde', -2.2, y, 0, 7.55, 0.32, 0.3)
    o.cercha('AceroVerde', (-15.9, y), (13.9, y), E - 0.08, E - 0.08, C - 0.1, (XM + 15.9) / 29.8, 1.0, 14)
# carrileras del puente grua
for x in (-15.2, -2.72):
    o.viga('AceroOxido', (x, 22.4, 6.05), (x, 45.6, 6.05), 0.5, 0.26, 0.016, 0.026)
    for y in filas:
        s = -1 if x < -10 else 1
        o.caja('AceroVerde', (x + s * 0.2, y, 5.7), (0.62, 0.24, 0.2), bisel=0.01)
# arriostramiento en cruz
for a, b in ((22.3, 28.0), (40.0, 45.7)):
    for x in (13.62, -15.6):
        for q0, q1 in (((x, a, 0.4), (x, b, 5.2)), ((x, a, 5.2), (x, b, 0.4))):
            o.angular('AceroVerde', q0, q1, 0.07, 0.008, X)

# === Entreplanta (x 9.6..13.85, y 27.8..45.85) ================================
o.en('Entreplanta', 'Metal', P1)
o.losa('ChapaLagrima', 9.6, 27.9, 13.85, 45.85, P1, 0.5, grueso=0.012, canto='AceroVerde', techo='AceroVerde')
for y in np.arange(28.1, 45.9, 1.45):
    o.viga('AceroVerde', (9.7, y, P1 - 0.12), (13.85, y, P1 - 0.12), 0.18, 0.09, 0.006, 0.009)
o.viga('AceroVerde', (9.72, 27.85, P1 - 0.14), (9.72, 45.85, P1 - 0.14), 0.26, 0.14, 0.009, 0.013)
for y in (28.0, 32.4, 36.8, 41.2, 45.6):
    o.pilar('AceroVerde', 9.72, y, 0, P1 - 0.27, 0.18, 0.18)
o.barandilla('PinturaAmarilla', [(9.66, 45.8, P1), (9.66, 27.95, P1), (12.0, 27.95, P1)])
o.escalera('ChapaLagrima', 'AceroVerde', (12.95, 23.35), (0, 1), 1.5, 0.0, P1, 0.24, 0.18)

# === Anexo ===================================================================
yes = [(1.35, 'ZocaloVerde'), (P1, 'YesoRoto')]
o.en('AnexoMuros', 'Hormigon')
fueraA = [(3.4, 'Ladrillo'), (3.62, 'HormigonMuro'), (7.3, 'HormigonPanel')]
yesA = [(1.35, 'ZocaloVerde'), (3.45, 'YesoRoto'), (7.3, 'YesoPintado')]
o.muro((14, 22), (21.15, 22), 0, 7.3, GM, yesA, fueraA, [(3.0, 4.1, 0, 2.25), (1.2, 3.6, P1 + 1.0, P1 + 2.4), (4.4, 6.4, P1 + 1.0, P1 + 2.4)], canto='HormigonMuro')
o.muro((21, 22), (21, 46), 0, 7.3, GM, yesA, fueraA, [(2.0, 4.4, 1.3, 2.5), (10.0, 12.4, 1.3, 2.5)] + [(a, a + 2.6, P1 + 1.0, P1 + 2.4) for a in (2.0, 9.6, 13.4)], canto='HormigonMuro')
for y, g in ((30.0, 0.16), (38.0, 0.16)):
    o.muro((14.15, y), (20.85, y), 0, 3.3, g, yes, yes, [(0.9, 2.0, 0, 2.15)], canto='AceroVerde', borde=False, tapa=False)
# forjado con el hueco de la escalera
o.en('AnexoForjado', 'Hormigon', P1)
hueco = (19.35, 39.0, 20.85, 44.3)
o.losa('Baldosa', 14.15, 22.15, 20.85, 45.85, P1, 0.5, [hueco], 'HormigonMuro', 0.3, 'YesoTecho')
o.losa('ChapaLagrima', 13.85, 44.2, 14.15, 45.3, P1, 0.5)
o.muro((14.15, 30.0), (20.85, 30.0), P1, 7.0, 0.16, 'YesoPintado', 'YesoPintado', [(0.9, 2.0, P1, P1 + 2.15)], canto='AceroVerde', borde=False, tapa=False)
o.en('AnexoTecho', 'Hormigon', 7.0)
o.cara('YesoTecho', (14.15, 45.85, 7.0), X, -Y, 6.7, 23.7, 1.0)
o.cara('Grava', (13.9, 21.9, 7.32), X, Y, 7.4, 24.2, 1.0)
o.en('AnexoEscalera', 'Metal')
o.escalera('ChapaLagrima', 'AceroVerde', (20.08, 39.18), (0, 1), 1.3, 0.0, P1, 0.27, 0.18, (True, False))
o.en('AnexoBaranda', 'Metal', P1)
o.barandilla('PinturaAmarilla', [(19.3, 44.25, P1), (19.3, 38.95, P1), (20.8, 38.95, P1)])
# marcos y hojas de puerta (abiertas)
o.en('Puertas', 'Metal')


puerta(9.05, 22, 0, 1.1, 2.25, 105, 1)
puerta(17.55, 22, 0, 1.1, 2.25, 88, -1)
puerta(-16, 42.0, 1, 1.2, 2.25, 96, 1)
puerta(14, 25.6, 1, 1.2, 2.25, 100, 1, mat='AceroVerde')
puerta(14, 37.2, 1, 1.2, 2.25, 92, -1, mat='AceroVerde')
puerta(14, 44.75, 1, 1.1, 2.2, 95, 1, P1, mat='AceroGris')
for y, z in ((30.0, 0), (38.0, 0), (30.0, P1)):
    puerta(15.6, y, 0, 1.1, 2.15, None, 1, z, g=0.16)
# persiana del porton, medio subida
o.en('Porton', 'Metal')
o.cara('Persiana', (-8.0, 21.93, 3.35), X, Z, 4.0, 0.85, 2.0)
o.cara('Persiana', (-4.0, 21.99, 3.35), -X, Z, 4.0, 0.85, 2.0)
o.caja('AceroVerde', (-6, 21.96, 3.33), (4.0, 0.07, 0.09), bisel=0.008)
for x in (-8.04, -3.96):
    o.canal('AceroVerde', (x, 21.96, 0), (x, 21.96, 4.2), 0.12, 0.07 * (1 if x < -6 else 1), 0.006, X)
o.caja('AceroVerde', (-6, 22.32, 4.42), (4.5, 0.42, 0.46), bisel=0.02)

# === Cerramiento del patio ===================================================
o.en('Tapia', 'Hormigon')
co = [(3.1, 'HormigonPanel')]
o.muro((-21, 46), (-21, 0), 0, 3.1, 0.22, co, co)
o.muro((-21, 0), (-13.6, 0), 0, 3.1, 0.22, co, co)
o.muro((-10.4, 0), (21, 0), 0, 3.1, 0.22, co, co)
o.muro((21, 0), (21, 21.85), 0, 3.1, 0.22, co, co)
o.muro((-16.15, 46), (-21, 46), 0, 3.1, 0.22, co, co)
for x, y, m in ((-13.69, 0, (0.4, 0.46, 3.5)), (-10.31, 0, (0.4, 0.46, 3.5))):
    o.caja('HormigonMuro', (x, y, m[2] / 2), m, sin='z', bisel=0.02)
cerca([((-21, 45.8), (-21, 0)), ((-21, 0), (-13.6, 0)), ((-10.4, 0), (21, 0)), ((21, 0), (21, 21.8))])
mastil(-20.3, 18.6, 7.5, (-30,))
mastil(20.2, 9.6, 7.5, (140,))

# === Fuera del recinto =======================================================
o.en('Fuera', 'Tierra')
o.losa('Asfalto', -60, -11, 60, -3.2, -0.02, 4.0)
o.losa('HormigonMuro', -60, -3.2, 60, -0.11, 0.0, 2.0, grueso=0.14)
o.losa('Hierba', -110, -90, 110, -11, -0.03, 8.0)
o.losa('Hierba', -110, -11, -21.1, 130, -0.04, 8.0)
o.losa('Hierba', 21.1, -0.1, 110, 130, -0.04, 8.0)
o.losa('Hierba', -21.1, 46.1, 21.1, 130, -0.04, 8.0)
o.en('Vecinos', 'Hormigon')


nave_lejos(-52, 30, (34, 22, 13), 4, 'Ladrillo', 3, 8)
nave_lejos(48, 34, (30, 40, 11), -3, 'HormigonPanel', 3, 7)
nave_lejos(8, 82, (46, 20, 15), 2, 'Ladrillo', 4, 11)
nave_lejos(-34, -34, (28, 18, 9), 8, 'LadrilloPintado', 2, 7)
nave_lejos(26, -38, (36, 20, 12), -6, 'HormigonPanel', 3, 9)
chimenea(-44, 52, 34)
chimenea(30, 74, 27)

fuera_glb = o.guarda(os.path.join(G, 'Nivel_fps.glb'))
n.d['obra'] = [{'n': k, 'sup': s, 'col': k.split('@')[0] not in ('Alambre', 'Espino', 'Vecinos', 'Fuera', 'Placas'), 'sombra': k.split('@')[0] not in ('Espino', 'Placas', 'VidriosNave', 'VidriosControl'), 'vidrio': s == 'Cristal'} for k, (s, m) in fuera_glb.items()]

exec(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'nivel_fps_cosas.py'), encoding='utf-8').read())
for a, b, ancho in o.rampas:
    n.rampa(a, b, ancho)
n.guarda(J)
