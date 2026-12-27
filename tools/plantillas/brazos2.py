# Brazos en primera persona, paso 2: guante (mano lisa, inflada y con relieve) y manga (tela simulada).
# blender ... -P brazos2.py -- <brazo.blend> <brazo.json> <salida.blend> [carpeta previas]
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import numpy as np  # noqa: E402

from manoguante import *  # noqa: E402,F403
from modelado import *  # noqa: E402,F403

a = sys.argv[sys.argv.index('--') + 1:]
mano = Mano(a[1])
limpia()
with bpy.data.libraries.load(a[0]) as (de, a_):
    a_.objects = ['Brazo']
brazo = bpy.data.objects['Brazo']
bpy.context.scene.collection.objects.link(brazo)
eje_ab = uni(mano.codo - mano.muneca)


def coords(me):
    v = np.empty(len(me.vertices) * 3)
    me.vertices.foreach_get('co', v)
    return v.reshape(-1, 3)


def pon(me, v):
    me.vertices.foreach_set('co', np.asarray(v, np.float64).ravel())
    me.update()


def normales(me):
    n = np.empty(len(me.vertices) * 3)
    me.vertices.foreach_get('normal', n)
    return n.reshape(-1, 3)


def vecinos(me):
    e = np.empty(len(me.edges) * 2, np.int64)
    me.edges.foreach_get('vertices', e)
    return e.reshape(-1, 2)


def taubin(v, e, peso, vueltas, lam=0.55, mu=-0.57):
    n = len(v)
    g = np.bincount(e.ravel(), minlength=n)[:, None]
    for _ in range(vueltas):
        for f in (lam, mu):
            s = np.zeros_like(v)
            np.add.at(s, e[:, 0], v[e[:, 1]])
            np.add.at(s, e[:, 1], v[e[:, 0]])
            v = v + (s / np.maximum(g, 1) - v) * f * peso[:, None]
    return v


# --- Guante ---
g = brazo.copy()
g.data = brazo.data.copy()
g.name = 'Guante'
bpy.context.scene.collection.objects.link(g)
me = g.data
bm = bmesh.new()
bm.from_mesh(me)
tope = 0.052
bmesh.ops.bisect_plane(bm, geom=list(bm.verts) + list(bm.edges) + list(bm.faces), plane_co=Vector(mano.muneca + eje_ab * tope), plane_no=Vector(eje_ab), clear_outer=True)
bm.to_mesh(me)
bm.free()
v = coords(me)
e = vecinos(me)
ju = np.empty(len(me.polygons), np.int32)
me.attributes['juego'].data.foreach_get('value', ju)
una = np.zeros(len(v))
for p in me.polygons:
    if ju[p.index] in (86, 87, 90, 91, 94, 95, 98, 99, 102, 103):
        una[list(p.vertices)] = 1
v = taubin(v, e, una, 60, 0.6, -0.40)     # las unas desaparecen bajo la tela
v = taubin(v, e, np.ones(len(v)), 22)
pon(me, v)
v = v + normales(me) * 0.0016
v = taubin(v, e, np.ones(len(v)), 6)
pon(me, v)
N = normales(me)
f = guante(mano, v, N)
# El puno se abre un poco y la correa aprieta
sube = -f['h_l'] / 1000
aro = paso(0.030, 0.050, sube) * 0.0015
v = v + N * (f['alto'] + aro)[:, None]
pon(me, v)
for p in me.polygons:
    p.use_smooth = True
me.materials.clear()
me.materials.append(material('Guante', (0.12, 0.11, 0.10), 0.7))
for p in me.polygons:
    p.material_index = 0
print('GUANTE', len(me.vertices), triangulos(g))
# canto del puno hacia dentro
bm = bmesh.new()
bm.from_mesh(me)
bordes = [x for x in bm.edges if x.is_boundary]
r = bmesh.ops.extrude_edge_only(bm, edges=bordes)
nv = [x for x in r['geom'] if isinstance(x, bmesh.types.BMVert)]
for x in nv:
    c = Vector(mano.muneca) + Vector(eje_ab) * (x.co - Vector(mano.muneca)).dot(Vector(eje_ab))
    x.co = x.co + (c - x.co).normalized() * 0.004 - Vector(eje_ab) * 0.004
bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
bm.to_mesh(me)
bm.free()
for p in me.polygons:
    p.use_smooth = True

# --- Manga: tubo con holgura que se arruga con la simulacion de tela ---
from mathutils.bvhtree import BVHTree  # noqa: E402

bvh = BVHTree.FromObject(brazo, bpy.context.evaluated_depsgraph_get())
SEG, AN = 60, 92
c0 = mano.muneca + eje_ab * 0.030
eje_b = uni(mano.hombro - mano.codo)
largo_a = 0.245 - 0.030
largo_b = 0.13
Lt = largo_a + largo_b


def centro(s):
    """Linea central con el codo redondeado."""
    if s < largo_a - 0.03:
        return c0 + eje_ab * s, eje_ab
    if s > largo_a + 0.03:
        return mano.codo + eje_b * (s - largo_a), eje_b
    k = (s - (largo_a - 0.03)) / 0.06
    p0, p1, p2 = mano.codo - eje_ab * 0.03, mano.codo, mano.codo + eje_b * 0.03
    q = (1 - k) ** 2 * p0 + 2 * k * (1 - k) * p1 + k * k * p2
    return q, uni((1 - k) * eje_ab + k * eje_b)


ref = uni(np.cross(eje_ab, mano.dorso))
anillos = []
R = np.zeros((AN, SEG))
for i in range(AN):
    s = Lt * i / (AN - 1)
    c, d = centro(s)
    x = uni(ref - d * np.dot(ref, d))
    y = np.cross(d, x)
    for k in range(SEG):
        t = 2 * np.pi * k / SEG
        r = x * np.cos(t) + y * np.sin(t)
        hit = bvh.ray_cast(Vector(c + r * 0.12), Vector(-r), 0.12)
        R[i, k] = np.linalg.norm(np.array(hit[0]) - c) if hit[0] is not None else 0.04


def gauss(m, sigma, eje, modo):
    r = int(sigma * 3)
    k = np.exp(-0.5 * (np.arange(-r, r + 1) / sigma) ** 2)
    k /= k.sum()
    pad = [(0, 0), (0, 0)]
    pad[eje] = (r, r)
    q = np.pad(m, pad, mode=modo)
    return np.apply_along_axis(lambda z: np.convolve(z, k, 'valid'), eje, q)


R = gauss(gauss(R, 5, 0, 'edge'), 5, 1, 'wrap')
s = np.linspace(0, 1, AN)
holgura = 0.0055 + 0.0085 * paso(0.02, 0.25, s) + 0.003 * paso(0.5, 0.9, s)
azar = np.random.RandomState(5).normal(size=R.shape)
azar = gauss(gauss(azar, 3.2, 0, 'edge'), 3.0, 1, 'wrap')
R = R + holgura[:, None] + azar / azar.std() * 0.0011 * paso(0.02, 0.12, s)[:, None]
R[0:4] = np.maximum(R[0:4], R[4])
for i in range(AN):
    c, d = centro(Lt * i / (AN - 1))
    x = uni(ref - d * np.dot(ref, d))
    y = np.cross(d, x)
    anillos.append([tuple(c + (x * np.cos(2 * np.pi * k / SEG) + y * np.sin(2 * np.pi * k / SEG)) * R[i, k]) for k in range(SEG)])
