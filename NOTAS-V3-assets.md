# NOTAS v3-assets: dependencias de los assets, exportar lo usado, borrado seguro, recarga y LFS (tanda 3.0)

Rama `v3-assets` (desde main dd0e5ca, 2.8.0 sin publicar), worktree `Cramion-v3-assets`, build `build-rm`.

## Continuacion 06/12 (cierre tras el corte del 04/12)

El agente del 04/12 se corto con todo escrito pero sin compilar el editor (su ultima compilacion fallo en
`AssetDependencies.cpp`: una variable `near`, que `windows.h` define como macro). Revisado todo lo hecho; lo que
estaba bien se queda tal cual. Cambios de esta continuacion:
- Compila: `near` -> `beside`; `freshAssetGraph` recoge lo que termino sin lanzar trabajos nuevos (`hold`) y aplica
  ahi mismo las rutas que esperaban (eran los cambios sin commit del corte).
- **Error corregido**: los ajustes del proyecto que se leen como raices incluian `ProjectSettings/BuildConfigs.json`,
  que nombra las escenas y la lista *Siempre* de **todas** las configuraciones: exportar la "Demo" con
  *solo lo usado* metia las escenas de la configuracion "Completa". Ahora se salta (las de la configuracion
  exportada van aparte).
- **Error corregido**: la escena abierta iba siempre al paquete aunque hubiera otra escena inicial (la del proyecto o
  la de la configuracion); ahora va la misma inicial que elige `startExport`. La vista previa (*Ver que quedaria
  fuera*) usa las mismas raices que la exportacion (antes no contaba la escena inicial: la ensenaba fuera).
- Dialogos por nombre: `Dialogue.start("Mercader")` / `"Dialogos/Mercader"` buscan el `.crdialog` por nombre o sin
  extension (`findDialogue`); el grafo no los veia y *exportar solo lo usado* los dejaba fuera.
- Escenas de la lista que ya no existen (renombradas o borradas; `build_scenes` guarda rutas): antes no arrastraban
  nada sin avisar; ahora `ExportSelection::missing_roots`, aviso en el informe y en el mensaje final, y en naranja con
  su boton para quitarlas en la configuracion.
- Pruebas ampliadas (dialogos, escena y carpeta de la lista que no existen) y manual al dia.

## Revision (06/12, revisor independiente)

Revisado `git diff main...v3-assets` entero (motor, editor, MCP, exportacion, recargas, LFS, pruebas y manual) contra
lo pedido. Lo pedido esta (grafo con indice inverso, incremental y cache; API y MCP; exportar solo lo usado con sus
raices e informe; Buscar referencias y borrado seguro, tambien por MCP, y la ventana de borrar sin recorrer carpetas
cada frame; recargas; `.gitattributes` y bloqueos LFS) y lo revisado sin cambios esta bien: `TerrainPass::reloadLayerFile`
retira el juego de descriptores viejo `frames_ + 1` frames (seguro con la GPU), sprites/UI/cielo recargan en el hilo
principal, la escena inicial es la misma que elige `startExport`, `BuildConfigs.json` viejo carga con los campos nuevos
apagados, los trabajos (`JobSystem`) publican su resultado con acquire/release, el MCP corre en el hilo principal
(`pollMcp`) y la plantilla y el *Completar* de `.gitattributes` no duplican lineas. Coste sin usar lo nuevo: el grafo
se construye siempre en un hilo de disco al abrir (con cache: solo lo cambiado; es lo que da *Buscar referencias* y
el borrado seguro) y la exportacion con la opcion apagada hace lo mismo que antes. Errores encontrados y corregidos:

1. **Exportar solo lo usado metia de mas por `ModelMaterials.json`**: los ajustes que cuentan como raices eran todo
   `ProjectSettings/` menos `BuildConfigs.json`, y `ModelMaterials.json` (del editor: el material extraido de cada
   modelo importado, por UUID) arrastraba todos esos materiales y sus texturas aunque ninguna escena los usara.
   Ahora `assets::exportSettingsFiles()` (motor, probada) deja fuera los del editor en la raiz de `ProjectSettings`:
   `BuildConfigs.json`, `ModelMaterials.json`, `Packages.json`, `BrowserFavorites.txt` y `EditorViews.ini`.
2. **Exportar solo lo usado dejaba fuera la interfaz tactil del reproductor**: `PlayerMain.cpp` carga por nombre fijo
   `UI/Pixel/Fuentes/HorizonzPixel-Bold.ttf`, `UI/Pixel/medallon.png` y `UI/Pixel/orbe_marco.png` (Horizonz); nada
   de `Assets/` los nombra, asi que se quedaban fuera y el juego salia con circulos y la fuente de ImGui. Ahora
   `ExportRoots::engine_files` (encendido) mete los de `engineConventionFiles()` si existen (si no, sin aviso).
3. **Carpeta y prefab con el mismo nombre**: `"Prefabs/Enemigo"` con `Prefabs/Enemigo/` (sus texturas) y
   `Prefabs/Enemigo.crprefab` solo enlazaba la carpeta: el prefab se quedaba fuera al exportar y borrarlo no avisaba.
   Ahora cuentan los dos (igual con escenas y dialogos).
4. **`VoxelWorld.textures`** (la carpeta de texturas de los bloques, que el juego lee entera) en la raiz de Assets
   (`"Bloques"`, sin `/`) no se veia como carpeta. `textures` es ahora una clave de carpeta.
5. **`.crclipmeta`** (eventos de los clips de un modelo, con parametros) no se leia: un sonido nombrado solo en un
   evento se quedaba fuera. Se lee como JSON; la cache pasa a la version 2 (la primera apertura relee todo una vez).
6. **`TextureCache/` con las texturas de todos los materiales**: con *solo lo usado*, la exportacion seguia
   comprimiendo y metiendo en el paquete las texturas de TODOS los materiales del proyecto
   (`RenderSync::materialTextureSources` recorre la base de datos): el paquete pesaba bastante mas de lo que decia el
   informe. Ahora `keepUsedTextures()` (EditorAssetGraph.cpp) quita las de imagenes que no van; las recetas `crpack:`
   (varios mapas en una) se quedan.
7. **Excepciones**: (a) una excepcion en un hilo de `scanInParallel` (sin memoria, un nombre que no se puede
   convertir) cerraba el editor con `std::terminate`; ahora ese archivo queda como hoja sin leer. (b) Una cache con un
   campo de otro tipo hacia lanzar a `build` (`json::value`): en el hilo el grafo no se construia nunca y en
   `freshAssetGraph` (hilo principal: exportar, MCP) la excepcion subia; ahora se ignora la cache y se lee todo, y
   `freshAssetGraph` la recoge y avisa. (c) `parseLocks`: un `"owner": {"name": null}` de un servidor LFS lanzaba en
   el hilo principal.
8. **MCP `delete_file`**: (a) `AssetDependencyGraph::relative()` era solo lexica: una ruta con otras mayusculas o
   escrita de otra forma (la del MCP es `weakly_canonical`) daba `""`, que en `externalReferences` es "todo Assets":
   nada de fuera y se borraba sin avisar. Ahora prueba las rutas canonicas si la lexica falla, y `delete_file` no
   borra si aun asi no sabe la ruta (salvo `force`). (b) `"."` o `"Assets/"` borraban la carpeta `Assets` entera (ya
   pasaba antes de la rama): ahora error. (c) Por UUID o nombre solo si la ruta no existe (antes una carpeta
   `Texturas` se cambiaba por un `Texturas.png` de otro sitio y se borraba ese; tambien de antes).
9. **Dos escrituras de la cache a la vez**: la construccion entera (que guarda la cache en su hilo) podia lanzarse
   mientras el hilo de guardar escribia la misma `.tmp`. Ahora espera a que termine el guardado.
