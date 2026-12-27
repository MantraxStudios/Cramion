# El nivel de la plantilla TPS, "Terminal Sur": un patio de contenedores al atardecer, recien llovido.
#   python -P nivel_tps.py <carpeta glb> <nivel.json>
# Planta (x este, y norte): recinto x -24..24, y 0..56. Se entra por el sur; el muelle de carga al noroeste, el taller
# al noreste, la grua portico en medio y la puerta de salida al norte.
import math
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import piezas  # noqa: E402
from materiales_nivel import materiales  # noqa: E402
from nivel import Nivel, Obra, X, Y, Z  # noqa: E402

G, J = sys.argv[1:3]
o, n = Obra(), Nivel()
materiales(n)
r = np.random.default_rng(11)
puerta, nave_lejos, chimenea, cerca, mastil, portico, grua_muelle = (
    piezas.con(o, f) for f in ('puerta', 'nave_lejos', 'chimenea', 'cerca', 'mastil', 'portico', 'grua_muelle'))
PM = 1.1  # altura del muelle

# === Suelos ===================================================================
for k, (y0, y1) in enumerate(((0, 14), (14, 28), (28, 42), (42, 56))):
    o.en(f'Patio{k}', 'Hormigon')
    o.losa('Asfalto', -24, y0, 24, y1, 0.0, 0.5, huecos=((), (), [(8, 38, 24, 42)], [(-24, 45, -10, 56), (8, 42, 24, 56)])[k])
o.en('SueloTaller', 'Hormigon')
o.losa('HormigonSuelo', 8, 38, 24, 56, 0.02, 0.5)
o.caja('HormigonMuro', (8.0, 47, 0.0), (0.16, 18, 0.05), sin='z', bisel=0.01)
o.caja('HormigonMuro', (16, 38.0, 0.0), (16, 0.16, 0.05), sin='z', bisel=0.01)

# === Recinto ==================================================================
o.en('Tapia', 'Hormigon')
co = [(3.1, 'HormigonPanel')]
tramos = [((-24, 56), (-24, 0)), ((-24, 0), (-1.75, 0)), ((1.75, 0), (24, 0)), ((24, 0), (24, 56)), ((24, 56), (1.75, 56)), ((-1.75, 56), (-24, 56))]
for a, b in tramos:
    o.muro(a, b, 0, 3.1, 0.22, co, co)
for x in (-1.72, 1.72):
    for y in (0, 56):
        o.caja('HormigonMuro', (x, y, 1.75), (0.4, 0.46, 3.5), sin='z', bisel=0.02)
cerca(tramos)

# === Muelle de carga (noroeste) ===============================================
o.en('Muelle', 'Hormigon')
o.losa('HormigonSuelo', -23.85, 45, -10, 55.85, PM, 0.5)
o.muro((-23.89, 45), (-10, 45), 0, PM - 0.12, 0.2, [(PM, 'HormigonMuro')], [(PM, 'HormigonMuro')], tapa=False)
o.muro((-10, 45), (-10, 55.89), 0, PM - 0.12, 0.2, [(PM, 'HormigonMuro')], [(PM, 'HormigonMuro')], tapa=False)
o.en('MuelleCanto', 'Metal')
o.caja('AceroAmarillo', (-16.9, 44.92, PM - 0.06), (13.98, 0.26, 0.13), bisel=0.012)
o.caja('AceroAmarillo', (-9.92, 47.0, PM - 0.06), (0.26, 4.0, 0.13), bisel=0.012)
for x in (-21.6, -19.0, -14.4, -12.0):  # topes de goma
    o.caja('Goma', (x, 44.80, 0.62), (0.45, 0.16, 0.5), bisel=0.03)
# rampa del este (y 49..53) y escalera del sur
o.en('Rampa', 'Hormigon')
P = np.array([[-10, 49, PM], [-10, 53, PM], [-3.6, 53, 0.0], [-3.6, 49, 0.0]], float)
nn = np.cross(P[3] - P[0], P[1] - P[0])
nn /= np.linalg.norm(nn)
o.malla('HormigonSuelo', P, np.tile(nn, (4, 1)), P[:, :2], np.array([[0, 2, 1], [0, 3, 2]]) if np.cross(P[2] - P[0], P[1] - P[0]) @ nn > 0 else np.array([[0, 1, 2], [0, 2, 3]]))
for y in (49.0, 53.0):
    s = -1 if y < 51 else 1
    T = np.array([[-10, y, 0], [-3.6, y, 0], [-10, y, PM]], float)
    I = np.array([[0, 1, 2]])
    if np.cross(T[1] - T[0], T[2] - T[0]) @ (Y * s) < 0:
        I = I[:, ::-1]
    o.malla('HormigonMuro', T, np.tile(Y * s, (3, 1)), T[:, [0, 2]], I)
