# NOTAS v31-hilos (Cramion 3.1: el hilo principal en escenas grandes)

Bloque v31-hilos de la tanda 3.1. Rama `v31-hilos` (desde `main` bb15735), sin
push. Objetivo: PuertoEsmeralda de ~11 FPS a 60 (hilo principal <= 16 ms) o, si
no se llega, la mayor mejora medible sin cambiar la imagen.

**Resultado**: no se llega a 60 FPS. Con el mismo ejecutable y alternando las
pasadas (todo lo nuevo encendido frente a apagado), el frame baja de 84 a 49 ms
(de 12 a 19-20 FPS) en la ronda más limpia (hilos-shot), de 90 a 49 ms en otra
y, con el PC más cargado, de 133 a 81 ms (de 8,5 a 13,5 FPS). Lo que no se
puede apagar (física y RenderSync sin trabajo por objeto quieto) ya había
bajado el frame de 102 a 59 ms, aunque esas dos medidas son de momentos con
distinta carga (lo seguro: el paso de física, de 13,4 a 1,2 ms). La GPU no
limita (5-7 ms con la resolución adaptativa, 13 ms a 1920x1009 fija): todo el
frame es CPU del hilo principal. La imagen no cambia (comparada con `--shot`,
ver «Imagen»).

Escena de medida: la copia `D:/Trabajo/NewProyects/v31-tanda/PuertoEsmeralda`
(30 244 entidades, ~15 800 actores, ~15 100 colliders, ~8 200 lotes del
culling en GPU, sin personajes animados: el contador `Poses evaluadas` es 0).
PC: Ryzen 7 5700X (8 núcleos, 16 hilos: 14 trabajadores del JobSystem) y
RTX 4060 Ti. **Todas las medidas se hicieron con el PC cargado** por las
compilaciones de los otros bloques (4-11 procesos de clang, CPU al 100 %): los
números absolutos bailan de una pasada a otra; las comparaciones que valen son
las de pares alternados con el mismo ejecutable (hilos-5 y hilos-shot).

## Entrada para el CHANGELOG

```markdown
### El hilo principal en escenas con miles de objetos
- **Física**: los pasos solo recorren los cuerpos que se mueven (dinámicos y cinemáticos), no los miles de estáticos. En Play, los colliders que no cambiaron (misma forma, capa y matriz) se descartan en varios hilos antes de sincronizar el resto en el orden de siempre (`physics.ParallelSync`), y la lista de colliders se guarda mientras no cambie la estructura del mundo (antes se juntaba y se ordenaba en cada frame).
- **RenderSync**: los componentes de cada actor se leen de sus pools (antes, una búsqueda del pool por consulta, una docena por objeto y frame) y el estado de animación de cada entidad va por un índice en vez de una tabla hash. Los actores sin esqueleto, tela ni root motion (props, edificios) pasan a la lista del render en varios hilos (`anim.ParallelActors`); los demás siguen en serie y en su orden. Las ondas del agua guardan su lista de candidatos y descartan en paralelo lo que está lejos de la cámara.
- **Render**: la lista de actores (`updateActors`) se hace por tramos de 256 en varios hilos y se junta en orden (los lotes salen como antes); un lote del culling en GPU cuya caja cae entera fuera de la vista ni se graba (la GPU no dibujaría ninguno de sus clusters); los huesos del frame anterior, la subida de los huesos y los registros de lightmap por dibujo se reparten entre los hilos (`jobs.RenderParallel`).
- **Insights**: zonas nuevas dentro del render (`Lista de actores` con sus pasos, `Huesos del frame anterior`, `Huesos a la GPU`, `Registros por dibujo`, `Lotes y clusteres`, `Esperar a la GPU (fence)`, `Grabar comandos` con una zona por pase y `Presentar (presentKHR)`), de la física (`Comprobar colliders (hilos)`, `Antes del paso`, `Jolt (Update)`, `Despues del paso`, `Escribir transforms (fisica)`), de RenderSync (`Indice de actores`, `Olvidar animadores`) y de las ondas; contadores `Actores en paralelo` y `Actores movidos (en serie)`.
- **Player**: `--cvar nombre=valor` (se puede repetir; no se guarda), `--profile archivo.crtrace`, `--profile-frames n` y `--profile-at s` para medir el juego sin el editor, y `--shot archivo.png` con `--shot-at s` para guardar lo que ve la cámara del juego (el mismo dibujado, a una Render Texture) y comparar la imagen. `CramionCore/tools/crtrace_arbol.py` escribe el árbol de zonas de una captura (media por frame, tiempo propio, máximo y llamadas; con `--hilos`, también los trabajadores).
- Medido con PuertoEsmeralda (30 000 entidades, ~15 800 actores) en un Ryzen 7 5700X y una RTX 4060 Ti, con el PC cargado por otras compilaciones: con todo lo nuevo encendido frente a apagado, en el mismo ejecutable y alternando las pasadas, el frame baja de 84 a 49 ms (de 12 a 19-20 FPS); grabar la geometría, de 13,8 a 0,7 ms; la lista de actores, de 18,8 a 9,9 ms; los colliders, de 8,7 a 3,6 ms. Frente a la 3.0.2, en la misma ronda (pasadas alternadas, misma carga y resolución fija), el hilo principal baja de 96 a 52 ms (de 10 a 19-20 FPS) y la física, de 22 a 5 ms; con solo dos hilos trabajadores, de 99 a 60 ms (de 10 a 17 FPS).

### Arreglos
- **Poses en paralelo** (`anim.ParallelPoses`): los hilos trabajadores nombraban las listas `thread_local` del hilo principal y veían las suyas, vacías (con dos poses aplazadas o más, leían fuera de ellas). Ahora van por referencia.

### Cambios a tener en cuenta
- **Con el PC muy cargado** (compilando a la vez) el reparto entre hilos puede salir peor que en serie: los trabajadores esperan a que el sistema les dé tiempo. Para comparar, `physics.ParallelSync`, `anim.ParallelActors` y `jobs.RenderParallel` a `false` y la variable de entorno `CRAMION_BATCH_FRUSTUM=0` apagan el reparto y el descarte de lotes (no todo: lo demás no se apaga y, en serie, la lista de actores cuesta algo más que en la 3.0.2).
- **Falta probar**: Android (menos núcleos), el editor con las vistas de Escena y de Juego a la vez, VR y una escena con muchos personajes animados.
```

