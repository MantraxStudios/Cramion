# El coche de la plantilla: de la malla de partida (vinish.dev, CC BY 4.0) a Coche.glb.
#   python coche.py base.glb Coche.glb
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); from rutas import *
import sys, os, math, time, numpy as np
from chapa import *; from solidos import *; from glb import Glb; from lee import lee; import faros; from scipy.spatial import cKDTree
t0 = time.time(); log = lambda *a: print(round(time.time() - t0, 1), *a, flush=True)
AQUI = TRABAJO + 'v'; _, M = lee(sys.argv[1]); B = M['Body']; P = Piezas()

def trozo(mat, malla=B):
    """malla soldada de un material y la pieza suelta de cada triangulo, con su caja"""
    p, _, uv, t = malla[mat]; q, i = soldar(p); t2 = i[t]; ok = (t2[:, 0] != t2[:, 1]) & (t2[:, 1] != t2[:, 2]) & (t2[:, 2] != t2[:, 0]); u = uv[t][ok] if uv is not None else None; t2 = t2[ok]; k = connected_components(coo_matrix((np.ones(len(t2) * 2), (np.r_[t2[:, 0], t2[:, 0]], np.r_[t2[:, 1], t2[:, 2]])), (len(q), len(q))), directed=False)[1][t2[:, 0]]; _, k = np.unique(k, return_inverse=True)
    lo = np.array([q[t2[k == c]].reshape(-1, 3).min(0) for c in range(k.max() + 1)]); hi = np.array([q[t2[k == c]].reshape(-1, 3).max(0) for c in range(k.max() + 1)]); return q, t2, u, k, lo, hi
def base(mat, nodo, mio, angulo=35, nivel=1, si=None, uv=False, malla=B, mueve=None):
    """pasa una pieza de la malla de partida; `si(lo, hi)` elige trozos sueltos"""
    q, t, u, k, lo, hi = trozo(mat, malla)
    if si is not None: ok = np.array([bool(si(a, b)) for a, b in zip(lo, hi)]); m = ok[k]; t = t[m]; u = u[m] if u is not None else None
    if len(t): P.solido(nodo, mio, q if mueve is None else mueve(q), t, angulo, uv=u if uv else None, nivel=nivel)
    return len(t)

# ---------------------------------------------------------------- chapa
Z = np.load(AQUI + '/chapa.npz'); p, n, t = Z['p'], Z['n'], Z['t']; P.anade('Carroceria', 'Pintura', p, t, n)
for i, c in bordes(t, len(p)):
    v, tt, nn, f = labio(p, n, i, c, 0.0016, 0.008, pasos=3, vuelo=0.008); P.anade('Carroceria', 'Pintura', v, tt[f < 4], nn); P.anade('Carroceria', 'Junta', v, tt[f >= 4], nn)
grande = lambda a, b: (b - a).max()
base('Paint_Green', 'Carroceria', 'Pintura', 40, 3, lambda a, b: a[1] > .86 and b[2] < -.28 and abs(a[0]) > .7)                       # retrovisores
base('Paint_Green', 'Carroceria', 'Pintura', 40, 3, lambda a, b: a[1] > .80 and b[1] < .86 and b[2] < .6 and a[2] > .3)                 # tiradores
log('chapa')

# ---------------------------------------------------------------- cristales
VID = []
for mat, mio in (('Glass', 'Vidrio'),):
    q, t, u, k, lo, hi = trozo(mat)
    for c in range(k.max() + 1):
        a, tt = compacta(q, t[k == c]); a, tt = subdividir(a, tt, .045); v, nn, tf, g, mv = alisar(a, tt, .022, radios=(.16, .11, .075, .05, .03), tope=.0010, segundo=.09, registro=lambda *x: None); d = np.sum(nn * (v - [0, .6, 0]), 1).mean(); P.anade('Cristales', mio, v, tf if d > 0 else tf[:, ::-1], nn if d > 0 else -nn); VID.append((v, nn if d > 0 else -nn))
# la serigrafia, pegada por dentro del vidrio ya alisado (2.2 mm), no cruzandolo
q, t, u, k, lo, hi = trozo('Frit'); q, t = subdividir(q, t, .03); VP, VN = (np.concatenate([a[j] for a in VID]) for j in (0, 1)); _, j = cKDTree(VP).query(q); q = q - VN[j] * (np.sum((q - VP[j]) * VN[j], 1) + .0022)[:, None]; P.solido('Carroceria', 'Serigrafia', q, t, 60)
base('Seal', 'Carroceria', 'Goma', 35, 2)
log('cristales')

