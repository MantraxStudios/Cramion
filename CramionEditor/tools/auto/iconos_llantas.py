# Una imagen de cada llanta para la interfaz (Cycles, en la CPU).
#   blender --background --factory-startup --python-exit-code 3 --python iconos_llantas.py -- rueda.blend <carpeta>
import math
import sys

import bpy
from mathutils import Vector

entrada, salida = sys.argv[sys.argv.index('--') + 1:]
bpy.ops.wm.open_mainfile(filepath=entrada)
esc = bpy.context.scene
for o in list(esc.objects):
    if o.type in {'LIGHT', 'CAMERA'}:
        bpy.data.objects.remove(o)
nombres = [o.name for o in esc.objects]
print('OBJETOS', nombres)


def material(nombre, color, metal, aspero):
    m = bpy.data.materials.new(nombre)
    m.use_nodes = True
    p = m.node_tree.nodes['Principled BSDF']
    p.inputs['Base Color'].default_value = (*color, 1)
    p.inputs['Metallic'].default_value = metal
    p.inputs['Roughness'].default_value = aspero
    return m


claro = material('icono_llanta', (0.80, 0.81, 0.83), 1.0, 0.24)
oscuro = material('icono_oscuro', (0.03, 0.03, 0.03), 0.0, 0.6)
for o in esc.objects:
    if o.type != 'MESH':
        continue
    m = claro if o.name.startswith('Llanta') else oscuro
    o.data.materials.clear()
    o.data.materials.append(m)
    for p in o.data.polygons:
        p.material_index = 0

# La cara buena mira a +X (el exportador da la vuelta al modelo).
cam = bpy.data.objects.new('cam', bpy.data.cameras.new('cam'))
esc.collection.objects.link(cam)
cam.data.type = 'ORTHO'
cam.data.ortho_scale = 0.79
cam.location = Vector((3, 0, 0))
cam.rotation_euler = (Vector((0, 0, 0)) - cam.location).to_track_quat('-Z', 'Y').to_euler()
esc.camera = cam
for sitio, fuerza, lado in (((2.2, 1.2, 2.2), 90, 1.8), ((2.6, -1.8, 0.4), 40, 1.6), ((2.0, -0.2, -2.0), 12, 1.6)):
    l = bpy.data.lights.new('l', 'AREA')
    l.energy, l.size = fuerza, lado
    o = bpy.data.objects.new('l', l)
    o.location = sitio
    o.rotation_euler = (-Vector(sitio)).to_track_quat('-Z', 'Y').to_euler()
    esc.collection.objects.link(o)
mundo = bpy.data.worlds.new('m')
mundo.use_nodes = True
mundo.node_tree.nodes['Background'].inputs[0].default_value = (0.55, 0.57, 0.60, 1)
mundo.node_tree.nodes['Background'].inputs[1].default_value = 0.8
esc.world = mundo
esc.render.engine = 'CYCLES'
esc.cycles.device = 'CPU'
esc.cycles.samples = 64
esc.cycles.use_denoising = True
esc.render.film_transparent = True
esc.render.resolution_x = esc.render.resolution_y = 160
esc.view_settings.view_transform = 'Standard'
esc.render.threads_mode = 'FIXED'
esc.render.threads = 6
for i, letra in enumerate('ABC'):
    for o in esc.objects:
        if o.type == 'MESH':
            o.hide_render = not (o.name == 'Llanta' + letra or o.name in ('Disco', 'Neumatico'))
    esc.render.filepath = f'{salida}/Llanta{i + 1}.png'
    bpy.ops.render.render(write_still=True)
