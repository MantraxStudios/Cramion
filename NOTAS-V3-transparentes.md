# Notas del bloque TRANSPARENTES (rama v3-transparentes)

ROADMAP 3.1: "Niebla en froxels para transparentes" y "Orden entre familias de
transparentes / OIT". Todo va apagado por defecto: con las tres CVars nuevas en
su valor de fabrica el motor dibuja exactamente lo mismo que antes (mismos
pases, mismo orden, mismos colores). **Nada de lo visual se ha visto en GPU ni
en el editor** (en esta tanda no se puede abrir ninguna ventana): solo compila,
pasan las pruebas de consola y los shaders se validan en sus dos variantes.

## Entrada para el CHANGELOG (estilo de CHANGELOG.md)

### Transparentes: niebla comun, orden entre familias y OIT
- **Niebla en todo lo transparente** (`render.FogOnTransparents`, 0 por defecto = como antes): las particulas, los VFX, los sprites, el vidrio, los `.crshader` con `domain transparent` y el agua leen la misma niebla que lo opaco desde un set comun (`TransparentFog.h`, `transparent_fog_common.glsl`; el ultimo set del layout de cada pasada). `1` = la niebla de altura/distancia de `lighting.frag` (misma formula estable y mismo color: luz media del cielo por sus armonicos, halo hacia el sol y minimo nocturno); `2` = ademas la luz volumetrica hasta cada fragmento. Cada familia la mezcla segun su mezcla: lo que tapa (alfa, vidrio) recibe la luz de la niebla; lo aditivo solo se apaga. Las vistas sin luz del editor (Unlit, Wireframe, depuracion de lightmaps) no llevan niebla.
- **Luz volumetrica en froxels** (modo 2): `volumetric_froxels.comp` integra la MISMA luz que `volumetric.frag` (polvo, volumenes de niebla, sol con sus cascadas, cielo y luces locales) en un volumen de 160 x 90 columnas x 64 rebanadas exponenciales (0,25 a 250 m, RGBA16F, unos 7 MB que solo se reservan la primera vez que se pide). Comparte el codigo con `volumetric.frag` (`volumetric_common.glsl`; el SPIR-V de `volumetric.frag` sale identico) y copia cada frame los descriptores de su set. Solo con la luz volumetrica activa y camara en perspectiva; el **modo compatible** se queda en la niebla analitica (su set no tiene el volumen).
- **Orden entre familias** (`render.TransparentSort`, apagado): el vidrio, los sprites, las particulas y los VFX se dibujan en un solo renderizado y ordenados juntos de atras adelante (`TransparentOrder.h`): las piezas gruesas (cada submalla de vidrio, cada lote de sprites, cada efecto del VFX Graph) se mezclan por distancia sin cambiar su orden interno, y las particulas caen en su hueco entre ellas (busqueda binaria sobre los minimos acumulados, reparto estable). El humo detras de una ventana ya no se pinta encima del cristal. La clave es la distancia a la camara; con una camara ortografica, la profundidad a lo largo de la vista (en 2D todo lo del mismo plano empata). A igual clave, el orden de siempre. El vidrio con transmision recibe una copia nueva de la escena cuando hay algo dibujado entre dos tandas de vidrio (hasta 4 por vista). El agua y los liquidos van antes que todo (ahora el vidrio va detras del agua).
- **OIT opcional** (`render.Oit`, apagado; nunca en el modo compatible): weighted blended OIT (McGuire y Bavoil 2013) para las particulas de mezcla alfa y los VFX de mezcla alfa y premultiplicada (`OitPass.h`): se suman sin ordenar en un acumulado RGBA16F (rgb = suma de c a w, a = producto de 1 - a) y un peso R16F, los dos con la misma mezcla (no hace falta `independentBlend`), y `oit_composite.frag` los compone una vez sobre la imagen HDR (tambien su cobertura en la mascara reactiva). Los VFX opacos van antes y lo aditivo despues. Unos 10 bytes por pixel que se liberan al apagarlo. Con el orden comun tambien encendido, el vidrio y los sprites van ordenados y las particulas y los VFX por el OIT, despues.
- Pruebas: `CramionTransparentTests` (nueva: mezcla de piezas, huecos contra fuerza bruta, reparto estable, tandas de dibujo, rebanadas de los froxels, la mezcla del OIT en un pixel) y `CramionShaderTests` (cada transparente declara el set de la niebla donde lo enlaza su pasada, el volumen solo fuera del modo compatible, el OIT solo fuera del modo compatible). Manual: `docs-src/pages/transparentes.html`.

