# Lo que hay dentro de "Terminal Sur": contenedores, objetos, luces, coberturas, rutas y sonidos (lo ejecuta nivel_tps.py).
tapas = []  # lo que sirve de parapeto: (x, y, medio largo, medio ancho, giro, alto)
CA, CO, CB = 1.219, 3.029, 2.591  # contenedor: medio ancho, medio largo y alto


def tapa(x, y, hx, hy, giro, alto):
    tapas.append((x, y, hx, hy, giro, alto))


def cont(x, y, giro, color, z=0.0, abierto=False, **k):
    n.prop('Kit_ContenedorAbierto' if abierto else 'Kit_Contenedor', (x, y, z), giro, c='malla', sup='Metal', mats={'Pintura': 'Pintura' + color}, **k)
    if z < 1.0:
        tapa(x, y, CA, CO, giro, CB)


def pila(x, y, giro, *colores):
    for k, c in enumerate(colores):
        cont(x + float(r.normal(0, 0.04)) * k, y + float(r.normal(0, 0.04)) * k, giro + float(r.normal(0, 0.5)) * k + 180 * int(r.integers(0, 2)), c, CB * k)


def suelta(m, x, y, giro, hx, hy, alto, z=0.0, sup='Madera', esc=1.0, c='caja', **k):
    n.prop(m, (x, y, z), giro, esc, c=c, sup=sup, **k)
    if z < 0.3:
        tapa(x, y, hx * esc, hy * esc, giro, alto * esc)


def valla(x, y, giro, alta=False):
    suelta('concrete_road_barrier_02' if alta else 'concrete_road_barrier', x, y, giro, 1.0, 0.32, 1.35 if alta else 0.85, sup='Hormigon', c='convexo')


def bloque(x, y, giro, z=0.0):
    suelta('Kit_Bloque', x, y, giro, 0.8, 0.4, 0.8, z, 'Hormigon')


def cajon(x, y, giro, bajo=False, z=0.0):
    suelta('Kit_CajonBajo' if bajo else 'Kit_Cajon', x, y, giro, 0.6, 0.6, 0.77 if bajo else 1.12, z)


def bidon(x, y, z=0.0):
    n.prop(('Barrel_01', 'Barrel_02', 'barrel_03')[int(r.integers(0, 3))], (x, y, z), float(r.uniform(0, 360)), c='cilindro')


def pales(x, y, giro, k):
    for i in range(k):
        n.prop('Kit_Pale', (x + float(r.normal(0, 0.02)), y + float(r.normal(0, 0.02)), 0.145 * i), giro + float(r.normal(0, 2)), c='caja', sup='Madera')


# === Verjas ===================================================================
for y in (0, 56):
    for m in ('gate_marco', 'gate_izq', 'gate_der'):
        n.prop(m, (0, y, 0), 0 if y == 0 else 180, c='no' if m == 'gate_marco' else 'caja', n=('Verja sur ' if y == 0 else 'Verja norte ') + m[5:])

# === Contenedores =============================================================
pila(-11.9, 14.7, 90, 'Azul')
pila(-5.8, 14.6, 90, 'Naranja', 'Gris')
pila(-11.9, 18.5, 90, 'Verde', 'Blanca')
pila(-5.8, 18.6, 90, 'Gris')
pila(-8.8, 21.1, 90, 'Roja', 'Azul')
pila(6.5, 15.1, 90, 'Roja')
pila(12.7, 15.0, 90, 'Verde', 'Naranja')
pila(6.5, 18.9, 90, 'Blanca', 'Azul')
pila(12.7, 19.0, 90, 'Gris')
pila(-13.2, 32.8, 0, 'Naranja', 'Gris')
cont(-10.3, 33.4, 0, 'Verde', abierto=True, n='Contenedor abierto')
pila(-7.3, 32.6, 0, 'Azul', 'Roja')
pila(8.0, 31.0, 90, 'Roja')
pila(8.2, 33.7, 90, 'Azul', 'Blanca')
pila(-22.3, 27.4, 0, 'Blanca', 'Verde')
pila(-22.2, 33.7, 0, 'Naranja')
pila(22.3, 26.6, 0, 'Gris', 'Roja')
pila(22.3, 20.2, 0, 'Azul')
pila(5.0, 50.4, 0, 'Verde')
cont(xc, yc, 90, 'Roja', 9.35 - CB + 0.03, n='Contenedor izado')

