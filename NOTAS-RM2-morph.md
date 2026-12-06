# Notas del bloque MORPH, segunda tanda (rama rm2-morph)

Base: `main` dd0e5ca (2.8.0 sin publicar, con la primera tanda `rm-ufbx`: ufbx detras de `asset.fbx.Loader` y las
formas de mezcla importadas y guardadas en el bloque `BSHP`, sin aplicarlas al dibujar). Esta tanda las lleva a la
pantalla: `morph.comp` en la GPU (con sombras, vectores de movimiento, LODs, rayos y modo compatible), pesos por
entidad (Inspector, escena y scripts), el Animator muestreando las pistas de peso, `.cranim` con esas pistas, formas
intermedias de FBX y mallas con formas sin esqueleto. Se corto el 18/11 a medias (commit 902d714, sin compilar ni
revisar); el 04/12 se reviso entero, se compilo, se arreglo lo que estaba mal y se probo (ver abajo).

## Revision del trabajo a medias (902d714)

Estaba bien y se queda: `morph.comp` (64 hilos, vertices de reposo + deltas empaquetadas por vertice, la posicion
de antes en el buffer de huesos), el empaquetado (`asset::packBlendShapes`, la misma cuenta en la CPU con
`applyPackedBlendShapes`), los sets de `SkinnedModel` y `SkinnedPass`, la escena de rayos (`setMorphSource`,
`rt_skin.comp` desde los vertices deformados), los pesos del Animator (clip, fundidos, Blend Trees, capas override y
aditivas), el `.cranim` con pistas por nombre, la extension `IBTW` del bloque `BSHP`, las intermedias de ufbx,
`asset.import.BlendShapeMeshes` con los dos cargadores, el Inspector y la API de scripts.

Estaba mal o faltaba, y se arreglo:
- **Estado del morph por hueco de frame**: guardaba un solo hueco (`morph_frame_`) y un solo `morph_pending_`. La
  captura de una sonda de reflexion (su hueco propio, `kProbeFrameSlot`) entre `updateActors` y la grabacion del
  frame de pantalla lo cambiaba: el frame de pantalla enlazaba los vertices del hueco de la sonda (escritos y
  leidos por otro command buffer) o se quedaba sin el dispatch. Ahora `morph_ready_` / `morph_pending_` son mascaras
  de bits por hueco y `recordMorph`, `bindActorVertices`, `morphFirstInstance` y `morphMotionFlag` reciben el hueco.
- **Cache de sombras estaticas**: un rigido con formas pasa a "animado" mientras se deforma y vuelve al dejar los
  pesos a 0; ese cambio no invalidaba la cache de sombras estaticas (la sombra se quedaba con la forma de antes).
  Ahora `before->animated != animated` cuenta como cambio.
- **`blend_shapes` vacio se escribia siempre** (`"blend_shapes": []` en cada MeshRenderer de cada escena y prefab):
  el envoltorio `Counting` de `World.h` (por el que pasan todos los `type.reflect`) no reenviaba `writer()`, asi que
  "vacia no se escribe" nunca funcionaba (y la prueba que lo comprueba fallaba). Reenviado.
- **`const_cast`** para la cache del indice de cada forma en `fillBlendWeights`: ahora `mutable int index_hint`.
- **Clips externos con pistas de peso**: los `.cranim` del Animator se leen en otro hilo con una copia del modelo que
  solo llevaba la jerarquia, asi que las pistas de peso (que van por nombre de forma) se perdian; y un clip solo de
  pesos (una toma de la cara, sin huesos) se rechazaba por no tener canales. Ahora la copia lleva los nombres de las
  formas (`clipSkeleton`) y un clip vale si tiene canales o pistas de peso (`clipUsable`), tambien al recargarlo.
- **Transiciones inerciales** (las de por defecto): la inercializacion solo seguia los nodos y las formas saltaban de
  golpe al peso del estado nuevo en cada cambio de estado. Ahora `Inertializer::startShapes` / `applyShapes`
  aplican el mismo desfase (lo que se veia menos lo nuevo, apagado con el mismo muelle) a los pesos del Animator.
- **API en la raiz de un personaje**: con el script en una entidad sin MeshRenderer, `setBlendShapeWeight` y las
  demas devolvian false / 0. Ahora usan el MeshRenderer del primer descendiente cuyo modelo tiene formas.
- **Peso por defecto de las formas de FBX con assimp** (de la primera tanda, pero ahora se veria): assimp da peso 1
  a los canales de un solo destino (y el `DeformPercent` solo a los de varios), asi que con el cargador por defecto
  todas las formas de un personaje FBX salian enteras a la vez. Ahora, en FBX con assimp, un 1 cuenta como 0 (la
  cara neutra; ufbx ya leia el `DeformPercent`). Los `.crdata` de FBX con formas importados con dd0e5ca guardan
  el 1: hay que reimportarlos (2.8.0 no se ha publicado).