10. **`apply()` cuadratico**: comparaba cada archivo con cada ruta pedida (tras un `git pull` con el editor abierto,
    miles x miles en el hilo); ahora mira sus carpetas en un conjunto.

Pruebas nuevas (seccion *Revision* de `CramionAssetGraphTests`, 22 comprobaciones, otro proyecto sintetico en
`%TEMP%/cramion_asset_graph_test_rev`): las 1-5, 7b, 8a (mayusculas, solo Windows) y poner al dia todo Assets.
Comprobado que fallan sin los arreglos: con los de 3, 4, 5, 7b y 8a deshechos a proposito en
`AssetDependencies.cpp` (y recompilado) salieron 8 FALLO justo en esas comprobaciones (incluidas las de exportar
`Bloques/` y el prefab); con el codigo bueno otra vez, TODO BIEN. Las de 1 y 2 prueban funciones nuevas
(`exportSettingsFiles`, `engine_files`). Lo del editor (6, 7c, 8b/c, 9) solo se compila: necesita el editor abierto.

Sin arreglar (anotado en *Pendiente*): con *solo lo usado*, la compresion de imagenes de la interfaz
(`TextureCache/`, BC7) sigue mirando todas las escenas y scripts de `Assets/` (puede meter el `.dds` de una imagen que
no va: de mas, no rompe nada); la excepcion en `scanInParallel` no tiene prueba (no hay forma portable de provocarla).

## Entrada de changelog (estilo CHANGELOG.md)