# ---------------------------------------------------------------- exterior
base('Piano', 'Carroceria', 'NegroBrillo', 35, 2)
base('Plastic', 'Carroceria', 'NegroMate', 35, 2)
base('Wiper', 'Carroceria', 'NegroSatinado', 40, 2)
base('Handle_Cup', 'Carroceria', 'Pintura', 40, 2)
base('Exhaust', 'Carroceria', 'Titanio', 40, 2, lambda a, b: b[2] > 2.05)          # las salidas
base('Exhaust', 'Carroceria', 'Bajos', 40, 1, lambda a, b: b[2] <= 2.05)            # el silencioso
base('Alloy_Black', 'Carroceria', 'CromoOscuro', 35, 2)
base('Grille_Frame', 'Carroceria', 'NegroSatinado', 35, 2)
base('Mirror', 'Carroceria', 'Espejo', 35, 1)
base('Arch', 'Carroceria', 'Bajos', 40, 1); q, t, u, k, lo, hi = trozo('Under'); q, t = subdividir(q, t, .03); c = q[t].mean(1); t = t[~((np.abs(c[:, 0]) > .555) & (np.minimum(np.abs(c[:, 2] + 1.24), np.abs(c[:, 2] - 1.22)) < .392))]; P.solido('Carroceria', 'Bajos', q, t, 40)   # el fondo plano, abierto en los pasos de rueda
base('Gap', 'Carroceria', 'Junta', 40, 1, lambda a, b: grande(a, b) < 1.0 and a[1] < .6)
base('Reflector', 'Carroceria', 'Catadioptrico', 35, 1)
for m in ('Chassis', 'Cast', 'Spring', 'Damper', 'Dark'): base(m, 'Carroceria', 'NegroMate' if m != 'Spring' else 'Herraje', 40, 1)
q, t, u, k, lo, hi = trozo('Mesh_Hex')          # rejillas de panal
for c in range(k.max() + 1):
    a, tt = compacta(q, t[k == c]); lz = max(bordes(tt, len(a)), key=lambda x: len(x[0]))[0]; f = placa(a[:, :2], a[:, 2], 1e-5); v, tv = panal(a[lz][:, :2], .017, f, .010, .16); P.solido('Carroceria', 'NegroSatinado', v, tv, 25)
    pl = remuestrea(a[lz][:, :2], .02); r, tr = triangula(pl, .03); P.solido('Carroceria', 'Junta', np.c_[r, f(r) + .045], tr[:, ::-1], 30)
log('exterior')

# ---------------------------------------------------------------- luces
faros.faro(P); faros.zaga(P); faros.aleron(P); faros.matricula(P); faros.insignia(P)
base('Lamp_Amber', 'Intermitentes', 'LedAmbar', 35, 2)          # las de los retrovisores
log('luces')

# ---------------------------------------------------------------- cabina
# los asientos de delante suben 4 cm y el volante 5.5: asi asoman por encima de la cintura, como en un coche de verdad
delante = lambda a, b: .2 < abs(a[0] + b[0]) / 2 < .6 and a[2] > -.1 and b[2] < .72; ALZA = np.array([0, .04, 0])
for m, mio, niv in (('Skin', 'PlasticoInterior', 1), ('Trim', 'Cuero', 2), ('Seat_Tan', 'CueroColor', 3), ('Seat_Insert_Tan', 'Perforado', 2), ('Carpet', 'Alfombra', 1), ('Headliner_Dark', 'Microfibra', 1), ('Screen_Edge', 'NegroBrillo', 1), ('Speaker', 'NegroMate', 1), ('Belt', 'NegroMate', 1), ('Belt_Red', 'NegroMate', 1), ('Pedal', 'Aluminio', 1), ('Alu', 'Aluminio', 1), ('Mirror_Case', 'NegroMate', 2)):
    if m not in ('Trim', 'Seat_Tan', 'Seat_Insert_Tan'): base(m, 'Interior', mio, 38, niv); continue
    base(m, 'Interior', mio, 38, niv, lambda a, b: not delante(a, b)); base(m, 'Interior', mio, 38, niv, lambda a, b: delante(a, b) and a[1] > .29, mueve=lambda q: q + ALZA); base(m, 'Interior', mio, 38, niv, lambda a, b: delante(a, b) and a[1] <= .29)
base('Chrome', 'Interior', 'CromoOscuro', 35, 1, lambda a, b: b[2] > -1.0); base('Screens', 'Pantalla', 'Pantalla', 35, 1, uv=True)
V = M['Steering_Wheel']; base('Trim', 'Volante', 'Cuero', 40, 2, malla=V); base('Chrome', 'Volante', 'CromoOscuro', 35, 1, malla=V)
# su inclinacion va en la propia malla: el script gira el nodo sobre su eje
gx = giro(-20, 0, 0); P.d['Volante'] = [(v @ gx.T, t, n @ gx.T, u, m) for v, t, n, u, m in P.d['Volante']]
G = Glb(); tot = P.glb(G, {}); G.nodos[[q['name'] for q in G.nodos].index('Volante')]['translation'] = [-.34, .745, -.10]; G.guarda(sys.argv[2]); log(tot, 'TOTAL', sum(tot.values()))
