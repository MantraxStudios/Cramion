# Notas del bloque LUZ, segunda tanda (rama rm2-luz)

Base: `main` dd0e5ca (2.8.0 sin publicar, con la primera tanda `rm-luz`: sondas de reflexion colocadas y GTAO). Esta tanda termina lo que `NOTAS-RM-luz.md` dejo pendiente: el modo compatible (movil), el vidrio y el agua, hornear con el trazado de rayos, el `.crrefl` comprimido, el gizmo, la API de scripts y la consulta por MCP. Sin probar en GPU (ver abajo).

## Entrada para el CHANGELOG (estilo de CHANGELOG.md; va dentro de "Sondas de reflexion con caja" y "GTAO" de 2.8.0)

### Sondas de reflexion con caja: movil, vidrio y agua, horneado y API
- **Modo compatible (movil, Vulkan 1.0)**: las sondas colocadas tambien se usan alli, **una por frame**: la que manda donde esta la camara (la primera que pesa algo en el orden de siempre: prioridad y luego la caja mas pequena) o, si la camara no esta en ninguna caja, la mas cercana (`pickSinglePlacedProbe`). Su cubo va en el hueco de la sonda de la camara (binding 18, que en ese modo no se usaba: no hay sonda de la camara), porque la iluminacion compatible ya usa las 16 texturas del minimo de Vulkan y no hay `imageCubeArray`. Con su fundido y su proyeccion de caja, sin mezcla con una segunda sonda; fuera de su caja, el cielo como antes. Cada horneado es un cubo suelto en la GPU (~1 MB) y el descriptor del set del frame se cambia solo cuando cambia la sonda (tras la espera de su fence). Se hornea en el PC: en el modo compatible no se captura.
- **Vidrio y agua** (`glass.frag`, `water.frag`): sus reflejos de respaldo (lo que el SSR no encuentra) usan tambien las sondas colocadas, con la misma mezcla de 2 por pixel y la proyeccion de caja que la iluminacion (`placed_probes.glsl`, compartido con `lighting_body.glsl`). Mismo array de cubos en el binding 12 del set del vidrio (el set lo comparten vidrio, agua y liquidos). En el modo compatible el vidrio y el agua siguen sin sondas (su set alli no tiene texturas libres).
- **Hornear con el trazado de rayos encendido**: antes se negaba; ahora se hornea por rasterizacion (el trazado se apaga solo durante el horneado, sin pasar por `setRayTracingEnabled`: ni el presupuesto ni las historias se tocan, y vuelve igual al terminar). Con trazado de rayos, las sondas horneadas se usan igual que antes.
- **`.crrefl` comprimido** (version 2): los halfs de cada cubo en dos planos de bytes (bajos y altos) y zstd; se siguen leyendo los `.crrefl` v1 ya guardados y al volver a hornear salen en v2. Con datos parecidos a un horneado real, ~5-15 % de lo que ocupaba (ver pruebas). No se usa BC6H: el codificador seria propio (no hay uno en el motor) y el cubo se sube una vez al abrir la escena, asi que lo que importa es el disco y el paquete, no la VRAM.
- **Gizmo de la caja** en la vista Escena (con el boton Gizmos, como los volumenes de post-proceso): la caja de influencia y, por dentro, donde acaba el fundido. Azul si esta horneada, **naranja si se movio desde el horneado** (y una linea hasta donde se horneo: hay que volver a hornear), gris sin hornear.
- **API de scripts**: `Graphics.bakeReflectionProbes([entidad])` hornea en memoria (sin `.crrefl`: en el juego exportado la escena va en el paquete; p. ej. al cambiar la hora del dia o al abrir una puerta) y devuelve cuantas horneo (-1 si no pudo); `Graphics.reflectionProbes()` da cada sonda `{entity, active, position, size, priority, intensity, baked, stale, moved}`. Espera a la GPU (decenas de ms por sonda): para momentos puntuales, no cada frame. En C++: `Graphics::bakeReflectionProbes(...)`, `Graphics::reflectionProbes()` (SDK regenerado).
- **MCP**: `reflection_probes` (nueva) consulta sin hornear: `supported`, `enabled`, `active_last_frame`, `file`, `stale`, `unbaked` y `probes[]` (con `active`, `baked`, `stale`, `moved_since_bake`); `bake_reflection_probes` devuelve lo mismo por sonda y ya no se niega con el trazado de rayos.

