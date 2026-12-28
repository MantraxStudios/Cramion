# Las ruedas del coche: neumatico con dibujo y letras de malla, tres llantas, disco
# carboceramico perforado y pinza. Eje en X; la cara de fuera, hacia +X.
#   blender -b --factory-startup -P rueda.py -- del|tras rueda.blend      (antes, letras_rueda.py)
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); from rutas import *
import sys, os, bpy, bmesh, math, time
import numpy as np
from mathutils import Vector, Matrix
from mathutils.geometry import delaunay_2d_cdt
import malla
from corte import *
EJE, SALIDA = sys.argv[sys.argv.index('--') + 1:][:2]
bpy.ops.wm.read_factory_settings(use_empty=True); SC = bpy.context.scene; t0 = time.time()
def log(*x): print('RUEDA', round(time.time() - t0, 1), *x, flush=True)
MAT = {}
def material(n, color, rug, metal=0.0, capa=0.0, emite=None, fuerza=0.0, trans=0.0, ior=1.5, aniso=0.0, rug_capa=0.03):
    m = bpy.data.materials.new(n); m.use_nodes = True; b = m.node_tree.nodes['Principled BSDF']
    b.inputs['Base Color'].default_value = (*color, 1); b.inputs['Roughness'].default_value = rug; b.inputs['Metallic'].default_value = metal
    b.inputs['Coat Weight'].default_value = capa; b.inputs['Coat Roughness'].default_value = rug_capa; b.inputs['Transmission Weight'].default_value = trans; b.inputs['IOR'].default_value = ior
    b.inputs['Anisotropic'].default_value = aniso
    if emite: b.inputs['Emission Color'].default_value = (*emite, 1); b.inputs['Emission Strength'].default_value = fuerza
    MAT[n] = m; return m
material('Pintura', (0.42, 0.012, 0.010), 0.35, 0.75, 1.0)
material('Carbono', (0.018, 0.018, 0.020), 0.35, 0.2, 1.0)
material('NegroBrillo', (0.004, 0.004, 0.0045), 0.06, 0.0, 1.0)
material('NegroMate', (0.012, 0.012, 0.0125), 0.55)
material('NegroSatinado', (0.012, 0.012, 0.0125), 0.28)
material('Serigrafia', (0.006, 0.006, 0.006), 0.9)
material('Bajos', (0.010, 0.010, 0.011), 0.8)
material('Vidrio', (0.75, 0.82, 0.80), 0.0, 0.0, trans=1.0, ior=1.02)
material('VidrioFaro', (0.98, 0.99, 1.0), 0.0, 0.0, trans=1.0, ior=1.02)
material('Lente', (0.98, 0.99, 1.0), 0.0, 0.0, trans=1.0, ior=1.45)
material('Cromo', (0.80, 0.80, 0.82), 0.06, 1.0)
material('CromoOscuro', (0.16, 0.165, 0.18), 0.16, 1.0)
material('Aluminio', (0.72, 0.73, 0.75), 0.30, 1.0, aniso=0.7)
material('Titanio', (0.45, 0.42, 0.40), 0.28, 1.0, aniso=0.6)
material('LedBlanco', (1, 1, 1), 0.4, emite=(0.86, 0.93, 1.0), fuerza=9.0)
material('LedCruce', (1, 1, 1), 0.4, emite=(0.90, 0.95, 1.0), fuerza=14.0)
material('LedRojo', (0.5, 0.01, 0.01), 0.3, emite=(1.0, 0.03, 0.02), fuerza=5.0)
material('LedFreno', (0.4, 0.01, 0.01), 0.3, emite=(1.0, 0.025, 0.015), fuerza=2.0)
material('LedAmbar', (0.6, 0.25, 0.02), 0.3, emite=(1.0, 0.38, 0.02), fuerza=2.0)
material('LedMarcha', (0.8, 0.8, 0.8), 0.3, emite=(1.0, 0.97, 0.92), fuerza=0.6)
material('Espejo', (0.92, 0.93, 0.95), 0.0, 1.0)
material('Goma', (0.012, 0.012, 0.012), 0.75)
material('Cuero', (0.012, 0.012, 0.013), 0.42)
material('CueroColor', (0.30, 0.012, 0.008), 0.42)
material('Perforado', (0.016, 0.016, 0.017), 0.6)
material('Pinza', (0.55, 0.012, 0.010), 0.30, 0.0, 1.0)
material('Microfibra', (0.016, 0.016, 0.018), 0.95)
material('Alfombra', (0.008, 0.008, 0.009), 0.95)
material('PlasticoInterior', (0.014, 0.014, 0.015), 0.6)
material('Herraje', (0.35, 0.36, 0.38), 0.35, 1.0)
material('Hilo', (0.42, 0.20, 0.08), 0.75)
material('Pantalla', (0.002, 0.002, 0.002), 0.08, emite=(0.3, 0.5, 0.8), fuerza=0.6)

# ---------------------------------------------------------------- piezas del motor: nombre -> lista de trozos (v, t, n, uv, material)
PIEZAS = {}
ORDEN = list(MAT)
def anadir(pieza, v, t, n, uv, mat):
    if len(t) == 0: return
    if not isinstance(mat, np.ndarray): mat = np.full(len(t), ORDEN.index(mat))
    PIEZAS.setdefault(pieza, []).append((np.asarray(v, float), np.asarray(t, np.int64), np.asarray(n, float), np.asarray(uv, float), mat))

def uv_caja(v, t, n):
    """UV en metros proyectada por el eje dominante de la cara (escamas, carbono, piel de naranja)."""
    P = v[t]; fn = malla._norm(np.cross(P[:, 1] - P[:, 0], P[:, 2] - P[:, 0])); a = np.abs(fn * np.array([1.0, 1.0, 1.0])).argmax(1)
    uv = np.empty((len(t), 3, 2)); s = np.sign(fn[np.arange(len(t)), a])[:, None]
    for eje, (iu, iv) in {0: (1, 2), 1: (0, 2), 2: (0, 1)}.items():
        k = a == eje
        uv[k, :, 0] = P[k][:, :, iu] * (s[k] if eje != 2 else 1); uv[k, :, 1] = P[k][:, :, iv]
    return uv

