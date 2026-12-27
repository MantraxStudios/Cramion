# Fusil de asalto generico de las plantillas FPS y TPS (diseno propio, sin marcas).
# blender -b --factory-startup -P fusil.py -- <salida.blend> [<carpeta de previas>]
import math
import os
import sys

import bmesh
import bpy
from mathutils import Matrix, Vector

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from modelado import *  # noqa: E402,F403

AL, AC, PO, GO, VI, RE, LA = 'Aluminio', 'Acero', 'Polimero', 'Goma', 'Vidrio', 'Reticula', 'Laton'


def mm(perfil):
    return [(a * MM, b * MM) for a, b in perfil]


def materiales():
    material(AL, (0.035, 0.036, 0.038), 0.42, 0.9)
    material(AC, (0.06, 0.06, 0.062), 0.32, 1.0)
    material(PO, (0.115, 0.098, 0.074), 0.62, 0.0)
    material(GO, (0.02, 0.02, 0.02), 0.8, 0.0)
    material(LA, (0.72, 0.48, 0.2), 0.28, 1.0)
    v = material(VI, (0.6, 0.75, 0.8), 0.02, 0.0)
    v.node_tree.nodes['Principled BSDF'].inputs['Transmission Weight'].default_value = 1.0
    r = material(RE, (1.0, 0.05, 0.03), 0.5, 0.0)
    r.node_tree.nodes['Principled BSDF'].inputs['Emission Color'].default_value = (1, 0.05, 0.02, 1)
    r.node_tree.nodes['Principled BSDF'].inputs['Emission Strength'].default_value = 6


def tornillo(y, z, x, r=2.6, alto=0.7, mat=AC, lado=1):
    """Cabeza con hexagono hundido, mirando a +-X."""
    t = torno('tornillo', [(r * MM, 0), (r * MM, alto * MM * 0.7), (r * 0.86 * MM, alto * MM), (r * 0.5 * MM, alto * MM),
                           (r * 0.5 * MM, -0.4 * MM), (0, -0.4 * MM)], mat, 20, eje='X', tapas=False)
    if lado < 0:
        t.data.transform(Matrix.Rotation(math.pi, 4, 'Z'))
    return mueve(t, (x * MM, y * MM, z * MM))


def pasador(y, z, medio, r=3.0, mat=AC):
    """Pasador que asoma por los dos lados."""
    e = medio + 0.5
    return mueve(torno('pasador', [(0, -e * MM), ((r - .5) * MM, -e * MM), (r * MM, -(e - .4) * MM), (r * MM, (e - .4) * MM),
                                   ((r - .5) * MM, e * MM), (0, e * MM)], mat, 20, eje='X', tapas=False), (0, y * MM, z * MM))


def cajon_superior():
    # Seccion: cuerpo cilindrico del portacierre que se funde con los lados y la parte plana de arriba.
    sec = []
    for k in range(0, 13):
        a = math.radians(-38 + k * (38 + 52) / 12)
        sec.append((15.6 * math.cos(a), 15.6 * math.sin(a)))
    der = [(11.8, -13.5)] + sec + [(9.2, 17.5), (9.2, 22.4)]
    perfil = der + [(-x, z) for x, z in reversed(der)]
    o = prisma_y('superior', mm(perfil), -78 * MM, 122 * MM, AL)
    cortes = []
    # Ventana de expulsion (derecha).
    cortes.append(prisma_x('c', redondea(mm([(26, -4.5), (88, -4.5), (88, 9.5), (26, 9.5)]), 2.2 * MM), 6 * MM, 30 * MM))
    # Rebaje de la tapa y chaflan trasero.
    cortes.append(prisma_x('c', mm([(22, -12.2), (92, -12.2), (92, -5.2), (22, -5.2)]), 13.6 * MM, 30 * MM))
    cortes.append(prisma_x('c', mm([(-90, 12), (-78, 12), (-66, 30), (-90, 30)]), -30 * MM, 30 * MM))
    # Lineas de aligerado a los dos lados.
    for s in (-1, 1):
        cortes.append(prisma_x('c', redondea(mm([(-62, 15.5), (118, 15.5), (118, 19.5), (-62, 19.5)]), 1.4 * MM),
                               min(s * 8.2, s * 20) * MM, max(s * 8.2, s * 20) * MM))
    boole(o, cortes)
    bisel(o, 0.0006, 2)
    piezas = [o]
    # Deflector de vainas.
    d = prisma_x('deflector', mm([(6, -6), (23, -6), (23, 9), (17, 9)]), 13 * MM, 21 * MM, AL)
    boole(d, prisma_z('c', mm([(16, -2), (24, -2), (24, 14)]), -20 * MM, 20 * MM))
    piezas.append(bisel(d, 0.0009, 2))
    # Asistente de cierre.
    fa = torno('asistente', [(0, -15 * MM), (5.4 * MM, -15 * MM), (6.4 * MM, -14 * MM), (6.4 * MM, -9 * MM), (5 * MM, -8.4 * MM),
                             (5 * MM, -4 * MM), (7.2 * MM, -3.4 * MM), (7.2 * MM, 10 * MM), (5 * MM, 14 * MM), (0, 14 * MM)], AL, 24, tapas=False)
    gira(fa, 24, 'Z')
    piezas.append(mueve(fa, (15.5 * MM, -28 * MM, 3 * MM)))
    # Tapa de la ventana, abierta hacia abajo, con su eje.
    t = prisma_x('tapa', redondea(mm([(27, -21), (87, -21), (87, -7), (27, -7)]), 1.6 * MM), 15.4 * MM, 16.8 * MM, AC)
    boole(t, prisma_x('c', redondea(mm([(33, -18), (81, -18), (81, -10.5), (33, -10.5)]), 1 * MM), 16.3 * MM, 18 * MM))
    piezas.append(bisel(t, 0.0003, 1))
    piezas.append(mueve(torno('eje', [(1.4 * MM, 24 * MM), (1.4 * MM, 90 * MM)], AC, 12), (15.6 * MM, 0, -6.6 * MM)))
    piezas.append(picatinny('rail', -66 * MM, 121 * MM, 22.0 * MM, AL))
    return piezas


