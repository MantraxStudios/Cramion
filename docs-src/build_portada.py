# Genera la portada (docs/index.html) a partir de:
#   docs-src/portada/portada.json     version publica (UN solo sitio), bloques encendidos, filas de fotos y galeria
#   docs-src/portada/bloques/*.html   capitulos de "Lo nuevo" que se encienden y se apagan en "bloques"
#   docs-src/portada/novedades.json   lo nuevo de cada version, de la mas nueva a la mas vieja
#   docs-src/portada/portada.html     la pagina, con huecos {{asi}}
#   docs-src/portada/portada.css      su estilo (va dentro del HTML: una peticion menos)
#   docs-src/portada/portada.js       su programa (tambien dentro)
#   docs-src/portada/iconos/*.svg     iconos de Font Awesome Free (CC BY 4.0), solo los que se usan
# Uso: python docs-src/build_portada.py
#
# Para sacar una version nueva: cambia "version" en portada.json, pon su entrada la
# primera en novedades.json y ejecuta esto. La web ademas pregunta sola a GitHub cual es
# la ultima publicada (portada.js) y, si no contesta, se queda con lo escrito aqui.
#
# El tamano y el SHA-256 de la descarga se ponen al final en "version" (los usa tambien el
# manual). Mientras digan PENDIENTE la portada se genera, pero avisa y no se debe publicar.
#
# Un capitulo a medias va en portada/bloques/nombre.html y sale con {{bloque:nombre}} solo si
# "bloques" dice true; un punto de novedades.json puede llevar {"si": "nombre", "texto": "..."}.
# Con CRAMION_BORRADOR=1 salen todos, con un recuadro donde falte una foto, para ver como quedan.
#
# Para anadir una foto: ponla en docs/medios/ en tres anchos (nombre-640.webp,
# nombre-1120.webp y nombre-1680.webp) y anade su linea a "galeria", que va por filas de
# dos o tres fotos (se reparten el ancho solas). Los videos van en docs/medios/ con su caratula .webp.
import hashlib
import html
import json
import os
import re

AQUI = os.path.dirname(os.path.abspath(__file__))
RAIZ = os.path.dirname(AQUI)
DOCS = os.environ.get("CRAMION_DOCS", os.path.join(RAIZ, "docs"))
P = os.path.join(AQUI, "portada")
MEDIOS = os.path.join(DOCS, "medios")
MESES = "enero febrero marzo abril mayo junio julio agosto septiembre octubre noviembre diciembre".split()


def lee(nombre):
    with open(os.path.join(P, nombre), encoding="utf-8") as f:
        return f.read()


def fecha_larga(iso):
    a, m, d = iso.split("-")
    return f"{int(d)} de {MESES[int(m) - 1]} de {a}"


def medida(nombre):
    """Ancho y alto de un .webp sin librerias: para reservar su hueco en la pagina."""
    with open(os.path.join(MEDIOS, nombre), "rb") as f:
        d = f.read(40)
    if d[12:16] == b"VP8X":
        return 1 + int.from_bytes(d[24:27], "little"), 1 + int.from_bytes(d[27:30], "little")
    if d[12:16] == b"VP8L":
        b = int.from_bytes(d[21:25], "little")
        return (b & 0x3FFF) + 1, ((b >> 14) & 0x3FFF) + 1
    return int.from_bytes(d[26:28], "little") & 0x3FFF, int.from_bytes(d[28:30], "little") & 0x3FFF


BORRADOR = os.environ.get("CRAMION_BORRADOR") == "1"


