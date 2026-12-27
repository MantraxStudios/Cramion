# Texturas de los efectos (humo y polvo por fotogramas, esquirlas, sangre, fogonazo) e imagenes de la interfaz de las
# plantillas de accion, y las dos mallas del disparo (fogonazo y trazadora). Todo calculado aqui.
#   python -P efectos_tex.py <salida accion> <carpeta glb> [parte...]      partes: humo polvo trozos sangre fogonazo interfaz mallas
import math
import os
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter
from scipy import ndimage as nd

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

A, G = sys.argv[1:3]
E, U = os.path.join(A, 'Texturas', 'Efectos'), os.path.join(A, 'Interfaz')
os.makedirs(E, exist_ok=True)
os.makedirs(U, exist_ok=True)


def paso(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def guarda(d, n, a):
    im = Image.fromarray((np.clip(a, 0, 1) * 255 + 0.5).astype(np.uint8))
    im.save(os.path.join(d, n), optimize=True)


def ruido3(n, sem, oct=4, base=4, caida=0.55):
    """fbm 3D periodico, n^3, media 0."""
    s, a, r = np.zeros((n, n, n), np.float32), 1.0, np.random.default_rng(sem)
    for o in range(oct):
        c = base * 2 ** o
        g = r.standard_normal((c, c, c)).astype(np.float32)
        s += a * nd.zoom(np.pad(g, 2, mode='wrap'), n / c, order=1, mode='grid-wrap', grid_mode=True)[2 * n // c:2 * n // c + n, 2 * n // c:2 * n // c + n, 2 * n // c:2 * n // c + n]
        a *= caida
    return s / s.std()


def bocanada(nombre, lado, forma, cuadros=(6, 6), sem=1):
    """Volumen de humo por fotograma: densidad, sombra propia desde arriba y proyeccion. RGB = luz, A = opacidad."""
    N = 96
    R = ruido3(N, sem, 5, 3)
    W = [ruido3(N, sem + 10 + k, 2, 3) for k in range(3)]
    z, y, x = np.mgrid[0:N, 0:N, 0:N].astype(np.float32)
    x, y, z = (q / (N - 1) * 2 - 1 for q in (x, y, z))
    F = cuadros[0] * cuadros[1]
    hoja = np.zeros((cuadros[1] * lado, cuadros[0] * lado, 4), np.float32)
    for i in range(F):
        t = (i + 0.5) / F
        d = forma(x, y, z, t, R, W)
        if d.max() <= 0:
            continue
        # la luz baja por -y con dispersion: transmitancia acumulada desde arriba
        T = np.exp(-np.cumsum(d, axis=1) * (2 / N) * 3.4)
        T = nd.gaussian_filter(T, (1.2, 1.2, 1.2)) * 0.78 + 0.22
        # y se mira por -z
        tr = np.exp(-np.cumsum(d, axis=0) * (2 / N) * 5.0)
        paso_a = np.concatenate([np.ones((1, N, N), np.float32), tr[:-1]]) - tr
        alfa = 1 - tr[-1]
        luz = (paso_a * T).sum(0) / np.maximum(alfa, 1e-4)
        q = np.dstack([luz, alfa])
        q = nd.zoom(q, (lado / N, lado / N, 1), order=1)
        yy, xx = np.mgrid[0:lado, 0:lado] / (lado - 1) * 2 - 1
        q[..., 1] *= 1 - paso(0.86, 0.99, np.hypot(xx, yy))
        c, f = i % cuadros[0], i // cuadros[0]
        hoja[f * lado:(f + 1) * lado, c * lado:(c + 1) * lado] = np.dstack([q[..., 0]] * 3 + [q[..., 1]])
    m = hoja[..., 3] > 0.02
    hoja[..., :3] = np.where(m[..., None], hoja[..., :3], 0.75)
    hoja[..., :3] = np.clip(hoja[..., :3] * 1.02, 0, 1)
    guarda(E, nombre, hoja)


def desplaza(R, dx, dy, dz):
    N = R.shape[0]
    return np.roll(R, (int(dz * N) % N, int(dy * N) % N, int(dx * N) % N), (0, 1, 2))


def f_humo(x, y, z, t, R, W):
    """Humo que sube y se deshilacha."""
    r = 0.34 + 0.40 * t ** 0.6
    q = np.sqrt((x / r) ** 2 + ((y + 0.02) / r) ** 2 + (z / r) ** 2)
    n = desplaza(R, 0.04 * t, 0.22 * t, 0) * 0.30 + desplaza(W[0], 0, 0.1 * t, 0) * 0.20
    d = np.clip(1.05 - q + n * (0.75 + 0.6 * t), 0, 1)
    return d ** 1.15 * 5.2 * (1 - t) ** 1.25 * paso(0, 0.06, t)


def f_polvo(x, y, z, t, R, W):
    """Impacto: sale de golpe de abajo y se abre en lobulos."""
    s = 1 - (1 - t) ** 2.6
    yy = -y  # arriba
    r = 0.15 + 0.48 * s
    cy = -0.52 + 0.37 * s
    q = np.sqrt((x / (r * 0.92)) ** 2 + ((yy - cy) / (r * 0.86)) ** 2 + (z / r) ** 2)
    n = desplaza(R, 0, 0.16 * s, 0) * 0.34 + desplaza(W[1], 0.05 * t, 0.08 * t, 0) * 0.24
    d = np.clip(1.0 - q + n * (0.55 + 0.75 * s), 0, 1)
    d *= paso(-0.98, -0.78, yy)
    return d ** 1.1 * 7.0 * (1 - t) ** 1.5


def trozos():
    """16 esquirlas distintas (blanco sombreado; el color lo pone la particula)."""
    L = 64
    r = np.random.default_rng(5)
    hoja = Image.new('RGBA', (L * 4, L * 4), (150, 150, 150, 0))
    for i in range(16):
        q = Image.new('RGBA', (L * 4, L * 4), (150, 150, 150, 0))
        d = ImageDraw.Draw(q)
        n = int(r.integers(4, 7))
        t = np.sort(r.uniform(0, 2 * math.pi, n))
        rr = r.uniform(0.45, 0.98, n) * L * 1.8
        ar = r.uniform(0.45, 1)
        p = [(L * 2 + a * math.cos(b), L * 2 + a * math.sin(b) * ar) for a, b in zip(rr, t)]
        d.polygon(p, fill=(190, 190, 190, 255))
        c = (L * 2 + r.normal(0, 12), L * 2 + r.normal(0, 12))
        for k in range(n):
            g = int(r.uniform(110, 250))
            d.polygon([p[k], p[(k + 1) % n], c], fill=(g, g, g, 255))
        hoja.paste(q.rotate(float(r.uniform(0, 360)), resample=Image.BICUBIC).resize((L, L), Image.LANCZOS), ((i % 4) * L, (i // 4) * L))
    hoja.save(os.path.join(E, 'trozos.png'), optimize=True)


def sangre():
    """Salpicadura en 16 fotogramas: gotas que se abren y se rompen."""
    L, n = 128, 4
    r = np.random.default_rng(8)
    hoja = np.zeros((L * n, L * n, 4), np.float32)
    y, x = np.mgrid[0:L, 0:L].astype(np.float32) / (L - 1) * 2 - 1
    N = 90
    ang, vel, tam = r.uniform(0, 2 * math.pi, N), r.uniform(0.12, 1.0, N) ** 1.3, r.uniform(0.018, 0.085, N)
    base = nd.gaussian_filter(r.standard_normal((L, L)).astype(np.float32), 5)
    base /= base.std()
    for i in range(n * n):
        t = (i + 0.4) / (n * n)
        s = 1 - (1 - t) ** 2.4
        f = np.zeros((L, L), np.float32)
        for a, v, g in zip(ang, vel, tam):
            R = 0.86 * v * s
            g2 = g * (1.25 - 0.55 * t) * (1.2 - 0.5 * v)
            dx, dy = x - R * math.cos(a), y - R * math.sin(a)
            u, w = dx * math.cos(a) + dy * math.sin(a), -dx * math.sin(a) + dy * math.cos(a)
            f += np.exp(-((u / (g2 * (1 + 2.2 * v * (1 - t)))) ** 2 + (w / g2) ** 2) * 1.4)
        nube = np.exp(-(np.hypot(x, y) / (0.20 + 0.42 * s)) ** 2) * (0.75 + 0.35 * base) * (1 - t) ** 1.2
        a = np.clip(paso(0.38, 0.75, f) * (1 - t ** 3) + 0.62 * np.clip(nube, 0, 1), 0, 1) * (1 - paso(0.88, 0.99, np.hypot(x, y)))
        luz = 0.62 + 0.38 * np.clip(-np.gradient(nd.gaussian_filter(f, 1.2), axis=0) * 6 + 0.4, 0, 1)
        q = np.dstack([luz, luz, luz, a])
        hoja[(i // n) * L:(i // n + 1) * L, (i % n) * L:(i % n + 1) * L] = q
    hoja[..., :3] = np.where(hoja[..., 3:] > 0.01, hoja[..., :3], 0.8)
    guarda(E, 'sangre.png', hoja)


def fogonazo():
    """2x2 de frente (estrella) y 2x2 de lado (lengua). Emisivo: RGB sobre negro, con alfa."""
    L = 256
    y, x = np.mgrid[0:L, 0:L].astype(np.float32) / (L - 1) * 2 - 1
    d, t = np.hypot(x, y), np.arctan2(y, x)
    fr, la = np.zeros((L * 2, L * 2, 4), np.float32), np.zeros((L * 2, L * 2, 4), np.float32)

    def color(v):
        v = np.clip(v, 0, 1.6)[..., None]
        c = np.array([1.0, 0.36, 0.07]) * paso(0.02, 0.5, v) + np.array([0.0, 0.42, 0.18]) * paso(0.35, 0.95, v) + np.array([0.0, 0.18, 0.62]) * paso(0.8, 1.45, v)
        return np.dstack([c, np.clip(v[..., 0] * 1.5, 0, 1)])
    for i in range(4):
        r = np.random.default_rng(50 + i)
        n = nd.gaussian_filter(r.standard_normal((L, L)).astype(np.float32), 7)
        n = n / n.std() * 0.16 + nd.gaussian_filter(r.standard_normal((L, L)).astype(np.float32), 2.5) * 0.5
        # De frente: gas que sale a rachas por las ranuras. Lenguas de largo y ancho distintos, sin repartir por igual,
        # torcidas por el ruido y con hilos a lo largo.
        def suave(s, c):
            m = nd.gaussian_filter(r.standard_normal((L, L)).astype(np.float32), s)
            return m / m.std() * c
        xt, yt = x + suave(26, 0.045) + suave(9, 0.016), y + suave(26, 0.045) + suave(9, 0.016)
        dt, tt = np.hypot(xt, yt), np.arctan2(yt, xt)
        lenguas = [5, 4, 6, 3][i]
        donde = np.cumsum(r.uniform(0.55, 1.6, lenguas))
        donde = donde / donde[-1] * (2 * math.pi - 0.5) + r.uniform(0, 6.28)
        v = np.zeros((L, L), np.float32)
        for q in donde:
            largo, ancho = r.uniform(0.34, 0.80), r.uniform(0.13, 0.30)
            de = np.abs((tt - q + math.pi) % (2 * math.pi) - math.pi)
            f = dt / largo
            # nace estrecha, engorda y se deshace en la punta
            v = np.maximum(v, r.uniform(0.75, 1.15) * np.exp(-(de / (ancho * (0.75 + 0.6 * f))) ** 2) * (1 - paso(0.30, 1.0, f)))
        giro = ((tt / (2 * math.pi)) % 1.0) * 96
        hilos = nd.map_coordinates(nd.gaussian_filter(r.standard_normal((96, 24)), (0.9, 2.2), mode='wrap'), [giro, np.clip(dt, 0, 1) * 20], order=1, mode='wrap')
        v *= np.clip(1 + hilos / hilos.std() * 0.24 + suave(5, 0.16), 0.15, 1.8)
        v += 0.85 * np.exp(-(dt / (0.19 + suave(18, 0.02))) ** 2) * (1 + n) + 0.95 * np.exp(-(d / 0.10) ** 2) + 0.42 * np.exp(-(dt / 0.36) ** 2) * (1 + 1.4 * n)
        v *= 1 - paso(0.72, 0.97, d)
        fr[(i // 2) * L:(i // 2 + 1) * L, (i % 2) * L:(i % 2 + 1) * L] = color(v)
        # de lado: nace a la izquierda (u=0) y se afila hacia la derecha
        u = (x + 1) / 2
        lon = r.uniform(0.62, 0.92)
        an = 0.05 + 0.30 * np.maximum(np.sin(np.clip(u / lon, 0, 1) * math.pi), 0) ** 0.8 * (1 - 0.35 * u) + 0.02
        cen = 0.05 * np.sin(u * r.uniform(5, 9) + r.uniform(0, 6))
        w = 1.5 * np.exp(-((y - cen) / np.maximum(an, 0.02)) ** 2 * 1.6) * (1 - paso(lon * 0.70, lon, u + 0.22 * n)) * paso(0.0, 0.03, u) * (1 + 1.2 * n)
        w += 1.0 * np.exp(-((u - 0.05) / 0.09) ** 2 - (y / 0.12) ** 2)
        w *= 1 - paso(0.72, 0.97, np.abs(y))
        la[(i // 2) * L:(i // 2 + 1) * L, (i % 2) * L:(i % 2 + 1) * L] = color(w * (1 - paso(0.90, 0.99, u)))
    guarda(E, 'fogonazo.png', fr)
    guarda(E, 'fogonazo_lado.png', la)
    # disco suave y destello alargado
    q = np.exp(-(d / 0.36) ** 2) * (1 - paso(0.8, 1, d))
    guarda(E, 'brillo.png', np.dstack([np.ones((L, L, 3), np.float32), q])[::4, ::4])
    yy, xx = np.mgrid[0:32, 0:128].astype(np.float32)
    u, w = xx / 127, np.abs(yy / 31 * 2 - 1)
    q = np.exp(-(w / 0.34) ** 2) * paso(0, 0.55, u) * (1 - paso(0.90, 1.0, u))
    guarda(E, 'trazadora.png', np.dstack([np.ones((32, 128, 3), np.float32), q]))


# --- Interfaz --------------------------------------------------------------------
def dibuja(w, h, f, esc=4):
    im = Image.new('L', (w * esc, h * esc), 0)
    f(ImageDraw.Draw(im), w * esc, h * esc)
    return np.asarray(im.resize((w, h), Image.LANCZOS), np.float32) / 255


def blanco(n, a):
    guarda(U, n, np.dstack([np.ones((*a.shape, 3), np.float32), a]))


def interfaz():
    def golpe(d, w, h):
        for sx in (-1, 1):
            for sy in (-1, 1):
                c, a, b = w / 2, w * 0.17, w * 0.46
                d.line([c + sx * a, c + sy * a, c + sx * b, c + sy * b], fill=255, width=int(w * 0.052))
    blanco('golpe.png', dibuja(96, 96, golpe))

    L = 512
    y, x = np.mgrid[0:L, 0:L].astype(np.float32) / (L - 1) * 2 - 1
    d, t = np.hypot(x, y), np.degrees(np.arctan2(x, -y))
    a = np.exp(-((d - 0.80) / 0.055) ** 2) * (1 - paso(14, 34, np.abs(t))) + 0.35 * np.exp(-((d - 0.72) / 0.10) ** 2) * (1 - paso(8, 30, np.abs(t)))
    blanco('dano.png', np.clip(a, 0, 1)[:L // 2, L // 4:3 * L // 4])
    # vineta: vacia en el centro, con venas de ruido en el borde
    r = np.random.default_rng(3)
    n = sum(nd.gaussian_filter(r.standard_normal((L, L)).astype(np.float32), s) / (1 / (s * 3.5)) * p for s, p in ((26, 0.5), (11, 0.3), (5, 0.2)))
    v = paso(0.62, 1.28, np.hypot(x * 0.98, y * 0.98) + 0.10 * n)
    blanco('vineta.png', np.clip(v, 0, 1)[::2, ::2])
    # degradados para los fondos del marcador
    u = np.linspace(0, 1, 256, dtype=np.float32)
    blanco('banda.png', np.tile((1 - u) ** 1.35, (8, 1)))
    k = np.linspace(-1, 1, 256, dtype=np.float32)
    blanco('banda_centro.png', np.tile((1 - np.abs(k)) ** 0.9, (8, 1)))
    blanco('sombra.png', np.clip(1 - np.hypot(*np.mgrid[-1:1:64j, -1:1:64j]), 0, 1).astype(np.float32) ** 1.4)

    def cruz(d, w, h):
        g = w * 0.15
        d.rounded_rectangle([w / 2 - g, h * 0.10, w / 2 + g, h * 0.90], int(g * 0.3), fill=255)
        d.rounded_rectangle([w * 0.10, h / 2 - g, w * 0.90, h / 2 + g], int(g * 0.3), fill=255)
    blanco('vida.png', dibuja(64, 64, cruz))

    def balas(d, w, h):
        for i in range(3):
            x0 = w * (0.16 + 0.27 * i)
            d.rectangle([x0, h * 0.42, x0 + w * 0.16, h * 0.92], fill=255)
            d.pieslice([x0, h * 0.14, x0 + w * 0.16, h * 0.62], 180, 360, fill=255)
            d.rectangle([x0 + w * 0.015, h * 0.36, x0 + w * 0.145, h * 0.42], fill=255)
    blanco('municion.png', dibuja(64, 64, balas))

    def rombo(d, w, h):
        c = w / 2
        d.polygon([(c, h * 0.06), (w * 0.94, c), (c, h * 0.94), (w * 0.06, c)], outline=255, width=int(w * 0.07))
        d.polygon([(c, h * 0.34), (w * 0.66, c), (c, h * 0.66), (w * 0.34, c)], fill=255)
    blanco('objetivo.png', dibuja(64, 64, rombo))

    def aro(d, w, h):
        d.ellipse([w * 0.06, h * 0.06, w * 0.94, h * 0.94], outline=255, width=int(w * 0.085))
    blanco('aro.png', dibuja(128, 128, aro))

    def ojo(d, w, h):  # alerta: triangulo con exclamacion
        d.polygon([(w * 0.5, h * 0.08), (w * 0.95, h * 0.90), (w * 0.05, h * 0.90)], fill=255)
        d.rectangle([w * 0.465, h * 0.36, w * 0.535, h * 0.64], fill=0)
        d.rectangle([w * 0.465, h * 0.71, w * 0.535, h * 0.79], fill=0)
    blanco('alerta.png', dibuja(64, 64, ojo))
    blanco('punto.png', dibuja(32, 32, lambda d, w, h: d.ellipse([w * 0.1, h * 0.1, w * 0.9, h * 0.9], fill=255)))

    def silueta(glb, n, w, h, giro):
        """La silueta del arma de lado, de sus triangulos."""
        import json
        import struct
        b = open(os.path.join(G, glb), 'rb').read()
        nj = struct.unpack('<I', b[12:16])[0]
        j = json.loads(b[20:20 + nj])
        dat = b[20 + nj + 8:]

        def acc(i):
            q = j['accessors'][i]
            v = j['bufferViews'][q['bufferView']]
            dt = {5126: '<f4', 5125: '<u4', 5123: '<u2', 5121: 'u1'}[q['componentType']]
            c = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3, 'VEC4': 4}[q['type']]
            o = v.get('byteOffset', 0) + q.get('byteOffset', 0)
            return np.frombuffer(dat, dt, q['count'] * c, o).reshape(-1, c)
        tri = []
        for m in j['meshes']:
            for p in m['primitives']:
                P = acc(p['attributes']['POSITION'])
                tri.append(P[acc(p['indices']).ravel()].reshape(-1, 3, 3))
        T = np.concatenate(tri)[:, :, [2, 1]]  # de lado: z a lo largo, y arriba
        T = T * np.array([giro, -1])
        lo, hi = T.reshape(-1, 2).min(0), T.reshape(-1, 2).max(0)
        e = min((w - 8) / (hi[0] - lo[0]), (h - 8) / (hi[1] - lo[1])) * 4
        im = Image.new('L', (w * 4, h * 4), 0)
        d = ImageDraw.Draw(im)
        des = np.array([w * 2, h * 2]) - (lo + hi) / 2 * e
        for q in T:
            d.polygon([tuple(p * e + des) for p in q], fill=255)
        blanco(n, np.asarray(im.resize((w, h), Image.LANCZOS), np.float32) / 255)
    silueta('Fusil.glb', 'arma_fusil.png', 320, 110, 1)
    silueta('PistolaMundo.glb', 'arma_pistola.png', 160, 110, 1)


def mallas():
    from glb import Glb
    # Fogonazo: una estrella de frente y tres lenguas cruzadas a lo largo del canon (motor: -Z hacia delante).
    g = Glb()
    tf = g.textura(os.path.join(E, 'fogonazo.png'))
    tl = g.textura(os.path.join(E, 'fogonazo_lado.png'))
    mf = g.material('Fogonazo', color=(1, 1, 1, 1), rug=1, t_color=tf, alfa='BLEND', doble=True)
    ml = g.material('FogonazoLado', color=(1, 1, 1, 1), rug=1, t_color=tl, alfa='BLEND', doble=True)

    def quads(ps, us):
        P = np.array(ps, np.float32).reshape(-1, 3)
        n = len(ps)
        N = np.concatenate([np.tile(np.cross(np.subtract(q[1], q[0]), np.subtract(q[3], q[0])), (4, 1)) for q in ps])
        N = N / np.linalg.norm(N, axis=1, keepdims=True)
        I = np.concatenate([[[4 * k, 4 * k + 1, 4 * k + 2], [4 * k, 4 * k + 2, 4 * k + 3]] for k in range(n)])
        ejes = lambda q: q[:, [0, 2, 1]] * np.array([1, -1, 1])  # noqa: E731  (del motor a los de Blender, que pide Glb)
        uv = np.array(us, np.float32).reshape(-1, 2)
        uv[:, 1] = 1 - uv[:, 1]
        return {'P': ejes(P), 'N': ejes(N), 'UV': uv, 'I': I}

    def celda(i):
        c, f = (i % 2) * 0.5, (i // 2) * 0.5
        return [[c, f + 0.5], [c + 0.5, f + 0.5], [c + 0.5, f], [c, f]]
    for v in range(4):  # cuatro variantes, un modelo cada una
        s = 0.5
        frente = quads([[(-s, -s, -0.02), (s, -s, -0.02), (s, s, -0.02), (-s, s, -0.02)]], [celda(v)])
        ps, us = [], []
        for k in range(3):
            t = math.pi * k / 3 + 0.4 * v
            c, q = math.cos(t) * 0.34, math.sin(t) * 0.34
            ps.append([(-c, -q, 0.03), (-c, -q, -1.0), (c, q, -1.0), (c, q, 0.03)])
            us.append([[p[0], p[1]] for p in celda((v + k) % 4)])
        m = g.malla(f'Fogonazo{v}', [dict(mat=mf, **frente), dict(mat=ml, **quads(ps, us))])
        g.nodo(f'Fogonazo{v}', malla=m)
    g.guarda(os.path.join(G, 'Fogonazo.glb'))
    g = Glb()
    tt = g.textura(os.path.join(E, 'trazadora.png'))
    mt = g.material('Trazadora', color=(1, 0.72, 0.38, 1), rug=1, t_color=tt, alfa='BLEND', doble=True)
    ps = [[(-0.5, 0, 0.5), (-0.5, 0, -0.5), (0.5, 0, -0.5), (0.5, 0, 0.5)], [(0, -0.5, 0.5), (0, -0.5, -0.5), (0, 0.5, -0.5), (0, 0.5, 0.5)]]
    g.nodo('Trazadora', malla=g.malla('Trazadora', [dict(mat=mt, **quads(ps, [[[0, 1], [1, 1], [1, 0], [0, 0]]] * 2))]))
    g.guarda(os.path.join(G, 'Trazadora.glb'))


HAZ = {'humo': lambda: bocanada('humo.png', 128, f_humo, (6, 6), 1), 'polvo': lambda: bocanada('polvo.png', 128, f_polvo, (6, 6), 2),
       'trozos': trozos, 'sangre': sangre, 'fogonazo': fogonazo, 'interfaz': interfaz, 'mallas': mallas}
for q in sys.argv[3:] or HAZ:
    HAZ[q]()
    print(q, flush=True)
for c in (E, U):
    print(c, sum(os.path.getsize(os.path.join(c, f)) for f in os.listdir(c)) // 1024, 'KB')
