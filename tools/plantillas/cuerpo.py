# Cuerpo de los personajes: esqueleto comun de los soldados (huesos sin girar en reposo), lectura de capturas
# (BVH de 100STYLE, FBX de Rocketbox ya volcados y GLB de Quaternius) y paso a este esqueleto.
# Ejes de Blender, mirando a +Y, en metros.
import json
import struct

import numpy as np
from scipy.spatial.transform import Rotation as Rot

from manoguante import DEDOS, uni

NOM_DEDO = {'pulgar': 'Thumb', 'indice': 'Index', 'corazon': 'Middle', 'anular': 'Ring', 'menique': 'Pinky'}
LADO = {'L': 'Left', 'R': 'Right'}
RB = {'Bip01 Pelvis': 'Hips', 'Bip01 Spine': 'Spine', 'Bip01 Spine1': 'Spine1', 'Bip01 Spine2': 'Spine2', 'Bip01 Neck': 'Neck', 'Bip01 Head': 'Head'}
PADRE = {'Hips': None, 'Spine': 'Hips', 'Spine1': 'Spine', 'Spine2': 'Spine1', 'Neck': 'Spine2', 'Head': 'Neck'}
for _s, _l in LADO.items():
    for a, b, p in (('Clavicle', 'Shoulder', 'Spine2'), ('UpperArm', 'Arm', 'Shoulder'), ('Forearm', 'ForeArm', 'Arm'), ('Hand', 'Hand', 'ForeArm'),
                    ('Thigh', 'UpLeg', 'Hips'), ('Calf', 'Leg', 'UpLeg'), ('Foot', 'Foot', 'Leg'), ('Toe0', 'ToeBase', 'Foot')):
        RB[f'Bip01 {_s} {a}'] = _l + b
        PADRE[_l + b] = p if p in ('Spine2', 'Hips') else _l + p
    for _i, _d in enumerate(DEDOS):
        for _k, _q in enumerate(('', '1', '2')):
            n = f'{_l}Hand{NOM_DEDO[_d]}{_k + 1}'
            RB[f'Bip01 {_s} Finger{_i}{_q}'] = n
            PADRE[n] = f'{_l}Hand' if _k == 0 else f'{_l}Hand{NOM_DEDO[_d]}{_k}'
ORDEN = list(PADRE)


def mrot(R):
    m = np.eye(4)
    m[:3, :3] = R
    return m


def minima(a, b):
    """Giro minimo que lleva la direccion a hasta b."""
    a, b = uni(np.asarray(a, float)), uni(np.asarray(b, float))
    v = np.cross(a, b)
    c = float(np.dot(a, b))
    if c > 1 - 1e-9:
        return np.eye(3)
    s = np.linalg.norm(v)
    return Rot.from_rotvec(v / max(s, 1e-9) * np.arctan2(s, c)).as_matrix()


class Cuerpo:
    """Reposo comun (los tres soldados comparten esqueleto)."""

    def __init__(self, npz):
        hu = [str(h) for h in npz['huesos']]
        G = np.diag([-1.0, -1, 1])  # Rocketbox mira a -Y
        self.p = {RB[h]: G @ npz['reposo'][i][:3, 3] for i, h in enumerate(hu) if h in RB}
        self.ojo = {s: G @ npz['reposo'][hu.index(f'Bip01 {s}Eye')][:3, 3] for s in 'LR'}
        self.hu_rb = hu
        self.hijo = {}
        for h, p in PADRE.items():
            if p:
                self.hijo.setdefault(p, []).append(h)
        self.punta = {'Hips': 'Spine', 'Spine': 'Spine1', 'Spine1': 'Spine2', 'Spine2': 'Neck', 'Neck': 'Head'}
        for s in ('Left', 'Right'):
            self.punta.update({s + 'Shoulder': s + 'Arm', s + 'Arm': s + 'ForeArm', s + 'ForeArm': s + 'Hand', s + 'UpLeg': s + 'Leg', s + 'Leg': s + 'Foot', s + 'Foot': s + 'ToeBase'})
        self.pierna = np.linalg.norm(self.p['LeftUpLeg'] - self.p['LeftLeg']) + np.linalg.norm(self.p['LeftLeg'] - self.p['LeftFoot'])
        self.idx = {h: i for i, h in enumerate(ORDEN)}

    def directo(self, R, cad):
        """R: dict hueso -> (n,3,3) globales; cad (n,3). Devuelve posiciones globales por hueso."""
        P = {'Hips': np.asarray(cad, float)}
        for h in ORDEN[1:]:
            p = PADRE[h]
            if p in P:
                P[h] = P[p] + np.einsum('nij,j->ni', R[p], self.p[h] - self.p[p])
        return P


