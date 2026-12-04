# Notas del bloque LUZ, segunda tanda (rama rm2-luz)

Base: `main` dd0e5ca (2.8.0 sin publicar, con la primera tanda `rm-luz`: sondas de reflexion colocadas y GTAO). Esta tanda termina lo que `NOTAS-RM-luz.md` dejo pendiente: el modo compatible (movil), el vidrio y el agua, hornear con el trazado de rayos, el `.crrefl` comprimido, el gizmo, la API de scripts, la consulta por MCP y el manual. Se corto el 18/11 a medias (commit a747712, sin compilar); en la tanda 3.0 se reviso, se corrigio, se compilo y se probo sin GPU. **Nada de lo visual se ha visto en GPU ni en el editor** (ver "Probar a mano").

## Revision del trabajo a medias (a747712)

Estaba bien y se queda: la sonda unica del modo compatible en el binding 18 (en ese modo la sonda de la camara no existe: `probe_enabled_` siempre false, asi que `probes[0].w` es 0 y ese hueco esta libre; la iluminacion compatible tiene 16 de 16 texturas, comprobado con `glslc -E`), el cambio del descriptor tras la espera de la fence de cada hueco y la vuelta al cubo de la camara antes de soltar los cubos sueltos; el binding 12 del set del vidrio (vidrio, agua, liquidos y los `.crshader` transparentes comparten layout); `GpuLights` declarado hasta el final en `glass.frag`/`water.frag` (la prueba `glassLayout` mira los offsets); el horneado con RT (pausa de `rt_enabled_` sin pasar por `setRayTracingEnabled`); el GTAO ligero del modo compatible (mismo pase, misma push constant de 16 bytes, RG16F); el gizmo, la API de scripts y el MCP.

Estaba mal o faltaba, y se arreglo:
- **Lectura del `.crrefl` v2**: la comprobacion "cabe en el archivo" sumaba `posicion + bytes`; un tamano guardado cerca de 2^64 daba la vuelta, pasaba y `resize` reventaba (excepcion sin capturar al abrir la escena). Ahora `stored > file_size || position > file_size - stored`. Prueba nueva.
- **Codec del `.crrefl`**: solo separaba en planos; ahora cada half va como diferencia con el del mismo canal del texel anterior antes de los planos (sin perdida). Mismo numero de codec (1): ningun motor publicado escribio v2.
- **Movil en Baja** (`mobileMain` de `lighting_body.glsl`, la iluminacion minima del movil): no leia las sondas colocadas; ahora si (una lectura mas solo si hay sonda: con `placed_info.x` = 0 no lee nada).
- **Horneado con RT**: con los rayos no se dibuja la oclusion del cielo desde arriba (`skyMapWanted`), asi que el mapa que quedara era de otro sitio y la captura lo habria usado. Se marca como no dibujado (`sky_map_drawn_ = false`): la captura va sin el y al apagar los rayos se vuelve a dibujar (`planSkyMap`).
- **Graphics.bakeReflectionProbes en el Play del editor**: el horneado en memoria se quedaba al salir de Play (las sondas del renderizador ya no eran las del `.crrefl`). Ahora `RendererGraphicsHost::takeReflectionProbesBaked` y, al salir de Play, se vuelven a leer las del `.crrefl` (si no se recarga ya toda la iluminacion).
- **Graphics.bakeReflectionProbes("nombre")**: un argumento que no era entidad horneaba todas; ahora -1 con aviso. El argumento se documenta como `entidad` (con `[entity]` el SDK lo llamaba `arg`).
- **Inspector en el modo compatible**: ensenaba los botones Hornear (que fallaban); ahora dice que se usan (una por frame) y que se hornean en un PC con Vulkan 1.3.
- **NOTAS**: decia que `Api.gen.h` estaba regenerado (no lo estaba), "~5-15 %" de compresion sin medir y las pruebas sin resultado. Reescritas con lo medido.
- **Manual**: no habia nada; pagina nueva y referencia del componente.

## Entrada para el CHANGELOG (estilo de CHANGELOG.md; va con "Sondas de reflexion con caja" y "GTAO" de 2.8.0)

