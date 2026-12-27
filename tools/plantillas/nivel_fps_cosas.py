# Lo que hay dentro de "Nave 7": objetos, luces, coberturas, rutas y sonidos (lo ejecuta nivel_fps.py con `n`, `r`...).
PI = {'Pintura': 'PinturaAzul'}


def cont(x, y, giro, color, z=0.0, abierto=False, **k):
    n.prop('Kit_ContenedorAbierto' if abierto else 'Kit_Contenedor', (x, y, z), giro, c='malla', sup='Metal', mats={'Pintura': 'Pintura' + color}, **k)


def bidon(x, y, z=0.0, cual=None, tumbado=False):
    m = cual or ('Barrel_01', 'Barrel_02', 'barrel_03')[int(r.integers(0, 3))]
    if tumbado:
        n.prop(m, (x, y, z + 0.28), float(r.uniform(0, 360)), c='convexo', inc=(90, 0))
    else:
        n.prop(m, (x, y, z), float(r.uniform(0, 360)), c='cilindro')


def valla(x, y, giro, alta=False):
    n.prop('concrete_road_barrier_02' if alta else 'concrete_road_barrier', (x, y, 0), giro, c='convexo', sup='Hormigon')


# === Patio ====================================================================
for m in ('gate_marco', 'gate_izq', 'gate_der'):
    n.prop(m, (-12, 0, 0), 0, c='no' if m == 'gate_marco' else 'caja', n='Verja ' + m[5:])
n.prop('covered_car', (-17.0, 8.2, 0), 6, c='convexo', sup='Plastico', n='Coche tapado')
cont(3.4, 8.2, 90, 'Azul')
cont(15.6, 14.6, 4, 'Roja', abierto=True, n='Contenedor abierto')
cont(18.7, 4.6, 0, 'Blanca')
cont(18.6, 4.9, 1.6, 'Verde', 2.6)
cont(12.9, 3.2, 90, 'Gris')
valla(-8.6, 8.4, 10)
valla(-6.9, 8.75, -3)
valla(-13.7, 12.6, 4)
valla(-3.2, 4.4, 84)
valla(9.2, 11.2, 92, True)
valla(9.15, 12.85, 88, True)
for x, y, z, g in ((-1.8, 13.4, 0, 2), (-0.15, 13.45, 0, -1), (-1.0, 13.42, 0.82, 1), (6.4, 16.4, 0, 91), (6.4, 18.1, 0, 90)):
    n.prop('Kit_Bloque', (x, y, z), g, c='caja', sup='Hormigon')
n.prop('Kit_Bobina', (-13.0, 17.2, 0), 28, c='caja', sup='Madera')
n.prop('Kit_Bobina', (-11.4, 18.4, 0), 100, c='caja', sup='Madera')
n.prop('Kit_Bobina', (8.4, 5.6, 0), 74, c='caja', sup='Madera')
n.prop('Kit_Cajon', (-9.9, 13.9, 0), 6, c='caja', sup='Madera')
n.prop('Kit_CajonBajo', (-8.5, 13.6, 0), 80, c='caja', sup='Madera')
n.prop('wooden_crate_02', (-9.9, 13.9, 1.12), 20, c='caja', sup='Madera')
n.prop('Kit_Tubos', (4.6, 3.3, 0), 1, c='caja', sup='Metal')
for x, y in ((-19.6, 14.6), (-18.9, 14.9), (-19.4, 15.4), (-18.7, 15.7), (-19.7, 16.2)):
    bidon(x, y)
bidon(-17.7, 14.4, tumbado=True)
for x, y in ((11.0, 21.1), (11.7, 21.3), (11.4, 20.5)):
    bidon(x, y)
for x, y in ((0.2, 20.9), (0.9, 21.2)):
    bidon(x, y)
n.prop('portable_generator', (-1.4, 20.4, 0), 172, c='caja')
n.prop('flood_lights', (-2.2, 19.0, 0), 160, c='caja')
n.prop('metal_jerrycan_green', (-0.7, 20.7, 0), 40, c='caja')
n.prop('metal_jerrycan_green', (-0.62, 20.35, 0), 10, c='caja')
n.prop('metal_trash_can', (13.2, 21.3, 0), 175, c='caja')
for x, y, g in ((12.6, 21.4, 10), (12.4, 20.9, 120), (13.0, 20.6, 200)):
    n.prop('trashbag', (x, y, 0), g, c='no', sup='Plastico')
for k in range(4):
    n.prop('old_tyre', (-19.9 + 0.02 * k, 10.7, 0.08 + 0.165 * k), 40 * k, c='caja' if k < 3 else 'no', sup='Goma', inc=(90, 0), esc=1.05)