## Commits (rama v31-hilos)

| Commit | Qué |
|---|---|
| 44ed35f | Zonas del perfilador (render, física), `--cvar`/`--profile*` en el player, `crtrace_arbol.py` |
| 36c6bd6 | Física: pasos solo con lo que se mueve, comprobación de colliders en paralelo; RenderSync: pools, índice de estados, ondas |
| 044c112 | Render: lotes fuera de la vista sin grabar; huesos del frame anterior, subida de huesos y registros de lightmap en paralelo |
| f257403 | `CramionHilosTests` (serie frente a paralelo con 0/1/3/8 hilos) |
| 2c91146 | Listas guardadas (colliders, ondas), descarte de ondas en paralelo, `jobs.RenderParallel` |
| 7081459 | Render: la lista de actores por tramos en varios hilos |
| 95a67cb | RenderSync: actores sin esqueleto en paralelo (`anim.ParallelActors`); arreglo de `anim.ParallelPoses`; prueba de RenderSync |
| 1197d9e | Manual (docs-src/pages/insights.html) |
| 3fb994d | Zonas de los pasos de la lista de actores, índice de actores y olvidar animadores |
| 5d77c68 | Player: `--shot` y `--shot-at` (la cámara del juego a un PNG dentro del motor) |
| 6fd69f8 | Manual: `--shot` y `--shot-at` |
| acea3b3 | Player: `--shot` cuenta el tiempo del juego desde que empieza (mismo momento con FPS distintos) |
| 01f0ae5 | `NOTAS-V31-hilos.md` |
| e74a640 | Revisión: zona `Registros por dibujo`, `testFrustumEdges`, aviso de Android del player, comentario de RenderSync |
| (este) | Revisión: sección «Revisión» de estas notas (medidas propias) |

## Archivos tocados

- `CramionCore/src/physics/PhysicsSystem.cpp`: `movingEntries()` (los pasos solo con dinámicos y cinemáticos), `quickUnchanged` + comprobación en paralelo (`physics.ParallelSync`), lista de candidatos guardada en Play (`play_candidates_valid`, clave mundo/estructura/escena/tamaño de los pools).
- `CramionCore/src/ecs/RenderSync.cpp` (**compartido**) y `RenderSync.h`: pools tomados una vez, índice de estados de animación, ondas con lista guardada y descarte en paralelo, `finish_actor` por hueco con los actores sin esqueleto en paralelo (`anim.ParallelActors`), arreglo de `anim.ParallelPoses`, zonas y contadores. Lo nuevo de `RenderSync.h`, al final de la clase.
- `CramionFX/src/vk/VulkanRenderer.cpp` (**compartido**) y `VulkanRenderer.h`: zonas (CR_FX_ZONE), `updateActors` en tres pasos (`ActorListScratch`), huesos del frame anterior y subida de huesos en paralelo, cajas de los lotes (`DrawBatch::bounds`, al final del struct) y descarte de lotes fuera de la vista en `drawGpuClusters`. Lo nuevo del `.h`, al final de la clase. **El diff es grande porque el cuerpo del bucle de `updateActors` pasó a una lambda (`build_chunk`) y se reindentó**: con `git diff -w` son ~530 líneas.
- `CramionFX/src/vk/VulkanRendererLightmaps.cpp`: registros por dibujo en paralelo.
- `CramionFX/include/CramionFX/core/CpuZones.h` y `Parallel.h` (nuevos): ganchos para que CramionFX marque zonas y reparta trabajo sin depender de CramionCore.
- `CramionCore/src/jobs/JobSystem.cpp`: instala el gancho de `Parallel.h` (a través de `jobs.RenderParallel`).
- `CramionCore/src/profiling/Profiler.cpp` y `Profiler.h`: `prof::record` (zona ya medida) e instalación de los ganchos de `CpuZones.h`.
- `CramionEditor/player/PlayerMain.cpp` (**compartido**): `--cvar`, `--profile`, `--profile-frames`, `--profile-at`, `--shot`, `--shot-at` (al final de `DevCli` y del análisis de argumentos; lo que hacen, junto al guardado del perfilador al final del frame).
- `CramionCore/tests/HilosTests.cpp` (nuevo), `CramionCore/CMakeLists.txt` (al final de la lista de pruebas) y `cmake/CramionTests.cmake` (una línea al final).
- `CramionCore/tools/crtrace_arbol.py` (nuevo).
- `docs-src/pages/insights.html`: «Medir el juego desde la línea de comandos» (con `--shot`), «Escenas con miles de objetos» y tres filas en la tabla de optimizaciones. No se regeneró `docs/manual`.

Sin cambios en shaders, en formatos de archivo ni en la API de scripts (no hace falta regenerar el SDK).

## CVars y variables de entorno

| Nombre | Por defecto | Qué hace |
|---|---|---|
| `physics.ParallelSync` | true (guardada) | En Play, con 512 colliders o más, comprobar en varios hilos qué colliders cambiaron antes de sincronizarlos. |
| `jobs.RenderParallel` | true (guardada) | El gancho de `core::parallelFor` de CramionFX: lista de actores, huesos y registros por dibujo en varios hilos. Apagada, todo en el hilo que llama. |
| `anim.ParallelActors` | true (guardada) | Con 512 actores o más, los que no tienen esqueleto, tela ni root motion pasan a la lista en varios hilos. |
| `CRAMION_BATCH_FRUSTUM=0` (entorno) | (encendido) | Apaga el descarte de lotes enteros fuera de la vista (para comparar). |

## API (C++ del motor y herramientas)