# === Parapetos ================================================================
valla(-2.2, 8.6, 6)
valla(2.6, 9.3, -4)
valla(-0.9, 13.4, 88)
valla(2.2, 21.6, 3)
valla(-2.2, 24.2, -5)
valla(-0.1, 24.35, 2)
valla(5.9, 25.0, 88, True)
valla(-17.8, 16.2, 2)
valla(-19.0, 23.6, 86)
valla(17.6, 16.0, -3)
valla(19.6, 23.7, 4, True)
valla(-1.2, 43.6, 4)
valla(1.0, 44.0, -7)
valla(-1.6, 34.6, 90, True)
bloque(-20.4, 21.7, 2)
bloque(-18.7, 21.8, -3)
bloque(-19.6, 21.75, 0, 0.82)
bloque(2.7, 28.6, 91)
bloque(2.7, 30.3, 88)
bloque(16.6, 34.9, 0)
bloque(18.3, 34.9, 3)
cajon(-8.0, 25.8, 8)
cajon(-6.7, 25.9, -4, True)
cajon(10.2, 24.4, 12)
cajon(10.4, 25.7, 88, True)
cajon(-17.2, 9.6, 4)
cajon(-15.9, 9.5, 84, True)
cajon(12.2, 9.8, 10)
cajon(4.6, 38.8, 3)
cajon(3.3, 38.9, 95, True)
n.prop('wooden_crate_02', (-8.0, 25.8, 1.12), 32, c='caja', sup='Madera')
suelta('Kit_Bobina', -16.2, 28.9, 30, 0.43, 0.75, 1.5)
suelta('Kit_Bobina', 16.8, 9.2, 74, 0.43, 0.75, 1.5)
suelta('Kit_Bobina', 1.9, 35.6, 12, 0.43, 0.75, 1.5)
suelta('Kit_Tubos', 13.4, 28.6, 2, 2.9, 0.55, 0.62, sup='Metal')
suelta('Kit_Tubos', -20.6, 40.6, 1, 2.9, 0.55, 0.62, sup='Metal')
suelta('covered_car', 9.4, 5.2, 96, 0.95, 2.4, 1.35, sup='Plastico', c='convexo', n='Coche tapado')

# === Relleno ==================================================================
for x, y in ((-3.6, 21.6), (-3.2, 22.2), (15.0, 21.5), (15.6, 21.9), (14.9, 22.2), (-15.8, 36.6), (-15.2, 36.9), (23.2, 31.2), (22.5, 31.4), (22.9, 32.0), (6.9, 46.4), (6.8, 47.2)):
    bidon(x, y)
for x, y, g, k in ((-23.0, 10.6, 90, 6), (-21.4, 10.4, 88, 3), (15.2, 5.6, 4, 5), (3.6, 27.0, 0, 2), (-14.6, 40.4, 88, 4), (6.9, 36.2, 2, 5)):
    pales(x, y, g, k)
for k in range(4):
    n.prop('old_tyre', (22.6 + 0.02 * k, 8.6, 0.08 + 0.165 * k), 40 * k, c='caja' if k < 3 else 'no', sup='Goma', inc=(90, 0), esc=1.05)
n.prop('old_tyre', (21.6, 9.0, 0.0), 70, c='caja', sup='Goma', inc=(-14, 0))
n.prop('metal_trash_can', (-6.5, 4.6, 0), 0, c='caja')
for x, y, g in ((-6.2, 9.0, 10), (-6.4, 9.7, 120), (23.0, 3.0, 200), (22.4, 2.5, 40)):
    n.prop('trashbag', (x, y, 0), g, c='no', sup='Plastico')
