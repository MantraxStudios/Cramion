# Cramion: hoja de ruta (qué reparar, añadir y mejorar)

Análisis del 2026-10-20 sobre el código de `D:/Trabajo/NewProyects/Cramion` (2.5.1, con lo de 2.5.2 sin compilar). Solo lectura: cada punto se comprobó con grep o leyendo el archivo que se cita. El contexto es portar Overthrow Arena (MOBA) con calidad AAA y dejar el motor listo también para shooters.

No se repite aquí lo que ya está en [`MEJORA.md`](MEJORA.md) (bindless B7, instancia con material B8, vértices comprimidos B3, sombras por GPU B5, impostores B11, HLOD por clúster B12, static batching en editor B14, ASTC B17, F2-12), en [`PENDIENTES.md`](PENDIENTES.md) (probar lo del 2026-10-19, restos menores) ni en [`PLAN-LIGHTMAPS.md`](PLAN-LIGHTMAPS.md). Tampoco lo que otros agentes están reparando ahora (streaming de GPU, memoria, duplicados, sombras de contacto); solo se señala lo que queda de esos temas.

Tamaños: **S** (horas a 2 días), **M** (1-2 semanas), **L** (3-6 semanas), **XL** (meses). Prioridades: **P0** cierre o corrupción, **P1** bloquea un juego AAA o el rendimiento, **P2** calidad o productividad, **P3** deseable.

Marcas: ✅ hecho (con lo que queda por probar o por pulir), 🟡 a medias (con lo que falta de verdad); sin marca, sin empezar. Estado al 2026-12-06, con la 3.0.0. Lo que pasa a la versión 3.1 lleva su rama (sección 4).

---

## 1. Resumen

El motor ya está muy por encima de lo habitual en un motor propio: diferido Vulkan 1.3 con modo compatible, PBR de Disney completo, PCSS, RT (sombras, reflejos, DDGI, path tracing), FSR 3.1 y DLSS 4, océano FFT, follaje en GPU, Hi-Z, meshlets, VFX Graph en GPU, World Partition con HLOD, Jolt (ragdoll, vehículos, tela, fractura), Recast/Detour con multitudes, servidor dedicado con compensación de lag, Motion Matching, Enhanced Input y un editor completo con MCP. Lo que falta no son técnicas sueltas, sino **robustez** y **arquitectura para escenas grandes**:

1. **El editor no escala del todo:** parar Play y volver de una pestaña de prefab siguen rehaciendo el mundo entero.
2. **Flujo de assets:** 🟡 ufbx ya está (3.0) detrás de `asset.fbx.Loader`; falta probarlo con FBX reales y que pase a ser el de por defecto. ✅ Grafo de dependencias, borrado seguro y exportar solo lo usado (3.0).
3. **Prefabs y spawn:** ✅ prefabs anidados y variantes en 3.0, con los cambios de estructura sueltos, cambiar la base y herramientas MCP (falta probar el editor a mano).
4. **Render para juego:** ✅ máscara reactiva para DLSS, capas de render, arma en primera persona, contornos, HDR10, baja latencia, sondas con caja, niebla y OIT en lo transparente y terreno con agujeros en 3.0 (falta verlo en GPU).
5. **Animación de gameplay:** ✅ capas con máscara, aditivas, root motion, eventos (notifies), montages y formas de mezcla en la GPU en 3.0 (falta verlos en GPU).
6. **Plataforma y seguridad:** 🟡 CTest, la CI (con Android, ASan + UBSan en verde y el manual al día) y el fuzzing ya están (3.0), sin la primera pasada en GitHub ni el job de Linux. Actualizador con SHA-256 obligatorio y firma Ed25519, el código de los paquetes solo con permiso y el `.crpack` con sumas por bloque y reparación al arrancar (3.0), y el juego lo lee en su sitio, sin descomprimirlo (3.1).

---

## 2. Reparar primero (P0 / P1)

Lo que más rinde por esfuerzo, en orden de ataque. Lista completa por área en la sección 3.

| # | Título | Área | Dónde | Tam. | Por qué |
|---|---|---|---|---|---|
| 1 | 🟡 FBX con una toma rota | Núcleo | `CramionFX/src/asset/ModelLoader.cpp:1059-1074` | L | ufbx como cargador de FBX, como hizo Godot 4.3. **🟡 2026-10-20 (R1):** la relectura sin validar + `repairAnimations` ya está. **🟡 3.0:** ufbx 0.23.1 detrás de `asset.fbx.Loader` (por defecto sigue assimp); falta probarlo con FBX reales y decidir si pasa a ser el de por defecto. |
| 2 | 🟡 Recarga de assets editados en disco | Núcleo/Editor | `EditorProject.cpp:91-133`; `AssetDatabase.cpp:70-150` | L | **🟡 3.0:** ya se recargan sprites, tilesets, imágenes de la UI, capas del terreno y cielos HDR, y los cambios hechos con el editor cerrado se cuentan al abrir (y se reimportan con `editor.assets.ReimportOnOpen`). Faltan los `.crterrain`, las texturas incrustadas en `.crdata` y el vigilante en macOS. |
| 3 | 🟡 Física de edición incremental sin medir | Editor | `EditorPhysics.cpp:514-515`; `PhysicsSystem.cpp:2952-3060` | S | Falta medir en el editor con Ashbound la «Física» en reposo con `physics.IncrementalEditSync` a 0 y a 1. |
| 4 | ✅ World Partition en el editor: huellas del mundo entero | Núcleo/Editor | `CramionCore/include/CramionCore/world/WorldPartition.h:2-30` | — | **✅ 3.0:** `UndoHistory::absorb` (`editor.undo.AbsorbCells`): con celdas entrando ya no se calculan las huellas del mundo entero en cada frame. Falta medirlo en el editor con una escena grande. |
| 5 | 🟡 `waitIdle()` en caminos de juego | Render | `VulkanRenderer.cpp` | M | **🟡 3.0:** las sombras locales, el cambio de resolución y el filtrado de texturas ya esperan solo a los frames en vuelo (`CRAMION_REPLACE_WAIT_IDLE=1` vuelve atrás). Quedan los de las pasadas de fluidos, follaje, VFX, sprites y vóxeles al crecer sus buffers, y verlo en GPU. |
| 6 | 🟡 Viajes IPC de los scripts | Scripting | `CppScripts.cpp` ~2589-2640, ~1194, ~772 | M | **🟡 (R1, R5):** falta juntar callbacks, mensajes y `Create`. **No entró en la 3.1.** |
| 7 | 🟡 Mando: lo que falta | Scripting/Input | `CramionDM/src/Window.cpp`, `WindowX11.cpp`, `Input.cpp` | M | **🟡 3.0:** HID genéricos en Windows y vibración en Android. Faltan GameInput y compilar `WindowX11.cpp` en Linux. |
| 8 | 🟡 Referencias sin UUID | Editor | `EditorProject.cpp:701-718, 1240-1248` | M | Siguen sin UUID las rutas dentro del código `.cpp` y las escenas por nombre. |
| 9 | 🟡 CI y CTest | Plataforma | `cmake/CramionTests.cmake`; `.github/workflows/ci.yml` | L | **🟡 3.0:** CTest con etiquetas, presets y workflow de GitHub, con jobs de Android y de ASan + UBSan (en verde) y la comprobación de lo generado (SDK y manual); `CramionFeatures21Tests` ya no sale en rojo. Falta la primera pasada real en GitHub y el job de Linux. |