### Assets: grafo de dependencias, exportar solo lo usado y borrado seguro
- **Grafo de dependencias de los assets** (como el Reference Viewer de Unreal o las dependencias de Unity; `asset/AssetDependencies.h`, `AssetDependencyGraph`): por cada archivo de `Assets/`, lo que usa y quien lo usa (indice inverso). Se sacan los UUID de los JSON del motor (escenas, prefabs, materiales, Animator, VFX, dialogos, FSM, Behavior Trees, Visual Scripts y Blueprints `.crgraph`, Shader Graph, tilesets, UI...), las rutas entre comillas (tambien relativas a la carpeta del archivo: el `#include` de un shader o de un script), las carpetas que se leen enteras (teselas de un `TerrainGrid`), los hermanos por convencion (`.crbake`, `.crrefl`, `.crnav` y `.cells/` de una escena, el `.crgraph` de un prefab, `.meta`, `.crsprite`, `.crclipmeta`), el original de un `.crdata` (no se exporta) y, como **heuristicas marcadas**, los literales de los scripts de C++ y los nombres sueltos de escenas, prefabs o dialogos (`Scene::load("Nivel2")`, `Dialogue.start("Mercader")`; tambien la ruta sin extension, `"Dialogos/Tienda"`). Los valores de campos de texto (`name`, `tag`, `layer`, `text`...) no cuentan. Las rutas que se nombran y no existen quedan como **referencias rotas**.
- Se construye en un hilo de disco al abrir el proyecto con su cache `Library/AssetDependencies.json` (solo se leen los archivos con otra fecha o tamano; varios hilos) y se pone al dia con lo que ve el vigilante de `Assets/` (sobre una copia: la de ahora sigue sirviendo). Al cerrar el proyecto se guarda.
- **Buscar referencias** (menu del Proyecto, en archivos y carpetas): ventana *Referencias de assets* con *Lo usan*, *Usa*, *Referencias rotas*, cuanto arrastra con todo lo que usa, filtro, doble clic para navegar y lo cambiado con el editor cerrado.
- **Borrado seguro**: la ventana de borrar lista quien de fuera usa lo que se borra (tambien con los `.h`/`.cpp` hermanos marcados), el boton pasa a *Borrar igualmente* e Intro deja de borrar; *Cancelar y ver las referencias*. Ya no recorre las carpetas en cada frame (se calcula una vez por peticion). MCP `delete_file`: si algo lo usa, no borra y devuelve la lista, salvo con `force`.
- **Exportar solo lo usado** (*Configuraciones de compilacion > Assets*, `BuildConfig::export_only_used`, **apagado por defecto**): el `.crpack` lleva las escenas de la compilacion marcadas (ninguna = todas) y la inicial (la misma que elige la exportacion) con todo lo que usan, `Resources/` (a cualquier profundidad), `Mods/`, `TexturePacks/`, `Presets/`, la lista *Siempre*, lo que nombran los ajustes de `ProjectSettings/` que lee el juego (no los del editor: `BuildConfigs.json` -las listas de las otras configuraciones no cuentan-, `ModelMaterials.json`, `Packages.json`, favoritos y vistas) y el archivo del proyecto, lo que el reproductor carga por su nombre (la interfaz tactil de `UI/Pixel/`), los literales de los scripts de C++ y de los Visual Scripts, y los scripts de C++. *Ver que quedaria fuera* antes de exportar (con las mismas raices que la exportacion); al exportar, el registro dice que se quedo fuera (los mas grandes primero) y cuanto se ahorra, el mensaje final lo resume y la lista entera queda en `Library/ExportAssets.txt`. Una escena de la lista que ya no existe (renombrada o borrada) sale en naranja para quitarla y el informe y el mensaje final la avisan. Las texturas comprimidas (`TextureCache/`) de los materiales que se quedan fuera tampoco van. Sin grafo (fallo), va `Assets/` entero como siempre.
- **Cambios con el editor cerrado**: al abrir, la Consola cuenta lo nuevo, lo cambiado (de contenido: un archivo guardado igual no cuenta) y lo borrado desde la ultima vez, con las referencias rotas que dejo; los originales de modelos (FBX, glTF...) cambiados se avisan (fechas de la sesion anterior en `Library/SourceStamps.json`) y con la CVar `editor.assets.ReimportOnOpen` (apagada) se reimportan al abrir.
- **Recarga en caliente de lo que faltaba**: ajustes de hojas de sprites (`.crsprite`) e imagenes de sprites, tilesets (`.crtileset` y su imagen), imagenes de la interfaz del juego (al momento, sin esperar al sondeo), capas de los terrenos (color y normal: `TerrainPass::reloadLayerFile`) y cielos HDR (`RenderSync::reloadEnvironment`). Lo que hay que recargar al cambiar una imagen lo dice quien la usa (`hotReloadTargets`).
- **Git LFS**: la plantilla de `.gitattributes` incluye mas imagenes (BMP, GIF, TIFF, DDS, KTX, WebP), modelos (Blend, DAE, 3DS, PLY, STL, VOX), audio (FLAC, AIFF), video (WebM, MOV, MKV, AVI, OGV, M4V), fuentes y los binarios del motor (`.cranim`, `.crbake`, `.crrefl`, `.crnav`, `.crterrain`, `.crwpack`), y saltos de linea normales para mas formatos de texto. *Completar .gitattributes* (ventana de Git) anade solo lo que falta. **Bloqueos** (`git lfs lock/unlock`, *Actualizar bloqueos* con su dueno) en el menu del Proyecto si el proyecto esta en un repositorio con `git-lfs`.
- MCP: `asset_dependencies {path, recursive, include_sources}` y `asset_references {path}` (ruta, carpeta o UUID).
- Pruebas: `CramionAssetGraphTests` (nueva, sin GPU: proyecto sintetico en una carpeta temporal) y `CramionBuildConfigTests` (los campos nuevos).

## Archivos tocados

