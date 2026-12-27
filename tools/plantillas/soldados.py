# Soldados con sus animaciones: esqueleto comun, marcha recta, agachado, apuntando, correr, cubierto, recarga,
# voltereta y salto, con el fusil sujeto por las dos manos. python soldados.py <obra> <tex> <salida> [solo_clips]
import os
import pickle
import sys

import numpy as np
from scipy.ndimage import gaussian_filter1d
from scipy.spatial.transform import Rotation as Rot

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from glb import Glb  # noqa: E402
from marcha import *  # noqa: E402,F403

O = sys.argv[1]
DES = os.environ.get('DESCARGAS', os.path.join(os.path.dirname(O.rstrip('/\\')), 'descargas', 'juegos'))
FPS = 30
MM1 = np.load(os.path.join(O, 'mm01.npz'))
C = Cuerpo(MM1)
r = np.radians
SX = np.diag([-1.0, 1, 1])


def eul(guin=0, cab=0, alab=0):
    """Grados: guinada (izquierda +), cabeceo (arriba +) y alabeo (hacia la derecha +)."""
    return Rot.from_euler('ZXY', [guin, cab, alab], degrees=True).as_matrix()


def espejo(R, cad):
    q = {}
    for h in ORDEN:
        s = h.replace('Left', '#').replace('Right', 'Left').replace('#', 'Right')
        q[h] = SX @ R[s] @ SX
    return q, cad @ SX


def media(R):
    return Rot.from_matrix(R).mean().as_matrix()


def potencia(R, k):
    return Rot.from_rotvec(Rot.from_matrix(R).as_rotvec() * k).as_matrix()


# --- Agarre: de la mano de primera persona a la de los soldados ---
def marco_mano(mu, idx, cor, men):
    y = uni(cor - mu)
    x = idx - men
    x = uni(x - y * np.dot(x, y))
    return np.stack([x, y, np.cross(x, y)], 1)


class Agarres:
    def __init__(self):
        from agarre import Brazo
        from manoguante import Mano
        mano = Mano(os.path.join(O, 'brazo.json'))
        d = pickle.load(open(os.path.join(O, 'agarres.pkl'), 'rb'))['res']
        self.fp = {'d': Brazo(mano, 'd'), 'i': Brazo(mano, 'i')}
        self.res = d
        self.der = self.pasa('d', *d['d_empunadura'])
        self.izq = self.pasa('i', *d['i_asa'])
        self.car = self.pasa('i', *d['i_cargador'])

    def pasa(self, lado, G, ang, dd=None):
        """Devuelve (giro de la mano, muneca, {dedo: 3 giros}) en el espacio del arma."""
        b = self.fp[lado]
        L = 'Right' if lado == 'd' else 'Left'
        dd = dd or b.dedos(G, ang)
        pt = lambda M, p: (M @ np.append(p, 1))[:3]  # noqa: E731
        q = {k: [pt(dd[k][i], b.dedo[k][i]) for i in range(len(b.dedo[k])) if i < 3] + ([pt(dd[k][2], b.dedo[k][3])] if len(b.dedo[k]) > 3 else []) for k in DEDOS}
        F1 = marco_mano(pt(G, b.muneca), q['indice'][0], q['corazon'][0], q['menique'][0])
        P = C.p
        n = lambda d_, i: P[f'{L}Hand{NOM_DEDO[d_]}{i}']  # noqa: E731
        F0 = marco_mano(P[L + 'Hand'], n('indice', 1), n('corazon', 1), n('menique', 1))
        R = F1 @ F0.T
        nud1 = np.mean([q[k][0] for k in DEDOS[1:]], 0)
        nud0 = np.mean([n(k, 1) for k in DEDOS[1:]], 0)
        mu = nud1 - R @ (nud0 - P[L + 'Hand'])
        ded = {}
        for k in DEDOS:
            Rp = R
            lista = []
            for i in range(3):
                if i < 2:
                    d0 = n(k, i + 2) - n(k, i + 1)
                else:
                    d0 = n(k, 3) - n(k, 2)
                a = q[k][i + 1] - q[k][i] if i + 1 < len(q[k]) else (q[k][2] - q[k][1])
                Rk = minima(Rp @ d0, a) @ Rp
                lista.append(Rk)
                Rp = Rk
            ded[k] = lista
        return R, mu, ded


AG = Agarres()