def normales_auto(v, t, angulo=32.0):
    """normales suaves con aristas vivas por encima de `angulo`"""
    P = v[t]; fn = np.cross(P[:, 1] - P[:, 0], P[:, 2] - P[:, 0]); ar = np.linalg.norm(fn, axis=1, keepdims=True); u = fn / np.maximum(ar, 1e-14)
    _, w = malla.soldar(v, 2e-6); ids = w[t].reshape(-1); cara = np.repeat(np.arange(len(t)), 3)
    o = np.argsort(ids, kind='stable'); out = np.empty((len(t) * 3, 3)); lim = math.cos(math.radians(angulo))
    ini = np.r_[0, np.where(np.diff(ids[o]))[0] + 1, len(o)]
    for a, b in zip(ini[:-1], ini[1:]):
        c = o[a:b]; f = cara[c]; q = u[f]; g = (q @ q.T >= lim).astype(float); out[c] = g @ fn[f]
    return malla._norm(out).reshape(-1, 3, 3)

def solido(pieza, v, t, mat, angulo=32.0, uv=None):
    v = np.asarray(v, float); t = np.asarray(t, np.int64)
    n = normales_auto(v, t, angulo); vv, tt, nn, uu, mm = malla.compactar(v[t].reshape(-1, 3), np.arange(len(t) * 3).reshape(-1, 3), n.reshape(-1, 3), (uv_caja(v, t, None) if uv is None else uv).reshape(-1, 2), np.zeros(len(t), np.int64), angulo=4.0)
    anadir(pieza, vv, tt, nn, uu, mat)

def de_bmesh(bm):
    bmesh.ops.triangulate(bm, faces=bm.faces[:]); bm.verts.index_update()
    v = np.array([q.co[:] for q in bm.verts]); t = np.array([[q.index for q in f.verts] for f in bm.faces]); bm.free(); return v, t

# ---------------------------------------------------------------- piezas basicas
def bm_caja(tam, bisel=0.002, seg=2):
    bm = bmesh.new(); bmesh.ops.create_cube(bm, size=1.0); bmesh.ops.scale(bm, vec=Vector(tam), verts=bm.verts)
    if bisel > 0: bmesh.ops.bevel(bm, geom=bm.edges[:] + bm.verts[:], offset=bisel, segments=seg, profile=0.5, affect='EDGES')
    return bm
def caja(pieza, mat, c, tam, bisel=0.002, giro=(0, 0, 0), seg=2, angulo=32):
    bm = bm_caja(tam, bisel, seg); v, t = de_bmesh(bm); R = np.array(Matrix.Rotation(giro[2], 3, 'Z') @ Matrix.Rotation(giro[1], 3, 'Y') @ Matrix.Rotation(giro[0], 3, 'X'))
    solido(pieza, v @ R.T + np.array(c), t, mat, angulo)
def barrido(camino, seccion, arriba=(0, 0, 1), cerrado=False, tapas=True):
    """seccion (M,2): (lateral, arriba) a lo largo de `camino` (N,3)"""
    P = np.array(camino, float); S = np.array(seccion, float); N, M = len(P), len(S)
    tg = malla._norm((np.roll(P, -1, 0) - np.roll(P, 1, 0)) if cerrado else np.vstack([P[1] - P[0], P[2:] - P[:-2], P[-1] - P[-2]]))
    up = np.array(arriba, float); up = np.tile(up, (N, 1)) if up.ndim == 1 else up
    lat = malla._norm(np.cross(tg, up)); u2 = malla._norm(np.cross(lat, tg))
    v = (P[:, None] + lat[:, None] * S[None, :, :1] + u2[:, None] * S[None, :, 1:]).reshape(-1, 3); t = []
    for i in range(N if cerrado else N - 1):
        j = (i + 1) % N
        for k in range(M):
            q = (k + 1) % M; a, b, c, d = i * M + k, i * M + q, j * M + q, j * M + k; t += [(a, b, c), (a, c, d)]
    if tapas and not cerrado:
        for i, inv in ((0, True), (N - 1, False)):
            for k in range(1, M - 1): t.append((i * M, i * M + k + 1, i * M + k) if inv else (i * M, i * M + k, i * M + k + 1))
    t = np.array(t); vol = np.sum(np.cross(v[t[:, 0]], v[t[:, 1]]) * v[t[:, 2]])
    return v, (t[:, ::-1] if vol < 0 else t)
def rect(w, h, r=0.001, n=3):
    a = np.linspace(0, math.pi / 2, n + 1); o = []
    for cx, cy, s in ((w / 2 - r, h / 2 - r, 0), (-w / 2 + r, h / 2 - r, 1), (-w / 2 + r, -h / 2 + r, 2), (w / 2 - r, -h / 2 + r, 3)): o += [(cx + r * math.cos(x + s * math.pi / 2), cy + r * math.sin(x + s * math.pi / 2)) for x in a]
    return np.array(o)
def torno(perfil, seg=48, eje=1, centro=(0, 0, 0), sentido=1.0, cerrado=False):
    """revolucion de (radio, avance) alrededor de `eje`"""
    q = np.array(perfil, float); a = np.linspace(0, 2 * math.pi, seg, endpoint=False); M = len(q); c, s = np.cos(a), np.sin(a)
    u = [k for k in range(3) if k != eje]; v = np.zeros((seg, M, 3)); v[..., u[0]] = q[None, :, 0] * c[:, None]; v[..., u[1]] = q[None, :, 0] * s[:, None]; v[..., eje] = q[None, :, 1] * sentido
    v = v.reshape(-1, 3) + np.array(centro); t = []
    for i in range(seg):
        j = (i + 1) % seg
        for k in range(M if cerrado else M - 1): r = (k + 1) % M; t += [(i * M + k, j * M + k, j * M + r), (i * M + k, j * M + r, i * M + r)]
    return v, np.array(t)
def hacia_fuera(v, t, centro=None):
    P = v[t]; fn = np.cross(P[:, 1] - P[:, 0], P[:, 2] - P[:, 0]); c = P.mean(1) - (v.mean(0) if centro is None else np.array(centro))
    return t[:, ::-1] if np.sum(fn * c) < 0 else t