Nuevos:
- `CramionCore/include/CramionCore/asset/AssetDependencies.h`, `CramionCore/src/asset/AssetDependencies.cpp`: el grafo, la cache, la seleccion para exportar, el informe y los destinos de recarga.
- `CramionCore/tests/AssetGraphTests.cpp`: las pruebas.
- `CramionEditor/src/EditorAssetGraph.h`, `CramionEditor/src/EditorAssetGraph.cpp`: todo lo del editor (ciclo de vida en hilos, ventana, menu, borrar, exportar, MCP, recarga, LFS).
- `docs-src/pages/dependencias.html`: pagina nueva del manual.

Cambios pequenos y localizados (lo nuevo al final de listas y structs):
- `CramionCore/CMakeLists.txt` (ejecutable de pruebas), `cmake/CramionTests.cmake` (registro, etiqueta `rapidos`).
- `CramionCore/include/CramionCore/ecs/RenderSync.h`: `reloadEnvironment(uuid)` (en linea).
- `CramionFX/include/CramionFX/vk/TerrainPass.h`, `CramionFX/src/vk/TerrainPass.cpp` (al final): `reloadLayerFile(file)`; `VulkanRenderer.h`: `reloadTerrainLayerFile(file)` en linea.
- `CramionEditor/src/EditorApp.h`: declaraciones al final de la clase, `ExportJob::assets_summary` al final; `EditorApp.cpp`: dos lineas (cerrar el grafo en `closeProject`, dibujar la ventana).
- `CramionEditor/src/EditorProject.cpp`: `watchAssets` (grafo por frame, fechas de la sesion anterior), `applyAssetScan` (grafo + recarga nueva), `refreshDatabase`, menus del Proyecto, ventana de borrar (reescrita sobre `deletePlan()`), CVar `editor.assets.ReimportOnOpen`.
- `CramionEditor/src/EditorMcp.cpp`: dos herramientas, `delete_file` con `force` y aviso, una linea en `help`.
- `CramionEditor/src/EditorExport.cpp`: empaquetar solo lo usado si se pide (y sin las texturas comprimidas de los materiales que no van); resumen en el mensaje final.
- `CramionEditor/src/EditorBuildConfigs.cpp`: una linea (seccion nueva). `BuildConfig.h/.cpp`: `export_only_used`, `build_scenes`, `always_include` (al final; archivos viejos: por defecto).
- `CramionEditor/src/EditorPlatform.cpp`: plantilla `.gitattributes` y boton *Completar .gitattributes*.
- `CramionEditor/src/ImGuiLayer.h/.cpp`: `recheckImages()`.
- `CramionEditor/tests/BuildConfigTests.cpp`: los campos nuevos (ida y vuelta, por defecto, archivo viejo).
- Manual: `docs-src/pages.json` (pagina nueva tras *Proyecto e importacion*), `exportar.html`, `git.html`, `mcp.html`, `recarga.html`, `editor-proyecto.html`. `docs/manual` sin regenerar.

## CVars
- `editor.assets.ReimportOnOpen` (bool, guardada, **false**): al abrir el proyecto, reimportar los modelos cuyo original cambio con el editor cerrado. Apagada: solo se avisa en la Consola.

## API nueva (C++, motor; no hay API de scripts nueva: SDK sin regenerar)
- `cramion::assets`: `DependencyKind` + `dependencyKindName`, `AssetDependency`, `AssetNode`, `RawReference`, `DependencyFileScan`, `DependencyPathScan`, `DependencyChanges`, `AssetUuidList` + `assetUuidList(db)`, `ExternalReference`, `AssetDependencyGraph` (`build`, `scanPaths`, `apply`, `update`, `saveCache`, `dirty`/`markSaved`, `changesSinceCache`, `relative`, `node(ruta|uuid)`, `dependencies`, `references`, `dependenciesRecursive`, `externalReferences`, `filesUnder`, `isFolder`, `nodes`, `stats`, `version`, `resolveText`), `alwaysExportedFolder`, `exportSettingsFiles`, `engineConventionFiles`, `ExportRoots` (con `engine_files`), `ExportSelection` (con `missing_roots`: raices de la lista que no existen), `selectUsedAssets`, `exportSelectionReport`, `HotReloadTarget` + `hotReloadTargets`.
- `ecs::RenderSync::reloadEnvironment(uuid)`; `gfx::TerrainPass::reloadLayerFile(file)`, `gfx::VulkanRenderer::reloadTerrainLayerFile(file)`.
- Editor: `BuildConfig::export_only_used`, `build_scenes`, `always_include`; `keepUsedTextures`; MCP `asset_dependencies`, `asset_references`, `delete_file.force`.

