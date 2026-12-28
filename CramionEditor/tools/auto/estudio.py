# Estudio de fotografia: ciclorama redondo, plataforma giratoria, caja de luz cenital y tiras.
#   blender -b --factory-startup -P estudio.py -- estudio.blend
# Ejes de Blender (z arriba); exporta.py lo gira 180 grados como al coche.
import sys, bpy, bmesh, math
import numpy as np
SAL = sys.argv[sys.argv.index('--') + 1]; bpy.ops.wm.read_factory_settings(use_empty=True); SC = bpy.context.scene; TAU = 2 * math.pi
MATS = {}
def mat(n):
    if n not in MATS: MATS[n] = bpy.data.materials.new(n)
    return MATS[n]
def objeto(nombre, partes, loc=(0, 0, 0)):
    """partes: (v, caras (tri o quad), uv por esquina o None, material, angulo de suavizado)"""
    V, F, U, M, S = [], [], [], [], []; b = 0; mm = []
    for v, f, u, m, ang in partes:
        if m not in mm: mm.append(m)
        v = np.asarray(v, float); V.append(v)
        for i, c in enumerate(f): F.append(tuple(int(k) + b for k in c)); U += [tuple(u[i][j]) for j in range(len(c))] if u is not None else [(v[k][0], v[k][1]) for k in c]; M.append(mm.index(m)); S.append(ang)
        b += len(v)
    me = bpy.data.meshes.new(nombre); me.from_pydata(np.concatenate(V).tolist(), [], F); [me.materials.append(mat(m)) for m in mm]; me.polygons.foreach_set('material_index', M); uv = me.uv_layers.new(name='UVMap'); uv.data.foreach_set('uv', np.array(U, np.float32).ravel()); me.polygons.foreach_set('use_smooth', [s > 0 for s in S])
    me.update(); o = bpy.data.objects.new(nombre, me); SC.collection.objects.link(o); o.location = loc
    bm = bmesh.new(); bm.from_mesh(me); an = math.radians(35)
    for e in bm.edges:
        if len(e.link_faces) == 2 and e.calc_face_angle(0) > an: e.smooth = False
    bm.to_mesh(me); bm.free(); return o
