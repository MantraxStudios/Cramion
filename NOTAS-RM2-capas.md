# RM2-capas: capas de render en todo, sondas con capas propias, viewmodel completo y sombras por rayos por capas

Rama `rm2-capas` (desde `main` dd0e5ca, 2.8.0 sin publicar). Segunda tanda: termina lo que `NOTAS-RM-capas.md`
(rama `rm-capas`) dejo pendiente. El trabajo se corto el 18/11 a medias (commit 86cb022, sin compilar); la sesion del
04/12 lo reviso entero, arreglo lo que estaba mal (ver *Revision*), anadio lo que faltaba (luces de Data Layers
ocultas, caches de sombras al cambiar capas), lo compilo y escribio el manual, y se corto (limite de uso) con las
ultimas pruebas sin commit. La del 06/12 lo cerro: segunda revision del diff entero, compilacion, todas las pruebas y
commit (ver *Cierre del 06/12*). Despues, una revision independiente del mismo dia arreglo dos invalidaciones que
faltaban (ver *Revision*).

Todo lo nuevo vale lo neutro por defecto: las escenas, prefabs, `.crdata` y juegos de antes se ven igual (todo en la
capa 0, camaras con "todas", sondas que ven lo de la camara, arma sin sombra ni VR). Sin CVars nuevas: lo que cambia
el comportamiento esta en campos que por defecto no hacen nada. El unico cambio sin campo es del editor: las luces de
una Data Layer oculta en la vista Escena ya no iluminan (en Play y en el juego no cambia nada).

## Entrada para CHANGELOG.md (dentro de "Capas de render, arma en primera persona y contornos de juego")

- **Capas de render en todo lo que se dibuja**: ademas del Mesh Renderer, *Capas de render* (`render_layers`, por
  defecto la capa 0) en **Particle System**, **Visual Effect** (VFX Graph, con sus subemisores), **Terreno** y
  **Terreno grande (teselas)** (con su hierba), **Vegetacion** (una para todo el bosque instanciado: la del bosque que
  manda), **Mundo de bloques** (con su agua), **Agua**, **Sprite Renderer**, **Tilemap** y **Decal** (el fuego, los
  fluidos, la lluvia y la nieve y la interfaz en el mundo siguen sin capas). La *Culling Mask* de cada camara (vista
  principal, Render Textures, cada ojo de VR) decide que se dibuja; lo que no ve sigue haciendo sombra. Las *Capas
  con sombra* de cada luz (sol, puntuales y focos) quitan tambien la sombra del terreno, los bloques y la vegetacion.
  Cambiar en marcha las capas de un Mesh Renderer, de un terreno o de los bloques vuelve a dibujar las sombras
  guardadas (cascadas del sol y mapas en cache de las luces locales).
- **Sondas de reflexion con capas propias**: la **Reflection Probe** colocada tiene su *Culling Mask* (todas por
  defecto, como en Unity) con la que se hornea; la sonda que sigue a la camara usa la de la camara salvo que la
  Camara active *Capas propias de la sonda* (y elija cuales). Con capas distintas de las de la camara, el escenario
  de esa captura se dibuja por la CPU (los lotes de la GPU estan hechos con la de la camara): mas caro, solo si se
  pide. Cambiar esas capas (o las de un terreno, los bloques o la vegetacion) recaptura la sonda.
- **Arma en primera persona completa**: *El arma proyecta sombra* (desde donde esta de verdad, en el sol y las luces
  locales; sin ella, como antes, no proyecta), *Arma tambien en VR* (con el casco: sin tocar el campo de vision, solo
  delante de todo, igual en los dos ojos) y el **Outline** del propio arma (con su profundidad comprimida). Lo
  transparente del arma (el cristal de la mira) ya iba delante de las paredes cercanas desde la revision de la
  primera tanda.
- **Sombras por rayos por capas**: las sombras por trazado de rayos respetan *Capas con sombra* (sol y luces locales)
  con tres bits libres de la mascara de instancia de la TLAS (la TLAS solo tiene 8 bits: ver *Pendiente*). Los
  bloques (que van por su rejilla de ocupacion, no por la TLAS) tambien.
- **Editor**: boton *Capas* en la cabecera de la vista Escena (vista previa de la culling mask: *Todas*, *Culling Mask
  de la camara principal* o *Elegidas a mano*; solo la vista Escena, no se guarda). Las **luces de una Data Layer con
  "Visible en el editor" apagado ya no iluminan** la vista Escena (antes se ocultaba su malla y su luz seguia; un sol
  oculto deja el del cielo). En Play no se oculta nada, como antes.