## Archivos tocados

Nuevos:
- `CramionFX/include/CramionFX/vk/TransparentFog.h`, `CramionFX/src/vk/TransparentFog.cpp`: el set comun de la niebla (UBO por frame, irradiancia del cielo, volumen de froxels) y el compute de los froxels.
- `CramionFX/include/CramionFX/vk/TransparentOrder.h`: el orden entre familias (solo cabecera, sin Vulkan: lo prueban las pruebas de consola).
- `CramionFX/include/CramionFX/vk/OitPass.h`, `CramionFX/src/vk/OitPass.cpp`: destinos y composicion del OIT; `oitWeight` (referencia en la CPU del shader).
- `CramionFX/src/vk/VulkanRendererTransparents.cpp`: lo transparente del renderizador (crear/liberar, `applyTransparents` al empezar el frame, datos de la niebla, froxels, `recordSortedTransparents`, `recordOitTransparents`).
- Shaders: `transparent_fog_common.glsl`, `volumetric_common.glsl` (lo de `volumetric.frag`, movido tal cual), `volumetric_froxels.comp`, `oit_common.glsl`, `oit_composite.frag`.
- `CramionCore/src/ecs/RenderSyncTransparents.h/.cpp`: las tres CVars y su paso al renderizador.
- `CramionCore/tests/TransparentTests.cpp` (registrada en `CramionCore/CMakeLists.txt` y `cmake/CramionTests.cmake`).
- `docs-src/pages/transparentes.html` (registrada en `docs-src/pages.json`, grupo Graficos, al final).

Compartidos (cambios pequenos y localizados, lo nuevo al final):
- `VulkanRenderer.h`: dos includes y un bloque al final de la clase (palancas publicas y lo privado de lo transparente).
- `VulkanRenderer.cpp`: crear/destruir la niebla, `updateTransparentFog` tras escribir las luces, `applyTransparents` al empezar el frame, los froxels al final de `recordVolumetricPass`, el set de la niebla en el vidrio, `recordGlassPass` partido en `prepareGlassDraws` + `drawGlassRange` (mismo resultado), y en `recordCommandBuffer` las dos ramas nuevas (orden comun y OIT) que sustituyen a sus pasadas solo si estan encendidas.
- `VulkanRendererVfx.cpp`: `recordVfxPass` partido en `prepareVfxDraws` + dibujo (mismo resultado).
- `ParticlePass`, `SpritePass`, `VfxPass`, `WaterPass`, `SkinnedPass` (layout del vidrio): el set de la niebla como ultimo set; dibujo por tramos (orden comun) y pipelines del OIT.
- Shaders comunes: `particle.frag`, `sprite.frag`, `vfx.frag`, `water.frag`, `transparent_fog.glsl` (vidrio y `.crshader` transparentes), `volumetric.frag` (solo pasa a incluir `volumetric_common.glsl`).
- `IblProbe.cpp`: el buffer de armonicos tambien como uniform (uso y barrera).
- `RenderSync.cpp`: un include y una llamada (`syncTransparentSettings`).
- `CramionCore/tests/ShaderTests.cpp`: dos secciones nuevas al final.

## CVars

| CVar | Tipo | Defecto | Que hace |
|---|---|---|---|
| `render.FogOnTransparents` | int 0..2, guardada | 0 | 0 como antes; 1 niebla de altura/distancia en todo lo transparente; 2 ademas la luz volumetrica en froxels (en el modo compatible, como 1) |
| `render.TransparentSort` | bool, guardada | false | Vidrio, sprites, particulas y VFX ordenados juntos por distancia |
| `render.Oit` | bool, guardada | false | Weighted blended OIT para particulas y VFX de mezcla alfa (no en el modo compatible) |

## API nueva (C++, `cramion::gfx`; sin API de scripts: las CVars se cambian con `CVars::set`)

