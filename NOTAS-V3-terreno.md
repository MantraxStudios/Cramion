# Notas del bloque TERRENO (rama v3-terreno)

Base: `dd0e5ca` (main, 2.8.0 sin publicar). Bloque `v3-terreno` de la tanda 3.0: **agujeros en el terreno** (cuevas,
tuneles, minas) de punta a punta, **capas triplanares** y **mezcla por altura** entre capas, tambien en el modo
compatible, con API de scripts. Todo aditivo y apagado por defecto (sin agujeros, `TerrainLayer::triplanar = false`,
`Terrain::height_blend = false`): las escenas, prefabs, `.crdata`, `.crterrain`, scripts, mundos y juegos de antes
cargan, se guardan y se ven igual, y un terreno que no usa nada de esto se dibuja con la misma pipeline que antes. Sin
push constants nuevas (la del terreno no cambia), sin pases, palancas ni campos nuevos en `[Rendimiento]`, sin CVars
nuevas. **Nada de lo visual se ha visto todavia en GPU ni en el editor.**

## Estado

- Compila en Windows (`build-rm`, solo los objetivos necesarios con `compila.sh`): `CramionEditor`, `CramionPlayer`, `CramionServer`, `cramion_sdkgen`, `cramion_docgen` y las pruebas de abajo, sin errores ni avisos nuevos (los avisos que salen en los archivos tocados ya estaban en la base). Los shaders, normales y del modo compatible (`shaders/compat`, SPIR-V 1.0, los de Android), compilan con `glslc`.
- Pruebas de consola en verde (ver *Pruebas*), salvo los dos fallos del lightmapper de `CramionFeatures21Tests`, que ya estaban en la base.
- SDK regenerado con `cramion_sdkgen` (solo cambia `Api.gen.h`: `namespace Terrain`). Manual en `docs-src` (sin regenerar `docs/manual`).
- **Sin probar en GPU ni en el editor** (prohibido abrir ventanas en esta tanda): ver *Que probar a mano*.
- Commits en `v3-terreno` (sobre `dd0e5ca`): `b189101` datos, formato, colision, NavMesh, follaje y pincel; `6f31acb` render y shaders; `ea3bcfd` scripts y SDK; `49d75a3` manual; y el de estas notas.

## Entrada para el CHANGELOG (estilo de CHANGELOG.md)

### Terreno: agujeros, capas triplanares y mezcla por altura
- **Agujeros** (entradas de cuevas, tuneles, minas; como los *Terrain Holes* de Unity): una mascara por vertice del mapa de alturas (`TerrainData::setHole/isHole/holeAt/clearHoles`, `kTerrainHole`). Un triangulo de la rejilla desaparece si cualquiera de sus tres vertices es agujero, con la misma diagonal que el `HeightFieldShape` de Jolt (`terrain::holeAtGrid`), asi que lo que se ve, lo que se pisa, la NavMesh y los rayos coinciden a cualquier LOD. Sin agujeros no hay mascara (ni memoria, ni imagen en la GPU, ni coste).
  - **Editor**: herramienta **Agujeros** del pincel del terreno (clic abre en todo el radio, `Mayus` tapa; sin fuerza ni caida), contador de vertices y **Quitar todos los agujeros**; cada trazo es un paso de deshacer (con la mascara). El pincel sigue viendo el suelo dentro de un agujero (para taparlo).
  - **Render**: `terrain.frag` descarta los pixeles de un agujero (y los faldones de los trozos que cuelgan en un agujero, por su borde) y la sombra del terreno con agujeros pasa por `terrain_shadow.frag` (la de siempre sigue sin fragment shader). La decision es por pixel con la mascara completa (R8, binding 6 del set del terreno, `terrain_holes.glsl`): sin grietas entre LODs en los bordes de un agujero. Variante de la pipeline por constante de especializacion (20, `kTerrainHoles`), creada la primera vez que un terreno la pide: los terrenos sin agujeros siguen en la pipeline de siempre (con su early-Z).
  - **Fisica**: con agujeros, el `HeightFieldShape` va en la rejilla exacta de las alturas con `cNoCollisionValue` en los vertices agujero (sin agujeros, el remuestreo de siempre). **Navegacion**: fuera las celdas que tocan un agujero (`gatherTerrainPiece`). **Hierba** de la GPU (`grass_cull.comp`) y **follaje** (`Foliage`): nada dentro. **Rayos del terreno** (`terrain::raycast`): lo atraviesan; con agujeros el terreno es una lamina (se toca tambien por debajo, desde una cueva); `ignore_holes` para el pincel.
  - **`.crterrain` version 2**: solo cuando hay agujeros (cabecera + alturas + pesos de siempre + un `u32` de secciones + un bit por vertice). Sin agujeros se sigue escribiendo la version 1, byte a byte la de antes; se leen las dos. Un motor anterior no abre un terreno con agujeros.
