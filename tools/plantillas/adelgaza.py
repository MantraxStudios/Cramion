"""Adelgaza un GLB antes de la cocina: junta las imagenes repetidas, limita su lado y las guarda en JPEG a una calidad dada.

    python -I adelgaza.py <de.glb> <a.glb> <lado maximo> [calidad] [aclara]

`aclara` multiplica el color base (una lona negra que se comia la luz). Sin tocar la geometria ni las animaciones."""
import hashlib
import io
import json
import struct
import sys

from PIL import Image, ImageEnhance


def lee(ruta):
    d = open(ruta, 'rb').read()
    n = struct.unpack('<I', d[12:16])[0]
    j = json.loads(d[20:20 + n])
    p = 20 + n
    m = struct.unpack('<I', d[p:p + 4])[0]
    return j, d[p + 8:p + 8 + m]


def escribe(ruta, j, b):
    t = json.dumps(j, separators=(',', ':')).encode()
    t += b' ' * (-len(t) % 4)
    b += b'\0' * (-len(b) % 4)
    with open(ruta, 'wb') as f:
        f.write(b'glTF' + struct.pack('<II', 2, 28 + len(t) + len(b)))
        f.write(struct.pack('<I', len(t)) + b'JSON' + t + struct.pack('<I', len(b)) + b'BIN\0' + b)


def adelgaza(de, a, lado, calidad=84, aclara=1.0):
    j, b = lee(de)
    vistas = j['bufferViews']
    colores = {j['textures'][m['pbrMetallicRoughness']['baseColorTexture']['index']]['source'] for m in j.get('materials', []) if 'baseColorTexture' in m.get('pbrMetallicRoughness', {})}
    nuevas, vistos, cambia = [], {}, {}
    trozos = {}
    for i, im in enumerate(j.get('images', [])):
        v = vistas[im['bufferView']]
        datos = b[v.get('byteOffset', 0):v.get('byteOffset', 0) + v['byteLength']]
        h = hashlib.sha1(datos).hexdigest()
        if h in vistos:
            cambia[i] = vistos[h]
            continue
        cambia[i] = vistos[h] = len(nuevas)
        q = Image.open(io.BytesIO(datos))
        q.load()
        alfa = q.mode in ('RGBA', 'LA') and q.getchannel('A').getextrema()[0] < 250
        k = min(1.0, lado / max(q.size))
        q = q.convert('RGBA' if alfa else 'RGB')
        if k < 1.0:
            q = q.resize((max(1, round(q.width * k)), max(1, round(q.height * k))), Image.LANCZOS)
        if aclara != 1.0 and i in colores:
            q = ImageEnhance.Brightness(q).enhance(aclara)
        f = io.BytesIO()
        if alfa:
            q.save(f, 'PNG', optimize=True)
        else:
            q.save(f, 'JPEG', quality=calidad, subsampling=0, optimize=True)
        f = f.getvalue()
        if len(f) > len(datos) and k == 1.0 and (aclara == 1.0 or i not in colores):
            f = datos
        im = dict(im, mimeType='image/png' if f[:4] == b'\x89PNG' else 'image/jpeg')
        trozos[im['bufferView']] = f
        nuevas.append(im)
    fuera = {im['bufferView'] for im in j.get('images', [])} - set(trozos)
    j['images'] = nuevas
    for t in j.get('textures', []):
        t['source'] = cambia[t['source']]
    # Las texturas que ahora son iguales, una sola.
    unicas, sale = [], {}
    for i, t in enumerate(j.get('textures', [])):
        c = json.dumps({k: v for k, v in t.items() if k != 'name'}, sort_keys=True)
        igual = [n for n, u in enumerate(unicas) if json.dumps({k: v for k, v in u.items() if k != 'name'}, sort_keys=True) == c]
        sale[i] = igual[0] if igual else len(unicas)
        if not igual:
            unicas.append(t)

    def recorre(x):
        if isinstance(x, dict):
            for k, v in x.items():
                if k.endswith('Texture') and isinstance(v, dict) and 'index' in v:
                    v['index'] = sale[v['index']]
                recorre(v)
        elif isinstance(x, list):
            for v in x:
                recorre(v)
    recorre(j.get('materials', []))
    if unicas:
        j['textures'] = unicas
    s = bytearray()
    for i, v in enumerate(vistas):
        d = b'' if i in fuera else trozos.get(i, b[v.get('byteOffset', 0):v.get('byteOffset', 0) + v['byteLength']])
        s += b'\0' * (-len(s) % 4)
        v['byteOffset'] = len(s)
        v['byteLength'] = max(len(d), 1)
        s += d or b'\0'
    j['buffers'] = [{'byteLength': len(s)}]
    escribe(a, j, bytes(s))
    return len(s)


if __name__ == '__main__':
    print(adelgaza(sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4]) if len(sys.argv) > 4 else 84, float(sys.argv[5]) if len(sys.argv) > 5 else 1.0))
