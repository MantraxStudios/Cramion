# Pistola de Poly Haven (CC0) a npz en los ejes del arma (canon en Y, origen sobre el gatillo) y sus mapas sin textos.
# python -I pistola_npz.py <carpeta service_pistol> <obra> <tex>
import json
import os
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

E, O, T = sys.argv[1:4]
j = json.load(open(os.path.join(E, 'service_pistol.gltf'), encoding='utf-8'))
b = open(os.path.join(E, 'service_pistol.bin'), 'rb').read()


def acc(k):
    a = j['accessors'][k]
    v = j['bufferViews'][a['bufferView']]
    t = {5126: np.float32, 5123: np.uint16, 5125: np.uint32}[a['componentType']]
    c = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3, 'VEC4': 4}[a['type']]
    return np.frombuffer(b, t, a['count'] * c, v.get('byteOffset', 0) + a.get('byteOffset', 0)).reshape(-1, c).astype(np.float64)


C = np.array([0, 0.048, 0.061])
out = {}
for nodo, nom in (('service_pistol_pistol_a', 'Marco'), ('service_pistol_slide_a', 'Corredera'), ('service_pistol_magazine_loaded', 'CargadorP'), ('service_pistol_magazine_empty', 'CargadorPV'),
                  ('service_pistol_bullet', 'Bala'), ('service_pistol_hammer_a', 'Martillo'), ('service_pistol_trigger_a', 'GatilloP')):
    n = next(q for q in j['nodes'] if q['name'] == nodo)
    p = j['meshes'][n['mesh']]['primitives'][0]
    a = p['attributes']
    P = acc(a['POSITION'])
    if 'magazine' not in nodo and 'bullet' not in nodo:
        P = P + np.array(n.get('translation', [0, 0, 0]))
    N, UV, I = acc(a['NORMAL']), acc(a['TEXCOORD_0']), acc(p['indices']).astype(np.int64).reshape(-1, 3)
    M = np.array([[0, 0, 1], [1, 0, 0], [0, 1, 0]], float)
    out[nom + '.P'] = (P @ M.T - (C if 'magazine' not in nodo and 'bullet' not in nodo else 0)).astype(np.float32)
    out[nom + '.N'] = (N @ M.T).astype(np.float32)
    out[nom + '.UV'] = np.stack([UV[:, 0], 1 - UV[:, 1]], 1).astype(np.float32)
    out[nom + '.I'] = I
    print(nom, len(I), out[nom + '.P'].min(0).round(4), out[nom + '.P'].max(0).round(4))
np.savez(os.path.join(O, 'pistola.npz'), **out)
# Mapas: fuera los textos grabados (se copia el metal de al lado)
textos = []  # los del original son genericos (numero de serie y calibre): no hay marcas
q = {'color': 'diff', 'normal': 'nor_gl', 'orm': 'arm'}
for k, f in q.items():
    im = Image.open(os.path.join(E, 'textures', f'service_pistol_{f}_2k.jpg')).convert('RGB')
    for x0, y0, x1, y1, dx, dy in textos:
        x0, x1 = max(x0, 0), min(x1, 2048)
        y1 = min(y1, 2048)
        t = im.crop((x0 + dx, y0 + dy, x1 + dx, y1 + dy))
        m = Image.new('L', t.size, 0)
        ImageDraw.Draw(m).rectangle((6, 6, t.size[0] - 7, t.size[1] - 7), fill=255)
        im.paste(t, (x0, y0), m.filter(ImageFilter.GaussianBlur(3)))
    im.save(os.path.join(T, f'pistola_{k}.jpg'), quality=88 if k != 'normal' else 91, subsampling=0 if k == 'normal' else 2)