- Manual: pagina nueva *Capas de render* (culling mask, sombras y sondas por capas, arma en primera persona,
  contornos de juego, vista previa del editor y scripts).
- Las escenas de antes cargan igual (sin los campos nuevos: capa 0, sondas "como la camara" / todas). Pruebas: las
  nuevas de `CramionRenderLayersTests`.

## Revision de lo que quedo a medias (sesion del 04/12)

Bien encaminado y se queda: capas en particulas (listas paralelas solo si algun emisor esta fuera de la capa 0), VFX
(en `VfxPass::prepare`, solo el dibujo: la simulacion sigue), terreno y hierba (G-buffer, sombras, firma de las
cascadas), agua (cuerpos y agua de bloques, tambien el efecto de bajo el agua), sprites/tilemaps (copia filtrada solo
si hay algo que quitar), decals, bloques y vegetacion (dibujo y sombras del sol y locales), mascara de las sondas
(captura de la camara y horneado), copias de sombra del viewmodel, viewmodel en VR, contorno del viewmodel, mascaras
de la TLAS (`scene::rtInstanceMask`) y la vista previa del editor. Revisado tambien que las push constants que
reutilizan las sombras por rayos (`params.y/w`) solo las lee `rt_shadows.comp` (los pases temporal y espacial llevan
las suyas), que la mascara de una instancia que cambia rehace la TLAS y que solo la vista que se presenta captura la
sonda (con Escena y Juego a la vez y mascaras distintas, la firma no va y viene).

Arreglado:
- **La sonda no se recapturaba al cambiar sus capas** (la mayoria de los casos): `lightingSignature` metia cada
  mascara en dos mitades de 16 bits y `signatureChanged` compara con un 3 % relativo, asi que quitar la capa 0 de
  0xFFFF (1 de 65535) no contaba como cambio. Ahora va de 4 en 4 bits (`scene::appendLayerSignature`, con prueba:
  cualquier capa que entre o salga cuenta).
- **La sombra del arma tapaba la lluvia y el cielo**: las copias de sombra del viewmodel se dibujaban tambien en el
  mapa de la lluvia y en el de oclusion del cielo (que usan `recordActorShadows`). Ahora solo en las cascadas del sol
  y en las luces locales.
- **Cascadas del sol al cambiar las capas de los bloques o de la vegetacion**: van en la cache de lo estatico y solo
  se redibujaban al cambiar las capas del sol; ahora tambien si los bloques o la vegetacion entran o salen de ellas.
- **Mapas en cache de las luces locales al cambiar las capas de un terreno o de los bloques** (estaba en
  *Pendiente*): `TerrainPass::layersRevision` (sube cuando un terreno que ya estaba cambia de capas; una tesela nueva
  no cuenta) y las capas de los bloques invalidan los mapas de las luces locales.
- Los bits de las push constants de `rt_shadows.comp` salen de `scene::rtShadowLayerPush` (con prueba de que son los
  que lee el shader y de que quedan enteros exactos en un float).
- Las pruebas a medias no compilaban (`near` es una macro de `windows.h`, que llega por `VulkanRenderer.h`: se quita
  como en `InputTests.cpp`) y una esperaba mal: algo en las capas 9 y 10 a la vez, con el sol sin la 9 y las locales
  sin la 10, si hace sombra de las dos (cada luz ve una de sus capas; es la regla de siempre, la de la camara). El
  caso "fuera de las dos" usa ahora una capa que ninguna ve, y hay una comprobacion de la regla.

## Cierre del 06/12

Lo que quedo sin commit el 04/12 (las pruebas de arriba y estas notas) era igual al respaldo
`v3-tanda/respaldo-0612/Cramion-rm2-capas.patch` y se queda (commit 2dddf54). Segunda revision del diff entero
`main...rm2-capas`, sin cambios de codigo: lo que hay esta bien. Comprobado en particular:
- Mascaras de la TLAS frente a cada rayo: los personajes con sombra llevan tambien el bit del escenario (0x11), asi
  que fuera solo de las locales (0x80) siguen en los rayos del sol como antes; los arboles, que el sol no traza, van a
  0x40 si las locales con capas los quitan; los "sin sombra" (0x08) no cambian. La GI, los reflejos, las sondas por
  rayos y el path tracing trazan con `kMaskAll` (o `kMaskAll & ~kMaskNoShadow`): ven las instancias con los bits
  nuevos igual que antes.