n.prop('old_tyre', (-19.0, 11.3, 0.0), 70, c='caja', sup='Goma', inc=(-14, 0))
n.prop('rusted_wheel_rim_01', (-19.3, 9.9, 0.0), 30, c='no', inc=(78, 0))
for x in (-8.75, -3.25):
    n.prop('Kit_Bolardo', (x, 20.0, 0), 0, c='cilindro')
n.prop('ladder_sectioned_01', (-14.4, 21.3, 0.0), 0, c='caja', inc=(-9, 0))
n.prop('ladder_sectioned_01', (-14.4, 20.95, 2.04), 0, c='no', inc=(-9, 0))
n.prop('hand_truck', (1.6, 21.2, 0), 190, c='caja')
for x, y, g, k in ((7.6, 20.3, 4, 3), (8.9, 14.9, 88, 5)):
    for i in range(k):
        n.prop('Kit_Pale', (x + float(r.normal(0, 0.02)), y + float(r.normal(0, 0.02)), 0.145 * i), g + float(r.normal(0, 2)), c='caja', sup='Madera')
n.prop('cement_bag', (7.5, 20.2, 0.435), 80, c='caja', sup='Tierra')
n.prop('cement_bag', (7.65, 20.45, 0.6), 100, c='caja', sup='Tierra')
n.prop('cement_bag', (7.2, 20.35, 0.435), 95, c='caja', sup='Tierra')
n.prop('exterior_aircon_unit', (19.4, 21.55, 2.55), 0, c='caja')
n.prop('exterior_aircon_unit', (16.4, 21.55, 4.0), 0, c='no')
n.prop('utility_box_02', (12.4, 21.55, 0), 0, c='caja')
n.prop('utility_box_01', (19.9, 21.55, 0), 0, c='caja')
n.prop('power_box_01', (10.15, 21.68, 1.25), 0, c='caja')
for x, y, z, g in ((-9.0, 21.65, 4.7, 0), (7.4, 21.65, 3.6, 0), (18.7, 21.65, 3.0, 0)):
    n.prop('security_light', (x, y, z), g, c='no')
n.prop('security_camera_01', (-3.2, 21.6, 4.55), 20, c='no')
n.prop('modular_fire_escape', (6.2, 21.1, 0), 0, c='malla', n='Escalera de incendios') if False else None
# hierbajos al pie de los muros y en las grietas
mur = [((-20.85, 0.3), (-20.85, 45.5)), ((-20.8, 0.15), (-13.8, 0.15)), ((-10.1, 0.15), (20.8, 0.15)), ((20.85, 0.3), (20.85, 21.5)), ((-15.8, 21.8), (-8.4, 21.8)), ((-3.6, 21.8), (8.2, 21.8)), ((-16.2, 22.4), (-16.2, 40.9))]
for a, b in mur:
    a, b = np.array(a), np.array(b)
    L = np.linalg.norm(b - a)
    for k in range(int(L * 0.8)):
        p = a + (b - a) * r.random() + r.normal(0, 0.07, 2)
        s = float(r.uniform(1.4, 3.4))
        n.prop(('shrub_a', 'shrub_b', 'shrub_c', 'shrub_d', 'weed_a', 'weed_b', 'weed_e')[int(r.integers(0, 7))], (p[0], p[1], -0.01), float(r.uniform(0, 360)), s, c='no', sup='Tierra', planta=True)
for k in range(46):
    p = r.uniform((-20, 1), (20, 21))
    n.prop(('weed_a', 'weed_b', 'weed_c', 'weed_d', 'weed_e')[int(r.integers(0, 5))], (p[0], p[1], -0.005), float(r.uniform(0, 360)), float(r.uniform(0.9, 2.0)), c='no', sup='Tierra', planta=True)

# === Nave =====================================================================
n.prop('crane_puente', (-8.96, 35.6, 6.34), 0, c='no', n='Puente grua')
n.prop('crane_carro', (-8.2, 35.6, 6.34), 0, c='no', n='Carro de la grua')
# estanterias en dos filas
for x, ys, g in ((2.0, (30.6, 33.0, 35.4, 37.8), 90), (6.3, (31.4, 33.8, 36.2, 38.6), 90)):
    for y in ys:
        n.prop('steel_frame_shelves_03', (x, y, 0), g, c='malla')
        for z in (0.17, 0.92, 1.66):
            for k in range(3):
                if r.random() < 0.30:
                    continue
                yy = y - 0.78 + 0.78 * k + float(r.normal(0, 0.04))
                m = ('cardboard_box_01', 'cardboard_box_01', 'plastic_crate_01', 'industrial_pastic_container', 'old_military_crate', 'metal_jerrycan_green', 'wooden_crate_01')[int(r.integers(0, 7))]
                gg = 90 if m in ('old_military_crate', 'wooden_crate_01') else 0
                n.prop(m, (x + float(r.normal(0, 0.03)), yy, z), gg + float(r.normal(0, 7)), c='no', sup='Madera', est=z)