def brazo_ik(L, hombro, mano_R, mano_p, codo):
    """Dos huesos con reparto de la torsion. Devuelve giros globales de brazo y antebrazo."""
    P = C.p
    u0, l0 = P[L + 'ForeArm'] - P[L + 'Arm'], P[L + 'Hand'] - P[L + 'ForeArm']
    lu, ll = np.linalg.norm(u0), np.linalg.norm(l0)
    d = mano_p - hombro
    D = min(np.linalg.norm(d), (lu + ll) * 0.998)
    n = uni(d)
    x = (lu * lu - ll * ll + D * D) / (2 * D)
    h = np.sqrt(max(lu * lu - x * x, 1e-8))
    p = np.asarray(codo, float)
    p = uni(p - n * np.dot(p, n))
    c = hombro + n * x + p * h
    w = hombro + n * D
    n0 = uni(np.cross(u0, l0))
    n1 = uni(np.cross(c - hombro, w - c))

    def gira(a0, a1):
        a0, a1 = uni(a0), uni(a1)
        m0, m1 = uni(n0 - a0 * np.dot(n0, a0)), uni(n1 - a1 * np.dot(n1, a1))
        return np.stack([m1, a1, np.cross(m1, a1)], 1) @ np.stack([m0, a0, np.cross(m0, a0)], 1).T
    Ru, Rl = gira(u0, c - hombro), gira(l0, w - c)
    f = uni(w - c)
    q = Rot.from_matrix(mano_R @ Rl.T).as_quat()
    t = 2 * np.arctan2(np.dot(q[:3], f), q[3])
    t = (t + np.pi) % (2 * np.pi) - np.pi
    Rl = Rot.from_rotvec(f * t * 0.55).as_matrix() @ Rl
    return Ru, Rl, np.degrees(t), np.linalg.norm(d) / (lu + ll)


def tronco(R, cad, pecho, resto=0.45, cabeza=(0, 0, 0), resto_cab=0.3, cuello=(0, 0, 0), clav=((0, 0, 0), (0, 0, 0))):
    """Rehace el tronco: el pecho mira a `pecho` (guinada, cabeceo, alabeo) y conserva una parte del vaiven capturado."""
    R = dict(R)
    n = len(cad)
    base = eul(*pecho)
    m = media(R['Spine2'])
    vai = potencia(R['Spine2'] @ m.T, resto)
    Rp = vai @ base
    qh = Rot.from_matrix(R['Hips'])
    for h, w in (('Spine', 0.30), ('Spine1', 0.68), ('Spine2', 1.0)):
        R[h] = mezcla_R(R['Hips'], Rp, np.full(n, w))
    mh = media(R['Head'])
    vc = potencia(R['Head'] @ mh.T, resto_cab)
    R['Head'] = vc @ eul(*cabeza)
    R['Neck'] = mezcla_R(Rp @ eul(*cuello), R['Head'], np.full(n, 0.35))
    for s, k in (('Right', 0), ('Left', 1)):
        R[s + 'Shoulder'] = Rp @ eul(*clav[k])
        for h in ORDEN:
            if h.startswith(s) and ('Arm' in h or 'Hand' in h):
                R[h] = Rp.copy()
    return R, cad


def pon_fusil(R, cad, arma, izq=None, codo_d=(0.50, -0.25, -0.83), codo_i=(-0.42, -0.10, -0.90), dice=None):
    """arma(f, P, R) -> matriz 4x4 del fusil en cada fotograma; izq(f) -> (R, p, dedos) de la mano izquierda en el espacio del arma."""
    R = {h: v.copy() for h, v in R.items()}
    P = C.directo(R, cad)
    n = len(cad)
    W = np.zeros((n, 4, 4))
    peor = [0, 0, 0, 0]
    for f in range(n):
        W[f] = arma(f, P, R)
        for lado, L, codo in (('d', 'Right', codo_d), ('i', 'Left', codo_i)):
            Rm, mu, ded = AG.der if lado == 'd' else (izq(f) if izq else AG.izq)
            RW = W[f][:3, :3]
            Rg = RW @ Rm
            pg = RW @ mu + W[f][:3, 3]
            cd = R['Spine2'][f] @ np.asarray(codo, float) if not callable(codo) else codo(f)
            Ru, Rl, t, est = brazo_ik(L, P[L + 'Arm'][f], Rg, pg, cd)
            k = 0 if lado == 'd' else 2
            peor[k] = max(peor[k], abs(t))
            peor[k + 1] = max(peor[k + 1], est)
            R[L + 'Arm'][f], R[L + 'ForeArm'][f], R[L + 'Hand'][f] = Ru, Rl, Rg
            for q in DEDOS:
                for i in range(3):
                    R[f'{L}Hand{NOM_DEDO[q]}{i + 1}'][f] = RW @ ded[q][i]
    if dice:
        print(f'   {dice}: torsion der {peor[0]:.0f} estira {peor[1]:.2f} | izq {peor[2]:.0f} estira {peor[3]:.2f}')
    return R, cad, W