o.en('Barandillas', 'Metal')
o.barandilla('AceroAmarillo', [(-10.0, 53.05, PM), (-3.7, 53.05, 0.0)], 1.0, 1.6)
o.barandilla('AceroAmarillo', [(-10.05, 53.1, PM), (-10.05, 55.7, PM)], 1.05, 1.3)
o.en('Escalera', 'Hormigon')
for k in range(6):
    z = PM * (k + 1) / 7
    o.caja('HormigonMuro', (-17.0, 43.36 + 0.28 * k, z / 2), (1.9, 0.3, z), sin='z', bisel=0.01)
# marquesina del muelle
o.en('Marquesina', 'Metal')
for x in (-22.8, -17.0, -11.2):
    for y, h in ((46.2, 5.1), (54.6, 5.6)):
        o.pilar('AceroVerde', x, y, PM, h, 0.22, 0.22, eje=Y)
    o.viga('AceroVerde', (x, 45.0, 5.12), (x, 55.8, 5.74), 0.3, 0.16)
for y in np.linspace(45.2, 55.5, 7):
    z = 5.12 + (y - 45.0) / 10.8 * 0.62 + 0.2
    o.canal('AceroGris', (-23.6, y, z), (-10.4, y, z), 0.14, 0.06)
u = np.array([0, 10.9, 0.626])
L = np.linalg.norm(u)
u /= L
o.cara('ChapaCubierta', np.array([-23.7, 44.95, 5.42]), X, u, 13.4, L, 1.5)
o.cara('ChapaGris', np.array([-10.3, 44.95, 5.40]), -X, u, 13.4, L, 1.5)
o.caja('AceroVerde', (-17.0, 44.93, 5.36), (13.5, 0.05, 0.24), bisel=0.006)

# === Taller (noreste) =========================================================
o.en('Taller', 'Hormigon')
dentro, fuera = [(2.4, 'LadrilloPintado'), (5.7, 'ChapaGris')], [(2.4, 'Ladrillo'), (5.7, 'ChapaVerde')]
o.muro((23.7, 38), (23.7, 55.7), 0, 5.7, 0.24, dentro, fuera, [(3.0, 8.0, 3.0, 4.6), (10.0, 15.0, 3.0, 4.6)], canto='HormigonMuro')
o.muro((23.8, 55.7), (8.0, 55.7), 0, 5.7, 0.24, dentro, fuera, [(2.6, 7.6, 3.0, 4.6)], canto='HormigonMuro')
o.muro((8.1, 55.8), (8.1, 50.0), 0, 5.7, 0.24, dentro, fuera, canto='HormigonMuro')
o.muro((17.6, 38.1), (23.8, 38.1), 0, 5.7, 0.24, dentro, fuera, canto='HormigonMuro')
o.en('CarpinteriaTaller', 'Metal')
clave = 'VidriosTaller'
o.ventana('AceroVerde', 'VidrioSucio', (23.7, 41.0), (23.7, 46.0), 3.0, 4.6, 0.06, 6, 2, set(r.choice(12, 3, False)), clave)
o.ventana('AceroVerde', 'VidrioSucio', (23.7, 48.0), (23.7, 53.0), 3.0, 4.6, 0.06, 6, 2, set(r.choice(12, 4, False)), clave)
o.ventana('AceroVerde', 'VidrioSucio', (21.2, 55.7), (16.2, 55.7), 3.0, 4.6, 0.06, 6, 2, set(r.choice(12, 3, False)), clave)
o.en('EstructuraTaller', 'Metal')
for x in (8.35, 15.9, 23.35):
    for y in (38.35, 44.2, 50.0, 55.35):
        if x == 15.9 and y in (44.2, 50.0):
            continue
        o.pilar('AceroVerde', x, y, 0.02, 5.6, 0.24, 0.24, eje=Y)
for y in (38.35, 44.2, 50.0, 55.35):
    o.viga('AceroVerde', (8.1, y, 5.72), (23.7, y, 6.72), 0.36, 0.17)
