# Lector de BVH: articulaciones, padres, offsets y giros locales (matrices) por fotograma.
import numpy as np


def rot(eje, a):
    c, s = np.cos(a), np.sin(a)
    m = np.zeros(a.shape + (3, 3)); i = 'XYZ'.index(eje)
    j, k = (i + 1) % 3, (i + 2) % 3
    m[..., i, i] = 1; m[..., j, j] = c; m[..., k, k] = c; m[..., j, k] = -s; m[..., k, j] = s
    return m


def lee(f):
    t = open(f).read().split('\n')
    nom, pad, off, can, pila = [], [], [], [], []
    i = 0
    fin = False
    while True:
        l = t[i].split(); i += 1
        if not l: continue
        if l[0] in ('ROOT', 'JOINT'):
            nom.append(l[1]); pad.append(pila[-1] if pila else -1); off.append(None); can.append(None); act = len(nom) - 1
        elif l[0] == 'End': fin = True
        elif l[0] == '{': pila.append(-2 if fin else act)
        elif l[0] == '}':
            if pila.pop() == -2: fin = False
        elif l[0] == 'OFFSET' and not fin: off[act] = [float(x) for x in l[1:4]]
        elif l[0] == 'CHANNELS': can[act] = l[2:]
        elif l[0] == 'MOTION': break
    n = int(t[i].split()[1]); dt = float(t[i + 1].split()[2]); i += 2
    d = np.array([[float(x) for x in t[i + k].split()] for k in range(n)])
    pos = np.zeros((n, 3)); loc = []
    c = 0
    for j, ch in enumerate(can):
        R = np.tile(np.eye(3), (n, 1, 1))
        for q in ch:
            v = d[:, c]; c += 1
            if q.endswith('position'):
                if j == 0: pos[:, 'XYZ'.index(q[0])] = v
            else: R = R @ rot(q[0], np.radians(v))
        loc.append(R)
    return dict(nombres=nom, padres=pad, offset=np.array(off), dt=dt, raiz=pos, local=np.stack(loc, 1))


def globales(b, desde=0, hasta=None, paso=1):
    L = b['local'][desde:hasta:paso]; n = len(L)
    G = np.zeros_like(L); P = np.zeros((n, len(b['nombres']), 3))
    for j, p in enumerate(b['padres']):
        if p < 0: G[:, j] = L[:, j]; P[:, j] = b['raiz'][desde:hasta:paso]
        else: G[:, j] = G[:, p] @ L[:, j]; P[:, j] = P[:, p] + (G[:, p] @ b['offset'][j])
    return G, P
