# Brazos en primera persona, paso 1: del cuerpo CC0 de Blender Studio saca la mano y el antebrazo
# derechos, los pone mirando a +Y y halla las articulaciones por los "face sets" de los dedos.
# blender -b --factory-startup -P brazos1.py -- <human_base_meshes_bundle.blend> <salida.blend> <joints.json>
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import numpy as np  # noqa: E402

from modelado import *  # noqa: E402,F403

a = sys.argv[sys.argv.index('--') + 1:]
bpy.ops.wm.open_mainfile(filepath=a[0], use_scripts=False)
b = bpy.data.objects['GEO-body_male_realistic']
for m in b.modifiers:
    m.levels = 2
    m.render_levels = 2
dg = bpy.context.evaluated_depsgraph_get()
me = bpy.data.meshes.new_from_object(b.evaluated_get(dg), depsgraph=dg)
n = len(me.vertices)
v = np.empty(n * 3, np.float64)
me.vertices.foreach_get('co', v)
v = v.reshape(-1, 3)
M = np.array(b.matrix_world)
v = v @ M[:3, :3].T + M[:3, 3]
v[:, 0] -= (v[:, 0].min() + v[:, 0].max()) / 2
v = v * np.array([-1, -1, 1.0])  # media vuelta: el derecho queda en +X mirando a +Y
fs = np.empty(len(me.polygons), np.int32)
me.attributes['.sculpt_face_set'].data.foreach_get('value', fs)
caras = [tuple(p.vertices) for p in me.polygons]
DEDOS = {'pulgar': (84, 85, 86, 87), 'indice': (88, 89, 90, 91), 'corazon': (92, 93, 94, 95), 'anular': (96, 97, 98, 99), 'menique': (100, 101, 102, 103)}
hacia = {}
for i, c in enumerate(caras):
    for k in c:
        hacia.setdefault(k, set()).add(int(fs[i]))
# El cuerpo tiene los dos brazos: solo el de +X.
der = v[:, 0] > 0


def borde(s0, s1):
    q = [k for k, s in hacia.items() if s0 in s and s1 in s and der[k]]
    return v[q].mean(0), v[q]


J = {}
for d, (s1, s2, s3, s4) in DEDOS.items():
    base, _ = borde(10, s1)
    med, _ = borde(s1, s2)
    dis, _ = borde(s2, s3)
    q = [k for k, s in hacia.items() if (s3 in s or s4 in s) and der[k]]
    eje = (dis - med) / np.linalg.norm(dis - med)
    t = (v[q] - dis) @ eje
    punta = dis + eje * t.max()
    # centro de la punta: media de los ultimos milimetros
    cerca = v[q][t > t.max() - 0.006].mean(0)
    punta = cerca + eje * 0.002
    J[d] = [base.tolist(), med.tolist(), dis.tolist(), punta.tolist()]
muneca, anillo = borde(10, 11)
J['muneca'] = muneca.tolist()
# Resto del brazo: caras de los juegos vecinos del antebrazo
otros = sorted({int(x) for k, s in hacia.items() if 11 in s and der[k] for x in s} - {10, 11})
print('JUEGOS junto al antebrazo', otros)
codo = np.mean([borde(11, o)[0] for o in otros], 0) if otros else muneca + np.array([-0.08, -0.07, 0.24])
J['codo'] = codo.tolist()
print('MUNECA', muneca.round(4), 'CODO', codo.round(4), 'LARGO', np.linalg.norm(codo - muneca))
for d in DEDOS:
    p = np.array(J[d])
    print('DEDO', d, p.round(4).tolist(), 'tramos mm', (np.linalg.norm(np.diff(p, axis=0), axis=1) * 1000).round(1))
# Malla: mano entera y el brazo hasta 12 cm por encima del codo
guarda_sets = {10, 11} | {s for t in DEDOS.values() for s in t}
eje_ab = (codo - muneca) / np.linalg.norm(codo - muneca)
sel = [i for i, c in enumerate(caras) if all(der[k] for k in c) and (fs[i] in guarda_sets or (np.dot(v[list(c)].mean(0) - codo, eje_ab) < 0.16 and v[list(c)].mean(0)[0] > 0.2 and np.dot(v[list(c)].mean(0) - codo, eje_ab) > -0.12))]
usados = sorted({k for i in sel for k in caras[i]})
nuevo = {k: j for j, k in enumerate(usados)}
me2 = bpy.data.meshes.new('Brazo')
me2.from_pydata([v[k] for k in usados], [], [tuple(nuevo[k] for k in caras[i]) for i in sel])
at = me2.attributes.new('juego', 'INT', 'FACE')
at.data.foreach_set('value', fs[sel])
me2.update()
bpy.ops.wm.read_factory_settings(use_empty=True) if False else None
s = bpy.data.scenes.new('w')
bpy.context.window.scene = s
o = bpy.data.objects.new('Brazo', me2)
s.collection.objects.link(o)
print('MALLA', len(me2.vertices), len(me2.polygons))
for p in me2.polygons:
    p.use_smooth = True
me2.materials.append(material('piel', (0.6, 0.45, 0.38), 0.45))
json.dump(J, open(a[2], 'w'), indent=1)
bpy.data.libraries.write(a[1], {o})
c = (np.array(J['corazon'][0]) + muneca) / 2
if len(a) > 3:
    for i, off in enumerate(((0.5, 0.1, 0.1), (-0.45, 0.2, 0.05), (0.05, -0.55, 0.3))):
        previa(f'{a[3]}/b{i}.jpg', tuple(c + np.array(off)), tuple(c), 50, 700, 800, 20)