- `VulkanRenderer::setTransparentFogMode/transparentFogMode`, `setTransparentSort/transparentSort`, `setOitEnabled/oitEnabled`.
- `TransparentFog` (set y volumen), `GpuTransparentFog` (192 B, std140), `GpuFroxelPush` (48 B de push constants), `TransparentFogMode`.
- `TransparentOrder.h`: `TransparentFamily`, `TransparentPiece`, `TransparentRun`, `TransparentSortKey` (revision), `transparentDrawsBefore`, `mergeTransparentPieces`, `TransparentGaps`, `bucketByGap`, `planTransparentRuns`.
- `OitPass`, `oitWeight`, `kOitMaxColor`, `kOitMaxWeight`.
- `ParticlePass::prepare(..., gaps, key)` (parametros opcionales; `key` era `eye` antes de la revision), `gapCounts`, `recordGap`, `createOitPipeline`, `recordOit`, `recordAdditive`, `hasAlpha`, `setFog`.
- `SpritePass::recordBatches`, `batchDistances(frame, key, out)`, `setFog`; `VfxPass::recordDrawRange`, `drawDistances(frame, key, out)`, `OitSubset`, `ensureOitPipelines`, `hasSubset`, `recordDrawSubset`, `setFog`; `WaterPass::setFog`.
- Nombres de pase nuevos (solo con su CVar encendida): `Transparentes (orden comun)` y `Transparentes (OIT)`, en el orden de grabacion (tras `VFX Graph`). Con los valores de fabrica la lista de pases y su orden no cambian (regla de MEJORA.md).

## Pruebas y resultado

Compilado con `v3-tanda/compila.sh` en `build-rm` (clang++ Release; Windows):
`CramionFX_shaders CramionCore CramionShaderTests CramionTransparentTests`, sin
errores. En los archivos tocados no sale ningun aviso nuevo (los que salen ya
estaban: `getenv`, `VfxPass.cpp:2301`, `VulkanRenderer.cpp:9911`,
`RenderSync.cpp:295`). Tras la ultima barrera de los froxels se recompilo
`CramionCore CramionShaderTests CramionTransparentTests` y se repitieron las dos.

Ejecutadas con `v3-tanda/bajo.sh` (una a una, en silencio, sin GPU ni ventana):

- `CramionTransparentTests`: **30 comprobaciones, 0 fallos**. Mezcla de las
  piezas gruesas (4), huecos de las particulas (7, la busqueda binaria contra
  fuerza bruta en 400 casos al azar), reparto estable por hueco (3), tandas de
  dibujo (5, el humo de detras antes que la ventana; tandas <= 2 x piezas + 1 en
  200 casos), niebla (5: `GpuTransparentFog` de 192 B std140, push de los
  froxels <= 128 B, el modo compatible sin volumen, el borde de cada rebanada en
  el centro de su texel, la primera rebanada acaba poco despues de "cerca") y OIT (6: una capa = mezcla alfa, dos capas en
  cualquier orden dan lo mismo, lo cercano pesa mas, opacidad 0 no cambia nada,
  el peso acotado, 30 capas al maximo no desbordan el half float).
- `CramionShaderTests`: **39 comprobaciones, 0 fallos** (19 de antes + 20
  nuevas): `particle`, `sprite`, `vfx`, `glass` y `water` con el set de la
  niebla donde lo enlaza su pasada y el volumen de froxels, y en el modo
  compatible solo la niebla analitica (10); `volumetric_froxels.comp` con los
  bindings de `volumetric.frag` y el volumen (binding 10), tambien compila en
  el modo compatible; `volumetric.frag` sigue con sus 10 bindings; un
  `.crshader` transparente compila con la niebla comun (set 3); OIT:
  `particle.frag` y `vfx.frag` con la constante y la salida del peso (sin ellas
  en el modo compatible) y `oit_composite.frag` en las dos variantes.
- Por ctest: `ctest -R "^(CramionShaderTests|CramionTransparentTests)$"`
  -> 2/2 pasan (etiqueta `rapidos`).
- Antes de compilar, cada SPIR-V nuevo o tocado se comprobo tambien a mano con
  `glslc` (`--target-env=vulkan1.3 -O` y `--target-env=vulkan1.0 -O
  -DCRAMION_COMPAT=1`): las mismas expectativas que las pruebas.