## Pruebas y resultado
Compilado en `build-rm` (Release, clang, Windows; sin Android: el bloque no lo toca) con `v3-tanda/compila.sh`:
`CramionEditor` (enlaza, con `CramionPlayer` y el SDK que arrastra), `CramionAssetGraphTests` y
`CramionBuildConfigTests`, sin avisos nuevos en los archivos del bloque. (Una pasada del 06/12 tuvo un cierre de
clang, `0xC0000005` al leer `EditorAssetGraph.cpp`, justo mientras se editaba ese archivo y con tres compilaciones a
la vez; la siguiente lo compilo sin cambios en esa parte: no es un error del codigo.)

- `CramionAssetGraphTests` (nueva, etiqueta `rapidos`, sin GPU): **TODO BIEN, 0 fallos** (149
  comprobaciones tras la revision; 127 antes). Proyecto sintetico en `%TEMP%/cramion_asset_graph_test` (se borra al acabar) con escenas, prefab
  con Blueprint, material, shader con `#include`, texturas con `.meta`/`.crsprite`, audio con acentos y `\\`,
  scripts de C++, dialogos, terreno por teselas, celdas, `.crbake`, un cielo `.crdata` con su original y un ajuste
  de `ProjectSettings`. Prueba: grafo (UUID, ruta, carpeta, hermanos, codigo, nombre, original, referencias rotas,
  claves ignoradas), indice inverso, recursivo, conjunto exportado (incluidos/excluidos, bytes, informe, escenas por
  UUID, lista Siempre, escena y carpeta de la lista que no existen, sin codigo), borrado peligroso (carpeta, varios a
  la vez, lo de dentro no cuenta), que recargar segun quien usa cada archivo, incremental (cambiado, nuevo, carpeta
  borrada, renombrado, lo cambiado en disco sin el vigilante) y la cache (abrir sin leer nada, cambios con el editor
  cerrado, guardado igual no cuenta, cache danada). Y la seccion *Revision* (ver arriba): carpeta y prefab del mismo
  nombre, `VoxelWorld.textures`, `.crclipmeta`, ajustes del editor fuera de las raices, archivos del reproductor,
  rutas con otras mayusculas, poner al dia todo Assets y cache con un campo de otro tipo.
- `CramionBuildConfigTests` (etiqueta `rapidos editor`): pasa, con los campos nuevos (ida y vuelta, apagado por
  defecto, archivo de antes sin los campos).
- `ctest --test-dir build-rm -R "CramionBuildConfigTests|CramionAssetGraphTests"`: 2/2 (tambien tras la revision, con
  `CramionEditor` recompilado y enlazado sin avisos nuevos).
- Sin probar aqui (necesitan GPU, ventana o el editor abierto, prohibido en la tanda): la ventana *Referencias de
  assets*, el borrado con aviso, la exportacion real con *solo lo usado*, las recargas en caliente nuevas y los
  bloqueos de LFS. Ver *Que probar a mano*.