# banco de trabajo al oeste
n.prop('metal_office_desk', (-14.7, 30.8, 0), 90, c='caja')
n.prop('drill_press_01', (-14.95, 30.2, 0.79), 90, c='no')
n.prop('metal_tool_chest', (-14.8, 31.3, 0.79), 90, c='caja')
n.prop('metal_office_desk', (-14.7, 33.0, 0), 90, c='caja')
n.prop('ammo_box', (-14.75, 33.55, 0.79), 35, c='no')
n.prop('worn_metal_rack', (-15.1, 27.0, 0), 90, c='caja')
n.prop('worn_metal_rack', (-15.1, 26.05, 0), 90, c='caja')
for z in (0.12, 0.62, 1.15):
    n.prop('cardboard_box_01', (-15.1, 27.05 + float(r.normal(0, 0.1)), z), float(r.uniform(-20, 20)), c='no', sup='Madera')
    n.prop('plastic_crate_01', (-15.1, 26.0 + float(r.normal(0, 0.1)), z), 90, c='no', sup='Plastico')
n.prop('old_military_compressor', (-14.5, 36.3, 0), 4, c='caja')
n.prop('tool_cart', (-12.4, 29.4, 0), 24, c='caja')
n.prop('propane_tank', (-15.2, 38.2, 0), 0, c='cilindro')
n.prop('propane_tank', (-15.2, 38.62, 0), 50, c='cilindro')
n.prop('propane_tank', (-14.8, 38.45, 0), 90, c='cilindro')
# en medio
cont(-8.6, 43.4, 90, 'Naranja')
n.prop('Kit_Cajon', (-9.4, 30.4, 0), 4, c='caja', sup='Madera')
n.prop('Kit_Cajon', (-8.1, 30.55, 0), -3, c='caja', sup='Madera')
n.prop('Kit_CajonBajo', (-8.8, 30.45, 1.12), 8, c='caja', sup='Madera')
n.prop('Kit_CajonBajo', (-10.0, 37.4, 0), 88, c='caja', sup='Madera')
n.prop('Kit_CajonBajo', (-9.0, 37.7, 0), 84, c='caja', sup='Madera')
n.prop('Kit_Bobina', (-5.4, 36.4, 0), 12, c='caja', sup='Madera')
n.prop('Kit_Cajon', (-4.6, 40.6, 0), 14, c='caja', sup='Madera')
n.prop('Kit_CajonBajo', (0.2, 26.2, 0), 2, c='caja', sup='Madera')
n.prop('wooden_military_crate', (0.1, 26.2, 0.77), 6, c='caja', sup='Madera')
n.prop('Kit_Cajon', (4.4, 27.0, 0), 92, c='caja', sup='Madera')
n.prop('Kit_Tubos', (3.6, 43.6, 0), 0, c='caja')
n.prop('Kit_Tubos', (-6.2, 25.7, 0), 90, 0.75, c='caja')
valla(-1.4, 31.6, 90, True)
valla(8.7, 43.2, 92)
n.prop('industrial_storage_cart', (-12.4, 34.6, 0), 80, c='caja')
n.prop('hand_truck', (-3.0, 33.2, 0), 60, c='caja')
for x, y in ((-3.0, 28.9), (-2.4, 29.2), (-3.1, 29.6), (12.9, 32.0), (13.2, 32.7), (12.6, 33.0), (0.9, 41.9), (1.6, 42.0)):
    bidon(x, y)
for x, y, g, k in ((-12.6, 24.6, 3, 6), (7.4, 25.4, 90, 2), (3.9, 40.9, 4, 4)):
    for i in range(k):
        n.prop('Kit_Pale', (x + float(r.normal(0, 0.02)), y + float(r.normal(0, 0.02)), 0.145 * i), g + float(r.normal(0, 2)), c='caja', sup='Madera')
for x, y in ((7.3, 25.2), (7.5, 25.8)):
    n.prop('cement_bag', (x, y, 0.29), 90, c='caja', sup='Tierra')