- `params.y/w` de las push constants de `rt_shadows.comp` (las puntuales con capas propias): en `rt_common.glsl` solo
  las lee `hitRadiance` (GI y reflejos, que llevan sus propias push constants) y `rt_shadows.comp` no la llama.
- Un cambio de mascara de una instancia rehace la TLAS entera (`RayTracing::setInstances` compara todo menos el
  transform) y los arboles se vuelven a elegir (`rt_tree_layer_key_`). Las mascaras se calculan en `updateActors`
  antes de `prepareRayTracingScene` (terreno y arboles), en el mismo frame. Los bits de las luces (`rt_layer_*`) los
  pone el `updateUniforms` de la vista de pantalla, despues del de la captura de la sonda y antes de grabar los rayos.
- La captura de la sonda (y el horneado) solo graban sombras, cielo, nubes, geometria, SSAO/SSGI/SSR e iluminacion:
  con otra mascara cuentan el escenario (por `drawCpuActors`, `layer_override_`, sin la Hi-Z ni la fase tardia del
  culling en GPU), el terreno, los bloques, la vegetacion y los decals; vidrio, agua, particulas, sprites y VFX no
  salen en las sondas (como antes).
- La copia de sombra del arma (`per_submesh = false`) no usa las cajas por cluster del viewmodel (`submeshBox`
  devuelve nada y se prueba con su esfera real) y se dibuja con sus huesos y su transform real.
- La vista previa de la vista Escena no la pisa `RenderSync` (`apply_main_camera` solo en la vista Juego); las
  Render Textures parten de una copia de la camara con la culling mask (y la sonda) de su propio componente
  (`applyCameraLayers`), asi que cada Render Texture tiene su mascara para todo lo que ahora tiene capas.
- Indices de las luces en los bits de las push constants: solo las principales (`point_count < kMaxPointLights`,
  `spot_count < kMaxSpotLights`), sin desplazamientos fuera de rango.
- Corregido en *Pendiente* el motivo de las light layers: `normal.a` no esta libre (ver alli).

## Revision

Revision independiente (06/12) del diff entero `main...rm2-capas` (hasta 6005314) frente a lo pedido: logica,
retrocompatibilidad (escenas, prefabs, `.crdata`, mundos, Horizonz), sincronizacion de Vulkan e hilos, fugas, coste
sin usar, casos limite, pruebas que no prueban nada, umbrales relajados y lo que afirman estas notas y el manual. Lo
pedido esta cubierto, salvo las *light layers* y los mas de 15 estilos de contorno (con su motivo en *Pendiente*).

Arreglado:
- **Cambiar en marcha las capas de un Mesh Renderer no redibujaba las sombras guardadas.** `ActorMotion` (lo que se
  recuerda de cada actor del frame anterior para saber si se movio) no llevaba las capas: un actor quieto que pasaba a
  una capa que el sol (o un foco) no proyecta dejaba su sombra en la cache de lo estatico de las cascadas y en los
  mapas en cache de las luces locales (y uno que entraba no la ponia) hasta que algo se moviera cerca. El manual
  (*Capas de render*: "Cambiar capas en marcha vuelve a dibujar una vez las sombras guardadas") decia lo contrario.
  Ahora `ActorMotion::layers` (al final del struct) y un cambio de capas cuenta como movimiento, igual que cambiar
  *Proyecta sombras* o la opacidad: sus esferas de antes y de ahora van a `moved_spheres_` (las cascadas que tocan,
  las caras de las luces locales que alcanzan y el reinicio del path tracing). La primera tanda arreglo el cambio de
  las capas del sol, no el de las del objeto. Coste: comparar un entero por actor.
- **La sonda de la camara no se recapturaba al cambiar las capas de un terreno** (las de los bloques y la vegetacion
  si iban en la firma): `lightingSignature` lleva tambien `TerrainPass::layersRevision()`, que solo sube cuando un
  terreno ya creado cambia de capas (las teselas que entran con el streaming no cuentan: no recaptura de mas).
- Manual (*Capas de render*): ahora dice que el fuego, los fluidos, la lluvia y la nieve del ambiente y la interfaz
  en el mundo no tienen capas (la entrada del CHANGELOG habla de "todo lo que se dibuja" y estos no las tienen).

