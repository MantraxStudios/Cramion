# Notas del bloque MATERIAL (rama v3-material)

Base: `dd0e5ca` (main, 2.8.0 sin publicar). Bloque `v3-material` de la tanda 3.0: **color de vertice** de punta a punta,
**datos por instancia tambien en `vertex()`**, **nombres de depuracion en la GPU** y **una sola voronoi** para los
`.crshader` y el Shader Graph. Todo aditivo y apagado por defecto (`MeshRenderer.vertex_color = false`, `vertexColor`
de las mallas por codigo `false`, `CRAMION_VK_DEBUG_NAMES` sin poner): las escenas, prefabs, `.crdata`, `.crmat`,
`.crshader`, `.crshadergraph`, scripts y juegos de antes cargan y se ven igual. Sin push constants nuevas (la de la
sombra de los `.crshader` sigue en 128 B: un bit mas en `flags`), sin pases ni palancas nuevos, sin campos nuevos en
`[Rendimiento]`. Unico cambio visible sin tocar nada: el nodo Voronoi de un Shader Graph cambia de dibujo la proxima vez
que se guarda el grafo (ver Riesgos). **Nada de lo visual se ha visto todavia en GPU ni en el editor.**

Compila sin errores ni avisos nuevos (`CramionFX_shaders`, `CramionCore`, `CramionEditor`, las pruebas de abajo y
`cramion_sdkgen`) y pasan `CramionShaderTests`, `CramionMeshTests`, `CramionFbxTests`, `CramionApiMeshApiTests`,
`CramionApiEntityApiTests` y `CramionMaterialTests` (detalle en *Pruebas y resultado*).

**Continuacion 06/12.** El 04/12 el bloque quedo hecho (commits `cd6593c` y `54c3fa4`) y solo faltaba el commit de
estas notas cuando se corto por el limite de uso (no habia cambios de codigo sin commit: el `.patch` del respaldo esta
vacio y el `.tar` solo traia este archivo, igual al del worktree). Revisado el diff entero contra el encargo y las cuatro
lineas 🟡 del ROADMAP (voronoi comun, `Mesh.colors` + interfaz del editor, `INSTANCE_DATA` en `vertex()` + su nodo,
nombres en pipelines y texturas): todo esta y se deja como estaba. Revisados a mano los puntos delicados: el hueco del
registro que leen `surface.vert` y `surface_shadow.vert` (el mismo `bone_offset` / `gl_InstanceIndex` en que
`writeLightmapRecords` lo escribe, primero y ultimo de cada dibujo), que el binding 8 del set 0 este escrito en
`skin_sets_` (el set 0 de la sombra) y que todas las pasadas usen el mismo `frameSetLayout()` (terreno, voxeles,
follaje, agua: siguen siendo compatibles), los bits de `flags` de la sombra (1, 2 y 8-15, sin pisarse), el hash PCG de
la CPU frente al de `surface_common.glsl`, el OBJ con color en trozos paralelos (los indices se validan antes de
`buildMesh`) y que todos los sitios que copian `receive_decals` copien tambien `vertex_color`. Unicos cambios: el
manual ya no dice que PIX ve los nombres (PIX no captura Vulkan) y dos riesgos mas en *Riesgos*. Recompilado en
`build-rm` (todo estaba al dia: `CramionEditor`, los shaders y `cramion_sdkgen` sin cambios, 0 avisos) y vueltas a
pasar las seis suites del bloque, sin fallos (ver *Pruebas y resultado*).

## Entrada para el CHANGELOG (estilo de CHANGELOG.md)