n.prop('exterior_aircon_unit', (-14.25, 7.4, 1.7), 90, c='caja')
n.prop('utility_box_02', (-7.6, 10.1, 0), 180, c='caja')
n.prop('power_box_01', (23.72, 16.2, 1.25), -90, c='caja')
n.prop('utility_box_01', (-23.6, 15.4, 0), 90, c='caja')
n.prop('ladder_sectioned_01', (-13.9, 21.1, 0.0), 90, c='caja', inc=(-9, 0))
n.prop('hand_truck', (4.2, 22.6, 0), 150, c='caja')
n.prop('industrial_storage_cart', (-12.6, 40.4, 0), 12, c='caja')
n.prop('flood_lights', (1.6, 33.4, 0), 200, c='caja')
n.prop('security_camera_01', (-6.85, 9.3, 2.75), 110, c='no')
n.prop('security_camera_01', (8.0, 50.6, 4.2), -80, c='no')
# Los tres generadores de la mision, con su cuadro y sus bidones de gasolina.
for i, (x, y, z, g) in enumerate(((-22.0, 19.7, 0, 96), (21.4, 48.8, 0.02, -84), (-21.4, 53.0, PM, 100))):
    n.prop('portable_generator', (x, y, z), g, 1.25, c='caja', n=f'Grupo {i + 1}')
    s = 1 if x > 0 else -1
    n.prop('utility_box_02', (x + s * 0.95, y + 1.35, z), -90 * s, c='caja')
    n.prop('metal_jerrycan_green', (x + 0.15, y - 1.05, z), 30 + 50 * i, c='caja')
    n.prop('metal_jerrycan_green', (x - 0.25, y - 1.2, z), 80 + 20 * i, c='caja')
# garita
n.prop('metal_office_desk', (-12.2, 5.9, 0.03), 0, c='caja')
n.prop('classic_laptop', (-12.3, 5.95, 0.82), 170, c='no')
n.prop('vintage_radio_transceiver', (-11.5, 5.8, 0.82), 176, c='no')
n.prop('Kit_Taquilla', (-13.55, 8.4, 0.03), 90, c='caja')
n.prop('worn_metal_rack', (-10.4, 9.15, 0.03), 180, c='caja')
n.prop('cardboard_box_01', (-10.4, 9.15, 0.65), 12, c='no', sup='Madera')
n.prop('metal_trash_can', (-9.0, 5.6, 0.03), 0, c='caja', esc=0.8)
# taller
for y in (52.0, 54.4):
    n.prop('steel_frame_shelves_03', (9.0, y, 0.02), 90, c='malla')
    for z in (0.19, 0.94, 1.68):
        for k in range(3):
            if r.random() < 0.3:
                continue
            m = ('cardboard_box_01', 'plastic_crate_01', 'industrial_pastic_container', 'metal_jerrycan_green')[int(r.integers(0, 4))]
            n.prop(m, (9.0, y - 0.78 + 0.78 * k, z), float(r.normal(0, 7)), c='no', sup='Madera', est=z)
n.prop('metal_office_desk', (22.7, 41.6, 0.02), -90, c='caja')
n.prop('drill_press_01', (22.95, 42.1, 0.81), -90, c='no')
n.prop('metal_tool_chest', (22.8, 41.0, 0.81), -90, c='caja')
n.prop('metal_office_desk', (22.7, 43.9, 0.02), -90, c='caja')
n.prop('tool_cart', (18.6, 44.6, 0.02), 30, c='caja')
n.prop('old_military_compressor', (12.4, 54.2, 0.02), 178, c='caja')
for x, y in ((22.9, 53.9), (22.45, 54.1), (22.9, 54.4)):
    n.prop('propane_tank', (x, y, 0.02), float(r.uniform(0, 360)), c='cilindro')