- **Capas triplanares**: `TerrainLayer::triplanar` y `triplanar_sharpness` (1..16, 4): la capa (color, su segunda escala y su normal map, con whiteout) se proyecta por los tres ejes y se mezcla por la normal; en llano solo se lee la proyeccion de arriba (cuesta lo mismo que plana) y los ejes con peso < 0.003 no se leen. **Modo compatible: biplanar** (como mucho dos proyecciones, sin costura).
- **Mezcla por altura**: `Terrain::height_blend` y `blend_contrast` (0 suave .. 1 corte duro, 0.6), y por capa `height_map` (imagen en gris de Assets, canal R; boton *Altura...* en *Texturas de las capas*), `height_from_alpha` (el alfa de su textura de color), `height_scale` y `height_offset`. La formula del TerrainLit de Unity, igual en `terrain.frag` y en la CPU (`terrain::heightBlendWeights`): gana la capa mas alta dentro de la transicion, las que no estan pintadas no aparecen y los pesos suman 1. La altura va en el alfa del array de color (la cache BC7 la distingue por contenido; sin mapa de altura, el array y su cache son los de antes). En el `TerrainGrid` (sus teselas la heredan).
- Triplanar y mezcla por altura van en otra variante de `terrain.frag` (constante 21, `kTerrainLayersPlus`): los terrenos sin ellos no pagan nada.
- **API de scripts** (tabla `Terrain`, `WorldApi.cpp`; SDK regenerado): `Terrain.setHole(posicion, radio, agujero = true)` (devuelve los vertices cambiados y rehace colision, NavMesh y hierba), `Terrain.isHole(posicion)` y `Terrain.clearHoles([entidad])`. Solo los terrenos activos ya cargados (las teselas de un Terreno grande, si estan). Al parar los scripts (salir de Play) cada terreno vuelve a los agujeros que tenia (`TerrainData::copyHolesFrom`). `ScriptSystem::setTerrainStore` (editor, reproductor y servidor).
- Pruebas: `CramionTerrainTests` (mascara, regla de triangulos, archivo v1/v2 y fotos, pincel, rayos, colision de Jolt: una caja cae por el agujero y la de al lado no, raycast de la fisica, tapar y rehacer; pesos de la mezcla por altura, escena y teselas), `CramionNavigationTests` (la NavMesh rodea el agujero), `CramionApiWorldApiTests` (tabla `Terrain` y vuelta al parar) y `CramionShaderTests` (variantes 20/21, binding 6, sombra y faldon en el SPIR-V normal y en el compatible).

## Archivos tocados

Nuevos:
- `CramionFX/shaders/terrain_holes.glsl`: la regla de los agujeros en la GPU (mascara R8, mismo triangulo que Jolt) y la de los faldones.
- `CramionFX/shaders/terrain_shadow.frag`: sombra del terreno con agujeros (descarta; los terrenos sin agujeros siguen con la de solo vertices).
- `docs-src/pages/terreno-avanzado.html` (manual: agujeros, triplanar, mezcla por altura, modo compatible y API), registrada en `docs-src/pages.json` (grupo del mundo, tras *mundos-grandes*).
- `docs-src/pages/cpp-terrain.html` (referencia de C++ de la tabla `Terrain`, de `docs-src/gen_cpp_api.py`) y su entrada en el grupo *API de C++* de `pages.json`.
- `NOTAS-V3-terreno.md` (este archivo).