### Sondas de reflexion con caja: movil, vidrio y agua, horneado con rayos, `.crrefl` comprimido, gizmo, API y MCP
- **Modo compatible (Android, Vulkan 1.0)**: las sondas colocadas tambien se usan alli, **una por frame**: la que manda donde esta la camara (la primera que pesa algo en el orden de siempre: prioridad y luego la caja mas pequena) o, si la camara no esta en ninguna caja, la mas cercana (`pickSinglePlacedProbe`). Su cubo va en el hueco de la sonda de la camara (binding 18; en ese modo no hay sonda de la camara), porque la iluminacion compatible ya usa las 16 texturas del minimo de Vulkan y no hay `imageCubeArray`. Con su fundido y su proyeccion de caja, sin mezcla con otra sonda; fuera de su caja, el cielo como antes. Tambien en la iluminacion minima del movil (Baja). Cada horneado es un cubo suelto en la GPU (~1 MB); el descriptor del set del frame solo cambia cuando cambia la sonda (tras la espera de su fence). En el modo compatible no se hornea: se hace en el PC y el `.crrefl` va con el juego.
- **Vidrio y agua** (`glass.frag`, `water.frag`): sus reflejos de respaldo (lo que el SSR no encuentra) usan tambien las sondas colocadas, con la misma mezcla de 2 por pixel y la proyeccion de caja que la iluminacion (`placed_probes.glsl`, compartido con `lighting_body.glsl`). El mismo array de cubos en el binding 12 del set del vidrio. En el modo compatible, sin sondas (como antes).
- **Hornear con el trazado de rayos encendido**: antes se negaba; ahora se hornea por rasterizacion (el trazado se pausa solo durante el horneado, sin pasar por `setRayTracingEnabled`: ni el presupuesto ni las historias se tocan, y vuelve igual al terminar; la oclusion del cielo desde arriba no se usa en la captura).
- **`.crrefl` comprimido** (version 2): por cubo, codec y bytes guardados; codec 1 = la diferencia de cada half con el del mismo canal del texel anterior, en dos planos de bytes (bajos y altos) y zstd, sin perdida. En las pruebas (128 px, 6 mips, ~1 MB por cubo sin comprimir): 2 cubos de degradados suaves, el 0,5 % de lo que ocupaban (10 KB de 2 MB); uno con ruido de +-8 % por canal en el mip 0 (texturas), el 48,1 % (0,5 MB). Un cubo que comprimido no ocupa menos se guarda tal cual (codec 0). Se siguen leyendo los `.crrefl` v1 ya guardados y al volver a hornear salen en v2. Sin BC6H: no hay codificador en el motor, en el movil no hay BC y el cubo se sube una vez al abrir la escena (lo que se gana es disco y paquete, no VRAM).
- **Gizmo de la caja** en la vista Escena (la seleccionada siempre; las demas con el boton Gizmos, como los volumenes de post-proceso): la caja de influencia y, por dentro, donde acaba el fundido. Azul claro si esta horneada, **naranja si se movio desde el horneado** (mas de 5 cm; con una linea hasta donde se horneo), gris sin hornear.
- **API de scripts**: `Graphics.bakeReflectionProbes([entidad])` hornea en memoria (sin `.crrefl`; p. ej. al cambiar la hora del dia o al abrir una puerta) y devuelve cuantas horneo (-1 si no pudo: sin host, entidad sin Reflection Probe, argumento que no es entidad, modo compatible, ningun frame dibujado); `Graphics.reflectionProbes()` da cada sonda `{entity, active, position, size, priority, intensity, baked, stale, moved}`. Espera a la GPU (decenas de ms por sonda): para momentos puntuales. En el Play del editor, al salir vuelven las del `.crrefl`. En C++: `Graphics::bakeReflectionProbes(entidad)`, `Graphics::reflectionProbes()` (SDK regenerado).
- **MCP**: `reflection_probes` (nueva) consulta sin hornear: `supported`, `enabled`, `active_last_frame`, `file`, `stale`, `unbaked` y `probes[]` (con `active`, `baked`, `stale`, `moved_since_bake`); `bake_reflection_probes` devuelve lo mismo por sonda y ya no se niega con el trazado de rayos.
- Manual: pagina nueva *Sondas de reflexion* (grupo El editor) y el componente en la referencia de *Iluminacion*.