def relleno(poly, y, paso=0.012, sentido=-1.0, desfase=0.0):
    """superficie y(x, z) dentro del contorno, con normales del gradiente. sentido: hacia donde mira en Y"""
    P = np.array(poly); lo, hi = P.min(0), P.max(0); gx, gz = np.meshgrid(np.arange(lo[0], hi[0], paso), np.arange(lo[1], hi[1], paso)); G = np.stack([gx.ravel(), gz.ravel()], 1)
    G = G[dentro(P, G) & (distancia(P, G) > paso * 0.45)]; Q = np.vstack([P, G]); n = len(P)
    r = delaunay_2d_cdt([Vector(q) for q in Q], [(i, (i + 1) % n) for i in range(n)], [], 1, 1e-7)
    q = np.array([p[:] for p in r[0]]); t = np.array([f for f in r[2] if len(f) == 3]); yy = y(q) + desfase; e = 1e-3
    gx, gz = (y(q + [e, 0]) - y(q - [e, 0])) / (2 * e), (y(q + [0, e]) - y(q - [0, e])) / (2 * e); nn = malla._norm(np.stack([-gx, np.ones(len(q)), -gz], 1)) * 1.0
    if sentido < 0: nn = -nn
    v = np.stack([q[:, 0], yy, q[:, 1]], 1); P3 = v[t]; fn = np.cross(P3[:, 1] - P3[:, 0], P3[:, 2] - P3[:, 0]); mal = np.sum(fn * nn[t].sum(1), 1) < 0; t[mal] = t[mal][:, ::-1]
    return v, t, nn
def superficie(borde, n=90):
    """y(x, z) que pasa por el borde de una abertura"""
    p = np.concatenate([b[0] for b in borde]); k = np.linspace(0, len(p) - 1, min(n, len(p))).astype(int); return placa_delgada(p[k][:, [0, 2]], p[k][:, 1])
def pared(pieza, mat, poly, y, d0, d1, sentido, fondo_mat=None, abre=0.0):
    """conducto: del contorno a d0 hasta d1 de profundidad, y su fondo"""
    P = remuestrear(poly, 0.012); P2 = encoger(P, abre) if abre else P; a, b = y(P) + d0 * sentido, y(P2) + d1 * sentido; k = len(P)
    v = np.concatenate([np.stack([P[:, 0], a, P[:, 1]], 1), np.stack([P2[:, 0], b, P2[:, 1]], 1)]); t = []
    for i in range(k): j = (i + 1) % k; t += [(i, j, k + j), (i, k + j, k + i)]
    t = np.array(t); c = np.array([P[:, 0].mean(), 0, P[:, 1].mean()]); Q = v[t]; fn = np.cross(Q[:, 1] - Q[:, 0], Q[:, 2] - Q[:, 0]); r = Q.mean(1) - c; r[:, 1] = 0
    # hacia dentro del hueco: la normal, contra la direccion que se aleja del centro (vale para contornos casi convexos)
    ds = distancia(np.array(poly), Q.mean(1)[:, [0, 2]] + malla._norm(fn)[:, [0, 2]] * 0.002); den = dentro(np.array(poly), Q.mean(1)[:, [0, 2]] + malla._norm(fn)[:, [0, 2]] * 0.004); t[~den] = t[~den][:, ::-1]
    solido(pieza, v, t, mat, 40)
    if fondo_mat:
        v, t, n = relleno(P2, y, 0.03, -sentido, d1 * sentido); anadir(pieza, v, t, n, uv_caja(v, t, None), fondo_mat)
def texto(pieza, mat, s, alto, grosor, centro, y=None, mira=-1.0, engorda=0.0, fuente=LETRA, bisel=0.0004, separa=1.0):
    cu = bpy.data.curves.new('t', 'FONT'); cu.body = s; cu.font = bpy.data.fonts.load(fuente, check_existing=True); cu.size = alto / 0.72; cu.align_x = 'CENTER'; cu.align_y = 'CENTER'; cu.extrude = grosor / 2; cu.offset = engorda; cu.bevel_depth = bisel; cu.bevel_resolution = 1; cu.resolution_u = 6; cu.space_character = separa
    o = bpy.data.objects.new('t', cu); SC.collection.objects.link(o); bpy.context.view_layer.update(); me = bpy.data.meshes.new_from_object(o.evaluated_get(bpy.context.evaluated_depsgraph_get())); me.calc_loop_triangles()
    v = np.array([q.co[:] for q in me.vertices]); t = np.array([q.vertices[:] for q in me.loop_triangles]); bpy.data.objects.remove(o)
    # plano XY del texto -> XZ del coche, mirando a -Y (delante) o +Y (detras)
    w = np.stack([v[:, 0] * (1 if mira < 0 else -1), v[:, 2] * mira, v[:, 1]], 1) + np.array([centro[0], 0, centro[2]])
    if y is not None: w[:, 1] += y(w[:, [0, 2]]) + centro[1]
    else: w[:, 1] += centro[1]
    solido(pieza, w, t, mat, 30)

material('LlantaSatinada', (0.36, 0.37, 0.38), 0.34, 0.9); material('Flanco', (0.013, 0.013, 0.0135), 0.62); material('LlantaPintura', (0.022, 0.022, 0.024), 0.28, 0.6, 1.0); material('LlantaMecanizada', (0.72, 0.73, 0.75), 0.22, 1.0, aniso=0.6)
material('Disco', (0.20, 0.20, 0.205), 0.36, 0.7, aniso=0.6); material('PinzaTexto', (0.85, 0.85, 0.86), 0.35)
ORDEN = list(MAT)
R, RL, AN = 0.384, 0.3035, 0.280      # radio, radio del asiento, ancho
TAU = 2 * math.pi

