# Faros delanteros y zaga del coche: diseno propio sobre la superficie maestra. Todo se hace en x > 0 y se refleja.
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); from rutas import *
import math, numpy as np
from solidos import *; from maestra import *
from chapa import bordes, normales

FUENTE_PLACA = ASSETS + 'Fuentes/Barlow-SemiBold.ttf'

def espejo(P, nodo, mat, v, t, n=None, **k):
    """la pieza y su reflejo"""
    for sx in (1, -1):
        w = np.asarray(v, float) * [sx, 1, 1]; tt = t if sx > 0 else t[:, ::-1]
        if n is None: P.solido(nodo, mat, w, tt, **k)
        else: P.anade(nodo, mat, w, tt, np.asarray(n) * [sx, 1, 1])

def base_eje(eje, arriba=(0, 1, 0)):
    """tres ejes: el tercero es `eje`"""
    e = norm(np.array(eje, float)); x = norm(np.cross(np.array(arriba, float), e)); return np.stack([x, np.cross(e, x), e], 1)

def disco(perfil, c, eje, seg=56, cerrado=False):
    v, t = torno(perfil, seg, 2, cerrado=cerrado); B = base_eje(eje); return v @ B.T + c, t

def faro(P):
    con = HUECOS['faro'][1]; c = encoge(con, .0052); V_, N_, T_, nb = tapa('a', c, .009, .0035)
    # cristal: dos caras (la de dentro, a 2.6 mm) y el canto
    fuera_ = V_ - N_ * .0003; dentro_ = V_ - N_ * .0029; espejo(P, 'Cristales', 'VidrioFaro', fuera_, T_, N_)
    lz = np.arange(nb); k = np.roll(lz, -1)
    # marco negro impreso por dentro del cristal: tapa la union
    c2 = encoge(con, .0118); Vb, Nb, Tb, n1 = tapa('a', c, .006, .0035, huecos=[c2]); espejo(P, 'Carroceria', 'NegroBrillo', Vb - Nb * .0032, Tb, Nb)
    # caja: pared hacia dentro desde el marco y fondo oscuro siguiendo la forma, mas hondo delante
    cw = remuestrea(c2, .005); Pw, Nw = VISTA.punto('a', cw); medio = Pw.mean(0); filas = []
    for h, e in ((.0032, 0), (.010, .0004), (.022, .0012), (.036, .0022), (.050, .0036)):
        q, m = VISTA.punto('a', encoge(cw, e)); filas.append(q - m * h * np.clip(.35 + .65 * np.clip((-1.50 - q[:, 2]) / .28, 0, 1), .35, 1)[:, None])
    S_ = np.stack(filas); R, K = S_.shape[:2]; i = np.arange(R - 1)[:, None] * K; j = np.arange(K)[None]; a, b, d, e = i + j, i + (j + 1) % K, i + K + (j + 1) % K, i + K + j; t = np.concatenate([np.stack([a, b, d], -1).reshape(-1, 3), np.stack([a, d, e], -1).reshape(-1, 3)]); v = S_.reshape(-1, 3); f = np.cross(v[t[:, 1]] - v[t[:, 0]], v[t[:, 2]] - v[t[:, 0]]); mira = medio - v[t].mean(1)
    t = t[:, ::-1] if np.sum(f * mira) < 0 else t; espejo(P, 'Carroceria', 'NegroSatinado', v, t, angulo=40)
    Vf, Nf, Tf, _ = tapa('a', encoge(c2, .0036), .008, .004); hondo = .050 * np.clip(.35 + .65 * np.clip((-1.50 - Vf[:, 2]) / .28, 0, 1), .35, 1)
    # el fondo, con costillas finas a lo ancho
    cost = .0016 * np.maximum(0, np.sin(Vf[:, 2] * 2 * math.pi / .0085)) ; Vf2, Tf2 = subdivide_fino(Vf - Nf * hondo[:, None], Tf); espejo(P, 'Carroceria', 'NegroSatinado', Vf2, Tf2, angulo=30)
    # eje de la lagrima, para repartir los modulos y la luz de dia
    A, B, C = np.array([.588, -1.893]), np.array([.735, -1.745]), np.array([.818, -1.452]); eje = lambda s: (1 - s) ** 2 * A + 2 * s * (1 - s) * B + s * s * C
    mira_ = norm(np.array([.10, -.03, -1.0]))
    for s, r, d_ in ((.17, .0265, .034), (.42, .0245, .031)):
        q, m = VISTA.punto('a', eje(s)[None]); o = q[0] - m[0] * d_
        # lente de proyector: casquete de vidrio, aro de metal, tubo negro
        cas = [(r * math.sin(x), .0085 * math.cos(x) - .0085 + .010) for x in np.linspace(0, math.pi / 2 * .98, 14)]; cas[0] = (1e-5, cas[0][1]); v, t = disco(cas, o, mira_); espejo(P, 'Carroceria', 'Lente', v, fuera(v, t, o - mira_ * .02), angulo=60)
        v, t = disco([(1e-5, -.004), (r * .55, -.0035), (r * .96, -.001), (r, .001)], o, mira_); f = np.cross(v[t[:, 1]] - v[t[:, 0]], v[t[:, 2]] - v[t[:, 0]]); t = t[:, ::-1] if np.sum(f @ mira_) < 0 else t; espejo(P, 'LucesCruce', 'LedCruce', v, t, angulo=60)
        aro = [(r + .0004, -.004), (r + .0004, .0062), (r + .0010, .0072), (r + .0022, .0074), (r + .0034, .0066), (r + .0040, .0050), (r + .0042, -.004)]; v, t = disco(aro, o, mira_, 72); espejo(P, 'Carroceria', 'CromoOscuro', v, fuera_torno(v, t, o, mira_, r + .0023), angulo=30)
        tubo = [(r + .0050, .004), (r + .0062, .0046), (r + .0070, .0030), (r + .0074, -.045)]; v, t = disco(tubo, o, mira_, 72); espejo(P, 'Carroceria', 'NegroBrillo', v, fuera(v, t, o - mira_ * .02), angulo=35)
    # luz de dia: una guia en gancho que recorre el borde de abajo y vuelve por delante
    lin = encoge(con, .0185); L = np.r_[0, np.cumsum(np.linalg.norm(np.diff(np.vstack([lin, lin[:1]]), axis=0), axis=1))]; pu = int(np.argmax(con[:, 1])); s0 = L[min(pu, len(L) - 2)]
    # sentido: desde la punta trasera, por el borde de fuera
    tot = L[-1]; en = lambda x: np.stack([np.interp(x % tot, L, np.r_[lin[:, k], lin[0, k]]) for k in range(2)], -1); prueba = en(np.array([s0 + .15, s0 - .15])); sg = 1 if prueba[0, 0] > prueba[1, 0] else -1; x = np.linspace(.035, tot * .60, 90); g = en(s0 + sg * x); q, m = VISTA.punto('a', g); fino = np.clip(np.minimum(np.linspace(0, 1, 90) / .10, 1), .25, 1)
    base_ = q - m * .0098; N_t = 26; k_ = np.linspace(0, 89, N_t + 1)
    interp = lambda M, w: np.stack([np.interp(w, np.arange(90), M[:, c_]) for c_ in range(3)], 1)
    for z in range(N_t):       # cada celda, su lente; entre una y otra, medio milimetro de sombra
        w = np.linspace(k_[z] + .13, k_[z + 1] - .13, 5); g_ = np.interp(w, np.arange(90), fino); v, t = barrido(interp(base_, w), rect(.0036, .0036, .0010, 3)[None] * g_[:, None, None], arriba=norm(interp(m, w))); espejo(P, 'LucesDia', 'LedBlanco', v, t, angulo=35)
    can = np.array([(-.0050, .0022), (-.0050, .0034), (-.0036, .0034), (-.0036, -.0030), (.0036, -.0030), (.0036, .0034), (.0050, .0034), (.0050, .0022), (.0050, -.012), (-.0050, -.012)]); v, t = barrido(q - m * .0095, can, arriba=m); espejo(P, 'Carroceria', 'NegroBrillo', v, t, angulo=30)