Revisado y correcto, sin cambios (ademas de lo del *Cierre del 06/12*):
- Retrocompatibilidad: los campos nuevos solo van en el JSON de la reflexion, con el valor neutro si faltan (capa 0,
  "todas", arma sin sombra ni VR). La culling mask de la camara es de 2.8.0, sin publicar (no esta en v2.7.1): ninguna
  escena publicada puede tener una mascara que ahora oculte terreno, particulas o bloques. El mundo de bloques de
  Horizonz queda en la capa 0 y se ve y proyecta igual.
- La captura de la sonda y el horneado devuelven `view_layers_` y `layer_override_` como estaban. Las copias de sombra
  del arma se vacian en cada `updateActors` (no crecen) y solo entran en las sombras de luces (no en la lluvia ni en
  el cielo). Los bits nuevos de la TLAS y de las push constants son los que lee `rt_shadows.comp`.
- Luces de una Data Layer oculta: `editor_hidden` solo lo pone `updateDataLayerVisibility` fuera de Play.
- `normal.a` del G-buffer lleva la reflectancia (`gbuffer_surface.glsl`): el motivo de dejar las *light layers* es
  cierto.
- Las pruebas nuevas prueban lo que dicen (tabla de la TLAS contra los rayos del shader, bits de las push
  constants, serializacion, escena antigua, firma de la sonda); no se relajo ningun umbral.

Visto y sin cambiar (no rompe nada):
- Al apagarse el mundo de bloques, `voxel_layers_` se queda con sus capas (y la vegetacion, con las del ultimo
  bosque): sin bloques ni bosque no hay nada que dibujar con ellas y el siguiente que se active pone las suyas.
- `testRm2ProbeLayerSignature` copia la comparacion de `signatureChanged` (local de `VulkanRenderer.cpp`): si esta
  cambiara, la prueba no se enteraria. Sacarla a una cabecera seria tocar otro archivo compartido sin ganar nada hoy.
- Los dos arreglos estan dentro de `VulkanRenderer` (necesitan GPU): sin prueba automatica; van en *Que probar a
  mano* (paso 3).

Pruebas tras la revision (`build-rm`, Release, clang; CramionFX y CramionCore recompilados con `v3-tanda/compila.sh`,
sin avisos nuevos; ejecutadas una a una con `v3-tanda/bajo.sh`, sin ventana ni GPU): `CramionRenderLayersTests`
121/121, `CramionCoreTests` 102/102, `CramionSceneLoadTests` 43/43, `CramionReflectionProbeTests` 68/68 y
`CramionTerrainTests` 126/126. Sin shaders tocados (CramionShaderTests no cambia). CramionEditor y CramionPlayer no se
recompilaron (no se toco su codigo; incluyen `VulkanRenderer.h`, que solo cambia en un struct privado): en la
integracion.

## Archivos tocados

CramionFX
- `include/CramionFX/scene/RenderLayers.h`: `filterByLayers` (listas paralelas de capas), `RtShadowLayers`,
  `rtInstanceMask` (mascara de la TLAS con las capas con sombra), `rtShadowLayerPush` y `appendLayerSignature`.
- `include/CramionFX/scene/Camera.h`: `CameraViewmodel::casts_shadows/in_vr`, `setReflectionMask/reflectionMask`.
- `include/CramionFX/vk/ParticleGeometry.h` (`*_layers`), `SpriteGeometry.h` (`SpriteQuad::layers`), `VfxPass.h`
  (`VfxInstanceDesc::layers`, `VfxView::layer_mask`), `TerrainPass.h` (`TerrainDesc::render_layers`,
  `RayTracingSource::render_layers`, `setViewLayers`, `layersRevision`, mascara en `recordShadow`), `WaterPass.h`
  (`WaterBodyDesc::render_layers`, `setViewLayers`).
- `src/vk/TerrainPass.cpp`, `WaterPass.cpp`, `VfxPass.cpp`, `VulkanRendererSprites.cpp`, `VulkanRendererVfx.cpp`:
  saltan lo que la vista no ve (y el terreno, la sombra de lo que la luz no proyecta).