def mat(Rm, p):
    m = np.eye(4)
    m[:3, :3] = Rm
    m[:3, 3] = p
    return m


def desde_ojo(retro=0.055, resto=0.0):
    """Fusil a la mira: el eje optico pasa por el ojo derecho y la culata toca el hombro."""
    def fn(f, P, R):
        ojo = P['Head'][f] + R['Head'][f] @ (C.ojo['R'] - C.p['Head'])
        # Vaiven suavizado: lo que se mueve la cabeza lo sigue el arma
        y = P['RightArm'][f][1] + retro + 0.309
        return mat(np.eye(3), np.array([ojo[0], y, ojo[2] - 0.072]))
    return fn


def en_pecho(p, R0):
    """Fusil fijo respecto al pecho: p = posicion en el reposo, R0 = giro."""
    p = np.asarray(p, float)

    def fn(f, P, R):
        Rc = R['Spine2'][f]
        return mat(Rc @ R0, P['Spine2'][f] + Rc @ (p - C.p['Spine2']))
    return fn


def alinea(R, cad):
    """Giro del ciclo para que el pie izquierdo tenga el apoyo en el mismo instante en todos los clips."""
    P = C.directo(R, cad)
    d = (P['LeftFoot'][:-1, 2] - P['RightFoot'][:-1, 2])
    n = len(d)
    f = np.angle(np.sum(d * np.exp(-2j * np.pi * np.arange(n) / n)))
    k = int(round(f / (2 * np.pi) * n)) % n  # la primera armonica queda con fase 0 (pico del pie izquierdo en t = 0)
    k = (-int(round(f * n / (2 * np.pi)))) % n
    idx = np.concatenate([np.roll(np.arange(n), -k), [k]])
    return {h: v[idx] for h, v in R.items()}, cad[idx]


def rb(nombre):
    R, cad, fps = lee_rb(os.path.join(O, 'rb_anim', nombre + '.npz'), C, MM1)
    return R, cad


def en_sitio(R, cad):
    n = len(cad)
    d = cad[-1] - cad[0]
    lin = np.outer(np.arange(n) / (n - 1), d * np.array([1, 1, 0]))
    c = cad - lin
    c[:, :2] -= c[:-1, :2].mean(0)
    return R, c, np.linalg.norm(d[:2]) / ((n - 1) / FPS)


def mejora_pies(R, cad, rumbo, zancada, baja, abre=0.0):
    return ajusta_pies(C, R, cad, zancada, rumbo, baja, abre=abre)


def cierra(R, cad):
    for h in R:
        R[h][-1] = R[h][0]
    cad = cad.copy()
    cad[-1] = cad[0]
    return R, cad


# Armas sujetas: posicion respecto al pecho en reposo (origen del fusil) y giro
BAJA = ((0.085, 0.235, 1.225), eul(38, -38, -14))       # atento, boca abajo a la izquierda
CARRERA = ((0.120, 0.225, 1.150), eul(62, 24, -24))     # corriendo, cruzado al pecho
CUBIERTO = ((0.075, 0.260, 1.170), eul(16, 58, -6))     # detras de una cobertura, boca arriba
RECARGA = ((0.105, 0.285, 1.265), eul(20, 14, -22))


