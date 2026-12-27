# Descarga de Poly Haven (CC0) lo que usan las plantillas FPS y TPS.
# python -I descarga.py <carpeta> modelos <id>[@1k|2k] ...    (glTF con sus texturas)
# python -I descarga.py <carpeta> texturas <id>[@1k|2k] ...   (color, normal GL y ARM en JPG)
import concurrent.futures as cf
import json
import os
import sys
import urllib.request

UA = {'User-Agent': 'asset-fetch'}


def baja(url):
    for k in range(4):
        try:
            with urllib.request.urlopen(urllib.request.Request(url, headers=UA), timeout=120) as r:
                return r.read()
        except Exception as e:  # noqa: BLE001
            err = e
    raise RuntimeError(f'{url}: {err}')


def guarda(url, ruta):
    if os.path.exists(ruta) and os.path.getsize(ruta) > 0:
        return
    os.makedirs(os.path.dirname(ruta), exist_ok=True)
    d = baja(url)
    with open(ruta, 'wb') as f:
        f.write(d)


def main():
    raiz, que, ids = sys.argv[1], sys.argv[2], sys.argv[3:]
    tareas = []
    for x in ids:
        n, _, q = x.partition('@')
        q = q or ('1k' if que == 'modelos' else '2k')
        j = json.loads(baja('https://api.polyhaven.com/files/' + n))
        d = os.path.join(raiz, n)
        if que == 'modelos':
            g = j['gltf'][q]['gltf']
            tareas.append((g['url'], os.path.join(d, n + '.gltf')))
            for rel, v in g['include'].items():
                if '..' in rel or rel.startswith('/'):
                    raise RuntimeError('ruta rara: ' + rel)
                tareas.append((v['url'], os.path.join(d, rel)))
        else:
            for clave, corto in (('Diffuse', 'color'), ('nor_gl', 'normal'), ('arm', 'orm')):
                if clave in j:
                    tareas.append((j[clave][q]['jpg']['url'], os.path.join(d, f'{n}_{corto}.jpg')))
                else:
                    print('sin', clave, 'en', n, list(j)[:12])
    with cf.ThreadPoolExecutor(8) as ex:
        for f in [ex.submit(guarda, u, r) for u, r in tareas]:
            f.result()
    print('listo', len(tareas), 'archivos')


main()