n.prop('korean_fire_extinguisher_01', (-2.2, 28.25, 0), 180, c='no')
n.prop('korean_fire_extinguisher_01', (13.5, 37.0, 0) if False else (13.55, 39.3, 0), 90, c='no')
n.prop('power_box_01', (-15.72, 40.6, 1.2), 90, c='caja')
n.prop('utility_box_02', (-15.55, 24.4, 0), 90, c='caja')
n.prop('utility_box_01', (13.6, 30.6, 0), -90, c='caja')
n.prop('old_tyre', (-13.3, 40.6, 0.09), 0, c='no', sup='Goma', inc=(90, 0))
n.prop('cardboard_box_01', (0.7, 28.9, 0), 30, c='no', sup='Madera')
n.prop('cardboard_box_01', (0.3, 29.4, 0), 75, c='no', sup='Madera')
n.prop('plastic_crate_01', (-12.0, 32.0, 0), 20, c='no', sup='Plastico')
# conducto de aire
for k in range(12):
    n.prop('ducto_recto', (8.0, 23.4 + 1.8 * k, 6.75), 0, c='no')
# bajo la entreplanta
n.prop('worn_metal_rack', (13.4, 41.0, 0), -90, c='caja')
n.prop('worn_metal_rack', (13.4, 42.0, 0), -90, c='caja')
n.prop('metal_tool_chest', (12.8, 43.9, 0), -90, c='caja')

# === Anexo ====================================================================
for y in (23.6, 26.1, 28.6):
    n.prop('steel_frame_shelves_03', (20.4, y, 0), -90, c='malla')
    for z in (0.17, 0.92, 1.66):
        for k in range(3):
            if r.random() < 0.35:
                continue
            m = ('cardboard_box_01', 'plastic_crate_01', 'industrial_pastic_container', 'old_military_crate')[int(r.integers(0, 4))]
            n.prop(m, (20.4, y - 0.78 + 0.78 * k, z), (90 if m == 'old_military_crate' else 0) + float(r.normal(0, 6)), c='no', sup='Madera', est=z)
n.prop('Kit_Cajon', (17.6, 27.6, 0), 3, c='caja', sup='Madera')
n.prop('wooden_crate_02', (17.6, 27.6, 1.12), 70, c='caja', sup='Madera')
n.prop('Kit_CajonBajo', (16.6, 24.2, 0), 90, c='caja', sup='Madera')
bidon(14.7, 28.9), bidon(14.75, 23.0), bidon(15.4, 23.0)
n.prop('Kit_Taquilla', (20.55, 32.4, 0), -90, c='caja')
n.prop('Kit_Taquilla', (20.55, 33.62, 0), -90, c='caja')
n.prop('Kit_Taquilla', (20.55, 34.84, 0), -90, c='caja')
n.prop('metal_office_desk', (17.6, 33.4, 0), 90, c='caja')
n.prop('metal_trash_can', (14.75, 31.0, 0), 90, c='caja')
n.prop('utility_box_02', (14.45, 39.6, 0), 90, c='caja')
n.prop('utility_box_02', (14.45, 40.6, 0), 90, c='caja')
n.prop('utility_box_01', (14.45, 41.5, 0), 90, c='caja')
n.prop('power_box_01', (14.35, 43.2, 1.2), 90, c='caja')
n.prop('korean_fire_extinguisher_01', (18.7, 38.5, 0), 180, c='no')
n.prop('Kit_CajonBajo', (17.2, 43.9, 0), 3, c='caja', sup='Madera')
# sala de control
n.prop('Kit_Consola', (14.72, 34.0, P1), 90, c='caja')
n.prop('Kit_Consola', (14.72, 40.0, P1), 90, c='caja')
n.prop('metal_office_desk', (17.4, 36.6, P1), 90, c='caja', n='Mesa del terminal')
n.prop('classic_laptop', (17.45, 36.5, P1 + 0.79), 96, c='no', n='Terminal')
n.prop('vintage_radio_transceiver', (17.5, 37.25, P1 + 0.79), 100, c='no', n='Radio')
n.prop('metal_office_desk', (18.2, 42.2, P1), 0, c='caja')
n.prop('cardboard_box_01', (18.7, 42.3, P1 + 0.79), 30, c='no', sup='Madera')
n.prop('worn_metal_rack', (17.6, 45.4, P1), 180, c='caja')
n.prop('worn_metal_rack', (16.6, 45.4, P1), 180, c='caja')
n.prop('Kit_Taquilla', (18.6, 30.45, P1), 180, c='caja')
n.prop('metal_trash_can', (16.0, 36.9, P1), 100, c='caja', esc=0.8)
n.prop('metal_office_desk', (17.5, 25.0, P1), 0, c='caja')
n.prop('worn_metal_rack', (20.4, 26.6, P1), -90, c='caja')
n.prop('Kit_CajonBajo', (15.6, 27.6, P1), 10, c='caja', sup='Madera')