class Hace:
    def __init__(self):
        self.clips = {}
        self.vel = {}
        self.m = Marcha(C, os.path.join(DES, 'style100', '100STYLE'))

    def mete(self, nombre, R, cad, W, vel=None, bucle=True):
        self.clips[nombre] = (R, cad, W, bucle)
        if vel is not None:
            self.vel[nombre] = [float(v) for v in vel]
        P = C.directo(R, cad)
        t = (len(cad) - 1) / FPS
        print(f'{nombre:18s} {t:.2f} s cadera {cad[:, 2].mean():.2f} pies z {P["LeftFoot"][:, 2].min():.3f} {P["RightFoot"][:, 2].min():.3f} vel {vel}')

    def fuente(self, que, rumbo):
        """Ciclo de marcha en el sitio, a 30 fps y con la fase de los pies alineada."""
        if que.startswith('rb:'):
            R, cad, v = en_sitio(*rb(que[3:]))
        else:
            esp = que.endswith('*')
            e, mv, vel = que.rstrip('*').split(':')
            R, cad, v = self.m.saca(e, mv, -rumbo if esp else rumbo, float(vel))
            R, cad = remuestrea(R, cad, (len(cad) - 1) / 60)
            if esp:
                R, cad = espejo(R, cad)
        R, cad = alinea(R, cad)
        return R, cad, v

    def marcha(self, nombre, que, rumbo, vel, baja, pecho, cabeza, cuello, modo, clav, resto=0.45, zancada=None, abre=0.0, resto_cab=0.25):
        R, cad, v = self.fuente(que, rumbo)
        T0 = (len(cad) - 1) / FPS
        # Se reparte entre zancada y cadencia lo que falta para la velocidad pedida
        k = vel / v
        z = zancada or np.clip(k ** 0.6, 0.6, 1.5)
        T = T0 * z * v / vel
        R, cad = mejora_pies(R, cad, rumbo, z, baja, abre)
        R, cad = remuestrea(R, cad, T)
        T = (len(cad) - 1) / FPS
        R, cad = tronco(R, cad, pecho, resto, cabeza, resto_cab, cuello, clav)
        R, cad, W = pon_fusil(R, cad, *modo, dice=nombre)
        R, cad = cierra(R, cad)
        rb_ = np.radians(rumbo)
        self.mete(nombre, R, cad, W, (-np.sin(rb_) * vel, np.cos(rb_) * vel))


CLAV_AP = ((14, 4, -14), (-20, 4, 6))
CLAV_BA = ((10, 0, -4), (-14, 0, 2))


def quieto(H, nombre, pies, cad0, pecho, cabeza, cuello, clav, modo, seg=4.0, cadera=(0, 0, 0), respira=1.0, rodillas=None, punta_pie=None):
    """Pose quieta con respiracion: pies {lado: (posicion tobillo, giro)}."""
    n = int(seg * FPS) + 1
    f = 2 * np.pi * np.arange(n) / (n - 1)
    ident = np.repeat(np.eye(3)[None], n, 0)
    R = {h: ident.copy() for h in ORDEN}
    cad = np.repeat(np.asarray(cad0, float)[None], n, 0)
    cad[:, 2] += 0.0035 * np.sin(f) * respira
    cad[:, 0] += 0.004 * np.sin(f + 0.8) * respira
    R['Hips'] = np.stack([eul(cadera[0], cadera[1], cadera[2] + 0.4 * np.sin(a) * respira) for a in f])
    Rp = np.stack([eul(pecho[0] + 0.5 * np.sin(a + 0.5) * respira, pecho[1] + 1.1 * np.sin(a) * respira, pecho[2]) for a in f])
    for h, w in (('Spine', 0.30), ('Spine1', 0.68), ('Spine2', 1.0)):
        R[h] = mezcla_R(R['Hips'], Rp, np.full(n, w))
    R['Head'] = np.stack([eul(cabeza[0] + 0.5 * np.sin(a) * respira, cabeza[1] - 0.3 * np.sin(a) * respira, cabeza[2]) for a in f])
    R['Neck'] = mezcla_R(Rp @ eul(*cuello), R['Head'], np.full(n, 0.35))
    for s, k in (('Right', 0), ('Left', 1)):
        R[s + 'Shoulder'] = Rp @ eul(*clav[k]) @ np.stack([eul(0, 0, (-1 if s == 'Right' else 1) * 1.0 * np.sin(a) * respira) for a in f])
        for h in ORDEN:
            if h.startswith(s) and ('Arm' in h or 'Hand' in h):
                R[h] = Rp.copy()
    P = C.directo(R, cad)
    for s in ('Left', 'Right'):
        p, g = pies[s]
        rod = np.repeat((np.asarray(rodillas[s], float) if rodillas else np.array([(-0.06 if s == 'Left' else 0.06), 0.4, 0.0]))[None], n, 0)
        ik_pierna(C, R, P, s, np.repeat(np.asarray(p, float)[None], n, 0), rod)
        R[s + 'Foot'] = np.repeat(eul(*g)[None], n, 0)
        R[s + 'ToeBase'] = np.repeat((eul(g[0], 0, 0) if punta_pie and s in punta_pie else eul(*g))[None], n, 0)
    R, cad, W = pon_fusil(R, cad, *modo, dice=nombre)
    R, cad = cierra(R, cad)
    H.mete(nombre, R, cad, W, (0, 0))