No se ha ejecutado nada con GPU (ni el editor, ni Play, ni el player, ni la
capa de validacion).

## Pendiente y por que

- **Verlo en GPU y en el editor**: prohibido abrir ventanas en esta tanda. Nada de lo visual esta visto: colores de la niebla en lo transparente, froxels, orden y OIT. Ver "Que probar a mano".
- **Fuego y humo volumetricos, lluvia/nieve y liquidos** no leen la niebla comun ni entran en el orden comun: tienen pasadas propias con su propio aspecto (los liquidos y el agua van antes que el orden comun, el fuego y la lluvia despues, como siempre). Siguiente paso natural: el mismo set en `FirePass`, `PrecipitationPass` y `FluidPass`.
- **El orden es por piezas, no por pixel**: un vidrio enorme alrededor de una particula, dos VFX que se cruzan o un lote de sprites largo pueden seguir en el orden equivocado. Dentro de un efecto del VFX Graph el orden es el de siempre.
- **OIT**: no incluye el vidrio (necesita la copia de la escena) ni los sprites (orden de capas en 2D). Los VFX opacos (no escriben depth) se dibujan antes: uno opaco delante del humo queda detras. Nunca en el modo compatible (sus SPIR-V no llevan la segunda salida).
- **Sondas, capturas y vista alambre** siguen el camino de siempre (`capturing_`/Wireframe no usan ni el orden comun ni el OIT).
- `docs/manual` sin regenerar (lo pide la tanda). CramionEditor y CramionPlayer no se han compilado (no se toca su codigo; si `VulkanRenderer.h`, con cambios solo anadidos).
- **Android** sin compilar en esta tanda (solo `build-rm` de Windows). Los archivos nuevos de CramionFX y los shaders entran por los globs de su `CMakeLists.txt` (sin tocarlo); los shaders compilan en el modo compatible.

## Riesgos

- **Layouts con 4 sets** (vidrio, `.crshader` transparentes y agua): justo el minimo garantizado de `maxBoundDescriptorSets`. Ningun dispositivo baja de 4, pero no queda sitio para un quinto.
- **Salida extra en `particle.frag` y `vfx.frag`** (localizacion 1, el peso del OIT) solo fuera del modo compatible: con el OIT apagado no se escribe (constante de especializacion falsa) y no hay destino; es legal en Vulkan, pero la validacion podria avisar de la salida sin destino.
- **Copia de descriptores**: el compute de los froxels copia los 10 bindings del set de `volumetric.frag` de ese frame; si un dia ese set deja algun binding sin escribir, la copia tambien.
- **Sincronizacion de los froxels**: el compute lee en compute las sombras (cascadas y locales) y los armonicos del cielo, que antes solo leian fragment shaders; lleva su propia barrera antes del dispatch (encadenada a las de las sombras) y otra despues hacia los fragment shaders. Razonada con la especificacion, no pasada por la validacion de sincronizacion (ver "Que probar a mano", punto 7).
- **Coste**: los froxels son una fraccion de la luz volumetrica (14.400 hilos, unos 60-120 tramos por columna); el orden comun anade un reparto en la CPU por particula y hasta 3 copias mas de la escena para el vidrio por vista; el OIT dos destinos a pantalla completa y una pasada de composicion. Encender los froxels o el OIT para la GPU una vez (`waitIdle`) al crear sus recursos.
- **Cambio visible con el orden comun**: el vidrio pasa a dibujarse despues del agua (ventana con un lago detras: ahora bien; vidrio sumergido visto a traves de la superficie: ahora encima del agua, antes bien).
- **El buffer de armonicos del cielo** ahora tambien es uniform (`IblProbe`): uso y barrera ampliados; sin cambio con la niebla apagada (se enlaza igual).
- **Pases nuevos en el perfilador** solo con las CVars encendidas; con el orden comun las marcas "Vidrio", "Sprites 2D", "Particulas" y "VFX Graph" miden casi 0 o no salen (todo se cobra en "Transparentes (orden comun)"; con el OIT, las particulas y los VFX en "Transparentes (OIT)"). El reparto del coste de GPU por efecto del VFX Graph (`VisualEffect.cpp` lee el pase "VFX Graph") da 0 con cualquiera de las dos encendida.