## Pendiente (y por que)
- **Recargar un `.crterrain` (alturas y pintura) cambiado fuera** con la escena abierta: el editor escribe esos archivos el mismo (pintar, esculpir, guardar), puede tener cambios sin guardar en memoria que se perderian, el streaming de teselas tiene sus propias copias y RenderSync guarda los datos de GPU por terreno; hacerlo bien es un bloque propio (preguntar si descartar los cambios, distinguir las escrituras propias). Queda documentado en el manual (volver a abrir la escena). `hotReloadTargets` ya lo distingue (`kReloadTerrainData`).
- **Texturas incrustadas en un `.crdata`**: no hacia falta codigo nuevo: al cambiar el `.crdata`, `RenderSync::reloadModel` lo relee y la GPU comparte esas texturas por el contenido de sus pixeles (una textura nueva tiene otra clave). Sin prueba automatica (necesita GPU).
- **Atributo `lockable` de LFS**: no va por defecto en la plantilla (dejaria de solo lectura los archivos sin bloquear y el editor no podria guardar); se explica en un comentario del `.gitattributes`.
- **Literales de scripts armados por partes** (`"Niveles/" + n`) y rutas en archivos binarios de terceros: no se pueden ver. Para eso estan `Resources/` y la lista *Siempre*.
- **Visor grafico de nodos** (cajas y flechas como el de Unreal): la ventana es de listas navegables; el grafo y la API estan para hacerlo despues.
- **`build_scenes` por ruta y no por UUID**: se dejo como lo hizo el bloque (rutas legibles en `BuildConfigs.json`, como Unity); renombrar una escena deja la entrada vieja, que ahora se ve en naranja y se avisa al exportar. Pasar a UUID (o retocar la lista al renombrar, como `PathRetargetVisitor` con las escenas) queda para despues.
- **Imagenes de la interfaz con *solo lo usado***: la exportacion las comprime (BC7, `TextureCache/`) buscando sus rutas en todas las escenas, prefabs y scripts de `Assets/`, no solo en lo que va; puede meter el `.dds` de una imagen que no va (de mas, no rompe). Filtrarlo pide pasar lo usado al hilo de la exportacion (`ExportJob`, compartido).
- **Excepcion en `scanInParallel`** sin prueba automatica: no hay forma portable de provocarla (un nombre UTF-16 invalido en NTFS); el codigo la recoge por archivo.
- **Recarga en caliente sin prueba automatica**: sprites, tilesets, UI, capas de terreno y cielos necesitan GPU y editor (ver *Que probar a mano*); lo que si se prueba sin GPU es que recargar lo decide `hotReloadTargets` segun quien usa cada archivo.

## Riesgos
- **Exportar solo lo usado** puede dejar fuera algo que el juego carga por un camino que el grafo no ve (ruta armada en el codigo, archivo leido por nombre desde un formato binario). Por eso esta apagado por defecto, hay vista previa, informe y lista *Siempre*. Los scripts de C++ van siempre.
- **Heuristicas**: un nombre suelto de escena/prefab/dialogo o un literal de codigo puede dar una referencia de mas (se marca como `nombre`/`codigo`); de mas solo hace el paquete algo mas grande o avisa de mas al borrar, nunca rompe.
- **MCP `delete_file`**: cambia de comportamiento por defecto (pedido en la tarea: "tambien en el borrado por MCP"): si algo usa el archivo, ya no borra y devuelve error con la lista; `force=true` hace lo de antes y `ask=true` muestra la ventana del editor con las referencias. Los hermanos cuentan: borrar el `.crbake` de una escena pide `force` (la escena lo usa). Tampoco borra la carpeta `Assets` entera ni algo cuya ruta no sabe situar en el grafo (error; `force` para borrarlo igualmente).
- **Raices por convencion**: `engineConventionFiles()` es una lista fija con lo que hoy carga `PlayerMain.cpp` por nombre; si el reproductor empieza a cargar otro archivo fijo, hay que anadirlo ahi (si no, *solo lo usado* lo dejaria fuera).
- **Cache version 2**: al abrir un proyecto con la cache de la version 1 se relee todo una vez (en segundo plano).
- **Proyectos enormes**: la primera vez sin cache se leen todos los textos (en un hilo de disco y en paralelo; un texto de mas de 256 MB no se lee). La cache JSON puede pesar varios MB; se guarda en un hilo 15 s despues del ultimo cambio y al cerrar. Exportar o una llamada MCP con el grafo sin terminar esperan a que termine (con cache: lo que cambio).
- **Recarga de sprites**: `reloadSpriteTextures` descarta todas las texturas de sprites (un `waitIdle` en el siguiente frame) cuando cambia fuera una imagen que puede ser de un sprite; solo ocurre con cambios de fuera del editor.
- **Fusion con otras ramas**: `EditorProject.cpp` (`applyAssetScan`, menus, ventana de borrar) lo tocan tambien rm2-editor (recargas) y quiza v3-editorux; `TerrainPass.cpp` lo tocan v3-terreno y rm2-capas (lo mio va al final del archivo); `EditorMcp.cpp` y `EditorApp.h` (al final de la clase) son de muchos bloques.
- Git LFS: *Bloquear/Desbloquear* hablan con el servidor (solo al pulsar); si Git pide credenciales puede abrir la ventana de su gestor de credenciales. Comprobar si hay repositorio y `git-lfs` lanza `git rev-parse` y `git lfs version` (locales) la primera vez que se abre el menu del Proyecto. Van con `std::async`: cerrar el proyecto mientras un `git lfs lock` espera a la red espera a que Git termine (como los demas trabajos de Git del editor, sin tiempo maximo).