- Player: `--cvar nombre=valor` (repetible; no se guarda en `ProjectSettings/CVars.json`; las de trucos no), `--profile <archivo.crtrace>`, `--profile-frames <n>` (1-600, 120 por defecto), `--profile-at <s>` (30 por defecto, desde que aparece la escena), `--shot <archivo.png>` y `--shot-at <s>` (35 por defecto): la cámara del juego con `renderToTexture` + `readRenderTexture`, como la herramienta `screenshot` del MCP.
- `prof::record(name, start, end)` (`Profiler.h`): una zona ya medida, hija de la abierta en ese hilo.
- `CramionFX/core/CpuZones.h`: `core::CpuZone`, `CR_FX_ZONE(nombre)`, `core::cpuZoneRecord(...)`, `core::setCpuZoneHooks(...)` (los pone el perfilador de CramionCore).
- `CramionFX/core/Parallel.h`: `core::parallelFor(count, grain, body(begin, end))`, `core::parallelAvailable()`, `core::setParallelForHook(...)` (lo pone el JobSystem; sin gancho, en serie).
- `CramionCore/tools/crtrace_arbol.py captura.crtrace [--min 0.1] [--hilos] [--frames N] [--profundidad N]`.
- Contadores nuevos de Insights: `Actores en paralelo`, `Actores movidos (en serie)`, `Ondas: objetos cerca`.

## Medidas

Hilo principal, media por frame en ms (120 frames a los 25-30 s de juego), FPS y
GPU de las líneas `[Rendimiento]` del registro. Capturas y salidas en
`D:/Trabajo/NewProyects/v31-tanda/informes/hilos-*.crtrace|txt|png`.

### La ronda más limpia (hilos-shot: 3 procesos de clang durante toda la ronda)

Mismo ejecutable (5d77c68), pasadas alternadas (a1, b1, a2, b2), con la
resolución interna fija a 1920x1009 (ini de gráficos de la instancia 7 con
`adaptive=0` durante la ronda, borrado al terminar: la GPU no baja la
resolución y la imagen se puede comparar). **A** = por defecto; **B** = lo nuevo que se puede
apagar, apagado (`jobs.RenderParallel`, `physics.ParallelSync` y
`anim.ParallelActors` a `false`, `CRAMION_BATCH_FRUSTUM=0`). Lo que no se puede
apagar (física sin estáticos, pools de RenderSync, listas guardadas, ondas) va
en las dos.

| Zona (ms) | B1 | B2 | **A1** | **A2** |
|---|---|---|---|---|
| Frame (media) | 83.7 | 83.5 | **50.0** | **47.5** |
| Frame (p50) | 83.7 | 84.7 | 49.6 | 46.0 |
| FPS | 12.0 | 12.2 | **19.0** | **20.0** |
| GPU (1920x1009 fija) | 13.9 | 13.9 | 13.1 | 13.1 |
| Render (CPU) | 49.0 | 48.9 | 24.0 | 22.9 |
| · Lista de actores | 18.8 | 18.7 | 10.0 | 9.8 |
| ·· Lista: tramos (hilos) | 13.2 | 13.2 | 4.6 | 4.5 |
| ·· Lista: juntar | 3.0 | 3.1 | 3.0 | 3.1 |
| ·· Lista: en orden | 2.5 | 2.5 | 2.4 | 2.2 |
| · Huesos del frame anterior | 4.2 | 4.1 | 3.4 | 2.9 |
| · Huesos a la GPU | 2.8 | 2.8 | 2.2 | 2.0 |
| · Lotes y clusteres | 1.6 | 1.6 | 1.6 | 1.7 |
| · Grabar comandos | 17.9 | 18.0 | 4.6 | 4.5 |
| ·· Geometria + culling | 13.8 | 13.8 | 0.7 | 0.7 |
| ·· Sombras (cascadas) | 1.9 | 1.9 | 2.1 | 2.1 |
| RenderSync | 17.8 | 17.5 | 14.8 | 13.8 |
| · Recorrer entidades | 5.6 | 5.6 | 5.5 | 5.5 |
| · Esqueletos y actores | 5.9 | 5.8 | 3.2 | 2.9 |
| · Indice de actores | 1.6 | 1.6 | 1.3 | 1.2 |
| · Olvidar animadores | 1.0 | 0.8 | 1.0 | 0.6 |
| · Ondas | 1.1 | 1.1 | 0.9 | 0.7 |
| · Luces y ambiente | 1.1 | 1.1 | 1.3 | 1.3 |
| Física | 10.3 | 10.3 | 4.9 | 4.7 |
| · Colliders (sync) | 8.7 | 8.6 | 3.7 | 3.5 |
| · Paso de física | 1.5 | 1.6 | 1.2 | 1.2 |
| Scripts C++ | 1.4 | 1.5 | 1.1 | 1.1 |

Con lo nuevo encendido, el frame baja de ~84 a ~49 ms (-42 %; de 12 a 19-20
FPS). Lo que más se nota: grabar la geometría (13,8 -> 0,7 ms: los lotes fuera
de la vista ya no se graban), los tramos de la lista de actores (13,2 -> 4,6 ms
en 14 trabajadores), los colliders (8,7 -> 3,6 ms) y los actores sin esqueleto
(5,8 -> 3,0 ms). Contadores en A: `Actores en paralelo` ~15 230 por frame,
`Actores movidos (en serie)` ~640, `Ondas: objetos cerca` ~195. `Indice de
actores` y `Olvidar animadores` salen en 2 de cada 5 frames (entran y salen
entidades: coches, gente) y cuestan ~2,5-3 ms cuando salen.

### Rondas anteriores (con más carga y la resolución adaptativa)

- **hilos-1**: base (44ed35f, solo zonas: como `main`). PC cargado.
- **hilos-2**: 36c6bd6 (física y RenderSync sin trabajo por objeto quieto). Carga moderada.
- **hilos-4a**: 2c91146 (+ lotes fuera de la vista, huesos en paralelo, listas guardadas). Muy cargado (7 clang, CPU al 100 %).
- **hilos-5a/5b**: 95a67cb, mismo ejecutable, pasadas alternadas a1-b1-a2-b2. **a** = por defecto; **b** = lo nuevo apagado (`--cvar jobs.RenderParallel=false --cvar physics.ParallelSync=false --cvar anim.ParallelActors=false`, `CRAMION_BATCH_FRUSTUM=0`). El par 2, con más carga (11 clang al empezar b2).