### GTAO en el modo compatible
- Con `render.ao.Gtao` (apagada por defecto) en el modo compatible va una **version ligera de `gtao.frag`**: 1 corte x 4 pasos a cada lado (8 lecturas de profundidad, la mitad que las 16 del SSAO) y sin normal doblada (la imagen alli es RG16F); la iluminacion la lee como el SSAO, con el mismo desenfoque de 4x4. A la resolucion del SSAO, no a media: con la mitad de lecturas ya cuesta menos que lo que sustituye, y a media resolucion haria falta otra imagen y un pase nuevo para subirla sin borrar los bordes (el desenfoque de 4x4 de la iluminacion cuenta con el patron a resolucion completa). En gama baja de PC sigue el SSAO.

## Archivos tocados

Nuevos:
- `CramionFX/shaders/placed_probe_types.glsl`: `PlacedProbeGpu` y `kMaxPlacedProbes` (lo incluyen la iluminacion, el vidrio y el agua antes de su bloque de luces).
- `CramionFX/shaders/placed_probes.glsl`: peso, proyeccion de caja y mezcla (`PLACED_PROBE_ARRAY`: 2 por pixel del array; `PLACED_PROBE_SINGLE`: la unica del modo compatible). Antes estaba dentro de `lighting_body.glsl`.
- `docs-src/pages/sondas-reflexion.html` (registrada en `docs-src/pages.json`, grupo El editor, tras Iluminacion horneada).

Modificados (bloques localizados, lo nuevo al final):
- `CramionFX/shaders/lighting_body.glsl` (comun): las sondas salen al include; en el modo compatible la unica sonda en `reflection_probe_0`; `mobileMain` las lee.
- `CramionFX/shaders/glass.frag`, `water.frag`: `GpuLights` hasta las sondas (fuera del modo compatible), binding 12 y la mezcla en el respaldo del reflejo.
- `CramionFX/shaders/gtao.frag`: version del modo compatible (`CRAMION_COMPAT`).
- `CramionFX/include/CramionFX/vk/ReflectionProbeSet.h`, `src/vk/ReflectionProbeSet.cpp`: `pickSinglePlacedProbe`.
- `CramionFX/include/CramionFX/vk/ReflectionProbe.h`, `src/vk/ReflectionProbe.cpp`: cubos sueltos del modo compatible (`uploadSingleCubes`, `singleSupported`, `singleValid`, `singleView`) y la subida comun (`makeCubeImage`).
- `CramionFX/include/CramionFX/vk/SkinnedPass.h`, `src/vk/SkinnedPass.cpp`: binding 12 del set del vidrio (`kGlassPlacedProbeBinding`; 13 bindings fuera del modo compatible, 7 en el compatible).
- `CramionFX/include/CramionFX/vk/VulkanRenderer.h`, `src/vk/VulkanRendererReflectionProbes.cpp`: `placedProbesSupported` (tambien en el compatible), `fillPlacedProbes` con el hueco del frame, `bindCompatPlacedProbe`, `writePlacedProbeDescriptors` (tambien el vidrio), `setBakedReflectionCubes` (cubos sueltos), horneado con RT y `gtaoActive` (compatible).
- `CramionFX/src/vk/VulkanRenderer.cpp` (comun): +1 textura por set en el pool del vidrio, `gtao_pass_` tambien en el compatible, `ssao_enabled` (2 solo fuera del compatible), `fillPlacedProbes(..., frame_index)`.
- `CramionCore/include/CramionCore/lighting/ReflectionProbes.h`, `src/lighting/ReflectionProbes.cpp`: `.crrefl` v2 (diferencias + planos + zstd), lectura sin desbordes, `bakeReflectionProbes(..., save)`, `reflectionProbeStatus`, `bakedCubeOf`, `kReflectionProbeMovedLimit`.
- `CramionCore/CMakeLists.txt` (comun): una linea, la cabecera de zstd para `CramionCoreObjects` (la biblioteca ya llegaba por `Cramion::Assets`).
- `CramionCore/include/CramionCore/scripting/Scripting.h`: `GraphicsHost::bakeReflectionProbes` y `reflectionProbeBakedAt` (virtuales con valor por defecto: los hosts de antes siguen compilando).
- `CramionCore/src/scripting/native/GraphicsApi.cpp`: `Graphics.bakeReflectionProbes`, `Graphics.reflectionProbes`.
- `CramionCore/sdk/cramion/Api.gen.h`: regenerado con `cramion_sdkgen`.
- `CramionCore/src/ecs/RenderSync.cpp` (comun): texto de la CVar `render.ao.Gtao`.
- `CramionCore/tools/DocGen.cpp`: introduccion de *Reflection Probe* (al final de la lista) y de la pagina de Iluminacion.
- `CramionCore/tests/ReflectionProbeTests.cpp`: pruebas nuevas (abajo).
- `CramionEditor/src/EditorReflectionProbes.cpp`: gizmo, MCP `reflection_probes`, estado comun, Inspector en el modo compatible. `EditorApp.h`, `EditorSceneView.cpp` (llamada al gizmo), `EditorMcp.cpp`, `EditorMcp21.cpp`, `EditorApp.cpp` y `player/PlayerMain.cpp` (la escena al host de Graphics), `GraphicsConfig.h/.cpp` (`RendererGraphicsHost`), `EditorPhysics.cpp` (al salir de Play).
- `docs-src/pages/render.html` (seccion *Oclusion ambiental: SSAO y GTAO* y enlace desde *Sonda de reflexion*), `docs-src/pages/graphics.html` (las dos funciones), `docs-src/pages/componentes-iluminacion.html` (generada con `cramion_docgen`) y su linea en el indice `docs-src/pages/componentes.html`, `docs-src/pages/cpp-graphics.html` (las dos funciones, con `gen_cpp_api.py`).