---

## 3. Por área

Cada ítem: **prioridad · tamaño** — dónde — por qué. Comparación con Unreal 5 (UE5), Unity 6 y Godot 4 cuando aporta.

### 3.1 Render y gráficos (CramionFX)

#### Reparar

- 🟡 **`waitIdle()` en caminos de juego** — P1 · M — ver tabla, punto 5. *3.0: hechos los tres de la lista; quedan los de las pasadas (fluidos, follaje, VFX, sprites y vóxeles).*
- 🟡 **LOD automático** — P1 · M — *Desde la 3.1.1, fundido con tramado también en personajes y mesh shaders, e histéresis. Falta en sombras y modo compatible. 3.1.2: desde abajo, el terreno no dibuja sus faldones.* — `CramionFX/src/asset/MeshLod.cpp`.
- ✅ **DLSS sin máscara reactiva** — P1 · M — *Hecho en 3.0: `pInBiasCurrentColorMask`, CVar `render.DlssReactiveMask`; falta mirarlo en GPU.* — `TemporalUpscalers.cpp`.
- ✅ **Ruido de `.crshader`** — P2 · S — *Hecho en 3.0: una sola `voronoi(p, jitter)` para los `.crshader` y el Shader Graph (con la salida Bordes).* — `CramionFX/shaders/surface_common.glsl`.

#### Añadir

- ✅ **Color por vértice** — P1 · M — *Hecho en 3.0: FBX, glTF y OBJ (también ZBrush), `Mesh.colors`, `MeshRenderer.vertex_color`, la casilla del material y la vista de depuración. Queda una opción de importación para pasarlo de sRGB a lineal.* — `Model.h:24-35` (SkinnedVertex).
- ✅ **Parámetros de material por instancia** — P1 · M — *Hecho en 3.0: `INSTANCE_DATA` también en `vertex()` y su sombra, y el nodo «Datos de instancia». Más de 2 `vec4` por instancia pide B8.* — `Components.h:98-114` (MeshRenderer). Es una versión ligera de B8 de MEJORA (sin esperar a bindless).
- 🟡 **Outlines de juego, capas de render y arma en primera persona** — P1 · M — *3.0: hecho (capas en todo lo que se dibuja, culling mask, sombras por capas también por rayos, sondas con capas propias, viewmodel con sombra y en VR, componente Outline en el juego y en el arma). Faltan capas de luz que controlen la iluminación (no solo la sombra), más de 15 estilos de contorno a la vez y probar en GPU.* — `VulkanRenderer.h:518-521` (setOutlinedActors, solo editor); `Components.h` (Camera sin máscara). Faltan silueta a través de paredes (MOBA), bitmask de capas en MeshRenderer y Camera, y modo «viewmodel» con FOV propio. UE5 Custom Depth/Stencil, Unity Rendering Layers, Godot `cull_mask`.
- ✅ **Baja latencia (Reflex / Anti-Lag 2 / present_wait)** — P1 · M — *Hecho en 3.0 (apagado por defecto), con Reflex completo: la cola de transferencia fuera de banda, el indicador de latencia y la latencia del PC. Falta probarlo en NVIDIA, AMD y otra GPU.* — `drawFrame`; `VulkanSwapchain.cpp`; `VulkanCommon.h:61`. Necesario en shooters y para la generación de frames. UE5 y Unity 6 tienen Reflex.
- ✅ **Sondas de reflexión colocables con caja** — P2 · M — *Hecho en 3.0 (`ReflectionProbeBox`, `.crrefl` comprimido, mezcla de 2 por píxel, modo compatible, vidrio y agua, gizmo de la caja, API de scripts y MCP). Quedan los líquidos y los `.crshader` transparentes, la mezcla de 2 sondas en el modo compatible y probar en GPU.* — `ReflectionProbe.h:16-46`; `lighting.frag:73`. Una sola sonda pegada a la cámara; en gama media es la fuente principal de reflejos. Array de sondas horneadas con paralaje de caja.
- ✅ **Herramientas de depuración de GPU** — P2 · S — *Hecho en 3.0: nombres en las pipelines, los módulos y las texturas de los modelos, también sin la validación (`CRAMION_VK_DEBUG_NAMES=1`).* — `VulkanInstance.cpp:26-90, 166`.
- ✅ **Salida HDR10/scRGB** — P2 · M — *Hecho en 3.0 (apagado por defecto), con la ganancia exacta por canal y la UI del mundo, el vídeo y los contornos sin aclarar. Quedan las vistas del editor (siguen al brillo de papel) y probarlo en una pantalla HDR.* — `VulkanSwapchain.cpp:101, 170-185` (solo `eSrgbNonlinear`). El motor ya renderiza en HDR con AgX.
- **Piel con subsurface en pantalla y modelo de ojo** — P3 · M — `disney_brdf.glsl`; `lighting.frag:1531`. Para primeros planos (selección de héroe, tienda).
- **XeSS y generación de frames** — P3 · M — `GraphicsSettings.h:22`. Depende de la baja latencia.
- ✅ **LUT 3D importable (.cube)** — P3 · S — *Hecho en 3.0 (`PostProcessing.color_lut`), con caché de 4 LUT sin esperar a la GPU, recarga al editar el `.cube` y buscador de archivos en el Inspector.* — `composite.frag`.