# === Ambiente: tarde de otono, sol bajo del suroeste ===========================
n.ambiente('Sol', r=(-27, -52, 0), Light={'type': 0, 'color': [1.0, 0.87, 0.70], 'intensity': 1.0, 'csm_distance': 70.0})
n.ambiente('Cielo', Sky={'use_hdr': False, 'clouds': True, 'cloud_coverage': 0.38, 'cloud_density': 0.8, 'cloud_type': 0.4, 'wind_speed': 6.0, 'cloud_shadows': False},
           PostProcessing={'physical_sun': True, 'physical_sky': True, 'aerial_perspective': 1.5, 'exposure_adaptation': 0.8,
                           'tonemapper': 4, 'exposure_compensation': 0.0, 'min_ev': -4.0, 'max_ev': 3.0, 'adaptation_speed_up': 3.0, 'adaptation_speed_down': 1.6,
                           'contrast': 1.0, 'saturation': 1.0, 'vibrance': 0.05, 'bloom_intensity': 0.05, 'vignette_intensity': 0.22, 'sharpen': 0.25,
                           'volumetric_density': 0.0022, 'volumetric_max_distance': 45.0, 'fog_density': 0.0006, 'fog_height_falloff': 0.05, 'fog_banks': 0.0,
                           'motion_blur': False, 'film_grain': 0.0, 'light_shafts': False})

# === Luces ====================================================================
CAL, FRI, VAP = (1.0, 0.88, 0.72), (0.86, 0.94, 1.0), (1.0, 0.60, 0.28)
for x in (-8.9, 5.6):
    for y in (25.2, 31.0, 37.0, 43.0):
        enc = (x, y) not in ((-8.9, 31.0), (5.6, 43.0))
        n.prop('hanging_industrial_lamp', (x, y, 6.15), 0, c='no', lampara=enc)
        if enc:
            n.luz('foco', (x, y, 6.2), CAL, 22, 15, (x, y, 0), (42, 68), sombra=True, radio=0.12, n='Campana')
for x, y, z, L, enc in ((17.4, 26.0, 3.2, 0, 1), (17.4, 34.0, 3.2, 0, 1), (16.2, 41.6, 3.2, 0, 1), (16.4, 34.0, 6.9, 0, 1), (16.4, 40.6, 6.9, 0, 1), (17.4, 26.0, 6.9, 0, 0)):
    for d in (-0.47, 0.47):
        n.prop('mounted_fluorescent_lights', (x, y + d, z), 90, c='no', lampara=bool(enc), inc=(0, 0))
    if enc:
        n.luz('punto', (x, y, z - 0.18), FRI, 4.5, 9, sombra=z < 4 and y > 30, radio=0.25, n='Fluorescente')
for x, y, z in ((-9.0, 21.35, 4.75), (7.4, 21.35, 3.65), (18.7, 21.35, 3.05)):
    n.luz('foco', (x, y - 0.1, z), VAP, 7, 11, (x, y - 3.2, 0), (38, 64), sombra=x < 0, radio=0.08, n='Foco de fachada')
n.luz('foco', (-2.2, 18.9, 0.36), FRI, 2.5, 16, (-3.4, 11, 1.2), (30, 52), sombra=True, radio=0.08, n='Foco de obra')
n.luz('punto', (17.15, 36.5, P1 + 1.15), (0.45, 0.75, 1.0), 1.2, 3.2, sombra=False, n='Luz del terminal')
for y in (34.0, 40.0):
    n.luz('punto', (15.35, y, P1 + 1.2), (0.4, 0.85, 0.75), 0.9, 3.0, sombra=False, n='Luz de consola')

