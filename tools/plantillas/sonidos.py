# Sonidos de las plantillas de accion: recorta, limpia y mezcla grabaciones CC0 y calcula los que faltan.
#   python -I sonidos.py <armas: Prepared SFX Library> <oga: paquetes de OpenGameArt> <salida accion/Sonidos> [grupo...]
# grupos: armas recarga impactos pasos cuerpo interfaz ambiente
import os
import sys

import numpy as np
import soundfile as sf
from scipy import signal as sg

AR, OG, S = sys.argv[1:4]
R = 48000
os.makedirs(S, exist_ok=True)


def lee(f, mono=True):
    a, r = sf.read(f, always_2d=True)
    a = a.mean(1) if mono else a
    if r != R:
        g = np.gcd(r, R)
        a = sg.resample_poly(a, R // g, r // g, axis=0)
    return a.astype(np.float64)


def oga(f):
    return lee(os.path.join(OG, f))


def corta(a, t0, t1, ent=0.002, sal=0.05):
    a = a[max(0, int(t0 * R)):int(t1 * R)].copy()
    n, m = max(1, int(ent * R)), max(1, min(int(sal * R), len(a)))
    a[:n] *= np.linspace(0, 1, n)
    a[-m:] *= np.linspace(1, 0, m) ** 1.5
    return a


def ataque(a, desde=0.0, umbral=0.25):
    """Muestra del primer ataque tras `desde` s."""
    h = 48
    e = np.abs(a[int(desde * R):])
    e = e[:len(e) // h * h].reshape(-1, h).max(1)
    return int(desde * R) + int(np.argmax(e > umbral * e.max())) * h


def paso_alto(a, f, o=2):
    return sg.sosfilt(sg.butter(o, f, 'high', fs=R, output='sos'), a)


def paso_bajo(a, f, o=2):
    return sg.sosfilt(sg.butter(o, f, 'low', fs=R, output='sos'), a)


def banda(a, f0, f1, o=2):
    return sg.sosfilt(sg.butter(o, (f0, f1), 'band', fs=R, output='sos'), a)


def norma(a, pico=0.89):
    return a / (np.abs(a).max() + 1e-9) * pico


def satura(a, g):
    return np.tanh(a * g) / np.tanh(g)


def tono(a, k):
    """Cambia el tono (y la duracion) k veces."""
    n = int(len(a) / k)
    return np.interp(np.arange(n) * k, np.arange(len(a)), a)


def pon(d, a, t, g=1.0):
    i = int(t * R)
    if i + len(a) > len(d):
        d = np.concatenate([d, np.zeros(i + len(a) - len(d))])
    d[i:i + len(a)] += a * g
    return d


def guarda(n, a, pico=0.89, q=0.5):
    a = norma(a, pico) if pico else a
    # por trozos: el codificador de libsndfile falla con bloques largos
    with sf.SoundFile(os.path.join(S, n + '.ogg'), 'w', R, 1 if a.ndim == 1 else a.shape[1], format='OGG', subtype='VORBIS') as f:
        for i in range(0, len(a), 4096):
            f.write(a[i:i + 4096].astype(np.float32))


def rng(s):
    return np.random.default_rng(s)


def golpe_grave(dur, f0, f1, cae):
    t = np.arange(int(dur * R)) / R
    f = f1 + (f0 - f1) * np.exp(-t / (cae * 0.5))
    return np.sin(2 * np.pi * np.cumsum(f) / R) * np.exp(-t / cae)


def bucle(a, cruce):
    """Bucle sin costura: funde el final con el principio."""
    n = int(cruce * R)
    c, f = a[:-n].copy(), a[-n:]
    w = np.linspace(0, 1, n)
    w = w[:, None] if a.ndim == 2 else w
    c[:n] = c[:n] * np.sqrt(w) + f * np.sqrt(1 - w)
    return c


# --- Armas -------------------------------------------------------------------
def disparo(f, t, dur=1.25, tn=1.0, grave=0.5, bajos=(150, 46, 0.075), sat=2.2, corte=None):
    a = lee(os.path.join(AR, f))
    i = ataque(a, t - 0.06, 0.3)
    a = corta(a, i / R - 0.0015, i / R + dur + 0.2, 0.0008, 0.5)
    a = paso_alto(a, 38)
    if tn != 1:
        a = tono(a, tn)
    a = satura(norma(a, 1), sat)
    if corte:
        a = paso_bajo(a, corte)
    g = golpe_grave(0.4, *bajos)
    a = pon(a, g, 0, grave * np.abs(a).max())
    return corta(a, 0, min(dur, len(a) / R), 0.0004, 0.45)


def armas():
    F = [('AR-15/D_32P.wav', 0.70, 1.0), ('AR-15/D_32P.wav', 5.64, 1.0), ('AR-15/D_32P.wav', 0.70, 1.035), ('AR-15/D_32P.wav', 5.64, 0.968)]
    for k, (f, t, tn) in enumerate(F):
        guarda(f'fusil_{k + 1}', disparo(f, t, 1.1, tn))
    for k, (t, tn) in enumerate(((1.40, 1.0), (6.44, 1.0), (10.66, 1.0))):
        guarda(f'pistola_{k + 1}', disparo('Walther PPQ/X_39P.wav', t, 0.95, tn, 0.36, (190, 62, 0.05), 1.8))
    for k, (t, tn) in enumerate(((0.61, 1.0), (3.25, 1.0), (6.02, 1.02), (9.15, 0.98))):
        guarda(f'enemigo_{k + 1}', disparo('AK-47/C_28P.wav', t, 1.15, tn, 0.38, (130, 44, 0.08), 1.7))
    for k, (f, t) in enumerate((('AR-15/D_24P.wav', 3.91), ('AK-47/C_31P.wav', 0.33), ('AK-47/C_31P.wav', 4.41))):
        guarda(f'lejos_{k + 1}', disparo(f, t, 1.7, 1.0, 0.18, (110, 40, 0.1), 1.3, 5200))
    seco = corta(oga('sfx100b/x/sfx100v2_switch_01.ogg'), 0, 0.2)
    guarda('seco', pon(paso_alto(seco, 500), corta(oga('clip2/clipload2.wav'), 0.065, 0.13), 0.004, 0.5), 0.6)


def modos(fs, taus, gs, dur, sem, ruido=0.0):
    t = np.arange(int(dur * R)) / R
    r = rng(sem)
    a = sum(g * np.sin(2 * np.pi * f * t + r.uniform(0, 6.28)) * np.exp(-t / q) for f, q, g in zip(fs, taus, gs))
    if ruido:
        a = a + ruido * r.standard_normal(len(t)) * np.exp(-t / 0.0012)
    a[:24] *= np.linspace(0, 1, 24)
    return a


def recarga():
    c1, c2 = oga('clip1/clipload1.wav'), oga('clip2/clipload2.wav')
    fus, pis, pis2 = oga('recarga_fusil/a.wav'), oga('recarga_pist/a.wav'), oga('recarga_pist2/a.wav')
    g2 = oga('recargas/x/gun_reload.2.ogg')
    rop = norma(paso_alto(oga('sfx100/x/noise_02.ogg'), 700))
    # sacar el cargador: pulsador, tiron y roce
    a = pon(np.zeros(int(0.34 * R)), corta(c2, 0.065, 0.20), 0.0, 0.55)
    a = pon(a, corta(paso_alto(c1, 160), 0.09, 0.25), 0.045, 0.9)
    a = pon(a, corta(rop, 0.10, 0.36, 0.03, 0.12), 0.03, 0.10)
    guarda('cargador_fuera', a, 0.72)
    # meterlo: roce, tope y palmada
    i = ataque(g2, 0.62, 0.4)
    a = pon(np.zeros(int(0.36 * R)), corta(rop, 0.12, 0.26, 0.02, 0.05), 0.0, 0.10)
    a = pon(a, corta(c1, 0.085, 0.26), 0.075, 1.0)
    a = pon(a, corta(paso_bajo(g2, 6000), i / R - 0.004, i / R + 0.12), 0.080, 0.5)
    a = pon(a, golpe_grave(0.10, 190, 90, 0.02), 0.078, 0.55)
    guarda('cargador_dentro', a, 0.80)
    # cerrojo que cae y corredera que vuelve
    i = ataque(fus, 0.95, 0.4)
    a = corta(fus, i / R - 0.003, i / R + 0.135, 0.001, 0.06)
    a = pon(a, golpe_grave(0.08, 230, 110, 0.016), 0.001, 0.5)
    guarda('cerrojo', a, 0.82)
    i = ataque(pis, 1.2, 0.4)
    a = corta(pis, i / R - 0.003, i / R + 0.25, 0.001, 0.1)
    guarda('corredera', pon(a, corta(pis2, 1.10, 1.30), 0.0, 0.4), 0.80)
    # cargador vacio al suelo
    m = oga('metal/x/metal_hit_01.ogg')
    a = pon(np.zeros(int(0.55 * R)), corta(paso_bajo(m, 4500), 0.0, 0.22), 0, 0.9)
    a = pon(a, corta(paso_bajo(oga('metal/x/metal_hit_04.ogg'), 5000), 0.0, 0.2), 0.12, 0.45)
    a = pon(a, corta(paso_bajo(m, 3500), 0.0, 0.2), 0.215, 0.25)
    guarda('cargador_suelo', a, 0.62)
    # sacar el arma y apuntar: tela y correa
    a = pon(np.zeros(int(0.42 * R)), corta(rop, 0.08, 0.46, 0.04, 0.16), 0.0, 0.55)
    a = pon(a, corta(paso_alto(oga('metal/x/tools_05.ogg'), 900), 0.02, 0.16), 0.24, 0.16)
    guarda('sacar', a, 0.42)
    guarda('apuntar', corta(paso_bajo(rop, 4200), 0.10, 0.30, 0.03, 0.12), 0.20)
    # vainas de laton contra el suelo: modos de un tubo corto y rebotes
    for k in range(4):
        r = rng(30 + k)
        a, t, g = np.zeros(int(0.75 * R)), 0.0, 1.0
        base = np.array([3150, 5230, 7480, 9900, 12800]) * r.uniform(0.94, 1.07)
        d = r.uniform(0.10, 0.14)
        for _ in range(6):
            q = modos(base * r.uniform(0.995, 1.005, 5), np.array([0.052, 0.040, 0.026, 0.017, 0.010]) * r.uniform(0.8, 1.2), np.array([0.7, 1.0, 0.65, 0.4, 0.25]) * r.uniform(0.6, 1.2, 5), 0.22, int(r.integers(1, 9999)), 0.7)
            a = pon(a, q, t, g)
            t += d
            d *= r.uniform(0.52, 0.72)
            g *= r.uniform(0.42, 0.62)
        guarda(f'vaina_{k + 1}', paso_alto(a, 1500), 0.40)


def impactos():
    def mez(*q):
        a = np.zeros(int(0.1 * R))
        for x, t, g in q:
            a = pon(a, x, t, g)
        return a
    r = rng(5)

    def chasquido(s, cae=0.004):
        n = int(0.05 * R)
        return paso_alto(rng(s).standard_normal(n), 1200) * np.exp(-np.arange(n) / R / cae) * 0.35
    for k, f in enumerate(('rotura/x/bfh1_rock_breaking_01.ogg', 'rotura/x/bfh1_rock_falling_06.ogg', 'rotura/x/bfh1_rock_falling_05.ogg', 'sfx100b/x/sfx100v2_stones_01.ogg')):
        guarda(f'imp_hormigon_{k + 1}', mez((norma(corta(oga(f), 0, 0.42)), 0, 0.8), (golpe_grave(0.1, 260, 95, 0.022), 0, 0.75), (chasquido(k), 0, 1.0)), 0.8)
    for k, f in enumerate(('metal/x/metal_hit_04.ogg', 'metal/x/metal_hit_05.ogg', 'rotura/x/bfh1_metal_hit_03.ogg', 'metal/x/metal_sheet_02.ogg')):
        guarda(f'imp_metal_{k + 1}', mez((norma(corta(oga(f), 0, 0.5)), 0, 0.85), (modos(np.array([1450, 2630, 4120, 6050]) * r.uniform(0.9, 1.15), [0.10, 0.07, 0.05, 0.03], [0.5, 0.45, 0.3, 0.2], 0.4, k), 0, 0.35), (chasquido(20 + k), 0, 1.0)), 0.8)
    for k, f in enumerate(('metal/x/wood_hit_01.ogg', 'metal/x/wood_breaking_01.ogg', 'rotura/x/bfh1_wood_breaking_04.ogg')):
        guarda(f'imp_madera_{k + 1}', mez((norma(corta(oga(f), 0.0, 0.35)), 0, 0.85), (golpe_grave(0.09, 320, 150, 0.02), 0, 0.6), (chasquido(40 + k), 0, 0.6)), 0.75)
    for k, f in enumerate(('rotura/x/bfh1_rock_falling_08.ogg', 'rotura/x/bfh1_rock_falling_02.ogg', 'pasos/x/gravel.ogg')):
        a = oga(f)
        i = ataque(a, 0, 0.35) / R
        guarda(f'imp_tierra_{k + 1}', mez((norma(corta(paso_bajo(a, 5000), max(0, i - 0.002), i + 0.32)), 0, 0.8), (golpe_grave(0.1, 180, 70, 0.028), 0, 0.8)), 0.7)
    for k, f in enumerate(('rotura/x/bfh1_glass_breaking_01.ogg', 'rotura/x/bfh1_glass_breaking_02.ogg', 'sfx100/x/glass_04.ogg')):
        a = oga(f)
        i = ataque(a, 0, 0.35) / R
        guarda(f'imp_cristal_{k + 1}', corta(a, max(0, i - 0.002), i + 0.7, 0.001, 0.3), 0.75)
    # carne: golpe sordo con chasquido humedo
    for k, f in enumerate(('rotura/x/bfh1_hit_08.ogg', 'sfx100/x/hit_03.ogg', 'rotura/x/bfh1_misc_03.ogg')):
        a = paso_bajo(norma(corta(oga(f), 0, 0.26)), 1500)
        guarda(f'imp_carne_{k + 1}', mez((a, 0, 0.9), (golpe_grave(0.10, 170, 75, 0.03), 0, 0.9), (banda(rng(60 + k).standard_normal(int(0.09 * R)), 900, 3400) * np.exp(-np.arange(int(0.09 * R)) / R / 0.016), 0.004, 0.35)), 0.8)
    # bala que pasa cerca: barrido de ruido con el chasquido supersonico
    for k in range(3):
        rr = rng(70 + k)
        n = int(0.32 * R)
        t = np.arange(n) / R
        c = 0.045 + 0.015 * k
        w = rr.standard_normal(n)
        z = np.zeros(n)
        for j, (f0, f1) in enumerate(((5200, 7600), (3000, 5200), (1500, 3000), (700, 1500))):
            z += banda(w, f0, f1) * np.exp(-((t - c - 0.030 * j) / (0.016 + 0.017 * j)) ** 2) * (1, 1.1, 1.2, 1.0)[j]
        x = paso_alto(rr.standard_normal(int(0.012 * R)), 2500) * np.exp(-np.arange(int(0.012 * R)) / R / 0.0016)
        guarda(f'silbido_{k + 1}', pon(z, x, c - 0.006, 1.3), 0.7)
    for k in range(2):  # rebote: silbido que cae
        n = int(0.62 * R)
        t = np.arange(n) / R
        f = (3400 - 500 * k) * np.exp(-t * (1.7 + 0.5 * k)) + 620
        vib = 1 + 0.035 * np.sin(2 * np.pi * (31 + 7 * k) * t)
        a = np.sin(2 * np.pi * np.cumsum(f * vib) / R) + 0.45 * np.sin(2 * np.pi * np.cumsum(f * vib * 2.02) / R)
        a = a * (1 - np.exp(-t / 0.006)) * np.exp(-t / 0.16) + 0.5 * banda(rng(80 + k).standard_normal(n), 1800, 6500) * np.exp(-t / 0.05)
        guarda(f'rebote_{k + 1}', a, 0.5)


def pasos():
    piedra = [f'fantozzi/x/Fantozzi-footsteps/ogg/Fantozzi-Stone{a}.ogg' for a in ('L1', 'R1', 'L2', 'R2', 'L3', 'R3')]
    arena = [f'fantozzi/x/Fantozzi-footsteps/ogg/Fantozzi-Sand{a}.ogg' for a in ('L1', 'R1', 'L2', 'R2', 'L3', 'R3')]
    for k in range(6):
        a = norma(corta(oga(piedra[k]), 0, 0.32, 0.002, 0.12))
        b = golpe_grave(0.11, 130, 62, 0.022)
        guarda(f'paso_hormigon_{k + 1}', pon(paso_bajo(a, 6500) * 0.8, b, 0.004, 0.5), 0.6)
        s = norma(corta(oga(arena[k]), 0, 0.32, 0.002, 0.12))
        guarda(f'paso_tierra_{k + 1}', pon(paso_bajo(s, 7500) * 0.8, b, 0.004, 0.35), 0.6)
        if k < 4:
            m = norma(corta(paso_bajo(oga(f'metal/x/metal_sheet_0{(1, 2, 4, 5)[k]}.ogg'), 3800), 0, 0.42, 0.002, 0.25))
            guarda(f'paso_metal_{k + 1}', pon(pon(paso_bajo(a, 5000) * 0.55, m, 0.002, 0.42), b, 0.004, 0.5), 0.6)
            w = norma(corta(oga(f'pasos_var/x/footsteps/wood/{k}.ogg'), 0, 0.3, 0.002, 0.1)) if os.path.exists(os.path.join(OG, f'pasos_var/x/footsteps/wood/{k}.ogg')) and False else golpe_grave(0.16, 210, 105, 0.034)
            guarda(f'paso_madera_{k + 1}', pon(paso_bajo(a, 3600) * 0.55, w, 0.002, 0.7), 0.6)


def cuerpo():
    a = golpe_grave(0.16, 120, 55, 0.045)
    ropa = norma(paso_alto(oga('sfx100/x/noise_02.ogg'), 500))
    for k in range(2):
        g = norma(corta(paso_bajo(oga(('rotura/x/bfh1_hit_06.ogg', 'rotura/x/bfh1_hit_02.ogg')[k]), 1800), 0, 0.5, 0.001, 0.25))
        guarda(f'caida_{k + 1}', pon(pon(g * 0.8, a, 0, 0.8), corta(ropa, 0.08, 0.42, 0.01, 0.2), 0.01, 0.30), 0.8)
    p = norma(corta(oga('fantozzi/x/Fantozzi-footsteps/ogg/Fantozzi-StoneL2.ogg'), 0, 0.33, 0.002, 0.12))
    guarda('aterriza', pon(pon(paso_bajo(p, 5000) * 0.7, a, 0.0, 0.8), corta(ropa, 0.1, 0.4, 0.01, 0.2), 0.0, 0.25), 0.7)
    guarda('ropa_1', corta(paso_bajo(ropa, 3200), 0.08, 0.40, 0.05, 0.18), 0.24)
    guarda('ropa_2', corta(paso_bajo(tono(ropa, 0.88), 2800), 0.06, 0.46, 0.05, 0.2), 0.24)
    # deslizarse: roce largo
    n = int(0.85 * R)
    t = np.arange(n) / R
    z = banda(rng(9).standard_normal(n), 260, 2600, 1) * (1 - np.exp(-t / 0.03)) * np.exp(-t / 0.34) * (1 + 0.5 * sg.sosfilt(sg.butter(2, 18, 'low', fs=R, output='sos'), rng(10).standard_normal(n)) * 14)
    guarda('desliza', corta(z, 0, 0.85, 0.01, 0.35), 0.5)
    # me han dado: golpe corto y apagado en la cabeza
    x = pon(golpe_grave(0.22, 150, 58, 0.055), paso_bajo(norma(corta(oga('rotura/x/bfh1_hit_08.ogg'), 0, 0.2)), 900), 0, 0.7)
    guarda('herido', x, 0.8)
    c = oga('corazon/a.wav')
    guarda('latido', corta(c, 0.0, 0.9, 0.02, 0.2) if np.abs(c[:int(0.9 * R)]).max() > 0.02 else corta(c, 0.25, 1.15, 0.02, 0.2), 0.8)
    guarda('botiquin', pon(pon(np.zeros(int(0.7 * R)), corta(oga('sfx100/x/paper_02.ogg'), 0, 0.45, 0.01, 0.1) if os.path.exists(os.path.join(OG, 'sfx100/x/paper_02.ogg')) else corta(ropa, 0, 0.4), 0.0, 0.7), corta(oga('sfx100b/x/sfx100v2_air_03.ogg'), 0, 0.27), 0.33, 0.35), 0.6)
    guarda('recoge', pon(corta(oga('metal/x/tools_08.ogg'), 0, 0.35), corta(oga('clip1/clipload1.wav'), 0.08, 0.25), 0.11, 0.7), 0.6)


def interfaz():
    def nota(f, dur, cae, arm=(1, 0.25, 0.08), at=0.003):
        t = np.arange(int(dur * R)) / R
        return sum(g * np.sin(2 * np.pi * f * (i + 1) * t) for i, g in enumerate(arm)) * np.exp(-t / cae) * (1 - np.exp(-t / at))
    n = int(0.05 * R)
    t = np.arange(n) / R
    tic = (np.sin(2 * np.pi * 2300 * t) + 0.6 * np.sin(2 * np.pi * 3650 * t)) * np.exp(-t / 0.0065) + 0.4 * paso_alto(rng(1).standard_normal(n), 3000) * np.exp(-t / 0.0022)
    guarda('golpe', tic, 0.55)
    guarda('golpe_cabeza', pon(np.pad(tic, (0, int(0.1 * R))), tono(tic, 1.32), 0.028, 0.9), 0.6)
    guarda('baja', pon(pon(np.zeros(int(0.30 * R)), nota(620, 0.2, 0.035, (1, 0.5, 0.2)), 0, 0.8), nota(930, 0.24, 0.055, (1, 0.4, 0.2)), 0.055, 1.0), 0.45)
    guarda('ui_pasa', corta(norma(nota(1250, 0.06, 0.012)), 0, 0.06, 0.001, 0.03), 0.16)
    guarda('ui_pulsa', pon(nota(520, 0.12, 0.03), nota(780, 0.12, 0.035), 0.03, 0.8), 0.32)
    guarda('ui_objetivo', pon(pon(nota(523.25, 0.9, 0.22), nota(659.26, 0.8, 0.24), 0.10, 0.9), nota(783.99, 0.9, 0.32), 0.20, 0.9), 0.38)
    guarda('ui_mal', pon(nota(311, 0.5, 0.12, (1, 0.6, 0.35)), nota(233, 0.6, 0.18, (1, 0.6, 0.35)), 0.12), 0.40)
    # descarga de datos: pitidos cortos en bucle
    r = rng(12)
    a = np.zeros(int(2.0 * R))
    for k in range(16):
        if k % 4 != 3 or r.random() < 0.5:
            a = pon(a, nota(float(r.choice([880, 1046, 1318, 1568])), 0.05, 0.014, (1, 0.12)), k * 0.125, 0.7 if k % 4 else 1.0)
    guarda('datos', a[:int(2.0 * R)], 0.22)
    # sirena de la nave: dos tonos con cuerpo, en bucle
    T = 3.2
    t = np.arange(int(T * R)) / R
    f = 470 + 150 * (0.5 - 0.5 * np.cos(2 * np.pi * t / T)) ** 0.8
    ph = 2 * np.pi * np.cumsum(f) / R
    ph *= np.round(ph[-1] / (2 * np.pi)) * 2 * np.pi / ph[-1]
    s = sum(np.sin(ph * k) / k ** 0.9 for k in range(1, 12))
    guarda('sirena', banda(np.tile(satura(s * 0.4, 1.6), 3), 300, 3200)[len(t):2 * len(t)], 0.5)
    # estatica de radio
    n = int(0.42 * R)
    t = np.arange(n) / R
    a = banda(rng(14).standard_normal(n), 500, 2900, 3) * (0.6 + 0.4 * (np.sin(2 * np.pi * 23 * t) > 0)) * (1 - np.exp(-t / 0.004)) * np.clip((0.42 - t) / 0.03, 0, 1)
    guarda('radio', pon(a, nota(1850, 0.05, 0.02), 0.36, 1.2), 0.30)


def ambiente():
    v = lee(os.path.join(OG, 'viento3', 'a.ogg'), False)
    v = v[int(20 * R):int(66 * R)]
    v = np.stack([paso_bajo(paso_alto(v[:, k], 70), 3200) for k in range(v.shape[1])], 1)
    c = lee(os.path.join(OG, 'sfx100b', 'x', 'sfx100v2_loop_highway.ogg'), False)
    c = np.stack([paso_bajo(c[:, k], 700, 4) for k in range(c.shape[1])], 1)
    c = np.tile(c, (4, 1))[:len(v)]
    guarda('amb_patio', bucle(norma(v, 0.8) + norma(c, 0.8) * 0.22, 4.0), 0.55)
    # dentro: aire pesado, zumbido y chapas
    n = int(36 * R)
    t = np.arange(n) / R
    r = rng(21)
    a = np.stack([paso_bajo(np.cumsum(rng(22 + k).standard_normal(n)) * 0.02 - 0, 420, 2) for k in range(2)], 1)
    a = np.stack([paso_alto(a[:, k], 45, 2) for k in range(2)], 1)
    a = a / np.abs(a).max()
    zum = sum(np.sin(2 * np.pi * f * t) * g for f, g in ((50, 0.10), (100, 0.16), (150, 0.05), (200, 0.045), (300, 0.02)))
    a += (zum * (0.85 + 0.15 * np.sin(2 * np.pi * t / 9)))[:, None]
    for k in range(9):  # crujidos de chapa lejanos
        g = norma(oga(f'metal/x/metal_sheet_0{int(r.integers(1, 7))}.ogg'))
        g = paso_bajo(tono(g, r.uniform(0.45, 0.8)), 900)
        q = np.random.default_rng(k).standard_normal(int(1.6 * R)) * np.exp(-np.arange(int(1.6 * R)) / R / 0.42)
        g = sg.fftconvolve(g, q)
        g = norma(g[:int(2.2 * R)]) * r.uniform(0.05, 0.13)
        i, p = int(r.uniform(2, 31) * R), r.uniform(0.25, 0.75)
        a[i:i + len(g), 0] += g * (1 - p)
        a[i:i + len(g), 1] += g * p
    guarda('amb_nave', bucle(a, 3.0), 0.5)
    m = oga('sfx100b/x/sfx100v2_loop_machine_04.ogg')
    guarda('generador', bucle(paso_bajo(m, 4200), 0.35), 0.6)
    t = np.arange(int(4 * R)) / R
    z = sum(np.sin(2 * np.pi * 100 * k * t + k) * g for k, g in ((1, 1.0), (2, 0.55), (3, 0.35), (5, 0.22), (7, 0.16), (9, 0.12), (13, 0.07), (17, 0.05)))
    guarda('fluorescente', z * (0.94 + 0.06 * np.sin(2 * np.pi * 0.75 * t)), 0.25)
    # tension: bajo sostenido con pulso (compas de 100 ppm, 16 tiempos), para el combate
    T = 16 * 0.6
    n = int(T * R)
    t = np.arange(n) / R
    a = np.zeros(n)
    for f, g in ((55.0, 0.5), (55.0 * 1.4983, 0.20), (110.0, 0.16), (164.8, 0.05)):
        f = round(f * T) / T
        a += g * np.sin(2 * np.pi * f * t + 0.6 * np.sin(2 * np.pi * t * round(0.25 * T) / T))
    for k in range(32):
        q = golpe_grave(0.24, 96, 48, 0.07) * (0.9 if k % 8 == 0 else 0.42 if k % 4 == 0 else 0.20)
        i = int(k * 0.3 * R)
        m2 = min(len(q), n - i)
        a[i:i + m2] += q[:m2]
        h = paso_alto(rng(100 + k).standard_normal(int(0.05 * R)), 6000) * np.exp(-np.arange(int(0.05 * R)) / R / 0.010) * (0.05 if k % 2 else 0.09)
        a[i:i + len(h)] += h[:max(0, n - i)]
    guarda('tension', satura(a * 0.8, 1.3), 0.5)


HAZ = {'armas': armas, 'recarga': recarga, 'impactos': impactos, 'pasos': pasos, 'cuerpo': cuerpo, 'interfaz': interfaz, 'ambiente': ambiente}
for g in sys.argv[4:] or HAZ:
    HAZ[g]()
    print(g, flush=True)
print(len(os.listdir(S)), 'sonidos', sum(os.path.getsize(os.path.join(S, f)) for f in os.listdir(S)) // 1024, 'KB')