No se tocan Components.h, CoreApi.cpp, Script.h, CHANGELOG.md, README.md, ROADMAP.md ni `docs/manual`. Sin palancas, pases, campos de [Rendimiento] ni push constants nuevos (el GTAO compatible usa el mismo pase y los mismos 16 bytes).

## CVars
Ninguna nueva. Cambian:
- `render.probe.Placed` (1): ahora tambien en el modo compatible (una sonda), en la iluminacion minima del movil y en el vidrio y el agua.
- `render.ao.Gtao` (0): en el modo compatible, la version ligera (antes ahi no hacia nada).

## API nueva
- Scripts: `Graphics.bakeReflectionProbes([entidad]) -> numero`, `Graphics.reflectionProbes() -> lista`. SDK de C++: `Graphics::bakeReflectionProbes`, `Graphics::reflectionProbes`.
- MCP: `reflection_probes`.
- `scripting::GraphicsHost::bakeReflectionProbes`, `reflectionProbeBakedAt` (virtuales; por defecto no hornean); `editor::RendererGraphicsHost::setScene`, `takeReflectionProbesBaked`.
- `lighting::bakeReflectionProbes(..., save = true)`, `reflectionProbeStatus`, `ReflectionProbeStatus`, `bakedCubeOf`, `kReflectionProbeMovedLimit`; `saveReflectionProbes(..., compress = true)`; `kReflectionProbesVersion` = 2.
- `gfx::pickSinglePlacedProbe`; `gfx::ReflectionProbe::uploadSingleCubes`, `singleSupported`, `singleCount`, `singleValid`, `singleView`; `SkinnedPass::kGlassPlacedProbeBinding`.