# === Calcomanias =============================================================
SUR, OESTE, ESTE = (0, -1, 0), (1, 0, 0), (-1, 0, 0)  # hacia donde miran las paredes: la fachada, la del oeste por dentro...
BL, GRI = (0.86, 0.86, 0.83), (0.55, 0.54, 0.52)
n.calco('nave7', (-4.8, 21.8, 6.55), (6.6, 1.65), SUR, color=(1.0, 1.0, 0.97), hondo=0.5)
n.calco('siete', (4.4, 21.8, 2.3), (2.5, 2.5), SUR, op=0.72, color=BL, hondo=0.4)
n.calco('s_casco', (-9.0, 21.84, 1.9), (0.5, 0.65), SUR)
n.calco('s_fumar', (-9.7, 21.84, 1.9), (0.5, 0.65), SUR)
n.calco('s_almacen', (17.55, 21.84, 2.62), (0.9, 0.3), SUR)
n.calco('s_salida', (9.05, 22.2, 2.5), (0.75, 0.26), (0, 1, 0))
n.calco('s_control', (13.82, 44.75, P1 + 2.42), (1.2, 0.3), ESTE)
n.calco('s_vestuario', (15.6, 29.9, 2.4), (0.9, 0.3), SUR)
n.calco('s_cuadros', (15.6, 37.9, 2.4), (1.1, 0.275), SUR)
n.calco('s_tension', (-15.8, 40.6, 2.3), (0.32, 0.42), OESTE)
n.calco('s_tension', (14.2, 43.2, 2.3), (0.32, 0.42), OESTE)
n.calco('s_extintor', (13.82, 39.3, 1.75), (0.34, 0.42), ESTE)
n.calco('evacuacion', (-15.8, 34.6, 1.65), (0.96, 0.64), OESTE)
n.calco('tablon', (14.2, 33.0, 1.6), (1.35, 0.9), OESTE)
n.calco('tablon', (20.8, 41.0, P1 + 1.6), (1.35, 0.9), ESTE)
n.calco('no_aparcar', (-6.0, 18.4, 0), (4.0, 0.63), op=0.85, color=BL)
n.calco('franjas', (-6.0, 21.2, 0), (4.1, 0.6), op=0.9)
n.calco('franjas', (-6.0, 22.7, 0), (4.1, 0.6), op=0.85)
n.calco('flecha', (-9.6, 5.2, 0), (1.2, 2.8), giro=-14, op=0.7, color=BL)
for x in (-19.4, -14.9):
    n.calco('linea_blanca', (x, 8.2, 0), (5.4, 0.13), giro=90, op=0.7)
for x, y, L, g in ((-7.7, 33.2, 9.6, 90), (-7.7, 42.0, 7.0, 90), (0.0, 34.2, 9.6, 90), (4.2, 24.0, 9.0, 0), (-1.2, 39.9, 5.0, 0)):
    n.calco('linea_amarilla', (x, y, 0), (L, 0.15), giro=g, op=0.72)
n.calco('franjas', (9.72, 27.62, 0), (3.4, 0.5), giro=90, op=0.8)
n.calco('franjas', (12.95, 22.55, 0), (1.6, 0.4), op=0.85)
for x, y, a, b, g, t in ((-10.6, 7.6, 2.0, 8.4, -8, 1), (-7.2, 15.6, 2.0, 8.0, -14, 2), (-4.8, 25.6, 1.9, 7.0, 6, 1), (8.0, 11.0, 2.0, 8.0, 74, 2), (-3.4, 33.0, 1.7, 6.6, -10, 2)):
    n.calco(f'rodada_{t}', (x, y, 0), (a, b), giro=g, op=0.32)
for x, y, s in ((-16.8, 8.0, 1.6), (-1.2, 20.1, 0.9), (-14.0, 31.6, 1.1), (-13.9, 36.6, 1.3), (-8.4, 35.5, 1.8), (2.6, 40.2, 1.1), (15.8, 24.6, 1.0), (-4.9, 23.9, 1.2)):
    n.calco(f'aceite_{1 + int(r.integers(0, 3))}', (x, y, 0), (s, s), giro=float(r.uniform(0, 360)), op=0.8, rug=0.28)
for k in range(9):
    g = f'grieta_{1 + int(r.integers(0, 2))}'
    p, s = r.uniform((-19, 2), (19, 20)), float(r.uniform(2.2, 3.8))
    n.calco(g, (p[0], p[1], 0), (s, s), giro=float(r.uniform(0, 360)), op=0.8, relieve=g + '_n.jpg')
for k in range(12):
    p, s = r.uniform((-14, 23), (12, 45)), float(r.uniform(1.8, 3.6))
    n.calco(f'suciedad_{1 + int(r.integers(0, 3))}', (p[0], p[1], 0), (s, s), giro=float(r.uniform(0, 360)), op=0.55)
for x, y, z, a, b, m in [(x, 21.78, 3.7, 1.0, 2.6, SUR) for x in (-13.4, -10.6, 0.4, 3.3, 7.2, 9.7)] + [(x, 21.78, 6.0, 1.3, 3.6, SUR) for x in (-15.0, 5.2, 12.6)] + [
        (-20.86, y, 2.1, 1.1, 2.4, OESTE) for y in (3.2, 7.8, 13.6, 19.0, 27.0, 35.0)] + [(20.86, y, 2.1, 1.1, 2.4, ESTE) for y in (2.4, 9.8, 17.6)] + [
        (-15.8, y, 3.4, 1.1, 2.8, OESTE) for y in (24.6, 29.4, 37.4, 43.6)]:
    n.calco(f'chorreo_{1 + int(r.integers(0, 4))}', (x + float(r.normal(0, 0.15)) * abs(m[1]), y + float(r.normal(0, 0.3)) * abs(m[0]), z), (a, b), m, op=0.7, hondo=0.4)
