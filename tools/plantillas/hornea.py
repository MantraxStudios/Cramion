# Hornea las mascaras con las que se componen las texturas de un modelo (ver texturas.py).
# blender -b --factory-startup -P hornea.py -- <entrada.blend> <salida.blend> <carpeta de mascaras> <lado> [objeto ...]
# Todas las piezas comparten un atlas: posicion, normal, material (id), oclusion y bordes.
# Con --conserva no se toca el UV que ya traigan; --oclusion <m> y --canto <m> cambian los radios.
import os
import sys

import bpy
import numpy as np

args = sys.argv[sys.argv.index('--') + 1:]
entrada, salida, carpeta, lado = args[0], args[1], args[2], int(args[3])
elegidos = []
conserva, r_ao, r_canto = False, 0.035, 0.0035
resto = args[4:]
while resto:
    x = resto.pop(0)
    if x == '--conserva':
        conserva = True
    elif x == '--oclusion':
        r_ao = float(resto.pop(0))
    elif x == '--canto':
        r_canto = float(resto.pop(0))
    else:
        elegidos.append(x)
os.makedirs(carpeta, exist_ok=True)
bpy.ops.wm.open_mainfile(filepath=entrada, use_scripts=False)
objs = [o for o in bpy.data.objects if o.type == 'MESH' and (not elegidos or o.name in elegidos)]
vl = bpy.context.view_layer
for o in vl.objects:
    o.select_set(False)
for o in objs:
    o.hide_render = False
    o.hide_set(False)
    if not o.data.uv_layers:
        o.data.uv_layers.new(name='UVMap')
    o.select_set(True)
vl.objects.active = objs[0]
if not conserva:
    bpy.ops.object.mode_set(mode='EDIT')
    bpy.ops.mesh.select_all(action='SELECT')
    bpy.ops.uv.smart_project(angle_limit=1.13, island_margin=0.0, area_weight=0.0, correct_aspect=True, scale_to_bounds=False)
    bpy.ops.uv.select_all(action='SELECT')
    bpy.ops.uv.average_islands_scale()
    bpy.ops.uv.pack_islands(rotate=True, rotate_method='ANY', scale=True, margin_method='FRACTION', margin=2.5 / lado, shape_method='CONCAVE')
    bpy.ops.object.mode_set(mode='OBJECT')

s = bpy.context.scene
s.render.engine = 'CYCLES'
s.cycles.device = 'CPU'
s.cycles.use_denoising = False
s.render.threads_mode = 'FIXED'
s.render.threads = 10
s.render.bake.margin = 6
s.render.bake.use_clear = True

mats = sorted({m.name for o in objs for m in o.data.materials if m})
print('MATERIALES', mats)
img = bpy.data.images.new('horno', lado, lado, alpha=True, float_buffer=True)
img.colorspace_settings.name = 'Non-Color'


def prepara(que):
    for i, n in enumerate(mats):
        m = bpy.data.materials[n]
        m.use_nodes = True
        t = m.node_tree
        for x in list(t.nodes):
            t.nodes.remove(x)
        out = t.nodes.new('ShaderNodeOutputMaterial')
        em = t.nodes.new('ShaderNodeEmission')
        t.links.new(em.outputs[0], out.inputs[0])
        tx = t.nodes.new('ShaderNodeTexImage')
        tx.image = img
        t.nodes.active = tx
        c = em.inputs[0]
        if que == 'id':
            c.default_value = ((i + 1) / 16.0, 1.0, 0.0, 1)
        elif que == 'pos':
            g = t.nodes.new('ShaderNodeNewGeometry')
            t.links.new(g.outputs['Position'], c)
        elif que == 'nor':
            g = t.nodes.new('ShaderNodeNewGeometry')
            t.links.new(g.outputs['Normal'], c)
        elif que == 'ao':
            a = t.nodes.new('ShaderNodeAmbientOcclusion')
            a.samples = 1
            a.inputs['Distance'].default_value = r_ao
            t.links.new(a.outputs['AO'], c)
        elif que == 'borde':
            b = t.nodes.new('ShaderNodeBevel')
            b.samples = 4
            b.inputs['Radius'].default_value = 0.0018
            g = t.nodes.new('ShaderNodeNewGeometry')
            sub = t.nodes.new('ShaderNodeVectorMath')
            sub.operation = 'DOT_PRODUCT'
            t.links.new(b.outputs[0], sub.inputs[0])
            t.links.new(g.outputs['Normal'], sub.inputs[1])
            # convexo o concavo: la normal suavizada se aparta hacia fuera en los cantos
            t.links.new(sub.outputs['Value'], c)
        elif que == 'curva':
            # Convexidad: oclusion por dentro (0 = canto vivo, 1 = plano o concavo).
            a = t.nodes.new('ShaderNodeAmbientOcclusion')
            a.samples = 1
            a.inside = True
            a.inputs['Distance'].default_value = r_canto
            t.links.new(a.outputs['AO'], c)


muestras = {'id': 1, 'pos': 1, 'nor': 1, 'ao': 24, 'curva': 24, 'borde': 6}
for que in ('id', 'pos', 'nor', 'curva', 'ao', 'borde'):
    prepara(que)
    s.cycles.samples = muestras[que]
    s.cycles.use_adaptive_sampling = False
    primero = True
    for o in objs:
        for x in vl.objects:
            x.select_set(False)
        o.select_set(True)
        vl.objects.active = o
        s.render.bake.use_clear = primero
        bpy.ops.object.bake(type='EMIT', margin=6, use_clear=primero)
        primero = False
    px = np.empty(lado * lado * 4, dtype=np.float32)
    img.pixels.foreach_get(px)
    px = px.reshape(lado, lado, 4)[::-1]  # fila 0 = arriba, como en un PNG
    if que in ('pos', 'nor'):
        np.save(os.path.join(carpeta, que + '.npy'), px[:, :, :3])
    elif que == 'id':
        a = np.where(px[:, :, 1] > 0.5, np.rint(px[:, :, 0] * 16), 0).astype(np.uint8)
        np.save(os.path.join(carpeta, 'id.npy'), a)
    else:
        np.save(os.path.join(carpeta, que + '.npy'), px[:, :, 0].astype(np.float16))
    print('HORNEADO', que)
with open(os.path.join(carpeta, 'materiales.txt'), 'w') as f:
    f.write('\n'.join(mats))
# Densidad: pixeles por metro del atlas (para el relieve).
tot3 = tot2 = 0.0
for o in objs:
    uv = np.empty(len(o.data.loops) * 2, dtype=np.float32)
    o.data.uv_layers[0].data.foreach_get('uv', uv)
    uv = uv.reshape(-1, 2)
    o.data.calc_loop_triangles()
    tri = np.array([t.loops[:] for t in o.data.loop_triangles])
    ar = np.array([t.area for t in o.data.loop_triangles])
    a, b, c = uv[tri[:, 0]], uv[tri[:, 1]], uv[tri[:, 2]]
    tot2 += float(np.abs((b[:, 0] - a[:, 0]) * (c[:, 1] - a[:, 1]) - (b[:, 1] - a[:, 1]) * (c[:, 0] - a[:, 0])).sum() * 0.5)
    tot3 += float(ar.sum())
dens = lado * (tot2 / tot3) ** 0.5
with open(os.path.join(carpeta, 'densidad.txt'), 'w') as f:
    f.write(str(dens))
print('DENSIDAD', dens, 'px/m; atlas ocupado', tot2)
bpy.ops.wm.save_as_mainfile(filepath=salida)