def crea():
    H = Hace()
    Z = C.p['LeftFoot'][2]
    # --- De pie, relajado (arma baja) ---
    baja = (en_pecho(*BAJA),)
    normal = {'Left': ((-0.125, 0.055, Z), (12, 0, 0)), 'Right': ((0.125, -0.055, Z), (-24, 0, 0))}
    quieto(H, 'Quieto', normal, (0.0, -0.01, 0.868), (-6, -3, 0), (4, -4, 0), (0, -8, 0), CLAV_BA, baja, cadera=(-8, -1, 0))
    H.marcha('Andar', 'rb:m_walk_neutral', 0, 1.45, 0.012, (-3, -5, 0), (3, -3, 0), (0, -8, 0), baja, CLAV_BA)
    H.marcha('Trotar', 'rb:m_run_neutral', 0, 3.3, 0.015, (2, -13, 0), (2, -5, 0), (0, -12, 0), (en_pecho(*CARRERA),), CLAV_BA, resto=0.7)
    H.marcha('Esprintar', 'rb:m_run_fast_01', 0, 5.6, 0.0, (2, -20, 0), (2, -7, 0), (0, -14, 0), (en_pecho(*CARRERA),), CLAV_BA, resto=0.7)
    # --- Apuntando ---
    ap = (desde_ojo(), None, (0.62, -0.18, -0.70), (-0.30, 0.0, -0.95))
    P_AP, K_AP, U_AP = (-20, -9, 0), (-3, -4, 13), (10, -24, 13)
    tir = {'Left': ((-0.135, 0.150, Z), (4, 0, 0)), 'Right': ((0.120, -0.150, Z), (-38, 0, 0))}
    quieto(H, 'Apuntar', tir, (0.0, 0.0, 0.838), P_AP, K_AP, U_AP, CLAV_AP, ap, cadera=(-24, -3, 0), respira=0.55)
    H.marcha('ApuntarF', 'rb:m_walk_fast_02', 0, 1.9, 0.035, P_AP, K_AP, U_AP, ap, CLAV_AP, resto=0.22, resto_cab=0.08)
    H.marcha('ApuntarB', 'Rushed:BW:1.2', 180, 1.7, 0.03, P_AP, K_AP, U_AP, ap, CLAV_AP, resto=0.22, resto_cab=0.08)
    H.marcha('ApuntarI', 'LegsApart:SR:1.6*', 90, 1.7, 0.025, P_AP, K_AP, U_AP, ap, CLAV_AP, resto=0.22, resto_cab=0.08, zancada=0.86)
    H.marcha('ApuntarD', 'LegsApart:SR:1.6', -90, 1.7, 0.025, P_AP, K_AP, U_AP, ap, CLAV_AP, resto=0.22, resto_cab=0.08, zancada=0.86)
    # --- Agachado: rodilla en tierra quieto, y marcha baja ---
    rod = {'Left': ((-0.140, 0.265, Z), (6, 0, 0)), 'Right': ((0.150, -0.395, Z + 0.075), (-8, -52, 0))}
    rodv = {'Left': (-0.10, 0.5, 0.35), 'Right': (0.10, 0.25, -0.8)}
    P_AG, K_AG, U_AG = (-10, -10, 0), (3, -2, 0), (0, -12, 0)
    quieto(H, 'Agachado', rod, (0.015, -0.045, 0.475), P_AG, K_AG, U_AG, CLAV_BA, (en_pecho(*CUBIERTO),), cadera=(-14, -4, 0), rodillas=rodv, punta_pie=('Right',))
    quieto(H, 'AgachadoApuntar', rod, (0.015, -0.035, 0.480), P_AP, K_AP, U_AP, CLAV_AP, ap, cadera=(-20, -4, 0), rodillas=rodv, punta_pie=('Right',), respira=0.55)
    ag = dict(baja=0.235)
    for suf, que, rumbo, v in (('F', 'rb:m_walk_fast_01', 0, 1.6), ('B', 'Rushed:BW:1.2', 180, 1.4), ('I', 'LegsApart:SR:1.6*', 90, 1.5), ('D', 'LegsApart:SR:1.6', -90, 1.5)):
        za = 0.8 if suf in 'ID' else None
        H.marcha('Agachado' + suf, que, rumbo, v, ag['baja'], (-8, -24, 0), (3, -3, 0), (0, -16, 0), (en_pecho(*BAJA),), CLAV_BA, resto=0.35, zancada=za)
        H.marcha('AgachadoApuntar' + suf, que, rumbo, v, ag['baja'], (-20, -17, 0), K_AP, (10, -28, 13), ap, CLAV_AP, resto=0.2, resto_cab=0.08, zancada=za)
    # --- Pegado a una cobertura alta (de pie) ---
    quieto(H, 'Cubierto', {'Left': ((-0.115, 0.085, Z), (10, 0, 0)), 'Right': ((0.130, -0.060, Z), (-22, 0, 0))}, (0.0, -0.01, 0.845), (-10, -4, 0), (0, -3, 0), (0, -8, 0), CLAV_BA, (en_pecho(*CUBIERTO),), cadera=(-10, -2, 0))
    recarga(H)
    acrobacias(H)
    return H