for x, y, m in ((-11.6, 21.78, SUR), (6.6, 21.78, SUR), (13.0, 21.78, SUR), (-15.8, 26.6, OESTE), (-15.8, 41.6, OESTE)):
    n.calco(f'humedad_{1 + int(r.integers(0, 2))}', (x, y, 0.75), (2.6, 1.5), m, op=0.6, hondo=0.4)
n.calco('carga', (-8.9, 35.1, 6.45), (1.5, 0.75), SUR, op=0.95, hondo=0.5)
n.calco('quemado', (-13.4, 40.6, 0), (1.9, 1.9), op=0.7)

# === Sondas de reflejos =======================================================
n.sonda((-1, 34, 4.4), (30, 24, 9.4), 'Sonda nave', 1, 1.2)
n.sonda((11.8, 37, P1 + 1.7), (4.4, 18, 3.6), 'Sonda entreplanta', 2)
n.sonda((17.5, 26, 1.6), (6.7, 7.8, 3.3), 'Sonda almacen', 3, 0.4)
n.sonda((17.5, 34, 1.6), (6.7, 7.8, 3.3), 'Sonda vestuario', 3, 0.4)
n.sonda((17.5, 42, 1.6), (6.7, 7.8, 3.3), 'Sonda cuadros', 3, 0.4)
n.sonda((17.5, 38, P1 + 1.6), (6.7, 15.7, 3.4), 'Sonda control', 3, 0.4)
n.sonda((17.5, 26, P1 + 1.6), (6.7, 7.8, 3.4), 'Sonda oficina', 3, 0.4)
n.sonda((0, 11, 3), (42, 22, 12), 'Sonda patio', 0, 2.0)

# === Coberturas (sitio, hacia donde protege) ==================================
S, Nn, Ee, Oo = (0, -1), (0, 1), (1, 0), (-1, 0)
for p, d, alto, z in (
        ((-8.6, 9.2), S, 0, 'patio'), ((-6.9, 9.5), S, 0, 'patio'), ((-13.7, 13.4), S, 0, 'patio'), ((-1.8, 14.3), S, 1, 'patio'), ((-0.2, 14.3), S, 1, 'patio'),
        ((0.0, 8.4), Oo, 1, 'patio'), ((3.0, 9.9), S, 1, 'patio'), ((6.9, 8.6), Oo, 1, 'patio'), ((10.0, 11.4), Oo, 1, 'patio'), ((10.0, 12.9), Oo, 1, 'patio'),
        ((7.3, 16.6), Oo, 0, 'patio'), ((7.3, 18.0), Oo, 0, 'patio'), ((-13.2, 18.4), S, 1, 'patio'), ((-9.9, 15.0), S, 1, 'patio'), ((-8.4, 14.8), S, 0, 'patio'),
        ((-17.0, 11.0), S, 0, 'patio'), ((14.0, 18.6), S, 1, 'patio'),
        ((-9.4, 31.5), S, 1, 'nave'), ((-8.1, 31.6), S, 1, 'nave'), ((-10.0, 38.6), S, 0, 'nave'), ((-9.0, 38.9), S, 0, 'nave'), ((-5.4, 37.7), S, 1, 'nave'),
        ((-4.6, 41.7), S, 1, 'nave'), ((0.2, 27.1), S, 0, 'nave'), ((4.4, 28.1), S, 1, 'nave'), ((-0.6, 31.6), Oo, 1, 'nave'), ((-1.7, 34.6), S, 1, 'nave'),
        ((-1.7, 40.5), S, 1, 'nave'), ((2.0, 39.4), S, 1, 'nave'), ((6.3, 40.2), S, 1, 'nave'), ((3.6, 44.6), S, 0, 'nave'), ((8.7, 44.2), Oo, 0, 'nave'),
        ((-12.4, 35.7), S, 1, 'nave'), ((-13.4, 25.7), S, 0, 'nave'), ((-6.2, 28.9), S, 0, 'nave'), ((-12.3, 43.2), Ee, 1, 'nave'), ((-4.9, 43.4), Oo, 1, 'nave'),
        ((10.4, 33.0), Oo, 0, 'alto'), ((10.4, 38.0), Oo, 0, 'alto'), ((10.4, 43.0), Oo, 0, 'alto'),
        ((17.6, 28.7), S, 1, 'anexo'), ((16.6, 25.4), S, 0, 'anexo'), ((18.5, 33.4), Oo, 0, 'anexo'), ((17.2, 44.7), S, 0, 'anexo'), ((14.9, 30.7), S, 1, 'anexo'), ((14.9, 38.7), S, 1, 'anexo')):
    q = (*p, P1 if z == 'alto' else 0.0)
    n.cobertura(q, d, bool(alto), z)
