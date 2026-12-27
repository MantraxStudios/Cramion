# Utilidades de modelado por script para Blender (5.x) de las plantillas FPS y TPS.
# Ejes de Blender: +Y hacia delante, +Z arriba, +X derecha. Al exportar a glTF
# queda -Z delante y +Y arriba, que son los del motor. Medidas en metros.
import math

import bmesh
import bpy
from mathutils import Euler, Matrix, Vector

MM = 0.001


def limpia():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def material(nombre, color=(0.5, 0.5, 0.5), rugosidad=0.5, metal=0.0):
    m = bpy.data.materials.get(nombre)
    if m is None:
        m = bpy.data.materials.new(nombre)
        m.use_nodes = True
        b = m.node_tree.nodes.get('Principled BSDF')
        b.inputs['Base Color'].default_value = (*color, 1.0)
        b.inputs['Roughness'].default_value = rugosidad
        b.inputs['Metallic'].default_value = metal
        m.diffuse_color = (*color, 1.0)
    return m


def objeto(bm, nombre, mat=None):
    me = bpy.data.meshes.new(nombre)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bm.to_mesh(me)
    bm.free()
    o = bpy.data.objects.new(nombre, me)
    bpy.context.scene.collection.objects.link(o)
    if mat is not None:
        me.materials.append(mat if not isinstance(mat, str) else material(mat))
    return o


def redondea(perfil, radio, pasos=4):
    """Redondea las esquinas de un poligono 2D. `radio`: uno para todas o una lista (0 = viva)."""
    n = len(perfil)
    rs = radio if isinstance(radio, (list, tuple)) else [radio] * n
    fuera = []
    for i in range(n):
        p = Vector(perfil[i])
        a = Vector(perfil[i - 1]) - p
        b = Vector(perfil[(i + 1) % n]) - p
        r = rs[i]
        la, lb = a.length, b.length
        if r <= 0 or la < 1e-9 or lb < 1e-9:
            fuera.append(tuple(p))
            continue
        a.normalize()
        b.normalize()
        ang = a.angle(b)
        if ang < 0.05 or ang > math.pi - 0.05:
            fuera.append(tuple(p))
            continue
        d = min(r / math.tan(ang / 2), la * 0.48, lb * 0.48)
        r = d * math.tan(ang / 2)
        c = p + (a + b).normalized() * (r / math.sin(ang / 2))
        p0, p1 = p + a * d, p + b * d
        a0 = math.atan2(p0.y - c.y, p0.x - c.x)
        a1 = math.atan2(p1.y - c.y, p1.x - c.x)
        da = a1 - a0
        while da > math.pi:
            da -= 2 * math.pi
        while da < -math.pi:
            da += 2 * math.pi
        for k in range(pasos + 1):
            t = a0 + da * k / pasos
            fuera.append((c.x + r * math.cos(t), c.y + r * math.sin(t)))
    return fuera


def _extruye(puntos0, puntos1):
    bm = bmesh.new()
    a = [bm.verts.new(p) for p in puntos0]
    b = [bm.verts.new(p) for p in puntos1]
    n = len(a)
    bm.faces.new(a)
    bm.faces.new(list(reversed(b)))
    for i in range(n):
        bm.faces.new((a[i], b[i], b[(i + 1) % n], a[(i + 1) % n]))
    return bm


def prisma_x(nombre, perfil_yz, x0, x1, mat=None):
    """Perfil lateral (y, z) extruido a lo ancho (X)."""
    return objeto(_extruye([(x0, y, z) for y, z in perfil_yz], [(x1, y, z) for y, z in perfil_yz]), nombre, mat)


def prisma_y(nombre, perfil_xz, y0, y1, mat=None, escala1=1.0, dz1=0.0):
    """Seccion (x, z) extruida a lo largo del canon (Y); escala1/dz1: la seccion del final."""
    return objeto(_extruye([(x, y0, z) for x, z in perfil_xz],
                           [(x * escala1, y1, z * escala1 + dz1) for x, z in perfil_xz]), nombre, mat)


def prisma_z(nombre, perfil_xy, z0, z1, mat=None):
    return objeto(_extruye([(x, y, z0) for x, y in perfil_xy], [(x, y, z1) for x, y in perfil_xy]), nombre, mat)


def caja(nombre, centro, medidas, mat=None, giro=(0, 0, 0)):
    cx, cy, cz = centro
    sx, sy, sz = (m / 2 for m in medidas)
    p = [(-sx, -sy), (sx, -sy), (sx, sy), (-sx, sy)]
    o = prisma_z(nombre, p, -sz, sz, mat)
    o.data.transform(Matrix.Translation((cx, cy, cz)) @ Euler([math.radians(g) for g in giro]).to_matrix().to_4x4())
    return o