def cajon_inferior():
    lado = mm([(-78, -13), (104, -13), (104, -22), (38, -22), (36, -37), (-10, -37), (-32, -37), (-46, -33), (-62, -27), (-78, -24)])
    o = prisma_x('inferior', lado, -12.2 * MM, 12.2 * MM, AL)
    # Brocal del cargador: mas ancho y con la boca acampanada.
    sec = redondea(mm([(-14.2, 33), (14.2, 33), (14.2, 105), (-14.2, 105)]), 2.5 * MM)
    boca = [(x * 1.13, (y - 69 * MM) * 1.05 + 69 * MM) for x, y in sec]
    b = loft('brocal', [[(x, y, -13 * MM) for x, y in sec], [(x, y, -50 * MM) for x, y in sec], [(x, y, -58 * MM) for x, y in boca],
                        [(x, y, -63 * MM) for x, y in boca]], AL)
    boole(b, prisma_z('c', redondea(mm([(-11.6, 37.5), (11.6, 37.5), (11.6, 100.5), (-11.6, 100.5)]), 1.5 * MM), -70 * MM, -26 * MM))
    # Corte en cuna de la boca y nervios del lado.
    boole(b, prisma_x('c', mm([(28, -57), (112, -66), (112, -80), (28, -80)]), -40 * MM, 40 * MM))
    cortes = []
    for s in (-1, 1):
        for y in (46, 58, 70, 82):
            cortes.append(prisma_x('c', redondea(mm([(y, -52), (y + 7, -52), (y + 11, -30), (y + 4, -30)]), 1.2 * MM),
                                   min(s * 13.4, s * 20) * MM, max(s * 13.4, s * 20) * MM))
    boole(b, cortes)
    bisel(b, 0.0007, 2)
    bisel(o, 0.0008, 2)
    piezas = [o, b]
    # Guardamonte: tira curva de 11 mm de ancho.
    fuera = redondea(mm([(-14, -36), (-10, -62), (30, -64), (40, -50), (40, -36)]), [0, 7 * MM, 9 * MM, 5 * MM, 0], 6)
    dentro = redondea(mm([(-9.5, -36), (-6.6, -58), (28.5, -60.2), (36.4, -48.6), (36.4, -36)]), [0, 5.5 * MM, 7 * MM, 4 * MM, 0], 6)
    bm = bmesh.new()
    n = len(fuera)
    lados = []
    for x in (-5.5 * MM, 5.5 * MM):
        lados.append(([bm.verts.new((x, y, z)) for y, z in fuera], [bm.verts.new((x, y, z)) for y, z in dentro]))
    (f0, d0), (f1, d1) = lados
    for k in range(n - 1):
        bm.faces.new((f0[k], f0[k + 1], d0[k + 1], d0[k]))
        bm.faces.new((f1[k], d1[k], d1[k + 1], f1[k + 1]))
        bm.faces.new((f0[k], f1[k], f1[k + 1], f0[k + 1]))
        bm.faces.new((d0[k], d0[k + 1], d1[k + 1], d1[k]))
    bm.faces.new((f0[0], d0[0], d1[0], f1[0]))
    bm.faces.new((f0[-1], f1[-1], d1[-1], d0[-1]))
    g = objeto(bm, 'guardamonte', AL)
    piezas.append(bisel(g, 0.0008, 2))
    # Pasadores, botones y selector.
    for y, z, r, m in ((-62, -18, 3.4, 12.2), (100, -18, 3.4, 14.2), (6, -20, 2.4, 12.2), (-14, -20, 2.4, 12.2)):
        piezas.append(pasador(y, z, m, r))
    bt = prisma_x('boton', redondea(mm([(24, -31), (35, -31), (35, -24), (24, -24)]), 3 * MM), 11 * MM, 15.6 * MM, AC)
    piezas.append(bisel(bt, 0.0008, 2))
    ret = prisma_x('reten', redondea(mm([(30, -30), (37, -30), (37, -14), (45, -12), (45, -8), (30, -9)]), 1.5 * MM), -16.6 * MM, -13 * MM, AC)
    piezas.append(bisel(ret, 0.0007, 2))
    for s in (-1, 1):
        ej = torno('sel', [(5.4 * MM, 0), (5.4 * MM, 2.2 * MM), (4.6 * MM, 3.0 * MM), (0, 3.0 * MM)], AC, 24, eje='X', tapas=False)
        pal = prisma_x('palanca', redondea(mm([(-3, -3.6), (16, -2.6), (18, 0), (16, 2.6), (-3, 3.6)]), 1.6 * MM), 1.2 * MM, 4.2 * MM, AC)
        bisel(pal, 0.0006, 2)
        e = junta([ej, pal], 'selector')
        if s < 0:
            e.data.transform(Matrix.Scale(-1, 4, (1, 0, 0)))
            e.data.flip_normals()
        piezas.append(mueve(e, (s * 12.0 * MM, -34 * MM, -24 * MM)))
    # Tornillo de la empunadura y placa de la correa.
    ar = torno('anilla', [(16.8 * MM, -84 * MM), (16.8 * MM, -79.5 * MM)], AC, 28)
    piezas.append(bisel(ar, 0.0006, 1))
    return piezas