def foto(nombre, alt, sizes, clase="", prisa=False):
    """<img> con todos los anchos que haya de esa foto."""
    anchos = []
    for a in (640, 1120, 1680):
        f = f"{nombre}-{a}.webp"
        if os.path.exists(os.path.join(MEDIOS, f)):
            anchos.append((medida(f), f))
    if not anchos and BORRADOR:
        hueco = ("data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='1600' height='900'%3E%3Crect width='1600' height='900' "
                 f"fill='%23555'/%3E%3Ctext x='800' y='470' font-size='64' font-family='sans-serif' fill='white' text-anchor='middle'%3E{nombre}%3C/text%3E%3C/svg%3E")
        return f'<img{f" class={chr(34)}{clase}{chr(34)}" if clase else ""} src="{hueco}" width="1600" height="900" alt="{html.escape(alt, quote=True)}">', ""
    if not anchos:
        raise SystemExit(f"Falta la foto {nombre} en docs/medios")
    (w, h), grande = anchos[-1]
    juego = ", ".join(f"medios/{f} {m[0]}w" for m, f in anchos)
    medio = anchos[min(1, len(anchos) - 1)][1]
    c = f' class="{clase}"' if clase else ""
    carga = 'fetchpriority="high"' if prisa else 'loading="lazy" decoding="async"'
    return (f'<img{c} src="medios/{medio}" srcset="{juego}" sizes="{sizes}" width="{w}" height="{h}" '
            f'alt="{html.escape(alt, quote=True)}" {carga}>'), f"medios/{grande}"


iconos_usados = {}


def icono(nombre, clase="ic"):
    """Icono de Font Awesome por <use>: el dibujo va una sola vez, al principio de la pagina."""
    if nombre not in iconos_usados:
        with open(os.path.join(P, "iconos", nombre + ".svg"), encoding="utf-8") as f:
            s = f.read()
        caja = re.search(r'viewBox="([^"]+)"', s).group(1)
        dibujo = "".join(re.findall(r"<path[^>]*/>|<path[^>]*>.*?</path>", s, re.S))
        iconos_usados[nombre] = f'<symbol id="fa-{nombre}" viewBox="{caja}">{dibujo}</symbol>'
    return f'<svg class="{clase}" aria-hidden="true"><use href="#fa-{nombre}"/></svg>'


datos = json.loads(lee("portada.json"))
v = datos["version"]
novedades = json.loads(lee("novedades.json"))

# --- Capitulos que se encienden y se apagan -----------------------------------
bloques = {k: x or BORRADOR for k, x in datos.get("bloques", {}).items()}


def bloque(nombre):
    if nombre not in bloques:
        raise SystemExit(f"El bloque {nombre} no esta en portada.json")
    return re.sub(r"<!--.*?-->\s*", "", lee(os.path.join("bloques", nombre + ".html")), flags=re.S).strip() if bloques[nombre] else ""


# --- Filas de fotos: cada una reparte su ancho segun la forma de sus fotos -----
cuantas = 0


def fila(fotos):
    global cuantas
    formas = []
    for g in fotos:
        hay = [a for a in (640, 1120, 1680) if os.path.exists(os.path.join(MEDIOS, f'{g["foto"]}-{a}.webp'))]
        w, h = medida(f'{g["foto"]}-{max(hay)}.webp') if hay else (16, 9)
        formas.append(w / h)
    figuras = []
    for g, r in zip(fotos, formas):
        img, grande = foto(g["foto"], g["alt"], f"(max-width: 760px) 92vw, {round(r / sum(formas) * 94)}vw")
        figuras.append(f'<figure style="--r:{r:.3f}"><button type="button" class="ampliar" data-grande="{grande}" '
                       f'aria-label="Ampliar: {html.escape(g["alt"], quote=True)}">{img}</button><figcaption>{g["pie"]}</figcaption></figure>')
        cuantas += 1
    return '<div class="fila">' + "".join(figuras) + "</div>"


galeria = [fila(f) for f in datos["galeria"]]

# --- Novedades -------------------------------------------------------------
lista = []
for i, n in enumerate(novedades):
    puntos = [x["texto"] if isinstance(x, dict) else x for x in n["puntos"] if not isinstance(x, dict) or bloques[x["si"]]]
    puntos = "".join(f"<li>{x}</li>" for x in puntos)
    enlace = f'<p><a class="enlace" href="{n["enlace"]}">{n["texto"]}</a></p>' if n.get("enlace") else ""
    ident = f' id="{n["id"]}"' if n.get("id") else ""
    fecha = f'<time datetime="{n["fecha"]}">{fecha_larga(n["fecha"])}</time>' if n.get("fecha") else ""
    lista.append(f'<details{ident}{" open" if i == 0 else ""}><summary><b>{n["version"]}</b><span>{n["titulo"]}</span>{fecha}'
                 f'{icono("chevron-down", "ic flecha")}</summary><div class="cuerpo"><ul>{puntos}</ul>{enlace}</div></details>')