def recarga(H):
    """La mano izquierda y el arma siguen los clips de primera persona, con el fusil sujeto al pecho."""
    d = pickle.load(open(os.path.join(O, 'poses_fusil.pkl'), 'rb'))
    for nombre in ('Recarga', 'RecargaVacia'):
        cu = d[nombre]
        n = len(cu)
        ident = np.repeat(np.eye(3)[None], n, 0)
        R = {h: ident.copy() for h in ORDEN}
        cad = np.repeat(np.array([[0, 0, 0.86]]), n, 0)
        t = np.linspace(0, 1, n)
        env = np.clip(np.minimum(t / 0.14, (1 - t) / 0.16), 0, 1)
        env = env * env * (3 - 2 * env)
        mira = 13 * np.exp(-((t - 0.42) / 0.26) ** 2)
        Rp = np.stack([eul(-14 + 3 * np.sin(2 * np.pi * a), -6 - 3 * e, 0) for a, e in zip(t, env)])
        for h, w in (('Spine', 0.30), ('Spine1', 0.68), ('Spine2', 1.0)):
            R[h] = mezcla_R(R['Hips'], Rp, np.full(n, w))
        R['Head'] = np.stack([eul(4 * m / 13, -4 - m, 6 * (1 - e)) for m, e in zip(mira, env)])
        R['Neck'] = mezcla_R(Rp @ eul(0, -14, 0), R['Head'], np.full(n, 0.35))
        for s, k in (('Right', 0), ('Left', 1)):
            R[s + 'Shoulder'] = Rp @ eul(*CLAV_BA[k])
            for h in ORDEN:
                if h.startswith(s) and ('Arm' in h or 'Hand' in h):
                    R[h] = Rp.copy()
        P0, R0 = np.array(RECARGA[0]), RECARGA[1]

        def arma(f, P, RR, cu=cu, P0=P0, R0=R0):
            Rc = RR['Spine2'][f]
            A = cu[f]['arma']  # movimiento del arma respecto a su reposo en primera persona
            return mat(Rc @ R0 @ potencia(A[:3, :3][None], 0.75)[0], P['Spine2'][f] + Rc @ (P0 - C.p['Spine2'] + R0 @ (A[:3, 3] * 0.6)))

        def izq(f, cu=cu):
            iv = np.linalg.inv(cu[f]['arma'])
            return AG.pasa('i', iv @ cu[f]['mano_i'], None, {k: [iv @ cu[f][f'{k}{i + 1}_i'] for i in range(3)] for k in DEDOS})
        R, cad, W = pon_fusil(R, cad, arma, izq, (0.50, -0.25, -0.83), (-0.55, -0.10, -0.82), dice=nombre)
        H.mete(nombre, R, cad, W, bucle=False)


def piel(R, cad, P0, N0, J, W):
    """Deforma la malla en todos los fotogramas (n, v, 3)."""
    P = C.directo(R, cad)
    V = np.zeros((len(cad), len(P0), 3))
    for j in range(4):
        for h in np.unique(J[:, j]):
            s = (J[:, j] == h) & (W[:, j] > 0)
            if s.any():
                V[:, s] += W[s, j][None, :, None] * (np.einsum('nij,vj->nvi', R[ORDEN[h]], P0[s] - C.p[ORDEN[h]]) + P[ORDEN[h]][:, None])
    return V


