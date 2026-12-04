# RM2-capas: capas de render en todo, sondas con capas propias, viewmodel completo y sombras por rayos por capas

Rama `rm2-capas` (desde `main` dd0e5ca, 2.8.0 sin publicar). Segunda tanda: termina lo que `NOTAS-RM-capas.md`
dejo pendiente. Todo lo nuevo vale lo neutro por defecto: las escenas, prefabs, `.crdata` y juegos de antes se ven
igual (todo en la capa 0, camaras con "todas", sondas que ven lo de la camara, arma sin sombra ni VR). Sin CVars
nuevas: lo que cambia el comportamiento esta en campos que por defecto no hacen nada.

## Entrada para CHANGELOG.md (dentro de "Capas de render, arma en primera persona y contornos de juego")

- **Capas de render en todo lo que se dibuja**: ademas del Mesh Renderer, *Capas de render* (`render_layers`, por
  defecto la capa 0) en **Particle System**, **Visual Effect** (VFX Graph, con sus subemisores), **Terreno** y
  **Terreno grande (teselas)** (con su hierba), **Vegetacion** (una para todo el bosque instanciado: la del bosque que
  manda), **Mundo de bloques** (con su agua), **Agua**, **Sprite Renderer**, **Tilemap** y **Decal**. La *Culling
  Mask* de cada camara (vista principal, Render Textures, cada ojo de VR) decide que se dibuja; lo que no ve sigue
  haciendo sombra. Las *Capas con sombra* de cada luz (sol, puntuales y focos) quitan tambien la sombra del terreno,
  los bloques y la vegetacion.
- **Sondas de reflexion con capas propias**: la **Reflection Probe** colocada tiene su *Culling Mask* (todas por
  defecto, como en Unity) con la que se hornea; la sonda que sigue a la camara usa la de la camara salvo que la
  Camara active *Capas propias de la sonda* (y elija cuales). Con capas distintas de las de la camara, el escenario
  de esa captura se dibuja por la CPU (los lotes de la GPU estan hechos con la de la camara): mas caro, solo si se
  pide.
- **Arma en primera persona completa**: *El arma proyecta sombra* (desde donde esta de verdad, en el sol y las luces
  locales; sin ella, como antes, no proyecta), *Arma tambien en VR* (con el casco: sin tocar el campo de vision, solo
  delante de todo, igual en los dos ojos) y el **Outline** del propio arma (con su profundidad comprimida). Lo
  transparente del arma (el cristal de la mira) ya iba delante de las paredes cercanas desde la revision de la
  primera tanda.
- **Sombras por rayos por capas**: las sombras por trazado de rayos respetan *Capas con sombra* (sol y luces locales)
  con tres bits libres de la mascara de instancia de la TLAS (la TLAS solo tiene 8 bits: ver *Riesgos*). Los bloques
  (que van por su rejilla de ocupacion, no por la TLAS) tambien.
- **Vista previa de las capas en el editor**: boton *Capas* en la cabecera de la vista Escena: *Todas* (como siempre),
  *Culling Mask de la camara principal* o *Elegidas a mano* (las capas con nombre del proyecto). Solo cambia la vista
  Escena (no se guarda en la escena).
- Las escenas de antes cargan igual (sin los campos nuevos: capa 0, sondas "como la camara" / todas). Pruebas: las
  nuevas de `CramionRenderLayersTests`.

## Archivos tocados

CramionFX
- `include/CramionFX/scene/RenderLayers.h`: `filterByLayers` (listas paralelas de capas), `RtShadowLayers` y
  `rtInstanceMask` (mascara de la TLAS con las capas con sombra).
