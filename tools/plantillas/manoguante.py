# Geometria comun del guante: marcos de los dedos y coordenadas (hueso, avance, angulo) de cualquier punto.
import json

import numpy as np

DEDOS = ('pulgar', 'indice', 'corazon', 'anular', 'menique')


def uni(x):
    return x / np.maximum(np.linalg.norm(x, axis=-1, keepdims=True), 1e-9)


def paso(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


class Mano:
    """Articulaciones del brazo derecho (mirando a +Y) a partir de brazo.json."""

    def __init__(self, ruta):
        J = {k: np.array(v, float) for k, v in json.load(open(ruta)).items()}
        self.muneca = J['muneca']
        eje = uni(J['codo'] - J['muneca'])
        self.codo = self.muneca + eje * 0.245
        self.hombro = self.codo + uni(np.array([-0.055, -0.002, 0.265])) * 0.285
        atras = {'indice': 0.017, 'corazon': 0.019, 'anular': 0.015, 'menique': 0.010}
        self.dedo = {}
        for d in DEDOS[1:]:
            p = J[d].copy()
            m = p[0] + uni(self.muneca - p[0]) * atras[d]
            self.dedo[d] = np.array([m, p[1], p[2], p[3]])
        p = J['pulgar']
        cmc = p[1] + uni(self.muneca - p[1]) * 0.046 + np.array([-0.004, 0, 0])
        self.dedo['pulgar'] = np.array([cmc, p[1], p[2], p[3]])
        l = uni(self.dedo['indice'][0] - self.dedo['menique'][0])  # del menique al indice
        d = uni(self.dedo['corazon'][0] - self.muneca)
        dor = uni(np.cross(l, d))
        if dor[0] < 0:
            dor = -dor
        self.lateral, self.largo, self.dorso = l, d, dor
        # Eje de flexion de cada dedo: gira la punta hacia la palma.
        self.eje = {}
        for k in DEDOS[1:]:
            q = self.dedo[k]
            f = uni(q[3] - q[0])
            e = uni(l - f * np.dot(l, f))
            if np.dot(np.cross(e, f), -dor) < 0:
                e = -e
            self.eje[k] = e
        # El pulgar dobla hacia la palma y el indice.
        q = self.dedo['pulgar']
        f = uni(q[3] - q[1])
        hacia = uni((self.dedo['indice'][0] + self.dedo['corazon'][0]) / 2 - dor * 0.03 - q[2])
        self.eje['pulgar'] = uni(np.cross(f, hacia))
        self.huesos = []
        for k in DEDOS:
            q = self.dedo[k]
            for i in range(3):
                self.huesos.append((k, i, q[i], q[i + 1]))

    def coord(self, P):
        """Por punto: dedo (0..4 o -1 si palma), tramo, t en el tramo, distancia al eje, angulo (0 = dorso, pi = palma), u avance en mm desde la base."""
        n = len(P)
        mejor = np.full(n, 1e9)
        dedo = np.full(n, -1, int)
        tramo = np.zeros(n, int)
        tt = np.zeros(n)
        dist = np.zeros(n)
        ang = np.zeros(n)
        for k, i, a, b in self.huesos:
            ab = b - a
            L = np.linalg.norm(ab)
            f = ab / L
            t = np.clip((P - a) @ f / L, -0.25 if i == 0 else 0, 1.6 if i == 2 else 1)
            c = a + np.outer(t * L, f)
            r = P - c
            d = np.linalg.norm(r, axis=1)
            q = d < mejor
            mejor = np.where(q, d, mejor)
            e = self.eje[k]
            dorso = np.cross(f, e)  # hacia fuera de la palma
            palma = -dorso
            if np.dot(np.cross(e, f), palma) < 0:
                dorso = -dorso
            x = r @ dorso
            y = r @ e
            an = np.arctan2(y, x)
            dedo[q] = DEDOS.index(k)
            tramo[q] = i
            tt[q] = t[q]
            dist[q] = d[q]
            ang[q] = an[q]
        return dedo, tramo, tt, dist, ang


def rect_redondo(x, y, a, b, r):
    """Distancia con signo (negativa dentro) a un rectangulo redondeado de semiejes a, b."""
    qx = np.abs(x) - a + r
    qy = np.abs(y) - b + r
    return np.minimum(np.maximum(qx, qy), 0) + np.hypot(np.maximum(qx, 0), np.maximum(qy, 0)) - r


def guante(mano, P, N):
    """Campos del guante en puntos P (normal N): material y altura en metros.
    Devuelve dict con: alto (m), palma (0..1), proteccion (0..1), costura (0..1), refuerzo (0..1), correa (0..1)."""
    dedo, tramo, t, dist, ang = mano.coord(P)
    n = len(P)
    rel = P - mano.muneca
    h_l = rel @ mano.largo * 1000      # mm desde la muneca hacia los dedos
    h_t = rel @ mano.lateral * 1000    # mm hacia el indice
    hacia_dorso = N @ mano.dorso
    # avance en mm a lo largo de cada dedo desde su nudillo
    largos = {k: np.linalg.norm(np.diff(mano.dedo[k], axis=0), axis=1) * 1000 for k in DEDOS}
    av = np.zeros(n)
    for j, k in enumerate(DEDOS):
        for i in range(3):
            q = (dedo == j) & (tramo == i)
            av[q] = largos[k][:i].sum() + t[q] * largos[k][i]
    Ltot = np.array([largos[k].sum() for k in DEDOS])[np.maximum(dedo, 0)]
    L1 = np.array([largos[k][0] for k in DEDOS])[np.maximum(dedo, 0)]
    L2 = np.array([largos[k][1] for k in DEDOS])[np.maximum(dedo, 0)]
    en_dedo = paso(12, 20, av) * (dedo > 0) + paso(26, 34, av) * (dedo == 0)
    arco = ang * np.maximum(dist, 0.006) * 1000  # mm alrededor del dedo desde el dorso
    # Palma: por el angulo en los dedos, por la normal en la mano
    p_dedo = paso(1.45, 1.55, np.abs(ang))
    lado = hacia_dorso
    p_mano = paso(0.08, -0.02, lado)
    palma = p_dedo * en_dedo + p_mano * (1 - en_dedo)
    antebrazo = paso(-6, -12, h_l)
    palma = palma * (1 - antebrazo)
    # Costuras: a los lados de los dedos y en el borde de la palma
    cos_d = np.exp(-(((np.abs(ang) - 1.5) * np.maximum(dist, 0.006) * 1000) / 0.55) ** 2)
    cos_m = np.exp(-((lado - 0.03) / 0.045) ** 2) * (h_l > -4)
    costura = cos_d * en_dedo + cos_m * (1 - en_dedo)
    # Costura transversal en la yema y en la base de los dedos
    tip = Ltot - 21
    c_tip = np.exp(-((av - tip) / 0.5) ** 2) * en_dedo * (dedo >= 0)
    costura = np.maximum(costura, c_tip * 0.9)
    refuerzo = paso(-0.5, 0.8, av - tip) * en_dedo
    alto = np.zeros(n)
    prot = np.zeros(n)
    # Placas del dorso de los dedos: falange proximal y media, con nervios
    for j in range(1, 5):
        q = dedo == j
        a0, a1 = L1[q] * 0.60, L1[q] * 0.97
        x = av[q] - (a0 + a1) / 2
        d1 = rect_redondo(x, arco[q], (a1 - a0) / 2, 6.2 if j < 4 else 5.2, 3.0)
        b0, b1 = L1[q] + 4.0, L1[q] + L2[q] * 0.86
        x2 = av[q] - (b0 + b1) / 2
        d2 = rect_redondo(x2, arco[q], (b1 - b0) / 2, 5.6 if j < 4 else 4.8, 2.6)
        p1 = paso(0.35, -0.75, d1)
        p2 = paso(0.35, -0.75, d2)
        nerv = 0.5 + 0.5 * np.cos(av[q] * 2 * np.pi / 3.1)
        z = np.maximum(p1, p2)
        alto[q] += z * 1.35 + z * 0.45 * paso(0.35, 0.65, nerv) * paso(-0.5, -1.6, np.minimum(d1, d2))
        prot[q] = np.maximum(prot[q], z)
    # Protector de nudillos: una pieza sobre las cuatro cabezas de los metacarpianos
    for j, k in enumerate(DEDOS[1:], 1):
        c = mano.dedo[k][0]
        r = P - c
        x = r @ mano.largo * 1000
        y = r @ mano.lateral * 1000
        z = r @ mano.dorso * 1000
        ancho = 9.6 if j < 4 else 8.4
        dd = rect_redondo(x + 1.0, y, 12.5, ancho, 5.5)
        m = (hacia_dorso > 0.25) & (z > 0)
        cup = paso(0.5, -1.4, dd) * m
        bulto = np.sqrt(np.clip(1 - (np.hypot(x + 1, y * 1.15) / 15.0) ** 2, 0, 1))
        al = cup * (1.7 + 2.0 * bulto)
        # surcos
        surco = np.exp(-((np.abs(y) - ancho * 0.42) / 0.55) ** 2) * paso(9.5, 7.0, np.abs(x + 1.0)) * cup
        al = al - 0.7 * surco
        alto = np.maximum(alto, al)
        prot = np.maximum(prot, cup)
    # Puente entre nudillos (la base del protector)
    c = (mano.dedo['indice'][0] + mano.dedo['menique'][0] + mano.dedo['corazon'][0] + mano.dedo['anular'][0]) / 4
    r = P - c
    x = r @ mano.largo * 1000
    y = r @ mano.lateral * 1000
    curva = 0.0045 * (y + 3) ** 2
    dd = rect_redondo(x + 8.5 + curva, y, 8.5, 33.0, 6.0)
    m = paso(0.15, 0.35, hacia_dorso)
    base = paso(0.5, -1.2, dd) * m
    alto = np.maximum(alto, base * 1.15)
    prot = np.maximum(prot, base)
    # Correa de la muneca (velcro) y ribete del puno
    corr = paso(0.4, -0.6, np.abs(h_l + 13.0) - 11.5)
    alto = np.maximum(alto, corr * 1.5)
    rib = paso(0.4, -0.6, np.abs(h_l + 46.0) - 3.0)
    alto = np.maximum(alto, rib * 0.9)
    # Acolchado de la palma: tres almohadillas bajas
    for cx, cy, ax, ay in ((62, 6, 9, 26), (28, -14, 17, 11), (30, 17, 15, 10)):
        d = rect_redondo(h_l - cx, h_t - cy, ax, ay, 6)
        alto = np.maximum(alto, paso(0.5, -2.0, d) * 1.1 * p_mano * (1 - en_dedo))
    # Refuerzo de la yema
    alto = np.maximum(alto, refuerzo * 0.45)
    # Costura: surco con dos labios
    alto = alto * (1 - 0.85 * costura) + 0.35 * np.clip(costura * 2 - costura ** 2 * 2.2, -1, 1)
    puntada = costura * (np.sin(np.where(en_dedo > 0.5, av, h_l + h_t * 0.6) * 2 * np.pi / 2.4) > 0.1)
    return dict(alto=alto * 0.001, palma=palma, prot=prot, costura=costura, puntada=puntada, refuerzo=refuerzo, correa=corr, ribete=rib,
                en_dedo=en_dedo, av=av, arco=arco, h_l=h_l, h_t=h_t, dorso=hacia_dorso)