#### Mejorar

- 🟡 **Luces locales por clústeres** — P1 · L — *Faltan sombras por rayos, niebla volumétrica, agua y VFX para las de clúster y el atlas de sombras por prioridad.* — `LocalLightShadows.h:20-21`; `volumetric.frag:45-46`.
- 🟡 **Escena de rayos incremental** — P1 · L — *Queda la reconstrucción entera al editar un modelo que ya está en la escena.* — `VulkanRendererRayScene.cpp`.
- 🟡 **Decals** — P1 · M — *Falta el recorte por clúster 3D.* — `gbuffer_surface.glsl`.
- ✅ **Niebla en froxels para transparentes** — P2 · L — *Hecho en 3.0 (`render.FogOnTransparents`, apagado). Quedan el fuego, la lluvia y la nieve y los líquidos, y verlo en GPU.* — `volumetric.frag`; `vfx.frag`, `particle.frag`, `glass.frag`, `sprite.frag` sin niebla. Todo lo transparente brilla a través de la niebla. Volumen 3D compartido como en UE5, HDRP y Godot.
- 🟡 **GTAO con normales dobladas y oclusión especular** — P2 · M — *3.0: hecho detrás de `render.ao.Gtao` (apagado), con una versión ligera en el modo compatible. Faltan cadena de mips de profundidad, historia temporal propia y probar en GPU.* — `gtao.frag`. XeGTAO (MIT).
- ✅ **Terreno: agujeros, triplanar, mezcla por altura** — P2 · M — *Hecho en 3.0. Quedan los agujeros en la escena de rayos, al convertir en Terreno grande y en otras consultas de altura (efectos, fuego, splines, fluidos, «Bajar al suelo»), y verlo en GPU.* — `terrain.frag`; `Terrain.h:38` (8 capas). Agujeros para cuevas y caminos, sin estiramiento en acantilados.
- **HLOD de World Partition con texturas horneadas** — P2 · M — `ProxyMesh.h:1-30`; `WorldPartition.cpp:140-152, 1201`. Hoy un color medio por grupo de materiales («plastilina»). Distinto de B11/B12 de MEJORA: es lo que le falta al HLOD que ya existe.
- ✅ **Orden entre familias de transparentes / OIT** — P3 · L — *Hecho en 3.0 (`render.TransparentSort` y `render.Oit`, apagados). El orden es por piezas, no por píxel, y el OIT no incluye el vidrio ni los sprites.* — `VulkanRenderer.cpp:6209-6240`. El humo detrás de una ventana se pinta encima del vidrio.

### 3.2 Núcleo y runtime (ECS, prefabs, assets, animación, física, navegación, audio, red)

#### Reparar

- 🟡 **FBX con toma rota** — P1 · L — *3.0: ufbx detrás de `asset.fbx.Loader`; falta probarlo con FBX reales.* — tabla, punto 1.

#### Añadir

