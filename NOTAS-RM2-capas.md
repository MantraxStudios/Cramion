# RM2-capas: capas de render en todo, sondas con capas propias, viewmodel completo y sombras por rayos por capas

Rama `rm2-capas` (desde `main` dd0e5ca, 2.8.0 sin publicar). Segunda tanda: termina lo que `NOTAS-RM-capas.md`
(rama `rm-capas`) dejo pendiente. El trabajo se corto el 18/11 a medias (commit 86cb022, sin compilar); esta sesion lo
reviso entero, arreglo lo que estaba mal (ver *Revision*), anadio lo que faltaba (luces de Data Layers ocultas,
caches de sombras al cambiar capas), lo compilo y lo probo.

Todo lo nuevo vale lo neutro por defecto: las escenas, prefabs, `.crdata` y juegos de antes se ven igual (todo en la
capa 0, camaras con "todas", sondas que ven lo de la camara, arma sin sombra ni VR). Sin CVars nuevas: lo que cambia
el comportamiento esta en campos que por defecto no hacen nada. El unico cambio sin campo es del editor: las luces de
una Data Layer oculta en la vista Escena ya no iluminan (en Play y en el juego no cambia nada).

## Entrada para CHANGELOG.md (dentro de "Capas de render, arma en primera persona y contornos de juego")

- **Capas de render en todo lo que se dibuja**: ademas del Mesh Renderer, *Capas de render* (`render_layers`, por
  defecto la capa 0) en **Particle System**, **Visual Effect** (VFX Graph, con sus subemisores), **Terreno** y
  **Terreno grande (teselas)** (con su hierba), **Vegetacion** (una para todo el bosque instanciado: la del bosque que
  manda), **Mundo de bloques** (con su agua), **Agua**, **Sprite Renderer**, **Tilemap** y **Decal**. La *Culling
  Mask* de cada camara (vista principal, Render Textures, cada ojo de VR) decide que se dibuja; lo que no ve sigue
  haciendo sombra. Las *Capas con sombra* de cada luz (sol, puntuales y focos) quitan tambien la sombra del terreno,
  los bloques y la vegetacion. Cambiar en marcha las capas de un terreno o de los bloques vuelve a dibujar las sombras
  guardadas (cascadas del sol y mapas en cache de las luces locales).
- **Sondas de reflexion con capas propias**: la **Reflection Probe** colocada tiene su *Culling Mask* (todas por
  defecto, como en Unity) con la que se hornea; la sonda que sigue a la camara usa la de la camara salvo que la
  Camara active *Capas propias de la sonda* (y elija cuales). Con capas distintas de las de la camara, el escenario
  de esa captura se dibuja por la CPU (los lotes de la GPU estan hechos con la de la camara): mas caro, solo si se
  pide. Cambiar esas capas recaptura la sonda.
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

## Revision de lo que quedo a medias (esta sesion)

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

RESULTADO_PRUEBAS

## Pendiente (y por que)

- **Luces que iluminan por capas ("light layers")**: no. Hace falta saber en la pasada de iluminacion las capas de
  cada pixel: un canal mas del G-buffer (el unico libre, `normal.a`, es RGBA16F: 11 bits enteros, no 32 capas) o un
  destino R32UI nuevo, escrito por todos los shaders de geometria (skinned, superficie, meshlets, terreno, hierba,
  bloques, vegetacion...) y leido por `lighting.frag`, los clusteres y los rayos. Es un cambio de formato del G-buffer
  que no se puede validar sin GPU; queda para una tanda con banco de pruebas en GPU.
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
- **Referencia de componentes del manual**: las tablas de `docs-src/pages/componentes-*.html` las genera
  `cramion_docgen` desde la reflexion; no se regeneraron aqui (cambiarian por los campos de otras ramas de la tanda).
  En la integracion: `cramion_docgen docs-src/pages` y luego `docs-src/build_manual.py`.

## Para la integracion

- La entrada de arriba en `CHANGELOG.md` (no se toca aqui).
- Quitar de `PENDIENTES.md` (*Restos menores*) "las luces de una capa oculta en el editor siguen iluminando": no se
  toca aqui porque esa linea la cambian varias ramas de la tanda (conflicto seguro).
- `cramion_docgen docs-src/pages` (tablas de los componentes con los campos nuevos) y `docs-src/build_manual.py`.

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
  solo cuando esas capas cambian; un script que las cambie cada frame redibujaria todas las sombras cada frame.

## Que probar a mano (GPU / editor)

1. Proyecto vacio con suelo, un par de cubos, un Particle System, un Visual Effect, un Terreno con hierba, un bosque,
   un Mundo de bloques, un Agua, un Sprite y un Decal. *Proyecto > Capas*: capa 9 "Oculto".
2. Poner cada uno en la capa 9 y la Camara sin la 9: desaparecen de la vista Juego; sus sombras (terreno, bloques,
   arboles, cubos) siguen. Un sol sin la 9 en *Capas con sombra*: sin sombra. Igual con un foco.
3. Con la escena quieta, cambiar en marcha la capa de los bloques y del terreno (con el sol y con un foco cuyas *Capas
   con sombra* no tengan la 9): la sombra aparece y desaparece al momento (cascadas y mapa del foco).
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
