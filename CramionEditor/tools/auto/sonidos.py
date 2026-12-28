# Sonidos de la plantilla del coche, por sintesis: motor V8 de ciguenal plano
# (bucles a varias vueltas, con gas y en retencion), arranque, derrape,
# rodadura, viento y ambiente de costa. Todo es periodico: los bucles no saltan.
#   python sonidos.py <carpeta de salida>
import sys, os, numpy as np
from scipy.io import wavfile
SR = 44100
SAL = sys.argv[1]; os.makedirs(SAL, exist_ok=True)

def guarda(n, x, rms=0.16, pico=0.92):
    x = np.asarray(x, float); x = x - x.mean(0); x = x * rms / np.sqrt((x**2).mean()); m = np.abs(x).max()
    if m > pico: x = np.tanh(x / m * 1.25) / np.tanh(1.25) * pico      # picos sueltos: se redondean
    wavfile.write(f'{SAL}/{n}.wav', SR, (np.clip(x, -1, 1) * 32767).astype(np.int16)); return x

def filtra(x, sr, h):            # filtro lineal en frecuencia: exacto para una senal periodica
    f = np.fft.rfftfreq(len(x), 1 / sr); return np.fft.irfft(np.fft.rfft(x) * h(f), len(x))
def pico(f, f0, q, g): s = 1j * f / f0; return (s * s + s * (1 + (g - 1)) / q + 1) / (s * s + s / q + 1)     # campana de ganancia g
def pbajo(f, fc, n=1): return 1 / (1 + 1j * f / fc) ** n
def palto(f, fc, n=1): s = 1j * f / fc; return (s / (1 + s)) ** n
def tubo(f, tau, r, fc): return 1 / (1 + r * np.exp(-2j * np.pi * f * tau) * pbajo(f, fc))                    # extremo abierto: refleja invertido
def banda(rng, n, sr, f1, f2, ord_=2): return filtra(rng.standard_normal(n), sr, lambda f: palto(f, f1, ord_) * pbajo(f, f2, ord_))

def pulso(g):                    # presion en el escape frente al angulo de ciguenal desde que abre la valvula
    a = (1 - np.exp(-g / 3.5)) * np.exp(-g / 26.0); b = np.where((g > 45) & (g < 255), np.sin(np.pi * (np.clip(g, 45, 255) - 45) / 210) ** 2, 0) * 0.30; return a + b
def admision(g): return np.where(g < 230, -np.sin(np.pi * np.clip(g, 0, 230) / 230) * (1 - np.exp(-g / 18)), 0)