def revol(perfil, n, uvm, arco=None, centro=(0, 0)):
    """perfil [(r, z)] girado en z; UV en metros (r*ang, longitud) o planta"""
    p = np.array(perfil, float); a = np.linspace(0, TAU, n, endpoint=False); v = np.array([[centro[0] + r * math.cos(t), centro[1] + r * math.sin(t), z] for t in a for r, z in p]); m = len(p); f, u = [], []; L = np.r_[0, np.cumsum(np.linalg.norm(np.diff(p, axis=0), axis=1))]
    for i in range(n):
        j = (i + 1) % n
        for k in range(m - 1):
            c = (i * m + k, j * m + k, j * m + k + 1, i * m + k + 1)
            if p[k][0] < 1e-6: c = (i * m + k, j * m + k + 1, i * m + k + 1)
            f.append(c)
            if uvm == 'planta': u.append([(v[q][0], v[q][1]) for q in c])
            else: u.append([((i if q // m == i else i + 1) * TAU / n * p[max(k, 1)][0], L[q % m]) for q in c])
    return v, f, u
def caja(c, s, giro=None):
    c = np.array(c, float); s = np.array(s, float) / 2; v = np.array([[x, y, z] for x in (-1, 1) for y in (-1, 1) for z in (-1, 1)]) * s
    if giro is not None: v = v @ np.array(giro).T
    f = [(0, 1, 3, 2), (4, 6, 7, 5), (0, 4, 5, 1), (2, 3, 7, 6), (0, 2, 6, 4), (1, 5, 7, 3)]; return v + c, f
def tubo(a, b, r, n=12):
    a, b = np.array(a, float), np.array(b, float); d = b - a; d /= np.linalg.norm(d); e = np.cross(d, [0, 0, 1] if abs(d[2]) < 0.9 else [1, 0, 0]); e /= np.linalg.norm(e); g = np.cross(d, e); v = [p + r * (math.cos(t) * e + math.sin(t) * g) for p in (a, b) for t in np.linspace(0, TAU, n, endpoint=False)]; return np.array(v), [(i, (i + 1) % n, n + (i + 1) % n, n + i) for i in range(n)]
# --- ciclorama: suelo, curva y pared en una sola pieza (radio 13 m, curva de 3.2 m, 7.6 m de alto)
R, C, H = 13.0, 3.2, 7.6; RP = 3.05
rs = [RP + 0.006] + list(np.linspace(RP + 0.05, R - C, 26))
v, f, u = revol([(r, 0.0) for r in rs], 160, 'planta'); u = [[(q[0] / (2 * (R - C)) + 0.5, q[1] / (2 * (R - C)) + 0.5) for q in c] for c in u]; objeto('Ciclorama', [(v, f, u, 'Ciclorama', 1)])
# el fondo (curva y pared) aparte: UV u = vuelta, v = altura 0..1, para la luz que sube desde el suelo
per = [(R - C + C * math.sin(t), C - C * math.cos(t)) for t in np.linspace(0, math.pi / 2, 40)] + [(R, z) for z in np.linspace(C, H, 8)[1:]]
v, f, u = revol(per, 160, 'm'); u = [[((j / 160.0) * 8, 0.06 + 0.9 * v[c[k]][2] / H) for k, j in enumerate((i // (len(per) - 1), i // (len(per) - 1) + 1, i // (len(per) - 1) + 1, i // (len(per) - 1)))] for i, c in enumerate(f)]; objeto('Fondo', [(v, f, u, 'Fondo', 1)])
v, f, u = revol([(R + 0.02, H), (0.0, H + 0.02)][::-1], 96, 'planta'); objeto('Techo', [(v, [c[::-1] for c in f], [x[::-1] for x in u], 'TechoNegro', 0)])
# --- plataforma giratoria: disco enrasado con canto metalico
v, f, u = revol([(0.0, 0.0)] + [(r, 0.0) for r in np.linspace(0.3, RP - 0.016, 12)], 160, 'planta'); v2, f2, u2 = revol([(RP - 0.016, 0.0), (RP - 0.013, 0.0012), (RP - 0.003, 0.0012), (RP, 0.0), (RP, -0.03)], 160, 'm'); objeto('Plataforma', [(v, f, u, 'Plataforma', 1), (v2, f2, u2, 'AluminioEstudio', 1)])
v, f, u = revol([(RP - 0.01, -0.03), (RP + 0.02, -0.03)], 96, 'm'); objeto('Junta', [(v, f, u, 'TechoNegro', 0)])
# --- caja de luz cenital: tela difusora curvada, marco y faldon
def difusor(nombre, L, W, flecha, mat_tela, loc, marco=0.09, fondo=0.42, giro=None, n=(28, 12), faldon='TelaNegra'):
    nx, ny = n; X = np.linspace(-W / 2, W / 2, ny + 1); Y = np.linspace(-L / 2, L / 2, nx + 1); vv = np.array([[x, y, -flecha * (1 - (2 * y / L) ** 2)] for y in Y for x in X]); ff = [(i * (ny + 1) + j, i * (ny + 1) + j + 1, (i + 1) * (ny + 1) + j + 1, (i + 1) * (ny + 1) + j) for i in range(nx) for j in range(ny)]; ff = [c[::-1] for c in ff]; uu = [[((vv[k][1] + L / 2) / L, (vv[k][0] + W / 2) / W) for k in c] for c in ff]
    G = np.eye(3) if giro is None else np.array(giro); tela = objeto(nombre, [(vv @ G.T, ff, uu, mat_tela, 1)], loc); P = []
    for s in (-1, 1):
        for a in ((0, s * (L / 2 + marco / 2), marco / 2 - 0.01, W + 2 * marco, marco, marco), (s * (W / 2 + marco / 2), 0, marco / 2 - 0.01, marco, L, marco)):
            v, f = caja(a[:3], a[3:]); P.append((v @ G.T, f, None, faldon, 0))
        for a in ((0, s * (L / 2 + marco * 0.8), fondo / 2 + marco, W + 1.6 * marco, 0.012, fondo), (s * (W / 2 + marco * 0.8), 0, fondo / 2 + marco, 0.012, L + 1.6 * marco, fondo)): v, f = caja(a[:3], a[3:]); P.append((v @ G.T, f, None, faldon, 0))
    v, f = caja((0, 0, fondo + marco), (W + 1.6 * marco, L + 1.6 * marco, 0.012)); P.append((v @ G.T, f, None, faldon, 0)); objeto(nombre + 'Marco', P, loc); return tela
difusor('CajaCenital', 6.0, 1.45, 0.0, 'LuzCenital', (0, 0, 2.95), marco=0.02, fondo=0.30)
# --- aro de luz (no sale en la foto: capa aparte). Lo que lleva encendido lo pintan las texturas Aro*.png. Por fuera, uno negro: ni su luz ni la de la caja llegan al fondo.
def aro(nombre, r, z0, z1, m, dentro, n=192, abierto=.125):   # abierto: media vuelta que falta detras del coche (u = .25); por ahi se ve el fondo reflejado en el suelo
    v = [[r * math.cos(a), r * math.sin(a), z] for a in np.linspace(0, TAU, n, endpoint=False) for z in (z0, z1)]; f, u = [], []
    for i in range(n):
        if abs((i + .5) / n - .25) < abierto: continue
        j = (i + 1) % n; c = (2 * i + 1, 2 * j + 1, 2 * j, 2 * i); w = [(i / n, 1.0), ((i + 1) / n, 1.0), ((i + 1) / n, 0.0), (i / n, 0.0)]; f.append(c if dentro else c[::-1]); u.append(w if dentro else w[::-1])
    objeto(nombre, [(v, f, u, m, 0)])
aro('Aro', 6.5, 0.02, 3.42, 'LuzAro', True); aro('AroFuera', 6.56, 0.0, 3.50, 'TechoNegro', False)
print('ESTUDIO', {o.name: len(o.data.polygons) for o in SC.objects}); bpy.ops.wm.save_as_mainfile(filepath=SAL)
