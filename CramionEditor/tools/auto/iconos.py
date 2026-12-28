# Las imagenes de la interfaz: una muestra redonda por pintura y el anillo del
# elegido. Uso: python iconos.py <carpeta de salida>
import sys
import numpy as np
from PIL import Image

SALIDA = sys.argv[1]
N, SS = 160, 4  # lado final y sobremuestreo

# Los mismos tonos que kPaints en TemplateCar.cpp (sRGB): frente, canto, metalizado, satinado.
PINTURAS = [
    ((0.50, 0.010, 0.016), (0.10, 0.0, 0.006), 0.65, 0.0),
    ((0.030, 0.13, 0.50), (0.008, 0.015, 0.12), 0.80, 0.0),
    ((0.42, 0.42, 0.43), (0.13, 0.13, 0.14), 0.95, 0.0),
    ((0.86, 0.86, 0.84), (0.70, 0.71, 0.73), 0.18, 0.0),
    ((0.055, 0.057, 0.062), (0.02, 0.02, 0.025), 0.45, 0.0),
    ((0.035, 0.21, 0.12), (0.008, 0.05, 0.035), 0.75, 0.0),
    ((0.80, 0.20, 0.018), (0.36, 0.035, 0.0), 0.60, 0.0),
    ((0.40, 0.29, 0.19), (0.13, 0.085, 0.055), 0.95, 1.0),
]


def lineal(c):
    c = np.asarray(c, float)
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def srgb(c):
    c = np.clip(c, 0, 1)
    return np.where(c <= 0.0031308, c * 12.92, 1.055 * c ** (1 / 2.4) - 0.055)


def paso(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def baja(rgba):
    """Promedia SS x SS con el color premultiplicado (sin halo en el borde)."""
    a = rgba[..., 3:]
    p = np.concatenate([rgba[..., :3] * a, a], -1)
    n = p.shape[0] // SS
    p = p.reshape(n, SS, n, SS, 4).mean((1, 3))
    a = np.maximum(p[..., 3:], 1e-6)
    return np.concatenate([p[..., :3] / a, p[..., 3:]], -1)


def guarda(rgba, nombre):
    r = baja(rgba)
    r[..., :3] = srgb(r[..., :3])
    Image.fromarray((np.clip(r, 0, 1) * 255 + 0.5).astype(np.uint8), 'RGBA').save(f'{SALIDA}/{nombre}.png', optimize=True)


m = N * SS
y, x = (np.mgrid[0:m, 0:m] + 0.5) / m * 2 - 1
radio = np.hypot(x, y)

# Una bola pintada en un estudio: caja de luz cenital, una tira a la izquierda y
# suelo claro abajo.
r = 0.97
nx, ny = x / r, -y / r
nz = np.sqrt(np.clip(1 - nx**2 - ny**2, 0, 1))
rx, ry, rz = 2 * nz * nx, 2 * nz * ny, 2 * nz * nz - 1
fresnel = 0.04 + 0.96 * (1 - nz) ** 5
for i, (frente, canto, metal, mate) in enumerate(PINTURAS):
    b = 0.05 + 0.35 * mate  # lo que se emborronan los bordes de las luces
    caja = paso(0.62 - b, 0.62 + b, ry) * paso(0.75 + b, 0.75 - b, np.abs(rx))
    tira = paso(0.10 + b, 0.10 - b, np.abs(rx + 0.72)) * paso(-0.35 - b, -0.35 + b, ry) * paso(0.55 + b, 0.55 - b, ry)
    suelo = 0.22 * paso(0.0, -0.7, ry)
    reflejo = (3.0 * caja + 2.0 * tira) * (1 - 0.55 * mate) + suelo + 0.05
    base = lineal(frente) * nz[..., None] ** (0.5 + metal) + lineal(canto) * (1 - nz[..., None] ** (0.5 + metal))
    luz = 0.42 + 0.95 * np.clip(0.75 * ny + 0.45 * nz - 0.25 * nx, 0, 1) + metal * 0.7 * np.clip(0.8 * ny + 0.6 * nz, 0, 1) ** 6
    color = base * luz[..., None] * 1.25 + (fresnel * reflejo)[..., None]
    guarda(np.dstack([color, (radio < r).astype(float)]), f'Pintura{i + 1}')

# Anillo blanco: la muestra queda dentro, con aire.
anillo = ((radio < 0.98) & (radio > 0.90)).astype(float)
guarda(np.dstack([np.ones((m, m, 3)), anillo]), 'Anillo')