- **Lo que ahora se deforma y antes daba igual**: el *static batching* del exportador juntaba las piezas con formas
  (sin esqueleto) con el resto y en el juego se veian sin deformar; ahora las deja fuera (como las que tienen
  esqueleto). Y la UV2 de lightmap duplica vertices en las costuras sin llevarles las formas: la malla se abria por
  ahi al deformarla; ahora cada copia lleva las deltas de su original (`applyLightmapUvs`).
- Comentarios desplazados en `RenderSync.cpp` (el de `render.Unlit`) y `EditorMaterials.cpp` (el de los huecos de
  material) vuelven a su sitio.
- Faltaban el SDK de C++ regenerado, el manual y estas notas.

## Entrada para el CHANGELOG (estilo de CHANGELOG.md; va con "Formas de mezcla (morph targets): importacion y guardado" de 2.8.0)

### Formas de mezcla (morph targets): en la GPU, por entidad y en el Animator
- **Se ven** (antes se importaban y guardaban, pero se dibujaba la malla base): un compute nuevo, **`morph.comp`**, deforma los vertices de reposo de cada actor con algun peso distinto de 0 (64 hilos por grupo, un hilo por vertice; las formas empaquetadas por vertice con `asset::packBlendShapes`) y los escribe en una region propia de un buffer de vertices por hueco de frame, antes de las sombras, de la geometria y de `rt_skin.comp`. La piel se aplica encima (`skinned.vert`). Los dibujos de esos actores (G-buffer, sombras de cascada y locales, vidrio, contornos, picking y sus LODs, que comparten vertices) enlazan su region. **Sin formas, o con todos los pesos a 0, no hay instancia ni buffer: coste cero**, el actor se dibuja como siempre (y los rigidos siguen en los lotes instanciados).
- **Vectores de movimiento**: la posicion con los pesos del frame anterior va a una region reservada del buffer de huesos; `skinned.vert` y `surface.vert` la leen con `GpuSkinnedPush::kFlagMorphMotion` (bit 16) desde `gl_InstanceIndex` (el `firstInstance` del dibujo). TAA, DLSS, FSR y el desenfoque de movimiento no dejan estela en una cara que habla. Cuando los pesos vuelven a 0 se deforma un frame mas (con 0) para que la vuelta tambien llegue a los vectores.
- **Trazado de rayos**: la escena de rayos parte de los vertices deformados (`RayTracing::setMorphSource`; los personajes con formas activas, tambien los rigidos, pasan por `rt_skin.comp`).
- **Sondas de reflexion**: su captura (con su propio hueco de frame) deforma los suyos sin pisar los del frame de pantalla: todo el estado del morph va por hueco.
- **Modo compatible** (moviles con Vulkan 1.0), o si `morph.comp` no se pudo crear: la misma cuenta en la CPU (`asset::applyPackedBlendShapes`) sobre un buffer visible desde la CPU; sin vectores de movimiento de las formas.
- La esfera de cada actor crece con lo que sus formas sacan de la malla (`SkinnedModel::morphReach`, por el peso mayor y la escala) y un rigido que pasa a deformarse o vuelve al reposo invalida la cache de sombras estaticas.
- CVar **`render.BlendShapes`** (activa, guardada): con false, la malla base como antes.
- **Pesos por entidad** (como `SetBlendShapeWeight` de Unity): `MeshRenderer.blend_shapes`, lista de `{name, weight}` con las formas tocadas (las demas, el peso del modelo). Vacia no se escribe en la escena ni en el prefab: las escenas y prefabs de siempre quedan igual byte a byte.
- **Inspector**: *Formas de mezcla (N)* bajo el Mesh Renderer, un deslizador por forma (gris = el peso del modelo; **x** vuelve a el). Con deshacer.
- **API de scripts** (Entity): `setBlendShapeWeight(forma, peso)`, `getBlendShapeWeight(forma)`, `blendShapeCount()`, `blendShapeName(i)`; la forma por nombre o por indice. En una entidad sin MeshRenderer (la raiz de un personaje importado) usan el del primer descendiente cuyo modelo tiene formas. SDK de C++ regenerado con `cramion_sdkgen`.
- **Quien manda**: la pista de la animacion que mueve la forma, luego el peso del objeto (script o Inspector), luego el del modelo.
- **El Animator muestrea las pistas de peso** de los clips (`AnimationClip::blend_tracks`) como la pose: el clip, los fundidos y Blend Trees (una muestra sin pista aporta el peso por defecto), las capas *Override* (con su peso; la mascara de huesos no se aplica a las formas) y *Additive* (la diferencia con la referencia o el primer fotograma), y las **transiciones inerciales**: el peso sale del que se veia y se apaga con el mismo muelle que los huesos (`Inertializer::startShapes` / `applyShapes`), sin saltos. `Animator::blendShapeWeights()` / `blendShapeAnimated()`; `LocalPose::shapes`.
- **`.cranim` con pistas de peso**, por nombre de forma (sirven en otro modelo con las mismas formas): clave `"blend"` solo si el clip las tiene (los `.cranim` de siempre no cambian; los motores de antes la ignoran), tambien con el retargeting humanoide. Extraer clips (menu y MCP `extract_clips`) las conserva. Los clips externos del Animator, que se leen en otro hilo, llevan ya los nombres de las formas, y un clip solo de pesos (una toma de la cara, sin huesos) sirve.
- **Peso por defecto de las formas de FBX con assimp**: 0 (la cara neutra) en lugar del 1 que da assimp a los canales de un solo destino, con el que todas las formas se verian enteras. Los `.crdata` de FBX con formas importados con el 2.8.0 de antes de esta tanda hay que reimportarlos.
- El *static batching* del exportador deja fuera las piezas con formas de mezcla (se deforman, como las que tienen esqueleto), y los vertices que la UV2 de lightmap duplica en las costuras llevan las formas de su original (la malla ya no se abre al deformarla).
- **Formas intermedias de FBX** (*in-betweens*, con ufbx): `BlendShape::in_betweens` (peso del canal y deltas absolutas); el peso interpola por tramos entre la base, las intermedias y la forma (el ultimo tramo se extrapola, como el FBX SDK). Van en el `.crdata` como extension `IBTW` dentro del bloque `BSHP` (los lectores de antes la saltan; sin intermedias, los bytes de siempre). Con assimp cada intermedia llega como una forma suelta.
- **Mallas con formas sin esqueleto** (una cara suelta, un objeto con morphs): con la CVar **`asset.import.BlendShapeMeshes`** (apagada, guardada) se importan como pieza animada y conservan sus formas y pistas (los dos cargadores). Apagada por defecto porque cambia las piezas de esos modelos al reimportarlos (las escenas apuntan a sus piezas por indice).
- Manual: pagina nueva *Formas de mezcla (morph targets)* (Guias de scripting).
- Pruebas: `CramionMeshTests` (empaquetado = referencia de la CPU, intermedias, `IBTW`, Animator, inercializacion, UV2 de lightmap, escena, API tambien desde la raiz, `.cranim`) y `CramionFbxTests` (mallas sin esqueleto e intermedias con ufbx y assimp, peso por defecto de FBX con assimp).