def gatillo():
    ext = redondea(mm([(2, -34), (10, -34), (9.2, -40), (10.6, -47), (14.6, -54), (11.2, -55.6), (6.2, -50), (3.6, -43)]),
                   [0, 0, 5 * MM, 6 * MM, 1.2 * MM, 1.2 * MM, 6 * MM, 5 * MM], 4)
    g = prisma_x('Gatillo', ext, -3.4 * MM, 3.4 * MM, AC)
    bisel(g, 0.0012, 3)
    return g


def empunadura():
    # Loft de secciones a lo largo del eje inclinado de la mano.
    datos = [  # t (0 arriba, 1 abajo), centro y, centro z, medio ancho, medio fondo, n
        (0.00, -23.0, -35.0, 12.4, 20.0, 3.2), (0.08, -25.5, -43.0, 13.2, 20.6, 3.0), (0.20, -29.5, -55.0, 14.2, 21.6, 2.7),
        (0.36, -34.5, -70.0, 15.0, 22.6, 2.5), (0.52, -38.6, -85.0, 15.0, 22.4, 2.5), (0.68, -43.0, -100.0, 14.8, 22.8, 2.6),
        (0.82, -47.4, -114.0, 15.2, 24.0, 2.8), (0.92, -51.0, -124.0, 15.8, 25.4, 3.0), (1.00, -52.4, -129.0, 15.4, 25.0, 3.0)]
    sec = []
    ang = math.radians(16)
    for t, y, z, a, b, n in datos:
        aro = superelipse(a, b, n, 40)
        # surcos suaves para los dedos por delante
        s = []
        for px, py in aro:
            d = 0.0
            if py > b * 0.35:
                d = 0.9 * math.cos((z + 60) / 24.0 * 2 * math.pi) * (py / b - 0.35)
            s.append((px * MM, (y + (py + d) * math.cos(ang)) * MM, (z - (py + d) * math.sin(ang) * 0.55) * MM))
        sec.append(s)
    # Interpolar para que quede redondo.
    fino = []
    for i in range(len(sec) - 1):
        for k in range(3):
            f = k / 3
            fino.append([tuple(Vector(p) * (1 - f) + Vector(q) * f) for p, q in zip(sec[i], sec[i + 1])])
    fino.append(sec[-1])
    o = loft('empunadura', fino, PO)
    # Cola de castor.
    cola = prisma_x('cola', redondea(mm([(-30, -34), (-30, -48), (-47, -52), (-62, -40), (-66, -28), (-44, -31)]),
                                     [0, 0, 6 * MM, 6 * MM, 2 * MM, 0], 5), -10.5 * MM, 10.5 * MM, PO)
    bisel(cola, 0.004, 4)
    boole(o, cola, 'UNION')
    bisel(o, 0.0011, 2, 50)
    # Paneles laterales de agarre.
    piezas = [o]
    tapa = mueve(gira(caja('tapon', (0, 0, 0), (26 * MM, 40 * MM, 3 * MM), GO), -16, 'X'), (0, -52.6 * MM, -130.4 * MM))
    piezas.append(bisel(tapa, 0.0012, 2))
    return piezas