- `include/CramionFX/vk/VulkanRenderer.h`, `src/vk/VulkanRenderer.cpp` (cambios localizados): `view_layers_` (culling
  mask de la vista: `updateActors` la pone con la de su camara, las capturas de sondas con la suya),
  `setVoxelLayers/setFoliageLayers`, `Decal::layers`, `layer_override_` (captura con otras capas: el escenario por
  `drawCpuActors` y sin los lotes de la GPU), copias de sombra del viewmodel (`viewmodel_shadow_draws_`, en las
  cascadas, su cache y las luces locales), viewmodel en VR (matriz identidad), contorno de juego del viewmodel
  (viewport comprimido), mascaras de la TLAS por capas y que luces del UBO tienen capas propias
  (`rt_layer_points_/spots_`, en las push constants de `rt_shadows.comp`), firma de la sonda con sus capas,
  invalidacion de cascadas (`cascade_layer_casters_`) y de las luces locales (`local_shadow_layer_key_`) por capas, y
  las sombras por rayos ya no sustituyen a los mapas con varias mascaras locales o con la sombra del arma.
- `src/vk/VulkanRendererReflectionProbes.cpp`: `bakeReflectionCube(..., culling_mask)`.
- `src/vk/VulkanRendererRayScene.cpp`: terreno y arboles de la TLAS con su mascara por capas.
- `shaders/rt_common.glsl` (3 constantes), `shaders/rt_shadows.comp`: mascaras de los rayos de sombra por capas.

CramionCore
- `ecs/Components.h/.cpp` (bloques localizados): `Camera.viewmodel_shadows/viewmodel_vr/reflection_mask_custom/
  reflection_mask`, `Decal.render_layers`; comentario de `EntityInfo::editor_hidden`.
- `ecs/RenderLayers.h/.cpp`: `applyCameraLayers` (lo nuevo de la camara) y `hiddenInEditor`.
- `ecs/RenderSync.cpp`: decals, agua, terrenos, vegetacion y las luces ocultas en el editor (una linea en el
  recorrido de las luces).
- `physics/Particles.h/.cpp`, `vfx/VisualEffect.h/.cpp`, `terrain/Terrain.h`, `terrain/TerrainData.cpp`,
  `terrain/TerrainGrid.h/.cpp` (pasa a las teselas), `foliage/Foliage.h/.cpp`, `voxel/Voxel.h`, `voxel/Blocks.cpp`,
  `voxel/VoxelSystem.cpp` (en vivo), `water/Water.h/.cpp`, `twod/Sprite2D.h/.cpp`, `twod/Tilemap2D.h/.cpp`,
  `twod/System2D.cpp`, `lighting/ReflectionProbes.h/.cpp`.
- `tests/RenderLayersTests.cpp`: pruebas nuevas.

CramionEditor
- `src/EditorApp.h`, `src/EditorApp.cpp` (una linea), `src/EditorSceneView.cpp`: vista previa de las capas.

Manual
- `docs-src/pages/capas-render.html` (nueva) y su entrada en `docs-src/pages.json` (grupo *El editor*, tras *Render
  Textures*). Sin regenerar `docs/manual`.

No se tocaron `CoreApi.cpp`, `Script.h`, `Api.gen.h`, el SDK ni ningun CMakeLists (`CramionRenderLayersTests` ya
estaba registrada con la etiqueta por defecto).

## CVars

Ninguna nueva.

## API nueva

- Campos (Inspector, `.crscene`, `set_component` por MCP y `setField` de los scripts): `render_layers` en
  `ParticleSystem`, `VisualEffect`, `Terrain`, `TerrainGrid`, `Foliage`, `VoxelWorld`, `WaterBody`, `SpriteRenderer`,
  `Tilemap` y `Decal`; `ReflectionProbeBox.culling_mask`; `Camera.viewmodel_shadows`, `Camera.viewmodel_vr`,
  `Camera.reflection_mask_custom`, `Camera.reflection_mask`. Las mascaras, con `Physics.layerMask(...)` como las de
  la primera tanda. No hace falta regenerar el SDK (los campos van por la reflexion, no por el registro de la API).
- C++ del motor: `VulkanRenderer::setVoxelLayers/voxelLayers/setFoliageLayers/foliageLayers/viewLayers`,
  `bakeReflectionCube(..., culling_mask)`, `TerrainPass::setViewLayers/layersRevision`, `WaterPass::setViewLayers`,
  `scene::Camera::setReflectionMask/reflectionMask/reflectionMaskCustom`, `scene::filterByLayers`,
  `scene::RtShadowLayers`, `scene::rtInstanceMask`, `scene::rtShadowLayerPush`, `scene::appendLayerSignature`,
  `ecs::hiddenInEditor`.

## Pruebas