# --- Capturas de origen: siempre como (R globales por articulacion relativas a su reposo, posicion de la cadera, direcciones de reposo) ---
B2B = np.array([[1, 0, 0], [0, 0, -1], [0, 1, 0]], float)  # Y arriba, +Z delante -> Z arriba, -Y delante
MEDIA = np.diag([-1.0, -1, 1])                              # y mirando a +Y


def lee_bvh(f, a, z, bvh):
    b = bvh.lee(f)
    G, P = bvh.globales(b, a, z)
    M = MEDIA @ B2B
    R = np.einsum('ij,fnjk,lk->fnil', M, G, M)
    P = np.einsum('ij,fnj->fni', M, P) / 100.0
    nom = list(b['nombres'])
    off = np.array(b['offset'], float) @ M.T / 100.0
    padres = list(b['padres'])
    rep = np.zeros((len(nom), 3))
    for i in range(1, len(nom)):
        rep[i] = rep[padres[i]] + off[i]
    return dict(nom=nom, R=R, P=P, rep=rep, fps=60)


BVH_MAPA = {'Hips': 'Hips', 'Spine': 'Chest', 'Spine1': 'Chest2', 'Spine2': 'Chest4', 'Neck': 'Neck', 'Head': 'Head'}
BVH_PUNTA = {'Hips': 'Chest', 'Chest': 'Chest2', 'Chest2': 'Chest3', 'Chest4': 'Neck', 'Neck': 'Head'}
for _s in ('Left', 'Right'):
    BVH_MAPA.update({_s + 'Shoulder': _s + 'Collar', _s + 'Arm': _s + 'Shoulder', _s + 'ForeArm': _s + 'Elbow', _s + 'Hand': _s + 'Wrist',
                     _s + 'UpLeg': _s + 'Hip', _s + 'Leg': _s + 'Knee', _s + 'Foot': _s + 'Ankle', _s + 'ToeBase': _s + 'Toe'})
    BVH_PUNTA.update({_s + 'Collar': _s + 'Shoulder', _s + 'Shoulder': _s + 'Elbow', _s + 'Elbow': _s + 'Wrist', _s + 'Hip': _s + 'Knee', _s + 'Knee': _s + 'Ankle', _s + 'Ankle': _s + 'Toe'})


def pasa(cuerpo, src, mapa, punta, escala=None, rep_R=None):
    """Pasa una captura al cuerpo: giros globales por hueso y cadera (en metros del cuerpo)."""
    nom = src['nom']
    i = {n: k for k, n in enumerate(nom)}
    R = {}
    ident = np.repeat(np.eye(3)[None], len(src['R']), 0)
    for h in ORDEN:
        if h in mapa and mapa[h] in i:
            s = mapa[h]
            al = np.eye(3)
            if s in punta and h in cuerpo.punta and not h.startswith(('Spine', 'Hips', 'Neck', 'Head')):
                al = minima(cuerpo.p[cuerpo.punta[h]] - cuerpo.p[h], src['rep'][i[punta[s]]] - src['rep'][i[s]])
            Rs = src['R'][:, i[s]]
            if rep_R is not None:
                Rs = Rs @ rep_R[i[s]].T
            R[h] = Rs @ al
        else:
            p = PADRE[h]
            R[h] = R[p] if p in R else ident
    lar = lambda a, b: np.linalg.norm(src['rep'][i[a]] - src['rep'][i[b]])  # noqa: E731
    k = escala or cuerpo.pierna / (lar(mapa['LeftUpLeg'], mapa['LeftLeg']) + lar(mapa['LeftLeg'], mapa['LeftFoot']))
    cad = src['P'][:, i[mapa['Hips']]] * k
    return R, cad, k