for x in np.linspace(8.4, 23.4, 9):
    z = 5.72 + (x - 8.1) / 15.6 * 1.0 + 0.25
    o.canal('AceroGris', (x, 37.7, z), (x, 56.0, z), 0.16, 0.06)
o.en('CubiertaTaller', 'Metal')
u = np.array([15.9, 0, 1.02])
L = np.linalg.norm(u)
u /= L
p0 = np.array([7.9, 37.6, 6.05])
luc = [(41.0, 43.4), (46.6, 49.0), (52.2, 54.6)]
ys = [37.6] + [q for t in luc for q in t] + [56.1]
for y0, y1, a, b in [(37.6, 56.1, 0.0, 0.22), (37.6, 56.1, 0.80, 1.0)] + [(ys[i], ys[i + 1], 0.22, 0.80) for i in range(0, len(ys), 2)]:
    q = np.array([p0[0], 0, p0[2]]) + u * L * a
    o.cara('ChapaCubierta', q + Y * y0, u, Y, L * (b - a), y1 - y0, 1.5)
    o.cara('ChapaGris', q + Y * y1 - Z * 0.03, u, -Y, L * (b - a), y1 - y0, 1.5)
for y0, y1 in luc:
    for k in range(5):
        if r.random() < 0.22:
            continue
        a = 0.22 + 0.58 * k / 5
        q = np.array([p0[0], 0, p0[2] + 0.02]) + u * L * a
        o.en('Placas', '')
        o.cara('Policarbonato', q + Y * y0, u, Y, L * 0.58 / 5, y1 - y0, 5.0)
o.en('CubiertaTaller', 'Metal')
P = np.array([[8.0, 38.0, 5.68], [23.8, 38.0, 5.68], [23.8, 38.0, 6.98], [8.0, 38.0, 6.0]], float)
for s, mat, dy in ((-1, 'ChapaVerde', -0.03), (1, 'ChapaGris', 0.03)):
    for yy in (38.0, 55.7):
        Q = P.copy()
        Q[:, 1] = yy + dy
        nn = Y * s
        I = np.array([[0, 1, 2], [0, 2, 3]])
        if np.cross(Q[1] - Q[0], Q[2] - Q[0]) @ nn < 0:
            I = I[:, ::-1]
        o.malla(mat, Q, np.tile(nn, (4, 1)), Q[:, [0, 2]], I)

# === Garita de la entrada (suroeste) ==========================================
o.en('Garita', 'Hormigon')
gi, gf = [(3.0, 'YesoPintado')], [(1.0, 'HormigonMuro'), (3.0, 'LadrilloPintado')]
o.muro((-14.0, 5.0), (-7.0, 5.0), 0, 3.0, 0.2, gi, gf, [(1.0, 4.6, 1.0, 2.3)], canto='HormigonMuro')
o.muro((-7.0, 5.0), (-7.0, 9.6), 0, 3.0, 0.2, gi, gf, [(1.2, 2.3, 0, 2.2), (2.9, 4.1, 1.0, 2.3)], canto='HormigonMuro')
o.muro((-7.0, 9.6), (-14.0, 9.6), 0, 3.0, 0.2, gi, gf, [(1.6, 5.2, 1.0, 2.3)], canto='HormigonMuro')
o.muro((-14.0, 9.6), (-14.0, 5.0), 0, 3.0, 0.2, gi, gf, canto='HormigonMuro')
o.losa('Baldosa', -13.9, 5.1, -7.0, 9.5, 0.03, 0.5)
o.caja('HormigonMuro', (-10.5, 7.3, 3.12), (7.7, 5.3, 0.24), bisel=0.02)
o.cara('YesoTecho', (-13.9, 9.5, 2.995), X, -Y, 6.8, 4.4, 2.0)
o.en('CarpinteriaGarita', 'Metal')
o.ventana('AceroGris', 'Vidrio', (-13.0, 5.0), (-9.4, 5.0), 1.0, 2.3, 0.05, 3, 1, (), 'VidriosGarita')
o.ventana('AceroGris', 'Vidrio', (-7.0, 7.9), (-7.0, 9.1), 1.0, 2.3, 0.05, 1, 1, (), 'VidriosGarita')
o.ventana('AceroGris', 'Vidrio', (-8.6, 9.6), (-12.2, 9.6), 1.0, 2.3, 0.05, 3, 1, (), 'VidriosGarita')
puerta(-7.0, 6.75, 1, 1.1, 2.2, 100, 1, g=0.2)
# barrera de la entrada, levantada
o.en('Barrera', 'Metal')
o.caja('AceroAmarillo', (-4.6, 7.2, 0.55), (0.36, 0.42, 1.1), sin='z', bisel=0.03)
for k in range(7):
    a = math.radians(74)
    d = np.array([math.cos(a), 0, math.sin(a)])
    q = np.array([-4.6, 6.93, 1.0]) + d * (0.6 * k)
    o.prisma('PinturaRoja' if k % 2 else 'PinturaBlanca', [(-0.02, -0.05), (0.02, -0.05), (0.02, 0.05), (-0.02, 0.05)], q, q + d * 0.6, arriba=Y)