m = loft('Manga', anillos, material('Manga', (0.2, 0.19, 0.13), 0.85), tapas=False)
mm = m.data
# UV en metros: u alrededor, v a lo largo
uv = mm.uv_layers.new(name='UVMap')
for p in mm.polygons:
    ks = [(mm.loops[l].vertex_index // SEG, mm.loops[l].vertex_index % SEG) for l in p.loop_indices]
    wrap = any(k == 0 for _, k in ks) and any(k == SEG - 1 for _, k in ks)
    for l, (i, k) in zip(p.loop_indices, ks):
        uv.data[l].uv = (((k + (SEG if (wrap and k == 0) else 0)) / SEG), i / (AN - 1))
gr = m.vertex_groups.new(name='fijo')
PIN = {0: 1, 1: 1, 2: 1, 3: 1, 4: 0.85, 5: 0.6, 6: 0.35, 7: 0.15, AN - 1: 1, AN - 2: 1}
for i, peso in PIN.items():
    for k in range(SEG):
        gr.add([i * SEG + k], peso, 'REPLACE')
col = brazo.modifiers.new('col', 'COLLISION')
brazo.collision.thickness_outer = 0.0015
brazo.collision.cloth_friction = 12
cl = m.modifiers.new('tela', 'CLOTH')
cs = cl.settings
cs.quality = 9
cs.mass = 0.25
cs.tension_stiffness = 40
cs.compression_stiffness = 40
cs.shear_stiffness = 14
cs.bending_stiffness = 4.0
cs.tension_damping = 8
cs.compression_damping = 8
cs.bending_damping = 1.0
cs.air_damping = 1.5
cs.vertex_group_mass = 'fijo'
cs.shrink_min = -0.075
cs.effector_weights.gravity = 0.35
cl.collision_settings.use_collision = True
cl.collision_settings.distance_min = 0.0015
cl.collision_settings.use_self_collision = True
cl.collision_settings.self_distance_min = 0.0016
cl.collision_settings.collision_quality = 3
sc = bpy.context.scene
sc.frame_start, sc.frame_end = 1, 60
cl.point_cache.frame_start, cl.point_cache.frame_end = 1, 60
for t in range(1, 61):
    sc.frame_set(t)
dg = bpy.context.evaluated_depsgraph_get()
sim = bpy.data.meshes.new_from_object(m.evaluated_get(dg), depsgraph=dg)
w = coords(sim)
m.modifiers.clear()
sc.frame_set(1)
pon(mm, w)
e = vecinos(mm)
w = taubin(w, e, np.ones(len(w)), 2)
pon(mm, w)
if normales(mm)[SEG * 45].dot(w[SEG * 45] - centro(Lt * 45 / (AN - 1))[0]) < 0:
    mm.flip_normals()
print('MANGA', len(mm.vertices), triangulos(m), 'desvio', np.abs(w - np.array(anillos).reshape(-1, 3)).max())
for p in mm.polygons:
    p.use_smooth = True
# puno: dobladillo de tres vueltas
bm = bmesh.new()
bm.from_mesh(mm)
bm.verts.ensure_lookup_table()
bor = [x for x in bm.edges if x.is_boundary and all(y.index < SEG for y in x.verts)]
uvl = bm.loops.layers.uv.active
for (dr, da) in ((0.0012, -0.001), (-0.0035, -0.0006), (-0.003, 0.012)):
    r = bmesh.ops.extrude_edge_only(bm, edges=bor)
    nv = [x for x in r['geom'] if isinstance(x, bmesh.types.BMVert)]
    bor = [x for x in r['geom'] if isinstance(x, bmesh.types.BMEdge) and x.is_boundary]
    for x in nv:
        c = Vector(mano.muneca) + Vector(eje_ab) * (x.co - Vector(mano.muneca)).dot(Vector(eje_ab))
        x.co = x.co + (x.co - c).normalized() * dr + Vector(eje_ab) * da
bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
bm.to_mesh(mm)
bm.free()
for p in mm.polygons:
    p.use_smooth = True
print('MANGA final', triangulos(m))
brazo.modifiers.clear()
bpy.data.objects.remove(brazo, do_unlink=True)
bpy.ops.wm.save_as_mainfile(filepath=a[2])
if len(a) > 3:
    c = (mano.dedo['corazon'][0] + mano.muneca) / 2
    for i, off in enumerate(((0.42, 0.12, 0.12), (-0.40, 0.2, 0.05), (0.10, 0.45, 0.12))):
        previa(f'{a[3]}/g{i}.jpg', tuple(c + np.array(off)), tuple(c), 50, 800, 800, 20)
    c = mano.codo * 0.4 + mano.muneca * 0.6
    previa(f'{a[3]}/g3.jpg', tuple(c + np.array((0.6, 0.35, 0.15))), tuple(c), 45, 800, 800, 20)