### Color de vertice, datos por instancia, voronoi y nombres de depuracion en la GPU
- **Color de vertice de punta a punta** (como el `COLOR_0` de glTF; RGBA8, 4 bytes por vertice y solo en los modelos que lo traen: una malla sin color no ocupa mas ni dibuja mas lento):
  - **Importar**: FBX (assimp y ufbx) y glTF/GLB ya lo traian a `ModelData::vertex_colors`; ahora con pruebas. **OBJ, nuevo**: `v x y z r g b` y `v x y z r g b a` (MeshLab, ZBrush, Blender, Houdini), de 0 a 1 o de 0 a 255 si algun canal del vertice pasa de 1; en un OBJ con color, los vertices sin el quedan en blanco; `v x y z w` (un numero de mas) sigue sin color. Un OBJ sin color no lleva `vertex_colors` (sin coste).
  - **Mallas por codigo**: `Mesh.colors` (`colors()` / `setColors(lista)` en C++ y en el SDK): un `Vec3` (alfa 1) o `{r, g, b, a}` de 0 a 1 por vertice; lista vacia = sin color. `validate()` avisa si no hay tantos como vertices. Material de submalla: campo `vertexColor` en `setMaterial` / `getMaterial` (en vivo, sin volver a subir la malla).
  - **Por objeto**: `MeshRenderer.vertex_color` (Inspector: *Color de vertice*; `entity().setMaterialParam("vertexColor", true)`): el color de vertice multiplica el color base de todos sus materiales solo en ese objeto, sin otro `.crmat`. Va en el registro por instancia (bit 1 de `info.w` de `GpuLightmapRecord`): no rompe el instanciado. Lo aplican `skinned.frag`, `surface.frag` (tras `surface()`, como el tinte), `surface_forward.frag` y `glass.frag`. El static batching deja fuera a esos objetos, como a los que tienen tinte o datos propios.
  - **Material**: la casilla *Color de vertice* en el editor de materiales (el `.crmat` ya guardaba `vertex_color`, pero no se podia marcar); en vivo.
  - **Shaders propios**: `VERTEX_COLOR` tambien con `domain transparent` (`surface_forward.frag`) y en la sombra de `vertex()` (`surface_shadow.vert`): la sombra se mueve igual que el objeto aunque `vertex()` use el color. En el Shader Graph, el nodo *Color de vertice* de siempre.
  - **Vista de depuracion *Color de vertice*** (boton **LM** de la vista Escena; MCP `set_lighting_mode {"debug_view": "vertex_color"}`): el color tal cual, sin luz; magenta oscuro = el modelo no lo trae (terreno, follaje y voxeles tambien). Va por la tuberia de las vistas de los lightmaps (`SceneDrawMode::VertexColor`): sin coste fuera de ella.
- **`INSTANCE_DATA` tambien en `vertex()`** (y en su sombra): los dos `vec4` de `MeshRenderer.instance_data` (Inspector *Datos de instancia 0* / *1*, `setMaterialParam(0/1, ...)`), que antes valian cero en los vertices. `surface.vert` y `surface_shadow.vert` leen el registro del hueco de su instancia (con instanciado por GPU, el de cada instancia). Un `vertex()` que no los usa no lee nada mas (el compilador quita el buffer). En el modo compatible no hay `.crshader`: siguen en cero.
- **Nodo *Datos de instancia*** (Entrada) en el Shader Graph: *Dato 0* y *Dato 1*, en la superficie y en los vertices (en la vista previa, cero).
- **Una sola voronoi**: `voronoi(p, jitter)` (`vec2` y `vec3`) en los `.crshader`; `voronoi(p)` es `jitter` = 1 (la de siempre, mismo resultado). El nodo *Voronoi* del Shader Graph llama a esa funcion (antes tenia su propia copia con otro hash) y gana la salida *Bordes* (F2 - F1); su vista previa en la CPU replica el hash de la GPU. Un grafo ya guardado conserva su `.crshader`; al volver a guardarlo, las celdas cambian de sitio (otro hash).
- **Nombres en RenderDoc y Nsight**: con la validacion o con la variable de entorno **`CRAMION_VK_DEBUG_NAMES=1`** (nueva: `VK_EXT_debug_utils` sin la validacion ni su coste; si el driver no la tiene, se dice en la consola y todo sigue igual). Los pipelines sin nombre propio llevan el de sus shaders (`skinned.vert + skinned.frag`), los de los `.crshader` el de su archivo (`crshader Shaders/Agua.crshader (G-buffer)`, `(transparente)`, `(sombra)`, `(sombra local)`) y las texturas de los modelos `Modelo: textura`. Sin la extension ni se calculan.
- Pruebas: `CramionShaderTests` (color de vertice y datos por instancia en `surface()`, `vertex()` y su sombra, transparente, variante del modo compatible, nodos del grafo y voronoi en la CPU), `CramionMeshTests` (colores de `Mesh`, OBJ con color, static batching), `CramionFbxTests` (FBX con assimp y ufbx, glTF), `CramionApiMeshApiTests` (`colors`, `vertexColor`) y `CramionApiEntityApiTests` (`setMaterialParam("vertexColor")`).