| Zona (ms) | hilos-1 | hilos-2 | hilos-4a | **5b1** | **5a1** | **5b2** | **5a2** |
|---|---|---|---|---|---|---|---|
| Frame (media) | 102.3 | 59.4 | 100.3 | 90.0 | **49.1** | 133.4 | **80.6** |
| Frame (p50) | 98.3 | 59.9 | 94.5 | 85.4 | 49.6 | 104.6 | 71.8 |
| FPS | 9.2 | 16.2 | 9.0 | 12.5 | **18.2** | 8.5 | **13.5** |
| GPU | 7.6 | 6.5 | 7.9 | 6.5 | 5.9 | 6.8 | 5.5 |
| Render (CPU) | 42.1 | 34.2 | 54.7 | 51.3 | 25.1 | 66.0 | 41.1 |
| · Lista de actores | 12.8 | 10.1 | 22.0 | 19.1 | 8.7 | 22.6 | 12.2 |
| · Huesos del frame anterior | 3.7 | 3.0 | 8.0 | 4.7 | 2.8 | 4.2 | 6.7 |
| · Huesos a la GPU | 2.9 | 2.4 | 5.0 | 2.9 | 1.9 | 4.8 | 3.9 |
| · Grabar comandos | 17.8 | 14.9 | 13.6 | 19.5 | 7.8 | 27.2 | 13.0 |
| ·· Geometria + culling | 12.9 | 11.2 | 7.0 | 14.3 | 3.7 | 20.5 | 7.2 |
| ·· Sombras (cascadas) | 2.5 | 2.0 | 3.9 | 3.0 | 2.3 | 3.8 | 3.5 |
| RenderSync | 25.6 | 15.3 | 24.9 | 18.6 | 13.5 | 31.2 | 19.7 |
| · Recorrer entidades | 10.2 | 4.5 | 6.6 | 5.8 | 5.0 | 10.7 | 6.0 |
| · Esqueletos y actores | 7.2 | 4.9 | 8.6 | 6.3 | 2.8 | 9.7 | 5.6 |
| · Ondas | 3.4 | 2.3 | 3.5 | 1.5 | 1.3 | 3.9 | 2.8 |
| Física | 23.6 | 4.3 | 9.3 | 12.1 | 4.6 | 15.9 | 7.4 |
| · Colliders (sync) | 9.6 | 3.1 | 7.2 | 10.1 | 3.3 | 13.6 | 5.7 |
| · Paso de física | 13.4 | 1.2 | 2.1 | 2.0 | 1.3 | 2.3 | 1.7 |
| Scripts C++ | 1.6 | 1.0 | 1.9 | 1.7 | 1.1 | 2.0 | 1.9 |

Lectura:
- **Lo que se puede apagar** (pares alternados): el frame baja un 40-45 % (90 -> 49 ms y 133 -> 81 ms). Por zonas, en el par 1: lista de actores 19,1 -> 8,7; geometría + culling 14,3 -> 3,7 (lotes sin grabar); colliders 10,1 -> 3,3; esqueletos y actores 6,3 -> 2,8; huesos 7,6 -> 4,7.
- **Lo que no se puede apagar** (hilos-1 -> hilos-2, con cargas distintas): el paso de física 13,4 -> 1,2 ms (ya no recorre los ~15 000 estáticos: esto no depende de la carga) y recorrer entidades 10,2 -> 4,5 ms.
- En 5a, `Actores en paralelo` ~15 240 por frame y `Actores movidos (en serie)` ~615 (lo que se mueve cada frame: su matriz se calcula en serie).
- La GPU no limita (5-7 ms con el presupuesto adaptativo bajando la resolución interna a ~77-87 %).
- **Con el PC tranquilo no se pudo medir**: durante todo el bloque hubo de 4 a 12 procesos de clang de otros bloques (y un proceso `xmrig`), la CPU al 100 % y, al final, la memoria virtual casi agotada (la compilación del editor falló tres veces por `LLVM ERROR: out of memory` antes de pasar con `-j3`). Bajo carga, lo repartido entre hilos sale peor de lo que daría con el PC libre (los trabajadores esperan turno), así que la mejora real debería ser mayor.

## Imagen (lo nuevo encendido frente a apagado)

`captura.ps1` no sirve para el juego: PrintWindow devuelve `ok` pero la ventana
de Vulkan sale **en blanco** en el escritorio oculto (las 45 capturas de
`hilos-cap-a|b`; la del banner de arranque, que es GDI, sí sale). Por eso el
player tiene ahora `--shot archivo.png` / `--shot-at s`: dibuja la cámara del
juego con el mismo `drawFrame` a una Render Texture (como la herramienta
`screenshot` del MCP) y la guarda, contando el tiempo del juego desde que
empieza (con FPS distintos, el mismo momento).

Ronda `hilos-shot2` (acea3b3, resolución fija 1920x1009, pasadas a1, b1, a2, b2
como en la ronda limpia, imagen a los 35 s de juego). Diferencia por píxel (el
canal que más cambia, 0-255):

| Par | Media | > 16 | > 48 | Peor baldosa 32x32 |
|---|---|---|---|---|
| a1 / a2 (ruido: mismo ajuste) | 2.80 | 3.15 % | 0.90 % | 44.7 |
| b1 / b2 (ruido: mismo ajuste) | 1.93 | 1.74 % | 0.35 % | 46.6 |
| a1 / b1 | 2.03 | 2.10 % | 0.64 % | 31.2 |
| a1 / b2 | 2.21 | 2.09 % | 0.57 % | 46.6 |
| a2 / b1 | 2.87 | 3.07 % | 0.95 % | 53.3 |
| a2 / b2 | 3.34 | 3.85 % | 1.25 % | 58.1 |

Lo de A frente a B está dentro de lo que cambia entre dos pasadas iguales.
Mirando las diferencias (x4, `informes/hilos-shot2-dif/`): solo bordes (el
balanceo del objeto en la mano y de la cámara, el jitter del TAA) y la gente y
los coches que se mueven a lo lejos; ningún objeto que falte o sobre, tampoco
en los bordes de la pantalla (el contenedor a la izquierda y el muro a la
derecha, donde actuaría el descarte de lotes). La primera ronda (`hilos-shot`,
contando segundos reales desde que se ve) no servía para comparar: la cámara y
el objeto de la mano estaban en otro momento en cada pasada (también entre dos
A), de ahí el arreglo de `--shot-at`.

## Pruebas

Nueva: **`CramionHilosTests`** (etiqueta `rapidos`; consola, sin GPU), registrada
en `cmake/CramionTests.cmake`. Lo repartido entre hilos tiene que dar
exactamente lo mismo que en serie, con 0, 1, 3 y 8 hilos (`jobs::setWorkerCount`):