- 🟡 **Recarga en caliente de assets editados en disco** — P1 · L — *3.0: sprites, tilesets, imágenes de la UI, capas del terreno, cielos HDR y los cambios con el editor cerrado. Faltan los `.crterrain`, las texturas incrustadas en `.crdata` y macOS.* — tabla, punto 2.
- ✅ **Prefabs anidados y variantes** — P1 · L — *Hecho en 3.0 (`prefab.SaveNested` apagada por defecto), con los cambios de estructura sueltos desde el Inspector, iconos propios, cambiar la base de una variante y herramientas MCP. Falta probar el editor a mano.* — `Prefab.h:24`; `Prefab.cpp:172` (flattenNested), :227, :412. Héroes con skins, minions por facción y piezas reutilizadas obligan a duplicar. Unity Nested/Variants, UE5 Child Blueprints, Godot escenas heredadas.
- ✅ **Animator con capas, máscara de huesos y aditivas** — P1 · L — *Hecho en 3.0, con selector y editor de `.crmask` y el estado en vivo de todas las capas en la ventana Animator. Falta probarlo en GPU.* — `AnimatorController.h`; `CramionFX/anim/Animator.h` (evaluateBlend). Lanzar o apuntar con el torso mientras se corre, retroceso, aim offsets.
- ✅ **Root motion** — P1 · M — *Hecho en 3.0 (Transform, Character Controller, Rigidbody, Script), también con el Motion Matching (manda el MM) y sin tirones con el LOD de animación en modo Rigidbody.* — `Components.h:120-142`; `RenderSyncMotion.cpp:269`. Ataques con avance, esquivas, saltos de habilidad.
- ✅ **Eventos (notifies) y curvas en los clips, con ventana de clips en el editor** — P1 · M — *Hecho en 3.0, con editor de curvas, recarga en caliente del `.crclipmeta` y los DataPacks.* — `Model.h:224-235`; `EditorAnimator.cpp` (solo el grafo). El fotograma del golpe y el cast point de un MOBA se sincronizan con esto. Incluye una ventana para previsualizar y recorrer un clip y marcar eventos.
- ✅ **Buses de audio y volumen maestro, de música y de efectos** — P1 · M — *Hecho en 3.0: ducking, instantáneas, mezclador del proyecto (`AudioMixer.json`), ventana Mezclador con vúmetros, efectos por bus, envíos, solo y el bus de los sonidos sueltos en las repeticiones.* — `audio/Audio.h:38-66, 109-190`; `CoreApi.cpp:408-444`. Ni siquiera hay deslizadores para el menú de opciones; después, ducking e instantáneas. Unity AudioMixer, UE5 Submix, Godot AudioServer.
- **Red autoritativa con predicción y reconciliación** — P1 · XL — `net/Network.h:1-45`; `NetworkObject.h`. El dueño es la autoridad de su posición: trampas y mala sensación con latencia. UE5 CharacterMovement con predicción, Unity Netcode for Entities.
- ✅ **Montages / slots de animación puntual** — P2 · M — *Hecho en 3.0.*
- ✅ **Morph targets** — P2 · L — *Hecho en 3.0: se importan (ufbx y assimp, con las intermedias de FBX), se dibujan en la GPU (`morph.comp`), pesos por entidad (`setBlendShapeWeight`) y el Animator muestrea `blend_tracks`. Falta verlo en GPU.* — `ModelLoader.cpp`, `Model.h`, `SkinnedPass.cpp`.
- **Opciones de importación: cortar clips, bucle, esqueleto compartido y colisión UCX** — P2 · M — `Importer.h:43-67`. **No entró en la 3.1** (rama `v3-anim2`, sin empezar).
- ✅ **Carga de escenas asíncrona y aditiva, entidades persistentes** — P2 · M — *Hecho en 2.7.1 (`Scene.loadAsync` con modo aditivo y `dontDestroyOnLoad`).* — `CoreApi.cpp:102-111`; `PlayerMain.cpp:1209-1260`. HUD, lobby, precargar la siguiente partida.
- ✅ **Grafo de dependencias de assets** — P2 · M — *Hecho en 3.0 (`AssetDependencyGraph`, con su caché en `Library/AssetDependencies.json`).* — `AssetDatabase.h`; reutilizar `DataPack.h:59` (collectDependencies). Base para exportar solo lo usado (3.5), el visor de referencias y el borrado seguro (3.4).
- ✅ **Seguimiento y presupuesto de RAM (incluido Android)** — P2 · M — *Hecho en 3.0: presupuesto LRU de modelos (apagado por defecto) que suelta de verdad (RenderSync suelta los modelos sin instancias), clientes de RAM, más cachés que soltar con los avisos y `onTrimMemory` al momento.* — `AssetManager.h:127-147` (`models_` sin expulsión); `profiling/`; `AndroidSupport.cpp` (sin `onTrimMemory`). La VRAM ya tiene LRU (2.5.2); la RAM no, y en Android el proceso muere sin informe.
- **Audio: variaciones aleatorias, prioridades, curvas de atenuación y HRTF** — P2 · M — `Audio.h:36-66`; `Audio.cpp:23`.
- ✅ **Red: RPC por objeto, mensajes no fiables, delta y presupuesto** — P2 · M — *Hecho en 3.0 (la replicación por deltas es el protocolo 3, con `net.Replication`, apagada por defecto).* — `Network.h:10-12`; `Network.cpp:416-437, 559-579`.
- ✅ **Navmesh horneada y guardada** — P2 · M — *Hecho en 3.0 (`<escena>.crnav` con un hash por baldosa: lo que cambió se genera).* — `NavigationSystem.cpp:1-21, 711-721`. Hoy se rehace en cada arranque y en el servidor.
- ✅ **Navegación: enlaces fuera de malla, áreas con coste, varios tipos de agente** — P2 · L — *Hecho en 3.0. Los agentes de tipos distintos no se esquivan entre sí y el cruce de un enlace es en línea recta.* — `Navigation.h:57-120`.
- ✅ **Juntas de física (bisagra, fija, muelle, 6DOF)** — P2 · M — *Hecho en 3.0, con drives por eje y a velocidad de la 6DOF, límites de giro blandos, giro libre, iteraciones del solver por junta, réplica por red y gizmo con asas. Jolt no tiene `massScale`.* — `PhysicsComponents.h`. Jolt ya las trae.
- ✅ **Consultas: boxCast, capsuleCast, overlapBox, raycastAll en 3D** — P2 · S — *Hecho en 3.0.* — `CoreApi.cpp:352`; `Api.gen.h:1605`.
- **Ragdoll con motores y parcial** — P3 · M — `Ragdoll.h`; `PhysicsSystem.cpp:794-951`.
- **Behavior Trees con subárboles; EQS** — P3 · M — `ai/BehaviorTree.h`.
- ✅ **Captura de fallos en el servidor dedicado** — P3 · S — *Hecho en 3.0 (minidump e informe en Windows, señales en Linux, `--crash-test`). Falta compilar la parte de Linux.* — `CramionEditor/server/ServerMain.cpp` (sin `set_terminate` ni minidump, que sí tienen editor y player).

#### Mejorar

