# Texturas de los niveles: recomprime las de Poly Haven (CC0) y prepara las derivadas (pinturas de contenedor, tonos).
#   python -I texturas_nivel.py <carpeta pht> <salida accion/Texturas/Nivel> [nombre...]
import os
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

# nombre: (origen, lado color, lado normal, calidad, ajustes)
#   luz: multiplica el color; sat: saturacion; tono: color al que se lleva (rgb 0..1, cuanto)
T = {
    'asfalto': ('asphalt_02', 2048, 2048, 80, {'luz': 1.15, 'sat': 0.7}),
    'asfalto_viejo': ('worn_asphalt', 2048, 1024, 78, {'luz': 1.7, 'sat': 0.35}),
    'hormigon_suelo': ('concrete_floor_worn_001', 2048, 1024, 80, {'luz': 1.55, 'sat': 0.6, 'tono': ((0.52, 0.50, 0.46), 0.25)}),
    'hormigon_muro': ('concrete_layers_02', 2048, 1024, 80, {}),
    'hormigon_panel': ('concrete_wall_008', 2048, 1024, 80, {'luz': 0.95, 'sat': 0.6}),
    'ladrillo': ('factory_brick', 2048, 2048, 82, {'sat': 0.92, 'luz': 0.92}),
    'ladrillo_pintado': ('whitewashed_brick', 2048, 1024, 80, {'sat': 0.6}),
    'chapa_verde': ('factory_wall', 2048, 1024, 80, {'sat': 0.55, 'luz': 0.9}),
    'chapa_cubierta': ('worn_corrugated_iron', 2048, 1024, 80, {'sat': 0.7}),
    'chapa_gris': ('corrugated_iron_02', 1024, 1024, 82, {'luz': 1.25}),
    'acero_verde': ('green_metal_rust', 1024, 1024, 84, {'luz': 1.1, 'sat': 0.8}),
    'acero_oxido': ('rusty_metal_sheet', 1024, 1024, 82, {'sat': 0.7, 'luz': 0.8}),
    'acero_azul': ('blue_metal_plate', 1024, 1024, 84, {'luz': 1.2}),
    'chapa_lagrima': ('metal_plate', 1024, 1024, 84, {'sat': 0.45, 'luz': 1.5}),
    'yeso_roto': ('worn_plaster_wall', 2048, 1024, 80, {}),
    'yeso_pintado': ('painted_plaster_wall', 1024, 1024, 82, {'sat': 0.8, 'luz': 0.95}),
    'yeso_techo': ('plastered_wall_04', 1024, 1024, 80, {'luz': 1.15}),
    'zocalo_verde': ('painted_concrete', 2048, 1024, 80, {'sat': 0.7}),
    'baldosa': ('worn_tile_floor', 2048, 1024, 80, {'luz': 1.25, 'sat': 0.8}),
    'grava': ('gravel_floor_02', 1024, 1024, 82, {'luz': 0.75}),
    'hierba': ('leafy_grass', 2048, 1024, 78, {'sat': 0.85, 'luz': 0.85}),
    'tierra': ('forest_ground_04', 1024, 1024, 82, {'luz': 0.9}),
    'tablon': ('old_planks_02', 1024, 1024, 84, {'luz': 1.1}),
    'persiana': ('painted_metal_shutter', 1024, 1024, 84, {'luz': 0.85}),
    'adoquin': ('concrete_pavement', 1024, 1024, 82, {}),
}
# Pinturas de contenedor: color, oxido y mugre sobre la chapa lisa (la greca es geometria).
PINTURAS = {
    'pintura_roja': (0.34, 0.085, 0.055), 'pintura_azul': (0.055, 0.13, 0.24), 'pintura_verde': (0.09, 0.19, 0.12),
    'pintura_blanca': (0.60, 0.59, 0.55), 'pintura_naranja': (0.45, 0.185, 0.062), 'pintura_amarilla': (0.50, 0.335, 0.07), 'pintura_gris': (0.23, 0.25, 0.26),
}


def lee(E, i, k, lado):
    p = os.path.join(E, i, f'{i}_{k}.jpg')
    a = Image.open(p).convert('RGB')
    return a.resize((lado, lado), Image.LANCZOS) if a.size != (lado, lado) else a