## Archivos tocados

Nuevos:
- `CramionFX/shaders/morph.comp`: deforma los vertices de una instancia (y escribe las posiciones de antes).
- `CramionFX/src/vk/VulkanRendererMorph.cpp`: instancias, buffers por hueco, dispatch, camino de la CPU y enlace de vertices.
- `docs-src/pages/formas-de-mezcla.html` (registrada en `docs-src/pages.json`, al final de *Guias de scripting*).
- `NOTAS-RM2-morph.md`.

En el manual tambien: `docs-src/pages/componentes-basicos.html`, las 3 filas de `blend_shapes` en la tabla del Mesh
Renderer (las que da `cramion_docgen`; el resto de esa pagina, y de las demas `componentes*.html`, ya iba por
detras de los componentes de `main` y no se regenera aqui).

Cambiados (lo nuevo al final de cada lista o struct):
- `CramionFX/include/CramionFX/asset/Model.h`, `src/asset/ModelLoader.cpp`, `src/asset/UfbxLoader.cpp`, `src/asset/ModelCache.cpp`: intermedias, empaquetado, mallas con formas sin esqueleto, extension `IBTW`, peso por defecto de FBX con assimp.
- `CramionFX/include/CramionFX/anim/Animator.h`, `src/anim/Animator.cpp`: pesos de las formas en el Animator.
- `CramionFX/include/CramionFX/scene/Scene.h` (`Actor::blend_weights`), `vk/GpuTypes.h` (`kFlagMorphMotion`), `vk/SkinnedModel.h/.cpp`, `vk/SkinnedPass.h/.cpp`, `vk/RayTracing.h/.cpp`, `vk/VulkanRenderer.h/.cpp`, `src/vk/VulkanRendererReflectionProbes.cpp`.
- `CramionFX/shaders/skinned.vert`, `surface.vert`: posicion de antes con `kFlagMorphMotion`.
- `CramionCore/include/CramionCore/ecs/Components.h` (`MeshRenderer::blend_shapes`), `ecs/Reflection.h` (`writer()`), `ecs/World.h` (1 linea: `Counting` reenvia `writer()`), `src/ecs/Components.cpp`, `src/ecs/SerializerInternal.h`.
- `CramionCore/src/ecs/RenderSync.cpp`: `render.BlendShapes`, `fillBlendWeights`, clips externos con pistas de peso, inercializacion de las formas.
- `CramionCore/include/CramionCore/anim/Inertialization.h`, `src/anim/Inertialization.cpp`: `startShapes` / `applyShapes`.
- `CramionCore/src/ecs/AnimatorController.cpp`: pistas de peso en los `.cranim`.
- `CramionCore/src/asset/Importer.cpp`: `asset.import.BlendShapeMeshes`.
- `CramionCore/src/ecs/StaticBatching.cpp` (1 condicion) y `CramionCore/src/asset/LightmapUv.cpp` (`applyLightmapUvs`): piezas con formas fuera de los lotes estaticos; formas en los duplicados de la UV2.
- `CramionCore/src/scripting/native/RigApi.cpp`: la API; `CramionCore/sdk/cramion/EntityApi.gen.inc` (regenerado).
- `CramionEditor/src/EditorApp.h`, `EditorInspector.cpp`, `EditorMaterials.cpp`: el Inspector.
- `CramionCore/tests/MeshTests.cpp`, `CramionCore/tests/FbxTests.cpp`.