# === Grua portico =============================================================
xc, yc = portico(-15.3, 14.0, 23.2, 27.6, 12.5, 0.62, cuelga=9.35)

# === Mastiles de luz ==========================================================
focos = mastil(-22.6, 13.6, 9.0, (-55, -120)) + mastil(22.6, 13.2, 9.0, (60, 120)) + mastil(-3.6, 38.2, 9.0, (-60, 150, 40)) + mastil(22.8, 34.6, 8.0, (110,)) + mastil(-22.6, 37.4, 8.0, (-70,))

# === Alrededor ================================================================
o.en('Fuera', 'Tierra')
o.losa('Asfalto', -80, -14, 80, -3.6, -0.02, 4.0)
o.losa('HormigonMuro', -80, -3.6, 80, -0.11, 0.0, 2.0, grueso=0.14)
o.losa('Asfalto', -120, 56.12, 120, 150, -0.03, 8.0)
o.losa('Asfalto', -120, -0.1, -24.1, 56.12, -0.03, 8.0)
o.losa('Asfalto', 24.1, -0.1, 120, 56.12, -0.03, 8.0)
o.losa('Hierba', -140, -110, 140, -14, -0.03, 10.0)
o.en('Vecinos', 'Hormigon')
nave_lejos(-62, 26, (30, 40, 11), 3, 'HormigonPanel', 2, 6)
nave_lejos(66, 40, (34, 46, 12), -4, 'Ladrillo', 3, 8)
nave_lejos(-30, -36, (34, 18, 10), 5, 'Ladrillo', 2, 8)
nave_lejos(34, -40, (44, 20, 13), -4, 'HormigonPanel', 3, 11)
chimenea(72, 88, 40)
o.en('Gruas', '')
grua_muelle(-34, 118, 4, 0.92, 'PinturaRoja')
grua_muelle(30, 126, -3, 0.92, 'PinturaAzul')
o.en('Pilas', 'Metal')
fuera_pilas = []
for x0, y0, nx, ny in ((-46, 66, 4, 3), (-10, 70, 5, 3), (24, 68, 4, 3), (36, 6, 2, 5), (-40, 4, 2, 5)):
    for i in range(nx):
        for j in range(ny):
            for k in range(int(r.integers(1, 5))):
                fuera_pilas.append((x0 + 6.3 * i, y0 + 2.7 * j, 2.6 * k))
colores = ['PinturaRoja', 'PinturaAzul', 'PinturaVerde', 'PinturaBlanca', 'PinturaNaranja', 'PinturaGris']
for x, y, z in fuera_pilas:  # lejos: cajas con la chapa pintada, sin mas detalle
    o.caja(colores[int(r.integers(0, 6))], (x, y, z + 1.29), (6.05, 2.44, 2.58), bisel=0.03)

piezas_glb = o.guarda(os.path.join(G, 'Nivel_tps.glb'))
fijo = ('Alambre', 'Espino', 'Vecinos', 'Fuera', 'Placas', 'Gruas', 'Pilas')
n.d['obra'] = [{'n': k, 'sup': s, 'col': k.split('@')[0] not in fijo, 'sombra': k.split('@')[0] not in ('Espino', 'Placas', 'VidriosTaller', 'VidriosGarita'), 'vidrio': s == 'Cristal'} for k, (s, m) in piezas_glb.items()]

exec(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'nivel_tps_cosas.py'), encoding='utf-8').read())
n.rampa((-17.0, 43.21 - 0.28, 0), (-17.0, 43.21 + 0.28 * 6, PM), 1.9)
n.guarda(J)
