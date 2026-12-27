# Lleva a los recursos los objetos cocinados que usa cada nivel y su nivel.json al arbol de las plantillas.
#   python -I reparte.py <obra> <CramionEditor>
import json
import os
import shutil
import sys

O, E = sys.argv[1:3]
props = os.path.join(E, 'assets', 'plantillas', 'accion', 'Modelos', 'Props')
os.makedirs(props, exist_ok=True)
usados = set()
for t in ('fps', 'tps'):
    j = os.path.join(O, f'nivel_{t}.json')
    if not os.path.exists(j):
        continue
    d = json.load(open(j, encoding='utf-8'))
    usados |= set(d['usa']['props'])
    os.makedirs(os.path.join(E, 'templates', t), exist_ok=True)
    shutil.copyfile(j, os.path.join(E, 'templates', t, 'nivel.json'))
    tam = lambda r: os.path.getsize(os.path.join(E, 'assets', 'plantillas', 'accion', r)) if os.path.exists(os.path.join(E, 'assets', 'plantillas', 'accion', r)) else print('FALTA', r) or 0  # noqa: E731
    print(t, 'texturas', sum(tam(x) for x in d['usa']['texturas']) // 1048576, 'MB; calcos', sum(tam(x) for x in d['usa']['calcos']) // 1048576, 'MB; objetos',
          sum(os.path.getsize(os.path.join(O, 'cocido', 'props', p + '.crdata')) for p in d['usa']['props']) // 1048576, 'MB', len(d['usa']['props']))
for f in os.listdir(props):
    if f[:-7] not in usados:
        os.remove(os.path.join(props, f))
for p in sorted(usados):
    a, b = os.path.join(O, 'cocido', 'props', p + '.crdata'), os.path.join(props, p + '.crdata')
    if not os.path.exists(b) or os.path.getmtime(a) != os.path.getmtime(b):
        shutil.copy2(a, b)