def subdivide_fino(v, t):
    return v, t

def fuera_torno(v, t, o, eje, rm):
    """triangulos de un aro mirando hacia fuera de su nucleo (circulo de radio rm)"""
    c = v[t].mean(1); r = c - o; a = r @ eje; rr = r - a[:, None] * eje; nuc = o + norm(rr) * rm + eje * .0015; f = np.cross(v[t[:, 1]] - v[t[:, 0]], v[t[:, 2]] - v[t[:, 0]]); m = np.sum(f * (c - nuc), 1) < 0; t = t.copy(); t[m] = t[m][:, ::-1]; return t

def letras(texto, alto, ancho, fuente=LETRA, hueco=.35):
    """contornos (con agujeros) de un texto, centrado en 0, en metros"""
    from fontTools.ttLib import TTFont; from fontTools.pens.recordingPen import DecomposingRecordingPen
    F = TTFont(fuente); G = F.getGlyphSet(); cm = F.getBestCmap(); x = 0; o = []
    for ch in texto:
        g = cm[ord(ch)]; pen = DecomposingRecordingPen(G); G[g].draw(pen); act = []; cs = []
        for op, a in pen.value:
            if op == 'moveTo': act = [a[0]]
            elif op == 'lineTo': act.append(a[0])
            elif op == 'qCurveTo':
                pts = list(a); p0 = act[-1]
                for i in range(len(pts) - 1): c = pts[i]; f = pts[i + 1] if i == len(pts) - 2 else ((pts[i][0] + pts[i + 1][0]) / 2, (pts[i][1] + pts[i + 1][1]) / 2); act += [tuple((1 - u) ** 2 * np.array(p0) + 2 * u * (1 - u) * np.array(c) + u * u * np.array(f)) for u in np.linspace(0, 1, 7)[1:]]; p0 = f
            elif op == 'curveTo': p0, (c1, c2, f) = act[-1], a; act += [tuple((1 - u) ** 3 * np.array(p0) + 3 * u * (1 - u) ** 2 * np.array(c1) + 3 * u * u * (1 - u) * np.array(c2) + u ** 3 * np.array(f)) for u in np.linspace(0, 1, 9)[1:]]
            elif op in ('closePath', 'endPath'): q = np.array(act, float); q = q[np.r_[True, np.linalg.norm(np.diff(q, axis=0), axis=1) > 1e-6]]; q = q[:-1] if np.allclose(q[0], q[-1]) else q; cs.append(q + [x, 0])
        o.append(cs); x += G[g].width * (1 + hueco)
    al = max(c[:, 1].max() for g in o for c in g); an = max(c[:, 0].max() for g in o for c in g); return [[(c - [an / 2, 0]) * alto / al for c in g] for g in o]

