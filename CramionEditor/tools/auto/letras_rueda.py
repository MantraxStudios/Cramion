# Letras en relieve del flanco y costillas de los neumaticos -> trabajo/v/letras_del.npz y letras_tras.npz (las recoge rueda_v1.py)
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); from rutas import *
import sys, math, numpy as np
from solidos import *; from faros import letras, relieve, orienta, remuestrea_fino
R0, RL0, AN0 = .384, .3035, .280
pf = np.array([(.1217, R0 - .0032), (.1262, R0 - .0050), (.1300, R0 - .0085), (.1330, R0 - .0135), (.1352, R0 - .0190), (.1354, R0 - .0196), (.1378, R0 - .0265), (.1396, R0 - .0340), (.1400, R0 - .0420), (.1394, R0 - .0500), (.1378, R0 - .0580), (.1372, R0 - .0600), (.1392, R0 - .0625), (.1398, R0 - .0650), (.1386, R0 - .0680), (.1345, R0 - .0720)])
for eje, R1, RL1, AN1, medida in (('del', .343, .2585, .245, '245/35 ZR20'), ('tras', .356, .2705, .305, '305/30 ZR21')):
    r = np.where(pf[:, 1] < RL0, pf[:, 1] * RL1 / RL0, RL1 + (pf[:, 1] - RL0) * (R1 - RL1) / (R0 - RL0))[::-1]; x = (pf[:, 0] * AN1 / AN0)[::-1]; fx = lambda q: np.interp(q, r, x)
    alto = R1 - RL1; V, T = [], []; b = 0
    def arco(texto, rm, h, centro, relieve_, fuente=LETRA, hueco=.22):
        global b
        def sup(q):      # q = (x a lo largo, y hacia fuera) en metros sobre el arco; de pie hacia fuera
            rr = rm + q[:, 1]; a = centro - q[:, 0] / rm; e = 1e-4; p = np.stack([fx(rr), rr * np.cos(a), rr * np.sin(a)], 1); pend = (fx(rr + e) - fx(rr - e)) / (2 * e); n = np.stack([np.ones(len(rr)), -pend * np.cos(a), -pend * np.sin(a)], 1); return p, n / np.linalg.norm(n, axis=1, keepdims=True)
        for g in letras(texto, h, 0, fuente=fuente, hueco=hueco):
            if not g: continue
            g = sorted(g, key=lambda c: -abs(area2(c))); g = [remuestrea_fino(c, .003) for c in g]; v, t = relieve(g[0], g[1:], relieve_, sup); t = orienta(v, t); V.append(v); T.append(t + b); b += len(v)
    F = ASSETS + 'Fuentes/Barlow-SemiBold.ttf'; medio = RL1 + alto * .52
    for k in range(2): arco('CRAMION', medio - .0085, .0175, k * math.pi + .25, .0009, hueco=.55); arco('SPORT GT', medio - .006, .0125, k * math.pi + .25 - .92, .0007, fuente=F, hueco=.20); arco(medida, medio - .0055, .0110, k * math.pi + .25 + .95, .0006, fuente=F, hueco=.16)
    arco('TREADWEAR 200  TRACTION AA  TEMPERATURE A', RL1 + alto * .245, .0042, 1.35, .0004, fuente=F, hueco=.10); arco('MAX LOAD 690 KG  MAX PRESS 340 KPA  RADIAL TUBELESS', RL1 + alto * .245, .0042, 4.5, .0004, fuente=F, hueco=.10)
    V, T = np.concatenate(V), np.concatenate(T); np.savez(TRABAJO + f'v/letras_{eje}.npz', v=V, t=T); print(eje, len(T), 'triangulos', V.min(0).round(3), V.max(0).round(3))