## Archivos tocados

Nuevos:
- `docs-src/pages/color-vertice.html` (manual: color de vertice, datos por instancia, voronoi, nombres en RenderDoc), registrada en `docs-src/pages.json` (grupo *Graficos*, tras *graphics*).
- `NOTAS-V3-material.md` (este archivo).

Modificados (bloques localizados, lo nuevo al final de cada struct/lista):
- Shaders: `surface_common.glsl` (`voronoi(p, jitter)` vec2/vec3 y las de siempre como envoltorio; comentarios de `VERTEX_COLOR`/`INSTANCE_DATA`), `surface.vert` (registro de la instancia para `INSTANCE_DATA`, fuera del modo compatible), `surface_shadow.vert` (color de vertice, set 1 binding 11, e `INSTANCE_DATA`), `surface_shadow.frag` (comentario de `flags`), `surface.frag` y `surface_forward.frag` (`VERTEX_COLOR` en el transparente; color de vertice por instancia), `skinned.frag` y `glass.frag` (color de vertice por instancia), `lightmap_common.glsl` (`instanceVertexColor()`), `gbuffer_surface.glsl` (vista de depuracion 4).
- `CramionFX/include/CramionFX/vk/GpuTypes.h`: `GpuLightmapRecord::kFlagVertexColor` (bit 1; el registro sigue en 64 B).
- `CramionFX/include/CramionFX/vk/SkinnedPass.h`, `src/vk/SkinnedPass.cpp`: `GpuSurfaceShadowPush::kVertexColor` (bit 2 de `flags`, sigue en 128 B); binding 8 del set 0 tambien en los vertices (no en el modo compatible); nombres de los modulos de los `.crshader`.
- `CramionFX/src/vk/VulkanRenderer.cpp` (compartido): el bit del color de vertice en la sombra de los `.crshader` y `nameSurfaceShader` (al final del archivo de esas funciones). `VulkanRenderer.h`: `SceneDrawMode::VertexColor = 7` (al final del enum) y `nameSurfaceShader`.
- `CramionFX/src/vk/VulkanRendererLightmaps.cpp`: bit del color de vertice en el registro; vista de depuracion 4.
- `CramionFX/include/CramionFX/scene/Scene.h`: `Actor::vertex_color` (al final) y `hasInstanceParams()`.
- `CramionFX/src/asset/ObjLoader.cpp`: color de vertice de las `v`.
- `CramionFX/src/vk/SkinnedModel.cpp`: nombre de las texturas.
- `CramionFX/include/CramionFX/vk/VulkanShader.h`, `src/vk/VulkanShader.cpp`: `nameModule`, `moduleName`.
- `CramionFX/include/CramionFX/vk/VulkanCompat.h`, `src/vk/VulkanCompat.cpp`: nombre automatico de los pipelines.
- `CramionFX/include/CramionFX/vk/VulkanInstance.h`, `src/vk/VulkanInstance.cpp`: `CRAMION_VK_DEBUG_NAMES`, `debugUtilsEnabled()`.
- `CramionFX/include/CramionFX/vk/VulkanDevice.h`, `src/vk/VulkanDevice.cpp`: las etiquetas tambien con `CRAMION_VK_DEBUG_NAMES`.
- `CramionCore/include/CramionCore/ecs/Components.h` (compartido), `src/ecs/Components.cpp`: `MeshRenderer::vertex_color` (al final del struct; campo reflejado `vertex_color`, se guarda en la escena y sale en el Inspector).
- `CramionCore/src/ecs/RenderSync.cpp` (compartido): `actor.vertex_color` y `nameSurfaceShader` en los tres sitios donde un `.crshader` queda instalado.
- `CramionCore/src/ecs/StaticBatching.cpp`: fuera del lote los objetos con `vertex_color`.
- `CramionCore/include/CramionCore/ecs/RuntimeMesh.h`, `src/ecs/RuntimeMesh.cpp`: `Mesh::colors`, `MeshMaterial::vertex_color`, `packColor`/`unpackColor`, `validate`, `clear`, `toModelData`, `applyFactors`.
- `CramionCore/src/scripting/native/MeshApi.cpp`: propiedad `colors`, `vertexColor` en `setMaterial`/`getMaterial`.
- `CramionCore/src/scripting/native/EntityApi.cpp`: `setMaterialParam("vertexColor", bool)`.
- `CramionCore/include/CramionCore/asset/ShaderGraph.h`, `src/asset/ShaderGraph.cpp`: nodo `instance_data` (al final del enum `K`), Voronoi con la funcion comun y salida *Bordes*, `voronoiPreview` (hash PCG de la GPU en la CPU), evaluador.
- `CramionCore/src/asset/SurfaceShader.cpp`: comentarios de la plantilla de un `.crshader` nuevo.
- `CramionEditor/src/EditorMaterials.cpp` (casilla *Color de vertice*), `EditorSceneView.cpp` (vista *Color de vertice* en **LM**), `EditorApp.cpp` (rango de las vistas), `EditorLighting.cpp` y `EditorMcp.cpp` (`debug_view: "vertex_color"`).
- SDK: `CramionCore/sdk/cramion/Api.gen.h` y `EntityApi.gen.inc` regenerados con `cramion_sdkgen` (solo `Mesh::colors()` / `setColors()` y la documentacion de `setMaterialParam`).
- Pruebas: `CramionCore/tests/ShaderTests.cpp`, `MeshTests.cpp`, `FbxTests.cpp`, `tests/native/MeshApiTests.cpp`, `tests/native/EntityApiTests.cpp`.
- Manual: `docs-src/pages/shaders.html`, `shader-graph.html`, `mallas.html`, `materiales.html`, `iluminacion-horneada.html`.