Nuevas en `CramionRenderLayersTests` (`CramionCore/tests/RenderLayersTests.cpp`, ya registrada en
`cmake/CramionTests.cmake` con la etiqueta `rapidos`; las `testRm2*`, sin GPU ni ventana):
- Valores por defecto: `render_layers` = capa 0 en los diez componentes y en las estructuras del render
  (`TerrainDesc`, `WaterBodyDesc`, `SpriteQuad`, `VfxInstanceDesc`, `Decal`), `VfxView::layer_mask` todas, listas de
  capas de las particulas vacias, sonda colocada con todas, camara sin sonda propia y arma sin sombra ni VR.
- Guardar y leer todos los campos nuevos; una escena de antes sin ellos carga con los valores neutros.
- Mascara de la sonda de la camara (`reflectionMask`: la culling mask sin capas propias, las suyas con ellas) y que
  las opciones del arma llegan al render (`applyCameraLayers`).
- `filterByLayers`: sin listas de capas, listas cortas (lo que falta es capa 0), viendo todas o ninguna.
- Particulas: cada una con las capas de su emisor (tambien las que ya estaban vivas al cambiarlas) y sin listas de
  capas si todo esta en la capa 0.
- Mascaras de la TLAS (`rtInstanceMask`) contra los rayos de `rt_shadows.comp` (sol, locales sin y con capas): tabla
  con escenario, personaje, terreno, arbol y "sin sombra"; sin capas propias, la mascara de siempre.
- Push constants de `rt_shadows.comp` (`rtShadowLayerPush`): los bits que lee el shader y enteros exactos en un float.
- Firma de la sonda (`appendLayerSignature`): cualquier capa que entre o salga cuenta como cambio con la tolerancia
  relativa del 3 % de `signatureChanged`.
- `hiddenInEditor` (luces de una Data Layer oculta en la vista Escena).

Resultado (06/12, `build-rm`, Release, clang; compilado con `v3-tanda/compila.sh` y ejecutadas una a una con
`v3-tanda/bajo.sh`, sin ventana ni GPU):
- `CramionRenderLayersTests`: **121 comprobaciones, 0 fallos** (53 de la primera tanda y 68 de esta).
- `CramionShaderTests`: 19/19. Los shaders tocados (`rt_shadows.comp`, `rt_common.glsl`) se compilan a SPIR-V al
  construir CramionFX: la variante normal y las 101 de `compat/` se regeneraron despues del cambio, sin errores
  (`rt_shadows.comp` no tiene variante compatible: el modo compatible no traza rayos).
- Sin regresiones: `CramionCoreTests` 102/102, `CramionPrefabTests` 73/73, `CramionSceneLoadTests` 43/43,
  `CramionMeshTests` 199/199, `CramionTerrainTests` 126/126, `CramionWaterTests` 32/32,
  `CramionReflectionProbeTests` 68/68, `CramionPhysicsTests` 174/174, `CramionOptimizationTests` 45/45.
- `CramionFeatures21Tests` 240/242: los dos fallos son del lightmapper (densidad de las cartas 1.27 y 1.34; un rebote
  mas, 0.651 frente a 0.652) y ya los daba la base con los mismos valores (`NOTAS-RM-ci.md` de la rama `rm-ci`,
  `NOTAS-V3-terreno.md`); este bloque no toca el lightmapper.
- `CramionWorldPartitionTests` 95/96: solo falla "con todo cargado, menos de 2 ms", una medida de tiempo de reloj de
  `WorldPartition::update` con 20000 objetos (7.6 ms y 4.3 ms en dos pasadas) con el PC al 100 % de CPU por las
  compilaciones de los demas bloques (prioridad baja); `NOTAS-RM-ci.md` ya la cuenta como sensible al tiempo (con
  ASan tambien falla). Este bloque no toca World Partition ni `EntityInfo` (solo un comentario) y otros bloques la
  dieron 96/96 en un momento con menos carga; repetirla con el PC libre.
- Compilados sin errores ni avisos nuevos: CramionCore, CramionFX (con sus shaders), CramionEditor y esas pruebas.
  CramionPlayer no se compilo en este worktree (no se toco su codigo; incluye cabeceras con campos nuevos al final y
  parametros nuevos con valor por defecto): compilarlo en la integracion.

## Pendiente (y por que)