### GTAO en el modo compatible
- Con `render.ao.Gtao` en el modo compatible (movil) va una **version ligera de `gtao.frag`**: 1 corte x 4 pasos a cada lado (8 lecturas de profundidad, la mitad que las 16 del SSAO) y sin normal doblada (la imagen alli es RG16F); `lighting.frag` la lee como el SSAO, con el mismo desenfoque de 4x4. No va a media resolucion: el desenfoque y la lectura de la iluminacion son a resolucion completa y cambiarlo pediria otra imagen y otro pase (y las reglas de MEJORA.md piden no tocar el orden de los pases); con la mitad de lecturas que el SSAO ya cuesta menos que lo que sustituye. En gama baja de PC sigue el SSAO de siempre.

## Archivos tocados

Nuevos:
- `CramionFX/shaders/placed_probe_types.glsl`: `PlacedProbeGpu` y `kMaxPlacedProbes` (lo incluyen la iluminacion, el vidrio y el agua antes de su bloque de luces).
- `CramionFX/shaders/placed_probes.glsl`: peso, proyeccion de caja y mezcla (`PLACED_PROBE_ARRAY`: 2 por pixel del array; `PLACED_PROBE_SINGLE`: la unica del modo compatible). Antes estaba dentro de `lighting_body.glsl`.

Modificados (bloques localizados):
- `CramionFX/shaders/lighting_body.glsl` (comun): las sondas salen al include; en el modo compatible, la unica sonda en `reflection_probe_0`.
- `CramionFX/shaders/glass.frag`, `water.frag`: `GpuLights` declarado hasta las sondas (fuera del modo compatible), binding 12 y la mezcla en el respaldo del reflejo.
- `CramionFX/shaders/gtao.frag`: version del modo compatible (`CRAMION_COMPAT`).
- `CramionFX/include/CramionFX/vk/ReflectionProbeSet.h`, `src/vk/ReflectionProbeSet.cpp`: `pickSinglePlacedProbe`.
- `CramionFX/include/CramionFX/vk/ReflectionProbe.h`, `src/vk/ReflectionProbe.cpp`: cubos sueltos del modo compatible (`uploadSingleCubes`, `singleSupported`, `singleValid`, `singleView`) y la subida comun (`makeCubeImage`).
- `CramionFX/include/CramionFX/vk/SkinnedPass.h`, `src/vk/SkinnedPass.cpp`: binding 12 del set del vidrio (`kGlassPlacedProbeBinding`, 13 bindings fuera del modo compatible; en el compatible siguen 7).
- `CramionFX/include/CramionFX/vk/VulkanRenderer.h`, `src/vk/VulkanRendererReflectionProbes.cpp`: `placedProbesSupported` (tambien en el compatible), `fillPlacedProbes` con el hueco del frame, `bindCompatPlacedProbe`, `writePlacedProbeDescriptors` (tambien el vidrio), `setBakedReflectionCubes` (cubos sueltos), horneado con RT y `gtaoActive` (compatible).
- `CramionFX/src/vk/VulkanRenderer.cpp` (comun): +1 textura por set en el pool del vidrio, `gtao_pass_` tambien en el compatible, `ssao_enabled` (2 solo fuera del compatible), `fillPlacedProbes(..., frame_index)`.
- `CramionCore/include/CramionCore/lighting/ReflectionProbes.h`, `src/lighting/ReflectionProbes.cpp`: `.crrefl` v2 (zstd), `bakeReflectionProbes(..., save)`, `reflectionProbeStatus`, `bakedCubeOf`, `kReflectionProbeMovedLimit`.
- `CramionCore/CMakeLists.txt` (comun): una linea, la cabecera de zstd para `CramionCoreObjects` (la biblioteca ya llegaba por `Cramion::Assets`).
- `CramionCore/include/CramionCore/scripting/Scripting.h`: `GraphicsHost::bakeReflectionProbes` y `reflectionProbeBakedAt` (virtuales con valor por defecto: los hosts de antes siguen compilando).
- `CramionCore/src/scripting/native/GraphicsApi.cpp`: `Graphics.bakeReflectionProbes`, `Graphics.reflectionProbes`.
- `CramionCore/sdk/cramion/Api.gen.h`: regenerado con `cramion_sdkgen`.
- `CramionCore/src/ecs/RenderSync.cpp` (comun): texto de la CVar `render.ao.Gtao`.
- `CramionCore/tests/ReflectionProbeTests.cpp`: pruebas nuevas.
- `CramionEditor/src/EditorReflectionProbes.cpp`: gizmo, MCP `reflection_probes`, estado comun. `EditorApp.h`, `EditorSceneView.cpp` (llamada al gizmo), `EditorMcp.cpp`, `EditorMcp21.cpp`, `EditorApp.cpp` y `player/PlayerMain.cpp` (la escena al host de Graphics), `GraphicsConfig.h/.cpp` (`RendererGraphicsHost`).