def torno(nombre, perfil, mat=None, seg=32, centro=(0, 0, 0), eje='Y', tapas=True):
    """Pieza de revolucion: perfil [(radio, avance)] alrededor del eje."""
    bm = bmesh.new()
    anillos = []
    for r, t in perfil:
        ring = []
        for k in range(seg):
            a = 2 * math.pi * k / seg
            u, v = r * math.cos(a), r * math.sin(a)
            p = {'Y': (u, t, v), 'X': (t, u, v), 'Z': (u, v, t)}[eje]
            ring.append(bm.verts.new((p[0] + centro[0], p[1] + centro[1], p[2] + centro[2])))
        anillos.append(ring)
    for a, b in zip(anillos, anillos[1:]):
        for k in range(seg):
            bm.faces.new((a[k], a[(k + 1) % seg], b[(k + 1) % seg], b[k]))
    if tapas:
        if perfil[0][0] > 1e-7:
            bm.faces.new(anillos[0])
        if perfil[-1][0] > 1e-7:
            bm.faces.new(list(reversed(anillos[-1])))
    bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=1e-6)
    return objeto(bm, nombre, mat)


def superelipse(a, b, n=2.5, seg=32):
    out = []
    for k in range(seg):
        t = 2 * math.pi * k / seg
        c, s = math.cos(t), math.sin(t)
        out.append((a * math.copysign(abs(c) ** (2 / n), c), b * math.copysign(abs(s) ** (2 / n), s)))
    return out


def loft(nombre, secciones, mat=None, tapas=True, cerrado=False):
    """Piel sobre anillos de puntos 3D (todos con el mismo numero de puntos)."""
    bm = bmesh.new()
    anillos = [[bm.verts.new(p) for p in s] for s in secciones]
    n = len(anillos[0])
    pares = list(zip(anillos, anillos[1:]))
    if cerrado:
        pares.append((anillos[-1], anillos[0]))
    for a, b in pares:
        for k in range(n):
            bm.faces.new((a[k], a[(k + 1) % n], b[(k + 1) % n], b[k]))
    if tapas and not cerrado:
        bm.faces.new(anillos[0])
        bm.faces.new(list(reversed(anillos[-1])))
    return objeto(bm, nombre, mat)


def activo(o):
    for x in bpy.context.view_layer.objects.selected:
        x.select_set(False)
    o.select_set(True)
    bpy.context.view_layer.objects.active = o


def aplica(o, mod):
    activo(o)
    bpy.ops.object.modifier_apply(modifier=mod.name)


def limpia_malla(o, dist=2e-5, angulo=0.6):
    bm = bmesh.new()
    bm.from_mesh(o.data)
    bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=dist)
    bmesh.ops.dissolve_degenerate(bm, edges=bm.edges, dist=dist)
    bmesh.ops.dissolve_limit(bm, angle_limit=math.radians(angulo), verts=bm.verts, edges=bm.edges, delimit={'MATERIAL'})
    bm.to_mesh(o.data)
    bm.free()


def boole(o, otros, operacion='DIFFERENCE'):
    """Booleana exacta con una lista de piezas (se borran al acabar)."""
    if not isinstance(otros, (list, tuple)):
        otros = [otros]
    for c in otros:
        if operacion == 'DIFFERENCE' and len(o.data.materials) > 0:  # las caras del corte, del material de la pieza
            c.data.materials.clear()
            c.data.materials.append(o.data.materials[0])
        m = o.modifiers.new('b', 'BOOLEAN')
        m.operation = operacion
        m.solver = 'EXACT'
        m.object = c
        aplica(o, m)
        bpy.data.objects.remove(c, do_unlink=True)
    limpia_malla(o)
    return o


def bisel(o, ancho=0.0007, seg=2, angulo=32):
    m = o.modifiers.new('bisel', 'BEVEL')
    m.width = ancho
    m.segments = seg
    m.limit_method = 'ANGLE'
    m.angle_limit = math.radians(angulo)
    m.use_clamp_overlap = True
    m.miter_outer = 'MITER_ARC'
    aplica(o, m)
    return o


def suave(o, angulo=40, pesos=True):
    for p in o.data.polygons:
        p.use_smooth = True
    activo(o)
    bpy.ops.object.shade_smooth_by_angle(angle=math.radians(angulo))
    for m in list(o.modifiers):
        aplica(o, m)
    if pesos:
        m = o.modifiers.new('pesos', 'WEIGHTED_NORMAL')
        m.keep_sharp = True
        m.weight = 80
        aplica(o, m)
    return o


def junta(objs, nombre):
    objs = [o for o in objs if o is not None]
    for x in list(bpy.context.view_layer.objects.selected):
        x.select_set(False)
    for o in objs:
        o.select_set(True)
    bpy.context.view_layer.objects.active = objs[0]
    if len(objs) > 1:
        bpy.ops.object.join()
    o = bpy.context.view_layer.objects.active
    o.name = nombre
    o.data.name = nombre
    return o