## Que probar a mano (GPU / editor)

1. Escena con niebla del post-procesado alta (0,02) y particulas/VFX/sprites lejos: `render.FogOnTransparents` 0 -> 1 -> 2. Con 1 se funden con el fondo como las paredes; las chispas aditivas se apagan, no se vuelven grises. El vidrio y el agua con 0 deben verse exactamente igual que en 2.8.
2. Con luz volumetrica y un foco atravesando humo: con 2 el cono se ve tambien delante de las particulas. Mirar el coste en Insights (`Volumetrica`) y que nada parpadea al girar la camara (froxels de 160 x 90).
3. Camara ortografica y vista 2D: con 2 se queda en la niebla de 1 (sin rayas). Vistas Sin iluminacion y Alambre: sin niebla.
4. Humo (VFX y particulas) detras de una ventana con transmision: `render.TransparentSort` 0 (humo encima del cristal) -> 1 (a traves). Varias ventanas y humo entre ellas (copias de la escena). Arma en primera persona con vidrio: siempre delante.
5. Juego 2D con sprites en capas y particulas: con el orden comun el orden de capas no debe cambiar (todo a la misma profundidad = orden de siempre).
6. Dos emisores de humo que se cruzan: `render.Oit` 1 quita el parpadeo; chispas aditivas encima; un VFX opaco. Redimensionar la ventana con el OIT encendido (los destinos crecen al frame siguiente).
7. Con la capa de validacion de Vulkan (`EngineInfo::enable_validation`, sincronizacion incluida): sin errores con cada CVar encendida, en la vista de Escena y Juego a la vez, y al apagar el OIT (libera sus destinos). Tambien con el orden comun y en pantalla solo particulas o VFX de distorsion (la barrera del arreglo 4 de la revision).
8. Android / modo compatible (`CRAMION_VK_COMPAT=1` en el PC, o un movil): el modo 2 se comporta como 1, `render.Oit` no hace nada, todo lo transparente se ve como antes con 0.
9. VR: un ojo y el otro con niebla y orden comun (el volumen se integra por vista).

## Revision

Revision independiente de `git diff main...v3-transparentes` entero (41
archivos): errores de logica, compatibilidad hacia atras (escenas, prefabs,
`.crdata`, mundos, Horizonz), sincronizacion Vulkan, fugas, coste con todo
apagado, casos limite y pruebas que no prueban nada.

Se hizo en dos partes: la primera se corto el 04/12 con sus arreglos sin
commit (1 a 3); la segunda (06/12) los comprobo uno a uno, los compilo, paso
las pruebas y los dejo en el commit `738d956`, y termino la revision (4 y 5).

### Comprobado (sin cambios)