- **Luces que iluminan por capas ("light layers")**: no. Hace falta saber en la pasada de iluminacion las capas de
  cada pixel y el G-buffer no tiene sitio: no queda ningun canal libre (`normal.a` lleva la reflectancia,
  `gbuffer_surface.glsl`; el comentario de `GBuffer.h` que lo da por libre esta viejo) y el modo compatible usa 4
  destinos de color, el minimo que garantiza Vulkan (`maxColorAttachments`), asi que alli no cabe uno mas. Seria un
  destino R8/R32UI nuevo solo en el modo normal (y otro camino en el compatible) o empaquetar bits en un canal que hoy
  se usa, escrito por todos los shaders de geometria (skinned, superficie y `.crshader` del usuario, meshlets,
  terreno, hierba, bloques, vegetacion) y leido por `lighting.frag`, los clusteres, el vidrio, el agua, las
  particulas y el VFX iluminados y los rayos. Es un cambio de formato del G-buffer que no se puede validar sin GPU y
  que, si sale mal, estropea la imagen de todos los juegos; queda para una tanda con banco de pruebas en GPU.
- **Contornos de juego: mas de 15 estilos por frame**: se queda en 15 (los de mas comparten el ultimo). Subirlo
  necesita mover los estilos de las push constants (128 bytes, el minimo garantizado) a un buffer por frame con su
  descriptor en el pool del post-proceso (contado a mano): un error ahi rompe el arranque de todos los juegos y no se
  puede probar sin ventana. 15 estilos distintos a la vez sobran en la practica (los iguales se comparten).
- **Sombras por rayos con varias mascaras locales distintas**: la TLAS tiene 3 bits libres, asi que las luces locales
  con capas propias se juntan (una instancia queda fuera si alguna la quita): con mascaras distintas, a una luz le
  puede faltar en sus rayos la sombra de algo que solo otra quita. Su mapa de sombras sigue (la iluminacion se queda
  con la mas oscura) y en ese caso los rayos ya no sustituyen a los mapas. Con una sola mascara local es exacto.
- La GI y los reflejos por rayos (sombra del sol en los impactos) no miran las capas con sombra.
- El viewmodel sigue sin estar en las sondas (su transform es el del campo de vision del arma).
- Las camaras de Render Texture usan la sonda de la camara principal (con sus capas): no capturan una propia.
- Las luces no tienen capas de render: la culling mask de una camara no apaga luces (en Unity, la capa del objeto de
  la luz si cuenta). Van con las *light layers*.
- Data Layer oculta en el editor: ahora se ocultan las mallas (ya antes) y las luces; lo demas que se dibuja (decals,
  particulas, VFX, terreno, agua, sprites) sigue viendose en la vista Escena. Lo pedido eran las luces; ocultar el
  resto toca cada sistema (particulas y 2D no pasan por RenderSync) y queda para cuando haga falta.
- Sin capas (no se pidieron): fuego (`Fire`), fluidos (`FluidWorld`), lluvia y nieve del ambiente (son globales) e
  interfaz en el mundo. Las ven todas las camaras, como antes (el manual lo dice desde la revision).
- **Referencia de componentes del manual**: las tablas de `docs-src/pages/componentes-*.html` las genera
  `cramion_docgen` desde la reflexion; no se regeneraron aqui (cambiarian por los campos de otras ramas de la tanda).
  En la integracion: `cramion_docgen docs-src/pages` y luego `docs-src/build_manual.py`.

## Para la integracion

- La entrada de arriba en `CHANGELOG.md` (no se toca aqui). En la de 2.8.0 del viewmodel, "No proyectan sombra, no
  estan en la escena de rayos ni en las sondas ... En VR y en camaras ortograficas no se aplica" pasa a ser lo de por
  defecto: con *El arma proyecta sombra* si proyecta y con *Arma tambien en VR* se aplica en VR (en ortograficas
  sigue sin aplicarse).
- `ROADMAP.md` (linea del 🟡 "Outlines de juego, capas de render y arma en primera persona"): de lo que dice que falta
  quedan solo las capas de luz que controlan la iluminacion (*light layers*, ver *Pendiente*) y probar en GPU.
- Quitar de `PENDIENTES.md` (*Restos menores*) "las luces de una capa oculta en el editor siguen iluminando": no se
  toca aqui porque esa linea la cambian varias ramas de la tanda (conflicto seguro).
- `cramion_docgen docs-src/pages` (tablas de los componentes con los campos nuevos) y `docs-src/build_manual.py`.
- Conflictos de texto esperables (los dos lados se quedan): `TerrainDesc` en `TerrainPass.h` (v3-terreno anade
  `height_blend`/`blend_contrast` al final, como aqui `render_layers`) y `WaterPass.h` (v3-transparentes anade la
  niebla al final de la clase; aqui los miembros van tras `bodies_`).