def lee_rb(f, cuerpo, reposo):
    z = np.load(f)
    nom = [str(n) for n in z['nombres']]
    M = z['M'].astype(float)
    R = {}
    for n, h in RB.items():
        if n in nom:
            r0 = reposo['reposo'][cuerpo.hu_rb.index(n)][:3, :3]
            R[h] = MEDIA @ (M[:, nom.index(n), :3, :3] @ r0.T) @ MEDIA.T
    for h in ORDEN:
        if h not in R:
            R[h] = R[PADRE[h]]
    return R, M[:, nom.index('Bip01 Pelvis'), :3, 3] @ MEDIA.T, float(z['fps'])


class GlbLee:
    """Lee nodos y animaciones de un GLB."""

    def __init__(self, f):
        d = open(f, 'rb').read()
        n = struct.unpack('<I', d[12:16])[0]
        self.j = json.loads(d[20:20 + n])
        self.b = d[20 + n + 8:]
        self.nodos = self.j['nodes']
        self.padre = [-1] * len(self.nodos)
        for k, q in enumerate(self.nodos):
            for c in q.get('children', []):
                self.padre[c] = k
        self.nom = [q.get('name', str(k)) for k, q in enumerate(self.nodos)]

    def acc(self, k):
        a = self.j['accessors'][k]
        v = self.j['bufferViews'][a['bufferView']]
        t = {5126: np.float32, 5123: np.uint16, 5121: np.uint8, 5125: np.uint32}[a['componentType']]
        c = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3, 'VEC4': 4, 'MAT4': 16}[a['type']]
        o = v.get('byteOffset', 0) + a.get('byteOffset', 0)
        return np.frombuffer(self.b, t, a['count'] * c, o).reshape(-1, c).astype(float)

    def clips(self):
        return [a['name'] for a in self.j['animations']]

    def globales(self, clip, fps=30):
        """clip None: reposo. (n, nodos, 4, 4) en Blender mirando a +Y."""
        T = np.array([q.get('translation', [0, 0, 0]) for q in self.nodos], float)
        Q = np.array([q.get('rotation', [0, 0, 0, 1]) for q in self.nodos], float)
        S = np.array([q.get('scale', [1, 1, 1]) for q in self.nodos], float)
        n = 1
        pist = {}
        if clip is not None:
            an = next(a for a in self.j['animations'] if a['name'] == clip)
            dur = max(self.acc(s['input'])[-1, 0] for s in an['samplers'])
            n = int(round(dur * fps)) + 1
            tt = np.arange(n) / fps
            for c in an['channels']:
                s = an['samplers'][c['sampler']]
                t, v = self.acc(s['input'])[:, 0], self.acc(s['output'])
                q = c['target']['path']
                if q == 'rotation':
                    from scipy.spatial.transform import Slerp
                    pist[(c['target']['node'], q)] = Slerp(t, Rot.from_quat(v))(np.clip(tt, t[0], t[-1])).as_quat() if len(t) > 1 else np.repeat(v[:1], n, 0)
                else:
                    pist[(c['target']['node'], q)] = np.stack([np.interp(tt, t, v[:, k]) for k in range(3)], 1)
        G = np.zeros((n, len(self.nodos), 4, 4))
        orden = []
        pend = [k for k, p in enumerate(self.padre) if p < 0]
        while pend:
            k = pend.pop()
            orden.append(k)
            pend += self.nodos[k].get('children', [])
        for k in orden:
            t = pist.get((k, 'translation'), np.repeat(T[k:k + 1], n, 0))
            q = pist.get((k, 'rotation'), np.repeat(Q[k:k + 1], n, 0))
            s = pist.get((k, 'scale'), np.repeat(S[k:k + 1], n, 0))
            m = np.repeat(np.eye(4)[None], n, 0)
            m[:, :3, :3] = Rot.from_quat(q).as_matrix() * s[:, None, :]
            m[:, :3, 3] = t
            G[:, k] = m if self.padre[k] < 0 else G[:, self.padre[k]] @ m
        M = MEDIA @ B2B
        R = G[..., :3, :3] / np.linalg.norm(G[..., :3, :3], axis=-2, keepdims=True)
        return np.einsum('ij,fnjk,lk->fnil', M, R, M), np.einsum('ij,fnj->fni', M, G[..., :3, 3])