def motor(rpm, gas, semilla=1, seg=3.0):
    rng = np.random.default_rng(semilla); sr = SR * 2; ciclo = 120.0 / rpm; C = max(8, int(round(seg / ciclo))); n = int(round(C * ciclo * SR)) * 2
    ang = np.arange(n) * (C * 720.0 / n)                                                    # grados
    bancos = np.zeros((2, n)); adm = np.zeros(n); sopl = np.zeros(n); fijo = 1 + np.random.default_rng(3).normal(0, 0.085, 8); fase = np.random.default_rng(4).normal(0, 1.3, 8); r = rpm / 8000.0
    irreg = 0.05 + 0.16 * np.exp(-(rpm - 900) / 700.0) + (0 if gas else 0.14)
    paso = n / (C * 720.0); L = int(330 * paso); g = np.arange(L) / paso; pe = pulso(g); pa = admision(g)
    for c in range(C):
        for k in range(8):
            a0 = c * 720 + k * 90 + fase[k] + rng.normal(0, 0.7); A = fijo[k] * max(0.1, 1 + rng.normal(0, irreg)); i0 = int(round(a0 * paso)); idx = (i0 + np.arange(L)) % n
            if not gas: A *= 0.42
            bancos[k % 2, idx] += A * pe; adm[(idx + int(150 * paso)) % n] += (1.0 if gas else 0.12) * fijo[(k + 3) % 8] * pa
            sopl[idx] += A * np.exp(-g / 40.0)
            if not gas and rpm > 2500 and rng.random() < 0.10:          # petardeo en retencion
                m = int(sr * 0.045); w = np.arange(m) / sr; q = rng.standard_normal(m) * np.exp(-w / 0.007) * rng.uniform(1.2, 3.0); bancos[k % 2, (i0 + int(rng.uniform(0, 90) * paso) + np.arange(m)) % n] += np.convolve(q, np.ones(9) / 9, 'same')
    # tuberias: colector, cruce entre bancos y silencioso con la valvula abierta segun la carga
    izq, der = [filtra(b, sr, lambda f, T=T: tubo(f, T, 0.34, 2600) * np.exp(-2j * np.pi * f * T * 0.4)) for b, T in zip(bancos, (0.00262, 0.00270))]
    x = izq + 0.90 * der      # el cruce en X iguala los bancos: manda el orden 4 (la explosion)
    x = filtra(x, sr, lambda f: tubo(f, 0.0071, 0.20, 1300))
    x /= np.sqrt((x**2).mean()); x = np.tanh(x * (0.55 + 0.75 * r) * (1.0 if gas else 0.5) + 0.12) - np.tanh(0.12)       # las ondas fuertes se empinan
    abre = (900 + 5200 * r) if gas else (520 + 1500 * r)
    x = filtra(x, sr, lambda f: palto(f, 48, 2) * pbajo(f, abre, 1) * pbajo(f, 9000, 1) * pico(f, 118, 1.6, 1.7) * pico(f, 430, 1.8, 1.6) * pico(f, 1050, 1.6, 1.9 if gas else 1.2) * pico(f, 2300, 2.0, 1.7 if gas else 1.0))
    x /= np.sqrt((x**2).mean())
    e = sopl / sopl.max(); so = banda(rng, n, sr, 700, 4200) * e ** 1.5; so /= np.sqrt((so**2).mean())                    # soplido de los gases, a golpes
    ad = filtra(adm, sr, lambda f: palto(f, 60, 1) * pico(f, 245, 3.0, 4.0) * pico(f, 730, 3.0, 2.6) * pbajo(f, 1800, 2)); ad /= np.sqrt((ad**2).mean()) + 1e-9
    si = banda(rng, n, sr, 1500, 6000) * (0.6 + 0.4 * np.abs(ad) / np.abs(ad).max()); si /= np.sqrt((si**2).mean())
    gol = np.zeros(n); q = (np.arange(C * 16) * n / (C * 16) + rng.normal(0, 6, C * 16)).astype(int) % n; gol[q] = rng.uniform(0.5, 1, C * 16); me = filtra(gol, sr, lambda f: pico(f, 3300, 6, 30) * palto(f, 1800, 2) * pbajo(f, 7500, 2)); me /= np.sqrt((me**2).mean())
    eng = np.sin(np.radians(ang) * 13.5) + 0.5 * np.sin(np.radians(ang) * 27)                                             # engranajes de la distribucion
    y = x + (0.13 + 0.10 * r) * (1 if gas else 0.55) * so + ((0.42 + 0.16 * r) * ad + 0.035 * (0.4 + r) * si if gas else 0.05 * ad) + (0.055 if rpm < 1800 else 0.03) * me + 0.012 * r * eng
    Y = np.fft.rfft(y)[:n // 4 + 1]; return np.fft.irfft(Y, n // 2) * 0.5, 120.0 * C * SR / (n // 2)
niv = {}
for rpm in (1000, 2200, 3800, 5600, 7800): x, real = motor(rpm, True, rpm); guarda(f'MotorGas{rpm}', x, 0.17); niv[rpm] = real
for rpm in (2000, 4200, 6800): x, real = motor(rpm, False, rpm + 1); guarda(f'MotorRetencion{rpm}', x, 0.13); niv[-rpm] = real
print('vueltas exactas', {k: round(v, 2) for k, v in niv.items()})

# --- arranque: motor de arranque, primeras explosiones, subida y ralenti
rng = np.random.default_rng(5); dur = 2.3; n = int(dur * SR); t = np.arange(n) / SR
rp = np.interp(t, [0, 0.10, 0.62, 0.70, 0.98, 1.25, 1.9, dur], [0, 230, 260, 700, 2500, 2100, 1050, 1000]); fase = np.cumsum(rp / 60 / SR) * 360 / 90; gol = np.flatnonzero(np.diff(np.floor(fase)) > 0); y = np.zeros(n)
for i, k in enumerate(gol):
    g = np.arange(min(int(SR * 0.05), n - k)) / SR; gr = g * rp[k] * 6; viva = t[k] > 0.60; A = (0.9 if viva else 0.16) * rng.uniform(0.75, 1.15) * (1.4 if 0.68 < t[k] < 0.95 else 1); y[k:k + len(g)] += A * pulso(gr) * (np.exp(-g / 0.03))
Y = np.concatenate([y, np.zeros(SR // 2)]); Y = filtra(Y, SR, lambda f: palto(f, 48, 2) * tubo(f, 0.0079, 0.4, 1500) * pbajo(f, 1700, 1) * pico(f, 118, 1.6, 1.8) * pico(f, 430, 1.8, 1.7) * pico(f, 1050, 1.6, 1.8))[:n]; Y /= np.abs(Y).max()
wh = np.interp(t, [0, 0.1, 0.62, 0.8], [0, 1, 1, 0]); f0 = 330 * (0.75 + 0.25 * np.minimum(t / 0.12, 1)) * (1 + 0.05 * np.sin(2 * np.pi * 8.6 * t)); ph = 2 * np.pi * np.cumsum(f0) / SR; ar = wh * (np.sin(ph) + 0.6 * np.sin(2 * ph) + 0.4 * np.sin(3.02 * ph) + 0.25 * np.sin(5 * ph)) * (0.8 + 0.2 * np.sin(2 * np.pi * 17.2 * t))
no = banda(rng, n, SR, 900, 4500); y = Y + 0.10 * ar + 0.020 * no * wh + 0.03 * no * np.interp(t, [0.6, 0.8, 1.2, 2.3], [0, 1, .5, .3]); y *= np.interp(t, [0, 0.02, dur - 0.35, dur], [0, 1, 1, 0]); guarda('Arranque', y, 0.13)

# --- derrape: la goma chilla porque se pega y se suelta; tres resonancias que bailan y un siseo debajo
rng = np.random.default_rng(11); n = int(2.6 * SR); T = n / SR; t = np.arange(n) / SR; s = np.zeros(n)
def lento(f1, amp): r = np.zeros(n); [r.__iadd__(rng.normal() * np.sin(2 * np.pi * k * t / T + rng.uniform(0, 6.28)) / (1 + k / 6)) for k in range(1, int(f1 * T))]; return 1 + amp * r / r.std()
for f0, a, h in ((780, 1.0, 3), (1130, 0.62, 2), (1490, 0.35, 2)):
    m = lento(9, 0.022); c = np.cumsum(m); c = c / c[-1] * round(f0 * T); fa = 2 * np.pi * c; am = np.clip(lento(14, 0.35), 0.05, None)
    for q in range(1, h + 1): s += a * am * np.sin(q * fa + 0.7 * q) / q ** 1.6
si = banda(rng, n, SR, 500, 5200); s = s / s.std() + 0.55 * si / si.std() * np.clip(lento(10, 0.2), 0.1, None); guarda('Derrape', s, 0.14)
# --- rodadura de neumatico ancho sobre asfalto y viento
n = int(4.0 * SR); a = banda(rng, n, SR, 120, 900, 1) + 0.9 * filtra(rng.standard_normal(n), SR, lambda f: pico(f, 820, 1.1, 5) * palto(f, 300, 2) * pbajo(f, 1700, 2)); guarda('Rodadura', a, 0.13)
n = int(5.0 * SR); T = 5.0; t = np.arange(n) / SR; v = banda(rng, n, SR, 160, 750, 1) + 0.5 * banda(rng, n, SR, 900, 3200, 1); v *= np.clip(lento(1.4, 0.16), 0.4, None); guarda('Viento', v, 0.12)
# --- la costa: olas que rompen abajo, brisa y chicharras (estereo, 16 s)
n = int(16 * SR); T = 16.0; t = np.arange(n) / SR; L = []
for ch in range(2):
    ol = np.zeros(n)
    for c in range(5): d = (t - (c + 0.16 * np.sin(c * 2.1)) * T / 5 - 0.12 * ch) % T; ol += np.where(d < 1.1, (d / 1.1) ** 2, np.exp(-(d - 1.1) / 1.5)) * (0.7 + 0.3 * np.cos(c * 1.7))
    b1 = banda(rng, n, SR, 70, 650, 1); b2 = banda(rng, n, SR, 900, 3800, 1); br = banda(rng, n, SR, 200, 900, 1) * np.clip(lento(0.5, 0.3), 0.2, None); ch_ = banda(rng, n, SR, 4300, 6100, 3) * (0.35 + 0.65 * (np.sin(2 * np.pi * round(46 * T) / T * t) > -0.2)) * np.clip(lento(0.6, 0.45), 0.0, None)
    L.append(b1 / b1.std() * (0.35 + ol) + 0.42 * b2 / b2.std() * ol ** 1.4 + 0.35 * br / br.std() + 0.05 * ch_ / ch_.std())
guarda('Costa', np.stack(L, 1), 0.09)
# --- interfaz: un toque corto
n = int(0.07 * SR); t = np.arange(n) / SR; guarda('Toque', (np.sin(2 * np.pi * 1750 * t) * 0.6 + np.sin(2 * np.pi * 2620 * t) * 0.3) * np.exp(-t / 0.009) * np.minimum(t / 0.0008, 1), 0.10, 0.6)