def lin(c):
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def srgb(c):
    c = np.clip(c, 0, 1)
    return np.where(c <= 0.0031308, c * 12.92, 1.055 * c ** (1 / 2.4) - 0.055)


def normal(E, i, S, n, lado, q=86):
    a = np.asarray(lee(E, i, 'normal', lado), np.float32) / 127.5 - 1
    a /= np.maximum(np.linalg.norm(a, axis=2, keepdims=True), 1e-6)
    Image.fromarray(((a * 0.5 + 0.5) * 255 + 0.5).astype(np.uint8)).save(os.path.join(S, n + '_n.jpg'), quality=q, subsampling=0)


def guarda_r(S, n, r, lado=1024):
    Image.fromarray((np.clip(r, 0, 1) * 255 + 0.5).astype(np.uint8)).resize((lado, lado), Image.LANCZOS).save(os.path.join(S, n + '_r.jpg'), quality=80)


def base(E, S, n):
    i, lc, ln, q, k = T[n]
    c = lin(np.asarray(lee(E, i, 'color', lc), np.float32) / 255)
    lu = (c @ np.array([0.2126, 0.7152, 0.0722], np.float32))[..., None]
    c = lu + (c - lu) * k.get('sat', 1.0)
    c = c * k.get('luz', 1.0)
    if 'tono' in k:
        t, cu = k['tono']
        c = c * (1 - cu) + lu * k.get('luz', 1) / max(lu.mean() * k.get('luz', 1), 1e-4) * lin(np.array(t, np.float32)) * cu
    Image.fromarray((srgb(c) * 255 + 0.5).astype(np.uint8)).save(os.path.join(S, n + '_c.jpg'), quality=q)
    normal(E, i, S, n, ln)
    o = np.asarray(lee(E, i, 'orm', 1024), np.float32) / 255
    guarda_r(S, n, o[..., 1])
    return float(o[..., 2].mean()), srgb(np.array([c[..., k].mean() for k in range(3)])).round(2).tolist()


def ruido(lado, e, sem):
    r = np.random.default_rng(sem).random((e, e)).astype(np.float32)
    a = Image.fromarray(np.tile(r, (3, 3))).resize((lado * 3, lado * 3), Image.BICUBIC)
    return np.asarray(a)[lado:2 * lado, lado:2 * lado]