- `include/CramionFX/scene/Camera.h`: `CameraViewmodel::casts_shadows/in_vr`, `setReflectionMask/reflectionMask`.
- `include/CramionFX/vk/ParticleGeometry.h` (`*_layers`), `SpriteGeometry.h` (`SpriteQuad::layers`), `VfxPass.h`
  (`VfxInstanceDesc::layers`, `VfxView::layer_mask`), `TerrainPass.h` (`TerrainDesc::render_layers`,
  `RayTracingSource::render_layers`, `setViewLayers`, mascara en `recordShadow`), `WaterPass.h`
  (`WaterBodyDesc::render_layers`, `setViewLayers`).
- `src/vk/TerrainPass.cpp`, `WaterPass.cpp`, `VfxPass.cpp`, `VulkanRendererSprites.cpp`, `VulkanRendererVfx.cpp`:
  saltan lo que la vista no ve (y el terreno, la sombra de lo que la luz no proyecta).
- `include/CramionFX/vk/VulkanRenderer.h`, `src/vk/VulkanRenderer.cpp` (cambios localizados): `view_layers_` (culling
  mask de la vista: `updateActors` la pone con la de su camara, las capturas de sondas con la suya),
  `setVoxelLayers/setFoliageLayers`, `Decal::layers`, `layer_override_` (captura con otras capas: el escenario por
  `drawCpuActors` y sin los lotes de la GPU), copias de sombra del viewmodel (`viewmodel_shadow_draws_`, tambien en
  la cache de cascadas y en las esferas que redibujan las luces locales), viewmodel en VR (matriz identidad),
  contorno de juego del viewmodel (viewport comprimido), mascaras de la TLAS por capas y que luces del UBO tienen
  capas propias (`rt_layer_points_/spots_`, en las push constants de `rt_shadows.comp`), firma de la sonda con sus
  capas, y las sombras por rayos ya no sustituyen a los mapas con varias mascaras locales o con la sombra del arma.
- `src/vk/VulkanRendererReflectionProbes.cpp`: `bakeReflectionCube(..., culling_mask)`.
- `src/vk/VulkanRendererRayScene.cpp`: terreno y arboles de la TLAS con su mascara por capas.
- `shaders/rt_common.glsl` (3 constantes), `shaders/rt_shadows.comp`: mascaras de los rayos de sombra por capas.

CramionCore
- `ecs/Components.h/.cpp` (bloques localizados): `Camera.viewmodel_shadows/viewmodel_vr/reflection_mask_custom/
  reflection_mask`, `Decal.render_layers`; `ecs/RenderLayers.cpp` (`applyCameraLayers`); `ecs/RenderSync.cpp`
  (decals, agua, terrenos, vegetacion).
- `physics/Particles.h/.cpp`, `vfx/VisualEffect.h/.cpp`, `terrain/Terrain.h`, `terrain/TerrainData.cpp`,
  `terrain/TerrainGrid.h/.cpp` (pasa a las teselas), `foliage/Foliage.h/.cpp`, `voxel/Voxel.h`, `voxel/Blocks.cpp`,
  `voxel/VoxelSystem.cpp` (en vivo), `water/Water.h/.cpp`, `twod/Sprite2D.h/.cpp`, `twod/Tilemap2D.h/.cpp`,
  `twod/System2D.cpp`, `lighting/ReflectionProbes.h/.cpp`.
- `tests/RenderLayersTests.cpp`: pruebas nuevas.

CramionEditor
- `src/EditorApp.h`, `src/EditorApp.cpp` (una linea), `src/EditorSceneView.cpp`: vista previa de las capas.

No se tocaron `CoreApi.cpp`, `Script.h`, `Api.gen.h`, el SDK ni ningun CMakeLists.

## CVars

Ninguna nueva.

## API nueva

- Campos (Inspector, `.crscene`, `set_component` por MCP y `setField` de los scripts): `render_layers` en
  `ParticleSystem`, `VisualEffect`, `Terrain`, `TerrainGrid`, `Foliage`, `VoxelWorld`, `WaterBody`, `SpriteRenderer`,
  `Tilemap` y `Decal`; `ReflectionProbeBox.culling_mask`; `Camera.viewmodel_shadows`, `Camera.viewmodel_vr`,
  `Camera.reflection_mask_custom`, `Camera.reflection_mask`. Las mascaras, con `Physics.layerMask(...)` como las de
  la primera tanda.