def relieve(cont, huecos, alto, z, bisel=.0006):
    """letra maciza: tapa, canto y un pequeno bisel. z(q) -> (punto, normal) de la superficie"""
    q, t = triangula(cont, .004, huecos); P_, N_ = z(q); V = [P_ + N_ * alto]; T = [t]; b = len(q); L = [cont, *huecos]; k0 = 0
    for l in L: n = len(l); i = np.arange(n) + k0; j = np.roll(i, -1); ab = np.arange(n) + b; jb = np.roll(ab, -1); V.append(P_[i] - N_[i] * .001); T += [np.stack([i, ab, jb], 1), np.stack([i, jb, j], 1)]; b += n; k0 += n
    v = np.concatenate(V); return v, np.concatenate(T)

def zaga(P):
    """banda negra enrasada, dos luces en C y la marca en relieve"""
    con = HUECOS['pilotos'][1]; con = con[(con[:, 0] > -.39)]; X = np.linspace(-.866, .866, 420); lo = np.interp(np.abs(X), *_orden(con, False)); hi = np.interp(np.abs(X), *_orden(con, True)); m = 13; f = np.linspace(0, 1, m); Q = np.stack([np.repeat(X, m), (lo[:, None] + .003 + (hi - lo - .006)[:, None] * f[None]).ravel()], 1); xx = np.abs(Q); V_, N_ = VISTA.punto('b', np.stack([np.abs(Q[:, 0]), Q[:, 1]], 1)); sg = np.where(Q[:, :1] < 0, -1, 1); V_ = V_ * np.c_[sg, sg * 0 + 1, sg * 0 + 1]; N_ = N_ * np.c_[sg, sg * 0 + 1, sg * 0 + 1]
    G = V_.reshape(len(X), m, 3); Ng = N_.reshape(len(X), m, 3); en = lambda a, d: G[:, a] - Ng[:, a] * d
    def tira(a, b, d1, d2, cols, mat, nodo, ang=35):
        """trozo de la banda entre dos alturas (fracciones) a profundidad d"""
        u = np.linspace(a, b, max(int((b - a) * 12), 2) + 1); y = u * (m - 1); i0 = np.floor(y).astype(int).clip(0, m - 2); r = (y - i0)[None, :, None]; A = G[:, i0] * (1 - r) + G[:, i0 + 1] * r; NN = norm(Ng[:, i0] * (1 - r) + Ng[:, i0 + 1] * r); d = d1 + (d2 - d1) * np.linspace(0, 1, len(u)); W = (A - NN * d[None, :, None])[cols]; r_, c_ = W.shape[:2]; i = np.arange(r_ - 1)[:, None] * c_; j = np.arange(c_ - 1)[None]; a_, b_, c2, d_ = (i + j).ravel(), (i + j + 1).ravel(), (i + c_ + j + 1).ravel(), (i + c_ + j).ravel(); t = np.concatenate([np.stack([a_, b_, c2], 1), np.stack([a_, c2, d_], 1)]); v = W.reshape(-1, 3); fn = np.cross(v[t[:, 1]] - v[t[:, 0]], v[t[:, 2]] - v[t[:, 0]]); t = t[:, ::-1] if np.sum(fn * NN[cols].reshape(-1, 3)[t[:, 0]]) < 0 else t; P.anade(nodo, mat, v, t, NN[cols].reshape(-1, 3)); return v, t
    ax = np.abs(X); cen = np.where(ax < .468)[0]; tira(0, 1, .0018, .0018, cen, 'NegroBrillo', 'Carroceria')
    for sx in (-1, 1):
        luz = np.where((X * sx > .464))[0]; tira(0, 1, .0012, .0012, luz, 'VidrioPiloto', 'Cristales'); tira(0, 1, .034, .034, luz, 'NegroSatinado', 'Carroceria')
        for a in (0.0, 1.0):       # techo y suelo de la caja
            y = int(a * (m - 1)); W = np.stack([G[luz, y] - Ng[luz, y] * d for d in (.0014, .036)], 1); c_ = 2; i = np.arange(len(luz) - 1) * 2; t = np.concatenate([np.stack([i, i + 1, i + 3], 1), np.stack([i, i + 3, i + 2], 1)]); v = W.reshape(-1, 3); fn = np.cross(v[t[:, 1]] - v[t[:, 0]], v[t[:, 2]] - v[t[:, 0]])[:, 1].sum(); t = t[:, ::-1] if (fn < 0) == (a == 0) else t; P.solido('Carroceria', 'NegroSatinado', v, t)
        i0 = luz[0] if sx > 0 else luz[-1]; W = np.stack([G[i0] - Ng[i0] * d for d in (.0014, .036)], 1).reshape(-1, 3); i = np.arange(m - 1) * 2; t = np.concatenate([np.stack([i, i + 1, i + 3], 1), np.stack([i, i + 3, i + 2], 1)]); fn = np.cross(W[t[:, 1]] - W[t[:, 0]], W[t[:, 2]] - W[t[:, 0]])[:, 0].sum(); t = t[:, ::-1] if fn * sx < 0 else t; P.solido('Carroceria', 'NegroSatinado', W, t)
        # guia de luz en C tumbada: arriba, el extremo de dentro y abajo
        def pt(x, fr, d): x = np.atleast_1d(x); fr = np.broadcast_to(fr, x.shape); k = np.interp(x * sx, X, np.arange(len(X))); y = fr * (m - 1); a, b = np.floor(k).astype(int).clip(0, len(X) - 2), np.floor(y).astype(int).clip(0, m - 2); u, w = (k - a)[:, None], (y - b)[:, None]; f = lambda M: (M[a, b] * (1 - u) + M[a + 1, b] * u) * (1 - w) + (M[a, b + 1] * (1 - u) + M[a + 1, b + 1] * u) * w; n = norm(f(Ng)); return f(G) - n * d, n
        xs = np.linspace(.852, .505, 60); an = np.linspace(-math.pi / 2, -math.pi * 3 / 2, 18)[1:-1]; cx = .505; ry = .27; px = np.r_[xs, cx + .0195 * np.cos(an), xs[::-1]]; pf = np.r_[np.full(60, .5 + ry), .5 - ry * np.sin(an), np.full(60, .5 - ry)]; q, n = pt(px, pf, .012); v, t = barrido(q, rect(.0058, .0050, .0014, 3), arriba=n); P.solido('Pilotos', 'LedRojo', v, t, 35)
        v, t = barrido(q - n * .0035, rect(.0098, .0040, .0008, 2), arriba=n); P.solido('Carroceria', 'NegroBrillo', v, t, 35)
        # freno: bloque de celdas dentro de la C; intermitente: la linea de en medio, hacia fuera
        for k, x in enumerate(np.linspace(.545, .690, 12)): q, n = pt(np.array([x - .0045, x + .0045]), .5, .016); v, t = barrido(q, rect(.013, .004, .001, 2), arriba=n); P.solido('LucesFreno', 'LedFreno', v, t, 35)
        q, n = pt(np.linspace(.712, .848, 30), .5, .016); v, t = barrido(q, rect(.0058, .004, .001, 2), arriba=n); P.solido('Intermitentes', 'LedAmbar', v, t, 35)
    # la marca
    def sup(q): xq = np.abs(q[:, 0]); V1, N1 = VISTA.punto('b', np.stack([xq, q[:, 1]], 1)); s = np.where(q[:, :1] < 0, -1, 1); k = np.c_[s, s * 0 + 1, s * 0 + 1]; return V1 * k - N1 * k * .0018, N1 * k
    for g in letras('CRAMION', .0215, 0, hueco=.62):
        g = [c + [0, .7385] for c in g]; g = sorted(g, key=lambda c: -abs(area2(c))); g = [remuestrea_fino(c) for c in g]; v, t = relieve(g[0], g[1:], .0030, sup); n = normales(v, t); P.solido('Carroceria', 'Aluminio', v, orienta(v, t), 25)