- **Con las tres CVars de fabrica no cambia nada**: mismos pases, mismo orden y mismos nombres (las dos ramas nuevas solo con su CVar; `oitUsable` sale en falso antes de mirar nada); `recordGlassPass` = `prepareGlassDraws` + `drawGlassRange` y `recordVfxPass` = `prepareVfxDraws` + dibujo hacen lo mismo que antes (misma oclusion, misma copia de la escena; cada tramo vuelve a enlazar pipeline, sets, buffers y viewport); con el modo 0 los shaders devuelven el color tal cual (`fogTransparent`) y el vidrio y el agua siguen su camino de antes. No se toca nada serializado: escenas, prefabs, `.crdata`, mundos y Horizonz no cambian (las CVars nuevas solo se guardan si se cambian).
- **`volumetric.frag`**: compilado desde `main` y desde la rama con los mismos argumentos que el CMake, el SPIR-V es identico byte a byte en las dos variantes (vulkan1.3 y compatible), como decian las notas.
- **Descriptores y vida de los recursos**: el set comun por hueco de frame; la copia de los bindings 0-9 del set de `volumetric.frag` (mismos tipos y cuentas) con el hueco ya esperado; el buffer de armonicos de `IblProbe` se crea una vez y se destruye despues de `destroyTransparents`; las pasadas no se rehacen en caliente (los pipelines del OIT no se quedan viejos); el OIT suelta sus destinos al apagarlo.
- **Sincronizacion**: las barreras de los froxels (la de entrada parte de los fragment shaders del uso anterior, tambien de otra vista en la misma cola; la de salida, compute -> fragment) y las del OIT. `froxels_this_view_` sale del mismo `volumetricActive()` que decide si se integra el volumen en esa vista: nunca se lee un volumen sin integrar.
- **Modo compatible**: sin volumen ni OIT; los limites por etapa caben (vidrio y agua: 8 UBO de fragmento y 4 sets).
- **Pruebas**: 30/30 y 39/39 como se decia; ninguna expectativa anterior de `ShaderTests.cpp` se toco ni se aflojo.
- **Varias vistas** (Escena y Juego a la vez, VR): cada vista se graba en su propio hueco de frame (`current_frame_`, con su fence), asi que el UBO de la niebla, su set y la copia de descriptores de los froxels nunca se reescriben con una vista anterior aun en vuelo.
- **Armonicos del cielo en el compute de los froxels**: la barrera de `IblProbe` solo llega al compute con rayos; la de entrada de los froxels (escrituras de compute -> lecturas de compute) lo cubre siempre.
- **Copias de la escena del vidrio en el orden comun**: cada `copySceneForTransparency` espera a las lecturas de la copia anterior (fragment -> copia) y vuelve a dejar el depth en solo lectura; las sondas, las capturas y la vista Alambre siguen el camino de siempre (`capturing_` / Wireframe).
- **SPIR-V**: `spirv-val` sin errores en `volumetric_froxels.comp`, `particle`, `vfx`, `sprite`, `glass`, `water`, `oit_composite` y `volumetric.frag`, en vulkan1.3 y en la variante compatible (vulkan1.0).

### Arreglado en la revision

1. **El orden comun cambiaba el orden de capas en 2D** (`render.TransparentSort`). La clave de todas las familias era la distancia euclidea a la camara; con una camara ortografica mirando al plano XY lo que esta en z = 0 NO empata: un sprite en una esquina quedaba "mas lejos" que una particula del centro, y el polvo o un VFX de un borde se colaban entre las capas de sprites (detras del primer plano). El manual y el punto 5 de "Que probar a mano" prometian lo contrario. Ahora la clave es `TransparentSortKey` (`TransparentOrder.h`): en perspectiva, la distancia de siempre; en ortografica, la profundidad a lo largo de la vista (como el modo por defecto de Unity), quitando las componentes casi nulas de la direccion (cos(90 grados) = -4e-8 en float) para que lo coplanar empate exactamente. La usan el vidrio (el centro de su caja; el arma en primera persona, la menor clave posible en vez de 0, que en ortografica no es la menor), los lotes de sprites (su esquina mas lejana), los VFX (`DrawItem::position`, nuevo) y el hueco de cada particula.
2. **OIT desbordado = pixel negro**: con muchas capas muy brillantes (por ejemplo 200 capas opacas de color 20 a 5 m, el centro de una explosion de mezcla alfa o premultiplicada) el acumulado RGBA16F llega a infinito y `oit_composite.frag` dejaba el pixel en negro. Ahora acota el acumulado y el peso a 65504 antes de dividir (un color saturado, del orden del de las capas); un NaN sigue dando negro.
3. **Manual y notas**: el manual decia que con el orden comun "lo que esta dentro del agua sigue como antes", pero el vidrio pasa a dibujarse despues del agua (un vidrio sumergido visto desde fuera se pinta encima de la superficie, como ya decian los riesgos): corregido, y explica que en 2D cuenta la profundidad. La entrada del CHANGELOG y la API de estas notas, al dia.
4. **Faltaba la barrera del depth con el orden comun y solo distorsion** (`recordSortedTransparents`). Si se preparaban particulas o VFX pero nada iba a la imagen HDR (solo los de mezcla Distorsion) y no habia vidrio ni sprites, salia sin barrera; `recordDistortionPass` usa el depth de la escena como adjunto sin la suya, porque cuenta con la de `recordParticlePass` / `recordVfxPass`, que la ponen aunque no dibujen nada. Ahora el orden comun tambien la pone en ese caso. Con la CVar apagada no cambia nada.
5. **Ayuda de la CVar y manual**: la descripcion de `render.TransparentSort` (la que sale en Ventana > Variables) dice que con camara ortografica se ordena por profundidad; el manual avisa de que, con el OIT, lo de opacidad 0 de un VFX premultiplicado (el brillo que solo suma luz) no se ve.