## Pruebas y resultado
Todo sin GPU ni ventana, con `v3-tanda/bajo.sh` (prioridad baja, `CRAMION_TESTS_SILENT=1`), en `build-rm`:
- **Compilacion** (`v3-tanda/compila.sh`): `CramionReflectionProbeTests`, `CramionShaderTests`, `CramionScriptingTests`, `cramion_sdkgen`, `cramion_docgen` y con ellos CramionFX, CramionCore y **todos los shaders en sus dos variantes** (Vulkan 1.3 y `shaders/compat`, `-DCRAMION_COMPAT=1`): `lighting.frag`, `lighting_mobile.frag` (ahora lee el binding 18: comprobado con `spirv-dis`), `glass.frag`, `water.frag`, `gtao.frag`. Sin avisos nuevos (los que salen, `getenv` y variables sin usar, son de antes).
- **`CramionReflectionProbeTests`** (rapidos): **103 comprobaciones, 0 fallos**. Nuevas en esta tanda: `.crrefl` v2 comprimido y sin comprimir con ida y vuelta exacta, se escribe la v2, comprimido danado / bytes guardados absurdos / **bytes guardados que dan la vuelta** / codec desconocido se rechazan, un v1 hecho a mano se lee; **cubo con ruido** (ida y vuelta exacta, ocupa menos) e **incomprimible** (se guarda con el codec 0); `pickSinglePlacedProbe` (sin sondas, dentro de una habitacion que esta dentro de un edificio, en su borde, fuera de la habitacion, fuera de todas: la mas cercana); offsets de `placed_info`/`placed[]` en `GpuLights` tal como los declaran el vidrio y el agua y `GpuLights` <= 16 KB; **API de scripts** con un host de prueba: sin host (estado sin hornear, hornear da -1), `stale` y `moved` de una sonda horneada en otro sitio, hornear todas, una entidad, una entidad sin Reflection Probe (-1, no hornea) y un nombre en vez de entidad (-1, no hornea). Tamanos medidos: 2 cubos suaves 2 096 784 -> 10 462 bytes (0,5 %); 1 cubo con ruido 1 048 400 -> 504 016 bytes (48,1 %).
- **`CramionShaderTests`**: 19 comprobaciones, 0 fallos (plantillas de los `.crshader` con shaderc; no tocan las sondas).
- **`CramionScriptingTests`**: 40 comprobaciones, 0 fallos (el `GraphicsHost` con los virtuales nuevos: el host de prueba de antes compila y funciona igual).
- **`CramionApiGraphicsApiTests`** (la suite del modulo `GraphicsApi.cpp`, con su host de mentira de antes): 69 comprobaciones, 0 fallos. **`CramionNativeApiTests`**: 37/37.
- **SDK**: `cramion_sdkgen CramionCore/sdk/cramion`: en `Api.gen.h` solo entran `Graphics::bakeReflectionProbes(entidad)` y `Graphics::reflectionProbes()` (682 funciones); `EntityApi.gen.inc` sale igual.
- **Manual**: `cramion_docgen` en una copia: de su salida solo se toma `componentes-iluminacion.html` y la linea de *Reflection Probe* del indice (`componentes.html`); el resto de diferencias son componentes de otros bloques sin regenerar y no se tocan. Igual con la referencia de C++ (`gen_cpp_api.py`, en la copia): solo `cpp-graphics.html`, cuya diferencia son las dos funciones nuevas. `build_manual.py` en una copia (fuera del arbol: `docs/manual` no se regenera) sale bien (138 paginas) y los enlaces de las paginas tocadas llevan a paginas y anclas que existen (`render.html#gtao`, `componentes-iluminacion.html#ReflectionProbeBox`, `mcp.html`, `agua.html`, `shaders.html`).
- **CramionEditor y CramionPlayer** (`compila.sh`, los dos a la vez): compilan y enlazan (salida 0) con el gizmo, el MCP `reflection_probes`, el Inspector del modo compatible, `RendererGraphicsHost` (la escena, el horneado en memoria y `takeReflectionProbesBaked`) y la vuelta al `.crrefl` al salir de Play. Ningun aviso en los archivos de este bloque (los que salen, `getenv`, `sscanf`, `localtime` y campos sin inicializar en otros archivos, son de antes). **No se han abierto** (en esta tanda no se abre ninguna ventana): ver "Probar a mano".

## Lo que sigue pendiente (y por que)
- **Mezcla de 2 sondas en el modo compatible**: no cabe (16 de 16 texturas en la iluminacion compatible y sin `imageCubeArray`). Una sola por frame: al pasar de una caja a otra el reflejo cambia de golpe (sin fundido entre cubos; dentro de una caja, el fundido con el cielo sigue). Un atlas octaedrico 2D con todas permitiria mezclar, pero pide un prefiltrado y una conversion propios, peor calidad en los mips altos y quitar otra textura: no merece la pena para el movil.
- **Vidrio y agua en el modo compatible**: sin sondas (ni la de la camara ni las colocadas). Su set alli se queda en 7 bindings para no pasar de 16 texturas; meter la sonda pediria quitar otra.
- **Liquidos** (`fluid_shade.frag`): siguen con la sonda de la camara. Su pase usa el mismo layout (el binding 12 esta en su set 1), pero su bloque de luces termina en `environment`; seria repetir lo del vidrio (declarar `GpuLights` hasta el final fuera del modo compatible). No entraba en el bloque (agua y vidrio).
- **Shaders propios transparentes** (`surface_forward.frag`, `.crshader` con `domain transparent`): siguen con la sonda de la camara. El set ya tiene el binding 12, pero el codigo del usuario se compila junto a la plantilla y `placed_probes.glsl` declara nombres sin prefijo (`boxProjectedDirection`, `placedProbeWeight`...) que podrian chocar con funciones de un shader del usuario y romper uno que hoy compila. Hace falta una copia con prefijo `cramion`.
- **BC6H**: ver arriba (zstd sobre RGBA16F; la VRAM no cambia).
- **Por teselas/clusteres**: con 8 sondas por frame el bucle por pixel es corto (cajas en el UBO, ningun muestreo hasta elegir 2); solo haria falta con muchas mas.
- **GTAO**: sin cadena de mips de profundidad (XeGTAO la usa para radios grandes en pixeles; aqui el radio es 0,6 m con 4 pasos, cerca del pixel) ni denoiser temporal propio (se apoya en el desenfoque de 4x4 y en el TAA/escalado). Ninguno cambia el resultado con el radio actual lo bastante para un pase nuevo.
- **Exportar**: comprobado en el codigo (`EditorExport.cpp` empaqueta toda la carpeta Assets y `PlayerMain.cpp` lee el `.crrefl` junto a la escena, igual que el `.crbake`). Falta verlo en una exportacion real.
- **World Partition**: un horneado desde un script quita los cubos de las sondas que ya no estan en el mundo (celdas descargadas). Con sondas en celdas que se cargan y descargan, hornear desde un script solo con ellas cargadas (o hornear en el editor).