def minimo_z(R, cad):
    P, N, UV, I, M, J, W, mats = malla_soldado(MM1)
    s = np.arange(0, len(P), 3)
    return piel(R, cad, P[s], None, J[s], W[s])[..., 2].min(1)


def malla_soldado(z):
    """Malla con los huesos de la cara juntados en la cabeza."""
    hu, pad = [str(h) for h in z['huesos']], z['padres']

    def dest(i):
        while hu[i] not in RB:
            i = pad[i]
        return C.idx[RB[hu[i]]]
    mapa = np.array([dest(i) for i in range(len(hu))])
    J, W = mapa[z['J']], z['W'].astype(float)
    n = len(J)
    D = np.zeros((n, len(ORDEN)))
    for k in range(4):
        np.add.at(D, (np.arange(n), J[:, k]), W[:, k])
    o = np.argsort(-D, 1)[:, :4]
    w = np.take_along_axis(D, o, 1)
    return z['P'] @ MEDIA, z['N'] @ MEDIA, z['UV'], z['I'], z['M'], np.where(w > 0, o, 0), w / w.sum(1, keepdims=True), [str(m) for m in z['mats']]


def esqueleto(g):
    esq = g.nodo('Esqueleto')
    nod = {}
    for h in ORDEN:
        p = PADRE[h]
        nod[h] = g.nodo(h, esq if p is None else nod[p], T=C.p[h] - (C.p[p] if p else 0), R=np.eye(3))
    return nod