- C++ del motor: `VulkanRenderer::setVoxelLayers/voxelLayers/setFoliageLayers/foliageLayers/viewLayers`,
  `bakeReflectionCube(..., culling_mask)`, `TerrainPass::setViewLayers`, `WaterPass::setViewLayers`,
  `scene::Camera::setReflectionMask/reflectionMask/reflectionMaskCustom`, `scene::filterByLayers`,
  `scene::RtShadowLayers`, `scene::rtInstanceMask`.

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
- Cambiar las capas del terreno o de los bloques no invalida los mapas en cache de las luces locales (si las de la
  luz): se rehacen al moverse algo cerca o la luz.
- El viewmodel sigue sin estar en las sondas (su transform es el del campo de vision del arma).

## Riesgos

- `view_layers_` se pone en `updateActors` (cada vista) y en las capturas de sondas, que la devuelven a la de la
  vista de pantalla al acabar. Una ruta nueva que dibuje sin pasar por ahi veria la mascara de la vista anterior.
- Captura con capas propias (`layer_override_`): el escenario va por `drawCpuActors` con el camino de rigidos del
  modo compatible (matriz de la instancia en el buffer de huesos, bit 0 de flags), que en el modo normal no se usaba
  hasta ahora. Solo se activa si la sonda tiene otras capas que la camara.
- Sombra del viewmodel: se dibuja como un animado (cada frame en las cascadas) y sus esferas redibujan las luces
  locales cercanas cada frame; con path tracing, reinicia la acumulacion (como cualquier cosa que se mueve).
- Mascaras de la TLAS: las instancias que una capa saca de alguna sombra pierden su bit de clase (escenario,
  personaje, terreno, arbol); hoy ningun rayo distingue esas clases salvo los de sombra, pero un rayo nuevo que
  filtre por clase no las veria.

## Que probar a mano (GPU / editor)

1. Proyecto vacio con suelo, un par de cubos, un Particle System, un Visual Effect, un Terreno con hierba, un bosque,
   un Mundo de bloques, un Agua, un Sprite y un Decal. *Proyecto > Capas*: capa 9 "Oculto".
2. Poner cada uno en la capa 9 y la Camara sin la 9: desaparecen de la vista Juego; sus sombras (terreno, bloques,
   arboles, cubos) siguen. Un sol sin la 9 en *Capas con sombra*: sin sombra. Igual con un foco.
3. Render Texture con otra camara y otra Culling Mask: la pantalla muestra otra seleccion (tambien particulas/VFX).
4. Vista Escena > *Capas* > *Culling Mask de la camara principal*: la vista Escena oculta lo mismo; *Elegidas a mano*.
5. Camara con *Capas propias de la sonda* sin la capa 0: los reflejos del agua/metal no muestran los cubos. Con la
   9 si y la camara sin la 9: se reflejan aunque no se vean. Reflection Probe colocada con otra Culling Mask y
   *Hornear*: el horneado respeta su mascara.
6. Viewmodel (capa 8 en la Camara) con *El arma proyecta sombra*: su sombra en el suelo desde su sitio real, al
   moverse y bajo un foco. Con *Arma tambien en VR* y el casco: el arma no atraviesa paredes y se ve bien en estereo.
   Un Outline en el arma: contorno alrededor del arma (Siempre / Solo visible).
7. Trazado de rayos (render.rt) con sombras por rayos: repetir 2 con el sol y con un foco; comprobar que lo quitado
   no deja sombra por rayos. Dos focos con mascaras distintas: sombras correctas (por los mapas).
8. Repetir 2 y 3 en modo compatible (`--compat`).