def remuestrea_fino(c, m=.004):
    o = []
    for a, b in zip(c, np.roll(c, -1, 0)): k = max(int(np.ceil(np.linalg.norm(b - a) / m)), 1); o += [a + (b - a) * i / k for i in range(k)]
    return np.array(o)

def orienta(v, t):
    """solido cerrado: triangulos hacia fuera"""
    c = v.mean(0); vol = np.sum(np.cross(v[t[:, 0]] - c, v[t[:, 1]] - c) * (v[t[:, 2]] - c)); return t[:, ::-1] if vol < 0 else t

def _orden(con, alto):
    y = con[:, 1]; m = (y > .749) if alto else (y < .749); q = con[m]; q = q[(q[:, 0] < .945) & (q[:, 0] > -.05)]; o = np.argsort(q[:, 0]); return q[o, 0], q[o, 1]

def aleron(P):
    """cola de pato sobre la tapa: nace tangente a ella y remata en un labio con canto redondo"""
    X = np.linspace(-.452, .452, 121); zb = 2.143 - .070 * (np.abs(X) / .46) ** 2.2; h = .044 * np.clip(1 - (np.abs(X) / .4525) ** 5, 0, 1) ** .55; filas = []
    s = np.r_[np.linspace(0, .86, 26), np.linspace(.88, 1, 8)]; zl = zb - .050; zf = zl - .235; Z = zf[:, None] + (zl - zf)[:, None] * s[None]; Xg = np.repeat(X[:, None], len(s), 1); V1, N1 = VISTA.punto('a', np.stack([np.abs(Xg).ravel(), Z.ravel()], 1)); V1[:, 0] *= np.where(Xg.ravel() < 0, -1, 1); V1 = V1.reshape(len(X), len(s), 3)
    sube = .0014 + h[:, None] * (s[None] ** 2.1); arr = V1 + np.stack([0 * sube, sube, 0 * sube], -1)
    # canto: arco de 4 mm y cara de atras, que cae algo hacia delante hasta la tapa
    lab = arr[:, -1]; r = np.minimum(.0042, .45 * (h + .0014)); an = np.linspace(0, math.pi * .92, 9)[1:]; canto = [lab + np.stack([0 * r, -r * (1 - np.cos(a)), r * np.sin(a) * 1.15], 1) for a in an]
    zc = zl + .016; pie, _ = VISTA.punto('a', np.stack([np.abs(X), zc], 1)); pie[:, 0] *= np.where(X < 0, -1, 1); u = canto[-1]; cae = [u + (pie - [0, .001, 0] - u) * k for k in (.25, .5, .75, 1)]; G = np.concatenate([arr.transpose(1, 0, 2), np.stack(canto), np.stack(cae)]); R, K = G.shape[:2]; i = np.arange(R - 1)[:, None] * K; j = np.arange(K - 1)[None]; a, b, c, d = (i + j).ravel(), (i + j + 1).ravel(), (i + K + j + 1).ravel(), (i + K + j).ravel(); t = np.concatenate([np.stack([a, b, c], 1), np.stack([a, c, d], 1)]); v = G.reshape(-1, 3); f = np.cross(v[t[:, 1]] - v[t[:, 0]], v[t[:, 2]] - v[t[:, 0]]); t = t[:, ::-1] if f[:200, 1].sum() < 0 else t; P.solido('Carroceria', 'Pintura', v, t, 48)
    fr = arr[:, 0]; v = np.concatenate([fr, fr - [0, .003, 0]]); i = np.arange(len(X) - 1); K = len(X); t = np.concatenate([np.stack([i, i + 1, i + 1 + K], 1), np.stack([i, i + 1 + K, i + K], 1)]); f = np.cross(v[t[:, 1]] - v[t[:, 0]], v[t[:, 2]] - v[t[:, 0]])[:, 2].sum(); P.solido('Carroceria', 'Pintura', v, t[:, ::-1] if f > 0 else t, 48)

