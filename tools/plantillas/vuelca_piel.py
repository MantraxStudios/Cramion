# Vuelca un personaje FBX (malla con piel y esqueleto) a npz, en metros y en los ejes de Blender.
# blender -b --factory-startup -P vuelca_piel.py -- <entrada.fbx> <salida.npz>
import sys

import bpy
import numpy as np

a = sys.argv[sys.argv.index('--') + 1:]
bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.fbx(filepath=a[0])
arm = [o for o in bpy.data.objects if o.type == 'ARMATURE'][0]
out = {}
hu = [b.name for b in arm.data.bones]
pa = [hu.index(b.parent.name) if b.parent else -1 for b in arm.data.bones]
M = []
for b in arm.data.bones:
    m = np.array(arm.matrix_world @ b.matrix_local)
    m[:3, :3] /= np.linalg.norm(m[:3, :3], axis=0, keepdims=True)
    M.append(m)
out['huesos'], out['padres'], out['reposo'] = np.array(hu), np.array(pa), np.array(M)
P, N, UV, I, MI, J, W, mats = [], [], [], [], [], [], [], []
base = 0
for o in [x for x in bpy.data.objects if x.type == 'MESH']:
    me = o.data
    me.calc_loop_triangles()
    mw = np.array(o.matrix_world)
    co = np.empty(len(me.vertices) * 3, np.float32)
    me.vertices.foreach_get('co', co)
    co = co.reshape(-1, 3) @ mw[:3, :3].T + mw[:3, 3]
    nm = np.linalg.inv(mw[:3, :3]).T
    cn = np.empty(len(me.loops) * 3, np.float32)
    me.corner_normals.foreach_get('vector', cn)
    cn = cn.reshape(-1, 3) @ nm.T
    cn /= np.linalg.norm(cn, axis=1, keepdims=True)
    uv = np.empty(len(me.loops) * 2, np.float32)
    me.uv_layers[0].uv.foreach_get('vector', uv)
    uv = uv.reshape(-1, 2)
    vi = np.empty(len(me.loops), np.int32)
    me.loops.foreach_get('vertex_index', vi)
    gr = {g.index: hu.index(g.name) for g in o.vertex_groups if g.name in hu}
    j4, w4 = np.zeros((len(me.vertices), 4), np.int32), np.zeros((len(me.vertices), 4), np.float32)
    for v in me.vertices:
        q = sorted(((g.weight, gr[g.group]) for g in v.groups if g.group in gr and g.weight > 0), reverse=True)[:4]
        for k, (w, b) in enumerate(q):
            j4[v.index, k], w4[v.index, k] = b, w
    tl = np.array([t.loops[:] for t in me.loop_triangles])
    tm = np.array([t.material_index for t in me.loop_triangles])
    L = tl.reshape(-1)
    clave = np.concatenate([vi[L][:, None].astype(np.int64), np.round(uv[L] * 65536).astype(np.int64), np.round(cn[L] * 300).astype(np.int64)], 1)
    _, ini, inv = np.unique(clave, axis=0, return_index=True, return_inverse=True)
    s = L[ini]
    P.append(co[vi[s]]); N.append(cn[s]); UV.append(uv[s]); J.append(j4[vi[s]]); W.append(w4[vi[s]])
    I.append(inv.reshape(-1, 3) + base)
    base += len(ini)
    MI.append(tm + len(mats))
    mats += [m.name for m in me.materials]
    print('PIEL', o.name, 'vertices', len(ini), 'triangulos', len(tl), [m.name for m in me.materials])
for k, x in dict(P=P, N=N, UV=UV, I=I, M=MI, J=J, W=W).items():
    out[k] = np.concatenate(x)
out['mats'] = np.array(mats)
np.savez_compressed(a[1], **out)