# ---------------------------------------------------------------- neumatico
def rejilla(pieza, mat, X, RR, TH, uvf, cerrar=True):
    """malla de revolucion con desplazamiento: X, RR, TH (N columnas x M filas)"""
    N, M = X.shape; v = np.stack([X, RR * np.cos(TH), RR * np.sin(TH)], -1).reshape(-1, 3); i = np.arange(N)[:, None]; j = np.arange(M - 1)[None]; i2 = (i + 1) % N
    A, B, C, D = i * M + j, i2 * M + j, i2 * M + j + 1, i * M + j + 1; t = np.concatenate([np.stack([A, B, C], -1).reshape(-1, 3), np.stack([A, C, D], -1).reshape(-1, 3)])
    P = v[t]; fn = np.cross(P[:, 1] - P[:, 0], P[:, 2] - P[:, 0]); c = P.mean(1).copy(); c[:, 0] = 0
    if np.sum(fn * c) < 0: t = t[:, ::-1]
    U = uvf(np.broadcast_to(np.arange(N)[:, None] / N, (N, M)), X, RR).reshape(-1, 2)[t]
    f = np.concatenate([np.arange(N).repeat(M - 1)] * 2); u = U[..., 0]; bad = u.max(1) - u.min(1) > 0.5 * (1 if 'Flanco' in mat else TAU * R)
    top = 1.0 if 'Flanco' in mat else TAU * R; U[..., 0] = np.where(bad[:, None] & (u < top / 2), u + top, u); return v, t, U
NP, GR = 68, 0.0072
paso = TAU * R / NP; us = np.array([0.0, 2.3, 3.0, 9.5, 18.6, 26.5, paso * 1000 - 3.0, paso * 1000 - 2.3]) / 1000.0
suelo_u = np.array([1, 1, 0, 0, 0, 0, 0, 1.0])     # 1 = fondo de la ranura transversal
th0 = (np.arange(NP)[:, None] * paso + us[None]).reshape(-1) / R; ran_u = np.tile(suelo_u, NP)
surcos = [(-0.0745, 0.0115), (-0.0275, 0.0125), (0.0235, 0.0120), (0.0690, 0.0085)]
xs, surco = [], []
def fila(x, s): xs.append(x); surco.append(s)
HT = 0.1215
borde = [-HT] + [q for c, w in surcos for q in (c - w / 2 - 0.0009, c + w / 2 + 0.0009)] + [HT]
for k in range(5):
    a, b = borde[2 * k], borde[2 * k + 1]
    for q in np.linspace(a, b, 6 if k in (0, 4) else 5): fila(q, 0)
    if k < 4: c, w = surcos[k]; fila(c - w / 2 + 0.0004, 1); fila(c + w / 2 - 0.0004, 1)
xs, surco = np.array(xs), np.array(surco, float)
corona = -0.0030 * (np.abs(xs) / HT) ** 2.4
# ranuras: cruzan los dos hombros y muerden medio taco central, en diagonal
hondo = np.where(np.abs(xs) > 0.078, 0.86, 0.0); hondo = np.where((xs > 0.030) & (xs < 0.047), 0.62, hondo); hondo = np.where((xs < -0.036) & (xs > -0.052), 0.62, hondo); hondo = np.where((xs > -0.021) & (xs < -0.006), 0.5, hondo)
diag = np.interp(xs, [-HT, -0.080, -0.030, 0.0, 0.030, 0.075, HT], [0.010, 0.002, -0.016, -0.010, 0.004, 0.018, 0.022])
TH = th0[:, None] + diag[None] / R; prof = np.maximum(surco[None], ran_u[:, None] * hondo[None]) * GR
X = np.broadcast_to(xs[None], TH.shape); RR = R + corona[None] - prof
v, t, U = rejilla('Neumatico', 'Goma', X, RR, TH, lambda u, x, r: np.stack([u * TAU * R, x + r], -1)); solido('Neumatico', v, t, 'Goma', 38, U)
# flancos: hombro, panza, proteccion de llanta y talon
for s in (1, -1):
    pf = np.array([(HT + 0.0002, R - 0.0032), (0.1262, R - 0.0050), (0.1300, R - 0.0085), (0.1330, R - 0.0135), (0.1352, R - 0.0190), (0.1354, R - 0.0196), (0.1378, R - 0.0265), (0.1396, R - 0.0340), (0.1400, R - 0.0420), (0.1394, R - 0.0500), (0.1378, R - 0.0580), (0.1372, R - 0.0600), (0.1392, R - 0.0625), (0.1398, R - 0.0650), (0.1386, R - 0.0680), (0.1345, R - 0.0720), (0.1290, R - 0.0765), (0.1255, RL + 0.0020), (0.1200, RL - 0.0030)])
    N = 192; X = np.broadcast_to(pf[None, :, 0] * s, (N, len(pf))); RR = np.broadcast_to(pf[None, :, 1], X.shape); TH = np.broadcast_to(np.linspace(0, TAU, N, endpoint=False)[:, None], X.shape)
    L = np.r_[0, np.cumsum(np.linalg.norm(np.diff(pf, axis=0), axis=1))]; vv = np.broadcast_to((1 - L / L[-1])[None], X.shape)
    v, t, U = rejilla('Neumatico', 'Flanco', X, RR, TH, lambda u, x, r: np.stack([1 - u if s > 0 else u, vv], -1))
    P = v[t]; fn = np.cross(P[:, 1] - P[:, 0], P[:, 2] - P[:, 0])
    if fn[:, 0].sum() * s < 0: t = t[:, ::-1]; U = U[:, ::-1]
    solido('Neumatico', v, t, 'Flanco', 38, U)
    # ranuras del hombro que siguen por el flanco (tacos)
    for i in range(NP):
        th = (i * paso + float(np.interp(HT * s, xs, diag)) + 0.0) / R
log('neumatico', sum(len(q[1]) for q in PIEZAS['Neumatico']))