- Compilar CramionPlayer (aqui no se compilo: no se toco su codigo).

## Riesgos

- `view_layers_` se pone en `updateActors` (cada vista) y en las capturas de sondas, que la devuelven a la de la
  vista de pantalla al acabar. Una ruta nueva que dibuje sin pasar por ahi veria la mascara de la vista anterior.
- Captura con capas propias (`layer_override_`): el escenario va por `drawCpuActors` con el camino de rigidos del
  modo compatible (matriz de la instancia en el buffer de huesos, bit 0 de flags), que en el modo normal no se usaba
  hasta ahora. Solo se activa si la sonda tiene otras capas que la camara.
- Sombra del viewmodel: se dibuja como un animado (cada frame en las cascadas) y sus esferas redibujan las luces
  locales cercanas cada frame; con path tracing, reinicia la acumulacion (como cualquier cosa que se mueve).
- Arma en VR: como en pantalla, se ilumina en la posicion que sale de su profundidad comprimida (pegada al ojo); en
  estereo, con una luz local muy cerca, puede notarse mas. Por eso va apagado por defecto (*Arma tambien en VR*).
- Mascaras de la TLAS: las instancias que una capa saca de alguna sombra pierden su bit de clase (escenario,
  personaje, terreno, arbol); hoy ningun rayo distingue esas clases salvo los de sombra, pero un rayo nuevo que
  filtre por clase no las veria.
- Luces ocultas en el editor: `editor_hidden` solo lo pone el editor fuera de Play (`updateDataLayerVisibility`); si
  otra herramienta lo usara para otra cosa, sus luces tambien se apagarian en la vista.
- Invalidaciones nuevas (cascadas por las capas de bloques/vegetacion, luces locales por las del terreno/bloques):
  solo cuando esas capas cambian; un script que las cambie cada frame redibujaria todas las sombras cada frame. Un
  Mesh Renderer que cambia de capas cuenta como si se moviera: solo se redibuja lo que toca su esfera.

## Que probar a mano (GPU / editor)

1. Proyecto vacio con suelo, un par de cubos, un Particle System, un Visual Effect, un Terreno con hierba, un bosque,
   un Mundo de bloques, un Agua, un Sprite y un Decal. *Proyecto > Capas*: capa 9 "Oculto".
2. Poner cada uno en la capa 9 y la Camara sin la 9: desaparecen de la vista Juego; sus sombras (terreno, bloques,
   arboles, cubos) siguen. Un sol sin la 9 en *Capas con sombra*: sin sombra. Igual con un foco.
3. Con la escena quieta, cambiar en marcha la capa de los bloques, del terreno y de un cubo (con el sol y con un foco
   cuyas *Capas con sombra* no tengan la 9): la sombra aparece y desaparece al momento (cascadas y mapa del foco). Con
   la sonda de la camara sin la 9, el reflejo del terreno tambien (se recaptura).
4. Render Texture con otra camara y otra Culling Mask: la pantalla muestra otra seleccion (tambien particulas/VFX).
5. Vista Escena > *Capas* > *Culling Mask de la camara principal*: la vista Escena oculta lo mismo; *Elegidas a mano*.
6. World Partition con una Data Layer y un foco dentro: apagar *Visible en el editor*: el foco deja de iluminar la
   vista Escena; en Play vuelve.
7. Camara con *Capas propias de la sonda* sin la capa 0: los reflejos del agua/metal no muestran los cubos (y al
   volver a ponerla, vuelven: la sonda se recaptura). Con la 9 si y la camara sin la 9: se reflejan aunque no se
   vean. Reflection Probe colocada con otra Culling Mask y *Hornear*: el horneado respeta su mascara.
8. Viewmodel (capa 8 en la Camara) con *El arma proyecta sombra*: su sombra en el suelo desde su sitio real, al
   moverse y bajo un foco; con lluvia, debajo del arma sigue lloviendo (no hace "techo"). Con *Arma tambien en VR* y
   el casco: el arma no atraviesa paredes y se ve bien en estereo. Un Outline en el arma: contorno alrededor del arma
   (Siempre / Solo visible).
9. Trazado de rayos (render.rt) con sombras por rayos: repetir 2 con el sol y con un foco; comprobar que lo quitado
   no deja sombra por rayos (tambien los bloques). Dos focos con mascaras distintas: sombras correctas (por los mapas).
10. Repetir 2 y 4 en modo compatible (`--compat`).