def plancha(P, nodo, mat, cont, alto, mapa, bisel=.0008):
    """chapa fina con el canto matado; mapa(q (N,2), altura) -> punto"""
    c2 = encoge(cont, bisel); q, t = triangula(c2, .02); n = len(c2); V = [mapa(q, alto)]; T = [t]; b = len(q); k0 = np.arange(n)
    for c, h in ((cont, alto - bisel), (cont, 0.0)): m = np.arange(n) + b; j = np.roll(k0, -1); jm = np.roll(m, -1); V.append(mapa(c, h)); T += [np.stack([k0, m, jm], 1), np.stack([k0, jm, j], 1)]; k0 = m; b += n
    v = np.concatenate(V); P.solido(nodo, mat, v, orienta(v, np.concatenate(T)), 25)

def matricula(P):
    """placa neutra, estampada"""
    o = np.array([0, .579, 2.1865]); m = lambda dz: (lambda q, h: np.stack([q[:, 0], q[:, 1] + o[1], o[2] + dz + 0 * q[:, 0] + h], 1)); rec = lambda w, h, r: remuestrea(rect(w, h, r, 8), .012)
    plancha(P, 'Carroceria', 'NegroMate', rec(.534, .124, .008), .0045, m(-.004)); plancha(P, 'Carroceria', 'Matricula', rec(.520, .110, .007), .0014, m(.0008))
    v, t = barrido(np.c_[remuestrea(rect(.511, .101, .005, 8), .006), 0 * remuestrea(rect(.511, .101, .005, 8), .006)[:, 0]] + o + [0, 0, .0022], rect(.0022, .0012, .0004, 1), arriba=(0, 0, 1), cerrado=True); P.solido('Carroceria', 'NegroSatinado', v, orienta(v, t), 30)
    for g in letras('CRAMION', .056, 0, fuente=FUENTE_PLACA, hueco=.16):
        g = [c - [0, .028] for c in g]; g = sorted(g, key=lambda c: -abs(area2(c))); g = [remuestrea_fino(c, .006) for c in g]; f = m(.0021); v, t = relieve(g[0], g[1:], .0011, lambda q: (f(q, 0), np.tile([0, 0, 1.0], (len(q), 1)))); P.solido('Carroceria', 'NegroSatinado', v, orienta(v, t), 25)