pagina = re.sub(r"[ \t]*\{\{bloque:([a-z-]+)\}\}\n*", lambda m: (lambda x: f"      {x}\n\n" if x else "")(bloque(m[1])), lee("portada.html"))
pagina = re.sub(r"\{\{fila:([a-z-]+)\}\}", lambda m: fila(datos["filas"][m[1]]), pagina)
pagina = pagina.replace("{{css}}", lee("portada.css").strip()).replace("{{js}}", lee("portada.js").strip())
pagina = pagina.replace("{{galeria}}", "\n        ".join(galeria)).replace("{{novedades}}", "\n        ".join(lista))
lista_la_descarga = bool(re.fullmatch(r"[0-9a-f]{64}", v["sha256"])) and v["bytes"] > 1e8
if not lista_la_descarga:  # la copia que viaja dentro del zip no puede llevar su propia huella: se esconde y, con red, la portada la pide a GitHub
    v = {**v, "bytes": 0, "sha256": ""}
    pagina = pagina.replace('<div class="sha">', '<div class="sha" hidden>')
for k, x in {
    "version": v["numero"], "version_corta": v["corta"], "fecha": fecha_larga(v["fecha"]), "fecha_iso": v["fecha"],
    "tamano": f'{round(v["bytes"] / 1e6)} MB' if lista_la_descarga else "unos 335 MB", "sha256": v["sha256"], "windows": v["windows"], "notas": v["notas"],
    "linux": v["linux"], "linux_numero": v["linux_numero"],
}.items():
    pagina = pagina.replace("{{" + k + "}}", str(x))
# {{foto:nombre|texto alternativo|sizes|clase}} e {{icono:nombre}}
pagina = re.sub(r"\{\{foto:([^|}]+)\|([^|}]*)\|([^|}]*)(?:\|([^}]*))?\}\}", lambda m: foto(m[1], m[2], m[3], m[4] or "")[0], pagina)
pagina = re.sub(r"\{\{icono:([a-z0-9-]+)(?:\|([^}]*))?\}\}", lambda m: icono(m[1], m[2] or "ic"), pagina)
pagina = pagina.replace("{{iconos}}", "".join(iconos_usados.values()))
pagina = pagina.replace("{{datos_version}}", json.dumps(v, ensure_ascii=False))
falta = re.findall(r"\{\{[^}]*\}\}", pagina)
if falta:
    raise SystemExit(f"Huecos sin rellenar: {falta[:5]}")



# Cada foto, video y letra lleva la huella de su contenido (?v=...): Cloudflare y los
# navegadores los guardan 4 horas, y asi un fichero cambiado se ve al momento.
def con_huella(m):
    ruta = os.path.join(DOCS, *m[0].split("/"))
    if not os.path.exists(ruta):
        if BORRADOR:
            return m[0]
        raise SystemExit(f"Falta docs/{m[0]}")
    with open(ruta, "rb") as f:
        return f"{m[0]}?v={hashlib.md5(f.read()).hexdigest()[:8]}"


pagina = re.sub(r"(?:medios|letra)/[\w.-]+\.(?:webp|mp4|jpg|woff2)", con_huella, pagina)
pagina = re.sub(r"manual/search\.js", con_huella, pagina)

with open(os.path.join(DOCS, "index.html"), "w", encoding="utf-8", newline="\n") as f:
    f.write(pagina)
apagados = [k for k, x in bloques.items() if not x]
print(f"Portada de la {v['numero']}: {len(pagina) // 1024} KB, {cuantas} fotos, {len(lista)} versiones"
      + (f"; apagados: {', '.join(apagados)}" if apagados else "") + ("; BORRADOR, no publicar" if BORRADOR else ""))
if not lista_la_descarga:
    print("AVISO: falta el tamano o el SHA-256 de la descarga (portada.json, version): esta portada no se puede publicar todavia")