No se tocan Components.h, CoreApi.cpp, Script.h ni CHANGELOG/README/ROADMAP. No hay palancas, pases ni push constants nuevos (el GTAO compatible usa el mismo pase y los mismos 16 bytes).

## CVars
Ninguna nueva. Cambian:
- `render.probe.Placed` (1): ahora tambien en el modo compatible (una sonda) y en el vidrio y el agua.
- `render.ao.Gtao` (0): en el modo compatible, la version ligera (antes ahi no hacia nada).

## API nueva
- Scripts: `Graphics.bakeReflectionProbes([entidad]) -> numero`, `Graphics.reflectionProbes() -> lista`. SDK de C++: `Graphics::bakeReflectionProbes`, `Graphics::reflectionProbes`.
- MCP: `reflection_probes`.
- `scripting::GraphicsHost::bakeReflectionProbes`, `reflectionProbeBakedAt` (virtuales, por defecto no hacen nada); `editor::RendererGraphicsHost::setScene`.
- `lighting::bakeReflectionProbes(..., save = true)`, `reflectionProbeStatus`, `ReflectionProbeStatus`, `bakedCubeOf`, `kReflectionProbeMovedLimit`; `saveReflectionProbes(..., compress = true)`; `kReflectionProbesVersion` = 2.
- `gfx::pickSinglePlacedProbe`; `gfx::ReflectionProbe::uploadSingleCubes`, `singleSupported`, `singleCount`, `singleValid`, `singleView`; `SkinnedPass::kGlassPlacedProbeBinding`.

## Pruebas y resultado
RESULTADOS

## Lo que sigue pendiente (y por que)
- **Vidrio y agua en el modo compatible**: sin sondas (ni la de la camara ni las colocadas). Su set 2 alli se queda en 7 bindings para no pasar de 16 texturas entre los tres sets; meter la sonda pediria quitar otra textura.
- **Mezcla de 2 sondas en el modo compatible**: no cabe (16 de 16 texturas en la iluminacion y sin `imageCubeArray`). Una sola por frame: al cruzar de una caja a otra el reflejo cambia de golpe en las dos cajas (sin fundido entre cubos); dentro de una caja, el fundido con el cielo sigue. Un atlas octaedrico 2D con todas permitiria mezclar, pero cuesta un prefiltrado y una conversion propios y peor calidad en los mips altos: no merece la pena para el movil.
- **BC6H**: ver arriba (zstd sobre RGBA16F; la VRAM no cambia).
- **Por teselas/clusteres**: con 8 sondas por frame el bucle por pixel es corto (cajas en el UBO, ningun muestreo hasta elegir 2); solo haria falta con muchas mas.
- **GTAO**: sin cadena de mips de profundidad (XeGTAO la usa para radios grandes en pixeles; aqui el radio es 0,6 m y 4 pasos, cerca del pixel, y seria otro pase) ni denoiser temporal propio (se apoya en el desenfoque de 4x4 y en el TAA/upscaler). Ninguno de los dos cambia el resultado con el radio actual lo bastante para justificar un pase nuevo.
- **Manual**: regenerar la referencia de componentes con `cramion_docgen docs-src/pages` al integrar todos los bloques (aqui chocaria con los demas). La API nueva sale en el SDK y en el autocompletado.
- **Exportar**: comprobado en el codigo (`EditorExport.cpp`): se empaqueta toda la carpeta Assets, asi que el `.crrefl` va junto a la escena como el `.crbake`; con *Static batching* la escena se reescribe pero su ruta dentro del paquete es la misma y las sondas (que no son mallas) conservan su UUID. Falta verlo en una exportacion real.

