# Animaciones y montaje de los brazos en primera persona: une guantes, mangas y arma en un esqueleto,
# calcula los clips (arma, manos por IK, dedos, cargador, cerrojo) y escribe un GLB. Ejes de Blender.
import numpy as np
from scipy.spatial.transform import Rotation as Rot
from scipy.spatial.transform import Slerp

from agarre import *  # noqa: F403
from glb import Glb

FPS = 30


def suave(t):
    t = np.clip(t, 0, 1)
    return t * t * t * (t * (t * 6 - 15) + 10)


def rt(pos=(0, 0, 0), rot=(0, 0, 0), centro=(0, 0, 0)):
    """Matriz con giros en grados: rot = (cabeceo +X, alabeo +Y, guinada +Z), alrededor de centro."""
    m = np.eye(4)
    R = Rot.from_euler('zxy', [rot[2], rot[0], rot[1]], degrees=True).as_matrix()
    c = np.asarray(centro, float)
    m[:3, :3] = R
    m[:3, 3] = np.asarray(pos, float) + c - R @ c
    return m


def mezcla_m(a, b, t):
    s = Slerp([0, 1], Rot.from_matrix(np.stack([a[:3, :3], b[:3, :3]])))
    m = np.eye(4)
    m[:3, :3] = s(t).as_matrix()
    m[:3, 3] = a[:3, 3] * (1 - t) + b[:3, 3] * t
    return m


class Pista:
    """Claves (t, valor) con entrada y salida suaves. Valores: matrices 4x4 o vectores."""

    def __init__(self, claves, punto=None):
        self.k = sorted(claves, key=lambda c: c[0])
        self.punto = punto  # para matrices: el punto que recorre la trayectoria (la muneca)

    def __call__(self, t):
        k = self.k
        if t <= k[0][0]:
            return k[0][1]
        for (t0, a, *_), (t1, b, *e) in zip(k, k[1:]):
            if t <= t1:
                u = (t - t0) / (t1 - t0)
                modo = e[0] if e else 'suave'
                u = {'suave': suave(u), 'lineal': u, 'golpe': u * u, 'frena': 1 - (1 - u) ** 2.2}[modo]
                if np.ndim(a) == 2 and np.shape(a) == (4, 4):
                    m = mezcla_m(a, b, u)
                    if self.punto is not None:  # la muneca va recta entre claves, no el origen
                        p = np.append(self.punto, 1)
                        w = (a @ p)[:3] * (1 - u) + (b @ p)[:3] * u
                        m[:3, 3] = w - m[:3, :3] @ self.punto
                    return m
                return a * (1 - u) + b * u
        return k[-1][1]