- ✅ **World Partition en el editor** — *Hecho en 3.0 (`UndoHistory::absorb`).* — tabla, punto 4.
- **Compresión de clips** — P2 · M — `Model.h:224-229`. Reducción de claves y cuantización (UE5 usa ACL). **No entró en la 3.1** (rama `v3-anim2`, sin empezar).
- **Texturas dentro de cada `.crdata`** — P2 · L — `Importer.h:75-78`. Se duplican entre modelos y cambiar una obliga a reimportar.
- **Lag compensation con hitboxes por hueso** — P2 · M — `Api.gen.h:1471-1476`; `ServerMain.cpp:227-464`. El servidor no anima; headshots y skillshots contra hitboxes reales.
- **El hilo principal a 60 FPS en escenas con miles de objetos** — P2 · L — `VulkanRenderer.cpp` (`updateActors`); `RenderSync.cpp`; `PhysicsSystem.cpp`. Con la 3.1, PuertoEsmeralda (15 800 actores) va a 19-20 FPS (~52 ms en el hilo principal). Queda en serie: recorrer las entidades de RenderSync (5,5 ms), juntar y ordenar la lista de actores (5,4 ms), rehacer el índice de actores entero cuando entran o salen entidades, grabar comandos (command buffers secundarios por pase; las sombras, ~2 ms) y terminar los ~640 actores que se mueven cada frame.

### 3.3 Scripting y API del SDK (C++, IPC, UI de juego, input, MCP)

El aislamiento de scripts en `CramionScriptHost.exe` es más robusto que en Unity, Unreal o Godot; el problema es su coste y su ciclo de vida. Ya existe y está bien: Enhanced Input con rebind, localización, 9-slice, rich text básico, Blueprints con breakpoints, `instantiateAsync` y `preloadPrefab`.

> Nota sobre problemas ya conocidos: `UIEventTrigger` **ya tiene** clic derecho, doble clic, arrastrar y soltar (`UI.h:251-258`); lo que falta es lo de abajo. Las mallas de código **ya recalculan** el AABB en `Mesh::markModified()` (`RuntimeMesh.cpp:125-139`) y hay `Mesh.recalculateBounds` en la API; si sigue fallando, revisar el camino que no pasa por `markModified`.

#### Reparar

- 🟡 **Mando en escritorio** — P1 · M — *3.0: HID genéricos y vibración en Android. Faltan GameInput y `WindowX11.cpp` en Linux.* — tabla, punto 7.
- ✅ **Orden de ejecución no determinista** — P2 · S — *Hecho en 3.0 (`kExecutionOrder`, `script.ExecutionOrder`), también en Visual Scripts y Blueprints y con su tabla en la Configuración del motor.* — `CppScripts.cpp:1111` (`unordered_map`), ~1872. Errores de «un frame tarde» irreproducibles; impide lockstep, replays y rollback. Orden estable y prioridad por clase (Unity Script Execution Order, UE5 TickGroups).
- **Respuestas de más de 4 MB truncadas sin aviso** — P3 · S — `CppScripts.cpp` ~778, ~799; `ScriptHost.cpp:158`.

#### Añadir

- ✅ **Rotación y escala en RectTransform** — P1 · M — *Hecho en 3.0, con el hit-test por la inversa.* — `UI.h:69-76, 261, 266`; `UiRenderer.cpp`. Brújulas, minimapa que gira, indicadores de daño, «pop» por escala; hit-test con la transformación inversa.
- ✅ **Corrutinas y temporizadores para el juego** — P2 · M — *Hecho en 3.0: en C++ (`cramion/Coroutine.h`), en Visual Scripts (Wait Frames, Wait Until, Delay en tiempo real) y `Time.timeScale` global. Queda: `cramion/Test.h` sigue con su propio `Test::Task`.* — `Script.h`; `Test.h` ya tiene la maquinaria (`Task`, `waitSeconds`, `waitUntil`). Sacarla a `cramion::Task<T>` cancelada en onDestroy/onDisable.
- ✅ **Depuración de C++** — P2 · M — *Hecho en 3.1: modo Depurar (`-O0 -g`, `script.cpp.Debug`), sin tiempo máximo mientras hay un depurador conectado, y «Adjuntar depurador», que escribe el `launch.json` para VS Code (CodeLLDB) y Visual Studio. Faltan el perfil por clase y probarlo a mano.* — `CppScripts.cpp`; `EditorCppScripts.cpp`.
- ✅ **Inspector en Play con valores vivos de `Property<T>`** — P2 · M — *Hecho en 3.1 (`Op::Properties`, `script.cpp.LiveInspectorHz`): el objeto seleccionado, unas veces por segundo, y lo que se cambia le llega al script al momento. Falta probarlo a mano.* — `CppScripts.cpp`; `EditorCppScripts.cpp`.
- ✅ **UIEventTrigger y Button: central, rueda, pointer down/up, pulsación larga** — P2 · S — *Hecho en 3.0.* — `UI.h:124-134, 245-259, 302-335`; `UiRenderer.cpp:317-335`.
- ✅ **Navegación de la UI con mando y teclado (Selectable)** — P2 · M — *Hecho en 3.0 (`UICanvas.navigation`, `UINavigation`). Queda la navegación en los Canvas del mundo (VR).* — `UI.cpp` (foco solo para InputField).
- ✅ **Máscaras no rectangulares y relleno radial** — P2 · M — *Hecho en 3.0 (elipse y sprite, con el borde duro).* — `UI.h:231`; `UI.cpp:828-830`. Minimapa circular, retratos, cooldown radial.
- ✅ **Texto: iconos en línea, enlaces, auto-size, elipsis; CanvasGroup y tweens** — P2 · M — *Hecho en 3.0.* — `UI.h`, `UI.cpp` (parseRichText ~1600).
- **API de Entity: hijos, `valid()` sin RPC, `script<T>()` indexado** — P2 · S — `Script.h:137, 1031`. **No entró en la 3.1.**
- **MCP: lote, `find_entities` paginado y herramientas de Play/UI/NavMesh/Animator** — P2 · M — `EditorMcp.cpp` ~171-515. 300 props = 300 viajes HTTP; `list_entities` devuelve el árbol entero.