## Riesgos
- **`samplerCubeArray` en el vidrio y el agua** (fuera del modo compatible): como la iluminacion, pide `imageCubeArray`; todas las GPU de PC y casi todas las de Android con Vulkan 1.3 lo tienen. Sin el, esas pipelines no se crearian (antes solo la iluminacion).
- El set del vidrio tiene un binding mas (13): lo usan tambien el agua y los liquidos (no lo leen).
- **Modo compatible**: cambiar el descriptor del binding 18 en el set del frame tras la espera de su fence (cada vista tiene su hueco de frame, su command buffer y su set). Si una GPU movil se queja con las capas de validacion, mirar `bindCompatPlacedProbe`. Memoria: un cubo de ~1 MB por sonda horneada (hasta 64).
- **Hornear con RT**: durante el horneado `rt_enabled_` vale false; si algo cacheado dependiera de el entre frames, el horneado ocurre fuera de un frame y se restaura antes del siguiente. Las sombras de las cascadas se dibujan en la captura (con RT no se dibujaban en la vista principal): si su cache estatica estaba vieja, se rehace.
- `Graphics.bakeReflectionProbes` desde un script en mitad del frame (en la fase de scripts, antes de dibujar): igual que el boton del Inspector, espera a la GPU y usa el hueco de la sonda; un tiron de decenas de ms por sonda.
- `.crrefl` v2: un motor de antes (2.8.0 de la primera tanda, sin publicar) no lee los v2 (version futura: sin sondas, como sin archivo). Ninguna version publicada tenia `.crrefl`.

## Probar a mano (GPU / editor)
1. Escena interior con un suelo pulido, un cristal y un charco/piscina: hornear una sonda. El suelo, el cristal y el agua reflejan las paredes de la caja (proyeccion de caja) en vez de la sonda de la camara o el cielo; con `render.probe.Placed 0`, como antes.
2. Con el trazado de rayos encendido (`render.rt 1`): *Hornear esta sonda* funciona y la imagen al volver es la misma que antes de hornear (el trazado sigue).
3. Gizmo: seleccionar la sonda (caja azul y caja interior del fundido), moverla (se pone naranja con una linea hasta donde se horneo), volver a hornear (azul). Con el boton Gizmos apagado no sale salvo la seleccionada... (sale solo con Gizmos encendido, como los volumenes).
4. MCP `reflection_probes` antes y despues de mover una sonda (`stale`).
5. Script: `Graphics.bakeReflectionProbes()` al pulsar una tecla en Play y en CramionPlayer; `Graphics.reflectionProbes()` en la consola.
6. Abrir una escena con un `.crrefl` de la primera tanda (v1): se ve igual; al volver a hornear el archivo es mucho mas pequeno.
7. Movil (o `CRAMION_COMPAT`/modo compatible en el PC): escena con 2 sondas; el reflejo usa la de la habitacion donde esta la camara; al salir, la otra o el cielo. Capas de validacion sin errores al cambiar de sonda y al cambiar de escena. `render.ao.Gtao 1` con la oclusion encendida: AO sin ruido visible tras el desenfoque y sin coste mayor que el SSAO (perfilador, pase SSAO).
8. Capas de validacion (`CRAMION_VALIDATION`) en PC: vidrio y agua con sondas (binding 12) y sin `.crrefl` (el array de una capa en negro).