suelta('Kit_CajonBajo', 13.0, 44.4, 4, 0.6, 0.6, 0.77, 0.02)
suelta('Kit_Cajon', 14.4, 44.6, -6, 0.6, 0.6, 1.12, 0.02)
suelta('Kit_Bobina', 18.6, 50.6, 80, 0.43, 0.75, 1.5, 0.02)
suelta('Kit_Cajon', 12.2, 48.6, 12, 0.6, 0.6, 1.12, 0.02)
suelta('Kit_CajonBajo', 16.6, 40.6, 88, 0.6, 0.6, 0.77, 0.02)
n.prop('crane_carro', (14.6, 47.1, 5.2), 90, c='no') if False else None
for x, y in ((20.0, 55.0), (19.4, 54.9), (9.0, 50.6)):
    bidon(x, y, 0.02)
n.prop('korean_fire_extinguisher_01', (15.9, 38.6, 0.02), 0, c='no')
n.prop('power_box_01', (17.9, 38.4, 1.3), 0, c='caja')
# muelle
suelta('Kit_Cajon', -14.0, 48.4, 5, 0.6, 0.6, 1.12, PM)
suelta('Kit_Cajon', -14.1, 49.7, -3, 0.6, 0.6, 1.12, PM)
suelta('Kit_CajonBajo', -18.2, 50.4, 10, 0.6, 0.6, 0.77, PM)
suelta('Kit_CajonBajo', -20.2, 48.0, 86, 0.6, 0.6, 0.77, PM)
for q in ((-14.0, 48.4, 0.6, 0.6, 5, 1.12), (-14.1, 49.7, 0.6, 0.6, -3, 1.12), (-18.2, 50.4, 0.6, 0.6, 10, 0.77), (-20.2, 48.0, 0.6, 0.6, 86, 0.77)):
    tapa(*q)
for z in (0.0, 0.145, 0.29):
    n.prop('Kit_Pale', (-12.0, 54.4, PM + z), 2 + 6 * z, c='caja', sup='Madera')
for x, y, g in ((-12.1, 54.2, 80), (-11.85, 54.6, 96)):
    n.prop('cement_bag', (x, y, PM + 0.435), g, c='caja', sup='Tierra')
for x, y in ((-16.2, 55.2), (-15.5, 55.3), (-22.9, 47.0)):
    bidon(x, y, PM)
n.prop('hand_truck', (-17.6, 55.2, PM), 180, c='caja')
n.prop('wooden_military_crate', (-18.2, 50.4, PM + 0.77), 20, c='caja', sup='Madera')
# hierbajos al pie de la tapia y en las grietas
for a, b in (((-23.8, 0.3), (-23.8, 44.5)), ((-23.6, 0.2), (-2.2, 0.2)), ((2.2, 0.2), (23.6, 0.2)), ((23.8, 0.3), (23.8, 37.6)), ((-9.4, 55.7), (-2.2, 55.7)), ((2.2, 55.7), (7.6, 55.7))):
    a, b = np.array(a), np.array(b)
    L = np.linalg.norm(b - a)
    for k in range(int(L * 0.75)):
        q = a + (b - a) * r.random() + r.normal(0, 0.06, 2)
        n.prop(('shrub_a', 'shrub_b', 'shrub_c', 'shrub_d', 'weed_a', 'weed_b', 'weed_e')[int(r.integers(0, 7))], (q[0], q[1], -0.01), float(r.uniform(0, 360)), float(r.uniform(1.3, 3.2)), c='no', sup='Tierra', planta=True)
for x, y, hx, hy, g, h in list(tapas):
    if h < 2 or r.random() < 0.3:
        continue
    for k in range(3):  # al pie de los contenedores
        s = -1 if r.random() < 0.5 else 1
        t = float(r.uniform(-hy, hy))
        w = math.radians(g)
        q = (x + math.cos(w) * s * (hx + 0.06) - math.sin(w) * t, y + math.sin(w) * s * (hx + 0.06) + math.cos(w) * t)
        n.prop(('weed_a', 'weed_b', 'weed_c', 'weed_d', 'weed_e')[int(r.integers(0, 5))], (*q, -0.005), float(r.uniform(0, 360)), float(r.uniform(0.9, 2.0)), c='no', sup='Tierra', planta=True)