No se tocan CoreApi.cpp, Script.h, CMakeLists, PlayerMain.cpp, EditorApp.cpp, CHANGELOG.md, README.md, ROADMAP.md ni `docs/manual`. Sin palancas, pases ni campos de [Rendimiento] nuevos; push constant nueva solo la de `morph.comp` (24 B); la de los actores (`GpuSkinnedPush`) no cambia de tamano (un bit mas en `flags`).

## CVars

Nuevas:
- `render.BlendShapes` (bool, true, guardada): aplicar las formas al dibujar (animacion, scripts e Inspector). false = la malla base, como antes de esta tanda.
- `asset.import.BlendShapeMeshes` (bool, false, guardada): importar las mallas con formas sin esqueleto ni nodos animados como pieza animada (conservan sus formas). Cambia las piezas de esos modelos al reimportarlos.

Sin cambios: `asset.import.BlendShapes` (true), `asset.fbx.Loader` (`anterior`, ver abajo).

## API nueva

- Scripts (Entity): `setBlendShapeWeight(forma, peso) -> bool`, `getBlendShapeWeight(forma) -> numero`, `blendShapeCount() -> numero`, `blendShapeName(i) -> texto o nil` (`forma` = nombre o indice). SDK de C++: los mismos en `cramion::Entity` (`EntityApi.gen.inc`, regenerado con `cramion_sdkgen`).
  La referencia `docs-src/pages/cpp-entity.html` no se toca: la rehace `gen_cpp_api.py` desde el SDK al construir el manual (`build_manual.py` lo llama), y ahora mismo ya iba por detras del SDK de `main` en otras paginas (regenerarla aqui mezclaria lo de otros bloques).
- `ecs::MeshRenderer::BlendShapeWeight`, `MeshRenderer::blend_shapes`; `PropertyVisitor::writer()`.
- `scene::Actor::blend_weights`.
- `anim::Animator::blendShapeWeights()`, `blendShapeAnimated()`, `editBlendShapeWeights()`, `editBlendShapeAnimated()`; `anim::LocalPose::shapes`, `shape_animated`.
- `anim::Inertializer::startShapes`, `applyShapes`.
- `asset::BlendShapeInBetween`, `BlendShape::in_betweens`, `PackedBlendShapes`, `packBlendShapes`, `applyPackedBlendShapes`, `blendShapeTargetCount`, `blendShapeTargetWeights`, `setImportBlendShapeMeshes` / `importBlendShapeMeshes`.
- `gfx::GpuSkinnedPush::kFlagMorphMotion`; `RayTracing::setMorphSource`, `SkinnedInstance::morph_base`; `SkinnedModel::hasMorph`, `morphReach`, `morphTargetCount`, `morphPacked`, `morphSet`; `SkinnedPass::morphEnabled`, `morphPipeline`, `morphLayout`, `morphModelSetLayout`, `morphFrameSetLayout`, `kMorphPushSize`.

## Pruebas y resultado

Compilado con `compila.sh` en `build-rm` (Clang, Windows): `CramionEditor` (y con el `CramionPlayer`, que entra en
la misma cadena), `CramionMeshTests`, `CramionFbxTests`, `CramionShaderTests`, `CramionAnimationTests`,
`CramionPrefabTests`, `CramionSceneLoadTests`, `CramionApiRigApiTests`, `cramion_sdkgen` y `cramion_docgen`, y luego
las demas suites de la tabla: sin errores ni avisos nuevos (los de siempre: `getenv`, `switch` sin `Astc4x4`,
`readBytes` sin usar en `RenderSync.cpp`, que ya estaba en `main`). Los shaders nuevos o tocados (`morph.comp`,
`skinned.vert`, `surface.vert`; `rt_skin.comp` no cambia, solo su buffer de origen) compilan a SPIR-V en sus dos
variantes (normal y `compat/`). Ejecutadas una a una con `bajo.sh` (sin ventana ni GPU):

