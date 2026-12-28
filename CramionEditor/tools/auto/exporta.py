# .blend -> .glb para el motor: el coche mira a -Z (glTF). Gira 180 grados en Z y exporta.
import bpy, sys, math, mathutils, numpy as np
argv = sys.argv[sys.argv.index('--') + 1:]; src, dst = argv[0], argv[1]
bpy.ops.wm.open_mainfile(filepath=src); R = mathutils.Matrix.Rotation(math.pi, 4, 'Z')
for o in bpy.context.scene.objects:
    if o.type != 'MESH': continue
    me = o.data; n = np.empty(len(me.loops) * 3, np.float32); me.corner_normals.foreach_get('vector', n); n = n.reshape(-1, 3) * [-1, -1, 1]
    me.transform(R); o.location = R @ o.location; me.normals_split_custom_set(n.tolist())
bpy.ops.export_scene.gltf(filepath=dst, export_format='GLB', export_yup=True, export_apply=False, export_texcoords=True, export_normals=True, export_tangents=False, export_materials='EXPORT', export_animations=False, export_cameras=False, export_lights=False, export_extras=False)
print('EXPORTADO', dst)