- `core::parallelFor` de CramionFX con el gancho del JobSystem: cada índice una vez y el mismo resultado (0 a 100 000 elementos, grano 1 a 4096).
- Zonas de CramionFX (`CR_FX_ZONE`, `cpuZoneRecord`) en Insights.
- Lotes fuera de la vista: `core::Frustum` con 1 cm de margen frente a `inFrustum` de `cull.comp` copiado tal cual: 10 912 lotes descartados, ninguno con un cluster que la GPU dibujaría.
- Física (`physics.ParallelSync`): 300 props de 3 piezas, dinámicos, cinemáticos y un personaje; 70 frames con cambios sin aviso (tamaño, trigger, activo, borrar y crear, padre que se mueve, capa, centro, quitar el componente). Mismos cuerpos, posiciones, rayos y `overlapSphere` que en serie, frame a frame.
- RenderSync (`anim.ParallelActors`): 1500 props con los modelos integrados (sin GPU: `VulkanRenderer` sin inicializar, como `CramionRamCrashTests`), 18 frames con cambios (el padre se mueve y gira, tintes, se esconden y vuelven, se borran y entran otros, otro modelo, otra escala, otro padre). La misma lista de actores campo a campo (matriz, esfera, tinte, capas, huesos, formas, lightmap, entidad) que en serie, pasando por los dos caminos (en paralelo y movidos en serie, según los contadores).

Comprobado que las pruebas fallan cuando deben: sin la comparación de firma de `quickUnchanged`, la de física falla con todos los hilos («distinto: rayos en el frame 10»); y la de RenderSync se caía (violación de acceso) mientras el reparto nombraba desde los trabajadores las listas `thread_local` del hilo principal (el mismo fallo que tenía `anim.ParallelPoses`; ese camino no lo cubre ninguna prueba: no hay personajes animados en las pruebas de consola).

Resultados (con `bajo.sh`, de una en una):

| Suite | Resultado |
|---|---|
| `CramionHilosTests` (nueva) | 27 comprobaciones, 0 fallos (la de RenderSync: 1500 actores en paralelo y 1484 movidos en serie a lo largo de las 18 pasadas) |
| `CramionCoreTests` | 105 / 0 fallos |
| `CramionPhysicsTests` | 185 / 0 |
| `CramionAnimationTests` | 255 / 0 |
| `CramionOptimizationTests` | 45 / 0 |
| `CramionRenderLayersTests` | 121 / 0 |
| `CramionMaterialTests` | 45 / 0 |
| `CramionWaterTests` | 32 / 0 |
| `CramionReflectionProbeTests` | 143 / 0 |
| `CramionTransparentTests` | 38 / 0 |
| `CramionFeatures21Tests` | 243 de 243 |
| `CramionWorldPartitionTests` | 113 de 113 |
| `CramionSceneLoadTests` | 43 / 43 |
| `CramionRamCrashTests` | TODO OK |

`CramionEditor` compila y enlaza (con `-j3`: con `-j5` las compilaciones de los
otros bloques agotaban la memoria virtual y clang se caía con `LLVM ERROR: out
of memory`, sin errores de código). Sin cambios en shaders (no hace falta
`CramionShaderTests`).


## Pendiente (y por qué)

- **60 FPS en PuertoEsmeralda**: no se llega (~49 ms con todo encendido). Lo que queda en el hilo principal (ronda limpia, A, ms): la lista de actores del render (~9,9: tramos en hilos 4,5, `Lista: juntar` 3,1 y `Lista: en orden` 2,3, estas dos en serie), recorrer entidades de RenderSync (5,5), grabar comandos (4,5: sombras 2,1), huesos (~5 entre los dos, ya repartidos), los actores sin esqueleto (~3), colliders (sync) (3,6, de ellos 2,6 en serie: el bucle que borra lo no visto recorre los ~15 000 `entries` de un `unordered_map`), el índice de actores y olvidar animadores (~2,5-3 cuando entran o salen entidades, 2 de cada 5 frames), luces y ambiente (1,3), agua (1,1 propio), scripts (1,1) y ~4 sin zona. **Para llegar a 16 ms no basta con repartir**: cada frame se rehace la lista entera de ~15 800 actores (RenderSync -> escena -> lista del render -> lotes) aunque el 96 % no cambia. El paso grande sería una lista persistente que solo toque lo que cambió (actores marcados por el transform, el material o la visibilidad), un cambio de arquitectura para la 3.2. Pasos más pequeños, por orden de ganancia:
  - **Recorrer entidades en paralelo**: `visit_actor` resuelve modelos y variantes (toca la escena) y llena las listas en orden; habría que partirlo en una pasada de solo lectura en paralelo y otra en serie para lo que resuelve. Es el mayor trozo en serie que queda y el más delicado.
  - **`Lista: juntar` y `Lista: en orden`** (~5,4 ms en serie): juntar los tramos copiando en paralelo a posiciones ya calculadas (prefijos) y sacar del paso en orden lo que no depende del orden.
  - **Índice de actores**: rehacerlo solo para las entidades que entran o salen en vez de entero.
  - **Grabar comandos en paralelo** (command buffers secundarios por pase o por tramo de lotes): las sombras, ~2 ms.
  - **Física**: llevar la cuenta de lo visto para no recorrer `entries` cuando no falta nada (hay que auditar qué borra entradas durante la sincronización).
  - **Los ~640 actores que se mueven cada frame** se terminan en serie (su matriz por calcular escribe en la caché de sus padres): calcular antes sus matrices en serie (barato) y terminarlos en paralelo.
- **Medir con el PC tranquilo**: no se pudo en todo el bloque; la ronda más limpia (hilos-shot) tuvo 3 procesos de clang de otros bloques todo el tiempo.
- **Android, el editor (vista de Escena), VR y escenas con personajes animados**: sin probar (ver abajo).

## Riesgos