No se tocan `CoreApi.cpp`, `Script.h`, `PlayerMain.cpp`, `CMakeLists.txt`, `CHANGELOG.md`, `README.md` ni `ROADMAP.md`.
Tampoco se regeneran `docs/manual`, las paginas `docs-src/pages/cpp-*.html` (las rehace `build_manual.py` con
`gen_cpp_api.py` desde el SDK) ni la referencia de componentes (`cramion_docgen`).

## CVars y variables de entorno
- Ninguna CVar nueva.
- Variable de entorno **`CRAMION_VK_DEBUG_NAMES=1`**: activa `VK_EXT_debug_utils` sin la validacion para tener nombres de pipelines, modulos, texturas y pases en las capturas. Con la validacion (solo el editor compilado en Debug) ya estaban activos; en Release y en CramionPlayer, esta variable es la unica forma de tenerlos.

## API nueva
- Scripts (SDK de C++ y consola): `Mesh.colors` (lectura: lista de `{r, g, b, a}`; escritura: `Vec3` o `{r, g, b(, a)}` por vertice), campo `vertexColor` del material de una submalla (`setMaterial`/`getMaterial`), `entity().setMaterialParam("vertexColor", bool)`.
- Componentes: `MeshRenderer.vertex_color` (bool, `false`).
- `.crshader`: `voronoi(vec2 p, float jitter)`, `voronoi(vec3 p, float jitter)`; `VERTEX_COLOR` en `domain transparent` y en la sombra de `vertex()`; `INSTANCE_DATA(i)` en `vertex()`.
- Shader Graph: nodo `instance_data` (*Datos de instancia*); el nodo `voronoi` con una tercera salida (*Bordes*).
- C++ del motor: `ecs::Mesh::colors`, `ecs::MeshMaterial::vertex_color`, `ecs::Mesh::packColor` / `unpackColor`; `assets::shadergraph::voronoiPreview`; `scene::Actor::vertex_color`; `gfx::GpuLightmapRecord::kFlagVertexColor`; `gfx::GpuSurfaceShadowPush::kVertexColor`; `gfx::SceneDrawMode::VertexColor`; `gfx::VulkanRenderer::nameSurfaceShader`; `gfx::VulkanInstance::debugUtilsEnabled`; `gfx::shaders::nameModule` / `moduleName`.
- MCP: `set_lighting_mode` acepta `debug_view: "vertex_color"` y `lighting_state.debug_view` puede devolverlo.