def glb_soldado(npz, pre, ruta, tex, colores):
    g = Glb()
    P, N, UV, I, M, J, W, mats = malla_soldado(np.load(npz))
    mat = []
    for m in mats:
        parte = m.split('_', 1)[1]
        if os.path.exists(os.path.join(tex, f'{pre}_{parte}_color.jpg')):
            t = [g.textura(os.path.join(tex, f'{pre}_{parte}_{q}.jpg')) for q in ('color', 'normal', 'orm')]
            mat.append(g.material(parte.capitalize(), rug=1.0, metal=1.0, t_color=t[0], t_normal=t[1], t_orm=t[2]))
        else:
            c, ru, me = colores.get(parte, ((0.02, 0.02, 0.022), 0.5, 0.6))
            mat.append(g.material(parte, (*c, 1), ru, me))
    nod = esqueleto(g)
    pl = g.piel(pre, [nod[h] for h in ORDEN], [mat4(C.p[h]) for h in ORDEN])
    partes = []
    for k in range(len(mats)):
        t = I[M == k]
        u, inv = np.unique(t, return_inverse=True)
        partes.append(dict(P=P[u], N=N[u], UV=UV[u], I=inv.reshape(-1, 3), J=J[u], W=W[u], mat=mat[k]))
    g.nodo(pre, malla=g.malla(pre, partes), piel=pl)
    g.guarda(ruta)
    print(ruta, os.path.getsize(ruta) // 1024, 'KB', len(I), 'triangulos')


def mat4(p):
    m = np.eye(4)
    m[:3, 3] = p
    return m


def glb_clips(H, ruta):
    """Esqueleto con todos los clips (y una malla minima para que cuente como modelo animado)."""
    g = Glb()
    nod = esqueleto(g)
    pl = g.piel('Clips', [nod[h] for h in ORDEN], [mat4(C.p[h]) for h in ORDEN])
    m = g.material('Nada')
    J = np.zeros((3, 4), int)
    W = np.tile([1.0, 0, 0, 0], (3, 1))
    g.nodo('Clips', malla=g.malla('Clips', [dict(P=np.array([[0, 0, .9], [.01, 0, .9], [0, 0, .91]]), N=np.tile([0, 1.0, 0], (3, 1)), UV=np.zeros((3, 2)), I=np.array([[0, 1, 2]]), J=J, W=W, mat=m)]), piel=pl)
    for n, (R, cad, Wf, b) in H.clips.items():
        t = np.arange(len(cad)) / FPS
        pis = {}
        for h in ORDEN:
            p = PADRE[h]
            loc = R[h] if p is None else np.einsum('nji,njk->nik', R[p], R[h])
            pis[nod[h]] = (cad if p is None else None, loc, None)
        g.clip(n, t, pis)
    g.guarda(ruta)
    print(ruta, os.path.getsize(ruta) // 1024, 'KB')


def acrobacias(H):
    """Voltereta y salto de Quaternius (CC0), con el arma sujeta al pecho."""
    g = GlbLee(os.path.join(DES, 'ual', 'ual1', 'Universal Animation Library[Standard]', 'Unreal-Godot', 'UAL1_Standard.glb'))
    for nombre, clip, a, b in (('Voltereta', 'Roll', 0, None), ('SaltoSube', 'Jump_Start', 0, None), ('SaltoAire', 'Jump_Loop', 0, None), ('SaltoCae', 'Jump_Land', 0, None)):
        R, cad, k = lee_ual(g, clip, C)
        R = {h: v[a:b] for h, v in R.items()}
        cad = cad[a:b].copy()
        P = C.directo(R, cad)
        d = cad[-1] - cad[0]
        print('  ', clip, len(cad), 'avance', d.round(2), 'cadera z', cad[:, 2].min().round(2), cad[:, 2].max().round(2), 'pie min', min(P['LeftFoot'][:, 2].min(), P['RightFoot'][:, 2].min()).round(3))
        n = len(cad)
        Rp = R['Spine2']
        for s, q in (('Right', 0), ('Left', 1)):
            R[s + 'Shoulder'] = Rp @ eul(*CLAV_BA[q])
        cad[:, :2] = cad[:, :2] - np.linspace(0, 1, n)[:, None] * d[:2] - cad[0, :2]
        corr = C.p['LeftFoot'][2] - min(P['LeftFoot'][:, 2].min(), P['RightFoot'][:, 2].min()) if nombre in ('SaltoCae', 'SaltoSube') else 0
        cad[:, 2] += corr
        if nombre == 'Voltereta':
            alza = np.maximum(0.004 - minimo_z(R, cad), 0)
            cad[:, 2] += gaussian_filter1d(alza, 2.0)
            cad[:, 2] += np.maximum(-0.01 - minimo_z(R, cad), 0)
        R, cad, W = pon_fusil(R, cad, *( (en_pecho(*CARRERA),) if nombre == 'Voltereta' else (en_pecho(*BAJA),)), dice=nombre)
        H.mete(nombre, R, cad, W, bucle=(nombre == 'SaltoAire'))


if __name__ == '__main__':
    TX, SAL = sys.argv[2], sys.argv[3]
    H = crea()
    pickle.dump({'clips': H.clips, 'vel': H.vel}, open(os.path.join(O, 'clips_soldado.pkl'), 'wb'))
    os.makedirs(SAL, exist_ok=True)
    for f, pre in (('mm01', 'heroe'), ('mm04', 'enemigo1'), ('mm03', 'enemigo2')):
        glb_soldado(os.path.join(O, f + '.npz'), pre, os.path.join(SAL, {'heroe': 'Heroe', 'enemigo1': 'EnemigoA', 'enemigo2': 'EnemigoB'}[pre] + '.glb'), TX, {'combat_knife': ((0.02, 0.02, 0.022), 0.55, 0.3), 'pistol': ((0.02, 0.02, 0.022), 0.45, 0.6)})
    glb_clips(H, os.path.join(SAL, 'Clips.glb'))
    # Datos para el constructor de la plantilla: velocidad de cada marcha y encaje del fusil en la mano derecha
    import json
    from glb import A_GLTF
    Rm, mu, _ = AG.der
    S = mat(Rm.T, -Rm.T @ mu)
    Ri, mi, _ = AG.izq
    q = Rot.from_matrix(A_GLTF @ S[:3, :3] @ A_GLTF.T)
    e = lambda R_: [float(v) for v in Rot.from_matrix(A_GLTF @ R_ @ A_GLTF.T).as_quat()]  # noqa: E731
    json.dump({'velocidad': {n: [v[0], v[1]] for n, v in H.vel.items()}, 'duracion': {n: (len(c[1]) - 1) / FPS for n, c in H.clips.items()}, 'bucle': {n: bool(c[3]) for n, c in H.clips.items()},
               'encaje': {'pos': [float(v) for v in A_GLTF @ S[:3, 3]], 'quat': [float(v) for v in q.as_quat()]},
               'mano_izq': {'pos': [float(v) for v in A_GLTF @ mi], 'quat': e(Ri)}}, open(os.path.join(SAL, 'soldados.json'), 'w'), indent=1)
