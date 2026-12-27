# Vuelca mallas de un .blend a npz (posiciones, normales y UV por esquina, sin repetir), en los ejes de Blender.
# blender -b --factory-startup -P vuelca.py -- <entrada.blend> <salida.npz> <objeto>[:<triangulos maximos>][=<nombre>] ...
import sys

import bpy
import numpy as np

a = sys.argv[sys.argv.index('--') + 1:]
bpy.ops.wm.open_mainfile(filepath=a[0], use_scripts=False)
out = {}
for spec in a[2:]:
    spec, _, nombre = spec.partition('=')
    n, _, tope = spec.partition(':')
    nombre = nombre or n
    o = bpy.data.objects[n]
    c = o.copy()
    c.data = o.data.copy()
    bpy.context.scene.collection.objects.link(c)
    c.hide_set(False)
    m = c.modifiers.new('t', 'TRIANGULATE')
    m.keep_custom_normals = True
    if tope:
        c.data.calc_loop_triangles()
        total = len(c.data.loop_triangles)
        if total > int(tope):
            d = c.modifiers.new('d', 'DECIMATE')
            d.ratio = int(tope) / total
            d.use_collapse_triangulate = True
    dg = bpy.context.evaluated_depsgraph_get()
    me = bpy.data.meshes.new_from_object(c.evaluated_get(dg), depsgraph=dg)
    if tope:  # tras diezmar, normales por angulo
        for p in me.polygons:
            p.use_smooth = True
        me.set_sharp_from_angle(angle=0.75)
    me.transform(o.matrix_world)
    nl = len(me.loops)
    co = np.empty(len(me.vertices) * 3, np.float32)
    me.vertices.foreach_get('co', co)
    vi = np.empty(nl, np.int32)
    me.loops.foreach_get('vertex_index', vi)
    P = co.reshape(-1, 3)[vi]
    N = np.empty(nl * 3, np.float32)
    me.corner_normals.foreach_get('vector', N)
    N = N.reshape(-1, 3)
    uv = np.zeros(nl * 2, np.float32)
    if me.uv_layers:
        me.uv_layers[0].uv.foreach_get('vector', uv)
    uv = uv.reshape(-1, 2)
    mi = np.empty(len(me.polygons), np.int32)
    me.polygons.foreach_get('material_index', mi)
    mats = [m.name if m else '' for m in me.materials] or ['']
    col = None
    if me.color_attributes:
        ca = me.color_attributes[0]
        k = np.empty(len(ca.data) * 4, np.float32)
        ca.data.foreach_get('color', k)
        k = k.reshape(-1, 4)
        col = k[vi] if ca.domain == 'POINT' else k
    clave = np.concatenate([np.round(P * 1e5), np.round(N * 500), np.round(uv * 65536)] + ([np.round(col * 255)] if col is not None else []), 1).astype(np.int64)
    _, ini, inv = np.unique(clave, axis=0, return_index=True, return_inverse=True)
    out[nombre + '.P'] = P[ini]
    out[nombre + '.N'] = N[ini]
    out[nombre + '.UV'] = uv[ini]
    if col is not None:
        out[nombre + '.C'] = col[ini]
    out[nombre + '.I'] = inv.reshape(-1, 3).astype(np.uint32)
    out[nombre + '.M'] = mi
    out[nombre + '.mats'] = np.array(mats)
    print('VOLCADO', nombre, 'vertices', len(ini), 'triangulos', nl // 3, mats)
np.savez_compressed(a[1], **out)