# === Calcomanias ==============================================================
AM, BL = (0.93, 0.68, 0.10), (0.86, 0.86, 0.83)
for x in (-3.0, 3.35):  # calles
    n.calco('linea_amarilla', (x, 17.0, 0), (9.6, 0.24), giro=90, op=0.85)
    n.calco('linea_amarilla', (x, 6.0, 0), (9.0, 0.24), giro=90, op=0.8)
for x in (-2.8, 3.9):
    n.calco('linea_amarilla', (x, 36.0, 0), (9.0, 0.24), giro=90, op=0.8)
for y in (22.6, 28.6):
    for x in (-10.5, -1.0, 8.5):
        n.calco('linea_blanca', (x, y, 0), (9.2, 0.24), op=0.75)
n.calco('flecha', (0.2, 11.2, 0), (1.3, 3.0), op=0.8)
n.calco('flecha', (0.2, 32.0, 0), (1.3, 3.0), op=0.8)
n.calco('no_aparcar', (0.0, 52.6, 0), (4.2, 0.66), op=0.8)
n.calco('franjas', (-3.2, 51.0, 0), (4.0, 0.62), giro=90, op=0.9)
for x, y, g, a, b in ((-1.4, 17.5, 4, 1.7, 12), (1.0, 27.0, -5, 1.7, 13), (-18.6, 18.0, 2, 1.7, 13), (18.7, 14.0, -3, 1.7, 13), (-2.6, 40.4, 60, 1.7, 9), (4.0, 24.8, 86, 1.7, 12)):
    n.calco(('rodada_1', 'rodada_2')[int(r.integers(0, 2))], (x, y, 0), (a, b), giro=g, op=0.55)
for x, y, s in ((-1.7, 10.4, 1.3), (9.6, 7.4, 1.6), (18.8, 19.6, 1.5), (-18.4, 25.8, 1.4), (12.6, 41.4, 1.5), (19.6, 47.4, 1.3), (-21.2, 18.2, 1.2), (3.4, 41.6, 1.4), (14.0, 23.4, 1.1), (-15.2, 23.8, 1.1)):
    n.calco(('aceite_1', 'aceite_2', 'aceite_3')[int(r.integers(0, 3))], (x, y, 0.02 if x > 8 and y > 38 else 0), (s, s), giro=float(r.uniform(0, 360)), op=0.8, rug=0.25)
for x, y, s in ((-6.4, 11.4, 3.2), (6.4, 23.0, 3.4), (-19.0, 30.4, 3.0), (1.0, 46.6, 3.4), (19.6, 7.0, 3.0)):
    g = f'grieta_{1 + int(r.integers(0, 2))}'
    n.calco(g, (x, y, 0), (s, s), giro=float(r.uniform(0, 360)), op=0.8, relieve=g + '_n.jpg')