def espejo_x(o, nombre=None):
    c = o.copy()
    c.data = o.data.copy()
    bpy.context.scene.collection.objects.link(c)
    c.data.transform(Matrix.Scale(-1, 4, (1, 0, 0)))
    c.data.flip_normals()
    if nombre:
        c.name = nombre
    return c


def mueve(o, d):
    o.data.transform(Matrix.Translation(d))
    return o


def gira(o, grados, eje, centro=(0, 0, 0)):
    c = Vector(centro)
    o.data.transform(Matrix.Translation(c) @ Matrix.Rotation(math.radians(grados), 4, eje) @ Matrix.Translation(-c))
    return o


def picatinny(nombre, y0, y1, z, mat, ancho=21.2 * MM, abajo=False):
    """Rail de 1913: base continua y dientes cada 10 mm. z: cara inferior de la base."""
    s = -1 if abajo else 1
    base = [(-7.6, 0), (-7.6, 2.4), (-10.6, 5.2), (-10.6, 5.7), (10.6, 5.7), (10.6, 5.2), (7.6, 2.4), (7.6, 0)]
    diente = [(-10.6, 5.7), (-10.6, 6.6), (-7.9, 9.3), (7.9, 9.3), (10.6, 6.6), (10.6, 5.7)]
    k = ancho / (21.2 * MM) * MM
    piezas = [prisma_y(nombre, [(x * k, s * h * MM + z) for x, h in base], y0, y1, mat)]
    paso, hueco = 10.0 * MM, 5.2 * MM
    n = int((y1 - y0 + hueco) / paso)
    inicio = y0 + ((y1 - y0) - (n * paso - hueco)) / 2
    for i in range(n):
        a = inicio + i * paso
        piezas.append(prisma_y(nombre, [(x * k, s * h * MM + z) for x, h in diente], a, a + paso - hueco, mat))
    o = junta(piezas, nombre)
    bisel(o, 0.00035, 1)
    return o


def triangulos(o):
    o.data.calc_loop_triangles()
    return len(o.data.loop_triangles)


# --- Render de prueba (Cycles por CPU: no usa la grafica) ---
def previa(salida, camara, mira, lente=50, w=960, h=540, muestras=24, fondo=(0.35, 0.36, 0.38), sol=3.0, orto=None, area=True, clip=0.001):
    s = bpy.context.scene
    s.render.engine = 'CYCLES'
    s.cycles.device = 'CPU'
    s.cycles.samples = muestras
    s.cycles.use_denoising = True
    s.render.resolution_x, s.render.resolution_y = w, h
    s.render.image_settings.file_format = 'JPEG'
    s.render.image_settings.quality = 88
    s.render.filepath = salida
    s.render.threads_mode = 'FIXED'
    s.render.threads = 8
    s.view_settings.view_transform = 'AgX'
    if s.world is None:
        s.world = bpy.data.worlds.new('w')
    s.world.use_nodes = True
    bg = s.world.node_tree.nodes.get('Background')
    if bg is not None:
        bg.inputs[0].default_value = (*fondo, 1)
        bg.inputs[1].default_value = 0.9
    for n in ('_cam', '_sol', '_a1', '_a2'):
        o = bpy.data.objects.get(n)
        if o:
            bpy.data.objects.remove(o, do_unlink=True)
    cam = bpy.data.objects.new('_cam', bpy.data.cameras.new('_cam'))
    s.collection.objects.link(cam)
    cam.location = camara
    cam.rotation_euler = (Vector(mira) - Vector(camara)).to_track_quat('-Z', 'Y').to_euler()
    cam.data.lens = lente
    cam.data.clip_start = clip
    if orto:
        cam.data.type = 'ORTHO'
        cam.data.ortho_scale = orto
    s.camera = cam
    l = bpy.data.objects.new('_sol', bpy.data.lights.new('_sol', 'SUN'))
    l.data.energy = sol
    l.data.angle = 0.1
    l.rotation_euler = (math.radians(48), math.radians(-18), math.radians(35))
    s.collection.objects.link(l)
    if area:
        d = (Vector(camara) - Vector(mira)).length
        for n, off, e in (('_a1', (-1.2, 0.3, 1.0), 14), ('_a2', (1.4, 1.2, 0.4), 9)):
            a = bpy.data.objects.new(n, bpy.data.lights.new(n, 'AREA'))
            a.data.energy = e * d * d
            a.data.size = d * 0.7
            a.location = Vector(mira) + Vector(off) * d
            a.rotation_euler = (Vector(mira) - a.location).to_track_quat('-Z', 'Y').to_euler()
            s.collection.objects.link(a)
    bpy.ops.render.render(write_still=True)
    for n in ('_cam', '_sol', '_a1', '_a2'):
        o = bpy.data.objects.get(n)
        if o:
            bpy.data.objects.remove(o, do_unlink=True)
