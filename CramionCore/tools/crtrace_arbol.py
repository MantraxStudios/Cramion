#!/usr/bin/env python3
"""Arbol de zonas de una captura del perfilador (.crtrace, Chrome Trace Event).

Uso:
    python -I crtrace_arbol.py captura.crtrace [--min 0.05] [--hilos] [--frames N]

Por cada hilo (0 = principal) saca el arbol de zonas con la media por frame
(inclusiva y propia, sin sus hijas), el maximo y las llamadas por frame. Las
zonas se anidan por tiempo dentro de su hilo (como las dibuja ui.perfetto.dev).
Con --hilos, tambien los demas hilos (los trabajadores del JobSystem), juntos
bajo "[trabajadores]" (la suma de todos por frame).
"""

import argparse
import json
import sys
from collections import defaultdict


def leer(path):
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        data = json.load(f)
    return data.get("traceEvents", data if isinstance(data, list) else [])


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("archivo")
    ap.add_argument("--min", type=float, default=0.05, help="ms por frame minimos para salir (0.05)")
    ap.add_argument("--hilos", action="store_true", help="tambien los hilos trabajadores")
    ap.add_argument("--frames", type=int, default=0, help="solo los ultimos N frames (0 = todos)")
    ap.add_argument("--profundidad", type=int, default=99, help="niveles como mucho")
    args = ap.parse_args()

    events = leer(args.archivo)
    frames = sorted((e for e in events if e.get("cat") == "frame" and e.get("ph") == "X"), key=lambda e: e["ts"])
    if args.frames > 0:
        frames = frames[-args.frames:]
    if not frames:
        print("sin frames")
        return 1
    zones = [e for e in events if e.get("cat") == "cpu" and e.get("ph") == "X"]
    nframes = len(frames)
    durs = sorted(f["dur"] / 1000.0 for f in frames)
    print(f"{nframes} frames: media {sum(durs) / nframes:.2f} ms, p50 {durs[nframes // 2]:.2f}, "
          f"max {durs[-1]:.2f}")

    # Frame de cada zona (por su inicio).
    starts = [f["ts"] for f in frames]
    ends = [f["ts"] + f["dur"] for f in frames]

    def frame_of(ts):
        lo, hi = 0, nframes - 1
        while lo <= hi:
            mid = (lo + hi) // 2
            if ts < starts[mid]:
                hi = mid - 1
            elif ts > ends[mid]:
                lo = mid + 1
            else:
                return mid
        return -1

    # Por hilo: anidar por tiempo (pila), rutas y totales por frame.
    by_thread = defaultdict(list)
    for z in zones:
        fi = frame_of(z["ts"])
        if fi >= 0:
            by_thread[z["tid"]].append(z)
    # ruta -> [inclusivo total, propio total, llamadas, max por frame]
    stats = {}
    per_frame = defaultdict(lambda: defaultdict(float))
    for tid, lst in by_thread.items():
        lst.sort(key=lambda z: (z["ts"], -z["dur"]))
        stack = []  # (fin, ruta, indice en lista de hijos)
        child_sum = defaultdict(float)
        group = "[principal]" if tid == 0 else "[trabajadores]"
        for z in lst:
            ts, dur = z["ts"], z["dur"]
            while stack and ts >= stack[-1][0] - 1e-3:
                stack.pop()
            parent = stack[-1][1] if stack else group
            path = parent + "/" + z["name"]
            fi = frame_of(ts)
            s = stats.setdefault(path, [0.0, 0.0, 0, 0.0])
            s[0] += dur / 1000.0
            s[2] += 1
            per_frame[path][fi] += dur / 1000.0
            if stack:
                child_sum[(stack[-1][2])] += dur / 1000.0
            key = id(z)
            stack.append((ts + dur, path, key))
            z["_key"] = key
            z["_path"] = path
        for z in lst:
            s = stats[z["_path"]]
            s[1] += max(z["dur"] / 1000.0 - child_sum.get(z["_key"], 0.0), 0.0)
    for path, frames_ms in per_frame.items():
        stats[path][3] = max(frames_ms.values())

    def show(root):
        rows = [(p, s) for p, s in stats.items() if p.startswith(root + "/")]
        rows.sort(key=lambda r: r[0])
        # Ordenar hermanos por coste: construir arbol.
        tree = defaultdict(list)
        for p, s in rows:
            parent = p.rsplit("/", 1)[0]
            tree[parent].append((p, s))

        def walk(node, depth):
            kids = sorted(tree.get(node, []), key=lambda r: -r[1][0])
            for p, s in kids:
                avg = s[0] / nframes
                if avg < args.min or depth >= args.profundidad:
                    continue
                name = p.rsplit("/", 1)[1]
                print(f"{'  ' * depth}{name:<{max(46 - 2 * depth, 10)}} {avg:8.3f} ms  propio {s[1] / nframes:8.3f}"
                      f"  max {s[3]:8.3f}  x{s[2] / nframes:.1f}")
                walk(p, depth + 1)

        print(f"\n== {root[1:-1]} ==")
        walk(root, 0)

    show("[principal]")
    if args.hilos:
        show("[trabajadores]")
    return 0


if __name__ == "__main__":
    sys.exit(main())