def guardamanos():
    y0, y1 = 123, 398
    r = 21.5
    pts = []
    for k in range(8):
        a = math.radians(22.5 + 45 * k)
        pts.append((r * 1.082 * math.cos(a), r * 1.082 * math.sin(a) - 0.5))
    fuera = redondea(mm(pts), 3.4 * MM, 3)
    o = prisma_y('guardamanos', fuera, y0 * MM, y1 * MM, AL)
    boole(o, mueve(torno('c', [(18.0 * MM, (y0 - 2) * MM), (18.0 * MM, (y1 + 2) * MM)], None, 40), (0, 0, -0.5 * MM)))
    cortes = []
    ranura = redondea(mm([(-16, -3.5), (16, -3.5), (16, 3.5), (-16, 3.5)]), 3.4 * MM, 5)
    for i in range(6):
        c = y0 + 34 + i * 42.0
        for ang in (0, 45, 135, 180, 225, 270, 315):
            if ang in (45, 135):
                continue
            pr = prisma_x('c', [(y + c * MM, z) for y, z in ranura], 14 * MM, 30 * MM)
            gira(pr, -ang, 'Y')
            cortes.append(mueve(pr, (0, 0, -0.5 * MM)))
    for i in range(12):  # agujeros de arriba, entre el rail y los lados
        c = y0 + 22 + i * 21.0
        for ang in (45, 135):
            pr = prisma_x('c', [(y + c * MM, z) for y, z in redondea(mm([(-6, -2.6), (6, -2.6), (6, 2.6), (-6, 2.6)]), 2.4 * MM, 4)], 14 * MM, 30 * MM)
            gira(pr, -ang, 'Y')
            cortes.append(mueve(pr, (0, 0, -0.5 * MM)))
    boole(o, cortes)
    # Boca inclinada (mas moderno) por abajo.
    boole(o, prisma_x('c', mm([(y1 - 22, -40), (y1 + 10, -40), (y1 + 10, 12), (y1, 12)]), -40 * MM, 40 * MM))
    bisel(o, 0.0006, 2, 34)
    piezas = [o, picatinny('rail2', (y0 + 0.5) * MM, (y1 - 1) * MM, 22.0 * MM, AL)]
    # Puente entre el guardamanos y el rail.
    pte = prisma_y('puente', mm([(-9.2, 17), (9.2, 17), (9.2, 22.4), (-9.2, 22.4)]), y0 * MM, (y1 - 1) * MM, AL)
    ct = []
    for i in range(12):
        c = y0 + 22 + i * 21.0
        ct.append(caja('c', (0, c * MM, 19.4 * MM), (40 * MM, 13 * MM, 3.4 * MM)))
    boole(pte, ct)
    piezas.append(bisel(pte, 0.0004, 1))
    # Tornillos de la abrazadera y anilla de correa.
    for s in (-1, 1):
        for y in (131, 143):
            piezas.append(tornillo(y, -15.5, s * 16.2, 2.4, 1.0, AC, s))
    # Tapas de goma en los rieles laterales (derecha e izquierda, traseras).
    return piezas


def canon():
    p = [(0, 60), (9.3, 60), (9.3, 300), (9.8, 300), (9.8, 330), (8.6, 331), (8.6, 446), (7.9, 447), (7.9, 452)]
    c = torno('canon', [(r * MM, y * MM) for r, y in p] + [(2.9 * MM, 452 * MM), (2.9 * MM, 400 * MM), (0, 400 * MM)], AC, 32, tapas=False)
    # Bocacha: jaula con ranuras.
    b = torno('bocacha', [(r * MM, y * MM) for r, y in
                          [(8.0, 447), (10.4, 447), (11.1, 448.2), (11.1, 456), (10.2, 457), (10.2, 460), (11.1, 461), (11.1, 494), (10.3, 497), (7.4, 497),
                           (6.6, 494), (6.6, 463), (3.2, 460), (3.2, 447)]], AC, 40, tapas=False)
    bm = bmesh.new()
    bm.from_mesh(b.data)
    # cerrar el anillo interior-exterior
    bmesh.ops.holes_fill(bm, edges=[e for e in bm.edges if e.is_boundary], sides=0)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bm.to_mesh(b.data)
    bm.free()
    cortes = []
    for k in range(6):
        pr = prisma_x('c', redondea(mm([(466, -1.9), (491, -1.9), (491, 1.9), (466, 1.9)]), 1.8 * MM, 4), 4.5 * MM, 16 * MM)
        gira(pr, 30 + 60 * k, 'Y')
        cortes.append(pr)
    # planos para la llave
    for s in (-1, 1):
        cortes.append(caja('c', (s * 14.0 * MM, 452.5 * MM, 0), (8 * MM, 7 * MM, 30 * MM)))
    boole(b, cortes)
    bisel(b, 0.0005, 2, 34)
    # Bloque de gases y tubo (se ven por las ranuras y la boca).
    g = prisma_y('gases', redondea(mm([(-9, -11), (9, -11), (9, 12), (4, 18), (-4, 18), (-9, 12)]), 2 * MM), 300 * MM, 326 * MM, AC)
    bisel(g, 0.0008, 2)
    t = mueve(torno('tubo', [(2.4 * MM, 118 * MM), (2.4 * MM, 304 * MM)], AC, 16), (0, 0, 14.2 * MM))
    return [c, b, g, t]