- **Fusión**: `VulkanRenderer.cpp` (`updateActors`) y `RenderSync.cpp` (`syncActors`) son compartidos y el diff es grande (el bucle de `updateActors` reindentado dentro de `build_chunk`). Otro bloque que toque esos bucles chocará; con `git diff -w` se ve el cambio real.
- **Descarte de lotes**: replica el `inFrustum` de `cull.comp` con `current_jittered_view_projection_` (la que lee el shader como `camera.view_projection`). `drawGpuClusters` solo se usa en la geometría (fases 0 y 1) y en el alambre, con la cámara de esa vista; las sondas y los ojos de VR llaman a `updateUniforms` antes. Si un pase nuevo dibujara lotes con otra cámara sin pasar por ahí, se perderían lotes: `CRAMION_BATCH_FRUSTUM=0` lo descarta como causa.
- **Listas guardadas** (colliders en Play, candidatos de las ondas): se rehacen si cambia el mundo, su `structureVersion`, la generación de la escena o el número de componentes de los pools. Algo que cambie un collider de entidad sin ninguna de esas cuatro cosas no se vería hasta el siguiente cambio de estructura.
- **Actores en paralelo**: `finish_actor` con `in_parallel` solo puede tocar lo de su actor. Lo que se añada ahí para los actores sin esqueleto tiene que ser de su hueco o ir a la pasada en serie de después (como `assignLightmap`, `procedural_` y `physbones_`).
- **`thread_local` y lambdas**: una lambda que corre en un trabajador y nombra una variable `thread_local` ve la del trabajador (vacía). Las listas de `syncActors` van ahora por referencia; cuidado al añadir otras.
- **Con el PC muy cargado**, lo repartido entre hilos puede ir peor que en serie; las CVars de arriba lo apagan.
- **Orden de los actores en `applyDriveSockets`**: los actores en paralelo se terminan después de los que van en serie (antes, en su orden). Uno que cuelga de un socket movido por un personaje que va *detrás* en la jerarquía (raro: lo normal es colgar del propio personaje) sale ya con la matriz nueva en vez de corregido después; la imagen es la misma.

## Qué probar a mano

- **GPU / imagen**: comparado en el player con `--shot` desde una cámara (ver «Imagen»). Falta mirarlo moviéndose: PuertoEsmeralda en Play o exportado, con todo encendido y con `physics.ParallelSync`, `anim.ParallelActors` y `jobs.RenderParallel` a `false` y `CRAMION_BATCH_FRUSTUM=0`: sin objetos que falten en los bordes de la pantalla ni al girar rápido la cámara (descarte de lotes), con sombras de lo que queda fuera de la vista, y en otras escenas (interiores, terreno, follaje).
- **Editor**: vistas de Escena y de Juego a la vez (cada una con su cámara y su lista de actores), selección y contorno de objetos con hijos, Play/Stop varias veces, Insights con las zonas y contadores nuevos.
- **Personajes animados**: una escena con varios personajes con Animator (Horizonz, el ejemplo de animación): poses en paralelo (el arreglo de `thread_local`), sockets, IK, ragdoll y telas, que siguen en serie.
- **Android** (menos núcleos: el JobSystem tiene menos trabajadores y con 0 todo va en serie): una escena grande, que no vaya peor que la 3.0.2.
- **VR**: los dos ojos (el descarte de lotes usa la cámara de cada ojo).

## Revisión (revisor independiente)

Revisado `git diff bb15735...v31-hilos` entero (hasta 01f0ae5), con el foco en carreras y orden entre hilos, resultados que dependan del número de hilos, compatibilidad, coste cuando no se usa, Android y medidas. Repetidas las medidas de PuertoEsmeralda con la 3.0.2 (`Cramion-v3-integra/build-rm/CramionPlayer.exe`) y con el player de la rama, en la misma ronda.

### Comprobado (sin cambios)

- **Física**: `movingEntries()` se marca como sucia en todas las altas, bajas y cambios de `entries`; `quickUnchanged` decide lo mismo que el camino «solo visto» de `syncCandidate` (misma firma); la comprobación en paralelo corre sin la sincronización incremental de edición (en Play, o editando con ella apagada), con 512 colliders o más y `physics.ParallelSync`, y cada hilo escribe solo su hueco; la lista guardada se rehace con su clave (mundo, `structureVersion`, generación de la escena, tamaño de los pools) y se olvida en `stop()`.
- **RenderSync (`syncActors`)**: la clasificación deja en serie tela, cuerpos blandos, inerciales, esqueletos, root motion y lo que no tiene Transform; el modo 2 usa la misma condición que `finish_actor` (mismo modelo y `actor_rest_`), así que la pose de reposo se pide en serie; `finish_actor` en paralelo solo escribe su hueco y lo de su entidad (sin registro); lo que cambió de transform durante el reparto vuelve a la pasada en serie (modo 3); `procedural_`, `physbones_` y `assignLightmap` siguen después, en serie. El arreglo de `anim.ParallelPoses` (las listas por referencia) es correcto.
- **Render (`updateActors`)**: el paso en orden hace todo lo que depende de los actores de antes (cursor del frame anterior y su tabla, formas de mezcla, píxeles por modelo); `build_chunk` solo escribe su hueco de `actor_draws_`/`actor_motion_` y las listas de su tramo (ningún otro miembro, revisado con grep) y lo que llama es `const`; al juntar, las copias van a rangos disjuntos y los clusteres pasan a sus lotes en serie y en el mismo orden. La subida de huesos por trozos y `writeLightmapRecords` escriben rangos disjuntos. `ActorListScratch` es del renderer: las vistas de Escena y de Juego del editor lo usan una detrás de otra, nunca a la vez.
- **Descarte de lotes**: `cull.comp` recorre todos los clusteres en las dos fases y solo escribe `visible[]` de los que emite, así que un lote sin grabar no deja `visible[]` viejo (solo se ahorran dibujos con cuenta 0). Todos los que graban la geometría llaman antes a `updateUniforms` con su cámara (frame principal, `captureProbeFace`, `bakeReflectionCube`, `camera_override_` de Render Textures y segunda vista, VR por ojo). Un plano degenerado no descarta nada (`core::Frustum` normaliza con 0).
- **Sin command buffers secundarios** (grabar en paralelo sigue pendiente). El gancho de `Parallel.h` (con `jobs.RenderParallel`), `prof::record` y los ganchos de `CpuZones.h` están bien; una zona sin perfilador es una lectura atómica. En el player, `DevCli` está fuera del `#if` de escritorio (Android compila) y `--cvar` solo existe en escritorio.