class Montaje:
    def __init__(self, mano, W, guante, manga, hombros, codos):
        """hombros y codos: por lado, posicion del hombro y hacia donde cae el codo (espacio del modelo)."""
        self.mano = mano
        self.br = {'d': Brazo(mano, 'd'), 'i': Brazo(mano, 'i')}
        self.W, self.gu, self.ma = W, guante, manga
        self.hombros, self.codos = hombros, codos
        self.huesos, self.padre, self.rep = [], [], []
        self.hueso('raiz', -1, (0, 0, 0))
        self.piezas = []   # (nombre, malla npz, material, hueso)

    def hueso(self, n, padre, pos):
        self.huesos.append(n)
        self.padre.append(padre if isinstance(padre, int) else self.huesos.index(padre))
        self.rep.append(np.asarray(pos, float))
        return len(self.huesos) - 1

    def arma(self, piezas, puntos):
        """piezas: {hueso: (posicion, [(npz, objeto, material)])}; puntos: {hueso: posicion} (boca, expulsion...)."""
        self.hueso('arma', 0, (0, 0, 0))
        for h, (pos, mallas) in piezas.items():
            if h != 'arma':
                self.hueso(h, 'arma', pos)
            for z, o, mat in mallas:
                self.piezas.append((z, o, mat, h))
        for h, pos in puntos.items():
            self.hueso(h, 'arma', pos)
        for s in ('d', 'i'):
            b = self.br[s]
            self.hueso(f'brazo_{s}', 0, b.hombro)
            self.hueso(f'antebrazo_{s}', f'brazo_{s}', b.codo)
            self.hueso(f'giro_{s}', f'antebrazo_{s}', b.muneca * 0.5 + b.codo * 0.5)
            self.hueso(f'mano_{s}', f'antebrazo_{s}', b.muneca)
            for k in DEDOS:
                for i in range(3):
                    self.hueso(f'{k}{i + 1}_{s}', f'mano_{s}' if i == 0 else f'{k}{i}_{s}', b.dedo[k][i])

    # --- Pose ---
    def pose(self, cuadro):
        """cuadro: dict con 'arma' (4x4), 'partes' {hueso: 4x4 relativo al arma}, 'd'/'i': (G, angulos). Devuelve G global por hueso."""
        G = {'raiz': np.eye(4), 'arma': cuadro['arma']}
        for n in self.huesos[2:]:
            if n.endswith('_d') or n.endswith('_i'):
                break
            G[n] = cuadro['arma'] @ cuadro.get('partes', {}).get(n, np.eye(4))
        for n, m in cuadro.get('libres', {}).items():
            G[n] = m
        for s in ('d', 'i'):
            b = self.br[s]
            g, a = cuadro[s]
            Bz, A, T, c, h, giro_t = b.brazo(g, np.asarray(self.hombros[s], float), self.codos[s])
            G[f'brazo_{s}'], G[f'antebrazo_{s}'], G[f'giro_{s}'], G[f'mano_{s}'] = Bz, A, T, g
            dd = b.dedos(g, a)
            for k in DEDOS:
                for i in range(3):
                    G[f'{k}{i + 1}_{s}'] = dd[k][i]
        return G

    def locales(self, cuadros):
        """Lista de poses -> traslacion y rotacion locales por hueso (n cuadros)."""
        n = len(cuadros)
        T = np.zeros((len(self.huesos), n, 3))
        R = np.zeros((len(self.huesos), n, 3, 3))
        for f, q in enumerate(cuadros):
            G = self.pose(q)
            glob = []
            for i, h in enumerate(self.huesos):
                m = np.eye(4)
                m[:3, :3] = G[h][:3, :3]
                m[:3, 3] = (G[h] @ np.append(self.rep[i], 1))[:3]
                glob.append(m)
            for i in range(len(self.huesos)):
                m = glob[i] if self.padre[i] < 0 else np.linalg.inv(glob[self.padre[i]]) @ glob[i]
                T[i, f], R[i, f] = m[:3, 3], m[:3, :3]
        return T, R

    # --- Mallas ---
    def pesos_manga(self, P):
        b = self.br['d']
        ab = uni(b.codo - b.muneca)
        bb = uni(b.hombro - b.codo)
        s = (P - b.muneca) @ ab
        La = np.linalg.norm(b.codo - b.muneca)
        u = np.where(s < La, s, La + (P - b.codo) @ bb)
        g = 1 - paso(0.015, La * 0.72, u)
        z = paso(La - 0.045, La + 0.045, u)
        W = np.zeros((len(P), 3))  # brazo, antebrazo, giro
        W[:, 0] = z
        W[:, 2] = g * (1 - z)
        W[:, 1] = 1 - W[:, 0] - W[:, 2]
        return W

    def glb(self, ruta, materiales, clips, nombre='Brazos', reposo=None):
        """materiales: {nombre: dict de Glb.material con rutas de textura}; clips: {nombre: lista de cuadros}."""
        g = Glb()
        tex = {}

        def t(r):
            if r is None:
                return None
            if r not in tex:
                tex[r] = g.textura(r)
            return tex[r]
        mat = {}
        for n, d in materiales.items():
            d = dict(d)
            pre = d.pop('pre', None)
            if pre:
                d.update(t_color=t(pre + '_color.jpg'), t_normal=t(pre + '_normal.jpg'), t_orm=t(pre + '_orm.jpg'), rug=1.0, metal=1.0)
            mat[n] = g.material(n, **d)
        esq = g.nodo('Esqueleto')
        nodos = []
        T0, R0 = self.locales([reposo]) if reposo is not None else (None, None)
        for i, h in enumerate(self.huesos):
            p = self.padre[i]
            loc = self.rep[i] - (self.rep[p] if p >= 0 else 0)
            nodos.append(g.nodo(h, esq if p < 0 else nodos[p], T=loc if T0 is None else T0[i, 0], R=np.eye(3) if T0 is None else R0[i, 0]))
        piel = g.piel(nombre, nodos, [tr(r) for r in self.rep])
        partes = {}

        def mete(m, P, N, UV, I, J, W):
            partes.setdefault(m, []).append((P, N, UV, I, J, W))
        for z, o, m, h in self.piezas:
            P = z[o + '.P'].astype(float)
            j = self.huesos.index(h)
            J = np.zeros((len(P), 4), np.uint8)
            J[:, 0] = j
            w = np.zeros((len(P), 4), np.float32)
            w[:, 0] = 1
            mete(m, P, z[o + '.N'], z[o + '.UV'], z[o + '.I'], J, w)
        for s in ('d', 'i'):
            e = np.array([self.br[s].s, 1, 1.0])
            flip = (lambda I: I) if s == 'd' else (lambda I: I[:, ::-1])
            P = self.gu['Guante.P'].astype(float)
            ids = [self.huesos.index(f'giro_{s}'), self.huesos.index(f'mano_{s}')] + [self.huesos.index(f'{k}{i + 1}_{s}') for k in DEDOS for i in range(3)]
            J, w = cuatro(self.W, ids)
            mete('Guante', P * e, self.gu['Guante.N'] * e, self.gu['Guante.UV'], flip(self.gu['Guante.I']), J, w)
            P = self.ma['Manga.P'].astype(float)
            ids = [self.huesos.index(f'brazo_{s}'), self.huesos.index(f'antebrazo_{s}'), self.huesos.index(f'giro_{s}')]
            Wm = np.concatenate([self.pesos_manga(P), np.zeros((len(P), 1))], 1)
            J, w = cuatro(Wm, ids + [ids[0]])
            mete('Manga', P * e, self.ma['Manga.N'] * e, self.ma['Manga.UV'], flip(self.ma['Manga.I']), J, w)
        lista = []
        for m, q in partes.items():
            des = np.cumsum([0] + [len(x[0]) for x in q])
            lista.append(dict(P=np.concatenate([x[0] for x in q]), N=np.concatenate([x[1] for x in q]), UV=np.concatenate([x[2] for x in q]),
                              I=np.concatenate([x[3].astype(np.int64) + d for x, d in zip(q, des)]), J=np.concatenate([x[4] for x in q]), W=np.concatenate([x[5] for x in q]), mat=mat[m]))
        ml = g.malla(nombre, lista)
        g.nodo(nombre, malla=ml, piel=piel)
        for n, cuadros in clips.items():
            T, R = self.locales(cuadros)
            tt = np.arange(len(cuadros)) / FPS
            pistas = {}
            for i in range(len(self.huesos)):
                mt = np.abs(T[i] - (self.rep[i] - (self.rep[self.padre[i]] if self.padre[i] >= 0 else 0))).max() > 1e-6
                pistas[nodos[i]] = (T[i] if mt else None, R[i], None)
            g.clip(n, tt, pistas)
        g.guarda(ruta)
        print(ruta, 'triangulos', sum(len(x['I']) for x in lista), 'huesos', len(self.huesos), 'clips', {n: round((len(c) - 1) / FPS, 2) for n, c in clips.items()})