def insignia(P):
    """disco esmaltado con la C de la casa, en el morro"""
    c, n = VISTA.punto('a', np.array([[0., -1.905]])); c, n = c[0], norm(n[0] * [0, 1, 1]); B = base_eje(n); f = lambda q, h: c + q[:, :1] * B[:, 0] + q[:, 1:] * B[:, 1] + n * h; r = .0245
    v, t = disco([(r - .0030, .0016), (r - .0022, .0030), (r - .0010, .0033), (r, .0026), (r + .0004, .0008), (r + .0004, -.004)], c, n, 72); P.solido('Carroceria', 'Cromo', v, fuera(v, t, c - n * .01), 30); v, t = disco([(1e-5, .0022), (r * .5, .0020), (r - .0028, .0014)], c, n, 72); P.solido('Carroceria', 'NegroBrillo', v, fuera(v, t, c - n * .05), 40)
    an = np.linspace(math.radians(42), math.radians(318), 60); R1, R2 = .0145, .0085; cc = np.r_[np.stack([R1 * np.cos(an), R1 * np.sin(an)], 1), np.stack([R2 * np.cos(an[::-1]), R2 * np.sin(an[::-1])], 1)]; q, tt = triangula(remuestrea(cc, .0018), .003); k = len(remuestrea(cc, .0018)); V = [f(q, .0030), f(remuestrea(cc, .0018), .0010)]; i = np.arange(k); j = np.roll(i, -1); T = [tt, np.stack([i, i + len(q), j + len(q)], 1), np.stack([i, j + len(q), j], 1)]; v = np.concatenate(V); P.solido('Carroceria', 'Cromo', v, orienta(v, np.concatenate(T)), 25)