| Prueba | Resultado |
|---|---|
| `CramionMeshTests` | 238 comprobaciones, 0 fallos (39 de la seccion de formas: GPU/intermedias/Animator/API/`.cranim`, inercializacion, UV2, API en la raiz) |
| `CramionFbxTests` | 70 comprobaciones, 0 fallos (con ufbx y assimp; peso por defecto 0 con assimp) |
| `CramionShaderTests` | 19 comprobaciones, 0 fallos |
| `CramionAnimationTests` | 220 comprobaciones, 0 fallos |
| `CramionPrefabTests` | 73 comprobaciones, 0 fallos |
| `CramionSceneLoadTests` | 43/43 |
| `CramionApiRigApiTests` | 63 comprobaciones, 0 fallos |
| `CramionCoreTests` | 102 comprobaciones, 0 fallos |
| `CramionNativeApiTests` | 37/37 |
| `CramionScriptingTests` | 40 comprobaciones, 0 fallos |
| `CramionReflectionProbeTests` | 68 comprobaciones, 0 fallos |
| `CramionRenderLayersTests` | 53 comprobaciones, 0 fallos |
| `CramionSceneChangeTests` | 63 comprobaciones, 0 fallos |
| `CramionWorldPartitionTests` | 96/96 |
| `CramionMultiEditTests` | 0 fallos |
| `CramionHistoryTests` | 94 comprobaciones, 0 fallos |
| `CramionFeatures21Tests` (static batching y UV2 de lightmap) | 240 de 242: los dos fallos son del lightmapper («(d) cada carta con su densidad», cartas a 1.27 y 1.34; «con un rebote mas, aumenta», 0.651 frente a 0.652), los mismos valores que ya daba la base `dd0e5ca` (`NOTAS-RM-ci.md`, `NOTAS-V3-terreno.md`); sus mallas no tienen formas |
| `CramionCppScriptTests` (compila scripts de C++ con el SDK regenerado) | 90 comprobaciones, 0 fallos |

Paridad assimp / ufbx sobre 43 FBX: ver la seccion siguiente. No se ha ejecutado nada con ventana o GPU (editor,
Play, `CramionPlayer`, `cramion_render_bench`, `cramion_stereo_check`).

## ufbx como cargador por defecto

**No**: `asset.fbx.Loader` sigue en `anterior` (assimp); la paridad no sale igual. Se paso
`CramionFbxTests --solo-paridad <archivo>` (un proceso por archivo, con `bajo.sh` y 120 s de tope) por los **43 FBX**
de las pruebas de assimp (`build-rm/_deps/assimp-src/test/models/FBX` y `test/models-nonbsd/FBX`), solo leyendo: el
md5 de los 60 archivos de esas carpetas es el mismo antes y despues. Cada archivo se compara dos veces, como pieza
animada u horneada (`[animado]`) y partido en piezas con su jerarquia (`[piezas]`); `a / b` = assimp / ufbx.
Resultado: **20 iguales y 23 con diferencias**.

- Iguales (20): `Cinema4D`, `ConcavePolygon`, `cube_with_2UVs`, `jeep1`, `kwxport_test_vcolors` y `mp5_sil` (2013
  ASCII y binario), `anims_with_full_rotations_between_keys`, `embedded_ascii/box.FBX`, `global_settings`,
  `maxPbrMaterial_metalRough`, `maxPbrMaterial_specGloss`, `phong_cube`, `spider` y `transparentTest` (este no lo lee
  ninguno de los dos).
- Nodo de la camara en reposo (4): `COLLADA` ("Camera", 1.947) y `duck` ("camera1", 1.458), ASCII y binario, en
  `[piezas]`; la geometria es igual.
- Caja de los vertices movida o algo distinta en `[animado]` (8): `Granate` (tam 75.79 / 75.56), `mar_rifle`
  (314.3), `pyramob` (432.3), ASCII y binario; `box_orphant_embedded_texture` y
  `embedded_ascii/box_embedded_texture_fragmented` (1.732). Mismo tamano y otra posicion, salvo `Granate`.
- Tomas (1): `multiple_animations_test` (binario): "anim 1" y "anim 2" con la pose de "Box001" distinta (1.4 de un
  modelo de 21.2) a 0.17 y 0.13 s.
- Huesos (2): `animation_with_skeleton` (14 / 15) y `huesitos` (10 / 9).
- Escala (1): `box.fbx` (caja 346.4 / 0.84 y el nodo "root" en reposo distinto).
- Vertices partidos (2): `boxWithCompressedCTypeArray` y `boxWithUncompressedCTypeArray` (8 / 24).
- Pivotes y espejo (5): `close_to_identity_transforms`, `cubes_nonames`, `cubes_with_mirroring_and_pivot`,
  `cubes_with_names` y `cubes_with_outofrange_float` (548 / 584 vertices y nodos en reposo distintos, hasta 8.98).

