# Lo que pinta el aro de luz del estudio: AroEstudio, AroContraluz y AroSilueta (2048 x 512) y la caja cenital.
#   u: vuelta (0.75 = hacia la camara, 0.5 = a su derecha, 0.25 = detras del coche); v: de 0.02 a 3.42 m de alto
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); from rutas import *
import numpy as np, sys; from PIL import Image
S = ASSETS + 'Texturas/' if len(sys.argv) < 2 else sys.argv[1]; rng = np.random.default_rng(3); W, H = 2048, 512
y, x = np.mgrid[0:H, 0:W].astype(np.float64); f = 270 - 360 * (x + .5) / W; f = (f + 180) % 360 - 180; a = np.abs(f); h = .02 + 3.40 * (1 - (y + .5) / H)
s = lambda t: np.clip(t, 0, 1) ** 2 * (3 - 2 * np.clip(t, 0, 1)); entre = lambda q, lo, hi, b0, b1: s((q - lo) / b0) * s((hi - q) / b1)
def guarda(g, n): g = np.clip(g, 0, 1) ** (1 / 2.2) * 255 + rng.uniform(-.5, .5, g.shape); Image.fromarray(np.repeat(np.clip(g, 0, 255).round().astype(np.uint8)[..., None], 3, 2)).save(S + n, optimize=True); print(n, round(float((np.clip(g, 0, 255) / 255).mean()), 3))
def tiras(c, ancho, bajo=.05, alto=3.2): return entre(a, c - ancho, c + ancho, .7, .7) * entre(h, bajo, alto, .04, .04) * (.55 + .45 * h / 3.2)
# estudio: dos tiras de perfil, la banda larga del costado y un contraluz suave detras
banda = entre(a, -1, 112, .1, 9) * entre(h, .92, 2.10, .30, .035) * (.25 + .75 * np.clip((h - .92) / 1.18, 0, 1) ** 1.4) * (.38 + .62 * np.sin(np.radians(np.minimum(a, 90))) ** 2)
detras = s((a - 128) / 22) * s((h - 1.0) / 2.0); suelo = s((.95 - h) / .5) * .035
guarda(np.maximum.reduce([.70 * tiras(127, 3.0), .42 * banda, suelo + .010]), 'AroEstudio.png')
# contraluz: el fondo entero encendido detras y casi nada delante
guarda(np.maximum.reduce([tiras(122, 3.6), .05 * banda + .006]), 'AroContraluz.png')
# silueta: solo dos hilos de luz
guarda(np.maximum.reduce([tiras(133, 2.6), .30 * tiras(98, 1.6), .0015 + 0 * h]), 'AroSilueta.png')
W, H = 1024, 512; y, x = np.mgrid[0:H, 0:W].astype(np.float64); p, q = np.abs((x + .5) / W * 2 - 1), np.abs((y + .5) / H * 2 - 1)
largo = (x + .5) / W                 # 1 = sobre el morro, 0 = sobre la zaga: el morro recibe una luz que se apaga y deja ver los faros
guarda((1 - .52 * q ** 1.7) * (.13 + .87 * s((1.0 - largo) / .52)) * (1 - .45 * s((.16 - largo) / .16)) * s((1 - p) / .010) * s((1 - q) / .030), 'CajaCenital.png')