## Pruebas y resultado

Todas con `bajo.sh` (silencio, prioridad baja), sin GPU ni ventanas, en `build-rm` (Release, clang):
- `CramionShaderTests`: 42 comprobaciones, 0 fallos. Nuevas: `VERTEX_COLOR` e `INSTANCE_DATA` en `surface()`, `vertex()` y la sombra de `vertex()` (compilan con shaderc y el SPIR-V pide set 0 binding 8 en los vertices y set 1 binding 11 en la sombra); un `vertex()` sin `INSTANCE_DATA` no pide el binding 8; `domain transparent`; **variante del modo compatible** de las tres plantillas (compila y los vertices no piden el binding 8); **empaquetado del registro de la instancia** (en el SPIR-V de los vertices, la sombra, el G-buffer y el transparente: array de 64 B con `info` en 16 y `data[2]` en 32, como `GpuLightmapRecord` en C++; bits 1 y 2 de `info.w`); nodo *Datos de instancia* y *Voronoi* del grafo (generar con la voronoi comun, compilar con sombra, vista previa determinista, rangos, `jitter` 0 = cuadricula, lejos del origen y NaN sin desbordar, salidas del evaluador = `voronoiPreview`, datos de instancia a cero en la vista previa).
- `CramionMeshTests`: 215 comprobaciones, 0 fallos. Nuevas: `packColor`/`unpackColor` (orden RGBA8, recorte, NaN), `Mesh::colors` -> `ModelData::vertex_colors` (sin colores no lleva nada; tamano distinto: `validate` lo dice y no se sube), `MeshMaterial::vertex_color`, `clear`; **OBJ** con `r g b` (0..1), con `r g b a` en 0..255, con color solo en algunos vertices (blanco los demas), con `w` y sin color; `MeshRenderer.vertex_color` se guarda con la escena y deja el objeto fuera del static batching.
- `CramionFbxTests`: 70 comprobaciones, 0 fallos. Nuevas: FBX con `LayerElementColor` (ByPolygonVertex + IndexToDirect, un color por cara) con **assimp y con ufbx** (un color por vertice, seis caras de su color, arriba verde y abajo rojo) y sin la capa (sin color); **glTF** con `COLOR_0` VEC4 float (assimp; con su alfa).
- `CramionApiMeshApiTests`: 60 comprobaciones, 0 fallos (nuevas: `colors` con Vec3 / `{r, g, b}` / `{r, g, b, a}`, errores, lista vacia, `vertexColor` en `setMaterial`/`getMaterial` como factor sin volver a subir la malla).
- `CramionApiEntityApiTests`: 133 comprobaciones, 0 fallos (nuevas: `setMaterialParam("vertexColor", true/false)`).
- `CramionMaterialTests`: 45 comprobaciones, 0 fallos (sin cambios; por el `.crmat` con `vertex_color`).
- El ejemplo `Roca.crshader` del manual compila (`CramionShaderTests <archivo>.crshader`; el 06/12, sacado tal cual de `color-vertice.html`, tambien con `domain transparent`).
- Los 11 shaders tocados o que incluyen lo tocado (`surface.vert`, `surface_shadow.vert/.frag`, `surface.frag`, `surface_forward.frag`, `skinned.frag`, `glass.frag`, `foliage.frag`, `grass.frag`, `terrain.frag`, `voxel.frag`) compilan con `glslc` normal (Vulkan 1.3) y compatible (Vulkan 1.0 + `CRAMION_COMPAT`), ademas de `CramionFX_shaders`.
- Durante el bloque fallaron dos comprobaciones nuevas por errores de la propia prueba (una constante RGBA8 mal escrita y el alfa que `Evaluator::output` fuerza a 1 para dibujar); corregidas.
- **06/12**: recompilado `build-rm` (`CramionFX_shaders`, las seis pruebas, `cramion_sdkgen` y `CramionEditor`: nada que recompilar, solo se reenlazaron `CramionShaderTests` y `CramionMeshTests`; 0 avisos; el SDK regenerado es identico al del commit) y vueltas a pasar, de una en una con `bajo.sh ctest -R`, las seis suites de arriba con los mismos numeros: 42 + 215 + 70 + 60 + 133 + 45 comprobaciones, 0 fallos.
- No pasadas aqui: las demas suites rapidas que usan `MeshRenderer` o el Shader Graph (`CramionCoreTests`, `CramionPrefabTests`, `CramionSceneLoadTests`, `CramionRenderLayersTests`, `CramionFeatures21Tests`, `CramionNativeApiTests`). No estaban compiladas en `build-rm` y la cola de compilacion compartida tenia 13 esperando: se cancelo esa compilacion opcional sin llegar a empezar. Leidas sus pruebas, ninguna compara JSON fijo de `MeshRenderer` ni cuenta nodos del grafo: el campo nuevo vale `false` por defecto y el lector JSON deja en su valor por defecto los campos que faltan (lo mismo que ya prueba `CramionRenderLayersTests` quitando de la escena los campos de las capas). Las pasara `ctest -L rapidos` en `v3-integra`.