#### Mejorar

- 🟡 **Viajes IPC de los scripts** — P1 · M — *Falta juntar callbacks, mensajes y `Create`.* **No entró en la 3.1.** — tabla, punto 6.
- ✅ **Recarga en caliente que recompila todo a `-O2`** — P1 · M — *Hecho en 3.1 (`scripting/CppBuild.h`): un objeto por fuente con caché por contenido, compilación en paralelo, PCH de `cramion/Script.h` y `-O1` en el editor (el juego exportado, `-O2`). En Horizonz, cambiar un `.cpp` pasa de 745 s a 10,6 s. Falta la PCH con MSVC y g++.* — `CppScripts.cpp`.
- **Crear muchas instancias con script: 3 viajes por instancia** — P2 · M — `CppScripts.cpp` ~1756-1800, ~2627-2632. `Op::CreateMany` y presupuesto por frame (resto del tema streaming, fuera de lo que reparan los otros agentes). **No entró en la 3.1.**
- **UI de juego sobre listas de ImGui** — P2 · L — `UiRenderer.cpp:71-90`; `PlayerMain.cpp:1956`; `UI.cpp:387, 667`. Contorno de texto con 8-16 copias y reconstrucción completa cada frame. Pasada propia con texto SDF/MSDF, lotes por atlas y canvas con dirty flag.
- **API generada sin tipos** — P2 · M — `SdkGen.cpp` → `Api.gen.h:983-986`. Firmas C++ reales; los errores salen hoy solo en Play.

### 3.4 Editor y flujo de trabajo

#### Reparar

- 🟡 **Deshacer** — P1 · L — *Falta la ventana Historial.* — `EditorHistory.cpp`.
- 🟡 **Mover o renombrar rompe referencias** — P1 · M — *Sin UUID para todo.* — tabla, punto 8. UE5 redirectores, Godot 4.4 UIDs.

#### Añadir

- ✅ **Play con N clientes y servidor** — P1 · M — *Hecho en 3.0 («Jugar en red»: `CramionServer` y de 1 a 8 `CramionPlayer`). Falta verlo en pantalla y compilarlo en Linux.* — `EditorPhysics.cpp` ~620-700. Imprescindible para probar un 5v5. UE5 Number of Players, Unity Multiplayer Play Mode, Godot Run Multiple Instances.
- ✅ **Dibujo de depuración desde scripts** — P1 · S — *Hecho en 3.0 (`Debug.draw*`, con su propio pase); falta verlo en GPU.* — `Api.gen.h:190-197` (solo `Debug.warn`). `Debug.drawLine/Sphere/Box/Ray/Text` con duración; el editor ya tiene `overlayLine`.
- ✅ **Selección por recuadro, ajuste a vértice y superficie, bajar al suelo** — P2 · M — *Hecho en 3.0. «Bajar al suelo» no mira los agujeros del terreno.* — `EditorViewport.cpp:123-143`; `EditorSceneView.cpp:612`.
- ✅ **Visor de referencias y borrado seguro** — P2 · M — *Hecho en 3.0. Queda un visor gráfico de nodos.* — `EditorProject.cpp:1719-1770` (el modal además recorre carpetas cada frame). Depende del grafo de dependencias (3.2).
- **Shader Graph: subgrafos y materiales derivados (padre e instancias)** — P2 · L — `ShaderGraph.cpp:110-340`; `EditorGraphs.cpp` (vista previa en CPU); `MaterialAsset.h`. **No entró en la 3.1** (rama `v3-shadergraph`, a medias: commit `a555125`).
- **Timeline con pistas de transformación, propiedad, animación, audio y eventos** — P2 · L — `Cinematics.h:199-230`. **No entró en la 3.1** (rama `v3-timeline`, a medias: commit `8e2664a`).
- **Perfilador: GPU en las capturas, memoria, frame debugger y perfilar el juego exportado** — P2 · L — `EditorInsights.cpp`; `EditorApp.cpp:2070-2135`; `profiling/`.
- **Editar varias escenas a la vez (aditivas o subniveles)** — P2 · L — `EditorWorkspaces.cpp:13`. Arte, gameplay e iluminación por separado y sin conflictos de Git.
- **Extensiones del editor desde código (ventanas, inspectores, gizmos, menús)** — P2 · L — no hay API de editor en el SDK. Para el editor de carriles y spawns del MOBA.

#### Mejorar

- 🟡 **Parar Play y el modo prefab rehacen el mundo entero** — P1 · L — *Falta el segundo `ecs::World` (el Stop incremental, `editor.play.IncrementalStop`, sigue apagado).* — `EditorPhysics.cpp:188, 305`; `EditorWorkspaces.cpp:457, 495, 593`. Un segundo `ecs::World` para el escenario del prefab.
- 🟡 **Física en edición** — P1 · S — *Falta medirla.* — tabla, punto 3.
- **Pintar prefabs en modo instanciado** — P2 · M — `EditorPrefabPaint.cpp:1-17`. Hoy cada roca es una instancia completa que entra en todos los costes de arriba.
- ✅ **Consola: hora, filtros por nivel, agrupar repetidos, ir al objeto** — P2 · M — *Hecho en 3.0.* — `EditorLog.h:19-23, 61`; `EditorApp.cpp:2140-2210` (recuento con mutex cada frame, sin clipper con filtro).
- ✅ **Filtro de la Jerarquía** — P2 · S — *Hecho en 3.0.* — `EditorHierarchy.cpp:363-374`. Caché y prefijos `t:`/`l:`/`p:`.
- ✅ **Git: bloqueos LFS y `.gitattributes` completo** — P2 · M — *Hecho en 3.0 (con `.crbake`, `.crterrain`, `.crrefl` y `.crnav` en LFS).* — `EditorPlatform.cpp:138-175`.
- ✅ **Disposiciones con nombre, escala de la interfaz y atajos configurables** — P3 · M — *Hecho en 3.0.* — `ImGuiLayer.cpp:563-568`; `EditorApp.cpp:1350-1380`. Parte de F2-12.

