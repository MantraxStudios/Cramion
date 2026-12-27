# Escritor de GLB (glTF 2.0 binario) con piel, animaciones y texturas incrustadas, solo con numpy.
# Las entradas van en los ejes de Blender (+Y delante, +Z arriba); aqui se pasan a los de glTF y el
# motor (-Z delante, +Y arriba).
import json
import struct

import numpy as np

A_GLTF = np.array([[1, 0, 0], [0, 0, 1], [0, -1, 0]], float)  # (x, y, z) -> (x, z, -y)


def cuat(R):
    """Matriz 3x3 (o lote) -> cuaternion (x, y, z, w)."""
    from scipy.spatial.transform import Rotation
    return Rotation.from_matrix(R).as_quat()


class Glb:
    def __init__(self):
        self.j = {'asset': {'version': '2.0', 'generator': 'plantillas'}, 'scene': 0, 'scenes': [{'nodes': []}], 'nodes': [], 'meshes': [],
                  'materials': [], 'textures': [], 'images': [], 'samplers': [{'magFilter': 9729, 'minFilter': 9987, 'wrapS': 10497, 'wrapT': 10497}],
                  'accessors': [], 'bufferViews': [], 'buffers': [{}]}
        self.b = bytearray()

    def _vista(self, datos, destino=None):
        while len(self.b) % 4:
            self.b.append(0)
        v = {'buffer': 0, 'byteOffset': len(self.b), 'byteLength': len(datos)}
        if destino:
            v['target'] = destino
        self.b += datos
        self.j['bufferViews'].append(v)
        return len(self.j['bufferViews']) - 1

    def _acc(self, x, tipo, destino=None, limites=False, norm=False):
        x = np.ascontiguousarray(x)
        ct = {np.dtype('float32'): 5126, np.dtype('uint32'): 5125, np.dtype('uint16'): 5123, np.dtype('uint8'): 5121}[x.dtype]
        a = {'bufferView': self._vista(x.tobytes(), destino), 'componentType': ct, 'count': len(x), 'type': tipo}
        if norm:
            a['normalized'] = True
        if limites:
            q = x.reshape(len(x), -1)
            a['min'] = [float(v) for v in q.min(0)]
            a['max'] = [float(v) for v in q.max(0)]
        self.j['accessors'].append(a)
        return len(self.j['accessors']) - 1

    def textura(self, ruta, nombre=None):
        d = open(ruta, 'rb').read()
        mime = 'image/png' if d[:4] == b'\x89PNG' else 'image/jpeg'
        self.j['images'].append({'bufferView': self._vista(d), 'mimeType': mime, 'name': nombre or ruta.replace('\\', '/').split('/')[-1].rsplit('.', 1)[0]})
        self.j['textures'].append({'sampler': 0, 'source': len(self.j['images']) - 1})
        return len(self.j['textures']) - 1

    def material(self, nombre, color=(1, 1, 1, 1), rug=1.0, metal=0.0, t_color=None, t_normal=None, t_orm=None, emision=None, t_emision=None, alfa=None, corte=0.5, doble=False, fuerza_normal=1.0, oclusion=True):
        p = {'baseColorFactor': [float(c) for c in color], 'roughnessFactor': float(rug), 'metallicFactor': float(metal)}
        m = {'name': nombre, 'pbrMetallicRoughness': p}
        if t_color is not None:
            p['baseColorTexture'] = {'index': t_color}
        if t_orm is not None:
            p['metallicRoughnessTexture'] = {'index': t_orm}
            if oclusion:
                m['occlusionTexture'] = {'index': t_orm}
        if t_normal is not None:
            m['normalTexture'] = {'index': t_normal, 'scale': fuerza_normal}
        if emision is not None:
            m['emissiveFactor'] = [float(c) for c in emision]
        if t_emision is not None:
            m['emissiveTexture'] = {'index': t_emision}
        if alfa:
            m['alphaMode'] = alfa
            if alfa == 'MASK':
                m['alphaCutoff'] = corte
        if doble:
            m['doubleSided'] = True
        self.j['materials'].append(m)
        return len(self.j['materials']) - 1

    def malla(self, nombre, partes):
        """partes: lista de dict P, N, UV, I, mat y opcionales J (n,4 uint8/16), W (n,4), C (n,4 0..1)."""
        prims = []
        for q in partes:
            P = (np.asarray(q['P'], float) @ A_GLTF.T).astype(np.float32)
            N = np.asarray(q['N'], float) @ A_GLTF.T
            N = (N / np.maximum(np.linalg.norm(N, axis=1, keepdims=True), 1e-9)).astype(np.float32)
            at = {'POSITION': self._acc(P, 'VEC3', 34962, True), 'NORMAL': self._acc(N, 'VEC3', 34962)}
            if q.get('UV') is not None:
                uv = np.asarray(q['UV'], np.float32).copy()
                uv[:, 1] = 1 - uv[:, 1]
                at['TEXCOORD_0'] = self._acc(uv, 'VEC2', 34962)
            if q.get('C') is not None:
                at['COLOR_0'] = self._acc((np.clip(np.asarray(q['C']), 0, 1) * 255 + 0.5).astype(np.uint8), 'VEC4', 34962, norm=True)
            if q.get('J') is not None:
                at['JOINTS_0'] = self._acc(np.asarray(q['J'], np.uint8), 'VEC4', 34962)
                W = np.asarray(q['W'], np.float32)
                at['WEIGHTS_0'] = self._acc((W / W.sum(1, keepdims=True)).astype(np.float32), 'VEC4', 34962)
            I = np.asarray(q['I'], np.uint32).reshape(-1)
            I = I.astype(np.uint16) if len(P) < 65535 else I
            prims.append({'attributes': at, 'indices': self._acc(I, 'SCALAR', 34963), 'material': int(q['mat'])})
        self.j['meshes'].append({'name': nombre, 'primitives': prims})
        return len(self.j['meshes']) - 1

    def nodo(self, nombre, padre=None, T=None, R=None, S=None, malla=None, piel=None):
        """T y R (3x3) en ejes de Blender, relativos al padre."""
        n = {'name': nombre}
        if T is not None:
            n['translation'] = [float(v) for v in A_GLTF @ np.asarray(T, float)]
        if R is not None:
            n['rotation'] = [float(v) for v in cuat(A_GLTF @ np.asarray(R, float) @ A_GLTF.T)]
        if S is not None:
            s = np.asarray(S, float)
            n['scale'] = [float(s[0]), float(s[2]), float(s[1])]
        if malla is not None:
            n['mesh'] = malla
        if piel is not None:
            n['skin'] = piel
        self.j['nodes'].append(n)
        i = len(self.j['nodes']) - 1
        if padre is None:
            self.j['scenes'][0]['nodes'].append(i)
        else:
            self.j['nodes'][padre].setdefault('children', []).append(i)
        return i

    def piel(self, nombre, nodos, globales):
        """globales: matrices 4x4 de reposo de cada hueso en ejes de Blender."""
        C = np.eye(4)
        C[:3, :3] = A_GLTF
        ib = np.stack([np.linalg.inv(C @ np.asarray(g, float) @ C.T) for g in globales]).astype(np.float32)
        self.j.setdefault('skins', []).append({'name': nombre, 'joints': [int(n) for n in nodos], 'inverseBindMatrices': self._acc(ib.transpose(0, 2, 1).reshape(-1, 16), 'MAT4')})
        return len(self.j['skins']) - 1

    def clip(self, nombre, tiempos, pistas):
        """pistas: {nodo: (T (n,3) o None, R (n,3,3) o None, S (n,3) o None)} en ejes de Blender y relativas al padre."""
        t = self._acc(np.asarray(tiempos, np.float32), 'SCALAR', limites=True)
        an = {'name': nombre, 'channels': [], 'samplers': []}

        t2 = None
        if len(tiempos) > 2:
            t2 = self._acc(np.asarray([tiempos[0], tiempos[-1]], np.float32), 'SCALAR', limites=True)

        def pon(nodo, que, x, tipo):
            quieto = t2 is not None and np.abs(x - x[:1]).max() < 1e-5  # pista constante: dos claves
            an['samplers'].append({'input': t2 if quieto else t, 'output': self._acc((x[[0, -1]] if quieto else x).astype(np.float32), tipo), 'interpolation': 'LINEAR'})
            an['channels'].append({'sampler': len(an['samplers']) - 1, 'target': {'node': int(nodo), 'path': que}})
        for nodo, (T, R, S) in pistas.items():
            if T is not None:
                pon(nodo, 'translation', np.asarray(T, float) @ A_GLTF.T, 'VEC3')
            if R is not None:
                q = cuat(A_GLTF @ np.asarray(R, float) @ A_GLTF.T)
                for k in range(1, len(q)):
                    if np.dot(q[k], q[k - 1]) < 0:
                        q[k] = -q[k]
                pon(nodo, 'rotation', q, 'VEC4')
            if S is not None:
                s = np.asarray(S, float)
                pon(nodo, 'scale', s[:, [0, 2, 1]], 'VEC3')
        self.j.setdefault('animations', []).append(an)

    def guarda(self, ruta):
        for k in ('materials', 'textures', 'images', 'meshes'):
            if not self.j[k]:
                del self.j[k]
        while len(self.b) % 4:
            self.b.append(0)
        self.j['buffers'][0]['byteLength'] = len(self.b)
        js = json.dumps(self.j, separators=(',', ':')).encode()
        js += b' ' * (-len(js) % 4)
        with open(ruta, 'wb') as f:
            f.write(struct.pack('<III', 0x46546C67, 2, 12 + 8 + len(js) + 8 + len(self.b)))
            f.write(struct.pack('<II', len(js), 0x4E4F534A) + js)
            f.write(struct.pack('<II', len(self.b), 0x004E4942) + bytes(self.b))
