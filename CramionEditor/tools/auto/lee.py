# Modelo de partida: GLB (solo numeros) -> {malla: {material: (p, n, uv, t)}} en ejes del motor (x derecha, y arriba, z atras)
import json, struct, numpy as np
D = {5126: np.float32, 5125: np.uint32, 5123: np.uint16, 5121: np.uint8}; K = {'VEC3': 3, 'VEC2': 2, 'VEC4': 4, 'SCALAR': 1}; EJES = np.array([-1.0, 1.0, -1.0])      # glTF mira a +z y su izquierda es +x: medio giro en y
def lee(ruta):
    b = open(ruta, 'rb').read(); n = struct.unpack('<I', b[12:16])[0]; j = json.loads(b[20:20 + n]); B = b[28 + n:]
    def acc(i):
        a = j['accessors'][i]; v = j['bufferViews'][a['bufferView']]; o = v.get('byteOffset', 0) + a.get('byteOffset', 0); k = K[a['type']]; dt = np.dtype(D[a['componentType']]); return np.ndarray((a['count'], k), dt, B, o, (v.get('byteStride') or k * dt.itemsize, dt.itemsize)).copy()
    out = {}
    for m in j['meshes']:
        for q in m['primitives']:
            at = q['attributes']; out.setdefault(m.get('name'), {})[j['materials'][q['material']]['name']] = (acc(at['POSITION']).astype(float) * EJES, acc(at['NORMAL']).astype(float) * EJES, acc(at['TEXCOORD_0']).astype(float) if 'TEXCOORD_0' in at else None, acc(q['indices']).reshape(-1, 3).astype(np.int64))
    return j['asset'].get('copyright', ''), out
