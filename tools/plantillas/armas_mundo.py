# Modelos sueltos de las armas (los que llevan los personajes, el cargador, las vainas). python armas_mundo.py <obra> <tex> <salida>
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from glb import Glb  # noqa: E402

O, T, S = sys.argv[1:4]
fu, pi = np.load(os.path.join(O, 'fusil.npz')), np.load(os.path.join(O, 'pistola.npz'))


def pieza(z, n, mat, d=(0, 0, 0)):
    return dict(P=z[n + '.P'] - np.asarray(d), N=z[n + '.N'], UV=z[n + '.UV'], I=z[n + '.I'], mat=mat)


def pbr(g, nombre, pre):
    t = [g.textura(os.path.join(T, f'{pre}_{q}.jpg' if pre != 'fusil_medio' else f'fusil_{q}_medio.jpg')) for q in ('color', 'normal', 'orm')]
    return g.material(nombre, rug=1.0, metal=1.0, t_color=t[0], t_normal=t[1], t_orm=t[2])


def hace(nombre, pre, partes):
    g = Glb()
    m = {'': pbr(g, nombre, pre)}
    lista = []
    for z, n, q, d in partes:
        if q == 'vidrio' and q not in m:
            m[q] = g.material('Vidrio', (0.55, 0.72, 0.78, 0.10), 0.03, alfa='BLEND')
        if q == 'luz' and q not in m:
            m[q] = g.material('Reticula', (1, 0.05, 0.02, 1), 0.6, emision=(1, 0.06, 0.02))
        lista.append(pieza(z, n, m[q], d))
    g.nodo(nombre, malla=g.malla(nombre, lista))
    f = os.path.join(S, nombre + '.glb')
    g.guarda(f)
    print(nombre, sum(len(q['I']) for q in lista), 'triangulos', os.path.getsize(f) // 1024, 'KB')


CG = np.array([0, 0.069, -0.040])
hace('Fusil', 'fusil_medio', [(fu, 'Cuerpo', '', 0 * CG), (fu, 'Vidrio', 'vidrio', 0 * CG)])
hace('FusilSimple', 'fusil_medio', [(fu, 'CuerpoB', '', 0 * CG)])
hace('Cargador', 'fusil_medio', [(fu, 'CargadorB', '', CG)])
hace('Vaina', 'fusil_medio', [(fu, 'VainaB', '', fu['VainaB.P'].mean(0))])
hace('PistolaMundo', 'pistola', [(pi, n, '', 0 * CG) for n in ('Marco', 'Corredera', 'Martillo', 'GatilloP')])
hace('CargadorPistola', 'pistola', [(pi, 'CargadorPV', '', 0 * CG)])
