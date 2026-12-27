# Saca ciclos de andar limpios (rectos, a velocidad constante y que cierran en bucle) de las capturas de 100STYLE.
import csv
import os

import numpy as np
from scipy.ndimage import gaussian_filter1d
from scipy.spatial.transform import Rotation as Rot

import bvh
from cuerpo import *  # noqa: F403


def cortes(raiz):
    return {r['STYLE_NAME']: r for r in csv.DictReader(open(os.path.join(raiz, 'Frame_Cuts.csv')))}


def mezcla_R(A, B, w):
    """Mezcla lotes de giros por cuaterniones (w: 0 = A)."""
    qa, qb = Rot.from_matrix(A).as_quat(), Rot.from_matrix(B).as_quat()
    s = np.sign((qa * qb).sum(1, keepdims=True))
    s[s == 0] = 1
    q = qa * (1 - w)[:, None] + qb * s * w[:, None]
    return Rot.from_quat(q / np.linalg.norm(q, axis=1, keepdims=True)).as_matrix()


class Marcha:
    def __init__(self, cuerpo, raiz):
        self.c, self.raiz, self.cor = cuerpo, raiz, cortes(raiz)
        self.mem = {}

    def abre(self, estilo, mov):
        if (estilo, mov) not in self.mem:
            q = self.cor[estilo]
            s = lee_bvh(os.path.join(self.raiz, estilo, f'{estilo}_{mov}.bvh'), int(q[mov + '_START']), int(q[mov + '_STOP']), bvh)
            R, cad, k = pasa(self.c, s, BVH_MAPA, BVH_PUNTA)
            P = self.c.directo(R, cad)
            v = np.gradient(gaussian_filter1d(cad, 18, axis=0), axis=0) * 60
            x = gaussian_filter1d(P['RightUpLeg'] - P['LeftUpLeg'], 18, axis=0)
            hom = gaussian_filter1d(P['RightArm'] - P['LeftArm'], 18, axis=0)
            y_cad = np.unwrap(np.arctan2(x[:, 1], x[:, 0]))
            y_hom = np.unwrap(np.arctan2(hom[:, 1], hom[:, 0]))
            self.mem[(estilo, mov)] = (R, cad, P, v, y_cad, y_hom)
        return self.mem[(estilo, mov)]

    def busca(self, estilo, mov, rumbo, vel, largo=(0.75, 1.5), giro_max=9, dice=''):
        """rumbo: direccion del avance respecto al frente del cuerpo, en grados (0 delante, 90 izquierda, 180 atras, -90 derecha)."""
        R, cad, P, v, yc, yh = self.abre(estilo, mov)
        n = len(cad)
        sp = np.hypot(v[:, 0], v[:, 1])
        dirv = np.unwrap(np.arctan2(v[:, 1], v[:, 0]) - np.pi / 2)  # 0 = +Y
        rel = (np.degrees(dirv - yc) - rumbo + 180) % 360 - 180
        # pose en el marco de la cadera
        c, s = np.cos(-dirv), np.sin(-dirv)
        J = np.stack([P[h] - cad * np.array([1, 1, 0]) for h in ('LeftFoot', 'RightFoot', 'LeftToeBase', 'RightToeBase', 'LeftLeg', 'RightLeg', 'Spine2', 'Head', 'Hips')], 1)
        Q = J.copy()
        Q[..., 0] = J[..., 0] * c[:, None] - J[..., 1] * s[:, None]
        Q[..., 1] = J[..., 0] * s[:, None] + J[..., 1] * c[:, None]
        V = np.gradient(Q, axis=0) * 60
        F = np.concatenate([Q.reshape(n, -1) * 10, V.reshape(n, -1) * 0.8], 1)
        mejor = None
        for L in range(int(largo[0] * 60), int(largo[1] * 60) + 1, 1):
            a = np.arange(30, n - L - 30, 2)
            e = np.linalg.norm(F[a] - F[a + L], axis=1)
            gi = np.abs(np.degrees(dirv[a + L] - dirv[a]))
            m = sp[a + L // 2]
            r = np.abs(rel[a + L // 2])
            e = e + 0.25 * np.clip(gi - 3, 0, None) + 5.0 * np.abs(m - vel) / vel + 0.05 * np.clip(r - 12, 0, None) + 0.02 * np.abs(np.degrees(yc[a + L] - yc[a]))
            e[(gi > giro_max) | (r > 40)] = 1e9
            k = int(np.argmin(e))
            if mejor is None or e[k] < mejor[0]:
                mejor = (float(e[k]), int(a[k]), L)
        e, a, L = mejor
        w = np.median(sp[a:a + L])
        print(f'CICLO {dice or estilo + "_" + mov} rumbo {rumbo}: error {e:.2f} inicio {a} largo {L / 60:.2f} s vel {w:.2f} m/s cuerpo-rumbo {np.median(rel[a:a + L]):.0f}')
        return a, L

    def saca(self, estilo, mov, rumbo, vel, funde=0.22, **k):
        """Clip en el sitio y en bucle a 60 fps: R, cadera (centrada), velocidad media."""
        a, L = self.busca(estilo, mov, rumbo, vel, **k)
        R, cad, P, v, yc, yh = self.abre(estilo, mov)
        nb = int(L * funde)
        d = cad[a + L] - cad[a]
        ang = np.arctan2(d[1], d[0]) - np.pi / 2 - np.radians(rumbo)
        i = np.arange(L + 1)
        w = np.clip((i - (L - nb)) / nb, 0, 1)
        w = w * w * (3 - 2 * w)
        lin = np.outer(i / L, d * np.array([1, 1, 0]))
        c0 = cad[a + i] - lin - cad[a] * np.array([1, 1, 0])
        c1 = cad[a + i - L] + d * np.array([1, 1, 0]) - lin - cad[a] * np.array([1, 1, 0])
        cc = c0 * (1 - w)[:, None] + c1 * w[:, None]
        RR = {h: mezcla_R(R[h][a + i], R[h][a + i - L], w) for h in ORDEN}
        M = Rot.from_euler('z', -ang).as_matrix()
        RR = {h: M @ r for h, r in RR.items()}
        cc = cc @ M.T
        cc[:, :2] -= cc[:-1, :2].mean(0)
        return RR, cc, np.linalg.norm(d[:2]) / (L / 60)


def remuestrea(R, cad, seg, fps=30, n=None):
    """Lleva un clip a `seg` segundos y `fps`."""
    m = len(cad)
    n = n or int(round(seg * fps)) + 1
    t = np.linspace(0, m - 1, n)
    i = np.minimum(t.astype(int), m - 2)
    f = t - i
    return {h: mezcla_R(r[i], r[i + 1], f) for h, r in R.items()}, cad[i] * (1 - f)[:, None] + cad[i + 1] * f[:, None]


def ajusta_pies(cuerpo, R, cad, zancada=1.0, rumbo=0.0, baja=0.0, piso=None, abre=0.0):
    """Escala la zancada en la direccion del avance, baja la cadera y rehace las piernas; el pie de apoyo queda a la altura del suelo."""
    P = cuerpo.directo(R, cad)
    d = np.array([-np.sin(np.radians(rumbo)), np.cos(np.radians(rumbo)), 0])
    R = dict(R)
    zt = cuerpo.p['LeftFoot'][2]
    pies = {}
    alto = np.minimum(P['LeftFoot'][:, 2], P['RightFoot'][:, 2])
    corr = zt - np.percentile(alto, 12) if piso is None else piso
    cad2 = cad.copy()
    cad2[:, 2] += corr - baja
    for s in ('Left', 'Right'):
        q = P[s + 'Foot'].copy()
        q[:, 2] += corr
        q[:, 2] = np.maximum(q[:, 2], zt - 0.004)
        av = (q - cad * np.array([1, 1, 0])) @ d
        q = q + np.outer(av * (zancada - 1), d)
        q[:, 0] += (-abre if s == 'Left' else abre)
        pies[s] = q
    P2 = cuerpo.directo(R, cad2)
    for s in ('Left', 'Right'):
        pie_R = R[s + 'Foot'].copy()
        rod = P2[s + 'Leg'] - P2[s + 'UpLeg']
        ik_pierna(cuerpo, R, P2, s, pies[s], rod + np.array([0, 0.25 * baja / 0.3, 0]))
        R[s + 'Foot'] = pie_R
    return R, cad2


def simetriza_bucle(R, cad):
    """La ultima clave igual que la primera."""
    for h in R:
        R[h][-1] = R[h][0]
    cad[-1] = cad[0]
    return R, cad
