# Ruido 3D de gradiente (periodico no) vectorizado en float32 y fbm; se evalua en la posicion 3D: no hay costuras en el atlas.
import numpy as np
_r = np.random.RandomState(7)
_P = np.arange(256, dtype=np.int32); _r.shuffle(_P); _P = np.concatenate([_P, _P])
_G = _r.normal(size=(256, 3)).astype(np.float32); _G /= np.linalg.norm(_G, axis=1, keepdims=True)


def _trozo(p):
    i = np.floor(p).astype(np.int32); f = (p - i).astype(np.float32); i &= 255
    u = f * f * f * (f * (f * 6 - 15) + 10)
    r = np.zeros(p.shape[0], dtype=np.float32)
    for dx in (0, 1):
        wx = u[:, 0] if dx else 1 - u[:, 0]
        a = _P[(i[:, 0] + dx) & 255]
        for dy in (0, 1):
            wy = u[:, 1] if dy else 1 - u[:, 1]
            b = _P[(a + i[:, 1] + dy) & 255]
            for dz in (0, 1):
                wz = u[:, 2] if dz else 1 - u[:, 2]
                g = _G[_P[(b + i[:, 2] + dz) & 255]]
                r += wx * wy * wz * (g[:, 0] * (f[:, 0] - dx) + g[:, 1] * (f[:, 1] - dy) + g[:, 2] * (f[:, 2] - dz))
    return r


def ruido(p, frec, semilla=0.0):
    """p (N,3) en metros; frec en ciclos por metro. Sale en ~[-1, 1]."""
    q = p * np.asarray(frec, dtype=np.float32) + semilla * 17.37 + 100.0
    out = np.empty(len(q), dtype=np.float32); n = 1 << 20
    for k in range(0, len(q), n): out[k:k + n] = _trozo(q[k:k + n])
    return out * 1.6


def fbm(p, frec, octavas=4, semilla=0.0, caida=0.5):
    s = np.zeros(len(p), dtype=np.float32); a = 1.0; t = 0.0
    for o in range(octavas):
        s += a * ruido(p, np.asarray(frec, dtype=np.float32) * 2 ** o, semilla + o * 3.1); t += a; a *= caida
    return s / t


def paso(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1); return t * t * (3 - 2 * t)