UAL_MAPA = {'Hips': 'pelvis', 'Spine': 'spine_01', 'Spine1': 'spine_02', 'Spine2': 'spine_03', 'Neck': 'neck_01', 'Head': 'Head'}
for _s, _l in (('Left', 'l'), ('Right', 'r')):
    UAL_MAPA.update({_s + 'Shoulder': 'clavicle_' + _l, _s + 'Arm': 'upperarm_' + _l, _s + 'ForeArm': 'lowerarm_' + _l, _s + 'Hand': 'hand_' + _l,
                     _s + 'UpLeg': 'thigh_' + _l, _s + 'Leg': 'calf_' + _l, _s + 'Foot': 'foot_' + _l, _s + 'ToeBase': 'ball_' + _l})
UAL_PUNTA = {}
for _l in 'lr':
    UAL_PUNTA.update({'clavicle_' + _l: 'upperarm_' + _l, 'upperarm_' + _l: 'lowerarm_' + _l, 'lowerarm_' + _l: 'hand_' + _l, 'thigh_' + _l: 'calf_' + _l, 'calf_' + _l: 'foot_' + _l, 'foot_' + _l: 'ball_' + _l})


def lee_ual(glb: GlbLee, clip, cuerpo):
    R0, P0 = glb.globales(None)
    R, P = glb.globales(clip)
    src = dict(nom=glb.nom, R=R, P=P, rep=P0[0])
    return pasa(cuerpo, src, UAL_MAPA, UAL_PUNTA, rep_R=R0[0])


# --- Operaciones sobre un clip (R por hueso, cadera) ---
def gira_todo(R, cad, ang):
    """Gira el clip entero en el suelo (radianes)."""
    M = Rot.from_euler('z', ang).as_matrix()
    return {h: M @ r for h, r in R.items()}, cad @ M.T


def ik_pierna(cuerpo, R, P, s, pie, rodilla=None):
    """Lleva el tobillo a `pie` (n,3) conservando el plano de la rodilla."""
    a = P[s + 'UpLeg']
    r0u, r0l = cuerpo.p[s + 'Leg'] - cuerpo.p[s + 'UpLeg'], cuerpo.p[s + 'Foot'] - cuerpo.p[s + 'Leg']
    lu, ll = np.linalg.norm(r0u), np.linalg.norm(r0l)
    d = pie - a
    L = np.linalg.norm(d, axis=1)
    Lc = np.minimum(L, (lu + ll) * 0.9985)
    n = d / L[:, None]
    k0 = P[s + 'Leg'] - a if rodilla is None else rodilla
    h = k0 - n * (k0 * n).sum(1, keepdims=True)
    h = uni(h)
    x = (lu * lu - ll * ll + Lc * Lc) / (2 * Lc)
    y = np.sqrt(np.maximum(lu * lu - x * x, 0))
    kn = a + n * x[:, None] + h * y[:, None]
    an = a + n * Lc[:, None]

    def lleva(Rv, r0, dirn):
        ac = np.einsum('nij,j->ni', Rv, r0)
        return np.stack([minima(ac[i], dirn[i]) for i in range(len(ac))]) @ Rv
    R[s + 'UpLeg'] = lleva(R[s + 'UpLeg'], r0u, kn - a)
    R[s + 'Leg'] = lleva(R[s + 'Leg'], r0l, an - kn)
    return an


def pega_curva(x, fun):
    return np.stack([fun(v) for v in x])