Pruebas nuevas en `CramionTransparentTests` (8): en ortografica todo lo del plano z = 0 empata, con la camara 2D del editor y con una girada por senos y cosenos (la prueba comprueba que el ruido esta de verdad en la matriz); lo de mas al fondo va antes; perspectiva = la distancia de siempre; vista rota -> distancia; una escena 2D (capas de sprites, polvo en un borde, VFX en una esquina) que con la profundidad da el orden de antes y que por distancia si lo cambiaba (asi la prueba distingue); y el OIT desbordado sale saturado y no negro (espejo en la CPU de la composicion).

### Pruebas tras la revision

Compilado con `v3-tanda/compila.sh` en `build-rm` (clang++ Release, Windows),
dos veces: con los arreglos 1 a 3, `CramionFX_shaders CramionTransparentTests
CramionShaderTests CramionCore` (EXIT 0; `CramionFX` ya estaba al dia con
ellos); con el 4 y el 5, `CramionFX CramionTransparentTests CramionShaderTests`
(EXIT 0: recompila `VulkanRendererTransparents.cpp` y
`RenderSyncTransparents.cpp`, sin avisos en ellos). Con `v3-tanda/bajo.sh`, una
a una, en silencio y sin GPU, tras cada compilacion:

- `CramionTransparentTests`: **38 comprobaciones, 0 fallos** (las 30 de antes y
  las 8 nuevas de la revision).
- `CramionShaderTests`: **39 comprobaciones, 0 fallos** (los `.spv` recompilados
  con el `oit_composite.frag` nuevo, en las dos variantes).
- `ctest -R "^(CramionShaderTests|CramionTransparentTests)$"`: 2/2 (etiqueta
  `rapidos`).
- `spirv-val` (`--target-env vulkan1.3`, y `vulkan1.0` en `shaders/compat`) sin
  errores en los ocho shaders nuevos o tocados.

Nada con GPU, ventana ni editor (prohibido en esta tanda). El arreglo 4 es
grabacion de comandos de Vulkan: no tiene prueba de consola posible; queda en
el punto 7 de "Que probar a mano".

### Lo que queda (sin arreglar)

- **2.5D en perspectiva**: con camara en perspectiva y todo en un plano sigue la distancia euclidea (como Unity por defecto): el polvo de un borde puede quedar entre capas. Si hiciera falta, un modo de eje de orden (como el `TransparencySortMode` de Unity).
- Dentro de los VFX el orden sigue siendo el de siempre (por distancia), tambien en ortografica; dentro del vidrio, por la distancia al centro de su caja.
- Si crear el OIT o los froxels falla una vez (`oit_failed_`, `froxels_failed_`) no se reintenta hasta reiniciar el renderizador (solo avisa en la consola).
- Los tramos por hueco que calcula `ParticlePass::prepare` (posiciones en el buffer de vertices) no tienen prueba de consola; solo `bucketByGap`, que no necesita Vulkan.
- Sigue sin verse nada en GPU ni con la capa de validacion (igual que antes de la revision). CramionEditor y CramionPlayer sin compilar: `VulkanRenderer.h` solo cambia la firma de un metodo privado y las cabeceras de las pasadas, metodos que solo usa el renderizador.
- **OIT y VFX premultiplicados**: el peso del OIT va por la opacidad, asi que lo de opacidad 0 que solo suma luz se pierde con `render.Oit` (avisado en el manual). Arreglarlo pediria llevar esa parte al tramo aditivo (otra salida o un segundo dibujo).
- **Color de la niebla en lo transparente**: lo opaco multiplica la luz del cielo de su niebla por su visibilidad del cielo (`mix(0.08, 1, gi.a)` en `lighting_body.glsl`); lo transparente usa la del cielo abierto. Dentro de una cueva o una casa con niebla, el humo puede verse algo mas claro que las paredes de detras.
- El volumen de froxels (unos 7 MB) se queda reservado al volver a 0 o 1 hasta reiniciar el renderizador (el manual ya dice que se reserva la primera vez que se pide).