Varias encajan con lo que la entrada de ufbx de 2.8.0 ya da como diferencias buscadas (interpolacion de las curvas
de la toma, transformaciones geometricas horneadas en los vertices, escala de Maya), pero no se ha comprobado archivo
por archivo cual de los dos acierta, y cambiar el cargador por defecto cambiaria lo que sale al reimportar los FBX de
los proyectos (vertices, pivotes, huesos). La paridad no compara las formas de mezcla; en ellas las diferencias son
conocidas: el nombre (`Canal.Geometria` con assimp, `Canal` con ufbx) y las intermedias (con assimp, cada destino
de un canal es una forma suelta). Conviene decidir el cargador por defecto antes de publicar 2.8.0 (los pesos se
guardan por nombre).

## Lo que sigue pendiente (y por que)

- **Nada se ha visto en GPU ni en el editor** (prohibido abrir ventanas en esta tanda): ver "Probar a mano".
- **ufbx por defecto**: no (ver arriba).
- **Intermedias con assimp**: assimp no da el peso de cada destino de un canal (solo `DeformPercent`), asi que cada intermedia llega como una forma suelta con nombre `Canal.Geometria`. Agruparlas pediria adivinar por el nombre; con `asset.fbx.Loader = ufbx` salen bien.
- **Nombres distintos segun el cargador**: en FBX, assimp nombra las formas `Canal.Geometria` (si el canal no lleva punto) y ufbx `Canal`. Los pesos guardados por nombre (escena, prefab, `.cranim`) de un modelo importado con uno no casan si se reimporta con el otro. Al no haberse publicado aun ninguna version con formas, no hay datos de usuarios afectados; conviene decidir el cargador por defecto antes de publicar 2.8.0.
- **Velocidad en la inercializacion de las formas**: el desfase de cada peso se apaga sin la velocidad que traia (los nodos si la conservan). Para pesos de 0 a 1 en decimas de segundo no se nota; si hiciera falta, guardar los pesos de dos frames como las poses.
- ~~**Prefab que deja de tener pesos**~~: arreglado en la revision independiente (ver al final). No era solo "hasta que se toquen": al tocarlas los pesos viejos quedaban como cambio propio para siempre, y Revertir no los quitaba.
- **Curvas de peso constantes**: muchas tomas exportadas (Character Creator, Mixamo con cara) llevan una curva a 0 para
  cada forma; mientras suenan, mandan sobre el script y el Inspector (como en Unity). Una opcion de importacion para
  descartar las curvas constantes iguales al peso por defecto lo evitaria; no se hizo para no cambiar lo importado.
- **Tangentes**: `morph.comp` mueve posicion y normal, no la tangente (como Unity sin "tangentes de formas"). En formas muy grandes con normal map se puede notar.
- **Motion Matching**: sus transiciones no pasan las formas por la inercializacion (las bases de Motion Matching casi nunca traen pistas de peso).
- **Mallas `_LOD1..` por nombre** en personajes: cada LOD es otra malla; si el LOD no trae la forma, no se deforma a esa distancia.
- **Varios modelos con la API desde la raiz**: `setBlendShapeWeight` en una raiz sin MeshRenderer usa solo el primer hijo con formas (cara y pestanas en piezas distintas: llamar en cada pieza, o importar como una pieza; las formas con el mismo nombre en varias mallas de una pieza ya son una sola).

## Riesgos

- **Bit 16 de `GpuSkinnedPush::flags`** (`kFlagMorphMotion`): libre en `main` y en las ramas de la tanda que mire (rm2-salida solo cambia las push de HDR). Si otra rama lo usa, chocan sin aviso.
- **`firstInstance` del dibujo**: con `kFlagMorphMotion`, `gl_InstanceIndex` es el indice de las posiciones de antes; solo se pone en dibujos no instanciados (bit 0 apagado: los actores con formas activas nunca van a los lotes instanciados de los rigidos).
- **Coste en el modo compatible**: la cuenta en la CPU es O(vertices del modelo) por actor deformado y frame, en el hilo del render. Con muchos personajes con formas activas en un movil puede pesar (cero si los pesos estan a 0).
- **Memoria**: 80 B por vertice y actor deformado y hueco de frame (3 huecos), mas 16 B por vertice para las posiciones de antes en el buffer de huesos. Una cara de 20 000 vertices son ~6 MB por personaje con formas activas (los buffers crecen x1.5 y no encogen).
- **`writer()` reenviado por `World.h`** (`Counting`): solo lo consulta `MeshRenderer.blend_shapes`; el resto de componentes escribe igual que antes (comprobado con `CramionSceneLoadTests` y `CramionPrefabTests`).
- `BoneSocket` detecta el escritor con `dynamic_cast<detail::JsonWriter*>`, que a traves de `Counting` nunca acierta (anterior a esta tanda, sin tocar): podria usar `writer()`.
- La API desde una entidad con MeshRenderer de un modelo sin huesos (estatico) pide el modelo a `RenderSync::skeletonData`, que busca tambien en los hijos: podria dar el modelo de un hijo. Solo afecta a `blendShapeCount`/`blendShapeName`/indices en ese caso raro.