Modificados (bloques localizados, lo nuevo al final de cada struct/lista):
- `CramionCore/include/CramionCore/terrain/Terrain.h`, `src/terrain/TerrainData.cpp`: `TerrainLayer::triplanar/triplanar_sharpness/height_map/height_from_alpha/height_scale/height_offset` y `Terrain::height_blend/blend_contrast` (al final, reflejados); mascara de agujeros en `TerrainData` (copia al escribir como el resto, `hasHoles/holeCount/isHole/setHole/clearHoles/copyHolesFrom/holeAt/holes/markHoles/takeDirtyHoles/holesVersion`) y en `TerrainSnapshot` (`holes`, `hole_count`, `holes_version`, `holeAt`); `kTerrainHole`, `holeAtGrid`, `heightsForCollision`, `heightBlendWeights`; formato `.crterrain` v2 (solo con agujeros).
- `CramionCore/include/CramionCore/terrain/TerrainTools.h`, `src/terrain/TerrainTools.cpp`: `TerrainTool::Holes` (al final del enum; `kTerrainToolCount` = 11), `paintHoles`, `holeAt`, `raycast(..., ignore_holes = false)`.
- `CramionCore/include/CramionCore/terrain/TerrainGrid.h`, `src/terrain/TerrainGrid.cpp`: `TerrainGrid::height_blend/blend_contrast` (al final; pasan a las teselas en `applyGridSettings`), memoria de la mascara en `dataBytes`.
- `CramionCore/src/physics/PhysicsSystem.cpp`: `makeTerrainShape` con agujeros (rejilla exacta + `cNoCollisionValue`).
- `CramionCore/src/navigation/NavigationSystem.cpp`: `gatherTerrainPiece` salta las celdas con agujeros.
- `CramionCore/src/foliage/Foliage.cpp`: nada se planta en un agujero.
- `CramionCore/src/ecs/RenderSync.cpp` (compartido): la mascara en `terrainPixels`, la region cambiada a `updateTerrainHoles`, los campos nuevos de las capas en `layersHash` y en `TerrainLayerDesc`, `height_blend/blend_contrast` en el `TerrainDesc`.
- `CramionFX/include/CramionFX/vk/TerrainPass.h`, `src/vk/TerrainPass.cpp`: binding 6 (mascara; sin ella, las alturas), `updateHoles` (imagen R8 al primer agujero, a cero en `recordUploads`, sets nuevos), subidas de tipo 2 (1 byte por texel), mascara en la preparacion asincrona; `TerrainLayerDesc::triplanar/triplanar_sharpness/height/height_from_alpha/height_scale/height_offset` y `TerrainDesc::height_blend/blend_contrast` (al final); variantes de la pipeline por constante de especializacion (`createTerrainPipeline`, `ensurePipelines`, `gbufferPipelineFor`; creadas la primera vez que un terreno las pide, con vuelta a la de siempre si fallan); la altura de la capa en el alfa del array de color; `GpuTerrainParams` con `layer_blend[8]` y `surface_flags` al final (UBO, no push constants).
- `CramionFX/include/CramionFX/vk/VulkanRenderer.h` (compartido): `updateTerrainHoles` (invalida las sombras cacheadas).
- Shaders (comunes): `terrain.vert` (`v_skirt`, location 4), `terrain.frag` (constantes 20/21, binding 6, triplanar/biplanar y mezcla por altura en la variante, descarte al final para no romper las derivadas), `grass_cull.comp` (sin hierba en los agujeros; el UBO completo).
- `CramionEditor/src/EditorTerrain.cpp`: herramienta Agujeros (pincel sin fuerza ni caida, contador, *Quitar todos los agujeros*), el pincel ve el suelo dentro de los agujeros, el deshacer marca la mascara, boton *Altura...* de cada capa, la mezcla pasa al convertir en Terreno grande, la paleta con un numero impar de herramientas.
- Scripts: `CramionCore/include/CramionCore/scripting/Scripting.h` (compartido: `setTerrainStore`, declaracion adelantada), `src/scripting/ScriptRuntime.h` (`terrains`, al final de los punteros), `src/scripting/Scripting.cpp` (el setter), `src/scripting/native/WorldApi.cpp` (tabla `Terrain`).
- `CramionEditor/src/EditorApp.cpp`, `player/PlayerMain.cpp`, `server/ServerMain.cpp` (compartidos): una linea cada uno (`setTerrainStore`; el editor lo suelta al cerrar).
- SDK: `CramionCore/sdk/cramion/Api.gen.h` regenerado con `cramion_sdkgen` (`namespace Terrain`).
- Pruebas: `CramionCore/tests/TerrainTests.cpp`, `NavigationTests.cpp`, `ShaderTests.cpp`, `tests/native/WorldApiTests.cpp`.
- Manual: `docs-src/pages/editor-herramientas.html` (fila *Agujeros* y enlace), `docs-src/gen_cpp_api.py` (titulo de la pagina `cpp-terrain`, al final de `TITLES`), `docs-src/pages/componentes-entorno.html` (las 10 filas nuevas de `Terrain` y `TerrainGrid`, sacadas de `cramion_docgen`; el resto de diferencias del generador con la base no son de este bloque y no se tocaron, como las demas paginas `cpp-*.html` que `gen_cpp_api.py` reescribe por cambios anteriores del SDK).