# ---------------------------------------------------------------- aro comun a las llantas B y C
def aro(pz, mp, mm):
    p = [(0.262, -0.128), (0.2905, -0.128), (0.3045, -0.133), (0.3060, -0.1375), (0.3040, -0.1400), (0.2960, -0.1395), (0.2900, -0.134)]; v, t = torno(p, 128, 0); solido(pz, v, hacia_fuera(v, t), mp, 35)
    # interior del tambor, visto entre los radios
    p = [(0.2895, -0.135), (0.2800, -0.120), (0.2765, -0.090), (0.2745, -0.030), (0.2750, 0.030), (0.2800, 0.070), (0.2860, 0.098), (0.2880, 0.112)]; v, t = torno(p, 128, 0); f = np.cross(v[t[:, 1]] - v[t[:, 0]], v[t[:, 2]] - v[t[:, 0]]); r = v[t].mean(1); r[:, 0] = 0; solido(pz, v, t if np.sum(f * r) < 0 else t[:, ::-1], mp, 35)
    # escalon y pestana exterior mecanizada
    p = [(0.2880, 0.112), (0.2898, 0.1165), (0.2912, 0.1175), (0.2940, 0.1178), (0.2952, 0.1190), (0.2962, 0.1262), (0.2975, 0.1290), (0.3005, 0.1318), (0.3038, 0.1322), (0.3060, 0.1305), (0.3064, 0.1280), (0.3050, 0.1220)]; v, t = torno(p, 160, 0); f = np.cross(v[t[:, 1]] - v[t[:, 0]], v[t[:, 2]] - v[t[:, 0]]); solido(pz, v, t if f[:, 0].sum() > 0 else t[:, ::-1], mm, 35)
    a = math.radians(9); c = np.array([0.098, 0.279 * math.cos(a), 0.279 * math.sin(a)]); v, t = torno([(0.0, 0.028), (0.0030, 0.0275), (0.0036, 0.026), (0.0036, 0.014), (0.0048, 0.013), (0.0048, 0.0)], 20, 0, c); solido(pz, v, hacia_fuera(v, t), 'NegroMate', 35)   # valvula
def buje(pz, mp, mm, color='Pinza', x0=0.060):
    v, t = torno([(0.074, -0.06), (0.078, x0 - 0.018), (0.076, x0 - 0.006), (0.070, x0), (0.052, x0 + 0.002), (0.046, x0 - 0.004)], 96, 0); f = np.cross(v[t[:, 1]] - v[t[:, 0]], v[t[:, 2]] - v[t[:, 0]]); r = v[t].mean(1) - [x0 - 0.05, 0, 0]; solido(pz, v, t if np.sum(f * r) > 0 else t[:, ::-1], mp, 30)
    # tuerca central de competicion: doce caras, collar anodizado y tapa con la C
    bm = bmesh.new(); bmesh.ops.create_cone(bm, cap_ends=True, segments=12, radius1=0.0435, radius2=0.0405, depth=0.024); bmesh.ops.bevel(bm, geom=bm.edges[:], offset=0.0018, segments=2, profile=0.5, affect='EDGES'); v, t = de_bmesh(bm); v = v[:, [2, 0, 1]] + [x0 + 0.004, 0, 0]; solido(pz, v, t, color, 28)
    v, t = torno([(0.0, x0 + 0.0195), (0.0235, x0 + 0.0190), (0.0262, x0 + 0.0178), (0.0278, x0 + 0.0195), (0.0305, x0 + 0.0195), (0.0315, x0 + 0.0180), (0.0320, x0 + 0.012)], 72, 0); f = np.cross(v[t[:, 1]] - v[t[:, 0]], v[t[:, 2]] - v[t[:, 0]]); solido(pz, v, t if f[:, 0].sum() > 0 else t[:, ::-1], mm, 25)
    an = np.radians(np.linspace(42, 318, 40)); cam = np.stack([np.full(40, x0 + 0.0197), 0.0128 * np.cos(an), 0.0128 * np.sin(an)], 1); a, b = barrido(cam, rect(0.0060, 0.0016, 0.0004, 1), (1, 0, 0)); solido(pz, a, b, 'Pinza', 40)
def loft(secs):
    """secciones (N, M, 3) cerradas, con tapas"""
    S = np.array(secs); N, M = S.shape[:2]; v = S.reshape(-1, 3); t = []
    for i in range(N - 1):
        for k in range(M): q = (k + 1) % M; t += [(i * M + k, i * M + q, (i + 1) * M + q), (i * M + k, (i + 1) * M + q, (i + 1) * M + k)]
    for i, inv in ((0, 1), (N - 1, 0)):
        for k in range(1, M - 1): t.append((i * M, i * M + k + 1, i * M + k) if inv else (i * M, i * M + k, i * M + k + 1))
    t = np.array(t); c = v.mean(0); vol = np.sum(np.cross(v[t[:, 0]] - c, v[t[:, 1]] - c) * (v[t[:, 2]] - c)); return v, (t[:, ::-1] if vol < 0 else t)
def seccion(p, tang, ancho, alto, pico=0.25, r=0.18):
    """seccion de un radio de llanta: cara mecanizada estrecha arriba (hacia +X), flancos inclinados, hueca por detras"""
    w, h = ancho / 2, alto; ch = min(0.0016, w * 0.3)
    s = [(-w * 0.62 + ch, 0.0), (w * 0.62 - ch, 0.0), (w * 0.62, -ch), (w * 0.86, -h * 0.30), (w, -h * 0.62), (w * 0.90, -h), (-w * 0.90, -h), (-w, -h * 0.62), (-w * 0.86, -h * 0.30), (-w * 0.62, -ch)]
    return np.array([p + tang * a + np.array([b, 0, 0]) for a, b in s])
def pol(r, a, x): return np.array([x, r * math.cos(a), r * math.sin(a)])
def cara(v, t, corte_x):   # triangulos de la cara mecanizada: los que miran a +X
    P = v[t]; fn = malla._norm(np.cross(P[:, 1] - P[:, 0], P[:, 2] - P[:, 0])); return fn[:, 0] > corte_x