## Que probar a mano (editor / GPU)
1. Abrir un proyecto grande (Horizonz): en la Consola `[Assets] Grafo de dependencias: N archivos...` sin parones; cerrar y abrir: casi todo `de la cache`.
2. Clic derecho en un material > *Buscar referencias*: escenas/prefabs que lo usan; *Usa*: sus texturas y shader. Doble clic en una textura: navega. Con una carpeta.
3. Borrar (Supr) una textura usada por un material: lista y *Borrar igualmente*; Intro no borra. *Cancelar y ver las referencias* abre la ventana. Borrar una carpeta grande: la ventana ya no va lenta.
4. Con el editor cerrado: cambiar un `.crmat` a mano, borrar un audio usado, tocar un FBX original. Abrir: Consola con los cambios y referencias rotas; con `editor.assets.ReimportOnOpen 1`, el modelo se reimporta.
5. Configuraciones de compilacion > *Assets: exportar solo lo usado*: marcar escenas, anadir a *Siempre*, *Ver que quedaria fuera*. Exportar y jugar el juego exportado (en silencio, sin el editor abierto en la misma GPU): todo carga; `Library/ExportAssets.txt` y el mensaje final con el ahorro. Con dos configuraciones (una con menos escenas): exportar la pequena no mete las escenas de la otra. Con otra escena abierta que no es la inicial: no va al paquete. Renombrar una escena marcada: sale en naranja ("ya no existe") con su `x`, y el informe la avisa. Un script con `Dialogue.start("X")`: el `.crdialog` va. Horizonz con *solo lo usado*: la interfaz tactil sale con sus piezas de `UI/Pixel` y su fuente; el `.crpack` pesa menos que antes tambien en `TextureCache/` (las texturas de los materiales que no van no estan) y ninguna textura de lo que si va se ve sin comprimir.
6. Recarga: con una escena 2D abierta, editar fuera la imagen de un sprite, su `.crsprite` y un `.crtileset`; editar la imagen de una capa de terreno; reimportar un cielo HDR que usa la escena; cambiar una imagen de la UI del juego. Todo se ve al momento.
7. MCP: `asset_dependencies {"path": "Escenas/X.crscene", "recursive": true}`, `asset_references {"path": "Texturas"}`, `delete_file` de algo usado (error con la lista) y con `force`; `delete_file {"path": "."}` da error.
8. Git: proyecto en un repositorio con LFS: *Completar .gitattributes* (solo anade lo que falta); menu del Proyecto > Git LFS > Bloquear / Desbloquear / Actualizar bloqueos contra un servidor con bloqueos.