## CVars

Ninguna nueva. Todo va por los componentes (apagado por defecto).

## API nueva

- Componentes (escena, Inspector, MCP por reflexion): `Terrain.height_blend` (bool, false), `Terrain.blend_contrast` (0..1, 0.6); en cada capa `triplanar` (false), `triplanar_sharpness` (1..16, 4), `height_map` (ruta en Assets), `height_from_alpha` (false), `height_scale` (0..4, 1), `height_offset` (-1..1, 0); `TerrainGrid.height_blend/blend_contrast`.
- Scripts (y SDK de C++): `Terrain.setHole(posicion, radio, agujero = true)` -> numero, `Terrain.isHole(posicion)` -> bool, `Terrain.clearHoles([entidad])` -> numero.
- C++ del motor: `terrain::TerrainData::setHole/isHole/hasHoles/holeCount/clearHoles/copyHolesFrom/holeAt/holes/markHoles/takeDirtyHoles/holesVersion`, `TerrainSnapshot::holeAt`, `terrain::kTerrainHole`, `holeAtGrid`, `heightsForCollision`, `heightBlendWeights`, `paintHoles`, `holeAt`, `raycast(..., ignore_holes)`, `TerrainTool::Holes`; `gfx::TerrainPass::updateHoles`, `VulkanRenderer::updateTerrainHoles`, `TerrainPixels::holes`; `scripting::ScriptSystem::setTerrainStore`.

## MEJORA.md / rendimiento

- Push constants: sin cambios (la del terreno sigue igual). Sin pases, palancas ni campos de `[Rendimiento]` nuevos ni cambiados de orden o nombre.
- El UBO `TerrainParams` crece 144 B (9 `vec4`) por terreno y frame en vuelo. Un descriptor mas por set (binding 6; los pools reservan 6 imagenes por set en vez de 5).
- Sin agujeros ni triplanar ni mezcla por altura: la misma pipeline, el mismo shader y las mismas lecturas que antes (la variante de siempre tiene las dos constantes en false y el compilador del driver quita esas ramas). `grass_cull.comp` gana una comparacion uniforme por brizna.
- Con agujeros: una imagen R8 de resolution^2 (1 MB para 1025^2), un `discard` (sin early-Z en ese terreno) y 2 a 4 `texelFetch` por pixel; la sombra de ese terreno pasa a tener fragment shader. Con triplanar: en las pendientes 2-3 lecturas por textura de la capa (1 en llano). Con mezcla por altura: la altura viene en el alfa (sin lecturas de mas).

## Pruebas

En silencio (`bajo.sh`), una a una, en `build-rm/CramionCore`:

| Prueba | Resultado |
|---|---|
| `CramionTerrainTests` | 170 comprobaciones, 0 fallos. Nuevas: *Agujeros* (37: mascara, regla de triangulos, foto y copia al escribir, `.crterrain` v2 con mascara y v1 byte a byte, archivo v1 de antes, quitar todos y vuelta a v1, deshacer, pincel y radio, `paintHoles`, rayos por el agujero, inclinados, desde una cueva y con `ignore_holes`, **colision de Jolt**: una caja cae por el agujero y la de al lado se queda, raycast de la fisica por el agujero y al taparlo) y *Mezcla por altura* (7: contraste alto/0, alturas iguales, una capa, escena, valores por defecto y teselas) |
| `CramionNavigationTests` | 49, 0 fallos. Nueva: *Terreno con agujeros* (5: malla en el centro sin agujero; con un agujero de 5 m nada a menos de 4 m del centro, lo mas cercano de Detour a 6.21 m; malla al lado; el camino rodea el agujero). En la primera pasada la comprobacion pedia que `projectPoint` fallase en el centro, pero Detour devuelve el poligono mas cercano de los que tocan la caja de busqueda (aqui uno del borde): ahora mira la distancia |
| `CramionShaderTests` | 29, 0 fallos. Nuevas (10): constantes 20/21 y binding 6 en `terrain.frag`, binding 6 en `terrain_shadow.frag`, faldon (location 4) en `terrain.vert`, binding 6 en `grass_cull.comp`; en el SPIR-V normal y en el del modo compatible |
| `CramionApiWorldApiTests` | 87, 0 fallos. Nuevas (12): tabla `Terrain` sin terrenos, `setHole`/`isHole`/`clearHoles`, colision rehecha, fuera del terreno, tapar, y vuelta a los agujeros de la escena al parar |
| `CramionPhysicsTests` | 174, 0 fallos |
| `CramionSceneChangeTests` | 63, 0 fallos |
| `CramionScriptingTests` | 40, 0 fallos |
| `CramionNativeApiTests` | 37/37 |
| `CramionMeshTests` | 199, 0 fallos |
| `CramionCoroutineTests` (compila el SDK con el `Api.gen.h` nuevo) | 35, 0 fallos (el SDK con `namespace Terrain` compila con `-Wall -Wextra` sin avisos) |
| `CramionFeatures21Tests` | 240 de 242: los dos fallos son del lightmapper («(d) cada carta con su densidad», cartas a 1.27 y 1.34; «con un rebote mas, aumenta», 0.651 frente a 0.652) y ya fallaban en la base `dd0e5ca` (los mismos valores en `NOTAS-RM-ci.md` y `NOTAS-RM2-ci.md`). No usan terreno |

Sin ejecutar: las pruebas con GPU o ventana (prohibidas aqui), la compilacion de Android y el `ctest -L rapidos` completo (solo las suites que tocan terreno, fisica, navegacion, escena y scripts).

## Pendiente (y por que)

- **Trazado de rayos** (path tracing, GI y reflejos por rayos): el terreno de la escena de rayos (`VulkanRendererRayScene.cpp`, malla remuestreada a `kTerrainMaxCells`) no tiene agujeros: en los reflejos y la GI por rayos el agujero se ve tapado. Hace falta quitar los triangulos con la misma regla en una rejilla remuestreada (otro archivo compartido grande) y verlo en GPU; no se hizo a ciegas.
- **Convertir en Terreno grande** y la importacion a teselas no llevan los agujeros (las alturas se remuestrean a otra rejilla; la mascara habria que remuestrearla igual). Las teselas no cosen los agujeros de su borde con la vecina: el pincel y `Terrain.setHole` pintan las dos (mismo circulo en el mundo), pero `paintHoles` en C++ sobre una sola tesela deja distinto el vertice compartido.
- **Otras consultas de altura** que no miran los agujeros (se apoyan en la superficie como si no hubiera agujero): `RenderSync::groundHeight` (efectos), el fuego (`Fire.cpp`), las splines (`Spline.cpp`), el generador de casas y aldeas y colocar agua, fuego o splines en el editor. Los rayos del terreno, la fisica, la NavMesh, la hierba y el follaje si los miran.
- **Precompilacion**: las variantes de la pipeline se crean en el hilo principal la primera vez que un terreno las pide (un tiron de unos milisegundos al abrir el primer agujero o activar el triplanar o la mezcla por altura) y no van a la cache de pipelines del motor.
- **Mascara por vertice** (no por celda): un agujero sigue la rejilla de las alturas (1 m en un terreno de 1024 m con 1025 alturas) y el contorno es el de los triangulos; para bocas mas finas, una malla encima.
- El mapa de altura de una capa se lee a 512x512, como las demas texturas de las capas.
- Triplanar en el modo compatible: **biplanar** (fallback documentado en el manual: dos proyecciones como mucho).

## Riesgos