# llanta B: diez radios en Y
aro('LlantaB', 'LlantaPintura', 'LlantaMecanizada'); buje('LlantaB', 'LlantaPintura', 'LlantaMecanizada')
def perfil_x(r): return np.interp(r, [0.05, 0.075, 0.12, 0.18, 0.24, 0.285, 0.296], [0.0560, 0.0575, 0.0640, 0.0800, 0.1010, 0.1165, 0.1170])
for k in range(10):
    a0 = TAU * k / 10
    secs = []
    for r in np.r_[np.linspace(0.052, 0.158, 10), 0.166, 0.174, 0.182]: hun = 0.0052 * np.clip((r - 0.158) / 0.024, 0, 1) ** 1.3; secs.append(seccion(pol(r, a0, perfil_x(r) - hun), np.array([0, -math.sin(a0), math.cos(a0)]), np.interp(r, [0.052, 0.09, 0.15, 0.160, 0.182], [0.034, 0.025, 0.0225, 0.0235, 0.016]), np.interp(r, [0.052, 0.182], [0.040, 0.026])))
    v, t = loft(secs); m = cara(v, t, 0.80); solido('LlantaB', v, t[m], 'LlantaMecanizada', 30); solido('LlantaB', v, t[~m], 'LlantaPintura', 30)
    for s in (1, -1):
        secs = []
        for r in np.linspace(0.158, 0.2945, 14):
            u = (r - 0.158) / (0.2945 - 0.158); a = a0 + s * (0.026 + 0.142 * u ** 1.10); ta = np.array([0, -math.sin(a), math.cos(a)]); secs.append(seccion(pol(r, a, perfil_x(r) - 0.0004), ta, np.interp(u, [0, 0.25, 0.8, 1], [0.013, 0.0145, 0.0155, 0.022]), np.interp(u, [0, 1], [0.030, 0.022])))
        v, t = loft(secs); m = cara(v, t, 0.80); solido('LlantaB', v, t[m], 'LlantaMecanizada', 30); solido('LlantaB', v, t[~m], 'LlantaPintura', 30)
log('llanta B', sum(len(q[1]) for q in PIEZAS['LlantaB']))

# llanta A: cinco radios dobles, macizos, en plata satinada
aro('LlantaA', 'LlantaSatinada', 'LlantaSatinada'); buje('LlantaA', 'LlantaSatinada', 'LlantaMecanizada', 'NegroSatinado')
for k in range(5):
    a0 = TAU * k / 5
    for s in (1, -1):
        secs = []
        for r in np.linspace(0.056, 0.2945, 26):
            u = (r - 0.056) / 0.2385; d = np.interp(u, [0, 0.22, 0.75, 1], [0.0150, 0.0185, 0.0270, 0.0340]); a = a0 + s * d / r; ta = np.array([0, -math.sin(a), math.cos(a)])
            secs.append(seccion(pol(r, a, perfil_x(r) + 0.0030 * math.sin(math.pi * u)), ta, np.interp(u, [0, 0.2, 0.75, 0.93, 1], [0.0300, 0.0225, 0.0235, 0.0300, 0.0420]), np.interp(u, [0, 1], [0.048, 0.030])))
        v, t = loft(secs); solido('LlantaA', v, t, 'LlantaSatinada', 24)
    # el alma que une cada pareja, hundida
    secs = []
    for r in np.linspace(0.060, 0.150, 8): u = (r - 0.060) / 0.09; secs.append(seccion(pol(r, a0, perfil_x(r) - np.interp(u, [0, 1], [0.010, 0.022])), np.array([0, -math.sin(a0), math.cos(a0)]), np.interp(u, [0, 1], [0.030, 0.026]), 0.012))
    v, t = loft(secs); solido('LlantaA', v, t, 'LlantaPintura', 24)
log('llanta A', sum(len(q[1]) for q in PIEZAS['LlantaA']))

# llanta C: turbina de quince palas con cara de carbono y canto mecanizado
aro('LlantaC', 'LlantaPintura', 'LlantaMecanizada'); buje('LlantaC', 'LlantaPintura', 'LlantaMecanizada')
for k in range(15):
    a0 = TAU * k / 15; secs = []; cant = []
    for r in np.linspace(0.060, 0.2945, 18):
        u = (r - 0.060) / 0.2345; a = a0 + 0.42 * u ** 1.35; an = np.interp(u, [0, 0.2, 0.7, 1], [0.020, 0.024, 0.047, 0.060]); x = perfil_x(r); ta = np.array([0, -math.sin(a), math.cos(a)]); tw = np.interp(u, [0, 1], [0.0, 0.020]); w = an / 2
        pa = [(-w, 0.0), (-w + 0.0012, 0.0012), (w * 0.2, -tw * 0.40), (w - 0.001, -tw), (w, -tw - 0.0010), (w - 0.002, -tw - 0.0060), (0.0, -tw * 0.6 - 0.0070), (-w + 0.002, -0.0085), (-w, -0.0065)]
        secs.append(np.array([pol(r, a, x) + ta * q + np.array([h, 0, 0]) for q, h in pa])); cant.append(pol(r, a, x + 0.0004) + ta * (-w + 0.0022))
    v, t = loft(secs); m = cara(v, t, 0.62); solido('LlantaC', v, t[m], 'Carbono', 30); solido('LlantaC', v, t[~m], 'LlantaPintura', 30)
    a, b = barrido(np.array(cant), rect(0.0044, 0.0018, 0.0005, 1), (1, 0, 0)); solido('LlantaC', a, b, 'LlantaMecanizada', 40)
log('llanta C', sum(len(q[1]) for q in PIEZAS['LlantaC']))