def pintura(E, S, n):
    L = 1024
    rgb = np.array(PINTURAS[n], np.float32)
    ox = lin(np.asarray(lee(E, 'rusty_metal_02', 'color', L), np.float32) / 255)
    s = (ox.max(2) - ox.min(2)) / np.maximum(ox.max(2), 1e-4)  # saturado = oxido
    det = np.asarray(lee(E, 'container_side', 'color', L).convert('L').filter(ImageFilter.GaussianBlur(0.6)), np.float32) / 255
    det = det / np.asarray(Image.fromarray((det * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(40)), np.float32) * 255
    f = ruido(L, 5, 11) * 0.55 + ruido(L, 13, 12) * 0.3 + ruido(L, 37, 13) * 0.15
    # Chorretones verticales
    ch = np.random.default_rng(4).random((1, 170)).astype(np.float32) ** 6
    ch = np.asarray(Image.fromarray(np.repeat(ch, 8, 0)).resize((L, L), Image.BICUBIC))
    ch = ch * (0.4 + 0.6 * ruido(L, 7, 15))
    if n == 'pintura_amarilla':  # va en vigas tumbadas: ni chorretones ni la greca de la foto
        ch, det = ch * 0.12, 1 + (det - 1) * 0.3
    m_ox = np.clip((s - 0.45) * 2.2, 0, 1) * np.clip((f - 0.56) * 7, 0, 1)
    gasto = np.clip((ruido(L, 3, 21) * 0.6 + ruido(L, 9, 22) * 0.4 - 0.35) * 1.6, 0, 1)
    c = rgb * (0.80 + 0.35 * gasto)[..., None] * det[..., None] ** 1.5
    lu = c.mean(2, keepdims=True)
    c = c * (1 - 0.22 * gasto[..., None]) + (lu * 0.6 + 0.10) * 0.22 * gasto[..., None]  # decolorada por el sol
    c = c * (1 - 0.45 * ch[..., None]) + np.array([0.055, 0.030, 0.016]) * 0.45 * ch[..., None]
    oxido = ox * np.array([0.52, 0.42, 0.34])
    c = c * (1 - m_ox[..., None]) + oxido * m_ox[..., None]
    borde = np.clip(np.asarray(Image.fromarray((m_ox * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(3)), np.float32) / 255 - m_ox, 0, 1)
    c = c * (1 - 0.6 * borde[..., None])
    Image.fromarray((srgb(c) * 255 + 0.5).astype(np.uint8)).save(os.path.join(S, n + '_c.jpg'), quality=82)
    r = 0.46 + 0.10 * gasto + 0.12 * ch + 0.38 * m_ox + 0.05 * (det - 1)
    guarda_r(S, n, r, 512)
    if n == 'pintura_roja':  # el relieve es el mismo para todas
        h = np.asarray(Image.fromarray((np.clip(m_ox * 0.7 + 0.12 * det * 0.5, 0, 1) * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(1.0)), np.float32) / 255
        gx, gy = np.roll(h, 1, 1) - np.roll(h, -1, 1), np.roll(h, 1, 0) - np.roll(h, -1, 0)
        N = np.stack([gx * 2.0, -gy * 2.0, np.ones_like(h)], 2)
        N /= np.linalg.norm(N, axis=2, keepdims=True)
        Image.fromarray(((N * 0.5 + 0.5) * 255 + 0.5).astype(np.uint8)).save(os.path.join(S, 'pintura_n.jpg'), quality=86, subsampling=0)


def espino(S):
    """Tres hilos de alambre de espino en 1 x 0,5 m, con alfa: de lejos se desvanece en vez de quedar en rayitas."""
    K, W, H = 3, 1024, 512
    A = Image.new('L', (W * K, H * K), 0)
    d = ImageDraw.Draw(A)
    r = np.random.default_rng(9)
    x = np.arange(-8, W + 9, 2.0)
    for h in (0.07, 0.25, 0.43):
        baja = 1.6 * np.sin(x / W * 2 * np.pi + r.uniform(0, 6)) + 1.0 * np.sin(x / W * 6 * np.pi + r.uniform(0, 6))
        for f in (0, np.pi):  # dos hebras retorcidas
            y = h * 1024 + baja + 1.7 * np.sin(x / W * 2 * np.pi * 26 + f)
            d.line([(a * K, b * K) for a, b in zip(x, y)], fill=255, width=round(2.4 * K))
        for i in range(8):  # puas
            px = (i + 0.5) * W / 8 + r.uniform(-6, 6)
            py = h * 1024 + np.interp(px, x, baja)
            d.line([((px - 4) * K, (py - 3) * K), ((px + 4) * K, (py + 3) * K)], fill=255, width=6 * K)
            for a in (0.9, 2.3, 4.1, 5.4):
                a += r.uniform(-0.3, 0.3)
                d.line([(px * K, py * K), ((px + 15 * np.cos(a)) * K, (py + 15 * np.sin(a)) * K)], fill=255, width=round(1.9 * K))
    A = A.resize((W, H), Image.LANCZOS)
    f = ruido(W, 24, 3)[:H]
    c = np.array([0.16, 0.13, 0.11]) * (1 - f[..., None]) + np.array([0.17, 0.085, 0.045]) * f[..., None]
    a = Image.fromarray((srgb(c) * 255 + 0.5).astype(np.uint8))
    a.putalpha(A)
    a.save(os.path.join(S, 'espino.png'), optimize=True)


if __name__ == '__main__':
    E, S = sys.argv[1:3]
    os.makedirs(S, exist_ok=True)
    for n in sys.argv[3:] or list(T) + list(PINTURAS) + ['espino']:
        if n in T:
            m, c = base(E, S, n)
            print(n, 'metal', round(m, 2), 'color', c, flush=True)
        elif n == 'espino':
            espino(S)
        else:
            pintura(E, S, n)
            print(n, flush=True)
    print('total', sum(os.path.getsize(os.path.join(S, f)) for f in os.listdir(S)) // 1024, 'KB')