## Pendiente y por que
- **Nada se ha visto en la GPU ni en el editor** (prohibido abrirlos en esta tanda): la vista de depuracion, el color por objeto, `INSTANCE_DATA` en los vertices y la sombra, y los nombres en RenderDoc estan comprobados solo hasta el SPIR-V (compilan, piden los bindings que deben) y por lectura del codigo.
- **Mas de 2 `vec4` por instancia** (el registro mide 64 B y lo comparten los lightmaps, el tinte y los decals): ampliarlo cambia el tamano del buffer de todos los objetos; con 2 `vec4` cabe lo habitual (como los 8 floats de Custom Primitive Data que se suelen usar). Se deja asi.
- **Color de vertice en el terreno, la vegetacion procedural, los voxeles y las particulas**: no tienen `COLOR_0` (su color sale de sus propios datos); en la vista de depuracion salen en magenta.
- **Referencia de componentes** (`docs-src/pages/componentes-*.html`): la genera `cramion_docgen` y ya iba atrasada respecto a `MeshRenderer` (no lista tinte, datos ni capas); no se regenera aqui para no pisar a otros bloques. Al regenerarla en la integracion saldra `vertex_color`.
- **`docs/manual`** sin regenerar (lo pide la tanda).
- El SDK (`Api.gen.h`) se regenero con `cramion_sdkgen`; si otro bloque tambien lo regenera, en la integracion basta con volver a ejecutarlo.