### Arreglado en la revisión (e74a640)

- **Zona `Huesos a la GPU`**: estaba abierta hasta el final de `updateActors` y contaba también `writeLightmapRecords` y `writeMorphFrame`. Ahora esos dos van en su zona, `Registros por dibujo` (también en `insights.html`). Con el player recompilado (A3): huesos 0,8 ms y registros 1,1 ms. **Las cifras de `Huesos a la GPU` de las tablas de arriba (y de las mías, salvo A3) incluyen los registros por dibujo.**
- **`testFrustumEdges`** (`CramionHilosTests`): la prueba de los planos pone cajas al azar en ±300 m, casi nunca pegadas a un plano, así que no probaba el margen de 1 cm. La nueva pega cajas por fuera a cada uno de los seis planos (de 0 a 2 cm), con la cámara hasta a 4 km del origen, near de 0,01 a 0,5 y plano lejano hasta 5 km: 0 mal en 90 vistas (5386 cajas en el plano que menos; 11 425 descartadas). `inFrustum` da por visible hasta 0,62 mm fuera, así que el margen tiene unas 16 veces lo que hace falta. Con el margen a 0, la prueba falla (77 cajas mal en las 90 vistas): comprobado y devuelto a 1 cm.
- **Android**: `profile_seconds` y `shot_seconds` del player, solo fuera de Android (allí no se usan: aviso de variable sin uso).
- **Comentario** de `actor_entities_` en `syncActors`: decía que `applyDriveSockets` salta los huecos nulos (no los lee); los saltan `updateSockets` y `entityForActor`.

### Medidas propias

PuertoEsmeralda (la copia de `v31-tanda`), escritorio oculto, `--mute`, resolución interna fija a 1920x1009 (ini de la instancia 7 con `adaptive=0`, borrado al terminar), 125 s por pasada. Durante toda la ronda, 4-5 procesos de clang/ninja de otros bloques y 5,8-7,9 GB de memoria virtual libre. FPS, CPU del hilo principal, p50/p95 y GPU: mediana de las líneas `[Rendimiento]` desde 20 s después de «Escena lista» (10-18 líneas). Zonas: de la 3.0.2, su línea `[Rendimiento]` (no tiene zonas dentro del render ni de la física: son el total); de la rama, la captura de 120 frames a los 30 s (`--profile`). Pasadas en este orden, de 21:59 a 22:14: 3.0.2 (1), A1, B1, B2, A2, 3.0.2 (2). A y B como en la ronda limpia (B: `jobs.RenderParallel`, `physics.ParallelSync` y `anim.ParallelActors` a `false` y `CRAMION_BATCH_FRUSTUM=0`), con el player de 01f0ae5. Salidas en `informes/hilos-rev-*.txt|crtrace|png`.

| | 3.0.2 (1) | 3.0.2 (2) | B1 | B2 | **A1** | **A2** |
|---|---|---|---|---|---|---|
| FPS | 10 | 10 | 12 | 12 | **20** | **19** |
| CPU del hilo principal (ms) | 96.9 | 96.2 | 83.8 | 82.7 | **51.1** | **52.5** |
| Frame p50 / p95 | 98.4 / 144.3 | 95.0 / 114.6 | 84.1 / 96.6 | 83.1 / 96.0 | 51.9 / 66.1 | 51.9 / 66.7 |
| GPU (1920x1009 fija) | 14.0 | 14.2 | 14.1 | 14.1 | 13.4 | 13.4 |
| Render (CPU) | 45.5 | 43.2 | 50.2 | 50.0 | 24.2 | 25.3 |
| · Lista de actores | - | - | 19.2 | 19.2 | 10.2 | 10.1 |
| · Grabar comandos (de ello, geometría) | - | - | 18.7 (14.3) | 18.5 (13.9) | 4.8 (0.8) | 5.1 (0.8) |
| Física | 22.4 | 21.3 | 10.3 | 10.3 | 5.0 | 4.8 |
| · Colliders (sync) | - | - | 8.6 | 8.7 | 3.7 | 3.5 |
| Recorrer entidades | 10.1 | 9.7 | 5.7 | 5.7 | 5.7 | 5.6 |
| Esqueletos y actores | 7.6 | 7.0 | 5.9 | 5.9 | 3.0 | 3.0 |
| Ondas | 3.7 | 3.3 | 1.1 | 1.1 | 0.9 | 0.9 |
| Luces y ambiente | 1.3 | 1.2 | 1.2 | 1.2 | 1.3 | 1.3 |
| Scripts C++ | 1.7 | 1.6 | 1.7 | 1.5 | 1.3 | 1.1 |

Con dos trabajadores del JobSystem (`CRAMION_JOB_THREADS=2`, como un móvil de pocos núcleos; la variable la leen las dos versiones), justo después y con la misma carga:

| | 3.0.2 | A |
|---|---|---|
| FPS | 10 | 17 |
| CPU del hilo principal (ms) | 98.7 | 60.0 |
| Frame p50 / p95 | 98.0 / 116.6 | 58.1 / 73.4 |
| Render (CPU) | 43.9 | 26.6 (`Lista: tramos (hilos)` 7.8; con 14 trabajadores, 4.7) |
| Física | 22.6 | 6.1 (`Comprobar colliders (hilos)` 2.2; con 14, 1.1) |

Y una pasada A con el player recompilado (A3, e74a640, a las 22:28, con un solo proceso de clang: no se compara con A1/A2): arranca y juega bien: 21 FPS, CPU 47,8 ms, un tirón.