def culata():
    # Tubo del muelle con sus muescas.
    t = torno('tubo_culata', [(0, -232 * MM), (13.2 * MM, -232 * MM), (14.4 * MM, -230.8 * MM), (14.4 * MM, -92 * MM), (15.6 * MM, -91 * MM),
                              (15.6 * MM, -84 * MM), (14.4 * MM, -83 * MM), (14.4 * MM, -78 * MM), (0, -78 * MM)], AL, 40, tapas=False)
    mueve(t, (0, 0, -1 * MM))
    tuerca = torno('tuerca', [(17.6 * MM, -96 * MM), (17.6 * MM, -87 * MM)], AC, 12)
    mueve(tuerca, (0, 0, -1 * MM))
    bisel(tuerca, 0.0008, 1)
    # Cuerpo: perfil lateral con hueco, y anchura variable por biseles grandes.
    ext = redondea(mm([(-128, 18.5), (-268, 18.5), (-292, 14), (-296, -20), (-300, -104), (-288, -112), (-262, -108), (-236, -62), (-196, -36), (-150, -30), (-128, -22)]),
                   [6 * MM, 10 * MM, 9 * MM, 4 * MM, 6 * MM, 5 * MM, 9 * MM, 16 * MM, 20 * MM, 6 * MM, 5 * MM], 5)
    c = prisma_x('culata', ext, -19 * MM, 19 * MM, PO)
    # Estrechar hacia abajo.
    for v in c.data.vertices:
        z = v.co.z / MM
        k = 1.0
        if z < -14:
            k = max(0.62, 1.0 - (-14 - z) * 0.0062)
        v.co.x *= k
    boole(c, mueve(torno('c', [(15.0 * MM, -400 * MM), (15.0 * MM, -100 * MM)], None, 40), (0, 0, -1 * MM)))
    hueco = redondea(mm([(-212, -34), (-272, -30), (-276, -52), (-272, -84), (-262, -88), (-246, -62), (-222, -46)]),
                     [6 * MM, 6 * MM, 6 * MM, 5 * MM, 5 * MM, 9 * MM, 9 * MM], 4)
    boole(c, prisma_x('c', hueco, -40 * MM, 40 * MM))
    cortes = []
    for s in (-1, 1):
        for i in range(4):
            y = -150 - i * 17
            cortes.append(prisma_x('c', redondea(mm([(y, -3), (y - 9, -3), (y - 9, 9), (y, 9)]), 2 * MM), min(s * 18, s * 30) * MM, max(s * 18, s * 30) * MM))
    boole(c, cortes)
    bisel(c, 0.0022, 3, 40)
    # Cantonera de goma con estrias.
    gp = prisma_x('cantonera', redondea(mm([(-295, 12), (-303, 9), (-308, -40), (-309, -100), (-300, -108), (-298, -60)]), [2 * MM, 5 * MM, 0, 5 * MM, 3 * MM, 0], 4),
                  -15 * MM, 15 * MM, GO)
    for v in gp.data.vertices:
        z = v.co.z / MM
        if z < -14:
            v.co.x *= max(0.66, 1.0 - (-14 - z) * 0.0056)
    ct = [caja('c', (0, -309.5 * MM, (4 - 7.5 * i) * MM), (60 * MM, 4 * MM, 2.6 * MM)) for i in range(14)]
    boole(gp, ct)
    bisel(gp, 0.0008, 2)
    pal = prisma_x('palanca_culata', redondea(mm([(-134, -23), (-176, -32), (-176, -38), (-150, -38), (-134, -30)]), 2 * MM), -6 * MM, 6 * MM, PO)
    bisel(pal, 0.0012, 2)
    an = pasador(-232, -26, 14.5, 4.6)
    return [t, tuerca, c, gp, pal, an]