## Riesgos
- **`samplerCubeArray` en el vidrio y el agua** (fuera del modo compatible): como la iluminacion (primera tanda), pide `imageCubeArray`; todas las GPU de PC con Vulkan 1.3 lo tienen. Sin el, el binding 12 quedaria sin escribir.
- El set del vidrio tiene un binding mas (13): lo comparten el agua, los liquidos y los `.crshader` transparentes (no lo leen).
- **Modo compatible**: se cambia el descriptor del binding 18 en el set del frame tras la espera de su fence (cada vista tiene su hueco, su command buffer y su set). Si una GPU movil se queja con las capas de validacion, mirar `bindCompatPlacedProbe`. Memoria: un cubo de ~1 MB por sonda horneada (hasta 64).
- **Hornear con RT**: durante el horneado `rt_enabled_` vale false; el horneado ocurre entre frames y se restaura antes del siguiente. Las cascadas del sol se dibujan en la captura (con RT no se dibujaban en la vista principal): si su cache estatica estaba vieja, se rehace.
- `Graphics.bakeReflectionProbes` desde un script (en la fase de scripts, antes de dibujar): igual que el boton del Inspector, espera a la GPU y usa el hueco de la sonda; un tiron de decenas de ms por sonda.
- `.crrefl` v2: el motor de la primera tanda (2.8.0 sin publicar) no lee los v2 (version futura: sin sondas, como sin archivo). Ninguna version publicada tenia `.crrefl`.

## Probar a mano (GPU / editor)
1. Escena interior con un suelo pulido, un cristal y un charco o piscina: hornear una sonda. El suelo, el cristal y el agua reflejan las paredes de la caja (proyeccion de caja) en vez de la sonda de la camara o el cielo; con `render.probe.Placed 0`, como antes.
2. Con el trazado de rayos encendido: *Hornear esta sonda* funciona, la imagen al volver es la misma que antes de hornear (el trazado sigue) y, al apagar los rayos, la oclusion del cielo desde arriba se vuelve a dibujar.
3. Gizmo: seleccionar la sonda (caja azul y caja interior del fundido), moverla (naranja, con una linea hasta donde se horneo), volver a hornear (azul). Con el boton Gizmos apagado solo sale la seleccionada.
4. MCP `reflection_probes` antes y despues de mover una sonda (`stale`).
5. Script: `Graphics::bakeReflectionProbes()` al pulsar una tecla en Play y en CramionPlayer; al salir de Play en el editor, el reflejo vuelve al del `.crrefl`. En el `start()` del primer frame devuelve -1.
6. Abrir una escena con un `.crrefl` de la primera tanda (v1): se ve igual; al volver a hornear el archivo es mucho mas pequeno.
7. Movil (o el modo compatible en el PC): escena con 2 sondas; el reflejo usa la de la habitacion donde esta la camara; al salir, la otra o el cielo. En calidad Baja (iluminacion minima) tambien. Capas de validacion sin errores al cambiar de sonda y al cambiar de escena. El Inspector dice "Modo compatible: una sonda por frame" sin botones. `render.ao.Gtao 1` con la oclusion encendida: AO sin ruido visible tras el desenfoque y sin coste mayor que el SSAO (perfilador, pase SSAO).
8. Capas de validacion en el PC: vidrio y agua con sondas (binding 12) y sin `.crrefl` (el array de una capa en negro).