# ---------------------------------------------------------------- disco: dos caras perforadas, aletas de ventilacion y campana
XD, RD, RI = 0.012, 0.208, 0.128
def anillo(x, mira):
    ext = [(RD * math.cos(a), RD * math.sin(a)) for a in np.linspace(0, TAU, 160, endpoint=False)]; inn = [(RI * math.cos(a), RI * math.sin(a)) for a in np.linspace(0, TAU, 112, endpoint=False)]; hol = []
    for i in range(40):
        for j, (rr, da) in enumerate(((0.1415, 0.0), (0.1590, 0.030), (0.1765, 0.060), (0.1940, 0.090))):
            a = TAU * i / 40 + da + (0.078 if j % 2 else 0.0) * 0; hol.append([(rr * math.cos(a) + 0.0031 * math.cos(q), rr * math.sin(a) + 0.0031 * math.sin(q)) for q in np.linspace(0, TAU, 12, endpoint=False)])
    P, E = [], []
    for lz in [ext, inn] + hol: b0 = len(P); P += lz; E += [(b0 + i, b0 + (i + 1) % len(lz)) for i in range(len(lz))]
    r = delaunay_2d_cdt([Vector(p) for p in P], E, [], 0, 1e-7); q = np.array([p[:] for p in r[0]]); t = np.array([f for f in r[2] if len(f) == 3]); c = q[t].mean(1); rr = np.hypot(c[:, 0], c[:, 1]); ok = (rr > RI) & (rr < RD)
    for h in hol: h = np.array(h); ok &= np.hypot(c[:, 0] - h[:, 0].mean(), c[:, 1] - h[:, 1].mean()) > 0.0027
    t = t[ok]; v = np.stack([np.full(len(q), x), q[:, 0], q[:, 1]], 1); f = np.cross(v[t[:, 1]] - v[t[:, 0]], v[t[:, 2]] - v[t[:, 0]]); t[f[:, 0] * mira < 0] = t[f[:, 0] * mira < 0][:, ::-1]
    # UV: u a lo largo del giro (para el cepillado), v radial
    a = np.arctan2(q[:, 1], q[:, 0]); U = np.stack([a / TAU, np.hypot(q[:, 0], q[:, 1])], 1)[t]; du = U[..., 0].max(1) - U[..., 0].min(1) > 0.5; U[..., 0] = np.where(du[:, None] & (U[..., 0] < 0), U[..., 0] + 1, U[..., 0]); n = np.tile([mira, 0.0, 0.0], (len(v), 1)); anadir('Disco', v, t, n, U, 'Disco')
    # paredes de los agujeros (8 mm)
    for h in hol:
        h = np.array(h); k = len(h); vv = np.concatenate([np.stack([np.full(k, x), h[:, 0], h[:, 1]], 1), np.stack([np.full(k, x - 0.0085 * mira), h[:, 0], h[:, 1]], 1)]); tt = []
        for i in range(k): j = (i + 1) % k; tt += [(i, j, k + j), (i, k + j, k + i)]
        tt = np.array(tt); f = np.cross(vv[tt[:, 1]] - vv[tt[:, 0]], vv[tt[:, 2]] - vv[tt[:, 0]]); rr = vv[tt].mean(1) - vv.mean(0); rr[:, 0] = 0; solido('Disco', vv, tt if np.sum(f * rr) < 0 else tt[:, ::-1], 'NegroMate', 60)
anillo(XD + 0.018, 1); anillo(XD - 0.018, -1)
for s in (1, -1):
    v, t = torno([(RD, 0.018 * s), (RD, 0.0095 * s), (RI + 0.004, 0.0095 * s)], 160, 0, (XD, 0, 0)); f = np.cross(v[t[:, 1]] - v[t[:, 0]], v[t[:, 2]] - v[t[:, 0]]); r = v[t].mean(1) - [XD + 0.0138 * s, 0, 0]; ra = np.stack([r[:, 0], r[:, 1] - 0 , r[:, 2]], 1); g = np.where(np.abs(f[:, 0]) > 1e-12, -np.sign(f[:, 0]) * s, np.sign(f[:, 1] * r[:, 1] + f[:, 2] * r[:, 2])); t[g < 0] = t[g < 0][:, ::-1]; solido('Disco', v, t, 'Disco', 30)
for i in range(48):
    a = TAU * i / 48; bm = bm_caja((0.0190, 0.066, 0.0042), 0); v, t = de_bmesh(bm); v = v + [0, 0.170, 0]; ca, sa = math.cos(a), math.sin(a); v = np.stack([v[:, 0] + XD, v[:, 1] * ca - (v[:, 2] + 0.0) * sa, v[:, 1] * sa + v[:, 2] * ca], 1); solido('Disco', v, t, 'NegroMate', 30)
v, t = torno([(RI + 0.003, XD + 0.006), (RI + 0.001, XD + 0.010), (0.122, XD + 0.013), (0.100, XD + 0.016), (0.094, XD + 0.030), (0.080, XD + 0.036), (0.060, XD + 0.037)], 96, 0); f = np.cross(v[t[:, 1]] - v[t[:, 0]], v[t[:, 2]] - v[t[:, 0]]); solido('Disco', v, t if f[:, 0].sum() > 0 else t[:, ::-1], 'NegroMate', 30)
for i in range(12):
    a = TAU * i / 12 + 0.1; v, t = torno([(0.0, 0.0145), (0.0052, 0.0140), (0.0062, 0.0130), (0.0062, 0.0)], 16, 0, (XD + 0.006, 0.1255 * math.cos(a), 0.1255 * math.sin(a))); solido('Disco', v, hacia_fuera(v, t), 'Aluminio', 30)
log('disco', sum(len(q[1]) for q in PIEZAS['Disco']))

# ---------------------------------------------------------------- pinza monobloque de seis pistones (centrada en +Y, hacia atras del coche)
A0 = math.radians(33); an = np.linspace(-A0, A0, 41); secs = []
for a in an:
    u = abs(a) / A0; ex = 0.006 * (1 - max(0, (u - 0.72) / 0.28) ** 2 * 0.8); ro = 0.2255 + ex * 0.6; xo = 0.064 - 0.010 * max(0, (u - 0.70) / 0.30) ** 2; ri = 0.1390 + 0.010 * max(0, (u - 0.75) / 0.25) ** 2
    g = 0.0225; s = [(ri, g), (ri, xo - 0.004), (ri + 0.004, xo), (0.196, xo), (0.205, xo - 0.0015), (ro - 0.006, xo - 0.012), (ro, xo - 0.022), (ro, -xo + 0.030), (ro - 0.005, -xo + 0.016), (0.200, -xo + 0.010), (ri + 0.004, -xo + 0.010), (ri, -xo + 0.014), (ri, -g), (0.2140, -g), (0.2140, g)]
    secs.append(np.array([[x + XD, r * math.cos(a), r * math.sin(a)] for r, x in s]))
v, t = loft(secs); bm = bmesh.new(); bv = [bm.verts.new(p) for p in v]; [bm.faces.new([bv[i] for i in f]) for f in t]; bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=1e-6); bmesh.ops.dissolve_limit(bm, angle_limit=0.004, verts=bm.verts, edges=bm.edges); bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
ed = [e for e in bm.edges if e.is_manifold and e.calc_face_angle(0) > 0.6]; bmesh.ops.bevel(bm, geom=ed, offset=0.0022, segments=3, profile=0.5, affect='EDGES', clamp_overlap=True); v, t = de_bmesh(bm); solido('Pinza', v, t, 'Pinza', 34)
for a in (-0.36, 0.0, 0.36):       # tapas de los pistones
    rr = 0.0225 if a == 0 else 0.0205; c = np.array([XD + 0.0632, 0.170 * math.cos(a), 0.170 * math.sin(a)]); v, t = torno([(0.0, 0.0042), (rr * 0.80, 0.0042), (rr * 0.90, 0.0036), (rr * 0.96, 0.0018), (rr, 0.0)], 48, 0, c); f = np.cross(v[t[:, 1]] - v[t[:, 0]], v[t[:, 2]] - v[t[:, 0]])
    if a != 0: solido('Pinza', v, t if f[:, 0].sum() > 0 else t[:, ::-1], 'Pinza', 30)