def cargador():
    # Curva hacia delante con nervios.
    n = 15
    sec = []
    for i in range(n + 1):
        t = i / n
        z = -20 - 172 * t
        y = 69 + 24 * t * t
        inc = math.radians(16) * t
        base = redondea(mm([(-11.0, -30.6), (11.0, -30.6), (11.0, 25), (7.5, 30.8), (-7.5, 30.8), (-11.0, 25)]), [2.2 * MM] * 6, 3)
        s = []
        for x, py in base:
            s.append((x, y * MM + py * math.cos(inc), z * MM + py * math.sin(inc)))
        sec.append(s)
    c = loft('cuerpo_cargador', sec, PO)
    cortes = []
    for s in (-1, 1):
        for i in range(9):
            t = 0.33 + i * 0.066
            z = -20 - 172 * t
            y = 69 + 24 * t * t
            inc = math.degrees(math.radians(16) * t)
            p = prisma_x('c', redondea(mm([(-23, -1.6), (19, -1.6), (19, 1.6), (-23, 1.6)]), 1.5 * MM, 3), min(s * 10.1, s * 14) * MM, max(s * 10.1, s * 14) * MM)
            gira(p, inc, 'X')
            cortes.append(mueve(p, (0, y * MM, z * MM)))
    boole(c, cortes)
    bisel(c, 0.0006, 2, 36)
    # Base del cargador.
    inc = 16
    b = caja('base_cargador', (0, 0, 0), (26 * MM, 67 * MM, 11 * MM), PO)
    boole(b, [caja('c', (0, (-24 + 8 * i) * MM, -6 * MM), (40 * MM, 3 * MM, 3 * MM)) for i in range(7)])
    bisel(b, 0.0022, 3)
    gira(b, inc, 'X')
    mueve(b, (0, 94.5 * MM, -196 * MM))
    # Labios y cartucho de arriba.
    lab = prisma_y('labios', mm([(-11, -24), (-11, -12), (-8.6, -9), (-7.4, -9.6), (-9.4, -12.6), (-9.4, -24)]), 40 * MM, 99 * MM, PO)
    lab2 = espejo_x(lab)
    car = cartucho()
    mueve(car, (0, 44 * MM, -11.6 * MM))
    return [c, b, lab, lab2, car]


def cartucho():
    v = vaina()
    bala = torno('bala', [(2.8 * MM, 43 * MM), (2.8 * MM, 46 * MM), (2.5 * MM, 50 * MM), (1.7 * MM, 54.5 * MM), (0.6 * MM, 57.2 * MM), (0, 57.4 * MM)], LA, 20, tapas=False)
    return junta([v, bala], 'Cartucho')


def vaina():
    p = [(0, 0.6), (1.7, 0.6), (1.7, 0), (4.4, 0), (4.8, 0.4), (4.8, 1.1), (4.2, 1.6), (4.2, 2.6), (4.8, 3.4), (4.6, 36), (3.2, 39.5), (3.2, 44.6), (2.8, 44.6), (2.8, 38)]
    v = torno('Vaina', [(r * MM, y * MM) for r, y in p], LA, 24, tapas=False)
    return v


def cerrojo():
    o = torno('Cerrojo', [(0, 14 * MM), (12.6 * MM, 14 * MM), (12.6 * MM, 90 * MM), (0, 90 * MM)], AC, 40, tapas=False)
    ct = [caja('c', (14 * MM, 80 * MM, 0), (10 * MM, 12 * MM, 9 * MM)), caja('c', (13.4 * MM, 46 * MM, 6.5 * MM), (6 * MM, 40 * MM, 2.2 * MM))]
    boole(o, ct)
    bisel(o, 0.0007, 2)
    return o


def tirador():
    p = redondea(mm([(-31, -76), (-31, -86), (-20, -92), (20, -92), (31, -86), (31, -76), (12, -73), (9, -60), (-9, -60), (-12, -73)]),
                 [3 * MM, 3 * MM, 3 * MM, 3 * MM, 3 * MM, 3 * MM, 3 * MM, 0, 0, 3 * MM], 3)
    o = prisma_z('Tirador', p, 13.4 * MM, 20.6 * MM, AL)
    ct = [caja('c', (s * (18 + 3.2 * i) * MM, -92 * MM, 17 * MM), (1.3 * MM, 5 * MM, 12 * MM)) for s in (-1, 1) for i in range(4)]
    boole(o, ct)
    bisel(o, 0.0008, 2)
    return o


