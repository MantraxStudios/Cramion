# Lista de la cocina: que GLB van a que carpeta de los recursos de las plantillas. python cocina_todo.py <obra> <recursos> <lista.json> [que...]
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from adelgaza import adelgaza  # noqa: E402

O, D, L = sys.argv[1:4]
que = sys.argv[4:] or ['armas', 'efectos', 'personajes', 'props', 'kit', 'niveles']
g, p = os.path.join(O, 'glb'), os.path.join(O, 'props')
A = os.path.join(D, 'accion')
lista = []


# Lado maximo de las texturas y su calidad: lo que se ve pegado a la camara, entero; lo del suelo, pequeno.
LADO = {'BrazosFusil': 2048, 'BrazosPistola': 2048, 'Heroe': 2048, 'EnemigoA': 1024, 'EnemigoB': 1024, 'FusilSimple': 1024, 'PistolaMundo': 512,
        'Cargador': 512, 'CargadorPistola': 512, 'Vaina': 256}
ACLARA = {'covered_car': 2.2}
os.makedirs(os.path.join(O, 'fino'), exist_ok=True)


def mete(f, carpeta, **k):
    n = os.path.splitext(os.path.basename(f))[0]
    if not n.startswith('Nivel_') and n != 'Clips':
        fino = os.path.join(O, 'fino', n + '.glb')
        adelgaza(f, fino, LADO.get(n, 1024), 86 if n in LADO else 80, ACLARA.get(n, 1.0))
        f = fino
    lista.append({'de': f.replace('\\', '/'), 'a': carpeta.replace('\\', '/'), **k})


if 'armas' in que:
    for n in ('BrazosFusil', 'BrazosPistola'):
        mete(os.path.join(g, n + '.glb'), os.path.join(D, 'fps', 'Modelos', 'Armas'), animado=True, lod='no')
    for n in ('FusilSimple', 'Cargador', 'Vaina', 'PistolaMundo', 'CargadorPistola'):
        if n in ('PistolaMundo', 'CargadorPistola'):
            mete(os.path.join(g, n + '.glb'), os.path.join(D, 'fps', 'Modelos', 'Armas'))
        else:
            mete(os.path.join(g, n + '.glb'), os.path.join(A, 'Modelos', 'Armas'))
if 'efectos' in que:
    for n in ('Fogonazo', 'Trazadora'):
        mete(os.path.join(g, n + '.glb'), os.path.join(A, 'Modelos', 'Armas'), juntar=False, lod='no')
if 'personajes' in que:
    for n, c in (('Heroe', os.path.join(D, 'tps')), ('EnemigoA', A), ('EnemigoB', A)):
        mete(os.path.join(g, n + '.glb'), os.path.join(c, 'Modelos', 'Personajes'), animado=True)
    mete(os.path.join(g, 'Clips.glb'), os.path.join(O, 'cocido'), animado=True, clips=os.path.join(A, 'Animaciones').replace('\\', '/'))
if 'props' in que:
    for f in sorted(os.listdir(p)):
        if f.endswith('.glb') and not f.startswith('modular_chainlink_fence__modular_chainlink_fence_') or f.endswith(('fence_double.glb', 'fence.glb', 'fence_post.glb')):
            mete(os.path.join(p, f), os.path.join(O, 'cocido', 'props'))
if 'kit' in que:
    for f in sorted(os.listdir(g)):
        if f.startswith('Kit_') and f.endswith('.glb'):
            mete(os.path.join(g, f), os.path.join(O, 'cocido', 'props'))
if 'niveles' in que:
    for t in ('fps', 'tps'):
        f = os.path.join(g, f'Nivel_{t}.glb')
        if os.path.exists(f):
            mete(f, os.path.join(D, t, 'Modelos', 'Nivel'), juntar=False, lod='no')
json.dump(lista, open(L, 'w'), indent=1)
print(len(lista), 'modelos')