Lectura:
- **Frente a la 3.0.2**, con la misma carga y alternando: el hilo principal baja de ~96,5 a ~52 ms (-46 %; de 10 a 19-20 FPS) y el p95, de 115-144 a 66 ms. La GPU no limita (13,4-14,2 ms a 1920x1009). Solo lo que no se puede apagar (B) ya baja a ~83 ms: física de 22 a 10, recorrer entidades de 10 a 5,7, ondas de 3,5 a 1,1.
- **A frente a B** reproduce la ronda limpia del implementador (allí de 84 a 49 ms; aquí de 83,3 a 51,8).
- **Con dos trabajadores** la rama sigue ganando de largo (de 98,7 a 60,0 ms): el descarte de lotes y lo de física y RenderSync no dependen de los hilos; lo repartido tarda más (tramos 7,8 ms, colliders 2,2), pero sale a cuenta.
- **En serie, el render cuesta más que en la 3.0.2**: B tiene `Render (CPU)` 50 ms frente a 43-45,5 de la 3.0.2 en la misma ronda, con la geometría igual (B graba todos los lotes, como la 3.0.2). Lo nuevo que no se apaga dentro del render (la lista en tres pasos con sus registros intermedios y copias, las cajas de los lotes, las zonas) cuesta ~5-7 ms más que el bucle de antes cuando no hay reparto. Con dos trabajadores ya sale a cuenta (26,6 ms frente a 43,9), así que pesa sobre todo con `jobs.RenderParallel=false` o `CRAMION_JOB_THREADS=0` (con un solo trabajador no se midió); apagar las CVars no devuelve exactamente lo de la 3.0.2.
- **Tirones**: A1 tuvo un frame de 1,2 s en `Jolt (Update)` a los ~41 s, a la vez que una lectura de disco de 1,37 s de un modelo (`Veh_muscle_Rueda`): el PC sin memoria por las compilaciones, no la rama (A2, B1, B2 y las dos de dos trabajadores, ninguno; A3, uno; la 3.0.2 (1), 6). Esa misma 3.0.2 (1) cargó la escena en 55,6 s (las demás, 13-18 s): por eso tiene solo 10 líneas y el p95 alto.

### Imagen (mis capturas, `--shot` a los 35 s de juego)

| Par | Media | > 16 | > 48 | Peor baldosa 32x32 |
|---|---|---|---|---|
| A1 / A2 (mismo ajuste) | 1.35 | 0.58 % | 0.21 % | 55.1 |
| B1 / B2 (mismo ajuste) | 12.43 | 9.87 % | 6.78 % | 165.7 |
| A1 / B1 | 4.96 | 6.49 % | 2.37 % | 77.9 |
| A2 / B1 | 5.12 | 6.70 % | 2.55 % | 77.9 |
| A1 / B2 | 12.14 | 9.35 % | 6.54 % | 165.5 |
| A2 / B2 | 12.06 | 9.44 % | 6.65 % | 165.7 |
| A1 / A3 (recompilado) | 3.76 | 3.79 % | 1.62 % | 148.3 |

Mirando las imágenes: B2 tiene dos personas más que B1 (un marinero junto al contenedor y un trabajador que viene hacia la cámara) con sus sombras; es el estado del juego (la gente sale distinta en cada pasada), no el render, y es casi toda la diferencia de B2. Entre A y B1 cambian el objeto cercano de abajo a la izquierda (el mismo, ~50 px desplazado: otro momento de su balanceo, seguramente porque con frames de 84 ms el segundo 35 cae en otro punto que con 50) y los bordes de todo (jitter del TAA). En las franjas de los bordes de la pantalla, donde actúa el descarte de lotes: a la derecha (el muro), media 3,3 y > 48 un 0,06 %; arriba, 1,1; la de la izquierda la domina el objeto cercano. A3 tiene otras dos personas y una forma beige desenfocada en el borde izquierdo (x 0-150, y 476-520, más cerca que el contenedor) que no sale en ninguna de las otras ocho capturas a los 35 s (mis cuatro y las cuatro de `hilos-shot2`). No es el descarte de lotes (A1 y A2 tienen el mismo código de render y no la tienen); por la forma y el desenfoque, alguien muy cerca de la cámara, sin confirmar. Ningún objeto fijo falta o sobra en ninguna captura.

### Pruebas (revisión)

Compilados con `compila.sh`: `CramionHilosTests`, `CramionPlayer`, `CramionEditor` (enlaza) y 16 suites: las 13 del bloque y, además, `CramionSceneChangeTests`, `CramionVehicleTests` y `CramionPrefabTests` (la lista guardada de colliders depende de la generación de la escena). Sin cambios en el SDK de los scripts ni en shaders. Con `bajo.sh`, de una en una, todas bien:

| Suite | Resultado |
|---|---|
| `CramionHilosTests` | 30 comprobaciones, 0 fallos (3 nuevas, de `testFrustumEdges`) |
| `CramionCoreTests` | 105 / 0 fallos |
| `CramionPhysicsTests` | 185 / 0 |
| `CramionAnimationTests` | 255 / 0 |
| `CramionOptimizationTests` | 45 / 0 |
| `CramionRenderLayersTests` | 121 / 0 |
| `CramionMaterialTests` | 45 / 0 |
| `CramionWaterTests` | 32 / 0 |
| `CramionReflectionProbeTests` | 143 / 0 |
| `CramionTransparentTests` | 38 / 0 |
| `CramionFeatures21Tests` | 243 de 243 |
| `CramionWorldPartitionTests` | 113 de 113 |
| `CramionSceneLoadTests` | 43 / 43 |
| `CramionRamCrashTests` | TODO OK |
| `CramionSceneChangeTests` | 63 / 0 |
| `CramionVehicleTests` | 8 / 0 |
| `CramionPrefabTests` | 169 / 0 |

### Pendiente y riesgos (revisión)

- **60 FPS**: no se llega (~52 ms en mi ronda; 43-48 ms en A3, con menos carga).
- **Android sin compilar**: la rama no tiene código propio de Android; lo único que vi (las variables sin uso del player) está arreglado, pero no se compiló el objetivo de Android ni se probó en un móvil.
- **Editor**: compila y enlaza; no se abrió (sin ventanas visibles en la tanda). Las vistas de Escena y de Juego, Play/Stop e Insights siguen en «Qué probar a mano».
- **El descarte de lotes depende de adónde mire la cámara**: en la de la escena casi todos los lotes caen fuera (geometría de 14 a 0,8 ms); mirando el puerto entero, la ganancia será menor. Solo se midió esa cámara.
- **En serie** (`jobs.RenderParallel=false` o `CRAMION_JOB_THREADS=0`) el render cuesta ~5-7 ms más que en la 3.0.2 (ver «Lectura»).
- La prueba de física no comprueba que pasó por la comprobación en paralelo (con 900 colliders siempre pasa: son más de 512); que falla sin la firma de `quickUnchanged` lo comprobó el implementador, no lo repetí.