def visor():
    """Visor de punto rojo de ventana ancha; eje optico a z = 72 mm."""
    z0 = 31.3
    base = prisma_x('visor_base', redondea(mm([(8, z0), (72, z0), (72, z0 + 14), (64, z0 + 22), (12, z0 + 22), (8, z0 + 16)]), [1 * MM, 1 * MM, 3 * MM, 4 * MM, 4 * MM, 3 * MM], 3),
                    -14.5 * MM, 14.5 * MM, AL)
    cortes = []
    for s in (-1, 1):
        cortes.append(prisma_x('c', redondea(mm([(16, z0 + 6), (50, z0 + 6), (50, z0 + 15), (16, z0 + 15)]), 2 * MM), min(s * 13.4, s * 20) * MM, max(s * 13.4, s * 20) * MM))
    boole(base, cortes)
    bisel(base, 0.0009, 2)
    # Capucha: marco redondeado con ventana.
    e = 72.0
    fuera = redondea(mm([(-19.5, e - 20.5), (19.5, e - 20.5), (19.5, e + 12), (14, e + 17.5), (-14, e + 17.5), (-19.5, e + 12)]), [5 * MM, 5 * MM, 3 * MM, 3 * MM, 3 * MM, 3 * MM], 4)
    dentro = redondea(mm([(-16.6, e - 14.4), (16.6, e - 14.4), (16.6, e + 11), (12.6, e + 14.8), (-12.6, e + 14.8), (-16.6, e + 11)]), [4 * MM, 4 * MM, 2.4 * MM, 2.4 * MM, 2.4 * MM, 2.4 * MM], 4)
    cap = prisma_y('capucha', fuera, 24 * MM, 66 * MM, AL)
    boole(cap, prisma_y('c', dentro, 0, 90 * MM))
    # Parte de atras inclinada.
    boole(cap, prisma_x('c', mm([(10, e + 30), (10, e - 4), (24, e - 4), (36, e + 30)]), -40 * MM, 40 * MM))
    boole(cap, [prisma_x('c', redondea(mm([(40, e - 8), (56, e - 8), (56, e + 7), (40, e + 7)]), 3 * MM), s0 * MM, s1 * MM) for s0, s1 in ((-30, -18.7), (18.7, 30))])
    bisel(cap, 0.0008, 2, 36)
    # Cristal: chapa fina dentro del marco.
    vid = prisma_y('Vidrio', [(x * 1.01, (z - e * MM) * 1.01 + e * MM) for x, z in dentro], 58 * MM, 59.2 * MM, VI)
    # Reticula: circulo y punto, en el eje optico.
    bm = bmesh.new()

    def disco(r0, r1, seg, a0=0.0, a1=2 * math.pi):
        ps = []
        for k in range(seg + 1):
            a = a0 + (a1 - a0) * k / seg
            ps.append((bm.verts.new((r0 * math.cos(a), 57.6 * MM, e * MM + r0 * math.sin(a))) if r0 > 0 else None,
                       bm.verts.new((r1 * math.cos(a), 57.6 * MM, e * MM + r1 * math.sin(a)))))
        for p, q in zip(ps, ps[1:]):
            if r0 > 0:
                bm.faces.new((p[0], p[1], q[1], q[0]))
        if r0 <= 0:
            bm.faces.new([p[1] for p in ps[:-1]])
    disco(0, 0.55 * MM, 20)
    for k in range(4):
        a = math.radians(90 * k + 12)
        disco(5.0 * MM, 5.35 * MM, 14, a, a + math.radians(66))
    ret = objeto(bm, 'Reticula', RE)
    # Mandos.
    mb = mueve(torno('mando', [(0, 0), (6.6 * MM, 0), (6.6 * MM, 5 * MM), (5.8 * MM, 6 * MM), (0, 6 * MM)], AL, 28, eje='X', tapas=False), (14 * MM, 38 * MM, (z0 + 11) * MM))
    ml = [mueve(torno('boton', [(0, 0), (3 * MM, 0), (3 * MM, 1.4 * MM), (2.4 * MM, 2 * MM), (0, 2 * MM)], GO, 20, eje='X', tapas=False), (13.2 * MM, y * MM, (z0 + 10.5) * MM)) for y in (22, 54)]
    for b in ml:
        b.data.transform(Matrix.Scale(-1, 4, (1, 0, 0)))
        b.data.flip_normals()
    ab = [caja('garra', (s * 12.6 * MM, 40 * MM, 29.0 * MM), (5 * MM, 40 * MM, 6.4 * MM), AL) for s in (-1, 1)]
    for a in ab:
        bisel(a, 0.0012, 2)
    tz = [tornillo(y, 28.6, 15, 3.0, 1.2, AC, 1) for y in (30, 50)]
    return [base, cap, mb] + ml + ab + tz, vid, ret


def miras_plegadas():
    piezas = []
    for y, frente in ((-56, False), (372, True)):
        b = prisma_x('mira', redondea(mm([(y - 9, 31.2), (y + 15, 31.2), (y + 15, 36), (y - 4, 39.5), (y - 9, 37)]), 1.4 * MM), -10.5 * MM, 10.5 * MM, AL)
        bisel(b, 0.0008, 2)
        piezas.append(b)
        h = prisma_x('hoja', redondea(mm([(y - 4, 37.5), (y + 24, 34), (y + 25, 36.4), (y - 3, 41)]), 1 * MM), -7 * MM, 7 * MM, AC)
        bisel(h, 0.0006, 2)
        piezas.append(h)
        piezas.append(pasador(y - 3, 36.5, 11, 1.8))
    return piezas