## Riesgos
- **Conflictos al integrar con `v3-shadergraph`**: los dos tocan `ShaderGraph.cpp`/`.h` (enum `K`, catalogo de nodos, `Gen::emit`, evaluador) y `ShaderTests.cpp` (y quiza `EditorMaterials.cpp`). Los cambios de este bloque son pocos y localizados (nodo nuevo al final del enum; el caso Voronoi; `voronoiPreview` sustituye a `voronoi2`).
- **Voronoi del Shader Graph**: los grafos guardados con una version anterior cambian de dibujo (celdas en otro sitio) la proxima vez que se guardan, porque el hash es otro. Su `.crshader` ya generado no cambia hasta entonces. Esta en el manual.
- **Binding 8 del set 0 en los vertices** (solo fuera del modo compatible): una etapa de vertices mas con ese storage buffer en los layouts de la geometria y las sombras (5 en vertices; el camino completo exige al menos 8). En el modo compatible no cambia nada.
- **Color de vertice por objeto en los modelos con LOD o mallas que no lo traen**: si el modelo no tiene color, el shader lee blanco (no cambia nada). Con LOD generado, el color va con cada nivel como antes (`MeshLod`).
- **Nombres automaticos de pipelines**: solo con la extension activa; guardan un mapa modulo -> nombre que no se limpia al destruir modulos (un handle reutilizado se renombra al nombrar el nuevo). Solo memoria de depuracion.
- `MeshRenderer` gana un campo reflejado: las escenas y prefabs sin el lo leen en `false`; un motor anterior ignora el campo al abrir una escena guardada con este.
- **`voronoi(p, jitter)` es una sobrecarga nueva en `surface_common.glsl`**: un `.crshader` propio que ya definiera una funcion `voronoi(vec2, float)` o `voronoi(vec3, float)` dejaria de compilar (redefinicion; el error sale en la consola con su linea). Las de siempre (`voronoi(p)`) no cambian ni de resultado. No hay ningun `.crshader` en el repositorio ni en los proyectos revisados el 06/12 (`D:/Trabajo/Horizonz*`, `Survivox` y `NewProyects/Space`, `Crew`, `Grew`, `titan`, `cramion-preR5`); los `.crshader` generados por el Shader Graph llevaban `sg_voronoi`, que no choca.
- **El color de vertice se toma como lineal** (como el `COLOR_0` de glTF y como ya hacia la casilla del `.crmat` en 2.8): los FBX y OBJ que lo guardan en sRGB (Blender en FBX, MeshLab) se ven algo mas claros que en el programa de origen. No se convierte para no cambiar los modelos que ya lo usaban; si molesta, una opcion de importacion (pendiente) podria pasarlo de sRGB a lineal.

## Que probar a mano (GPU / editor)
1. Importar un FBX/glTF con color de vertice (p. ej. de Blender, *Color Attribute*) y un OBJ de MeshLab con `v x y z r g b`: vista Escena > **LM** > *Color de vertice*: se ve el color sin luz; un modelo sin color sale magenta oscuro.
2. Su material: casilla *Color de vertice* en el editor de materiales: el color base se multiplica al momento. Quitarla y ponerla en el `MeshRenderer` de un solo objeto: solo ese cambia; con 50 copias del modelo, el instanciado sigue (mismas llamadas de dibujo en las estadisticas).
3. Un `.crshader` con `vertex()` que usa `INSTANCE_DATA(0).w` para inflar y `VERTEX_COLOR`: cambiar *Datos de instancia 0 (w)* en el Inspector mueve los vertices **y su sombra** (sol y luz local). Con varias copias instanciadas, cada una con su valor.
4. El mismo con `domain transparent` y `VERTEX_COLOR` en `surface()`.
5. Shader Graph: nodo *Datos de instancia* a la emision y al desplazamiento; nodo *Voronoi* con *Bordes*; la vista previa del nodo debe parecerse a lo que se ve en la escena (misma funcion).
6. Script C++: `Mesh::create` + `setColors(...)` + `setMaterial(0, Value{{"vertexColor", true}})` (ejemplo del manual, *Color de vertice*) y `entity().setMaterialParam("vertexColor", true)`.
7. RenderDoc con `CRAMION_VK_DEBUG_NAMES=1` (sin validacion): pipelines con nombre (`skinned.vert + skinned.frag`, `crshader ... (G-buffer)`), texturas `Modelo: textura`; sin la variable, nada cambia (y la consola no dice nada).
8. Modo compatible (`CRAMION_VK_COMPAT=1` o un movil): todo se ve como antes; la casilla del `MeshRenderer` tambien funciona alli (`skinned.frag` compatible).