for a in (-0.50, 0.50):            # tornillos y puente
    for x in (0.030, -0.036): v, t = torno([(0.0, 0.006), (0.0055, 0.0055), (0.0066, 0.004), (0.0066, -0.004)], 20, 1, (0, 0, 0)); ca, sa = math.cos(a), math.sin(a); c = np.array([XD + x, 0.2290 * ca, 0.2290 * sa]); w = np.stack([v[:, 0], v[:, 1] * ca - v[:, 2] * sa, v[:, 1] * sa + v[:, 2] * ca], 1) + c; solido('Pinza', w, hacia_fuera(w, t), 'Aluminio', 30)
# texto en la cara de fuera, en arco
cu = bpy.data.curves.new('t', 'FONT'); cu.body = 'CRAMION'; cu.font = bpy.data.fonts.load(LETRA, check_existing=True); cu.size = 0.0165 / 0.72; cu.align_x = 'CENTER'; cu.align_y = 'CENTER'; cu.extrude = 0.0005; cu.offset = 0.0004; cu.space_character = 1.12; ob = bpy.data.objects.new('t', cu); SC.collection.objects.link(ob); bpy.context.view_layer.update(); me = bpy.data.meshes.new_from_object(ob.evaluated_get(bpy.context.evaluated_depsgraph_get())); me.calc_loop_triangles()
v = np.array([q.co[:] for q in me.vertices]); t = np.array([q.vertices[:] for q in me.loop_triangles]); TX = v; TT = t
for pz_, sg in (('Pinza', 1), ('PinzaD', -1)):
    a = -TX[:, 0] / 0.183 if sg > 0 else math.pi - TX[:, 0] / 0.183; r = 0.183 + TX[:, 1]; w = np.stack([XD + 0.0644 + TX[:, 2], r * np.cos(a), r * np.sin(a)], 1); f = np.cross(w[TT[:, 1]] - w[TT[:, 0]], w[TT[:, 2]] - w[TT[:, 0]]); fr = np.abs(w[TT][:, :, 0] - w[:, 0].max()).max(1) < 1e-6; t_ = TT if f[fr][:, 0].sum() > 0 else TT[:, ::-1]; solido(pz_, w, t_, 'PinzaTexto', 30)
for s in (1, -1): v, t = loft([np.array([[XD + x * s, r * math.cos(a), r * math.sin(a)] for r, x in ((0.142, 0.0185), (0.142, 0.0235), (0.205, 0.0235), (0.205, 0.0185))]) for a in np.linspace(-0.44, 0.44, 16)]); solido('Pinza', v, t, 'NegroMate', 30)
for (v_, t_, n_, u_, m_) in list(PIEZAS['Pinza']):
    if m_[0] == ORDEN.index('PinzaTexto'): continue
    q = np.array([1.0, -1.0, 1.0]); anadir('PinzaD', v_ * q, t_[:, ::-1], n_ * q, u_[:, ::-1], m_)
log('pinza', sum(len(q[1]) for q in PIEZAS['Pinza']))
# mangueta y trapecios (fijos): detras de la rueda no hay un hueco vacio
v, t = torno([(0.0, 0.004), (0.058, 0.004), (0.064, -0.004), (0.064, -0.050), (0.050, -0.070), (0.050, -0.130)], 48, 0); f = np.cross(v[t[:, 1]] - v[t[:, 0]], v[t[:, 2]] - v[t[:, 0]]); solido('Buje', v, hacia_fuera(v, t), 'Aluminio', 30)

# A las medidas de cada eje: el diseno se hace a 0.384 m de radio y aqui se lleva al suyo.
R1, RL1, AN1 = (.343, .2585, .245) if EJE == 'del' else (.356, .2705, .305)
def a_medida(v):
    r = np.hypot(v[:, 1], v[:, 2]); r2 = np.where(r < RL, r * RL1 / RL, RL1 + (r - RL) * (R1 - RL1) / (R - RL)); f = r2 / np.maximum(r, 1e-9); return np.stack([v[:, 0] * (AN1 / AN), v[:, 1] * f, v[:, 2] * f], 1)
for k in list(PIEZAS): PIEZAS[k] = [(a_medida(v), t, n, u, m) for v, t, n, u, m in PIEZAS[k]]
L = np.load(TRABAJO + f'v/letras_{EJE}.npz'); v, t = L['v'], L['t']; a = np.arctan2(v[:, 2], v[:, 1]) / TAU; solido('Neumatico', v, t, 'Flanco', 25, np.stack([a, .5 + 0 * a], 1)[t])
for o in list(bpy.data.objects): bpy.data.objects.remove(o)
tot = 0; PIVOTES = {}
tot = 0
for pz, trozos in PIEZAS.items():
    base = 0; vs, ts, ns, us, ms = [], [], [], [], []
    for v, t, n, uv, m in trozos:
        vs.append(v); ts.append(t + base); ns.append(n); us.append(uv.reshape(-1, 3, 2)); ms.append(m); base += len(v)
    v, t, n, uv, m = np.concatenate(vs), np.concatenate(ts), np.concatenate(ns), np.concatenate(us), np.concatenate(ms)
    usados = np.unique(m); mapa = np.full(len(ORDEN), -1); mapa[usados] = np.arange(len(usados))
    piv = PIVOTES.get(pz, np.zeros(3))
    o = malla.escribir(pz, v - piv, t, n, uv, mapa[m], [MAT[ORDEN[k]] for k in usados]); o.location = piv; tot += len(t)
    log('pieza', pz, len(t), [ORDEN[k] for k in usados])
log('TOTAL', tot)
bpy.ops.wm.save_as_mainfile(filepath=SALIDA)
