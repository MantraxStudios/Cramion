# Objetos de Poly Haven (CC0) a GLB ligeros: dos pasos.
#   python -I props.py texturas <carpeta ph> <salida> [id...]        (recomprime los mapas)
#   blender -b --factory-startup -noaudio -P props.py -- mallas <carpeta ph> <salida> [id...]
# Ejes de Blender en las mallas; un GLB por objeto o por grupo de nodos, apoyado en el suelo y centrado.
import json
import os
import sys

# id: (triangulos maximos, lado de textura, {salida: [trozos del nombre de los nodos]} o None = todo junto, opciones)
P = {
    'Barrel_01': (2700, 1024, None), 'Barrel_02': (2700, 1024, None), 'barrel_03': (1500, 1024, None), 'ammo_box': (4400, 1024, None),
    'bench_vice_01': (2900, 1024, None), 'cardboard_box_01': (1800, 1024, None), 'cement_bag': (900, 1024, None), 'classic_laptop': (6000, 1024, None),
    'concrete_road_barrier': (3500, 1024, None), 'concrete_road_barrier_02': (3500, 1024, None), 'covered_car': (12600, 2048, None), 'drill_press_01': (9000, 1024, None),
    'exterior_aircon_unit': (7000, 1024, {'exterior_aircon_unit': ['=exterior_aircon_unit']}), 'flood_lights': (14000, 1024, {'flood_lights': ['tripod', 'floor_double_a']}),
    'hand_truck': (5000, 1024, None), 'hanging_industrial_lamp': (4500, 1024, None), 'industrial_caged_sconce': (5000, 1024, {'industrial_caged_sconce': ['_a', '_light', '_mount']}),
    'industrial_pastic_container': (3600, 1024, {'industrial_pastic_container': ['=industrial_pastic_container', '_lid_a']}), 'industrial_storage_cart': (6500, 1024, None),
    'korean_fire_extinguisher_01': (4500, 1024, None), 'ladder_sectioned_01': (7000, 1024, None),
    'large_iron_gate': (16000, 1024, {'gate_marco': ['=large_iron_gate'], 'gate_izq': ['_left_door'], 'gate_der': ['_right_door', '_bolt']}, 'sin_centrar'),
    'medical_box': (3700, 1024, None), 'metal_jerrycan_green': (4000, 1024, None), 'metal_office_desk': (5000, 1024, None), 'metal_tool_chest': (5500, 1024, None),
    'metal_trash_can': (5000, 1024, {'metal_trash_can': ['_rust']}), 'mounted_fluorescent_lights': (3500, 1024, {'mounted_fluorescent_lights': ['_a']}), 'old_military_compressor': (11000, 1024, None),
    'old_military_crate': (5200, 1024, {'old_military_crate': ['_a']}), 'old_tyre': (2900, 1024, None),
    'overhead_crane': (24000, 1024, {'crane_railes': ['_rails'], 'crane_puente': ['=overhead_crane'], 'crane_carro': ['_winch']}, 'sin_centrar'), 'plastic_crate_01': (4000, 1024, None),
    'portable_generator': (10000, 1024, None), 'power_box_01': (4500, 1024, None), 'propane_tank': (3500, 1024, None), 'rollershutter_door': (1200, 1024, {'rollershutter_door': ['=rollershutter_door']}),
    'rollershutter_window_01': (1200, 1024, {'rollershutter_window_01': ['=rollershutter_window_01']}), 'rusted_wheel_rim_01': (3000, 1024, None), 'security_camera_01': (4000, 1024, None),
    'security_light': (3500, 1024, None), 'shrub_03': (8300, 1024, {'shrub_a': ['_a'], 'shrub_b': ['_b'], 'shrub_c': ['_c'], 'shrub_d': ['_d']}), 'steel_frame_shelves_03': (8400, 1024, None),
    'street_lamp_01': (7000, 1024, None), 'tool_cart': (8500, 1024, None), 'trashbag': (3000, 1024, None), 'utility_box_01': (4400, 1024, None), 'utility_box_02': (5000, 1024, None),
    'vintage_radio_transceiver': (9000, 1024, None), 'weed_plant_02': (11200, 1024, {'weed_a': ['_a_'], 'weed_b': ['_b_'], 'weed_c': ['_c_'], 'weed_d': ['_d_'], 'weed_e': ['_e_']}),
    'wooden_crate_01': (4000, 1024, None), 'wooden_crate_02': (4000, 1024, None), 'wooden_military_crate': (6000, 1024, None), 'worn_metal_rack': (4500, 1024, None),
    'modular_fire_escape': (11400, 1024, None), 'modular_industrial_pipes_01': (12400, 1024, {f'tubo_{k}': [f'_pipe0{k}'] for k in range(1, 9)}),
    'modular_airduct_rectangular_01': (45000, 1024, {'ducto_recto': ['_tripple_01'], 'ducto_codo': ['_bend_01'], 'ducto_esquina': ['_corner_01']}),
    'modular_chainlink_fence': (89000, 1024, None, 'nodos'),
}