### 3.5 Plataformas, estabilidad y calidad

Ya existe y está bien: manejador de crash con minidump en Windows, escritura atómica de escenas, caché de pipelines validada, `.crwpack` con CRC, actualizador con SHA-256 y rollback, firma de APK, MCP solo en loopback.

#### Reparar

- 🟡 **Licencias en los juegos exportados y dependencias sin versión fija** — P2 · S — *3.0: dependencias fijadas (stb, FSR 1), `THIRD_PARTY_NOTICES.md` completado y la licencia de FFmpeg junto a sus bibliotecas; falta revisar las licencias del export.* — `EditorExport.cpp`; `PackageRelease.cmake:73-81`; `CramionFX/CMakeLists.txt:61, 83` (stb y FidelityFX con `GIT_TAG master`). Revisar si SPIRV-Tools/SPIRV-Cross se enlazan y faltan en `THIRD_PARTY_NOTICES.md`.

#### Añadir

- ✅ **Envío de informes de crash; informe completo en Android y en el player** — P1 · M — *Hecho en 3.0: informe completo en Android, envío opcional (apagado) con el permiso del jugador y el receptor en `web-api`. Queda un panel web para verlos.* — `LoadingScreen.cpp`; `EditorCrashReport.cpp:20-21`; `AndroidSupport.cpp:270-290` (funciones vacías). Subir el `.dmp` al `web-api` propio.
- 🟡 **CI con CTest** — P1 · L — tabla, punto 9. *3.0: Windows, Android, ASan + UBSan y lo generado (SDK y manual); falta la primera pasada en GitHub y Linux (servidor).*
- **Pruebas del render con imágenes de referencia** — P1 · L — ningún test usa `VulkanRenderer` ni `VulkanDevice`. Capturas comparadas, pasada con validación que falle y umbrales en `RenderBench` y `StreamingBench`.
- ✅ **Sanitizers y fuzzing de formatos externos** — P2 · M — *Hecho en 3.0: `CRAMION_SANITIZE` con `rapidos-asan` en verde y 5 objetivos de libFuzzer. Quedan pasadas largas y objetivos de `.crui`, `.crcontroller` y WebSocket.* — `.crwpack`, `.datapack`, escenas y red. Clang ya es el compilador.
- **Player nativo para Linux / Steam Deck** — P2 · L — `EditorExport.cpp:128-132`; ya existen `WindowX11.cpp` y el preset `linux-release`.
- **iOS, macOS, web y consolas** — P2 · XL — solo Vulkan; MoltenVK sería la ruta en Apple. Para Overthrow el objetivo móvil sigue siendo el cliente web en Safari de iPhone, así que no bloquea el port.

#### Mejorar

- ✅ **`.crpack` descomprimido entero al primer arranque y sin verificar** — P1 · L — *3.0: sumas XXH64 por bloque en el `.crpack` y un manifiesto de lo descomprimido que se comprueba al arrancar. Hecho en 3.1: el juego lee los assets del paquete en su sitio (`CramionFX/core/Vfs.h`, `pack.Mode`), verificando cada archivo, también dentro del APK en Android. Quedan la firma del paquete y el servidor dedicado, que aún lo descomprime.* — `PlayerMain.cpp`; `PackMount.cpp`.
- ✅ **Paquetes de la Store con C++ que se compila sin avisar** — P1 · M — *Hecho en 3.0: el código no se compila sin permiso, autores de confianza y la marca «Contiene código C++» en la web.* — `EditorPackageManager.cpp`; `CppScripts.cpp:941`; `web-api/cramion_api.py`. Mostrar los `.cpp` y pedir confirmación; marcar en la web los paquetes con código.
- ✅ **Exportar solo lo que se usa** — P2 · M — *Hecho en 3.0 (apagado por defecto).* — `EditorExport.cpp:341-343` (`pack_folder(Assets)` entero). Depende del grafo de dependencias.
- 🟡 **Actualizador: autenticidad (Ed25519) y firma Authenticode** — P2 · S — *3.0: solo HTTPS, SHA-256 obligatorio, firma Ed25519 de las releases (`crfirma`) y comprobación de Authenticode. Faltan publicar el `.sig` con cada release, encender `require_signature` cuando todas lo traigan y un certificado para firmar el motor con Authenticode.* — `CramionUpdater/src/Update.cpp:686-712` (`if (expected.empty()) return true;`), :208-239 (acepta http).
- **`.crshader` compilados en cada arranque en Windows; caché de pipelines solo al iniciar y cerrar** — P2 · S — `RenderSync.cpp:313-318`; `EditorExport.cpp:619-645`; `VulkanDevice.cpp:1291, 1334`. Empaquetar SPIR-V también en Windows y guardar la caché periódicamente.
- 🟡 **Documentación desfasada** — P3 · S — *3.0: la CI ya comprueba que el SDK y el manual están al día; falta lo demás.* — `README.md` (l.8 «DirectX 12», l.927 «Solo Windows», 11 menciones de Lua); `Api.gen.h` (25 ejemplos `function(...) end`); `UI.h:132`; `CppScripts.h` («Solo Windows»). Generar ejemplos en C++ y comprobar en CI que el manual está al día.
- ✅ **`android:allowBackup="true"` fijo** — P3 · S — *Hecho en 3.0: opción en la configuración de compilación, apagada por defecto.* — `AndroidBuild.cpp:572`.

---

## 4. Orden sugerido