- **Formato**: un `.crterrain` con agujeros (version 2) no lo abre un motor anterior a esta rama ("Archivo no valido"). Sin agujeros se sigue guardando en la version 1, byte a byte la de antes (probado). Quitar todos los agujeros y guardar lo devuelve a la version 1.
- **Early-Z**: la variante con agujeros hace `discard`: ese terreno pierde el early-Z (los demas no). El `discard` va al final de `terrain.frag`, tras escribir el G-buffer, para no dejar sin derivadas al cuadro 2x2 (writeSurface las usa).
- **Faldones**: se quitan donde a algun lado del borde hay agujero en ese punto (derivadas de la uv para saber que eje cruza el faldon). Donde solo el tercer vertice de un triangulo del borde es agujero puede asomar un trozo de faldon bajo el borde: revisar en GPU.
- **Rayos con agujeros**: con agujeros el terreno es una lamina: un rayo que empieza debajo de la superficie ya no cuenta como impacto inmediato (antes si). Solo en terrenos con agujeros.
- **Scripts y Play**: al parar vuelve la mascara de antes del primer cambio de un script; un trazo del pincel del editor hecho en Play despues de ese cambio tambien se deshace al parar. El `.crterrain` queda marcado con cambios (se reescribe igual al guardar).
- **Primer agujero de un terreno**: imagen R8 nueva, a cero en el siguiente `recordUploads`, y sets de descriptores nuevos (los de antes se retiran unos frames, como al cambiar de capas). Hasta que esta a cero no se lee (`holesReady`). Sin probar con la validacion en GPU.
- **UBO del terreno**: `grass_cull.comp` declara ahora el bloque `TerrainParams` entero (antes acababa en `layer_extra`): si otro bloque toca ese UBO, hay que mantener los tres shaders y `GpuTerrainParams` a la par (static_assert).
- **SDK de C++**: `namespace Terrain` nuevo dentro de `cramion` (como `Physics`, `Audio`, `Steam`...): un script de usuario con su propio tipo global `Terrain` y `using namespace cramion;` tendria una ambiguedad al compilar. No hay ninguno en las plantillas ni en los proyectos de `Cramion Projects` (Horizonz, LastRide).
- **Sin ver en GPU**: nada de lo visual (descartes, faldones, sombras, triplanar, biplanar, mezcla por altura, variantes de pipeline) se ha visto todavia; las pruebas comprueban la CPU, la colision, la NavMesh, la API y el SPIR-V.

## Que probar a mano (GPU / editor)

1. **Agujeros en el editor**: terreno nuevo, herramienta *Agujeros*: abrir, tapar con `Mayus`, deshacer y rehacer, *Quitar todos los agujeros*. Guardar la escena y reabrirla (con agujeros el `.crterrain` pasa a la version 2; al quitarlos todos y guardar, a la 1).
2. **Render**: mirar un agujero de cerca y de lejos (cambios de LOD): borde nitido sin grietas, sin faldones colgando dentro, sombras del sol y de luces locales con el agujero, hierba de la GPU sin briznas dentro, follaje (*Vegetacion*) sin arboles dentro. Vista *Wireframe* (variante de lineas).
3. **Play**: un personaje o un Rigidbody cae por el agujero; la vista de la NavMesh lo rodea; raycast de la fisica.
4. **Triplanar**: capa de roca en un acantilado con nitidez 1, 4 y 16, con y sin normal map; en llano debe verse igual que sin triplanar.
5. **Mezcla por altura**: hierba + roca con *Altura...* (mapa en gris), contraste 0 / 0.6 / 1, escala y desplazamiento; *Altura en el alfa* con una textura que tenga alfa; un Terreno grande con la mezcla.
6. **Modo compatible**: `CRAMION_VK_COMPAT=1` (y en Android): agujeros, biplanar y mezcla por altura; sin errores de descriptores.
7. **Scripts**: `Terrain::setHole(position(), 3.0f)` en Play; al salir de Play el agujero desaparece y los que tenia la escena siguen.
8. **Teselas**: pintar un agujero sobre el borde de dos teselas de un Terreno grande; descargar y volver a cargar esas teselas.
9. **Rendimiento**: una escena de 2.8.0 con terreno (sin nada de esto): mismo tiempo de GPU del terreno en Insights.
10. **Validacion de Vulkan** sin errores al abrir el primer agujero, al quitar todos y al cambiar de capas con agujeros.