def empunadura_delantera():
    """Pomo corto inclinado bajo el guardamanos."""
    y = 262
    b = prisma_x('pie', redondea(mm([(y - 26, -21.6), (y + 26, -21.6), (y + 22, -29), (y - 24, -29)]), 1.6 * MM), -10.5 * MM, 10.5 * MM, PO)
    bisel(b, 0.001, 2)
    sec = []
    for t, dy, z, a, bb in ((0, 0, -26, 10.5, 21), (0.15, -2, -33, 12, 19), (0.4, -5, -46, 13.4, 17), (0.7, -9, -62, 13.6, 16.4), (0.92, -12, -74, 13.8, 17), (1.0, -13, -78, 12.6, 15.6)):
        sec.append([(px * MM, (y + dy + py) * MM, (z - py * 0.16) * MM) for px, py in superelipse(a, bb, 2.6, 32)])
    fino = []
    for i in range(len(sec) - 1):
        for k in range(3):
            f = k / 3
            fino.append([tuple(Vector(p) * (1 - f) + Vector(q) * f) for p, q in zip(sec[i], sec[i + 1])])
    fino.append(sec[-1])
    g = loft('pomo', fino, PO)
    ct = []
    for i in range(7):
        ct.append(torno('c', [(30 * MM, (0) * MM), (30 * MM, 1.6 * MM)], None, 24, eje='Z'))
        # anillos de agarre: se resta un aro exterior
        o = ct.pop()
        dentro = torno('d', [(12.6 * MM, -2 * MM), (12.6 * MM, 4 * MM)], None, 32, eje='Z')
        dentro.data.transform(Matrix.Diagonal((1.0, 1.26, 1.0, 1.0)))
        o.data.transform(Matrix.Diagonal((1.0, 1.0, 1.0, 1.0)))
        boole(o, dentro)
        mueve(o, (0, (y - 5 - i * 1.0) * MM, (-42 - i * 5.0) * MM))
        ct.append(o)
    boole(g, ct)
    bisel(g, 0.0006, 1, 40)
    return [b, g]


def linterna():
    """Linterna tactica a la izquierda del guardamanos."""
    y = 318
    t = torno('linterna', [(0, (y - 40) * MM), (7.4 * MM, (y - 40) * MM), (8.4 * MM, (y - 39) * MM), (8.4 * MM, (y - 28) * MM), (7.8 * MM, (y - 27) * MM), (7.8 * MM, (y + 22) * MM),
                           (10.8 * MM, (y + 30) * MM), (12.6 * MM, (y + 34) * MM), (12.6 * MM, (y + 47) * MM), (11.6 * MM, (y + 48) * MM), (10.6 * MM, (y + 48) * MM), (10.2 * MM, (y + 44) * MM)],
              AL, 36, tapas=False)
    lente = torno('Lente', [(10.3 * MM, (y + 44.5) * MM), (6 * MM, (y + 45.6) * MM), (0, (y + 46) * MM)], VI, 28, tapas=False)
    ct = []
    for k in range(8):
        c = caja('c', (13.4 * MM, (y + 41) * MM, 0), (4 * MM, 8 * MM, 3 * MM))
        ct.append(gira(c, 45 * k, 'Y'))
    boole(t, ct)
    bisel(t, 0.0004, 1, 40)
    ab = prisma_y('soporte', redondea(mm([(-10.5, -10), (10.5, -10), (10.5, 5), (17, 5), (17, 10), (-10.5, 10)]), 2.5 * MM), (y - 12) * MM, (y + 12) * MM, AL)
    bisel(ab, 0.0009, 2)
    piezas = [t, ab]
    for o in piezas + [lente]:
        mueve(o, (-33.5 * MM, 0, 6 * MM))
    return piezas, lente


def construye():
    materiales()
    cuerpo = cajon_superior() + cajon_inferior() + empunadura() + guardamanos() + canon() + culata() + miras_plegadas() + empunadura_delantera()
    v, vidrio, ret = visor()
    l, lente = linterna()
    cuerpo = junta(cuerpo + v + l, 'Cuerpo')
    cg = junta(cargador(), 'Cargador')
    partes = {'Cuerpo': cuerpo, 'Cargador': cg, 'Gatillo': gatillo(), 'Cerrojo': cerrojo(), 'Tirador': tirador(), 'Vidrio': junta([vidrio, lente], 'Vidrio'), 'Reticula': ret}
    vn = vaina()
    mueve(vn, (0, 0, 0))
    partes['Vaina'] = vn
    for n, o in partes.items():
        if n not in ('Reticula',):
            suave(o, 38)
    return partes


if __name__ == '__main__':
    args = sys.argv[sys.argv.index('--') + 1:]
    limpia()
    partes = construye()
    for n, o in partes.items():
        print('PARTE', n, triangulos(o), [m.name if m else None for m in o.data.materials])
    partes['Vaina'].hide_render = True
    bpy.ops.wm.save_as_mainfile(filepath=args[0])
    if len(args) > 1:
        d = args[1]
        os.makedirs(d, exist_ok=True)
        previa(os.path.join(d, 'fusil_lado.jpg'), (1.2, 0.08, 0.05), (0, 0.08, -0.04), 50, 1400, 560, 20, orto=0.86)
        previa(os.path.join(d, 'fusil_34.jpg'), (0.42, 0.52, 0.22), (0, 0.08, -0.02), 42, 1280, 720, 20)
        previa(os.path.join(d, 'fusil_fps.jpg'), (-0.085, -0.36, 0.14), (0.0, 0.25, 0.0), 26, 1280, 720, 20)