## Probar a mano (GPU / editor)

1. (Reimportar antes los FBX con formas importados con dd0e5ca.) Importar un personaje con formas (Character Creator, Mixamo con caras, el `.glb` de ejemplo de Khronos *MorphPrimitivesTest* o *AnimatedMorphCube*): en el Inspector, *Formas de mezcla (N)* bajo el Mesh Renderer; mover un deslizador deforma la malla en la Escena y en el Juego, con su sombra; la **x** la devuelve. Guardar, cerrar y abrir: el peso sigue.
2. Con TAA o DLSS: una forma que se mueve rapido (boca que habla con un script) sin estela ni temblor; con `render.BlendShapes 0` la malla base.
3. Una toma con pesos animados (*AnimatedMorphCube*): en Play se anima; con un Animator Controller, al cambiar de estado (transicion inercial, la de por defecto) el peso no salta; con *Fundido cruzado* se mezcla; una capa *Additive* con una toma de la cara suma la expresion.
4. Extraer clips de ese modelo: el `.cranim` lleva `"blend"` y, usado en el Animator, mueve la forma.
5. Script en la raiz del personaje: `entity().setBlendShapeWeight("Blink", 1.0f)` cierra los ojos; `blendShapeCount()` > 0 a partir del primer frame dibujado.
6. Trazado de rayos encendido: la sombra y los reflejos trazados siguen la forma.
7. Sonda de reflexion horneada con el personaje deformado delante: la captura no rompe la forma en pantalla (antes de esta tanda, el hueco de la sonda se mezclaba con el del frame).
8. Modo compatible (movil, o `CRAMION_VK_COMPAT=1` en el PC): las formas se ven (por la CPU); capas de validacion sin errores.
9. `asset.import.BlendShapeMeshes 1` y reimportar un FBX con una cara sin esqueleto: sale como pieza animada con sus formas.
10. FBX con intermedias (Maya, `FullWeights` 50/100) con `asset.fbx.Loader ufbx`: al 50 % se ve la intermedia.
11. Capas de validacion (Vulkan 1.3) con varios personajes con formas activas y una sonda: sin errores de sincronizacion (`morph.comp` -> atributos de vertice / `rt_skin.comp`).

## Revision independiente (sobre e8a7b0b)

Leido el diff entero `main...rm2-morph` con el alcance pedido (morph.comp antes de las sombras / G-buffer /
`rt_skin.comp`, regiones solo con pesos distintos de 0, sombras, vectores de movimiento, LODs, modo compatible; API
y Inspector; pistas de peso en el Animator con capas y fundidos, `.cranim` y extraer clips; mallas sin esqueleto;
intermedias; ufbx). Sin GPU ni editor, como la tanda.

### Arreglado

1. **Prefabs y la lista que no se escribe vacia** (`MeshRenderer.blend_shapes`). Comparar, sincronizar y revertir
   trabajan sobre el JSON: `recordOverrides` solo miraba las claves de la instancia, `syncInstance` (y con el
   `revertOverride` / `revertInstance`) lee el JSON del prefab encima del componente (lo que falta no se toca),
   `valueOf` daba "la entidad no tiene ese campo" y las diferencias de una variante (`diffPart`) no veian una lista
   vaciada. Con la clave omitida: (a) quitar todos los pesos de una instancia no era un cambio propio y volvian en la
   siguiente sincronizacion; (b) Revertir los pesos propios contra un prefab sin pesos no los quitaba (y el cambio
   propio volvia a salir); (c) si el prefab se quedaba sin pesos, las instancias los conservaban y al tocarlas
   quedaban como cambio propio para siempre; (d) una variante que vaciaba los pesos de su base no lo guardaba.
   Ahora `detail::omittedEmptyList` (PrefabNesting.h) dice que lista se omite vacia y esas funciones la tratan como
   vacia (cambios pequenos y localizados en `Prefab.cpp` / `PrefabNesting.cpp`; los prefabs y escenas de siempre se
   leen y escriben igual). Prueba nueva: `testBlendShapeWeights` en `CramionPrefabTests`.
2. **`morph.comp` leia fuera de sus buffers al recargar un modelo.** Al reimportar (RenderSync: `scene.replaceModel`
   y `reuploadModelAsync`) la escena tiene los datos nuevos al momento y la GPU el `SkinnedModel` viejo hasta que
   acaba la subida. `addMorphInstance` solo comparaba el numero de destinos: con los mismos destinos y otro numero
   de vertices (reimportar la cara con mas geometria), el dispatch iba con el `vertex_count` nuevo sobre `source[]` y
   `offsets[]` del modelo viejo (y por ellos `entries[]`): lecturas fuera de rango en la GPU (sin `robustBufferAccess`,
   basura o dispositivo perdido). En el modo compatible, la region de la instancia no casaba con los indices viejos.
   Ahora `SkinnedModel::morphVertexCount()` y no hay instancia si no casa (esos frames, la malla base). La escena de
   rayos ya estaba a salvo (`owner_of` exige el mismo numero de vertices y la instancia de morph es del mismo
   `ModelData`).