for p, d in (((18.4, 36.6), Oo), ((18.2, 43.0), S), ((16.0, 41.6), Oo)):
    n.cobertura((*p, P1), d, False, 'control')

# === Sitios y rutas ===========================================================
n.punto('Inicio', (-12.0, 1.6, 0.05), 0)
n.punto('Salida', (-12.0, 1.4, 0.0), 0, radio=2.2)
n.punto('Terminal', (17.45, 36.5, P1 + 1.0), 0, radio=1.9)
n.ruta('Patio 1', [(-5, 18.4, 0), (4.4, 18.6, 0), (10.8, 17.6, 0), (11.2, 9.4, 0), (-1.0, 10.9, 0)], zona='patio', tipo='A')
n.ruta('Patio 2', [(-17.6, 18.6, 0), (-15.2, 12.6, 0), (-10.8, 10.8, 0), (-10.9, 16.2, 0)], zona='patio', tipo='B')
n.ruta('Nave 1', [(-11.9, 27.2, 0), (-11.6, 39.4, 0), (-6.9, 39.8, 0), (-6.9, 33.4, 0), (-4.2, 27.4, 0)], zona='nave', tipo='A')
n.ruta('Nave 2', [(4.1, 29.2, 0), (4.1, 41.6, 0), (8.2, 41.0, 0), (8.3, 29.0, 0)], zona='nave', tipo='B')
n.ruta('Nave 3', [(0.0, 42.8, 0), (0.0, 30.0, 0), (-3.8, 31.2, 0)], zona='nave', tipo='A')
n.ruta('Entreplanta', [(11.7, 30.0, P1), (11.7, 44.6, P1)], zona='alto', tipo='B')
n.ruta('Vestuario', [(16.0, 32.2, 0), (16.0, 36.6, 0), (19.0, 37.0, 0)], zona='anexo', tipo='A')
n.ruta('Control', [(16.4, 43.6, P1), (16.2, 32.2, P1), (19.0, 33.0, P1)], zona='control', tipo='B')
n.punto('Refuerzo 1', (-18.6, 43.6, 0), 180, oleada=1)
n.punto('Refuerzo 2', (-18.6, 40.8, 0), 180, oleada=1)
n.punto('Refuerzo 3', (16.6, 25.6, 0), 90, oleada=1)
n.punto('Refuerzo 4', (6.0, 2.0, 0), 0, oleada=2)
n.punto('Refuerzo 5', (15.4, 6.2, 0), 0, oleada=2)
n.punto('Refuerzo 6', (-18.6, 24.0, 0), 0, oleada=2)
n.punto('Botiquin 1', (17.5, 33.0, 0.79), 12, cosa='botiquin')
n.punto('Botiquin 2', (-14.7, 32.6, 0.79), 70, cosa='botiquin')
n.punto('Municion 1', (-14.6, 33.4, 0.79), 20, cosa='municion')
n.punto('Municion 2', (10.6, 31.0, P1), 20, cosa='municion')
n.d['nav'] = {'p': [0, 3.2, -23], 'm': [46, 9.5, 50]}

# === Sonido ===================================================================
n.cama('amb_patio', 'Viento del patio', (0, 11, 4), (46, 25, 16), 0.50, 0.10)
n.cama('amb_nave', 'Zumbido de la nave', (-1, 34, 5), (30, 24, 11), 0.55, 0.05)
n.sonido('datos', (17.1, 36.5, P1 + 1.0), 0.35, 1.0, 9.0, 'Terminal')
n.sonido('fluorescente', (17.5, 26.0, 2.9), 0.28, 1.0, 7.0, 'Fluorescente')
n.sonido('fluorescente', (17.5, 42.0, 2.9), 0.28, 1.0, 7.0, 'Fluorescente')
n.eco('Eco de la nave', (-1, 34, 3), 13.0, 19.0, 0.84, 0.42, 0.34)
n.eco('Eco del anexo', (17.5, 34, 3), 7.0, 12.0, 0.45, 0.62, 0.20)