El orden que se propuso el 2026-10-20, versión por versión. La 2.8 no salió por separado: su tanda y la de la 3.0 forman la 3.0.0 (abajo, con la 3.1.0 y lo que queda).

**2.5.2 — Estabilidad (lo que queda)**
ufbx como cargador de FBX.

**2.5.3 — Editor rápido con escenas grandes (lo que queda)**
Recarga en caliente de los tipos que faltan · parar Play y volver de una pestaña sin rehacer el mundo · `UndoHistory::absorb` · medir la física de edición.

**2.6 — Render y VFX para juego (lo que queda)**
Los últimos `waitIdle` · máscara reactiva en DLSS · outlines, capas y viewmodel · decals por clúster 3D · baja latencia.

**2.7 — Gameplay y herramientas**
Prefabs anidados y variantes · scripts: recarga incremental con PCH, corrutinas, orden determinista · capas, aditivas, root motion, eventos y montages · buses de audio · dibujo de depuración · Play multijugador · UI con rotación, máscaras, navegación y texto SDF · depuración de C++ e Inspector en Play.

**2.8 — Producción y plataforma**
CI con CTest y pruebas del render · informes de crash enviados · VFS sobre `.crpack` y firma · grafo de dependencias, exportar solo lo usado y visor de referencias · aviso de C++ en paquetes de la Store · firma del actualizador · sanitizers y fuzzing · licencias en el export · player de Linux.

**3.0 — AAA y red competitiva**
Red autoritativa con predicción y reconciliación, RPC y hitboxes por hueso · niebla en froxels · sondas con caja · GTAO · HDR10 · terreno avanzado · HLOD texturizado · morph targets · Timeline con pistas · perfilador de memoria y GPU · edición multiescena · extensiones del editor. Y lo grande de MEJORA.md: B7/B8 (bindless e instancia con material), B3, B11/B12.

**3.0.0 — las dos tandas del ROADMAP (`rm-integra`, que iba a ser la 2.8.0, y `v3-integra`)**
Hecho: dibujo de depuración, corrutinas, `Time.timeScale` y orden de ejecución · mezclador de audio con efectos, consultas con forma y juntas completas · capas, aditivas, root motion, eventos, curvas y montages · formas de mezcla en la GPU · capas de render, viewmodel, Outline y DLSS reactivo · baja latencia, HDR10/scRGB y LUT .cube · sondas con caja y GTAO · niebla, orden y OIT en lo transparente · color de vértice y datos por instancia · terreno con agujeros, triplanar y mezcla por altura · UI de juego (giro, navegación, máscaras, texto, grupos, tweens) · navegación horneada con enlaces, áreas y tipos de agente · red con RPC, no fiables, deltas, informes del servidor y Jugar en red · prefabs anidados y variantes · grafo de dependencias, borrado seguro y exportar solo lo usado · UX del editor (recuadro, ajustes, Consola, filtro, disposiciones, escala, atajos) · actualizador firmado, código de los paquetes con permiso e integridad del `.crpack` · RAM, informes de cierre y ASTC/ETC2 en Android · CTest, CI, sanitizers y fuzzing · ufbx detrás de una CVar · restos (macros por llamada, absorb del World Partition, FFmpeg repartido, lightmaps sin esperas, mandos HID). Todo lo visual queda por probar a mano en GPU y en el editor (ver CHANGELOG.md, «Falta probar»).

**3.1.0 — recarga rápida de C++, el hilo principal y el paquete sin descomprimir (`v31-integra`)**
Hecho: recarga de C++ por objeto con caché, en paralelo y con PCH, y `-O1` en el editor · modo Depurar, «Adjuntar depurador» e Inspector en vivo · física, RenderSync y lista del render repartidos entre hilos · el juego lee del `.crpack` sin descomprimirlo (VFS), también en Android. Queda probarlo a mano en el editor, en GPU y en un móvil (ver CHANGELOG.md, «Falta probar»).

**Lo que queda de la 3.0, cada bloque en su rama (sin fusionar)**
- Timeline con pistas — rama `v3-timeline`, a medias (commit `8e2664a`, sin revisar).
- Shader Graph: subgrafos y materiales derivados — rama `v3-shadergraph`, a medias (commit `a555125`, sin revisar).
- Scripts de C++: API de Entity, `CreateMany` y viajes IPC — sin empezar.
- Compresión de clips y opciones de importación — rama `v3-anim2`, sin empezar.
- El hilo principal a 60 FPS en escenas con miles de objetos (sección 3.2).

---

## 5. Relación con los otros documentos

- **[`PENDIENTES.md`](PENDIENTES.md):** lo primero sigue siendo probar en los proyectos el trabajo del 2026-10-19 y el de la 3.0 (la lista de la 3.0 está en `CHANGELOG.md`, «Falta probar»).
- **[`MEJORA.md`](MEJORA.md):** las optimizaciones de la sección 3 (B1-B19) y el plan de gama baja (F2-x, F3-x) siguen vigentes. Aquí solo se citan: B8 (la versión ligera de parámetros por instancia de la sección 3.1 no la sustituye), B11/B12 (el HLOD texturizado de la sección 3.1 es lo que le falta al HLOD que ya existe), B14, B17 y F2-12 (las preferencias del editor de la sección 3.4).
- **[`PLAN-LIGHTMAPS.md`](PLAN-LIGHTMAPS.md):** los lightmaps UV2 no se tratan aquí. Su xatlas se puede reutilizar para hornear el HLOD texturizado.
- **En curso por otros agentes (no contados como pendientes nuevos):** streaming de GPU, memoria y VMA, duplicados, sombras de contacto. De esos temas aquí solo queda lo que sigue sin cubrir: los `waitIdle` de las pasadas (fluidos, follaje, VFX, sprites y vóxeles) y la creación de scripts por IPC al instanciar.