3. **VR estereo: el segundo ojo sin movimiento de las formas.** Los dos ojos pasan por `updateActors` como vista
   principal y `beginMorph` intercambiaba `morph_last_weights_` / `morph_next_weights_` en cada uno: el segundo partia
   de los pesos que el primero acababa de apuntar (los de este frame) y sus vectores de movimiento de las formas eran
   0 (estela con TAA solo en ese ojo). Ahora el segundo ojo no intercambia, como `stereo_last_world_bones_` con los
   huesos.
4. **Peso de las intermedias del `.crdata` sin validar.** Un NaN rompia el orden de los tramos
   (`std::stable_sort` con NaN) y daba pesos y vertices NaN. Ahora un peso fuera de (0, 1) (el importador solo da
   pesos dentro) cuenta como bloque danado: el modelo vale sin formas, como con un indice fuera. Prueba en
   `CramionMeshTests`.

### Revisado sin cambios

- Estado por hueco de frame con la captura de la sonda (escribe su hueco con los actores del frame, no pasa por
  `recordUpdates`); fence antes de `updateActors`; barrera `morph.comp` -> atributos / vertex / compute.
- Los actores deformados nunca van a lotes instanciados, GPU-driven ni meshlets (`draw.morph` los saca de
  `per_submesh`); `gl_InstanceIndex` solo se usa con el bit 0 o `kFlagMorphMotion`; todos los pases que dibujan
  actores (G-buffer, sombras de cascada y locales, mapa de lluvia, cielo, vidrio, contornos, picking, alambre)
  enlazan con `bindActorVertices`.
- Coste cero sin formas (vectores vacios, sin dispatch ni buffers); `render.BlendShapes 0` = malla base.
- Animator: `evaluate`, `evaluateBlend` (fundidos), `samplePose` + capas override/aditivas, `applyPose`;
  inercializacion de las formas; `.cranim` (`"blend"` por nombre, tambien al convertir de otro humanoide); ufbx con
  las mismas `begin` que los canales; assimp con el peso 1 -> 0 en FBX.
- Pruebas: solo se anaden (ninguna comprobacion de antes cambia ni se afloja).
- Limitaciones que quedan (no son fallos de esta tanda): un rigido con lightmap pierde el lightmap mientras se
  deforma (el lightmap solo va en los dibujos `per_submesh`); los actores con pesos se deforman aunque no se vean
  (hace falta para sus sombras); al acabar una transicion inercial, una forma que el estado nuevo no anima salta al
  peso del script / Inspector; `getBlendShapeWeight` devuelve el del MeshRenderer o el del modelo, no el que pone la
  animacion (asi lo dice su ayuda).

### Pruebas de la revision

Compilado con `compila.sh` en `build-rm`: `CramionPrefabTests`, `CramionMeshTests`, `CramionApiBlueprintTests`,
`CramionApiCoreApiTests`, `CramionSceneLoadTests` y `CramionFbxTests` (con ellos, `CramionCore` y `CramionFX`
enteros: `SkinnedModel`, `VulkanRendererMorph`, `ModelCache`). Sin avisos nuevos (los de siempre: `getenv`, `fopen`,
`pairKey`). Sin shaders tocados. Ejecutadas una a una con `bajo.sh`:

| Prueba | Resultado |
|---|---|
| `CramionPrefabTests` | 86 comprobaciones, 0 fallos (73 de antes + 13 de `testBlendShapeWeights`) |
| `CramionMeshTests` | 239 comprobaciones, 0 fallos (238 + pesos de intermedias imposibles) |
| `CramionFbxTests` | 70 comprobaciones, 0 fallos |
| `CramionApiBlueprintTests` | 65 comprobaciones, 0 fallos |
| `CramionApiCoreApiTests` | 159 comprobaciones, 0 fallos |
| `CramionSceneLoadTests` | 43/43 |

Lo del renderizador (arreglos 2 y 3) solo se puede ver en la GPU: compila, sin prueba de consola (ver "Probar a mano"
12 y 13).

### Probar a mano (ademas de lo de arriba)

12. Con un personaje con formas activas en la escena, reimportar su modelo cambiando la geometria (mismas formas,
    otro numero de vertices) con las capas de validacion: sin errores ni dispositivo perdido mientras sube.
13. VR estereo (o la emulacion) con TAA: una boca que habla sin estela en ninguno de los dos ojos.
14. Prefab con pesos: en una instancia quitar todos (la **x**) -> sale como cambio propio; Revertir lo devuelve;
    aplicar al prefab una instancia sin pesos -> las demas los pierden.