k = 0
for x, y, hx, hy, g, h in tapas:  # matriculas de los contenedores
    if h < 2:
        continue
    w = math.radians(g)
    for s in (-1, 1):
        nn = (math.cos(w) * s, math.sin(w) * s, 0)
        t = (1 if (k // 2) % 2 else -1) * 1.75
        q = (x + nn[0] * hx - math.sin(w) * t, y + nn[1] * hx + math.cos(w) * t, 1.95)
        n.calco(f'cont_{1 + k % 3}', q, (1.9, 0.62), normal=nn, op=0.9, color=BL, hondo=0.16)
        k += 1
n.calco('carga', (-14.6, 44.89, 0.55), (1.1, 0.55), normal=(0, -1, 0), op=0.9, hondo=0.2)
n.calco('s_tension', (23.56, 50.2, 1.7), (0.4, 0.52), normal=(-1, 0, 0), hondo=0.15)
n.calco('s_casco', (17.7, 37.96, 1.7), (0.42, 0.55), normal=(0, -1, 0), hondo=0.15)
n.calco('s_salida', (2.35, 55.87, 2.2), (0.75, 0.26), normal=(0, -1, 0), hondo=0.15)
for x, y, z, nx, ny, a, b in ((-23.87, 12.0, 1.7, 1, 0, 2.2, 2.6), (-23.87, 24.0, 1.7, 1, 0, 2.4, 2.6), (23.87, 11.0, 1.7, -1, 0, 2.4, 2.6), (23.87, 29.8, 1.7, -1, 0, 2.2, 2.6), (-12.0, 0.13, 1.7, 0, 1, 2.6, 2.6), (12.0, 0.13, 1.7, 0, 1, 2.6, 2.6)):
    n.calco(f'chorreo_{1 + int(r.integers(0, 4))}', (x, y, z), (a, b), normal=(nx, ny, 0), op=0.75, hondo=0.25)

# === Ambiente: atardecer despejandose tras la lluvia ===========================
n.ambiente('Sol', r=(-13, -101, 0), Light={'type': 0, 'color': [1.0, 0.80, 0.58], 'intensity': 1.0, 'csm_distance': 75.0})
n.ambiente('Cielo', Sky={'use_hdr': False, 'clouds': True, 'cloud_coverage': 0.46, 'cloud_density': 0.8, 'cloud_type': 0.45, 'wind_speed': 7.0, 'cloud_shadows': False},
           Weather={'rain': True, 'wetness': 0.62, 'puddles': 0.42, 'flood': False},
           PostProcessing={'physical_sun': True, 'physical_sky': True, 'aerial_perspective': 1.6, 'exposure_adaptation': 0.8,
                           'tonemapper': 4, 'exposure_compensation': 0.1, 'min_ev': -4.0, 'max_ev': 3.0, 'adaptation_speed_up': 3.0, 'adaptation_speed_down': 1.6,
                           'contrast': 1.02, 'saturation': 1.0, 'vibrance': 0.06, 'bloom_intensity': 0.06, 'vignette_intensity': 0.22, 'sharpen': 0.25,
                           'volumetric_density': 0.0030, 'volumetric_max_distance': 60.0, 'fog_density': 0.0010, 'fog_height_falloff': 0.06, 'fog_banks': 0.0,
                           'motion_blur': False, 'film_grain': 0.0, 'light_shafts': False})

# === Luces ====================================================================
CAL, FRI, VAP = (1.0, 0.86, 0.68), (0.86, 0.94, 1.0), (1.0, 0.62, 0.30)
for k, (q, d) in enumerate(focos):
    n.luz('foco', q, VAP, 46, 30, q + d * 7.0 - Z * 7.0, (30, 60), sombra=k in (0, 4, 6), radio=0.12, n='Proyector')
for x in (-6.0, 8.6):
    n.luz('foco', (x, yc, 12.0), FRI, 34, 20, (x, yc, 0), (26, 48), sombra=x < 0, radio=0.12, n='Foco de la grua')
for x, y in ((12.2, 41.4), (19.4, 41.4), (12.2, 47.2), (19.4, 47.2), (12.2, 53.0), (19.4, 53.0)):
    enc = (x, y) != (12.2, 53.0)
    n.prop('hanging_industrial_lamp', (x, y, 4.55 + (x - 12) * 0.05), 0, c='no', lampara=enc)
    if enc:
        n.luz('foco', (x, y, 4.6 + (x - 12) * 0.05), CAL, 18, 12, (x, y, 0), (44, 70), sombra=(x, y) in ((12.2, 41.4), (19.4, 47.2)), radio=0.12, n='Campana')
for x in (-19.6, -13.2):
    n.prop('hanging_industrial_lamp', (x, 50.4, 4.7), 0, c='no', lampara=True)
    n.luz('foco', (x, 50.4, 4.75), CAL, 18, 12, (x, 50.4, 0), (44, 70), sombra=x < -15, radio=0.12, n='Campana')
for d in (-0.47, 0.47):
    n.prop('mounted_fluorescent_lights', (-10.6 + d, 7.3, 2.9), 0, c='no', lampara=True)
n.luz('punto', (-10.6, 7.3, 2.7), FRI, 5.0, 9, sombra=True, radio=0.25, n='Fluorescente')
n.luz('foco', (1.6, 33.3, 0.36), FRI, 14, 16, (0.2, 26, 1.4), (30, 52), sombra=False, radio=0.08, n='Foco de obra')

# === Sondas de reflejos =======================================================
n.sonda((0, 12, 3.2), (48, 24, 14), 'Sonda sur', 0, 3.0)
n.sonda((0, 34, 3.2), (48, 24, 14), 'Sonda norte', 0, 3.0)
n.sonda((15.9, 47, 2.6), (15.6, 17.6, 6.0), 'Sonda taller', 1, 0.8)
n.sonda((-10.5, 7.3, 1.6), (6.8, 4.4, 2.95), 'Sonda garita', 3, 0.3)
n.sonda((-17, 50.4, 3.2), (13.6, 10.8, 4.4), 'Sonda muelle', 1, 0.8)


# === Coberturas: las caras de cada parapeto desde las que hay sitio ============
def dentro_de(x, y, margen):
    for tx, ty, hx, hy, g, h in tapas:
        w = math.radians(-g)
        dx, dy = x - tx, y - ty
        u, v = dx * math.cos(w) - dy * math.sin(w), dx * math.sin(w) + dy * math.cos(w)
        if abs(u) < hx + margen and abs(v) < hy + margen:
            return True
    return False


def libre(x, y, z):
    if not (-23.4 < x < 23.4 and 0.6 < y < 55.2) or dentro_de(x, y, 0.36):
        return False
    if z < 0.5 and x < -9.5 and y > 44.4 and not (z == PM):
        return False
    muros = [(-14.5, 4.5, -6.5, 10.1), (17.2, 37.6, 24, 38.6), (7.6, 49.6, 8.6, 56), (-3.6, 48.6, -10, 53.4), (-16.2, 22.4, -14.4, 28.4), (13.1, 22.4, 14.9, 28.4)]
    return not any(min(a, c) < x < max(a, c) and b < y < d for a, b, c, d in muros)


puestos = []
for tx, ty, hx, hy, g, h in tapas:
    z = PM if tx < -10 and ty > 45 else (0.02 if tx > 8 and ty > 38 else 0.0)
    w = math.radians(g)
    ejes = np.array([[math.cos(w), math.sin(w)], [-math.sin(w), math.cos(w)]])
    alto = h > 1.25
    for e, (m, l) in enumerate(((hx, hy), (hy, hx))):
        for s in (-1, 1):
            nn, t = ejes[e] * s, ejes[1 - e]
            for q in ((-(l - 0.42), l - 0.42) if l > 1.2 else (0.0,)):
                c = np.array([tx, ty]) + nn * (m + 0.47) + t * q
                if not libre(*c, z):
                    continue
                if alto:  # tiene que poder asomarse por alguna esquina
                    lados = [np.sign(q)] if q else (-1, 1)
                    if not any(libre(*(c + t * k * (l - abs(q) + 0.55)), z) and libre(*(c + t * k * (l - abs(q) + 0.5) - nn * 1.4), z) for k in lados):
                        continue
                if min((np.hypot(*(c - p[0][:2])) for p in puestos), default=9) < 1.7:
                    continue
                zona = 'muelle' if z == PM else 'taller' if z == 0.02 else 'sur' if c[1] < 13.6 else 'norte' if c[1] > 36 else 'oeste' if c[0] < -15 else 'este' if c[0] > 15 else 'centro'
                puestos.append(((float(c[0]), float(c[1]), z), tuple(-nn), alto, zona))
for q, d, alto, z in puestos:
    n.cobertura(q, d, alto, z)
for q, d in (((-6.4, 5.4, 0), (0, 1)), ((9.0, 49.4, 0.02), (0, 1)), ((17.0, 37.6, 0), (1, 0)), ((-10.9, 47.4, PM), (1, 0))):
    n.cobertura(q, d, True, 'sur' if q[1] < 13 else 'taller')

# === Sitios y rutas ===========================================================
n.punto('Inicio', (0.0, 2.4, 0.05), 0)
n.punto('Salida', (0.0, 54.2, 0.0), 0, radio=2.4)
n.punto('Generador 1', (-21.2, 19.7, 0.9), 0, radio=2.0)
n.punto('Generador 2', (20.6, 48.8, 0.9), 0, radio=2.0)
n.punto('Generador 3', (-20.6, 53.0, PM + 0.9), 0, radio=2.0)
n.ruta('Entrada', [(-1.2, 15.6, 0), (1.8, 14.0, 0), (1.4, 19.6, 0), (-1.0, 21.6, 0)], zona='sur', tipo='A')
n.ruta('Calle oeste', [(-18.4, 13.4, 0), (-17.6, 19.6, 0), (-18.6, 27.0, 0)], zona='oeste', tipo='B')
n.ruta('Calle este', [(18.4, 12.4, 0), (19.0, 18.0, 0), (17.4, 21.6, 0), (17.4, 29.8, 0)], zona='este', tipo='A')
n.ruta('Grua', [(-10.6, 27.4, 0), (-4.4, 26.8, 0), (0.6, 26.2, 0), (8.4, 26.9, 0)], zona='centro', tipo='B')
n.ruta('Taller', [(11.0, 42.6, 0), (20.6, 45.4, 0), (20.4, 52.4, 0), (14.6, 51.8, 0)], zona='taller', tipo='A')
n.ruta('Muelle', [(-12.0, 47.0, PM), (-22.0, 46.4, PM), (-19.4, 53.4, PM), (-12.8, 52.4, PM)], zona='muelle', tipo='B')
n.ruta('Norte', [(-1.6, 39.6, 0), (2.0, 41.4, 0), (1.0, 50.4, 0), (-2.4, 46.6, 0)], zona='norte', tipo='A')
n.ruta('Trasera', [(-17.4, 38.6, 0), (-6.0, 38.4, 0), (-9.0, 42.6, 0)], zona='norte', tipo='B')
n.punto('Refuerzo 1', (-20.8, 42.6, 0), 0, oleada=1)
n.punto('Refuerzo 2', (0.4, 53.4, 0), 0, oleada=1)
n.punto('Refuerzo 3', (18.6, 31.8, 0), 0, oleada=1)
n.punto('Refuerzo 4', (-1.0, 53.0, 0), 0, oleada=2)
n.punto('Refuerzo 5', (0.9, 54.0, 0), 0, oleada=2)
n.punto('Refuerzo 6', (-20.6, 31.6, 0), 0, oleada=2) if False else n.punto('Refuerzo 6', (-18.4, 32.0, 0), 0, oleada=2)
n.punto('Botiquin 1', (-11.0, 9.15, 1.18), 12, cosa='botiquin')
n.punto('Botiquin 2', (22.7, 44.2, 0.81), 70, cosa='botiquin')
n.punto('Municion 1', (-15.9, 9.5, 0.77), 20, cosa='municion')
n.punto('Municion 2', (10.4, 25.7, 0.77), 20, cosa='municion')
n.punto('Municion 3', (-20.2, 48.0, PM + 0.77), 20, cosa='municion')
n.d['nav'] = {'p': [0, 3.2, -28], 'm': [50, 9.0, 58]}

# === Sonido ===================================================================
n.cama('amb_patio', 'Viento de la terminal', (0, 28, 5), (52, 60, 18), 0.55, 0.12)
n.cama('amb_nave', 'Zumbido del taller', (15.9, 47, 3), (16, 18, 7), 0.45, 0.04)
for i, q in enumerate(((-22.0, 19.7, 0.8), (21.4, 48.8, 0.8), (-21.4, 53.0, PM + 0.8))):
    n.sonido('datos', q, 0.30, 1.2, 14.0, f'Motor {i + 1}')
n.sonido('fluorescente', (-10.6, 7.3, 2.6), 0.25, 1.0, 6.0, 'Fluorescente')
n.eco('Eco del taller', (15.9, 47, 2.6), 9.0, 14.0, 0.66, 0.5, 0.26)