## Revision

Revision independiente de `git diff main...v3-terreno` (hasta `53c7a2d`): logica, compatibilidad hacia atras (escenas, prefabs, `.crdata`, `.crterrain`, mundos, Horizonz), sincronizacion de Vulkan, fugas, coste sin usarlo, casos limite y pruebas. Lo arreglado va en el commit de la revision; lo demas se reviso y se queda como estaba.

### Arreglado

1. **El primer agujero ataba una imagen sin layout** (`TerrainPass.cpp`). `updateHoles` creaba la mascara R8 y reescribia en el acto los sets con ella, pero la imagen sigue en `UNDEFINED` hasta el clear del siguiente `recordUploads`. `drawFrame` captura las sondas (`captureProbeFace`: `prepareView` y su propio envio, sin `recordUploads`) antes de grabar el frame, asi que en el frame del primer agujero una captura dibujaba con ese set. `terrain.frag` y `grass_cull.comp` usan el binding 6 de forma estatica aunque `holesReady` sea falso, y la validacion de Vulkan comprueba el layout de esos bindings (en la practica no se leia). Ahora `writeDescriptors` solo pone la mascara cuando ya esta a cero (`holes_needs_clear == false`; hasta entonces, las alturas, como un terreno sin agujeros), los sets nuevos se piden en `recordUploads` justo despues del clear (antes de que el frame ate ningun set del terreno) y `prepare()` lo reintenta si entonces no habia descriptores.
2. **Tapar el ultimo agujero no rehacia las sombras de las luces locales** (`VulkanRenderer.h`, compartido: una linea). `updateTerrainHoles` solo invalidaba las cascadas. Abrir o cambiar agujeros sube la mascara y `recordUploads` marca `local_static_dirty_`, pero quitar el ultimo (`holes == nullptr`) no sube nada, y `localSignature` no mira los agujeros: el mapa de sombra estatico de una luz local seguia con el agujero. Ahora llama a `staticGeometryChanged()` (cascadas, luces locales y path tracing), como los voxeles.
3. **`terrain::raycast` cambiaba sin agujeros** (`TerrainTools.cpp`). La biseccion nueva tomaba el lado de partida de `previous_above > 0`: un rayo que empieza justo en la superficie (`above == 0`, p. ej. desde un punto de `heightAt`) y baja convergia al final del primer paso (medio texel mas alla) en vez de a su origen, como en 2.8. Sin agujeros vuelve a ser exactamente la biseccion de `main`. Con agujeros, la superficie misma cuenta como arriba (`up()`): ese rayo la toca en su origen (antes de la revision no tocaba nada).
4. **`discard` atado a la constante** (`terrain.frag`): `if (kTerrainHoles && hole) discard;`. Con `glslc`, `spirv-opt --freeze-spec-const -O` y `spirv-val`, las cuatro variantes (20/21) en SPIR-V 1.6 y en el compatible (1.0) son validas y el `discard` solo queda en las de agujeros. spirv-opt ya lo quitaba antes propagando `hole`; ahora no depende de que lo haga el compilador del driver (sin `discard`, el terreno conserva su early-Z).
5. **Editor** (`EditorTerrain.cpp`): la herramienta Agujeros (sin caida) ya no dibuja el circulo interior de la caida. Los botones *Textura...*, *Normal...* y *Altura...* de una capa llevan id propio (`##` + etiqueta): con la misma imagen como color y como altura los dos botones tenian el mismo id, y el *Quitar* del clic derecho podia vaciar el otro.

### Pruebas anadidas

- `CramionTerrainTests` (+5): un `.crterrain` v2 cortado a mitad de la mascara no se lee y no toca lo que habia; un rayo desde la superficie, con y sin agujeros (el de sin agujeros falla con el codigo anterior, que daba el punto medio texel mas alla); un `Terrain` de una escena de antes (JSON sin los campos nuevos, tampoco en las capas) se lee con todo lo nuevo apagado.

### Pruebas de la revision

Compilado con `compila.sh` en `build-rm`: `CramionTerrainTests`, `CramionShaderTests`, `CramionNavigationTests`, `CramionApiWorldApiTests` y `CramionEditor` (con `CramionPlayer`, del que depende), sin errores ni avisos nuevos (`terrain.frag` y su version compatible, recompilados). En silencio (`bajo.sh`), una a una:

| Prueba | Resultado |
|---|---|
| `CramionTerrainTests` | 175 comprobaciones, 0 fallos (170 + las 5 nuevas) |
| `CramionShaderTests` | 29, 0 fallos (variantes, binding 6, sombra y faldon, normal y compatible) |
| `CramionNavigationTests` | 49, 0 fallos |
| `CramionApiWorldApiTests` | 87, 0 fallos |

Ademas, a mano con las herramientas del Vulkan SDK: `glslc` de `terrain.frag` (normal y `-DCRAMION_COMPAT=1`), especializado con `spirv-opt --set-spec-const-default-value --freeze-spec-const -O` en las cuatro combinaciones de 20/21 y `spirv-val` de cada una: validas; el `discard` solo en las de agujeros.

### Correcciones a estas notas

- *Pendiente / Precompilacion*: las variantes **si** pasan por la cache de pipelines del dispositivo (`compat::makeGraphicsPipeline` usa `device.pipelineCache()`, que se guarda en disco). El tiron es la primera vez en cada maquina y driver; lo que falta es crearlas al cargar, no la cache.
- *Riesgos / Primer agujero de un terreno*: los sets nuevos ya no se piden en `updateHoles`, sino tras el clear (punto 1).
- *Riesgos / Rayos con agujeros*: ademas, un rayo que empieza justo en la superficie la toca en su origen, con y sin agujeros.

### Pendiente y riesgos que anade la revision

- **Fluidos**: el suelo de la simulacion (`Fluid.cpp`, `data->sample`) no mira los agujeros: el agua pasa por encima. Va con *Otras consultas de altura*.
- **`Terrain.setHole` muy seguido**: cada llamada que cambia algo hace `commitCollision`: el `HeightFieldShape` del terreno entero se rehace (en un hilo de fondo), y la NavMesh y la hierba vuelven a leer el terreno. Para cavar poco a poco, mejor agrupar los cambios que llamarlo cada frame.
- **Jolt con agujeros**: el campo va con `res` (2^n+1) muestras en vez de 2^n. Jolt lo redondea a su bloque y, al construirlo, calcula los rangos como si tuviera la siguiente potencia de 2 de bloques: para 1025 alturas, una tabla temporal de 1024^2 rangos (unos 4 MB) en vez de 512^2, en el hilo de fondo. La forma que queda ocupa casi lo mismo.
- **Validacion de Vulkan** sin probar en GPU (como todo lo visual): abrir el primer agujero con una sonda de reflexion en la escena, quitar todos y cambiar de capas con agujeros.
- **Al integrar con `rm2-capas`**: esa rama tambien toca `TerrainPass.cpp` en los mismos bucles (`recordGBuffer` y `recordShadow` filtran por `render_layers`; aqui eligen la pipeline de cada terreno), `TerrainPass.h`, `Terrain::reflect`, `TerrainGrid::reflect` y `applyGridSettings`. Hay que quedarse con las dos cosas: el filtro de capas y la pipeline por terreno.

### Revisado sin cambios

- La regla de triangulos es la misma en la CPU (`holeAtGrid`), en la GPU (`terrain_holes.glsl`) y en Jolt (`HeightFieldShape::GetPosition`). `.crterrain` v1 byte a byte y v2 (secciones, bits; si falla la lectura, nada cambia). Fotos y copia al escribir; colision, NavMesh (celdas que tocan un agujero), follaje y hierba; los disparadores de rehacer (`collisionVersion`).
- El UBO (`GpuTerrainParams`, 592 B, static_assert) frente a los tres shaders; triplanar con normales whiteout y biplanar de Quilez en el compatible; recursos del modo compatible dentro de los minimos; el empaquetado de Android lleva `terrain_shadow.frag.spv`.
- La tabla `Terrain` de los scripts frente a la vida del `TerrainStore`, la vuelta al parar y el SDK.
- Sin agujeros ni triplanar ni mezcla por altura: la pipeline, los sets (binding 6 = las alturas) y las subidas son los de antes, y no hay mascara.
- Las pruebas nuevas comprueban lo que dicen, y ninguna comprobacion que ya existia se relajo.