def gltf(E, i):
    return json.load(open(os.path.join(E, i, i + '.gltf'), encoding='utf-8'))


def texturas(E, S, ids):
    from PIL import Image
    os.makedirs(S, exist_ok=True)
    for i in ids:
        lado = P[i][1]
        j = gltf(E, i)
        d = {}
        tot = 0
        for m in j['materials']:
            p = m.get('pbrMetallicRoughness', {})
            im = lambda t: os.path.join(E, i, j['images'][j['textures'][t['index']]['source']]['uri'].replace('%20', ' '))  # noqa: E731
            q = {'alfa': m.get('alphaMode', 'OPAQUE'), 'corte': m.get('alphaCutoff', 0.5), 'doble': m.get('doubleSided', False), 'color': p.get('baseColorFactor', [1, 1, 1, 1]),
                 'rug': p.get('roughnessFactor', 1), 'metal': p.get('metallicFactor', 1), 'emision': m.get('emissiveFactor'), 'ext': list(m.get('extensions', {}))}
            for k, t, l, c in (('t_color', p.get('baseColorTexture'), lado, 84), ('t_normal', m.get('normalTexture'), lado, 88), ('t_orm', p.get('metallicRoughnessTexture'), lado // 2, 82), ('t_emision', m.get('emissiveTexture'), lado // 2, 84)):
                if t is None:
                    continue
                a = Image.open(im(t))
                transp = k == 't_color' and q['alfa'] != 'OPAQUE' and a.mode in ('RGBA', 'LA', 'P')
                a = a.convert('RGBA' if transp else 'RGB')
                if max(a.size) > l:
                    a = a.resize((l, l * a.size[1] // a.size[0]), Image.LANCZOS)
                f = os.path.join(S, f"{i}_{m['name']}_{k[2:]}." + ('png' if transp else 'jpg'))
                if transp:
                    a.save(f, optimize=True)
                else:
                    a.save(f, quality=c, subsampling=0 if k == 't_normal' else 2)
                q[k] = f
                tot += os.path.getsize(f)
            d[m['name']] = q
        json.dump(d, open(os.path.join(S, i + '.json'), 'w'), indent=1)
        print(i, tot // 1024, 'KB', {n: q['alfa'] for n, q in d.items() if q['alfa'] != 'OPAQUE'})


def mallas(E, S, ids):
    import bpy
    import numpy as np
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    from glb import Glb
    for i in ids:
        q = P[i]
        op = q[3] if len(q) > 3 else ''
        bpy.ops.wm.read_factory_settings(use_empty=True)
        bpy.ops.import_scene.gltf(filepath=os.path.join(E, i, i + '.gltf'))
        obs = [o for o in bpy.context.scene.objects if o.type == 'MESH']
        mats = json.load(open(os.path.join(S, i + '.json')))
        if op == 'nodos':
            grupos = {i + '__' + o.name: [o] for o in obs}
        elif q[2] is None:
            grupos = {i: obs}
        else:
            ok = lambda o, t: (o.name == t[1:] if t[0] == '=' else t in o.name[len(i):] or t in o.name and not o.name.startswith(i))  # noqa: E731
            grupos = {n: [o for o in obs if any(ok(o, t) for t in ts)] for n, ts in q[2].items()}
        total = sum(len(o.data.loop_triangles) or (o.data.calc_loop_triangles() or len(o.data.loop_triangles)) for g in grupos.values() for o in g)
        for n, g in grupos.items():
            if not g:
                print('VACIO', i, n, [o.name for o in obs][:12])
                continue
            Ps, Ns, Us, Is, Ms, nom = [], [], [], [], [], []
            base = 0
            dg = bpy.context.evaluated_depsgraph_get()
            for o in g:
                o.data.calc_loop_triangles()
                nt = len(o.data.loop_triangles)
                k = q[0] / max(total, 1)
                if k < 0.98 and nt > 300:
                    md = o.modifiers.new('d', 'DECIMATE')
                    md.ratio = k
                    md.use_collapse_triangulate = True
                    dg = bpy.context.evaluated_depsgraph_get()
                e = o.evaluated_get(dg)
                me = e.to_mesh()
                me.calc_loop_triangles()
                T = len(me.loop_triangles)
                V = np.empty(len(me.vertices) * 3)
                me.vertices.foreach_get('co', V)
                V = V.reshape(-1, 3)
                M = np.array(o.matrix_world)
                V = V @ M[:3, :3].T + M[:3, 3]
                li = np.empty(T * 3, np.int64)
                me.loop_triangles.foreach_get('loops', li)
                vi = np.empty(T * 3, np.int64)
                me.loop_triangles.foreach_get('vertices', vi)
                nn = np.empty(len(me.loops) * 3)
                me.corner_normals.foreach_get('vector', nn)
                nn = nn.reshape(-1, 3) @ np.linalg.inv(M[:3, :3])
                uv = np.zeros(len(me.loops) * 2)
                if me.uv_layers:
                    me.uv_layers.active.uv.foreach_get('vector', uv)
                uv = uv.reshape(-1, 2)
                mi = np.empty(T, np.int64)
                me.loop_triangles.foreach_get('material_index', mi)
                if np.linalg.det(M[:3, :3]) < 0:
                    li = li.reshape(-1, 3)[:, ::-1].ravel()
                    vi = vi.reshape(-1, 3)[:, ::-1].ravel()
                cl = np.concatenate([V[vi] * 1e4, nn[li] * 200, uv[li] * 2e4], 1).round().astype(np.int64)
                _, un, inv = np.unique(cl, axis=0, return_index=True, return_inverse=True)
                Ps.append(V[vi][un])
                Ns.append(nn[li][un])
                Us.append(uv[li][un])
                Is.append(inv.reshape(-1, 3) + base)
                Ms.append(np.array([(nom.index(x) if x in nom else (nom.append(x) or len(nom) - 1)) for x in [(s.material.name if s.material else '') for s in o.material_slots] or ['']])[mi])
                base += len(un)
                e.to_mesh_clear()
            PP, NN, UU, II, MM = (np.concatenate(x) for x in (Ps, Ns, Us, Is, Ms))
            if op != 'sin_centrar':
                lo, hi = PP.min(0), PP.max(0)
                PP = PP - np.array([(lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, lo[2]])
            gl = Glb()
            idm = []
            for x in nom:
                m = mats.get(x.split('.')[0]) or mats.get(x) or {}
                t = {k: (gl.textura(m[k]) if k in m else None) for k in ('t_color', 't_normal', 't_orm', 't_emision')}
                idm.append(gl.material(x, m.get('color', (1, 1, 1, 1)), m.get('rug', 1), m.get('metal', 1), t['t_color'], t['t_normal'], t['t_orm'], m.get('emision'), t['t_emision'],
                                       None if m.get('alfa', 'OPAQUE') == 'OPAQUE' else m['alfa'], m.get('corte', 0.5), bool(m.get('doble')) and m.get('alfa', 'OPAQUE') != 'OPAQUE'))
            partes = []
            for k in range(len(nom)):
                t = II[MM == k]
                if len(t):
                    u, inv = np.unique(t, return_inverse=True)
                    partes.append(dict(P=PP[u], N=NN[u], UV=UU[u], I=inv.reshape(-1, 3), mat=idm[k]))
            gl.nodo(n, malla=gl.malla(n, partes))
            f = os.path.join(S, n + '.glb')
            gl.guarda(f)
            print('PROP', n, len(II), 'triangulos', os.path.getsize(f) // 1024, 'KB', 'caja', PP.min(0).round(3).tolist(), PP.max(0).round(3).tolist(), flush=True)


a = sys.argv[sys.argv.index('--') + 1:] if '--' in sys.argv else sys.argv[1:]
(texturas if a[0] == 'texturas' else mallas)(a[1], a[2], a[3:] or list(P))
